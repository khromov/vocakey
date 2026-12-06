#!/bin/sh
# Mistakes a streamed level stage could make (PERF_REPORT.md L7), each put into a copy of cleanup.c: each copy must
# fail test_cleanup_equiv, or the test would let that mistake through. `make equiv-mutants`; builds in a temporary
# directory and leaves nothing behind.
set -u
CC=${CC:-cc}
CORE=../../components/core
tmp=$(mktemp -d) || exit 2
trap 'rm -rf "$tmp"' EXIT
missed=0

mutant() { # description, sed expression
    sed "$2" "$CORE/cleanup.c" > "$tmp/cleanup.c"
    if cmp -s "$tmp/cleanup.c" "$CORE/cleanup.c"; then
        echo "FAIL mutant no longer applies (cleanup.c changed?): $1"
        missed=1
        return
    fi
    if ! $CC -std=c11 -O1 -I"$CORE/include" -I. -o "$tmp/equiv" test_cleanup_equiv.c cleanup_ref.c \
        "$tmp/cleanup.c" -lm 2>"$tmp/cc.log"; then
        echo "FAIL mutant does not compile: $1"
        cat "$tmp/cc.log"
        missed=1
    elif "$tmp/equiv" >/dev/null 2>&1; then
        echo "FAIL not caught: $1"
        missed=1
    else
        echo "     caught: $1"
    fi
}

mutant "the frames after the clip's end counted" \
    's/cleanup_frames(n, s->rate)/cleanup_frames(s->fed, s->rate)/'
mutant "each run starts a frame's sum again" \
    's/float sum           = s->sum,/float sum = 0.0f,/'
mutant "the high-pass starts again on each run" \
    's/biquad_t q          = s->q;/biquad_t q = highpass(s->p.highpass_hz, s->rate);/'
mutant "a frame ends where a run ends" \
    's/const size_t m = s->frame == 0 || s->frame - in_frame > k ? k : s->frame - in_frame;/const size_t m = k;/'
mutant "the peak of everything fed, cut or not" \
    's/if (n >= s->fed) {/if (1) {/'
mutant "the peak takes one sample past the clip's end" \
    's/: 0; i < n; i++) {/: 0; i <= n; i++) {/'
mutant "the samples recent lets go never settle" \
    's/settled       = \*slot > settled ? \*slot : settled;//'
mutant "recent keeps each sample one place off" \
    's/recent\[(at + i) \& (CLEANUP_RECENT - 1)\]/recent[(at + i + 1) \& (CLEANUP_RECENT - 1)]/'

[ $missed -eq 0 ] && echo "PASS every mutant of the stream caught" && exit 0
exit 1
