/* What a recording is uploaded as: FLAC where the service is known to take it, WAV everywhere else.
 *
 * FLAC (main/flac_upload.cpp) is the same samples in about 58 % of the bytes for speech, which a slow or lossy Wi-Fi
 * link sends in about that share of the time. It goes to these services, by their host (vkserver_host_is(), however
 * the endpoint is spelled), each because its own documentation lists FLAC for its transcription endpoint:
 *  - the VocaKey server, which decodes it (web/src/lib/server/stt/);
 *  - OpenAI (api.openai.com): flac among the formats, for every model;
 *  - Groq (api.groq.com), which recommends it;
 *  - Together AI (api.together.xyz, api.together.ai);
 *  - Lemonfox (api.lemonfox.ai, eu-api.lemonfox.ai).
 * Every other endpoint gets the WAV it always got, with its length up front. There is no way to ask a server what it
 * takes (no header says it, and Accept-Encoding is about gzip and the like, not audio), and the ones that refuse a
 * format do it each its own way: 400 at most, 415 at speaches, 500 at LocalAI, "failed to read audio data" at
 * whisper.cpp's server. So the list goes by what the services document, and a server of one's own ("Use my server":
 * whisper.cpp, speaches, LocalAI, vLLM, Ollama ...) is never guessed at. Azure OpenAI, Mistral, DeepInfra and
 * OpenRouter are left out: their documentation lists no FLAC for the API, or contradicts itself.
 *
 * A FLAC upload is sent as it is encoded, in HTTP chunks (Transfer-Encoding: chunked), since its length is known only
 * at its end: main/stt_client.c. */
#pragma once

#include <stdbool.h>

typedef enum {
    STTFMT_WAV,  /* 16-bit PCM in a WAV file, Content-Length up front */
    STTFMT_FLAC, /* FLAC, chunked */
} sttfmt_t;

/* The hosts besides the VocaKey server's that get FLAC: lower case, no dot at the end. */
extern const char *const STTFMT_FLAC_HOSTS[];

/* The format for an upload to `url`. `flac` is whether FLAC may be sent at all (CONFIG_VOCAKEY_UPLOAD_FLAC): with
 * it off, WAV everywhere. */
sttfmt_t sttfmt_for(const char *url, bool flac);

/* The file part's name and Content-Type. OpenAI's API, and Groq's, want a name with the format's extension. */
const char *sttfmt_filename(sttfmt_t f);
const char *sttfmt_mime(sttfmt_t f);
