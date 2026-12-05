/* What the device types, frozen: for every layout and a fixed multilingual
 * corpus, the exact stream of keyboard reports a transcript becomes, hashed,
 * against golden numbers taken at 30eeb1f. Nothing in the performance work
 * (PERF_REPORT.md) is meant to change what is typed; this is what says so.
 *
 * The path is the device's, step for step:
 *   stt_client.c   textnorm_clean() into a STT_TRANSCRIPT_CAP buffer (an
 *                  empty result is "No speech detected": nothing typed)
 *   hid_kbd.c      hid_kbd_type() copies it into a TYPE_CAP buffer, then
 *                  type_out(): utf8_next() per codepoint, typeplan_char(),
 *                  a skipped codepoint types nothing, and a trailing space
 *                  (CONFIG_VOCAKEY_TRAILING_SPACE, on by default)
 * Change one of those and mirror it here.
 *
 * Integers only (FNV-1a over the (modifier, key) bytes of every report), so
 * the numbers are the same on every host.
 *
 *   ./test_typesnap --print     the table below, from the code as it is now:
 *                               only after a change that is MEANT to change
 *                               what is typed, and say so in the commit */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "core/keymap.h"
#include "core/textnorm.h"
#include "core/typeplan.h"
#include "test_util.h"

/* stt_client.h: AUDIO_MAX_SECONDS * 32; hid_kbd.c's TYPE_CAP is the same. */
#define TRANSCRIPT_CAP (120 * 32)

/* Transcripts as the server's JSON decodes to, before the device tidies
 * them. Every layout gets every one: on most of them, much of a line is
 * de-accented or skipped, which is part of what is frozen. */
static const char *const CORPUS[] = {
    /* 0 plain English */
    "The quick brown fox jumps over the lazy dog, and then it naps in the sun.",
    /* 1 ASCII punctuation, every printable symbol */
    "Hello, world! (Yes?) [no] {maybe} \"quoted\" 'single' a-b_c=d+e; f:g / h\\ i | j ~ k ` l @ m # n $ o % p ^ q & "
    "r * s < t > u.",
    /* 2 digits */
    "0123456789 3.14 1,000,000 50% #42 $9.99 12:30 -7 +8",
    /* 3 whitespace, newlines, tabs: trimmed and collapsed, never Enter */
    "  \n\tline one\nline two\r\n\tline three  \n",
    /* 4 Latin-1 letters */
    "\xc3\xa0\xc3\xa1\xc3\xa2\xc3\xa3\xc3\xa4\xc3\xa5\xc3\xa6\xc3\xa7\xc3\xa8\xc3\xa9\xc3\xaa\xc3\xab\xc3\xac\xc3\xad"
    "\xc3\xae\xc3\xaf\xc3\xb1\xc3\xb2\xc3\xb3\xc3\xb4\xc3\xb5\xc3\xb6\xc3\xb8\xc3\xb9\xc3\xba\xc3\xbb\xc3\xbc\xc3\xbd"
    "\xc3\xbf \xc3\x80\xc3\x81\xc3\x82\xc3\x83\xc3\x84\xc3\x85\xc3\x86\xc3\x87\xc3\x88\xc3\x89\xc3\x8a\xc3\x8b\xc3\x8c"
    "\xc3\x8d\xc3\x8e\xc3\x8f\xc3\x91\xc3\x92\xc3\x93\xc3\x94\xc3\x95\xc3\x96\xc3\x98\xc3\x99\xc3\x9a\xc3\x9b\xc3\x9c"
    "\xc3\x9d \xc3\x9f \xc5\x93 \xc5\x92",
    /* 5 Portuguese: "Não é fácil, mas a ação começa às três horas; você está lá?" */
    "N\xc3\xa3o \xc3\xa9 f\xc3\xa1" "cil, mas a a\xc3\xa7\xc3\xa3o come\xc3\xa7" "a \xc3\xa0s tr\xc3\xaas horas; "
    "voc\xc3\xaa est\xc3\xa1 l\xc3\xa1? and/or",
    /* 6 Spanish: "¿Qué tal? ¡Mañana! El niño pequeño comió piña." */
    "\xc2\xbfQu\xc3\xa9 tal? \xc2\xa1Ma\xc3\xb1" "ana! El ni\xc3\xb1o peque\xc3\xb1o comi\xc3\xb3 pi\xc3\xb1" "a.",
    /* 7 French: "Où est la forêt ? L'élève a reçu « ça » — très bien." */
    "O\xc3\xb9 est la for\xc3\xaat ? L'\xc3\xa9l\xc3\xa8ve a re\xc3\xa7u \xc2\xab \xc3\xa7" "a \xc2\xbb \xe2\x80\x94 "
    "tr\xc3\xa8s bien.",
    /* 8 German: "Größe, Übermäßig, Äpfel und Öl: 5 € für ½ Kilo @ Straße {x} [y] \ | ~" */
    "Gr\xc3\xb6\xc3\x9f" "e, \xc3\x9c" "berm\xc3\xa4\xc3\x9fig, \xc3\x84pfel und \xc3\x96l: 5 \xe2\x82\xac f\xc3\xbcr "
    "\xc2\xbd Kilo @ Stra\xc3\x9f" "e {x} [y] \\ | ~",
    /* 9 Italian: "È così perché è già più tardi." */
    "\xc3\x88 cos\xc3\xac perch\xc3\xa9 \xc3\xa8 gi\xc3\xa0 pi\xc3\xb9 tardi.",
    /* 10 Swedish: "Åsa såg två älgar på ön." */
    "\xc3\x85sa s\xc3\xa5g tv\xc3\xa5 \xc3\xa4lgar p\xc3\xa5 \xc3\xb6n.",
    /* 11 Ukrainian: "Привіт, як справи? Ґанок, їжак, єнот. Ще: «так»." */
    "\xd0\x9f\xd1\x80\xd0\xb8\xd0\xb2\xd1\x96\xd1\x82, \xd1\x8f\xd0\xba \xd1\x81\xd0\xbf\xd1\x80\xd0\xb0\xd0\xb2\xd0\xb8? "
    "\xd2\x90\xd0\xb0\xd0\xbd\xd0\xbe\xd0\xba, \xd1\x97\xd0\xb6\xd0\xb0\xd0\xba, \xd1\x94\xd0\xbd\xd0\xbe\xd1\x82. "
    "\xd0\xa9\xd0\xb5: \xc2\xab\xd1\x82\xd0\xb0\xd0\xba\xc2\xbb.",
    /* 12 AltGr and dead-key symbols: € @ # [ ] { } \ | ~ ` ^ ´ ¨ ° § ¤ £ µ ² ³ */
    "\xe2\x82\xac @ # [ ] { } \\ | ~ ` ^ \xc2\xb4 \xc2\xa8 \xc2\xb0 \xc2\xa7 \xc2\xa4 \xc2\xa3 \xc2\xb5 \xc2\xb2 \xc2\xb3",
    /* 13 what no layout types: emoji, CJK, Greek, Arabic, control and malformed bytes, typographic punctuation */
    "emoji \xf0\x9f\x98\x80 CJK \xe6\xbc\xa2\xe5\xad\x97 Greek \xce\xb1\xce\xb2\xce\xb3 arabic "
    "\xd9\x85\xd8\xb1\xd8\xad\xd8\xa8\xd8\xa7 control\x01\x7f bad\xff\xfe end \xe2\x9c\x93 \xe2\x80\x93 "
    "\xe2\x80\xa6 \xe2\x80\x9cquotes\xe2\x80\x9d \xe2\x80\x98single\xe2\x80\x99",
    /* 14 repeats: every one needs its release */
    "aa bb llll book 1000 !! ??",
    /* 15 a paragraph, about the length the typing benchmark types */
    "Dictation should feel instant: you hold the button, say what you mean, and let go. A moment later the words "
    "appear wherever the cursor is, spelled the way you would have typed them yourself, with commas, full stops "
    "and the odd question mark. Nothing else should change when the firmware gets faster.",
    /* 16 nothing to type: an empty answer, and one that is only whitespace */
    "",
    " \n\t ",
};
#define N_CORPUS (sizeof(CORPUS) / sizeof(CORPUS[0]))

typedef struct {
    uint32_t frames; /* reports on the wire */
    uint32_t hash;   /* FNV-1a over (mod, key) of each */
    uint32_t units;  /* what Undo would take back: characters that landed, the space included */
} snap_t;

static void fnv(uint32_t *h, uint8_t byte)
{
    *h ^= byte;
    *h *= 16777619u;
}

/* hid_kbd.c's emit(): one codepoint's reports onto the wire (here: into the
 * hash), or a skip. */
static void emit(const keymap_layout_t *layout, uint32_t cp, snap_t *s, size_t *skipped)
{
    hid_frames_t plan;
    if (typeplan_char(layout, cp, &plan) == KEYMAP_SKIPPED) {
        (*skipped)++;
        return;
    }
    for (uint8_t f = 0; f < plan.n; f++, s->frames++) {
        fnv(&s->hash, plan.frames[f].mod);
        fnv(&s->hash, plan.frames[f].key);
    }
}

static snap_t device_path(const keymap_layout_t *layout, const char *raw)
{
    snap_t s = {0, 2166136261u, 0};

    /* stt_client.c */
    char transcript[TRANSCRIPT_CAP];
    textnorm_clean(raw, strlen(raw), transcript, sizeof(transcript));
    if (transcript[0] == '\0') {
        return s; /* EV_STT_EMPTY */
    }

    /* hid_kbd_type() */
    char text[TRANSCRIPT_CAP];
    snprintf(text, sizeof(text), "%s", transcript);

    /* type_out() */
    const size_t len = strlen(text);
    size_t i = 0, chars = 0, skipped = 0;
    while (i < len) {
        uint32_t cp;
        const size_t used = utf8_next(text + i, len - i, &cp);
        if (used == 0) {
            break;
        }
        i += used;
        chars++;
        emit(layout, cp, &s, &skipped);
    }
    s.units = (uint32_t)(chars - skipped);
    emit(layout, ' ', &s, &skipped); /* CONFIG_VOCAKEY_TRAILING_SPACE */
    s.units++;
    return s;
}

/* Taken with --print at 30eeb1f. One row per layout, in keymap_layouts[]
 * order, one entry per CORPUS line. */
typedef struct {
    const char *layout;
    snap_t snap[N_CORPUS];
} golden_t;

static const golden_t GOLDEN[] = {
#include "typesnap_golden.inc"
};
#define N_GOLDEN (sizeof(GOLDEN) / sizeof(GOLDEN[0]))

static int print_table(void)
{
    printf("/* test_typesnap --print: what every layout types for every CORPUS line in\n"
           " * test_typesnap.c, as {frames, FNV-1a hash, undoable characters}. */\n");
    for (size_t l = 0; l < keymap_layouts_count; l++) {
        printf("{\"%s\", {", keymap_layouts[l]->name);
        for (size_t c = 0; c < N_CORPUS; c++) {
            const snap_t s = device_path(keymap_layouts[l], CORPUS[c]);
            printf("%s{%u, 0x%08xu, %u}", c ? ", " : "", (unsigned)s.frames, (unsigned)s.hash, (unsigned)s.units);
        }
        printf("}},\n");
    }
    return 0;
}

int main(int argc, char **argv)
{
    if (argc > 1 && strcmp(argv[1], "--print") == 0) {
        return print_table();
    }

    /* Every layout has its row, and only those: a layout added or renamed
     * needs its golden numbers, taken on purpose. */
    CHECK_EQ_INT(N_GOLDEN, keymap_layouts_count);
    uint32_t total_frames = 0;
    for (size_t l = 0; l < keymap_layouts_count && l < N_GOLDEN; l++) {
        const keymap_layout_t *layout = keymap_layouts[l];
        CHECK_EQ_STR(GOLDEN[l].layout, layout->name);
        for (size_t c = 0; c < N_CORPUS; c++) {
            const snap_t got = device_path(layout, CORPUS[c]), want = GOLDEN[l].snap[c];
            CHECK_EQ_INT(got.frames, want.frames);
            CHECK_EQ_INT(got.hash, want.hash);
            CHECK_EQ_INT(got.units, want.units);
            if (got.frames != want.frames || got.hash != want.hash || got.units != want.units) {
                fprintf(stderr, "    layout %s, corpus line %zu now types differently\n", layout->name, c);
            }
            total_frames += got.frames;
        }
    }

    /* The corpus reaches what matters: the empty lines type nothing, and
     * every layout types the plain English line in full. */
    for (size_t l = 0; l < keymap_layouts_count; l++) {
        CHECK_EQ_INT(device_path(keymap_layouts[l], CORPUS[16]).frames, 0);
        CHECK_EQ_INT(device_path(keymap_layouts[l], CORPUS[17]).frames, 0);
    }
    CHECK(device_path(&keymap_us, CORPUS[0]).units == strlen(CORPUS[0]) + 1);

    if (tests_failed == 0) {
        printf("PASS %-14s %3d checks (%u reports over %zu layouts x %zu lines)\n", "typesnap", tests_run,
               (unsigned)total_frames, keymap_layouts_count, N_CORPUS);
        return 0;
    }
    printf("FAIL %-14s %d/%d checks failed\n", "typesnap", tests_failed, tests_run);
    return 1;
}
