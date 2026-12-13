// PS5Droid - graphics runtime architecture.
//
// Host-validatable Vulkan device, Android surface/buffer, Hardware Composer
// and composition-model interfaces plus synchronization primitives. The host
// implementations are explicitly validation backends: they model state,
// resource ownership and errors, and report that no rendering/HWC hardware is
// present. They are not fake renderers. PS5_Vulkan support is reported through
// android/vulkan_driver.h, never claimed as execution.
#pragma once

#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace ps5droid {
namespace android {
namespace graphics {

enum class GraphicsStatus {
    kOk,
    kInvalidArgument,
    kInvalidState,
    kOutOfResources,
    kUnsupported,
    kTimeout,
    kDeviceLost,
    kNotFound,
};

const char* graphics_status_name(GraphicsStatus status);

enum class PixelFormat {
    kUnknown,
    kRgba8Unorm,
    kRgb10a2,
    kRgba16Float,
};

uint32_t bytes_per_pixel(PixelFormat format);

struct GraphicsCapabilities {
    bool vulkan_driver_supported = false;
    bool vulkan_driver_linked = false;
    bool vulkan_rendering_available = false;
    bool hardware_composer_available = false;
    bool surfaceflinger_available = false;
    uint32_t max_frames_in_flight = 3;
    std::string vulkan_status;
    std::string note;
};

GraphicsCapabilities probe_capabilities();

// ---------------------------------------------------------------------------
// Android surface / buffer queue
// ---------------------------------------------------------------------------

struct SurfaceConfig {
    uint32_t width = 0;
    uint32_t height = 0;
    PixelFormat format = PixelFormat::kUnknown;
    uint32_t buffer_count = 3;
};

enum class BufferState {
    kFree,
    kQueued,
    kAcquired,
};

struct SurfaceBuffer {
    uint32_t id = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t stride = 0;
    PixelFormat format = PixelFormat::kUnknown;
    size_t size = 0;
    BufferState state = BufferState::kFree;
};

class AndroidSurface {
  public:
    explicit AndroidSurface(SurfaceConfig config);

    GraphicsStatus configure(const SurfaceConfig& config, std::string* error);
    GraphicsStatus queue_buffer(uint32_t* buffer_id, std::string* error);
    GraphicsStatus acquire_buffer(uint32_t* buffer_id, std::string* error);
    GraphicsStatus present_buffer(uint32_t buffer_id, std::string* error);

    const SurfaceConfig& config() const { return config_; }
    const std::vector<SurfaceBuffer>& buffers() const { return buffers_; }
    size_t queued_count() const;
    size_t acquired_count() const;
    size_t presented_count() const;
    std::string describe() const;

  private:
    static GraphicsStatus validate_config(const SurfaceConfig& config, std::string* error);

    mutable std::mutex mutex_;
    SurfaceConfig config_;
    std::vector<SurfaceBuffer> buffers_;
    uint64_t presented_ = 0;
};

// ---------------------------------------------------------------------------
// Vulkan device abstraction
// ---------------------------------------------------------------------------

struct VulkanDeviceInfo {
    std::string name;
    uint32_t api_version = 0; // major*10000 + minor*100 + patch
    uint32_t max_images = 3;
};

struct SwapchainConfig {
    uint32_t width = 0;
    uint32_t height = 0;
    PixelFormat format = PixelFormat::kUnknown;
    uint32_t image_count = 3;
};

enum class VulkanDeviceState {
    kUninitialized,
    kInitialized,
    kSwapchainReady,
    kDeviceLost,
};

class VulkanDevice {
  public:
    virtual ~VulkanDevice() = default;
    virtual GraphicsStatus initialize(const VulkanDeviceInfo& info, std::string* error) = 0;
    virtual GraphicsStatus create_swapchain(const SwapchainConfig& config, std::string* error) = 0;
    virtual GraphicsStatus acquire_next_image(uint32_t* image_index, std::string* error) = 0;
    virtual GraphicsStatus present(uint32_t image_index, std::string* error) = 0;
    virtual GraphicsStatus wait_idle(std::string* error) = 0;
    virtual VulkanDeviceState state() const = 0;
    virtual const VulkanDeviceInfo& info() const = 0;
    virtual const SwapchainConfig& swapchain() const = 0;
    virtual size_t image_count() const = 0;
};

// Host validation device. No Vulkan driver is loaded and no rendering occurs.
std::unique_ptr<VulkanDevice> create_validation_vulkan_device();

// ---------------------------------------------------------------------------
// Hardware Composer abstraction
// ---------------------------------------------------------------------------

struct HwcDisplay {
    uint32_t id = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    bool connected = true;
};

struct HwcLayer {
    uint32_t display_id = 0;
    uint32_t surface_id = 0;
    int32_t z_order = 0;
    bool visible = true;
};

struct HwcCommitResult {
    bool committed = false;
    uint32_t layers_presented = 0;
    bool hardware_composer = false;
    std::string detail;
};

class HardwareComposer {
  public:
    virtual ~HardwareComposer() = default;
    virtual GraphicsStatus add_display(const HwcDisplay& display, std::string* error) = 0;
    virtual GraphicsStatus remove_display(uint32_t display_id, std::string* error) = 0;
    virtual GraphicsStatus set_layers(uint32_t display_id, const std::vector<HwcLayer>& layers,
                                      std::string* error) = 0;
    virtual HwcCommitResult commit(uint32_t display_id) = 0;
    virtual size_t display_count() const = 0;
    virtual bool is_hardware() const = 0;
};

std::unique_ptr<HardwareComposer> create_validation_hardware_composer();

// ---------------------------------------------------------------------------
// SurfaceFlinger composition research model
// ---------------------------------------------------------------------------

class CompositionEngine {
  public:
    explicit CompositionEngine(
        std::unique_ptr<HardwareComposer> composer = create_validation_hardware_composer());
    ~CompositionEngine() = default;
    CompositionEngine(const CompositionEngine&) = delete;
    CompositionEngine& operator=(const CompositionEngine&) = delete;

    GraphicsStatus add_display(const HwcDisplay& display, std::string* error);
    GraphicsStatus register_surface(uint32_t surface_id, std::shared_ptr<AndroidSurface> surface,
                                    std::string* error);
    GraphicsStatus unregister_surface(uint32_t surface_id, std::string* error);
    GraphicsStatus set_layer(uint32_t display_id, uint32_t surface_id, int32_t z_order,
                             bool visible, std::string* error);
    GraphicsStatus clear_layers(uint32_t display_id, std::string* error);
    HwcCommitResult compose(uint32_t display_id);

    size_t surface_count() const;
    size_t layer_count(uint32_t display_id) const;
    const HardwareComposer& composer() const { return *composer_; }

  private:
    std::unique_ptr<HardwareComposer> composer_;
    mutable std::mutex mutex_;
    std::vector<std::shared_ptr<AndroidSurface>> surfaces_;
    std::vector<uint32_t> surface_ids_;
    std::vector<std::pair<uint32_t, std::vector<HwcLayer>>> layers_;
};

// ---------------------------------------------------------------------------
// Synchronization primitives
// ---------------------------------------------------------------------------

class Fence {
  public:
    explicit Fence(bool signaled = false);
    void signal();
    void reset();
    bool is_signaled() const;
    GraphicsStatus wait(uint32_t timeout_ms);

  private:
    mutable std::mutex mutex_;
    std::condition_variable condition_;
    bool signaled_ = false;
};

class GraphicsRuntime {
  public:
    GraphicsCapabilities capabilities() const { return probe_capabilities(); }
    std::unique_ptr<VulkanDevice> create_device() const {
        return create_validation_vulkan_device();
    }
    std::unique_ptr<HardwareComposer> create_composer() const {
        return create_validation_hardware_composer();
    }
    std::string describe() const;
};

} // namespace graphics
} // namespace android
} // namespace ps5droid
