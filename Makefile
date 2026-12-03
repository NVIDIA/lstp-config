# SPDX-FileCopyrightText: Copyright (c) 2026 NVIDIA CORPORATION & AFFILIATES. All rights reserved.
# SPDX-License-Identifier: Apache-2.0
# lstp_config_tool and obmf_config_tool — self-contained static C builds
# (vendored libusb + libyaml)
#
# `make` (all) produces both tools for every architecture whose compiler is available:
#   build/lstp_config_tool_x86_64 / _ARM_32 / _ARM_64
#   build/obmf_config_tool_x86_64 / _ARM_32 / _ARM_64
# Architectures: x86_64 dev host, 32-bit ARM (OpenBMC AST2600 / ARM BMCs), 64-bit ARM
# (AST2700 / Raspberry Pi 64-bit / AArch64).
#
# Single-architecture targets: `make x86|arm|arm64` (LSTP), `make obmf-x86|obmf-arm|obmf-arm64`.
#
# Cross-compilers for ARM targets:
#   sudo apt install gcc-arm-linux-gnueabihf gcc-aarch64-linux-gnu

CFLAGS   ?= -std=c11 -Wall -Wextra -Wpedantic -O2
LDFLAGS  ?= -static

LSTP_DIR := src/lstp
SRCS := main.c lstp_usb.c lstp_config_usb.c lstp_config_compare.c yaml_config.c \
	lstp_wire_str.c lstp_util.c

BUILD_DIR ?= build

TARGET_X86 := $(BUILD_DIR)/lstp_config_tool_x86_64
TARGET_ARM := $(BUILD_DIR)/lstp_config_tool_ARM_32
TARGET_ARM64 := $(BUILD_DIR)/lstp_config_tool_ARM_64

# OpenBMC AST2600 (§6.1): armv7-a hard-float — matches arm-linux-gnueabihf on BMC images
AST2600_ARMHF_CFLAGS := -march=armv7-a -mfpu=vfpv4-d16 -mfloat-abi=hard
# Generic 64-bit ARM Linux baseline for AST2700, Raspberry Pi 64-bit, and other AArch64 systems.
GENERIC_ARM64_CFLAGS := -march=armv8-a

UNAME_M := $(shell uname -m)

CC_X86_CROSS    := x86_64-linux-gnu-gcc
CC_ARMHF_CROSS  := arm-linux-gnueabihf-gcc
CC_ARM64_CROSS  := aarch64-linux-gnu-gcc
HOST_X86_CROSS  := x86_64-linux-gnu
HOST_ARMHF_CROSS := arm-linux-gnueabihf
HOST_ARM64_CROSS := aarch64-linux-gnu

ifeq ($(UNAME_M),x86_64)
CC_X86     := gcc
HOST_X86   :=
CC_ARMHF   := $(CC_ARMHF_CROSS)
HOST_ARMHF := $(HOST_ARMHF_CROSS)
CC_ARM64   := $(CC_ARM64_CROSS)
HOST_ARM64 := $(HOST_ARM64_CROSS)
NATIVE     := x86
else ifeq ($(UNAME_M),aarch64)
CC_ARMHF   := $(CC_ARMHF_CROSS)
HOST_ARMHF := $(HOST_ARMHF_CROSS)
CC_X86     := $(CC_X86_CROSS)
HOST_X86   := $(HOST_X86_CROSS)
CC_ARM64   := $(CC_ARM64_CROSS)
HOST_ARM64 := $(HOST_ARM64_CROSS)
NATIVE     := arm64
else ifneq (,$(filter armv7l armv6l arm,$(UNAME_M)))
CC_ARMHF   := gcc
HOST_ARMHF :=
CC_X86     := $(CC_X86_CROSS)
HOST_X86   := $(HOST_X86_CROSS)
CC_ARM64   := $(CC_ARM64_CROSS)
HOST_ARM64 := $(HOST_ARM64_CROSS)
NATIVE     := armhf
else
CC_X86     := gcc
HOST_X86   :=
CC_ARMHF   := $(CC_ARMHF_CROSS)
HOST_ARMHF := $(HOST_ARMHF_CROSS)
CC_ARM64   := $(CC_ARM64_CROSS)
HOST_ARM64 := $(HOST_ARM64_CROSS)
NATIVE     := x86
endif

VENDOR_SRC   := $(abspath $(BUILD_DIR)/deps/src)
PREFIX_X86   := $(abspath $(BUILD_DIR)/deps/x86)
PREFIX_ARMHF := $(abspath $(BUILD_DIR)/deps/armhf)
PREFIX_ARM64 := $(abspath $(BUILD_DIR)/deps/arm64)

LIBUSB_X86    := $(PREFIX_X86)/lib/libusb-1.0.a
LIBYAML_X86   := $(PREFIX_X86)/lib/libyaml.a
LIBUSB_ARMHF  := $(PREFIX_ARMHF)/lib/libusb-1.0.a
LIBYAML_ARMHF := $(PREFIX_ARMHF)/lib/libyaml.a
LIBUSB_ARM64  := $(PREFIX_ARM64)/lib/libusb-1.0.a
LIBYAML_ARM64 := $(PREFIX_ARM64)/lib/libyaml.a

OBJS_X86   := $(addprefix $(BUILD_DIR)/x86/lstp/,$(SRCS:.c=.o))
OBJS_ARMHF := $(addprefix $(BUILD_DIR)/armhf/lstp/,$(SRCS:.c=.o))
OBJS_ARM64 := $(addprefix $(BUILD_DIR)/arm64/lstp/,$(SRCS:.c=.o))

CFLAGS_X86   := $(CFLAGS) -I$(PREFIX_X86)/include/libusb-1.0 -I$(PREFIX_X86)/include
CFLAGS_ARMHF := $(CFLAGS) $(AST2600_ARMHF_CFLAGS) -I$(PREFIX_ARMHF)/include/libusb-1.0 -I$(PREFIX_ARMHF)/include
CFLAGS_ARM64 := $(CFLAGS) $(GENERIC_ARM64_CFLAGS) -I$(PREFIX_ARM64)/include/libusb-1.0 -I$(PREFIX_ARM64)/include

LDLIBS_X86   := -L$(PREFIX_X86)/lib -lyaml -lusb-1.0 -pthread
LDLIBS_ARMHF := -L$(PREFIX_ARMHF)/lib -lyaml -lusb-1.0 -pthread
LDLIBS_ARM64 := -L$(PREFIX_ARM64)/lib -lyaml -lusb-1.0 -pthread

HAVE_X86_CC   := $(shell command -v $(CC_X86) >/dev/null 2>&1 && echo 1 || echo 0)
HAVE_ARMHF_CC := $(shell command -v $(CC_ARMHF) >/dev/null 2>&1 && echo 1 || echo 0)
HAVE_ARM64_CC := $(shell command -v $(CC_ARM64) >/dev/null 2>&1 && echo 1 || echo 0)

.PHONY: all x86 arm arm64 clean clean-all vendor-deps \
	check-binary-x86 check-binary-arm check-binary-arm64 \
	test test-cli test-yaml test-hw print-build-summary

ALL_PREREQS :=
ifneq ($(HAVE_X86_CC),0)
ALL_PREREQS += x86 obmf-x86
endif
ifneq ($(HAVE_ARMHF_CC),0)
ALL_PREREQS += arm obmf-arm
endif
ifneq ($(HAVE_ARM64_CC),0)
ALL_PREREQS += arm64 obmf-arm64
endif

ifeq ($(ALL_PREREQS),)
all:
	@echo "error: no compiler found — install gcc and/or cross-compilers" >&2
	@exit 1
else
all: $(ALL_PREREQS)
	@$(MAKE) --no-print-directory print-build-summary
endif

print-build-summary:
	@echo ""
	@echo "Built on $(UNAME_M) ($(NATIVE) native):"
	@if [ -f $(TARGET_X86) ]; then echo "  $(TARGET_X86)"; else \
		echo "  skipped $(TARGET_X86) — $(CC_X86) not found"; fi
	@if [ -f $(TARGET_ARM) ]; then echo "  $(TARGET_ARM)"; else \
		echo "  skipped $(TARGET_ARM) — $(CC_ARMHF) not found"; fi
	@if [ -f $(TARGET_ARM64) ]; then echo "  $(TARGET_ARM64)"; else \
		echo "  skipped $(TARGET_ARM64) — $(CC_ARM64) not found"; fi
	@if [ -f $(OBMF_TARGET_X86) ]; then echo "  $(OBMF_TARGET_X86)"; else \
		echo "  skipped $(OBMF_TARGET_X86) — $(CC_X86) not found"; fi
	@if [ -f $(OBMF_TARGET_ARM) ]; then echo "  $(OBMF_TARGET_ARM)"; else \
		echo "  skipped $(OBMF_TARGET_ARM) — $(CC_ARMHF) not found"; fi
	@if [ -f $(OBMF_TARGET_ARM64) ]; then echo "  $(OBMF_TARGET_ARM64)"; else \
		echo "  skipped $(OBMF_TARGET_ARM64) — $(CC_ARM64) not found"; fi
	@echo ""

x86:
ifeq ($(HAVE_X86_CC),0)
	@echo "error: $(CC_X86) not found" >&2
	@exit 1
endif
	@$(MAKE) check-binary-x86

arm:
ifeq ($(HAVE_ARMHF_CC),0)
	@echo "error: $(CC_ARMHF) not found" >&2
	@echo "       sudo apt install gcc-arm-linux-gnueabihf" >&2
	@exit 1
endif
	@$(MAKE) check-binary-arm

arm64:
ifeq ($(HAVE_ARM64_CC),0)
	@echo "error: $(CC_ARM64) not found" >&2
	@echo "       sudo apt install gcc-aarch64-linux-gnu" >&2
	@exit 1
endif
	@$(MAKE) check-binary-arm64

check-binary-x86: $(TARGET_X86)
	@$(call verify_static,$(TARGET_X86))
	@$(call verify_x86_arch,$(TARGET_X86))

check-binary-arm: $(TARGET_ARM)
	@$(call verify_static,$(TARGET_ARM))
	@$(call verify_armhf_arch,$(TARGET_ARM))

check-binary-arm64: $(TARGET_ARM64)
	@$(call verify_static,$(TARGET_ARM64))
	@$(call verify_arm64_arch,$(TARGET_ARM64))

define verify_static
	@file $(1) | grep -q 'statically linked' || { \
		echo "error: $(1) is not statically linked (file(1))"; exit 1; }
	@ldd $(1) 2>&1 | grep -q 'not a dynamic executable' || { \
		echo "error: $(1) still has dynamic library dependencies:"; \
		ldd $(1) 2>&1 || true; exit 1; }
endef

define verify_x86_arch
	@file $(1) | grep -q 'x86-64' || { \
		echo "error: $(1) is not an x86-64 binary"; \
		echo "       $$(file $(1))"; exit 1; }
endef

define verify_armhf_arch
	@file $(1) | grep -q 'ELF 32-bit' || { \
		echo "error: $(1) is not a 32-bit ARM (armhf) binary"; \
		echo "       $$(file $(1))"; exit 1; }
	@file $(1) | grep -q 'ARM' || { \
		echo "error: $(1) is not a 32-bit ARM (armhf) binary"; \
		echo "       $$(file $(1))"; exit 1; }
	@file $(1) | grep -qv 'aarch64' || { \
		echo "error: $(1) looks like aarch64, not armhf"; \
		echo "       $$(file $(1))"; exit 1; }
endef

define verify_arm64_arch
	@file $(1) | grep -q 'ELF 64-bit' || { \
		echo "error: $(1) is not a 64-bit ARM binary"; \
		echo "       $$(file $(1))"; exit 1; }
	@file $(1) | grep -q 'aarch64' || { \
		echo "error: $(1) is not a 64-bit ARM binary"; \
		echo "       $$(file $(1))"; exit 1; }
endef

$(TARGET_X86): $(OBJS_X86) $(LIBUSB_X86) $(LIBYAML_X86)
	@mkdir -p $(@D)
	$(CC_X86) $(CFLAGS_X86) -o $@ $(OBJS_X86) $(LDFLAGS) $(LDLIBS_X86)

$(TARGET_ARM): $(OBJS_ARMHF) $(LIBUSB_ARMHF) $(LIBYAML_ARMHF)
	@mkdir -p $(@D)
	$(CC_ARMHF) $(CFLAGS_ARMHF) -o $@ $(OBJS_ARMHF) $(LDFLAGS) $(LDLIBS_ARMHF)

$(TARGET_ARM64): $(OBJS_ARM64) $(LIBUSB_ARM64) $(LIBYAML_ARM64)
	@mkdir -p $(@D)
	$(CC_ARM64) $(CFLAGS_ARM64) -o $@ $(OBJS_ARM64) $(LDFLAGS) $(LDLIBS_ARM64)

$(BUILD_DIR)/x86/lstp/%.o: $(LSTP_DIR)/%.c $(LSTP_DIR)/lstp_config.h $(LIBYAML_X86)
	@mkdir -p $(@D)
	$(CC_X86) $(CFLAGS_X86) -c -o $@ $<

$(BUILD_DIR)/armhf/lstp/%.o: $(LSTP_DIR)/%.c $(LSTP_DIR)/lstp_config.h $(LIBYAML_ARMHF)
	@mkdir -p $(@D)
	$(CC_ARMHF) $(CFLAGS_ARMHF) -c -o $@ $<

$(BUILD_DIR)/arm64/lstp/%.o: $(LSTP_DIR)/%.c $(LSTP_DIR)/lstp_config.h $(LIBYAML_ARM64)
	@mkdir -p $(@D)
	$(CC_ARM64) $(CFLAGS_ARM64) -c -o $@ $<

X86_DEPS_STAMP   := $(PREFIX_X86)/.deps-built.stamp
ARMHF_DEPS_STAMP := $(PREFIX_ARMHF)/.deps-built.stamp
ARM64_DEPS_STAMP := $(PREFIX_ARM64)/.deps-built.stamp

$(X86_DEPS_STAMP):
	@chmod +x lib/build-deps.sh
	@VENDOR_SRC="$(VENDOR_SRC)" VENDOR_PREFIX="$(PREFIX_X86)" CC="$(CC_X86)" VENDOR_HOST="$(HOST_X86)" ./lib/build-deps.sh
	@touch $@

$(ARMHF_DEPS_STAMP):
	@chmod +x lib/build-deps.sh
	@VENDOR_SRC="$(VENDOR_SRC)" VENDOR_PREFIX="$(PREFIX_ARMHF)" CC="$(CC_ARMHF)" VENDOR_HOST="$(HOST_ARMHF)" ./lib/build-deps.sh
	@touch $@

$(ARM64_DEPS_STAMP):
	@chmod +x lib/build-deps.sh
	@VENDOR_SRC="$(VENDOR_SRC)" VENDOR_PREFIX="$(PREFIX_ARM64)" CC="$(CC_ARM64)" VENDOR_HOST="$(HOST_ARM64)" ./lib/build-deps.sh
	@touch $@

$(LIBUSB_X86) $(LIBYAML_X86): $(X86_DEPS_STAMP)
$(LIBUSB_ARMHF) $(LIBYAML_ARMHF): $(ARMHF_DEPS_STAMP)
$(LIBUSB_ARM64) $(LIBYAML_ARM64): $(ARM64_DEPS_STAMP)

vendor-deps: $(X86_DEPS_STAMP) $(ARMHF_DEPS_STAMP) $(ARM64_DEPS_STAMP)

clean:
	rm -rf $(BUILD_DIR)/x86 $(BUILD_DIR)/armhf $(BUILD_DIR)/arm64
	rm -f $(TARGET_X86) $(TARGET_ARM) $(TARGET_ARM64)

clean-all: clean
	rm -rf $(BUILD_DIR)

ifeq ($(NATIVE),x86)
TEST_CHECK := check-binary-x86
else ifeq ($(NATIVE),arm64)
TEST_CHECK := check-binary-arm64
else ifeq ($(HAVE_ARMHF_CC),1)
TEST_CHECK := check-binary-arm
else
TEST_CHECK := check-binary-x86
endif

test: $(TEST_CHECK)
	@chmod +x tests/run_tests.sh tests/helpers/yaml_gpio.py
	@./tests/run_tests.sh

test-cli: $(TEST_CHECK)
	@chmod +x tests/run_tests.sh
	@./tests/run_tests.sh cli

test-yaml: $(TEST_CHECK)
	@chmod +x tests/run_tests.sh
	@./tests/run_tests.sh yaml

test-hw: $(TEST_CHECK)
	@chmod +x tests/run_tests.sh tests/helpers/yaml_gpio.py
	@./tests/run_tests.sh hw

# ---------------------------------------------------------------------------
# OBMF-ICP config tool (src/obmf/): separate binary, also built by `all`.
#   build/obmf_config_tool_x86_64 / _ARM_32 / _ARM_64
# Reuses the toolchain, vendored libusb/libyaml and verify_* checks above.
# ---------------------------------------------------------------------------

OBMF_DIR  := src/obmf
OBMF_SRCS := main.c obmf_wire_str.c obmf_util.c obmf_yaml_config.c obmf_config_compare.c obmf_usb.c obmf_config_usb.c
OBMF_HDRS := $(OBMF_DIR)/obmf_config.h

OBMF_TARGET_X86   := $(BUILD_DIR)/obmf_config_tool_x86_64
OBMF_TARGET_ARM   := $(BUILD_DIR)/obmf_config_tool_ARM_32
OBMF_TARGET_ARM64 := $(BUILD_DIR)/obmf_config_tool_ARM_64

OBMF_OBJS_X86   := $(addprefix $(BUILD_DIR)/x86/obmf/,$(OBMF_SRCS:.c=.o))
OBMF_OBJS_ARMHF := $(addprefix $(BUILD_DIR)/armhf/obmf/,$(OBMF_SRCS:.c=.o))
OBMF_OBJS_ARM64 := $(addprefix $(BUILD_DIR)/arm64/obmf/,$(OBMF_SRCS:.c=.o))

.PHONY: obmf-x86 obmf-arm obmf-arm64 clean-obmf \
	check-obmf-binary-x86 check-obmf-binary-arm check-obmf-binary-arm64

obmf-x86:
ifeq ($(HAVE_X86_CC),0)
	@echo "error: $(CC_X86) not found" >&2
	@exit 1
endif
	@$(MAKE) check-obmf-binary-x86

obmf-arm:
ifeq ($(HAVE_ARMHF_CC),0)
	@echo "error: $(CC_ARMHF) not found" >&2
	@echo "       sudo apt install gcc-arm-linux-gnueabihf" >&2
	@exit 1
endif
	@$(MAKE) check-obmf-binary-arm

obmf-arm64:
ifeq ($(HAVE_ARM64_CC),0)
	@echo "error: $(CC_ARM64) not found" >&2
	@echo "       sudo apt install gcc-aarch64-linux-gnu" >&2
	@exit 1
endif
	@$(MAKE) check-obmf-binary-arm64

check-obmf-binary-x86: $(OBMF_TARGET_X86)
	@$(call verify_static,$(OBMF_TARGET_X86))
	@$(call verify_x86_arch,$(OBMF_TARGET_X86))

check-obmf-binary-arm: $(OBMF_TARGET_ARM)
	@$(call verify_static,$(OBMF_TARGET_ARM))
	@$(call verify_armhf_arch,$(OBMF_TARGET_ARM))

check-obmf-binary-arm64: $(OBMF_TARGET_ARM64)
	@$(call verify_static,$(OBMF_TARGET_ARM64))
	@$(call verify_arm64_arch,$(OBMF_TARGET_ARM64))

$(OBMF_TARGET_X86): $(OBMF_OBJS_X86) $(LIBUSB_X86) $(LIBYAML_X86)
	@mkdir -p $(@D)
	$(CC_X86) $(CFLAGS_X86) -o $@ $(OBMF_OBJS_X86) $(LDFLAGS) $(LDLIBS_X86)

$(OBMF_TARGET_ARM): $(OBMF_OBJS_ARMHF) $(LIBUSB_ARMHF) $(LIBYAML_ARMHF)
	@mkdir -p $(@D)
	$(CC_ARMHF) $(CFLAGS_ARMHF) -o $@ $(OBMF_OBJS_ARMHF) $(LDFLAGS) $(LDLIBS_ARMHF)

$(OBMF_TARGET_ARM64): $(OBMF_OBJS_ARM64) $(LIBUSB_ARM64) $(LIBYAML_ARM64)
	@mkdir -p $(@D)
	$(CC_ARM64) $(CFLAGS_ARM64) -o $@ $(OBMF_OBJS_ARM64) $(LDFLAGS) $(LDLIBS_ARM64)

# Objects go under build/<arch>/obmf/ (LSTP: build/<arch>/lstp/), so the pattern rules never overlap.
$(BUILD_DIR)/x86/obmf/%.o: $(OBMF_DIR)/%.c $(OBMF_HDRS) $(LIBYAML_X86)
	@mkdir -p $(@D)
	$(CC_X86) $(CFLAGS_X86) -c -o $@ $<

$(BUILD_DIR)/armhf/obmf/%.o: $(OBMF_DIR)/%.c $(OBMF_HDRS) $(LIBYAML_ARMHF)
	@mkdir -p $(@D)
	$(CC_ARMHF) $(CFLAGS_ARMHF) -c -o $@ $<

$(BUILD_DIR)/arm64/obmf/%.o: $(OBMF_DIR)/%.c $(OBMF_HDRS) $(LIBYAML_ARM64)
	@mkdir -p $(@D)
	$(CC_ARM64) $(CFLAGS_ARM64) -c -o $@ $<

# Offline checks only: no USB, no hardware. Runs the native binary.
ifeq ($(NATIVE),arm64)
OBMF_NATIVE_GOAL   := obmf-arm64
OBMF_NATIVE_TARGET := $(OBMF_TARGET_ARM64)
else ifeq ($(NATIVE),armhf)
OBMF_NATIVE_GOAL   := obmf-arm
OBMF_NATIVE_TARGET := $(OBMF_TARGET_ARM)
else
OBMF_NATIVE_GOAL   := obmf-x86
OBMF_NATIVE_TARGET := $(OBMF_TARGET_X86)
endif

clean-obmf:
	rm -f $(OBMF_TARGET_X86) $(OBMF_TARGET_ARM) $(OBMF_TARGET_ARM64)

clean: clean-obmf