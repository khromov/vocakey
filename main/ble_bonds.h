/* The Bluetooth pairings, out of NimBLE's store and back into it, for the
 * settings file (core/bonds.h has the text they travel as).
 *
 * Everything here runs on the NimBLE host task, as an event on its queue,
 * and the caller waits for it: the store is read and written from that task
 * only, as the security manager itself does when a computer pairs, so a
 * restore can never interleave with a pairing under way. A restore writes
 * through the store's own functions, which persist to NVS and put the
 * computer's IRK into the controller's resolving list, so a restored pairing
 * works at once, without a restart (which powers this board off).
 *
 * Safe from any task but the host task itself. */
#pragma once

#include <stdbool.h>

#include "core/bonds.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The address computers know this keyboard by, which they stored when they
 * paired: the chip's public address (from eFuse, so the same across erases
 * and firmware), or its random static one if it had none. False while the
 * Bluetooth stack is not running (switched off since power-on). */
bool ble_bonds_identity(bond_addr_t *out);

/* Copies up to max pairings out of the store into out: the count, or -1 if
 * the stack is not running. A pairing a file could not hold (stored under an
 * address that is not an identity, say) is left out, logged, and counted in
 * *left, so that the page does not say nothing is paired. */
int ble_bonds_export(bond_t *out, int max, int *left);

typedef struct {
    int restored; /* written into the store */
    int kept;     /* that computer is paired already: what is stored stays */
    int no_room;  /* the store has no room left for it */
    int failed;   /* the store refused it; nothing of it stays */
} ble_bonds_result_t;

/* Writes n pairings into the store, if `id` (the identity address the file
 * says they belong to) is this device's: ESP_ERR_INVALID_ARG if it is not,
 * and nothing is written. Nor if the store has been cleared since `cleared`
 * (ble_bonds_cleared() when the save that brought them was taken): an erase or
 * Forget after that save wins, ESP_ERR_INVALID_STATE. A computer already paired keeps the pairing it
 * has, which is the newer one. Nothing is evicted to make room. Then
 * advertising follows the new count (ble_kbd_bonds_changed). ESP_ERR_INVALID_STATE:
 * the stack is not running; ESP_ERR_TIMEOUT: the host task did not answer. */
esp_err_t ble_bonds_restore(const bond_addr_t *id, const bond_t *bonds, int n, uint32_t cleared,
                            ble_bonds_result_t *res);

/* Around ble_kbd_forget_all()'s clearing of the store, which it does with
 * NimBLE's own calls from whichever task asked, each taking the host's lock
 * only for itself: a restore interleaved with that could leave a pairing
 * behind an erase. begin waits for an export or restore under way to finish
 * and holds off any other (take it before anything the host task may need
 * meanwhile, such as ble_kbd.c's advertising lock: a job runs on the host
 * task); end counts the clear and lets them go on. begin's answer goes to
 * end. */
bool ble_bonds_clear_begin(void);
void ble_bonds_clear_end(bool held);

/* How many times the store has been cleared since power-on: what a save that
 * brings pairings notes, for ble_bonds_restore(). */
uint32_t ble_bonds_cleared(void);

#ifdef __cplusplus
}
#endif
