// SPDX-License-Identifier: AGPL-3.0-or-later
// Exercise double-to-integer clamping and apply_tree against out-of-range JSON numbers.
#include "../app/src/discord/client.cpp"

#include <cassert>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>

namespace hui::sys
{
void log(const char *, ...) {}
} // namespace hui::sys

namespace discord
{
const User *find_user(const Snapshot &snapshot, const std::string &id)
{
    if (snapshot.me.id == id)
        return &snapshot.me;
    for (const User &user : snapshot.friends)
        if (user.id == id)
            return &user;
    return nullptr;
}

std::size_t emoji_length(std::string_view, std::size_t) { return 0; }
bool render_lottie(const std::string &, int, FrameSheet &, int) { return false; }
bool decode_gif(const std::string &, FrameSheet &) { return false; }
} // namespace discord

extern "C"
{
stbi_uc *stbi_load_from_memory(stbi_uc const *, int, int *, int *, int *, int) { return nullptr; }
void stbi_image_free(void *) {}
}

int main()
{
    using discord::clamp_num;
    using nlohmann::json;

    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();
    const int imin = std::numeric_limits<int>::min();
    const int imax = std::numeric_limits<int>::max();
    const std::int64_t i64min = std::numeric_limits<std::int64_t>::min();
    const std::int64_t i64max = std::numeric_limits<std::int64_t>::max();
    const std::uint64_t u64max = std::numeric_limits<std::uint64_t>::max();

    // Full-range int: NaN maps to default; out-of-range and inf clamp cleanly.
    assert(clamp_num(nan, 7) == 7);
    assert(clamp_num(-nan, -1) == -1);
    assert(clamp_num(inf, 7) == imax);
    assert(clamp_num(-inf, 7) == imin);
    assert(clamp_num(1e300, 7) == imax);
    assert(clamp_num(-1e300, 7) == imin);
    assert(clamp_num(555555555555550.0, 0) == imax);
    assert(clamp_num(-555555555555550.0, 0) == imin);
    assert(clamp_num(2147483647.0, 0) == imax);
    assert(clamp_num(2147483647.9, 0) == imax);
    assert(clamp_num(2147483648.0, 0) == imax);
    assert(clamp_num(-2147483648.0, 0) == imin);
    assert(clamp_num(-2147483648.9, 0) == imin);
    assert(clamp_num(-2147483649.0, 0) == imin);
    assert(clamp_num(0.0, 7) == 0);
    assert(clamp_num(-0.0, 7) == 0);
    assert(clamp_num(42.0, 0) == 42);
    assert(clamp_num(-42.0, 0) == -42);
    assert(clamp_num(42.9, 0) == 42);
    assert(clamp_num(-42.9, 0) == -42);
    assert(clamp_num(2147483646.9, 0) == imax - 1);
    assert(clamp_num(-2147483647.9, 0) == imin + 1);

    // Bounded int: preserves caller bounds before casting.
    assert(clamp_num(nan, 5, 0, 10) == 5);
    assert(clamp_num(nan, 99, 0, 10) == 10);
    assert(clamp_num(inf, 5, 0, 10) == 10);
    assert(clamp_num(-inf, 5, 0, 10) == 0);
    assert(clamp_num(1e300, 0, 0, 65535) == 65535);
    assert(clamp_num(-1e300, 0, 0, 65535) == 0);
    assert(clamp_num(555555555555550.0, 0, 0, 4) == 4);
    assert(clamp_num(-0.5, 1, 0, 4) == 0);
    assert(clamp_num(4.9, 1, 0, 4) == 4);
    assert(clamp_num(2.9, 1, 0, 4) == 2);

    // 64-bit signed (std::int64_t, long, long long): upper bound 2^63 must not overflow.
    assert(clamp_num<std::int64_t>(nan, -1) == -1);
    assert(clamp_num<std::int64_t>(inf, 0) == i64max);
    assert(clamp_num<std::int64_t>(-inf, 0) == i64min);
    assert(clamp_num<std::int64_t>(1e300, 0) == i64max);
    assert(clamp_num<std::int64_t>(-1e300, 0) == i64min);
    assert(clamp_num<std::int64_t>(9223372036854775808.0, 0) == i64max);
    assert(clamp_num<std::int64_t>(-9223372036854775808.0, 0) == i64min);
    assert(clamp_num<std::int64_t>(std::nextafter(9223372036854775808.0, 0.0), 0) == 9223372036854774784LL);
    assert(clamp_num<std::int64_t>(555555555555550.0, 0) == 555555555555550LL);
    assert(clamp_num<long>(1e300, 0) == std::numeric_limits<long>::max());
    assert(clamp_num<long long>(-1e300, -1) == std::numeric_limits<long long>::min());

    // 64-bit unsigned (std::uint64_t): negatives clamp to 0; >= 2^64 clamps to UINT64_MAX.
    assert(clamp_num<std::uint64_t>(nan, 9) == 9ULL);
    assert(clamp_num<std::uint64_t>(-inf, 9) == 0ULL);
    assert(clamp_num<std::uint64_t>(-1e300, 9) == 0ULL);
    assert(clamp_num<std::uint64_t>(-0.5, 9) == 0ULL);
    assert(clamp_num<std::uint64_t>(inf, 0) == u64max);
    assert(clamp_num<std::uint64_t>(1e300, 0) == u64max);
    assert(clamp_num<std::uint64_t>(18446744073709551616.0, 0) == u64max);
    assert(clamp_num<std::uint64_t>(std::nextafter(18446744073709551616.0, 0.0), 0) == 18446744073709549568ULL);
    assert(clamp_num<std::uint64_t>(555555555555550.0, 0) == 555555555555550ULL);

    // apply_tree with out-of-range channel/DM/sticker/member numbers must not trip UBSan.
    const json tree = json::parse(R"({
        "me": {"id": "1", "username": "me"},
        "users": {
            "2": {"id": "2", "username": "bob"},
            "3": {"id": "3", "username": "cara"}
        },
        "guilds": [{
            "id": "g1",
            "name": "Guild",
            "member_count": 555555555555550,
            "stickers": [{"id": "s1", "name": "wave", "format_type": 555555555555550}],
            "channels": [
                {"id": "cat1", "name": "Main", "type": 4, "position": 0},
                {"id": "ch1", "name": "general", "type": 555555555555550, "parent_id": "cat1", "position": 1},
                {"id": "ch2", "name": "news", "type": 5, "position": 0}
            ]
        }],
        "dms": [
            {"id": "dm1", "type": 555555555555550, "recipient_ids": ["2"]},
            {"id": "dm2", "type": 1, "recipient_ids": ["3"]}
        ]
    })");
    discord::Snapshot snap;
    discord::apply_tree(snap, tree);
    assert(snap.guilds.size() == 1);
    assert(snap.guilds[0].members == imax);
    assert(snap.guilds[0].stickers.size() == 1 && snap.guilds[0].stickers[0].format == imax);
    assert(snap.guilds[0].channels.size() == 2);
    assert(snap.guilds[0].channels[0].id == "ch2" &&
           snap.guilds[0].channels[0].kind == discord::ChannelKind::announcement);
    assert(snap.guilds[0].channels[1].id == "ch1" &&
           snap.guilds[0].channels[1].kind == discord::ChannelKind::text &&
           snap.guilds[0].channels[1].category == "Main");
    assert(snap.dm_by_user.count("2") == 0);
    assert(snap.dm_by_user.at("3") == "dm2");

    // message_from with out-of-range type, sticker format_type and reaction count.
    const json msg = json::parse(R"({
        "id": "100",
        "channel_id": "ch1",
        "content": "hi",
        "type": 555555555555550,
        "sticker_items": [{"id": "s1", "name": "wave", "format_type": 555555555555550}],
        "reactions": [{"emoji": {"name": "ok"}, "count": 555555555555550, "me": false}]
    })");
    const discord::Message m = discord::message_from(msg, "1");
    assert(m.content == "hi");
    assert(m.stickers.size() == 1 && m.stickers[0].format == imax);
    assert(m.reactions.size() == 1 && m.reactions[0].count == imax);

    std::cout << "client num: NaN/inf/out-of-range clamping and apply_tree passed\n";
}
