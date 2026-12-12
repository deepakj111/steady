# Steady - top-level build.
#
#   make host      portable core, host simulator and tests (gcc, no QNX needed)
#   make test      C unit + closed-loop tests and Python tests
#   make qnx       all QNX 8.0 programs with qcc (source qnxsdp-env.sh first)
#   make clips     synthetic demo clips (committed copies live in clips/)
#   make train     train the AI on synthetic clips and regenerate core/model_weights.h
#   make deploy TARGET=<ip>   copy QNX binaries, clips and scripts to the target
#   make demo-host run the host simulator + dashboard at http://localhost:8080
#
# SPDX-License-Identifier: Apache-2.0

CC      ?= gcc
PYTHON  ?= python3
BUILD   := build/host
CFLAGS  := -std=c11 -O2 -g -Wall -Wextra -Werror -Wshadow -Wno-unused-function \
           -D_POSIX_C_SOURCE=200809L -D_DEFAULT_SOURCE
LDLIBS  := -lm

CORE_SRC := $(wildcard core/*.c)
CORE_OBJ := $(patsubst core/%.c,$(BUILD)/core/%.o,$(CORE_SRC))
CORE_HDR := $(wildcard core/*.h common/*.h)

.PHONY: all host test test-c test-py qnx clips train deploy demo-host clean lint

all: host

host: $(BUILD)/steady-hostsim $(BUILD)/test_core

$(BUILD)/core/%.o: core/%.c $(CORE_HDR)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/libsteadycore.a: $(CORE_OBJ)
	ar rcs $@ $^

$(BUILD)/steady-hostsim: host/sim/steady_hostsim.c $(BUILD)/libsteadycore.a $(CORE_HDR)
	$(CC) $(CFLAGS) $< $(BUILD)/libsteadycore.a $(LDLIBS) -o $@

$(BUILD)/test_core: tests/test_core.c $(BUILD)/libsteadycore.a $(CORE_HDR)
	$(CC) $(CFLAGS) $< $(BUILD)/libsteadycore.a $(LDLIBS) -o $@

test: test-c test-py

test-c: $(BUILD)/test_core
	$(BUILD)/test_core

test-py: host
	$(PYTHON) -m pytest -q tests

qnx:
	$(MAKE) -C qnx

clips:
	$(PYTHON) host/data/synth.py --out clips

train:
	$(PYTHON) host/train/train.py --clips-synthetic --out host/train/out/synthetic
	$(PYTHON) host/train/export_weights.py host/train/out/synthetic/model.json core/model_weights.h

deploy:
	@test -n "$(TARGET)" || (echo "usage: make deploy TARGET=<qnx-ip>"; exit 1)
	sh target/deploy.sh $(TARGET)

demo-host: host
	$(PYTHON) host/bridge/bridge.py --hostsim $(BUILD)/steady-hostsim --clips clips

lint:
	$(PYTHON) -m ruff check host tests

clean:
	rm -rf build
	$(MAKE) -C qnx clean 2>/dev/null || true
