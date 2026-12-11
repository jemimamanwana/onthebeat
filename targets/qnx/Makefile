# QNX 8.0 processes. Run from the repo root with `make qnx` (SDP environment sourced).
#   make -C targets/qnx                 x86_64 (QEMU) into build/qnx-x86_64
#   make -C targets/qnx ARCH=aarch64le  Raspberry Pi into build/qnx-aarch64le
ARCH    ?= x86_64
CC      := qcc -Vgcc_nto$(ARCH)
CFLAGS  := -std=c11 -O2 -g -Wall -Wextra -Wshadow -Werror -D_QNX_SOURCE
OUT     := ../../build/qnx-$(ARCH)
CORE    := $(addprefix ../../core/,ring.c rdetect.c alarms.c sync.c histogram.c otbfile.c)
COMMON  := common.c $(CORE)
DEPS    := common.h $(wildcard ../../core/*.h)

PROGS   := hello clockperiod ecg_src syncd guardian ai_analyst supervisor vitalsd gateway hog therapyd
BINS    := $(addprefix $(OUT)/,$(PROGS))

all: $(BINS)

$(OUT):
	mkdir -p $@

# standalone tools
$(OUT)/hello $(OUT)/clockperiod: $(OUT)/%: %.c | $(OUT)
	$(CC) $(CFLAGS) -o $@ $<

$(OUT)/ai_analyst $(OUT)/vitalsd: $(OUT)/%: %.c $(COMMON) ../../core/cnn.c ../../core/model_weights.h $(DEPS) | $(OUT)
	$(CC) $(CFLAGS) -o $@ $< $(COMMON) ../../core/cnn.c -lslog2 -lm

$(OUT)/gateway: gateway.c $(COMMON) ../../core/cnn.c $(DEPS) | $(OUT)
	$(CC) $(CFLAGS) -o $@ $< $(COMMON) ../../core/cnn.c -lslog2 -lsocket -lm

$(OUT)/supervisor: supervisor.c netguard.c netguard.h $(COMMON) $(DEPS) | $(OUT)
	$(CC) $(CFLAGS) -o $@ supervisor.c netguard.c $(COMMON) -lslog2 -lsocket

$(OUT)/%: %.c $(COMMON) $(DEPS) | $(OUT)
	$(CC) $(CFLAGS) -o $@ $< $(COMMON) -lslog2

clean:
	rm -f $(BINS)

.PHONY: all clean
