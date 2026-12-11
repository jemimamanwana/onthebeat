# Builds otb_sync (timing benchmark) and otb_live (dashboard event stream) for the host
# (gcc) or, with CC=qcc CFLAGS_ARCH=-Vgcc_ntox86_64, for QNX.
CC      ?= gcc
CFLAGS  ?= -std=c11 -O2 -Wall -Wextra -Wshadow -g
CORE    := ../../core/ring.c ../../core/rdetect.c ../../core/alarms.c ../../core/sync.c \
           ../../core/histogram.c ../../core/otbfile.c
# := not ?=: an environment variable must not redirect the build (it once did, via OUT)
BUILD   := ../../build
LDLIBS  ?= -lpthread

all: $(BUILD)/otb_sync $(BUILD)/otb_live

$(BUILD)/otb_sync: otb_sync.c therapy.c therapy.h $(CORE)
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS_ARCH) $(CFLAGS) -o $@ otb_sync.c therapy.c $(CORE) $(LDLIBS)

$(BUILD)/otb_live: otb_live.c $(CORE) ../../core/cnn.c ../../core/evq.h ../../core/model_weights.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS_ARCH) $(CFLAGS) -o $@ otb_live.c $(CORE) ../../core/cnn.c $(LDLIBS) -lm

.PHONY: all clean
clean:
	rm -f $(BUILD)/otb_sync $(BUILD)/otb_live
