// PS5Droid - bounded Binder parcel implementation.
#include "android/binder/parcel.h"

#include <cstring>
#include <limits>
#include <new>

namespace ps5droid {
namespace android {

Parcel::Parcel(size_t capacity, size_t max_capacity) {
    if (max_capacity < 64)
        max_capacity = 64;
    if (max_capacity > 16u * 1024 * 1024)
        max_capacity = 16u * 1024 * 1024;
    if (capacity < 64)
        capacity = 64;
    if (capacity > max_capacity)
        capacity = max_capacity;
    max_capacity_ = max_capacity;
    data_.assign(capacity, 0);
}

void Parcel::reset() {
    size_ = 0;
    position_ = 0;
    error_ = nullptr;
}

bool Parcel::fail(const char* message) {
    if (!error_)
        error_ = message;
    return false;
}

bool Parcel::ensure(size_t bytes) {
    if (error_)
        return false;
    if (bytes > max_capacity_ || size_ > max_capacity_ - bytes)
        return fail("parcel capacity exceeded");
    size_t needed = size_ + bytes;
    if (needed <= data_.size())
        return true;
    size_t target = data_.size() * 2;
    if (target < needed)
        target = needed;
    if (target > max_capacity_)
        target = max_capacity_;
    try {
        data_.resize(target, 0);
    } catch (const std::bad_alloc&) {
        return fail("parcel allocation failed");
    }
    return true;
}

bool Parcel::align_for(size_t alignment) {
    if (error_)
        return false;
    size_t pad = (alignment - (size_ % alignment)) % alignment;
    if (pad == 0)
        return true;
    if (!ensure(pad))
        return false;
    std::memset(data_.data() + size_, 0, pad);
    size_ += pad;
    return true;
}

bool Parcel::set_data_size(size_t size) {
    if (error_)
        return false;
    if (size > max_capacity_)
        return fail("parcel data size exceeds the maximum capacity");
    if (size > data_.size()) {
        try {
            data_.resize(size, 0);
        } catch (const std::bad_alloc&) {
            return fail("parcel allocation failed");
        }
    }
    size_ = size;
    position_ = 0;
    return true;
}

bool Parcel::write_from(const void* data, size_t size) {
    if (data == nullptr && size > 0)
        return fail("null source buffer");
    if (!ensure(size))
        return false;
    if (size > 0)
        std::memcpy(data_.data() + size_, data, size);
    size_ += size;
    return true;
}

bool Parcel::read_into(void* data, size_t size) {
    if (error_)
        return false;
    if (data == nullptr && size > 0)
        return fail("null destination buffer");
    if (position_ > size_ || size > size_ - position_)
        return fail("parcel read exceeds the data size");
    if (size > 0)
        std::memcpy(data, data_.data() + position_, size);
    position_ += size;
    return true;
}

bool Parcel::write_int32(int32_t value) {
    if (!align_for(4))
        return false;
    return write_from(&value, sizeof(value));
}

bool Parcel::write_uint32(uint32_t value) {
    return write_int32(static_cast<int32_t>(value));
}

bool Parcel::write_int64(int64_t value) {
    if (!align_for(8))
        return false;
    return write_from(&value, sizeof(value));
}

bool Parcel::write_uint64(uint64_t value) {
    return write_int64(static_cast<int64_t>(value));
}

bool Parcel::write_float(float value) {
    if (!align_for(4))
        return false;
    return write_from(&value, sizeof(value));
}

bool Parcel::write_double(double value) {
    if (!align_for(8))
        return false;
    return write_from(&value, sizeof(value));
}

bool Parcel::write_bool(bool value) {
    return write_int32(value ? 1 : 0);
}

bool Parcel::write_string8(const std::string& value) {
    if (value.size() > static_cast<size_t>(std::numeric_limits<int32_t>::max()))
        return fail("string8 is too large");
    if (!align_for(4))
        return false;
    if (!write_int32(static_cast<int32_t>(value.size())))
        return false;
    if (!write_from(value.data(), value.size()))
        return false;
    const char nul = '\0';
    return write_from(&nul, 1);
}

bool Parcel::write_string16(const std::u16string& value) {
    if (value.size() > static_cast<size_t>(std::numeric_limits<int32_t>::max()) / 2)
        return fail("string16 is too large");
    if (!align_for(4))
        return false;
    if (!write_int32(static_cast<int32_t>(value.size())))
        return false;
    if (!write_from(value.data(), value.size() * sizeof(char16_t)))
        return false;
    const char16_t nul = 0;
    return write_from(&nul, sizeof(nul));
}

bool Parcel::write_byte_array(const void* data, size_t size) {
    if (data == nullptr && size > 0)
        return fail("null byte array");
    if (size > static_cast<size_t>(std::numeric_limits<int32_t>::max()))
        return fail("byte array is too large");
    if (!align_for(4))
        return false;
    if (!write_int32(static_cast<int32_t>(size)))
        return false;
    return write_from(data, size);
}

bool Parcel::write_binder_handle(uint32_t handle) {
    return write_int32(static_cast<int32_t>(handle));
}

bool Parcel::read_int32(int32_t* value) {
    if (error_)
        return false;
    if (!value)
        return fail("null int32 destination");
    size_t pad = (4 - (position_ % 4)) % 4;
    if (position_ > size_ || pad > size_ - position_)
        return fail("parcel alignment exceeds the data size");
    position_ += pad;
    return read_into(value, sizeof(*value));
}

bool Parcel::read_uint32(uint32_t* value) {
    int32_t raw = 0;
    if (!read_int32(&raw))
        return false;
    *value = static_cast<uint32_t>(raw);
    return true;
}

bool Parcel::read_int64(int64_t* value) {
    if (error_)
        return false;
    if (!value)
        return fail("null int64 destination");
    size_t pad = (8 - (position_ % 8)) % 8;
    if (position_ > size_ || pad > size_ - position_)
        return fail("parcel alignment exceeds the data size");
    position_ += pad;
    return read_into(value, sizeof(*value));
}

bool Parcel::read_uint64(uint64_t* value) {
    int64_t raw = 0;
    if (!read_int64(&raw))
        return false;
    *value = static_cast<uint64_t>(raw);
    return true;
}

bool Parcel::read_float(float* value) {
    if (error_)
        return false;
    if (!value)
        return fail("null float destination");
    size_t pad = (4 - (position_ % 4)) % 4;
    if (position_ > size_ || pad > size_ - position_)
        return fail("parcel alignment exceeds the data size");
    position_ += pad;
    return read_into(value, sizeof(*value));
}

bool Parcel::read_double(double* value) {
    if (error_)
        return false;
    if (!value)
        return fail("null double destination");
    size_t pad = (8 - (position_ % 8)) % 8;
    if (position_ > size_ || pad > size_ - position_)
        return fail("parcel alignment exceeds the data size");
    position_ += pad;
    return read_into(value, sizeof(*value));
}

bool Parcel::read_bool(bool* value) {
    int32_t raw = 0;
    if (!read_int32(&raw))
        return false;
    *value = raw != 0;
    return true;
}

bool Parcel::read_string8(std::string* value) {
    if (error_)
        return false;
    if (!value)
        return fail("null string8 destination");
    int32_t length = 0;
    if (!read_int32(&length))
        return false;
    if (length < 0)
        return fail("negative string8 length");
    size_t len = static_cast<size_t>(length);
    if (position_ > size_ || len > size_ - position_)
        return fail("string8 exceeds the data size");
    if (len == size_ - position_)
        return fail("string8 is not NUL terminated");
    std::string result(reinterpret_cast<const char*>(data_.data() + position_), len);
    if (data_[position_ + len] != 0)
        return fail("string8 is not NUL terminated");
    position_ += len + 1;
    *value = std::move(result);
    return true;
}

bool Parcel::read_string16(std::u16string* value) {
    if (error_)
        return false;
    if (!value)
        return fail("null string16 destination");
    int32_t length = 0;
    if (!read_int32(&length))
        return false;
    if (length < 0)
        return fail("negative string16 length");
    size_t units = static_cast<size_t>(length);
    if (units > (size_ - position_) / sizeof(char16_t))
        return fail("string16 exceeds the data size");
    size_t bytes = units * sizeof(char16_t);
    if (position_ + bytes + sizeof(char16_t) > size_)
        return fail("string16 is not NUL terminated");
    std::u16string result(units, 0);
    if (bytes > 0)
        std::memcpy(&result[0], data_.data() + position_, bytes);
    char16_t terminator = 0;
    std::memcpy(&terminator, data_.data() + position_ + bytes, sizeof(terminator));
    if (terminator != 0)
        return fail("string16 is not NUL terminated");
    position_ += bytes + sizeof(char16_t);
    *value = std::move(result);
    return true;
}

bool Parcel::read_byte_array(void* data, size_t size) {
    if (error_)
        return false;
    if (data == nullptr && size > 0)
        return fail("null byte array destination");
    int32_t length = 0;
    if (!read_int32(&length))
        return false;
    if (length < 0)
        return fail("negative byte array length");
    size_t len = static_cast<size_t>(length);
    if (len > size)
        return fail("byte array exceeds the destination buffer");
    if (position_ > size_ || len > size_ - position_)
        return fail("byte array exceeds the data size");
    if (len > 0)
        std::memcpy(data, data_.data() + position_, len);
    position_ += len;
    return true;
}

bool Parcel::read_binder_handle(uint32_t* handle) {
    return read_uint32(handle);
}

} // namespace android
} // namespace ps5droid
