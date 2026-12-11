#include "core/sttprof.h"

#include <stdio.h>
#include <string.h>

/* Profile 0's are the keys a single service was always stored under (main/config_store.c), the name aside, which is
 * new. Never rename one: that would lose what boards in use have stored. */
static const sttprof_keys_t KEYS[STTPROF_COUNT] = {
    {"stt_name", "stt_url", "stt_model", "stt_lang", "apikey", "stt_anycert"},
    {"p1_name", "p1_url", "p1_model", "p1_lang", "p1_key", "p1_cert"},
    {"p2_name", "p2_url", "p2_model", "p2_lang", "p2_key", "p2_cert"},
    {"p3_name", "p3_url", "p3_model", "p3_lang", "p3_key", "p3_cert"},
};

const sttprof_keys_t *sttprof_keys(int k)
{
    return &KEYS[k >= 0 && k < STTPROF_COUNT ? k : 0];
}

bool sttprof_used(int k, const char *url, bool url_unreadable)
{
    return k == 0 || url[0] != '\0' || url_unreadable;
}

int sttprof_in_use(int stored, unsigned used)
{
    return stored > 0 && stored < STTPROF_COUNT && (used >> stored & 1u) ? stored : 0;
}

void sttprof_host(const char *url, char *out, size_t cap)
{
    if (cap == 0) {
        return;
    }
    const char *s = strstr(url, "://");
    s = s != NULL ? s + 3 : url;
    const size_t n = strcspn(s, "/");
    snprintf(out, cap, "%.*s", (int)n, s);
}

void sttprof_title(int k, const char *name, const char *url, char *out, size_t cap)
{
    if (cap == 0) {
        return;
    }
    /* A name of spaces is none, as the settings page takes it */
    if (name[strspn(name, " ")] != '\0') {
        snprintf(out, cap, "%s", name);
        return;
    }
    sttprof_host(url, out, cap);
    if (out[0] == '\0') {
        snprintf(out, cap, "Profile %d", k + 1);
    }
}

bool sttprof_name_ok(const char *name)
{
    for (const unsigned char *p = (const unsigned char *)name; *p; p++) {
        if (*p < 0x20 || *p == 0x7f) {
            return false;
        }
    }
    return true;
}
