# Bionic runtime foundation (v1.0.8)

`src/android/bionic_runtime.h/.cpp` is a re-hosting foundation, not a
replacement for Android's bionic. It keeps Android-facing state and
interfaces separate from the host libc: host thread registers are never
switched, no host libc behavior is relabeled as bionic compatibility, and
the code reports exactly which pieces exist.

## Implemented

### Runtime initialization

`BionicRuntime::initialize()` validates the configuration (ABI `aarch64` or
`x86_64`, page size 4–64 KiB power of two, SDK level, runtime root), applies
library search paths, and seeds the guest environment with Android defaults:

```
ANDROID_ROOT=/system
ANDROID_DATA=/data
ANDROID_ART_ROOT=/apex/com.android.art
ANDROID_TZDATA_ROOT=/apex/com.android.tzdata
ANDROID_RUNTIME_ROOT=<configured runtime root>
ANDROID_I18N_ROOT=/apex/com.android.i18n
ANDROID_ABI=<abi>
ANDROID_SDK_VERSION=<sdk>
PATH=/system/bin:/system/xbin
LD_LIBRARY_PATH=<configured library path>
```

`GuestEnvironment` is an ordered, validated `KEY=VALUE` block. Keys cannot
be empty or contain `=`/NUL; values cannot contain NUL.

### TLS foundations

`BionicTls` owns static TLS module registration:

* module ids start at 1;
* each module has a name, size, power-of-two alignment, init image and
  static offset;
* static offsets are aligned and never shrink;
* `create_thread_block()` materializes a per-thread block (init images
  copied, BSS zero-filled);
* `get_addr(block, {module_id, offset})` is bounds-checked.

When `BionicRuntime::load_library()` loads an image with `PT_TLS`, it
registers the module in `BionicTls` and verifies that the loader-assigned
module id and static offset match the Bionic TLS layout. A mismatch fails
the load and unloads the image.

### Memory-management interface

`BionicAllocator` is an independent allocator over one fixed region:

* aligned, zeroed allocations;
* `realloc` (grow/shrink, bounded by the region);
* free-list reuse and coalescing;
* `owns()` range checks;
* hard region ceiling (64 MiB) and overflow checks.

It is deliberately **not** scudo/jemalloc: there is no per-thread cache and
no page-level release.

### Runtime symbol resolution

`BionicRuntime::register_symbol(name, address)` installs runtime hooks that
take precedence over ELF images. `resolve(name)` returns a hook first, then
delegates to the ELF dynamic loader's global scope. `load_library()` and
`unload_library()` wrap the loader with the TLS synchronization described
above.

### Auxiliary vector

`initial_auxv()` reports emulated-process values, not host values:
`AT_PHENT`, `AT_PAGESZ`, `AT_UID`/`AT_EUID`/`AT_GID`/`AT_EGID` (1000),
`AT_HWCAP`, `AT_CLKTCK`, `AT_SECURE`, `AT_HWCAP2`, and `AT_NULL`.

### Diagnostics

`diagnostics()` and `describe()` report ABI, page size, SDK level,
environment count, TLS modules/bytes, loaded images and allocator usage.

## Tests

`tests/test_bionic_runtime.cpp` covers environment validation, allocator
alignment/zeroing/realloc/limits, TLS module layout and access, configuration
validation, auxv entries, runtime hooks, library loading with TLS
synchronization, and unload behavior.

## Known limitations (deferred)

* No host thread-register switch (`%fs`/`%gs`/TPIDR_EL0); the TLS block is
  a software model.
* No Android linker namespaces, `android_dlopen_ext`, APEX namespace
  routing, or per-APK library paths.
* No bionic `pthread_*`/`__cxa_*`/`atexit` implementation; only explicit
  runtime hooks are resolvable.
* No scudo/jemalloc semantics, no per-thread caches, no page release.
* Static TLS layout is never shrunk on unload; modules stay registered for
  the runtime lifetime (documented and asserted by tests).
* No `fork`/`clone` runtime state duplication; single-process model only.
* No console execution or bionic-on-Orbis validation.
