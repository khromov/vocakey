#include "core/cfgread.h"

#include <stddef.h>

unsigned cfgread_withhold(unsigned unread)
{
    return unread & CFGREAD_URL ? unread | CFGREAD_KEY : unread;
}

const char *cfgread_upload_refusal(unsigned unread)
{
    /* Both under the 344 pixels of the main screen's second line */
    if (unread & CFGREAD_URL) {
        return "Endpoint unreadable - set it again";
    }
    if (unread & CFGREAD_KEY) {
        return "API key unreadable - set it again";
    }
    return NULL;
}

bool cfgread_save_keeps(unsigned unread, unsigned field, const char *value)
{
    return (unread & field) != 0 && value[0] == '\0';
}

unsigned cfgread_page_keeps(unsigned unread, unsigned kept)
{
    const unsigned keeps = unread & kept;
    return unread & CFGREAD_URL ? keeps & ~(unsigned)CFGREAD_KEY : keeps;
}
