# On the Beat — host build (Linux/WSL gcc) and QNX cross-build (qcc).
#
#   make test        unit tests on the host
#   make eval        detector vs all MIT-BIH annotations (needs ml/data/bin, see README)
#   make eval-ds1    ... on the DS1 tuning set; make eval-ds2 on the held-out DS2 set
#   make posix       otb_sync, the POSIX timing benchmark (same source builds on QNX)
#   make posix-qnx   otb_sync/otb_live cross-built for QNX 8.0 x86_64 into build/qnx-x86_64
#   make qnx         QNX 8.0 binaries for x86_64 and aarch64le (needs the SDP env sourced)
#   make verify      CBMC proofs of the shock-decision logic (needs cbmc: sudo apt install cbmc)
#   make mutate      check that deliberate bugs make those proofs fail

CC      ?= gcc
CFLAGS  ?= -std=c11 -O2 -Wall -Wextra -Wshadow -Wconversion -Wno-sign-conversion -g
BUILD   := build
CORE    := core/ring.c core/rdetect.c core/alarms.c core/sync.c core/histogram.c core/otbfile.c \
           core/cnn.c
TESTS   := $(wildcard tests/test_*.c)
TBINS   := $(patsubst tests/%.c,$(BUILD)/%,$(TESTS))
BINDIR  := ml/data/bin
RECORDS := $(sort $(basename $(notdir $(wildcard $(BINDIR)/*.ecg))))
# de Chazal et al. (2004) inter-patient split; paced records 102 104 107 217 are in neither.
DS1     := 101 106 108 109 112 114 115 116 118 119 122 124 201 203 205 207 208 209 215 220 223 230
DS2     := 100 103 105 111 113 117 121 123 200 202 210 212 213 214 219 221 222 228 231 232 233 234

.PHONY: all test eval eval-ds1 eval-ds2 posix posix-qnx qnx verify mutate clean

all: test

$(BUILD):
	mkdir -p $(BUILD)

$(BUILD)/test_%: tests/test_%.c $(CORE) tests/check.h | $(BUILD)
	$(CC) $(CFLAGS) -o $@ $< $(CORE) -lm

test: $(TBINS)
	@set -e; for t in $(TBINS); do ./$$t; done; echo "ALL TESTS PASSED"

$(BUILD)/eval_detector: tests/eval_detector.c $(CORE) | $(BUILD)
	$(CC) $(CFLAGS) -o $@ $< $(CORE) -lm

eval: $(BUILD)/eval_detector
	./$(BUILD)/eval_detector $(BINDIR) $(RECORDS)

eval-ds1: $(BUILD)/eval_detector
	./$(BUILD)/eval_detector $(BINDIR) $(DS1)

eval-ds2: $(BUILD)/eval_detector
	./$(BUILD)/eval_detector $(BINDIR) $(DS2)

posix: | $(BUILD)
	$(MAKE) -C targets/posix

# Same source as `make posix`. QNX has pthreads in libc, so no -lpthread.
posix-qnx:
	@command -v qcc >/dev/null || { echo "qcc not found: run 'source ~/qnx800/qnxsdp-env.sh' first"; exit 1; }
	$(MAKE) -C targets/posix CC=qcc CFLAGS_ARCH=-Vgcc_ntox86_64 LDLIBS= BUILD=../../build/qnx-x86_64

qnx:
	@command -v qcc >/dev/null || { echo "qcc not found: run 'source ~/qnx800/qnxsdp-env.sh' first"; exit 1; }
	$(MAKE) -C targets/qnx

# Formal proofs (docs/VERIFICATION.md). CBMC=/path/to/cbmc if it is not on PATH.
verify:
	bash verify/prove.sh

mutate:
	bash verify/mutate.sh

clean:
	rm -rf $(BUILD)
