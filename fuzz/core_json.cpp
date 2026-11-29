// SPDX-License-Identifier: AGPL-3.0-or-later
// Include the real translation unit to reach its internal model parsers,
// as tests/update.c does for updater statics. Image I/O has link-only adapters
// in support/client_images.cpp that abort if unexpectedly called.
#include "../app/src/discord/client.cpp"

namespace hui::sys {
void log(const char *, ...) {}
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (size > 65536) return 0;
    // Reset the only global parser cache even after a JSON type exception.
    struct Reset {
        ~Reset() { discord::g_names.clear(); }
    } reset;
    discord::g_names.clear();
    const auto value = nlohmann::json::parse(data, data + size, nullptr, false);
    if (value.is_discarded()) return 0;
    // Match guarded() in the client: JSON type errors are ordinary rejection.
    // Memory/sanitizer failures and assertions remain visible to libFuzzer.
    discord::guarded("fuzz tree", [&] {
        discord::Snapshot snapshot;
        discord::apply_tree(snapshot, value);
    });
    discord::guarded("fuzz message", [&] {
        (void)discord::message_from(value, "1");
        if (value.is_array())
            for (const auto &item : value) (void)discord::message_from(item, "1");
    });
    (void)discord::mention_count(value);
    return 0;
}
