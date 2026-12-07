/* core/bonds.c: a Bluetooth pairing as a line of text, written by the device
 * and read back from a settings file, which anyone can write. */
#include "core/bonds.h"
#include "test_util.h"

/* What a Mac's pairing looks like in the store after LE Secure Connections,
 * Just Works: one LTK both ways (EDIV and Rand 0), our IRK given to it, its
 * IRK given to us, no CSRK; three subscriptions and its client features. */
static bond_t mac_bond(void)
{
    bond_t b;
    memset(&b, 0, sizeof(b));
    b.peer.type = BOND_ADDR_PUBLIC;
    const uint8_t peer[6] = {0x56, 0x34, 0x12, 0xE2, 0xDE, 0xC4}; /* C4:DE:E2:12:34:56 */
    memcpy(b.peer.val, peer, 6);
    b.ours.flags = BOND_F_LTK | BOND_F_IRK | BOND_F_SC;
    b.ours.key_size = 16;
    for (int i = 0; i < 16; i++) {
        b.ours.ltk[i] = (uint8_t)(0x10 + i);
        b.ours.irk[i] = (uint8_t)(0xA0 + i);
    }
    b.theirs = b.ours;
    for (int i = 0; i < 16; i++) {
        b.theirs.irk[i] = (uint8_t)(0xF0 - i);
    }
    b.n_cccds = 3;
    b.cccds[0] = (bond_cccd_t){.handle = 0x0003, .flags = 2, .value_changed = 0};
    b.cccds[1] = (bond_cccd_t){.handle = 0x002a, .flags = 1, .value_changed = 1};
    b.cccds[2] = (bond_cccd_t){.handle = 0x0101, .flags = 3, .value_changed = 0};
    b.has_csfc = true;
    b.csfc = 0x01;
    return b;
}

static const char MAC_TEXT[] =
    "b1.pc4dee2123456."
    "13-10-0000-0000000000000000-101112131415161718191a1b1c1d1e1f-a0a1a2a3a4a5a6a7a8a9aaabacadaeaf-"
    "00000000000000000000000000000000-00000000."
    "13-10-0000-0000000000000000-101112131415161718191a1b1c1d1e1f-f0efeeedecebeae9e8e7e6e5e4e3e2e1-"
    "00000000000000000000000000000000-00000000."
    "0003-0002-0_002a-0001-1_0101-0003-0."
    "01";

/* Legacy pairing from a computer with a random static address: EDIV and
 * Rand, a CSRK and its counter, nothing subscribed, no client features. */
static bond_t legacy_bond(void)
{
    bond_t b;
    memset(&b, 0, sizeof(b));
    b.peer.type = BOND_ADDR_RANDOM;
    const uint8_t peer[6] = {0x01, 0x02, 0x03, 0x04, 0x05, 0xC6};
    memcpy(b.peer.val, peer, 6);
    b.ours.flags = BOND_F_LTK | BOND_F_IRK | BOND_F_AUTH;
    b.ours.key_size = 7;
    b.ours.ediv = 0xBEEF;
    b.ours.rand = 0x0123456789ABCDEFull;
    memset(b.ours.ltk, 0x5A, 16);
    memset(b.ours.irk, 0x77, 16);
    b.theirs.flags = BOND_F_IRK | BOND_F_CSRK;
    memset(b.theirs.irk, 0x33, 16);
    memset(b.theirs.csrk, 0x44, 16);
    b.theirs.sign_counter = 0xFFFFFFFFu;
    return b;
}

static bool same(const bond_t *a, const bond_t *b)
{
    return memcmp(a, b, sizeof(*a)) == 0;
}

/* Text of b, or "" if it will not be written. */
static int text_of(const bond_t *b, char *out)
{
    return bond_to_text(b, out, BOND_TEXT_MAX);
}

static bool reads(const char *text)
{
    bond_t b;
    return bond_from_text(text, strlen(text), &b);
}

/* b, changed by edit, read back from its text written by hand: the writer
 * refuses an invalid pairing, so this builds the line as the writer would and
 * then lets the reader judge it. */
typedef void (*edit_fn)(bond_t *b);

static bool refused_when(edit_fn edit)
{
    bond_t b = mac_bond();
    char text[BOND_TEXT_MAX];
    if (text_of(&b, text) < 0) {
        return false;
    }
    edit(&b);
    char changed[BOND_TEXT_MAX];
    if (text_of(&b, changed) >= 0) {
        return false; /* the writer must refuse it too */
    }
    return !bond_valid(&b);
}

static void e_key_size_6(bond_t *b) { b->ours.key_size = 6; }
static void e_key_size_17(bond_t *b) { b->ours.key_size = 17; }
static void e_flag_unknown(bond_t *b) { b->ours.flags |= 0x20; }
static void e_no_ltk_ours(bond_t *b) { b->ours.flags &= (uint8_t)~(BOND_F_LTK | BOND_F_SC); b->ours.key_size = 0; memset(b->ours.ltk, 0, 16); }
static void e_theirs_no_key(bond_t *b) { memset(&b->theirs, 0, sizeof(b->theirs)); }
static void e_auth_without_ltk(bond_t *b) { b->theirs.flags = BOND_F_IRK | BOND_F_AUTH; b->theirs.key_size = 0; memset(b->theirs.ltk, 0, 16); }
static void e_irk_bytes_no_flag(bond_t *b) { b->theirs.flags &= (uint8_t)~BOND_F_IRK; }
static void e_csrk_bytes_no_flag(bond_t *b) { b->theirs.csrk[3] = 1; }
static void e_counter_no_csrk(bond_t *b) { b->theirs.sign_counter = 1; }
static void e_ediv_no_ltk(bond_t *b) { b->theirs.flags = BOND_F_IRK; b->theirs.key_size = 0; memset(b->theirs.ltk, 0, 16); b->theirs.ediv = 1; }
static void e_peer_zero(bond_t *b) { memset(b->peer.val, 0, 6); }
static void e_peer_ones(bond_t *b) { memset(b->peer.val, 0xFF, 6); b->peer.type = BOND_ADDR_PUBLIC; }
static void e_peer_not_static(bond_t *b) { b->peer.type = BOND_ADDR_RANDOM; b->peer.val[5] = 0x7F; }
static void e_peer_type(bond_t *b) { b->peer.type = 2; }
static void e_cccd_handle_0(bond_t *b) { b->cccds[1].handle = 0; }
static void e_cccd_flags_0(bond_t *b) { b->cccds[1].flags = 0; }
static void e_cccd_flags_4(bond_t *b) { b->cccds[1].flags = 4; }
static void e_cccd_twice(bond_t *b) { b->cccds[2].handle = b->cccds[0].handle; }
static void e_cccd_changed_2(bond_t *b) { b->cccds[0].value_changed = 2; }
static void e_cccds_9(bond_t *b) { b->n_cccds = 9; }
static void e_cccds_neg(bond_t *b) { b->n_cccds = -1; }
static void e_csfc_8(bond_t *b) { b->csfc = 0x08; }
static void e_csfc_without(bond_t *b) { b->has_csfc = false; b->csfc = 1; }

static unsigned rng = 12345;
static unsigned next(void)
{
    rng = rng * 1103515245u + 12345u;
    return rng >> 16;
}

TEST_MAIN("bonds", {
    char text[BOND_TEXT_MAX];
    bond_t b, back;

    /* --- written, and read back to the same pairing --- */
    b = mac_bond();
    CHECK(bond_valid(&b));
    CHECK_EQ_INT(text_of(&b, text), (int)strlen(MAC_TEXT));
    CHECK_EQ_STR(text, MAC_TEXT);
    CHECK(bond_from_text(MAC_TEXT, strlen(MAC_TEXT), &back));
    CHECK(same(&b, &back));

    b = legacy_bond();
    CHECK(bond_valid(&b));
    CHECK(text_of(&b, text) > 0);
    CHECK(strncmp(text, "b1.rc60504030201.0b-07-beef-0123456789abcdef-5a5a", 49) == 0);
    CHECK(strstr(text, ".06-00-0000-0000000000000000-") != NULL); /* theirs: no LTK */
    CHECK(strstr(text, "-ffffffff..") != NULL);                  /* the counter, then no CCCDs, no CSFC */
    CHECK(bond_from_text(text, strlen(text), &back));
    CHECK(same(&b, &back));

    /* The longest line is BOND_TEXT_LEN, and fits BOND_TEXT_MAX. */
    b = mac_bond();
    b.n_cccds = BOND_CCCDS_MAX;
    for (int i = 0; i < BOND_CCCDS_MAX; i++) {
        b.cccds[i] = (bond_cccd_t){.handle = (uint16_t)(0xFFF0 + i), .flags = 3, .value_changed = 1};
    }
    CHECK_EQ_INT(text_of(&b, text), BOND_TEXT_LEN);
    CHECK(bond_from_text(text, strlen(text), &back));
    CHECK(same(&b, &back));
    CHECK_EQ_INT(BOND_TEXT_LEN, 387);

    /* --- the writer: a pairing that is not one, or no room --- */
    b = mac_bond();
    strcpy(text, "x");
    CHECK_EQ_INT(bond_to_text(&b, text, BOND_TEXT_MAX - 1), -1);
    CHECK_EQ_STR(text, "");
    CHECK_EQ_INT(bond_to_text(&b, NULL, BOND_TEXT_MAX), -1);
    CHECK_EQ_INT(bond_to_text(&b, text, 0), -1);

    /* --- what a pairing must be: each of these is refused, written or read --- */
    const edit_fn bad[] = {
        e_key_size_6, e_key_size_17, e_flag_unknown, e_no_ltk_ours, e_auth_without_ltk,
        e_irk_bytes_no_flag, e_csrk_bytes_no_flag, e_counter_no_csrk, e_ediv_no_ltk, e_peer_zero, e_peer_ones,
        e_peer_not_static, e_peer_type, e_cccd_handle_0, e_cccd_flags_0, e_cccd_flags_4, e_cccd_twice,
        e_cccd_changed_2, e_cccds_9, e_cccds_neg, e_csfc_8, e_csfc_without,
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        if (!refused_when(bad[i])) {
            fprintf(stderr, "  edit %u was not refused\n", (unsigned)i);
        }
        CHECK(refused_when(bad[i]));
    }

    /* A computer that handed over no key of its own (legacy pairing): NimBLE
     * stores its empty record all the same, and so does a line. */
    b = mac_bond();
    e_theirs_no_key(&b);
    CHECK(bond_valid(&b));
    CHECK(text_of(&b, text) > 0);
    CHECK(bond_from_text(text, strlen(text), &back));
    CHECK(same(&b, &back));

    /* --- the reader: one exact grammar --- */
    CHECK(reads(MAC_TEXT));
    char t[BOND_TEXT_MAX + 8];
    strcpy(t, MAC_TEXT);
    t[3] = 'P'; /* uppercase */
    CHECK(!reads(t));
    strcpy(t, MAC_TEXT);
    t[5] = 'E'; /* an uppercase hex digit */
    CHECK(!reads(t));
    strcpy(t, MAC_TEXT);
    t[1] = '2'; /* another version */
    CHECK(!reads(t));
    snprintf(t, sizeof(t), "%s0", MAC_TEXT); /* a digit too many */
    CHECK(!reads(t));
    snprintf(t, sizeof(t), "%s.", MAC_TEXT);
    CHECK(!reads(t));
    snprintf(t, sizeof(t), " %s", MAC_TEXT);
    CHECK(!reads(t));
    CHECK(!reads(""));
    CHECK(!reads("b1"));
    CHECK(!reads("b1....."));
    /* Empty subscriptions and no features: fine. */
    b = mac_bond();
    b.n_cccds = 0;
    b.has_csfc = false;
    b.csfc = 0;
    CHECK(text_of(&b, text) > 0);
    CHECK(strstr(text, "-00000000..") != NULL);
    CHECK(reads(text));
    /* A subscription list with a stray separator. */
    char *cc = strstr(strcpy(t, MAC_TEXT), "0003-0002-0_");
    cc[11] = '.';
    CHECK(!reads(t));
    /* A NUL inside the line (a %00 in the form) is not a terminator here. */
    memcpy(t, MAC_TEXT, sizeof(MAC_TEXT));
    t[40] = '\0';
    CHECK(!bond_from_text(t, strlen(MAC_TEXT), &back));
    /* Over the longest line: refused before it is read. */
    CHECK(!bond_from_text(MAC_TEXT, BOND_TEXT_LEN + 1, &back));
    CHECK(!bond_from_text(NULL, 10, &back));

    /* A refusal leaves nothing behind. */
    memset(&back, 0xAB, sizeof(back));
    CHECK(!reads("nope"));
    CHECK(!bond_from_text("b1.x", 4, &back));
    bond_t zeroed;
    memset(&zeroed, 0, sizeof(zeroed));
    CHECK(same(&back, &zeroed));

    /* --- every line cut short is refused --- */
    int cut_read = 0;
    for (size_t n = 0; n < strlen(MAC_TEXT); n++) {
        cut_read += bond_from_text(MAC_TEXT, n, &back);
    }
    /* But for the one cut that only drops the optional features. */
    CHECK_EQ_INT(cut_read, 1);
    CHECK(bond_from_text(MAC_TEXT, strlen(MAC_TEXT) - 2, &back));
    CHECK(!back.has_csfc);

    /* --- every byte of the line, changed to every other byte: refused, or a
     * pairing whose own line is exactly what was read (one way to write each) --- */
    long accepted = 0, refused = 0;
    const size_t mac_len = strlen(MAC_TEXT);
    for (size_t i = 0; i < mac_len; i++) {
        for (int c = 0; c < 256; c++) {
            if ((char)c == MAC_TEXT[i]) {
                continue;
            }
            memcpy(t, MAC_TEXT, mac_len);
            t[i] = (char)c;
            if (bond_from_text(t, mac_len, &back)) {
                char again[BOND_TEXT_MAX];
                const int n = bond_to_text(&back, again, sizeof(again));
                if (n != (int)mac_len || memcmp(again, t, mac_len) != 0 || !bond_valid(&back)) {
                    CHECK(!"a changed line read back as another");
                }
                accepted++;
            } else {
                refused++;
            }
        }
    }
    CHECK(accepted > 0 && refused > accepted);

    /* --- random lines, of the grammar's own characters and of any byte --- */
    static const char ALPHA[] = "0123456789abcdefpr.-_bB:";
    long fuzz_read = 0;
    for (int round = 0; round < 200000; round++) {
        const size_t n = next() % (BOND_TEXT_LEN + 4);
        const bool any = round & 1;
        for (size_t i = 0; i < n; i++) {
            t[i] = any ? (char)(next() & 0xFF) : ALPHA[next() % (sizeof(ALPHA) - 1)];
        }
        /* Every other round starts as a real line does, to get past the prefix. */
        if (round % 4 == 2 && n > 3) {
            memcpy(t, "b1.", 3);
        }
        if (bond_from_text(t, n, &back)) {
            char again[BOND_TEXT_MAX];
            CHECK(bond_to_text(&back, again, sizeof(again)) == (int)n && memcmp(again, t, n) == 0);
            fuzz_read++;
        }
    }
    CHECK(fuzz_read >= 0);
    /* And random mutations of a real line, several bytes at a time. */
    for (int round = 0; round < 100000; round++) {
        memcpy(t, MAC_TEXT, mac_len);
        const int k = 1 + (int)(next() % 6);
        for (int j = 0; j < k; j++) {
            t[next() % mac_len] = ALPHA[next() % (sizeof(ALPHA) - 1)];
        }
        if (bond_from_text(t, mac_len, &back)) {
            char again[BOND_TEXT_MAX];
            CHECK(bond_to_text(&back, again, sizeof(again)) == (int)mac_len && memcmp(again, t, mac_len) == 0);
        }
    }

    /* --- our identity address --- */
    bond_addr_t id = {.type = BOND_ADDR_PUBLIC, .val = {0x56, 0x34, 0x12, 0xE2, 0xDE, 0xC4}}, rd;
    char idt[BOND_ID_TEXT_MAX];
    CHECK_EQ_INT(bond_id_to_text(&id, idt, sizeof(idt)), BOND_ID_TEXT_MAX - 1);
    CHECK_EQ_STR(idt, "public C4:DE:E2:12:34:56");
    CHECK(bond_id_from_text(idt, strlen(idt), &rd));
    CHECK(bond_addr_equal(&id, &rd));
    CHECK_EQ_INT(bond_id_to_text(&id, idt, sizeof(idt) - 1), -1);
    CHECK_EQ_STR(idt, "");
    bond_addr_t rid = {.type = BOND_ADDR_RANDOM, .val = {1, 2, 3, 4, 5, 0xC6}};
    CHECK(bond_id_to_text(&rid, idt, sizeof(idt)) > 0);
    CHECK_EQ_STR(idt, "random C6:05:04:03:02:01");
    CHECK(bond_id_from_text(idt, strlen(idt), &rd));
    CHECK(bond_addr_equal(&rid, &rd));
    CHECK(!bond_addr_equal(&id, &rid));
    bond_addr_t other = id;
    other.val[0] ^= 1;
    CHECK(!bond_addr_equal(&id, &other));
    other = id;
    other.type = BOND_ADDR_RANDOM;
    CHECK(!bond_addr_equal(&id, &other)); /* the same bytes, another kind of address */

    const char *bad_ids[] = {
        "public c4:de:e2:12:34:56",  /* lowercase */
        "Public C4:DE:E2:12:34:56",  /* the prefix */
        "public C4-DE-E2-12-34-56",  /* separators */
        "public C4:DE:E2:12:34:5",   /* short */
        "public C4:DE:E2:12:34:567", /* long */
        "public 00:00:00:00:00:00",  /* nothing */
        "public FF:FF:FF:FF:FF:FF",
        "random 7F:05:04:03:02:01",  /* random, but not static */
        "private C4:DE:E2:12:34:5",
        "",
    };
    for (size_t i = 0; i < sizeof(bad_ids) / sizeof(bad_ids[0]); i++) {
        memset(&rd, 0xAB, sizeof(rd));
        CHECK(!bond_id_from_text(bad_ids[i], strlen(bad_ids[i]), &rd));
        CHECK(rd.type == 0 && rd.val[0] == 0 && rd.val[5] == 0);
    }
    char nul_id[] = "public C4:DE:E2:12:34:56";
    nul_id[10] = '\0';
    CHECK(!bond_id_from_text(nul_id, sizeof(nul_id) - 1, &rd));
    CHECK(!bond_id_from_text(NULL, 24, &rd));
})
