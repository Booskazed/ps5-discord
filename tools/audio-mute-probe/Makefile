# Standalone HDMI-mute probe (sceAudioOutSetAllMute). Builds only; never deploys.
PS5_PAYLOAD_SDK ?= ../../.deps/ps5-payload-sdk
SDK := $(abspath $(PS5_PAYLOAD_SDK))
export LLVM_CONFIG ?= $(or $(shell command -v llvm-config),$(abspath ../llvm-config))
PS5_CC := $(SDK)/bin/prospero-clang

.PHONY: all clean
all: mute-probe.elf unmute.elf

mute-probe.elf: mute_probe.c
	@echo "  CC    $@"
	@PS5_PAYLOAD_SDK=$(SDK) $(PS5_CC) -std=gnu11 -Wall -Wextra -Werror -O2 -o $@ $< -lSceAudioOut

unmute.elf: mute_probe.c
	@echo "  CC    $@"
	@PS5_PAYLOAD_SDK=$(SDK) $(PS5_CC) -std=gnu11 -Wall -Wextra -Werror -O2 -DUNMUTE_ONLY -o $@ $< -lSceAudioOut

clean:
	rm -f mute-probe.elf unmute.elf
