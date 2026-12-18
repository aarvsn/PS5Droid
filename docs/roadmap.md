# Roadmap

This roadmap is a statement of intent, not a compatibility claim. The
v1.0.9 release was developed and validated on host Linux and macOS
only; no PS5 hardware was used.

## v1.0.9 — delivered (host-validated)

* macOS host portability: pthreads and C++ synchronization on Apple
  platforms, 16 KiB page rounding for unmap/remap, Darwin sockaddr
  family/length handling, and a macOS CI job.
* Host Activity interpreter: `ps5droid-host --run-apk` interprets one
  DEX 035 Activity from a trusted APK, with repeated `--click` actions
  and native AppKit controls through `--window` on macOS.
* Optional console embedding: `PS5DROID_APK` embeds one trusted
  Activity's manifest and DEX in the PS5 payload and adds a pad-driven
  Run APK screen. Experimental; never executed on a console.

## v1.0.8 — delivered (host-validated)

* Linux ABI: host-backed sockets, signal-state foundations, rlimits,
  scheduler state, `close_range`, `getcpu`, expanded ioctl, readiness
  and descriptor-lifecycle fixes.
* ELF64 dynamic-linker foundation: `DT_NEEDED` loading, symbol lookup,
  RELA/REL/RELR, AArch64/x86_64 relocations, static TLS, load/unload.
* Bionic foundation: guest environment, TLS module layout, fixed-region
  allocator, runtime symbol hooks and emulated auxv.
* Android filesystem: path/mount abstraction, read-only ext4 reader,
  APK parsing/extraction and package metadata.
* Binder: bounded parcels, handle/refcount lifecycle, death
  notifications, service-manager transactions and explicit errors.
* Graphics/audio: validation Vulkan device state, surface buffer queue,
  HWC/composition model, fences, audio format engine and null sink.

## Next candidates

These items remain unimplemented or only partially implemented. None is
promised for a specific date.

1. **Dynamic linker:** symbol versioning, namespaces/scopes, IFUNC
   execution, lazy PLT binding and additional AArch64 relocation types.
2. **Bionic runtime:** real host-register TLS switching, linker
   namespace integration, a fuller Android allocator interface and
   runtime initialization beyond the current environment/TLS/auxv
   foundation.
3. **Filesystem:** writable overlay or `/data` backing, FUSE/loop
   alternatives on Orbis, apex handling, and install-time package
   metadata.
4. **Binder:** a kernel-Binder-compatible transport model, fuller
   service-manager semantics, and stronger transaction/object lifetime
   stress tests. The current engine is explicitly in-process.
5. **Graphics:** Vulkan surface presentation, Android surface ownership
   across processes, Hardware Composer integration research and
   SurfaceFlinger hosting. No rendering is claimed today.
6. **Audio:** a real backend behind the `AudioDevice` interface,
   hardware format probing and underrun handling. The current host
   backend is a null sink.
7. **Process model:** fork/exec/clone semantics and a zygote-equivalent
   process foundation. This is blocked by the current Orbis payload
   environment and is not emulated.
8. **Console validation:** when hardware is available, run the existing
   PS5 cross-build and payload probes. This is deliberately outside the
   v1.0.9 acceptance criteria.

## Acceptance rule

A feature moves from this roadmap into a release only when it has a real
implementation, host-side tests, and documentation that states exactly
what was and was not validated. Hardware-dependent behavior is never
reported as working without a console run.
