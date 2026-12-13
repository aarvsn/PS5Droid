// PS5Droid - graphics and audio architecture tests.
#include "test_framework.h"

#include <atomic>
#include <chrono>
#include <cstring>
#include <memory>
#include <thread>
#include <vector>

#include "android/audio_runtime.h"
#include "android/graphics_runtime.h"
#include "platform/audio.h"

using namespace ps5droid::android;
using namespace ps5droid::android::audio;
using namespace ps5droid::android::graphics;
using namespace ps5droid::platform;

namespace {

class RestrictedAudioDevice : public AudioDevice {
  public:
    RestrictedAudioDevice(uint16_t max_channels, std::vector<SampleFormat> formats)
        : inner_(create_null_audio_device()) {
        info_ = inner_->info();
        info_.name = "restricted-test-device";
        info_.max_channels = max_channels;
        info_.formats = std::move(formats);
    }

    const AudioDeviceInfo& info() const override { return info_; }
    bool open(const AudioFormat& format, std::string* error) override {
        return inner_->open(format, error);
    }
    bool start(std::string* error) override { return inner_->start(error); }
    bool stop(std::string* error) override { return inner_->stop(error); }
    bool close(std::string* error) override { return inner_->close(error); }
    bool write(const void* data, size_t bytes, std::string* error) override {
        return inner_->write(data, bytes, error);
    }
    AudioDeviceState state() const override { return inner_->state(); }
    const AudioFormat& format() const override { return inner_->format(); }
    uint64_t frames_written() const override { return inner_->frames_written(); }
    uint64_t underruns() const override { return inner_->underruns(); }

  private:
    std::unique_ptr<AudioDevice> inner_;
    AudioDeviceInfo info_;
};

} // namespace

PS5DROID_TEST(audio_format_validation_and_negotiation) {
    AudioFormat format{48000, 2, SampleFormat::kS16, 256};
    std::string error;
    CHECK_MSG(audio::validate_format(format, &error), error.c_str());
    CHECK_MSG(audio::frame_size(format) == 4, "stereo S16 frame size mismatch");
    CHECK_MSG(audio::frame_size({48000, 6, SampleFormat::kF32, 256}) == 24,
              "5.1 F32 frame size mismatch");
    CHECK_MSG(audio::bytes_per_sample(SampleFormat::kU8) == 1, "U8 sample size mismatch");
    CHECK_MSG(audio::bytes_per_sample(SampleFormat::kS16) == 2, "S16 sample size mismatch");
    CHECK_MSG(audio::bytes_per_sample(SampleFormat::kS32) == 4, "S32 sample size mismatch");
    CHECK_MSG(audio::bytes_per_sample(SampleFormat::kF32) == 4, "F32 sample size mismatch");
    CHECK_MSG(!audio::validate_format({0, 2, SampleFormat::kS16, 256}, &error), "zero rate");
    CHECK_MSG(!audio::validate_format({48000, 0, SampleFormat::kS16, 256}, &error),
              "zero channels");
    CHECK_MSG(!audio::validate_format({48000, 2, SampleFormat::kUnknown, 256}, &error),
              "unknown format");
    CHECK_MSG(!audio::validate_format({48000, 2, SampleFormat::kS16, 0}, &error), "zero frames");

    std::vector<AudioFormat> supported = {
        {44100, 2, SampleFormat::kS16, 256},
        {48000, 2, SampleFormat::kF32, 512},
        {48000, 2, SampleFormat::kS16, 256},
    };
    AudioFormat negotiated;
    CHECK_MSG(audio::negotiate_format(supported, {48000, 2, SampleFormat::kS16, 256}, &negotiated,
                                      &error),
              error.c_str());
    CHECK_MSG(negotiated.format == SampleFormat::kS16, "exact negotiation mismatch");
    CHECK_MSG(audio::negotiate_format(supported, {48000, 2, SampleFormat::kS16, 128}, &negotiated,
                                      &error),
              error.c_str());
    CHECK_MSG(negotiated.frames_per_buffer == 256, "frame negotiation mismatch");
    CHECK_MSG(
        audio::negotiate_format(supported, {48000, 2, SampleFormat::kU8, 256}, &negotiated, &error),
        error.c_str());
    CHECK_MSG(negotiated.format == SampleFormat::kF32, "format negotiation mismatch");
    CHECK_MSG(!audio::negotiate_format(supported, {22050, 2, SampleFormat::kS16, 256}, &negotiated,
                                       &error),
              "unmatched rate accepted");
}

PS5DROID_TEST(audio_sample_conversion_and_channel_mapping) {
    std::string error;
    const uint8_t u8[] = {0, 128, 255};
    int16_t s16[3] = {0, 0, 0};
    CHECK_MSG(audio::convert_samples(u8, {48000, 1, SampleFormat::kU8, 256}, s16,
                                     {48000, 1, SampleFormat::kS16, 256}, 3, &error),
              error.c_str());
    CHECK_MSG(s16[0] == -32768 && s16[1] == 0 && s16[2] == 32512, "U8->S16 conversion mismatch");

    const int16_t stereo[] = {16384, 16384, -16384, -16384};
    int16_t mono[2] = {0, 0};
    CHECK_MSG(audio::convert_samples(stereo, {48000, 2, SampleFormat::kS16, 256}, mono,
                                     {48000, 1, SampleFormat::kS16, 256}, 2, &error),
              error.c_str());
    CHECK_MSG(mono[0] == 16384 && mono[1] == -16384, "stereo->mono downmix mismatch");

    uint8_t stereo_u8[6] = {0};
    CHECK_MSG(audio::map_channels(u8, 1, stereo_u8, 2, 3, SampleFormat::kU8, &error),
              error.c_str());
    const uint8_t expected[] = {0, 0, 128, 128, 255, 255};
    CHECK_MSG(std::memcmp(stereo_u8, expected, sizeof(expected)) == 0,
              "mono->stereo mapping mismatch");

    const float f32[] = {0.5f, -0.5f, 0.25f, -0.25f};
    int16_t f32_to_s16[4] = {0};
    CHECK_MSG(audio::convert_samples(f32, {48000, 2, SampleFormat::kF32, 256}, f32_to_s16,
                                     {48000, 2, SampleFormat::kS16, 256}, 2, &error),
              error.c_str());
    CHECK_MSG(f32_to_s16[0] == 16384 && f32_to_s16[1] == -16384 && f32_to_s16[2] == 8192 &&
                  f32_to_s16[3] == -8192,
              "F32->S16 conversion mismatch");

    CHECK_MSG(!audio::convert_samples(nullptr, {48000, 1, SampleFormat::kU8, 256}, s16,
                                      {48000, 1, SampleFormat::kS16, 256}, 1, &error),
              "null conversion accepted");
}

PS5DROID_TEST(audio_engine_lifecycle_and_statistics) {
    AudioEngine engine;
    CHECK_MSG(!engine.hardware_output(), "null sink must not claim hardware output");
    CHECK_MSG(engine.device_info().name == "host-null-sink", "device name mismatch");
    CHECK_MSG(engine.state() == AudioDeviceState::kClosed, "initial state mismatch");

    std::string error;
    CHECK_MSG(!engine.initialize({4000, 2, SampleFormat::kS16, 256}, &error),
              "out-of-range sample rate accepted");
    CHECK_MSG(engine.initialize({48000, 2, SampleFormat::kS16, 256}, &error), error.c_str());
    CHECK_MSG(engine.state() == AudioDeviceState::kOpen, "open state mismatch");
    CHECK_MSG(!engine.write_frames(nullptr, 1, &error), "write before start accepted");
    CHECK_MSG(engine.start(&error), error.c_str());
    CHECK_MSG(engine.state() == AudioDeviceState::kStarted, "started state mismatch");
    CHECK_MSG(!engine.initialize({44100, 2, SampleFormat::kS16, 256}, &error),
              "reconfigure while started accepted");

    std::vector<int16_t> pcm(2 * 256, 0);
    CHECK_MSG(engine.write_frames(pcm.data(), 256, &error), error.c_str());
    AudioStatistics stats = engine.statistics();
    CHECK_MSG(stats.frames_submitted == 256 && stats.frames_written == 256,
              "frame accounting mismatch");
    CHECK_MSG(stats.conversions == 0 && stats.channel_maps == 0, "unexpected conversion");
    CHECK_MSG(stats.errors >= 2, "error accounting mismatch");
    CHECK_MSG(engine.flush(&error), error.c_str());
    CHECK_MSG(!engine.close(&error), "close while started accepted");
    CHECK_MSG(engine.stop(&error), error.c_str());
    CHECK_MSG(engine.close(&error), error.c_str());
    CHECK_MSG(engine.state() == AudioDeviceState::kClosed, "closed state mismatch");
    CHECK_MSG(engine.describe().find("host-null-sink") != std::string::npos, "describe mismatch");
}

PS5DROID_TEST(audio_engine_converts_and_maps_channels) {
    AudioEngine engine(
        std::make_unique<RestrictedAudioDevice>(2, std::vector<SampleFormat>{SampleFormat::kS16}));
    std::string error;
    CHECK_MSG(engine.initialize({48000, 4, SampleFormat::kU8, 256}, &error), error.c_str());
    CHECK_MSG(engine.format().channels == 2, "negotiated channel count mismatch");
    CHECK_MSG(engine.format().format == SampleFormat::kS16, "negotiated format mismatch");
    CHECK_MSG(engine.source_format().channels == 4, "source channel count mismatch");
    CHECK_MSG(engine.start(&error), error.c_str());
    const uint8_t frames[4 * 4] = {0,  255, 128, 128, 255, 0,   128, 128,
                                   64, 192, 128, 128, 128, 128, 0,   255};
    CHECK_MSG(engine.write_frames(frames, 4, &error), error.c_str());
    AudioStatistics stats = engine.statistics();
    CHECK_MSG(stats.frames_written == 4, "converted frame accounting mismatch");
    CHECK_MSG(stats.conversions == 1 && stats.channel_maps == 1,
              "conversion/channel-map accounting mismatch");
    CHECK_MSG(engine.describe().find("restricted-test-device") != std::string::npos,
              "restricted device describe mismatch");
}

PS5DROID_TEST(audio_null_device_validates_writes) {
    auto device = create_null_audio_device();
    std::string error;
    CHECK_MSG(!device->write(nullptr, 0, &error), "write before open accepted");
    CHECK_MSG(device->open({48000, 2, SampleFormat::kS16, 256}, &error), error.c_str());
    CHECK_MSG(!device->write(nullptr, 4, &error), "write before start accepted");
    CHECK_MSG(device->start(&error), error.c_str());
    CHECK_MSG(!device->write(nullptr, 1, &error), "null write accepted");
    CHECK_MSG(!device->write("x", 3, &error), "unaligned write accepted");
    const int16_t pcm[2] = {0, 0};
    CHECK_MSG(device->write(pcm, sizeof(pcm), &error), error.c_str());
    CHECK_MSG(device->frames_written() == 1, "device frame accounting mismatch");
    CHECK_MSG(device->underruns() == 0, "null sink underrun accounting mismatch");
    CHECK_MSG(device->stop(&error), error.c_str());
    CHECK_MSG(device->close(&error), error.c_str());
    CHECK_MSG(device->state() == AudioDeviceState::kClosed, "device close state mismatch");

    std::unique_ptr<AudioBackend> legacy(create_host_audio());
    CHECK_MSG(legacy->open_output(48000, 2) == AudioStatus::kUnsupported,
              "legacy audio probe must be unsupported");
    CHECK_MSG(legacy->unsupported_reason()[0] != '\0', "legacy audio reason missing");
}

PS5DROID_TEST(graphics_capabilities_are_honest) {
    GraphicsCapabilities caps = graphics::probe_capabilities();
    CHECK_MSG(caps.vulkan_driver_supported, "PS5_Vulkan support must be reported");
    CHECK_MSG(!caps.vulkan_rendering_available, "host rendering must not be claimed");
    CHECK_MSG(!caps.hardware_composer_available, "HWC must not be claimed");
    CHECK_MSG(!caps.surfaceflinger_available, "SurfaceFlinger must not be claimed");
    CHECK_MSG(caps.max_frames_in_flight == 3, "frame-in-flight count mismatch");
    CHECK_MSG(caps.vulkan_status.find("VULKAN") != std::string::npos, "vulkan status missing");
    CHECK_MSG(caps.note.find("no Vulkan rendering") != std::string::npos,
              "capability note mismatch");
    graphics::GraphicsRuntime runtime;
    CHECK_MSG(runtime.describe().find("rendering=no") != std::string::npos,
              "runtime describe mismatch");
    CHECK_MSG(runtime.create_device() != nullptr, "device factory failed");
    CHECK_MSG(runtime.create_composer() != nullptr, "composer factory failed");
}

PS5DROID_TEST(android_surface_buffer_lifecycle) {
    graphics::AndroidSurface surface({1920, 1080, graphics::PixelFormat::kRgba8Unorm, 3});
    CHECK_MSG(surface.buffers().size() == 3, "surface buffer count mismatch");
    CHECK_MSG(surface.buffers()[0].stride == 7680, "surface stride mismatch");
    CHECK_MSG(surface.buffers()[0].size == 7680ull * 1080, "surface buffer size mismatch");
    std::string error;
    uint32_t first = 0, second = 0, third = 0, extra = 0;
    CHECK_MSG(surface.queue_buffer(&first, &error) == graphics::GraphicsStatus::kOk, error.c_str());
    CHECK_MSG(surface.queue_buffer(&second, &error) == graphics::GraphicsStatus::kOk,
              error.c_str());
    CHECK_MSG(surface.queue_buffer(&third, &error) == graphics::GraphicsStatus::kOk, error.c_str());
    CHECK_MSG(surface.queue_buffer(&extra, &error) == graphics::GraphicsStatus::kOutOfResources,
              "fourth buffer accepted");
    CHECK_MSG(surface.queued_count() == 3, "queued count mismatch");
    CHECK_MSG(surface.configure({1280, 720, graphics::PixelFormat::kRgba8Unorm, 2}, &error) ==
                  graphics::GraphicsStatus::kInvalidState,
              "reconfigure with queued buffers accepted");
    uint32_t acquired = 0;
    CHECK_MSG(surface.acquire_buffer(&acquired, &error) == graphics::GraphicsStatus::kOk,
              error.c_str());
    CHECK_MSG(acquired == first, "acquire order mismatch");
    CHECK_MSG(surface.acquired_count() == 1, "acquired count mismatch");
    CHECK_MSG(surface.present_buffer(acquired, &error) == graphics::GraphicsStatus::kOk,
              error.c_str());
    CHECK_MSG(surface.presented_count() == 1, "presented count mismatch");
    CHECK_MSG(surface.present_buffer(acquired, &error) == graphics::GraphicsStatus::kInvalidState,
              "double present accepted");
    CHECK_MSG(surface.present_buffer(999, &error) == graphics::GraphicsStatus::kNotFound,
              "unknown buffer accepted");
    CHECK_MSG(surface.queue_buffer(&extra, &error) == graphics::GraphicsStatus::kOk,
              "released buffer was not reusable");
    CHECK_MSG(surface.acquire_buffer(&acquired, &error) == graphics::GraphicsStatus::kOk,
              error.c_str());
    CHECK_MSG(surface.present_buffer(acquired, &error) == graphics::GraphicsStatus::kOk,
              error.c_str());
    CHECK_MSG(surface.describe().find("surface 1920x1080") != std::string::npos,
              "surface describe mismatch");

    graphics::AndroidSurface invalid({0, 1080, graphics::PixelFormat::kRgba8Unorm, 3});
    CHECK_MSG(invalid.buffers().empty(), "invalid surface must have no buffers");
    CHECK_MSG(invalid.queue_buffer(&first, &error) == graphics::GraphicsStatus::kOutOfResources,
              "invalid surface queued a buffer");
}

PS5DROID_TEST(vulkan_validation_device_state_machine) {
    auto device = graphics::create_validation_vulkan_device();
    std::string error;
    CHECK_MSG(device->state() == graphics::VulkanDeviceState::kUninitialized, "initial state");
    CHECK_MSG(device->initialize({"validation", 10400, 3}, &error) == graphics::GraphicsStatus::kOk,
              error.c_str());
    CHECK_MSG(device->state() == graphics::VulkanDeviceState::kInitialized, "initialized state");
    CHECK_MSG(device->initialize({"again", 10400, 3}, &error) ==
                  graphics::GraphicsStatus::kInvalidState,
              "double initialize accepted");
    CHECK_MSG(device->create_swapchain({800, 600, graphics::PixelFormat::kRgba8Unorm, 3}, &error) ==
                  graphics::GraphicsStatus::kOk,
              error.c_str());
    CHECK_MSG(device->state() == graphics::VulkanDeviceState::kSwapchainReady, "swapchain state");
    CHECK_MSG(device->image_count() == 3, "image count mismatch");
    uint32_t a = 0, b = 0, c = 0, d = 0;
    CHECK_MSG(device->acquire_next_image(&a, &error) == graphics::GraphicsStatus::kOk,
              error.c_str());
    CHECK_MSG(device->acquire_next_image(&b, &error) == graphics::GraphicsStatus::kOk,
              error.c_str());
    CHECK_MSG(device->acquire_next_image(&c, &error) == graphics::GraphicsStatus::kOk,
              error.c_str());
    CHECK_MSG(device->acquire_next_image(&d, &error) == graphics::GraphicsStatus::kOutOfResources,
              "all images acquired accepted");
    CHECK_MSG(device->present(a, &error) == graphics::GraphicsStatus::kOk, error.c_str());
    CHECK_MSG(device->present(a, &error) == graphics::GraphicsStatus::kInvalidState,
              "double present accepted");
    CHECK_MSG(device->present(99, &error) == graphics::GraphicsStatus::kInvalidArgument,
              "out-of-range present accepted");
    CHECK_MSG(device->wait_idle(&error) == graphics::GraphicsStatus::kOk, error.c_str());
    CHECK_MSG(device->acquire_next_image(&a, &error) == graphics::GraphicsStatus::kOk,
              error.c_str());
    CHECK_MSG(device->present(a, &error) == graphics::GraphicsStatus::kOk, error.c_str());
    CHECK_MSG(device->create_swapchain({800, 600, graphics::PixelFormat::kRgba8Unorm, 4}, &error) ==
                  graphics::GraphicsStatus::kInvalidArgument,
              "oversized swapchain accepted");
}

PS5DROID_TEST(hardware_composer_and_composition_model) {
    auto hwc = graphics::create_validation_hardware_composer();
    std::string error;
    CHECK_MSG(hwc->add_display({1, 1920, 1080, true}, &error) == graphics::GraphicsStatus::kOk,
              error.c_str());
    CHECK_MSG(hwc->add_display({1, 1920, 1080, true}, &error) ==
                  graphics::GraphicsStatus::kInvalidArgument,
              "duplicate display accepted");
    CHECK_MSG(hwc->display_count() == 1, "display count mismatch");
    std::vector<graphics::HwcLayer> layers = {{1, 10, 0, true}, {1, 11, 1, true}};
    CHECK_MSG(hwc->set_layers(1, layers, &error) == graphics::GraphicsStatus::kOk, error.c_str());
    CHECK_MSG(hwc->set_layers(1, {{1, 10, 0, true}, {1, 11, 0, true}}, &error) ==
                  graphics::GraphicsStatus::kInvalidArgument,
              "duplicate z-order accepted");
    graphics::HwcCommitResult result = hwc->commit(1);
    CHECK_MSG(result.committed && result.layers_presented == 2, "HWC commit mismatch");
    CHECK_MSG(!result.hardware_composer, "validation HWC must not claim hardware");
    CHECK_MSG(!hwc->is_hardware(), "validation HWC reported hardware");
    CHECK_MSG(hwc->remove_display(1, &error) == graphics::GraphicsStatus::kOk, error.c_str());
    CHECK_MSG(!hwc->commit(1).committed, "missing display commit succeeded");

    graphics::CompositionEngine engine;
    CHECK_MSG(engine.add_display({2, 1280, 720, true}, &error) == graphics::GraphicsStatus::kOk,
              error.c_str());
    auto surface = std::make_shared<graphics::AndroidSurface>(
        graphics::SurfaceConfig{1280, 720, graphics::PixelFormat::kRgba8Unorm, 2});
    CHECK_MSG(engine.register_surface(10, surface, &error) == graphics::GraphicsStatus::kOk,
              error.c_str());
    CHECK_MSG(engine.register_surface(10, surface, &error) ==
                  graphics::GraphicsStatus::kInvalidArgument,
              "duplicate surface accepted");
    CHECK_MSG(engine.set_layer(2, 10, 0, true, &error) == graphics::GraphicsStatus::kOk,
              error.c_str());
    CHECK_MSG(engine.layer_count(2) == 1, "composition layer count mismatch");
    graphics::HwcCommitResult composed = engine.compose(2);
    CHECK_MSG(composed.committed && composed.layers_presented == 1, "composition commit mismatch");
    CHECK_MSG(!composed.hardware_composer, "composition must not claim hardware");
    CHECK_MSG(engine.set_layer(2, 99, 1, true, &error) == graphics::GraphicsStatus::kNotFound,
              "unregistered surface layer accepted");
    CHECK_MSG(engine.unregister_surface(10, &error) == graphics::GraphicsStatus::kOk,
              error.c_str());
    CHECK_MSG(engine.layer_count(2) == 0, "unregister did not remove the layer");
    CHECK_MSG(engine.unregister_surface(10, &error) == graphics::GraphicsStatus::kNotFound,
              "double surface unregister accepted");
}

PS5DROID_TEST(fence_synchronization) {
    graphics::Fence fence;
    CHECK_MSG(!fence.is_signaled(), "new fence must be unsignaled");
    CHECK_MSG(fence.wait(0) == graphics::GraphicsStatus::kTimeout, "unsignaled wait(0) mismatch");
    CHECK_MSG(fence.wait(5) == graphics::GraphicsStatus::kTimeout, "unsignaled wait mismatch");
    std::atomic<bool> signaled{false};
    std::thread thread([&]() {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        fence.signal();
        signaled = true;
    });
    CHECK_MSG(fence.wait(2000) == graphics::GraphicsStatus::kOk,
              "fence wait did not observe signal");
    thread.join();
    CHECK_MSG(signaled && fence.is_signaled(), "fence signal mismatch");
    fence.reset();
    CHECK_MSG(!fence.is_signaled(), "fence reset mismatch");
    fence.signal();
    CHECK_MSG(fence.wait(0) == graphics::GraphicsStatus::kOk, "signaled wait(0) mismatch");
}
