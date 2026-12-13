// PS5Droid - audio abstraction.
//
// Two layers live here:
//  * AudioBackend / create_host_audio(): the legacy capability probe used by
//    the runtime manager. It deliberately reports unsupported.
//  * AudioDevice / create_null_audio_device(): the stream-oriented backend
//    interface used by the audio engine. The host implementation is an
//    explicit null sink: it validates formats, buffers and state transitions,
//    accounts for frames and never claims hardware output. A future PS5
//    backend (libSceAudioOut) must implement the same interface and be tested
//    separately on hardware.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace ps5droid {
namespace platform {

// ---------------------------------------------------------------------------
// Legacy capability probe
// ---------------------------------------------------------------------------

enum class AudioStatus {
    kUnsupported,
    kOk, // reserved for a future working implementation
};

class AudioBackend {
  public:
    virtual ~AudioBackend() = default;
    virtual AudioStatus open_output(uint32_t sample_rate_hz, uint32_t channels) = 0;
    virtual const char* unsupported_reason() const = 0;
    virtual const char* name() const = 0;
};

AudioBackend* create_host_audio();

// ---------------------------------------------------------------------------
// Stream-oriented audio backend
// ---------------------------------------------------------------------------

enum class SampleFormat {
    kUnknown,
    kU8,
    kS16,
    kS32,
    kF32,
};

struct AudioFormat {
    uint32_t sample_rate = 0;
    uint16_t channels = 0;
    SampleFormat format = SampleFormat::kUnknown;
    uint32_t frames_per_buffer = 0;
};

enum class AudioDeviceState {
    kClosed,
    kOpen,
    kStarted,
    kStopped,
    kError,
};

struct AudioDeviceInfo {
    std::string name;
    uint32_t min_sample_rate = 8000;
    uint32_t max_sample_rate = 192000;
    uint16_t max_channels = 8;
    std::vector<SampleFormat> formats;
    bool hardware_output = false;
};

class AudioDevice {
  public:
    virtual ~AudioDevice() = default;
    virtual const AudioDeviceInfo& info() const = 0;
    virtual bool open(const AudioFormat& format, std::string* error) = 0;
    virtual bool start(std::string* error) = 0;
    virtual bool stop(std::string* error) = 0;
    virtual bool close(std::string* error) = 0;
    virtual bool write(const void* data, size_t bytes, std::string* error) = 0;
    virtual AudioDeviceState state() const = 0;
    virtual const AudioFormat& format() const = 0;
    virtual uint64_t frames_written() const = 0;
    virtual uint64_t underruns() const = 0;
};

// Host null sink: no hardware output, no rendering, full validation/accounting.
std::unique_ptr<AudioDevice> create_null_audio_device();

} // namespace platform
} // namespace ps5droid
