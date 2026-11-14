# Standalone USB audio probe. Builds only; never deploys.
PS5_PAYLOAD_SDK ?= ../../.deps/ps5-payload-sdk
SDK := $(abspath $(PS5_PAYLOAD_SDK))
export LLVM_CONFIG ?= $(or $(shell command -v llvm-config),$(abspath ../llvm-config))
PS5_CC := $(SDK)/bin/prospero-clang
HOST_CC ?= cc

.PHONY: all test clean
all: usb-audio-probe.elf

usb-audio-probe.elf: usb_audio_probe.c uac_desc.h ../../src/uac_desc.h
	@echo "  CC    $@"
	@PS5_PAYLOAD_SDK=$(SDK) $(PS5_CC) -std=gnu11 -Wall -Wextra -Werror -O2 -o $@ $<

uac-desc-test: uac_desc_test.c uac_desc.h ../../src/uac_desc.h ../../src/usb_headset_audio.h
	$(HOST_CC) -std=gnu11 -Wall -Wextra -Werror -O2 -o $@ $<

test: uac-desc-test
	./uac-desc-test

clean:
	rm -f usb-audio-probe.elf uac-desc-test
