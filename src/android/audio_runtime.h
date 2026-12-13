// PS5Droid - Android audio stream engine.
//
// Sits above platform::AudioDevice: format validation/negotiation, sample
// format conversion, channel mapping, bounded staging buffers, synchronized
// stream lifecycle and statistics. The host backend is a null sink; this layer
// never reports hardware output as working.
#pragma once

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "platform/audio.h"

namespace ps5droid {
namespace android {
namespace audio {

uint32_t bytes_per_sample(platform::SampleFormat format);
size_t frame_size(const platform::AudioFormat& format);
bool validate_format(const platform::AudioFormat& format, std::string* error);
bool negotiate_format(const std::vector<platform::AudioFormat>& supported,
                      const platform::AudioFormat& requested, platform::AudioFormat* negotiated,
                      std::string* error);

// Converts and maps interleaved frames between formats/channel counts. Both
// buffers must hold `frames * frame_size(format)` bytes.
bool convert_samples(const void* src, const platform::AudioFormat& src_format, void* dst,
                     const platform::AudioFormat& dst_format, size_t frames, std::string* error);

// Channel mapping for a fixed sample format.
bool map_channels(const void* src, uint16_t src_channels, void* dst, uint16_t dst_channels,
                  size_t frames, platform::SampleFormat format, std::string* error);

struct AudioStatistics {
    platform::AudioDeviceState state = platform::AudioDeviceState::kClosed;
    uint64_t frames_submitted = 0;
    uint64_t frames_written = 0;
    uint64_t conversions = 0;
    uint64_t channel_maps = 0;
    uint64_t errors = 0;
    bool hardware_output = false;
};

class AudioEngine {
  public:
    explicit AudioEngine(
        std::unique_ptr<platform::AudioDevice> device = platform::create_null_audio_device());
    ~AudioEngine();
    AudioEngine(const AudioEngine&) = delete;
    AudioEngine& operator=(const AudioEngine&) = delete;

    bool initialize(const platform::AudioFormat& requested, std::string* error);
    bool start(std::string* error);
    bool stop(std::string* error);
    bool close(std::string* error);
    bool write_frames(const void* data, size_t frames, std::string* error);
    bool flush(std::string* error);

    platform::AudioDeviceState state() const;
    const platform::AudioFormat& format() const { return format_; }
    const platform::AudioFormat& source_format() const { return source_format_; }
    const platform::AudioDeviceInfo& device_info() const;
    AudioStatistics statistics() const;
    bool hardware_output() const;
    std::string describe() const;

  private:
    std::unique_ptr<platform::AudioDevice> device_;
    platform::AudioFormat source_format_{};
    platform::AudioFormat format_{};
    std::vector<uint8_t> staging_;
    mutable std::mutex mutex_;
    std::condition_variable idle_;
    uint64_t frames_submitted_ = 0;
    uint64_t frames_written_ = 0;
    uint64_t conversions_ = 0;
    uint64_t channel_maps_ = 0;
    uint64_t errors_ = 0;
};

} // namespace audio
} // namespace android
} // namespace ps5droid
