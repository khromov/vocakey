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
 * the stack is not running. A pairing the file could not hold (the
 * computer's keys missing, say) is left out, and logged. */
int ble_bonds_export(bond_t *out, int max);

typedef struct {
    int restored; /* written into the store */
    int kept;     /* that computer is paired already: what is stored stays */
    int no_room;  /* the store has no room left for it */
    int failed;   /* the store refused it; nothing of it stays */
} ble_bonds_result_t;

/* Writes n pairings into the store, if `id` (the identity address the file
 * says they belong to) is this device's: ESP_ERR_INVALID_ARG if it is not,
 * and nothing is written. A computer already paired keeps the pairing it
 * has, which is the newer one. Nothing is evicted to make room. Then
 * advertising follows the new count (ble_kbd_bonds_changed). ESP_ERR_INVALID_STATE:
 * the stack is not running; ESP_ERR_TIMEOUT: the host task did not answer. */
esp_err_t ble_bonds_restore(const bond_addr_t *id, const bond_t *bonds, int n, ble_bonds_result_t *res);

#ifdef __cplusplus
}
#endif
