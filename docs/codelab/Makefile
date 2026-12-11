# Codelab programs. Source the SDP environment first:  source ~/qnx800/qnxsdp-env.sh
ARCH   ?= x86_64
CC     := qcc -Vgcc_nto$(ARCH)
CFLAGS := -std=c11 -O2 -Wall -Wextra -Werror -D_QNX_SOURCE
OUT    := ../../build/codelab-$(ARCH)
PROGS  := step1_pulse step2_shm step3_resmgr step4_supervisor step5_inherit

all: $(addprefix $(OUT)/,$(PROGS))

$(OUT)/%: %.c
	@mkdir -p $(OUT)
	$(CC) $(CFLAGS) -o $@ $<

clean:
	rm -rf $(OUT)
.PHONY: all clean
