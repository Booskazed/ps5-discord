# DAVE dependency build

Discord voice needs DAVE end-to-end encryption. Run `make dave` from the
repository root after `make deps`. The script builds OpenSSL, mlspp and libdave
for PS5 and host under `.deps/dave/install/{ps5,host}`.

Without those libraries, core builds use a no-DAVE stub and voice joins fail
with close code 4017. Host checks can run with that stub. Release builds require
the real PS5 library, at the commit `build.sh` names: run `make dave` again after an update.

## Pinned inputs

`build.sh` checks these archive hashes and source pins:

- OpenSSL 3.6.5: SHA-256
  `a2157c2830efdec3788939b00c9b0638306d3f0bbb76dc4832ee503bb397df98`.
- nlohmann/json 3.11.3: SHA-256
  `d6c65aca6b1ed68e7a182f4757257b107ae403032760ed6ef121c9d55e81757d`.
- mlspp commit `1cc50a124a3bc4e143a787ec934280dc70c1034d`.
- libdave `v1.2.2/cpp`, commit `6396c90aedbb9a6ee117ea9ce1ce9832af6a3375`.

The script is the source of truth for URLs, pins and build flags.

## Toolchain and output

The script installs the root `tools/llvm-config` shim into its output `bin/`.
The SDK wrappers use it to locate LLVM. CMake installs libraries in `lib/`,
including on systems that normally use `lib64/`.

Required Perl modules are checked before building:
FindBin, IPC::Cmd, Digest::SHA, File::Compare, File::Copy, Test::More,
Pod::Html and Time::Piece. Install missing build prerequisites on the build host.

Link through `prospero-clang++`. The core uses a linker group containing
`libdave.a`, `libmlspp.a`, `libmls_ds.a`, `libhpke.a`,
`libtls_syntax.a`, `libbytes.a` and `libcrypto.a`.
The PS5 also needs libc++, libc++abi and unwind. libssl is not needed by this link.
Headers are under each target's `include/`; `dave/dave.h` has a C API.

## Probes and validation

`build.sh` builds `probe/dave_probe.c` for each selected target.
Keep that source: it is a dependency of `make dave`.
The probe checks linking and session setup. It does not replace a live encrypted
call test. Root `make test` adds the DAVE session test when host libdave is installed.

A host probe observed `GetPersistedKeyPair: Generic failure` followed by transient
key fallback when persistent keys were disabled. A bogus external sender triggered
an MLS failure callback rather than a crash. These are probe observations,
not release acceptance.
