# Development Guide

Current release: **v1.10.0** (see `CHANGELOG.md` and `src/version.h`).

## 1. Repository layout

See `docs/architecture.md` for the module map. Tests live in `tests/`
and use the in-repo micro framework (`tests/test_framework.h`) — no
third-party test dependencies.

## 2. Host build and test (Linux/macOS)

Prerequisites: CMake >= 3.16, a C++17 compiler (gcc or clang), Ninja or
Make.

```sh
cmake -B build -G Ninja
cmake --build build
ctest --test-dir build --output-on-failure   # runs the unit suite
./build/ps5droid_tests                       # direct run, verbose
./build/ps5droid-host                        # capability probes + ABI demo
./build/ps5droid-host --matrix               # full Linux ABI matrix
./build/ps5droid-host --vulkan               # official Vulkan driver support report
./build/ps5droid-host --start-attempt        # honest blocker report
./build/ps5droid-host --version              # release version
```

v1.0.8 added focused suites for the Linux socket/signal ABI, the ELF
dynamic loader, the Bionic runtime, the Android filesystem/APK layer,
hardened Binder, and graphics/audio architecture. v1.0.9 added the host
Activity interpreter and macOS portability fixes. The full suite is
currently **154 tests** (`./build/ps5droid_tests`).

Sanitizer run (recommended before commits; caught real bugs in this
repo):

```sh
g++ -g -O1 -fsanitize=address,undefined -std=c++17 \
    -Isrc -Itests -DPS5DROID_TEST_FIXTURE_DIR="\"$PWD/tests/fixtures\"" \
    tests/*.cpp src/platform/*.cpp src/compat/*.cpp \
    src/android/*.cpp src/android/binder/*.cpp src/ui/*.cpp \
    -o /tmp/ps5d_tests_asan -lpthread
/tmp/ps5d_tests_asan
```

Note: the project is C++17/CMake, not Rust; `cargo check`/`cargo test`
do not apply. The supported build commands are the CMake/Ninja/CTest
commands above. clang-format 23 is the CI formatter:

```sh
find src tests -name '*.cpp' -o -name '*.h' | sort | \
  xargs clang-format --dry-run --Werror
```

Roadmap and deferred work: [`roadmap.md`](roadmap.md).

Deeper notes: [`elf-loader.md`](elf-loader.md),
[`bionic-runtime.md`](bionic-runtime.md),
[`filesystem.md`](filesystem.md), [`binder.md`](binder.md),
[`graphics-audio.md`](graphics-audio.md).

## 3. PS5 payload build (requires ps5-payload-sdk)

PS5Droid targets the open-source [ps5-payload-sdk]
(https://github.com/ps5-payload-dev/sdk) (GPL-3.0; its
`include/freebsd` headers are BSD). Install it per its README (release
zip or `make install`), then:

```sh
export PS5_PAYLOAD_SDK=/opt/ps5-payload-sdk
cmake -B build-ps5 \
  -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE=$PS5_PAYLOAD_SDK/toolchain/prospero.cmake \
  -DPS5DROID_BUILD_PS5=ON
cmake --build build-ps5 --target ps5droid
# produces build-ps5/ps5droid.elf  (an ELF payload, NOT a PKG)
```

**Toolchain path**: the ps5-payload-sdk *release zip* flattens the host
layout, so the toolchain is at `<sdk>/toolchain/prospero.cmake`. A
*source checkout* of the SDK keeps it under
`<sdk>/host/toolchain/prospero.cmake` — adjust the flag if you built
the SDK from source. CI uses the release-zip path.

Deploy to a console already running an ELF loader:

```sh
export PS5_HOST=<console>; export PS5_PORT=9021
$PS5_PAYLOAD_SDK/bin/prospero-deploy -h $PS5_HOST -p $PS5_PORT \
    build-ps5/ps5droid.elf
```

Without `PS5DROID_BUILD_PS5=ON` and the toolchain file the PS5 target is
skipped with a CMake status message; with the flag but no toolchain the
configure step fails loudly (no silent fake builds).

**Building the payload with the Vulkan driver (optional, unchanged in v1.0.9)**

PS5Droid officially supports the homebrew Vulkan drivers of
[PS5_Vulkan](https://github.com/mihawk-99/PS5_Vulkan) (GPL-3.0-or-later;
linked by reference, nothing vendored). To link the RADV release archive
into `ps5droid.elf`:

```sh
# once, inside the PS5_Vulkan checkout (see its README):
tools/setup-native-dependencies.sh   # installs the SDK fork + native deps
tools/build-radv.sh release          # .deps/native/radv-release/...

# then configure PS5Droid against the checkout:
cmake -B build-ps5 -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE=<sdk>/toolchain/prospero.cmake \
  -DPS5DROID_BUILD_PS5=ON \
  -DPS5DROID_VULKAN_ROOT=/path/to/PS5_Vulkan
cmake --build build-ps5 --target ps5droid
```

Defaults: the archive is `<root>/.deps/native/radv-release/lib/libvulkan_radeon.ps5.a`
and the SDK fork is `<root>/.deps/native/ps5-payload-sdk`; override them
with `PS5DROID_VULKAN_ARCHIVE` and `PS5DROID_VULKAN_SDK`. The link applies
PS5_Vulkan's official recipe (`tools/radv-link.sh`, invoked through our
`tools/ps5/emit-radv-link-options.sh`): the RADV archive linked whole,
together with the SDK fork's libc++/libc++abi/libunwind and platform
layer, plus the recipe's wrap/defsym symbol binds. Missing inputs fail
the configure step loudly — a payload never silently claims driver
support it does not have.

Status: the recipe application is implemented and was validated through
to the linker with simulated inputs (the configure-time validation, the
recipe execution and the full payload link line were exercised against
the real ps5-payload-sdk toolchain; the simulated run stops at the
intentionally-empty archives). A real driver-archive link is NOT
exercised by CI (CI builds the payload without the driver) and no
resulting payload has been run on a console. The runtime manager and
the status screen report the real classification (`linked into
payload` / `not linked into payload` / `host backend`).

**Status reminder**: the PS5 payload compiles against verified API
usage but has not been executed on a console from this project. Treat
console results as new evidence when you get them, and record them in
`docs/platform-constraints.md`.

## 4. Coding conventions

* C++17, no exceptions thrown across module boundaries; results are
  returned as structs/enums.
* Notes returned to users (`DispatchResult::note`, blockers) must be
  static strings or stable storage — never stack buffers.
* Every syscall added to `compat/linux_abi.h` must (a) carry a support
  class and honest note, (b) have a handler or return `-ENOSYS`, and
  (c) extend the tests (`test_compat_matrix.cpp` pins the matrix
  counts; update the pinned numbers and `matrix_counts_match_v1_0_9_release`
  when you change the table).
* PS5 firmware API usage must cite provenance in `sce_decls.h`.
* clang-format config at `.clang-format` (LLVM-based, 4-space indent).

## 5. CI

`.github/workflows/ci.yml` runs on every push/PR:

1. **lint** — clang-format check + repository hygiene (required files,
   no stale build dirs).
2. **host** — gcc and clang builds, unit tests via CTest, logs uploaded
   as artifacts.
3. **macos** — Apple Clang host build and unit tests on macOS.
4. **ps5** — runs on every push and PR; installs the official ps5-payload-sdk release,
   cross-builds `ps5droid.elf`, and uploads it with an explicit "ELF payload, not a
   PKG" note. It never signs packages.

## 6. Honesty policy (project rules)

1. No fake SDK headers, no placeholder successes, no fabricated results.
2. Features are classified: *implemented and tested (host)* /
   *implemented, not tested on console* / *experimental* / *not
   implemented* / *blocked*. Every status table in the repo uses these.
3. Anything that cannot be done returns an error with an explanation
   (e.g. `-ENOSYS` with a note) instead of pretending. This applies to
   values too: the APK inspector reports no package name rather than a
   plausible-looking placeholder.
4. Proprietary material (Sony SDKs, console keys, Play Services,
   Widevine, proprietary codecs) is never bundled or downloaded.

## 7. Test conventions

* One behavior per test; deterministic (no sleeps where avoidable — the
  bounded futex wake test and a 10 ms eventfd wake test bound thread
  scheduling worst cases).
* Tests must clean up files they create.
* The suite must stay fast (< ~5 s) and green on both gcc and clang.
