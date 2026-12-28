// ps5-discord - A web page over the app, in the console's own dialog (Discord's captcha).
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// The SDK has neither stub nor header; the parameter block is what the 13.00 library checks.

#include "platform/ps5/web_dialog.hpp"

#include <cstddef>
#include <cstdint>

#include "platform/ps5/sce_module.hpp"
#include "platform/ps5/system.hpp"

namespace
{

using hui::ps5::resolve;

struct WebDialogParam
{
    std::uint64_t base_size; // the common part: 48 bytes
    std::uint8_t base_reserved[36];
    std::uint32_t magic; // from the block's own address
    std::uint64_t size;
    std::int32_t mode; // 1: full screen with the console's own controls
    std::int32_t user_id;
    const char *url;               // under 2048 bytes
    std::uint8_t unused[52];       // callback, size, position and parts: only for mode 2
    std::uint8_t reserved[204];    // the library refuses anything but zero
};
static_assert(sizeof(WebDialogParam) == 0x148 && offsetof(WebDialogParam, magic) == 0x2c &&
                  offsetof(WebDialogParam, size) == 0x30 && offsetof(WebDialogParam, mode) == 0x38 &&
                  offsetof(WebDialogParam, user_id) == 0x3c && offsetof(WebDialogParam, url) == 0x40,
              "web dialog parameter layout");

constexpr int kReady = 1, kRunning = 2; // sceCommonDialog status; 0 none, 3 finished

extern "C"
{
    int sceSysmoduleLoadModule(std::uint16_t id);
    int sceKernelLoadStartModule(const char *path, std::size_t argc, const void *argv, std::uint32_t flags,
                                 void *option, int *result);
    const char *sceKernelGetFsSandboxRandomWord();
}

// Resolved at run time, as the keyboard's (ime.cpp).
struct WebApi
{
    int (*common_init)() = nullptr;
    int (*init)() = nullptr;
    int (*open)(const WebDialogParam *) = nullptr;
    int (*update)() = nullptr;
    int (*close)() = nullptr;
    int (*term)() = nullptr;
    bool ok() const
    {
        return common_init && init && open && update && close && term;
    }
};

const WebApi &web_api()
{
    static WebApi api;
    if (api.ok())
        return api;
    constexpr std::uint16_t kWebBrowserDialogModule = 0x00ab;
    const int sys_rc = sceSysmoduleLoadModule(kWebBrowserDialogModule);
    const std::string dir = std::string("/") + sceKernelGetFsSandboxRandomWord() + "/common/lib/";
    const char *common_lib = "libSceCommonDialog.sprx", *web_lib = "libSceWebBrowserDialog.sprx";
    const int common = sceKernelLoadStartModule((dir + common_lib).c_str(), 0, nullptr, 0, nullptr, nullptr);
    const int web = sceKernelLoadStartModule((dir + web_lib).c_str(), 0, nullptr, 0, nullptr, nullptr);
    WebApi a;
    resolve(common, common_lib, "sceCommonDialogInitialize", a.common_init);
    resolve(web, web_lib, "sceWebBrowserDialogInitialize", a.init);
    resolve(web, web_lib, "sceWebBrowserDialogOpen", a.open);
    resolve(web, web_lib, "sceWebBrowserDialogUpdateStatus", a.update);
    resolve(web, web_lib, "sceWebBrowserDialogClose", a.close);
    resolve(web, web_lib, "sceWebBrowserDialogTerminate", a.term);
    hui::sys::log("[WEB] sysmodule=0x%08x common=0x%x web=0x%x ready=%d", static_cast<unsigned>(sys_rc),
                  static_cast<unsigned>(common), static_cast<unsigned>(web), a.ok());
    if (a.ok())
        api = a;
    return api;
}

} // namespace

namespace hui::ps5
{

bool WebDialog::open(int user_id, const std::string &url)
{
    if (open_ || url.empty() || url.size() >= 2048)
        return false;
    const WebApi &api = web_api();
    if (!api.ok())
        return false;
    api.common_init(); // fails harmlessly when the keyboard did it before
    WebDialogParam param{};
    param.base_size = 48;
    param.magic = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&param)) + 0xc0d1a109u;
    param.size = sizeof param;
    param.mode = 1;
    param.user_id = user_id;
    param.url = url.c_str(); // copied by the library
    const int ready = api.init();
    const int rc = ready < 0 ? ready : api.open(&param);
    sys::log("[WEB] open init=0x%08x rc=0x%08x", static_cast<unsigned>(ready), static_cast<unsigned>(rc));
    if (rc < 0)
    {
        if (ready >= 0)
            api.term();
        return false;
    }
    open_ = true;
    return true;
}

void WebDialog::close()
{
    if (open_)
        web_api().close(); // refused when it is closing already: poll() sees the end
}

bool WebDialog::poll()
{
    const int status = open_ ? web_api().update() : 0;
    if (open_ && status != kReady && status != kRunning) // an error ends it too: it holds the controller
    {
        web_api().term();
        open_ = false;
        sys::log("[WEB] closed status=0x%08x", static_cast<unsigned>(status));
    }
    return open_;
}

} // namespace hui::ps5
