# Android filesystem infrastructure (v1.0.8)

`src/android/android_fs.h/.cpp` and `src/android/apk_archive.h/.cpp`
implement a usable, read-only Android filesystem abstraction. Nothing here
writes to a real Android image, mounts a kernel filesystem, or claims that
Orbis can mount ext4.

## Path resolution

`normalize_guest_path()`:

* requires an absolute path;
* collapses empty components and `.`;
* resolves `..` without allowing escape above `/` (returns
  `PathError::kTraversal`);
* enforces a 4096-byte path ceiling and 255-byte components;
* rejects NUL.

`AndroidRoot` keeps a mount table and resolves a guest path against the
**longest matching mount**. If no mount covers the path, resolution fails
with `no Android mount covers <path>`; it never falls back to an arbitrary
host path.

Directory mounts use `realpath` containment: a symlink may point inside the
mount, but a target outside the mount root is rejected. `readlink` resolves
the parent directory but not the final symlink, so it reports the link
target without following it.

## Android directory layout

`AndroidRoot::layout()` reports which of `/system`, `/vendor`, `/product`,
`/data` and `/apex` are mounted. Standard layouts are assembled by the
caller; tests mount synthetic directory roots and an ext4 `/system` image.

## Read-only ext4 reader

`Ext4Image::open()` reads an ext4 image through `pread`, with no loop
device and no mount:

* validates the superblock magic, block size, inode size, group geometry,
  group descriptor size and image length;
* supports `filetype`, `extents`, `64bit` and `flex_bg` incompat features;
* rejects journal recovery, external journal, meta_bg, inline_data,
  encryption and compression with a diagnostic;
* reads inodes (including 64-bit uid/gid and high size bits), group
  descriptors and inode tables;
* maps file blocks through extent trees (depth ≤ 5) and classic direct/
  single/double/triple indirect block maps;
* reads directory entries with strict `rec_len`/`name_len` validation;
* reads inline and block-backed symlinks; absolute symlink targets are
  resolved relative to the image root, relative targets relative to the
  containing directory; `..` cannot escape the image root and symlink hops
  are capped at 40;
* returns zero-filled data for holes and uninitialized extents;
* caps directory data at 16 MiB and symlink targets at 4096 bytes.

`Ext4Image::stat()` reports the final target plus `is_symlink` when the
final component is a symlink. `read_file()`, `list_dir()` and `readlink()`
use the same validated walker.

## Permissions

`check_permission()` implements POSIX owner/group/other read/write/execute
checks, root behavior (root bypasses read/write; execute on a regular file
still requires at least one execute bit), and `F_OK`. `AndroidRoot::access()`
also denies `W_OK` on read-only mounts (including all image mounts).

## APK and application metadata

`ApkArchive` parses the ZIP end record and central directory:

* rejects ZIP64, encrypted entries, unsupported compression methods,
  duplicate names, unsafe names (absolute, `..`, backslash, empty
  components) and oversized entries;
* validates local headers and that local/central names agree;
* supports STORED and DEFLATE (through the in-repo inflater);
* verifies the CRC-32 of every extracted entry;
* extracts individual entries, the manifest, and `lib/<abi>/*.so` native
  libraries under an extraction root;
* creates parent directories and rejects `..` in output paths.

`inspect_and_extract_package()` combines the existing binary-AXML
inspection with archive extraction and returns an `AppPackage`:
package name, label, version code/name, min/target SDK, permissions, native
ABIs, extracted native libraries, manifest path and the Android data
directory (`/data/data/<package>`).

## Fixtures and tests

* `tests/fixtures/android_system.img` — 1 MiB ext4 image (extents, 64-bit,
  flex_bg) containing `hello.txt`, `build.prop`, `bin/sh`, relative and
  absolute symlinks, and `subdir/nested.txt`.
* `tests/fixtures/sample.apk` — DEFLATED APK with a binary AXML manifest,
  `classes.dex`, arm64-v8a and x86_64 native libraries, and assets.
* `tests/fixtures/traversal.apk` — unsafe `../evil.txt` entry used to
  prove rejection.

`tests/test_android_fs.cpp` covers path normalization, permission checks,
directory-mount symlink containment, ext4 reads/stat/readlink/listing,
APK extraction/CRC/native libs, unsafe-entry rejection, and package
metadata/extraction.

## Known limitations (deferred)

* Read-only only: no writes, no create/unlink, no journal replay.
* No htree index traversal (small linear directories are exercised; large
  indexed directories are not).
* No inline-data, encrypted, compressed, meta_bg or external-journal
  filesystems.
* Absolute symlinks are resolved only within the same mount/image; a
  cross-mount symlink is rejected rather than silently remapped.
* Host directory mounts rely on host filesystem permissions; Android
  SELinux labels/contexts are not modeled.
* APK extraction does not execute DEX code, verify signatures, or parse
  resources beyond the existing AXML inspector.
* No console/Orbis filesystem validation.
