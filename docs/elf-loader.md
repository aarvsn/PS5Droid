# ELF dynamic loader foundation (v1.0.8)

`src/compat/elf_dynamic.h/.cpp` implements a host-validated ELF64 dynamic
linking foundation for AArch64 and x86_64 images. It is used by the Bionic
runtime layer and by the ELF loader tests. It is **not** Android's bionic
linker and does not claim full Android dynamic-linking compatibility.

## What is implemented

### Parsing and validation

* ELF64 little-endian, `ET_EXEC` and `ET_DYN`, machines AArch64 (183) and
  x86_64 (62).
* Header, program-header and section-header size/bounds checks.
* `PT_LOAD` validation: `filesz <= memsz`, file bounds, virtual-range
  overflow, alignment power-of-two and `offset % align == vaddr % align`.
* `PT_DYNAMIC`, `PT_INTERP`, `PT_TLS` bounds and termination checks.
* Dynamic section must end in `DT_NULL`; entry count is capped.
* Section headers are optional but, when present, must have valid bounds,
  alignment and name-table offsets.

### Dynamic information

* `DT_NEEDED`, `DT_SONAME`, `DT_RPATH`/`DT_RUNPATH` (colon-separated).
* `DT_STRTAB`/`DT_STRSZ`, `DT_SYMTAB`/`DT_SYMENT`.
* `DT_HASH` (SysV) and `DT_GNU_HASH` symbol-count derivation.
* `DT_RELA`, `DT_REL`, `DT_JMPREL`, `DT_RELR` relocation tables.
* `PT_TLS` (`filesz`, `memsz`, `align`).

### Dependency loading

* Deterministic depth-first `DT_NEEDED` loading in declaration order.
* Search order for a dependency: requesting image's directory, configured
  search paths in insertion order, then the literal name.
* Absolute/relative names containing `/` are used directly.
* Circular dependency detection with a full chain diagnostic.
* Duplicate soname rejection across different paths.
* Load-order global scope; symbol lookup prefers earlier images.
* `dlopen`/`dlclose`-style refcounting, including shared dependencies.

### Symbols and relocations

Dynamic symbol lookup is linear over the dynamic symbol table (bounded by a
1M-symbol ceiling). Defined symbols, undefined globals, weak symbols and TLS
symbols are handled.

| AArch64 | x86_64 | Behaviour |
|---|---|---|
| `R_AARCH64_NONE` (0) | `R_X86_64_NONE` (0) | no-op |
| `R_AARCH64_ABS64` (257) | `R_X86_64_64` (1) | `S + A` |
| `R_AARCH64_ABS32` (258) | `R_X86_64_32/32S` (10/11) | 32-bit `S + A` |
| `R_AARCH64_COPY` (1024) | `R_X86_64_COPY` (5) | copy defining symbol bytes |
| `R_AARCH64_GLOB_DAT` (1025) | `R_X86_64_GLOB_DAT` (6) | `S` |
| `R_AARCH64_JUMP_SLOT` (1026) | `R_X86_64_JUMP_SLOT` (7) | `S` |
| `R_AARCH64_RELATIVE` (1027) | `R_X86_64_RELATIVE` (8) | `B + A` |
| `R_AARCH64_TLS_DTPMOD64` (1028) | `R_X86_64_DTPMOD64` (16) | module id |
| `R_AARCH64_TLS_DTPOFF64` (1029) | `R_X86_64_DTPOFF64` (17) | TLS symbol offset |
| `R_AARCH64_TLS_TPREL64` (1030) | `R_X86_64_TPREL64` (18) | static TLS offset |
| `R_AARCH64_IRELATIVE` (1032) | `R_X86_64_IRELATIVE` (37) | explicit error: requires executable mappings |

`DT_RELR` is decoded (including bitmap words) and applied as relative
relocations. Unresolved strong symbols, out-of-range symbol indices, target
addresses outside the mapping, malformed COPY sizes and unknown relocation
types all fail the load with a diagnostic; they are never silently skipped.

### TLS

Each image with `PT_TLS` receives a module id (starting at 1) and a static
TLS offset aligned to `p_align`. The loader copies the initialization image,
zero-fills the `.tbss` portion, and exposes:

* `create_tls_block()` — a per-thread block with init images copied in.
* `tls_get_addr(block, module_id, offset)` — bounds-checked access.
* TLS relocation support (`DTPMOD64`, `DTPOFF64`, `TPREL64`).

### Diagnostics and limits

* `DynamicLoader::describe()` lists every image, load bias, dependency
  count and TLS module/offset.
* Image size ceiling: 256 MiB.
* Program headers: 4096; dynamic entries: 8192; symbols: 1M;
  relocations: 1M; dynamic string table: 64 MiB; copy size: 1 MiB.

## Tests

`tests/test_elf_dynamic.cpp` builds synthetic AArch64 and x86_64 images with
`tests/elf_fixture.h` (program headers, dynamic section, SysV hash, dynsym,
RELA/RELR, optional TLS and section headers). It covers:

* malformed headers/segments/sections;
* dependency loading, transitive symbols, RELATIVE/GLOB_DAT/JUMP_SLOT,
  COPY and RELR;
* unresolved symbols, circular dependencies, duplicate sonames, search
  paths and unknown relocation types;
* TLS layout/init/BSS/relocations;
* duplicate-load refcounting and unload closure.

Run:

```sh
cmake --build build
./build/ps5droid_tests
```

## Known limitations (deferred)

* No symbol versioning (`DT_VERSYM`/`DT_VERNEED`) and no linker
  namespaces.
* `DT_INIT`/`DT_FINI`/init/fini arrays are not executed; `PT_GNU_RELRO`
  is not applied.
* No `IRELATIVE`/ifunc execution (requires executable mappings; PROT_EXEC
  is not granted by the platform layer).
* `ET_REL` objects are rejected; only `ET_EXEC`/`ET_DYN` are loaded.
* No `PT_INTERP` execution and no program-entry transfer.
* No dynamic-list/`DF_1_NODEFLIB`/`RPATH` caching semantics beyond the
  documented search order.
* Symbol lookup is linear; GNU hash is parsed for symbol-count derivation,
  not used as an accelerated lookup table.
* Android bionic linker behaviors (namespaces, `android_dlopen_ext`,
  per-APK library paths) are not modeled.
