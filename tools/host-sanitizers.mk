# Shared by host-only recipes. Keep legacy per-test flags when HOST_SAN is unset.
ifeq ($(HOST_SAN),1)
HOST_SAN_FLAGS := -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined
HOST_SAN_SUFFIX := -asan-ubsan
else ifeq ($(HOST_SAN),thread)
HOST_SAN_FLAGS := -fsanitize=thread -fno-omit-frame-pointer
HOST_SAN_SUFFIX := -tsan
else ifneq ($(HOST_SAN),)
$(error Unsupported HOST_SAN=$(HOST_SAN); use 1 or thread, or leave unset)
endif

HOST_CFLAGS += $(HOST_SAN_FLAGS)
HOST_CXXFLAGS += $(HOST_SAN_FLAGS)
HOST_LDFLAGS += $(HOST_SAN_FLAGS)
# Existing standalone tests retain their defaults, but never mix ASan and TSan.
HOST_LEGACY_ASAN = $(if $(HOST_SAN),,-fsanitize=address,undefined)
HOST_LEGACY_TSAN = $(if $(HOST_SAN),,-fsanitize=thread)
