# SPDX-FileCopyrightText: Copyright (c) 2026 NVIDIA CORPORATION & AFFILIATES. All rights reserved.
# SPDX-License-Identifier: Apache-2.0
# lstp_config_tool — self-contained static C build (vendored libusb + libyaml)
#
# `make` produces two deployable outputs (when compilers are available):
#   build/lstp_config_tool_x86 — x86_64 dev host
#   build/lstp_config_tool_ARM — armhf (OpenBMC AST2600 / ARM BMCs; 32-bit compat on aarch64)
#
# Cross-compiler for ARM on x86_64 / aarch64 hosts:
#   sudo apt install gcc-arm-linux-gnueabihf

CFLAGS   ?= -std=c11 -Wall -Wextra -Wpedantic -O2
LDFLAGS  ?= -static

SRCS := main.c lstp_usb.c lstp_config_usb.c lstp_config_compare.c yaml_config.c \
	lstp_wire_str.c lstp_util.c

BUILD_DIR ?= build

TARGET_X86 := $(BUILD_DIR)/lstp_config_tool_x86
TARGET_ARM := $(BUILD_DIR)/lstp_config_tool_ARM

# OpenBMC AST2600 (§6.1): armv7-a hard-float — matches arm-linux-gnueabihf on BMC images
AST2600_ARMHF_CFLAGS := -march=armv7-a -mfpu=vfpv4-d16 -mfloat-abi=hard

UNAME_M := $(shell uname -m)

CC_X86_CROSS   := x86_64-linux-gnu-gcc
CC_ARMHF_CROSS := arm-linux-gnueabihf-gcc
HOST_X86_CROSS := x86_64-linux-gnu
HOST_ARMHF_CROSS := arm-linux-gnueabihf

ifeq ($(UNAME_M),x86_64)
CC_X86     := gcc
HOST_X86   :=
CC_ARMHF   := $(CC_ARMHF_CROSS)
HOST_ARMHF := $(HOST_ARMHF_CROSS)
NATIVE     := x86
else ifeq ($(UNAME_M),aarch64)
CC_ARMHF   := $(CC_ARMHF_CROSS)
HOST_ARMHF := $(HOST_ARMHF_CROSS)
CC_X86     := $(CC_X86_CROSS)
HOST_X86   := $(HOST_X86_CROSS)
NATIVE     := arm64
else ifneq (,$(filter armv7l armv6l arm,$(UNAME_M)))
CC_ARMHF   := gcc
HOST_ARMHF :=
CC_X86     := $(CC_X86_CROSS)
HOST_X86   := $(HOST_X86_CROSS)
NATIVE     := armhf
else
CC_X86     := gcc
HOST_X86   :=
CC_ARMHF   := $(CC_ARMHF_CROSS)
HOST_ARMHF := $(HOST_ARMHF_CROSS)
NATIVE     := x86
endif

VENDOR_SRC   := $(abspath $(BUILD_DIR)/deps/src)
PREFIX_X86   := $(abspath $(BUILD_DIR)/deps/x86)
PREFIX_ARMHF := $(abspath $(BUILD_DIR)/deps/armhf)

LIBUSB_X86    := $(PREFIX_X86)/lib/libusb-1.0.a
LIBYAML_X86   := $(PREFIX_X86)/lib/libyaml.a
LIBUSB_ARMHF  := $(PREFIX_ARMHF)/lib/libusb-1.0.a
LIBYAML_ARMHF := $(PREFIX_ARMHF)/lib/libyaml.a

OBJS_X86   := $(addprefix $(BUILD_DIR)/x86/,$(SRCS:.c=.o))
OBJS_ARMHF := $(addprefix $(BUILD_DIR)/armhf/,$(SRCS:.c=.o))

CFLAGS_X86   := $(CFLAGS) -I$(PREFIX_X86)/include/libusb-1.0 -I$(PREFIX_X86)/include
CFLAGS_ARMHF := $(CFLAGS) $(AST2600_ARMHF_CFLAGS) -I$(PREFIX_ARMHF)/include/libusb-1.0 -I$(PREFIX_ARMHF)/include

LDLIBS_X86   := -L$(PREFIX_X86)/lib -lyaml -lusb-1.0 -pthread
LDLIBS_ARMHF := -L$(PREFIX_ARMHF)/lib -lyaml -lusb-1.0 -pthread

HAVE_X86_CC   := $(shell command -v $(CC_X86) >/dev/null 2>&1 && echo 1 || echo 0)
HAVE_ARMHF_CC := $(shell command -v $(CC_ARMHF) >/dev/null 2>&1 && echo 1 || echo 0)

.PHONY: all x86 arm clean clean-all vendor-deps \
	check-binary-x86 check-binary-arm \
	test test-cli test-yaml test-hw print-build-summary

ALL_PREREQS :=
ifneq ($(HAVE_X86_CC),0)
ALL_PREREQS += x86
endif
ifneq ($(HAVE_ARMHF_CC),0)
ALL_PREREQS += arm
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

check-binary-x86: $(TARGET_X86)
	@$(call verify_static,$(TARGET_X86))
	@$(call verify_x86_arch,$(TARGET_X86))

check-binary-arm: $(TARGET_ARM)
	@$(call verify_static,$(TARGET_ARM))
	@$(call verify_armhf_arch,$(TARGET_ARM))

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

$(TARGET_X86): $(OBJS_X86) $(LIBUSB_X86) $(LIBYAML_X86)
	@mkdir -p $(@D)
	$(CC_X86) $(CFLAGS_X86) -o $@ $(OBJS_X86) $(LDFLAGS) $(LDLIBS_X86)

$(TARGET_ARM): $(OBJS_ARMHF) $(LIBUSB_ARMHF) $(LIBYAML_ARMHF)
	@mkdir -p $(@D)
	$(CC_ARMHF) $(CFLAGS_ARMHF) -o $@ $(OBJS_ARMHF) $(LDFLAGS) $(LDLIBS_ARMHF)

$(BUILD_DIR)/x86/%.o: %.c lstp_config.h $(LIBYAML_X86)
	@mkdir -p $(@D)
	$(CC_X86) $(CFLAGS_X86) -c -o $@ $<

$(BUILD_DIR)/armhf/%.o: %.c lstp_config.h $(LIBYAML_ARMHF)
	@mkdir -p $(@D)
	$(CC_ARMHF) $(CFLAGS_ARMHF) -c -o $@ $<

X86_DEPS_STAMP   := $(PREFIX_X86)/.deps-built.stamp
ARMHF_DEPS_STAMP := $(PREFIX_ARMHF)/.deps-built.stamp

$(X86_DEPS_STAMP):
	@chmod +x lib/build-deps.sh
	@VENDOR_SRC="$(VENDOR_SRC)" VENDOR_PREFIX="$(PREFIX_X86)" CC="$(CC_X86)" VENDOR_HOST="$(HOST_X86)" ./lib/build-deps.sh
	@touch $@

$(ARMHF_DEPS_STAMP):
	@chmod +x lib/build-deps.sh
	@VENDOR_SRC="$(VENDOR_SRC)" VENDOR_PREFIX="$(PREFIX_ARMHF)" CC="$(CC_ARMHF)" VENDOR_HOST="$(HOST_ARMHF)" ./lib/build-deps.sh
	@touch $@

$(LIBUSB_X86) $(LIBYAML_X86): $(X86_DEPS_STAMP)
$(LIBUSB_ARMHF) $(LIBYAML_ARMHF): $(ARMHF_DEPS_STAMP)

vendor-deps: $(X86_DEPS_STAMP) $(ARMHF_DEPS_STAMP)

clean:
	rm -rf $(BUILD_DIR)/x86 $(BUILD_DIR)/armhf
	rm -f $(TARGET_X86) $(TARGET_ARM)

clean-all: clean
	rm -rf $(BUILD_DIR)

ifeq ($(NATIVE),x86)
TEST_CHECK := check-binary-x86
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
