// PS5Droid - bounded Binder parcel serialization.
//
// A real little-endian parcel writer/reader with 4/8-byte alignment and strict
// bounds checks. Every read validates against the declared data size and every
// write against the configured capacity; failures latch an error instead of
// throwing or allocating without a limit.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace ps5droid {
namespace android {

class Parcel {
  public:
    explicit Parcel(size_t capacity = 4096, size_t max_capacity = 1u << 20);

    void reset();
    bool set_data_size(size_t size);
    size_t data_size() const { return size_; }
    size_t data_position() const { return position_; }
    size_t capacity() const { return data_.size(); }
    size_t max_capacity() const { return max_capacity_; }
    const uint8_t* data() const { return data_.data(); }
    const char* error() const { return error_; }
    bool ok() const { return error_ == nullptr; }

    bool write_from(const void* data, size_t size);
    bool read_into(void* data, size_t size);

    bool write_int32(int32_t value);
    bool write_uint32(uint32_t value);
    bool write_int64(int64_t value);
    bool write_uint64(uint64_t value);
    bool write_float(float value);
    bool write_double(double value);
    bool write_bool(bool value);
    bool write_string8(const std::string& value);
    bool write_string16(const std::u16string& value);
    bool write_byte_array(const void* data, size_t size);
    bool write_binder_handle(uint32_t handle);

    bool read_int32(int32_t* value);
    bool read_uint32(uint32_t* value);
    bool read_int64(int64_t* value);
    bool read_uint64(uint64_t* value);
    bool read_float(float* value);
    bool read_double(double* value);
    bool read_bool(bool* value);
    bool read_string8(std::string* value);
    bool read_string16(std::u16string* value);
    bool read_byte_array(void* data, size_t size);
    bool read_binder_handle(uint32_t* handle);

  private:
    bool ensure(size_t bytes);
    bool align_for(size_t alignment);
    bool fail(const char* message);

    std::vector<uint8_t> data_;
    size_t size_ = 0;
    size_t position_ = 0;
    size_t max_capacity_ = 0;
    const char* error_ = nullptr;
};

} // namespace android
} // namespace ps5droid
