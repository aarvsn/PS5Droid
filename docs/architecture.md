# PS5Droid Architecture

Status: living document describing the implemented system and the planned
path toward native Android execution. Companion documents:
`platform-constraints.md` (what the PS5 allows), `waydroid-analysis.md`
(what upstream does), `development.md` (how to build/test).

## 1. Design goal and non-goals

**Goal**: a *native* Orbis homebrew payload that can eventually host
Android application components directly — no Linux boot, no VM, no
streaming, no conventional Waydroid install.

**Non-goals (explicitly)**: running a Linux kernel on the PS5, running
unmodified Android system images, Google Play / proprietary components.

## 2. Module map (implemented)

```
src/
├── version.h                 release version (single source of truth)
├── platform/                 portable platform layer
│   ├── platform.h            logging/time/memory/threads/fs API
│   ├── log.cpp               logging + backend identity
│   ├── memory.cpp            mmap-backed page allocator (shared by both ABIs)
│   ├── threads.cpp           C11-threads core + futex-like registry
│   ├── filesystem.cpp        stdio/dirent file access
│   ├── display.h/.cpp        Framebuffer + DisplayBackend + host impl
│   ├── audio.h/.cpp          AudioDevice stream interface + legacy capability probe
│   └── ps5/                  PS5-only code (compiled solely in SDK builds)
│       ├── sce_decls.h       hand-maintained firmware declarations (provenance documented)
│       ├── display_ps5.cpp   video-out + direct-memory + flip queue
│       └── input_ps5.cpp     scePad backend
├── compat/                   Linux ABI experiment (Milestone 3+)
│   ├── linux_abi.h/.cpp      syscall constants + tables + verified FreeBSD mapping
│   ├── memory_compat.cpp     Linux brk + anonymous MAP_PRIVATE mmap/mremap/madvise semantics
│   ├── fd_table.h/.cpp       guest fd table: Linux O_* flags, lowest-free fds, guest pipes,
│   │                         directory streams, memfd, flock, poll, readiness-based
│   │                         epoll, eventfd (EFD_SEMAPHORE, EFD_NONBLOCK, blocking read/write wakeup, overflow)
│   ├── syscall_dispatch.cpp  Linux syscall number -> emulated op dispatch
│   ├── bionic_loader.cpp     x86_64 ELF inspection + real argv/envp/auxv stack builder
│   ├── elf_dynamic.h/.cpp    ELF64 dynamic linker foundation (DT_NEEDED, dynsym,
│   │                         RELA/REL/RELR, AArch64/x86_64 relocations, TLS)
│   ├── net_compat.h/.cpp     host-backed guest sockets + Linux sockaddr translation
│   └── ipc_compat.cpp        SPSC ring + Binder-style block allocator
├── android/
│   ├── sha256.cpp            FIPS 180-4 (clean-room)
│   ├── image_manager.cpp     manifest + ext4 probe + AXML + ZIP/DEFLATE (dynamic Huffman) + build.prop
│   ├── android_fs.h/.cpp     path normalization, mount table, read-only ext4 reader,
│   │                         permissions and symlink-safe resolution
│   ├── apk_archive.h/.cpp    ZIP central directory, CRC-checked extraction, native libs,
│   │                         AppPackage metadata representation
│   ├── activity_host.h/.cpp  bounded DEX 035 Activity interpreter, interactive state,
│   │                         click dispatch and output formatting
│   ├── bionic_runtime.h/.cpp environment, static TLS modules, fixed-region allocator,
│   │                         runtime symbol hooks, auxv
│   ├── audio_runtime.h/.cpp  format negotiation, sample conversion, channel mapping,
│   │                         bounded staging, stream lifecycle above platform::AudioDevice
│   ├── graphics_runtime.h/.cpp Android surface buffers, Vulkan validation device,
│   │                         HWC/composition model, fences, capability reporting
│   ├── runtime_manager.cpp   capability probes + honest start attempts
│   ├── vulkan_driver.h/.cpp   official Vulkan driver support (PS5_Vulkan: metadata,
│   │                         per-build classification, link-recipe facts, self-check)
│   └── binder/
│       ├── binder_engine.h/.cpp  in-process Binder RPC engine (Milestone 5)
│       ├── parcel.h/.cpp         bounded parcel serialization/deserialization
│       └── binder_protocol.h     research notes on the real kernel protocol
├── ui/
│   ├── launcher.cpp          menu state machine (portable)
│   ├── bitmap_font.cpp       8x8 font authored in-repo + renderer
│   ├── screens.cpp           screen content builders shared by both entries
│   └── activity_screen.cpp   framebuffer rows + pad action mapping for embedded Activities
└── app/
    ├── main.cpp              host CLI: probes + ABI demo + matrix + version + Activity runner
    ├── activity_window.mm    macOS AppKit controls for --window (host only)
    └── ps5_main.cpp          PS5 payload entry (SDK builds only)
```

Build rules enforced by CMake:

* `ps5droid_core` is portable; PS5-only sources are added only when the
  ps5-payload-sdk toolchain is active (`PROSPERO`).
* The host binary (`ps5droid-host`) and tests are never built for PS5,
  and the PS5 ELF is never built without the SDK toolchain.

## 3. Layering and data flow

```
+--------------------------------------------------------------+
| app/main.cpp (host)          app/ps5_main.cpp (PS5 payload)  |
+--------------------------------------------------------------+
| ui/launcher (menu model)  |  ui/bitmap_font (rendering)      |
+---------------------------+----------------------------------+
| android/runtime_manager   |  android/image_manager           |
|  - capability probes      |   - manifest + ext4 probe        |
|  - blocker reporting      |   - AXML + ZIP + build.prop      |
|  - vulkan driver report   |   - sha256 verification          |
| android/vulkan_driver     |  android/binder (RPC engine)     |
+---------------------------+----------------------------------+
| compat/syscall_dispatch (Linux ABI experiment)                |
|   uses compat/memory_compat + platform::Futex                 |
+---------------------------------------------------------------+
| platform/ (memory, threads, fs, display, input)               |
|   posix backend (hosts/CI)   |   ps5 backend (Orbis payload)  |
+---------------------------------------------------------------+
```

The **single source tree** compiles for both backends; divergence points
are small and explicit (sce_decls.h, the two ps5 backend files, and
per-file `#ifdef PS5DROID_PLATFORM_PS5` sections in the platform core).

## 4. The Linux ABI experiment (Milestone 3, scope and honesty)

`SyscallDispatch::invoke(linux_nr, args)` accepts Linux x86_64 syscall
numbers and executes a curated subset:

* anonymous `mmap`/`munmap`/`mprotect` and `brk` over
  `compat::CompatMemory`, which in turn uses `platform::map_anonymous`
  (real OS mappings on both backends);
* `clock_gettime`, `clock_getres`, `gettimeofday`, `nanosleep`,
  `sched_yield` over platform clocks;
* `getpid`/`gettid` under the documented single-process model;
* `futex` WAIT/WAKE (private) over `platform::Futex` (registry-based,
  wake-atomicity mirrors Linux's kernel-side check-and-enqueue);
* a **guest fd table** (`compat::CompatFdTable`) with Linux `O_*` flag
  values, descriptor and status flag management via `fcntl`, `fsync` buffer
  synchronization, lowest-free fd allocation, `dup`/`dup2`/`dup3`,
  in-process guest pipes (`pipe2`), directory streams (`getdents64`),
  `memfd_create`, advisory `flock`, `poll`/`ppoll`, `FIONREAD` ioctl,
  positioned `pread64` that never moves the shared offset, eventfd counters
  honoring `EFD_SEMAPHORE`/`EFD_NONBLOCK`/blocking reads and the overflow
  ceiling, and `writev` gather output;
* **readiness-based epoll/poll**: `epoll_ctl` enforces Linux `EEXIST`/
  `ENOENT` semantics and `epoll_wait`/`poll`/`ppoll` report only entries
  whose target fd is currently ready (eventfd counters and pipes drive
  readiness); `EPOLLERR`/`EPOLLHUP` (and `POLLERR`/`POLLHUP`) are reported
  even when the caller did not request them;
* the path family `stat`/`newfstatat`/`unlinkat` (AT_FDCWD only), `access`,
  `mkdir`, `unlink`, `readlink`, `getcwd`, and `chdir` over host
  stat/stdio/symlink calls, with a tracked guest cwd for relative paths;
* `uname` and `prctl` (process/thread naming);
* user and group identity (`getuid`, `getgid`, `geteuid`, `getegid`, `getppid` returning single-process guest identity), thread id tracking (`set_tid_address`), `personality`, and `set_robust_list` registration;
* `arch_prctl` FS/GS bookkeeping (PARTIAL: no real TLS base switch) and
  single-CPU `sched_setaffinity`/`sched_getaffinity`;
* `mremap` (PARTIAL: in-place shrink and MAYMOVE grow) and `madvise`
  (`MADV_DONTNEED` zeroes anonymous private pages);
* `exit`/`wait4` under the no-child model (`wait4` returns `ECHILD`);
* high-resolution sleep (`nanosleep`, `clock_nanosleep`);
* `getrandom` (PARTIAL) from the host `/dev/urandom`;
* host-backed sockets (`socket`, `socketpair`, `bind`, `connect`, `listen`,
  `accept`/`accept4`, `sendto`, `recvfrom`, `sendmsg`, `recvmsg`,
  `shutdown`, `getsockname`, `getpeername`, `getsockopt`, `setsockopt`)
  with Linux sockaddr/error translation;
* signal-state foundations (`rt_sigaction`, `rt_sigprocmask`,
  `rt_sigpending`, `kill`, `tgkill`, `sigaltstack`) recorded per context
  but never delivered;
* rlimits (`getrlimit`, `setrlimit`, `prlimit64`), scheduler
  state/priority bounds, `getcpu`, and `close_range`;
* `write` to the process streams (fd 1/2);
* `exit_group` flags the context.

Everything else returns `-ENOSYS` with a *stable, explanatory note*
sourced from the syscall table. The matrix (87 emulated / 14 partial /
8 unsupported = 109 tracked at the v1.0.9 release) is data, not prose:
`ps5droid-host --matrix` prints it, tests pin the counts, and the
release documents repeat them.

**Scope limitation (important)**: pointer arguments are host pointers.
This experiment demonstrates *ABI translation*, not address-space
isolation or multi-process hosting. Lifting that limitation is future
work and gated on process-model research.

## 5. Runtime manager and honesty model

`android::RuntimeManager` is the only component allowed to describe
overall system status:

* `probe()` runs nine real, in-process capability probes (page size,
  map/unmap, protect, threads, futex, filesystem, IPC ring, ABI mmap,
  and the Vulkan-driver support self-check) and reports each result.
  Every "[OK]" corresponds to executed code. The ninth probe verifies
  the `android/vulkan_driver` support layer and reports the honest
  per-build driver classification (official driver family: PS5_Vulkan).
* `attempt_start()` performs an Android-environment start attempt. It
  **always** ends in `kBlocked` today, with structured blockers:
  `process_model`, `binder`, `filesystem_layout`, `graphics_compositor`,
  `bionic_runtime`. The `graphics_compositor` blocker is the v1.0.7
  split of the old `graphics_services`: the GPU-driver half is resolved
  by the officially supported PS5_Vulkan driver; the Android compositor
  half remains open. The state machine cannot reach `kRunning` —
  asserted by tests (`phase_is_never_running`).

### Vulkan driver support (v1.0.7)

`android/vulkan_driver` is the official support layer for the
homebrew Vulkan driver family of
[PS5_Vulkan](https://github.com/mihawk-99/PS5_Vulkan) (RADV primary,
Vulkan 1.4; ps5vk legacy, Vulkan 1.1; GPL-3.0-or-later). It classifies
the current build honestly (host backend / payload without driver /
payload with driver), pins the driver metadata and the official
link-recipe facts, and reports one line for the status screen. The
payload link path applies PS5_Vulkan's own `tools/radv-link.sh`
recipe via `tools/ps5/emit-radv-link-options.sh` (CMake option
`PS5DROID_VULKAN_ROOT`); nothing is vendored and no PS5Droid payload
has run on a console, with or without the driver.

## 6. PS5 payload path

`ps5_main.cpp` hides the splash screen, initializes 1920x1080
double-buffered video-out (direct memory, vsync flips via event queue)
and the pad, then drives the launcher: every menu action has a real
screen (probes, status with structured blockers, paged Linux ABI matrix
via L1/R1, about), with all content built by the portable `ui/screens`
module and pinned by host tests. With `PS5DROID_APK`, the launcher also
exposes a pad-driven Run APK screen built from one embedded Activity.
It exits cleanly releasing direct memory. The firmware declarations it
needs are hand-maintained in `sce_decls.h` with provenance notes
(verified against ps5-payload-sdk stub symbols and the SDL port's
working usage).

Status: **implemented, not executed on a console** — this is stated in
the header, README and every status table. The build path exists and is
documented in `development.md`; CI cross-builds the ELF on every push.

## 7. What replaces what (Waydroid mapping)

| Waydroid component | PS5Droid equivalent |
|---|---|
| LXC container manager | none — single-process emulation context |
| loop-mounted ext4 rootfs | read-only image inspection (ext4 probe) + build.prop parser |
| binder/binderfs | in-process Binder RPC engine (Milestone 5) + SPSC ring + block allocator |
| Wayland hwcomposer HAL | direct video-out + bitmap-font UI |
| PulseAudio audio HAL | nothing yet (explicitly unsupported) |
| D-Bus/systemd orchestration | RuntimeManager state machine |
| OTA images + sha256 | ImageManifest + Sha256 (reimplemented) |
| waydroid.prop | ImageManifest properties / BuildProp |

## 8. Roadmap (from the milestone plan)

1. **M1 done** — host foundation, tests, CI, PS5 build path (ELF-only).
2. **M2 next** — run the same probes on a real console via elfldr and
   fill the [ASSUMPTION] items in `platform-constraints.md`.
3. **M3 done at host level (v1.0.8)** — anonymous-memory subset with
   `mremap`/`madvise`, guest fd table with Linux flag semantics, `fcntl`,
   `fsync`, `flock`, guest pipes (`pipe2`), directory streams
   (`getdents64`), `memfd_create`, `poll`/`ppoll`, readiness-based
   epoll/eventfd, `uname`, `prctl`, identity and affinity calls, thread
   tracking (`set_tid_address`/`set_robust_list`), `clock_nanosleep`, the
   path-stat family plus `chdir`, host-backed sockets, signal-state
   foundations, rlimits, scheduler state, `close_range` and `getcpu`
   demonstrated end-to-end on host; remaining: asynchronous signal
   delivery, process creation and a kqueue-backed poll implementation on
   Orbis.
4. **M4 foundation (v1.0.8)** — bionic ELF inspection + real
   argv/envp/auxv initial-stack construction (AT_PHDR derived from
   PT_LOAD) plus a tested ELF64 dynamic linker foundation (dependency
   graph, dynsym lookup, RELA/REL/RELR relocations, TLS layout,
   dlopen/dlsym/dlclose model); symbol versioning, namespaces and ifunc
   execution remain open.
5. **M5 hardened (v1.0.8)** — in-process Binder RPC engine with bounded
   parcels, handle/refcount lifecycle, death notifications and
   servicemanager transactions, tested on host; still not wire-compatible
   with the kernel protocol and never claiming to be.
6. **M6 filesystem foundation (v1.0.8)** — APK structure probing plus a
   read-only ext4 reader, Android mount/path abstraction, CRC-checked APK
   and native-library extraction, and an `AppPackage` metadata
   representation; launch research still waits on M4/M5 runtime evidence.
7. **M7 done at support level (v1.0.7)** — official Vulkan driver support
   via PS5_Vulkan: support layer with driver metadata and per-build
   classification (host-tested), runtime-manager probe integration, and
   a payload link path through the official `tools/radv-link.sh` recipe
   (implemented, not exercised end-to-end; console run pending).
8. **M8 runtime infrastructure (v1.0.8)** — Linux ABI expansion (sockets,
   signal-state foundations, rlimits/scheduler, `close_range`), ELF
   dynamic linker foundation, Bionic runtime foundation, Android
   filesystem/ext4/APK layer, hardened Binder, and graphics/audio
   validation architecture. All host-tested; no console execution and no
   hardware rendering/audio claims. Details:
   [`elf-loader.md`](elf-loader.md), [`bionic-runtime.md`](bionic-runtime.md),
   [`filesystem.md`](filesystem.md), [`binder.md`](binder.md),
   [`graphics-audio.md`](graphics-audio.md).
10. **M10 DEX runtime and framework model (v1.10.0)** — `android/dex_runtime`
    parses DEX 035 images and interprets a documented instruction subset with
    typed registers, Java exceptions and hard limits; `android/framework`
    models views, containers, click dispatch, the Activity lifecycle, Bundle,
    Intent, resources, Log and Toast; `android/res_table` parses binary XML and
    `resources.arsc`; `android/activity_host` wires them into a single
    `run_activity_bundle()` entry point. See `docs/dex-runtime.md`.
9. **M9 Activity execution (v1.0.9)** — host-side DEX 035 Activity
   interpreter with interactive `onClick` handling, native AppKit
   controls on macOS, and an optional embedded Activity plus pad-driven
   framebuffer screen in the PS5 payload. Host-tested; the console path
   is experimental and has not been executed on hardware.
