#include "stt_client.h"

#include <string.h>
#include <strings.h>

#include "app_sm.h"
#include "config_store.h"
#include "core/multipart.h"
#include "core/sttresp.h"
#include "core/textnorm.h"
#include "esp_check.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_transport.h"
#include "esp_transport_ssl.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "mbedtls/ssl.h"
#include "mbedtls/x509.h"

static const char *TAG = "stt";

/* Generous: a 30 s clip has to upload over Wi-Fi before the server even starts.
 * The esp_http_client default of 5 s would time out on nearly every request. */
#define STT_TIMEOUT_MS 60000
#define CHUNK 4096

/* One PSRAM block: at ~4 KB apiece they no longer fit this task's stack, and
 * internal RAM is too tight for buffers that sit idle between requests
 * (sdkconfig.defaults has the history). The body gets four times the
 * transcript's room. JSON may escape every non-ASCII character as \uXXXX
 * (Python's json.dumps and Flask do by default): six bytes for a Cyrillic or
 * Greek letter's two, for a CJK character's three. So a full transcript can
 * take three times its size, plus the answer's other members. */
#define RAW_CAP (4 * STT_TRANSCRIPT_CAP)
static char *s_raw;        /* the response body as received, then its "text" */
static char *s_transcript; /* that text after textnorm_clean() */
static char s_error[64];
static volatile bool s_abort;
/* A request's task is alive, from stt_start() until it has let go of the
 * buffers above, the clip and the settings it was given. */
static volatile bool s_busy;
/* Given by stt_body_ready() once the clip is final: the request connects
 * while its caller levels the clip, and reads the audio only after this.
 * Static, so making it cannot fail; created by the first stt_start(). */
static StaticSemaphore_t s_body_ready_buf;
static SemaphoreHandle_t s_body_ready;

static const char *s_key;
static const char *s_url;
static const char *s_model;
static const char *s_language;
static bool s_insecure;
static const uint8_t *s_wav;
static size_t s_wav_len;

/* TLS session resumption. A full TLS 1.2 handshake with api.openai.com takes
 * about 1.35 s on this board: ECDHE, and the certificate chain's
 * verification (about 0.8 s of it). The server hands out a session ticket in
 * that handshake, and a later handshake that presents the ticket is one round
 * trip with neither, 30 to 100 ms; the server takes a ticket back for 18
 * hours. The ticket is kept in s_tls, an SSL transport that outlives the
 * request: each request still gets an esp_http_client of its own, with s_tls
 * as its transport (CONFIG_ESP_HTTP_CLIENT_ENABLE_CUSTOM_TRANSPORT). Held
 * between dictations: 392 B of internal RAM (the transport, the session) and
 * 232 B of PSRAM (the ticket).
 *
 * It is good for one server: the endpoint it was made with (s_tls_url, PSRAM,
 * next to the response buffers), and whether that server's certificate was
 * checked. A resumed handshake shows no certificate, so a session from a
 * server taken without checking must never resume where certificates are
 * checked. A request to anything else, and any request that does not succeed,
 * lets it go, and the next request makes a full handshake. Plain http never
 * gets one. */
static esp_transport_handle_t s_tls;
static char *s_tls_url;
static bool s_tls_insecure;
static bool s_tls_resumable; /* s_tls holds a session from a request that succeeded */

#if PERF_HARNESS
/* The request running now is the bench's (stt_bench_start()): its outcome
 * goes to s_bench_result, and nothing reaches the state machine. */
static volatile bool s_bench;
static volatile app_event_t s_bench_result = EV_NONE;
bool stt_busy(void) { return s_busy; }
app_event_t stt_bench_result(void) { return s_bench_result; }

/* Where a request's outcome goes: the state machine, or the bench. */
static void report(app_event_t ev)
{
    if (s_bench) {
        s_bench_result = ev;
    } else {
        app_sm_post(ev);
    }
}
#else
#define report app_sm_post
#endif

const char *stt_transcript(void) { return s_transcript ? s_transcript : ""; }
const char *stt_error(void) { return s_error; }
void stt_clear_error(void) { s_error[0] = '\0'; }
void stt_abort(void) { s_abort = true; }

void stt_body_ready(void)
{
    if (s_body_ready != NULL) {
        xSemaphoreGive(s_body_ready);
    }
}

/* "Accept any certificate", for a server with a self-signed one. esp-tls
 * calls this where it would attach the root bundle, just after setting
 * verification to required, so it turns verification off for this request
 * and no other. Were esp-tls ever to call it before setting that, the request
 * would simply be verified like any other, and refused. */
static esp_err_t accept_any_certificate(void *conf)
{
    mbedtls_ssl_conf_authmode((mbedtls_ssl_config *)conf, MBEDTLS_SSL_VERIFY_NONE);
    return ESP_OK;
}

/* Lets the kept session go, and the transport that holds it. Never while a
 * client still uses the transport: after esp_http_client_cleanup(). */
static void tls_drop(void)
{
    if (s_tls != NULL) {
        esp_transport_destroy(s_tls);
        s_tls = NULL;
    }
    s_tls_resumable = false;
}

/* The transport for this request: the one kept from the last request when it
 * is for the same server, else a new one. NULL for plain http, or with no
 * memory for one: the client then uses its own transport, as before. */
static esp_transport_handle_t tls_for_request(void)
{
    if (s_tls != NULL && (s_tls_insecure != s_insecure || strcmp(s_tls_url, s_url) != 0)) {
        tls_drop();
    }
    if (strncasecmp(s_url, "https://", 8) != 0) {
        return NULL;
    }
    if (s_tls == NULL) {
        s_tls = esp_transport_ssl_init();
        if (s_tls == NULL) {
            return NULL;
        }
        /* What esp_http_client_init() sets up on its own SSL transport, for
         * this config: the port when the URL has none, and the trust. */
        esp_transport_set_default_port(s_tls, 443);
        esp_transport_ssl_crt_bundle_attach(s_tls, s_insecure ? accept_any_certificate : esp_crt_bundle_attach);
        snprintf(s_tls_url, CONFIG_STT_URL_CAP, "%s", s_url);
        s_tls_insecure = s_insecure;
    }
    return s_tls;
}

/* After a request that succeeded, while it is still connected: its session
 * is kept for the next request. SAVE frees the session kept before (the one
 * this request offered) and copies this connection's. When the copy fails,
 * ESP-IDF 6.1.1 leaves the transport's configuration pointing at the freed
 * session, and the next connection would read it (transport_ssl.c); SAVE does
 * not say so, but USE then finds no session. USE also points the
 * configuration at the new one, for the next connection to offer. */
static bool tls_keep_session(void)
{
    if (s_tls == NULL) {
        return false;
    }
    (void)esp_transport_ssl_session_ticket_operation(s_tls, ESP_TRANSPORT_SESSION_TICKET_SAVE);
    if (esp_transport_ssl_session_ticket_operation(s_tls, ESP_TRANSPORT_SESSION_TICKET_USE) != ESP_OK) {
        ESP_LOGW(TAG, "TLS session not kept: the next request makes a full handshake");
        return false;
    }
    s_tls_resumable = true;
    return true;
}

/* Wi-Fi power save is off while a request runs. ESP-IDF's default,
 * WIFI_PS_MIN_MODEM, lets the radio sleep 50 ms after the last frame until
 * the next beacon, and the access point holds what arrives meanwhile. The
 * answer comes a second or so after the body, so it waited for a beacon:
 * 70 to 110 ms on average, measured against a server that always takes the
 * same time. With Bluetooth on, the driver accepts WIFI_PS_NONE and keeps to
 * Wi-Fi's coexistence time slices ("Wi-Fi station would only keep waked when
 * available", it logs). The mode it had is put back when the request ends,
 * so the radio sleeps between dictations as before: -1 when there is none
 * to put back. */
static int8_t s_ps_restore = -1;

static void radio_stay_awake(void)
{
    wifi_ps_type_t ps;
    if (esp_wifi_get_ps(&ps) != ESP_OK || ps == WIFI_PS_NONE) {
        return;
    }
    const esp_err_t err = esp_wifi_set_ps(WIFI_PS_NONE);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Wi-Fi power save stays on: %s", esp_err_to_name(err));
        return;
    }
    s_ps_restore = (int8_t)ps;
}

/* The end of a request: everything it holds is let go, and the radio may
 * sleep again. */
static void finish(void)
{
    if (s_ps_restore >= 0) {
        const esp_err_t err = esp_wifi_set_ps((wifi_ps_type_t)s_ps_restore);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "Wi-Fi power save not restored: %s", esp_err_to_name(err));
        }
        s_ps_restore = -1;
    }
    s_busy = false;
    vTaskDelete(NULL);
}

/* esp_http_client_write() is allowed to write less than asked. */
static bool write_all(esp_http_client_handle_t c, const void *data, size_t len)
{
    const char *p = data;
    size_t sent = 0;
    while (sent < len) {
        if (s_abort) {
            return false;
        }
        const size_t want = (len - sent) > CHUNK ? CHUNK : (len - sent);
        const int n = esp_http_client_write(c, p + sent, want);
        if (n <= 0) {
            return false;
        }
        sent += (size_t)n;
    }
    return true;
}

/* Until stt_body_ready(), looking for an abort every 100 ms. The caller
 * levels the clip meanwhile, a second or two at most for the longest one;
 * the cap is only for a caller that never says, so that a request cannot
 * leave "Transcribing..." on the screen for ever. */
static bool wait_for_body(void)
{
    for (int waited_ms = 0; xSemaphoreTake(s_body_ready, pdMS_TO_TICKS(100)) != pdTRUE; waited_ms += 100) {
        if (s_abort) {
            return false;
        }
        if (waited_ms >= STT_TIMEOUT_MS) {
            ESP_LOGE(TAG, "the clip was never released for upload");
            return false;
        }
    }
    return true;
}

static void fail(const char *why)
{
    snprintf(s_error, sizeof(s_error), "%s", why);
    ESP_LOGE(TAG, "%s", why);
    report(EV_STT_FAIL);
}

static void stt_task(void *arg)
{
    (void)arg;
    const int64_t t_start = esp_timer_get_time(); /* for the timing line */
    radio_stay_awake();
    s_transcript[0] = '\0';
    s_error[0]      = '\0';

    /* Random per request, so a boundary can never collide with the audio. */
    char boundary[32];
    snprintf(boundary, sizeof(boundary), "----vocakey%08lx%08lx", (unsigned long)esp_random(),
             (unsigned long)esp_random());

    multipart_t mp;
    /* json: OpenAI's gpt-4o transcribe models accept nothing else. */
    if (!multipart_build(&mp, boundary, s_model, "json",
                         s_language[0] ? s_language : NULL, "audio.wav", s_wav_len)) {
        fail("Request too large");
        tls_drop();
        finish();
        return;
    }

    /* With a session to resume when the last request went to this server
     * and succeeded. */
    const esp_transport_handle_t tls = tls_for_request();
    const bool resuming = tls != NULL && s_tls_resumable;
    const esp_http_client_config_t cfg = {
        .url               = s_url,
        .method            = HTTP_METHOD_POST,
        .timeout_ms        = STT_TIMEOUT_MS,
        /* The full Mozilla root bundle. api.openai.com chains to GTS Root R4,
         * which I could not confirm is in the reduced filter. In its place
         * when the settings say to accept any certificate (a self-signed
         * server): accept_any_certificate() above. The dates on a certificate
         * are never checked either way (CONFIG_MBEDTLS_HAVE_TIME_DATE is
         * off), so no clock is needed. */
        .crt_bundle_attach = s_insecure ? accept_any_certificate : esp_crt_bundle_attach,
        .buffer_size       = 1024,
        .buffer_size_tx    = 1024,
        /* The same trust, on the transport that keeps the session; NULL for
         * plain http, and the client then uses its own. */
        .transport         = tls,
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (c == NULL) {
        fail("HTTP init failed");
        tls_drop();
        finish();
        return;
    }

    if (s_key[0]) {
        char auth[CONFIG_API_KEY_CAP + 16]; /* "Bearer " + key + NUL */
        snprintf(auth, sizeof(auth), "Bearer %s", s_key);
        esp_http_client_set_header(c, "Authorization", auth);
        /* The header is copied into the client; do not leave a second copy of
         * the key sitting on this task's stack. */
        memset(auth, 0, sizeof(auth));
    }

    esp_http_client_set_header(c, "Content-Type", mp.content_type);
    bool succeeded = false, kept = false;

    ESP_LOGI(TAG, "POST %u bytes of audio to %s using %s (%u total)%s", (unsigned)s_wav_len,
             s_url, s_model, (unsigned)mp.content_length, resuming ? ", resuming TLS" : "");

    /* Where the time goes, for the log (test/device/README.md): DNS, TCP and
     * TLS; then the wait for the levelling, which runs meanwhile; then the
     * body as handed to lwIP, with its rate; then from there to the answer. */
    const int64_t t_open = esp_timer_get_time();
    esp_err_t err = esp_http_client_open(c, (int)mp.content_length);
    const int64_t t_conn = esp_timer_get_time();
    if (err != ESP_OK) {
        /* Almost always Wi-Fi or DNS, but a certificate the bundle does not
         * vouch for fails here too, and that one has a fix in the settings
         * (a self-signed server). esp-tls passes on mbedTLS's verify flags
         * only when it kept the peer's certificate, which this build does not
         * (CONFIG_MBEDTLS_SSL_KEEP_PEER_CERTIFICATE), so the handshake's own
         * error is what tells: CERT_VERIFY_FAILED (a wrong name, say),
         * FATAL_ERROR when the bundle refused the chain, BAD_CERTIFICATE when
         * the certificate itself is unusable. mbedTLS returns these only about
         * a certificate. Its log lines just above say what was wrong. */
        int tls_code = 0, cert_flags = 0;
        esp_http_client_get_and_clear_last_tls_error(c, &tls_code, &cert_flags);
        if (cert_flags != 0 || tls_code == -MBEDTLS_ERR_X509_CERT_VERIFY_FAILED ||
            tls_code == -MBEDTLS_ERR_X509_FATAL_ERROR ||
            tls_code == -MBEDTLS_ERR_SSL_BAD_CERTIFICATE) {
            ESP_LOGE(TAG, "certificate refused (mbedTLS -0x%04x)", (unsigned)tls_code);
            fail("Server certificate not trusted");
        } else {
            fail("Could not reach the server");
        }
        goto done;
    }

    /* Nothing above read the clip. Its audio goes out only once the caller
     * has finished levelling it, on the other core, while this one
     * connected. */
    if (!write_all(c, mp.preamble, mp.preamble_len) || !wait_for_body()) {
        fail(s_abort ? "Cancelled" : "Upload failed");
        goto done;
    }
    const int64_t t_body = esp_timer_get_time();
    if (!write_all(c, s_wav, s_wav_len) || !write_all(c, mp.epilogue, mp.epilogue_len)) {
        fail(s_abort ? "Cancelled" : "Upload failed");
        goto done;
    }
    const int64_t t_sent = esp_timer_get_time();

    if (esp_http_client_fetch_headers(c) < 0) {
        fail("No response");
        goto done;
    }

    const int status = esp_http_client_get_status_code(c);
    if (status != 200) {
        /* Read a little of the body: it explains the failure, and it never
         * contains the key we sent. */
        char body[192] = {0};
        const int n = esp_http_client_read_response(c, body, sizeof(body) - 1);
        ESP_LOGE(TAG, "HTTP %d: %.*s", status, n > 0 ? n : 0, body);
        switch (status) {
        case 401: fail("API key rejected"); break;
        case 429: fail("Rate limited or out of credit"); break;
        case 413: fail("Recording too long"); break;
        default:  snprintf(s_error, sizeof(s_error), "Server error %d", status);
                  report(EV_STT_FAIL);
        }
        goto done;
    }

    const int n = esp_http_client_read_response(c, s_raw, RAW_CAP - 1);
    const int64_t t_done = esp_timer_get_time();
    ESP_LOGI(TAG, "timing: connect %d ms, waited for levelling %d ms, body %d ms (%d KB/s), answer %d ms, total %d ms",
             (int)((t_conn - t_open) / 1000), (int)((t_body - t_conn) / 1000), (int)((t_sent - t_body) / 1000),
             (int)(t_sent > t_body ? (int64_t)s_wav_len * 1000 / (t_sent - t_body) : 0),
             (int)((t_done - t_sent) / 1000), (int)((t_done - t_start) / 1000));
    if (n < 0) {
        fail("Truncated response");
        goto done;
    }
    s_raw[n] = '\0';

    /* The cap is sized so a full-length clip cannot fill it (see
     * stt_client.h); if a body ever does, say so instead of silently typing
     * half a dictation. */
    if (n == RAW_CAP - 1) {
        char probe;
        if (esp_http_client_read(c, &probe, 1) > 0) {
            ESP_LOGW(TAG, "response exceeds %d bytes: its end is lost", RAW_CAP - 1);
        }
    }

    /* {"text": "..."} from anything that honours response_format=json; a
     * server that answers with the plain transcript anyway is taken as is.
     * Decoded in place. */
    const int text = sttresp_text(s_raw, (size_t)n, s_raw, RAW_CAP);
    if (text < 0) {
        ESP_LOGE(TAG, "no transcript in a %d byte answer", n);
        memset(s_raw, 0, RAW_CAP);
        fail("Unexpected answer from the server");
        goto done;
    }
    textnorm_clean(s_raw, (size_t)text, s_transcript, STT_TRANSCRIPT_CAP);
    memset(s_raw, 0, RAW_CAP);

    if (s_transcript[0] == '\0') {
        ESP_LOGI(TAG, "no speech");
        report(EV_STT_EMPTY);
    } else {
        ESP_LOGI(TAG, "transcript: \"%s\"", s_transcript);
        report(EV_STT_OK);
    }
    succeeded = true;

done:
    /* The session is copied while connected; the transport goes only once the
     * client has let go of it. */
    kept = succeeded && tls_keep_session();
    esp_http_client_close(c);
    esp_http_client_cleanup(c);
    if (!kept) {
        tls_drop();
    }
    finish();
}

/* stt_start(), or stt_bench_start() (bench). */
static esp_err_t start_request(const app_config_t *config, const uint8_t *wav, size_t wav_len, bool bench)
{
#if !PERF_HARNESS
    (void)bench;
#endif
    if (config == NULL) {
        snprintf(s_error, sizeof(s_error), "No transcription settings");
        return ESP_ERR_INVALID_ARG;
    }
    if (wav == NULL || wav_len == 0) {
        snprintf(s_error, sizeof(s_error), "Empty recording");
        return ESP_ERR_INVALID_ARG;
    }
    /* The state machine records nothing then (core/sm.c), so this is the last
     * word, for every caller: an endpoint or key that could not be read is
     * never replaced by the default (core/cfgread.h). */
    const char *refused = cfgread_upload_refusal(config->unreadable);
    if (refused != NULL) {
        snprintf(s_error, sizeof(s_error), "%s", refused);
        return ESP_ERR_INVALID_STATE;
    }

    if (s_transcript == NULL) {
        char *buf = heap_caps_malloc(STT_TRANSCRIPT_CAP + RAW_CAP + CONFIG_STT_URL_CAP, MALLOC_CAP_SPIRAM);
        if (buf == NULL) {
            snprintf(s_error, sizeof(s_error), "Out of memory");
            return ESP_ERR_NO_MEM;
        }
        buf[0]       = '\0';
        s_transcript = buf;
        s_raw        = buf + STT_TRANSCRIPT_CAP;
        s_tls_url    = s_raw + RAW_CAP;
    }

    if (s_busy) {
        /* An earlier request is still waiting on the network, though its
         * dictation was given up on (Wi-Fi went mid-upload, say). A second one
         * now would share its buffers and the clip, and its late answer would
         * land as this one's. It ends by its own timeout at the latest. */
        snprintf(s_error, sizeof(s_error), "Still finishing the last upload");
        return ESP_ERR_INVALID_STATE;
    }

    /* Only now that no request is alive: one still waiting for its body
     * would otherwise lose the give it is owed. What is taken here is a give
     * left over from a request that ended before it read its clip. */
    if (s_body_ready == NULL) {
        s_body_ready = xSemaphoreCreateBinaryStatic(&s_body_ready_buf);
    }
    (void)xSemaphoreTake(s_body_ready, 0);

    s_abort   = false;
    s_key     = config->stt.key;
    s_url     = config_stt_url(&config->stt);
    s_model   = config_stt_model(&config->stt);
    s_language = config->stt.language;
    s_insecure = config->stt.insecure;
    s_wav     = wav;
    s_wav_len = wav_len;
#if PERF_HARNESS
    s_bench        = bench;
    s_bench_result = EV_NONE;
#endif

    /* Core 0, next to Wi-Fi and lwIP. 8 KB: the mbedTLS handshake is
     * stack-hungry. */
    s_busy = true;
    if (xTaskCreatePinnedToCore(stt_task, "net_stt", 8192, NULL, 5, NULL, 0) != pdPASS) {
        s_busy = false;
        snprintf(s_error, sizeof(s_error), "Out of memory");
        return ESP_FAIL;
    }
    return ESP_OK;
}

esp_err_t stt_start(const app_config_t *config, const uint8_t *wav, size_t wav_len)
{
    return start_request(config, wav, wav_len, false);
}

#if PERF_HARNESS
esp_err_t stt_bench_start(const app_config_t *config, const uint8_t *wav, size_t wav_len)
{
    return start_request(config, wav, wav_len, true);
}
#endif
