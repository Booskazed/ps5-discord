// SPDX-License-Identifier: GPL-3.0-or-later
// Host regression tests for vendor/shellui-loader/remote_call.cpp + pt.c (R8-1):
// both FP and GPR restores are always attempted, failures report unrestored state
// (including real pt_mmap/pt_munmap -> pt_syscall GPR restore failures), register ops
// stay pinned to the captured LWP across multi-thread stops, and RFLAGS clears
// TF/DF/NT/RF/AC for the stager call.
#include <cassert>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <sys/syscall.h>
#include <sys/wait.h>

static int fake_kill_calls = 0;
static pid_t fake_kill_pid = 0;
static int fake_kill_sig = 0;
static int fake_kill(pid_t pid, int sig) {
    ++fake_kill_calls;
    fake_kill_pid = pid;
    fake_kill_sig = sig;
    return 0;
}

#define kill fake_kill
#include "../vendor/shellui-loader/remote_call.cpp"
#undef kill

#define PT_HOST_TEST
#include "../vendor/shellui-loader/pt.c"
#undef PT_HOST_TEST

namespace {

constexpr pid_t kPid = 42;
constexpr pid_t kLwp1 = 100001;
constexpr pid_t kLwp2 = 100002;
constexpr intptr_t kFakeStack = 0x70000000;
constexpr intptr_t kSyscallGadget = 0x500000;
constexpr std::uintptr_t kEntry = 0x400000;
constexpr std::uintptr_t kTrap = 0x400040;
constexpr std::uint64_t kDirtyFlags = 0x54500ULL; // TF | DF | NT | RF | AC

struct FakeTrace {
    pid_t initial_lwp = kLwp1;
    pid_t stop_lwp = kLwp1;
    bool fail_lwpid = false;
    int wait_rc_1 = 0;
    int wait_rc_2 = 0;
    int wait_status = (SIGTRAP << 8) | 0x7f;
    std::uintptr_t trap_rip = kTrap + 1;
    std::int64_t trap_rax = 7;
    bool fail_setfpregs = false;
    bool fail_setregs_restore = false;

    std::int64_t mmap_result = kFakeStack;
    std::int64_t munmap_result = 0;
    bool fail_mmap_step = false;
    bool fail_mmap_restore = false;
    bool fail_munmap_step = false;
    bool fail_munmap_restore = false;

    reg pid_orig_regs{};
    reg pid_regs{};
    bool pid_in_syscall = false;
    int active_sysno = 0;

    reg lwp1_regs{};
    fpreg lwp1_fp{};
    reg setregs_call{};
    reg restored_regs{};
    fpreg restored_fp{};

    int lwpid_calls = 0;
    int wait_calls = 0;
    int lwp_setregs_calls = 0;
    int setfpregs_calls = 0;
    int mmap_calls = 0;
    int munmap_calls = 0;
    bool saw_wrong_lwp = false;
    bool setregs_restore_attempted = false;
    bool setfpregs_restore_attempted = false;
} g;

void reset_fake() {
    g = FakeTrace{};
    g.pid_orig_regs.r_rip = 0x111111;
    g.pid_orig_regs.r_rsp = 0x7ffe0000;
    g.pid_orig_regs.r_rax = 55;
    g.pid_regs = g.pid_orig_regs;
    g.lwp1_regs.r_rip = 0x123456;
    g.lwp1_regs.r_rsp = 0x7fff0000;
    g.lwp1_regs.r_rax = 99;
    g.lwp1_regs.r_rflags = static_cast<std::int64_t>(0x202ULL | kDirtyFlags);
    g.lwp1_fp.fpr_env[0] = 0xdeadbeefULL;
    fake_kill_calls = 0;
    fake_kill_pid = 0;
    fake_kill_sig = 0;
    pt_clear_regs_dirty();
}

} // namespace

extern "C" {

intptr_t pt_resolve(pid_t pid, const char* nid) {
    assert(pid == kPid && nid && std::strcmp(nid, "HoLVWNanBBc") == 0);
    return kSyscallGadget;
}

int pt_step(pid_t pid) {
    assert(pid == kPid && g.pid_in_syscall);
    if (g.active_sysno == SYS_mmap && g.fail_mmap_step)
        return -1;
    if (g.active_sysno == SYS_munmap && g.fail_munmap_step)
        return -1;
    g.pid_regs.r_rsp += 8;
    if (g.active_sysno == SYS_mmap)
        g.pid_regs.r_rax = g.mmap_result;
    else if (g.active_sysno == SYS_munmap)
        g.pid_regs.r_rax = g.munmap_result;
    else
        assert(!"unexpected syscall");
    return 0;
}

int pt_lwpid(pid_t pid, pid_t* out) {
    assert(pid == kPid);
    ++g.lwpid_calls;
    if (g.fail_lwpid)
        return -1;
    *out = g.lwpid_calls == 1 ? g.initial_lwp : g.stop_lwp;
    return 0;
}

int pt_getregs(pid_t target, struct reg* r) {
    if (target == kPid) {
        *r = g.pid_regs;
        return 0;
    }
    if (target != kLwp1) {
        g.saw_wrong_lwp = true;
        return -1;
    }
    *r = g.lwp1_regs;
    if (g.wait_calls > 0) {
        r->r_rip = static_cast<std::int64_t>(g.trap_rip);
        r->r_rax = g.trap_rax;
    }
    return 0;
}

int pt_getfpregs(pid_t target, struct fpreg* r) {
    if (target != kLwp1) {
        g.saw_wrong_lwp = true;
        return -1;
    }
    *r = g.lwp1_fp;
    return 0;
}

int pt_setregs(pid_t target, const struct reg* r) {
    if (target == kPid) {
        if (!g.pid_in_syscall) {
            g.pid_in_syscall = true;
            g.active_sysno = static_cast<int>(r->r_rax);
            if (g.active_sysno == SYS_mmap) {
                assert(r->r_rsi == 128 * 1024);
                ++g.mmap_calls;
            } else if (g.active_sysno == SYS_munmap) {
                assert(r->r_rdi == kFakeStack && r->r_rsi == 128 * 1024);
                ++g.munmap_calls;
            } else {
                assert(!"unexpected syscall");
            }
            g.pid_regs = *r;
            return 0;
        }
        g.pid_in_syscall = false;
        if (g.active_sysno == SYS_mmap && g.fail_mmap_restore)
            return -1;
        if (g.active_sysno == SYS_munmap && g.fail_munmap_restore)
            return -1;
        g.pid_regs = *r;
        return 0;
    }
    if (target != kLwp1) {
        g.saw_wrong_lwp = true;
        return -1;
    }
    ++g.lwp_setregs_calls;
    if (g.lwp_setregs_calls == 1) {
        g.setregs_call = *r;
        return 0;
    }
    g.setregs_restore_attempted = true;
    g.restored_regs = *r;
    return g.fail_setregs_restore ? -1 : 0;
}

int pt_setfpregs(pid_t target, const struct fpreg* r) {
    if (target != kLwp1) {
        g.saw_wrong_lwp = true;
        return -1;
    }
    ++g.setfpregs_calls;
    g.setfpregs_restore_attempted = true;
    g.restored_fp = *r;
    return g.fail_setfpregs ? -1 : 0;
}

int pt_continue(pid_t pid, int sig) {
    assert(pid == kPid && sig == 0);
    return 0;
}

int pt_wait_stop(pid_t pid, int* status, unsigned) {
    assert(pid == kPid);
    ++g.wait_calls;
    if (g.wait_calls == 1) {
        if (g.wait_rc_1 != 0)
            return -1;
        if (status)
            *status = g.wait_status;
        return 0;
    }
    if (g.wait_rc_2 != 0)
        return -1;
    if (status)
        *status = (SIGSTOP << 8) | 0x7f;
    return 0;
}

} // extern "C"

int main() {
    using common_fps::ps5::call_until_breakpoint_on_private_stack;

    // 1. Happy path: RFLAGS masked for stager, exact LWP used, original LWP + syscall GPRs restored.
    {
        reset_fake();
        bool restored = false;
        const long rc = call_until_breakpoint_on_private_stack(
            kPid, kEntry, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, kTrap, &restored);
        assert(rc == 7 && restored && !pt_regs_dirty() && !g.saw_wrong_lwp);
        assert(g.setregs_call.r_rip == static_cast<std::int64_t>(kEntry));
        assert(g.setregs_call.r_rsp == kFakeStack + 128 * 1024 - 8);
        assert((static_cast<std::uint64_t>(g.setregs_call.r_rflags) & kDirtyFlags) == 0);
        assert(g.setregs_call.r_rflags == 0x202);
        assert(g.setfpregs_restore_attempted && g.setregs_restore_attempted);
        assert(std::memcmp(&g.restored_regs, &g.lwp1_regs, sizeof(reg)) == 0);
        assert(std::memcmp(&g.restored_fp, &g.lwp1_fp, sizeof(fpreg)) == 0);
        assert(std::memcmp(&g.pid_regs, &g.pid_orig_regs, sizeof(reg)) == 0);
        assert(g.mmap_calls == 1 && g.munmap_calls == 1);
    }

    // 2. FP restore failure must NOT short-circuit GPR restore, and reports unrestored.
    {
        reset_fake();
        g.fail_setfpregs = true;
        bool restored = true;
        const long rc = call_until_breakpoint_on_private_stack(
            kPid, kEntry, 0x11, 0, 0, 0, 0, 0, kTrap, &restored);
        assert(rc == -1 && !restored && !g.saw_wrong_lwp);
        assert(g.setfpregs_restore_attempted && g.setregs_restore_attempted);
        assert(std::memcmp(&g.restored_regs, &g.lwp1_regs, sizeof(reg)) == 0);
        assert(g.munmap_calls == 0);
    }

    // 3. GPR restore failure reports unrestored and does not unmap stack.
    {
        reset_fake();
        g.fail_setregs_restore = true;
        bool restored = true;
        const long rc = call_until_breakpoint_on_private_stack(
            kPid, kEntry, 0x11, 0, 0, 0, 0, 0, kTrap, &restored);
        assert(rc == -1 && !restored && !g.saw_wrong_lwp);
        assert(g.setfpregs_restore_attempted && g.setregs_restore_attempted);
        assert(g.munmap_calls == 0);
    }

    // 4. Multi-thread LWP mismatch: another thread stops; call fails, LWP1 is still restored.
    {
        reset_fake();
        g.stop_lwp = kLwp2;
        bool restored = false;
        const long rc = call_until_breakpoint_on_private_stack(
            kPid, kEntry, 0x11, 0, 0, 0, 0, 0, kTrap, &restored);
        assert(rc == -1 && restored && !pt_regs_dirty() && !g.saw_wrong_lwp);
        assert(g.setfpregs_restore_attempted && g.setregs_restore_attempted);
        assert(g.munmap_calls == 1);
    }

    // 5. Timeout and SIGSTOP failure: never writes registers/memory, reports unrestored.
    {
        reset_fake();
        g.wait_rc_1 = -1;
        g.wait_rc_2 = -1;
        bool restored = true;
        const long rc = call_until_breakpoint_on_private_stack(
            kPid, kEntry, 0x11, 0, 0, 0, 0, 0, kTrap, &restored);
        assert(rc == -1 && !restored && !g.saw_wrong_lwp);
        assert(fake_kill_calls == 1 && fake_kill_pid == kPid && fake_kill_sig == SIGSTOP);
        assert(!g.setfpregs_restore_attempted && !g.setregs_restore_attempted);
        assert(g.munmap_calls == 0);
    }

    // 6. Real pt_munmap final GPR restore failure after successful bootstrap restore must
    //    report registers_restored=false so the injector leaves SceShellUI stopped.
    {
        reset_fake();
        g.fail_munmap_restore = true;
        bool restored = true;
        const long rc = call_until_breakpoint_on_private_stack(
            kPid, kEntry, 0x11, 0, 0, 0, 0, 0, kTrap, &restored);
        assert(rc == -1 && !restored && pt_regs_dirty() && !g.saw_wrong_lwp);
        assert(g.setfpregs_restore_attempted && g.setregs_restore_attempted);
        assert(g.munmap_calls == 1);
        assert(std::memcmp(&g.pid_regs, &g.pid_orig_regs, sizeof(reg)) != 0);
    }

    // 7. Real pt_munmap single-step + recovery GPR restore failure must report unrestored.
    {
        reset_fake();
        g.fail_munmap_step = true;
        g.fail_munmap_restore = true;
        bool restored = true;
        const long rc = call_until_breakpoint_on_private_stack(
            kPid, kEntry, 0x11, 0, 0, 0, 0, 0, kTrap, &restored);
        assert(rc == -1 && !restored && pt_regs_dirty() && !g.saw_wrong_lwp);
        assert(g.munmap_calls == 1);
    }

    // 8. Initial real pt_mmap final GPR restore failure must report unrestored.
    {
        reset_fake();
        g.fail_mmap_restore = true;
        bool restored = true;
        const long rc = call_until_breakpoint_on_private_stack(
            kPid, kEntry, 0x11, 0, 0, 0, 0, 0, kTrap, &restored);
        assert(rc == -1 && !restored && pt_regs_dirty() && !g.saw_wrong_lwp);
        assert(g.mmap_calls == 1 && g.munmap_calls == 0 && g.lwp_setregs_calls == 0);
    }

    // 9. Error-path cleanup pt_munmap after pt_lwpid failure must propagate dirty restore.
    {
        reset_fake();
        g.fail_lwpid = true;
        g.fail_munmap_restore = true;
        bool restored = true;
        const long rc = call_until_breakpoint_on_private_stack(
            kPid, kEntry, 0x11, 0, 0, 0, 0, 0, kTrap, &restored);
        assert(rc == -1 && !restored && pt_regs_dirty() && !g.saw_wrong_lwp);
        assert(g.mmap_calls == 1 && g.munmap_calls == 1);
    }

    // 10. Clean pt_mmap / pt_munmap syscall errors (GPRs restored) keep registers_restored=true.
    {
        reset_fake();
        g.mmap_result = -1;
        bool restored = false;
        const long rc = call_until_breakpoint_on_private_stack(
            kPid, kEntry, 0x11, 0, 0, 0, 0, 0, kTrap, &restored);
        assert(rc == -1 && restored && !pt_regs_dirty() && g.mmap_calls == 1 && g.munmap_calls == 0);
    }
    {
        reset_fake();
        g.munmap_result = -1;
        bool restored = false;
        const long rc = call_until_breakpoint_on_private_stack(
            kPid, kEntry, 0x11, 0, 0, 0, 0, 0, kTrap, &restored);
        assert(rc == -1 && restored && !pt_regs_dirty() && g.mmap_calls == 1 && g.munmap_calls == 1);
    }

    // 11. Pre-existing dirty ptrace register state refuses immediately without running syscalls.
    {
        reset_fake();
        g.fail_mmap_restore = true;
        assert(pt_mmap(kPid, 0, 128 * 1024, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0) == -1);
        assert(pt_regs_dirty());
        const int mmap_before = g.mmap_calls;
        bool restored = true;
        const long rc = call_until_breakpoint_on_private_stack(
            kPid, kEntry, 0x11, 0, 0, 0, 0, 0, kTrap, &restored);
        assert(rc == -1 && !restored && g.mmap_calls == mmap_before);
    }

    std::puts("PASS: remote_call RFLAGS masking, LWP pinning, FP+GPR restore, pt_syscall helper restore propagation");
}
