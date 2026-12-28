// SPDX-License-Identifier: AGPL-3.0-or-later
// Exercise the real state poll against a host HTTP fixture, with no client threads.
#include <atomic>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <vector>
#include "discord/model.hpp"
#include "discord/request.hpp"
#include "discord/core_connection.hpp"
#define private public
#include "discord/client.hpp"
#undef private
#include "platform/ps5/sce_module.hpp"

namespace
{
std::atomic<bool> startup_entered{false}, startup_release{false};
}

namespace hui::ps5
{
static std::string fixture_key(64, 'a');
std::string fixture_core_key() { return fixture_key; }
}
// Exercise key transmission without reading the console's /app0/control.key.
#define core_key fixture_core_key
#include "../app/src/discord/client.cpp"
#undef core_key

#include <cassert>
#include <functional>
#include <poll.h>
#include <unistd.h>
#include <thread>
#include "discord/sample.hpp"

namespace hui::sys
{
void log(const char *, ...) {}
}

// Unused image paths still occur in the client's thread entry points.
namespace discord
{
std::string mark_emoji(const std::string &raw, std::vector<Emoji> &) { return raw; } // sample.cpp send path
std::size_t emoji_length(std::string_view, std::size_t) { return 0; }
bool render_lottie(const std::string &, int, FrameSheet &, int) { return false; }
bool decode_gif(const std::string &, FrameSheet &) { return false; }
}
extern "C"
{
stbi_uc *stbi_load_from_memory(stbi_uc const *, int, int *, int *, int *, int) { return nullptr; }
void stbi_image_free(void *) {}
}

int main()
{
    alarm(120); // a startup worker that never runs fails the test instead of hanging make test
    {
        discord::Snapshot sample = discord::sample_snapshot();
        sample.bt.name = "AirPods Pro";
        sample.bt.addr = "aa:bb";
        sample.bt.route = "airpods";
        sample.bt.mic = "on";
        sample.bt.airpods = true;
        sample.bt.delay_ms = 150;
        const auto bonds = sample.bt.devices.size();
        discord::Request power;
        power.kind = discord::Request::Kind::bt;
        power.content = "power";
        power.on = false;
        discord::apply_sample(sample, power);
        assert(!sample.bt.on && !sample.bt.enabled && sample.bt.state == "off");
        assert(sample.bt.name.empty() && sample.bt.addr.empty() && sample.bt.route.empty());
        assert(sample.bt.mic.empty() && !sample.bt.airpods && sample.bt.delay_ms == -1);
        assert(sample.bt.devices.size() == bonds);
    }
    int listener = socket(AF_INET, SOCK_STREAM, 0);
    assert(listener >= 0);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    assert(bind(listener, reinterpret_cast<sockaddr *>(&address), sizeof address) == 0);
    socklen_t length = sizeof address;
    assert(getsockname(listener, reinterpret_cast<sockaddr *>(&address), &length) == 0);
    assert(listen(listener, 1) == 0);
    discord::Client client(ntohs(address.sin_port));
    const auto serve_one = [&](const std::string &body, int status, std::string *seen_request = nullptr,
                               const std::function<void()> &meanwhile = {}) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        const auto wait_ready = [&](int fd, short events) {
            const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
                deadline - std::chrono::steady_clock::now()).count();
            assert(remaining > 0);
            pollfd pfd{fd, events, 0};
            const int rc = ::poll(&pfd, 1, static_cast<int>(remaining));
            assert(rc == 1 && (pfd.revents & events));
        };
        pollfd pending{listener, POLLIN, 0};
        wait_ready(pending.fd, POLLIN);
        int peer = accept(listener, nullptr, nullptr);
        assert(peer >= 0);
        const int flags = fcntl(peer, F_GETFL, 0);
        assert(flags >= 0 && fcntl(peer, F_SETFL, flags | O_NONBLOCK) == 0);
        constexpr std::size_t header_limit = 4096;
        std::string request;
        char buffer[1024];
        for (;;) {
            wait_ready(peer, POLLIN);
            const ssize_t n = recv(peer, buffer, sizeof buffer, 0);
            if (n < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK))
                continue;
            assert(n > 0);
            assert(static_cast<std::size_t>(n) <= header_limit - request.size());
            request.append(buffer, static_cast<std::size_t>(n));
            const auto end = request.find("\r\n\r\n");
            if (end == std::string::npos)
                continue;
            const std::string field = "\r\nContent-Length: ";
            const auto at = request.find(field);
            assert(at < end);
            if (request.size() >= end + 4 + std::stoul(request.substr(at + field.size())))
                break; // the body can arrive separately
        }
        const std::string key_header = "\r\nX-Core-Key: " + hui::ps5::fixture_key + "\r\n";
        assert(request.find(key_header) < request.find("\r\n\r\n"));
        if (seen_request)
            *seen_request = request;
        if (meanwhile) // the request is on its way: what happens until the answer
            meanwhile();
        if (status == 0) // transport failure after receiving the request
        {
            close(peer);
            return;
        }
        const std::string response = "HTTP/1.1 " + std::to_string(status) + " Fixture\r\nContent-Length: " +
            std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
        std::size_t sent = 0;
        while (sent < response.size()) {
            wait_ready(peer, POLLOUT);
            const ssize_t n = send(peer, response.data() + sent, response.size() - sent, 0);
            if (n < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK))
                continue;
            assert(n > 0);
            sent += static_cast<std::size_t>(n);
        }
        close(peer);
    };
    const auto exchange = [&](const std::string &body, int status, auto operation) {
        std::thread server([&] { serve_one(body, status); });
        operation();
        server.join();
    };
    const auto no_connection = [&] {
        pollfd pending{listener, POLLIN, 0};
        assert(::poll(&pending, 1, 20) == 0); // no queued second /api/quit connection
    };
    const auto poll = [&](const char *state, const char *session) {
        const std::string body = std::string("{\"api_version\":6,\"state\":\"") + state + "\"" + session + "}";
        exchange(body, 200, [&] { client.poll_state(); });
    };
    { // Opening a channel reads it, up to the core's id when a later message was deleted.
        discord::Client chat(ntohs(address.sin_port));
        discord::Request open;
        open.kind = discord::Request::Kind::open_channel;
        open.channel_id = "5";
        const auto page = [](const std::string &newest, const std::string &id) {
            return "{\"status\":200,\"newest\":\"" + newest + "\",\"body\":[" +
                   (id.empty() ? "" : "{\"id\":\"" + id + "\",\"channel_id\":\"5\",\"content\":\"hi\"}") + "]}";
        };
        for (const auto &body : {page("501", "400"), page("400", "501"), page("501", ""), page("", "501")}) {
            std::string ack;
            std::thread server([&] {
                serve_one(body, 200);
                serve_one("{}", 200, &ack);
            });
            chat.handle(open);
            server.join();
            assert(ack.starts_with("POST /api/ack ") && ack.ends_with("{\"channel\":\"5\",\"me\":\"\",\"message\":\"501\"}"));
        }
        // What is typed or pressed says under which account, as known at that moment.
        open.message_id = open.user_id = "7";
        open.content = open.emoji = "x";
        using K = discord::Request::Kind;
        for (const K kind : {K::send, K::react, K::edit, K::remove, K::open_dm})
        {
            open.kind = kind;
            chat.snapshot_.me.id = "1";
            chat.submit(open);
            chat.snapshot_.me.id = "2"; // before the client thread comes to it
            std::string sent;
            std::thread server([&] { serve_one("{\"status\":200}", 200, &sent); });
            chat.handle(chat.queue_.back());
            server.join();
            assert(sent.find("\"me\":\"1\"") != std::string::npos);
        }
        open.kind = discord::Request::Kind::prefetch; // nobody opened it
        exchange(page("501", "400"), 200, [&] { chat.handle(open); });
        no_connection();
    }
    {
        discord::Client call(ntohs(address.sin_port));
        auto &s = call.snapshot_;
        s.me.id = "10";
        const char *voice = R"({"state":"connected","people":{"10":{"volume":0,"muted":true},)"
                            R"("20":{"volume":80,"muted":true},"30":{"volume":201,"muted":false}}})";
        exchange(voice, 200, [&] { call.poll_voice(); });
        assert(s.people.size() == 1 && s.people.at("20").volume == 80 && s.people.at("20").muted);

        discord::Request r;
        r.kind = discord::Request::Kind::voice_person;
        r.user_id = s.me.id;
        call.submit(r);
        assert(call.queue_.empty());
        r.user_id = "20";
        r.mute = true;
        r.value = 90;
        r.person_seq = 1;
        call.submit(r);
        r.user_id = "30";
        r.person_seq = 2;
        call.submit(r);
        r.user_id = "20";
        for (int i = 3; i <= 13; ++i) {
            r.value += 10;
            r.person_seq = i;
            call.submit(r);
        }
        assert(call.queue_.size() == 2 && call.queue_.front().person_seq == 2);
        assert(call.queue_.back().person_seq == 13 && call.queue_.back().value == 200);
        exchange(voice, 200, [&] { call.poll_voice(); }); // polling does not acknowledge queued edits
        assert(!s.person_reply && s.people.at("20").volume == 80);
        exchange("storage full", 507, [&] { call.handle(call.queue_.front()); });
        assert(s.person_reply == 2 && s.person_failed == 2 && s.person_failed_id == "30");
        assert(!s.people.count("30"));
        std::string request;
        std::thread server([&] { serve_one(R"({"user":"20","volume":200,"muted":true})", 200, &request); });
        call.handle(call.queue_.back());
        server.join();
        call.queue_.clear();
        assert(request.find("POST /api/voice/person ") == 0);
        const auto posted = nlohmann::json::parse(request.substr(request.find("\r\n\r\n") + 4));
        assert(posted["user"] == "20" && posted["volume"] == 200 && posted["muted"] == true);
        assert(s.person_reply == 13 && s.person_failed == 2 && s.people.at("20").volume == 200);
        r.person_seq = 14;
        r.value = 100;
        r.mute = false;
        exchange(R"({"user":"30","volume":100,"muted":false})", 200, [&] { call.handle(r); });
        assert(s.person_failed == 14 && s.people.at("20").volume == 200 && s.people.at("20").muted);
        r.person_seq = 15;
        exchange(R"({"user":"20","volume":100,"muted":false})", 200, [&] { call.handle(r); });
        assert(s.person_reply == 15 && s.people.empty());
        ++call.account_;
        call.submit(r);
        assert(call.queue_.empty());
        call.handle(r);
        no_connection();
    }
    {
        discord::Client call(ntohs(address.sin_port));
        // Mute, then undeafen before the screen shows it: neither says anything about the other.
        for (const char *which : {"mute", "deaf"}) {
            discord::Request r;
            r.kind = discord::Request::Kind::voice_set;
            r.content = which;
            std::string request;
            std::thread server([&] { serve_one("{}", 200, &request); });
            call.handle(r);
            server.join();
            const auto posted = nlohmann::json::parse(request.substr(request.find("\r\n\r\n") + 4));
            assert(posted.size() == 1 && posted[which] == false);
        }
        {
            discord::Request r;
            r.kind = discord::Request::Kind::voice_dismiss;
            std::string request;
            std::thread server([&] { serve_one("{}", 202, &request); });
            call.handle(r);
            server.join();
            assert(request.starts_with("POST /api/voice/dismiss "));
        }
        // Restart pressed twice: the refused second one does not keep the app open.
        discord::Request r;
        r.kind = discord::Request::Kind::update_apply;
        exchange("{}", 200, [&] { call.handle(r); });
        exchange("{}", 409, [&] { call.handle(r); });
        assert(call.quit_);
    }
    {
        discord::Client setup(ntohs(address.sin_port));
        discord::Request r;
        r.kind = discord::Request::Kind::remoteplay_activate;
        setup.submit(r);
        setup.submit(r);
        assert(setup.queue_.size() == 1 && setup.snapshot_.activation == discord::Activation::running);
        setup.queue_.clear();
        std::string request;
        std::thread server([&] { serve_one("{}", 202, &request); });
        setup.handle(r);
        server.join();
        assert(request.find("POST /api/remoteplay/activate ") == 0);
        assert(setup.snapshot_.activation == discord::Activation::idle);
        assert(setup.snapshot_.voice.rp_dummy.restart_needed && setup.snapshot_.voice.rp_dummy.activated);
        exchange(R"({"state":"idle","broadcast":{"dummy":{"exists":true,"activated":false,"restart_needed":true,"remote_play":"off","in_front":true}}})",
                 200, [&] { setup.poll_voice(); });
        const auto &d = setup.snapshot_.voice.rp_dummy;
        assert(d.loaded && d.in_front && d.activated && d.restart_needed && d.remote_play == "off");
        // An older core has no such field: its pairing still counts. Empty means unreadable.
        exchange(R"({"state":"idle","broadcast":{"dummy":{"exists":true,"activated":true}}})", 200,
                 [&] { setup.poll_voice(); });
        assert(d.remote_play == "on");
        exchange(R"({"state":"idle","broadcast":{"dummy":{"exists":true,"activated":true,"remote_play":""}}})", 200,
                 [&] { setup.poll_voice(); });
        assert(d.remote_play.empty());
        assert(setup.snapshot_.activation == discord::Activation::idle);
        exchange("Activation failed. The previous settings were restored.", 409, [&] { setup.handle(r); });
        assert(setup.snapshot_.activation == discord::Activation::failed);
        exchange("Leave the call before activating the user.", 409, [&] { setup.handle(r); });
        assert(setup.snapshot_.activation == discord::Activation::error);
        exchange("Activation failed and the previous settings couldn't be restored. Don't continue the setup.",
                 409, [&] { setup.handle(r); });
        assert(setup.snapshot_.activation == discord::Activation::restore_failed);
    }
    {
        discord::Client setup(ntohs(address.sin_port));
        discord::Request r;
        r.kind = discord::Request::Kind::remoteplay_enable;
        auto &d = setup.snapshot_.voice.rp_dummy;
        d.loaded = d.exists = true;
        d.remote_play = "off";
        setup.handle(r);
        d.activated = d.restart_needed = true;
        setup.handle(r);
        d.restart_needed = false;
        d.remote_play.clear();
        setup.handle(r);
        no_connection();

        d.remote_play = "off";
        setup.submit(r);
        setup.submit(r);
        assert(setup.queue_.size() == 1 && setup.snapshot_.remoteplay_enabling);
        setup.queue_.clear();
        exchange("Unavailable", 409, [&] { setup.handle(r); });
        assert(!setup.snapshot_.remoteplay_enabling && d.remote_play == "off");
        for (const char *value : {"off", "on"})
        {
            std::string post, poll;
            std::thread server([&] {
                serve_one("{}", 202, &post);
                serve_one(std::string(R"({"state":"idle","broadcast":{"dummy":{"exists":true,"activated":true,"remote_play":")") +
                          value + R"("}}})", 200, &poll);
            });
            setup.handle(r);
            server.join();
            assert(post.starts_with("POST /api/remoteplay/enable ") && poll.starts_with("GET /api/voice "));
            assert(!setup.snapshot_.remoteplay_enabling && d.remote_play == value);
        }
        setup.handle(r);
        no_connection();
    }
    {
        discord::Client health(ntohs(address.sin_port));
        static std::int64_t health_now = 100;
        health.steady_clock_ = []() -> std::int64_t { return health_now; };
        health.snapshot_.connection = discord::Connection::ready;
        health.core_connection_.observe(discord::CoreConnection::Reply::state, health_now); // a core answers
        const std::string running = R"({"running":true,"finished_ms":0,"checks":[{"id":"network","status":"running","detail":"Checking Discord","fix":"retry"}]})";
        const std::string warning = R"({"running":false,"finished_ms":123,"checks":[{"id":"storage","status":"warn","detail":"Cannot save sign-in","fix":"retry"}]})";
        // Startup polls even an already-ready session, and publishes parsed data.
        std::string fetched;
        std::thread first_health([&] { serve_one(running, 200, &fetched); });
        health.update_health();
        first_health.join();
        assert(fetched.find("GET /api/health ") == 0);
        assert(fetched.find("\r\nX-Discord-Native: 1\r\n") < fetched.find("\r\n\r\n"));
        discord::Snapshot taken;
        assert(health.take(taken));
        assert(taken.health.valid && taken.health.running && taken.health.checks.size() == 1);
        assert(taken.health.checks[0].id == "network");
        assert(taken.health.checks[0].status == discord::HealthStatus::running);
        assert(taken.health.checks[0].detail == "Checking Discord");
        assert(taken.health.checks[0].fix == "retry");
        health_now += 999;
        health.update_health();
        no_connection();
        ++health_now;
        // Ready sessions keep polling at one second until the run settles.
        exchange(warning, 200, [&] { health.update_health(); });
        assert(health.take(taken) && taken.health.finished_ms == 123);
        assert(discord::warns(taken.health) && !discord::blocks(taken.health));
        health_now += 10000;
        health.update_health();
        no_connection(); // settled ready sessions stop
        health.snapshot_.connection = discord::Connection::signing_in;
        exchange(warning, 200, [&] { health.update_health(); });
        health_now += 9999;
        health.update_health();
        no_connection();
        ++health_now;
        exchange(warning, 200, [&] { health.update_health(); });

        // Preserve a valid diagnostic (including its block) through 503 and transport failure.
        const std::string blocked = R"({"running":false,"finished_ms":456,"checks":[{"id":"network","status":"block","detail":"Allow Discord."}]})";
        exchange(blocked, 200, [&] { health.poll_health(); });
        for (int status : {503, 0})
        {
            exchange("", status, [&] { health.poll_health(); });
            assert(health.take(taken) && taken.health.valid && taken.health.finished_ms == 456);
            assert(discord::blocks(taken.health));
        }
        // A core that answers its state but never its checks blocks sign-in after a few tries.
        for (int i = 2; i < discord::Client::kHealthTries; ++i)
            exchange("", 503, [&] { health.poll_health(); });
        assert(health.take(taken) && taken.health.valid && !discord::checks_running(taken.health));
        assert(taken.health.checks.size() == 1 && taken.health.checks[0].id == "checks");
        assert(discord::blocks(taken.health));
        exchange(blocked, 200, [&] { health.poll_health(); }); // an answer resets the count
        assert(health.take(taken) && taken.health.finished_ms == 456 && health.health_failures_ == 0);

        // Startup gates state, GET and queued POST without losing the rerun.
        discord::g_core_startup.start([] {
            startup_entered = true;
            while (!startup_release)
                std::this_thread::yield();
        });
        while (!startup_entered)
            std::this_thread::yield();
        assert(discord::g_core_startup.pending());
        health_now += 10000; // an otherwise-due settled GET must also wait
        health.update_health();
        health.poll_state();
        no_connection();
        discord::Request recheck;
        recheck.kind = discord::Request::Kind::recheck_health;
        recheck.account = 999; // console-side requests survive account changes
        health.submit(recheck);
        health.submit(recheck); // coalesce repeated presses
        assert(health.queue_.size() == 1 && health.health_recheck_);
        assert(health.take(taken) && taken.health.running);
        health.update_health();
        no_connection();
        assert(health.health_recheck_ && health.queue_.size() == 1);
        startup_release = true;
        while (discord::g_core_startup.pending())
            std::this_thread::yield();
        std::string posted;
        hui::ps5::fixture_key.clear(); // health reruns do not require a key
        std::thread server([&] { serve_one(running, 200, &posted); });
        health.update_health();
        server.join();
        assert(health.queue_.empty() && !health.health_recheck_);
        assert(posted.find("POST /api/health ") == 0);
        assert(posted.find("\r\nX-Discord-Native: 1\r\n") < posted.find("\r\n\r\n"));
        hui::ps5::fixture_key.assign(64, 'a');
        assert(health.take(taken) && taken.health.running);

        // Malformed 200 replies replace diagnostics but remain running, retrying at 1s.
        health.snapshot_.connection = discord::Connection::ready;
        exchange("not JSON", 200, [&] { health.poll_health(); });
        assert(health.take(taken) && !taken.health.valid && discord::checks_running(taken.health));
        health_now += 1000;
        const std::string row_running = R"({"running":false,"finished_ms":0,"checks":[{"id":"network","status":"running"}]})";
        exchange(row_running, 200, [&] { health.update_health(); });
        assert(health.take(taken) && !taken.health.running && discord::checks_running(taken.health));
        health_now += 1000;
        exchange(warning, 200, [&] { health.update_health(); });
        exchange(R"({"api_version":6,"state":"login","session":1})", 200,
                 [&] { health.poll_state(); });
        assert(health.snapshot_.core_error.empty());
        exchange(R"({"api_version":6,"state":"ready","session":2})", 200,
                 [&] { health.poll_state(); });
        assert(health.snapshot_.health.finished_ms == 123 && health.snapshot_.core_error.empty());
        exchange("", 0, [&] { health.poll_state(); });
        assert(health.snapshot_.core_error.empty()); // transient state failure never creates a block

        // A core that stopped answering its state is not asked for checks at all.
        health.update_health();
        no_connection();
        health.core_connection_.observe(discord::CoreConnection::Reply::state, health_now);

        // A failed rerun is sent again after a second, not on the next loop tick.
        health.health_failures_ = 0;
        discord::Request again;
        again.kind = discord::Request::Kind::recheck_health;
        health.submit(again);
        std::string first_post;
        std::thread failing([&] { serve_one("", 503, &first_post); });
        health.update_health();
        failing.join();
        assert(first_post.find("POST /api/health ") == 0 && health.health_retry_post_);
        health.update_health();
        no_connection(); // too soon
        health_now += 1000;
        std::string second_post;
        std::thread retry([&] { serve_one(warning, 200, &second_post); });
        health.update_health();
        retry.join();
        assert(second_post.find("POST /api/health ") == 0 && !health.health_retry_post_);

        // Unreadable 200s count as failures too, so polling cannot run at 1 s forever.
        for (int i = 0; i < discord::Client::kHealthTries; ++i)
            exchange("not JSON", 200, [&] { health.poll_health(); });
        assert(health.take(taken) && taken.health.checks.size() == 1 && taken.health.checks[0].id == "checks");
    }
    for (const char *body : {"not JSON", R"({"api_version":6})"})
    {
        discord::Client busy(ntohs(address.sin_port));
        for (int i = 0; i < 4; i++)
            exchange(body, 200, [&] { busy.poll_state(); });
        assert(busy.snapshot_.status_message.empty() && busy.snapshot_.core_error.empty()); // one bad reply is no proof
        exchange(body, 200, [&] { busy.poll_state(); });
        assert(busy.snapshot_.connection == discord::Connection::starting);
        assert(busy.snapshot_.status_message == "Port 9041 is used by another program. Restart the console.");
        assert(busy.snapshot_.core_error == busy.snapshot_.status_message);
        exchange(R"({"api_version":6,"state":"login"})", 200, [&] { busy.poll_state(); });
        assert(busy.snapshot_.status_message.empty() && busy.snapshot_.core_error.empty());
    }
    {
        discord::Client busy(ntohs(address.sin_port));
        for (int i = 0; i < 6; i++)
            exchange("", i % 2 ? 503 : 400, [&] { busy.poll_state(); }); // busy core, bad key

        assert(busy.snapshot_.status_message.empty() && busy.snapshot_.core_error.empty());
    }
    {
        discord::Client admission(ntohs(address.sin_port));
        exchange(R"({"api_version":5,"state":"login","update":{"state":"idle"}})", 200,
                 [&] { admission.poll_state(); });
        assert(!admission.update_checked_ && !admission.ready_);
        assert(admission.snapshot_.core_error.find("core API") != std::string::npos);
        exchange(R"({"api_version":6,"state":"login","update":{"state":"idle"}})", 200,
                 [&] { admission.poll_state(); });
        assert(admission.update_checked_ && admission.snapshot_.core_error.empty());
    }
    {
        discord::Client failed_launch(ntohs(address.sin_port));
        discord::g_core_launcher.error = "Dcord core file is missing, unreadable, or too big. Reinstall Dcord.";
        exchange("", 0, [&] { failed_launch.poll_state(); });
        assert(failed_launch.snapshot_.core_error == discord::g_core_launcher.error);
        exchange(R"({"api_version":6,"state":"ready"})", 200, [&] { failed_launch.poll_state(); });
        assert(failed_launch.snapshot_.core_error.empty() && discord::g_core_launcher.error.empty());
    }
    {
        discord::Client keys(ntohs(address.sin_port));
        hui::ps5::fixture_key.clear();
        exchange(R"({"api_version":6,"state":"login","key_error":"control.key unreadable"})", 200,
                 [&] { keys.poll_state(); });
        assert(keys.snapshot_.core_error.find("No core key") == 0);
        // Valid state clears the old error, then re-detects a key failure on that same reply.
        hui::ps5::fixture_key.assign(64, 'a');
        exchange(R"({"api_version":6,"state":"login","key_error":"permission denied"})", 200,
                 [&] { keys.poll_state(); });
        assert(keys.snapshot_.core_error == "Core key: permission denied");
        exchange(R"({"api_version":6,"state":"login","qr":"1"})", 200,
                 [&] { keys.poll_state(); });
        assert(keys.snapshot_.core_error.empty());
        exchange(R"({"error":"key"})", 403, [&] { keys.poll_state(); });
        assert(keys.snapshot_.core_error.find("core rejected app key") != std::string::npos);
        exchange(R"({"api_version":6,"state":"ready"})", 200, [&] { keys.poll_state(); });
        assert(keys.snapshot_.core_error.empty());
    }
    {
        discord::Client timed(ntohs(address.sin_port));
        timed.steady_clock_ = []() -> std::int64_t { return 123456; };
        exchange("", 304, [&] { timed.poll_chat(); });
        exchange("", 304, [&] { timed.poll_voice(); });
        exchange("", 304, [&] { timed.poll_mentions(); });
        assert(timed.last_chat_ms_ == 123456 && timed.last_voice_ms_ == 123456 && timed.last_mentions_ms_ == 123456);
        // A list from before an edit is not taken, and asked for again in 2 s; at once if events were missed too.
        const auto meanwhile = [&](const std::function<void()> &happens) {
            std::thread server([&] { serve_one(R"({"body":[{"id":"1","channel_id":"c","content":"x"}]})", 200, nullptr, happens); });
            timed.poll_mentions();
            server.join();
            assert(timed.snapshot_.mentions.empty());
        };
        meanwhile([&] { ++timed.changes_; });
        assert(timed.last_mentions_ms_ == 123456 - 28000);
        meanwhile([&] { ++timed.changes_, timed.last_mentions_ms_ = 0; });
        assert(timed.last_mentions_ms_ == 0);
        discord::Request restart;
        restart.kind = discord::Request::Kind::qr_restart;
        std::string posted;
        std::thread server([&] {
            serve_one(R"({"ok":true})", 202, &posted);
            serve_one(R"({"api_version":6,"state":"login"})", 200);
        });
        timed.handle(restart);
        server.join();
        assert(posted.find("POST /api/qr-restart ") == 0);
        assert(timed.snapshot_.connection == discord::Connection::signing_in);
        restart.kind = discord::Request::Kind::link_browser;
        std::thread opened([&] {
            serve_one(R"({"ok":true})", 202, &posted);
            serve_one(R"({"api_version":6,"state":"link"})", 200);
        });
        timed.handle(restart);
        opened.join();
        assert(posted.find("POST /api/link-browser ") == 0);
        std::thread refused([&] {
            serve_one(R"({"ok":false})", 409, &posted);
            serve_one(R"({"api_version":6,"state":"link_wait"})", 200);
        });
        timed.handle(restart);
        refused.join();
        assert(!timed.browser_error_.empty() && timed.snapshot_.login_link && !timed.snapshot_.login_link_ready);
        std::thread fresh([&] { serve_one(R"({"api_version":6,"state":"link"})", 200); });
        timed.poll_state();
        fresh.join();
        assert(timed.browser_error_.empty() && timed.snapshot_.login_link_ready); // the core waits anew: the old error is gone
        for (const bool keep : {true, false})
        {
            restart.kind = keep ? discord::Request::Kind::login_keep : discord::Request::Kind::login_other;
            timed.snapshot_.login_confirm = true;
            timed.snapshot_.login_name = "Nice Name";
            restart.content = "Old Name";
            timed.handle(restart); // for an earlier question: nothing is sent, or this would wait for a server
            restart.content = "Nice Name";
            std::thread answered([&] {
                serve_one(R"({"ok":true})", 202, &posted);
                serve_one(R"({"api_version":6,"state":"confirm","user":"Nice Name"})", 200);
            });
            timed.handle(restart);
            answered.join();
            assert(posted.find(keep ? "POST /api/login-keep " : "POST /api/login-other ") == 0);
            assert(timed.snapshot_.connection == discord::Connection::signing_in && timed.snapshot_.login_confirm &&
                   timed.snapshot_.login_name == "Nice Name");
        }
        for (const bool link : {true, false})
        {
            restart.kind = link ? discord::Request::Kind::link_login : discord::Request::Kind::qr_login;
            std::thread ways([&] {
                serve_one(R"({"ok":true})", 202, &posted);
                serve_one(link ? R"({"api_version":6,"state":"link"})"
                               : R"({"api_version":6,"state":"login"})", 200);
            });
            timed.handle(restart);
            ways.join();
            assert(posted.find(link ? "POST /api/link-login " : "POST /api/qr-login ") == 0);
            assert(timed.snapshot_.connection == discord::Connection::signing_in && timed.snapshot_.login_link == link);
        }
    }
    {
        discord::Client login(ntohs(address.sin_port));
        exchange(R"({"api_version":6,"state":"login","key_error":"cannot write /usb/control.key: Read-only file system"})", 200,
                 [&] { login.poll_state(); });
        assert(login.snapshot_.login_key_problem);
        assert(login.snapshot_.login_note.find("Core key: cannot write") == 0);
        assert(login.snapshot_.login_note.find("No core key") == std::string::npos);
        exchange(R"({"api_version":6,"state":"scanned","key_error":"write failed"})", 200,
                 [&] { login.poll_state(); });
        assert(!login.snapshot_.login_key_problem);
        exchange(R"({"api_version":6,"state":"login","qr":"1","qr_size":1,"key_error":"write failed"})", 200,
                 [&] { login.poll_state(); });
        assert(!login.snapshot_.login_key_problem);
        hui::ps5::fixture_key.clear();
        exchange(R"({"api_version":6,"state":"login"})", 200, [&] { login.poll_state(); });
        assert(login.snapshot_.login_key_problem);
        assert(login.snapshot_.login_note == "No core key: /app0/control.key missing or short");
        hui::ps5::fixture_key.assign(64, 'a');
    }
    {
        // The captcha page belongs to the console user it was asked for.
        const auto asked = [&](const char *user, const char *page) {
            const std::string more = std::string(",\"session\":1,\"captcha\":true,\"qr\":\"01\",\"qr_url\":\"") + page +
                                     "\",\"console_user\":" + user;
            poll("login", more.c_str());
            return client.snapshot_.login_captcha;
        };
        for (const char *user : {"-1", "17", "-1"}) // unknown is no switch
            assert(asked(user, "http://192.0.2.1:5/a") == "http://192.0.2.1:5/a" && client.snapshot_.login_qr == "01");
        assert(asked("18", "http://192.0.2.1:5/a").empty() && client.snapshot_.login_qr.empty());
        assert(asked("18", "http://192.0.2.1:6/b") == "http://192.0.2.1:6/b");
        client.browser_error_ = "about the check"; // over with it: the core's reason counts
        poll("login", ",\"session\":1,\"refused\":true,\"note\":\"refused\"");
        assert(client.snapshot_.login_captcha.empty() && client.snapshot_.login_refused &&
               client.snapshot_.login_note == "refused");
        poll("login", ",\"session\":1");
        assert(!client.snapshot_.login_refused);
    }
    poll("starting", ",\"session\":1,\"console_user\":-1,\"console_generation\":0");
    assert(client.snapshot_.console_user == -1 && client.snapshot_.console_generation == 0);
    poll("ready", ",\"session\":1,\"console_user\":17,\"console_generation\":4");
    assert(client.snapshot_.console_user == 17 && client.snapshot_.console_generation == 4);
    poll("ready", ",\"session\":1,\"console_user\":17,\"console_generation\":4");
    assert(client.snapshot_.console_user == 17 && client.snapshot_.console_generation == 4);
    client.snapshot_.me.id = "old-account";
    discord::Request theirs;
    theirs.kind = discord::Request::Kind::send;
    client.queue_.push_back(theirs);
    exchange(R"({"me":{"id":"new-account"},"version":1})", 200,
             [&] { client.poll_chat(); });
    assert(client.queue_.empty()); // written by the old account: it does not go out as the new one
    assert(client.snapshot_.console_user == 17 && client.snapshot_.console_generation == 4);
    poll("ready", ",\"session\":1,\"console_user\":4294967295,\"console_generation\":4294967296");
    assert(client.snapshot_.console_user == -1 && client.snapshot_.console_generation == 0);
    poll("ready", ",\"session\":1,\"console_user\":17.5,\"console_generation\":4.5");
    assert(client.snapshot_.console_user == -1 && client.snapshot_.console_generation == 0);
    {
        // Another language: what the app says in loaded chats follows, what people wrote does not.
        discord::Client words(ntohs(address.sin_port));
        words.snapshot_.me.id = "1";
        hui::i18n::set_choice(LANGUAGE_ENGLISH);
        words.chat_language_ = hui::i18n::language();
        std::vector<discord::Message> &loaded = discord::edit_messages(words.snapshot_, "5");
        loaded.push_back(discord::message_from(nlohmann::json::parse(R"({"id":"7","channel_id":"5","type":2})"), "1"));
        loaded.push_back(discord::message_from(nlohmann::json::parse(R"({"id":"8","channel_id":"5","content":"left the group."})"), "1"));
        assert(loaded[0].content == "left the group.");
        hui::i18n::set_choice(LANGUAGE_FIRST_TRANSLATED);
        exchange(R"({"me":{"id":"1"},"version":1})", 200, [&] { words.poll_chat(); });
        const std::vector<discord::Message> &now = *words.snapshot_.messages["5"];
        assert(now[0].content == T("left the group.") && now[0].content != "left the group." && now[1].content == "left the group.");
        // There and back before the next poll: a text may have come in the other language.
        words.show_language(LANGUAGE_ENGLISH);
        discord::edit_messages(words.snapshot_, "5").push_back(discord::message_from(nlohmann::json::parse(R"({"id":"9","channel_id":"5","type":2})"), "1"));
        words.show_language(LANGUAGE_FIRST_TRANSLATED);
        exchange(R"({"me":{"id":"1"},"version":1})", 200, [&] { words.poll_chat(); });
        assert(words.snapshot_.messages["5"]->back().content == T("left the group."));
        hui::i18n::set_choice(LANGUAGE_ENGLISH);
    }
    poll("ready", ",\"session\":1"); // older cores cannot select a user-bound resource
    assert(client.snapshot_.console_user == -1 && client.snapshot_.console_generation == 0);
    client.snapshot_.me.id = "same-user";
    client.snapshot_.voice.state = discord::VoiceState::connected;
    client.snapshot_.voice.channel_id = "old-call";
    client.snapshot_.dm_by_user["friend"] = "old-dm";
    client.chat_version_ = 55;
    client.events_next_ = 42;
    client.prefetched_ = true;
    client.last_voice_ms_ = 123;
    client.last_chat_ms_ = 456;
    client.last_mentions_ms_ = 789;
    client.open_.channel_id = "old-chat";
    const unsigned first = client.snapshot_.account;

    poll("connecting", ",\"session\":1"); // ordinary reconnect retains call/account
    assert(client.last_chat_ms_ == 456 && client.last_mentions_ms_ == 789);
    poll("ready", ",\"session\":1");
    assert(client.snapshot_.account == first);
    assert(client.snapshot_.me.id == "same-user" && client.snapshot_.voice.active());
    assert(client.last_chat_ms_ == 456 && client.last_mentions_ms_ == 789);

    // Requests queued by the old account; only console-side ones may survive the switch.
    {
        discord::Request send, pref, out;
        send.kind = discord::Request::Kind::send;
        send.channel_id = "old-chat";
        pref.kind = discord::Request::Kind::set_pref;
        out.kind = discord::Request::Kind::sign_out;
        std::lock_guard<std::mutex> lock(client.mutex_);
        client.queue_ = {send, pref, out};
    }
    // UI and state polling missed both switches, ending READY as the same user.
    poll("ready", ",\"session\":3");
    {
        std::lock_guard<std::mutex> lock(client.mutex_);
        assert(client.queue_.size() == 1 && client.queue_.front().kind == discord::Request::Kind::set_pref);
        client.queue_.clear();
    }
    discord::Request stale;
    stale.account = first;
    stale.kind = discord::Request::Kind::send;
    stale.channel_id = "old-chat";
    stale.content = "private draft";
    client.submit(stale);
    assert(client.queue_.empty() && !client.snapshot_.messages.count("old-chat"));
    stale.kind = discord::Request::Kind::sign_out;
    client.submit(stale);
    assert(client.queue_.empty());
    stale.kind = discord::Request::Kind::set_pref;
    client.submit(stale);
    assert(client.queue_.size() == 1);
    client.queue_.clear();
    stale.kind = discord::Request::Kind::open_channel;
    stale.account = client.account_;
    client.submit(stale);
    assert(client.queue_.size() == 1);
    client.queue_.clear();
    // A stream's volume is a setting of the console's user, not of the friend whose stream it is.
    {
        discord::Request volume;
        volume.kind = discord::Request::Kind::watch_volume;
        volume.account = client.account_;
        volume.user_id = "987654321012345678";
        volume.value = 70;
        client.snapshot_.prefs.user = 3;
        ++volume.account; // from a screen of another sign-in
        client.submit(volume);
        assert(client.queue_.empty());
        --volume.account;
        client.submit(volume);
        assert(client.queue_.size() == 1 && client.queue_.front().kind == discord::Request::Kind::set_pref);
        assert(client.queue_.front().content == "stream_volume" && client.queue_.front().user_id == "3" && client.queue_.front().value == 70);
        client.queue_.clear();
    }
    discord::Snapshot snapshot;
    assert(client.take(snapshot));
    assert(snapshot.connection == discord::Connection::ready);
    assert(snapshot.account == first + 1);
    assert(snapshot.me.id.empty() && snapshot.dm_by_user.empty());
    assert(!snapshot.voice.active() && snapshot.voice.channel_id.empty());
    assert(client.events_next_ == -1 && client.chat_version_ == -1);
    assert(!client.prefetched_ && client.been_ready_);
    assert(client.last_voice_ms_ == 0 && client.open_.channel_id.empty());
    assert(client.last_chat_ms_ == 0 && client.last_mentions_ms_ == 0);
    client.last_chat_ms_ = 456;
    client.last_mentions_ms_ = 789;
    poll("ready", ",\"session\":3");
    assert(client.snapshot_.account == first + 1); // unchanged generation: no second reset
    assert(client.last_chat_ms_ == 456 && client.last_mentions_ms_ == 789);
    poll("login", ",\"session\":4");
    assert(client.snapshot_.account == first + 2); // counter + login: one reset
    assert(client.last_chat_ms_ == 0 && client.last_mentions_ms_ == 0);
    poll("scanned", ",\"session\":4");
    assert(client.snapshot_.account == first + 2);
    client.last_chat_ms_ = 456;
    client.last_mentions_ms_ = 789;
    poll("ready", ",\"session\":4,\"session_unsaved\":true");
    assert(client.snapshot_.session_unsaved);
    assert(client.last_chat_ms_ == 0 && client.last_mentions_ms_ == 0);
    poll("ready", ",\"session\":1"); // restarted core has a smaller counter
    assert(client.snapshot_.account == first + 3);
    assert(!client.snapshot_.session_unsaved);
    poll("ready", ""); // old core: retain legacy state-based detection
    assert(client.snapshot_.account == first + 3);
    poll("login", "");
    assert(client.snapshot_.account == first + 4);
    poll("ready", ",\"session\":1");
    client.signing_out_ = true;
    client.snapshot_.me.id = "old-account";
    poll("ready", ",\"session\":2"); // reset even while sign-out UI is waiting
    assert(client.snapshot_.account == first + 5 && client.snapshot_.me.id.empty());
    poll("login", ",\"session\":2");
    assert(client.snapshot_.account == first + 5);
    client.snapshot_.voice.state = discord::VoiceState::connected;
    poll("stopped", ",\"session\":3"); // terminal state cannot hide a generation change
    assert(client.snapshot_.account == first + 6 && !client.snapshot_.voice.active());

    // Sign-out must change the published generation even when the restarted core
    // reuses its session counter. Failure must leave the account intact.
    client.signing_out_ = false;
    poll("ready", ",\"session\":3");
    discord::Request signout;
    signout.kind = discord::Request::Kind::sign_out;
    exchange("{}", 503, [&] { client.handle(signout); });
    assert(client.snapshot_.account == first + 6 && client.ready_);
    assert(client.snapshot_.sign_out_error == "Could not sign out. Try again.");
    exchange("{}", 502, [&] { client.handle(signout); });
    assert(client.snapshot_.account == first + 6 && client.ready_);
    assert(client.snapshot_.sign_out_error ==
           "Could not reach Discord to sign out. You are still signed in; try again.");
    exchange("", 0, [&] { client.handle(signout); });
    assert(client.snapshot_.account == first + 6 && client.ready_);
    assert(client.snapshot_.sign_out_error == "Dcord core is not responding. Try again.");
    client.snapshot_.health = discord::parse_health(R"({"running":false,"finished_ms":789,"checks":[{"id":"network","status":"ok"}]})");
    exchange("{}", 200, [&] { client.handle(signout); });
    assert(client.take(snapshot));
    assert(snapshot.health.valid && snapshot.health.finished_ms == 789 && snapshot.core_error.empty());
    assert(snapshot.account == first + 7 && !client.ready_);
    assert(snapshot.sign_out_error.empty());
    poll("login", ",\"session\":3");
    poll("ready", ",\"session\":3");
    assert(client.snapshot_.account == first + 7);

    for (const char *state : {"", "ok", "testing", "refused", "unknown", "stuck", "busy", "unavailable", "untested", "future"})
    {
        const auto body = nlohmann::json{{"state", "idle"}, {"broadcast", {{"encoder_h265", state}}}}.dump();
        exchange(body, 200, [&] { client.poll_voice(); });
        assert(client.snapshot_.voice.encoder_h265 == (std::string(state) == "future" ? "" : state));
    }

    // Encoder field presence differs from an old core; failure survives display-only testing.
    for (const char *encoder : {"", "testing", "refused", "stuck", "ok", "failed"})
    {
        const std::string body = std::string("{\"state\":\"idle\",\"broadcast\":{\"encoder\":\"") + encoder + "\"}}";
        exchange(body, 200, [&] { client.poll_voice(); });
        assert(client.snapshot_.voice.encoder_present && client.snapshot_.voice.encoder == encoder);
        assert(client.snapshot_.voice.encoder_failed == (std::string(encoder) == "failed"));
    }
    for (const char *body : {
        R"({"state":"idle","broadcast":{"encoder":"testing","encoder_failed":true}})",
        R"({"state":"idle","broadcast":{"encoder":"testing","encoder_failed":false}})",
        R"({"state":"idle","broadcast":{"encoder":"failed","encoder_failed":false}})",
        R"({"state":"idle","broadcast":{"encoder":"future"}})",
        R"({"state":"idle","broadcast":{}})"})
    {
        exchange(body, 200, [&] { client.poll_voice(); });
        const auto parsed = nlohmann::json::parse(body);
        const auto &b = parsed["broadcast"];
        assert(client.snapshot_.voice.encoder_present == b.contains("encoder"));
        assert(client.snapshot_.voice.encoder_failed == (b.contains("encoder_failed") && b["encoder_failed"] == true));
        if (b.value("encoder", "") == "future") assert(client.snapshot_.voice.encoder.empty());
    }

    // Failed or malformed observations must not close a running call. Confirmed
    // idle observations still end it.
    exchange(R"({"state":"connected","channel":"call"})", 200, [&] { client.poll_voice(); });
    assert(client.snapshot_.voice.active() && client.voice_known_);
    const auto voice_version = client.version_;
    for (const auto &body : {"{}", "{", "[]", "{\"state\":null}"})
        exchange(body, 200, [&] { client.poll_voice(); });
    exchange("{}", 503, [&] { client.poll_voice(); });
    exchange("", 0, [&] { client.poll_voice(); });
    assert(client.snapshot_.voice.active() && client.snapshot_.voice.channel_id == "call");
    assert(client.version_ == voice_version);
    exchange(R"({"state":"idle"})", 200, [&] { client.poll_voice(); });
    assert(!client.snapshot_.voice.active() && client.snapshot_.voice.channel_id.empty());

    // R10-9 (client side): Bluetooth Connect publishes acceptance + voice_seq only on HTTP 202.
    {
        const std::uint64_t seq_before = client.snapshot_.bt_connect.seq;
        const std::uint64_t voice_before = client.snapshot_.voice_seq;
        discord::Request bt_conn;
        bt_conn.kind = discord::Request::Kind::bt;
        bt_conn.content = "connect";
        bt_conn.user_id = "aa:bb:cc:dd:ee:02";
        exchange(R"({"error":"busy"})", 400, [&] { client.handle(bt_conn); });
        assert(client.snapshot_.bt_connect.seq == seq_before + 1);
        assert(!client.snapshot_.bt_connect.accepted);
        assert(client.snapshot_.bt_connect.addr == "aa:bb:cc:dd:ee:02");

        exchange(R"({"ok":true})", 202, [&] { client.handle(bt_conn); });
        assert(client.snapshot_.bt_connect.seq == seq_before + 2);
        assert(client.snapshot_.bt_connect.accepted);
        assert(client.snapshot_.bt_connect.addr == "aa:bb:cc:dd:ee:02");
        assert(client.snapshot_.bt_connect.voice_seq == voice_before);

        exchange(R"({"state":"idle"})", 200, [&] { client.poll_voice(); });
        assert(client.snapshot_.voice_seq == voice_before + 1);
    }

    // R10-8: banner freshness uses the monotonic clock (no wall clock / min-skew lockup).
    {
        static std::int64_t fake_mono = 1000;
        client.steady_clock_ = []() -> std::int64_t { return fake_mono; };
        client.events_next_ = -1;
        client.banner_freshness_.reset();
        client.snapshot_.notices.clear();
        client.set_front(true);

        auto sf = [](std::int64_t time_ms) {
            return std::to_string(static_cast<std::uint64_t>(time_ms - discord::kDiscordEpochMs) << 22);
        };
        auto msg_event = [&](std::int64_t time_ms, const char *text) {
            return std::string(R"({"t":"MESSAGE_CREATE","id":")") + sf(time_ms) +
                   R"(","channel_id":"c1","guild_id":"","notify":3,"content":")" + text +
                   R"(","author":{"id":"u2","username":"Friend"}})";
        };

        // First contact initializes monotonic poll baseline without emitting backlog.
        exchange(R"({"next":10,"events":[]})", 200, [&] { assert(client.poll_events()); });
        assert(client.events_next_ == 10 && client.snapshot_.notices.empty());

        // Live message at a timestamp far from real wall clock still emits a banner.
        const std::int64_t t0 = discord::kDiscordEpochMs + 100000000;
        fake_mono = 2000;
        exchange(R"({"next":11,"events":[)" + msg_event(t0, "first") + "]}", 200,
                 [&] { assert(client.poll_events()); });
        assert(client.snapshot_.notices.size() == 1 && client.snapshot_.notices.back().text == "first");

        // What comes in while its chat is on screen is read: a second later, all in one request, with the app in front.
        discord::Request seen;
        seen.kind = discord::Request::Kind::mark_read;
        seen.channel_id = "c1";
        seen.account = client.account_;
        const auto at = [&](std::int64_t ms, const char *message) {
            fake_mono = ms;
            seen.message_id = message;
            client.submit(seen);
        };
        const auto nothing = [&] {
            client.read_seen();
            no_connection();
        };
        const auto read = [&](const char *message, const char *answer) {
            std::string ack;
            std::thread server([&] { serve_one(answer, 200, &ack); });
            client.read_seen();
            server.join();
            assert(ack.starts_with("POST /api/ack ") && ack.find(std::string("\"message\":\"") + message + "\"") != std::string::npos &&
                   ack.find("\"channel\":\"c1\"") != std::string::npos && ack.find("\"me\":\"" + client.snapshot_.me.id + "\"") != std::string::npos);
        };
        const std::string me = client.snapshot_.me.id;
        at(5000, "");
        nothing();
        at(5100, "601");
        assert(client.queue_.empty());
        nothing();
        at(5500, "602");
        nothing();
        at(6100, "603"); // a second after the first
        read("603", "{\"status\":200,\"body\":{}}");
        at(9000, "603");
        nothing();
        at(9100, "602"); // an older one: the newest was deleted
        nothing();
        at(9200, "604");
        client.set_front(false); // a game is in front
        fake_mono = 10900;
        nothing();
        fake_mono = 12000;
        nothing();
        client.set_front(true);
        fake_mono = 12500;
        nothing();
        at(12600, ""); // gone again before the second was over
        nothing();
        at(12700, "604");
        nothing();
        at(13700, "604");
        read("604", "{\"status\":403,\"body\":{}}"); // refused: not again
        at(50000, "604");
        nothing();
        at(60000, "604");
        nothing();
        at(60100, "605");
        nothing();
        at(61200, "605");
        read("605", "{\"status\":429,\"body\":{}}"); // later, once
        at(62500, "606");
        nothing();
        at(65000, "606");
        nothing();
        at(71300, "606");
        read("606", "{\"status\":204,\"body\":null}");
        at(71400, "607"); // right after it, with nothing in between: a second of its own
        nothing();
        at(72300, "608");
        nothing();
        at(72400, "608");
        read("608", "{"); // cut off: again, but not before ten seconds
        at(73000, "608");
        nothing();
        at(82300, "608");
        nothing();
        at(82400, "608");
        read("608", "{\"status\":200,\"body\":{}}");
        seen.channel_id = "c2"; // the next chat has a second of its own
        at(83000, "609");
        nothing();
        seen.channel_id = "c1";
        at(84100, "609");
        nothing();
        at(85100, "609");
        read("609", "{\"status\":200,\"body\":{}}");
        at(85200, "6091");
        nothing();
        at(86300, "6091");
        read("6091", "{\"status\":409,\"body\":null}"); // the account is not known yet: again later
        at(87400, "6091");
        nothing();
        at(96300, "6091");
        read("6091", "{\"status\":200,\"body\":{}}");
        ++client.account_; // another account: what was on the old one's screen is not its own
        at(97000, "610");
        nothing();
        fake_mono = 99000;
        nothing();
        seen.account = client.account_;
        at(100000, "601"); // read by the other account, not by this one
        nothing();
        at(101000, "601");
        read("601", "{\"status\":200,\"body\":{}}");
        at(102000, "");
        --client.account_;
        nothing();

        // Resume with only queued messages, while the monotonic clock advanced
        // less than Discord's clock. No queued message may establish a new skew anchor.
        fake_mono = 22000;
        const std::size_t before_gap = client.snapshot_.notices.size();
        exchange(R"({"next":12,"events":[)" + msg_event(t0 + 3600000, "resume-backlog") + "]}",
                 200, [&] { assert(client.poll_events()); });
        assert(client.snapshot_.notices.size() == before_gap);

        // Subsequent live receives work immediately, regardless of Discord clock offset.
        fake_mono += 1000;
        exchange(R"({"next":13,"events":[)" + msg_event(t0 + 3601000, "live-after-resume") + "]}",
                 200, [&] { assert(client.poll_events()); });
        assert(client.snapshot_.notices.size() == before_gap + 1);
        assert(client.snapshot_.notices.back().text == "live-after-resume");

        // A late batch older than the last live receive cannot replay a channel banner.
        fake_mono += 1000;
        exchange(R"({"next":14,"events":[)" + msg_event(t0 + 3600000, "older-backlog") + "]}",
                 200, [&] { assert(client.poll_events()); });
        assert(client.snapshot_.notices.size() == before_gap + 1);

        // Quiet interval: empty polls keep running, but Discord/app clocks drift by
        // 20 s. No message-derived offset bucket may suppress the next live message.
        for (int i = 0; i < 100; ++i)
        {
            fake_mono += 6000;
            exchange(R"({"next":14,"events":[]})", 200, [&] { assert(client.poll_events()); });
        }
        fake_mono += 1000;
        exchange(R"({"next":15,"events":[)" + msg_event(t0 + 4182000, "live-after-quiet") + "]}",
                 200, [&] { assert(client.poll_events()); });
        assert(client.snapshot_.notices.size() == before_gap + 2);
        assert(client.snapshot_.notices.back().text == "live-after-quiet");

        // Newest per channel wins even when batch order is reversed. Separate
        // channels retain their own ordering; duplicate messages are not new receives.
        fake_mono += 1000;
        const std::size_t before_batch = client.snapshot_.notices.size();
        exchange(R"({"next":17,"events":[)" + msg_event(t0 + 4184000, "newest") + "," +
                     msg_event(t0 + 4183000, "older-in-batch") + "]}",
                 200, [&] { assert(client.poll_events()); });
        assert(client.snapshot_.notices.size() == before_batch + 1);
        assert(client.snapshot_.notices.back().text == "newest");
        fake_mono += 1000;
        exchange(R"({"next":18,"events":[)" + msg_event(t0 + 4184000, "duplicate") + "]}",
                 200, [&] { assert(client.poll_events()); });
        assert(client.snapshot_.notices.size() == before_batch + 1);

        // A newer non-notifying message cannot hide a notifying receive.
        fake_mono += 1000;
        std::string silent = msg_event(t0 + 4186000, "silent");
        silent.replace(silent.find("\"notify\":3"), 10, "\"notify\":0");
        exchange(R"({"next":20,"events":[)" + msg_event(t0 + 4185000, "notify-before-silent") +
                     "," + silent + "]}", 200, [&] { assert(client.poll_events()); });
        assert(client.snapshot_.notices.size() == before_batch + 2);
        assert(client.snapshot_.notices.back().text == "notify-before-silent");

        // A server's messages from channels that are not loaded are kept for its page, the newest 50:
        // edited and deleted like the others, and still there after the tree is read again.
        {
            const auto poll = [&](int next, const std::string &events) {
                exchange(R"({"next":)" + std::to_string(next) + R"(,"events":[)" + events + "]}", 200,
                         [&] { assert(client.poll_events()); });
            };
            const auto say = [](int id, const char *type, const char *text) {
                return std::string(R"({"t":")") + type + R"(","id":")" + std::to_string(id) +
                       R"(","channel_id":"far","guild_id":"g7","content":")" + text +
                       R"(","author":{"id":"u2","username":"Friend"}})";
            };
            std::string many;
            for (int i = 100; i < 160; ++i)
                many += (many.empty() ? "" : ",") + say(i, "MESSAGE_CREATE", "hello");
            const long next = client.events_next_;
            poll(30, many);
            const auto live = [&]() -> const std::vector<discord::Message> & { return *client.snapshot_.live.at("g7"); };
            assert(live().size() == discord::kLiveMessages && live().front().id == "110" && live().back().id == "159");
            assert(!client.snapshot_.messages.count("far")); // its history still loads when it is opened
            const auto held = client.snapshot_.live.at("g7"); // a snapshot handed out does not change
            poll(31, say(159, "MESSAGE_UPDATE", "edited") + "," + say(158, "MESSAGE_DELETE", ""));
            assert(live().size() == 49 && live().back().content == "edited" && held->back().content == "hello");
            // A link's preview arrives as an update without text or edit time: nothing was edited.
            assert(!live().back().edited);
            poll(31, R"({"t":"MESSAGE_UPDATE","id":"159","channel_id":"far","guild_id":"g7","content":null,"edited_timestamp":null})");
            assert(live().back().content == "edited" && !live().back().edited);
            poll(31, R"j({"t":"MESSAGE_UPDATE","id":"159","channel_id":"far","guild_id":"g7","content":"[plan](https://x.y)","edited_timestamp":"2026-12-25T10:00:00Z"})j");
            assert(live().back().content == "plan" && live().back().edited && live().back().raw == "[plan](https://x.y)");
            exchange(R"({"me":{"id":")" + client.snapshot_.me.id + R"("},"version":1})", 200, [&] { client.poll_chat(); });
            assert(live().size() == 49);
            poll(32, R"({"t":"MESSAGE_CREATE","id":"9","channel_id":"dm","content":"hi","author":{"id":"u2"}})");
            assert(client.snapshot_.live.size() == 1); // a direct message is not a server's
            // A mention comes with all of its message: what it answers and its pictures.
            exchange(R"({"body":[{"id":"157","channel_id":"far","content":"look","author":{"id":"u2","username":"zed"},)"
                     R"("attachments":[{"id":"1","filename":"clip.png","content_type":"image/png","url":"https://cdn.discordapp.com/clip.png","size":9,"width":8,"height":4}],)"
                     R"("referenced_message":{"id":"150","content":"show me","author":{"id":"u3","username":"rin"}}}]})", 200,
                     [&] { client.poll_mentions(); });
            {
                const discord::Mention &m = client.snapshot_.mentions.at(0);
                assert(m.message_id == "157" && m.message.id == "157" && m.message.channel_id == "far" && m.message.content == "look");
                assert(m.message.attachments.size() == 1 && m.message.attachments[0].image);
                assert(m.message.reply_author == "rin" && m.message.reply_text == "show me");
                // Edited: its row says so at once, also when the channel is not open. A link's preview changes nothing.
                const unsigned before = client.changes_;
                poll(33, R"j({"t":"MESSAGE_UPDATE","id":"157","channel_id":"far","guild_id":"g7","content":"[here](https://x.y)","edited_timestamp":"2026-12-25T10:00:00Z"})j");
                poll(33, R"({"t":"MESSAGE_UPDATE","id":"157","channel_id":"far","guild_id":"g7","content":null,"edited_timestamp":null})");
                const discord::Mention &now = client.snapshot_.mentions.at(0);
                assert(now.message.content == "here" && now.message.edited && now.message.attachments.size() == 1);
                assert(client.changes_ == before + 1); // a list asked for before the edit is not taken
                // Nor is one that may be the first to have the edited message. Its picture is taken out as well.
                poll(33, R"({"t":"MESSAGE_UPDATE","id":"9999","channel_id":"far","guild_id":"g7","content":"x","edited_timestamp":"2026-12-25T10:00:00Z"})");
                assert(client.changes_ == before + 2);
                poll(33, R"({"t":"MESSAGE_UPDATE","id":"157","channel_id":"far","guild_id":"g7","content":"here","attachments":[],"edited_timestamp":"2026-12-25T10:01:00Z"})");
                assert(client.snapshot_.mentions.at(0).message.attachments.empty());
            }
            // Discord's list leaves out what a mention answers: it is there from the message, and stays.
            {
                poll(33, R"({"t":"MESSAGE_CREATE","id":"9998","channel_id":"far","guild_id":"g8","content":"sure","author":{"id":"u2"},)"
                         R"("referenced_message":{"id":"150","content":"coming?","author":{"id":"u3","username":"rin"}}})");
                const auto listed = [&](const char *author) {
                    exchange(R"({"body":[{"id":"9998","channel_id":"far","content":"sure","author":{"id":"u2"}}]})", 200,
                             [&] { client.poll_mentions(); });
                    assert(client.snapshot_.mentions.at(0).message.reply_author == author);
                };
                listed("rin");
                assert(client.snapshot_.mentions.at(0).message.reply_text == "coming?");
                client.snapshot_.live.erase("g8");
                listed("rin");
                // The chat's copy wins: what was answered may be gone by now.
                const auto kept = client.snapshot_.messages;
                discord::Message now;
                now.id = "9998";
                client.snapshot_.messages["far"] = std::make_shared<std::vector<discord::Message>>(1, now);
                listed("");
                client.snapshot_.messages = kept;
            }
            // The channel's history loads for the first time: what came in meanwhile stays after it.
            client.snapshot_.mentions = {discord::Mention{"157", "far", "u2"}, discord::Mention{"1", "far", "u2"}};
            discord::Request load;
            load.kind = discord::Request::Kind::prefetch;
            load.channel_id = "far";
            {
                std::string asked;
                std::thread server([&] {
                    serve_one(R"({"status":200,"body":[{"id":"155","channel_id":"far","content":"newest of the page","author":{"id":"u2"}}]})",
                              200, &asked);
                });
                client.handle(load);
                server.join();
                assert(asked.find("&prefetch=1") != std::string::npos); // the core's overlay does not follow it
            }
            {
                std::string ids;
                for (const discord::Message &m : *client.snapshot_.messages.at("far"))
                    ids += m.id + " ";
                assert(ids == "155 156 157 159 ");
            }
            poll(33, say(157, "MESSAGE_DELETE", "")); // also as a mention
            assert(client.snapshot_.mentions.size() == 1 && client.snapshot_.mentions[0].message_id == "1");
            // Loaded again, it does not come back from what was kept before the first load.
            assert(client.snapshot_.live.at("g7")->empty());
            exchange(R"({"status":200,"body":[{"id":"156","channel_id":"far","content":"x","author":{"id":"u2"}}]})", 200,
                     [&] { client.handle(load); });
            assert(client.snapshot_.messages.at("far")->size() == 2 && client.snapshot_.messages.at("far")->back().id == "159");
            client.snapshot_.mentions.clear();
            // An edit can add a mention of us, and take it away; without the list it says nothing about it.
            const auto edit = [&](const std::string &mentions) {
                poll(34, R"({"t":"MESSAGE_UPDATE","id":"159","channel_id":"far","guild_id":"g7")" + mentions + "}");
                return client.snapshot_.messages.at("far")->back().mentions_me;
            };
            assert(edit(R"(,"mentions":[{"id":")" + client.snapshot_.me.id + R"("}])") && edit("") && edit(R"(,"content":"x")") &&
                   !edit(R"(,"mentions":[])"));
            assert(client.snapshot_.messages.at("far")->back().content == "x");
            // Sent into a channel whose history did not load: what came in before is in the same list, and is deleted there.
            const auto near = [](const char *type) {
                return std::string(R"({"t":")") + type + R"(","id":"170","channel_id":"near","guild_id":"g7","content":"a","author":{"id":"u2"}})";
            };
            poll(35, near("MESSAGE_CREATE"));
            const auto queued = client.queue_.size();
            discord::Request send;
            send.kind = discord::Request::Kind::send;
            send.account = client.account_;
            send.channel_id = "near";
            send.content = "b";
            client.submit(send);
            client.queue_.resize(queued);
            assert(client.snapshot_.messages.at("near")->size() == 2 && client.snapshot_.live.at("g7")->empty());
            poll(36, near("MESSAGE_DELETE"));
            assert(client.snapshot_.messages.at("near")->size() == 1 && client.snapshot_.messages.at("near")->front().pending);
            client.snapshot_.messages.erase("near");
            // Events were missed: everything loads again, but what never went out is kept.
            const auto body = [](int from, int count) {
                std::string list;
                for (int i = from + count - 1; i >= from; --i)
                    list += (list.empty() ? "" : ",") + (R"({"id":")" + std::to_string(i) + R"(","channel_id":"far","content":"x","author":{"id":"u2"}})");
                return R"({"status":200,"body":[)" + list + "]}";
            };
            discord::Message unsent;
            unsent.id = "pending-1";
            unsent.failed = true;
            discord::edit_messages(client.snapshot_, "far").push_back(unsent);
            client.last_mentions_ms_ = 789;
            const unsigned asked_at = client.changes_;
            exchange(R"({"next":37,"gap":true,"events":[]})", 200, [&] { assert(client.poll_events()); });
            assert(client.last_mentions_ms_ == 0 && client.changes_ != asked_at); // edits of those may be among them
            assert(client.snapshot_.live.empty());
            assert(client.snapshot_.messages.size() == 1 && client.snapshot_.messages.at("far")->size() == 1 &&
                   client.snapshot_.messages.at("far")->front().id == "pending-1");
            // One that did go out, only its echo was missed: it is on the page, and there once.
            unsent.id = "pending-0";
            unsent.author_id = "u2";
            unsent.raw = unsent.content = "x";
            discord::edit_messages(client.snapshot_, "far").push_back(unsent);
            exchange(R"({"status":200,"body":[{"id":"160","channel_id":"far","content":"x","author":{"id":"u2"}}]})", 200,
                     [&] { client.handle(load); });
            assert(client.snapshot_.messages.at("far")->size() == 2 && client.snapshot_.messages.at("far")->back().id == "pending-1");
            // Two with the same text, and one of them on the page: the other one did not go out.
            for (const char *id : {"pending-5", "pending-6"})
            {
                unsent.id = id;
                discord::edit_messages(client.snapshot_, "far").push_back(unsent);
            }
            exchange(R"({"status":200,"body":[{"id":"161","channel_id":"far","content":"x","author":{"id":"u2"}},)"
                     R"({"id":"160","channel_id":"far","content":"x","author":{"id":"u2"}}]})", 200, [&] { client.handle(load); });
            assert(client.snapshot_.messages.at("far")->size() == 4 && client.snapshot_.messages.at("far")->back().id == "pending-6");
            std::erase_if(discord::edit_messages(client.snapshot_, "far"),
                          [](const discord::Message &m) { return m.id == "pending-6" || m.id == "161"; });
            // The same text again, refused: the first one on the page is not this one. Nor is one from long before.
            unsent.id = "pending-3";
            discord::edit_messages(client.snapshot_, "far").push_back(unsent);
            unsent.id = "pending-4";
            unsent.raw = unsent.content = "y";
            unsent.time_ms = 9000000000000;
            discord::edit_messages(client.snapshot_, "far").push_back(unsent);
            exchange(R"({"status":200,"body":[{"id":"160","channel_id":"far","content":"x","author":{"id":"u2"}},)"
                     R"({"id":"150","channel_id":"far","content":"y","author":{"id":"u2"}}]})", 200, [&] { client.handle(load); });
            assert(client.snapshot_.messages.at("far")->size() == 5 && client.snapshot_.messages.at("far")->back().id == "pending-4");
            std::erase_if(discord::edit_messages(client.snapshot_, "far"),
                          [](const discord::Message &m) { return m.id == "pending-3" || m.id == "pending-4"; });
            // Read up to its start, then opened again: only the newest page is there, with more above it.
            client.snapshot_.history_start.insert("far");
            // A mention kept from before missed events gets its text from it, unless something was edited meanwhile.
            client.snapshot_.mentions = {discord::Mention{"201", "far", "u2"}};
            client.snapshot_.mentions[0].message.content = "old";
            const unsigned loads = client.snapshot_.loads["far"];
            {
                std::thread server([&] { serve_one(body(200, 50), 200, nullptr, [&] { ++client.changes_; }); });
                client.handle(load);
                server.join();
            }
            assert(client.snapshot_.mentions[0].message.content == "old" && client.snapshot_.loads["far"] == loads + 1);
            exchange(body(200, 50), 200, [&] { client.handle(load); });
            assert(client.snapshot_.mentions[0].message.content == "x" && client.snapshot_.loads["far"] == loads + 2);
            client.snapshot_.mentions.clear();
            assert(client.snapshot_.messages.at("far")->size() == 51 && !client.snapshot_.history_start.count("far"));
            // A direct chat opened just now: what arrives before its page is on it.
            client.open_.channel_id = "dm";
            poll(37, R"({"t":"MESSAGE_CREATE","id":"9002","channel_id":"dm","content":"hi","author":{"id":"u2"}})");
            load.channel_id = "dm";
            exchange(R"({"status":200,"body":[{"id":"9001","channel_id":"dm","content":"x","author":{"id":"u2"}}]})", 200,
                     [&] { client.handle(load); });
            assert(client.snapshot_.messages.at("dm")->size() == 2 && client.snapshot_.messages.at("dm")->back().id == "9002");
            // Its reload after missed events fails: the chat says so instead of loading for ever.
            exchange(R"({"status":500,"body":null})", 200, [&] { client.handle(load); });
            assert(client.snapshot_.load_failed.count("dm") && client.snapshot_.loads["dm"] == 2); // nobody waits for it
            client.snapshot_.load_failed.clear();
            // Only an unsent one is left: the page above it is the newest page, and it stays below that.
            {
                std::vector<discord::Message> &dm = discord::edit_messages(client.snapshot_, "dm");
                dm.assign(1, unsent);
                dm.front().id = "pending-7";
                dm.front().failed = true;
                discord::Request above = load;
                above.kind = discord::Request::Kind::load_older;
                std::string asked;
                std::thread server([&] {
                    serve_one(R"({"status":200,"body":[{"id":"9003","channel_id":"dm","content":"x","author":{"id":"u3"}}]})", 200, &asked);
                });
                client.handle(above);
                server.join();
                assert(asked.find("before=") == std::string::npos);
                assert(client.snapshot_.messages.at("dm")->size() == 2 && client.snapshot_.messages.at("dm")->back().id == "pending-7");
                // The unsent one on top of a message Discord knows: that one is asked above.
                discord::Message known = client.snapshot_.messages.at("dm")->front();
                discord::edit_messages(client.snapshot_, "dm") = {unsent, known};
                std::thread again([&] { serve_one(R"({"status":200,"body":[]})", 200, &asked); });
                client.handle(above);
                again.join();
                assert(asked.find("&before=9003") != std::string::npos);
            }
            // Which of ours went out is told by what Discord has, not by what is drawn: a link's address
            // and a sticker count, the spaces around a text do not.
            {
                discord::Request ours;
                ours.kind = discord::Request::Kind::send;
                ours.account = client.account_;
                ours.channel_id = load.channel_id = "mine";
                for (const char *words : {"[plan](https://c.d)", " [plan](https://a.b) ", ""})
                {
                    ours.content = words;
                    ours.sticker_id = *words ? "" : "77";
                    client.submit(ours);
                }
                ours.sticker_id = "78";
                client.submit(ours);
                std::vector<discord::Message> &mine = discord::edit_messages(client.snapshot_, "mine");
                assert(mine.size() == 4);
                for (discord::Message &m : mine)
                    m.time_ms = 0; // the page's small ids are from long ago
                const std::string by_me = R"(,"channel_id":"mine","author":{"id":")" + client.snapshot_.me.id + R"("}})";
                exchange(R"({"status":200,"body":[{"id":"9102","content":"","sticker_items":[{"id":"78","name":"s","format_type":1}])" + by_me +
                         R"j(,{"id":"9101","content":"[plan](https://a.b)")j" + by_me + "]}", 200, [&] { client.handle(load); });
                const std::vector<discord::Message> &now = *client.snapshot_.messages.at("mine");
                assert(now.size() == 4 && now[0].id == "9101" && now[1].id == "9102");
                assert(now[2].raw == "[plan](https://c.d)" && now[3].stickers.front().id == "77");
                client.snapshot_.messages.erase("mine");
                load.channel_id = "dm";
            }
            // A message nobody answered for is "not sent" after a minute, also when nothing else changed.
            discord::Message waiting;
            waiting.id = "pending-2";
            waiting.pending = true; // time_ms 0: long ago
            discord::edit_messages(client.snapshot_, "dm").push_back(waiting);
            exchange("", 304, [&] { client.poll_chat(); });
            assert(client.snapshot_.messages.at("dm")->back().failed && !client.snapshot_.messages.at("dm")->back().pending);
            client.open_ = {};
            client.queue_.clear();
            client.snapshot_.live.clear();
            client.snapshot_.messages.clear();
            client.snapshot_.history_start.clear();
            client.events_next_ = next;
        }

        // Buffered empty reply spans suspension; next poll's backlog stays quiet.
        static int clock_calls = 0;
        clock_calls = 0;
        client.steady_clock_ = []() -> std::int64_t {
            if (++clock_calls == 2)
                fake_mono += discord::BannerFreshness::kFreshMs;
            return fake_mono;
        };
        exchange(R"({"next":20,"events":[]})", 200, [&] { assert(client.poll_events()); });
        assert(!client.banner_freshness_.have_poll);
        client.steady_clock_ = []() -> std::int64_t { return fake_mono; };
        fake_mono += 100;
        exchange(R"({"next":21,"events":[)" + msg_event(t0 + 4187000, "buffered-backlog") + "]}",
                 200, [&] { assert(client.poll_events()); });
        assert(client.snapshot_.notices.size() == before_batch + 2);
        fake_mono += 100;
        exchange(R"({"next":22,"events":[)" + msg_event(t0 + 4188000, "live-again") + "]}",
                 200, [&] { assert(client.poll_events()); });
        assert(client.snapshot_.notices.back().text == "live-again");

        // Reset exactly after parsing, before taking mutex_: first/gap/normal
        // replies must leave the new account's cursor and freshness untouched.
        static discord::Client *reset_client = nullptr;
        reset_client = &client;
        for (long cursor : {-1L, 100L, 5L})
        {
            client.events_next_ = cursor;
            clock_calls = 0;
            client.steady_clock_ = []() -> std::int64_t {
                if (++clock_calls == 2)
                {
                    std::lock_guard<std::mutex> lock(reset_client->mutex_);
                    ++reset_client->account_;
                    reset_client->events_next_ = -1;
                    reset_client->banner_freshness_.reset();
                }
                return fake_mono;
            };
            exchange(R"({"next":23,"events":[]})", 200, [&] { assert(client.poll_events()); });
            assert(client.events_next_ == -1);
            assert(!client.banner_freshness_.have_poll && client.banner_freshness_.newest.empty());
        }

        discord::BannerFreshness bf;
        bf.receive("c1", "100", 1000);
        bf.receive("c2", "99", 1000);
        assert(bf.is_fresh("c1", "100", 15999));
        assert(!bf.is_fresh("c1", "100", 16000)); // exact receive-age cutoff
        assert(!bf.is_fresh("c1", "100", 999));   // no negative ages
        assert(bf.is_fresh("c2", "99", 1000));
        bf.receive("c1", "99", 2000);
        assert(!bf.is_fresh("c1", "99", 2000));
        bf.receive("c1", "100", 2000); // duplicate cannot renew its receive age
        assert(!bf.is_fresh("c1", "100", 16000));
        bf.reset();
        assert(!bf.is_fresh("c1", "100", 1000));

        client.steady_clock_ = nullptr;
    }

    // R10-6: core replacement retries after a failed /api/quit, keeps the Updating screen during
    // retries, and latches replaced_core_ only once /api/quit is accepted.
    {
        static std::int64_t rep_mono = 10000;
        client.steady_clock_ = []() -> std::int64_t { return rep_mono; };
        client.bundled_version_override_ = "0.7.0";
        client.replaced_core_ = false;
        client.replacing_core_ = false;
        client.replaced_version_.clear();
        client.replaced_ms_ = 0;
        client.voice_known_ = true;
        client.snapshot_.voice = discord::Voice{};
        client.signing_out_ = false;

        const std::string old_state = R"({"api_version":6,"version":"0.6.0","state":"ready","session":3})";
        std::string req1, req2;

        // First replacement attempt: /api/quit fails with 503 -> must NOT latch replaced_core_.
        {
            std::thread server([&] {
                serve_one(old_state, 200, &req1);
                serve_one("", 503, &req2);
            });
            client.poll_state();
            server.join();
        }
        assert(req1.find("GET /api/state") == 0);
        assert(req2.find("POST /api/quit") == 0);
        assert(!client.replaced_core_ && client.replacing_core_);
        assert(client.snapshot_.connection == discord::Connection::starting);
        assert(client.snapshot_.waiting_title == "Updating…");

        // Healthy polls inside backoff neither retry quit nor renew startup clock.
        const auto started = client.replaced_ms_;
        rep_mono += 200;
        exchange(old_state, 200, [&] { client.poll_state(); });
        no_connection();
        assert(client.replaced_ms_ == started);
        assert(!client.core_connection_.fast(rep_mono));

        // Transient failed poll between retries keeps the Updating screen (not Reconnecting).
        rep_mono += 1000;
        exchange("", 0, [&] { client.poll_state(); });
        assert(!client.replaced_core_ && client.replacing_core_);
        assert(client.snapshot_.connection == discord::Connection::starting);
        assert(client.snapshot_.waiting_title == "Updating…");

        // Second replacement attempt: retries /api/quit and receives 200 OK -> latches replaced_core_.
        req1.clear();
        req2.clear();
        rep_mono += 1000;
        {
            std::thread server([&] {
                serve_one(old_state, 200, &req1);
                serve_one(R"({"ok":true})", 200, &req2);
            });
            client.poll_state();
            server.join();
        }
        assert(req1.find("GET /api/state") == 0);
        assert(req2.find("POST /api/quit") == 0);
        assert(client.replaced_core_ && !client.replacing_core_);
        assert(client.replaced_version_ == "0.6.0");
        assert(client.snapshot_.connection == discord::Connection::starting);
        assert(client.snapshot_.waiting_title == "Updating…");

        // Third poll while old core winds down: stays Updating, does NOT send another /api/quit.
        rep_mono += 1000;
        req1.clear();
        exchange(old_state, 200, [&] { client.poll_state(); });
        no_connection();
        assert(client.replaced_core_);
        assert(client.snapshot_.connection == discord::Connection::starting);
        assert(client.snapshot_.waiting_title == "Updating…");

        // Permanent refusals stop immediately; transient failures stop at 60 s.
        for (int status : {401, 403, 404, 503})
            for (bool compatible : {false, true})
            {
                client.replaced_core_ = client.replacing_core_ = client.replacement_abandoned_ = false;
                client.replacement_retry_ms_ = 0;
                const std::string state = compatible ? old_state :
                    R"({"api_version":4,"version":"0.6.0","state":"ready","session":3})";
                std::thread server([&] {
                    serve_one(state, 200);
                    serve_one("", status);
                });
                client.poll_state();
                server.join();
                assert(client.replacement_abandoned_ == (status != 503));
                assert(client.replacing_core_ == (status == 503));
                const auto began = client.replaced_ms_;
                if (status == 503)
                {
                    rep_mono += 2000;
                    std::thread retry([&] {
                        serve_one(state, 200);
                        serve_one("", 503);
                    });
                    client.poll_state();
                    retry.join();
                    assert(client.replaced_ms_ == began);
                    assert(!client.core_connection_.fast(rep_mono));
                    if (compatible)
                    {
                        client.snapshot_.voice.state = discord::VoiceState::connected;
                        rep_mono = began + 59000;
                        exchange(state, 200, [&] { client.poll_state(); });
                        no_connection();
                        assert(client.replacing_core_ && client.replaced_ms_ == began);
                        client.snapshot_.voice = {};
                    }
                    rep_mono = began + 60000;
                }
                exchange(state, 200, [&] { client.poll_state(); });
                no_connection();
                assert(client.replacement_abandoned_ && !client.replacing_core_);
                assert(client.snapshot_.waiting_title.empty());
                assert(compatible ? client.snapshot_.connection == discord::Connection::ready :
                       client.snapshot_.status_message.find("This app needs core API") == 0);
                rep_mono += 10000;
                exchange(state, 200, [&] { client.poll_state(); });
                no_connection(); // abandonment survives later polls
            }

        client.steady_clock_ = nullptr;
        client.bundled_version_override_.clear();
    }

    close(listener);
    const auto account = client.snapshot_.account;
    client.handle(signout); // core unreachable: connection refused, not a Discord failure
    assert(client.snapshot_.account == account);
    assert(client.snapshot_.sign_out_error == "Dcord core is not responding. Try again.");
}
