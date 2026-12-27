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
# The online installer: the core's HTTPS and the updater's signature check on top.
MBED_SRC := $(wildcard $(MBED)/library/*.c)
ONLINE_SRC := online.c ../../src/http.c ../../src/tls.c ../../src/props.c ../../src/update_verify.c
ONLINE_DEPS := online.h ../../src/http.h ../../src/tls.h ../../src/tls_resolver.h ../../src/update.h ../../src/update_keys.h
PS5_MBED_FLAGS := -I../../src '-DMBEDTLS_USER_CONFIG_FILE="platform/mbedtls_config_ps5.h"'
HOST_MBED_FLAGS := -I../../src '-DMBEDTLS_USER_CONFIG_FILE="platform/mbedtls_config_core.h"'
PS5_MBED_OBJ := $(patsubst %.c,build-ps5/mbed/%.o,$(notdir $(MBED_SRC)))
HOST_MBED_OBJ := $(patsubst %.c,build-host/mbed/%.o,$(notdir $(MBED_SRC)))
# The root build's certificates.
CA_PEM ?= $(shell sed -n 's/^CA_PEM := //p' ../../Makefile)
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

# The offline installer: the online one with a published package behind it. Exactly this one,
# bit for bit (from the release's update.txt).
OFFLINE_VERSION := 0.9.1
OFFLINE_SIZE := 70152813
OFFLINE_SHA256 := dc4a9f7e8b89c3f5bdeccf3193add88fdf42bb226f40f238bc4e09a9d3161d19
OFFLINE_FLAGS := -DINSTALLER_OFFLINE '-DOFFLINE_VERSION="$(OFFLINE_VERSION)"' '-DOFFLINE_SIZE="$(OFFLINE_SIZE)"' '-DOFFLINE_SHA256="$(OFFLINE_SHA256)"'
PACKAGE ?= dcord-app-v$(OFFLINE_VERSION).zip

.PHONY: all offline test clean
all: dcord-installer.elf dcord-installer-online.elf

build-ps5/%.o: %.c
	@mkdir -p $(@D)
	PS5_PAYLOAD_SDK=$(SDK) $(PS5_CC) -std=gnu11 -O2 $(SECTIONS) $(INCLUDES) $(SQLITE_FLAGS) -c -o $@ $<

build-host/%.o: %.c
	@mkdir -p $(@D)
	$(HOST_CC) -std=gnu11 -g $(INCLUDES) $(SQLITE_FLAGS) -c -o $@ $<

build-ps5/mbed/%.o: $(MBED)/library/%.c
	@mkdir -p $(@D)
	PS5_PAYLOAD_SDK=$(SDK) $(PS5_CC) -std=gnu11 -O2 $(SECTIONS) $(INCLUDES) $(PS5_MBED_FLAGS) -c -o $@ $<

build-host/mbed/%.o: $(MBED)/library/%.c
	@mkdir -p $(@D)
	$(HOST_CC) -std=gnu11 -g $(INCLUDES) $(HOST_MBED_FLAGS) -c -o $@ $<

build-ps5/ca_bundle.c: ../../$(CA_PEM) ../embed.py
	@mkdir -p $(@D)
	python3 ../embed.py $< $@ ca_bundle_pem

dcord-installer.elf: main.c ui.c ui.h cookies.c cookies.h pkg.h $(PKG_SRC) $(PS5_DEP_OBJ) ../../src/update_guard.h $(FW_SHIM) Makefile
	PS5_PAYLOAD_SDK=$(SDK) $(PS5_CC) $(WARN) $(HARDEN) -O2 $(SECTIONS) $(INCLUDES) $(FW_WRAP) -o $@ main.c ui.c cookies.c $(FW_SHIM) $(PKG_SRC) $(PS5_DEP_OBJ) -lkernel_sys -lpthread -lSceSystemService

INSTALLER_DEPS := main.c ui.c ui.h cookies.c cookies.h pkg.h $(PKG_SRC) $(ONLINE_SRC) $(ONLINE_DEPS) build-ps5/ca_bundle.c $(PS5_DEP_OBJ) $(PS5_MBED_OBJ) ../../src/update_guard.h $(FW_SHIM) Makefile
define build_online
PS5_PAYLOAD_SDK=$(SDK) $(PS5_CC) $(WARN) $(HARDEN) -O2 $(SECTIONS) $(INCLUDES) $(PS5_MBED_FLAGS) $(FW_WRAP) -DINSTALLER_ONLINE $(1) -o $@ main.c ui.c cookies.c $(FW_SHIM) \
	$(PKG_SRC) $(ONLINE_SRC) build-ps5/ca_bundle.c ../../src/platform/entropy_ps5.c $(PS5_DEP_OBJ) $(PS5_MBED_OBJ) -lkernel_sys -lpthread -lSceSystemService
endef
dcord-installer-online.elf: $(INSTALLER_DEPS)
	$(call build_online,)

build-ps5/offline.elf: $(INSTALLER_DEPS)
	$(call build_online,$(OFFLINE_FLAGS))

# make offline PACKAGE=<the published zip>
offline: dcord-installer-offline.elf
dcord-installer-offline.elf: build-ps5/offline.elf append.py $(PACKAGE)
	python3 append.py $< $(PACKAGE) $(OFFLINE_SIZE) $(OFFLINE_SHA256) $@

# test_online.c includes online.c and stands in for tls.c.
TEST_ONLINE_SRC := test_online.c ../../src/http.c ../../src/props.c ../../src/update_verify.c
test_online: $(TEST_ONLINE_SRC) online.c $(ONLINE_DEPS) $(HOST_DEP_OBJ) $(HOST_MBED_OBJ) Makefile
	$(HOST_CC) $(WARN) -g $(INCLUDES) $(HOST_MBED_FLAGS) -o $@ $(TEST_ONLINE_SRC) $(HOST_DEP_OBJ) $(HOST_MBED_OBJ) -lpthread -lm

test_pkg: test_pkg.c pkg.h $(PKG_SRC) $(HOST_DEP_OBJ) Makefile
	$(HOST_CC) $(WARN) -g $(SECTIONS) $(INCLUDES) -o $@ test_pkg.c $(PKG_SRC) $(HOST_DEP_OBJ)

test_ui: test_ui.c ui.c ui.h Makefile
	$(HOST_CC) $(WARN) -g -pthread -o $@ test_ui.c ui.c

test_cookies: test_cookies.c cookies.c cookies.h build-host/sqlite3.o Makefile
	$(HOST_CC) $(WARN) -g $(INCLUDES) -o $@ test_cookies.c cookies.c build-host/sqlite3.o -lpthread -lm

test: test_pkg test_ui test_cookies test_online
	./test_pkg
	./test_cookies
	./test_ui
	./test_online

clean:
	rm -rf dcord-installer.elf dcord-installer-online.elf dcord-installer-offline.elf test_pkg test_ui test_cookies test_online build-ps5 build-host
