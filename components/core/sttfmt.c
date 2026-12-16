#include "core/sttfmt.h"

#include <stddef.h>

#include "core/vkserver.h"

const char *const STTFMT_FLAC_HOSTS[] = {
    "api.openai.com",
    "api.groq.com",
    "api.together.xyz",
    "api.together.ai",
    "api.lemonfox.ai",
    "eu-api.lemonfox.ai",
    NULL,
};

sttfmt_t sttfmt_for(const char *url, bool flac)
{
    if (!flac || url == NULL) {
        return STTFMT_WAV;
    }
    if (vkserver_host(url)) {
        return STTFMT_FLAC;
    }
    for (const char *const *h = STTFMT_FLAC_HOSTS; *h != NULL; h++) {
        if (vkserver_host_is(url, *h)) {
            return STTFMT_FLAC;
        }
    }
    return STTFMT_WAV;
}

const char *sttfmt_filename(sttfmt_t f) { return f == STTFMT_FLAC ? "audio.flac" : "audio.wav"; }

const char *sttfmt_mime(sttfmt_t f) { return f == STTFMT_FLAC ? "audio/flac" : "audio/wav"; }
