# Standalone universal-mic-mute read probe (sceShellCoreUtilGetUmmStatus). Builds only; never deploys.
PS5_PAYLOAD_SDK ?= ../../.deps/ps5-payload-sdk
SDK := $(abspath $(PS5_PAYLOAD_SDK))
export LLVM_CONFIG ?= $(or $(shell command -v llvm-config),$(abspath ../llvm-config))
PS5_CC := $(SDK)/bin/prospero-clang

.PHONY: all clean
all: umm-probe.elf

umm-probe.elf: umm_probe.c
	@echo "  CC    $@"
	@PS5_PAYLOAD_SDK=$(SDK) $(PS5_CC) -std=gnu11 -Wall -Wextra -Werror -O2 -o $@ $< -lSceSystemService -lSceUserService

clean:
	rm -f umm-probe.elf
