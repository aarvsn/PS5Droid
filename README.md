# PS5Droid

**Native Android runtime research for jailbroken PlayStation 5 consoles.**

PS5Droid is an open-source systems-research project that investigates —
step by step, with test evidence — what it would take to run Android
application components directly inside a native PS5 homebrew payload.
It is *not* a Linux boot, a VM, an emulator image, or a Waydroid port,
and it does **not** claim to run Android apps today. Every capability
this repository ships is either tested on the host, implemented against
verified console APIs but not yet console-executed, or honestly marked
not implemented / blocked.

Waydroid is used as an *architectural reference* only (see
[`docs/waydroid-analysis.md`](docs/waydroid-analysis.md)); no Waydroid
code is imported. Low-level console facts come from the open-source
[ps5-payload-sdk](https://github.com/ps5-payload-dev/sdk) ecosystem.

## Current status (v1.0.7)

| Area | Status |
|---|---|
| Portable platform layer (memory, threads, fs, IPC) | **Implemented and tested (host)** |
| Linux ABI dispatch experiment (guest fd table with Linux `O_*` flags, `fcntl`, `fsync`, readiness-based epoll/eventfd, guest pipes, mmap/brk/mremap/madvise, futex, path-stat family, guest cwd, directory streams, `flock`, `memfd_create`, `ppoll`, `FIONREAD`, writev, uname, prctl, getuid/getgid, getppid, set_tid_address, clock_nanosleep, getrandom) | **Implemented and tested (host)** |
| Compatibility matrix (80 syscalls: 57 emulated / 8 partial / 15 unsupported) | **Implemented and tested (host)** |
| Capability probes + runtime manager with structured blockers | **Implemented and tested (host)** |
| Vulkan driver support (official: [PS5_Vulkan](https://github.com/mihawk-99/PS5_Vulkan) — RADV Vulkan 1.4, ps5vk Vulkan 1.1) | **Support layer implemented and tested (host); payload link path implemented, NOT tested on console** |
| Android image manifest + SHA-256 + read-only ext4 superblock probe + build.prop parser | **Implemented and tested (host)** |
| APK inspection (binary AXML manifest parsing, STORED/fixed/dynamic-Huffman DEFLATE, ZIP entry extraction, native ABI detection, package name, app label, permissions & SDK levels) | **Implemented and tested (host)** |
| Launcher UI model + 8x8 framebuffer font + shared screen builders | **Implemented and tested (host)** |
| Native PS5 payload (`ps5droid.elf`, video-out + pad + probe/status/matrix/about screens) | **Implemented, NOT tested on console** |
| PS5 PKG packaging | **Not implemented** (ELF-payload path only) |
| Linux binary loading / bionic re-hosting (Milestone 4, real argv/envp/auxv stack layout) | **Implemented and tested (host)** |
| Binder re-hosting (Milestone 5) | **Implemented and tested (host)** |
| Audio output | **Not implemented** (explicitly reported unsupported) |
| GPU-accelerated Android graphics | **Blocked** (Android compositor side: SurfaceFlinger / hwcomposer hosting; the GPU-driver side itself is covered by the official PS5_Vulkan support) |

Build status: host build + unit tests green (gcc and clang, ASan/UBSan
clean). The PS5 target is cross-built in CI, using the official
open-source SDK.

## Vulkan driver support (v1.0.7)

PS5Droid officially supports homebrew Vulkan drivers via the open-source
[PS5_Vulkan](https://github.com/mihawk-99/PS5_Vulkan) project: Mesa's
RADV on a PS5 winsys (reports Vulkan 1.4; the project's second full run
of the pinned 1.4 CTS on console ended 1,569,390 pass / 0 fail on
2026-09-29) and the legacy `ps5vk` driver (Vulkan 1.1). The v1.0.6
blocker "no Vulkan driver for homebrew" is obsolete.

Honest classification (project rules):

* **Implemented and tested (host)** — the `android/vulkan_driver`
  support layer: driver metadata, the per-build classification (host /
  payload-without-driver / payload-with-driver), the official
  link-recipe facts, and the runtime-manager probe
  `vulkan_driver_support` (nine probes now).
* **Implemented, NOT tested on console** — the payload link path:
  `-DPS5DROID_VULKAN_ROOT=<PS5_Vulkan checkout>` links the RADV release
  archive (`libvulkan_radeon.ps5.a`) into `ps5droid.elf` through
  PS5_Vulkan's own recipe (`tools/radv-link.sh`). CI builds the payload
  without the driver, and no PS5Droid payload (with or without the
  driver) has run on a console.
* **Licensing** — PS5_Vulkan is GPL-3.0-or-later. PS5Droid imports no
  PS5_Vulkan code; the driver is linked by reference at build time only
  (see [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md)).

Live report: `./build/ps5droid-host --vulkan`. Build instructions:
[`docs/development.md`](docs/development.md), section "Building the
payload with the Vulkan driver".

## Architecture in one page

```
app/main.cpp (host CLI)          app/ps5_main.cpp (PS5 payload)
        ui/launcher + ui/bitmap_font + ui/screens (shared screen content)
   android/runtime_manager + android/image_manager (+ sha256, binder engine)
        compat/syscall_dispatch (Linux ABI experiment)
          compat/memory_compat + compat/ipc_compat + compat/fd_table
             platform/ (posix backend | ps5 backend)
```

* **platform/** — portable memory/thread/fs/display/input primitives;
  the PS5 backend uses ps5-payload-sdk facilities with hand-maintained,
  provenance-documented firmware declarations.
* **compat/** — accepts Linux x86_64 syscall numbers and executes an
  honestly classified subset (anonymous memory with `mremap`/`madvise`,
  clocks, futex wait/wake, a guest fd table with Linux `O_*` flag values,
  `fcntl`, `fsync`, `flock`, guest pipes, directory streams, `memfd_create`,
  `ppoll`, readiness-based epoll/eventfd, path stat family with a tracked
  guest cwd, writev, uname, prctl, identity syscalls, `arch_prctl` bookkeeping,
  affinity, set_tid_address/set_robust_list, clock_nanosleep, getrandom);
  everything else returns `-ENOSYS` with an explanation. The verified
  Linux→FreeBSD number mapping (e.g. mmap 9→477) is data in
  `src/compat/linux_abi.h`.
* **android/** — image handling (manifest, SHA-256, ext4 superblock
  probe, build.prop parsing; no mounting is possible on Orbis), binary AXML
  manifest inspection, the in-process Binder RPC engine, the Vulkan
  driver support layer (`vulkan_driver`: official PS5_Vulkan metadata,
  per-build classification, link-recipe facts), and the runtime manager
  whose start attempt always reports structured, reasoned blockers today.
* **ui/** — pad/keyboard-driven launcher model, a framebuffer font, and
  the shared screen builders (`ui/screens`) that turn runtime and
  matrix data into the exact lines both entry points render.

Details: [`docs/architecture.md`](docs/architecture.md).

## Host build & test

```sh
cmake -B build -G Ninja
cmake --build build
ctest --test-dir build --output-on-failure
./build/ps5droid-host            # probes + Linux ABI demo
./build/ps5droid-host --matrix   # full compatibility matrix
./build/ps5droid-host --vulkan   # official Vulkan driver support report
./build/ps5droid-host --version  # release version
```

## PS5 build (requires a jailbroken console + ps5-payload-sdk)

```sh
export PS5_PAYLOAD_SDK=/opt/ps5-payload-sdk
cmake -B build-ps5 -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE=$PS5_PAYLOAD_SDK/toolchain/prospero.cmake \
  -DPS5DROID_BUILD_PS5=ON
cmake --build build-ps5 --target ps5droid   # -> build-ps5/ps5droid.elf
```

Toolchain path note: the ps5-payload-sdk **release zip** installs the
toolchain at `<sdk>/toolchain/prospero.cmake` (that is what the snippet
above and CI use). A **source checkout** of the SDK keeps the same file
under `<sdk>/host/toolchain/prospero.cmake` — point
`CMAKE_TOOLCHAIN_FILE` there instead if you built the SDK from source.

Deploy with `prospero-deploy` over the ELF loader (port 9021). See
[`docs/development.md`](docs/development.md) for prerequisites and
console caveats. **`ps5droid.elf` is a payload, not a PKG**, and has not
been run on a console from this project yet.

## Licensing

PS5Droid is MIT-licensed (see [`LICENSE`](LICENSE)). Third-party
references and their licenses are tracked in
[`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md). The project never
bundles or downloads proprietary Sony SDKs, console keys, Google Play
Services, Widevine or proprietary codecs. See
[`CHANGELOG.md`](CHANGELOG.md) for release history.
