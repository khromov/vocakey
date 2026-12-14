#include "core/listen.h"

listen_why_t listen_why(unsigned reason)
{
    switch (reason) {
    case 201: /* NO_AP_FOUND */
    case 210: /* NO_AP_FOUND_W_COMPATIBLE_SECURITY */
    case 211: /* NO_AP_FOUND_IN_AUTHMODE_THRESHOLD */
    case 212: /* NO_AP_FOUND_IN_RSSI_THRESHOLD */
        return LISTEN_WHY_ABSENT;
    case 14:  /* MIC_FAILURE */
    case 15:  /* 4WAY_HANDSHAKE_TIMEOUT */
    case 17:  /* IE_IN_4WAY_DIFFERS */
    case 23:  /* 802_1X_AUTH_FAILED */
    case 202: /* AUTH_FAIL */
    case 204: /* HANDSHAKE_TIMEOUT */
        return LISTEN_WHY_KEY;
    default: return LISTEN_WHY_OTHER;
    }
}

/* FNV-1a, with a byte after each string so that "ab" + "c" is not "a" + "bc". */
static uint32_t mix(uint32_t key, const char *s)
{
    for (; *s != '\0'; s++) {
        key = (key ^ (uint8_t)*s) * 16777619u;
    }
    return (key ^ 0xffu) * 16777619u;
}

bool listen_credentials(listen_t *l, const char *ssid, const char *password)
{
    const uint32_t key = mix(mix(2166136261u, ssid), password) | 1u; /* never 0, which is "none yet" */
    if (l->key == key) {
        return false;
    }
    *l = (listen_t){.key = key};
    return true;
}

unsigned listen_announce(const listen_t *l, unsigned want, bool saver)
{
    if (!saver || want < 2) {
        return LISTEN_SAFE;
    }
    return (l->safe || l->trying) && want > LISTEN_SAFE ? LISTEN_SAFE : want;
}

listen_act_t listen_failed(listen_t *l, unsigned said, unsigned reason)
{
    const listen_why_t why = listen_why(reason);
    if (l->safe || why == LISTEN_WHY_ABSENT) {
        return LISTEN_AS_BEFORE;
    }
    if (l->trying) {
        l->trying = false; /* the short number fared no better: it is not the number */
        return LISTEN_TRY_LONG;
    }
    if (said <= LISTEN_SAFE || (why == LISTEN_WHY_KEY && !l->worked) || ++l->fails < LISTEN_FAILS) {
        return LISTEN_AS_BEFORE;
    }
    l->fails  = 0;
    l->trying = true;
    return LISTEN_TRY_SAFE;
}

listen_act_t listen_joined(listen_t *l)
{
    const bool tried = l->trying;
    l->worked        = true;
    l->trying        = false;
    l->timed_out     = false;
    l->fails         = 0;
    if (!tried) {
        return LISTEN_AS_BEFORE;
    }
    l->safe = true;
    return LISTEN_GIVEN_UP;
}

bool listen_lost(listen_t *l, unsigned said, bool listening, bool timeout, uint32_t now_s)
{
    const bool seen = l->timed_out;
    if (!timeout) {
        l->timed_out = false; /* the link is over */
    }
    if (l->safe || said <= LISTEN_SAFE || !listening || (!timeout && seen)) {
        return false;
    }
    if (l->drops != 0 && now_s - l->lost_s >= LISTEN_STABLE_S) {
        l->drops = 0; /* it held long enough since: the one before was something else */
    }
    l->lost_s    = now_s;
    l->timed_out = timeout;
    if (++l->drops < LISTEN_DROPS) {
        return false;
    }
    l->safe = true;
    return true;
}

bool listen_rejoin(unsigned said, unsigned to_say, bool linked, bool listening)
{
    return linked && listening && said != to_say;
}
