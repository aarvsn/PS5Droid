# Graphics and audio architecture (v1.0.8)

This release adds host-validatable graphics/audio interfaces. It does not
render frames, does not output audio and does not claim SurfaceFlinger,
Hardware Composer or a Vulkan device is available on a console. PS5_Vulkan
support remains reported by `android/vulkan_driver.h`; no driver is
executed by these validation backends.

## Graphics

### Capability reporting

`graphics::probe_capabilities()` reports:

* `vulkan_driver_supported` (PS5_Vulkan metadata is present);
* `vulkan_driver_linked` (payload build linked the RADV archive);
* `vulkan_rendering_available = false` on the host;
* `hardware_composer_available = false`;
* `surfaceflinger_available = false`;
* `max_frames_in_flight = 3`;
* the official `VULKAN: ...` status line and a note that no rendering/HWC/
  SurfaceFlinger hardware is present.

### Android surface buffers

`AndroidSurface` models a bounded buffer queue:

* 1–4 buffers, dimensions 1–16384, formats RGBA8/RGB10A2/RGBA16F;
* per-buffer stride/size validation (256 MiB ceiling);
* `queue_buffer()` (free → queued), `acquire_buffer()` (queued → acquired),
  `present_buffer()` (acquired → free);
* explicit `OUT_OF_RESOURCES`, `INVALID_STATE`, `NOT_FOUND` and
  `INVALID_ARGUMENT` results;
* reconfiguration only when every buffer is free.

### Vulkan device abstraction

`VulkanDevice` defines the initialization/swapchain/acquire/present/idle
state machine. `create_validation_vulkan_device()` is a host validation
backend:

* `uninitialized → initialized → swapchain-ready`;
* validates API version, image limits, dimensions, formats and image count;
* tracks acquired images, returns `OUT_OF_RESOURCES` when exhausted,
  rejects double/out-of-range presents, and clears acquired images on
  `wait_idle()`;
* performs no rendering and loads no driver.

### Hardware Composer and composition model

`HardwareComposer` defines displays, layers, z-order validation and commit.
`create_validation_hardware_composer()` validates up to 4 displays and 16
layers, rejects duplicate z-orders and reports
`hardware_composer=false` in every commit.

`CompositionEngine` is the SurfaceFlinger research model: register surfaces,
map them to display layers, validate, and call HWC set-layers/commit. It
does not composite pixels.

### Synchronization

`Fence` is a mutex/condition-variable signal with `signal()`, `reset()`,
`is_signaled()` and `wait(timeout_ms)` (`OK`/`TIMEOUT`). Tests include a
real cross-thread signal.

## Audio

### Backend interface

`platform::AudioDevice` is the stream-oriented backend contract:
`open(format)`, `start`, `stop`, `close`, `write`, state, negotiated
format, frame count and underrun count. `create_null_audio_device()` is the
host null sink: it validates format/state/frame alignment, accounts for
frames, and reports `hardware_output=false`. It does not produce sound.

The legacy `AudioBackend` capability probe remains and still reports
`Unsupported` with an explicit reason.

### Format engine

`android/audio_runtime` adds:

* format validation (rate, channels 1–8, sample format, frames per buffer);
* deterministic negotiation (exact → same rate/channels/format → same
  rate/format → same rate);
* sample conversion U8/S16/S32/F32 through a clamped float path;
* channel mapping: identity, mono duplication, downmix to mono (average),
  or copy/zero for other layouts;
* `AudioEngine` lifecycle (`initialize`, `start`, `stop`, `close`), bounded
  staging buffers (1 MiB), frame accounting, conversion/channel-map/error
  statistics, and a synchronous null-sink flush.

### Tests

`tests/test_graphics_audio.cpp` covers capability honesty, surface queue
transitions and limits, Vulkan state transitions, HWC/composition
validation, fence synchronization, audio validation/negotiation,
sample/channel conversion, engine lifecycle/statistics, conversion/mapping
through a restricted test device, and null-sink write validation.

## Known limitations (deferred)

* No Vulkan rendering, swapchain presentation, image memory binding or
  synchronization to a real driver.
* No SurfaceFlinger service, binder surface transport, gralloc, HWC
  hardware or display output.
* No audio hardware output; the PS5 `libSceAudioOut` backend is not
  implemented.
* No asynchronous audio drain/underrun model; the null sink is synchronous.
* No console validation of any graphics/audio path.
