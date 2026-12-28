// SPDX-License-Identifier: AGPL-3.0-or-later
// The web page dialog against a stand-in for the console's library with its parameter checks.
#include "../app/src/platform/ps5/web_dialog.cpp"

#include <cassert>
#include <cstdio>
#include <cstring>

namespace
{
int status = 0, terms = 0, open_error = 0;
bool missing = false;
std::string opened;

int common_init() { return static_cast<int>(0x80b80002); } // the keyboard was first
int init() { return status ? static_cast<int>(0x80b80004) : (status = 1, 0); }
int open_page(const WebDialogParam *p) // its own type: the checked build compares it
{
    const auto *b = reinterpret_cast<const unsigned char *>(p);
    const auto at = [b](int offset, auto value) { std::memcpy(&value, b + offset, sizeof value); return value; };
    if (open_error)
        return open_error;
    assert(status == 1);
    assert(at(0, std::uint64_t{}) == 48 && at(0x30, std::uint64_t{}) == 0x148);
    assert(at(0x2c, std::uint32_t{}) == static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(p)) + 0xc0d1a109u);
    assert(at(0x38, int{}) == 1 && at(0x3c, int{}) == 7);
    opened = at(0x40, static_cast<const char *>(nullptr));
    for (int i = 0x48; i < 0x148; ++i)
        assert(b[i] == 0);
    status = 2;
    return 0;
}
int update_error = 0;
int update() { return update_error ? update_error : status; }
int close_page() { return status == 2 ? (status = 3, 0) : static_cast<int>(0x80b8000b); }
int term() { assert(status == 1 || status == 3); ++terms; status = 0; return 0; }
} // namespace

extern "C"
{
int sceSysmoduleLoadModule(std::uint16_t id) { assert(id == 0xab); return 0; }
int sceKernelLoadStartModule(const char *, std::size_t, const void *, std::uint32_t, void *, int *) { return 1; }
const char *sceKernelGetFsSandboxRandomWord() { return "fixture"; }
int sceKernelDlsym(int, const char *symbol, void **address)
{
    const std::string s = symbol;
    void *f = s == "sceCommonDialogInitialize"           ? reinterpret_cast<void *>(common_init)
              : s == "sceWebBrowserDialogInitialize"     ? reinterpret_cast<void *>(init)
              : s == "sceWebBrowserDialogOpen"           ? reinterpret_cast<void *>(open_page)
              : s == "sceWebBrowserDialogUpdateStatus"   ? reinterpret_cast<void *>(update)
              : s == "sceWebBrowserDialogClose"          ? reinterpret_cast<void *>(close_page)
              : s == "sceWebBrowserDialogTerminate"      ? reinterpret_cast<void *>(term)
                                                         : nullptr;
    *address = missing ? nullptr : f;
    return *address ? 0 : -1;
}
}
namespace hui::ps5
{
std::uintptr_t core_dlsym(const char *, const char *) { return 0; }
}
namespace hui::sys
{
void log(const char *, ...) {}
}

int main()
{
    hui::ps5::WebDialog page;
    missing = true;
    assert(!page.open(7, "http://192.0.2.1:5/x") && !page.poll()); // no library: the caller falls back
    missing = false;
    assert(!page.open(7, "") && !page.open(7, std::string(2048, 'a')));
    open_error = static_cast<int>(0x80b8000a);
    assert(!page.open(7, "http://192.0.2.1:5/x") && !page.poll() && terms == 1 && status == 0);
    open_error = 0;
    assert(page.open(7, "http://192.0.2.1:5/x") && opened == "http://192.0.2.1:5/x");
    assert(page.poll() && !page.open(7, "http://192.0.2.1:5/y"));
    page.close();
    assert(!page.poll() && terms == 2 && status == 0);
    page.close(); // nothing up: nothing asked
    assert(page.open(7, "http://192.0.2.1:5/y"));
    status = 3; // the person closed it
    assert(!page.poll() && terms == 3);
    assert(page.open(7, "http://192.0.2.1:5/z"));
    status = 3;
    update_error = static_cast<int>(0x80b80003); // a broken dialog must not keep the controller
    assert(!page.poll() && terms == 4);
    std::puts("web dialog: parameter block, refusal, close by the app and by the person passed");
}
