# Registry probe (tools/regmgr-probe): build-only; run by hand on the console.
PS5_PAYLOAD_SDK ?= ../../.deps/ps5-payload-sdk
SDK := $(abspath $(PS5_PAYLOAD_SDK))
CC := $(SDK)/bin/prospero-clang

regmgr-probe.elf: probe.c Makefile
	$(CC) -std=gnu11 -Wall -Wextra -Werror -O2 -o $@ probe.c -lkernel_sys -lSceUserService -lSceRegMgr

clean:
	rm -f regmgr-probe.elf
