# Changelog

All notable changes to PS5Droid are documented here. The project follows
its honesty policy (docs/development.md, section 6): nothing in these
notes claims console execution that has not happened.

## [1.10.0] - 2026-12-31

Host-validated release. No PS5 hardware testing was performed and no PS5
cross-build was possible in this environment (ps5-payload-sdk is not
installed); see the evidence table below.

### DEX runtime (new)
* `src/android/dex_runtime.{h,cpp}`: bounds-checked DEX 035 parser (header,
  Adler-32 checksum, string/type/proto/field/method/class tables, class data,
  code items, try/catch handlers), a class pool that resolves inherited
  methods, and a register-based interpreter.
* Implemented instruction groups: moves, constants (including
  `const-string`, `const-string/jumbo`), returns, `move-result*`,
  `move-exception`, unary/binary/literal arithmetic for int, long, float and
  double, branches and `switch`/`packed-switch`/`sparse-switch`,
  `cmp-long`/`cmpl`/`cmpg`, arrays (`new-array`, `aget*`, `aput*`,
  `array-length`, `fill-array-data`), instance and static fields (including
  framework constants such as `View.VISIBLE`), `new-instance`, `check-cast`,
  `instance-of`, `throw`, and the five invoke kinds (35c and 3rc).
* Java exceptions with `try`/`catch` dispatch: `ArithmeticException`,
  `NullPointerException`, `ArrayIndexOutOfBoundsException`,
  `ClassCastException`, `NegativeArraySizeException`, `IndexOutOfBoundsException`,
  `NumberFormatException`, plus user-defined exception classes.
* Hard limits: instruction budget per call, call depth, heap objects, total
  heap elements, string length, array length and DEX size. Every failure names
  the class, method and pc.
* Unsupported opcodes (`const-class`, `filled-new-array`, jumbo/wide invoke
  variants, monitor pairing beyond single-threaded semantics) fail with an
  explicit diagnostic instead of silently doing nothing.

### Android framework model (new)
* `src/android/framework.{h,cpp}`: View/ViewGroup tree, TextView, Button,
  EditText (text display only), LinearLayout, FrameLayout, ScrollView,
  LayoutParams, visibility/enabled/clickable state, click listeners with
  re-entrant `onClick` dispatch, `findViewById`, `setContentView(View)` and
  `setContentView(int)` with binary-XML layout inflation, Activity/Context
  lifecycle base callbacks, `Bundle`, `Intent`, string/integer resources,
  `android.util.Log`, `Toast` (recorded, not displayed), `String`,
  `StringBuilder`, `Math`, `System.currentTimeMillis/nanoTime`.
* APIs that cannot work without a real Android system (`startActivity`,
  services, broadcasts, `setResult`, view measurement, text styling) return
  explicit failures. No stub reports success.

### Resources and APK loading
* `src/android/res_table.{h,cpp}`: binary XML tree parser (elements,
  attributes, typed values, intent filters) and a `resources.arsc` parser with
  reference resolution, sparse/16-bit entry offsets, per-configuration
  selection (default locale; default config, then highest sdkVersion, then
  density closest to mdpi) and complex-entry rejection.
* Activity selection from the manifest (launcher Activity first, otherwise the
  single declared Activity), multi-dex loading (`classes.dex`, `classes2.dex`,
  ... up to 8 files, 8 MiB each) and `resources.arsc` (16 MiB cap).

### Activity execution
* `src/android/activity_host.cpp` rewritten on top of the DEX runtime:
  `run_activity_bundle()` executes `<init>`, `onCreate`, `onStart`,
  `onRestoreInstanceState`, `onResume`, the click loop, then
  `onSaveInstanceState`, `onPause`, `onStop`, `onDestroy`, and returns the
  presented view tree, lifecycle trace, log lines, toasts and saved state.
* `interpret_activity()` keeps the v1.0.9 signature for direct DEX runs.

### Host CLI
* New `ps5droid-host --dex FILE.dex` report: classes, methods, register/ins
  counts, code units, and a statement of the interpreter subset.
* `--run-apk` now prints the lifecycle trace, log lines, toasts and saved
  state after the rendered view.

### Tests
* 173 host tests pass with GCC, Clang, and under AddressSanitizer +
  UndefinedBehaviorSanitizer (no reports). New suites:
  `tests/test_dex_runtime.cpp` (11 cases), `tests/test_activity_runtime.cpp`
  (4 cases), `tests/test_resources.cpp` (4 cases), plus
  `tests/dex_builder.{h,cpp}` which emits structurally valid DEX images for the
  tests (SHA-1 signature field left zero; the loader validates the Adler-32
  checksum but not signatures).

### Known gaps in this release
* Layout inflation is implemented but not covered by an automated test.
* ELF loader, Binder, graphics, audio and the PS5 launcher UI were not changed
  in v1.10.0; their v1.0.9 status still applies.
* PS5 cross-build was not run (SDK unavailable) and no console testing was
  performed.

## [1.0.9] - 2026-12-17

### Added (Activity execution and macOS support)

* **Host Activity interpreter ([#10](https://github.com/aarvsn/PS5Droid/pull/10)).**
  `ps5droid-host --run-apk FILE.apk` resolves one declared Activity from
  the binary manifest, interprets its constructor and `onCreate` from a
  bounded DEX 035 subset, and prints the resulting title, content and
  numbered actions. Supports a standalone TextView or a flat
  LinearLayout of labels and buttons, modified UTF-8 strings, and
  updates after attachment. Entry sizes, registers, instructions and
  views are bounded, and partial output is discarded when an
  unsupported instruction or framework call interrupts execution.
  Host-only: no ART, graphical rendering, APK signature verification or
  process isolation.
* **Interactive Activities and optional console embedding
  ([#11](https://github.com/aarvsn/PS5Droid/pull/11)).** Activities keep
  their fields and views alive after `onCreate` and respond to buttons
  through their own `onClick(View)` bytecode. The host CLI accepts
  repeated `--click NUMBER` arguments; on macOS, `--window FILE.apk`
  displays native AppKit controls. The optional `PS5DROID_APK` CMake
  setting embeds one trusted APK's binary manifest and DEX in the PS5
  payload, adds a **Run APK** launcher entry, and maps D-pad, Cross,
  Circle and Options to the framebuffer screen. The standard build omits
  the interpreter and the menu entry. Linked images are separated by
  APK digest so rapid selection changes cannot reuse a stale app.
* **macOS CI ([#9](https://github.com/aarvsn/PS5Droid/pull/9)).** A
  macOS build-and-test job now runs alongside the Linux and PS5 jobs.

### Fixed

* **macOS host builds ([#9](https://github.com/aarvsn/PS5Droid/pull/9)).**
  Apple platforms use pthreads and C++ synchronization instead of the
  unavailable `<threads.h>`, while other hosts retain C11 threads.
* **16 KiB page handling ([#9](https://github.com/aarvsn/PS5Droid/pull/9)).**
  Whole-mapping unmap and remap requests now round consistently with
  `mmap`, size overflow is rejected, and failed remaps preserve the
  original mapping.
* **Darwin socket translation ([#9](https://github.com/aarvsn/PS5Droid/pull/9)).**
  The native socket family is read through `sa_family` and Darwin socket
  address lengths are populated correctly.
* **Portable test fixtures ([#9](https://github.com/aarvsn/PS5Droid/pull/9)).**
  Directory mount tests use the fixture owner's effective UID/GID, and
  remap tests use the host page size.

### Changed

* Version bumped to 1.0.9 (`src/version.h`, CMake), pinned by tests.
* README documents the host Activity interpreter, its supported APK
  subset and the optional embedded Activity build.
* The compatibility matrix is unchanged at 109 tracked syscalls
  (87 emulated / 14 partial / 8 unsupported).

### Validation status

* Host tests: **154/154 passed** on Linux with gcc 14.2 during release
  preparation. Pull requests #9 and #11 report **154/154** on macOS arm64
  with 16 KiB pages, including AddressSanitizer and
  UndefinedBehaviorSanitizer runs and repeated consecutive runs.
* CI: all five jobs passed for #11 — Linux GCC, Linux Clang, macOS,
  standard PS5 ELF cross-build, and formatting/repository hygiene.
* PS5 console: **not performed**. The optional embedded Activity path
  cross-builds but remains experimental; no console execution, video
  output, controller behavior or shutdown result is claimed.

## [1.0.8] - 2026-12-13

### Added (runtime infrastructure and compatibility expansion)

* **Linux ABI expansion (Phase 1).** Host-backed socket emulation behind
  guest descriptors: `socket`, `socketpair`, `bind`, `connect`, `listen`,
  `accept`, `accept4`, `sendto`, `recvfrom`, `sendmsg`, `recvmsg`,
  `shutdown`, `getsockname`, `getpeername`, `setsockopt`, `getsockopt`,
  with Linux↔host sockaddr translation and Linux error codes. Added
  signal-state foundations (`rt_sigaction`, `rt_sigprocmask`,
  `rt_sigpending`, `kill`, `tgkill`, `sigaltstack`; recorded, not
  delivered), rlimits (`getrlimit`/`setrlimit`/`prlimit64`), scheduler
  state/priority bounds, `getcpu`, `close_range`, `poll`, and expanded
  `ioctl` (`FIONREAD`/`FIONBIO`; `TIOCGWINSZ` remains ENOTTY). Matrix grew from 80 to 109
  tracked syscalls: **87 emulated / 14 partial / 8 unsupported**.
* **ELF dynamic linker foundation (Phase 2).** `compat/elf_dynamic`:
  ELF64 validation, `DT_NEEDED` graph loading with deterministic search
  order, circular/duplicate-soname detection, SysV/GNU hash symbol-count
  derivation, dynamic symbol lookup, RELA/REL/RELR relocations, AArch64
  and x86_64 relocation types, COPY/RELATIVE/GLOB_DAT/JUMP_SLOT/TLS
  relocations, static TLS layout, refcounted load/unload and
  `describe()` diagnostics.
* **Bionic runtime foundation (Phase 3).** `android/bionic_runtime`:
  validated guest environment, static TLS module layout synchronized with
  the ELF loader, fixed-region allocator with alignment/zeroing/realloc,
  runtime symbol hooks, emulated auxv and diagnostics. Kept separate from
  the host libc.
* **Android filesystem infrastructure (Phase 4).** `android/android_fs`
  and `android/apk_archive`: safe guest-path normalization, longest-prefix
  mount table, read-only ext4 reader (extents, indirect maps, 64-bit
  groups, directories, symlinks), permission checks, symlink containment,
  APK central-directory parsing, CRC-checked STORED/DEFLATE extraction,
  native-library extraction, and an `AppPackage` metadata representation.
* **Binder hardening (Phase 5).** `android/binder/parcel` plus engine
  changes: bounded parcel serialization/deserialization, handle table,
  refcounts, tombstones, death notifications, service-manager
  ping/getService transactions, explicit `BinderStatus` errors and
  transaction limits.
* **Graphics/audio architecture (Phase 6).** `android/graphics_runtime`:
  honest capability reporting, Android surface buffer queue, validation
  Vulkan device state machine, Hardware Composer/composition model and
  fences. `android/audio_runtime` plus `platform::AudioDevice`: format
  negotiation, sample conversion, channel mapping, bounded staging,
  lifecycle/statistics and an explicit null sink. No rendering or hardware
  audio is claimed.
* **Tests and docs.** Added focused suites for sockets/signals, ELF
  dynamic loading, Bionic runtime, Android filesystem/APK, Binder and
  graphics/audio. Added `docs/elf-loader.md`, `docs/bionic-runtime.md`,
  `docs/filesystem.md`, `docs/binder.md`, `docs/graphics-audio.md`.

### Validation status

* Host builds and tests: **153/153 passed** with gcc, clang and the
  release build (CTest/direct runner).
* ASan+UBSan: **153/153 passed**, no leaks or UB reports.
* Formatting: clang-format check applied to the tree.
* ThreadSanitizer: found a pre-existing fd-table/epoll lock-order
  inversion, which was fixed; the TSAN runner then hit a tool/runtime
  SEGV in the pre-existing cross-thread ring test, so no TSAN-clean
  claim is made.
* PS5 cross-build/console: **not performed in this release**; no PS5
  hardware was used. Graphics/audio remain host validation backends.

### Changed

* Version bumped to 1.0.8 (`src/version.h`, CMake), pinned by tests.
* Compatibility-matrix docs and screen counts updated to 109/87/14/8.
* `platform/audio` gained the stream-oriented `AudioDevice` interface
  while retaining the legacy capability probe.
* Guest descriptor table bounded at 65,536 entries (`EMFILE`/`EBADF`
  instead of unbounded sparse allocation).
* `close`/`dup2` now release the table lock before closing an entry and
  close shared descriptions only when the last descriptor goes away;
  this removes a lock-order inversion with epoll and fixes dup'ed
  file/pipe/epoll lifetime semantics.
* `eventfd` now honors `EFD_NONBLOCK`, blocks correctly on empty reads,
  wakes blocked readers on write, rejects unknown flags, and propagates
  descriptor-exhaustion errors instead of collapsing them to `ENOMEM`.

### Known limitations

See the new docs above. Highlights: no asynchronous signal delivery, no
process creation, no symbol versioning/namespaces/ifunc execution, no
writeable Android filesystem, no kernel Binder protocol, no Vulkan
rendering/HWC/SurfaceFlinger, and no hardware audio output.

## [1.0.7] - 2026-11-29

### Added (official Vulkan driver support via PS5_Vulkan)

PS5Droid now officially supports homebrew Vulkan drivers through the
open-source [PS5_Vulkan](https://github.com/mihawk-99/PS5_Vulkan)
project: Mesa's RADV on a PS5 winsys (reports Vulkan 1.4; the project's
second full run of the pinned 1.4 CTS on console ended 1,569,390 pass /
0 fail on 2026-09-29) plus the legacy `ps5vk` driver (Vulkan 1.1). The
v1.0.6 blocker fact "no Vulkan driver for homebrew" is obsolete.

* **`android/vulkan_driver` module.** Driver metadata (RADV primary /
  ps5vk legacy, upstream repository, GPL-3.0-or-later license, CTS
  provenance), an honest per-build classification (`linked into
  payload` / `not linked into payload` / `host backend`), the official
  link-recipe facts, and a self-check. PS5_Vulkan code is never
  imported into this MIT tree; the driver is integrated by reference.
* **Payload link path.** PS5 builds can link the RADV release archive
  (`libvulkan_radeon.ps5.a`) through PS5_Vulkan's own recipe:
  `-DPS5DROID_VULKAN_ROOT=<PS5_Vulkan checkout>` (optional overrides:
  `PS5DROID_VULKAN_ARCHIVE`, `PS5DROID_VULKAN_SDK`) validates its inputs
  loudly and applies `tools/radv-link.sh` to the payload link via
  `tools/ps5/emit-radv-link-options.sh` (recipe tokens travel as
  `-Wl,`-wrapped linker arguments, value-taking flags comma-joined so
  CMake cannot reinterpret them). Status: implemented per the official
  recipe and validated up to the linker with simulated inputs (the
  configure-time validation, recipe execution and full link line were
  exercised against the real ps5-payload-sdk toolchain); a real
  driver-archive link, CI exercise and any console run have not
  happened.
* **Runtime manager.** A ninth capability probe,
  `vulkan_driver_support`, runs the support-layer self-check and
  reports the real per-build driver classification; the manager now
  exposes `last_vulkan_report()`.
* **UI / CLI.** The status screen gained a VULKAN driver line, the
  about screen names the official driver, and
  `ps5droid-host --vulkan` prints the full support report (drivers,
  license, classification, recipe, honest status).

### Changed (honest blocker split)

* The `graphics_services` start blocker became `graphics_compositor`:
  the GPU-driver half of the old blocker is resolved by the officially
  supported PS5_Vulkan driver; what remains open is the Android
  compositor side (SurfaceFlinger / hwcomposer hosting on a direct
  framebuffer flip), and a Vulkan-backed Android surface stack on that
  driver is untested.

### Fixed (test robustness)

* **`getdents64_directory_stream` no longer assumes host readdir
  returns creation order.** Directory iteration order beyond the dot
  entries is filesystem-dependent (the v1.0.6 assertion failed on
  filesystems that order differently); alpha/beta are now asserted as
  a set.

### Changed (project)

* Version bumped to 1.0.7 (`src/version.h`, CMake), pinned by test
  (`version_is_1_0_7_release`); 89/89 tests pass on host.
* Docs updated: README status table plus a new "Vulkan driver support"
  section, architecture module map / runtime-manager section / roadmap
  (M7), platform constraints section 9 (Vulkan facts with sources),
  development guide (driver build instructions, `--vulkan` command),
  third-party notices (PS5_Vulkan and companions, reference-only,
  GPL-3.0-or-later).

## [1.0.6] - 2026-11-21

### Added (Linux ABI surface, +15 syscalls)

The emulated surface grew from 46 to 57 syscalls, partial support from 4
to 8, and unsupported entries fell from 30 to 15 (80 tracked total):

* **Emulated:** `madvise`, `chdir`, `personality`, `sched_setaffinity`,
  `sched_getaffinity`, `set_robust_list`, `wait4`, `exit`, `flock`,
  `getdents64`, `memfd_create`.
* **Partial:** `mremap` (in-place shrink and `MREMAP_MAYMOVE` grow),
  `arch_prctl` (FS/GS values recorded; no real TLS switch), `ioctl`
  (`FIONREAD` only), `ppoll` (no signal-mask semantics).

### Added (Memory compatibility)

* **`mremap`** supports in-place shrink, `MREMAP_MAYMOVE` grow with
  content preservation, and rejects non-movable growth with `ENOMEM`.
* **`madvise`** accepts `MADV_NORMAL`/`MADV_DONTNEED`; `MADV_DONTNEED`
  zeroes anonymous private pages. Unknown advice returns `EINVAL`.

### Added (Guest fd table)

* **Directory streams (`getdents64`)** over the guest fd table, including
  `.`/`..`, `O_DIRECTORY` enforcement, and EOF reporting.
* **`flock`** advisory locks with shared/exclusive/`LOCK_NB` semantics,
  per-path ownership, and automatic release on close.
* **`memfd_create`** with `MFD_CLOEXEC`/`MFD_ALLOW_SEALING` flag
  validation and full read/write/seek/fstat behavior.
* **`ppoll`/`poll`** readiness reporting for pipes, eventfds, and
  `POLLNVAL` for closed descriptors.
* **`FIONREAD` ioctl** on file and memory-backed descriptors.

### Added (Guest filesystem view)

* **Tracked guest cwd.** `chdir` updates a normalized guest cwd, and
  relative `open`, `openat`, `stat`, `newfstatat`, `access`, `mkdir`,
  `unlink`, `readlink`, and `unlinkat` resolve against it.

### Fixed (APK inspection)

* **Dynamic-Huffman DEFLATE blocks.** The ZIP inflater now builds
  canonical Huffman trees for the code-length, literal/length, and
  distance alphabets, so real-world `AndroidManifest.xml` entries that
  zlib emits as `BTYPE=2` are decoded. STORED and fixed-Huffman remain
  supported; truncated/oversubscribed streams fail cleanly.

### Fixed (Bionic loader)

* **Initial stack layout.** `setup_initial_stack` now emits a real Linux
  x86_64 stack: argc, argv/envp pointers into the same buffer, NULL
  terminators, and auxv. `AT_PHDR` is derived from the `PT_LOAD` segment
  covering `e_phoff` instead of the hardcoded `0x400000`.

### Changed (tests / docs / project)

* Added `tests/test_compat_debt.cpp` (mremap/madvise, chdir, personality,
  arch_prctl, affinity, flock, memfd, getdents64, ppoll) plus
  dynamic-Huffman DEFLATE and dynamic-AXML APK tests and a real-stack
  bionic test. 80/80 tests pass on host.
* Compatibility counts are pinned by
  `matrix_counts_match_v1_0_6_release`; README, architecture, and
  platform-constraints docs now report 57/8/15.
* Version bumped to 1.0.6.

## [1.0.5] - 2026-10-22

### Added (Linux ABI surface, +4 syscalls)

The emulated surface grew from 42 to 46 syscalls (80 tracked total):
`fsync` (file and process stream buffer synchronization), `getppid`
(single-process parent identity returning PPID 1), `set_tid_address`
(clear_child_tid pointer registration returning guest thread id), and
`clock_nanosleep` (high-resolution sleep against `CLOCK_REALTIME` and
`CLOCK_MONOTONIC` supporting relative and absolute deadlines).

### Added (Guest fd table)

* **`fsync` support in `CompatFdTable`.** Implemented `fsync` method on
  file and stream entries to ensure I/O buffers are flushed and synchronized.

### Added (Android APK inspection)

* **Permission and Application metadata extraction.** Extended `parse_binary_axml`
  and `inspect_apk` to extract `<uses-permission>` tags into `ApkInspection::permissions`
  and `<application android:label="...">` into `ApkInspection::app_label`.

### Changed (docs / project)

* Project version bumped to `1.0.5` in `src/version.h`, `CMakeLists.txt`,
  and documentation files.
* Updated Linux ABI compatibility matrix counts across README, architecture,
  platform constraints docs, and unit tests (`matrix_counts_match_v1_0_5_release`).

## [1.0.4] - 2026-10-22

### Added (Linux ABI surface, +6 syscalls)

The emulated surface grew from 36 to 42 syscalls (80 tracked total):
`fcntl` (emulates `F_GETFD`/`F_SETFD` for `FD_CLOEXEC`, `F_GETFL`/`F_SETFL`
for `O_NONBLOCK`/`O_APPEND`, `F_DUPFD`, `F_DUPFD_CLOEXEC`), user and group
identity syscalls (`getuid`, `getgid`, `geteuid`, `getegid` returning single-process
guest identity), and `unlinkat` (supporting `AT_FDCWD` file unlinking or `AT_REMOVEDIR`
directory removal).

### Added (Guest fd table)

* **Per-descriptor flags and status flags in `CompatFdTable`.** `FD_CLOEXEC` is stored
  per descriptor slot (cleared on `dup`, set via `F_DUPFD_CLOEXEC` or `F_SETFD`),
  while file status flags (`O_NONBLOCK`, `O_APPEND`) are stored per open file entry
  and modifiable via `fcntl(F_SETFL)`.

### Added (Android APK inspection)

* **Native library ABI extraction.** Upgraded `inspect_apk` in `image_manager.cpp`
  to extract native library ABIs (e.g., `x86_64`, `arm64-v8a`) from `lib/<abi>/*.so`
  entries in APK archives into `ApkInspection::native_abis`.

### Changed (docs / project)

* Project version bumped to `1.0.4` in `src/version.h`, `CMakeLists.txt`,
  and documentation files.
* Updated Linux ABI compatibility matrix counts across README, architecture,
  platform constraints docs, and unit tests (`matrix_counts_match_v1_0_4_release`).

## [1.0.3] - 2026-10-22

### Added (Android app & APK inspection)

* **Android Binary XML (AXML / AndroidManifest.xml) parser.** Implemented
  `parse_binary_axml` in `src/android/image_manager.cpp` to parse string
  pools (UTF-8 and UTF-16LE) and XML tree element/attribute chunks. Extracts
  real `package_name`, `min_sdk_version`, `target_sdk_version`,
  `version_code`, `version_name`, and `activity_count` from binary
  `AndroidManifest.xml` files.
* **APK ZIP archive extraction.** Upgraded `inspect_apk` to parse ZIP
  headers, extract `AndroidManifest.xml` (with STORE/uncompressed and DEFLATE
  decompression support), and populate `ApkInspection` with real package and SDK
  metadata.
* **Android system properties (`build.prop`) parser.** Added `parse_build_prop`
  to parse Android system configuration files (`ro.build.version.release`,
  `ro.build.version.sdk`, `ro.product.model`, `ro.product.brand`,
  `ro.build.display.id`).

### Added (Linux ABI surface, +5 syscalls)

The emulated surface grew from 31 to 36 syscalls (79 tracked total):
`uname` (synthesizes Linux x86_64 kernel identity), `prctl` (emulates
`PR_SET_NAME` / `PR_GET_NAME`), `pipe2` (in-process guest unidirectional
pipes), `dup3` (fd duplicate with flags), and `readlink` (host symlink and
`/proc/self/exe` resolution).

### Added (Guest fd table)

* **In-process guest pipe implementation.** Added `create_pipe` and
  `PipeFdEntry` in `CompatFdTable` to provide thread-safe unidirectional pipe
  buffers, powering `kPipe2` (syscall 293) and epoll readiness monitoring.

### Changed (docs / project)

* Project version bumped to `1.0.3` in `src/version.h`, `CMakeLists.txt`,
  and documentation files.
* Updated Linux ABI compatibility matrix counts across README, architecture,
  platform constraints docs, and unit tests (`matrix_counts_match_v1_0_3_release`).

## [1.0.2] - 2026-10-22

### Fixed (correctness)

* **Linux `O_*` flag mapping in the guest fd table.** `open`/`openat`
  previously interpreted the *host platform's* flag values (e.g.
  `O_CREAT = 0x200` as on Darwin) instead of the Linux x86_64 UAPI
  values the guest ABI actually issues (`O_CREAT = 0x40`,
  `O_TRUNC = 0x200`, `O_APPEND = 0x400`). Linux constants now live in
  `linux_abi.h` (`kOCreat`, `kOExcl`, `kOTrunc`, `kOAppend`, ...) and
  are translated explicitly, with `O_EXCL` → `EEXIST`,
  missing-without-`O_CREAT` → `ENOENT`, and an append/truncate/access
  mode table documented in `fd_table.cpp`.
* **epoll semantics.** `EPOLL_CTL_ADD` of an already-registered fd now
  fails with `EEXIST` and `DEL`/`MOD` of an unregistered fd with
  `ENOENT`, matching Linux. `epoll_wait` is now readiness-based:
  entries are reported only when their target fd is currently ready
  (eventfd counters drive readiness; files/streams are always ready),
  with 0 / positive / negative timeout handling instead of returning
  the whole registration list unconditionally.
* **eventfd.** Implemented `EFD_SEMAPHORE` (reads return 1 and
  decrement), the kernel counter ceiling (`0xfffffffffffffffe`) with
  `EINVAL` on overflow writes, thread-safe counter access, and refused
  `initval` above the ceiling.
* **`pread64` no longer moves the shared file offset** (POSIX
  positioned-read semantics), and short reads from stdio errors map to
  `EIO` instead of being silently accepted.
* **Lowest-free fd allocation.** The guest fd table now reuses the
  lowest free descriptor number like Linux `alloc_fd` instead of a
  monotonically increasing counter.
* **`mmap` now requires `MAP_PRIVATE`** (Linux requires exactly one of
  `MAP_SHARED`/`MAP_PRIVATE`; the experiment models the private
  anonymous flavor only).
* **`openat`/`newfstatat` validate `dirfd`**: anything other than
  `AT_FDCWD` (-100) returns `EBADF` instead of being ignored.
* **Honesty fix (policy violation):** the APK inspector returned a
  fabricated package name (`"com.ps5droid.research.sample"`). Binary
  AXML parsing is not implemented, so `package_name` is now always
  empty and a new `package_note` field explains the limitation; a test
  asserts no placeholder is ever produced.

### Added (Linux ABI surface, +10 syscalls)

The emulated surface grew from 22 to 31 syscalls (79 tracked total):
`writev` (guest iovecs, `IOV_MAX` enforced), `stat`, `newfstatat`
(AT_FDCWD, `AT_SYMLINK_NOFOLLOW` via lstat), `access`
(F_OK/R_OK/W_OK/X_OK), `mkdir`, `unlink`, `getcwd`, `gettimeofday`,
`clock_getres`, and `getrandom` (PARTIAL: host `/dev/urandom`, pool
distinction not modeled, Orbis availability an explicit [ASSUMPTION]).
Operations propagate real Linux errnos (`EEXIST`, `ENOENT`, `EINVAL`,
`ESPIPE`, `ERANGE`, `EAGAIN`, ...) through the fd-table interface.

### Added (PS5 payload)

* All six launcher actions now have real on-console screens:
  probes, status (runtime phase + structured blockers), paged Linux ABI
  matrix (L1/R1 paging), and about. Previously three actions dumped to
  the About screen.
* New portable `ui/screens` module builds all screen content (used by
  both the host CLI and the payload) and is unit-tested on the host,
  keeping PS5-only code a thin render/input loop.
* `ps5droid.elf` status is unchanged: implemented, never executed on a
  console.

### Added (project)

* Version plumbing: `src/version.h`, CMake project version 1.0.2, and
  `ps5droid-host --version`.
* `CHANGELOG.md` (this file).
* New test files: `test_compat_fs_syscalls.cpp`, `test_screens.cpp`;
  20 new unit tests overall (45 → 65).

### Changed (docs / CI)

* README status table, `docs/architecture.md` (module map, matrix
  numbers, roadmap reality check) and `docs/platform-constraints.md`
  section 6 now cite the v1.0.2 matrix counts
  (79 = 31 emulated / 4 partial / 44 unsupported); the counts are pinned
  by `matrix_counts_match_v1_0_2_release` so docs and code cannot drift.
* Toolchain path documentation fixed: the ps5-payload-sdk release zip
  installs the toolchain at `<sdk>/toolchain/prospero.cmake` (source
  checkouts: `<sdk>/host/toolchain/`). README and development guide
  previously documented only the source-checkout path.
* CI PS5 configure step now accepts both SDK layouts.
* Sanitizer command in the development guide includes
  `src/android/binder/*.cpp` (previously missed).

## [0.1.0] - initial baseline

* Portable platform layer, Linux ABI dispatch experiment, capability
  probes + runtime manager with structured blockers, image manifest +
  SHA-256 + ext4 superblock probe, launcher UI + 8x8 font, guest fd
  table + epoll/eventfd (first cut), bionic ELF inspection, in-process
  Binder engine, APK structural probe, host CLI, PS5 payload build path,
  CI (lint + host matrix + PS5 cross-build).
