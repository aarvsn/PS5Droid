# PS5Droid

**Native Android runtime research for jailbroken PlayStation 5 consoles.**

PS5Droid is an open-source systems-research project that investigates —
step by step, with test evidence — what it would take to run Android
application components directly inside a native PS5 homebrew payload.
It is *not* a Linux boot, a VM, an emulator image, or a Waydroid port,
and general Android app execution remains open. The host CLI can interpret
a [limited Activity](#run-a-single-activity-on-the-host) from an APK. Every capability
this repository ships is either tested on the host, implemented against
verified console APIs but not yet console-executed, or honestly marked
not implemented / blocked.

Waydroid is used as an *architectural reference* only (see
[`docs/waydroid-analysis.md`](docs/waydroid-analysis.md)); no Waydroid
code is imported. Low-level console facts come from the open-source
[ps5-payload-sdk](https://github.com/ps5-payload-dev/sdk) ecosystem.

## Current status (v1.10.0)

| Area | Status |
|---|---|
| Portable platform layer (memory, threads, fs, IPC) | **Implemented and tested (host)** |
| Linux ABI dispatch experiment (guest fd table with Linux `O_*` flags, `fcntl`, `fsync`, readiness-based epoll/eventfd, guest pipes, mmap/brk/mremap/madvise, futex, path-stat family, guest cwd, directory streams, `flock`, `memfd_create`, `ppoll`, `FIONREAD`, writev, uname, prctl, identity syscalls, set_tid_address, clock_nanosleep, getrandom, host-backed sockets, signal-state foundations, rlimits, scheduler state, `close_range`, `getcpu`) | **Implemented and tested (host)** |
| Compatibility matrix (109 syscalls: 87 emulated / 14 partial / 8 unsupported) | **Implemented and tested (host)** |
| Capability probes + runtime manager with structured blockers | **Implemented and tested (host)** |
| Vulkan driver support (official: [PS5_Vulkan](https://github.com/mihawk-99/PS5_Vulkan) — RADV Vulkan 1.4, ps5vk Vulkan 1.1) | **Support layer implemented and tested (host); payload link path implemented, NOT tested on console** |
| ELF64 dynamic linker foundation (DT_NEEDED graph, dynsym lookup, RELA/REL/RELR, AArch64/x86_64 relocations, TLS layout, dlopen/dlsym/dlclose model) | **Implemented and tested (host)** |
| Bionic re-hosting foundation (environment block, TLS modules, fixed-region allocator, runtime symbol hooks, auxv) | **Implemented and tested (host)** |
| Android filesystem (path normalization, mount table, read-only ext4 reader, APK/native-library extraction, package metadata) | **Implemented and tested (host)** |
| Binder hardening (bounded parcels, handle table, refcounts, death notifications, service manager transactions) | **Implemented and tested (host)** |
| Graphics/audio architecture (validation Vulkan device, Android surface buffers, HWC/composition model, fences, audio format engine/null sink) | **Implemented and tested (host); no rendering or hardware audio output** |
| Android image manifest + SHA-256 + read-only ext4 superblock probe + build.prop parser | **Implemented and tested (host)** |
| APK inspection (binary AXML manifest parsing, STORED/fixed/dynamic-Huffman DEFLATE, ZIP entry extraction, native ABI detection, package name, app label, permissions & SDK levels) | **Implemented and tested (host)** |
| Launcher UI model + 8x8 framebuffer font + shared screen builders | **Implemented and tested (host)** |
| DEX 035 runtime (parser, class pool, register interpreter, exceptions, arrays, switches, fields, invokes, hard limits) | **Implemented and tested (host)** |
| Android framework model (View/TextView/Button/LinearLayout/FrameLayout/ScrollView, click dispatch, Activity lifecycle, Bundle, Intent, Log, Toast, String/StringBuilder) | **Implemented and tested (host)** |
| Resource support (binary AXML tree, `resources.arsc` resolution, launcher Activity discovery, multi-dex) | **Implemented and tested (host); layout inflation implemented, not yet covered by a test** |
| Android Activity interpreter (`--run-apk`, `--click`, `--dex`, macOS `--window`) | **Implemented and tested (host)** |
| Optional embedded Activity in the PS5 payload (`PS5DROID_APK`) | **Implemented; experimental, NOT tested on console** |
| Native PS5 payload (`ps5droid.elf`, video-out + pad + probe/status/matrix/about screens, optional Run APK) | **Implemented, NOT tested on console** |
| PS5 PKG packaging | **Not implemented** (ELF-payload path only) |
| Audio output | **Architecture + null sink implemented/tested; no hardware output** (explicitly reported) |
| GPU-accelerated Android graphics | **Validation interfaces only** (no rendering; Android compositor / SurfaceFlinger hosting remains open; the GPU-driver side is covered by the official PS5_Vulkan support) |

Build status: 173 host tests green with GCC and Clang on Linux, ASan/UBSan
clean. The PS5 cross-build was **not** run for v1.10.0 because the
ps5-payload-sdk was unavailable in the build environment; no console testing
was performed for this release.

## Vulkan driver support (v1.10.0)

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
        android/bionic_runtime + android/android_fs + android/apk_archive
        android/audio_runtime + android/graphics_runtime
        compat/syscall_dispatch (Linux ABI experiment)
          compat/memory_compat + compat/ipc_compat + compat/fd_table
          compat/net_compat + compat/elf_dynamic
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
  affinity, set_tid_address/set_robust_list, clock_nanosleep, getrandom,
  host-backed AF_UNIX/AF_INET sockets, signal-state foundations, rlimits,
  scheduler state, `close_range`, `getcpu`); everything else returns
  `-ENOSYS` with an explanation. The verified
  Linux→FreeBSD number mapping (e.g. mmap 9→477) is data in
  `src/compat/linux_abi.h`.
* **android/** — image handling (manifest, SHA-256, ext4 superblock
  probe, build.prop parsing), binary AXML manifest inspection, a read-only
  ext4 reader and Android mount/path layer, APK/native-library extraction,
  the in-process Binder engine with bounded parcels and death
  notifications, the Bionic re-hosting foundation (environment, TLS,
  allocator, symbol hooks, auxv), the ELF dynamic linker foundation,
  graphics/audio validation architecture, the Vulkan driver support layer
  (`vulkan_driver`: official PS5_Vulkan metadata, per-build
  classification, link-recipe facts), and the runtime manager whose start
  attempt always reports structured, reasoned blockers today.
* **ui/** — pad/keyboard-driven launcher model, a framebuffer font, and
  the shared screen builders (`ui/screens`) that turn runtime and
  matrix data into the exact lines both entry points render.

Details: [`docs/architecture.md`](docs/architecture.md). Next steps:
[`docs/roadmap.md`](docs/roadmap.md).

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

## Run a single Activity on the host

Build the release CLI and pass it a trusted APK.

```sh
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release -DPS5DROID_BUILD_TESTS=OFF
cmake --build build-release --target ps5droid-host
./build-release/ps5droid-host --run-apk path/to/app.apk
```

The host resolves one Activity in the binary manifest and runs its constructor
and `onCreate` from `classes.dex`. The CLI prints the title, content and
numbered actions. To select visible buttons in order, append one `--click`
per action. The host runs the APK's `onClick(View)` for each selection and
prints the resulting screen. Numbering starts at 1 and follows visible
buttons with listeners in layout order.

```sh
./build-release/ps5droid-host --run-apk path/to/app.apk --click 1 --click 2
```

On macOS, open a native AppKit window to interact with the same Activity.

```sh
./build-release/ps5droid-host --window path/to/app.apk
```

Close the window or press Escape to quit. Fields and widgets persist across
clicks in the same invocation. Launching again creates a fresh Activity.
An unsupported operation or unavailable button ends the session with exit
code 1. Invalid command syntax returns 2.

### Supported APK subset

- One DEX 035 Activity class with a default constructor, `onCreate` and
  optional `onClick`. The Activity can register itself as a button listener
  with `setOnClickListener(this)`. Separate listener classes are unsupported.
- Up to 64 instance fields holding Java integers, booleans or supported views.
  Integer addition, subtraction, multiplication, literal XOR, selected forward
  branches, equality checks and `Integer.toString(int)` are supported.
- One TextView, Button or flat LinearLayout of labels and buttons. AppKit
  presents native controls. The CLI separates vertical labels with line
  breaks and horizontal labels with spaces.
- Up to 16 registers and 256 code units per method, 32 views per session
  and 1,024 UTF-16 units per string. Backward jumps are unsupported.

Use trusted APKs only. The host lacks signature verification, full DEX
verification and process isolation. It does not start ART, inflate resources,
implement the full Android lifecycle or access PS5 hardware.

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

### Optional embedded Activity

The public [ps5-payload-sdk v0.50](https://github.com/ps5-payload-dev/sdk/releases/tag/v0.50)
cross-build supports bundling one trusted Activity. This is experimental.
The standard build omits the interpreter and the Run APK menu entry.
For the optional build, use Python 3.8 or newer and set the CMake file path
`PS5DROID_APK` to an APK you control. Use a separate build directory for
each release configuration. To return to the standard configuration,
clear the cached path with `-DPS5DROID_APK=`.

The build embeds only binary AndroidManifest.xml and classes.dex. It requires
DEX 035, a manifest up to 256 KiB and bytecode up to 8 MiB. Code and labels
from the APK become part of the ELF. Resources and native libraries are
excluded. The same Activity restrictions as the host interpreter apply.
Compiling the ELF cannot establish that an app's methods are supported.

Select **Run APK**. Up and Down move between rows, Cross activates a
button, Circle returns to the launcher and Options exits. The framebuffer
presents a flat list of 13 rows per page with a limited bitmap font.
Long labels are shortened. Unsupported glyphs appear as underscores.

Console validation remains open. Check display initialization, controller
navigation, a single action per button press, repeated entry and exit,
reconnection after a controller disconnect, and clean resource release
on physical hardware. Record the console environment and ELF digest
alongside any result. Host simulation cannot establish these properties.

## Licensing

PS5Droid is MIT-licensed (see [`LICENSE`](LICENSE)). Third-party
references and their licenses are tracked in
[`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md). The project never
bundles or downloads proprietary Sony SDKs, console keys, Google Play
Services, Widevine or proprietary codecs. See
[`CHANGELOG.md`](CHANGELOG.md) for release history.
