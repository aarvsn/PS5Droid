// PS5Droid - Binder Re-Hosting Engine (in-process RPC engine).
//
// An in-process Binder-shaped engine: service manager, handle table, object
// reference counting, death notifications, bounded parcels and deterministic
// transactions. It is NOT the Android kernel Binder driver and does not claim
// wire compatibility; see docs/binder.md.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "android/binder/parcel.h"
#include "compat/ipc_compat.h"

namespace ps5droid {
namespace android {

enum class BinderCommand : uint32_t {
    kBcTransaction = 1,
    kBcReply = 2,
    kBcAcquire = 3,
    kBcRelease = 4,
};

enum class BinderReturn : uint32_t {
    kBrTransaction = 101,
    kBrReply = 102,
    kBrError = 103,
    kBrOk = 104,
};

enum class BinderStatus : int32_t {
    kOk = 0,
    kInvalidHandle = -1,
    kDeadObject = -2,
    kTransactionTooLarge = -3,
    kInvalidCode = -4,
    kServiceExists = -5,
    kServiceNotFound = -6,
    kTooManyServices = -7,
    kTooManyHandles = -8,
    kInvalidParcel = -9,
    kNotSupported = -10,
    kNoResources = -11,
    kInvalidName = -12,
    kInvalidArgument = -13,
};

const char* binder_status_name(BinderStatus status);

struct BinderTransaction {
    uint32_t target_handle = 0;
    uint32_t code = 0;
    uint32_t flags = 0;
    std::vector<uint8_t> data;
};

struct BinderTransactionInfo {
    BinderStatus status = BinderStatus::kOk;
    uint32_t target_handle = 0;
    uint32_t code = 0;
    uint32_t flags = 0;
    size_t request_size = 0;
    size_t reply_size = 0;
    bool handled = false;
};

struct DeathRecipient {
    uint32_t cookie = 0;
    void (*callback)(void* user, uint32_t cookie, uint32_t handle) = nullptr;
    void* user = nullptr;
};

struct BinderObjectInfo {
    uint32_t handle = 0;
    std::string name;
    uint32_t refcount = 0;
    bool alive = false;
    size_t death_recipients = 0;
};

using ServiceHandler = std::vector<uint8_t> (*)(uint32_t code, const std::vector<uint8_t>& in_data,
                                                void* user);

class BinderEngine {
  public:
    static constexpr size_t kMaxServices = 256;
    static constexpr size_t kMaxHandles = 1024;
    static constexpr size_t kMaxTransactionBytes = 1u << 20;
    static constexpr size_t kMaxNameLength = 128;

    BinderEngine(size_t ring_capacity = 2048, size_t alloc_region_size = 65536);
    ~BinderEngine();
    BinderEngine(const BinderEngine&) = delete;
    BinderEngine& operator=(const BinderEngine&) = delete;

    // Compatibility API (Milestone 5). Returns 0 on failure.
    uint32_t register_service(const std::string& name, ServiceHandler handler,
                              void* user = nullptr);
    uint32_t lookup_service(const std::string& name) const;
    bool transact(uint32_t handle, uint32_t code, const std::vector<uint8_t>& in_data,
                  std::vector<uint8_t>* out_reply);
    size_t registered_service_count() const;

    // Extended, status-reporting API.
    BinderStatus register_service_checked(const std::string& name, ServiceHandler handler,
                                          void* user, uint32_t* out_handle);
    BinderStatus unregister_service(const std::string& name);
    BinderStatus transact_checked(uint32_t handle, uint32_t code,
                                  const std::vector<uint8_t>& in_data,
                                  std::vector<uint8_t>* out_reply,
                                  BinderTransactionInfo* info = nullptr);
    BinderStatus transact_parcel(uint32_t handle, uint32_t code, const Parcel& request,
                                 Parcel* reply, BinderTransactionInfo* info = nullptr);

    BinderStatus acquire_object(uint32_t handle, uint32_t* refcount = nullptr);
    BinderStatus release_object(uint32_t handle, uint32_t* refcount = nullptr);
    BinderStatus link_to_death(uint32_t handle, const DeathRecipient& recipient);
    BinderStatus unlink_to_death(uint32_t handle, uint32_t cookie);

    bool is_alive(uint32_t handle) const;
    uint32_t object_refcount(uint32_t handle) const;
    size_t handle_count() const;
    size_t death_recipient_count(uint32_t handle) const;
    bool object_info(uint32_t handle, BinderObjectInfo* out) const;

    // Service manager transaction codes (handle 0).
    static constexpr uint32_t kServiceManagerPing = 0;
    static constexpr uint32_t kServiceManagerGetService = 1;

  private:
    struct Object {
        uint32_t handle = 0;
        std::string name;
        ServiceHandler handler = nullptr;
        void* user = nullptr;
        uint32_t refcount = 0;
        bool alive = true;
        std::vector<DeathRecipient> recipients;
    };

    static bool valid_name(const std::string& name);
    BinderStatus register_locked(const std::string& name, ServiceHandler handler, void* user,
                                 uint32_t* out_handle);
    BinderStatus kill_locked(uint32_t handle, std::vector<DeathRecipient>* recipients,
                             std::string* name);
    void notify_death(const std::vector<DeathRecipient>& recipients, uint32_t handle);
    BinderStatus servicemanager_transaction(uint32_t code, const std::vector<uint8_t>& in_data,
                                            std::vector<uint8_t>* out_reply,
                                            BinderTransactionInfo* info);

    mutable std::mutex mutex_;
    uint32_t next_handle_ = 1;
    std::unordered_map<std::string, uint32_t> name_to_handle_;
    std::unordered_map<uint32_t, Object> objects_;

    compat::SpscRing ring_;
    std::vector<uint8_t> alloc_buf_;
    compat::BlockAllocator allocator_;
};

} // namespace android
} // namespace ps5droid
