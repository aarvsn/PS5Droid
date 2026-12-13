// PS5Droid - audio backends.
#include "platform/audio.h"

#include <algorithm>
#include <cstring>
#include <mutex>

namespace ps5droid {
namespace platform {

namespace {

constexpr size_t kMaxWriteBytes = 1u << 20;

size_t sample_bytes(SampleFormat format) {
    switch (format) {
    case SampleFormat::kU8:
        return 1;
    case SampleFormat::kS16:
        return 2;
    case SampleFormat::kS32:
        return 4;
    case SampleFormat::kF32:
        return 4;
    case SampleFormat::kUnknown:
        break;
    }
    return 0;
}

bool format_supported(const AudioDeviceInfo& info, SampleFormat format) {
    return std::find(info.formats.begin(), info.formats.end(), format) != info.formats.end();
}

class HostAudio : public AudioBackend {
  public:
    AudioStatus open_output(uint32_t /*sample_rate_hz*/, uint32_t /*channels*/) override {
        return AudioStatus::kUnsupported;
    }
    const char* unsupported_reason() const override {
        return "audio output is not implemented on any PS5Droid backend; "
               "PS5 path requires a libSceAudioOut design that does not "
               "exist yet";
    }
    const char* name() const override { return "host-null"; }
};

class NullAudioDevice : public AudioDevice {
  public:
    NullAudioDevice() {
        info_.name = "host-null-sink";
        info_.formats = {SampleFormat::kU8, SampleFormat::kS16, SampleFormat::kS32,
                         SampleFormat::kF32};
        info_.hardware_output = false;
    }

    const AudioDeviceInfo& info() const override { return info_; }

    bool open(const AudioFormat& format, std::string* error) override {
        std::lock_guard<std::mutex> lock(mutex_);
        if (state_ == AudioDeviceState::kStarted) {
            set_error(error, "cannot reconfigure a started audio device");
            return false;
        }
        if (format.sample_rate < info_.min_sample_rate ||
            format.sample_rate > info_.max_sample_rate) {
            set_error(error, "unsupported audio sample rate");
            return false;
        }
        if (format.channels == 0 || format.channels > info_.max_channels) {
            set_error(error, "unsupported audio channel count");
            return false;
        }
        if (!format_supported(info_, format.format) || sample_bytes(format.format) == 0) {
            set_error(error, "unsupported audio sample format");
            return false;
        }
        if (format.frames_per_buffer == 0 || format.frames_per_buffer > 4096) {
            set_error(error, "unsupported audio buffer size");
            return false;
        }
        format_ = format;
        frames_written_ = 0;
        state_ = AudioDeviceState::kOpen;
        return true;
    }

    bool start(std::string* error) override {
        std::lock_guard<std::mutex> lock(mutex_);
        if (state_ != AudioDeviceState::kOpen && state_ != AudioDeviceState::kStopped) {
            set_error(error, "audio device is not open");
            return false;
        }
        state_ = AudioDeviceState::kStarted;
        return true;
    }

    bool stop(std::string* error) override {
        std::lock_guard<std::mutex> lock(mutex_);
        if (state_ != AudioDeviceState::kStarted) {
            set_error(error, "audio device is not started");
            return false;
        }
        state_ = AudioDeviceState::kStopped;
        return true;
    }

    bool close(std::string* error) override {
        std::lock_guard<std::mutex> lock(mutex_);
        if (state_ == AudioDeviceState::kStarted) {
            set_error(error, "stop the audio device before closing it");
            return false;
        }
        format_ = AudioFormat{};
        state_ = AudioDeviceState::kClosed;
        return true;
    }

    bool write(const void* data, size_t bytes, std::string* error) override {
        std::lock_guard<std::mutex> lock(mutex_);
        if (state_ != AudioDeviceState::kStarted) {
            set_error(error, "audio device is not started");
            return false;
        }
        if (data == nullptr && bytes > 0) {
            set_error(error, "null audio buffer");
            return false;
        }
        if (bytes > kMaxWriteBytes) {
            set_error(error, "audio write exceeds the 1 MiB ceiling");
            return false;
        }
        size_t frame_size = static_cast<size_t>(format_.channels) * sample_bytes(format_.format);
        if (frame_size == 0 || bytes % frame_size != 0) {
            set_error(error, "audio write is not frame aligned");
            return false;
        }
        frames_written_ += bytes / frame_size;
        return true;
    }

    AudioDeviceState state() const override {
        std::lock_guard<std::mutex> lock(mutex_);
        return state_;
    }

    const AudioFormat& format() const override { return format_; }

    uint64_t frames_written() const override {
        std::lock_guard<std::mutex> lock(mutex_);
        return frames_written_;
    }

    uint64_t underruns() const override {
        std::lock_guard<std::mutex> lock(mutex_);
        return underruns_;
    }

  private:
    static void set_error(std::string* error, const char* message) {
        if (error)
            *error = message;
    }

    AudioDeviceInfo info_;
    mutable std::mutex mutex_;
    AudioDeviceState state_ = AudioDeviceState::kClosed;
    AudioFormat format_{};
    uint64_t frames_written_ = 0;
    uint64_t underruns_ = 0;
};

} // namespace

AudioBackend* create_host_audio() {
    return new HostAudio();
}

std::unique_ptr<AudioDevice> create_null_audio_device() {
    return std::make_unique<NullAudioDevice>();
}

} // namespace platform
} // namespace ps5droid
