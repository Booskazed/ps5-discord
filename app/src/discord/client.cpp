// ps5-discord - The app's side of the core (see client.hpp).
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "discord/client.hpp"
#include "discord/golive_setup.hpp"
#include "discord/login_error.hpp"
#include "discord/emoji.hpp"
#include "discord/stickers.hpp"
#include "discord/pictures.hpp"
#include "third_party/stb/stb_image.h"

#include <arpa/inet.h>
#include <csignal>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <algorithm>
#include <utility>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstring>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <map>
#include <mutex>
#include <type_traits>
#include <unordered_map>
#include <vector>

#include "platform/ps5/sce_module.hpp"
#include "platform/ps5/system.hpp"

#include "discord/json_log.hpp"
#include "discord/read_state.hpp"
#include "../../../src/languages.h"
#include "core/i18n.hpp"

namespace discord
{

namespace
{

using json = nlohmann::json;

constexpr std::int64_t kDiscordEpochMs = 1420070400000;

std::int64_t now_ms()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
        .count();
}

std::int64_t steady_ms()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::uint64_t snowflake(const std::string &id)
{
    std::uint64_t v = 0;
    for (char c : id)
    {
        if (c < '0' || c > '9')
            return 0;
        v = v * 10 + static_cast<std::uint64_t>(c - '0');
    }
    return v;
}

std::int64_t snowflake_ms(const std::string &id)
{
    const std::uint64_t v = snowflake(id);
    return v ? static_cast<std::int64_t>(v >> 22) + kDiscordEpochMs : 0;
}

std::string text(const json &j, const char *key)
{
    const auto it = j.find(key);
    return it != j.end() && it->is_string() ? it->get<std::string>() : std::string();
}

// Snowflakes as decimal strings: the longer one, or the larger at equal length, is newer.
bool newer_id(const std::string &a, const std::string &b)
{
    return a.size() != b.size() ? a.size() > b.size() : a > b;
}

// value() throws on null or a wrong type, and the core writes null for absent keys.
double num(const json &j, const char *key, double fallback)
{
    const auto it = j.find(key);
    return it != j.end() && it->is_number() ? it->get<double>() : fallback;
}

// Clamps a double into [lo, hi] (defaulting to T's full range) before casting to T,
// so out-of-range JSON numbers, infinities and NaN never trigger float-cast-overflow UB.
template <typename T>
T clamp_num(double v, T fallback, T lo = std::numeric_limits<T>::min(),
            T hi = std::numeric_limits<T>::max())
{
    static_assert(std::is_integral_v<T>);
    if (std::isnan(v))
        return std::clamp(fallback, lo, hi);
    // Guard the cast against T's full range (min is exact; max rounds up to 2^N for 64-bit T),
    // then clamp to the caller's bounds as integers, so inexact custom bounds can't saturate early.
    if (v <= static_cast<double>(std::numeric_limits<T>::min()))
        return lo;
    if (v >= static_cast<double>(std::numeric_limits<T>::max()))
        return hi;
    return std::clamp(static_cast<T>(v), lo, hi);
}

bool flag(const json &j, const char *key, bool fallback)
{
    const auto it = j.find(key);
    return it != j.end() && it->is_boolean() ? it->get<bool>() : fallback;
}

// An exception leaving a thread calls std::terminate: log it and carry on instead.
template <class F> void guarded(const char *where, F &&f)
{
    try
    {
        f();
    }
    catch (const std::exception &e)
    {
        hui::sys::log("[CLIENT] %s: %s", where, e.what());
    }
}

// ---- loopback HTTP -----------------------------------------------------------

struct Reply
{
    int status = -1;
    std::string body;
    bool refused = false;
};

std::mutex g_failed_mutex;
std::string g_failed_last;

const char *errno_text(int err, char *buf, std::size_t cap)
{
    buf[0] = '\0';
    auto pick = [&](auto rc) -> const char * {
        if constexpr (std::is_same_v<decltype(rc), char *>)
            return rc ? rc : buf;
        else
            return rc == 0 ? buf : "";
    };
    const char *msg = pick(strerror_r(err, buf, cap));
    if (!msg || !msg[0])
        std::snprintf(buf, cap, "errno %d", err);
    return msg && msg[0] ? msg : buf;
}

// Logs a failed exchange once per distinct cause, so a dead core does not flood klog.
// Called from the client, events and image HTTP worker threads.
Reply failed(Reply reply, const char *stage, int fd = -1)
{
    const int err = errno;
    if (fd >= 0)
        close(fd);
    char errbuf[128];
    const std::string cause = std::string(stage) + " " + errno_text(err, errbuf, sizeof errbuf);
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(g_failed_mutex);
        if (cause != g_failed_last)
        {
            g_failed_last = cause;
            changed = true;
        }
    }
    if (changed)
        hui::sys::log("[CLIENT] core %s", cause.c_str());
    return reply;
}

constexpr std::size_t kCoreElfMax = 64u << 20;
constexpr std::int64_t kCoreUploadTimeoutMs = 10000;
constexpr std::int64_t kCoreStartCooldownMs = 20000;

bool read_bounded(FILE *f, std::size_t max_bytes, std::string &out)
{
    out.clear();
    if (!f || max_bytes == 0)
        return false;
    char buf[65536];
    for (;;)
    {
        const std::size_t room = max_bytes - out.size();
        const std::size_t want = room == 0 ? 1 : std::min(sizeof buf, room);
        const std::size_t r = std::fread(buf, 1, want, f);
        if (r == 0)
            return !std::ferror(f) && !out.empty();
        if (room == 0)
        {
            out.clear(); // file exceeds max_bytes
            return false;
        }
        out.append(buf, r);
    }
}

bool read_core_elf(const char *path, std::size_t max_bytes, std::string &out)
{
    FILE *f = std::fopen(path, "rb");
    if (!f)
        return false;
    const bool ok = read_bounded(f, max_bytes, out);
    std::fclose(f);
    if (!ok)
        hui::sys::log("[CLIENT] core %s rejected (empty, unreadable, or over %zu MiB)", path, max_bytes >> 20);
    return ok;
}

template <class Ops>
std::size_t upload_core_bytes(const char *data, std::size_t size, std::int64_t deadline_ms, Ops &&ops)
{
    if (!data || size == 0 || ops.now_ms() >= deadline_ms)
        return 0;
    int err = 0;
    const int conn = ops.connect_nb(err);
    if (conn < 0)
    {
        if (err != EINPROGRESS && err != EWOULDBLOCK && err != EAGAIN)
            return 0;
        for (;;)
        {
            const std::int64_t remaining = deadline_ms - ops.now_ms();
            if (remaining <= 0)
                return 0;
            short revents = 0;
            err = 0;
            const int ready = ops.poll_out(remaining, revents, err);
            if (ready < 0)
            {
                if (err == EINTR)
                    continue;
                return 0;
            }
            if (ready == 0 || (revents & (POLLERR | POLLHUP | POLLNVAL)))
                return 0;
            if (ops.socket_error() != 0)
                return 0;
            break;
        }
    }
    std::size_t sent = 0;
    while (sent < size)
    {
        const std::int64_t remaining = deadline_ms - ops.now_ms();
        if (remaining <= 0)
            break;
        short revents = 0;
        err = 0;
        const int ready = ops.poll_out(remaining, revents, err);
        if (ready < 0)
        {
            if (err == EINTR)
                continue;
            break;
        }
        if (ready == 0 || (revents & (POLLERR | POLLHUP | POLLNVAL)))
            break;
        if (ops.now_ms() >= deadline_ms)
            break;
        err = 0;
        const ssize_t w = ops.send_nb(data + sent, size - sent, err);
        if (w > 0)
            sent += static_cast<std::size_t>(w);
        else if (w < 0 && (err == EAGAIN || err == EWOULDBLOCK || err == EINTR))
            continue;
        else
            break;
    }
    return sent;
}

std::size_t upload_core_elf(const std::string &elf, std::int64_t deadline_ms)
{
    const std::int64_t initial_remaining = deadline_ms - steady_ms();
    if (elf.empty() || initial_remaining <= 0)
        return 0;
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return 0;
    const int flags = fcntl(fd, F_GETFL, 0);
    // Best effort: O_NONBLOCK from fcntl does not take on the console (2026-12-02, R19-2);
    // the send timeout below bounds a blocking socket.
    if (flags >= 0)
        fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    timeval tv{static_cast<decltype(timeval::tv_sec)>(initial_remaining / 1000),
               static_cast<decltype(timeval::tv_usec)>((initial_remaining % 1000) * 1000)};
    if (tv.tv_sec == 0 && tv.tv_usec == 0)
        tv.tv_usec = 1000;
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    sockaddr_in to{};
#ifndef __linux__
    to.sin_len = sizeof to;
#endif
    to.sin_family = AF_INET;
    to.sin_port = htons(9021); // elfldr
    to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    struct PosixOps
    {
        int fd;
        const sockaddr_in &to;
        std::int64_t now_ms() const { return steady_ms(); }
        int connect_nb(int &err) const
        {
            const int rc = connect(fd, reinterpret_cast<const sockaddr *>(&to), sizeof to);
            err = rc < 0 ? errno : 0;
            return rc;
        }
        int poll_out(std::int64_t remaining_ms, short &revents, int &err) const
        {
            pollfd pfd{fd, POLLOUT, 0};
            const int wait_ms = static_cast<int>(std::min<std::int64_t>(remaining_ms, std::numeric_limits<int>::max()));
            const int rc = poll(&pfd, 1, wait_ms);
            revents = pfd.revents;
            err = rc < 0 ? errno : 0;
            return rc;
        }
        int socket_error() const
        {
            int err = 0;
            socklen_t len = sizeof err;
            if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len) != 0)
                return errno ? errno : EIO;
            return err;
        }
        ssize_t send_nb(const char *p, std::size_t n, int &err) const
        {
            int send_flags = MSG_DONTWAIT;
#ifdef MSG_NOSIGNAL
            send_flags |= MSG_NOSIGNAL;
#endif
            const ssize_t w = send(fd, p, n, send_flags);
            err = w < 0 ? errno : 0;
            return w;
        }
    };
    const std::size_t sent = upload_core_bytes(elf.data(), elf.size(), deadline_ms, PosixOps{fd, to});
    close(fd);
    return sent;
}

struct CoreCandidate
{
    const char *path;
    bool fallback;
};

constexpr CoreCandidate kPrimaryCoreCandidates[] = {
    {"/app0/assets/dcord.elf", false},
    {"/app0/assets/ps5-discord.elf", false}, // an older package or partially swapped assets dir
};
constexpr CoreCandidate kFallbackCoreCandidates[] = {
    {"/app0/assets/dcord.prev.elf", true},
    // ponytail: a pre-Dcord fallback core runs without overlay or Go Live (it asks for the old
    // asset names); it only has to get the user back in to update or roll back.
    {"/app0/assets/ps5-discord.prev.elf", true}, // updaters through v0.6.0-alpha.2
    {"/app0/assets/dcord.elf", false},
    {"/app0/assets/ps5-discord.elf", false},
};

struct CoreLauncher
{
    int sends = 0; // consecutive sends since a compatible core last answered
    std::size_t fallback_cursor = 0; // rotates among fallback/legacy/bundled candidates on failure
    bool unconfirmed_candidate = false; // a complete upload has not produced compatible state
    std::string error; // actual launcher failures only, consumed after startup completes
    bool has_last_start = false;
    std::int64_t last_start_ms = 0;
    std::string pending_fallback_path; // a complete fallback upload awaiting a usable compatible state
    std::string confirmed_fallback_path; // compatible fallback retained for this launch
    std::string confirmed_fallback_version;

    void reset() { *this = CoreLauncher{}; }
    void note_core_answered() { sends = 0; }

    bool observe_state(bool api_ok, const std::string &theirs, const std::string &bundled)
    {
        if (!pending_fallback_path.empty() && api_ok && !theirs.empty() && theirs != bundled)
        {
            confirmed_fallback_path = pending_fallback_path;
            confirmed_fallback_version = theirs;
        }
        pending_fallback_path.clear();
        if (api_ok)
            unconfirmed_candidate = false;
        if (!confirmed_fallback_path.empty() && (!api_ok || theirs != confirmed_fallback_version))
        {
            confirmed_fallback_path.clear();
            confirmed_fallback_version.clear();
        }
        return !confirmed_fallback_path.empty() && api_ok && theirs == confirmed_fallback_version;
    }

    template <class Clock, class ReadElf, class Upload>
    bool launch(std::int64_t budget_ms, Clock &&now_fn, ReadElf &&read_elf, Upload &&upload,
                std::string *chosen_path = nullptr, bool *chosen_fallback = nullptr,
                std::size_t *sent_bytes = nullptr, std::size_t *total_bytes = nullptr)
    {
        const std::int64_t start_now = now_fn();
        if (has_last_start && start_now - last_start_ms < kCoreStartCooldownMs)
            return false;
        const std::int64_t budget_deadline = start_now + std::max<std::int64_t>(0, budget_ms);
        if (budget_deadline <= start_now)
            return false;
        has_last_start = true;
        last_start_ms = start_now;
        const int attempt = ++sends;
        std::string elf;
        std::string path;
        bool is_fallback = false;
        bool loaded = false;

        if (!confirmed_fallback_path.empty() && read_elf(confirmed_fallback_path.c_str(), kCoreElfMax, elf))
        {
            path = confirmed_fallback_path;
            is_fallback = true;
            loaded = true;
        }
        if (!loaded && (attempt >= 4 || !confirmed_fallback_path.empty()))
        {
            constexpr std::size_t kCount = sizeof kFallbackCoreCandidates / sizeof *kFallbackCoreCandidates;
            for (std::size_t step = 0; step < kCount; ++step)
            {
                const std::size_t idx = (fallback_cursor + step) % kCount;
                const CoreCandidate &c = kFallbackCoreCandidates[idx];
                if (read_elf(c.path, kCoreElfMax, elf))
                {
                    path = c.path;
                    is_fallback = c.fallback;
                    fallback_cursor = (idx + 1) % kCount;
                    loaded = true;
                    break;
                }
            }
        }
        if (!loaded)
        {
            for (const CoreCandidate &c : kPrimaryCoreCandidates)
            {
                if (read_elf(c.path, kCoreElfMax, elf))
                {
                    path = c.path;
                    is_fallback = false;
                    loaded = true;
                    break;
                }
            }
        }
        if (!loaded)
        {
            error = TN("Dcord core file is missing, unreadable, or too big. Reinstall Dcord.");
            return false;
        }

        const std::int64_t upload_deadline = std::min(budget_deadline, now_fn() + kCoreUploadTimeoutMs);
        const bool attempted = upload_deadline > now_fn();
        const std::size_t sent = attempted ? upload(elf, upload_deadline) : 0;
        const bool complete = !elf.empty() && sent == elf.size();
        if (attempted)
            error = complete ? "" : TN("Could not send the Dcord core to elfldr (port 9021). Check that the loader is running.");
        if (complete)
        {
            unconfirmed_candidate = true;
            pending_fallback_path = is_fallback ? path : std::string();
        }
        if (chosen_path)
            *chosen_path = path;
        if (chosen_fallback)
            *chosen_fallback = is_fallback;
        if (sent_bytes)
            *sent_bytes = sent;
        if (total_bytes)
            *total_bytes = elf.size();
        return sent == elf.size() && !elf.empty();
    }
};

CoreLauncher g_core_launcher;

// Own the pre-display probe and ELF reads; the client consumes launcher state only
// after completion, so a stalled filesystem never holds up display startup.
class CoreStartup
{
  public:
    ~CoreStartup()
    {
        if (started_)
            pthread_join(thread_, nullptr);
    }
    void start(void (*work)())
    {
        if (started_)
            return;
        work_ = work;
        // Explicit stack: a payload thread's default can be 64 KiB, and the ELF read
        // (read_bounded) alone keeps a 64 KiB buffer on it (console crash 2026-12-03).
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setstacksize(&attr, 1u << 20);
        started_ = pthread_create(&thread_, &attr, [](void *arg) -> void * {
            auto &self = *static_cast<CoreStartup *>(arg);
            guarded("core startup", [&] { self.work_(); });
            self.done_.store(true, std::memory_order_release);
            return nullptr;
        }, this) == 0;
        pthread_attr_destroy(&attr);
    }
    bool pending() const { return started_ && !done_.load(std::memory_order_acquire); }

  private:
    pthread_t thread_{};
    bool started_ = false;
    std::atomic<bool> done_{false};
    void (*work_)() = nullptr;
};

CoreStartup g_core_startup;

// The core ships inside the app: when nothing answers on its port, hand the
// bundled payload to elfldr on this console. A core that finds the port taken
// exits, so a retry while one is starting does no harm. The fourth send in a row with
// no answer between rotates through fallback and bundled candidates. Once a fallback
// is confirmed compatible, keep using it for this launch, including retries after a
// disconnect. An explicit update restarts the app.
void start_core(std::int64_t budget_ms = kCoreUploadTimeoutMs)
{
    std::string chosen;
    bool fallback = false;
    std::size_t sent = 0, total = 0;
    g_core_launcher.launch(budget_ms, steady_ms, read_core_elf, upload_core_elf, &chosen, &fallback, &sent, &total);
    if (!chosen.empty())
        hui::sys::log("[CLIENT] core not answering: sent %s (%s core) to elfldr (%zu of %zu bytes)",
                      chosen.c_str(), fallback ? "previous (fallback)" : "bundled", sent, total);
}

// The version the app and its bundled core were built as (tools/build.sh); "" on the host.
const std::string &bundled_version()
{
    static const std::string version = [] {
        std::string v;
        if (FILE *f = std::fopen("/app0/version.txt", "rb"))
        {
            char buf[64];
            v.assign(buf, std::fread(buf, 1, sizeof buf, f));
            std::fclose(f);
        }
        while (!v.empty() && (v.back() == '\n' || v.back() == '\r' || v.back() == ' '))
            v.pop_back();
        return v;
    }();
    return version;
}

std::atomic<bool> g_front{true}; // Client::set_front; every request tells the core

// Replies are capped (16 MiB: pictures from strangers pass through the core); the chat tree,
// which grows with the account, gets more room (kChatMax).
constexpr std::size_t kReplyMax = 16u << 20, kChatMax = 256u << 20;

Reply http(int port, const char *method, const std::string &path, const std::string &body = {},
           std::size_t max = kReplyMax, int timeout_ms = 8000)
{
    Reply reply;
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return failed(reply, "socket");
    timeval timeout{timeout_ms / 1000, (timeout_ms % 1000) * 1000};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof timeout);
    sockaddr_in to{};
#ifndef __linux__ // the console's BSD sockets have sin_len; the host build has not
    to.sin_len = sizeof to; // as spot5 does for its loopback helper
#endif
    to.sin_family = AF_INET;
    to.sin_port = htons(static_cast<std::uint16_t>(port));
    to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(fd, reinterpret_cast<sockaddr *>(&to), sizeof to) != 0)
    {
        reply.refused = errno == ECONNREFUSED;
        return failed(reply, "connect", fd);
    }
    std::string request = std::string(method) + " " + path +
                          " HTTP/1.0\r\nHost: 127.0.0.1\r\nContent-Type: application/json\r\n"
                          "X-Discord-Native: 1\r\nX-Core-Key: " + hui::ps5::core_key() +
                          "\r\nX-App-Front: " + (g_front ? "1" : "0") +
                          "\r\nContent-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
    for (std::size_t sent = 0; sent < request.size();)
    {
        const ssize_t w = send(fd, request.data() + sent, request.size() - sent, 0);
        if (w <= 0)
            return failed(reply, "send", fd);
        sent += static_cast<std::size_t>(w);
    }
    std::string raw;
    char buf[16384];
    for (ssize_t r; (r = recv(fd, buf, sizeof buf, 0)) > 0;)
    {
        raw.append(buf, static_cast<std::size_t>(r));
        if (raw.size() > max)
            return failed(reply, max == kReplyMax ? "recv (over 16 MiB)" : "recv (over 256 MiB)", fd);
    }
    close(fd);
    const std::size_t split = raw.find("\r\n\r\n");
    if (split == std::string::npos || std::sscanf(raw.c_str(), "HTTP/%*s %d", &reply.status) != 1)
        return failed(reply, raw.empty() ? "recv (empty)" : "recv (no HTTP head)");
    reply.body = raw.substr(split + 4);
    return reply;
}

CoreConnection::Reply core_reply(const Reply &reply, const json &state)
{
    using CoreReply = CoreConnection::Reply;
    if (state.is_object() && flag(state, "quitting", false))
        return CoreReply::quitting;
    if (reply.refused)
        return CoreReply::refused;
    if (reply.status < 0)
        return CoreReply::failed;
    if (reply.status == 200 && state.is_object() && !text(state, "state").empty())
        return CoreReply::state;
    return CoreReply::responding;
}

// ---- JSON to the model ---------------------------------------------------------

Presence presence_of(const std::string &status)
{
    if (status == "online")
        return Presence::online;
    if (status == "idle")
        return Presence::idle;
    if (status == "dnd")
        return Presence::dnd;
    return Presence::offline;
}

User user_from(const json &u)
{
    User user;
    user.id = text(u, "id");
    user.name = text(u, "global_name");
    if (user.name.empty())
        user.name = text(u, "username");
    const std::string avatar = text(u, "avatar");
    if (!avatar.empty())
        user.avatar_url = "https://cdn.discordapp.com/avatars/" + user.id + "/" + avatar + ".png?size=128";
    else if (!user.id.empty())
    {
        // No picture of their own: Discord's default for the account, as the official client shows.
        const unsigned long long id = std::strtoull(user.id.c_str(), nullptr, 10);
        user.avatar_url = "https://cdn.discordapp.com/embed/avatars/" + std::to_string((id >> 22) % 6) + ".png";
    }
    user.art = art_for(user.id, kAvatarArt);
    return user;
}

// Role and channel names by id for readable(), refreshed with each /api/chat.
// ponytail: one global map behind a mutex; readable() runs on two threads.
std::mutex g_names_mutex;
std::unordered_map<std::string, std::string> g_names;

std::string name_of(const std::string &id, const std::string &fallback)
{
    std::lock_guard<std::mutex> lock(g_names_mutex);
    const auto it = g_names.find(id);
    return it == g_names.end() ? fallback : it->second;
}

// Discord markup as people read it: <:name:id> and <a:name:id> become :name:,
// <@id> becomes @name (from the message's mentions), <@&id> @role, <#id> #channel.
// emojis: when given, server emoji become kEmojiMark (drawn as pictures) and
// are listed there in order; else they read as :name:.
std::string readable(const std::string &content, const json &m, std::vector<Emoji> *emojis = nullptr)
{
    std::string out;
    out.reserve(content.size());
    for (std::size_t i = 0; i < content.size();)
    {
        // A Unicode emoji: a mark too, drawn in colour from the baked set or Twemoji.
        if (const std::size_t n = emojis ? emoji_length(content, i) : 0)
        {
            emojis->push_back({std::string(), content.substr(i, n)});
            out += kEmojiMark;
            i += n;
            continue;
        }
        const std::size_t close = content[i] == '<' ? content.find('>', i) : std::string::npos;
        if (close == std::string::npos || close - i > 96)
        {
            out += content[i++];
            continue;
        }
        const std::string tag = content.substr(i + 1, close - i - 1);
        std::string shown;
        if (tag.rfind(":", 0) == 0 || tag.rfind("a:", 0) == 0)
        {
            const std::size_t start = tag.find(':') + 1;
            const std::size_t end = tag.find(':', start);
            if (end != std::string::npos)
            {
                shown = ":" + tag.substr(start, end - start) + ":";
                if (emojis && end + 1 < tag.size())
                {
                    emojis->push_back({tag.substr(end + 1), tag.substr(start, end - start)});
                    shown = kEmojiMark;
                }
            }
        }
        else if (tag.rfind("@&", 0) == 0)
            shown = "@" + name_of(tag.substr(2), "role");
        else if (tag.rfind("@", 0) == 0)
        {
            const std::string id = tag.substr(tag.rfind("@!", 0) == 0 ? 2 : 1);
            shown = "@user";
            if (m.contains("mentions") && m["mentions"].is_array())
                for (const json &u : m["mentions"])
                    if (text(u, "id") == id)
                        shown = "@" + user_from(u).name;
        }
        else if (tag.rfind("#", 0) == 0)
            shown = "#" + name_of(tag.substr(1), "channel");
        if (shown.empty())
        {
            out += content[i++];
            continue;
        }
        out += shown;
        i = close + 1;
    }
    // [text](https://...) reads as its text; "# ", "## ", "### " and "-# " open headings and small print.
    // R20-3: the place of "](" is kept until it is passed: one search serves every "[" before it.
    // ponytail: size guard for the erases; longer texts keep their links as written.
    constexpr std::size_t kLinkScanMax = 16384;
    std::size_t mid = 0, end = 0, newline = 0;
    for (std::size_t open = out.size() <= kLinkScanMax ? out.find('[') : std::string::npos;
         open != std::string::npos; open = out.find('[', open + 1))
    {
        if (mid <= open)
        {
            mid = out.find("](", open);
            end = mid == std::string::npos ? mid : out.find(')', mid);
            if (end == std::string::npos)
                break; // no link from here on
            newline = std::string_view(out).substr(open, mid - open).rfind('\n');
            newline = newline == std::string_view::npos ? 0 : open + newline; // the last one before "]("
        }
        if (newline > open || out.compare(mid + 2, 4, "http") != 0)
            continue;
        out.erase(mid, end + 1 - mid);
        out.erase(open, 1);
        mid = 0; // places after this have moved
    }
    for (std::size_t line = 0; line < out.size();)
    {
        for (const char *marker : {"### ", "## ", "# ", "-# "})
            if (out.compare(line, std::strlen(marker), marker) == 0)
            {
                out.erase(line, std::strlen(marker));
                break;
            }
        const std::size_t next = out.find('\n', line);
        line = next == std::string::npos ? out.size() : next + 1;
    }
    // \* \` \# ...: escaped, shown as typed. Mark them so the passes below keep them.
    for (std::size_t i = 0; i + 1 < out.size(); ++i)
        if (out[i] == '\\' && std::ispunct(static_cast<unsigned char>(out[i + 1])))
        {
            out[i++] = '\x01';
            out[i] = static_cast<char>(out[i] | 0x80); // hidden from the marker passes until restored
        }
    // Markdown markers read as noise without styling: drop the paired ones.
    // ponytail: no bold/italic/code styling yet; draw runs with the semibold and mono faces later.
    for (const char *marker : {"**", "__", "~~", "||", "```", "`"})
    {
        const std::string mk = marker;
        std::size_t first = out.find(mk);
        while (first != std::string::npos)
        {
            const std::size_t second = out.find(mk, first + mk.size());
            if (second == std::string::npos)
                break;
            out.erase(second, mk.size());
            out.erase(first, mk.size());
            first = out.find(mk, second - mk.size());
        }
    }
    // *italic* and _italic_: only hugging a word, so 2*3*4 and snake_case stay.
    for (const char mk : {'*', '_'})
        for (std::size_t first = out.find(mk); first != std::string::npos; first = out.find(mk, first + 1))
        {
            const std::size_t second = out.find(mk, first + 1);
            if (second == std::string::npos)
                break;
            const bool hugs = second > first + 1 && out[first + 1] != ' ' && out[second - 1] != ' ' &&
                              (first == 0 || !std::isalnum(static_cast<unsigned char>(out[first - 1]))) &&
                              (second + 1 >= out.size() || !std::isalnum(static_cast<unsigned char>(out[second + 1])));
            if (!hugs)
                continue;
            out.erase(second, 1);
            out.erase(first, 1);
        }
    for (std::size_t i = 0; i + 1 < out.size(); ++i)
        if (out[i] == '\x01')
            out[i + 1] = static_cast<char>(out[i + 1] & 0x7f);
    out.erase(std::remove(out.begin(), out.end(), '\x01'), out.end());
    return out;
}

// Puts a text of ours in the message, in the language shown now. with: its {0}, or what follows it.
static void say_notice(Message &m, const char *text, const std::string &with = {})
{
    m.content = Tf(text, {with});
    if (std::strstr(text, "{0}") == nullptr)
        m.content += with;
    m.notice = text;
    m.notice_with = with;
}

bool mentions_me(const json &m, const std::string &author_id, const std::string &me_id)
{
    return author_id != me_id && m.contains("mentions") && m["mentions"].is_array() &&
           std::any_of(m["mentions"].begin(), m["mentions"].end(), [&](const json &u) { return text(u, "id") == me_id; });
}

// What came in for a channel while it was not loaded, taken out of the servers' lists.
std::vector<Message> take_live(Snapshot &s, const std::string &channel_id)
{
    std::vector<Message> out;
    const auto ours = [&](const Message &m) { return m.channel_id == channel_id; };
    for (auto &[guild, list] : s.live)
        if (std::any_of(list->begin(), list->end(), ours))
        {
            std::copy_if(list->begin(), list->end(), std::back_inserter(out), ours);
            std::erase_if(edit_list(list), ours);
        }
    return out;
}

std::vector<Attachment> attachments_from(const json &m)
{
    std::vector<Attachment> out;
    if (m.contains("attachments") && m["attachments"].is_array())
        for (const json &a : m["attachments"])
        {
            Attachment att;
            att.name = text(a, "filename");
            att.url = text(a, "proxy_url");
            if (att.url.empty())
                att.url = text(a, "url");
            att.image = text(a, "content_type").rfind("image/", 0) == 0;
            if (att.image)
            {
                // A small preview from the media proxy, and a screen-sized copy at the
                // picture's own aspect (at most 1760x860) for the full-screen view. The proxy
                // answers in WebP unless told otherwise, which stb_image cannot read: a PNG
                // preview (sharp text in screenshots), a JPEG full-size copy (a tenth the bytes).
                const std::string join = (att.url.find('?') == std::string::npos ? "?" : "&") + std::string("format=");
                const double w = num(a, "width", 0.0), h = num(a, "height", 0.0);
                if (std::isfinite(w) && std::isfinite(h) && w > 0 && h > 0)
                {
                    const double scale = std::min({1.0, 1760.0 / w, 860.0 / h});
                    att.full_url = att.url + join + "jpeg&width=" + std::to_string(clamp_num(w * scale, 0)) +
                                   "&height=" + std::to_string(clamp_num(h * scale, 0));
                }
                else
                    att.full_url = att.url + join + "jpeg&width=1760";
                att.url += join + "png&width=440&height=248";
            }
            const double size = num(a, "size", 0.0);
            char sz[32];
            std::snprintf(sz, sizeof sz, size >= 1048576 ? "%.1f MB" : "%.0f KB",
                          size >= 1048576 ? size / 1048576 : size / 1024);
            att.size_text = sz;
            att.art = art_for(att.name, kSceneArt);
            out.push_back(att);
        }
    return out;
}

Message message_from(const json &m, const std::string &me_id)
{
    Message out;
    out.id = text(m, "id");
    out.channel_id = text(m, "channel_id");
    out.raw = text(m, "content");
    out.content = readable(out.raw, m, &out.emojis);
    out.time_ms = snowflake_ms(out.id);
    // Messages without text of their own: say what they are.
    const int type = clamp_num(num(m, "type", 0.0), 0);
    if (type == 7)
        say_notice(out, TN("joined the server. \xF0\x9F\x91\x8B"));
    else if (type == 6)
        say_notice(out, TN("pinned a message."));
    else if (type >= 8 && type <= 11)
        say_notice(out, TN("boosted the server."));
    else if (type == 3)
        say_notice(out, TN("started a call. \xF0\x9F\x93\x9E"));
    else if (type == 1 || type == 2)
        say_notice(out, type == 1 ? TN("added someone to the group.") : TN("left the group."));
    else if (type == 4 || type == 5)
        say_notice(out, TN("changed the name or icon."));
    else if (type == 18)
        say_notice(out, TN("started a thread."));
    if (m.contains("sticker_items") && m["sticker_items"].is_array())
        for (const json &st : m["sticker_items"])
            if (st.is_object() && !text(st, "id").empty())
                out.stickers.push_back({text(st, "id"), text(st, "name"),
                                        clamp_num(num(st, "format_type", 1.0), 1)});
    if (out.content.empty() && m.contains("embeds") && m["embeds"].is_array() && !m["embeds"].empty())
    {
        const std::string title = text(m["embeds"][0], "title");
        say_notice(out, title.empty() ? TN("[Embed]") : TN("[Embed: {0}]"), title);
    }
    // A forwarded message carries its text in a snapshot of the original.
    if (out.content.empty() && m.contains("message_snapshots") && m["message_snapshots"].is_array() &&
        !m["message_snapshots"].empty() && m["message_snapshots"][0].contains("message"))
    {
        const json &original = m["message_snapshots"][0]["message"];
        const std::string text_of = readable(text(original, "content"), original);
        say_notice(out, TN("\xE2\x86\xAA Forwarded"), text_of.empty() ? std::string() : ": " + text_of);
    }
    if (out.content.empty() && out.attachments.empty() && out.stickers.empty() &&
        !(m.contains("attachments") && !m["attachments"].empty()))
        say_notice(out, type != 0 ? TN("[Discord notice]") : TN("[A message this app cannot show yet]"));
    if (m.contains("author") && m["author"].is_object())
    {
        out.author_id = text(m["author"], "id");
        const User author = user_from(m["author"]);
        out.author_name = author.name;
        out.author_avatar_url = author.avatar_url;
    }
    out.edited = m.contains("edited_timestamp") && m["edited_timestamp"].is_string();
    out.mentions_me = mentions_me(m, out.author_id, me_id);
    if (m.contains("referenced_message") && m["referenced_message"].is_object())
    {
        const json &r = m["referenced_message"];
        out.reply_text = readable(text(r, "content"), r);
        if (r.contains("author") && r["author"].is_object())
            out.reply_author = user_from(r["author"]).name;
    }
    out.attachments = attachments_from(m);
    if (m.contains("reactions") && m["reactions"].is_array())
        for (const json &r : m["reactions"])
        {
            Reaction reaction;
            if (r.contains("emoji") && r["emoji"].is_object())
            {
                reaction.emoji_id = text(r["emoji"], "id");
                reaction.emoji = reaction.emoji_id.empty() ? text(r["emoji"], "name") : ":" + text(r["emoji"], "name") + ":";
            }
            reaction.count = clamp_num(num(r, "count", 0.0), 0);
            reaction.me = flag(r, "me", false);
            if (reaction.count > 0 && !reaction.emoji.empty())
                out.reactions.push_back(reaction);
        }
    return out;
}

bool person_audio(const json &j, PersonAudio &out)
{
    const double volume = num(j, "volume", -1);
    if (volume < 0 || volume > 200 || std::floor(volume) != volume || !j.contains("muted") || !j["muted"].is_boolean())
        return false;
    out = {static_cast<int>(volume), j["muted"].get<bool>()};
    return true;
}

VoiceState voice_state_of(const std::string &state)
{
    if (state == "joining")
        return VoiceState::joining;
    if (state == "connecting")
        return VoiceState::connecting;
    if (state == "securing")
        return VoiceState::securing;
    if (state == "connected")
        return VoiceState::connected;
    if (state == "error")
        return VoiceState::error;
    return VoiceState::idle;
}

// The room's name, server and member count for the voice screens: a guild room
// by its channel id, a DM call by the group or the other person's name.
void resolve_voice(Snapshot &s)
{
    Voice &v = s.voice;
    // Speaking rings: on the seats in our room, and on the account and friends (Home rows).
    if (const auto room = s.seats.find(v.channel_id); room != s.seats.end())
        for (VoiceSeat &seat : room->second)
            seat.speaking = v.speaking.count(seat.user_id) > 0;
    s.me.speaking = v.speaking.count(s.me.id) > 0;
    for (User &u : s.friends)
        u.speaking = v.speaking.count(u.id) > 0;
    v.room_name.clear();
    v.guild_name.clear();
    v.member_count = 0;
    if (!v.active())
        return;
    const auto seats = s.seats.find(v.channel_id);
    v.member_count = seats == s.seats.end() ? 0 : static_cast<int>(seats->second.size());
    for (const Guild &g : s.guilds)
        for (const Room &r : g.rooms)
            if (r.id == v.channel_id)
            {
                v.room_name = r.name;
                v.guild_name = g.name;
            }
    if (const Conversation *group = find_group(s, v.channel_id))
        v.room_name = group->title;
    if (v.room_name.empty())
        for (const auto &[user_id, channel] : s.dm_by_user)
            if (channel == v.channel_id)
                if (const User *u = find_user(s, user_id))
                    v.room_name = u->name;
}

// Rebuilds the account part of s from /api/chat, keeping loaded messages and mentions.
void apply_tree(Snapshot &s, const json &t)
{
    std::map<std::string, User> users;
    if (t.contains("users") && t["users"].is_object())
        for (const auto &[id, u] : t["users"].items())
            users[id] = user_from(u);
    const json &me = t.contains("me") ? t["me"] : json::object();
    s.me = user_from(me);
    s.me.presence = Presence::online;
    s.nitro = me.contains("premium_type") && me["premium_type"].is_number() && me["premium_type"].get<double>() > 0;
    const json &presence = t.contains("presence") ? t["presence"] : json::object();
    const json &voice = t.contains("voice") ? t["voice"] : json::object();
    const json &reads = t.contains("reads") ? t["reads"] : json::object();

    // Rooms by channel id, to name a friend's room and to list live rooms.
    struct RoomRef
    {
        std::string guild_id, guild_name, name;
    };
    std::map<std::string, RoomRef> rooms;
    s.guilds.clear();
    s.live_rooms.clear();
    std::vector<Conversation> recent;
    s.unread_total = 0;
    auto read_of = [&reads](const std::string &channel, const std::string &last_message) {
        std::pair<bool, int> out{false, 0};
        const auto r = reads.find(channel);
        if (r == reads.end())
            return out;
        out.second = mention_count(*r);
        const std::string last_read = text(*r, "last_read");
        out.first = !last_message.empty() && snowflake(last_message) > snowflake(last_read);
        return out;
    };

    if (t.contains("guilds") && t["guilds"].is_array())
        for (const json &g : t["guilds"])
        {
            Guild guild;
            guild.id = text(g, "id");
            guild.name = text(g, "name");
            const std::string icon = text(g, "icon");
            if (!icon.empty())
                guild.icon_url = "https://cdn.discordapp.com/icons/" + guild.id + "/" + icon + ".png?size=128";
            if (const std::string banner = text(g, "banner"); !banner.empty())
                guild.banner_url = "https://cdn.discordapp.com/banners/" + guild.id + "/" + banner + ".png?size=600";
            else if (const std::string splash = text(g, "splash"); !splash.empty())
                guild.banner_url = "https://cdn.discordapp.com/splashes/" + guild.id + "/" + splash + ".png?size=640";
            guild.members = clamp_num(num(g, "member_count", 0.0), 0);
            if (g.contains("emojis") && g["emojis"].is_array())
                for (const json &e : g["emojis"])
                    if (e.is_object() && !text(e, "id").empty())
                        guild.emojis.push_back({text(e, "id"), text(e, "name"),
                                                e.contains("animated") && e["animated"].is_boolean() && e["animated"].get<bool>(),
                                                !(e.contains("available") && e["available"].is_boolean()) ||
                                                    e["available"].get<bool>()}); // null: the core had none
            if (g.contains("stickers") && g["stickers"].is_array())
                for (const json &st : g["stickers"])
                    if (st.is_object() && !text(st, "id").empty())
                        guild.stickers.push_back(
                            {text(st, "id"), text(st, "name"),
                             clamp_num(num(st, "format_type", 1.0), 1),
                             !(st.contains("available") && st["available"].is_boolean()) ||
                                 st["available"].get<bool>()});
            {
                std::lock_guard<std::mutex> lock(g_names_mutex);
                if (g.contains("roles") && g["roles"].is_object())
                    for (const auto &[id, name] : g["roles"].items())
                        if (name.is_string())
                            g_names[id] = name.get<std::string>();
                if (g.contains("channels") && g["channels"].is_array())
                    for (const json &c : g["channels"])
                        g_names[text(c, "id")] = text(c, "name");
            }
            if (g.contains("channels"))
            {
                // Discord's order: channels without a category first, then each
                // category by its position, channels by theirs within it.
                std::map<std::string, std::pair<double, std::string>> categories;
                for (const json &c : g["channels"])
                    if (clamp_num(num(c, "type", 0.0), 0) == 4)
                        categories[text(c, "id")] = {num(c, "position", 0.0), text(c, "name")};
                std::vector<std::pair<std::pair<double, double>, Channel>> ordered;
                for (const json &c : g["channels"])
                {
                    const int type = clamp_num(num(c, "type", 0.0), 0);
                    if (type == 4) // categories only group channels
                        continue;
                    Channel ch;
                    ch.id = text(c, "id");
                    ch.name = text(c, "name");
                    ch.topic = text(c, "topic");
                    ch.can_send = flag(c, "can_send", true);
                    ch.kind = type == 5 ? ChannelKind::announcement : ChannelKind::text;
                    const std::string last = text(c, "last_message_id");
                    ch.last_ms = snowflake_ms(last);
                    const auto parent = categories.find(text(c, "parent_id"));
                    const double category_pos = parent == categories.end() ? -1.0 : parent->second.first;
                    if (parent != categories.end())
                        ch.category = parent->second.second;
                    const auto [has_unread, mentions] = read_of(ch.id, last);
                    ch.has_unread = has_unread;
                    ch.unread = mentions;
                    ch.mentioned = mentions > 0;
                    guild.unread += mentions;
                    if (has_unread || mentions > 0)
                    {
                        Conversation conv;
                        conv.type = type;
                        conv.channel_id = ch.id;
                        conv.guild_id = guild.id;
                        conv.title = mentions > 0 ? Tf("@you in {0}", {"#" + ch.name}) : "#" + ch.name;
                        conv.preview = guild.name;
                        conv.time_ms = snowflake_ms(last);
                        conv.unread = mentions;
                        conv.mention = mentions > 0;
                        recent.push_back(std::move(conv));
                    }
                    ordered.emplace_back(std::make_pair(category_pos, num(c, "position", 0.0)), ch);
                }
                std::stable_sort(ordered.begin(), ordered.end(),
                                 [](const auto &a, const auto &b) { return a.first < b.first; });
                for (auto &[pos, ch] : ordered)
                    guild.channels.push_back(std::move(ch));
            }
            if (g.contains("rooms"))
                for (const json &r : g["rooms"])
                {
                    Room room;
                    room.id = text(r, "id");
                    room.name = text(r, "name");
                    room.guild_id = guild.id;
                    room.guild_name = guild.name;
                    rooms[room.id] = {guild.id, guild.name, room.name};
                    const auto states = voice.find(room.id);
                    if (states != voice.end() && states->is_array() && !states->empty())
                    {
                        for (const json &st : *states)
                            room.member_ids.push_back(text(st, "user_id"));
                        room.member_count = static_cast<int>(room.member_ids.size());
                        s.live_rooms.push_back(room);
                    }
                    guild.rooms.push_back(room);
                }
            s.guilds.push_back(std::move(guild));
        }
    std::sort(s.live_rooms.begin(), s.live_rooms.end(),
              [](const Room &a, const Room &b) { return a.member_count > b.member_count; });

    // Friends with presence and the room they are in.
    std::map<std::string, std::string> in_room;
    for (const auto &[channel, states] : voice.items())
        if (states.is_array())
            for (const json &st : states)
                in_room[text(st, "user_id")] = channel;
    s.friends.clear();
    s.friends_online = 0;
    if (t.contains("friends") && t["friends"].is_array())
        for (const json &id_json : t["friends"])
        {
            const std::string id = id_json.is_string() ? id_json.get<std::string>() : std::string();
            User u = users.count(id) ? users[id] : User{};
            u.id = id;
            u.is_friend = true;
            u.art = art_for(id, kAvatarArt);
            const auto p = presence.find(id);
            if (p != presence.end())
            {
                u.presence = presence_of(text(*p, "status"));
                u.activity = text(*p, "activity");
                if (!u.activity.empty())
                    u.activity = Tf("Playing {0}", {u.activity});
            }
            const auto room = in_room.find(id);
            if (room != in_room.end() && rooms.count(room->second))
                u.voice_room = rooms[room->second].name;
            if (u.presence != Presence::offline)
                ++s.friends_online;
            s.friends.push_back(u);
        }
    // Other people seen in rooms or DMs, so avatars and names resolve.
    for (const auto &[id, u] : users)
    {
        const bool known = id == s.me.id || std::any_of(s.friends.begin(), s.friends.end(),
                                                         [&](const User &f) { return f.id == id; });
        if (!known)
        {
            User other = u;
            other.presence = Presence::offline;
            s.friends.push_back(other); // offline: Home rows skip them, lookups find them
        }
    }

    // Direct messages, including every group even when it has no messages.
    if (t.contains("dms") && t["dms"].is_array())
        for (const json &d : t["dms"])
        {
            Conversation conv;
            conv.channel_id = text(d, "id");
            conv.type = clamp_num(num(d, "type", 1.0), 1);
            const std::string last = text(d, "last_message_id");
            conv.time_ms = snowflake_ms(last);
            std::string name = text(d, "name");
            if (d.contains("recipient_ids") && d["recipient_ids"].is_array())
                for (const json &rid : d["recipient_ids"])
                {
                    if (!rid.is_string())
                        continue;
                    const std::string id = rid.get<std::string>();
                    if (!id.empty() && id != s.me.id)
                        conv.recipient_ids.push_back(id);
                }
            auto &ids = conv.recipient_ids;
            std::sort(ids.begin(), ids.end());
            ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
            if (name.empty())
                for (const std::string &id : ids)
                    if (users.count(id) && !users[id].name.empty())
                        name += (name.empty() ? "" : ", ") + users[id].name;
            conv.title = name.empty() ? std::string(T("Direct message")) : name;
            if (conv.type == 1 && !ids.empty())
            {
                conv.user_id = ids.front();
                s.dm_by_user[conv.user_id] = conv.channel_id;
            }
            const auto [has_unread, mentions] = read_of(conv.channel_id, last);
            conv.unread = has_unread ? std::max(1, mentions) : 0;
            conv.preview = has_unread ? T("New messages") : T("Direct message");
            recent.push_back(std::move(conv));
        }

    // Who is in each voice channel and DM call, for the voice screens.
    s.seats.clear();
    for (const auto &[channel, states] : voice.items())
    {
        std::vector<VoiceSeat> &seats = s.seats[channel];
        if (states.is_array())
            for (const json &st : states)
                seats.push_back({text(st, "user_id"), flag(st, "self_mute", false), flag(st, "self_deaf", false), false,
                                 flag(st, "self_stream", false), flag(st, "self_video", false)});
    }
    // DM calls going on or ringing; a ring lists the people it still rings.
    s.calls.clear();
    if (t.contains("calls") && t["calls"].is_object())
        for (const auto &[channel, c] : t["calls"].items())
        {
            Call call;
            call.channel_id = channel;
            call.time_ms = snowflake_ms(text(c, "message_id"));
            for (const auto &[user_id, dm] : s.dm_by_user)
                if (dm == channel)
                    call.peer_id = user_id;
            if (c.contains("ringing") && c["ringing"].is_array())
                for (const json &id : c["ringing"])
                    if (id.is_string())
                        call.ringing.push_back(id.get<std::string>());
            s.calls.push_back(call);
        }

    // Unread first, then newest message. Keep the first eight and every remaining group.
    auto waiting = [](const Conversation &c) { return !c.guild_id.empty() || c.unread > 0; };
    std::stable_sort(recent.begin(), recent.end(), [&](const Conversation &a, const Conversation &b) {
        return waiting(a) != waiting(b) ? waiting(a) : a.time_ms > b.time_ms;
    });
    s.recent.clear();
    std::set<std::string> seen;
    for (Conversation &c : recent)
    {
        if (c.channel_id.empty() || !seen.insert(c.channel_id).second)
            continue;
        if (waiting(c)) // only unread guild channels are candidates
            ++s.unread_total;
        if (s.recent.size() < 8 || c.type == 3)
            s.recent.push_back(std::move(c));
    }

    // Calls precede the already sorted server rooms. Only voice seats are connected.
    std::vector<Room> groups;
    for (const Call &call : s.calls)
        if (const Conversation *group = find_group(s, call.channel_id))
        {
            Room room;
            room.id = call.channel_id;
            room.name = group->title;
            if (const auto seats = s.seats.find(room.id); seats != s.seats.end())
                for (const VoiceSeat &seat : seats->second)
                    room.member_ids.push_back(seat.user_id);
            room.member_count = static_cast<int>(room.member_ids.size());
            groups.push_back(std::move(room));
        }
    std::stable_sort(groups.begin(), groups.end(), [&](const Room &a, const Room &b) {
        return call_in(s, a.id)->time_ms > call_in(s, b.id)->time_ms;
    });
    s.live_rooms.insert(s.live_rooms.begin(), groups.begin(), groups.end());
    share_pictures(s);
    // The voice state itself comes from /api/voice (poll_voice); here only its names.
    resolve_voice(s);
}

} // namespace

// ---- client thread -------------------------------------------------------------

Client::~Client()
{
    stop_ = true;
    if (started_)
        pthread_join(thread_, nullptr);
    for (int i = 0; i < images_started_; ++i)
        pthread_join(image_threads_[i], nullptr);
    if (events_started_)
        pthread_join(events_thread_, nullptr);
}

// pthread rather than std::thread, as spot5 does on the console.
void Client::start()
{
    // The core may close a connection mid-request; that is an error to retry, not SIGPIPE.
    std::signal(SIGPIPE, SIG_IGN);
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 1u << 20); // JSON parsing of a large account
    started_ = pthread_create(
                   &thread_, &attr,
                   [](void *self) -> void * {
                       static_cast<Client *>(self)->run();
                       return nullptr;
                   },
                   this) == 0;
    events_started_ = pthread_create(
                          &events_thread_, &attr,
                          [](void *self) -> void * {
                              static_cast<Client *>(self)->run_events();
                              return nullptr;
                          },
                          this) == 0;
    for (pthread_t &t : image_threads_)
        images_started_ += pthread_create(
                               &t, &attr,
                               [](void *self) -> void * {
                                   static_cast<Client *>(self)->run_images();
                                   return nullptr;
                               },
                               this) == 0;
    pthread_attr_destroy(&attr);
    if (!started_ || !images_started_ || !events_started_)
        hui::sys::log("[CLIENT] could not start its threads");
}

static bool account_owned(Request::Kind kind)
{
    using K = Request::Kind;
    switch (kind)
    {
    case K::open_channel: case K::load_older: case K::send: case K::react: case K::open_dm:
    case K::prefetch: case K::edit: case K::remove: case K::voice_join: case K::voice_call:
    case K::voice_answer: case K::voice_decline: case K::voice_broadcast: case K::sign_out:
    case K::voice_person: case K::watch_open: case K::watch_close: case K::mark_read:
    case K::browser_login: case K::browser_cancel: case K::link_login: case K::link_browser: case K::captcha_browser: case K::qr_login:
    case K::login_keep: case K::login_other: case K::qr_restart:
        return true;
    default:
        return false; // console-side work (headset, prefs, updates, quit) stays
    }
}

// The core's states while nobody is signed in.
static bool login_state(const std::string &s)
{
    return s == "link" || s == "link_wait" || s == "confirm" || s == "login" || s == "scanned" || s == "browser";
}

void Client::submit(const Request &incoming)
{
    if (incoming.kind == Request::Kind::watch_volume) // one stream at a time: its volume is a setting
    {
        Request volume = incoming;
        volume.kind = Request::Kind::set_pref;
        volume.content = "stream_volume";
        volume.user_id.clear(); // a setting belongs to who plays here, not to whose stream it is
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (incoming.account != account_) // the one who set it is gone
                return;
            if (snapshot_.prefs.user >= -1)
                volume.user_id = std::to_string(snapshot_.prefs.user);
        }
        return submit(volume);
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (account_owned(incoming.kind) && incoming.account != account_)
        return;
    if (incoming.kind == Request::Kind::mark_read) // read_seen sends it, not for every message
    {
        seen_ = incoming;
        seen_.me = snapshot_.me.id;
        return;
    }
    if (incoming.kind == Request::Kind::voice_person)
    {
        if (incoming.user_id.empty() || incoming.user_id == snapshot_.me.id)
            return;
        // Append the latest edit at the tail so replies stay in person_seq order across users.
        std::erase_if(queue_, [&](const Request &r) {
            return r.kind == incoming.kind && r.account == incoming.account && r.user_id == incoming.user_id;
        });
    }
    if (incoming.kind == Request::Kind::remoteplay_activate)
    {
        if (snapshot_.activation == Activation::running)
            return;
        snapshot_.activation = Activation::running;
        snapshot_.activation_error.clear();
        publish();
    }
    if (incoming.kind == Request::Kind::remoteplay_enable)
    {
        if (snapshot_.remoteplay_enabling)
            return;
        snapshot_.remoteplay_enabling = true;
        publish();
    }
    if (incoming.kind == Request::Kind::recheck_health)
    {
        // Coalesce console-side reruns; update_health prioritizes them after startup.
        if (!health_recheck_)
            queue_.push_back(incoming);
        health_recheck_ = true;
        snapshot_.health.running = true;
        publish();
        return;
    }
    Request request = incoming;
    request.me = snapshot_.me.id;
    // Show a sent message at once; the gateway's echo (same nonce) replaces it.
    if (request.kind == Request::Kind::send)
    {
        static std::uint64_t sequence = 0;
        // A snowflake-shaped nonce, as the official client sends.
        request.nonce = std::to_string(((static_cast<std::uint64_t>(now_ms()) - 1420070400000ull) << 22) +
                                       (++sequence & 0x3fffff));
        Message m;
        m.id = "pending-" + request.nonce;
        m.nonce = request.nonce;
        m.channel_id = request.channel_id;
        m.author_id = snapshot_.me.id;
        m.raw = request.content;
        m.content = readable(m.raw, json::object(), &m.emojis); // drawn as the echo will be
        if (!request.sticker_id.empty())
            m.stickers.push_back({request.sticker_id, request.sticker_name, request.sticker_format});
        m.time_ms = now_ms();
        m.pending = true;
        const bool first = snapshot_.messages.count(request.channel_id) == 0;
        std::vector<Message> &ms = edit_messages(snapshot_, request.channel_id);
        if (first) // its news go into this list from now on: those from before belong there too
            ms = take_live(snapshot_, request.channel_id);
        for (const Message &original : ms)
            if (!request.reply_to.empty() && original.id == request.reply_to)
            {
                m.reply_author = original.author_name;
                m.reply_text = original.content;
                if (const User *u = find_user(snapshot_, original.author_id))
                    m.reply_author = u->name;
            }
        ms.push_back(m);
        publish();
    }
    queue_.push_back(request);
}

bool Client::take(Snapshot &out)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (taken_ == version_)
        return false;
    out = snapshot_;
    taken_ = version_;
    return true;
}

std::int32_t Client::console_user()
{
    std::lock_guard<std::mutex> lock(mutex_);
    return snapshot_.console_user;
}

void Client::replace_snapshot(Snapshot &&next)
{
    // These belong to the console. A request can also arrive while poll_chat builds its copy.
    next.health = std::move(snapshot_.health);
    next.activation = snapshot_.activation;
    next.activation_error = std::move(snapshot_.activation_error);
    next.remoteplay_enabling = snapshot_.remoteplay_enabling;
    snapshot_ = std::move(next);
}

void Client::publish()
{
    snapshot_.account = account_;
    snapshot_.now_ms = now_ms();
    ++version_;
}

std::int64_t Client::monotonic_ms() const
{
    return steady_clock_ ? steady_clock_() : steady_ms();
}

const std::string &Client::expected_version() const
{
    return bundled_version_override_.empty() ? bundled_version() : bundled_version_override_;
}

void Client::set_front(bool front)
{
    g_front = front;
}

bool Client::front() const
{
    return g_front;
}

void Client::test_notice(const std::string &text)
{
    std::lock_guard<std::mutex> lock(mutex_);
    Notice n;
    n.seq = ++notice_seq_;
    n.channel_id = "test";
    n.author = snapshot_.me;
    n.title = snapshot_.me.name + " (test)";
    n.text = text;
    n.kind = 3;
    n.for_me = true;
    snapshot_.notices.push_back(std::move(n));
    if (snapshot_.notices.size() > 8)
        snapshot_.notices.erase(snapshot_.notices.begin());
    publish();
}

void Client::want_image(const std::string &url)
{
    std::lock_guard<std::mutex> lock(mutex_);
    image_queue_.push_back(url);
}


std::vector<Image> Client::take_images()
{
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<Image> out;
    out.swap(images_);
    return out;
}

// Everything queued, newest asks first (what is on screen now).
void Client::fetch_images()
{
    for (;;)
    {
        Image image;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (image_queue_.empty())
                return;
            image.url = image_queue_.back();
            image_queue_.pop_back();
        }
        std::string query;
        for (const unsigned char c : image.url)
        {
            if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~')
                query += static_cast<char>(c);
            else
            {
                char hex[4];
                std::snprintf(hex, sizeof hex, "%%%02X", c);
                query += hex;
            }
        }
        const Reply reply = http(port_, "GET", "/api/image?url=" + query);
        const std::string log_url = image.url.substr(0, image.url.find_first_of("?#"));
        const bool lottie = image.url.find("/stickers/") != std::string::npos && image.url.find(".json") != std::string::npos;
        const bool gif = image.url.find("/stickers/") != std::string::npos && image.url.find(".gif") != std::string::npos;
        if (reply.status == 200 && (lottie || gif))
        {
            // A sticker: its frames, as one sheet.
            FrameSheet frames;
            const bool still = image.url.find("?still") != std::string::npos; // a picker preview: one small frame
            const std::int64_t started = now_ms();
            if (lottie ? render_lottie(reply.body, still ? 96 : kStickerPixels, frames, still ? 1 : 48)
                       : decode_gif(reply.body, frames))
            {
                hui::sys::log("[CLIENT] sticker %s: %d frames in %lld ms", log_url.c_str(), frames.frames,
                              static_cast<long long>(now_ms() - started));
                image.w = frames.w, image.h = frames.h;
                image.frames = frames.frames, image.columns = frames.columns, image.fps = frames.fps;
                image.rgba = std::move(frames.rgba);
            }
        }
        else if (reply.status == 200)
        {
            int n = 0;
            if (std::uint8_t *px = stbi_load_from_memory(reinterpret_cast<const std::uint8_t *>(reply.body.data()),
                                                         static_cast<int>(reply.body.size()), &image.w, &image.h, &n, 4))
            {
                image.rgba.assign(px, px + static_cast<std::size_t>(image.w) * image.h * 4);
                stbi_image_free(px);
            }
            else
                image.w = image.h = 0;
        }
        if (image.rgba.empty()) // its stand-in shows until the app asks again (10 s on): say why
            hui::sys::log("[CLIENT] image failed (%d, %zu bytes): %s", reply.status, reply.body.size(),
                          log_url.c_str());
        std::lock_guard<std::mutex> lock(mutex_);
        images_.push_back(std::move(image));
    }
}

void Client::run_images()
{
    while (!stop_)
    {
        if (ready_)
            guarded("images", [&] { fetch_images(); });
        usleep(50000);
    }
}

void Client::poll_health(bool recheck)
{
    const Reply reply = http(port_, recheck ? "POST" : "GET", "/api/health");
    last_health_ms_ = monotonic_ms();
    health_polled_ = true;
    std::lock_guard<std::mutex> lock(mutex_);
    // A failed transport must not erase the last usable diagnostics. A malformed
    // 200 is new diagnostic data: retain its rows and keep Continue disabled.
    Health parsed = reply.status == 200 ? parse_health(reply.body) : Health{};
    if (reply.status == 200)
        snapshot_.health = parsed; // even malformed: its rows may explain something
    // Only a readable answer resets the count; a failed rerun is retried after a second.
    if (parsed.valid)
        health_failures_ = 0;
    else if (++health_failures_ < kHealthTries)
        health_retry_post_ = health_retry_post_ || recheck;
    else
    {
        health_retry_post_ = false;
        // The core answers its state but cannot run its checks: something is wrong
        // with it, so sign-in waits until a restart fixes it.
        snapshot_.health = Health{};
        snapshot_.health.valid = true;
        snapshot_.health.checks.push_back(
            {"checks", HealthStatus::block, TN("Dcord couldn't run its checks. Restart Dcord."), "restart"});
    }
    // A press during this HTTP request, or a rerun to retry, keeps the checks running.
    if (health_recheck_ || health_retry_post_)
        snapshot_.health.running = true;
    publish();
}

void Client::update_health()
{
    // No core to ask yet, or it stopped answering its state: a silent core is the core
    // row's problem, not failed checks. A queued rerun waits in health_recheck_.
    if (g_core_startup.pending() || !core_connection_.has_state() || core_connection_.failures() > 0)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        health_failures_ = 0;
        return;
    }
    bool recheck, due;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        // A press goes at once; a failed rerun waits a second like any other poll.
        const std::int64_t now = monotonic_ms();
        recheck = health_recheck_ || (health_retry_post_ && now - last_health_ms_ >= 1000);
        health_recheck_ = false;
        if (recheck)
        {
            health_retry_post_ = false; // this POST is the rerun
            std::erase_if(queue_, [](const Request &request) {
                return request.kind == Request::Kind::recheck_health;
            });
        }
        // Fast while a run is under way, then every 10 s until signed in. A missing
        // endpoint stops the fast polls after kHealthTries.
        const bool running = checks_running(snapshot_.health) && health_failures_ < kHealthTries;
        due = !health_polled_ ||
              ((running || snapshot_.connection != Connection::ready) &&
               now - last_health_ms_ >= (running ? 1000 : 10000));
    }
    if (recheck || due)
        poll_health(recheck);
}

void Client::run()
{
    hui::sys::log("[CLIENT] start, core on 127.0.0.1:%d", port_);
    std::int64_t last_state = 0;
    while (!stop_)
    {
        guarded("client", [&] {
            const std::int64_t now = monotonic_ms();
            if (now - last_state >= (core_connection_.fast(steady_ms()) ? 200 : 1000))
            {
                poll_state();
                last_state = now;
            }
            // /api/voice also supplies Remote Play setup before System check and sign-in.
            // Poll quickly in a call (the speaking window is ~300 ms) or during setup.
            const Voice &voice = snapshot_.voice;
            const std::string &bt = snapshot_.bt.state;
            const std::string &ov = snapshot_.overlay_state;
            const bool busy = voice.active() || voice.pair_state == "pairing" ||
                              bt == "scanning" || bt == "connecting" || snapshot_.overlay_pick.result == "pending" ||
                              ov == "starting" || ov == "reloading";
            const std::int64_t voice_every = voice.state == VoiceState::connected ? 250 : busy ? 1000 : 4000;
            if (core_connection_.has_state() &&
                (!last_voice_ms_ || now - last_voice_ms_ >= voice_every))
                poll_voice();
            update_health();
            if (ready_)
            {
                // ponytail: 3 s cadence, 1 s after an event; a 304 makes either cheap.
                if (now - last_chat_ms_ >= 3000 || (chat_dirty_ && now - last_chat_ms_ >= 1000))
                    poll_chat();
                if (now - last_mentions_ms_ >= 30000)
                    poll_mentions();
                read_seen();
            }
            for (;;)
            {
                Request request;
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    if (queue_.empty())
                        break;
                    request = queue_.front();
                    queue_.pop_front();
                }
                const std::int64_t started = monotonic_ms();
                handle(request);
                if (monotonic_ms() - started > 1000) // another account may be signed in by now: ask first
                    break;
            }
        });
        usleep(core_connection_.fast(steady_ms()) ? 50000 : 250000);
    }
}

void Client::poll_state()
{
    if (g_core_startup.pending())
        return;
    // Client::start runs after main has finished its audio setup. The earlier
    // ensure_core probe must not release the core's deferred TV unmute.
    const Reply reply = http(port_, "GET", "/api/state?audio_ready=1");
    const json state = json::parse(reply.body, nullptr, false);
    const bool quitting = state.is_object() && flag(state, "quitting", false);
    using CoreReply = CoreConnection::Reply;
    const CoreReply kind = core_reply(reply, state);
    const auto decision = core_connection_.observe(kind, monotonic_ms());
    if (kind != CoreReply::responding)
        foreign_replies_ = 0;
    if (kind == CoreReply::responding && !core_connection_.quitting())
    {
        hui::sys::log("[CLIENT] /api/state answered %d", reply.status);
        const std::string failure = login_failure(true, key_error_, reply.status, reply.body);
        if (login_key_failure(failure))
        {
            std::lock_guard<std::mutex> lock(mutex_);
            snapshot_.core_error = failure;
            publish();
            foreign_replies_ = 0;
            return;
        }
        // A busy core answers 503 and a bad app key 400; one cut-off reply is no proof
        // either. Only a run of other answers means another program has the port.
        if (reply.status == 503 || reply.status == 400)
            foreign_replies_ = 0;
        else if (++foreign_replies_ >= 5)
        {
            std::lock_guard<std::mutex> lock(mutex_);
            snapshot_.connection = Connection::starting;
            snapshot_.waiting_title.clear();
            snapshot_.status_message = TN("Port 9041 is used by another program. Restart the console.");
            snapshot_.core_error = snapshot_.status_message;
            ready_ = false;
            publish();
        }
        return;
    }
    // A first connection needs no failure backoff. An established core keeps the
    // three-poll grace period. Neither path launches until connect is refused.
    if (decision.launch)
        start_core();
    std::unique_lock<std::mutex> lock(mutex_);
    if (!decision.accept_state)
    {
        if (!quitting && decision.reconnecting && core_connection_.failures() < 3 &&
            snapshot_.connection != Connection::starting)
            return;
        // No usable state yet means startup. A core this app replaced (or is retrying
        // to replace), or the sign-out, going away is also no drop.
        const bool updating = (replaced_core_ || replacing_core_) && monotonic_ms() - replaced_ms_ < 60000;
        snapshot_.connection = decision.reconnecting && !signing_out_ && !updating ? Connection::reconnecting
                                                                                      : Connection::starting;
        snapshot_.waiting_title = signing_out_ ? T("Signing out…") : updating ? T("Updating…") : "";
        snapshot_.status_message = signing_out_ ? T("Back to sign-in in a moment.")
                                   : updating    ? T("Starting the new Dcord core.")
                                   : been_ready_ ? T("Restarting the Dcord core.")
                                                 : T("Starting the Dcord core...");
        // Only a launcher failure explains a silent core; a relaunch in progress is no error.
        snapshot_.core_error = g_core_launcher.error;
        ready_ = false;
        publish();
        return;
    }
    snapshot_.core_error.clear();
    g_core_launcher.error.clear();
    snapshot_.reinstall_needed = flag(state, "reinstall_needed", false);
    // A missing object is an older core (no update UI). Dev builds never look for an update
    // themselves; the launch check shows only an offer, never a failure.
    Update update;
    if (state.contains("update") && state["update"].is_object())
    {
        const json &u = state["update"];
        update.state = text(u, "state");
        update.version = text(u, "version");
        update.installed = text(u, "installed");
        update.notes = text(u, "notes");
        update.error = text(u, "error"); // English: compared to tell a new failure; T() where drawn
        update.check_error = text(u, "check_error");
        update.previous = text(u, "previous");
        update.done = clamp_num<std::int64_t>(num(u, "done", 0.0), 0);
        update.total = clamp_num<std::int64_t>(num(u, "total", 0.0), 0);
    }
    if (update.state != "available")
        start_error_.clear();
    else if (update.error.empty())
        update.error = start_error_; // the last Update press was refused
    if (!(update == snapshot_.update))
    {
        snapshot_.update = update;
        publish();
    }
    const std::string &mine = expected_version();
    const int api = clamp_num(num(state, "api_version", 0.0), 0);
    const bool api_ok = api >= kApiVersionMin && api <= kApiVersionMax;
    if (api_ok)
        g_core_launcher.note_core_answered();
    if (api_ok && !update.state.empty() && !update_checked_)
    {
        update_checked_ = true;
        if (!mine.empty() && mine.find("-dev") == std::string::npos)
        {
            Request check;
            check.kind = Request::Kind::update_check;
            queue_.push_back(check); // under the lock; the client thread sends it this round
        }
    }
    // The core outlives the app, so after an update the old one is still running: stop it,
    // and the bundled one starts once it is gone. Not in the middle of a call unless the old
    // core cannot serve this app at all; latch only once a quit is accepted.
    const std::string theirs = text(state, "version");
    // An attempted upload is not proof that its core started. Confirm only a usable,
    // compatible state after a complete fallback send; HTTP errors cannot bless it.
    const bool failed_candidate = !api_ok && g_core_launcher.unconfirmed_candidate;
    const bool keep_fallback = g_core_launcher.observe_state(api_ok, theirs, mine);
    // The old one on its way out (Go Live gives the controller back first: up to 30 s).
    if (!failed_candidate && !keep_fallback && replaced_core_ && theirs == replaced_version_ &&
        monotonic_ms() - replaced_ms_ < 60000)
    {
        core_connection_.restart();
        snapshot_.connection = Connection::starting;
        snapshot_.waiting_title = T("Updating…");
        snapshot_.status_message = T("Starting the new Dcord core.");
        ready_ = false;
        publish();
        return;
    }
    // A failed launched candidate must release the port even after the original
    // replacement was accepted, including candidates reporting the same version.
    const bool other_core = failed_candidate ||
                            (!replaced_core_ && !keep_fallback && !mine.empty() && theirs != mine);
    if (replacing_core_ && replacement_candidate_ != theirs)
        replacing_core_ = false;
    if (replacing_core_ && monotonic_ms() - replaced_ms_ >= 60000)
        replacement_abandoned_ = true;
    if (other_core && !replacement_abandoned_ && api_ok && !voice_known_)
    {
        // Whether a call keeps the old core is not known yet: wait for /api/voice rather than
        // show Home on the old core and pull it away a second later.
        snapshot_.connection = Connection::starting;
        snapshot_.waiting_title = T("Updating…");
        snapshot_.status_message = T("Starting the new Dcord core.");
        publish();
        return;
    }
    if (other_core && !replacement_abandoned_ && (!api_ok || !snapshot_.voice.active()))
    {
        const std::int64_t now = monotonic_ms();
        if (!replacing_core_)
        {
            replacing_core_ = true;
            replacement_candidate_ = theirs;
            replaced_ms_ = now;
            replacement_retry_ms_ = now;
            core_connection_.restart(); // enter startup once; retries must not renew fast polling
        }
        snapshot_.connection = Connection::starting;
        snapshot_.waiting_title = T("Updating…");
        snapshot_.status_message = T("Starting the new Dcord core.");
        ready_ = false;
        publish();
        if (now < replacement_retry_ms_)
            return;
        replacement_retry_ms_ = now + 2000;
        lock.unlock();
        hui::sys::log("[CLIENT] the running core is %s, this app bundles %s: replacing it",
                      theirs.empty() ? T("an older one") : theirs.c_str(), mine.c_str());
        const Reply quit = http(port_, "POST", "/api/quit");
        if (quit.status == 200 || quit.status == 202)
        {
            g_core_launcher.unconfirmed_candidate = false;
            replaced_core_ = true;
            replacing_core_ = false;
            replaced_version_ = theirs;
        }
        else
        {
            replacement_abandoned_ = quit.status == 401 || quit.status == 403 || quit.status == 404 ||
                                     monotonic_ms() - replaced_ms_ >= 60000;
            hui::sys::log("[CLIENT] /api/quit answered %d", quit.status);
            if (replacement_abandoned_)
                lock.lock();
        }
        if (!replacement_abandoned_)
            return;
        // A refused or expired replacement falls through to normal API handling.
    }
    // A call pauses retries, not the deadline for this candidate.
    if (!other_core || replacement_abandoned_)
        replacing_core_ = false;
    if (!api_ok)
    {
        snapshot_.waiting_title.clear();
        snapshot_.connection = Connection::starting;
        snapshot_.status_message = Tf("This app needs core API {0}, the running core has {1}. Update both to the same release.",
                                      {std::to_string(kApiVersionMin) + "-" + std::to_string(kApiVersionMax), std::to_string(api)});
        snapshot_.core_error = snapshot_.status_message;
        ready_ = false;
        publish();
        return;
    }
    const std::string s = text(state, "state");
    const Connection before = snapshot_.connection;
    // Unlike transient login states, this survives a suspended UI or a whole
    // account round-trip back to the same Discord user between state polls.
    const bool has_session = state.contains("session") && state["session"].is_number_unsigned();
    const std::uint64_t session = has_session ? state["session"].get<std::uint64_t>() : 0;
    const bool session_changed = has_session && (!core_session_known_ || session != core_session_);
    if (has_session)
    {
        core_session_ = session;
        core_session_known_ = true;
    }
    // Signed in before, signing in now: another console user's turn, or signed out. The
    // last account's servers, chats and DMs go.
    const bool signing_in = login_state(s);
    if (session_changed || (before == Connection::ready && (signing_in || s == "starting")) ||
        (before == Connection::reconnecting && signing_in))
    {
        replace_snapshot(Snapshot{});
        events_next_ = -1;
        banner_freshness_.reset();
        chat_version_ = -1;
        prefetched_ = false;
        last_chat_ms_ = last_mentions_ms_ = 0;
        last_voice_ms_ = 0;
        been_ready_ = false;
        open_ = Request{};
        ++account_;
        // Requests queued under the previous account must not run as the next one.
        std::erase_if(queue_, [](const Request &r) { return account_owned(r.kind); });
    }
    // After account resets: user-bound resources must wait for the core's real owner.
    const double console_user = num(state, "console_user", -1.0);
    const double console_generation = num(state, "console_generation", 0.0);
    snapshot_.console_user = console_user >= 0 && console_user <= std::numeric_limits<std::int32_t>::max() &&
                                     std::floor(console_user) == console_user
                                 ? static_cast<std::int32_t>(console_user) : -1;
    snapshot_.console_generation = console_generation >= 0 && console_generation <= std::numeric_limits<std::uint32_t>::max() &&
                                           std::floor(console_generation) == console_generation
                                       ? static_cast<std::uint32_t>(console_generation) : 0;
    snapshot_.reinstall_needed = flag(state, "reinstall_needed", false);
    if (s == "stopped") // Discord ended the session for good: say why, not a spinner
    {
        snapshot_.connection = Connection::starting;
        snapshot_.status_message = text(state, "note").empty() ? T("Discord closed the session. Quit and start the app again.")
                                                                : hui::i18n::tr(text(state, "note"));
        ready_ = false;
        publish();
        return;
    }
    if (signing_out_ && !login_state(s))
    {
        // The old core still ending its calls; the new one not at the sign-in yet.
        snapshot_.connection = Connection::starting;
        snapshot_.waiting_title = T("Signing out…");
        snapshot_.status_message = T("Back to sign-in in a moment.");
        publish();
        return;
    }
    signing_out_ = false;
    snapshot_.waiting_title.clear();
    if (s == "ready")
        snapshot_.connection = Connection::ready;
    else if (login_state(s))
        snapshot_.connection = Connection::signing_in;
    else if (been_ready_ && (s == "connecting" || s == "starting"))
        snapshot_.connection = Connection::reconnecting; // after the launch: every drop looks the same
    else if (s == "connecting" && before == Connection::ready)
        snapshot_.connection = Connection::reconnecting;
    else
        snapshot_.connection = Connection::connecting;
    // Account transitions above can replace the entire snapshot.
    snapshot_.reinstall_needed = flag(state, "reinstall_needed", false);
    snapshot_.session_unsaved = flag(state, "session_unsaved", false);
    snapshot_.login_scanned = s == "scanned";
    snapshot_.login_browser = s == "browser";
    snapshot_.login_confirm = s == "confirm";
    snapshot_.login_name = snapshot_.login_confirm ? text(state, "user") : std::string();
    // The core waits anew: what went wrong with the last attempt's buttons is over.
    if (s == "browser" || s == "confirm" || s == "ready" || (s == "link" && !snapshot_.login_link_ready))
        browser_error_.clear();
    snapshot_.login_link_ready = s == "link";
    snapshot_.login_returning = flag(state, "login_returning", false);
    snapshot_.login_link = s == "link" || s == "link_wait";
    snapshot_.login_theirs = flag(state, "login_theirs", false);
    snapshot_.login_refused = s == "login" && flag(state, "refused", false);
    std::string captcha = s == "login" && flag(state, "captcha", false) ? text(state, "qr_url") : "";
    if (!captcha.empty() && captcha != captcha_url_)
    {
        browser_error_.clear(); // the core's note counts now
        captcha_url_ = captcha;
        captcha_user_ = -1;
    }
    else if (captcha.empty() && !captcha_url_.empty())
    {
        browser_error_.clear(); // it was about the check, which is over
        captcha_url_.clear();
    }
    if (captcha_user_ < 0) captcha_user_ = snapshot_.console_user;
    // The user before this one was asked: the core is about to drop it.
    const bool others = !captcha.empty() && snapshot_.console_user >= 0 && snapshot_.console_user != captcha_user_;
    if (others) captcha.clear();
    snapshot_.login_captcha = captcha;
    snapshot_.login_qr = others ? "" : text(state, "qr");
    key_error_ = text(state, "key_error");
    const bool has_key = !hui::ps5::core_key().empty();
    snapshot_.login_key_problem = (s == "login" || snapshot_.login_link) && snapshot_.login_qr.empty() &&
                                  (!has_key || !key_error_.empty());
    // A key error is stale once the key works (a QR arrived); other login errors stay.
    if (!snapshot_.login_qr.empty() && has_key && key_error_.empty() &&
        login_key_failure(browser_error_))
        browser_error_.clear();
    std::string login_note = browser_error_.empty() ? text(state, "note") : browser_error_;
    if (snapshot_.login_key_problem)
        login_note = !has_key ? login_failure(false, key_error_, 200, "")
                              : "Core key: " + short_key_error(key_error_);
    if (login_note != snapshot_.login_note && (snapshot_.login_key_problem || !browser_error_.empty()))
        hui::sys::log("[CLIENT] login: %s", login_note.c_str());
    if (snapshot_.login_key_problem || login_key_failure(browser_error_))
        snapshot_.core_error = login_note;
    snapshot_.login_note = std::move(login_note);
    snapshot_.login_qr_size = clamp_num(num(state, "qr_size", 0.0), 0);
    snapshot_.status_message.clear();
    snapshot_.reconnect_attempt = clamp_num(num(state, "attempt", 0.0), 0);
    if (snapshot_.connection == Connection::ready)
    {
        if (!been_ready_)
            last_chat_ms_ = last_mentions_ms_ = 0; // first ready for this account
        been_ready_ = true;
    }
    const bool was_ready = ready_;
    ready_ = snapshot_.connection == Connection::ready;
    if (ready_ && !was_ready)
    {
        chat_version_ = -1;
    }
    publish();
}

void refresh_mentions(Snapshot &s);

void Client::show_language(int choice)
{
    const int before = hui::i18n::language();
    hui::i18n::set_choice(choice);
    if (hui::i18n::language() != before)
        chat_language_ = -1; // also when it changes back before the next poll: an event may have come in between
}

void Client::poll_chat()
{
    chat_dirty_ = false; // before asking: an event during the request asks again
    {
        std::lock_guard<std::mutex> lock(mutex_);
        bool expired = false;
        for (auto &[channel, list] : snapshot_.messages) // sends that never heard back
            if (std::any_of(list->begin(), list->end(),
                            [](const Message &m) { return m.pending && now_ms() - m.time_ms > 60000; }))
                for (Message &m : edit_messages(snapshot_, channel))
                    if (m.pending && now_ms() - m.time_ms > 60000)
                        m.pending = false, m.failed = expired = true;
        if (expired)
            publish();
    }
    const int language = hui::i18n::language();
    const long long held = language == chat_language_ ? chat_version_.load() : -1; // labels are translated as built
    const Reply reply = http(port_, "GET", held >= 0 ? "/api/chat?v=" + std::to_string(held) : "/api/chat", {},
                             kChatMax);
    last_chat_ms_ = monotonic_ms();
    if (reply.status != 200) // 304: what the snapshot holds is current
        return;
    const json tree = json::parse(reply.body, nullptr, false);
    if (tree.is_discarded() || !tree.is_object())
        return;
    // Built outside the lock (the UI thread takes snapshots under it), from a
    // copy that is cheap because message lists are shared. Only this thread
    // changes the account part; submit() may add pending messages meanwhile.
    Snapshot next;
    bool relabel = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        // Another account than the one on screen (a console user switch the state polls
        // missed while the core was away): nothing of the last one may stay.
        const std::string me = tree.contains("me") ? text(tree["me"], "id") : std::string();
        if (!snapshot_.me.id.empty() && me != snapshot_.me.id)
        {
            Snapshot fresh;
            fresh.core_error = snapshot_.core_error;
            fresh.connection = snapshot_.connection;
            fresh.reinstall_needed = snapshot_.reinstall_needed;
            fresh.console_user = snapshot_.console_user;
            fresh.console_generation = snapshot_.console_generation;
            replace_snapshot(std::move(fresh));
            prefetched_ = false;
            events_next_ = -1;
            banner_freshness_.reset();
            last_voice_ms_ = 0;
            open_ = Request{};
            ++account_;
            std::erase_if(queue_, [](const Request &r) { return account_owned(r.kind); });
        }
        next = snapshot_;
        chat_version_ = clamp_num<long long>(num(tree, "version", -1.0), -1);
        relabel = language != chat_language_;
        if (relabel)
            last_mentions_ms_ = 0; // their "@you in #…" is translated as built, too
        chat_language_ = language;
    }
    apply_tree(next, tree);
    std::lock_guard<std::mutex> lock(mutex_);
    // What the events thread changed meanwhile is newer than the copy: carry it over.
    next.messages = std::move(snapshot_.messages);
    next.live = std::move(snapshot_.live);
    next.mentions = std::move(snapshot_.mentions);
    refresh_mentions(next);
    next.notices = std::move(snapshot_.notices);
    next.history_start = std::move(snapshot_.history_start);
    next.load_failed = std::move(snapshot_.load_failed);
    replace_snapshot(std::move(next));
    if (relabel) // "left the group.", "[Embed]"... in the chats already loaded
        for (auto *lists : {&snapshot_.messages, &snapshot_.live})
            for (auto &[key, list] : *lists)
                if (std::any_of(list->begin(), list->end(), [](const Message &m) { return m.notice != nullptr; }))
                    for (Message &m : edit_list(list))
                        if (m.notice != nullptr)
                            say_notice(m, m.notice, std::string(m.notice_with));
    if (!prefetched_)
    {
        // Warm the conversations people open first, so they show at once.
        prefetched_ = true;
        int queued = 0;
        for (const Conversation &c : snapshot_.recent)
            if (queued < 6 && !snapshot_.messages.count(c.channel_id))
            {
                Request r;
                r.kind = Request::Kind::prefetch;
                r.account = account_;
                r.channel_id = c.channel_id;
                queue_.push_back(r);
                ++queued;
            }
    }
    publish();
}

// Messages that come while their chat is on screen are read, as in Discord: a second after the
// first of them, all in one request. Only with the app in front.
void Client::read_seen()
{
    Request seen;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        seen = seen_;
    }
    if (read_account_ != account_)
    {
        read_account_ = account_;
        read_channel_.clear();
        read_retry_ms_ = 0;
        unread_since_ms_ = -1;
    }
    const std::int64_t now = monotonic_ms();
    if (seen.message_id.empty() || seen.account != read_account_ || !g_front ||
        (seen.channel_id == read_channel_ && !newer_id(seen.message_id, read_message_)))
        unread_since_ms_ = -1;
    else if (unread_since_ms_ < 0 || unread_channel_ != seen.channel_id)
    {
        unread_channel_ = seen.channel_id;
        unread_since_ms_ = now;
    }
    else if (now - unread_since_ms_ >= 1000 && now >= read_retry_ms_)
    {
        unread_since_ms_ = -1;
        mark_read(seen.channel_id, seen.message_id, seen.me);
    }
}

void Client::mark_read(const std::string &channel, const std::string &message, const std::string &me)
{
    const Reply reply = http(port_, "POST", "/api/ack", json{{"channel", channel}, {"message", message}, {"me", me}}.dump());
    const json r = json::parse(reply.body, nullptr, false);
    const int status = reply.status == 200 ? clamp_num(num(r, "status", 0.0), 0) : reply.status; // 0: cut off
    if (status >= 200 && status < 500 && status != 429 && status != 409) // 409: the core does not know yet whose it is
    {
        read_channel_ = channel;
        read_message_ = message;
    }
    else
        read_retry_ms_ = monotonic_ms() + 10000;
}

// GET /api/voice. Keep the last observation until the core answers successfully.
void Client::poll_voice()
{
    const Reply reply = http(port_, "GET", "/api/voice");
    last_voice_ms_ = monotonic_ms();
    if (reply.status != 200)
        return;
    const json v = json::parse(reply.body, nullptr, false);
    if (!v.is_object() || !v.contains("state") || !v["state"].is_string())
        return;
    std::lock_guard<std::mutex> lock(mutex_);
    voice_known_ = true;
    Voice &voice = snapshot_.voice;
    voice = Voice{};
    if (v.is_object())
    {
        voice.state = voice_state_of(text(v, "state"));
        voice.channel_id = text(v, "channel");
        voice.guild_id = text(v, "guild");
        voice.muted = flag(v, "mute", false);
        voice.system_mute = flag(v, "system_mute", false);
        voice.deafened = flag(v, "deaf", false);
        voice.ping_ms = clamp_num(num(v, "ping_ms", 0.0), 0);
        voice.secure = flag(v, "secure", false);
        voice.since_ms = clamp_num<std::int64_t>(num(v, "since_ms", 0.0), 0);
        voice.error = hui::i18n::tr(text(v, "error"));
        voice.controller = text(v, "controller");
        voice.controller_available = flag(v, "controller_available", false);
        voice.output_tv = text(v, "output") != "controller";
        voice.effective_owner = text(v, "effective_owner");
        voice.echo_removal_state = text(v, "echo_removal_state");
        voice.noise_removal_state = text(v, "noise_removal_state");
        AudioRoute *routes[] = {&voice.speaker, &voice.microphone};
        const char *route_names[] = {"speaker", "microphone"};
        for (int i = 0; i < 2; ++i)
            if (v.contains(route_names[i]) && v[route_names[i]].is_object())
            {
                const json &route = v[route_names[i]];
                routes[i]->choice = clamp_num(num(route, "choice", 0.0), 0, 0, 4);
                routes[i]->effective = text(route, "effective");
                routes[i]->fallback = flag(route, "fallback", false);
            }
        if (v.contains("usb_devices") && v["usb_devices"].is_array())
            for (const json &d : v["usb_devices"])
                if (d.is_object())
                    voice.usb_devices.push_back({clamp_num(num(d, "vid", 0.0), 0, 0, 65535),
                                                 clamp_num(num(d, "pid", 0.0), 0, 0, 65535),
                                                 text(d, "name"), flag(d, "play", false), flag(d, "record", false),
                                                 flag(d, "ps5", false), flag(d, "active", false), text(d, "reason"),
                                                 flag(d, "active_out", false), flag(d, "active_in", false)});
        if (v.contains("watch") && v["watch"].is_object())
            voice.watch = {text(v["watch"], "state"), text(v["watch"], "user"), hui::i18n::tr(text(v["watch"], "error"))};
        if (v.contains("watch_cameras") && v["watch_cameras"].is_array())
            for (std::size_t i = 0; i < std::min(std::size(voice.watch_cameras), v["watch_cameras"].size()); ++i)
                if (const json &c = v["watch_cameras"][i]; c.is_object())
                    voice.watch_cameras[i] = {text(c, "state"), text(c, "user"), hui::i18n::tr(text(c, "error"))};
        voice.cameras = flag(v, "cameras", false);
        if (v.contains("broadcast") && v["broadcast"].is_object())
        {
            voice.broadcast = text(v["broadcast"], "state");
            voice.broadcast_error = hui::i18n::tr(text(v["broadcast"], "error"));
            voice.replug = text(v["broadcast"], "controller");
            voice.backend = text(v["broadcast"], "backend");
            voice.encoder = text(v["broadcast"], "encoder");
            voice.encoder_h265 = text(v["broadcast"], "encoder_h265");
            if (voice.encoder_h265 != "ok" && voice.encoder_h265 != "testing" &&
                voice.encoder_h265 != "refused" && voice.encoder_h265 != "unknown" &&
                voice.encoder_h265 != "stuck" && voice.encoder_h265 != "busy" &&
                voice.encoder_h265 != "unavailable" && voice.encoder_h265 != "untested") voice.encoder_h265.clear();
            voice.encoder_present = v["broadcast"].contains("encoder") && v["broadcast"]["encoder"].is_string();
            voice.encoder_failed = flag(v["broadcast"], "encoder_failed", voice.encoder == "failed");
            if (voice.encoder != "ok" && voice.encoder != "failed" && voice.encoder != "testing" &&
                voice.encoder != "refused" && voice.encoder != "stuck") voice.encoder.clear();
            voice.paired = flag(v["broadcast"], "paired", false);
            voice.pair_state = text(v["broadcast"], "pair_state");
            voice.pair_error = hui::i18n::tr(text(v["broadcast"], "pair_error"));
            voice.pair_console = text(v["broadcast"], "pair_console");
            voice.pair_user = text(v["broadcast"], "pair_user");
            voice.pair_since = clamp_num<std::int64_t>(num(v["broadcast"], "pair_since", 0.0), 0);
            voice.rp_use = text(v["broadcast"], "use");
            voice.broadcast_notice = text(v["broadcast"], "notice");
            if (v["broadcast"].contains("dummy") && v["broadcast"]["dummy"].is_object())
            {
                const json &d = v["broadcast"]["dummy"];
                voice.rp_dummy.exists = flag(d, "exists", false);
                voice.rp_dummy.paired = flag(d, "paired", false);
                voice.rp_dummy.in_use = flag(d, "in_use", false);
                voice.rp_dummy.active = flag(d, "active", false);
                voice.rp_dummy.id = text(d, "id");
                voice.rp_dummy.restart_needed = flag(d, "restart_needed", false);
                // A pending restart confirms the saved account before User Service reloads it.
                voice.rp_dummy.activated = flag(d, "activated", false) || voice.rp_dummy.restart_needed;
                voice.rp_dummy.in_front = flag(d, "in_front", false);
                voice.rp_dummy.loaded = true;
                // An older core doesn't report the switch: trust its pairing, as before.
                const std::string remote = d.contains("remote_play") ? text(d, "remote_play") : "on";
                if (remote == "on" || remote == "off")
                    voice.rp_dummy.remote_play = remote;
                // An old failure ends when the user is activated, gone or on screen.
                const bool retryable = snapshot_.activation == Activation::failed ||
                                       snapshot_.activation == Activation::error;
                if (retryable && (voice.rp_dummy.activated || !voice.rp_dummy.exists || voice.rp_dummy.in_front))
                {
                    snapshot_.activation = Activation::idle;
                    snapshot_.activation_error.clear();
                }
            }
            if (v["broadcast"].contains("users") && v["broadcast"]["users"].is_array())
                for (const json &u : v["broadcast"]["users"])
                    if (u.is_object())
                        voice.rp_users.push_back({text(u, "id"), text(u, "name"), flag(u, "account", false),
                                                  flag(u, "paired", false), flag(u, "on_screen", false),
                                                  text(u, "console"),
                                                  clamp_num<std::int64_t>(num(u, "since", 0.0), 0),
                                                  flag(u, "dummy", false)});
        }
        snapshot_.people.clear();
        if (v.contains("people") && v["people"].is_object())
            for (const auto &[id, item] : v["people"].items())
            {
                PersonAudio audio;
                if (!id.empty() && id != snapshot_.me.id && person_audio(item, audio))
                    snapshot_.people.emplace(id, audio);
            }
        snapshot_.prefs_loaded = flag(v, "prefs_loaded", false);
        snapshot_.welcome = text(v, "welcome");
        snapshot_.welcome_check = flag(v, "welcome_check", false);
        snapshot_.welcome_user = clamp_num(num(v, "welcome_user", -1.0), -1, -1);
        if (v.contains("prefs") && v["prefs"].is_object())
        {
            const json &p = v["prefs"];
            Prefs &prefs = snapshot_.prefs;
            prefs.user = clamp_num(num(p, "user", -2.0), -2, -2);
            prefs.stream_volume = clamp_num(num(p, "stream_volume", 60.0), 60, 0, 200);
            prefs.golive_quality = clamp_num(num(p, "golive_quality", 0.0), 0, 0, 3);
            prefs.golive_method = clamp_num(num(p, "golive_method", 0.0), 0, 0, 1);
            prefs.golive_h265 = clamp_num(num(p, "golive_h265", 0.0), 0, 0, 1);
            prefs.golive_rp_hevc = clamp_num(num(p, "golive_rp_hevc", 1.0), 1, 0, 1);
            prefs.golive_bitrate = clamp_num(num(p, "golive_bitrate", 0.0), 0, 0, 19);
            prefs.mic_gain = clamp_num(num(p, "mic_gain", 5.0), 5, 0, 10);
            prefs.mic_sensitivity = clamp_num(num(p, "mic_sensitivity", 5.0), 5, 0, 10);
            prefs.call_volume = clamp_num(num(p, "call_volume", 5.0), 5, 0, 10);
            prefs.headset_volume = clamp_num(num(p, "headset_volume", 10.0), 10, 0, 10);
            prefs.voice_chat_audio = num(p, "voice_chat_audio", 0.0) != 0.0;
            prefs.call_game_audio = clamp_num(num(p, "call_game_audio", 1.0), 1, 0, 2);
            prefs.call_big_picture = clamp_num(num(p, "call_big_picture", 0.0), 0, 0, 2);
            prefs.controller_audio = num(p, "controller_audio", 0.0) != 0.0;
            prefs.has_echo_removal = p.contains("echo_removal");
            prefs.echo_removal = num(p, "echo_removal", 0.0) != 0.0;
            prefs.has_noise_removal = p.contains("noise_removal");
            prefs.noise_removal = num(p, "noise_removal", 0.0) != 0.0;
            prefs.cleaning_notice = num(p, "cleaning_notice", 1.0) != 0.0; // an older core cannot keep it
            prefs.mute_tv = num(p, "mute_tv", 1.0) != 0.0;
            prefs.speaker = clamp_num(num(p, "speaker", 0.0), 0, 0, 4);
            prefs.microphone = clamp_num(num(p, "microphone", 0.0), 0, 0, 4);
            prefs.usb_headset = clamp_num(num(p, "usb_headset", 0.0), 0, 0, 3);
            prefs.usb_headset_vid = clamp_num(num(p, "usb_headset_vid", 0.0), 0, 0, 65535);
            prefs.usb_headset_pid = clamp_num(num(p, "usb_headset_pid", 0.0), 0, 0, 65535);
            prefs.usb_out_vid = clamp_num(num(p, "usb_out_vid", 0.0), 0, 0, 65535);
            prefs.usb_out_pid = clamp_num(num(p, "usb_out_pid", 0.0), 0, 0, 65535);
            prefs.usb_in_vid = clamp_num(num(p, "usb_in_vid", 0.0), 0, 0, 65535);
            prefs.usb_in_pid = clamp_num(num(p, "usb_in_pid", 0.0), 0, 0, 65535);
            prefs.notify_dm = num(p, "notify_dm", 1.0) != 0.0;
            prefs.notify_server = clamp_num(num(p, "notify_server", 1.0), 1, 0, 2);
            prefs.notify_system = num(p, "notify_system", 1.0) != 0.0;
            prefs.notify_live = num(p, "notify_live", 0.0) != 0.0;
            prefs.quiet_hours = clamp_num(num(p, "quiet_hours", 0.0), 0, 0, 4);
            prefs.share_game = num(p, "share_game", 1.0) != 0.0;
            prefs.has_game_cover_source = p.contains("game_cover_source");
            prefs.game_cover_source = clamp_num(num(p, "game_cover_source", 0.0), 0, 0, 1);
            prefs.bt_handsfree = num(p, "bt_handsfree", 0.0) != 0.0;
            prefs.overlay = num(p, "overlay", 1.0) != 0.0;
            prefs.overlay_load_on_start = num(p, "overlay_load_on_start", 1.0) != 0.0;
            prefs.control_center = num(p, "control_center", 1.0) != 0.0;
            prefs.overlay_glance = clamp_num(num(p, "overlay_glance", 1.0), 1, 0, 2);
            prefs.overlay_pill_corner = clamp_num(num(p, "overlay_pill_corner", 1.0), 1, 0, 1);
            prefs.overlay_card_corner = clamp_num(num(p, "overlay_card_corner", 1.0), 1, 0, 7);
            prefs.overlay_pos = clamp_num(num(p, "overlay_pos", 0.0), 0, 0, 5);
            prefs.has_overlay_menu = p.contains("overlay_menu");
            prefs.overlay_menu = num(p, "overlay_menu", 1.0) != 0.0;
            prefs.overlay_open = clamp_num(num(p, "overlay_open", 0.0), 0, 0, 1);
            prefs.overlay_combo = clamp_num(num(p, "overlay_combo", 0.0), 0, 0, 1048575); // 20 bits: Touchpad is 0x40000
            prefs.overlay_hold = clamp_num(num(p, "overlay_hold", 3.0), 3, 0, 12);
            prefs.overlay_card_style = clamp_num(num(p, "overlay_card_style", 0.0), 0, 0, 2);
            prefs.overlay_card_opacity = clamp_num(num(p, "overlay_card_opacity", 0.0), 0, 0, 4);
            prefs.has_theme = p.contains("theme");
            prefs.theme = clamp_num(num(p, "theme", 0.0), 0, 0, 255); // an id this build lacks shows the default
            prefs.has_app_settings = p.contains("app_settings");
            prefs.app_settings = clamp_num(num(p, "app_settings", 0.0), 0);
            prefs.has_language = p.contains("language"); // a core from before the setting still runs a call
            prefs.language = clamp_num(num(p, "language", 0.0), 0, 0, int(LANGUAGE_COUNT)) % LANGUAGE_COUNT; // unknown: 0
            show_language(prefs.language);
        }
        snapshot_.overlay_state =
            v.contains("overlay") && v["overlay"].is_object() ? text(v["overlay"], "state") : std::string();
        snapshot_.overlay_relay = false;
        snapshot_.overlay_pick = {};
        if (v.contains("overlay") && v["overlay"].is_object())
        {
            const json &overlay = v["overlay"];
            snapshot_.overlay_relay = flag(overlay, "relay", false);
            if (overlay.contains("pick") && overlay["pick"].is_object())
            {
                const json &pick = overlay["pick"];
                snapshot_.overlay_pick.seq = clamp_num<std::uint64_t>(num(pick, "seq", 0.0), 0);
                snapshot_.overlay_pick.dir = text(pick, "dir");
                snapshot_.overlay_pick.result = text(pick, "result");
            }
        }
        Bluetooth &bt = snapshot_.bt;
        bt = Bluetooth{};
        if (v.contains("bt") && v["bt"].is_object())
        {
            const json &b = v["bt"];
            bt.enabled = flag(b, "enabled", false);
            bt.on = flag(b, "on", false);
            bt.state = text(b, "state");
            bt.message = text(b, "message"); // English: Settings compares it, and translates it to draw
            bt.adapter = text(b, "adapter");
            if (b.contains("headset") && b["headset"].is_object())
            {
                const json &h = b["headset"];
                bt.name = text(h, "name");
                bt.addr = text(h, "addr");
                bt.route = text(h, "route");
                bt.mic = text(h, "mic");
                bt.airpods = flag(h, "airpods", false);
                bt.delay_ms = clamp_num(num(h, "headset_delay_ms", -1.0), -1);
            }
            if (b.contains("devices") && b["devices"].is_array())
                for (const json &d : b["devices"])
                    if (d.is_object())
                        bt.devices.push_back({text(d, "addr"), text(d, "name"), flag(d, "paired", false)});
        }
        if (v.contains("speaking") && v["speaking"].is_array())
            for (const json &id : v["speaking"])
                if (id.is_string())
                    voice.speaking.insert(id.get<std::string>());
    }
    resolve_voice(snapshot_);
    snapshot_.voice_seq = ++voice_seq_;
    publish();
}

void Client::run_events()
{
    while (!stop_)
    {
        bool ok = false;
        guarded("events", [&] { ok = ready_ && poll_events(); });
        if (!ok)
            usleep(250000); // not signed in, or the core is away: try again shortly
    }
}

// A MESSAGE_UPDATE of m. Discord sends the same event for a link's preview: then the text may be
// missing (null here), or empty as before. That is no edit, and what the message shows stays.
static void edit_message(Message &m, const json &ev, const std::string &me_id)
{
    if (ev.contains("content") && ev["content"].is_string() && !(m.notice != nullptr && text(ev, "content").empty()))
    {
        m.emojis.clear();
        m.raw = text(ev, "content");
        m.content = readable(m.raw, ev, &m.emojis);
        m.notice = nullptr;
        m.edited |= !text(ev, "edited_timestamp").empty();
    }
    if (ev.contains("attachments") && ev["attachments"].is_array())
        m.attachments = attachments_from(ev);
    if (ev.contains("mentions") && ev["mentions"].is_array())
        m.mentions_me = mentions_me(ev, m.author_id, me_id);
}

// One long poll: the core answers when an event lands, or after a few seconds.
bool Client::poll_events()
{
    const std::string wait = events_next_ < 0 ? "0" : "6"; // under the 8 s socket timeout
    const unsigned account = account_; // a batch asked for by the last account is not this one's
    const std::int64_t poll_started_ms = monotonic_ms();
    const Reply reply =
        http(port_, "GET", "/api/events?since=" + std::to_string(std::max(0L, events_next_.load())) + "&wait=" + wait);
    if (reply.status != 200)
        return false;
    const json e = json::parse(reply.body, nullptr, false);
    if (e.is_discarded())
        return true;
    const std::int64_t mono_ms = monotonic_ms();
    std::lock_guard<std::mutex> lock(mutex_);
    if (account != account_) // the account was reset while this poll waited or parsed
        return true;
    // A buffered reply read after suspension cannot arm the next backlog batch.
    const bool continuous = banner_freshness_.begin_poll(mono_ms) &&
                            mono_ms - poll_started_ms < BannerFreshness::kFreshMs;
    if (mono_ms - poll_started_ms >= BannerFreshness::kFreshMs)
        banner_freshness_.have_poll = false;
    const long next = clamp_num<long>(num(e, "next", 0.0), 0);
    if (events_next_ < 0) // first contact: start from now, history comes from /api/messages
    {
        events_next_ = next;
        return true;
    }
    // Events were missed (the app sat suspended in a game past the core's ring), or a new
    // core counts from 0 again: every loaded history may lack messages. Load them afresh.
    if (flag(e, "gap", false) || next < events_next_)
    {
        events_next_ = next;
        hui::sys::log("[CLIENT] events missed: reloading the chats");
        for (auto it = snapshot_.messages.begin(); it != snapshot_.messages.end();)
        {
            // Discord does not have our own unsent ones: they stay, to be seen and copied.
            std::vector<Message> &list = edit_list(it->second);
            std::erase_if(list, [](const Message &m) { return !m.pending && !m.failed; });
            it = list.empty() ? snapshot_.messages.erase(it) : std::next(it);
        }
        snapshot_.live.clear();
        snapshot_.history_start.clear();
        snapshot_.load_failed.clear();
        last_chat_ms_ = last_mentions_ms_ = 0;
        ++changes_;
        if (!open_.channel_id.empty())
        {
            Request reload = open_; // no read receipt: the chat may no longer be on screen
            reload.kind = Request::Kind::prefetch;
            queue_.push_back(reload);
        }
        publish();
        return true;
    }
    events_next_ = next;
    if (!e.contains("events") || e["events"].empty())
        return true;
    // Record the newest receive per channel before emitting any notices. A resume
    // batch updates ordering/history but cannot turn queued backlog into live banners.
    std::unordered_map<std::string, const json *> newest_receives;
    for (const json &ev : e["events"])
        if (text(ev, "t") == "MESSAGE_CREATE" && num(ev, "notify", 0.0) > 0 &&
            banner_freshness_.receive(text(ev, "channel_id"), text(ev, "id"), mono_ms))
            newest_receives[text(ev, "channel_id")] = &ev;
    for (const json &ev : e["events"])
    {
        const std::string type = text(ev, "t");
        const std::string channel = text(ev, "channel_id");
        if (type == "CALL") // a DM call changed: its calls come with the tree
        {
            chat_dirty_ = true;
            continue;
        }
        changes_ += type == "MESSAGE_DELETE" || (type == "MESSAGE_UPDATE" && !text(ev, "edited_timestamp").empty());
        if (type == "MESSAGE_DELETE" &&
            std::erase_if(snapshot_.mentions, [&](const Mention &m) { return m.message_id == text(ev, "id"); }) > 0)
            refresh_mentions(snapshot_);
        if (type == "MESSAGE_UPDATE")
            for (Mention &m : snapshot_.mentions)
                if (m.message_id == text(ev, "id"))
                    edit_message(m.message, ev, snapshot_.me.id);
        if (type == "MESSAGE_CREATE")
        {
            // The core says what a message is worth (Discord's mutes and levels, then the
            // settings): a notice, open channel or not. Not while the app is out of sight
            // (the PS5's alert shows it), nor one older than a few seconds (a backlog).
            const Message m = message_from(ev, snapshot_.me.id);
            const std::string guild = text(ev, "guild_id");
            const int kind = clamp_num(num(ev, "notify", 0.0), 0);
            const auto newest = newest_receives.find(channel);
            const bool fresh = continuous && newest != newest_receives.end() && newest->second == &ev &&
                               banner_freshness_.is_fresh(channel, m.id, monotonic_ms());
            if (kind > 0 && g_front && fresh) // else the PS5 alert
            {
                Notice n;
                n.seq = ++notice_seq_;
                n.guild_id = guild;
                n.channel_id = channel;
                n.kind = kind;
                n.for_me = kind >= 2;
                n.quiet = flag(ev, "quiet", false);
                n.author = ev.contains("author") && ev["author"].is_object() ? user_from(ev["author"]) : User{};
                n.title = n.author.name;
                for (const Guild &g : snapshot_.guilds)
                    if (g.id == guild)
                    {
                        n.place = g.name;
                        for (const Channel &c : g.channels)
                            if (c.id == channel)
                                n.place += " · #" + c.name;
                    }
                n.text = !m.content.empty()       ? plain_text(m)
                         : !m.stickers.empty()    ? Tf("sent a sticker: {0}", {m.stickers.front().name})
                         : !m.attachments.empty() ? T("sent an attachment")
                                                  : plain_text(m);
                snapshot_.notices.push_back(std::move(n));
                if (snapshot_.notices.size() > 8)
                    snapshot_.notices.erase(snapshot_.notices.begin());
            }
        }
        const bool loaded = snapshot_.messages.count(channel) > 0;
        const std::string guild_id = text(ev, "guild_id");
        if (!loaded)
        {
            chat_dirty_ = true; // not open: its history loads when it is; refresh unread counts soon
            if (guild_id.empty() && channel != open_.channel_id)
                continue; // the opened one's page may be on its way already: kept until it is here
        }
        std::vector<Message> &ms = loaded ? edit_messages(snapshot_, channel) : edit_list(snapshot_.live[guild_id]);
        if (type == "MESSAGE_CREATE")
        {
            Message m = message_from(ev, snapshot_.me.id);
            // Our own echo replaces its pending copy: by nonce, else by text. By nonce also one
            // marked failed after a minute without an answer: it went out late.
            const std::string nonce = text(ev, "nonce");
            auto pending = std::find_if(ms.begin(), ms.end(), [&](const Message &p) {
                return ((p.pending || p.failed) && !nonce.empty() && p.nonce == nonce) ||
                       (p.pending && p.author_id == m.author_id && p.content == m.content);
            });
            if (pending != ms.end())
                *pending = m;
            else if (std::none_of(ms.begin(), ms.end(), [&](const Message &x) { return x.id == m.id; }))
                ms.push_back(m);
            if (!loaded && ms.size() > kLiveMessages)
                ms.erase(ms.begin());
        }
        else if (type == "MESSAGE_UPDATE")
        {
            for (Message &m : ms)
                if (m.id == text(ev, "id"))
                    edit_message(m, ev, snapshot_.me.id);
        }
        else if (type == "MESSAGE_DELETE")
        {
            ms.erase(std::remove_if(ms.begin(), ms.end(), [&](const Message &m) { return m.id == text(ev, "id"); }),
                     ms.end());
        }
        else if (type == "MESSAGE_REACTION_ADD" || type == "MESSAGE_REACTION_REMOVE")
        {
            const bool add = type == "MESSAGE_REACTION_ADD";
            const json emoji = ev.contains("emoji") && ev["emoji"].is_object() ? ev["emoji"] : json::object();
            const std::string emoji_id = text(emoji, "id");
            const std::string name = emoji_id.empty() ? text(emoji, "name") : ":" + text(emoji, "name") + ":";
            const bool mine = text(ev, "user_id") == snapshot_.me.id;
            for (Message &m : ms)
            {
                if (m.id != text(ev, "message_id"))
                    continue;
                auto r = std::find_if(m.reactions.begin(), m.reactions.end(),
                                      [&](const Reaction &x) { return x.emoji == name; });
                if (add && r == m.reactions.end())
                    r = m.reactions.insert(m.reactions.end(), Reaction{name, emoji_id, 0, false});
                if (r == m.reactions.end())
                    continue;
                r->count += add ? 1 : -1;
                if (mine)
                    r->me = add;
                if (r->count <= 0)
                    m.reactions.erase(r);
            }
        }
    }
    publish();
    return true;
}

// Inbox entries are unread while their channel still counts mentions of us;
// the Mentions badge counts those, so it matches the page.
void refresh_mentions(Snapshot &s)
{
    s.mention_count = 0;
    for (Mention &mention : s.mentions)
    {
        mention.unread = false;
        for (const Guild &g : s.guilds)
            for (const Channel &c : g.channels)
                if (c.id == mention.channel_id)
                    mention.unread = c.unread > 0;
        s.mention_count += mention.unread ? 1 : 0;
    }
}

void Client::poll_mentions()
{
    std::int64_t asked = monotonic_ms();
    last_mentions_ms_ = asked; // before the rest: missed events meanwhile ask again
    const unsigned changes = changes_;
    const Reply reply = http(port_, "GET", "/api/mentions");
    if (reply.status != 200)
        return;
    const json r = json::parse(reply.body, nullptr, false);
    if (r.is_discarded() || !r.contains("body") || !r["body"].is_array())
        return;
    std::lock_guard<std::mutex> lock(mutex_);
    if (changes != changes_) // it may still list what was deleted or edited while it was on its way; the next one will not
    {
        last_mentions_ms_.compare_exchange_strong(asked, monotonic_ms() - 28000); // in 2 s, or at once if it was zeroed
        return;
    }
    // Discord leaves out what a mention answers in this list: from the message itself where we have it
    // (the chat's copy first, it is the newest), or as it was found before.
    const std::vector<Mention> before = std::exchange(snapshot_.mentions, {});
    const auto find_answer = [&](Message &m) {
        const auto take = [&](const Message &x) {
            if (x.id != m.id)
                return false;
            m.reply_author = x.reply_author;
            m.reply_text = x.reply_text;
            return true;
        };
        if (const auto it = snapshot_.messages.find(m.channel_id);
            it != snapshot_.messages.end() && std::any_of(it->second->begin(), it->second->end(), take))
            return;
        for (const auto &[guild, list] : snapshot_.live)
            if (std::any_of(list->begin(), list->end(), take))
                return;
        for (const Mention &x : before)
            if (take(x.message))
                return;
    };
    for (const json &m : r["body"])
    {
        Mention mention;
        mention.message_id = text(m, "id");
        mention.channel_id = text(m, "channel_id");
        mention.message = message_from(m, snapshot_.me.id);
        if (mention.message.reply_author.empty())
            find_answer(mention.message);
        mention.time_ms = snowflake_ms(mention.message_id);
        if (m.contains("author") && m["author"].is_object())
        {
            mention.author_id = text(m["author"], "id");
            mention.author = user_from(m["author"]);
        }
        std::string where;
        for (const Guild &g : snapshot_.guilds)
            for (const Channel &c : g.channels)
                if (c.id == mention.channel_id)
                {
                    where = T("@you in #") + c.name + " · " + g.name;
                    mention.unread = c.unread > 0;
                }
        mention.context = where.empty() ? std::string(T("@you")) : where;
        snapshot_.mentions.push_back(mention);
    }
    refresh_mentions(snapshot_);
    publish();
}

void Client::handle(const Request &request)
{
    const auto ours = [&](json body) { // the core sends it through no other account, and not when we do not know
        body["me"] = request.me;
        return body.dump();
    };
    switch (request.kind)
    {
    case Request::Kind::recheck_health:
        update_health();
        break;
    case Request::Kind::watch_volume: // it became a setting
    case Request::Kind::watch_listen: // ponytail: for several streams; the one there is, is always heard
    case Request::Kind::mark_read: // submit() keeps it: never queued
        break;
    case Request::Kind::browser_login:
    case Request::Kind::link_login:
    case Request::Kind::link_browser:
    case Request::Kind::captcha_browser:
    case Request::Kind::qr_login:
    case Request::Kind::login_keep:
    case Request::Kind::login_other:
    case Request::Kind::qr_restart:
    case Request::Kind::browser_cancel: {
        // Pressed for an earlier question, still queued when this one came.
        if ((request.kind == Request::Kind::login_keep || request.kind == Request::Kind::login_other) &&
            (!snapshot_.login_confirm || request.content != snapshot_.login_name))
            break;
        browser_error_.clear();
        const char *path = request.kind == Request::Kind::link_login       ? "/api/link-login"
                           : request.kind == Request::Kind::link_browser   ? "/api/link-browser"
                           : request.kind == Request::Kind::captcha_browser ? "/api/captcha-browser"
                           : request.kind == Request::Kind::qr_login       ? "/api/qr-login"
                           : request.kind == Request::Kind::login_keep     ? "/api/login-keep"
                           : request.kind == Request::Kind::login_other    ? "/api/login-other"
                           : request.kind == Request::Kind::qr_restart     ? "/api/qr-restart"
                           : request.kind == Request::Kind::browser_cancel ? "/api/browser-cancel"
                                                                           : "/api/browser-login";
        const Reply reply = http(port_, "POST", path, "{}");
        // 409 for the captcha page: it ended before the press arrived, the next state says so.
        if (reply.status != 200 && reply.status != 202 &&
            !(request.kind == Request::Kind::captcha_browser && reply.status == 409))
        {
            browser_error_ = login_failure(!hui::ps5::core_key().empty(), key_error_, reply.status, reply.body);
            if (login_key_failure(browser_error_))
            {
                std::lock_guard<std::mutex> lock(mutex_);
                snapshot_.core_error = browser_error_;
                publish();
            }
            hui::sys::log("[CLIENT] login: %s", browser_error_.c_str());
        }
        poll_state();
        break;
    }
    case Request::Kind::load_sticker_packs: {
        const Reply reply = http(port_, "GET", "/api/sticker-packs");
        const json r = json::parse(reply.body, nullptr, false);
        std::vector<StickerPack> packs;
        if (reply.status == 200 && !r.is_discarded() && r.contains("packs") && r["packs"].is_array())
            for (const json &p : r["packs"])
            {
                StickerPack pack{text(p, "id"), text(p, "name"), {}};
                if (p.contains("stickers") && p["stickers"].is_array())
                    for (const json &st : p["stickers"])
                        pack.stickers.push_back({text(st, "id"), text(st, "name"),
                                                 clamp_num(num(st, "format_type", 1.0), 1)});
                if (!pack.stickers.empty())
                    packs.push_back(std::move(pack));
            }
        std::lock_guard<std::mutex> lock(mutex_);
        snapshot_.sticker_packs = std::move(packs);
        publish();
        break;
    }
    case Request::Kind::open_channel:
    case Request::Kind::prefetch:
    case Request::Kind::load_older: {
        std::string path = "/api/messages?channel=" + request.channel_id;
        if (!request.guild_id.empty())
            path += "&guild=" + request.guild_id;
        if (request.kind == Request::Kind::prefetch)
            path += "&prefetch=1";
        std::string oldest;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            const auto it = snapshot_.messages.find(request.channel_id);
            if (request.kind == Request::Kind::load_older)
            {
                if (it == snapshot_.messages.end() || it->second->empty())
                    return;
                for (const Message &m : *it->second) // Discord does not know our unsent ones
                    if (!m.pending && !m.failed)
                    {
                        oldest = m.id;
                        break;
                    }
            }
        }
        const bool older = !oldest.empty(); // nothing but unsent ones: the newest page
        if (older)
            path += "&before=" + oldest;
        const unsigned changes = changes_;
        if (request.kind == Request::Kind::open_channel)
        {
            std::lock_guard<std::mutex> lock(mutex_);
            open_ = request; // the chat on screen, reloaded when events were missed
        }
        const Reply reply = http(port_, "GET", path);
        const json r = json::parse(reply.body, nullptr, false);
        if (reply.status != 200 || r.is_discarded() || !r.contains("body") || !r["body"].is_array())
        {
            const int discord_status = r.is_discarded() ? 0 : clamp_num(num(r, "status", 0.0), 0);
            hui::sys::log("[CLIENT] history for %s failed (%d/%d)", request.channel_id.c_str(), reply.status,
                          discord_status);
            std::lock_guard<std::mutex> lock(mutex_);
            if (!older && (request.kind == Request::Kind::open_channel || request.channel_id == open_.channel_id))
                ++snapshot_.loads[request.channel_id]; // not for one that opening it still follows
            if (discord_status == 403)
                snapshot_.no_access.insert(request.channel_id);
            else if (request.kind == Request::Kind::open_channel ||
                     (request.kind == Request::Kind::prefetch && request.channel_id == open_.channel_id)) // its reload
                snapshot_.load_failed.insert(request.channel_id);
            publish();
            return;
        }
        std::vector<Message> page;
        std::string me;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            me = snapshot_.me.id;
        }
        for (const json &m : r["body"]) // newest first from Discord
            page.push_back(message_from(m, me));
        std::reverse(page.begin(), page.end());
        std::string newest = page.empty() ? std::string() : page.back().id;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            snapshot_.load_failed.erase(request.channel_id);
            if (!older)
                ++snapshot_.loads[request.channel_id];
            if (changes == changes_) // nothing was edited meanwhile: the page is as new as it gets, also for the mentions
                for (Mention &mention : snapshot_.mentions)
                    for (const Message &m : page)
                        if (m.id == mention.message_id)
                            mention.message = m;
            if (page.size() < 50) // Discord's page size: a short page reached the start
                snapshot_.history_start.insert(request.channel_id);
            else if (!older)
                snapshot_.history_start.erase(request.channel_id); // the newest page alone again
            std::vector<Message> &ms = edit_messages(snapshot_, request.channel_id);
            if (older)
                ms.insert(ms.begin(), page.begin(), page.end());
            else
            {
                // What arrived while the page was on its way (newer than its newest), and our
                // own sends still pending, stay after it.
                // One of ours that is new on the page went out, and its echo was missed. A message
                // that was here before is another one with the same text.
                std::set<std::string> taken; // one message on the page stands for one of ours
                const auto same = [](const Message &a, const Message &b) {
                    const auto words = [](const std::string &s) { // Discord drops the spaces around a text
                        const std::size_t from = s.find_first_not_of(" \t\r\n");
                        return from == std::string::npos ? "" : s.substr(from, s.find_last_not_of(" \t\r\n") - from + 1);
                    };
                    const auto sticker = [](const Message &m) { return m.stickers.empty() ? "" : m.stickers.front().id; };
                    return words(a.raw) == words(b.raw) && sticker(a) == sticker(b);
                };
                const auto went_out = [&](const Message &m) {
                    return std::any_of(page.begin(), page.end(), [&](const Message &p) {
                        return p.author_id == m.author_id && same(p, m) && p.time_ms > m.time_ms - 60000 &&
                               std::none_of(ms.begin(), ms.end(), [&](const Message &x) { return x.id == p.id; }) &&
                               taken.insert(p.id).second;
                    });
                };
                std::vector<Message> later;
                for (const Message &m : ms)
                    if (m.pending || m.failed ? !went_out(m) : newer_id(m.id, newest))
                        later.push_back(m);
                for (const Message &m : take_live(snapshot_, request.channel_id)) // the same, of a channel not loaded until now
                    if (newer_id(m.id, newest) &&
                        std::none_of(later.begin(), later.end(), [&](const Message &x) { return x.id == m.id; }))
                        later.push_back(m);
                ms = std::move(page);
                ms.insert(ms.end(), later.begin(), later.end());
            }
            publish();
        }
        // Opening a channel reads it, up to the core's id when a later message was deleted.
        if (const std::string known = text(r, "newest"); newer_id(known, newest))
            newest = known;
        if (request.kind == Request::Kind::open_channel && !newest.empty())
            mark_read(request.channel_id, newest, request.me);
        break;
    }
    case Request::Kind::send: {
        json body{{"channel", request.channel_id}, {"content", request.content}, {"nonce", request.nonce}};
        if (!request.reply_to.empty())
            body["reply_to"] = request.reply_to;
        if (!request.sticker_id.empty())
            body["sticker"] = request.sticker_id;
        const Reply reply = http(port_, "POST", "/api/send", ours(body));
        const json r = json::parse(reply.body, nullptr, false);
        const int discord_status = r.is_discarded() ? 0 : clamp_num(num(r, "status", 0.0), 0);
        // No answer in time (the core may be waiting out a rate limit): it may still go out,
        // and its echo replaces the row. Only a refusal is "not sent" now; a row that never
        // hears back is, after a minute (poll_chat).
        if (reply.status <= 0)
            hui::sys::log("[CLIENT] send to %s: no answer yet, waiting for the echo", request.channel_id.c_str());
        else if (reply.status != 200 || discord_status < 200 || discord_status >= 300)
        {
            hui::sys::log("[CLIENT] send to %s failed (%d/%d)", request.channel_id.c_str(), reply.status,
                          discord_status);
            std::lock_guard<std::mutex> lock(mutex_);
            for (Message &m : edit_messages(snapshot_, request.channel_id))
                if (m.pending && m.nonce == request.nonce)
                {
                    m.pending = false;
                    m.failed = true;
                }
            publish();
        }
        break;
    }
    case Request::Kind::react: {
        json body{{"channel", request.channel_id}, {"message", request.message_id}, {"emoji", request.emoji},
                  {"remove", request.remove}};
        const Reply reply = http(port_, "POST", "/api/react", ours(body));
        if (reply.status != 200)
            hui::sys::log("[CLIENT] react failed (%d)", reply.status);
        break;
    }
    case Request::Kind::edit:
    case Request::Kind::remove: {
        if (request.message_id.rfind("pending-", 0) == 0) // never reached Discord: ours alone
        {
            if (request.kind == Request::Kind::remove)
            {
                std::lock_guard<std::mutex> lock(mutex_);
                std::vector<Message> &ms = edit_messages(snapshot_, request.channel_id);
                ms.erase(std::remove_if(ms.begin(), ms.end(),
                                        [&](const Message &m) { return m.id == request.message_id; }),
                         ms.end());
                publish();
            }
            break;
        }
        json body{{"channel", request.channel_id}, {"message", request.message_id}};
        if (request.kind == Request::Kind::edit)
            body["content"] = request.content;
        const Reply reply = http(port_, "POST", request.kind == Request::Kind::edit ? "/api/edit" : "/api/delete",
                                 ours(body));
        const json r = json::parse(reply.body, nullptr, false);
        const int discord_status = r.is_discarded() ? 0 : clamp_num(num(r, "status", 0.0), 0);
        if (reply.status != 200 || discord_status < 200 || discord_status >= 300)
            hui::sys::log("[CLIENT] %s failed (%d/%d)", request.kind == Request::Kind::edit ? "edit" : "delete",
                          reply.status, discord_status);
        break; // the gateway's MESSAGE_UPDATE / MESSAGE_DELETE changes the list
    }
    case Request::Kind::voice_person: {
        if (request.account != account_) // the chat poll can also switch accounts
            break;
        const json body = {{"user", request.user_id}, {"volume", request.value}, {"muted", request.mute}};
        const Reply reply = http(port_, "POST", "/api/voice/person", body.dump());
        const json result = json::parse(reply.body, nullptr, false);
        PersonAudio audio;
        std::lock_guard<std::mutex> lock(mutex_);
        snapshot_.person_reply = request.person_seq;
        if (reply.status == 200 && text(result, "user") == request.user_id && person_audio(result, audio))
        {
            if (audio.volume == 100 && !audio.muted)
                snapshot_.people.erase(request.user_id);
            else
                snapshot_.people[request.user_id] = audio;
        }
        else
        {
            snapshot_.person_failed = request.person_seq;
            snapshot_.person_failed_id = request.user_id;
            last_voice_ms_ = 0; // refresh the saved value even if just the reply was lost
        }
        publish();
        break;
    }
    case Request::Kind::voice_join:
    case Request::Kind::voice_call:
    case Request::Kind::voice_answer:
    case Request::Kind::voice_decline:
    case Request::Kind::voice_leave:
    case Request::Kind::voice_dismiss:
    case Request::Kind::voice_set:
    case Request::Kind::voice_output:
    case Request::Kind::voice_broadcast: {
        const char *path = "/api/voice/leave";
        json body = json::object();
        switch (request.kind)
        {
        case Request::Kind::voice_join:
            path = "/api/voice/join";
            body = {{"guild", request.guild_id}, {"channel", request.channel_id}};
            break;
        case Request::Kind::voice_call:
        case Request::Kind::voice_answer:
        case Request::Kind::voice_decline:
            // A chat refresh can overtake the queued press.
            if (request.join_only && !call_in(snapshot_, request.channel_id))
                return;
            path = request.kind == Request::Kind::voice_call     ? "/api/voice/call"
                   : request.kind == Request::Kind::voice_answer ? "/api/voice/answer"
                                                                 : "/api/voice/decline";
            body = {{"channel", request.channel_id}};
            // No top-level channel on a join-only request: older cores must fail closed.
            if (request.join_only)
                body = {{"join_only", body}};
            break;
        case Request::Kind::voice_dismiss:
            path = "/api/voice/dismiss";
            break;
        case Request::Kind::voice_set:
            path = "/api/voice/set";
            // Never the other one too: the screen may not show yet what was pressed just before.
            body = request.content == "deaf" ? json{{"deaf", request.deaf}} : json{{"mute", request.mute}};
            break;
        case Request::Kind::voice_output:
            path = "/api/voice/output";
            body = {{"tv", request.tv}};
            break;
        case Request::Kind::voice_broadcast:
            path = "/api/voice/broadcast";
            body = {{"on", request.on}};
            break;
        default:
            break;
        }
        const Reply reply = http(port_, "POST", path, body.dump());
        if (reply.status != 202)
            hui::sys::log("[CLIENT] %s answered %d", path, reply.status);
        last_voice_ms_ = 0; // the new state comes on the next poll
        break;
    }
    case Request::Kind::watch_open:
    case Request::Kind::watch_close: {
        const bool on = request.kind == Request::Kind::watch_open, camera = request.content == "camera";
        json body = {{"on", on}, {"camera", camera}};
        if (!request.user_id.empty()) // also on closing: only this person's
            body["user"] = request.user_id;
        Reply reply = http(port_, "POST", "/api/voice/watch", body.dump());
        // One takes the place of another: the core needs a moment to end that one. Only our own core is asked again.
        // ponytail: the other requests wait meanwhile, 2 s at most; a queue of its own if that is ever felt
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (on && reply.status == 409 && (reply.body == "Stop the other stream first." || reply.body == "Close the other camera first."))
        {
            usleep(100000);
            const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(until - std::chrono::steady_clock::now()).count();
            if (left < 100)
                break;
            reply = http(port_, "POST", "/api/voice/watch", body.dump(), kReplyMax, static_cast<int>(left));
        }
        last_voice_ms_ = 0;
        std::lock_guard<std::mutex> lock(mutex_);
        const bool taken = reply.status == 202;
        if (on && !taken)
        {
            ++snapshot_.watch_refusals;
            snapshot_.watch_refused = reply.status == 409 && !reply.body.empty() ? hui::i18n::tr(reply.body) : T("Dcord core is not responding.");
        }
        const Voice::Watch now{on ? "starting" : "off", on ? request.user_id : "", ""};
        const auto set = [&](Voice::Watch &shown) { // the last poll is older than this; a late close is not for the next one
            if (on || request.user_id.empty() || shown.user == request.user_id)
                shown = now;
        };
        auto &cameras = snapshot_.voice.watch_cameras;
        if (taken && !camera)
            set(snapshot_.voice.watch);
        else if (taken && !on)
            std::for_each(std::begin(cameras), std::end(cameras), set);
        else if (taken)
        {
            const json where = json::parse(reply.body, nullptr, false);
            if (const auto at = where.is_object() ? where.find("slot") : where.end(); at != where.end() && at->is_number_unsigned() && at->get<std::size_t>() < std::size(cameras))
                set(cameras[at->get<std::size_t>()]);
        }
        publish();
        break;
    }
    case Request::Kind::remoteplay_activate: {
        const Reply reply = http(port_, "POST", "/api/remoteplay/activate");
        last_voice_ms_ = 0;
        std::lock_guard<std::mutex> lock(mutex_);
        if (reply.status == 202)
        {
            // Accepted means it is done and the PS5 needs a restart; the next poll says the same.
            snapshot_.activation = Activation::idle;
            snapshot_.activation_error.clear();
            snapshot_.voice.rp_dummy.activated = snapshot_.voice.rp_dummy.restart_needed = true;
        }
        else
        {
            // Activation reports both rollback outcomes as plain-text 409s.
            if (reply.status == 409 && reply.body.find("couldn't be restored") != std::string::npos)
                snapshot_.activation = Activation::restore_failed;
            else if (reply.status == 409 && reply.body.find("were restored") != std::string::npos)
                snapshot_.activation = Activation::failed;
            else
                snapshot_.activation = Activation::error;
            snapshot_.activation_error = reply.status == 409 && !reply.body.empty() ? reply.body
                                         : reply.status <= 0 ? TN("Dcord core is not responding.")
                                                             : TN("Dcord couldn't activate the user.");
        }
        publish();
        break;
    }
    case Request::Kind::remoteplay_enable: {
        // A poll may have changed the setup step while this request was queued.
        std::unique_lock<std::mutex> lock(mutex_);
        if (setup_page(snapshot_) == SetupPage::remote_play && snapshot_.voice.rp_dummy.remote_play == "off" &&
            !setup_lock(snapshot_.voice))
        {
            lock.unlock();
            const Reply reply = http(port_, "POST", "/api/remoteplay/enable");
            if (reply.status == 202)
                poll_voice(); // Only the reported switch can advance the guide.
            lock.lock();
        }
        snapshot_.remoteplay_enabling = false;
        publish();
        break;
    }
    case Request::Kind::remoteplay_pair:
    case Request::Kind::remoteplay_unpair:
    case Request::Kind::remoteplay_use: {
        const char *path = request.kind == Request::Kind::remoteplay_pair     ? "/api/remoteplay/pair"
                           : request.kind == Request::Kind::remoteplay_unpair ? "/api/remoteplay/unpair"
                                                                              : "/api/remoteplay/use";
        json body = {{"user", request.user_id}};
        if (request.kind == Request::Kind::remoteplay_pair)
            body["pin"] = request.content;
        const Reply reply = http(port_, "POST", path, body.dump());
        if (reply.status != 202)
            hui::sys::log("[CLIENT] %s answered %d", path, reply.status);
        last_voice_ms_ = 0; // the pairing state comes on the next poll
        break;
    }
    case Request::Kind::relay_pick: {
        const Reply reply = http(port_, "POST", "/api/voice/relay_pick", json{{"dir", request.content}}.dump());
        {
            std::lock_guard<std::mutex> lock(mutex_);
            ++snapshot_.relay_pick_reply;
            snapshot_.relay_pick_error = reply.status == 202 ? "" : T("Couldn’t load the overlay. Try again.");
            publish();
        }
        last_voice_ms_ = 0;
        break;
    }
    case Request::Kind::overlay_reload: {
        const Reply reply = http(port_, "POST", "/api/overlay/reload");
        if (reply.status != 202)
            hui::sys::log("[CLIENT] /api/overlay/reload answered %d", reply.status);
        last_voice_ms_ = 0;
        break;
    }
    case Request::Kind::bt: {
        const std::string path = "/api/bt/" + request.content;
        const json body = request.content == "power" ? json{{"on", request.on}} : json{{"addr", request.user_id}};
        const Reply reply = http(port_, "POST", path.c_str(), body.dump());
        if (reply.status != 202)
            hui::sys::log("[CLIENT] %s answered %d", path.c_str(), reply.status);
        if (request.content == "connect")
        {
            std::lock_guard<std::mutex> lock(mutex_);
            snapshot_.bt_connect.seq = ++bt_connect_seq_;
            snapshot_.bt_connect.addr = request.user_id;
            snapshot_.bt_connect.accepted = reply.status == 202;
            snapshot_.bt_connect.voice_seq = snapshot_.voice_seq;
            publish();
        }
        last_voice_ms_ = 0;
        break;
    }
    case Request::Kind::set_pref: {
        {
            std::lock_guard<std::mutex> lock(mutex_); // shown at once, not at the next poll
            if (request.content != "golive_h265")
                snapshot_.prefs.set(request.content, request.value);
            show_language(snapshot_.prefs.language);
            publish();
        }
        json body{{request.content, request.value}};
        if (!request.user_id.empty())
            body["user"] = std::atoi(request.user_id.c_str());
        const Reply reply = http(port_, "POST", "/api/prefs", body.dump());
        if (reply.status != 202)
            hui::sys::log("[CLIENT] /api/prefs answered %d", reply.status);
        last_voice_ms_ = 0;
        break;
    }
    case Request::Kind::welcome_seen:
        hui::sys::log("[CLIENT] /api/welcome answered %d", http(port_, "POST", "/api/welcome",
            json{{"user", std::atoi(request.user_id.c_str())}, {"pages", (request.value & 1) != 0},
                 {"check", (request.value & 2) != 0}}.dump()).status);
        last_voice_ms_ = 0;
        break;
    case Request::Kind::reconnect:
        hui::sys::log("[CLIENT] /api/reconnect answered %d", http(port_, "POST", "/api/reconnect").status);
        break;
    case Request::Kind::quit: // the core stops (Go Live and the call first), then the app closes
        hui::sys::log("[CLIENT] /api/quit answered %d", http(port_, "POST", "/api/quit").status);
        quit_ = true;
        break;
    case Request::Kind::update_check: {
        const Reply reply = http(port_, "POST", "/api/update/check", request.on ? "{\"force\":true}" : "");
        hui::sys::log("[CLIENT] /api/update/check answered %d", reply.status);
        break;
    }
    case Request::Kind::update_start: {
        const Reply reply = http(port_, "POST", "/api/update/start");
        hui::sys::log("[CLIENT] /api/update/start answered %d", reply.status);
        if (reply.status != 202) // in a call, low space...: the offer shows why
        {
            const json r = json::parse(reply.body, nullptr, false);
            start_error_ = r.is_object() && !text(r, "error").empty() ? text(r, "error") : TN("The update did not start.");
        }
        break;
    }
    case Request::Kind::update_apply: // the app must go for the core to swap its files
    case Request::Kind::update_restore: {
        const char *path = request.kind == Request::Kind::update_apply ? "/api/update/apply" : "/api/update/restore";
        const int status = http(port_, "POST", path).status;
        hui::sys::log("[CLIENT] %s answered %d", path, status);
        if (status == 200) // a second press is refused, and must not take the first one back
            quit_ = true;
        break;
    }
    case Request::Kind::sign_out: {
        // The core ends the session with Discord, forgets it and quits; poll_state starts
        // it again, at the sign-in.
        const Reply reply = http(port_, "POST", "/api/signout");
        hui::sys::log("[CLIENT] /api/signout answered %d", reply.status);
        std::lock_guard<std::mutex> lock(mutex_);
        if (reply.status != 200)
        {
            if (reply.status == 502)
                snapshot_.sign_out_error = T("Could not reach Discord to sign out. You are still signed in; try again.");
            else if (reply.status <= 0)
                snapshot_.sign_out_error = T("Dcord core is not responding. Try again.");
            else
                snapshot_.sign_out_error = T("Could not sign out. Try again.");
            publish();
            break;
        }
        const bool reinstall = snapshot_.reinstall_needed;
        replace_snapshot(Snapshot{});
        last_voice_ms_ = 0;
        ++account_;
        snapshot_.reinstall_needed = reinstall;
        snapshot_.waiting_title = T("Signing out…");
        snapshot_.status_message = T("Back to sign-in in a moment.");
        ready_ = false;
        been_ready_ = false; // the core going away is the sign-out, not a drop
        signing_out_ = true;
        core_connection_.restart();
        events_next_ = -1; // the new core counts its events from the start
        banner_freshness_.reset();
        chat_version_ = -1;
        publish();
        break;
    }
    case Request::Kind::open_dm: {
        const Reply reply = http(port_, "POST", "/api/dm", ours({{"user", request.user_id}}));
        const json r = json::parse(reply.body, nullptr, false);
        if (reply.status == 200 && !r.is_discarded() && r.contains("body") && r["body"].is_object())
        {
            std::lock_guard<std::mutex> lock(mutex_);
            snapshot_.dm_by_user[request.user_id] = text(r["body"], "id");
            publish();
        }
        else
            hui::sys::log("[CLIENT] open DM failed (%d)", reply.status);
        break;
    }
    }
}

void ensure_core()
{
    g_core_startup.start([] {
        ensure_core_started(
            [] {
                const Reply reply = http(9041, "GET", "/api/state", {}, kReplyMax, 200);
                return core_reply(reply, json::parse(reply.body, nullptr, false));
            },
            [](std::int64_t budget_ms) { start_core(budget_ms); }, [] { return steady_ms(); },
            [](std::int64_t ms) { usleep(static_cast<useconds_t>(ms * 1000)); });
    });
}

} // namespace discord
