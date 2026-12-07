/* Bluetooth pairings ("bonds") as text, for the settings file: exported from
 * the Bluetooth stack's store, and written back into it on import, so that a
 * computer paired before the device was erased goes on typing without being
 * paired again.
 *
 * A pairing is what the security manager stored when the computer paired: the
 * computer's identity address, the keys this device gave it (ours: the LTK
 * that encrypts every link, with its EDIV and Rand, and our IRK and CSRK) and
 * the keys it gave this device (theirs: above all its IRK, without which its
 * private addresses cannot be resolved), the characteristics it subscribed to
 * (CCCDs), and its client supported features (CSFC).
 *
 * The text comes back in a settings file, which anyone can write, so reading
 * it is strict: one exact grammar, every length fixed, lowercase hex only, and
 * then the values checked as a pairing must have them. Pure; no allocation.
 *
 * One pairing, one line, in characters a form sends as they are
 * (0-9 a-f p r . - _):
 *
 *   b1.<peer>.<ours>.<theirs>.<cccds>.<csfc>
 *
 *   peer    'p' (public) or 'r' (random static) and the address's six bytes,
 *           most significant first: p0123456789ab
 *   ours,   a key set: FF-KK-EEEE-RRRRRRRRRRRRRRRR-L(32)-I(32)-C(32)-SSSSSSSS
 *   theirs  FF the flags below, KK the key size, EEEE the EDIV, R the Rand,
 *           L the LTK, I the IRK, C the CSRK, each as the stack holds it, and
 *           S the signing counter. A key that is not there is all zeros.
 *   cccds   nothing, or up to BOND_CCCDS_MAX of HHHH-FFFF-V joined by '_':
 *           the value handle, the flags (1 notify, 2 indicate), 1 if the
 *           value changed while the computer was away, else 0
 *   csfc    nothing, or two hex digits */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The most pairings a settings file holds: the most the device keeps
 * (CONFIG_BT_NIMBLE_MAX_BONDS, which main/ble_bonds.c checks against it). */
#define BONDS_MAX 3
/* The most subscriptions one pairing keeps (CONFIG_BT_NIMBLE_MAX_CCCDS, the
 * store's room for all of them, ditto). */
#define BOND_CCCDS_MAX 8

/* A line's length at most, without its terminator (bonds.c checks the sum).
 * A number, so that the settings page and the mock device can read it. */
#define BOND_TEXT_LEN 387
/* Room for one, terminator included. */
#define BOND_TEXT_MAX (BOND_TEXT_LEN + 1)

/* Our identity address, as a settings file names it: "public C4:DE:E2:12:34:56"
 * or "random ...", most significant byte first. */
#define BOND_ID_TEXT_MAX 25

enum {
    BOND_ADDR_PUBLIC = 0,
    BOND_ADDR_RANDOM = 1,
};

/* The key set's flags. */
enum {
    BOND_F_LTK  = 0x01,
    BOND_F_IRK  = 0x02,
    BOND_F_CSRK = 0x04,
    BOND_F_AUTH = 0x08, /* the LTK came from authenticated pairing */
    BOND_F_SC   = 0x10, /* ... and from LE Secure Connections */
    BOND_F_ALL  = 0x1F,
};

typedef struct {
    uint8_t type;   /* BOND_ADDR_PUBLIC or BOND_ADDR_RANDOM */
    uint8_t val[6]; /* least significant byte first, as the stack holds it */
} bond_addr_t;

typedef struct {
    uint8_t flags;
    uint8_t key_size; /* 7 to 16 with an LTK, else 0 */
    uint16_t ediv;
    uint64_t rand;
    uint8_t ltk[16];
    uint8_t irk[16];
    uint8_t csrk[16];
    uint32_t sign_counter;
} bond_keys_t;

typedef struct {
    uint16_t handle;
    uint16_t flags;
    uint8_t value_changed;
} bond_cccd_t;

typedef struct {
    bond_addr_t peer;
    bond_keys_t ours;
    bond_keys_t theirs;
    int n_cccds;
    bond_cccd_t cccds[BOND_CCCDS_MAX];
    bool has_csfc;
    uint8_t csfc;
} bond_t;

/* A pairing the store could hold and use: an identity address (a random one
 * static, neither all zeros nor all ones), an LTK of ours with a key size of 7
 * to 16, any keys of theirs (none, from a computer that paired the legacy way
 * and handed over none), no flag or value where a key is missing, and
 * subscriptions to distinct, non-zero handles with flags 1, 2 or 3. */
bool bond_valid(const bond_t *b);

/* The line for b, NUL-terminated, into out. Its length, or -1 if b is not
 * bond_valid() or out is shorter than BOND_TEXT_MAX (then out is ""). */
int bond_to_text(const bond_t *b, char *out, size_t cap);

/* Reads exactly one line, `len` bytes of `text` (no terminator needed). True
 * with a bond_valid() pairing in *out; false for anything else, and *out is
 * then zeroed. */
bool bond_from_text(const char *text, size_t len, bond_t *out);

/* Our identity address as text (BOND_ID_TEXT_MAX with the terminator). Its
 * length, or -1 if cap is too small. */
int bond_id_to_text(const bond_addr_t *id, char *out, size_t cap);

/* Reads exactly "public XX:XX:XX:XX:XX:XX" or "random ...", uppercase hex. */
bool bond_id_from_text(const char *text, size_t len, bond_addr_t *out);

/* The same address: what decides whether a file's pairings may be restored
 * here. A computer knows the keyboard by this address, so pairings restored
 * onto a device with another one would never be used. */
bool bond_addr_equal(const bond_addr_t *a, const bond_addr_t *b);
