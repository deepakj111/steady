# Steady - QNX 8.0 build. Needs the QNX SDP 8.0 environment:
#   source ~/qnx800/qnxsdp-env.sh
#   make -C qnx                     # x86_64 (QEMU target, default)
#   make -C qnx ARCH=aarch64le      # e.g. Raspberry Pi 4 / 5
#
# Output: build/qnx-$(ARCH)/bin/{imu-sim,servo-sim,steady-ctl,steady-ai,
#                                steady-guard,steady-tap,steady-cmd,steady-hog,
#                                wake (the codelab's client, also used by the tests)}
#
# SPDX-License-Identifier: Apache-2.0

ARCH    ?= x86_64
QCC     ?= qcc
VARIANT := gcc_nto$(ARCH)
ROOT    := ..
OUT     := $(ROOT)/build/qnx-$(ARCH)
BIN     := $(OUT)/bin

ifneq ($(MAKECMDGOALS),clean)
ifeq ($(shell command -v $(QCC) 2>/dev/null),)
$(error qcc not found: install QNX SDP 8.0, then run "source ~/qnx800/qnxsdp-env.sh" in this shell (docs/qemu-setup.md, step 1))
endif
endif

CFLAGS  := -V$(VARIANT) -std=gnu11 -O2 -g -Wall -Wextra -D_QNX_SOURCE -I$(ROOT)
LDLIBS  := -lm

CORE_SRC := $(addprefix $(ROOT)/core/,filters.c frontend.c wflc.c ai_model.c trust.c \
             actuator.c soup.c clip.c world.c ctl.c telemetry.c)
CORE_OBJ := $(patsubst $(ROOT)/core/%.c,$(OUT)/core/%.o,$(CORE_SRC))
LIB_OBJ  := $(OUT)/lib/steady_qnx.o

PROGS := imu-sim servo-sim steady-ctl steady-ai steady-guard steady-tap steady-cmd steady-hog wake
all: $(addprefix $(BIN)/,$(PROGS))
	@echo "built for QNX 8.0 $(ARCH): $(BIN)"

$(OUT)/core/%.o: $(ROOT)/core/%.c $(wildcard $(ROOT)/core/*.h) $(wildcard $(ROOT)/common/*.h)
	@mkdir -p $(dir $@)
	$(QCC) $(CFLAGS) -c $< -o $@

$(OUT)/lib/%.o: lib/%.c lib/steady_qnx.h $(wildcard $(ROOT)/common/*.h)
	@mkdir -p $(dir $@)
	$(QCC) $(CFLAGS) -c $< -o $@

$(BIN)/imu-sim:      imu-sim/imu_sim.c
$(BIN)/servo-sim:    servo-sim/servo_sim.c
$(BIN)/steady-ctl:   steady-ctl/steady_ctl.c
$(BIN)/steady-ai:    steady-ai/steady_ai.c $(ROOT)/core/model_weights.h
$(BIN)/steady-guard: steady-guard/steady_guard.c
$(BIN)/steady-cmd:   steady-cmd/steady_cmd.c
$(BIN)/steady-hog:   steady-hog/steady_hog.c
$(BIN)/steady-tap:   steady-tap/steady_tap.c
$(BIN)/wake:         $(ROOT)/codelab/wake.c
$(BIN)/steady-tap:   LDLIBS += -lsocket

$(BIN)/%: $(LIB_OBJ) $(CORE_OBJ)
	@mkdir -p $(BIN)
	$(QCC) $(CFLAGS) $(filter %.c,$^) $(LIB_OBJ) $(CORE_OBJ) $(LDLIBS) -o $@

clean:
	rm -rf $(OUT)

.PHONY: all clean
