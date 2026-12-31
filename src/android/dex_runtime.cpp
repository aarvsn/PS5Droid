// PS5Droid - DEX bytecode runtime (implementation).
//
// Parsing half: DEX validation, string/type/proto/field/method/class tables,
// class data and code items. The interpreter half follows in the same file.
// Every table access is bounds-checked; malformed input produces a diagnostic
// instead of an out-of-range read.
#include "android/dex_runtime.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <utility>

namespace ps5droid {
namespace android {
namespace dex {

namespace {

constexpr uint32_t kEndianConstant = 0x12345678;
constexpr size_t kMaxDexFiles = 8;
constexpr size_t kMaxClasses = 4096;
constexpr size_t kMaxStringUnits = 65536;
constexpr size_t kMaxTypeListSize = 256;
constexpr uint32_t kAccStatic = 0x0008;
constexpr uint32_t kAccNative = 0x0100;
constexpr uint32_t kAccAbstract = 0x0400;

uint16_t rd16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

uint32_t rd32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

// DEX stores an Adler-32 checksum over everything after the checksum field.
uint32_t adler32(const uint8_t* data, size_t size) {
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < size; ++i) {
        a = (a + data[i]) % 65521u;
        b = (b + a) % 65521u;
    }
    return (b << 16) | a;
}

struct VmFault : std::runtime_error {
    explicit VmFault(const std::string& message) : std::runtime_error(message) {}
};

} // namespace

// ---------------------------------------------------------------------------
// Values
// ---------------------------------------------------------------------------

Value Value::of_float(float v) {
    Value out;
    out.type = ValueType::kFloat;
    uint32_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    out.bits = bits;
    return out;
}

Value Value::of_double(double v) {
    Value out;
    out.type = ValueType::kDouble;
    uint64_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    out.bits = static_cast<int64_t>(bits);
    return out;
}

float Value::as_float() const {
    uint32_t raw = static_cast<uint32_t>(bits);
    float v = 0;
    std::memcpy(&v, &raw, sizeof(v));
    return v;
}

double Value::as_double() const {
    uint64_t raw = static_cast<uint64_t>(bits);
    double v = 0;
    std::memcpy(&v, &raw, sizeof(v));
    return v;
}

const char* value_type_name(ValueType type) {
    switch (type) {
    case ValueType::kEmpty:
        return "empty";
    case ValueType::kInt:
        return "int";
    case ValueType::kWide:
        return "long";
    case ValueType::kFloat:
        return "float";
    case ValueType::kDouble:
        return "double";
    case ValueType::kObject:
        return "object";
    case ValueType::kNull:
        return "null";
    }
    return "?";
}

// ---------------------------------------------------------------------------
// DEX file parsing
// ---------------------------------------------------------------------------

class DexFile {
  public:
    static std::unique_ptr<DexFile> parse(std::vector<uint8_t> bytes, std::string* error);

    const std::vector<uint8_t>& bytes() const { return bytes_; }
    std::vector<ClassDef>& classes() { return classes_; }
    const std::vector<ClassDef>& classes() const { return classes_; }

    std::string string_at(uint32_t id) const;
    std::string type_at(uint32_t id) const;
    std::string method_owner(uint32_t id) const;
    std::string method_name(uint32_t id) const;
    std::string method_signature(uint32_t id) const;
    std::string field_owner(uint32_t id) const;
    std::string field_name(uint32_t id) const;
    std::string field_type(uint32_t id) const;
    uint32_t method_proto(uint32_t id) const;
    std::string proto_return(uint32_t proto) const;
    std::vector<std::string> proto_params(uint32_t proto) const;

  private:
    bool fail(std::string* error, const std::string& message) {
        if (error)
            *error = message;
        return false;
    }
    bool check(size_t pos, size_t size) const {
        return pos <= bytes_.size() && size <= bytes_.size() - pos;
    }
    bool parse_strings(std::string* error);
    bool parse_types(std::string* error);
    bool parse_protos(std::string* error);
    bool parse_fields(std::string* error);
    bool parse_methods(std::string* error);
    bool parse_classes(std::string* error);
    bool parse_class_data(ClassDef* cls, uint32_t offset, std::string* error);
    bool decode_encoded_value(size_t& pos, Value* numeric, std::string* text, bool* has_text,
                              unsigned depth, std::string* error);

    std::vector<uint8_t> bytes_;
    std::vector<uint32_t> string_ids_;
    std::vector<uint32_t> type_ids_;
    std::vector<uint32_t> proto_ids_;
    std::vector<uint32_t> field_ids_;
    std::vector<uint32_t> method_ids_;
    std::vector<ClassDef> classes_;
    mutable std::vector<std::string> strings_;
    mutable std::vector<bool> strings_ready_;
};

namespace {
constexpr uint32_t kHeaderSize = 112;
} // namespace

std::unique_ptr<DexFile> DexFile::parse(std::vector<uint8_t> bytes, std::string* error) {
    auto file = std::unique_ptr<DexFile>(new DexFile());
    if (bytes.size() < kHeaderSize) {
        file->fail(error, "DEX is smaller than its header");
        return nullptr;
    }
    if (std::memcmp(bytes.data(), "dex\n", 4) != 0 || bytes[7] != 0 || bytes[4] < '0' ||
        bytes[4] > '9' || bytes[5] < '0' || bytes[5] > '9' || bytes[6] < '0' || bytes[6] > '9') {
        file->fail(error, "not a DEX image (bad magic)");
        return nullptr;
    }
    if (rd32(bytes.data() + 36) != kHeaderSize) {
        file->fail(error, "unexpected DEX header size");
        return nullptr;
    }
    if (rd32(bytes.data() + 40) != kEndianConstant) {
        file->fail(error, "big-endian DEX images are not supported");
        return nullptr;
    }
    if (rd32(bytes.data() + 32) != bytes.size()) {
        file->fail(error, "DEX file size field does not match the image");
        return nullptr;
    }
    if (adler32(bytes.data() + 12, bytes.size() - 12) != rd32(bytes.data() + 8)) {
        file->fail(error, "DEX checksum mismatch (truncated or corrupt image)");
        return nullptr;
    }
    file->bytes_ = std::move(bytes);
    if (!file->parse_strings(error))
        return nullptr;
    file->strings_.resize(file->string_ids_.size());
    file->strings_ready_.assign(file->string_ids_.size(), false);
    if (!file->parse_types(error) || !file->parse_protos(error) || !file->parse_fields(error) ||
        !file->parse_methods(error) || !file->parse_classes(error))
        return nullptr;
    if (error)
        error->clear();
    return file;
}

bool DexFile::parse_strings(std::string* error) {
    uint32_t count = rd32(bytes_.data() + 56);
    uint32_t base = rd32(bytes_.data() + 60);
    if (!check(base, static_cast<size_t>(count) * 4))
        return fail(error, "DEX string id table exceeds the image");
    string_ids_.resize(count);
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t offset = rd32(bytes_.data() + base + 4 * i);
        if (!check(offset, 1))
            return fail(error, "DEX string data offset is out of range");
        string_ids_[i] = offset;
    }
    return true;
}

bool DexFile::parse_types(std::string* error) {
    uint32_t count = rd32(bytes_.data() + 64);
    uint32_t base = rd32(bytes_.data() + 68);
    if (!check(base, static_cast<size_t>(count) * 4))
        return fail(error, "DEX type id table exceeds the image");
    type_ids_.resize(count);
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t descriptor = rd32(bytes_.data() + base + 4 * i);
        if (descriptor >= string_ids_.size())
            return fail(error, "DEX type id references an out-of-range string");
        type_ids_[i] = descriptor;
    }
    return true;
}

bool DexFile::parse_protos(std::string* error) {
    uint32_t count = rd32(bytes_.data() + 72);
    uint32_t base = rd32(bytes_.data() + 76);
    if (!check(base, static_cast<size_t>(count) * 12))
        return fail(error, "DEX proto id table exceeds the image");
    proto_ids_.resize(count);
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t offset = base + 12 * i;
        uint32_t shorty = rd32(bytes_.data() + offset);
        uint32_t return_type = rd32(bytes_.data() + offset + 4);
        uint32_t params = rd32(bytes_.data() + offset + 8);
        if (shorty >= string_ids_.size() || return_type >= type_ids_.size())
            return fail(error, "DEX proto id references an out-of-range index");
        if (params != 0) {
            if (!check(params, 4))
                return fail(error, "DEX type list is out of range");
            uint32_t size = rd32(bytes_.data() + params);
            if (size > kMaxTypeListSize || !check(params + 4, static_cast<size_t>(size) * 2))
                return fail(error, "DEX type list exceeds the image");
            for (uint32_t k = 0; k < size; ++k) {
                if (rd16(bytes_.data() + params + 4 + 2 * k) >= type_ids_.size())
                    return fail(error, "DEX type list references an out-of-range type");
            }
        }
        proto_ids_[i] = offset;
    }
    return true;
}

bool DexFile::parse_fields(std::string* error) {
    uint32_t count = rd32(bytes_.data() + 80);
    uint32_t base = rd32(bytes_.data() + 84);
    if (!check(base, static_cast<size_t>(count) * 8))
        return fail(error, "DEX field id table exceeds the image");
    field_ids_.resize(count);
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t offset = base + 8 * i;
        uint16_t owner = rd16(bytes_.data() + offset);
        uint16_t type = rd16(bytes_.data() + offset + 2);
        uint32_t name = rd32(bytes_.data() + offset + 4);
        if (owner >= type_ids_.size() || type >= type_ids_.size() || name >= string_ids_.size())
            return fail(error, "DEX field id references an out-of-range index");
        field_ids_[i] = offset;
    }
    return true;
}

bool DexFile::parse_methods(std::string* error) {
    uint32_t count = rd32(bytes_.data() + 88);
    uint32_t base = rd32(bytes_.data() + 92);
    if (!check(base, static_cast<size_t>(count) * 8))
        return fail(error, "DEX method id table exceeds the image");
    method_ids_.resize(count);
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t offset = base + 8 * i;
        uint16_t owner = rd16(bytes_.data() + offset);
        uint16_t proto = rd16(bytes_.data() + offset + 2);
        uint32_t name = rd32(bytes_.data() + offset + 4);
        if (owner >= type_ids_.size() || proto >= proto_ids_.size() || name >= string_ids_.size())
            return fail(error, "DEX method id references an out-of-range index");
        method_ids_[i] = offset;
    }
    return true;
}

std::string DexFile::string_at(uint32_t id) const {
    if (id >= string_ids_.size())
        throw VmFault("DEX string index out of range");
    if (strings_ready_[id])
        return strings_[id];
    size_t pos = string_ids_[id];
    uint32_t units = 0;
    unsigned shift = 0;
    for (;;) {
        if (pos >= bytes_.size())
            throw VmFault("truncated DEX string length");
        uint8_t byte = bytes_[pos++];
        if (shift == 28 && byte >= 16)
            throw VmFault("invalid DEX string length");
        units |= static_cast<uint32_t>(byte & 0x7f) << shift;
        if (!(byte & 0x80))
            break;
        shift += 7;
        if (shift > 28)
            throw VmFault("invalid DEX string length");
    }
    if (units > kMaxStringUnits)
        throw VmFault("DEX string exceeds the supported length");
    auto next_unit = [&]() -> unsigned {
        if (pos >= bytes_.size())
            throw VmFault("truncated DEX string data");
        unsigned byte = bytes_[pos++];
        if (byte < 0x80)
            return byte;
        if (byte < 0xc0)
            throw VmFault("invalid DEX string continuation byte");
        if (byte < 0xe0) {
            if (pos >= bytes_.size() || (bytes_[pos] & 0xc0) != 0x80)
                throw VmFault("invalid DEX string encoding");
            unsigned value = ((byte & 0x1f) << 6) | (bytes_[pos++] & 0x3f);
            if (value < 0x80)
                throw VmFault("overlong DEX string encoding");
            return value;
        }
        if (byte < 0xf0) {
            if (pos + 1 >= bytes_.size() || (bytes_[pos] & 0xc0) != 0x80 ||
                (bytes_[pos + 1] & 0xc0) != 0x80)
                throw VmFault("invalid DEX string encoding");
            unsigned value =
                ((byte & 0x0f) << 12) | ((bytes_[pos] & 0x3f) << 6) | (bytes_[pos + 1] & 0x3f);
            pos += 2;
            if (value < 0x800)
                throw VmFault("overlong DEX string encoding");
            return value;
        }
        throw VmFault("DEX strings must be modified UTF-8");
    };
    std::string out;
    out.reserve(units);
    for (uint32_t i = 0; i < units; ++i) {
        unsigned unit = next_unit();
        if (unit >= 0xd800 && unit <= 0xdbff) {
            if (++i >= units)
                throw VmFault("unpaired DEX surrogate");
            unsigned low = next_unit();
            if (low < 0xdc00 || low > 0xdfff)
                throw VmFault("unpaired DEX surrogate");
            unit = 0x10000 + ((unit - 0xd800) << 10) + (low - 0xdc00);
        } else if (unit >= 0xdc00 && unit <= 0xdfff) {
            throw VmFault("unpaired DEX surrogate");
        }
        if (unit < 0x80) {
            out.push_back(static_cast<char>(unit));
        } else if (unit < 0x800) {
            out.push_back(static_cast<char>(0xc0 | (unit >> 6)));
            out.push_back(static_cast<char>(0x80 | (unit & 0x3f)));
        } else if (unit < 0x10000) {
            out.push_back(static_cast<char>(0xe0 | (unit >> 12)));
            out.push_back(static_cast<char>(0x80 | ((unit >> 6) & 0x3f)));
            out.push_back(static_cast<char>(0x80 | (unit & 0x3f)));
        } else {
            out.push_back(static_cast<char>(0xf0 | (unit >> 18)));
            out.push_back(static_cast<char>(0x80 | ((unit >> 12) & 0x3f)));
            out.push_back(static_cast<char>(0x80 | ((unit >> 6) & 0x3f)));
            out.push_back(static_cast<char>(0x80 | (unit & 0x3f)));
        }
    }
    if (pos >= bytes_.size() || bytes_[pos] != 0)
        throw VmFault("unterminated DEX string");
    strings_[id] = out;
    strings_ready_[id] = true;
    return out;
}

std::string DexFile::type_at(uint32_t id) const {
    if (id >= type_ids_.size())
        throw VmFault("DEX type index out of range");
    return string_at(type_ids_[id]);
}

std::string DexFile::method_owner(uint32_t id) const {
    if (id >= method_ids_.size())
        throw VmFault("DEX method index out of range");
    return type_at(rd16(bytes_.data() + method_ids_[id]));
}

std::string DexFile::method_name(uint32_t id) const {
    if (id >= method_ids_.size())
        throw VmFault("DEX method index out of range");
    return string_at(rd32(bytes_.data() + method_ids_[id] + 4));
}

uint32_t DexFile::method_proto(uint32_t id) const {
    if (id >= method_ids_.size())
        throw VmFault("DEX method index out of range");
    return rd16(bytes_.data() + method_ids_[id] + 2);
}

std::string DexFile::proto_return(uint32_t proto) const {
    if (proto >= proto_ids_.size())
        throw VmFault("DEX proto index out of range");
    return type_at(rd32(bytes_.data() + proto_ids_[proto] + 4));
}

std::vector<std::string> DexFile::proto_params(uint32_t proto) const {
    std::vector<std::string> params;
    if (proto >= proto_ids_.size())
        throw VmFault("DEX proto index out of range");
    uint32_t list = rd32(bytes_.data() + proto_ids_[proto] + 8);
    if (!list)
        return params;
    if (!check(list, 4))
        throw VmFault("DEX type list is out of range");
    uint32_t size = rd32(bytes_.data() + list);
    if (size > kMaxTypeListSize || !check(list + 4, static_cast<size_t>(size) * 2))
        throw VmFault("DEX type list exceeds the image");
    params.reserve(size);
    for (uint32_t i = 0; i < size; ++i)
        params.push_back(type_at(rd16(bytes_.data() + list + 4 + 2 * i)));
    return params;
}

std::string DexFile::method_signature(uint32_t id) const {
    uint32_t proto = method_proto(id);
    std::string signature = "(";
    for (const auto& param : proto_params(proto))
        signature += param;
    signature += ")";
    signature += proto_return(proto);
    return signature;
}

std::string DexFile::field_owner(uint32_t id) const {
    if (id >= field_ids_.size())
        throw VmFault("DEX field index out of range");
    return type_at(rd16(bytes_.data() + field_ids_[id]));
}

std::string DexFile::field_name(uint32_t id) const {
    if (id >= field_ids_.size())
        throw VmFault("DEX field index out of range");
    return string_at(rd32(bytes_.data() + field_ids_[id] + 4));
}

std::string DexFile::field_type(uint32_t id) const {
    if (id >= field_ids_.size())
        throw VmFault("DEX field index out of range");
    return type_at(rd16(bytes_.data() + field_ids_[id] + 2));
}

bool DexFile::decode_encoded_value(size_t& pos, Value* numeric, std::string* text, bool* has_text,
                                   unsigned depth, std::string* error) {
    if (depth > 8)
        return fail(error, "DEX encoded value nesting is too deep");
    if (!check(pos, 1))
        return fail(error, "truncated DEX encoded value");
    uint8_t header = bytes_[pos++];
    uint8_t type = header & 0x1f;
    uint8_t arg = header >> 5;
    auto read_unsigned = [&](uint8_t width, uint64_t* out) -> bool {
        if (!check(pos, width))
            return fail(error, "truncated DEX encoded value payload");
        uint64_t value = 0;
        for (uint8_t i = 0; i < width; ++i)
            value |= static_cast<uint64_t>(bytes_[pos + i]) << (8 * i);
        pos += width;
        *out = value;
        return true;
    };
    auto read_signed = [&](uint8_t width, int64_t* out) -> bool {
        uint64_t raw = 0;
        if (!read_unsigned(width, &raw))
            return false;
        uint64_t sign_bit = 1ull << (width * 8 - 1);
        if (raw & sign_bit)
            raw |= ~((sign_bit << 1) - 1);
        *out = static_cast<int64_t>(raw);
        return true;
    };
    auto read_index = [&](uint32_t* out) -> bool {
        uint64_t raw = 0;
        if (!read_unsigned(static_cast<uint8_t>(arg + 1), &raw))
            return false;
        *out = static_cast<uint32_t>(raw);
        return true;
    };
    *has_text = false;
    *numeric = Value();
    switch (type) {
    case 0x00:   // byte
    case 0x02:   // short
    case 0x03:   // char
    case 0x04: { // int
        int64_t value = 0;
        if (!read_signed(static_cast<uint8_t>(arg + 1), &value))
            return false;
        *numeric = Value::of_int(static_cast<int32_t>(value));
        return true;
    }
    case 0x06: { // long
        int64_t value = 0;
        if (!read_signed(static_cast<uint8_t>(arg + 1), &value))
            return false;
        *numeric = Value::of_wide(value);
        return true;
    }
    case 0x10: { // float
        uint64_t raw = 0;
        if (!read_unsigned(static_cast<uint8_t>(arg + 1), &raw))
            return false;
        float value = 0;
        uint32_t bits = static_cast<uint32_t>(raw << ((3 - arg) * 8));
        std::memcpy(&value, &bits, sizeof(value));
        *numeric = Value::of_float(value);
        return true;
    }
    case 0x11: { // double
        uint64_t raw = 0;
        if (!read_unsigned(static_cast<uint8_t>(arg + 1), &raw))
            return false;
        double value = 0;
        uint64_t bits = raw << ((7 - arg) * 8);
        std::memcpy(&value, &bits, sizeof(value));
        *numeric = Value::of_double(value);
        return true;
    }
    case 0x17: { // string
        uint32_t id = 0;
        if (!read_index(&id))
            return false;
        if (id >= string_ids_.size())
            return fail(error, "DEX encoded string index is out of range");
        *text = string_at(id);
        *has_text = true;
        return true;
    }
    case 0x1e: // null
        return true;
    case 0x1f: // boolean
        *numeric = Value::of_int(arg ? 1 : 0);
        return true;
    case 0x18:   // type
    case 0x19:   // field
    case 0x1a:   // method
    case 0x1b: { // enum
        uint32_t ignored = 0;
        return read_index(&ignored);
    }
    case 0x1c: { // array
        if (!check(pos, 1))
            return fail(error, "truncated DEX encoded array");
        uint32_t count = 0;
        unsigned shift = 0;
        for (;;) {
            if (!check(pos, 1))
                return fail(error, "truncated DEX encoded array");
            uint8_t byte = bytes_[pos++];
            if (shift == 28 && byte >= 16)
                return fail(error, "invalid DEX encoded array length");
            count |= static_cast<uint32_t>(byte & 0x7f) << shift;
            if (!(byte & 0x80))
                break;
            shift += 7;
            if (shift > 28)
                return fail(error, "invalid DEX encoded array length");
        }
        for (uint32_t i = 0; i < count; ++i) {
            Value ignored_value;
            std::string ignored_text;
            bool ignored_has_text = false;
            if (!decode_encoded_value(pos, &ignored_value, &ignored_text, &ignored_has_text,
                                      depth + 1, error))
                return false;
        }
        return true;
    }
    case 0x1d: { // annotation
        uint32_t ignored_type = 0;
        if (!read_index(&ignored_type))
            return false;
        uint32_t count = 0;
        unsigned shift = 0;
        for (;;) {
            if (!check(pos, 1))
                return fail(error, "truncated DEX annotation");
            uint8_t byte = bytes_[pos++];
            if (shift == 28 && byte >= 16)
                return fail(error, "invalid DEX annotation size");
            count |= static_cast<uint32_t>(byte & 0x7f) << shift;
            if (!(byte & 0x80))
                break;
            shift += 7;
            if (shift > 28)
                return fail(error, "invalid DEX annotation size");
        }
        for (uint32_t i = 0; i < count; ++i) {
            uint32_t name = 0;
            if (!read_index(&name))
                return false;
            Value ignored_value;
            std::string ignored_text;
            bool ignored_has_text = false;
            if (!decode_encoded_value(pos, &ignored_value, &ignored_text, &ignored_has_text,
                                      depth + 1, error))
                return false;
        }
        return true;
    }
    default:
        return fail(error, "unsupported DEX encoded value type");
    }
}

bool DexFile::parse_class_data(ClassDef* cls, uint32_t offset, std::string* error) {
    size_t pos = offset;
    auto uleb = [&](uint32_t* out) -> bool {
        uint32_t value = 0;
        unsigned shift = 0;
        for (;;) {
            if (!check(pos, 1))
                return fail(error, "truncated DEX class data");
            uint8_t byte = bytes_[pos++];
            if (shift == 28 && byte >= 16)
                return fail(error, "invalid DEX class data length");
            value |= static_cast<uint32_t>(byte & 0x7f) << shift;
            if (!(byte & 0x80))
                break;
            shift += 7;
            if (shift > 28)
                return fail(error, "invalid DEX class data length");
        }
        *out = value;
        return true;
    };
    uint32_t static_count = 0, instance_count = 0, direct_count = 0, virtual_count = 0;
    if (!uleb(&static_count) || !uleb(&instance_count) || !uleb(&direct_count) ||
        !uleb(&virtual_count))
        return false;
    if (static_count > field_ids_.size() || instance_count > field_ids_.size() ||
        direct_count > method_ids_.size() || virtual_count > method_ids_.size())
        return fail(error, "DEX class data counts exceed the image tables");

    auto read_fields = [&](uint32_t count, bool is_static, std::vector<FieldDef>* out) -> bool {
        uint32_t index = 0;
        for (uint32_t i = 0; i < count; ++i) {
            uint32_t delta = 0, access = 0;
            if (!uleb(&delta) || !uleb(&access))
                return false;
            if ((i != 0 && delta == 0) || delta > field_ids_.size() - index)
                return fail(error, "invalid DEX encoded field index");
            index += delta;
            if (index >= field_ids_.size())
                return fail(error, "DEX encoded field index is out of range");
            FieldDef field;
            field.owner = cls->descriptor;
            field.name = field_name(index);
            field.type = field_type(index);
            field.access = access;
            field.is_static = is_static;
            out->push_back(std::move(field));
        }
        return true;
    };
    if (!read_fields(static_count, true, &cls->static_fields) ||
        !read_fields(instance_count, false, &cls->instance_fields))
        return false;

    auto read_methods = [&](uint32_t count, bool is_direct, std::vector<MethodDef>* out) -> bool {
        uint32_t index = 0;
        for (uint32_t i = 0; i < count; ++i) {
            uint32_t delta = 0, access = 0, code = 0;
            if (!uleb(&delta) || !uleb(&access) || !uleb(&code))
                return false;
            if ((i != 0 && delta == 0) || delta > method_ids_.size() - index)
                return fail(error, "invalid DEX encoded method index");
            index += delta;
            if (index >= method_ids_.size())
                return fail(error, "DEX encoded method index is out of range");
            MethodDef method;
            method.owner = cls->descriptor;
            method.name = method_name(index);
            method.signature = method_signature(index);
            method.access = access;
            method.is_static = (access & kAccStatic) != 0;
            method.is_direct = is_direct;
            method.code_offset = code;
            if (code != 0) {
                if (!check(code, 16))
                    return fail(error, "DEX code item is out of range");
                const uint8_t* item = bytes_.data() + code;
                method.registers = rd16(item);
                method.ins = rd16(item + 2);
                method.insns_units = rd32(item + 12);
                if (method.registers == 0 || method.ins > method.registers ||
                    !check(static_cast<size_t>(code) + 16,
                           static_cast<size_t>(method.insns_units) * 2))
                    return fail(error, "DEX code item exceeds the image");
                method.insns = item + 16;
            } else if (!(access & (kAccAbstract | kAccNative))) {
                return fail(error, "DEX method without code is neither abstract nor native");
            }
            out->push_back(std::move(method));
        }
        return true;
    };
    return read_methods(direct_count, true, &cls->direct_methods) &&
           read_methods(virtual_count, false, &cls->virtual_methods);
}

bool DexFile::parse_classes(std::string* error) {
    uint32_t count = rd32(bytes_.data() + 96);
    uint32_t base = rd32(bytes_.data() + 100);
    if (!check(base, static_cast<size_t>(count) * 32))
        return fail(error, "DEX class definition table exceeds the image");
    if (count > kMaxClasses)
        return fail(error, "DEX declares too many classes");
    classes_.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t offset = base + 32 * i;
        ClassDef cls;
        cls.dex = this;
        uint32_t class_idx = rd32(bytes_.data() + offset);
        uint32_t super_idx = rd32(bytes_.data() + offset + 8);
        uint32_t data_off = rd32(bytes_.data() + offset + 24);
        uint32_t static_values = rd32(bytes_.data() + offset + 28);
        if (class_idx >= type_ids_.size())
            return fail(error, "DEX class definition references an out-of-range type");
        if (super_idx != 0xffffffffu && super_idx >= type_ids_.size())
            return fail(error, "DEX superclass index is out of range");
        cls.descriptor = type_at(class_idx);
        cls.superclass = super_idx == 0xffffffffu ? std::string() : type_at(super_idx);
        cls.access = rd32(bytes_.data() + offset + 4);
        if (data_off != 0 && !parse_class_data(&cls, data_off, error))
            return false;
        if (static_values != 0) {
            size_t pos = static_values;
            if (!check(pos, 1))
                return fail(error, "DEX static values are out of range");
            uint32_t value_count = 0;
            unsigned shift = 0;
            for (;;) {
                if (!check(pos, 1))
                    return fail(error, "truncated DEX static values");
                uint8_t byte = bytes_[pos++];
                if (shift == 28 && byte >= 16)
                    return fail(error, "invalid DEX static value count");
                value_count |= static_cast<uint32_t>(byte & 0x7f) << shift;
                if (!(byte & 0x80))
                    break;
                shift += 7;
                if (shift > 28)
                    return fail(error, "invalid DEX static value count");
            }
            if (value_count > cls.static_fields.size())
                return fail(error, "DEX static values exceed the declared fields");
            for (uint32_t v = 0; v < value_count; ++v) {
                Value numeric;
                std::string text;
                bool has_text = false;
                if (!decode_encoded_value(pos, &numeric, &text, &has_text, 0, error))
                    return false;
                FieldDef& field = cls.static_fields[v];
                field.initial = numeric;
                field.initial_text = std::move(text);
                field.has_initial_text = has_text;
            }
        }
        classes_.push_back(std::move(cls));
    }
    return true;
}

// ---------------------------------------------------------------------------
// Class model helpers
// ---------------------------------------------------------------------------

const MethodDef* ClassDef::find_direct(const std::string& name, const std::string& sig) const {
    for (const auto& method : direct_methods)
        if (method.name == name && method.signature == sig)
            return &method;
    return nullptr;
}

const MethodDef* ClassDef::find_virtual(const std::string& name, const std::string& sig) const {
    for (const auto& method : virtual_methods)
        if (method.name == name && method.signature == sig)
            return &method;
    return nullptr;
}

const FieldDef* ClassDef::find_instance_field(const std::string& name) const {
    for (const auto& field : instance_fields)
        if (field.name == name)
            return &field;
    return nullptr;
}

const FieldDef* ClassDef::find_static_field(const std::string& name) const {
    for (const auto& field : static_fields)
        if (field.name == name)
            return &field;
    return nullptr;
}

// ---------------------------------------------------------------------------
// Class pool
// ---------------------------------------------------------------------------

ClassPool::ClassPool() = default;
ClassPool::~ClassPool() = default;

bool ClassPool::add_dex(std::vector<uint8_t> bytes, std::string* error) {
    if (files_.size() >= kMaxDexFiles) {
        if (error)
            *error = "too many DEX files (limit " + std::to_string(kMaxDexFiles) + ")";
        return false;
    }
    std::unique_ptr<DexFile> file;
    try {
        file = DexFile::parse(std::move(bytes), error);
    } catch (const VmFault& fault) {
        if (error)
            *error = fault.what();
        return false;
    }
    if (!file)
        return false;
    for (auto& cls : file->classes()) {
        // First definition wins, matching ART's behaviour when a duplicate
        // descriptor appears in a later DEX file.
        if (classes_.count(cls.descriptor) != 0)
            continue;
        if (class_count_ >= kMaxClasses) {
            if (error)
                *error = "DEX class count exceeds the loader limit";
            return false;
        }
        classes_.emplace(cls.descriptor, &cls);
        ++class_count_;
    }
    files_.push_back(std::move(file));
    if (error)
        error->clear();
    return true;
}

const ClassDef* ClassPool::find_class(const std::string& descriptor) const {
    auto it = classes_.find(descriptor);
    return it == classes_.end() ? nullptr : it->second;
}

const MethodDef* ClassPool::find_method(const std::string& descriptor, const std::string& name,
                                        const std::string& signature) const {
    const ClassDef* cls = find_class(descriptor);
    for (unsigned depth = 0; cls != nullptr && depth < 32; ++depth) {
        if (const MethodDef* method = cls->find_virtual(name, signature))
            return method;
        if (const MethodDef* method = cls->find_direct(name, signature))
            return method;
        cls = cls->superclass.empty() ? nullptr : find_class(cls->superclass);
    }
    return nullptr;
}

std::vector<std::string> ClassPool::class_names() const {
    std::vector<std::string> names;
    names.reserve(classes_.size());
    for (const auto& entry : classes_)
        names.push_back(entry.first);
    std::sort(names.begin(), names.end());
    return names;
}

// ---------------------------------------------------------------------------
// Interpreter
// ---------------------------------------------------------------------------

namespace {

// Instruction width in 16-bit code units. A zero result marks an opcode this
// runtime does not implement; both the code scanner and the interpreter report
// it by name instead of guessing a width.
uint32_t insn_width(uint8_t op) {
    if (op >= 0x7b && op <= 0x8f)
        return 1; // unary
    if (op >= 0x90 && op <= 0xaf)
        return 2; // binary
    if (op >= 0xb0 && op <= 0xcf)
        return 1; // /2addr
    if (op >= 0xd0 && op <= 0xd7)
        return 2; // literal 16
    if (op >= 0xd8 && op <= 0xe2)
        return 2; // literal 8
    if (op >= 0x2d && op <= 0x31)
        return 2; // compare
    if (op >= 0x32 && op <= 0x3d)
        return 2; // if / if-zero
    if (op >= 0x44 && op <= 0x51)
        return 2; // array get / put
    if (op >= 0x52 && op <= 0x6d)
        return 2; // instance / static field access
    if (op >= 0x6e && op <= 0x72)
        return 3; // invoke 35c
    if (op >= 0x74 && op <= 0x78)
        return 3; // invoke 3rc
    switch (op) {
    case 0x00:
    case 0x01:
    case 0x04:
    case 0x07:
    case 0x0a:
    case 0x0b:
    case 0x0c:
    case 0x0d:
    case 0x0e:
    case 0x0f:
    case 0x10:
    case 0x11:
    case 0x12:
    case 0x1d:
    case 0x1e:
    case 0x21:
    case 0x27:
    case 0x28:
        return 1;
    case 0x02:
    case 0x05:
    case 0x08:
    case 0x13:
    case 0x15:
    case 0x16:
    case 0x19:
    case 0x1a:
    case 0x1c:
    case 0x1f:
    case 0x20:
    case 0x22:
    case 0x23:
    case 0x29:
        return 2;
    case 0x03:
    case 0x06:
    case 0x09:
    case 0x14:
    case 0x17:
    case 0x1b:
    case 0x24:
    case 0x25:
    case 0x26:
    case 0x2a:
    case 0x2b:
    case 0x2c:
        return 3;
    case 0x18:
        return 5;
    case 0xfa:
    case 0xfb:
        return 4;
    case 0xfc:
    case 0xfd:
        return 3;
    case 0xfe:
    case 0xff:
        return 2;
    default:
        return 0; // unused or unsupported opcode
    }
}

const char* opcode_name(uint8_t op) {
    switch (op) {
    case 0x00:
        return "nop";
    case 0x01:
        return "move";
    case 0x02:
        return "move/from16";
    case 0x03:
        return "move/16";
    case 0x04:
        return "move-wide";
    case 0x05:
        return "move-wide/from16";
    case 0x06:
        return "move-wide/16";
    case 0x07:
        return "move-object";
    case 0x08:
        return "move-object/from16";
    case 0x09:
        return "move-object/16";
    case 0x0a:
        return "move-result";
    case 0x0b:
        return "move-result-wide";
    case 0x0c:
        return "move-result-object";
    case 0x0d:
        return "move-exception";
    case 0x0e:
        return "return-void";
    case 0x0f:
        return "return";
    case 0x10:
        return "return-wide";
    case 0x11:
        return "return-object";
    case 0x12:
        return "const/4";
    case 0x13:
        return "const/16";
    case 0x14:
        return "const";
    case 0x15:
        return "const/high16";
    case 0x16:
        return "const-wide/16";
    case 0x17:
        return "const-wide/32";
    case 0x18:
        return "const-wide";
    case 0x19:
        return "const-wide/high16";
    case 0x1a:
        return "const-string";
    case 0x1b:
        return "const-string/jumbo";
    case 0x1c:
        return "const-class";
    case 0x1d:
        return "monitor-enter";
    case 0x1e:
        return "monitor-exit";
    case 0x1f:
        return "check-cast";
    case 0x20:
        return "instance-of";
    case 0x21:
        return "array-length";
    case 0x22:
        return "new-instance";
    case 0x23:
        return "new-array";
    case 0x24:
        return "filled-new-array";
    case 0x25:
        return "filled-new-array/range";
    case 0x26:
        return "fill-array-data";
    case 0x27:
        return "throw";
    case 0x28:
        return "goto";
    case 0x29:
        return "goto/16";
    case 0x2a:
        return "goto/32";
    case 0x2b:
        return "packed-switch";
    case 0x2c:
        return "sparse-switch";
    case 0x2d:
        return "cmpl-float";
    case 0x2e:
        return "cmpg-float";
    case 0x2f:
        return "cmpl-double";
    case 0x30:
        return "cmpg-double";
    case 0x31:
        return "cmp-long";
    case 0x32:
        return "if-eq";
    case 0x33:
        return "if-ne";
    case 0x34:
        return "if-lt";
    case 0x35:
        return "if-ge";
    case 0x36:
        return "if-gt";
    case 0x37:
        return "if-le";
    case 0x38:
        return "if-eqz";
    case 0x39:
        return "if-nez";
    case 0x3a:
        return "if-ltz";
    case 0x3b:
        return "if-gez";
    case 0x3c:
        return "if-gtz";
    case 0x3d:
        return "if-lez";
    case 0x44:
        return "aget";
    case 0x45:
        return "aget-wide";
    case 0x46:
        return "aget-object";
    case 0x47:
        return "aget-boolean";
    case 0x48:
        return "aget-byte";
    case 0x49:
        return "aget-char";
    case 0x4a:
        return "aget-short";
    case 0x4b:
        return "aput";
    case 0x4c:
        return "aput-wide";
    case 0x4d:
        return "aput-object";
    case 0x4e:
        return "aput-boolean";
    case 0x4f:
        return "aput-byte";
    case 0x50:
        return "aput-char";
    case 0x51:
        return "aput-short";
    case 0x52:
        return "iget";
    case 0x53:
        return "iget-wide";
    case 0x54:
        return "iget-object";
    case 0x55:
        return "iget-boolean";
    case 0x56:
        return "iget-byte";
    case 0x57:
        return "iget-char";
    case 0x58:
        return "iget-short";
    case 0x59:
        return "iput";
    case 0x5a:
        return "iput-wide";
    case 0x5b:
        return "iput-object";
    case 0x5c:
        return "iput-boolean";
    case 0x5d:
        return "iput-byte";
    case 0x5e:
        return "iput-char";
    case 0x5f:
        return "iput-short";
    case 0x60:
        return "sget";
    case 0x61:
        return "sget-wide";
    case 0x62:
        return "sget-object";
    case 0x63:
        return "sget-boolean";
    case 0x64:
        return "sget-byte";
    case 0x65:
        return "sget-char";
    case 0x66:
        return "sget-short";
    case 0x67:
        return "sput";
    case 0x68:
        return "sput-wide";
    case 0x69:
        return "sput-object";
    case 0x6a:
        return "sput-boolean";
    case 0x6b:
        return "sput-byte";
    case 0x6c:
        return "sput-char";
    case 0x6d:
        return "sput-short";
    case 0x6e:
        return "invoke-virtual";
    case 0x6f:
        return "invoke-super";
    case 0x70:
        return "invoke-direct";
    case 0x71:
        return "invoke-static";
    case 0x72:
        return "invoke-interface";
    case 0x74:
        return "invoke-virtual/range";
    case 0x75:
        return "invoke-super/range";
    case 0x76:
        return "invoke-direct/range";
    case 0x77:
        return "invoke-static/range";
    case 0x78:
        return "invoke-interface/range";
    case 0x7b:
        return "neg-int";
    case 0x7c:
        return "neg-long";
    case 0x7d:
        return "neg-float";
    case 0x7e:
        return "neg-double";
    case 0x7f:
        return "not-int";
    case 0x80:
        return "not-long";
    case 0x81:
        return "int-to-long";
    case 0x82:
        return "int-to-float";
    case 0x83:
        return "int-to-double";
    case 0x84:
        return "long-to-int";
    case 0x85:
        return "long-to-float";
    case 0x86:
        return "long-to-double";
    case 0x87:
        return "float-to-int";
    case 0x88:
        return "float-to-long";
    case 0x89:
        return "float-to-double";
    case 0x8a:
        return "double-to-int";
    case 0x8b:
        return "double-to-long";
    case 0x8c:
        return "double-to-float";
    case 0x8d:
        return "int-to-byte";
    case 0x8e:
        return "int-to-char";
    case 0x8f:
        return "int-to-short";
    case 0x90:
        return "add-int";
    case 0x91:
        return "sub-int";
    case 0x92:
        return "mul-int";
    case 0x93:
        return "div-int";
    case 0x94:
        return "rem-int";
    case 0x95:
        return "and-int";
    case 0x96:
        return "or-int";
    case 0x97:
        return "xor-int";
    case 0x98:
        return "shl-int";
    case 0x99:
        return "shr-int";
    case 0x9a:
        return "ushr-int";
    case 0x9b:
        return "add-long";
    case 0x9c:
        return "sub-long";
    case 0x9d:
        return "mul-long";
    case 0x9e:
        return "div-long";
    case 0x9f:
        return "rem-long";
    case 0xa0:
        return "and-long";
    case 0xa1:
        return "or-long";
    case 0xa2:
        return "xor-long";
    case 0xa3:
        return "shl-long";
    case 0xa4:
        return "shr-long";
    case 0xa5:
        return "ushr-long";
    case 0xa6:
        return "add-float";
    case 0xa7:
        return "sub-float";
    case 0xa8:
        return "mul-float";
    case 0xa9:
        return "div-float";
    case 0xaa:
        return "rem-float";
    case 0xab:
        return "add-double";
    case 0xac:
        return "sub-double";
    case 0xad:
        return "mul-double";
    case 0xae:
        return "div-double";
    case 0xaf:
        return "rem-double";
    case 0xb0:
        return "add-int/2addr";
    case 0xb1:
        return "sub-int/2addr";
    case 0xb2:
        return "mul-int/2addr";
    case 0xb3:
        return "div-int/2addr";
    case 0xb4:
        return "rem-int/2addr";
    case 0xb5:
        return "and-int/2addr";
    case 0xb6:
        return "or-int/2addr";
    case 0xb7:
        return "xor-int/2addr";
    case 0xb8:
        return "shl-int/2addr";
    case 0xb9:
        return "shr-int/2addr";
    case 0xba:
        return "ushr-int/2addr";
    case 0xbb:
        return "add-long/2addr";
    case 0xbc:
        return "sub-long/2addr";
    case 0xbd:
        return "mul-long/2addr";
    case 0xbe:
        return "div-long/2addr";
    case 0xbf:
        return "rem-long/2addr";
    case 0xc0:
        return "and-long/2addr";
    case 0xc1:
        return "or-long/2addr";
    case 0xc2:
        return "xor-long/2addr";
    case 0xc3:
        return "shl-long/2addr";
    case 0xc4:
        return "shr-long/2addr";
    case 0xc5:
        return "ushr-long/2addr";
    case 0xc6:
        return "add-float/2addr";
    case 0xc7:
        return "sub-float/2addr";
    case 0xc8:
        return "mul-float/2addr";
    case 0xc9:
        return "div-float/2addr";
    case 0xca:
        return "rem-float/2addr";
    case 0xcb:
        return "add-double/2addr";
    case 0xcc:
        return "sub-double/2addr";
    case 0xcd:
        return "mul-double/2addr";
    case 0xce:
        return "div-double/2addr";
    case 0xcf:
        return "rem-double/2addr";
    case 0xd0:
        return "add-int/lit16";
    case 0xd1:
        return "rsub-int";
    case 0xd2:
        return "mul-int/lit16";
    case 0xd3:
        return "div-int/lit16";
    case 0xd4:
        return "rem-int/lit16";
    case 0xd5:
        return "and-int/lit16";
    case 0xd6:
        return "or-int/lit16";
    case 0xd7:
        return "xor-int/lit16";
    case 0xd8:
        return "add-int/lit8";
    case 0xd9:
        return "rsub-int/lit8";
    case 0xda:
        return "mul-int/lit8";
    case 0xdb:
        return "div-int/lit8";
    case 0xdc:
        return "rem-int/lit8";
    case 0xdd:
        return "and-int/lit8";
    case 0xde:
        return "or-int/lit8";
    case 0xdf:
        return "xor-int/lit8";
    case 0xe0:
        return "shl-int/lit8";
    case 0xe1:
        return "shr-int/lit8";
    case 0xe2:
        return "ushr-int/lit8";
    default:
        return "unused/unsupported";
    }
}

int32_t java_float_to_int(float v) {
    if (v != v)
        return 0;
    if (v >= 2147483647.0f)
        return std::numeric_limits<int32_t>::max();
    if (v <= -2147483648.0f)
        return std::numeric_limits<int32_t>::min();
    return static_cast<int32_t>(v);
}

int64_t java_double_to_long(double v) {
    if (v != v)
        return 0;
    if (v >= 9223372036854775807.0)
        return std::numeric_limits<int64_t>::max();
    if (v <= -9223372036854775808.0)
        return std::numeric_limits<int64_t>::min();
    return static_cast<int64_t>(v);
}

int32_t java_double_to_int(double v) {
    if (v != v)
        return 0;
    if (v >= 2147483647.0)
        return std::numeric_limits<int32_t>::max();
    if (v <= -2147483648.0)
        return std::numeric_limits<int32_t>::min();
    return static_cast<int32_t>(v);
}

uint32_t payload_units(const uint8_t* code, uint32_t units, uint32_t at) {
    if (at + 2 > units)
        throw VmFault("DEX payload offset is out of range");
    uint16_t marker = rd16(code + 2 * at);
    switch (marker) {
    case 0x0100: // packed-switch payload
        return 4 + 2 * static_cast<uint32_t>(rd16(code + 2 * at + 2));
    case 0x0200: // sparse-switch payload
        return 2 + 4 * static_cast<uint32_t>(rd16(code + 2 * at + 2));
    case 0x0300: { // fill-array-data payload
        if (at + 4 > units)
            throw VmFault("DEX fill-array-data payload is truncated");
        uint32_t width = rd16(code + 2 * at + 2);
        uint32_t count = rd32(code + 2 * at + 4);
        if (width != 1 && width != 2 && width != 4 && width != 8)
            throw VmFault("DEX fill-array-data element width is invalid");
        return 4 + (count * width + 1) / 2;
    }
    default:
        throw VmFault("expected a DEX payload");
    }
}

} // namespace

struct Vm::Object {
    std::string cls;
    std::string text; // java.lang.String payload
    std::vector<std::string> field_names;
    std::vector<Value> fields;
    bool is_array = false;
    std::string element_type;
    std::vector<Value> elements;
};

struct Vm::Frame {
    const ClassDef* cls = nullptr;
    const MethodDef* method = nullptr;
    std::vector<Value> regs;
    uint32_t pc = 0;
    uint32_t current_pc = 0;
    Value caught;
    bool has_caught = false;
};

struct Vm::CallContext {
    size_t base_depth = 0;
};

Vm::Vm(const ClassPool& pool, HostBridge* bridge, Limits limits)
    : pool_(pool), bridge_(bridge), limits_(limits) {}

Vm::~Vm() = default;

// ---------------------------------------------------------------------------
// Heap
// ---------------------------------------------------------------------------

Vm::Object& Vm::heap(ObjectRef ref) {
    if (ref >= heap_.size())
        throw VmFault("object reference is out of range");
    return *heap_[ref];
}

const Vm::Object& Vm::heap(ObjectRef ref) const {
    if (ref >= heap_.size())
        throw VmFault("object reference is out of range");
    return *heap_[ref];
}

Value Vm::default_for(const std::string& type) const {
    if (type.empty())
        return Value();
    switch (type[0]) {
    case 'I':
    case 'Z':
    case 'B':
    case 'S':
    case 'C':
        return Value::of_int(0);
    case 'J':
        return Value::of_wide(0);
    case 'F':
        return Value::of_float(0.0f);
    case 'D':
        return Value::of_double(0.0);
    default:
        return Value::null();
    }
}

ObjectRef Vm::allocate(const std::string& cls) {
    if (heap_.size() >= limits_.max_heap_objects)
        throw VmFault("heap object limit reached (" + std::to_string(limits_.max_heap_objects) +
                      ")");
    auto object = std::make_unique<Object>();
    object->cls = cls;
    const ClassDef* def = pool_.find_class(cls);
    if (def) {
        // Flatten instance fields superclass-first so field indices are stable.
        std::vector<const ClassDef*> chain;
        for (const ClassDef* current = def; current != nullptr && chain.size() < 32;
             current = current->superclass.empty() ? nullptr
                                                   : pool_.find_class(current->superclass))
            chain.push_back(current);
        for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
            for (const auto& field : (*it)->instance_fields) {
                object->field_names.push_back(field.name);
                object->fields.push_back(default_for(field.type));
            }
        }
    }
    heap_.push_back(std::move(object));
    ++stats_.allocations;
    return static_cast<ObjectRef>(heap_.size() - 1);
}

ObjectRef Vm::allocate_array(const std::string& element_type, uint32_t length) {
    if (length > limits_.max_array_length)
        throw VmFault("array length exceeds the runtime limit");
    ObjectRef ref = allocate("[array");
    Object& object = heap(ref);
    object.is_array = true;
    object.element_type = element_type;
    object.elements.assign(length, default_for(element_type));
    return ref;
}

const ClassDef* Vm::class_of(const Value& value) const {
    if (value.type != ValueType::kObject)
        return nullptr;
    return pool_.find_class(heap(value.ref).cls);
}

bool Vm::is_assignable(const std::string& cls, const std::string& target) const {
    if (cls == target)
        return true;
    if (target == "Ljava/lang/Object;")
        return true;
    if (cls.empty())
        return false;
    std::string current = cls;
    for (unsigned depth = 0; depth < 32 && !current.empty(); ++depth) {
        if (current == target)
            return true;
        const ClassDef* def = pool_.find_class(current);
        if (def) {
            current = def->superclass;
            continue;
        }
        const std::string* super = bridge_ ? bridge_->framework_superclass(current) : nullptr;
        if (super == nullptr)
            return false;
        current = *super;
    }
    return false;
}

// ---------------------------------------------------------------------------
// Code validation and try/catch parsing
// ---------------------------------------------------------------------------

namespace {

std::string hex_byte(uint8_t value) {
    char buffer[8];
    std::snprintf(buffer, sizeof(buffer), "0x%02x", value);
    return buffer;
}

// Scans the instruction stream once per method and records which code units
// start an instruction. Unsupported opcodes and truncated instructions are
// rejected here, before any execution.
void ensure_scanned(const MethodDef& method) {
    if (method.code_scanned)
        return;
    method.code_scanned = true;
    const uint8_t* code = method.insns;
    uint32_t units = method.insns_units;
    method.boundary.assign(units, 0);
    for (uint32_t at = 0; at < units;) {
        uint16_t word = rd16(code + 2 * at);
        uint8_t op = static_cast<uint8_t>(word & 0xff);
        uint32_t width = 0;
        if (op == 0x00 && (word >> 8) != 0) {
            width = payload_units(code, units, at);
        } else {
            width = insn_width(op);
            if (width == 0)
                throw VmFault("unsupported DEX opcode " + hex_byte(op) + " (" + opcode_name(op) +
                              ") at code unit " + std::to_string(at));
            method.boundary[at] = 1;
        }
        if (at + width > units)
            throw VmFault("truncated DEX instruction at code unit " + std::to_string(at));
        at += width;
    }
}

int32_t read_sleb(const uint8_t* data, size_t size, size_t& pos) {
    int32_t value = 0;
    unsigned shift = 0;
    uint8_t byte = 0;
    do {
        if (pos >= size)
            throw VmFault("truncated DEX signed LEB128");
        byte = data[pos++];
        if (shift == 28 && byte >= 8)
            throw VmFault("invalid DEX signed LEB128");
        value |= static_cast<int32_t>(byte & 0x7f) << shift;
        shift += 7;
        if (shift > 35)
            throw VmFault("invalid DEX signed LEB128");
    } while (byte & 0x80);
    if (shift < 32 && (byte & 0x40))
        value |= static_cast<int32_t>(~((1u << shift) - 1u));
    return value;
}

uint32_t read_uleb(const uint8_t* data, size_t size, size_t& pos) {
    uint32_t value = 0;
    unsigned shift = 0;
    for (;;) {
        if (pos >= size)
            throw VmFault("truncated DEX unsigned LEB128");
        uint8_t byte = data[pos++];
        if (shift == 28 && byte >= 16)
            throw VmFault("invalid DEX unsigned LEB128");
        value |= static_cast<uint32_t>(byte & 0x7f) << shift;
        if (!(byte & 0x80))
            return value;
        shift += 7;
        if (shift > 28)
            throw VmFault("invalid DEX unsigned LEB128");
    }
}

void append_u32(std::vector<uint8_t>& out, uint32_t value) {
    for (int i = 0; i < 4; ++i)
        out.push_back(static_cast<uint8_t>((value >> (8 * i)) & 0xff));
}

uint32_t read_u32(const std::vector<uint8_t>& data, size_t offset) {
    if (offset + 4 > data.size())
        throw VmFault("corrupt DEX try data");
    return rd32(data.data() + offset);
}

// Serializes a method's try items into a flat, bounds-checked form:
//   uint32 try_count
//   try_count * { uint32 start, uint32 end, uint32 handler_offset }
//   handler lists: uint32 count, count * { uint32 type_index, uint32 target }
// type_index 0xffffffff marks a catch-all handler.
void ensure_tries(const ClassDef* cls, const MethodDef& method) {
    if (method.tries_parsed)
        return;
    method.tries_parsed = true;
    const auto* dex = static_cast<const DexFile*>(cls->dex);
    const std::vector<uint8_t>& bytes = dex->bytes();
    const uint8_t* data = bytes.data();
    const size_t size = bytes.size();
    uint32_t code = method.code_offset;
    if (code == 0 || code + 8 > size)
        throw VmFault("DEX code item is out of range");
    uint32_t tries = rd16(data + code + 6);
    append_u32(method.try_data, tries);
    if (tries == 0)
        return;
    size_t pos = static_cast<size_t>(code) + 16 + static_cast<size_t>(method.insns_units) * 2;
    if (method.insns_units & 1)
        pos += 2; // padding so try items stay 4-byte aligned
    if (pos + static_cast<size_t>(tries) * 8 > size)
        throw VmFault("DEX try items exceed the image");
    std::vector<std::vector<std::pair<uint32_t, uint32_t>>> handlers;
    std::vector<std::pair<uint32_t, uint32_t>> ranges;
    handlers.reserve(tries);
    ranges.reserve(tries);
    for (uint32_t i = 0; i < tries; ++i) {
        const uint8_t* item = data + pos + 8 * i;
        uint32_t start = rd32(item);
        uint32_t count = rd16(item + 4);
        uint32_t handler_off = rd16(item + 6);
        size_t hpos = static_cast<size_t>(code) + handler_off;
        if (start + count > method.insns_units)
            throw VmFault("DEX try item exceeds the method");
        int32_t handler_count = read_sleb(data, size, hpos);
        bool has_catch_all = handler_count <= 0;
        uint32_t typed = static_cast<uint32_t>(handler_count < 0 ? -handler_count : handler_count);
        std::vector<std::pair<uint32_t, uint32_t>> list;
        list.reserve(typed + 1);
        for (uint32_t k = 0; k < typed; ++k) {
            uint32_t type_plus_one = read_uleb(data, size, hpos);
            uint32_t target = read_uleb(data, size, hpos);
            if (target >= method.insns_units)
                throw VmFault("DEX catch handler target is out of range");
            list.emplace_back(type_plus_one == 0 ? 0xffffffffu : type_plus_one - 1, target);
        }
        if (has_catch_all) {
            uint32_t target = read_uleb(data, size, hpos);
            if (target >= method.insns_units)
                throw VmFault("DEX catch-all target is out of range");
            list.emplace_back(0xffffffffu, target);
        }
        ranges.emplace_back(start, start + count);
        handlers.push_back(std::move(list));
    }
    std::vector<uint32_t> handler_offsets;
    handler_offsets.reserve(tries);
    for (const auto& range : ranges) {
        append_u32(method.try_data, range.first);
        append_u32(method.try_data, range.second);
        handler_offsets.push_back(static_cast<uint32_t>(method.try_data.size()));
        append_u32(method.try_data, 0); // patched below
    }
    for (size_t i = 0; i < handlers.size(); ++i) {
        uint32_t offset = static_cast<uint32_t>(method.try_data.size());
        for (int byte = 0; byte < 4; ++byte)
            method.try_data[handler_offsets[i] + static_cast<size_t>(byte)] =
                static_cast<uint8_t>((offset >> (8 * byte)) & 0xff);
        append_u32(method.try_data, static_cast<uint32_t>(handlers[i].size()));
        for (const auto& entry : handlers[i]) {
            append_u32(method.try_data, entry.first);
            append_u32(method.try_data, entry.second);
        }
    }
}

} // namespace

bool Vm::find_handler(Frame& frame, uint32_t pc, uint32_t* target) {
    ensure_tries(frame.cls, *frame.method);
    const std::vector<uint8_t>& data = frame.method->try_data;
    uint32_t tries = read_u32(data, 0);
    const auto* dex = static_cast<const DexFile*>(frame.cls->dex);
    for (uint32_t i = 0; i < tries; ++i) {
        size_t base = 4 + static_cast<size_t>(i) * 12;
        uint32_t start = read_u32(data, base);
        uint32_t end = read_u32(data, base + 4);
        if (pc < start || pc >= end)
            continue;
        size_t handlers = read_u32(data, base + 8);
        uint32_t count = read_u32(data, handlers);
        for (uint32_t k = 0; k < count; ++k) {
            size_t entry = handlers + 4 + static_cast<size_t>(k) * 8;
            uint32_t type_index = read_u32(data, entry);
            uint32_t address = read_u32(data, entry + 4);
            if (type_index == 0xffffffffu) {
                *target = address;
                return true;
            }
            std::string type = dex->type_at(type_index);
            if (pending_exception_.type == ValueType::kObject &&
                is_assignable(heap(pending_exception_.ref).cls, type)) {
                *target = address;
                return true;
            }
        }
    }
    return false;
}

// ---------------------------------------------------------------------------
// Frames
// ---------------------------------------------------------------------------

bool Vm::push_frame(const ClassDef* cls, const MethodDef* method, const std::vector<Value>& args) {
    if (frames_.size() >= limits_.max_call_depth)
        throw VmFault("call depth limit reached (" + std::to_string(limits_.max_call_depth) +
                      ") in " + method->owner + "->" + method->name + method->signature);
    if (method->registers > limits_.max_frame_registers)
        throw VmFault("method declares more registers than the runtime allows");
    if (method->ins != args.size())
        throw VmFault("argument count mismatch for " + method->owner + "->" + method->name +
                      method->signature);
    ensure_scanned(*method);
    Frame frame;
    frame.cls = cls;
    frame.method = method;
    frame.regs.assign(method->registers, Value());
    size_t base = method->registers - method->ins;
    for (size_t i = 0; i < args.size(); ++i)
        frame.regs[base + i] = args[i];
    frames_.push_back(std::move(frame));
    ++stats_.calls;
    stats_.peak_depth =
        std::max<uint32_t>(stats_.peak_depth, static_cast<uint32_t>(frames_.size()));
    return true;
}

bool Vm::unwind(CallContext& ctx, std::string* error) {
    while (has_pending_exception_) {
        if (frames_.size() <= ctx.base_depth) {
            const Object& object = heap(pending_exception_.ref);
            *error = "uncaught exception " + object.cls;
            if (!object.text.empty())
                *error += ": " + object.text;
            has_pending_exception_ = false;
            pending_exception_ = Value();
            return false;
        }
        Frame& frame = frames_.back();
        uint32_t target = 0;
        if (find_handler(frame, frame.current_pc, &target)) {
            frame.caught = pending_exception_;
            frame.has_caught = true;
            frame.pc = target;
            has_pending_exception_ = false;
            pending_exception_ = Value();
            return true;
        }
        frames_.pop_back();
    }
    return true;
}

bool Vm::invoke(const std::string& owner, const std::string& name, const std::string& signature,
                const Value& receiver, const std::vector<Value>& args, Value* result,
                std::string* error) {
    const bool root = invoke_depth_ == 0;
    if (root) {
        budget_ = limits_.max_steps_per_call;
        has_pending_exception_ = false;
        pending_exception_ = Value();
        pending_result_ = Value();
    }
    ++invoke_depth_;
    struct DepthGuard {
        uint32_t& depth;
        ~DepthGuard() { --depth; }
    } guard{invoke_depth_};
    try {
        const ClassDef* start = nullptr;
        if (receiver.type == ValueType::kObject)
            start = pool_.find_class(heap(receiver.ref).cls);
        if (start == nullptr)
            start = pool_.find_class(owner);
        const MethodDef* method = start ? resolve_from(start, name, signature) : nullptr;
        if (method == nullptr || method->code_offset == 0) {
            Value native_result;
            std::string native_error;
            bool handled = bridge_ && bridge_->call(*this, owner, name, signature, receiver, args,
                                                    &native_result, &native_error);
            if (!handled) {
                if (error)
                    *error = "unsupported call " + owner + "->" + name + signature +
                             (native_error.empty() ? "" : ": " + native_error);
                return false;
            }
            ++stats_.native_calls;
            if (has_pending_exception_) {
                CallContext ctx;
                ctx.base_depth = frames_.size();
                if (!unwind(ctx, error))
                    return false;
            }
            if (result)
                *result = native_result;
            return true;
        }
        std::vector<Value> all_args;
        if (receiver.type != ValueType::kEmpty) {
            all_args.reserve(args.size() + 1);
            all_args.push_back(receiver);
        }
        all_args.insert(all_args.end(), args.begin(), args.end());
        CallContext ctx;
        ctx.base_depth = frames_.size();
        const ClassDef* defining = pool_.find_class(method->owner);
        push_frame(defining ? defining : start, method, all_args);
        if (!run(ctx, error))
            return false;
        if (result)
            *result = pending_result_;
        return true;
    } catch (const VmFault& fault) {
        if (error)
            *error = fault.what();
        return false;
    }
}

bool Vm::invoke_method(const Value& receiver, const std::string& name, const std::string& signature,
                       const std::vector<Value>& args, Value* result, std::string* error) {
    if (receiver.type != ValueType::kObject) {
        if (error)
            *error = "invoke_method requires an object receiver";
        return false;
    }
    return invoke(heap(receiver.ref).cls, name, signature, receiver, args, result, error);
}

ObjectRef Vm::new_object(const std::string& cls) {
    return allocate(cls);
}

ObjectRef Vm::new_string(const std::string& text) {
    if (text.size() > limits_.max_string_length)
        throw VmFault("string exceeds the runtime limit");
    ObjectRef ref = allocate("Ljava/lang/String;");
    heap(ref).text = text;
    return ref;
}

bool Vm::is_string(ObjectRef ref) const {
    return ref < heap_.size() && heap_[ref]->cls == "Ljava/lang/String;";
}

std::string Vm::string_value(ObjectRef ref) const {
    const Object& object = heap(ref);
    if (object.cls != "Ljava/lang/String;")
        throw VmFault("expected a java.lang.String, got " + object.cls);
    return object.text;
}

bool Vm::object_is(ObjectRef ref, const std::string& cls) const {
    if (ref >= heap_.size())
        return false;
    return is_assignable(heap_[ref]->cls, cls);
}

std::string Vm::object_class(ObjectRef ref) const {
    return heap(ref).cls;
}

std::string Vm::describe_value(const Value& value) const {
    switch (value.type) {
    case ValueType::kInt:
        return std::to_string(value.as_int());
    case ValueType::kWide:
        return std::to_string(value.as_wide());
    case ValueType::kFloat:
        return std::to_string(value.as_float());
    case ValueType::kDouble:
        return std::to_string(value.as_double());
    case ValueType::kObject:
        if (value.ref < heap_.size() && heap_[value.ref]->cls == "Ljava/lang/String;")
            return "\"" + heap_[value.ref]->text + "\"";
        return value.ref < heap_.size() ? heap_[value.ref]->cls : "<object>";
    case ValueType::kNull:
        return "null";
    case ValueType::kEmpty:
        return "<empty>";
    }
    return "?";
}

void Vm::raise_exception(const std::string& cls, const std::string& message) {
    ObjectRef ref = allocate(cls);
    heap(ref).text = message;
    pending_exception_ = Value::of_object(ref);
    has_pending_exception_ = true;
    ++stats_.exceptions;
}

const std::vector<Value>& Vm::statics_for(const ClassDef* cls) {
    auto it = statics_.find(cls);
    if (it != statics_.end())
        return it->second;
    std::vector<Value> values;
    values.reserve(cls->static_fields.size());
    for (const auto& field : cls->static_fields) {
        if (field.has_initial_text)
            values.push_back(Value::of_object(new_string(field.initial_text)));
        else if (field.initial.type != ValueType::kEmpty)
            values.push_back(field.initial);
        else
            values.push_back(default_for(field.type));
    }
    auto inserted = statics_.emplace(cls, std::move(values));
    return inserted.first->second;
}

bool Vm::get_static_field(const std::string& owner, const std::string& name, Value* out) {
    const ClassDef* cls = pool_.find_class(owner);
    if (!cls || !out)
        return false;
    for (size_t i = 0; i < cls->static_fields.size(); ++i) {
        if (cls->static_fields[i].name != name)
            continue;
        const std::vector<Value>& values = statics_for(cls);
        *out = values[i];
        return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// Method resolution
// ---------------------------------------------------------------------------

const MethodDef* Vm::resolve_from(const ClassDef* start, const std::string& name,
                                  const std::string& signature) const {
    for (unsigned depth = 0; start != nullptr && depth < 32; ++depth) {
        if (const MethodDef* method = start->find_virtual(name, signature))
            return method;
        if (const MethodDef* method = start->find_direct(name, signature))
            return method;
        start = start->superclass.empty() ? nullptr : pool_.find_class(start->superclass);
    }
    return nullptr;
}

bool Vm::has_method(const std::string& owner, const std::string& name,
                    const std::string& signature) const {
    return pool_.find_method(owner, name, signature) != nullptr;
}

// ---------------------------------------------------------------------------
// Instruction helpers
// ---------------------------------------------------------------------------

namespace {

// Thrown after a Java-level exception has been installed in the VM so the
// instruction loop can unwind instead of continuing with a broken value.
struct JavaRaised {};

std::string locate(const MethodDef& method, uint32_t pc, const std::string& message) {
    char buffer[24];
    std::snprintf(buffer, sizeof(buffer), "0x%04x", pc);
    std::string where = method.owner + "->" + method.name + method.signature + " at pc " + buffer;
    return message.empty() ? where : where + ": " + message;
}

int32_t int_binop(uint8_t op, int32_t left, int32_t right) {
    switch (op) {
    case 0x90:
        return static_cast<int32_t>(static_cast<uint32_t>(left) + static_cast<uint32_t>(right));
    case 0x91:
        return static_cast<int32_t>(static_cast<uint32_t>(left) - static_cast<uint32_t>(right));
    case 0x92:
        return static_cast<int32_t>(static_cast<uint32_t>(left) * static_cast<uint32_t>(right));
    case 0x93:
        if (left == std::numeric_limits<int32_t>::min() && right == -1)
            return std::numeric_limits<int32_t>::min();
        return left / right;
    case 0x94:
        if (left == std::numeric_limits<int32_t>::min() && right == -1)
            return 0;
        return left % right;
    case 0x95:
        return left & right;
    case 0x96:
        return left | right;
    case 0x97:
        return left ^ right;
    case 0x98:
        return static_cast<int32_t>(static_cast<uint32_t>(left) << (right & 31));
    case 0x99:
        return left >> (right & 31);
    case 0x9a:
        return static_cast<int32_t>(static_cast<uint32_t>(left) >> (right & 31));
    default:
        throw VmFault("internal error: bad int opcode");
    }
}

int64_t long_binop(uint8_t op, int64_t left, int64_t right) {
    switch (op) {
    case 0x9b:
        return static_cast<int64_t>(static_cast<uint64_t>(left) + static_cast<uint64_t>(right));
    case 0x9c:
        return static_cast<int64_t>(static_cast<uint64_t>(left) - static_cast<uint64_t>(right));
    case 0x9d:
        return static_cast<int64_t>(static_cast<uint64_t>(left) * static_cast<uint64_t>(right));
    case 0x9e:
        if (left == std::numeric_limits<int64_t>::min() && right == -1)
            return std::numeric_limits<int64_t>::min();
        return left / right;
    case 0x9f:
        if (left == std::numeric_limits<int64_t>::min() && right == -1)
            return 0;
        return left % right;
    case 0xa0:
        return left & right;
    case 0xa1:
        return left | right;
    case 0xa2:
        return left ^ right;
    case 0xa3:
        return static_cast<int64_t>(static_cast<uint64_t>(left) << (right & 63));
    case 0xa4:
        return left >> (right & 63);
    case 0xa5:
        return static_cast<int64_t>(static_cast<uint64_t>(left) >> (right & 63));
    default:
        throw VmFault("internal error: bad long opcode");
    }
}

float float_binop(uint8_t op, float left, float right) {
    switch (op) {
    case 0xa6:
        return left + right;
    case 0xa7:
        return left - right;
    case 0xa8:
        return left * right;
    case 0xa9:
        return left / right;
    case 0xaa:
        return std::fmod(left, right);
    default:
        throw VmFault("internal error: bad float opcode");
    }
}

double double_binop(uint8_t op, double left, double right) {
    switch (op) {
    case 0xab:
        return left + right;
    case 0xac:
        return left - right;
    case 0xad:
        return left * right;
    case 0xae:
        return left / right;
    case 0xaf:
        return std::fmod(left, right);
    default:
        throw VmFault("internal error: bad double opcode");
    }
}

} // namespace

bool Vm::run(CallContext& ctx, std::string* error) {
    for (;;) {
        if (frames_.size() <= ctx.base_depth)
            return true;
        Frame& f = frames_.back();
        const MethodDef& method = *f.method;
        const uint8_t* code = method.insns;
        const uint32_t units = method.insns_units;
        if (f.pc >= units)
            throw VmFault(locate(method, f.pc, "execution left the method body"));
        ++stats_.steps;
        if (budget_ == 0)
            throw VmFault(locate(method, f.pc, "instruction budget exhausted (possible loop)"));
        --budget_;
        const uint32_t pc = f.pc;
        f.current_pc = pc;
        const uint16_t ins = rd16(code + 2 * pc);
        const uint8_t op = static_cast<uint8_t>(ins & 0xff);
        const uint32_t a8 = ins >> 8;
        const uint32_t width = insn_width(op);
        if (width == 0)
            throw VmFault(
                locate(method, pc,
                       "unsupported DEX opcode " + hex_byte(op) + " (" + opcode_name(op) + ")"));
        f.pc = pc + width;

        auto word = [&](uint32_t index) -> uint16_t {
            if (pc + index >= units)
                throw VmFault(locate(method, pc, "truncated instruction operand"));
            return rd16(code + 2 * (pc + index));
        };
        auto dword = [&](uint32_t index) -> uint32_t {
            if (pc + index + 1 >= units)
                throw VmFault(locate(method, pc, "truncated instruction operand"));
            return rd32(code + 2 * (pc + index));
        };
        auto word_at = [&](uint32_t unit) -> uint16_t {
            if (unit >= units)
                throw VmFault(locate(method, pc, "payload offset outside the method"));
            return rd16(code + 2 * unit);
        };
        auto dword_at = [&](uint32_t unit) -> uint32_t {
            if (unit + 1 >= units)
                throw VmFault(locate(method, pc, "payload offset outside the method"));
            return rd32(code + 2 * unit);
        };
        auto reg = [&](uint32_t index) -> Value& {
            if (index >= f.regs.size())
                throw VmFault(locate(
                    method, pc, "register v" + std::to_string(index) + " is outside the frame"));
            return f.regs[index];
        };
        auto fail = [&](const std::string& message) -> void {
            throw VmFault(locate(method, pc, message));
        };
        auto raise = [&](const char* cls, const std::string& message) -> void {
            raise_exception(cls, message);
            throw JavaRaised{};
        };
        auto int_of = [&](const Value& value, const char* what) -> int32_t {
            if (value.type != ValueType::kInt)
                throw VmFault(locate(method, pc,
                                     std::string("expected int for ") + what + ", got " +
                                         value_type_name(value.type)));
            return value.as_int();
        };
        auto wide_of = [&](const Value& value, const char* what) -> int64_t {
            if (value.type != ValueType::kWide)
                throw VmFault(locate(method, pc,
                                     std::string("expected long for ") + what + ", got " +
                                         value_type_name(value.type)));
            return value.as_wide();
        };
        auto float_of = [&](const Value& value, const char* what) -> float {
            if (value.type != ValueType::kFloat)
                throw VmFault(locate(method, pc,
                                     std::string("expected float for ") + what + ", got " +
                                         value_type_name(value.type)));
            return value.as_float();
        };
        auto double_of = [&](const Value& value, const char* what) -> double {
            if (value.type != ValueType::kDouble)
                throw VmFault(locate(method, pc,
                                     std::string("expected double for ") + what + ", got " +
                                         value_type_name(value.type)));
            return value.as_double();
        };
        auto reference_of = [&](const Value& value, const char* what) -> ObjectRef {
            if (value.type == ValueType::kNull)
                raise("Ljava/lang/NullPointerException;",
                      std::string("null reference used as ") + what);
            if (value.type != ValueType::kObject)
                throw VmFault(locate(method, pc,
                                     std::string("expected object for ") + what + ", got " +
                                         value_type_name(value.type)));
            return value.ref;
        };
        auto jump = [&](int32_t delta) -> void {
            int64_t target = static_cast<int64_t>(pc) + delta;
            if (target < 0 || target >= units)
                fail("branch target outside the method");
            if (!method.boundary[static_cast<size_t>(target)])
                fail("branch target is not an instruction boundary");
            f.pc = static_cast<uint32_t>(target);
        };
        auto copy = [&](uint32_t dst, uint32_t src, ValueType expected, const char* what) {
            const Value& value = reg(src);
            if (expected == ValueType::kInt && value.type != ValueType::kInt)
                throw VmFault(locate(method, pc,
                                     std::string("expected int for ") + what + ", got " +
                                         value_type_name(value.type)));
            if (expected == ValueType::kWide && value.type != ValueType::kWide)
                throw VmFault(locate(method, pc,
                                     std::string("expected long for ") + what + ", got " +
                                         value_type_name(value.type)));
            if (expected == ValueType::kObject && !value.is_reference())
                throw VmFault(locate(method, pc,
                                     std::string("expected object for ") + what + ", got " +
                                         value_type_name(value.type)));
            reg(dst) = value;
        };
        auto array_of = [&](const Value& value, const char* what) -> Object& {
            ObjectRef ref = reference_of(value, what);
            Object& object = heap(ref);
            if (!object.is_array)
                throw VmFault(locate(method, pc, std::string(what) + " is not an array"));
            return object;
        };
        auto element_index = [&](const Object& array, const Value& index_value) -> size_t {
            int32_t index = int_of(index_value, "array index");
            if (index < 0 || static_cast<size_t>(index) >= array.elements.size())
                raise("Ljava/lang/ArrayIndexOutOfBoundsException;",
                      "index " + std::to_string(index) + " length " +
                          std::to_string(array.elements.size()));
            return static_cast<size_t>(index);
        };
        auto field_slot = [&](const Value& target, const std::string& name) -> size_t {
            ObjectRef ref = reference_of(target, "field access");
            Object& object = heap(ref);
            for (size_t i = 0; i < object.field_names.size(); ++i)
                if (object.field_names[i] == name)
                    return i;
            throw VmFault(locate(method, pc,
                                 "class " + object.cls + " has no instance field '" + name +
                                     "' (framework fields are not modelled)"));
        };
        auto check_field_type = [&](const std::string& type, const Value& value) {
            if (type.empty())
                return;
            switch (type[0]) {
            case 'J':
                if (value.type != ValueType::kWide)
                    fail("field '" + type + "' expects a long");
                break;
            case 'F':
                if (value.type != ValueType::kFloat)
                    fail("field '" + type + "' expects a float");
                break;
            case 'D':
                if (value.type != ValueType::kDouble)
                    fail("field '" + type + "' expects a double");
                break;
            case 'L':
            case '[':
                if (!value.is_reference())
                    fail("field '" + type + "' expects an object");
                break;
            default:
                if (value.type != ValueType::kInt)
                    fail("field '" + type + "' expects an int");
                break;
            }
        };
        auto static_values = [&](const std::string& owner,
                                 const std::string& name) -> std::pair<const ClassDef*, size_t> {
            const ClassDef* cls = pool_.find_class(owner);
            if (cls == nullptr)
                fail("static field '" + name + "' belongs to " + owner +
                     ", which is not in the loaded DEX classes");
            for (size_t i = 0; i < cls->static_fields.size(); ++i)
                if (cls->static_fields[i].name == name)
                    return {cls, i};
            fail("class " + owner + " has no static field '" + name + "'");
            return {nullptr, 0};
        };

        try {
            switch (op) {
            case 0x00:
                break; // nop
            case 0x01:
                copy(a8 & 0xf, a8 >> 4, ValueType::kEmpty, "move");
                break;
            case 0x02:
                copy(a8, word(1), ValueType::kEmpty, "move/from16");
                break;
            case 0x03:
                copy(word(1), word(2), ValueType::kEmpty, "move/16");
                break;
            case 0x04:
                copy(a8 & 0xf, a8 >> 4, ValueType::kWide, "move-wide");
                break;
            case 0x05:
                copy(a8, word(1), ValueType::kWide, "move-wide/from16");
                break;
            case 0x06:
                copy(word(1), word(2), ValueType::kWide, "move-wide/16");
                break;
            case 0x07:
                copy(a8 & 0xf, a8 >> 4, ValueType::kObject, "move-object");
                break;
            case 0x08:
                copy(a8, word(1), ValueType::kObject, "move-object/from16");
                break;
            case 0x09:
                copy(word(1), word(2), ValueType::kObject, "move-object/16");
                break;
            case 0x0a:
                if (pending_result_.type != ValueType::kInt)
                    fail("move-result without an int result");
                reg(a8) = pending_result_;
                pending_result_ = Value();
                break;
            case 0x0b:
                if (pending_result_.type != ValueType::kWide)
                    fail("move-result-wide without a long result");
                reg(a8) = pending_result_;
                pending_result_ = Value();
                break;
            case 0x0c:
                if (!pending_result_.is_reference())
                    fail("move-result-object without an object result");
                reg(a8) = pending_result_;
                pending_result_ = Value();
                break;
            case 0x0d:
                if (!f.has_caught)
                    fail("move-exception without a caught exception");
                reg(a8) = f.caught;
                f.has_caught = false;
                break;
            case 0x0e:
                pending_result_ = Value();
                frames_.pop_back();
                continue;
            case 0x0f:
                if (reg(a8).type != ValueType::kInt)
                    fail("return of a non-int value");
                pending_result_ = reg(a8);
                frames_.pop_back();
                continue;
            case 0x10:
                if (reg(a8).type != ValueType::kWide)
                    fail("return-wide of a non-long value");
                pending_result_ = reg(a8);
                frames_.pop_back();
                continue;
            case 0x11:
                if (!reg(a8).is_reference())
                    fail("return-object of a non-reference value");
                pending_result_ = reg(a8);
                frames_.pop_back();
                continue;
            case 0x12: {
                uint32_t lit = a8 >> 4;
                if (lit & 8)
                    lit |= 0xfffffff0u;
                reg(a8 & 0xf) = Value::of_int(static_cast<int32_t>(lit));
                break;
            }
            case 0x13:
                reg(a8) = Value::of_int(static_cast<int16_t>(word(1)));
                break;
            case 0x14:
                reg(a8) = Value::of_int(static_cast<int32_t>(dword(1)));
                break;
            case 0x15:
                reg(a8) = Value::of_int(static_cast<int32_t>(static_cast<uint32_t>(word(1)) << 16));
                break;
            case 0x16:
                reg(a8) = Value::of_wide(static_cast<int16_t>(word(1)));
                break;
            case 0x17:
                reg(a8) = Value::of_wide(static_cast<int32_t>(dword(1)));
                break;
            case 0x18: {
                uint64_t low = dword(1);
                uint64_t high = dword(3);
                reg(a8) = Value::of_wide(static_cast<int64_t>(low | (high << 32)));
                break;
            }
            case 0x19:
                reg(a8) = Value::of_wide(static_cast<int64_t>(static_cast<int16_t>(word(1))) << 48);
                break;
            case 0x1a:
            case 0x1b: {
                const auto* dex = static_cast<const DexFile*>(f.cls->dex);
                uint32_t index = op == 0x1a ? word(1) : dword(1);
                reg(a8) = Value::of_object(new_string(dex->string_at(index)));
                break;
            }
            case 0x1c:
                fail("const-class is not supported (no Class objects in this runtime)");
                break;
            case 0x1d:
            case 0x1e:
                break; // monitor-enter/exit: the interpreter is single-threaded
            case 0x1f: {
                const auto* dex = static_cast<const DexFile*>(f.cls->dex);
                std::string type = dex->type_at(word(1));
                Value& value = reg(a8);
                if (value.type == ValueType::kObject && !is_assignable(heap(value.ref).cls, type))
                    raise("Ljava/lang/ClassCastException;",
                          heap(value.ref).cls + " cannot be cast to " + type);
                break;
            }
            case 0x20: {
                const auto* dex = static_cast<const DexFile*>(f.cls->dex);
                std::string type = dex->type_at(word(1));
                Value& value = reg(a8 >> 4);
                bool result =
                    value.type == ValueType::kObject && is_assignable(heap(value.ref).cls, type);
                reg(a8 & 0xf) = Value::of_int(result ? 1 : 0);
                break;
            }
            case 0x21: {
                Object& array = array_of(reg(a8 >> 4), "array-length operand");
                reg(a8 & 0xf) = Value::of_int(static_cast<int32_t>(array.elements.size()));
                break;
            }
            case 0x22: {
                const auto* dex = static_cast<const DexFile*>(f.cls->dex);
                std::string type = dex->type_at(word(1));
                if (type.empty() || type[0] != 'L')
                    fail("new-instance of non-class type " + type);
                if (pool_.find_class(type) == nullptr &&
                    !(bridge_ && bridge_->is_framework_class(type)))
                    fail("new-instance of unknown class " + type);
                reg(a8) = Value::of_object(allocate(type));
                break;
            }
            case 0x23: {
                const auto* dex = static_cast<const DexFile*>(f.cls->dex);
                std::string type = dex->type_at(word(1));
                int32_t length = int_of(reg(a8 >> 4), "array length");
                if (length < 0)
                    raise("Ljava/lang/NegativeArraySizeException;", std::to_string(length));
                reg(a8 & 0xf) =
                    Value::of_object(allocate_array(type, static_cast<uint32_t>(length)));
                break;
            }
            case 0x24:
            case 0x25:
                fail("filled-new-array is not supported");
                break;
            case 0x26: {
                int64_t payload64 = static_cast<int64_t>(pc) + static_cast<int32_t>(dword(1));
                if (payload64 < 0 || payload64 >= units)
                    fail("fill-array-data payload outside the method");
                uint32_t payload = static_cast<uint32_t>(payload64);
                if (word_at(payload) != 0x0300)
                    fail("expected a fill-array-data payload");
                uint32_t element_width = word_at(payload + 1);
                uint32_t count = dword_at(payload + 2);
                if (element_width != 1 && element_width != 2 && element_width != 4 &&
                    element_width != 8)
                    fail("invalid fill-array-data element width");
                Object& array = array_of(reg(a8), "fill-array-data operand");
                if (array.elements.size() != count)
                    fail("fill-array-data length does not match the array");
                size_t byte_base = static_cast<size_t>(payload) * 2 + 8;
                size_t byte_end = static_cast<size_t>(units) * 2;
                for (uint32_t i = 0; i < count; ++i) {
                    uint64_t raw = 0;
                    for (uint32_t b = 0; b < element_width; ++b) {
                        if (byte_base + b >= byte_end)
                            fail("truncated fill-array-data payload");
                        raw |= static_cast<uint64_t>(code[byte_base + b]) << (8 * b);
                    }
                    byte_base += element_width;
                    Value value;
                    if (element_width == 1) {
                        value = Value::of_int(static_cast<int8_t>(raw));
                    } else if (element_width == 2) {
                        value = Value::of_int(static_cast<int16_t>(raw));
                    } else if (element_width == 4) {
                        if (array.element_type == "F") {
                            uint32_t bits = static_cast<uint32_t>(raw);
                            float as_float = 0;
                            std::memcpy(&as_float, &bits, sizeof(as_float));
                            value = Value::of_float(as_float);
                        } else {
                            value = Value::of_int(static_cast<int32_t>(raw));
                        }
                    } else {
                        if (array.element_type == "D") {
                            double as_double = 0;
                            std::memcpy(&as_double, &raw, sizeof(as_double));
                            value = Value::of_double(as_double);
                        } else {
                            value = Value::of_wide(static_cast<int64_t>(raw));
                        }
                    }
                    array.elements[i] = value;
                }
                break;
            }
            case 0x27: {
                ObjectRef ref = reference_of(reg(a8), "throw operand");
                pending_exception_ = Value::of_object(ref);
                has_pending_exception_ = true;
                ++stats_.exceptions;
                throw JavaRaised{};
            }
            case 0x28:
                jump(static_cast<int8_t>(a8));
                break;
            case 0x29:
                jump(static_cast<int16_t>(word(1)));
                break;
            case 0x2a:
                jump(static_cast<int32_t>(dword(1)));
                break;
            case 0x2b: {
                int64_t payload64 = static_cast<int64_t>(pc) + static_cast<int32_t>(dword(1));
                if (payload64 < 0 || payload64 >= units)
                    fail("packed-switch payload outside the method");
                uint32_t payload = static_cast<uint32_t>(payload64);
                if (word_at(payload) != 0x0100)
                    fail("expected a packed-switch payload");
                uint32_t size = word_at(payload + 1);
                int32_t first_key = static_cast<int32_t>(dword_at(payload + 2));
                if (static_cast<uint64_t>(payload) + 4 + 2ull * size > units)
                    fail("packed-switch payload is truncated");
                int32_t key = int_of(reg(a8), "switch key");
                int64_t offset = static_cast<int64_t>(key) - first_key;
                if (offset >= 0 && offset < static_cast<int64_t>(size))
                    jump(static_cast<int32_t>(
                        dword_at(payload + 4 + 2 * static_cast<uint32_t>(offset))));
                break;
            }
            case 0x2c: {
                int64_t payload64 = static_cast<int64_t>(pc) + static_cast<int32_t>(dword(1));
                if (payload64 < 0 || payload64 >= units)
                    fail("sparse-switch payload outside the method");
                uint32_t payload = static_cast<uint32_t>(payload64);
                if (word_at(payload) != 0x0200)
                    fail("expected a sparse-switch payload");
                uint32_t size = word_at(payload + 1);
                if (static_cast<uint64_t>(payload) + 2 + 4ull * size > units)
                    fail("sparse-switch payload is truncated");
                int32_t key = int_of(reg(a8), "switch key");
                for (uint32_t i = 0; i < size; ++i) {
                    int32_t candidate = static_cast<int32_t>(dword_at(payload + 2 + 2 * i));
                    if (candidate != key)
                        continue;
                    jump(static_cast<int32_t>(dword_at(payload + 2 + 2 * size + 2 * i)));
                    break;
                }
                break;
            }
            case 0x2d:
            case 0x2e:
            case 0x2f:
            case 0x30:
            case 0x31: {
                uint32_t b = word(1) & 0xff, c = word(1) >> 8;
                int32_t result = 0;
                if (op == 0x31) {
                    int64_t left = wide_of(reg(b), "cmp-long"), right = wide_of(reg(c), "cmp-long");
                    result = left < right ? -1 : (left > right ? 1 : 0);
                } else if (op == 0x2d || op == 0x2e) {
                    float left = float_of(reg(b), "float compare"),
                          right = float_of(reg(c), "float compare");
                    if (left != left || right != right)
                        result = op == 0x2d ? -1 : 1;
                    else
                        result = left < right ? -1 : (left > right ? 1 : 0);
                } else {
                    double left = double_of(reg(b), "double compare"),
                           right = double_of(reg(c), "double compare");
                    if (left != left || right != right)
                        result = op == 0x2f ? -1 : 1;
                    else
                        result = left < right ? -1 : (left > right ? 1 : 0);
                }
                reg(a8) = Value::of_int(result);
                break;
            }
            case 0x32:
            case 0x33:
            case 0x34:
            case 0x35:
            case 0x36:
            case 0x37: {
                const Value& left = reg(a8 & 0xf);
                const Value& right = reg(a8 >> 4);
                bool take = false;
                if (left.type == ValueType::kInt && right.type == ValueType::kInt) {
                    int32_t l = left.as_int(), r = right.as_int();
                    take = op == 0x32   ? l == r
                           : op == 0x33 ? l != r
                           : op == 0x34 ? l < r
                           : op == 0x35 ? l >= r
                           : op == 0x36 ? l > r
                                        : l <= r;
                } else if (left.is_reference() && right.is_reference()) {
                    if (op != 0x32 && op != 0x33)
                        fail("ordering comparison on references");
                    bool same = left.type == ValueType::kNull && right.type == ValueType::kNull
                                    ? true
                                    : (left.type == ValueType::kObject &&
                                       right.type == ValueType::kObject && left.ref == right.ref);
                    take = op == 0x32 ? same : !same;
                } else {
                    fail("if-* operands have incompatible types");
                }
                if (take)
                    jump(static_cast<int16_t>(word(1)));
                break;
            }
            case 0x38:
            case 0x39:
            case 0x3a:
            case 0x3b:
            case 0x3c:
            case 0x3d: {
                const Value& value = reg(a8);
                int32_t v = 0;
                if (value.type == ValueType::kInt)
                    v = value.as_int();
                else if (value.type == ValueType::kObject || value.type == ValueType::kNull)
                    v = value.type == ValueType::kNull ? 0 : 1;
                else
                    fail("if-*z operand must be an int or a reference");
                bool take = op == 0x38   ? v == 0
                            : op == 0x39 ? v != 0
                            : op == 0x3a ? v < 0
                            : op == 0x3b ? v >= 0
                            : op == 0x3c ? v > 0
                                         : v <= 0;
                if (take)
                    jump(static_cast<int16_t>(word(1)));
                break;
            }
            case 0x44:
            case 0x45:
            case 0x46:
            case 0x47:
            case 0x48:
            case 0x49:
            case 0x4a: {
                uint32_t array_reg = word(1) & 0xff, index_reg = word(1) >> 8;
                Object& array = array_of(reg(array_reg), "aget array");
                size_t index = element_index(array, reg(index_reg));
                const Value& value = array.elements[index];
                switch (op) {
                case 0x45:
                    if (value.type != ValueType::kWide)
                        fail("aget-wide on a non-long array");
                    reg(a8) = value;
                    break;
                case 0x46:
                    if (!value.is_reference())
                        fail("aget-object on a non-reference array");
                    reg(a8) = value;
                    break;
                case 0x48:
                    reg(a8) = Value::of_int(static_cast<int8_t>(int_of(value, "aget-byte")));
                    break;
                case 0x49:
                    reg(a8) = Value::of_int(static_cast<uint16_t>(int_of(value, "aget-char")));
                    break;
                case 0x4a:
                    reg(a8) = Value::of_int(static_cast<int16_t>(int_of(value, "aget-short")));
                    break;
                default:
                    reg(a8) = Value::of_int(int_of(value, "aget"));
                    break;
                }
                break;
            }
            case 0x4b:
            case 0x4c:
            case 0x4d:
            case 0x4e:
            case 0x4f:
            case 0x50:
            case 0x51: {
                uint32_t array_reg = word(1) & 0xff, index_reg = word(1) >> 8;
                Object& array = array_of(reg(array_reg), "aput array");
                size_t index = element_index(array, reg(index_reg));
                Value value = reg(a8);
                switch (op) {
                case 0x4c:
                    if (value.type != ValueType::kWide)
                        fail("aput-wide of a non-long value");
                    break;
                case 0x4d:
                    if (!value.is_reference())
                        fail("aput-object of a non-reference value");
                    break;
                case 0x4e:
                    value = Value::of_int(int_of(value, "aput-boolean") & 1);
                    break;
                case 0x4f:
                    value = Value::of_int(static_cast<int8_t>(int_of(value, "aput-byte")));
                    break;
                case 0x50:
                    value = Value::of_int(static_cast<uint16_t>(int_of(value, "aput-char")));
                    break;
                case 0x51:
                    value = Value::of_int(static_cast<int16_t>(int_of(value, "aput-short")));
                    break;
                default:
                    if (value.type != ValueType::kInt)
                        fail("aput of a non-int value");
                    break;
                }
                array.elements[index] = value;
                break;
            }
            case 0x52:
            case 0x53:
            case 0x54:
            case 0x55:
            case 0x56:
            case 0x57:
            case 0x58:
            case 0x59:
            case 0x5a:
            case 0x5b:
            case 0x5c:
            case 0x5d:
            case 0x5e:
            case 0x5f: {
                const auto* dex = static_cast<const DexFile*>(f.cls->dex);
                uint32_t index = word(1);
                std::string name = dex->field_name(index);
                std::string type = dex->field_type(index);
                size_t slot = field_slot(reg(a8 >> 4), name);
                Object& object = heap(reg(a8 >> 4).ref);
                if (op <= 0x58) {
                    check_field_type(type, object.fields[slot]);
                    reg(a8 & 0xf) = object.fields[slot];
                } else {
                    check_field_type(type, reg(a8 & 0xf));
                    object.fields[slot] = reg(a8 & 0xf);
                }
                break;
            }
            case 0x60:
            case 0x61:
            case 0x62:
            case 0x63:
            case 0x64:
            case 0x65:
            case 0x66:
            case 0x67:
            case 0x68:
            case 0x69:
            case 0x6a:
            case 0x6b:
            case 0x6c:
            case 0x6d: {
                const auto* dex = static_cast<const DexFile*>(f.cls->dex);
                uint32_t index = word(1);
                std::string owner = dex->field_owner(index);
                std::string name = dex->field_name(index);
                std::string type = dex->field_type(index);
                const ClassDef* owner_class = pool_.find_class(owner);
                if (owner_class == nullptr) {
                    // Framework static field (constants such as View.VISIBLE).
                    if (bridge_ == nullptr)
                        fail("static field '" + name + "' of framework class " + owner +
                             " is unavailable without a host bridge");
                    Value value;
                    if (op <= 0x66) {
                        if (!bridge_->static_field(*this, owner, name, &value))
                            fail("unknown framework static field " + owner + "->" + name);
                        reg(a8) = value;
                    } else if (!bridge_->set_static_field(*this, owner, name, reg(a8))) {
                        fail("framework static field " + owner + "->" + name + " is read-only");
                    }
                    break;
                }
                auto slot = static_values(owner, name);
                statics_for(slot.first); // ensure the slot is initialized
                std::vector<Value>& values = statics_[slot.first];
                if (op <= 0x66) {
                    check_field_type(type, values[slot.second]);
                    reg(a8) = values[slot.second];
                } else {
                    check_field_type(type, reg(a8));
                    values[slot.second] = reg(a8);
                }
                break;
            }
            case 0x6e:
            case 0x6f:
            case 0x70:
            case 0x71:
            case 0x72:
            case 0x74:
            case 0x75:
            case 0x76:
            case 0x77:
            case 0x78: {
                const auto* dex = static_cast<const DexFile*>(f.cls->dex);
                uint32_t index = word(1);
                bool is_range = op >= 0x74;
                uint32_t count = is_range ? a8 : (a8 & 0xf);
                if (!is_range && count > 5)
                    fail("invoke with more than five registers");
                std::vector<Value> args;
                args.reserve(count);
                if (is_range) {
                    uint32_t first = word(2);
                    for (uint32_t i = 0; i < count; ++i)
                        args.push_back(reg(first + i));
                } else {
                    static const uint32_t shifts[5] = {0, 4, 8, 12, 16};
                    uint32_t registers = word(2);
                    for (uint32_t i = 0; i < count; ++i)
                        args.push_back(reg((registers >> shifts[i]) & 0xf));
                }
                std::string owner = dex->method_owner(index);
                std::string name = dex->method_name(index);
                std::string signature = dex->method_signature(index);
                uint8_t base_op = is_range ? static_cast<uint8_t>(op - 6) : op;
                bool is_static = base_op == 0x71;
                size_t expected =
                    dex->proto_params(dex->method_proto(index)).size() + (is_static ? 0 : 1);
                if (args.size() != expected)
                    fail("invoke argument count does not match " + name + signature);
                Value receiver;
                const ClassDef* start = nullptr;
                if (!is_static) {
                    receiver = args[0];
                    if (receiver.type == ValueType::kNull)
                        raise("Ljava/lang/NullPointerException;",
                              "receiver of " + name + signature + " is null");
                    if (receiver.type != ValueType::kObject)
                        fail("invoke receiver is not an object");
                }
                if (base_op == 0x6f) {
                    start =
                        f.cls->superclass.empty() ? nullptr : pool_.find_class(f.cls->superclass);
                } else if (base_op == 0x70 || is_static) {
                    start = pool_.find_class(owner);
                } else {
                    start = pool_.find_class(heap(receiver.ref).cls);
                }
                const MethodDef* callee = start ? resolve_from(start, name, signature) : nullptr;
                if (callee != nullptr && callee->code_offset != 0) {
                    const ClassDef* defining = pool_.find_class(callee->owner);
                    push_frame(defining ? defining : start, callee, args);
                    continue;
                }
                std::vector<Value> call_args(args.begin() + (is_static ? 0 : 1), args.end());
                Value result;
                std::string bridge_error;
                if (bridge_ == nullptr || !bridge_->call(*this, owner, name, signature, receiver,
                                                         call_args, &result, &bridge_error))
                    throw VmFault(locate(method, pc,
                                         "unsupported call " + owner + "->" + name + signature +
                                             (bridge_error.empty() ? "" : ": " + bridge_error)));
                ++stats_.native_calls;
                pending_result_ = result;
                break;
            }
            case 0x7b:
            case 0x7c:
            case 0x7d:
            case 0x7e:
            case 0x7f:
            case 0x80:
            case 0x81:
            case 0x82:
            case 0x83:
            case 0x84:
            case 0x85:
            case 0x86:
            case 0x87:
            case 0x88:
            case 0x89:
            case 0x8a:
            case 0x8b:
            case 0x8c:
            case 0x8d:
            case 0x8e:
            case 0x8f: {
                uint32_t dst = a8 & 0xf, src = a8 >> 4;
                const Value& value = reg(src);
                switch (op) {
                case 0x7b:
                    reg(dst) = Value::of_int(
                        static_cast<int32_t>(0u - static_cast<uint32_t>(int_of(value, "neg-int"))));
                    break;
                case 0x7c:
                    reg(dst) = Value::of_wide(static_cast<int64_t>(
                        0ull - static_cast<uint64_t>(wide_of(value, "neg-long"))));
                    break;
                case 0x7d:
                    reg(dst) = Value::of_float(-float_of(value, "neg-float"));
                    break;
                case 0x7e:
                    reg(dst) = Value::of_double(-double_of(value, "neg-double"));
                    break;
                case 0x7f:
                    reg(dst) = Value::of_int(~int_of(value, "not-int"));
                    break;
                case 0x80:
                    reg(dst) = Value::of_wide(~wide_of(value, "not-long"));
                    break;
                case 0x81:
                    reg(dst) = Value::of_wide(int_of(value, "int-to-long"));
                    break;
                case 0x82:
                    reg(dst) = Value::of_float(static_cast<float>(int_of(value, "int-to-float")));
                    break;
                case 0x83:
                    reg(dst) =
                        Value::of_double(static_cast<double>(int_of(value, "int-to-double")));
                    break;
                case 0x84:
                    reg(dst) = Value::of_int(static_cast<int32_t>(wide_of(value, "long-to-int")));
                    break;
                case 0x85:
                    reg(dst) = Value::of_float(static_cast<float>(wide_of(value, "long-to-float")));
                    break;
                case 0x86:
                    reg(dst) =
                        Value::of_double(static_cast<double>(wide_of(value, "long-to-double")));
                    break;
                case 0x87:
                    reg(dst) = Value::of_int(java_float_to_int(float_of(value, "float-to-int")));
                    break;
                case 0x88:
                    reg(dst) =
                        Value::of_wide(static_cast<int64_t>(float_of(value, "float-to-long")));
                    break;
                case 0x89:
                    reg(dst) =
                        Value::of_double(static_cast<double>(float_of(value, "float-to-double")));
                    break;
                case 0x8a:
                    reg(dst) = Value::of_int(java_double_to_int(double_of(value, "double-to-int")));
                    break;
                case 0x8b:
                    reg(dst) =
                        Value::of_wide(java_double_to_long(double_of(value, "double-to-long")));
                    break;
                case 0x8c:
                    reg(dst) =
                        Value::of_float(static_cast<float>(double_of(value, "double-to-float")));
                    break;
                case 0x8d:
                    reg(dst) = Value::of_int(static_cast<int8_t>(int_of(value, "int-to-byte")));
                    break;
                case 0x8e:
                    reg(dst) = Value::of_int(static_cast<uint16_t>(int_of(value, "int-to-char")));
                    break;
                case 0x8f:
                    reg(dst) = Value::of_int(static_cast<int16_t>(int_of(value, "int-to-short")));
                    break;
                default:
                    fail("unhandled unary opcode");
                }
                break;
            }
            case 0x90:
            case 0x91:
            case 0x92:
            case 0x93:
            case 0x94:
            case 0x95:
            case 0x96:
            case 0x97:
            case 0x98:
            case 0x99:
            case 0x9a:
            case 0x9b:
            case 0x9c:
            case 0x9d:
            case 0x9e:
            case 0x9f:
            case 0xa0:
            case 0xa1:
            case 0xa2:
            case 0xa3:
            case 0xa4:
            case 0xa5:
            case 0xa6:
            case 0xa7:
            case 0xa8:
            case 0xa9:
            case 0xaa:
            case 0xab:
            case 0xac:
            case 0xad:
            case 0xae:
            case 0xaf:
            case 0xb0:
            case 0xb1:
            case 0xb2:
            case 0xb3:
            case 0xb4:
            case 0xb5:
            case 0xb6:
            case 0xb7:
            case 0xb8:
            case 0xb9:
            case 0xba:
            case 0xbb:
            case 0xbc:
            case 0xbd:
            case 0xbe:
            case 0xbf:
            case 0xc0:
            case 0xc1:
            case 0xc2:
            case 0xc3:
            case 0xc4:
            case 0xc5:
            case 0xc6:
            case 0xc7:
            case 0xc8:
            case 0xc9:
            case 0xca:
            case 0xcb:
            case 0xcc:
            case 0xcd:
            case 0xce:
            case 0xcf: {
                bool two_address = op >= 0xb0;
                uint8_t base = two_address ? static_cast<uint8_t>(op - 0x20) : op;
                uint32_t dst, left_reg, right_reg;
                if (two_address) {
                    dst = a8 & 0xf;
                    left_reg = a8 & 0xf;
                    right_reg = a8 >> 4;
                } else {
                    dst = a8;
                    left_reg = word(1) & 0xff;
                    right_reg = word(1) >> 8;
                }
                if (base <= 0x9a) {
                    int32_t left = int_of(reg(left_reg), "int operand");
                    int32_t right = int_of(reg(right_reg), "int operand");
                    if ((base == 0x93 || base == 0x94) && right == 0)
                        raise("Ljava/lang/ArithmeticException;", "division by zero");
                    reg(dst) = Value::of_int(int_binop(base, left, right));
                } else if (base <= 0xa5) {
                    int64_t left = wide_of(reg(left_reg), "long operand");
                    int64_t right = wide_of(reg(right_reg), "long operand");
                    if ((base == 0x9e || base == 0x9f) && right == 0)
                        raise("Ljava/lang/ArithmeticException;", "division by zero");
                    reg(dst) = Value::of_wide(long_binop(base, left, right));
                } else if (base <= 0xaa) {
                    reg(dst) =
                        Value::of_float(float_binop(base, float_of(reg(left_reg), "float operand"),
                                                    float_of(reg(right_reg), "float operand")));
                } else {
                    reg(dst) = Value::of_double(
                        double_binop(base, double_of(reg(left_reg), "double operand"),
                                     double_of(reg(right_reg), "double operand")));
                }
                break;
            }
            case 0xd0:
            case 0xd1:
            case 0xd2:
            case 0xd3:
            case 0xd4:
            case 0xd5:
            case 0xd6:
            case 0xd7: {
                uint32_t dst = a8 & 0xf;
                int32_t left = int_of(reg(a8 >> 4), "int operand");
                int32_t literal = static_cast<int16_t>(word(1));
                if ((op == 0xd3 || op == 0xd4) && literal == 0)
                    raise("Ljava/lang/ArithmeticException;", "division by zero");
                int32_t result = 0;
                switch (op) {
                case 0xd0:
                    result = static_cast<int32_t>(static_cast<uint32_t>(left) +
                                                  static_cast<uint32_t>(literal));
                    break;
                case 0xd1:
                    result = static_cast<int32_t>(static_cast<uint32_t>(literal) -
                                                  static_cast<uint32_t>(left));
                    break;
                case 0xd2:
                    result = static_cast<int32_t>(static_cast<uint32_t>(left) *
                                                  static_cast<uint32_t>(literal));
                    break;
                case 0xd3:
                    result = left / literal;
                    break;
                case 0xd4:
                    result = left % literal;
                    break;
                case 0xd5:
                    result = left & literal;
                    break;
                case 0xd6:
                    result = left | literal;
                    break;
                default:
                    result = left ^ literal;
                    break;
                }
                reg(dst) = Value::of_int(result);
                break;
            }
            case 0xd8:
            case 0xd9:
            case 0xda:
            case 0xdb:
            case 0xdc:
            case 0xdd:
            case 0xde:
            case 0xdf:
            case 0xe0:
            case 0xe1:
            case 0xe2: {
                uint32_t dst = a8;
                uint16_t operand = word(1);
                uint32_t right_reg = operand & 0xff;
                int32_t literal = static_cast<int8_t>(operand >> 8);
                int32_t left = int_of(reg(right_reg), "int operand");
                if ((op == 0xdb || op == 0xdc) && literal == 0)
                    raise("Ljava/lang/ArithmeticException;", "division by zero");
                int32_t result = 0;
                switch (op) {
                case 0xd8:
                    result = static_cast<int32_t>(static_cast<uint32_t>(left) +
                                                  static_cast<uint32_t>(literal));
                    break;
                case 0xd9:
                    result = static_cast<int32_t>(static_cast<uint32_t>(literal) -
                                                  static_cast<uint32_t>(left));
                    break;
                case 0xda:
                    result = static_cast<int32_t>(static_cast<uint32_t>(left) *
                                                  static_cast<uint32_t>(literal));
                    break;
                case 0xdb:
                    result = left / literal;
                    break;
                case 0xdc:
                    result = left % literal;
                    break;
                case 0xdd:
                    result = left & literal;
                    break;
                case 0xde:
                    result = left | literal;
                    break;
                case 0xdf:
                    result = left ^ literal;
                    break;
                case 0xe0:
                    result = static_cast<int32_t>(static_cast<uint32_t>(left) << (literal & 31));
                    break;
                case 0xe1:
                    result = left >> (literal & 31);
                    break;
                default:
                    result = static_cast<int32_t>(static_cast<uint32_t>(left) >> (literal & 31));
                    break;
                }
                reg(dst) = Value::of_int(result);
                break;
            }
            default:
                fail("unsupported DEX opcode " + hex_byte(op) + " (" + opcode_name(op) + ")");
            }
        } catch (const JavaRaised&) {
            // The exception is installed; unwinding happens below.
        }
        if (has_pending_exception_) {
            if (!unwind(ctx, error))
                return false;
        }
    }
}

} // namespace dex
} // namespace android
} // namespace ps5droid
