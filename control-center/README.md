# Control Center menu

Part of Dcord since 0.9.0-rc.1.

Adds a **Dcord** icon and menu to the PS5's own **Control Center** (`NPXS40003`), alongside `nexHEN` and the in-game overlay. The app ships `dist/dcord-control-center.elf` and the core loads it by itself (`menu_tick` in `src/overlay.c`): about 15 seconds after the home screen has settled, and again whenever the home screen restarted. It never reloads the home screen.

- **Setting:** `control_center`, in the app's Settings under Overlay. Off takes the icon away without a restart (`/data/dcord/menu/off`).
- **Is it loaded:** the worker holds `/data/dcord/menu/worker.lock` for as long as the system UI runs.
- **Crash guard:** the loader counts every load in `/data/dcord/menu/loads.bin`, and the core clears it once the menu stayed for 30 seconds. After two loads that did not stay, the core turns the setting off.

## How it works (and how it coexists with nexHEN)

`nexHEN` adds its own PS5 Control Center entry by patching the Hermes bytecode (`.hbc`) of `NPXS40003` inside `JavaScriptBundleDecryptor::Decrypt`. Patching HBC bytecode a second time would collide on donor strings and function shapes — and HBC patching can only build static `FunctionControl` link lists.

Instead, this payload uses the other RNPS extension mechanism `nexHEN` uses for HomeUI/Library folders:
1. **Parent loader (`src/parent.cpp`)** extracts the embedded icons to `/data/dcord/menu/`, acquires the cooperative `/data/shellui-coord/pt.lock` lock, maps an RWX trampoline pool, and injects `dcord-panel-worker.elf` into `SceShellUI`.
2. **ShellUI worker (`src/worker.cpp`)** hooks `ReactNative.JavaScriptCore.Executor.JSJavaScriptExecutor::RunScript` (plus `ConsoleLog` and a one-shot `Application.Update` to call `ReloadApp("NPXS40003")` on the UI thread).
   - Uses atomic 16-byte `lock cmpxchg16b` patching (`overlay/src/core/hook.hpp`, shared with the overlay) that recognizes and chains over `nexHEN`'s 13/14-byte `mov r11, addr; jmp r11; nop` detour — and relocates >=14 bytes so `nexHEN` can also load *after* this payload without `SIGILL`.
3. **Control Center JS (`scripts/capture.js` + `scripts/panel.js`)** runs only when `BundlePath` matches `/NPXS40003/`:
   - Uses isolated `__dcord*` globals and `__dcordWrapped` JSX wrappers so `nexHEN`'s `__nexhen*` hooks remain untouched.
   - Sniffs Control Center's stock `ControlButton` component and injects `{ id: "dcord", Component: DcordControl }` into `unfilteredFunctionControls` right after `"nexhen"` (or at slot 0 if `nexHEN` is not loaded).
   - Renders the Dcord menu (home, Rooms, voice mixer, chat, Go Live, settings, leave) inside Control Center's native `getMenu` popup, using Sony's own react-native components. Falls back to a native `FunctionControl` list if the custom view fails.

## On the PS5

Logs: `/data/dcord/logs/menu-loader.log` and `/data/dcord/logs/menu-worker.log` (with the `[dcord]` lines from inside Control Center). The loader takes one load per system UI process, so a new build needs a home screen reload first.

The dock icon is a white speech bubble that shows your call state: a smiling face when you are not in a call, a microphone when you are in one, a crossed-out microphone when muted, and a crossed-out headset when deafened. A round badge at the top right shows your Discord status (Online, Idle, Do Not Disturb or Offline), and a red badge with a broadcast symbol takes its place while you stream in a call. Offline is also used for Invisible and while Dcord is not running.

Dcord hides itself in Control Center's Customize screen, so it is not saved to the console's settings. Tested on firmware 13.00 and 14.42.

## Host test

```sh
make -C control-center test
```

Build with `make -C control-center PS5_PAYLOAD_SDK="$(pwd)/.deps/ps5-payload-sdk"`. The loader sources and the kernel
shim are shared with `overlay/` and `src/platform/`.
