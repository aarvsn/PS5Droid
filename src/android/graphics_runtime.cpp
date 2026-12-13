// PS5Droid - graphics runtime architecture (implementation).
#include "android/graphics_runtime.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>

#include "android/vulkan_driver.h"

namespace ps5droid {
namespace android {
namespace graphics {

namespace {

constexpr uint32_t kMaxDimension = 16384;
constexpr uint32_t kMaxBufferCount = 4;
constexpr size_t kMaxBufferBytes = 256u * 1024 * 1024;
constexpr size_t kMaxDisplays = 4;
constexpr size_t kMaxLayers = 16;
constexpr size_t kMaxSwapchainImages = 16;

bool valid_dimension(uint32_t value) {
    return value > 0 && value <= kMaxDimension;
}

} // namespace

const char* graphics_status_name(GraphicsStatus status) {
    switch (status) {
    case GraphicsStatus::kOk:
        return "OK";
    case GraphicsStatus::kInvalidArgument:
        return "INVALID_ARGUMENT";
    case GraphicsStatus::kInvalidState:
        return "INVALID_STATE";
    case GraphicsStatus::kOutOfResources:
        return "OUT_OF_RESOURCES";
    case GraphicsStatus::kUnsupported:
        return "UNSUPPORTED";
    case GraphicsStatus::kTimeout:
        return "TIMEOUT";
    case GraphicsStatus::kDeviceLost:
        return "DEVICE_LOST";
    case GraphicsStatus::kNotFound:
        return "NOT_FOUND";
    }
    return "UNKNOWN";
}

uint32_t bytes_per_pixel(PixelFormat format) {
    switch (format) {
    case PixelFormat::kRgba8Unorm:
    case PixelFormat::kRgb10a2:
        return 4;
    case PixelFormat::kRgba16Float:
        return 8;
    case PixelFormat::kUnknown:
        break;
    }
    return 0;
}

GraphicsCapabilities probe_capabilities() {
    GraphicsCapabilities caps;
    vulkan::DriverReport report = vulkan::probe_driver();
    caps.vulkan_driver_supported = report.primary != nullptr;
    caps.vulkan_driver_linked = report.status == vulkan::DriverStatus::kLinkedIntoPayload;
    caps.vulkan_rendering_available = false;
    caps.hardware_composer_available = false;
    caps.surfaceflinger_available = false;
    caps.max_frames_in_flight = 3;
    caps.vulkan_status = vulkan::status_line(report);
    caps.note = "host validation backends: no Vulkan rendering, Hardware Composer "
                "or SurfaceFlinger hardware is present; PS5_Vulkan support is "
                "reported but not executed";
    return caps;
}

// ---------------------------------------------------------------------------
// AndroidSurface
// ---------------------------------------------------------------------------

AndroidSurface::AndroidSurface(SurfaceConfig config) {
    std::string ignored;
    if (validate_config(config, &ignored) == GraphicsStatus::kOk) {
        config_ = config;
        uint32_t bpp = bytes_per_pixel(config.format);
        uint32_t stride = config.width * bpp;
        size_t size = static_cast<size_t>(stride) * config.height;
        for (uint32_t i = 0; i < config.buffer_count; ++i) {
            SurfaceBuffer buffer;
            buffer.id = i + 1;
            buffer.width = config.width;
            buffer.height = config.height;
            buffer.stride = stride;
            buffer.format = config.format;
            buffer.size = size;
            buffer.state = BufferState::kFree;
            buffers_.push_back(buffer);
        }
    }
}

GraphicsStatus AndroidSurface::validate_config(const SurfaceConfig& config, std::string* error) {
    if (!valid_dimension(config.width) || !valid_dimension(config.height)) {
        if (error)
            *error = "surface dimensions are outside 1..16384";
        return GraphicsStatus::kInvalidArgument;
    }
    uint32_t bpp = bytes_per_pixel(config.format);
    if (bpp == 0) {
        if (error)
            *error = "unknown surface pixel format";
        return GraphicsStatus::kInvalidArgument;
    }
    if (config.buffer_count == 0 || config.buffer_count > kMaxBufferCount) {
        if (error)
            *error = "surface buffer count must be 1..4";
        return GraphicsStatus::kInvalidArgument;
    }
    if (config.width > UINT32_MAX / bpp) {
        if (error)
            *error = "surface stride overflows";
        return GraphicsStatus::kInvalidArgument;
    }
    uint64_t stride = static_cast<uint64_t>(config.width) * bpp;
    uint64_t size = stride * config.height;
    if (size > kMaxBufferBytes) {
        if (error)
            *error = "surface buffer exceeds the 256 MiB ceiling";
        return GraphicsStatus::kInvalidArgument;
    }
    return GraphicsStatus::kOk;
}

GraphicsStatus AndroidSurface::configure(const SurfaceConfig& config, std::string* error) {
    GraphicsStatus status = validate_config(config, error);
    if (status != GraphicsStatus::kOk)
        return status;
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& buffer : buffers_) {
        if (buffer.state != BufferState::kFree) {
            if (error)
                *error = "cannot reconfigure a surface with queued/acquired buffers";
            return GraphicsStatus::kInvalidState;
        }
    }
    config_ = config;
    buffers_.clear();
    uint32_t bpp = bytes_per_pixel(config.format);
    uint32_t stride = config.width * bpp;
    size_t size = static_cast<size_t>(stride) * config.height;
    for (uint32_t i = 0; i < config.buffer_count; ++i) {
        SurfaceBuffer buffer;
        buffer.id = i + 1;
        buffer.width = config.width;
        buffer.height = config.height;
        buffer.stride = stride;
        buffer.format = config.format;
        buffer.size = size;
        buffer.state = BufferState::kFree;
        buffers_.push_back(buffer);
    }
    presented_ = 0;
    return GraphicsStatus::kOk;
}

GraphicsStatus AndroidSurface::queue_buffer(uint32_t* buffer_id, std::string* error) {
    if (!buffer_id) {
        if (error)
            *error = "null buffer id";
        return GraphicsStatus::kInvalidArgument;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& buffer : buffers_) {
        if (buffer.state == BufferState::kFree) {
            buffer.state = BufferState::kQueued;
            *buffer_id = buffer.id;
            return GraphicsStatus::kOk;
        }
    }
    if (error)
        *error = "no free surface buffers";
    return GraphicsStatus::kOutOfResources;
}

GraphicsStatus AndroidSurface::acquire_buffer(uint32_t* buffer_id, std::string* error) {
    if (!buffer_id) {
        if (error)
            *error = "null buffer id";
        return GraphicsStatus::kInvalidArgument;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& buffer : buffers_) {
        if (buffer.state == BufferState::kQueued) {
            buffer.state = BufferState::kAcquired;
            *buffer_id = buffer.id;
            return GraphicsStatus::kOk;
        }
    }
    if (error)
        *error = "no queued surface buffers";
    return GraphicsStatus::kInvalidState;
}

GraphicsStatus AndroidSurface::present_buffer(uint32_t buffer_id, std::string* error) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& buffer : buffers_) {
        if (buffer.id != buffer_id)
            continue;
        if (buffer.state != BufferState::kAcquired) {
            if (error)
                *error = "buffer is not acquired";
            return GraphicsStatus::kInvalidState;
        }
        buffer.state = BufferState::kFree;
        ++presented_;
        return GraphicsStatus::kOk;
    }
    if (error)
        *error = "unknown surface buffer id";
    return GraphicsStatus::kNotFound;
}

size_t AndroidSurface::queued_count() const {
    std::lock_guard<std::mutex> lock(mutex_);
    size_t count = 0;
    for (const auto& buffer : buffers_) {
        if (buffer.state == BufferState::kQueued)
            ++count;
    }
    return count;
}

size_t AndroidSurface::acquired_count() const {
    std::lock_guard<std::mutex> lock(mutex_);
    size_t count = 0;
    for (const auto& buffer : buffers_) {
        if (buffer.state == BufferState::kAcquired)
            ++count;
    }
    return count;
}

size_t AndroidSurface::presented_count() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return static_cast<size_t>(presented_);
}

std::string AndroidSurface::describe() const {
    std::lock_guard<std::mutex> lock(mutex_);
    size_t queued = 0, acquired = 0;
    for (const auto& buffer : buffers_) {
        if (buffer.state == BufferState::kQueued)
            ++queued;
        if (buffer.state == BufferState::kAcquired)
            ++acquired;
    }
    char line[256];
    std::snprintf(line, sizeof(line), "surface %ux%u format=%u buffers=%zu queued=%zu acquired=%zu",
                  config_.width, config_.height, static_cast<unsigned>(config_.format),
                  buffers_.size(), queued, acquired);
    return line;
}

// ---------------------------------------------------------------------------
// Validation Vulkan device
// ---------------------------------------------------------------------------

namespace {

class ValidationVulkanDevice : public VulkanDevice {
  public:
    GraphicsStatus initialize(const VulkanDeviceInfo& info, std::string* error) override {
        if (state_ != VulkanDeviceState::kUninitialized &&
            state_ != VulkanDeviceState::kDeviceLost) {
            if (error)
                *error = "Vulkan device is already initialized";
            return GraphicsStatus::kInvalidState;
        }
        if (info.name.empty()) {
            if (error)
                *error = "Vulkan device name is empty";
            return GraphicsStatus::kInvalidArgument;
        }
        if (info.api_version < 10000) {
            if (error)
                *error = "Vulkan API version is older than 1.0.0";
            return GraphicsStatus::kInvalidArgument;
        }
        if (info.max_images == 0 || info.max_images > kMaxSwapchainImages) {
            if (error)
                *error = "Vulkan max_images is outside 1..16";
            return GraphicsStatus::kInvalidArgument;
        }
        info_ = info;
        state_ = VulkanDeviceState::kInitialized;
        return GraphicsStatus::kOk;
    }

    GraphicsStatus create_swapchain(const SwapchainConfig& config, std::string* error) override {
        if (state_ != VulkanDeviceState::kInitialized &&
            state_ != VulkanDeviceState::kSwapchainReady) {
            if (error)
                *error = "Vulkan device is not initialized";
            return GraphicsStatus::kInvalidState;
        }
        if (!valid_dimension(config.width) || !valid_dimension(config.height)) {
            if (error)
                *error = "swapchain dimensions are outside 1..16384";
            return GraphicsStatus::kInvalidArgument;
        }
        if (bytes_per_pixel(config.format) == 0) {
            if (error)
                *error = "unknown swapchain pixel format";
            return GraphicsStatus::kInvalidArgument;
        }
        if (config.image_count == 0 || config.image_count > info_.max_images) {
            if (error)
                *error = "swapchain image count exceeds the device limit";
            return GraphicsStatus::kInvalidArgument;
        }
        for (bool acquired : acquired_) {
            if (acquired) {
                if (error)
                    *error = "cannot recreate a swapchain with acquired images";
                return GraphicsStatus::kInvalidState;
            }
        }
        swapchain_ = config;
        acquired_.assign(config.image_count, false);
        state_ = VulkanDeviceState::kSwapchainReady;
        return GraphicsStatus::kOk;
    }

    GraphicsStatus acquire_next_image(uint32_t* image_index, std::string* error) override {
        if (!image_index) {
            if (error)
                *error = "null image index";
            return GraphicsStatus::kInvalidArgument;
        }
        if (state_ != VulkanDeviceState::kSwapchainReady) {
            if (error)
                *error = "swapchain is not ready";
            return GraphicsStatus::kInvalidState;
        }
        for (size_t i = 0; i < acquired_.size(); ++i) {
            if (!acquired_[i]) {
                acquired_[i] = true;
                *image_index = static_cast<uint32_t>(i);
                return GraphicsStatus::kOk;
            }
        }
        if (error)
            *error = "all swapchain images are acquired";
        return GraphicsStatus::kOutOfResources;
    }

    GraphicsStatus present(uint32_t image_index, std::string* error) override {
        if (state_ != VulkanDeviceState::kSwapchainReady) {
            if (error)
                *error = "swapchain is not ready";
            return GraphicsStatus::kInvalidState;
        }
        if (image_index >= acquired_.size()) {
            if (error)
                *error = "swapchain image index is out of range";
            return GraphicsStatus::kInvalidArgument;
        }
        if (!acquired_[image_index]) {
            if (error)
                *error = "swapchain image is not acquired";
            return GraphicsStatus::kInvalidState;
        }
        acquired_[image_index] = false;
        ++presented_;
        return GraphicsStatus::kOk;
    }

    GraphicsStatus wait_idle(std::string* error) override {
        if (state_ != VulkanDeviceState::kInitialized &&
            state_ != VulkanDeviceState::kSwapchainReady) {
            if (error)
                *error = "Vulkan device is not initialized";
            return GraphicsStatus::kInvalidState;
        }
        std::fill(acquired_.begin(), acquired_.end(), false);
        return GraphicsStatus::kOk;
    }

    VulkanDeviceState state() const override { return state_; }
    const VulkanDeviceInfo& info() const override { return info_; }
    const SwapchainConfig& swapchain() const override { return swapchain_; }
    size_t image_count() const override { return acquired_.size(); }

  private:
    VulkanDeviceInfo info_;
    SwapchainConfig swapchain_;
    VulkanDeviceState state_ = VulkanDeviceState::kUninitialized;
    std::vector<bool> acquired_;
    uint64_t presented_ = 0;
};

class ValidationHardwareComposer : public HardwareComposer {
  public:
    GraphicsStatus add_display(const HwcDisplay& display, std::string* error) override {
        if (display.id == 0 || !valid_dimension(display.width) ||
            !valid_dimension(display.height)) {
            if (error)
                *error = "invalid HWC display";
            return GraphicsStatus::kInvalidArgument;
        }
        if (displays_.size() >= kMaxDisplays) {
            if (error)
                *error = "HWC display limit reached";
            return GraphicsStatus::kOutOfResources;
        }
        for (const auto& entry : displays_) {
            if (entry.first.id == display.id) {
                if (error)
                    *error = "duplicate HWC display id";
                return GraphicsStatus::kInvalidArgument;
            }
        }
        displays_.push_back({display, {}});
        return GraphicsStatus::kOk;
    }

    GraphicsStatus remove_display(uint32_t display_id, std::string* error) override {
        for (auto it = displays_.begin(); it != displays_.end(); ++it) {
            if (it->first.id == display_id) {
                displays_.erase(it);
                return GraphicsStatus::kOk;
            }
        }
        if (error)
            *error = "HWC display not found";
        return GraphicsStatus::kNotFound;
    }

    GraphicsStatus set_layers(uint32_t display_id, const std::vector<HwcLayer>& layers,
                              std::string* error) override {
        auto display = find_display(display_id);
        if (!display) {
            if (error)
                *error = "HWC display not found";
            return GraphicsStatus::kNotFound;
        }
        if (layers.size() > kMaxLayers) {
            if (error)
                *error = "HWC layer limit reached";
            return GraphicsStatus::kOutOfResources;
        }
        for (size_t i = 0; i < layers.size(); ++i) {
            if (layers[i].display_id != display_id || layers[i].surface_id == 0) {
                if (error)
                    *error = "invalid HWC layer";
                return GraphicsStatus::kInvalidArgument;
            }
            for (size_t j = i + 1; j < layers.size(); ++j) {
                if (layers[i].z_order == layers[j].z_order) {
                    if (error)
                        *error = "duplicate HWC layer z-order";
                    return GraphicsStatus::kInvalidArgument;
                }
            }
        }
        display->second = layers;
        return GraphicsStatus::kOk;
    }

    HwcCommitResult commit(uint32_t display_id) override {
        HwcCommitResult result;
        auto display = find_display(display_id);
        if (!display) {
            result.detail = "HWC display not found";
            return result;
        }
        uint32_t visible = 0;
        for (const auto& layer : display->second) {
            if (layer.visible)
                ++visible;
        }
        result.committed = true;
        result.layers_presented = visible;
        result.hardware_composer = false;
        result.detail = "validation HWC: no hardware composer present";
        return result;
    }

    size_t display_count() const override { return displays_.size(); }
    bool is_hardware() const override { return false; }

  private:
    using DisplayEntry = std::pair<HwcDisplay, std::vector<HwcLayer>>;
    DisplayEntry* find_display(uint32_t id) {
        for (auto& entry : displays_) {
            if (entry.first.id == id)
                return &entry;
        }
        return nullptr;
    }

    std::vector<DisplayEntry> displays_;
};

} // namespace

std::unique_ptr<VulkanDevice> create_validation_vulkan_device() {
    return std::make_unique<ValidationVulkanDevice>();
}

std::unique_ptr<HardwareComposer> create_validation_hardware_composer() {
    return std::make_unique<ValidationHardwareComposer>();
}

// ---------------------------------------------------------------------------
// CompositionEngine
// ---------------------------------------------------------------------------

CompositionEngine::CompositionEngine(std::unique_ptr<HardwareComposer> composer)
    : composer_(std::move(composer)) {
    if (!composer_)
        composer_ = create_validation_hardware_composer();
}

GraphicsStatus CompositionEngine::add_display(const HwcDisplay& display, std::string* error) {
    std::lock_guard<std::mutex> lock(mutex_);
    return composer_->add_display(display, error);
}

GraphicsStatus CompositionEngine::register_surface(uint32_t surface_id,
                                                   std::shared_ptr<AndroidSurface> surface,
                                                   std::string* error) {
    if (surface_id == 0 || !surface) {
        if (error)
            *error = "invalid surface registration";
        return GraphicsStatus::kInvalidArgument;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    for (uint32_t id : surface_ids_) {
        if (id == surface_id) {
            if (error)
                *error = "duplicate surface id";
            return GraphicsStatus::kInvalidArgument;
        }
    }
    surface_ids_.push_back(surface_id);
    surfaces_.push_back(std::move(surface));
    return GraphicsStatus::kOk;
}

GraphicsStatus CompositionEngine::unregister_surface(uint32_t surface_id, std::string* error) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (size_t i = 0; i < surface_ids_.size(); ++i) {
        if (surface_ids_[i] != surface_id)
            continue;
        surface_ids_.erase(surface_ids_.begin() + static_cast<long>(i));
        surfaces_.erase(surfaces_.begin() + static_cast<long>(i));
        for (auto& entry : layers_) {
            auto& layers = entry.second;
            layers.erase(std::remove_if(
                             layers.begin(), layers.end(),
                             [&](const HwcLayer& layer) { return layer.surface_id == surface_id; }),
                         layers.end());
        }
        return GraphicsStatus::kOk;
    }
    if (error)
        *error = "surface not found";
    return GraphicsStatus::kNotFound;
}

GraphicsStatus CompositionEngine::set_layer(uint32_t display_id, uint32_t surface_id,
                                            int32_t z_order, bool visible, std::string* error) {
    std::lock_guard<std::mutex> lock(mutex_);
    bool have_surface = false;
    for (uint32_t id : surface_ids_) {
        if (id == surface_id) {
            have_surface = true;
            break;
        }
    }
    if (!have_surface) {
        if (error)
            *error = "surface not registered";
        return GraphicsStatus::kNotFound;
    }
    std::vector<HwcLayer>* layers = nullptr;
    for (auto& entry : layers_) {
        if (entry.first == display_id) {
            layers = &entry.second;
            break;
        }
    }
    if (!layers) {
        layers_.push_back({display_id, {}});
        layers = &layers_.back().second;
    }
    std::vector<HwcLayer> updated = *layers;
    bool replaced = false;
    for (auto& layer : updated) {
        if (layer.surface_id == surface_id) {
            layer.z_order = z_order;
            layer.visible = visible;
            replaced = true;
            break;
        }
    }
    if (!replaced) {
        if (updated.size() >= kMaxLayers) {
            if (error)
                *error = "composition layer limit reached";
            return GraphicsStatus::kOutOfResources;
        }
        updated.push_back({display_id, surface_id, z_order, visible});
    }
    GraphicsStatus status = composer_->set_layers(display_id, updated, error);
    if (status == GraphicsStatus::kOk)
        *layers = std::move(updated);
    return status;
}

GraphicsStatus CompositionEngine::clear_layers(uint32_t display_id, std::string* error) {
    std::lock_guard<std::mutex> lock(mutex_);
    GraphicsStatus status = composer_->set_layers(display_id, {}, error);
    if (status != GraphicsStatus::kOk)
        return status;
    for (auto& entry : layers_) {
        if (entry.first == display_id) {
            entry.second.clear();
            break;
        }
    }
    return GraphicsStatus::kOk;
}

HwcCommitResult CompositionEngine::compose(uint32_t display_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<HwcLayer> layers;
    for (const auto& entry : layers_) {
        if (entry.first == display_id) {
            layers = entry.second;
            break;
        }
    }
    std::string error;
    GraphicsStatus status = composer_->set_layers(display_id, layers, &error);
    if (status != GraphicsStatus::kOk) {
        HwcCommitResult result;
        result.detail = error;
        return result;
    }
    return composer_->commit(display_id);
}

size_t CompositionEngine::surface_count() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return surfaces_.size();
}

size_t CompositionEngine::layer_count(uint32_t display_id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& entry : layers_) {
        if (entry.first == display_id)
            return entry.second.size();
    }
    return 0;
}

// ---------------------------------------------------------------------------
// Fence and runtime reporting
// ---------------------------------------------------------------------------

Fence::Fence(bool signaled) : signaled_(signaled) {}

void Fence::signal() {
    std::lock_guard<std::mutex> lock(mutex_);
    signaled_ = true;
    condition_.notify_all();
}

void Fence::reset() {
    std::lock_guard<std::mutex> lock(mutex_);
    signaled_ = false;
}

bool Fence::is_signaled() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return signaled_;
}

GraphicsStatus Fence::wait(uint32_t timeout_ms) {
    std::unique_lock<std::mutex> lock(mutex_);
    if (signaled_)
        return GraphicsStatus::kOk;
    if (timeout_ms == 0)
        return GraphicsStatus::kTimeout;
    bool done = condition_.wait_for(lock, std::chrono::milliseconds(timeout_ms),
                                    [&]() { return signaled_; });
    return done ? GraphicsStatus::kOk : GraphicsStatus::kTimeout;
}

std::string GraphicsRuntime::describe() const {
    GraphicsCapabilities caps = capabilities();
    char line[512];
    std::snprintf(line, sizeof(line),
                  "%s\ncapabilities: rendering=%s hwc=%s surfaceflinger=%s frames_in_flight=%u",
                  caps.vulkan_status.c_str(), caps.vulkan_rendering_available ? "yes" : "no",
                  caps.hardware_composer_available ? "yes" : "no",
                  caps.surfaceflinger_available ? "yes" : "no", caps.max_frames_in_flight);
    return line;
}

} // namespace graphics
} // namespace android
} // namespace ps5droid
