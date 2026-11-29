# Roadmap

## Current status

The app, core, overlay and capture helper ship together as one release.

Text chat, calls, Go Live, notifications and signed updates work. Calls can use USB or
Bluetooth headsets, or TV / Controller through the overlay while a game runs. Calls start
muted and the mute matches the console's. Go Live uses the console's encoder.

Firmware 13.00 is tested. 13.60 works in parts, from contributor reports; the overlay
doesn't load there yet.

Release history: [CHANGELOG.md](CHANGELOG.md).

## Next release: voice, overlay and Go Live

### Delivered

- Integrated overlay with call controls, settings, Chat, Mentions and a keyboard.
- TV / Controller voice through SceShellUI, with app/relay microphone handover.
- USB headset and DAC support, Bluetooth headsets, and separate Input/Output picks.
- Automatic device selection, microphone gain and sensitivity, and game-audio mixing.
- Two-way console mute sync, muted call starts and console unmute after leaving.
- Hardware-encoder Go Live with bitrate choices, packet retransmission and recovery.
- Login log privacy and bounded overlay logs.

### Remaining acceptance

These are release checks, not a claim that every device and game has passed.

- Hold a two-way call with at least three people for 30 minutes. Join and leave cleanly.
- Play for an hour in a call. Check app/game handover, mute from both ends,
  relay reconnect, headset unplug/reconnect and separate Input/Output choices.
- Stream for 30 minutes. Stop and start repeatedly without a reboot.
  Check game launches, display changes, supported quality profiles and A/V sync.
- Check network loss and recovery. Report clearly when a stream must be restarted.
- Verify capture cleanup, including encoder STOP results and failed-helper recovery.
- Run a two-hour session without a crash, growing memory use or lost gateway session.
- Check unread/mention state against the official client after a long session.
- Package from a fresh build with the core, overlay, helper, firmware and licenses.
- Update between signed release packages, then roll back on a console.

## Beta hardening

- Set memory and frame-time budgets at 1080p and 4K.
- Test repeated network loss, failed sign-in and the browser captcha fallback.
- Improve failure messages and keep install, audio and recovery guides current.
- Review logs for private data and verify log rotation during long sessions.
- Maintain a firmware, headset, adapter and game compatibility matrix.
- Require a week of daily tester use without crashes or data loss.
- Verify updates between betas from inside the app.

## Future features

- Push to talk and per-user call volume.
- Uploads and threads.
- Finish text-size and accessibility work across all screens.
- Broader firmware support after component checks and console validation.

Scope and acceptance criteria should be agreed before assigning a release version.

## Parked features

The code stays in the repo, switched off at the marked `parked:` spots.

- **Remote Play Go Live**: replaced by the console encoder. Bring back only with a clear
  benefit, safe controller handling and repeated start/stop tests.
- **USB controller audio**: replaced by TV / Controller, which needs no controller takeover.
  Bring back only with full input forwarding (Create, motion, touch) and reliable handback.
- **Game ducking on controller headphones**: system calls found but not working yet
  (branch `lab/shellui-audio-scan`).

## Stable 1.0 exit criteria

- Text and voice work reliably in daily use, including while a game is running.
- Supported firmware and devices have reproducible test evidence.
- Install, updates, rollback and failure recovery are documented and tested.
- The core API is stable, and incompatible app/core pairs fail with a clear message.
- No known blocking crash, data-loss or sign-in privacy issue remains.

## Release policy

The project follows [Semantic Versioning](https://semver.org).
Before 1.0, a minor release marks a coherent capability milestone.
Patch releases contain fixes and small improvements. After 1.0, incompatible
user-facing changes require a major version.

Channels use `vX.Y.Z-alpha.N`, `-beta.N`, `-rc.N`, then `vX.Y.Z`.
Alpha may be incomplete. Beta has its planned scope and is under soak testing.
A release candidate has no known blockers. A release meets its exit criteria.
Development builds identify themselves as `X.Y.Z-dev+g<commit>`.

The core reports an integer `api_version` through `GET /api/state`.
Increase it for incompatible API changes. The app checks its supported range.

Work branches start from `develop`. Tested work goes to `main`; release branches
are cut from `main`. Tags identify the release commit. Each release includes
the app archive, signed `update.txt` and `update.sig`, and `SHA256SUMS`.
Release notes come from the changelog. The app archive bundles its payloads
and required license files.

Track bugs and planned work in [GitHub issues](https://github.com/abhi245y/ps5-discord/issues).
