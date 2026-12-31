# PS5 Platform Constraints

Status: research document. Every claim below is labeled:

* **[VERIFIED-SOURCE]** — read directly from primary sources available to
  this project (ps5-payload-sdk / elfldr / SDL-port source trees, cloned
  2026-10-18; file paths cited).
* **[VERIFIED-TEST]** — exercised by a test in this repository on the host
  backend (see `tests/`); on-console equivalence still requires a console
  run.
* **[ASSUMPTION]** — plausible, unverified; must be probed before relying
  on it. These feed Milestone 2 probe work.

Target: a jailbroken PlayStation 5 running native homebrew payloads, as
enabled by the open-source tooling described below. PS5Droid does not use,
download or redistribute any proprietary Sony SDK.

## 1. CPU and kernel

* **[VERIFIED-SOURCE]** The PS5 runs Orbis OS on an x86_64 AMD CPU. The
  ps5-payload-sdk CMake toolchain (`sdk/host/toolchain/prospero.cmake`)
  sets `CMAKE_SYSTEM_PROCESSOR x86_64`, `CMAKE_SYSTEM_NAME FreeBSD`,
  `CMAKE_SYSTEM_VERSION 9` — i.e. a FreeBSD 9-lineage kernel ("prospero"
  is the PS5's internal codename).
* **[VERIFIED-SOURCE]** The SDK requires host clang-18/lld-18 and produces
  standard ELF x86_64 executables; position-independent executables only
  (`CMAKE_POSITION_INDEPENDENT_CODE ON`, shared libs off by default).
* **[ASSUMPTION]** 8-core Zen 2 CPU; exact exposed core count for payloads
  should be probed at runtime (planned probe).

## 2. Executable format, loading and packaging

* **[VERIFIED-SOURCE]** Homebrew payloads are plain ELF binaries pushed
  over TCP. `ps5-payload-elfldr` (`elfldr/README.md`) accepts ELFs on
  port 9021, bootstraps itself via the ptrace syscall into the
  `SceRedisServer` process of a console already jailbroken by an ELF
  loader exploit (BD-J payload loader or a webkit-based kernel exploit),
  and spawns each payload as its own process.
* **[VERIFIED-SOURCE]** Firmware entry points are declared by hand in
  payloads; the SDK ships symbol stubs (`sdk/sce_stubs/*.c`) generated
  from decrypted modules, and the `install_app` sample demonstrates
  fake-signed SELF creation (`make_fself.py`) plus app installation via
  `SceAppInstUtil` with a FAKE title id. This is the ecosystem path for
  installed apps; PS5Droid currently targets the simpler ELF-payload path
  and produces **no PKG**.
* **[VERIFIED-SOURCE]** The SDK's `crt/` provides `_start`, a dynamic
  loader for payload-local shared objects (`rtld*.c`), and an
  `__crt_syscall` entry for direct syscalls (`crt/syscall.h`).
* **[ASSUMPTION]** which exploit/loader pairs support which firmware
  versions changes over time; verify against the loader projects when
  planning console testing.

## 3. Syscall ABI — the central constraint

**[VERIFIED-SOURCE]** `sdk/crt/syscall.h` lists the Orbis syscall numbers
the SDK relies on; they are FreeBSD-amd64 numbers, NOT Linux numbers:

| Operation | Linux x86_64 | Orbis (FreeBSD) | Note |
|---|---|---|---|
| read | 0 | 3 | verified both sides |
| write | 1 | 4 | verified both sides |
| open | 2 | 5 | verified both sides |
| close | 3 | 6 | verified both sides |
| getpid | 39 | 20 | verified both sides |
| access | 21 | 33 | verified (sdk) |
| munmap | 11 | 73 | verified both sides |
| mprotect | 10 | 74 | verified both sides |
| stat | 4 | 188 | verified (sdk) |
| mmap | 9 | 477 | verified both sides |
| lseek | 8 | 478 | verified (sdk) |
| sysctl | — | 202 | Orbis-only entry in SDK |
| mdbg_call / sprx_dlsym / sprx_load / sprx_unload | — | 573/591/594/595 | Orbis payload-loader services |

Consequences (all encoded in `src/compat/linux_abi.h` and tested in
`tests/test_compat_matrix.cpp`):

1. Linux x86_64 binaries cannot run directly: raw `syscall` instructions
   carry different numbers and different argument conventions.
2. A compat layer must translate numbers, validate flags (Linux
   `MAP_ANONYMOUS`/`MAP_PRIVATE` constants), and emulate missing
   functionality.
3. Only the table above is *verified* for Orbis. PS5Droid's translation
   table deliberately maps nothing else; `freebsd_mapping()` returns null
   for unverified numbers (enforced by test).

## 4. Memory

* **[VERIFIED-SOURCE]** mmap/munmap/mprotect exist in the SDK libc
  (`sdk/libc/mman.c` implements mmap over syscall 477 with standard
  POSIX semantics; the raw `syscall` instruction is used from userland).
* **[VERIFIED-SOURCE]** GPU-visible "direct memory" is allocated through
  dedicated calls. The SDL port demonstrates the full flow:
  `sceKernelAllocateMainDirectMemory(size, 0x20000, 3, &phys)` then
  `sceKernelMapDirectMemory(&vaddr, size, 0x33, 0, phys, 0x20000)`
  (`sdl-ps5/src/video/ps5/SDL_ps5video.c`), with
  `sceKernelReleaseDirectMemory` to free.
* **[VERIFIED-TEST]** `platform::map_anonymous`/`unmap`/
  `protect_memory` work on the host backend (zero-filled pages, R/W
  protection transitions). The same code paths compile for the PS5
  backend; console verification is pending.
* **[ASSUMPTION]** `sysconf(_SC_PAGESIZE)` works on Orbis; the platform
  layer falls back to 4096 and the `page_size` probe reports reality.
* **[ASSUMPTION]** PROT_EXEC allocations for JIT (ART requires one) are a
  dedicated research topic; current compat code never requests exec pages
  and documents that restriction (`memory_compat.cpp`).

## 5. Threads, synchronization, signals

* **[VERIFIED-SOURCE]** The SDK libc ships C11 threads
  (`sdk/libc/thrd.c`, `mtx.c`, `cnd.c`, `tss.c`). PS5Droid's portable
  Thread/Mutex/CondVar build on `<threads.h>` for both backends.
* **[VERIFIED-SOURCE]** FreeBSD umtx infrastructure headers exist in the
  SDK (`include/freebsd/sys/umtx.h`, `thr.h`); a `_umtx_op`-backed futex
  is a candidate optimization, not yet wired (the syscall number is NOT
  in the verified set).
* **[VERIFIED-TEST]** Threads, mutex/condvar, and a futex-like
  wait/wake registry work on host (`tests/test_platform_threads.cpp`).
* **[VERIFIED-TEST]** The v1.0.8 compat layer implements signal-state
  foundations on host: `rt_sigaction` dispositions (with SIGKILL/SIGSTOP
  validation), `rt_sigprocmask` masks, `rt_sigpending`, `kill`/`tgkill`
  pending recording, and `sigaltstack` validation. No asynchronous signal
  delivery exists (no signal frame), so `rt_sigreturn`,
  `rt_sigtimedwait` and `rt_sigqueueinfo` still return `-ENOSYS`.
  bionic's signal-heavy paths remain a known risk on Orbis.

## 6. Linux ABI compatibility matrix (v1.0.9, unchanged in v1.10.0)

Authoritative live output: `./build/ps5droid-host --matrix`. Summary of
the 109 tracked syscalls:

* **EMULATED (87)** — real in-process behavior, unit tested:
  * memory and process: `mmap`, `brk`, `madvise`, `sched_yield`,
    `sched_setaffinity`, `sched_getaffinity`, `set_tid_address`,
    `set_robust_list`, `personality`, `uname`, `prctl`, `getpid`,
    `gettid`, `getuid`, `getgid`, `geteuid`, `getegid`, `getppid`,
    `exit`, `exit_group`, `wait4`;
  * clocks and limits: `clock_gettime`, `clock_getres`, `gettimeofday`,
    `nanosleep`, `clock_nanosleep`, `getrandom` (partial), `getrlimit`,
    `setrlimit`, `prlimit64`, `getcpu`;
  * scheduler state: `sched_getscheduler`, `sched_setscheduler`,
    `sched_getparam`, `sched_setparam`, `sched_get_priority_max`,
    `sched_get_priority_min`;
  * guest fd table: `read`, `write`, `writev`, `open`, `openat`, `close`,
    `lseek`, `pread64`, `fstat`, `dup`, `dup2`, `dup3`, `pipe2`, `fcntl`,
    `fsync`, `flock`, `getdents64`, `memfd_create`, `ioctl` (partial),
    `epoll_create`, `epoll_create1`, `epoll_ctl`, `epoll_wait`,
    `eventfd`, `eventfd2`, `poll`, `ppoll` (partial), `close_range`;
  * path family: `stat`, `newfstatat`, `access`, `readlink`, `mkdir`,
    `unlink`, `unlinkat`, `getcwd`, `chdir`;
  * sockets (host-backed, Linux sockaddr layouts): `socket`, `socketpair`,
    `bind`, `connect`, `listen`, `accept`, `accept4`, `sendto`,
    `recvfrom`, `sendmsg`, `recvmsg`, `shutdown`, `getsockname`,
    `getpeername`, `setsockopt`, `getsockopt`;
  * signal-state foundations (PARTIAL, recorded but not delivered):
    `rt_sigaction`, `rt_sigprocmask`, `rt_sigpending`, `kill`, `tgkill`,
    `sigaltstack`.

* **PARTIAL (14)** — implemented with documented restrictions:
  `munmap` (whole mappings only), `mprotect` (R/W only; PROT_EXEC not
  granted), `mremap` (in-place shrink and `MREMAP_MAYMOVE` grow only),
  `futex` (WAIT/WAKE + PRIVATE only), `getrandom` (host `/dev/urandom`;
  pool distinction not modeled), `arch_prctl` (FS/GS values recorded; no
  real TLS base switch), `ioctl` (`FIONREAD`/`FIONBIO` on supported
  descriptors; `TIOCGWINSZ` remains ENOTTY), `ppoll` (readiness only; no
  signal mask semantics), and the six signal-state entries above (no
  asynchronous delivery).

* **UNSUPPORTED (8)** — return `-ENOSYS` with an explanatory note:
  `rt_sigreturn`, `rt_sigtimedwait`, `rt_sigqueueinfo`, `clone`, `fork`,
  `vfork`, `execve`, `inotify_init1`. The hard process-creation blockers
  remain `clone/fork/vfork/execve`; signal delivery needs a frame and
  asynchronous context that the single-process model does not have.

`getpid` returns the emulation-context id and `gettid` the platform
thread id — single-process model, documented in
`src/compat/syscall_dispatch.h`. The counts are pinned by
`tests/test_compat_matrix.cpp` (`matrix_counts_match_v1_0_8_release`)
so docs and code cannot drift silently.

Socket note: `socket`/`bind`/`connect`/`listen`/`accept`/`sendto`/
`recvfrom`/`sendmsg`/`recvmsg`/`shutdown`/`getsockname`/`getpeername`/
`setsockopt`/`getsockopt` execute on real host sockets behind guest
descriptors, with Linux↔host sockaddr translation and Linux error
codes. `sendmsg`/`recvmsg` reject ancillary (`SCM_*`) data with
`EOPNOTSUPP` instead of silently dropping it. This is host socket
emulation, not Orbis networking validation.

Signal note: dispositions, blocked masks, pending sets and alternate
stacks are validated and recorded per emulation context; `kill`/`tgkill`
record pending signals but never deliver them. `rt_sigreturn`,
`rt_sigtimedwait` and `rt_sigqueueinfo` remain unsupported.

## 7. Filesystem

* **[VERIFIED-SOURCE]** Full BSD VFS syscalls exist (SDK libc implements
  open/stat/opendir via wrappers; `list_files`, `mntinfo` samples). The
  SDK even bundles a **UFS library** (`sdk/libufs/`) matching the
  console's internal disk format.
* **[VERIFIED-TEST]** read/write/exists/remove/mkdir/list_dir work on
  host; identical stdio/dirent code compiles for PS5.
* **[ASSUMPTION]** writable paths for payloads (e.g. `/data`,
  `/user/homebrew` per the toolchain's `CMAKE_INSTALL_PREFIX`) need a
  console probe before image storage design.
* **[VERIFIED-TEST]** v1.0.8 adds a read-only ext4 reader
  (`android/android_fs.cpp`: extents, indirect maps, 64-bit groups,
  directories, symlinks), safe guest-path/mount resolution, permission
  checks and CRC-checked APK/native-library extraction
  (`android/apk_archive.cpp`).
* **Constraint**: no loop devices, no FUSE, no ext4 driver → Android
  ext4 images are read through the in-process reader (plus the existing
  superblock probe in `image_manager.cpp`), not kernel-mounted.

## 8. IPC and networking

* **[VERIFIED-SOURCE]** Event queues are FreeBSD kqueue objects:
  `sceKernelCreateEqueue` returns `struct kevent*` and
  `sceKernelWaitEqueue` waits on it (SDL port usage; `sys/event.h` in SDK
  headers). This is the natural epoll replacement for any event loop.
* **[VERIFIED-SOURCE]** BSD sockets + `libSceNet`/`libSceNetCtl` stubs
  exist; `http2_get` sample performs real networking.
* **[VERIFIED-TEST]** SPSC ring + block allocator (Binder-style
  transaction buffers) work cross-thread on host
  (`tests/test_ipc_ring.cpp`).
* **[VERIFIED-TEST]** Host-backed Linux socket emulation (AF_UNIX/
  AF_INET/AF_INET6, sockaddr translation, sendmsg/recvmsg, options) and
  the in-process Binder engine with bounded parcels and death
  notifications are tested on host (`test_compat_net.cpp`,
  `test_binder_extended.cpp`).
* **Constraint**: no binder/binderfs, no shared `/dev` IPC devices; any
  Android IPC must be re-hosted in-process.

## 9. Graphics, input, audio

* **[VERIFIED-SOURCE]** Video-out flow (all used by the SDL port):
  `sceVideoOutOpen(0xff,0,0,NULL)` → allocate/map direct memory →
  `sceVideoOutSetBufferAttribute2` with pixel format
  `0x8000000022000000` (A8R8G8B8 sRGB) → `sceVideoOutRegisterBuffers2` →
  flip events on an equeue → `sceVideoOutSubmitFlip` (vsync) →
  `sceKernelWaitEqueue`. PS5Droid's `ps5/display_ps5.cpp` implements
  exactly this flow; status: **implemented, never executed on console**.
* **[VERIFIED-SOURCE]** Pad: `scePadInit/Open/ReadState/Close` with the
  DualSense button bitmask and `ScePadData` layout as used by the SDL
  port (`sdl-ps5/src/joystick/ps5/SDL_ps5joystick.{h,c}`); PS5Droid's
  `ps5/input_ps5.cpp` mirrors it. Same status caveat.
* **[VERIFIED-SOURCE]** Proprietary graphics APIs exist as stubs
  (`libSceGnmDriver`, `libSceAgc`, `libSceGnmDriverForNeoMode`), and
  Khronos EGL/GLES2 headers are bundled in the SDK; an SDL2 port (zlib)
  exists.
* **[VERIFIED-SOURCE]** A homebrew Vulkan driver exists and is
  PS5Droid's officially supported driver family since v1.0.7 (unchanged in v1.0.9):
  [PS5_Vulkan](https://github.com/mihawk-99/PS5_Vulkan)
  (GPL-3.0-or-later) builds Mesa's RADV from its PS5_Mesa fork
  (Mesa 26.2.0, `-Dradv-winsys=ps5`) reporting **Vulkan 1.4**; the
  project's second full run of the pinned 1.4 CTS on the console
  (2026-09-29) ended 1,569,390 pass / 0 fail (1,350,306 not
  supported), and vkQuake / RetroArch ship on it. The first driver,
  `ps5vk`, reports Vulkan 1.1. Titles link the RADV release archive
  (`.deps/native/radv-release/lib/libvulkan_radeon.ps5.a`) whole,
  through the project's own recipe (`tools/radv-link.sh`), together
  with its PS5_PayloadSDK fork's platform layer
  (`target/lib/libps5platform.a`). PS5Droid integrates this by
  reference only (no code imported into the MIT tree): payload
  builds link the archive through the official recipe on request
  (`PS5DROID_VULKAN_ROOT`, see `docs/development.md`). PS5Droid's
  payload+driver link has NOT been exercised on a console; and the
  Android compositor side (SurfaceFlinger / hwcomposer) remains
  open regardless of the driver (see the `graphics_compositor`
  blocker in `src/android/runtime_manager.cpp`).
* **[VERIFIED-SOURCE]** `libSceAudioOut` stub symbols exist. v1.0.8 adds
  a stream-oriented `platform::AudioDevice` interface, format
  negotiation/sample conversion/channel mapping and a host null sink
  (`android/audio_runtime.cpp`); no hardware audio output exists, and the
  PS5 `libSceAudioOut` backend is not implemented.
* **[VERIFIED-TEST]** Graphics validation architecture
  (`android/graphics_runtime.cpp`): capability reporting, Android surface
  buffer queue, Vulkan validation device, HWC/composition model and
  fences. It does not render or claim HWC/SurfaceFlinger hardware.
* **[VERIFIED-SOURCE]** `sceSystemServiceHideSplashScreen` and
  `sceKernelSendNotificationRequest` are used by SDK samples.

## 10. Firmware, jailbreak and privilege model

* **[VERIFIED-SOURCE]** Payloads require a console already running an
  exploit-based ELF loader (see `elfldr/README.md`); the loader
  ptrace-bootstraps into `SceRedisServer` and survives rest mode.
* **[VERIFIED-SOURCE]** The SDK exposes exploit-provided kernel read/write
  helpers (`include/ps5/kernel.h`: `kernel_copyin/copyout`, proc/ucred
  offsets) — evidence that *some* consoles grant kernel access, but
  PS5Droid deliberately depends only on plain userland facilities.
* **[ASSUMPTION]** Capability ceilings (which syscalls/privileges a
  payload process retains, e.g. for raw socket or process inspection)
  must be probed on console; `sdk/samples/test_privileges` exists as a
  reference tool.

## 11. Implications for running Android (Milestones 4-6 outlook)

1. bionic binaries: v1.0.8 has an ELF64 dynamic-linker foundation
   (dependency graph, symbol lookup, RELA/REL/RELR, AArch64/x86_64
   relocations, static TLS) and a Bionic runtime foundation (environment,
   TLS, allocator, auxv) tested on host. Symbol versioning, linker
   namespaces, ifunc execution and host-register TLS switching remain
   open.
2. ART: needs JIT (exec pages), futex, robust threads, and a full fd
   table — futex/fd-table work exists, but JIT/executable mappings,
   asynchronous signals and process creation remain open; see
   `docs/architecture.md`.
3. Binder, servicemanager, SurfaceFlinger: absent kernel driver and
   compositor; the in-process Binder engine (bounded parcels, refcounts,
   death notifications) and graphics/HWC validation model are host
   foundations, not kernel/compositor re-hosting
   (`src/android/binder/binder_protocol.h`,
   `src/android/graphics_runtime.cpp`).

None of this means "impossible" — it means each item is a concrete,
testable work item, and nothing in this repository claims Android
applications run today.
