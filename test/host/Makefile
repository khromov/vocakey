CC      ?= cc
CORE    := ../../components/core
CFLAGS  := -std=c11 -Wall -Wextra -Werror -O1 -g -I$(CORE)/include -I.
SRC     := $(CORE)/wav.c $(CORE)/textnorm.c $(CORE)/keymap.c \
           $(wildcard $(CORE)/keymap_*.c) \
           $(CORE)/multipart.c $(CORE)/sm.c $(CORE)/formdec.c $(CORE)/dnsreply.c $(CORE)/jsonesc.c $(CORE)/typeplan.c $(CORE)/pace.c $(CORE)/undo.c $(CORE)/tonegate.c $(CORE)/cleanup.c $(CORE)/sttresp.c $(CORE)/phrases.c $(CORE)/updreq.c $(CORE)/menukey.c $(CORE)/devname.c $(CORE)/audiopath.c $(CORE)/sleepgate.c $(CORE)/resetwhy.c $(CORE)/sttprof.c $(CORE)/vkserver.c $(CORE)/seed.c $(CORE)/sttfmt.c
TESTS   := test_wav test_textnorm test_keymap test_multipart test_sm test_formdec test_dnsreply test_jsonesc test_typeplan test_pace test_undo test_tonegate test_cleanup test_sttresp test_typesnap test_phrases test_updreq test_menukey test_devname test_audiopath test_sleepgate test_resetwhy test_sttprof test_vkserver test_seed test_sttfmt
# The level stage against cleanup_ref.c, a frozen copy of itself (PERF_REPORT.md L6), built from those two files
# alone, twice: with the flags above, and as the device builds cleanup.c (-O2, a*b+c contracted into fused
# multiply-adds). Their own rule below (split cleanup.c into more files and they go there too); `make test` runs
# them with the rest.
EQUIV   := test_cleanup_equiv test_cleanup_equiv_o2
# esphome/micro-flac, the encoder of the device's FLAC (main/flac_upload.cpp), in C++: the firmware build's copy in
# managed_components/, or the version dependencies.lock pins, fetched from the ESP Component Registry once and checked
# by its SHA-256 (micro_flac.py). Its encoder alone, with the device's wrapper; test_flacup and flac_encode link them.
CXX     ?= c++
MICRO_FLAC = $(shell python3 micro_flac.py)
MF_SRC  = $(addprefix $(MICRO_FLAC)/src/,flac_encoder.cpp crc.cpp frame_header.cpp pcm_packing.cpp lpc_analysis.cpp \
            rice_partitions.cpp subframe_coding.cpp) ../../main/flac_upload.cpp
MF_FLAGS = -std=c++14 -O2 -DNDEBUG -I$(MICRO_FLAC)/include -I$(MICRO_FLAC)/src -I../../main
# The owner's dictations, kept by scripts/audio-tap: never committed, and only `make equiv-clips` reads them.
CLIPS   ?= ../../scripts/audio-tap/clips

.PHONY: test interop test-linux clean equiv-clips equiv-mutants

# CI runs on glibc, which hides POSIX extensions under -std=c11 (the flag
# defines __STRICT_ANSI__) that Apple's libm exposes regardless. Run this
# before pushing if you touched host code: same compiler, same libc as the
# workflow. M_PI got through a green Mac build once already.
test-linux:
	@docker run --rm -u "$$(id -u):$$(id -g)" -e HOME=/tmp \
	  -v "$$(cd ../.. && pwd):/w" -w /w espressif/idf:v6.1.1 \
	  bash -lc 'make -C test/host clean && make -C test/host test'

test: $(TESTS) $(EQUIV) test_flacup gen_fixtures flac_encode
	@fail=0; for t in $(TESTS) $(EQUIV) test_flacup; do ./$$t || fail=1; done; \
	 python3 interop.py || fail=1; \
	 python3 vkkey.py || fail=1; \
	 if [ $$fail -eq 0 ]; then echo "--- all host tests passed ---"; \
	 else echo "--- HOST TESTS FAILED ---"; fi; exit $$fail

# Judged by parsers that did not write the bytes: python's wave + email, and ffmpeg for FLAC when it is installed.
interop: gen_fixtures flac_encode
	@python3 interop.py

gen_fixtures: gen_fixtures.c $(SRC)
	@$(CC) $(CFLAGS) -o $@ $< $(SRC) -lm

# The device's FLAC (main/flac_upload.cpp) decoded by a decoder written from the RFC
test_flacup: test_flacup.c test_util.h ../../main/flac_upload.cpp ../../main/flac_upload.h
	@$(CC) $(CFLAGS) -I../../main -c -o $@.o $<
	@$(CXX) $(MF_FLAGS) -o $@ $@.o $(MF_SRC) -lm
	@rm -f $@.o

# A WAV to FLAC as the device encodes its clip: for interop.py and web/scripts/flac-fixtures.ts
flac_encode: flac_encode.c ../../main/flac_upload.cpp ../../main/flac_upload.h
	@$(CC) $(CFLAGS) -I../../main -c -o $@.o $<
	@$(CXX) $(MF_FLAGS) -o $@ $@.o $(MF_SRC)
	@rm -f $@.o

$(TESTS): %: %.c $(SRC) test_util.h
	@$(CC) $(CFLAGS) -o $@ $< $(SRC) -lm

# The golden numbers (./test_typesnap --print)
test_typesnap: typesnap_golden.inc

test_cleanup_equiv: test_cleanup_equiv.c cleanup_ref.c $(CORE)/cleanup.c test_util.h
	@$(CC) $(CFLAGS) -o $@ test_cleanup_equiv.c cleanup_ref.c $(CORE)/cleanup.c -lm

test_cleanup_equiv_o2: test_cleanup_equiv.c cleanup_ref.c $(CORE)/cleanup.c test_util.h
	@$(CC) $(CFLAGS) -O2 -ffp-contract=fast -DEQUIV_AS_DEVICE -o $@ test_cleanup_equiv.c cleanup_ref.c $(CORE)/cleanup.c -lm

# Opt-in, local only: the same check on every clip in $(CLIPS), at +0/+6/+12 dB, 30 tail cuts each, and all of them
# end to end. Prints counts only.
equiv-clips: $(EQUIV)
	@if ls $(CLIPS)/*.wav >/dev/null 2>&1; then \
	   ./test_cleanup_equiv $(CLIPS)/*.wav && ./test_cleanup_equiv_o2 $(CLIPS)/*.wav; \
	 else echo "no clips in $(CLIPS): nothing to check"; fi

# Opt-in: mistakes a streamed level stage could make, each in a copy of cleanup.c that test_cleanup_equiv must fail
# (about 20 s).
equiv-mutants:
	@sh equiv_mutants.sh

clean:
	rm -f $(TESTS) $(EQUIV) test_flacup gen_fixtures flac_encode
