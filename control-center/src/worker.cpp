// SPDX-License-Identifier: GPL-3.0-or-later
// Injected SceShellUI worker for the Dcord Control Center menu.
// Fixes from peer review:
// - Uses mono_compile_method ONLY (never mono_aot_get_method on PS5).
// - Preserves `this` (void* self) on Application.Update instance method detour.
// - Checks mono_thread_attach result and uses full /system_ex/common_ex/lib paths.
// - Minimal hook surface: RunScript + one-shot Application.Update reload only.
// - Step-by-step logging before/after resolve, prepare_hook, and install_hook.
#include "../../overlay/src/core/hook.hpp"
#include "../../overlay/src/core/log_rotation.hpp"
#include "protocol.hpp"

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <sys/file.h>
#include <unistd.h>

extern "C" {
extern const char dcord_capture_js[];
extern const unsigned int dcord_capture_js_size;
extern const char dcord_panel_js[];
extern const unsigned int dcord_panel_js_size;
}

using namespace dcord_panel;

namespace {

using fn_root_domain = void* (*)();
using fn_thread_attach = void* (*)(void*);
using fn_assembly_open = void* (*)(void*, const char*);
using fn_assembly_image = void* (*)(void*);
using fn_class_from_name = void* (*)(void*, const char*, const char*);
using fn_class_parent = void* (*)(void*);
using fn_class_property = void* (*)(void*, const char*);
using fn_property_getter = void* (*)(void*);
using fn_method_from_name = void* (*)(void*, const char*, int);
using fn_compile_method = void* (*)(void*);
using fn_runtime_invoke = void* (*)(void*, void*, void**, void**);
using fn_string_new = void* (*)(void*, const char*);
using fn_string_to_utf8 = char* (*)(void*);
using fn_mono_free = void (*)(void*);
using fn_gc_new = std::uint32_t (*)(void*, int);
using fn_gc_target = void* (*)(std::uint32_t);
using fn_gc_free = void (*)(std::uint32_t);
using fn_object_class = void* (*)(void*);
using fn_object_to_string = void* (*)(void*, void**);

Request g_req{};
Status g_status{};
void* g_domain = nullptr;
overlay::TrampolinePool g_pool{};

overlay::Hook g_run_script_hook{};
overlay::Hook g_console_log_hook{};
overlay::Hook g_update_hook{};

using RunScriptFn = void (*)(void* executor, void* bundle);
using ConsoleLogFn = void (*)(void* message, int level, void* error, void* userarg);
using ReloadAppFn = void (*)(void* title_id);
using UpdateFn = void (*)(void* self);

ReloadAppFn g_reload_app = nullptr;
std::uint32_t g_cc_executor = 0; // GC handle; only touched while g_link_busy is held
std::atomic<bool> g_link_busy{false};
struct LinkRelease { ~LinkRelease() { g_link_busy.store(false); } };
std::atomic<std::uintptr_t> g_cc_thread{0};

// The calling thread's own TLS address: unique per live thread and needs no import.
std::uintptr_t this_thread() {
    std::uintptr_t self;
    __asm__ volatile("movq %%fs:0, %0" : "=r"(self));
    return self;
}
std::atomic<bool> g_reload_pending{false};
std::atomic<bool> g_off{false}; // the user turned the menu off: the Control Center starts without it
std::atomic<unsigned> g_run_script_seen{0};

template <class Fn>
Fn sym(Function f) {
    return reinterpret_cast<Fn>(g_req.functions[f]);
}

void log_line(const char* fmt, ...) {
    char p[256];
    if (!join_path(p, sizeof p, kWorkerLogs, "menu-worker.log")) return;
    FILE* f = overlay::rotate_log(std::fopen(p, "a"), p);
    if (!f) return;
    char msg[768];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    std::fprintf(f, "[menu-worker pid=%d token=%llu ms=%llu] %s\n", g_req.pid, (unsigned long long)g_req.token,
                 (unsigned long long)now_ms(), msg);
    std::fclose(f);
}

void hook_step_log(const char* step) {
    log_line("  hook step: %s", step);
}

// From the worker and, once RunScript is hooked, from the JS thread.
void publish_status(State st, int err = 0, bool reload_queued = false) {
    static std::atomic_flag busy = ATOMIC_FLAG_INIT;
    while (busy.test_and_set(std::memory_order_acquire)) usleep(1000);
    if (g_status.state == State::Failed) { // for good: a menu that was starting meanwhile is not one that works
        busy.clear(std::memory_order_release);
        return;
    }
    if (st == State::Reloaded) g_status.control_center_injected++;
    if (st == State::Ready && g_status.control_center_injected) st = State::Reloaded; // it was quicker
    g_status.signature = kMagic;
    g_status.token = g_req.token;
    g_status.at_ms = now_ms();
    g_status.state = st;
    if (err) g_status.error_code = err;
    if (st == State::Ready || g_status.control_center_injected) g_status.run_script_hooked = 1;
    if (reload_queued) g_status.reload_queued = 1;
    (void)write_pod(kWorkerDir, "status.bin", g_status, false); // on the JS thread: no wait for the disk
    busy.clear(std::memory_order_release);
}

void* resolve_method_addr(const char* label, void* method) {
    if (!method) {
        log_line("resolve %s: method handle null", label);
        return nullptr;
    }
    log_line("resolve %s: calling mono_compile_method(%p)", label, method);
    void* addr = sym<fn_compile_method>(CompileMethod)(method);
    log_line("resolve %s: addr=%p", label, addr);
    return addr;
}

void* find_method_in_hierarchy(void* klass, const char* name, int argc) {
    auto get_method = sym<fn_method_from_name>(MethodFromName);
    auto get_parent = sym<fn_class_parent>(ClassParent);
    for (void* k = klass; k; k = get_parent(k)) {
        if (void* m = get_method(k, name, argc)) return m;
    }
    return nullptr;
}

void* find_property_getter(void* klass, const char* name) {
    auto get_prop = sym<fn_class_property>(ClassProperty);
    auto get_getter = sym<fn_property_getter>(PropertyGetter);
    auto get_parent = sym<fn_class_parent>(ClassParent);
    for (void* k = klass; k; k = get_parent(k)) {
        if (void* prop = get_prop(k, name)) {
            if (void* g = get_getter(prop)) return g;
        }
    }
    return nullptr;
}

bool read_mono_string(void* mstr, char* out, std::size_t cap) {
    if (!mstr || !out || !cap) return false;
    out[0] = '\0';
    char* utf8 = sym<fn_string_to_utf8>(StringToUtf8)(mstr);
    if (!utf8) return false;
    std::snprintf(out, cap, "%s", utf8);
    sym<fn_mono_free>(MonoFree)(utf8);
    return true;
}

bool read_string_property(void* obj, const char* prop_name, char* out, std::size_t cap) {
    if (!obj) return false;
    void* klass = sym<fn_object_class>(ObjectClass)(obj);
    if (!klass) return false;
    void* getter = find_property_getter(klass, prop_name);
    if (!getter) return false;
    void* exc = nullptr;
    void* res = sym<fn_runtime_invoke>(RuntimeInvoke)(getter, obj, nullptr, &exc);
    if (exc || !res) return false;
    return read_mono_string(res, out, cap);
}

bool eval_script(void* executor, const char* label, const char* source, const char* url, bool quiet = false) {
    void* klass = sym<fn_object_class>(ObjectClass)(executor);
    if (!klass) return false;
    void* eval = find_method_in_hierarchy(klass, "EvalScript", 2);
    if (!eval) eval = find_method_in_hierarchy(klass, "EvalScript", 3);
    if (!eval) {
        log_line("EvalScript not found on executor for %s", label);
        return false;
    }
    void* msrc = sym<fn_string_new>(StringNew)(g_domain, source);
    void* murl = sym<fn_string_new>(StringNew)(g_domain, url);
    bool is_module = false;
    void* args[3] = {msrc, murl, &is_module};
    void* exc = nullptr;
    sym<fn_runtime_invoke>(RuntimeInvoke)(eval, executor, args, &exc);
    if (exc) {
        char err[256] = "managed exception";
        if (auto to_str = sym<fn_object_to_string>(ObjectToString)) {
            void* inner = nullptr;
            if (void* s = to_str(exc, &inner)) {
                if (!inner) read_mono_string(s, err, sizeof err);
            }
        }
        log_line("EvalScript(%s) threw: %s", label, err);
        return false;
    }
    if (!quiet) log_line("EvalScript(%s) succeeded", label);
    return true;
}

void run_script_detour(void* executor, void* bundle) {
    char path[512]{};
    bool is_control_center = false;
    if (executor && bundle && read_string_property(bundle, "BundlePath", path, sizeof path)) {
        is_control_center = (std::strstr(path, "/NPXS40003/") != nullptr);
    }
    const unsigned seen = g_run_script_seen.fetch_add(1);
    if (is_control_center || seen < 4) {
        log_line("RunScript #%u path=%s cc=%d", seen, path[0] ? path : "<empty>", is_control_center ? 1 : 0);
    }
    if (is_control_center && g_off.load()) {
        g_cc_thread.store(0);
        is_control_center = false;
    }

    if (is_control_center) {
        g_cc_thread.store(0);
        bool held = false; // let a pull that is still running on an old thread finish first
        for (int i = 0; i < 500 && !(held = !g_link_busy.exchange(true)); i++) usleep(1000);
        if (held) {
            LinkRelease release;
            if (g_cc_executor) sym<fn_gc_free>(GcFree)(g_cc_executor);
            g_cc_executor = sym<fn_gc_new>(GcNew)(executor, 0);
            g_cc_thread.store(this_thread());
        } else {
            log_line("core link off: an old pull never finished");
        }
        eval_script(executor, "capture.js", dcord_capture_js, "dcord://capture.js");
    }

    if (g_run_script_hook.trampoline) {
        reinterpret_cast<RunScriptFn>(g_run_script_hook.trampoline)(executor, bundle);
    }

    if (is_control_center) {
        eval_script(executor, "panel.js", dcord_panel_js, "dcord://panel.js");
    }
}

// Answers the menu's "[dcord] pull" inside the same console.log call, so on the JS thread:
// hands it the core's current state line, or "" when there is none.
// Hands a small file to the menu: __dcordFeed gets the state line, __dcordKey the core's API key.
void answer_pull(const char* path, const char* callback) {
    if (g_link_busy.exchange(true)) return; // re-entered, or a reload is swapping the executor
    LinkRelease release;
    // An old Control Center instance may still log while a reload starts a new one: never
    // enter the new runtime from the old one's thread.
    if (g_cc_thread.load() != this_thread()) {
        static std::atomic<bool> said{false};
        if (!said.exchange(true)) log_line("pull ignored: not on the Control Center JS thread");
        return;
    }
    void* executor = g_cc_executor ? sym<fn_gc_target>(GcTarget)(g_cc_executor) : nullptr;
    if (!executor) return;
    unsigned char line[2048];
    ssize_t n = 0;
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_NOFOLLOW);
    if (fd >= 0) {
        n = read(fd, line, sizeof line);
        close(fd);
    }
    // EvalScript cuts scripts with multi-byte characters short, so send bytes as \xNN.
    static char js[sizeof line * 4 + 64];
    std::size_t at = std::size_t(std::snprintf(js, sizeof js, "%s(\"", callback));
    for (ssize_t i = 0; i < n; i++) at += std::size_t(std::snprintf(js + at, sizeof js - at, "\\x%02x", line[i]));
    std::snprintf(js + at, sizeof js - at, "\")");
    eval_script(executor, "feed", js, "dcord://feed.js", true);
}

void console_log_detour(void* message, int level, void* error, void* userarg) {
    if (message) {
        char buf[512]{};
        if (read_mono_string(message, buf, sizeof buf)) {
            if (std::strcmp(buf, "[dcord] pull") == 0) return answer_pull("/user/data/dcord/overlay/text.bin", "__dcordFeed");
            if (std::strcmp(buf, "[dcord] key") == 0) return answer_pull("/user/data/dcord/overlay/control.key", "__dcordKey");
            if (std::strncmp(buf, "[dcord]", 7) == 0) {
                log_line("JS: %s", buf);
                if (std::strncmp(buf, "[dcord] panel active", 20) == 0) publish_status(State::Reloaded); // panel.js's last line
            }
        }
    }
    if (g_console_log_hook.trampoline) {
        reinterpret_cast<ConsoleLogFn>(g_console_log_hook.trampoline)(message, level, error, userarg);
    }
}

void app_update_detour(void* self) {
    if (g_update_hook.trampoline) {
        reinterpret_cast<UpdateFn>(g_update_hook.trampoline)(self);
    }
    if (g_reload_pending.exchange(false)) {
        if (g_reload_app && g_domain) {
            void* tid = sym<fn_string_new>(StringNew)(g_domain, "NPXS40003");
            if (tid) {
                log_line("UI thread calling ReloadApp(NPXS40003)");
                g_reload_app(tid);
            }
        }
    }
}

// Undoes what a hook that could not be finished left behind: our patch, and a page's protection.
// What cannot be taken out only calls the original (g_off).
void take_out(const char* label, overlay::Hook& h) {
    if (!overlay::remove_hook(h, sym<overlay::ProtectionQuery>(QueryProtection)))
        log_line("%s: not restored (installed=%d)", label, h.installed ? 1 : 0);
    overlay::discard_uninstalled_hook(h, sym<overlay::MunmapCall>(TargetMunmap));
}

void* start_failed(int code) {
    g_off.store(true);
    take_out("Application.Update", g_update_hook);
    take_out("RunScript", g_run_script_hook);
    take_out("ConsoleLog", g_console_log_hook);
    publish_status(State::Failed, code);
    return nullptr;
}

bool install_one_hook(const char* label, overlay::Hook& h, void* target, void* replacement) {
    auto query = sym<overlay::ProtectionQuery>(QueryProtection);
    auto mprot = sym<overlay::MprotectCall>(TargetMprotect);
    auto do_mmap = sym<overlay::MmapCall>(TargetMmap);
    auto do_munmap = sym<overlay::MunmapCall>(TargetMunmap);
    log_line("prepare_hook %s at %p", label, target);
    if (!overlay::prepare_hook(h, target, replacement, query, mprot, do_mmap, do_munmap, hook_step_log, &g_pool)) {
        log_line("prepare_hook failed for %s at %p", label, target);
        take_out(label, h);
        return false;
    }
    log_line("install_hook %s (moved=%zu chained=%zu)", label, h.length, h.chained);
    if (!overlay::install_hook(h, query)) {
        take_out(label, h);
        log_line("install_hook failed for %s at %p", label, target);
        return false;
    }
    log_line("hooked %s at %p (moved=%zu chained=%zu)", label, target, h.length, h.chained);
    return true;
}

void* open_image(const char* full_path, const char* bare_name) {
    auto open_asm = sym<fn_assembly_open>(AssemblyOpen);
    auto get_img = sym<fn_assembly_image>(AssemblyImage);
    void* asm_obj = open_asm(g_domain, full_path);
    if (!asm_obj && bare_name) asm_obj = open_asm(g_domain, bare_name);
    void* img = asm_obj ? get_img(asm_obj) : nullptr;
    log_line("open_image %s -> %p", bare_name ? bare_name : full_path, img);
    return img;
}

} // namespace

extern "C" void* elf_main(void*) {
    if (!read_pod(kWorkerDir, "request.bin", g_req) ||
        g_req.signature != kMagic || g_req.protocol != kVersion || g_req.size != sizeof(Request)) {
        log_line("invalid or missing request.bin");
        return nullptr;
    }

    // Held until the system UI ends: how the core knows the menu is there. The core tries the
    // lock for a moment every 2 s, so ask more than once.
    char lock_path[256];
    int lock = -1;
    if (join_path(lock_path, sizeof lock_path, kWorkerDir, "worker.lock")) lock = open(lock_path, O_RDWR | O_CREAT, 0644);
    int busy = lock < 0 ? -1 : 0;
    for (int i = 0; lock >= 0 && i < 20 && (busy = flock(lock, LOCK_EX | LOCK_NB)) != 0; i++) usleep(50000);
    if (busy) {
        log_line("worker.lock not taken, not loading");
        if (lock >= 0) close(lock);
        return nullptr;
    }
    struct LockGuard { int fd; ~LockGuard() { close(fd); } } guard{lock};

    g_pool = overlay::TrampolinePool(g_req.trampoline_pool, g_req.trampoline_pool_size);
    log_line("worker v2 started pid=%d pool=%s", g_req.pid, g_pool.provided() ? "yes" : "no");

    g_domain = sym<fn_root_domain>(RootDomain)();
    if (!g_domain) {
        log_line("mono_get_root_domain returned null");
        publish_status(State::Failed, 1);
        return nullptr;
    }
    if (!sym<fn_thread_attach>(ThreadAttach)(g_domain)) {
        log_line("mono_thread_attach returned null");
        publish_status(State::Failed, 2);
        return nullptr;
    }

    void* rn_pui = open_image("/system_ex/common_ex/lib/ReactNative.PUI.dll", "ReactNative.PUI.dll");
    void* rn_common = open_image("/system_ex/common_ex/lib/ReactNative.Vsh.Common.dll", "ReactNative.Vsh.Common.dll");
    void* pui_img = open_image("/system_ex/common_ex/lib/Sce.PlayStation.PUI.dll", "Sce.PlayStation.PUI.dll");
    if (!rn_pui) {
        log_line("ReactNative.PUI.dll not loaded");
        publish_status(State::Failed, 3);
        return nullptr;
    }

    auto class_from = sym<fn_class_from_name>(ClassFromName);
    void* exec_class = class_from(rn_pui, "ReactNative.JavaScriptCore.Executor", "JSJavaScriptExecutor");
    if (!exec_class) {
        exec_class = class_from(rn_pui, "ReactNative.JavaScriptCore.Executor", "JSCJavaScriptExecutor");
    }
    if (!exec_class) {
        log_line("JSJavaScriptExecutor / JSCJavaScriptExecutor not found");
        publish_status(State::Failed, 4);
        return nullptr;
    }

    // First, because the menu has no key and no state without it.
    void* log_addr = resolve_method_addr("ConsoleLog", find_method_in_hierarchy(exec_class, "ConsoleLog", 4));
    if (!log_addr || !install_one_hook("ConsoleLog", g_console_log_hook, log_addr, reinterpret_cast<void*>(&console_log_detour)))
        return start_failed(6);

    void* run_addr = resolve_method_addr("RunScript", find_method_in_hierarchy(exec_class, "RunScript", 1));
    if (!run_addr || !install_one_hook("RunScript", g_run_script_hook, run_addr, reinterpret_cast<void*>(&run_script_detour)))
        return start_failed(5);
    bool reload_queued = false;

    if (rn_common && pui_img) {
        if (void* sm_class = class_from(rn_common, "ReactNative.Vsh.Common", "ReactApplicationSceneManager")) {
            g_reload_app = reinterpret_cast<ReloadAppFn>(
                resolve_method_addr("ReloadApp", find_method_in_hierarchy(sm_class, "ReloadApp", 1)));
        }
        if (g_reload_app) {
            if (void* app_class = class_from(pui_img, "Sce.PlayStation.PUI", "Application")) {
                if (void* upd_addr = resolve_method_addr("Application.Update", find_method_in_hierarchy(app_class, "Update", 0))) {
                    if (install_one_hook("Application.Update", g_update_hook, upd_addr, reinterpret_cast<void*>(&app_update_detour))) {
                        reload_queued = true;
                    }
                }
            }
        }
    }

    publish_status(State::Ready, 0, reload_queued);
    log_line("worker ready (reload_queued=%d)", reload_queued ? 1 : 0);
    if (reload_queued) g_reload_pending.store(true);

    // Turned off or on in Settings: the Control Center alone starts again, without or with the menu.
    // Where we cannot start it, the change waits until the console does.
    char off_path[256];
    const bool can_switch = join_path(off_path, sizeof off_path, kWorkerDir, "off");
    for (;;) {
        sleep(2);
        if (!can_switch) continue;
        const bool off = access(off_path, F_OK) == 0;
        if (g_off.exchange(off) != off) {
            log_line("menu turned %s%s", off ? "off" : "on", reload_queued ? "" : ", from the next start of the Control Center");
            if (reload_queued) g_reload_pending.store(true);
        }
    }
    return nullptr;
}
