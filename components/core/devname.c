#include "core/devname.h"

#include <string.h>

size_t devname_format(const uint8_t mac[6], char *out, size_t cap)
{
    if (cap < DEVNAME_CAP) {
        if (cap) {
            out[0] = '\0';
        }
        return 0;
    }
    static const char hex[] = "0123456789ABCDEF";
    const size_t p = sizeof(DEVNAME_PREFIX) - 1;
    memcpy(out, DEVNAME_PREFIX, p);
    out[p]     = hex[mac[4] >> 4];
    out[p + 1] = hex[mac[4] & 15];
    out[p + 2] = hex[mac[5] >> 4];
    out[p + 3] = hex[mac[5] & 15];
    out[p + 4] = '\0';
    return DEVNAME_LEN;
}
