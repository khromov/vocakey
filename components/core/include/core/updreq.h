/* The one thing the keyboard's console takes from the computer in a shipping
 * build: a request to restart into the ROM bootloader, so that the computer
 * can flash it (tools/flash.sh). It is the line "vocakey update", alone, ended
 * by CR or LF. Nothing else that arrives does anything: whatever computer the
 * keyboard is plugged into can write to its console. And the request itself
 * only asks: the device shows it, and a person at the device decides (ui.h,
 * ui_ask_update).
 *
 * The bytes are untrusted input. Pure; no allocation. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define UPDREQ_LINE "vocakey update"
#define UPDREQ_LEN  (sizeof(UPDREQ_LINE) - 1)

typedef struct {
    uint8_t len;   /* bytes of the current line so far, while they may still be the request */
    bool skip;     /* the current line is already not the request: wait for its end */
} updreq_t;

void updreq_init(updreq_t *r);

/* Takes the next bytes from the console, in any pieces. True when a line that
 * is exactly the request ended among them. */
bool updreq_feed(updreq_t *r, const uint8_t *data, size_t n);
