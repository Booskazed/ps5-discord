// ps5-discord - The watched Go Live stream's picture: from the core, through the console's decoder, onto the screen.
// SPDX-License-Identifier: GPL-3.0-or-later
// Struct layouts, codec numbers and call order of the decoder: PS5 React, created by half144 and PS5 React
// contributors (https://github.com/half144/ps5-react, native/ps5/video_decoder.cpp, GPL-3.0-or-later with an
// attribution term), who credit ProsperoLight and EVO Player.

#include "platform/ps5/stream_player.hpp"

#include "core/h264_size.hpp"
#include "core/i18n.hpp"
#include "gfx/gl_program.hpp"
#include "platform/ps5/sce_module.hpp"
#include "platform/ps5/system.hpp"

#include <GL/glcorearb.h>

#include <algorithm>
#include <arpa/inet.h>
#include <atomic>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fcntl.h>
#include <mutex>
#include <netinet/in.h>
#include <poll.h>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <utility>
#include <vector>

extern "C"
{
    int sceSysmoduleLoadModule(std::uint16_t id);
    int sceKernelAllocateDirectMemory(std::int64_t start, std::int64_t end, std::size_t length, std::size_t alignment,
                                      int type, std::int64_t *physical);
    int sceKernelMapDirectMemory(void **address, std::size_t length, int protection, int flags, std::int64_t physical,
                                 std::size_t alignment);
    int sceKernelReleaseDirectMemory(std::int64_t physical, std::size_t length);
    int sceKernelMapNamedFlexibleMemory(void **address, std::size_t length, int protection, int flags, const char *name);
    int sceKernelMunmap(void *address, std::size_t length);
    std::int64_t sceKernelGetDirectMemorySize();
}

#ifndef STREAM_CORE_PORTS // the laptop's check has its own
#define STREAM_CORE_PORTS 9043, 9044, 9047 // the core's links (src/watch.h): the stream, the two cameras
#define STREAM_CORE_KEY core_key()
#endif

namespace hui::ps5
{

namespace
{

// ---- the decoder's interface: it refuses a struct whose `size` is not the one it knows ----
struct ConfigInfo
{
    std::uint64_t size;
    std::uint32_t resource_type, codec_type, profile, max_level;
    std::int32_t max_width, max_height, max_dpb_frames;
    std::uint32_t pipeline_depth;
    std::uint64_t compute_queue, cpu_affinity;
    std::int32_t cpu_priority;
    std::uint32_t optimize_progressive, check_memory_type, reserved;
};
struct MemoryInfo
{
    std::uint64_t size, cpu_size;
    void *cpu;
    std::uint64_t gpu_size;
    void *gpu;
    std::uint64_t cpu_gpu_size;
    void *cpu_gpu;
    std::uint64_t max_frame_size;
    std::uint32_t frame_alignment, reserved;
};
struct ComputeConfig
{
    std::uint64_t size;
    std::uint16_t pipe_id, queue_id;
    std::uint8_t check_memory_type, reserved0;
    std::uint16_t reserved1;
};
struct ComputeMemory
{
    std::uint64_t size, cpu_gpu_size;
    void *cpu_gpu;
};
struct InputData
{
    std::uint64_t size;
    void *au;
    std::uint64_t au_size, pts, dts, attached;
};
struct FrameBuffer
{
    std::uint64_t size;
    void *buffer;
    std::uint64_t buffer_size;
    std::uint32_t accepted, reserved;
};
struct OutputInfo
{
    std::uint64_t size;
    std::uint8_t valid, error, picture_count, padding;
    std::uint32_t codec, width, pitch, height, reserved;
    void *buffer;
    std::uint64_t buffer_size;
    std::uint32_t frame_format, pitch_bytes;
};
static_assert(sizeof(ConfigInfo) == 72 && sizeof(MemoryInfo) == 72 && sizeof(ComputeConfig) == 16 &&
              sizeof(ComputeMemory) == 24 && sizeof(InputData) == 48 && sizeof(FrameBuffer) == 32 &&
              sizeof(OutputInfo) == 56);

struct Api // found at run time: a console without the library still starts Dcord
{
    int (*query_compute)(ComputeMemory *) = nullptr;
    int (*allocate_queue)(const ComputeConfig *, const ComputeMemory *, void **) = nullptr;
    int (*release_queue)(void *) = nullptr;
    int (*query_memory)(const ConfigInfo *, MemoryInfo *) = nullptr;
    int (*create)(const ConfigInfo *, const MemoryInfo *, void **) = nullptr;
    int (*destroy)(void *) = nullptr;
    int (*decode)(void *, InputData *, FrameBuffer *, OutputInfo *) = nullptr;

    bool load()
    {
        static std::mutex one; // two players ask for it, each on its own thread
        std::lock_guard hold(one);
        constexpr const char *lib = "libSceVideodec2.sprx";
        const int rc = sceSysmoduleLoadModule(0xCF);
        resolve(-1, lib, "sceVideodec2QueryComputeMemoryInfo", query_compute);
        resolve(-1, lib, "sceVideodec2AllocateComputeQueue", allocate_queue);
        resolve(-1, lib, "sceVideodec2ReleaseComputeQueue", release_queue);
        resolve(-1, lib, "sceVideodec2QueryDecoderMemoryInfo", query_memory);
        resolve(-1, lib, "sceVideodec2CreateDecoder", create);
        resolve(-1, lib, "sceVideodec2DeleteDecoder", destroy);
        resolve(-1, lib, "sceVideodec2Decode", decode);
        const bool all = query_compute && allocate_queue && release_queue && query_memory && create && destroy && decode;
        sys::log("[STREAM] video decoder: load 0x%08x, %s", static_cast<unsigned>(rc), all ? "ok" : "functions missing");
        return all;
    }
};

constexpr std::size_t kInputBytes = 1u << 20; // WATCH_FRAME_MAX
constexpr std::size_t kFrames = 8, kInputs = 4; // buffers of the decoder
constexpr std::uint32_t kMaxWidth = 1920, kMaxHeight = 1088;
constexpr int kStages = 2; // working stages: each holds a picture back; 2 cost no time, 1 does

std::size_t align16k(std::size_t n)
{
    return (n + 0x3fff) & ~std::size_t(0x3fff);
}

struct Direct // direct memory, mapped for the CPU and the GPU
{
    void *at = nullptr;
    std::int64_t physical = -1;
    std::size_t size = 0;

    int allocate(std::size_t n)
    {
        if (!n)
            return 0;
        size = align16k(n);
        int rc = sceKernelAllocateDirectMemory(0, sceKernelGetDirectMemorySize(), size, 0x4000, 12, &physical);
        if (rc != 0)
        {
            physical = -1;
            return rc;
        }
        rc = sceKernelMapDirectMemory(&at, size, 0x33, 0, physical, 0x4000);
        if (rc != 0)
            at = nullptr;
        return rc;
    }
    int release()
    {
        int rc = at ? sceKernelMunmap(at, size) : 0;
        if (physical >= 0)
            rc |= sceKernelReleaseDirectMemory(physical, size);
        *this = {};
        return rc;
    }
};

// A decoded picture: brightness rows, then colour rows, both `pitch` bytes apart.
struct Picture
{
    const std::uint8_t *data = nullptr;
    std::uint32_t pitch = 0, rows = 0;
    std::uint32_t left = 0, top = 0, w = 0, h = 0; // what of it is to be seen
    int turn = 0;                                  // quarters to turn it clockwise on the screen
    std::uint32_t wide() const { return turn & 1 ? h : w; } // as it stands on the screen
    std::uint32_t tall() const { return turn & 1 ? w : h; }
};

struct Decoder
{
    const Api *api = nullptr;
    VideoSize video;
    Direct compute, gpu, cpu_gpu, input, frames;
    void *cpu = nullptr, *queue = nullptr, *handle = nullptr;
    std::size_t cpu_size = 0, frame_size = 0;
    unsigned sent = 0, next = 0;

    bool failed(const char *what, int rc)
    {
        sys::log("[STREAM] decoder: %s 0x%08x", what, static_cast<unsigned>(rc));
        return false;
    }

    bool open(const VideoSize &v)
    {
        video = v;
        sent = next = 0;
        int rc = 0;
        ComputeMemory cm{};
        cm.size = sizeof cm;
        if ((rc = api->query_compute(&cm)) != 0)
            return failed("compute size", rc);
        if ((rc = compute.allocate(cm.cpu_gpu_size)) != 0)
            return failed("compute memory", rc);
        cm.cpu_gpu = compute.at;
        cm.cpu_gpu_size = compute.size;
        ComputeConfig cc{};
        cc.size = sizeof cc;
        if ((rc = api->allocate_queue(&cc, &cm, &queue)) != 0)
        {
            queue = nullptr;
            return failed("compute queue", rc);
        }
        ConfigInfo c{};
        c.size = sizeof c;
        c.resource_type = 1;
        c.codec_type = 1; // H.264
        c.profile = 100;
        c.max_level = 52;
        c.max_width = kMaxWidth;
        c.max_height = kMaxHeight;
        c.max_dpb_frames = -1; // the decoder's own choice
        c.pipeline_depth = kStages;
        c.compute_queue = reinterpret_cast<std::uint64_t>(queue);
        c.cpu_affinity = 0x3f;
        c.cpu_priority = 700;
        c.optimize_progressive = 1;
        MemoryInfo m{};
        m.size = sizeof m;
        if ((rc = api->query_memory(&c, &m)) != 0)
            return failed("sizes", rc);
        constexpr std::uint64_t most = 512u << 20;
        if (m.max_frame_size < kMaxWidth * 1080 * 3 / 2 || m.max_frame_size > 32u << 20 || !m.cpu_size ||
            m.cpu_size > most || m.gpu_size > most || m.cpu_gpu_size > most)
            return failed("sizes out of range", -1);
        cpu_size = align16k(m.cpu_size);
        frame_size = align16k(m.max_frame_size);
        sys::log("[STREAM] decoder memory: %zu KB flexible, %zu KB direct", cpu_size >> 10,
                 (compute.size + align16k(m.gpu_size) + align16k(m.cpu_gpu_size) + align16k(kInputs * kInputBytes) + align16k(kFrames * frame_size)) >> 10);
        if ((rc = sceKernelMapNamedFlexibleMemory(&cpu, cpu_size, 3, 0, "DcordStream")) != 0)
        {
            cpu = nullptr;
            return failed("flexible memory", rc);
        }
        if ((rc = gpu.allocate(m.gpu_size)) != 0 || (rc = cpu_gpu.allocate(m.cpu_gpu_size)) != 0 ||
            (rc = input.allocate(kInputs * kInputBytes)) != 0 || (rc = frames.allocate(kFrames * frame_size)) != 0)
            return failed("direct memory", rc);
        m.cpu = cpu;
        m.gpu = gpu.at;
        m.gpu_size = gpu.size;
        m.cpu_gpu = cpu_gpu.at;
        m.cpu_gpu_size = cpu_gpu.size;
        if ((rc = api->create(&c, &m, &handle)) != 0 || !handle)
        {
            handle = nullptr;
            return failed("create", rc);
        }
        return true;
    }

    // Everything back. False when the console kept something: its memory then stays until the app ends.
    bool close()
    {
        int rc = handle ? api->destroy(handle) : 0;
        if (rc == 0 && queue)
            rc = api->release_queue(queue);
        if (rc != 0)
        {
            failed("close", rc);
            // Not usable again, and not freed: the decoder may still write there.
            compute = gpu = cpu_gpu = input = frames = {};
            handle = queue = cpu = nullptr;
            return false;
        }
        if (cpu)
            rc |= sceKernelMunmap(cpu, cpu_size);
        rc |= gpu.release() | cpu_gpu.release() | input.release() | frames.release() | compute.release();
        handle = queue = cpu = nullptr;
        return rc == 0 || failed("memory not given back", rc);
    }

    // Hands in the next picture of at most kInputBytes; *got is what came out: an earlier one, or none.
    bool feed(const std::vector<std::uint8_t> &au, Picture *got)
    {
        *got = {};
        auto *in = static_cast<std::uint8_t *>(input.at) + (sent % kInputs) * kInputBytes;
        std::memcpy(in, au.data(), au.size());
        InputData id{};
        id.size = sizeof id;
        id.au = in;
        id.au_size = au.size();
        id.pts = sent;
        id.dts = UINT64_MAX;
        FrameBuffer fb{};
        fb.size = sizeof fb;
        fb.buffer = static_cast<std::uint8_t *>(frames.at) + (next % kFrames) * frame_size;
        fb.buffer_size = frame_size;
        OutputInfo o{};
        o.size = sizeof o;
        const int rc = api->decode(handle, &id, &fb, &o);
        ++sent;
        next += fb.accepted != 0;
        if (rc != 0 || o.error)
            return failed("decode", rc ? rc : o.error);
        if (!o.valid || !o.picture_count)
            return true;
        const auto *b = static_cast<const std::uint8_t *>(o.buffer), *low = static_cast<const std::uint8_t *>(frames.at);
        const std::uint32_t pitch = o.pitch_bytes ? o.pitch_bytes : o.pitch;
        // Inside our buffers, and the whole picture inside one of them.
        const bool ours = b && b >= low && b < low + kFrames * frame_size;
        const std::size_t from = ours ? static_cast<std::size_t>(b - low) % frame_size : 0;
        if (!ours || pitch < video.left + video.w || pitch > 8192 || pitch % 4 || o.height < video.top + video.h ||
            o.height > kMaxHeight || o.height % 2 || from + std::size_t(pitch) * o.height * 3 / 2 > frame_size)
        {
            sys::log("[STREAM] a picture of %ux%u, pitch %u, where %ux%u was announced", o.width, o.height, pitch, video.w, video.h);
            return false;
        }
        *got = {b, pitch, o.height, video.left, video.top, video.w, video.h};
        return true;
    }
};

constexpr const char *kVertex = R"(
out vec2 at;
void main()
{
    vec2 corner = vec2(float(gl_VertexID & 1), float(gl_VertexID >> 1));
    at = corner; // the first row of the picture is the first of the texture
    gl_Position = vec4(corner * 2.0 - 1.0, 0.0, 1.0);
}
)";
// NV12, BT.709, limited range, out of one storage buffer: texture uploads are slow on this console (ps5-react,
// docs/VIDEO.md). Smoothed between the samples by hand; colour lies left, as H.264 has it.
constexpr const char *kFragment = R"(
layout(std430, binding = 0) readonly buffer Planes { uint words[]; };
layout(location = 0) uniform ivec2 plane; // bytes from row to row, rows of brightness
layout(location = 1) uniform ivec4 area;  // left, top, width, height of what is to be seen
layout(location = 2) uniform int turn;    // quarters clockwise
in vec2 at;
out vec4 colour;
float sample_byte(int i) { return float((words[i >> 2] >> uint((i & 3) * 8)) & 0xFFu); }
float bright(ivec2 p) { p = clamp(p, area.xy, area.xy + area.zw - 1); return sample_byte(p.y * plane.x + p.x); }
vec2 tint(ivec2 p)
{
    p = clamp(p, area.xy / 2, (area.xy + area.zw - 1) / 2);
    int i = (plane.y + p.y) * plane.x + p.x * 2;
    return vec2(sample_byte(i), sample_byte(i + 1));
}
void main()
{
    // `at` is the place in the turned picture, (0, 0) its first row and column; `from` is the same spot in the picture as
    // it came. Turned 90 degrees clockwise, the top left shows what came at the bottom left: (at.y, 1 - at.x). 270 is
    // the other way round, 180 both mirrored.
    vec2 from = turn == 1 ? vec2(at.y, 1.0 - at.x) : turn == 2 ? 1.0 - at : turn == 3 ? vec2(1.0 - at.y, at.x) : at;
    vec2 p = vec2(area.xy) + from * vec2(area.zw) - 0.5;
    ivec2 i = ivec2(floor(p));
    vec2 f = p - vec2(i);
    float y = mix(mix(bright(i), bright(i + ivec2(1, 0)), f.x), mix(bright(i + ivec2(0, 1)), bright(i + ivec2(1, 1)), f.x), f.y);
    vec2 q = vec2(p.x * 0.5, p.y * 0.5 - 0.25);
    ivec2 k = ivec2(floor(q));
    vec2 g = q - vec2(k);
    vec2 c = mix(mix(tint(k), tint(k + ivec2(1, 0)), g.x), mix(tint(k + ivec2(0, 1)), tint(k + ivec2(1, 1)), g.x), g.y);
    y = (y - 16.0) / 219.0;
    c = (c - 128.0) / 224.0;
    colour = vec4(clamp(vec3(y + 1.5748 * c.y, y - 0.1873 * c.x - 0.4681 * c.y, y + 1.8556 * c.x), 0.0, 1.0), 1.0);
}
)";

// ---- the core's link (src/watch.h, which needs cJSON: the app's build does not have it) ----
// After lost packets the core hands over at once all it held back: up to 0.4 s for each hole, and holes overlap. 30 places
// (0.5 s) are too few: pictures are thrown away although every packet has come again.
constexpr std::size_t kHead = 16, kQueue = 90, kQueueBytes = 16u << 20;
constexpr std::uint8_t kKey = 1, kEnd = 2, kTurnShift = 2, kTurn = 3 << kTurnShift;

struct Frame // without bytes: the stream is over
{
    std::vector<std::uint8_t> au;
    bool key = false;
    std::int64_t at = 0; // arrived
    int turn = 0;        // as Picture's
};

bool again_later()
{
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
}

// O_NONBLOCK from fcntl does not take on the console (voice_audio.cpp), so every call on it polls first and passes
// MSG_DONTWAIT.
int connect_core(int port)
{
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return -1;
    const int flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0)
        fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    sockaddr_in to{};
#ifdef __FreeBSD__
    to.sin_len = sizeof to;
#endif
    to.sin_family = AF_INET;
    to.sin_port = htons(static_cast<std::uint16_t>(port));
    to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int err = connect(fd, reinterpret_cast<sockaddr *>(&to), sizeof to) == 0 ? 0 : errno;
    if (err == EINPROGRESS)
    {
        pollfd p{fd, POLLOUT, 0};
        socklen_t n = sizeof err;
        if (poll(&p, 1, 1000) != 1 || getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &n) != 0)
            err = -1;
    }
    if (!err)
        return fd;
    close(fd);
    return -1;
}

constexpr int kCorePorts[] = {STREAM_CORE_PORTS};

struct Link
{
    int port = kCorePorts[0];
    std::mutex lock;
    std::deque<Frame> queue; // lock; an end mark is only ever first
    bool need_key = true;    // lock: only a keyframe goes in
    std::atomic<bool> want_key{false}; // the thread is to ask the core for one
    std::atomic<int> sound{0};         // to be told to the core: how long the sound waits, WATCH's byte; 0: nothing
    std::atomic<bool> away{false};     // not in front: what arrives is thrown away
    std::atomic<bool> quit{false};
    std::atomic<unsigned> arrived{0}, thrown{0};
    std::atomic<std::int64_t> left_at{0}; // since when nobody watches, 0: somebody does
    std::int64_t asked_at = 0; // the thread's

    // lock held. The queued frames go, an end mark stays: the decoder must still hear of it.
    void drop()
    {
        const bool ended = !queue.empty() && queue.front().au.empty();
        thrown += static_cast<unsigned>(queue.size() - ended);
        queue.resize(ended);
    }
    void again() // the decoder needs a keyframe
    {
        std::lock_guard hold(lock);
        need_key = want_key = true;
    }
    void over() // whatever is queued goes, and the main thread is told
    {
        std::lock_guard hold(lock);
        queue.clear();
        queue.emplace_back();
        need_key = true;
    }

    bool send_all(int fd, const char *p, std::size_t n, std::int64_t until)
    {
        while (n)
        {
            if (quit || sys::monotonic_us() > until)
                return false;
            pollfd w{fd, POLLOUT, 0};
            if (poll(&w, 1, 100) <= 0)
                continue;
            const ssize_t k = send(fd, p, n, MSG_DONTWAIT | MSG_NOSIGNAL);
            if (k > 0)
                p += k, n -= static_cast<std::size_t>(k);
            else if (k == 0 || !again_later())
                return false;
        }
        return true;
    }

    // Exactly n bytes, sending what the core is to be told meanwhile. Between two messages (`idle`) it waits as long as
    // it takes; a message that has begun must be whole within 5 s.
    bool get(int fd, std::uint8_t *p, std::size_t n, bool idle)
    {
        std::int64_t until = idle ? 0 : sys::monotonic_us() + 5000000;
        while (n)
        {
            if (quit || (until && sys::monotonic_us() > until))
                return false;
            if (want_key.exchange(false))
            {
                asked_at = sys::monotonic_us();
                if (!send_all(fd, "K", 1, asked_at + 1000000))
                    return false;
            }
            if (const char wait = static_cast<char>(sound.exchange(0)); wait && !send_all(fd, &wait, 1, sys::monotonic_us() + 1000000))
                return false;
            pollfd r{fd, POLLIN, 0};
            if (poll(&r, 1, 20) <= 0)
                continue;
            const ssize_t k = recv(fd, p, n, MSG_DONTWAIT);
            if (k > 0)
            {
                p += k, n -= static_cast<std::size_t>(k);
                if (!until)
                    until = sys::monotonic_us() + 5000000;
            }
            else if (k == 0 || !again_later())
                return false;
        }
        return true;
    }

    void take(Frame &&frame, bool gap)
    {
        std::unique_lock hold(lock);
        ++arrived;
        need_key = need_key || gap || away;
        if (away || (need_key && !frame.key))
        {
            ++thrown;
            if (!away && sys::monotonic_us() - asked_at >= 1000000)
                want_key = true;
            return;
        }
        std::size_t bytes = frame.au.size();
        for (const Frame &f : queue)
            bytes += f.au.size();
        if (queue.size() >= kQueue || bytes > kQueueBytes) // the screen stands still: empty it, go on from a keyframe
        {
            ++thrown;
            drop();
            need_key = want_key = true;
            hold.unlock(); // the log can stand still for a moment
            sys::log("[STREAM] too many frames waited: dropped, %zu bytes", bytes);
            return;
        }
        need_key = false;
        queue.push_back(std::move(frame));
    }

    void read(int fd) // until the core goes, stalls or sends nonsense
    {
        std::uint32_t last = 0;
        bool numbered = false;
        std::int64_t late = 0, late_at = 0; // the left_at whose stream still went on after 3 s, and since when
        std::uint8_t h[kHead];
        while (get(fd, h, sizeof h, true))
        {
            const auto u32 = [&h](int at)
            { return std::uint32_t(h[at]) | std::uint32_t(h[at + 1]) << 8 | std::uint32_t(h[at + 2]) << 16 | std::uint32_t(h[at + 3]) << 24; };
            const std::uint32_t bytes = u32(4), number = u32(12);
            const bool end = h[3] & kEnd;
            if (h[0] != 'W' || h[1] != 'V' || h[2] != 0 || (h[3] & ~(kKey | kEnd | kTurn)) ||
                (end ? bytes != 0 || (h[3] & kTurn) : !bytes || bytes > kInputBytes))
            {
                sys::log("[STREAM] a header is damaged");
                return;
            }
            if (end)
            {
                over();
                numbered = false;
                continue;
            }
            Frame frame{std::vector<std::uint8_t>(bytes), (h[3] & kKey) != 0};
            if (!get(fd, frame.au.data(), bytes, false))
                return;
            frame.at = sys::monotonic_us();
            frame.turn = (h[3] & kTurn) >> kTurnShift;
            take(std::move(frame), numbered && number != last + 1);
            // The core was told to stop and goes on: it did not hear it. It ends the stream when the link closes.
            // One frame is not enough: it can be the first of the next stream, before the main thread has said so.
            const std::int64_t left = left_at, now = sys::monotonic_us();
            if (left && now - left > 3000000)
            {
                if (late != left)
                    late = left, late_at = now;
                else if (now - late_at > 1000000)
                {
                    sys::log("[STREAM] nobody watches: closing the link");
                    return;
                }
            }
            last = number, numbered = true;
        }
    }

    void run()
    {
        while (!quit)
        {
            const std::int64_t began = sys::monotonic_us();
            const std::string key = STREAM_CORE_KEY;
            const int fd = key.size() == 64 ? connect_core(port) : -1;
            if (fd >= 0)
            {
                want_key = false;
                asked_at = 0;
                if (send_all(fd, key.data(), key.size(), began + 1000000))
                {
                    sys::log("[STREAM] connected to the core, %s", port == kCorePorts[0] ? "stream" : "camera");
                    read(fd);
                    over(); // a stream does not outlive its link
                }
                close(fd);
            }
            while (!quit && sys::monotonic_us() - began < 1000000) // at most once a second
                sys::sleep_us(50000);
        }
    }
};

// How many of the queued frames go into the decoder at this refresh of the screen. Frames do not arrive evenly: one a
// refresh, so that the next is there when none comes in time. More than three waiting is delay: back to two.
constexpr std::size_t due(std::size_t queued)
{
    return queued > 3 ? queued - 2 : std::min<std::size_t>(queued, 1);
}

} // namespace

struct StreamPlayer::State
{
    Api api;
    Decoder decoder;
    Link link;
    std::thread thread;
    std::atomic<int> library{0}; // the thread looks for it first, the core may answer late: 0 not yet, 1 there, -1 not
    bool camera = false;
    GLuint program = 0, vao = 0, buffer = 0;
    GLuint texture = 0, framebuffer = 0;
    std::uint32_t texture_w = 0, texture_h = 0;
    Picture shown;                // its bytes are in `buffer`
    const char *problem = nullptr;
    bool loaded = false, usable = false; // the library and the shader: asked for, and there
    bool kept = false;            // the console kept a decoder's memory: no new one
    bool wanted = false;
    unsigned faults = 0;              // of this stream
    struct Waiting
    {
        std::int64_t at; // arrived, 0: before a time in the background
        int turn;
    };
    std::deque<Waiting> waiting; // the frames in the decoder
    std::int64_t held = 0;            // slow average: from its arrival to the screen, us; 0: no picture yet
    int sound = -1;                   // what the core was told last
    std::int64_t behind_at = 0;   // since when another program has the screen, 0: it has not
    // Since the last line in the log:
    std::int64_t line_at = 0, shown_at = 0, gap = 0;
    unsigned pictures = 0, skipped = 0;

    void load()
    {
        loaded = true;
        thread = std::thread(
            [this]
            {
                const bool found = api.load();
                library = found ? 1 : -1;
                if (!found)
                    link.away = true; // the link is still needed: closing it ends a stream that goes on
                link.run();
            });
    }
    bool prepare() // once the library is there
    {
        if (!usable && library == 1 && !program)
        {
            program = gfx::build_program("stream", kVertex, kFragment);
            usable = program != 0;
            if (usable)
            {
                decoder.api = &api;
                glGenVertexArrays(1, &vao);
                glGenBuffers(1, &buffer);
                glGenTextures(1, &texture);
                glGenFramebuffers(1, &framebuffer);
            }
            else
            {
                library = -1;
                link.away = true;
            }
        }
        return usable;
    }
    void close_decoder()
    {
        shown = {};
        waiting.clear();
        kept = !decoder.close() || kept;
    }
    void end() // of a stream
    {
        report();
        close_decoder();
        faults = 0;
        shown_at = held = 0;
        sound = -1;
        link.sound = 0;
    }
    // A decoder that failed is not used again: a keyframe gets a new one, at most three times a stream.
    void fault()
    {
        close_decoder();
        {
            std::lock_guard hold(link.lock);
            link.drop();
        }
        if (++faults <= 3 && !kept)
            link.again();
        else
            problem = TN("The PS5 couldn't show this stream.");
    }
    bool open(const Frame &frame)
    {
        const std::optional<VideoSize> v = h264_size(frame.au.data(), frame.au.size());
        if (!v)
        {
            sys::log("[STREAM] a keyframe without a usable header");
            fault();
            return false;
        }
        // ponytail: larger and upright streams wait for a decoder test with other limits.
        if (v->coded_w > kMaxWidth || v->coded_h > kMaxHeight)
        {
            sys::log("[STREAM] %ux%u is more than the decoder is set up for", v->w, v->h);
            problem = TN("This stream is larger than 1080p, which Dcord can't show yet.");
            return false;
        }
        sys::log("[STREAM] %ux%u, %u reference pictures", v->w, v->h, v->references);
        if (decoder.open(*v))
            return true;
        fault();
        return false;
    }
    void upload(const Picture &p)
    {
        const auto bytes = static_cast<GLsizeiptr>(std::size_t(p.pitch) * p.rows * 3 / 2);
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, buffer);
        glBufferData(GL_SHADER_STORAGE_BUFFER, bytes, nullptr, GL_STREAM_DRAW);
        glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, bytes, p.data);
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
        shown = p;
        draw();
    }
    // The picture out of `buffer` into the texture, in its own size. The state of the app's renderer comes back as it was.
    void draw()
    {
        GLint target = 0, view[4] = {};
        glGetIntegerv(GL_FRAMEBUFFER_BINDING, &target);
        glGetIntegerv(GL_VIEWPORT, view);
        glBindTexture(GL_TEXTURE_2D, texture);
        glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
        if (texture_w != shown.wide() || texture_h != shown.tall())
        {
            texture_w = shown.wide(), texture_h = shown.tall();
            const int levels = 32 - __builtin_clz(std::max(texture_w, texture_h));
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, static_cast<GLsizei>(texture_w), static_cast<GLsizei>(texture_h), 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, levels - 1);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR); // small beside a big one: no flicker
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
            if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
            {
                sys::log("[STREAM] no texture of %ux%u", texture_w, texture_h);
                problem = TN("The PS5 couldn't show this stream.");
                texture_w = texture_h = 0;
            }
        }
        if (texture_w)
        {
            glDisable(GL_BLEND);
            glDisable(GL_DEPTH_TEST);
            glDisable(GL_CULL_FACE);
            glDisable(GL_SCISSOR_TEST);
            glViewport(0, 0, static_cast<GLsizei>(texture_w), static_cast<GLsizei>(texture_h));
            glUseProgram(program);
            glBindVertexArray(vao);
            glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, buffer);
            glUniform2i(0, static_cast<GLint>(shown.pitch), static_cast<GLint>(shown.rows));
            glUniform4i(1, static_cast<GLint>(shown.left), static_cast<GLint>(shown.top), static_cast<GLint>(shown.w), static_cast<GLint>(shown.h));
            glUniform1i(2, shown.turn);
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
            glGenerateMipmap(GL_TEXTURE_2D);
            glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, 0);
            glBindVertexArray(0);
            glUseProgram(0);
            glEnable(GL_BLEND);
        }
        glBindTexture(GL_TEXTURE_2D, 0);
        glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(target));
        glViewport(view[0], view[1], view[2], view[3]);
    }
    // The sound waits as long as the picture does, less kSoundsOwn, its own way through the core and the console. That
    // one is measured, on one console over HDMI: to be set anew when sound and picture lie apart elsewhere. Up to a
    // step of 20 ms is not worth a change.
    void sound_waits(std::int64_t arrived, std::int64_t now)
    {
        constexpr std::int64_t kStep = 20000, kSoundsOwn = 110000;
        held = held ? held + (now - arrived - held) / 64 : now - arrived;
        const std::int64_t more = std::clamp<std::int64_t>(held - kSoundsOwn, 0, 25 * kStep); // VAU_SHOW_STEPS
        if (sound >= 0 && std::abs(more - sound * kStep) <= kStep)
            return;
        sound = static_cast<int>((more + kStep / 2) / kStep);
        if (!camera) // whose sound is the person's voice: it waits for nothing
            link.sound = 0x80 | sound;
    }
    void report()
    {
        const unsigned arrived = link.arrived.exchange(0), thrown = link.thrown.exchange(0);
        if (arrived)
            sys::log("[STREAM] %s: %u frames arrived, %u pictures shown, %u skipped, %u thrown away, longest gap %lld ms, held %lld ms, sound waits %d ms",
                     camera ? "camera" : "stream", arrived, pictures, skipped, thrown, static_cast<long long>(gap / 1000), static_cast<long long>(held / 1000), std::max(sound, 0) * 20);
        pictures = skipped = 0;
        gap = 0;
        line_at = sys::monotonic_us();
    }
};

StreamPlayer::StreamPlayer(int link) : s_(std::make_unique<State>())
{
    s_->camera = link > 0;
    s_->link.port = kCorePorts[link];
}
StreamPlayer::~StreamPlayer()
{
    stop();
}

void StreamPlayer::update(bool wanted, bool in_background)
{
    State &s = *s_;
    if (wanted && !s.loaded)
        s.load();
    if (wanted != s.wanted)
    {
        s.wanted = wanted;
        s.link.left_at = wanted ? 0 : sys::monotonic_us();
        s.problem = wanted && s.kept ? TN("Restart Dcord to watch another stream.") : nullptr;
        if (!wanted)
            s.end();
    }
    if (!s.prepare())
    {
        if (wanted && s.library < 0)
            s.problem = TN("The PS5 couldn't show this stream.");
        return;
    }
    // Only away for a while counts: the system says so for a moment with nothing in front, too.
    const std::int64_t now = sys::monotonic_us();
    s.behind_at = !in_background ? 0 : s.behind_at ? s.behind_at : now;
    const bool away = !wanted || (s.behind_at && now - s.behind_at > 300000);
    if (away != s.link.away)
    {
        {
            std::lock_guard hold(s.link.lock);
            s.link.away = away;
            if (away)
            {
                s.link.drop(); // what comes next comes after a hole
                s.link.need_key = true;
            }
        }
        s.shown = {};
        for (auto &w : s.waiting)
            w.at = 0;
        if (!away)
            s.link.again();
    }
    std::vector<Frame> frames;
    {
        std::lock_guard hold(s.link.lock);
        for (std::size_t n = due(s.link.queue.size()); n; --n)
        {
            frames.push_back(std::move(s.link.queue.front()));
            s.link.queue.pop_front();
        }
    }
    Picture newest;
    std::int64_t newest_at = 0;
    for (const Frame &frame : frames)
    {
        if (frame.au.empty())
        {
            s.end();
            newest = {};
            continue;
        }
        if (away || s.problem)
            continue;
        if (frame.key && s.decoder.handle)
        {
            const std::optional<VideoSize> v = h264_size(frame.au.data(), frame.au.size());
            if (v && (v->coded_w != s.decoder.video.coded_w || v->coded_h != s.decoder.video.coded_h || v->w != s.decoder.video.w ||
                      v->h != s.decoder.video.h || v->left != s.decoder.video.left || v->top != s.decoder.video.top))
            {
                newest = {}; // it lies in the memory that goes now
                s.close_decoder();
            }
        }
        if (!s.decoder.handle)
        {
            if (!frame.key)
            {
                s.link.again();
                continue;
            }
            if (s.kept)
                s.problem = TN("Restart Dcord to watch another stream.");
            if (s.kept || !s.open(frame))
                continue;
        }
        Picture p;
        s.waiting.push_back({frame.at, frame.turn});
        if (!s.decoder.feed(frame.au, &p) || s.waiting.size() > (p.data ? 17u : 16u))
        {
            s.fault();
            newest = {};
            continue;
        }
        if (p.data)
        {
            newest_at = s.waiting.front().at;
            p.turn = s.waiting.front().turn;
            s.waiting.pop_front();
            s.skipped += newest.data != nullptr;
            newest = p;
        }
    }
    if (newest.data)
    {
        if (newest_at)
            s.sound_waits(newest_at, sys::monotonic_us()); // decoding takes its time too
        s.upload(newest);
        if (s.shown_at)
            s.gap = std::max(s.gap, now - s.shown_at);
        s.shown_at = now;
        ++s.pictures;
    }
    if (wanted && now - s.line_at >= 60000000)
        s.report();
}

std::uint32_t StreamPlayer::texture() const
{
    return s_->shown.data && !s_->problem ? s_->texture : 0;
}

float StreamPlayer::aspect() const
{
    const Picture &p = s_->shown;
    return p.h ? static_cast<float>(p.wide()) / static_cast<float>(p.tall()) : 16.0f / 9.0f;
}

const char *StreamPlayer::problem() const
{
    return s_->problem;
}

void StreamPlayer::stop()
{
    State &s = *s_;
    s.link.quit = true;
    if (s.thread.joinable() && s.library == 0) // the core may take long to answer: the app ends without it
    {
        s.thread.detach();
        (void)s_.release();
        s_ = std::make_unique<State>();
        s_->link.quit = true; // it ends with the app
        return;
    }
    if (s.thread.joinable())
        s.thread.join(); // every wait of its loop is at most a second
    if (s.usable)
    {
        s.close_decoder();
        glDeleteBuffers(1, &s.buffer);
        glDeleteTextures(1, &s.texture);
        glDeleteFramebuffers(1, &s.framebuffer);
        glDeleteVertexArrays(1, &s.vao);
        glDeleteProgram(s.program);
        s.usable = false;
    }
}

} // namespace hui::ps5
