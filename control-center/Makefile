PS5_PAYLOAD_SDK ?= ../.deps/ps5-payload-sdk
SDK := $(abspath $(PS5_PAYLOAD_SDK))
CXX_PS5 := $(SDK)/bin/prospero-clang++
CC_PS5 := $(SDK)/bin/prospero-clang

VENDOR := ../overlay/vendor/shellui-loader
HARDEN := -fstack-protector-strong -Wformat -Wformat-security
FLAGS := -O2 -march=znver2 -fPIC -std=c++20 -fno-exceptions -fno-rtti -fno-threadsafe-statics -Wall -Wextra -Werror $(HARDEN) -fno-omit-frame-pointer -Isrc -I$(VENDOR)
WORKER_FLAGS := $(filter-out -fstack-protector-strong,$(FLAGS))
LOADER_LDFLAGS := -Wl,--wrap=__kernel_init -Wl,--wrap=__crt_syscall

WORKER_OBJS := build/worker.o build/capture_js.o build/panel_js.o
LOADER_OBJS := build/parent.o build/pt.o build/loader.o build/injector.o build/remote-call.o build/kernel-1423-shim.o build/worker_blob.o build/assets.o

.PHONY: all test preview clean inspect

all: dist/dcord-control-center.elf inspect

build/capture_js.c: scripts/capture.js tools/embed.py
	python3 tools/embed.py $< $@ dcord_capture_js --text

build/panel_js.c: scripts/panel.js tools/embed.py
	python3 tools/embed.py $< $@ dcord_panel_js --text

build/capture_js.o: build/capture_js.c
	$(CC_PS5) -O2 -fPIC -c $< -o $@

build/panel_js.o: build/panel_js.c
	$(CC_PS5) -O2 -fPIC -c $< -o $@

build/worker.o: src/worker.cpp src/protocol.hpp ../overlay/src/core/hook.hpp ../overlay/src/core/log_rotation.hpp $(VENDOR)/prologue.hpp
	@mkdir -p build
	$(CXX_PS5) $(WORKER_FLAGS) -c $< -o $@

build/dcord-panel-worker.elf: $(WORKER_OBJS)
	$(CXX_PS5) $(WORKER_FLAGS) -nostdlib++ -shared -Wl,-e,elf_main -Wl,-Bsymbolic -Wl,--hash-style=sysv $^ -lkernel_sys -lSceLibcInternal -o $@

build/worker_blob.c: build/dcord-panel-worker.elf tools/embed.py
	python3 tools/embed.py $< $@ dcord_worker_blob

build/worker_blob.o: build/worker_blob.c
	$(CC_PS5) -O2 -fPIC -c $< -o $@

build/assets.c: $(wildcard assets/*.png) tools/embed_assets.py
	python3 tools/embed_assets.py assets $@

build/assets.o: build/assets.c src/assets.h
	$(CC_PS5) -O2 -fPIC -Isrc -c $< -o $@

build/pt.o: $(VENDOR)/pt.c $(VENDOR)/pt.h
	@mkdir -p build
	$(CC_PS5) -O2 -fPIC -Wall -Wextra -Werror $(HARDEN) -I$(VENDOR) -c $< -o $@

build/loader.o: $(VENDOR)/stable_elfldr_bridge.c $(VENDOR)/elfldr.c $(VENDOR)/payload_args.inc $(VENDOR)/payload_resources.h
	@mkdir -p build
	$(CC_PS5) -O2 -fPIC $(HARDEN) -I$(VENDOR) -c $< -o $@

build/injector.o: $(VENDOR)/stable_shellui_injector.cpp $(VENDOR)/payload_resources.h
	@mkdir -p build
	$(CXX_PS5) $(FLAGS) -c $< -o $@

build/remote-call.o: $(VENDOR)/remote_call.cpp
	@mkdir -p build
	$(CXX_PS5) $(FLAGS) -c $< -o $@

build/kernel-1423-shim.o: ../src/platform/kernel_1423_shim.c
	@mkdir -p build
	$(CC_PS5) -std=gnu11 -O2 -fPIC -Wall -Wextra -Werror $(HARDEN) -c $< -o $@

build/parent.o: src/parent.cpp src/assets.h src/protocol.hpp src/shellui_lock.hpp ../overlay/src/core/log_rotation.hpp
	@mkdir -p build
	$(CXX_PS5) $(FLAGS) -c $< -o $@

dist/dcord-control-center.elf: $(LOADER_OBJS)
	@mkdir -p dist
	$(CXX_PS5) $(FLAGS) $(LOADER_LDFLAGS) $^ -o $@

inspect: build/dcord-panel-worker.elf
	python3 tools/check_elf.py $<

test:
	node tests/test_panel.mjs

# The menu in a browser with real React: walks every page and fails on lost focus, text that does
# not fit or an error. Pictures go to build/preview. Needs Playwright for Python and its Chromium
# (or CHROMIUM=path).
tests/preview/node_modules: tests/preview/package-lock.json
	cd tests/preview && npm ci --no-audit --no-fund
	touch $@

# PREVIEW="de ru": in these languages; every one, and names in other scripts, by default.
PREVIEW ?= en scripts es fr de it pt_BR pl ru tr
preview: tests/preview/node_modules
	@mkdir -p build/preview
	tests/preview/node_modules/.bin/esbuild tests/preview/entry.js --bundle --outfile=build/preview/react.js
	python3 tests/preview/run.py $(PREVIEW)

clean:
	rm -rf build dist
