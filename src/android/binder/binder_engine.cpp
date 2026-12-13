// PS5Droid - Binder Re-Hosting Engine (implementation).
#include "android/binder/binder_engine.h"

#include <algorithm>
#include <cstring>
#include <utility>

namespace ps5droid {
namespace android {

const char* binder_status_name(BinderStatus status) {
    switch (status) {
    case BinderStatus::kOk:
        return "OK";
    case BinderStatus::kInvalidHandle:
        return "INVALID_HANDLE";
    case BinderStatus::kDeadObject:
        return "DEAD_OBJECT";
    case BinderStatus::kTransactionTooLarge:
        return "TRANSACTION_TOO_LARGE";
    case BinderStatus::kInvalidCode:
        return "INVALID_CODE";
    case BinderStatus::kServiceExists:
        return "SERVICE_EXISTS";
    case BinderStatus::kServiceNotFound:
        return "SERVICE_NOT_FOUND";
    case BinderStatus::kTooManyServices:
        return "TOO_MANY_SERVICES";
    case BinderStatus::kTooManyHandles:
        return "TOO_MANY_HANDLES";
    case BinderStatus::kInvalidParcel:
        return "INVALID_PARCEL";
    case BinderStatus::kNotSupported:
        return "NOT_SUPPORTED";
    case BinderStatus::kNoResources:
        return "NO_RESOURCES";
    case BinderStatus::kInvalidName:
        return "INVALID_NAME";
    case BinderStatus::kInvalidArgument:
        return "INVALID_ARGUMENT";
    }
    return "UNKNOWN";
}

BinderEngine::BinderEngine(size_t ring_capacity, size_t alloc_region_size)
    : ring_(ring_capacity), alloc_buf_(alloc_region_size, 0),
      allocator_(alloc_buf_.data(), alloc_region_size, 256) {
    name_to_handle_["servicemanager"] = 0;
}

BinderEngine::~BinderEngine() {
    std::lock_guard<std::mutex> lock(mutex_);
    objects_.clear();
    name_to_handle_.clear();
}

bool BinderEngine::valid_name(const std::string& name) {
    if (name.empty() || name.size() > kMaxNameLength)
        return false;
    for (unsigned char c : name) {
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                  c == '.' || c == '_' || c == '-' || c == ':' || c == '@' || c == '/';
        if (!ok)
            return false;
    }
    return true;
}

BinderStatus BinderEngine::register_locked(const std::string& name, ServiceHandler handler,
                                           void* user, uint32_t* out_handle) {
    if (!valid_name(name))
        return BinderStatus::kInvalidName;
    if (!handler)
        return BinderStatus::kInvalidArgument;
    auto existing = name_to_handle_.find(name);
    if (existing != name_to_handle_.end()) {
        if (out_handle)
            *out_handle = existing->second;
        return BinderStatus::kServiceExists;
    }
    size_t alive = 0;
    for (const auto& entry : objects_) {
        if (entry.second.alive)
            ++alive;
    }
    if (alive >= kMaxServices)
        return BinderStatus::kTooManyServices;
    if (objects_.size() >= kMaxHandles) {
        for (auto it = objects_.begin(); it != objects_.end();) {
            if (!it->second.alive)
                it = objects_.erase(it);
            else
                ++it;
        }
    }
    if (objects_.size() >= kMaxHandles || next_handle_ == 0xffffffffu)
        return BinderStatus::kTooManyHandles;

    Object object;
    object.handle = next_handle_++;
    object.name = name;
    object.handler = handler;
    object.user = user;
    object.refcount = 1;
    object.alive = true;
    uint32_t handle = object.handle;
    objects_.emplace(handle, std::move(object));
    name_to_handle_[name] = handle;
    if (out_handle)
        *out_handle = handle;
    return BinderStatus::kOk;
}

uint32_t BinderEngine::register_service(const std::string& name, ServiceHandler handler,
                                        void* user) {
    uint32_t handle = 0;
    BinderStatus status = register_service_checked(name, handler, user, &handle);
    if (status == BinderStatus::kOk || status == BinderStatus::kServiceExists)
        return handle;
    return 0;
}

BinderStatus BinderEngine::register_service_checked(const std::string& name, ServiceHandler handler,
                                                    void* user, uint32_t* out_handle) {
    std::lock_guard<std::mutex> lock(mutex_);
    return register_locked(name, handler, user, out_handle);
}

uint32_t BinderEngine::lookup_service(const std::string& name) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = name_to_handle_.find(name);
    if (it == name_to_handle_.end())
        return 0;
    if (it->second == 0)
        return 0;
    auto object = objects_.find(it->second);
    if (object == objects_.end() || !object->second.alive)
        return 0;
    return it->second;
}

size_t BinderEngine::registered_service_count() const {
    std::lock_guard<std::mutex> lock(mutex_);
    size_t alive = 0;
    for (const auto& entry : objects_) {
        if (entry.second.alive)
            ++alive;
    }
    return alive;
}

BinderStatus BinderEngine::kill_locked(uint32_t handle, std::vector<DeathRecipient>* recipients,
                                       std::string* name) {
    auto it = objects_.find(handle);
    if (it == objects_.end())
        return BinderStatus::kInvalidHandle;
    if (!it->second.alive)
        return BinderStatus::kDeadObject;
    it->second.alive = false;
    if (recipients)
        *recipients = it->second.recipients;
    if (name)
        *name = it->second.name;
    it->second.recipients.clear();
    name_to_handle_.erase(it->second.name);
    // Keep a tombstone so later callers observe DEAD_OBJECT instead of an
    // ambiguous invalid handle. Tombstones are pruned before the handle table
    // reaches its limit.
    return BinderStatus::kOk;
}

void BinderEngine::notify_death(const std::vector<DeathRecipient>& recipients, uint32_t handle) {
    for (const auto& recipient : recipients) {
        if (recipient.callback)
            recipient.callback(recipient.user, recipient.cookie, handle);
    }
}

BinderStatus BinderEngine::unregister_service(const std::string& name) {
    std::vector<DeathRecipient> recipients;
    std::string dead_name;
    uint32_t dead_handle = 0;
    BinderStatus status;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = name_to_handle_.find(name);
        if (it == name_to_handle_.end() || it->second == 0)
            return BinderStatus::kServiceNotFound;
        dead_handle = it->second;
        status = kill_locked(dead_handle, &recipients, &dead_name);
        if (status != BinderStatus::kOk)
            return status;
    }
    notify_death(recipients, dead_handle);
    return BinderStatus::kOk;
}

BinderStatus BinderEngine::acquire_object(uint32_t handle, uint32_t* refcount) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (handle == 0)
        return BinderStatus::kInvalidHandle;
    auto it = objects_.find(handle);
    if (it == objects_.end())
        return BinderStatus::kInvalidHandle;
    if (!it->second.alive)
        return BinderStatus::kDeadObject;
    if (it->second.refcount == 0xffffffffu)
        return BinderStatus::kInvalidArgument;
    ++it->second.refcount;
    if (refcount)
        *refcount = it->second.refcount;
    return BinderStatus::kOk;
}

BinderStatus BinderEngine::release_object(uint32_t handle, uint32_t* refcount) {
    std::vector<DeathRecipient> recipients;
    BinderStatus status = BinderStatus::kOk;
    uint32_t remaining = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (handle == 0)
            return BinderStatus::kInvalidHandle;
        auto it = objects_.find(handle);
        if (it == objects_.end())
            return BinderStatus::kInvalidHandle;
        if (!it->second.alive)
            return BinderStatus::kDeadObject;
        if (it->second.refcount == 0)
            return BinderStatus::kInvalidArgument;
        --it->second.refcount;
        remaining = it->second.refcount;
        if (remaining == 0)
            status = kill_locked(handle, &recipients, nullptr);
    }
    if (refcount)
        *refcount = remaining;
    if (remaining == 0)
        notify_death(recipients, handle);
    return status;
}

BinderStatus BinderEngine::link_to_death(uint32_t handle, const DeathRecipient& recipient) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!recipient.callback)
        return BinderStatus::kInvalidArgument;
    if (handle == 0)
        return BinderStatus::kInvalidHandle;
    auto it = objects_.find(handle);
    if (it == objects_.end())
        return BinderStatus::kInvalidHandle;
    if (!it->second.alive)
        return BinderStatus::kDeadObject;
    for (const auto& existing : it->second.recipients) {
        if (existing.cookie == recipient.cookie)
            return BinderStatus::kInvalidArgument;
    }
    it->second.recipients.push_back(recipient);
    return BinderStatus::kOk;
}

BinderStatus BinderEngine::unlink_to_death(uint32_t handle, uint32_t cookie) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = objects_.find(handle);
    if (it == objects_.end())
        return BinderStatus::kInvalidHandle;
    if (!it->second.alive)
        return BinderStatus::kDeadObject;
    for (auto recipient = it->second.recipients.begin(); recipient != it->second.recipients.end();
         ++recipient) {
        if (recipient->cookie == cookie) {
            it->second.recipients.erase(recipient);
            return BinderStatus::kOk;
        }
    }
    return BinderStatus::kInvalidArgument;
}

bool BinderEngine::is_alive(uint32_t handle) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (handle == 0)
        return true;
    auto it = objects_.find(handle);
    return it != objects_.end() && it->second.alive;
}

uint32_t BinderEngine::object_refcount(uint32_t handle) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = objects_.find(handle);
    return it == objects_.end() ? 0 : it->second.refcount;
}

size_t BinderEngine::handle_count() const {
    std::lock_guard<std::mutex> lock(mutex_);
    size_t alive = 0;
    for (const auto& entry : objects_) {
        if (entry.second.alive)
            ++alive;
    }
    return alive;
}

size_t BinderEngine::death_recipient_count(uint32_t handle) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = objects_.find(handle);
    return it == objects_.end() ? 0 : it->second.recipients.size();
}

bool BinderEngine::object_info(uint32_t handle, BinderObjectInfo* out) const {
    if (!out)
        return false;
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = objects_.find(handle);
    if (it == objects_.end())
        return false;
    out->handle = it->second.handle;
    out->name = it->second.name;
    out->refcount = it->second.refcount;
    out->alive = it->second.alive;
    out->death_recipients = it->second.recipients.size();
    return true;
}

BinderStatus BinderEngine::servicemanager_transaction(uint32_t code,
                                                      const std::vector<uint8_t>& in_data,
                                                      std::vector<uint8_t>* out_reply,
                                                      BinderTransactionInfo* info) {
    if (code == kServiceManagerPing) {
        Parcel reply(64);
        if (!reply.write_int32(1))
            return BinderStatus::kInvalidParcel;
        if (out_reply)
            out_reply->assign(reply.data(), reply.data() + reply.data_size());
        if (info) {
            info->handled = true;
            info->reply_size = reply.data_size();
            info->status = BinderStatus::kOk;
        }
        return BinderStatus::kOk;
    }
    if (code == kServiceManagerGetService) {
        Parcel request(in_data.size() + 64, kMaxTransactionBytes);
        if (!request.write_from(in_data.data(), in_data.size()) ||
            !request.set_data_size(in_data.size()))
            return BinderStatus::kInvalidParcel;
        std::string name;
        if (!request.read_string8(&name))
            return BinderStatus::kInvalidParcel;
        uint32_t handle = lookup_service(name);
        if (handle == 0 && name != "servicemanager")
            return BinderStatus::kServiceNotFound;
        Parcel reply(64);
        if (!reply.write_int32(static_cast<int32_t>(handle)))
            return BinderStatus::kInvalidParcel;
        if (out_reply)
            out_reply->assign(reply.data(), reply.data() + reply.data_size());
        if (info) {
            info->handled = true;
            info->reply_size = reply.data_size();
            info->status = BinderStatus::kOk;
        }
        return BinderStatus::kOk;
    }
    return BinderStatus::kInvalidCode;
}

BinderStatus BinderEngine::transact_checked(uint32_t handle, uint32_t code,
                                            const std::vector<uint8_t>& in_data,
                                            std::vector<uint8_t>* out_reply,
                                            BinderTransactionInfo* info) {
    BinderTransactionInfo local;
    BinderTransactionInfo* out_info = info ? info : &local;
    out_info->status = BinderStatus::kOk;
    out_info->target_handle = handle;
    out_info->code = code;
    out_info->request_size = in_data.size();
    out_info->reply_size = 0;
    out_info->handled = false;

    if (in_data.size() > kMaxTransactionBytes) {
        out_info->status = BinderStatus::kTransactionTooLarge;
        return out_info->status;
    }
    if (handle == 0) {
        BinderStatus status = servicemanager_transaction(code, in_data, out_reply, out_info);
        out_info->status = status;
        return status;
    }

    ServiceHandler handler = nullptr;
    void* user = nullptr;
    void* block = nullptr;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = objects_.find(handle);
        if (it == objects_.end()) {
            out_info->status = BinderStatus::kInvalidHandle;
            return out_info->status;
        }
        if (!it->second.alive) {
            out_info->status = BinderStatus::kDeadObject;
            return out_info->status;
        }
        handler = it->second.handler;
        user = it->second.user;
        if (in_data.size() <= allocator_.block_size()) {
            block = allocator_.alloc();
            if (block && !in_data.empty())
                std::memcpy(block, in_data.data(), in_data.size());
        }
    }
    if (!handler) {
        if (block) {
            std::lock_guard<std::mutex> lock(mutex_);
            allocator_.free(block);
        }
        out_info->status = BinderStatus::kInvalidHandle;
        return out_info->status;
    }

    std::vector<uint8_t> reply = handler(code, in_data, user);
    if (block) {
        std::lock_guard<std::mutex> lock(mutex_);
        allocator_.free(block);
    }
    if (reply.size() > kMaxTransactionBytes) {
        out_info->status = BinderStatus::kTransactionTooLarge;
        return out_info->status;
    }
    if (out_reply)
        *out_reply = reply;
    out_info->reply_size = reply.size();
    out_info->handled = true;
    out_info->status = BinderStatus::kOk;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        ring_.push(static_cast<uint64_t>(BinderReturn::kBrReply));
        uint64_t dummy = 0;
        ring_.pop(&dummy);
    }
    return out_info->status;
}

bool BinderEngine::transact(uint32_t handle, uint32_t code, const std::vector<uint8_t>& in_data,
                            std::vector<uint8_t>* out_reply) {
    return transact_checked(handle, code, in_data, out_reply, nullptr) == BinderStatus::kOk;
}

BinderStatus BinderEngine::transact_parcel(uint32_t handle, uint32_t code, const Parcel& request,
                                           Parcel* reply, BinderTransactionInfo* info) {
    if (!request.ok())
        return BinderStatus::kInvalidParcel;
    std::vector<uint8_t> in_data(request.data(), request.data() + request.data_size());
    std::vector<uint8_t> out_data;
    BinderStatus status = transact_checked(handle, code, in_data, &out_data, info);
    if (status != BinderStatus::kOk)
        return status;
    if (reply) {
        reply->reset();
        if (reply->max_capacity() < out_data.size())
            return BinderStatus::kTransactionTooLarge;
        if (!reply->write_from(out_data.data(), out_data.size()))
            return BinderStatus::kInvalidParcel;
    }
    return BinderStatus::kOk;
}

} // namespace android
} // namespace ps5droid
