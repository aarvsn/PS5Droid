// PS5Droid - Android audio stream engine (implementation).
#include "android/audio_runtime.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>

namespace ps5droid {
namespace android {
namespace audio {

namespace {

constexpr size_t kMaxFramesPerWrite = 1u << 18;
constexpr size_t kMaxStagingBytes = 1u << 20;
constexpr uint16_t kMaxChannels = 8;

float read_sample(const uint8_t* ptr, platform::SampleFormat format) {
    switch (format) {
    case platform::SampleFormat::kU8: {
        uint8_t value = 0;
        std::memcpy(&value, ptr, 1);
        return (static_cast<float>(value) - 128.0f) / 128.0f;
    }
    case platform::SampleFormat::kS16: {
        int16_t value = 0;
        std::memcpy(&value, ptr, sizeof(value));
        return static_cast<float>(value) / 32768.0f;
    }
    case platform::SampleFormat::kS32: {
        int32_t value = 0;
        std::memcpy(&value, ptr, sizeof(value));
        return static_cast<float>(static_cast<double>(value) / 2147483648.0);
    }
    case platform::SampleFormat::kF32: {
        float value = 0;
        std::memcpy(&value, ptr, sizeof(value));
        if (!std::isfinite(value))
            return 0.0f;
        return std::max(-1.0f, std::min(1.0f, value));
    }
    case platform::SampleFormat::kUnknown:
        break;
    }
    return 0.0f;
}

void write_sample(uint8_t* ptr, platform::SampleFormat format, float value) {
    if (!std::isfinite(value))
        value = 0.0f;
    value = std::max(-1.0f, std::min(1.0f, value));
    switch (format) {
    case platform::SampleFormat::kU8: {
        long rounded = std::lround(value * 128.0f) + 128;
        uint8_t out = static_cast<uint8_t>(std::max<long>(0, std::min<long>(255, rounded)));
        std::memcpy(ptr, &out, 1);
        break;
    }
    case platform::SampleFormat::kS16: {
        long rounded = std::lround(value * 32768.0f);
        int16_t out = static_cast<int16_t>(std::max<long>(-32768, std::min<long>(32767, rounded)));
        std::memcpy(ptr, &out, sizeof(out));
        break;
    }
    case platform::SampleFormat::kS32: {
        double scaled = static_cast<double>(value) * 2147483648.0;
        if (scaled > 2147483647.0)
            scaled = 2147483647.0;
        if (scaled < -2147483648.0)
            scaled = -2147483648.0;
        int32_t out = static_cast<int32_t>(std::llround(scaled));
        std::memcpy(ptr, &out, sizeof(out));
        break;
    }
    case platform::SampleFormat::kF32:
        std::memcpy(ptr, &value, sizeof(value));
        break;
    case platform::SampleFormat::kUnknown:
        break;
    }
}

} // namespace

uint32_t bytes_per_sample(platform::SampleFormat format) {
    switch (format) {
    case platform::SampleFormat::kU8:
        return 1;
    case platform::SampleFormat::kS16:
        return 2;
    case platform::SampleFormat::kS32:
    case platform::SampleFormat::kF32:
        return 4;
    case platform::SampleFormat::kUnknown:
        break;
    }
    return 0;
}

size_t frame_size(const platform::AudioFormat& format) {
    uint32_t bytes = bytes_per_sample(format.format);
    if (bytes == 0 || format.channels == 0)
        return 0;
    if (format.channels > std::numeric_limits<size_t>::max() / bytes)
        return 0;
    return static_cast<size_t>(format.channels) * bytes;
}

bool validate_format(const platform::AudioFormat& format, std::string* error) {
    if (format.sample_rate == 0 || format.sample_rate > 768000) {
        if (error)
            *error = "invalid audio sample rate";
        return false;
    }
    if (format.channels == 0 || format.channels > kMaxChannels) {
        if (error)
            *error = "invalid audio channel count";
        return false;
    }
    if (bytes_per_sample(format.format) == 0) {
        if (error)
            *error = "invalid audio sample format";
        return false;
    }
    if (format.frames_per_buffer == 0 || format.frames_per_buffer > 4096) {
        if (error)
            *error = "invalid audio frames-per-buffer";
        return false;
    }
    return true;
}

bool negotiate_format(const std::vector<platform::AudioFormat>& supported,
                      const platform::AudioFormat& requested, platform::AudioFormat* negotiated,
                      std::string* error) {
    if (!negotiated) {
        if (error)
            *error = "null negotiated format";
        return false;
    }
    if (!validate_format(requested, error))
        return false;
    if (supported.empty()) {
        if (error)
            *error = "audio device advertises no supported formats";
        return false;
    }
    for (const auto& candidate : supported) {
        if (candidate.sample_rate == requested.sample_rate &&
            candidate.channels == requested.channels && candidate.format == requested.format &&
            candidate.frames_per_buffer == requested.frames_per_buffer) {
            *negotiated = candidate;
            return true;
        }
    }
    for (const auto& candidate : supported) {
        if (candidate.sample_rate == requested.sample_rate &&
            candidate.channels == requested.channels && candidate.format == requested.format) {
            *negotiated = candidate;
            return true;
        }
    }
    for (const auto& candidate : supported) {
        if (candidate.sample_rate == requested.sample_rate &&
            candidate.format == requested.format) {
            *negotiated = candidate;
            return true;
        }
    }
    for (const auto& candidate : supported) {
        if (candidate.sample_rate == requested.sample_rate) {
            *negotiated = candidate;
            return true;
        }
    }
    if (error)
        *error = "no supported audio format matches the requested sample rate";
    return false;
}

bool convert_samples(const void* src, const platform::AudioFormat& src_format, void* dst,
                     const platform::AudioFormat& dst_format, size_t frames, std::string* error) {
    if (!src || !dst) {
        if (error)
            *error = "null audio conversion buffer";
        return false;
    }
    size_t src_frame = frame_size(src_format);
    size_t dst_frame = frame_size(dst_format);
    if (src_frame == 0 || dst_frame == 0 || src_format.channels > kMaxChannels ||
        dst_format.channels > kMaxChannels) {
        if (error)
            *error = "invalid audio conversion format";
        return false;
    }
    if (frames == 0)
        return true;
    if (frames > kMaxFramesPerWrite) {
        if (error)
            *error = "audio conversion exceeds the frame ceiling";
        return false;
    }
    const uint8_t* input = static_cast<const uint8_t*>(src);
    uint8_t* output = static_cast<uint8_t*>(dst);
    const uint32_t src_sample = bytes_per_sample(src_format.format);
    const uint32_t dst_sample = bytes_per_sample(dst_format.format);
    float samples[kMaxChannels] = {0};
    float mapped[kMaxChannels] = {0};
    for (size_t frame = 0; frame < frames; ++frame) {
        const uint8_t* src_frame_ptr = input + frame * src_frame;
        for (uint16_t channel = 0; channel < src_format.channels; ++channel)
            samples[channel] = read_sample(src_frame_ptr + channel * src_sample, src_format.format);

        std::memset(mapped, 0, sizeof(mapped));
        if (src_format.channels == dst_format.channels) {
            for (uint16_t channel = 0; channel < dst_format.channels; ++channel)
                mapped[channel] = samples[channel];
        } else if (src_format.channels == 1) {
            for (uint16_t channel = 0; channel < dst_format.channels; ++channel)
                mapped[channel] = samples[0];
        } else if (dst_format.channels == 1) {
            float sum = 0;
            for (uint16_t channel = 0; channel < src_format.channels; ++channel)
                sum += samples[channel];
            mapped[0] = sum / static_cast<float>(src_format.channels);
        } else {
            uint16_t common = std::min(src_format.channels, dst_format.channels);
            for (uint16_t channel = 0; channel < common; ++channel)
                mapped[channel] = samples[channel];
        }

        uint8_t* dst_frame_ptr = output + frame * dst_frame;
        for (uint16_t channel = 0; channel < dst_format.channels; ++channel)
            write_sample(dst_frame_ptr + channel * dst_sample, dst_format.format, mapped[channel]);
    }
    return true;
}

bool map_channels(const void* src, uint16_t src_channels, void* dst, uint16_t dst_channels,
                  size_t frames, platform::SampleFormat format, std::string* error) {
    platform::AudioFormat src_format{48000, src_channels, format, 256};
    platform::AudioFormat dst_format{48000, dst_channels, format, 256};
    return convert_samples(src, src_format, dst, dst_format, frames, error);
}

AudioEngine::AudioEngine(std::unique_ptr<platform::AudioDevice> device)
    : device_(std::move(device)) {
    if (!device_)
        device_ = platform::create_null_audio_device();
}

AudioEngine::~AudioEngine() {
    std::string ignored;
    if (device_->state() == platform::AudioDeviceState::kStarted)
        device_->stop(&ignored);
    if (device_->state() != platform::AudioDeviceState::kClosed)
        device_->close(&ignored);
}

bool AudioEngine::initialize(const platform::AudioFormat& requested, std::string* error) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!validate_format(requested, error)) {
        ++errors_;
        return false;
    }
    if (device_->state() == platform::AudioDeviceState::kStarted) {
        if (error)
            *error = "cannot reconfigure a started audio engine";
        ++errors_;
        return false;
    }
    const auto& info = device_->info();
    if (requested.sample_rate < info.min_sample_rate ||
        requested.sample_rate > info.max_sample_rate) {
        if (error)
            *error = "requested sample rate is outside the device range";
        ++errors_;
        return false;
    }
    if (info.max_channels == 0) {
        if (error)
            *error = "audio device advertises no channels";
        ++errors_;
        return false;
    }
    uint16_t negotiated_channels = std::min<uint16_t>(requested.channels, info.max_channels);
    std::vector<platform::AudioFormat> supported;
    for (auto format : info.formats) {
        supported.push_back(
            {requested.sample_rate, negotiated_channels, format, requested.frames_per_buffer});
    }
    platform::AudioFormat negotiated;
    if (!negotiate_format(supported, requested, &negotiated, error)) {
        ++errors_;
        return false;
    }
    source_format_ = requested;
    format_ = negotiated;
    if (!device_->open(format_, error)) {
        ++errors_;
        return false;
    }
    frames_submitted_ = 0;
    frames_written_ = 0;
    conversions_ = 0;
    channel_maps_ = 0;
    return true;
}

bool AudioEngine::start(std::string* error) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!device_->start(error)) {
        ++errors_;
        return false;
    }
    return true;
}

bool AudioEngine::stop(std::string* error) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!device_->stop(error)) {
        ++errors_;
        return false;
    }
    idle_.notify_all();
    return true;
}

bool AudioEngine::close(std::string* error) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!device_->close(error)) {
        ++errors_;
        return false;
    }
    return true;
}

bool AudioEngine::write_frames(const void* data, size_t frames, std::string* error) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (device_->state() != platform::AudioDeviceState::kStarted) {
        if (error)
            *error = "audio engine is not started";
        ++errors_;
        return false;
    }
    if (frames == 0)
        return true;
    if (frames > kMaxFramesPerWrite) {
        if (error)
            *error = "audio write exceeds the frame ceiling";
        ++errors_;
        return false;
    }
    size_t src_frame = frame_size(source_format_);
    size_t dst_frame = frame_size(format_);
    if (src_frame == 0 || dst_frame == 0) {
        if (error)
            *error = "audio format is not initialized";
        ++errors_;
        return false;
    }
    if (frames > kMaxStagingBytes / dst_frame) {
        if (error)
            *error = "audio write exceeds the staging buffer ceiling";
        ++errors_;
        return false;
    }
    if (!data && frames > 0) {
        if (error)
            *error = "null audio buffer";
        ++errors_;
        return false;
    }

    bool needs_conversion = source_format_.format != format_.format;
    bool needs_mapping = source_format_.channels != format_.channels;
    frames_submitted_ += frames;
    if (needs_conversion || needs_mapping) {
        size_t staging_size = frames * dst_frame;
        staging_.resize(staging_size);
        if (!convert_samples(data, source_format_, staging_.data(), format_, frames, error)) {
            ++errors_;
            return false;
        }
        if (needs_conversion)
            ++conversions_;
        if (needs_mapping)
            ++channel_maps_;
        if (!device_->write(staging_.data(), staging_.size(), error)) {
            ++errors_;
            return false;
        }
    } else {
        if (!device_->write(data, frames * src_frame, error)) {
            ++errors_;
            return false;
        }
    }
    frames_written_ += frames;
    return true;
}

bool AudioEngine::flush(std::string* /*error*/) {
    // The null sink completes writes synchronously; the mutex serializes
    // writers. A future asynchronous backend must implement real drain/wait.
    std::lock_guard<std::mutex> lock(mutex_);
    idle_.notify_all();
    return true;
}

platform::AudioDeviceState AudioEngine::state() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return device_->state();
}

const platform::AudioDeviceInfo& AudioEngine::device_info() const {
    return device_->info();
}

AudioStatistics AudioEngine::statistics() const {
    std::lock_guard<std::mutex> lock(mutex_);
    AudioStatistics stats;
    stats.state = device_->state();
    stats.frames_submitted = frames_submitted_;
    stats.frames_written = frames_written_;
    stats.conversions = conversions_;
    stats.channel_maps = channel_maps_;
    stats.errors = errors_;
    stats.hardware_output = device_->info().hardware_output;
    return stats;
}

bool AudioEngine::hardware_output() const {
    return device_->info().hardware_output;
}

std::string AudioEngine::describe() const {
    std::lock_guard<std::mutex> lock(mutex_);
    char line[256];
    std::snprintf(
        line, sizeof(line), "audio: device=%s rate=%u channels=%u format=%u frames=%llu hw=%s",
        device_->info().name.c_str(), format_.sample_rate, static_cast<unsigned>(format_.channels),
        static_cast<unsigned>(format_.format), static_cast<unsigned long long>(frames_written_),
        device_->info().hardware_output ? "yes" : "no");
    return line;
}

} // namespace audio
} // namespace android
} // namespace ps5droid
