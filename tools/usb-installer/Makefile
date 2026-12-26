# Standalone USB installer; never deploys.
PS5_PAYLOAD_SDK ?= ../../.deps/ps5-payload-sdk
SDK := $(abspath $(PS5_PAYLOAD_SDK))
export LLVM_CONFIG ?= $(or $(shell command -v llvm-config),$(abspath ../llvm-config))
PS5_CC := $(SDK)/bin/prospero-clang
HOST_CC ?= cc

ZLIB := ../../.deps/src/zlib-1.3.2
CJSON := ../../.deps/src/cJSON-1.7.18
MBED := ../../.deps/src/mbedtls-3.6.4
SQLITE := ../../.deps/src/sqlite-amalgamation-3500400
ZLIB_SRC := $(addprefix $(ZLIB)/,adler32.c crc32.c inffast.c inflate.c inftrees.c zutil.c)
# Prefer the extracted unzip unit. Until available, discard unused signature
# verification sections from update_verify.c (no mbedTLS library linkage needed).
ZIP_SRC := $(or $(wildcard ../../src/update_zip.c),../../src/update_verify.c)
# The core's SQLite options (root Makefile), known to work on the PS5. One thread uses it.
SQLITE_FLAGS := -DSQLITE_THREADSAFE=0 -DSQLITE_OMIT_LOAD_EXTENSION -DSQLITE_DEFAULT_MEMSTATUS=0 -DSQLITE_TEMP_STORE=3 -DSQLITE_MAX_MMAP_SIZE=0
DEP_SRC := $(ZLIB_SRC) $(CJSON)/cJSON.c $(SQLITE)/sqlite3.c
PKG_SRC := pkg.c $(ZIP_SRC)
# Third-party sources build without -Werror, as in the root Makefile.
PS5_DEP_OBJ := $(patsubst %.c,build-ps5/%.o,$(notdir $(DEP_SRC)))
HOST_DEP_OBJ := $(patsubst %.c,build-host/%.o,$(notdir $(DEP_SRC)))
vpath %.c $(ZLIB) $(CJSON) $(SQLITE)
INCLUDES := -I../../src -I$(ZLIB) -I$(CJSON) -I$(MBED)/include -I$(SQLITE)
# gnu11 as the root build: the PS5 (FreeBSD) headers hide BSD types and flock under strict c11.
WARN := -std=gnu11 -Wall -Wextra -Werror
SECTIONS := -ffunction-sections -fdata-sections -Wl,--gc-sections
# Lets the payload start on firmware 14.23 (see the shim), as in the root Makefile.
FW_SHIM := ../../src/platform/kernel_1423_shim.c
FW_WRAP := -Wl,--wrap=__kernel_init -Wl,--wrap=__crt_syscall
HARDEN := -fstack-protector-strong -Wformat -Wformat-security

.PHONY: all test clean
all: dcord-installer.elf

build-ps5/%.o: %.c
	@mkdir -p $(@D)
	PS5_PAYLOAD_SDK=$(SDK) $(PS5_CC) -std=gnu11 -O2 $(SECTIONS) $(INCLUDES) $(SQLITE_FLAGS) -c -o $@ $<

build-host/%.o: %.c
	@mkdir -p $(@D)
	$(HOST_CC) -std=gnu11 -g $(INCLUDES) $(SQLITE_FLAGS) -c -o $@ $<

dcord-installer.elf: main.c ui.c ui.h cookies.c cookies.h pkg.h $(PKG_SRC) $(PS5_DEP_OBJ) ../../src/update_guard.h $(FW_SHIM) Makefile
	PS5_PAYLOAD_SDK=$(SDK) $(PS5_CC) $(WARN) $(HARDEN) -O2 $(SECTIONS) $(INCLUDES) $(FW_WRAP) -o $@ main.c ui.c cookies.c $(FW_SHIM) $(PKG_SRC) $(PS5_DEP_OBJ) -lkernel_sys -lpthread -lSceSystemService

test_pkg: test_pkg.c pkg.h $(PKG_SRC) $(HOST_DEP_OBJ) Makefile
	$(HOST_CC) $(WARN) -g $(SECTIONS) $(INCLUDES) -o $@ test_pkg.c $(PKG_SRC) $(HOST_DEP_OBJ)

test_ui: test_ui.c ui.c ui.h Makefile
	$(HOST_CC) $(WARN) -g -pthread -o $@ test_ui.c ui.c

test_cookies: test_cookies.c cookies.c cookies.h build-host/sqlite3.o Makefile
	$(HOST_CC) $(WARN) -g $(INCLUDES) -o $@ test_cookies.c cookies.c build-host/sqlite3.o -lpthread -lm

test: test_pkg test_ui test_cookies
	./test_pkg
	./test_cookies
	./test_ui

clean:
	rm -rf dcord-installer.elf test_pkg test_ui test_cookies build-ps5 build-host
