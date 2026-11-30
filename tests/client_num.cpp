// SPDX-License-Identifier: AGPL-3.0-or-later
// Exercise double-to-integer clamping and apply_tree against out-of-range JSON numbers.
#include "../app/src/discord/client.cpp"

#include <atomic>
#include <cassert>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <fcntl.h>
#include <iostream>
#include <limits>
#include <thread>
#include <unistd.h>
#include <vector>

namespace
{
std::atomic<int> g_log_calls{0};
} // namespace

namespace hui::sys
{
void log(const char *, ...)
{
    g_log_calls.fetch_add(1, std::memory_order_relaxed);
}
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

    // R10-2: failed() deduplicates, closes its fd, and is safe across concurrent HTTP worker threads.
    {
        g_log_calls.store(0, std::memory_order_relaxed);
        int pfd[2] = {-1, -1};
        assert(pipe(pfd) == 0);
        errno = ECONNREFUSED;
        const discord::Reply r1 = discord::failed(discord::Reply{}, "connect-test-stage", pfd[0]);
        assert(r1.status == -1);
        assert(fcntl(pfd[0], F_GETFD) == -1 && errno == EBADF);
        close(pfd[1]);
        const int after_first = g_log_calls.load(std::memory_order_relaxed);
        assert(after_first == 1);

        errno = ECONNREFUSED;
        (void)discord::failed(discord::Reply{}, "connect-test-stage");
        assert(g_log_calls.load(std::memory_order_relaxed) == after_first);

        errno = ETIMEDOUT;
        (void)discord::failed(discord::Reply{}, "connect-test-stage");
        assert(g_log_calls.load(std::memory_order_relaxed) == after_first + 1);

        // Concurrent calls with non-SSO strings across 4 threads must not race or corrupt heap.
        static constexpr const char *kStages[] = {
            "recv (over 16 MiB) worker",
            "recv (over 256 MiB) worker",
            "recv (no HTTP head) worker",
            "connect (loopback core) worker",
        };
        static constexpr int kErrnos[] = {ECONNREFUSED, EPIPE, ETIMEDOUT, ECONNRESET};
        std::vector<std::thread> workers;
        for (int t = 0; t < 4; ++t)
        {
            workers.emplace_back([t] {
                for (int i = 0; i < 1000; ++i)
                {
                    errno = kErrnos[(i + t) & 3];
                    (void)discord::failed(discord::Reply{}, kStages[(i * 3 + t) & 3]);
                }
            });
        }
        for (std::thread &w : workers)
            w.join();
    }

    std::cout << "client num: NaN/inf/out-of-range clamping, apply_tree and failed() concurrency passed\n";
}
