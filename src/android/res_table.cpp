// PS5Droid - Android resource support (implementation).
#include "android/res_table.h"

#include <algorithm>
#include <cstring>

namespace ps5droid {
namespace android {

namespace {

constexpr uint16_t kResStringPool = 0x0001;
constexpr uint16_t kResTable = 0x0002;
constexpr uint16_t kResXml = 0x0003;
constexpr uint16_t kResXmlStartElement = 0x0102;
constexpr uint16_t kResXmlEndElement = 0x0103;
constexpr uint16_t kResTablePackage = 0x0200;
constexpr uint16_t kResTableType = 0x0201;
constexpr uint16_t kResTableTypeSpec = 0x0202;
constexpr size_t kMaxStrings = 65536;
constexpr size_t kMaxElements = 4096;
constexpr size_t kMaxAttributes = 256;

uint16_t rd16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

uint32_t rd32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

bool in_bounds(size_t offset, size_t length, size_t limit) {
    return offset <= limit && length <= limit - offset;
}

// Decodes one string pool chunk starting at `offset`. Returns false on any
// structural error.
bool decode_string_pool(const uint8_t* data, size_t size, size_t offset,
                        std::vector<std::string>* out, size_t* next) {
    if (!in_bounds(offset, 28, size))
        return false;
    uint16_t header = rd16(data + offset + 2);
    uint32_t chunk_size = rd32(data + offset + 4);
    if (chunk_size < header || !in_bounds(offset, chunk_size, size))
        return false;
    uint32_t count = rd32(data + offset + 8);
    uint32_t flags = rd32(data + offset + 16);
    uint32_t strings_start = rd32(data + offset + 20);
    bool utf8 = (flags & 0x0100) != 0;
    if (count > kMaxStrings || count > (chunk_size - header) / 4)
        return false;
    size_t pool = offset + strings_start;
    size_t limit = offset + chunk_size;
    if (pool > limit)
        return false;
    out->resize(count);
    for (uint32_t i = 0; i < count; ++i) {
        size_t entry = offset + header + 4 * i;
        if (entry + 4 > limit)
            return false;
        uint32_t relative = rd32(data + entry);
        size_t pos = pool + relative;
        if (pos >= limit)
            continue;
        std::string value;
        if (utf8) {
            uint32_t u16_len = data[pos++];
            if (u16_len & 0x80) {
                if (pos >= limit)
                    continue;
                u16_len = ((u16_len & 0x7f) << 8) | data[pos++];
            }
            if (pos >= limit)
                continue;
            uint32_t byte_len = data[pos++];
            if (byte_len & 0x80) {
                if (pos >= limit)
                    continue;
                byte_len = ((byte_len & 0x7f) << 8) | data[pos++];
            }
            if (pos + byte_len > limit)
                continue;
            value.assign(reinterpret_cast<const char*>(data + pos), byte_len);
        } else {
            if (pos + 2 > limit)
                continue;
            uint32_t units = rd16(data + pos);
            pos += 2;
            if (units & 0x8000) {
                if (pos + 2 > limit)
                    continue;
                units = ((units & 0x7fff) << 16) | rd16(data + pos);
                pos += 2;
            }
            if (units > kMaxStrings || pos + 2 * units > limit)
                continue;
            for (uint32_t c = 0; c < units; ++c) {
                uint32_t code = rd16(data + pos + 2 * c);
                if (code < 0x80) {
                    value.push_back(static_cast<char>(code));
                } else if (code < 0x800) {
                    value.push_back(static_cast<char>(0xc0 | (code >> 6)));
                    value.push_back(static_cast<char>(0x80 | (code & 0x3f)));
                } else {
                    value.push_back(static_cast<char>(0xe0 | (code >> 12)));
                    value.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3f)));
                    value.push_back(static_cast<char>(0x80 | (code & 0x3f)));
                }
            }
        }
        (*out)[i] = std::move(value);
    }
    if (next)
        *next = offset + chunk_size;
    return true;
}

ResolvedValue make_value(const std::vector<std::string>& strings, uint8_t type, uint32_t data) {
    ResolvedValue value;
    value.type = type;
    value.data = data;
    if (type == 0x03 && data < strings.size())
        value.text = strings[data];
    return value;
}

} // namespace

const AxmlAttribute* AxmlElement::attribute(const std::string& name) const {
    for (const auto& attr : attributes)
        if (attr.name == name)
            return &attr;
    return nullptr;
}

std::vector<int> AxmlDocument::find(const std::string& name) const {
    std::vector<int> result;
    for (size_t i = 0; i < elements.size(); ++i)
        if (elements[i].name == name)
            result.push_back(static_cast<int>(i));
    return result;
}

bool AxmlDocument::has_intent_filter(const std::string& action,
                                     const std::string& category) const {
    bool found_action = false;
    bool found_category = false;
    for (const auto& element : elements) {
        if (element.parent < 0)
            continue;
        const auto& parent = elements[static_cast<size_t>(element.parent)];
        if (parent.name != "intent-filter")
            continue;
        const AxmlAttribute* name = element.attribute("name");
        if (name == nullptr)
            continue;
        if (element.name == "action" && name->text == action)
            found_action = true;
        if (element.name == "category" && name->text == category)
            found_category = true;
    }
    return found_action && found_category;
}

AxmlDocument parse_axml_tree(const uint8_t* data, size_t size) {
    AxmlDocument doc;
    if (data == nullptr || size < 8) {
        doc.error = "AXML buffer too small";
        return doc;
    }
    if (rd16(data) != kResXml) {
        doc.error = "not binary AXML";
        return doc;
    }
    uint32_t root_size = rd32(data + 4);
    size_t limit = (root_size > 0 && root_size <= size) ? root_size : size;
    std::vector<std::string> strings;
    std::vector<int> stack;
    size_t offset = 8;
    while (offset + 8 <= limit) {
        uint16_t type = rd16(data + offset);
        uint32_t chunk = rd32(data + offset + 4);
        if (chunk < 8 || !in_bounds(offset, chunk, limit)) {
            doc.error = "AXML chunk exceeds the document";
            return doc;
        }
        if (type == kResStringPool) {
            size_t next = 0;
            if (!decode_string_pool(data, limit, offset, &strings, &next)) {
                doc.error = "invalid AXML string pool";
                return doc;
            }
            offset = next;
            continue;
        }
        if (type == kResXmlStartElement) {
            if (offset + 36 > limit) {
                doc.error = "truncated AXML start element";
                return doc;
            }
            if (doc.elements.size() >= kMaxElements) {
                doc.error = "AXML element limit exceeded";
                return doc;
            }
            uint32_t name_idx = rd32(data + offset + 20);
            uint16_t attr_start = rd16(data + offset + 24);
            uint16_t attr_size = rd16(data + offset + 26);
            uint16_t attr_count = rd16(data + offset + 28);
            AxmlElement element;
            element.name = name_idx < strings.size() ? strings[name_idx] : std::string();
            if (!element.name.empty() && attr_size >= 20 && attr_count <= kMaxAttributes) {
                size_t base = offset + 16 + attr_start;
                for (uint16_t a = 0; a < attr_count; ++a) {
                    size_t at = base + static_cast<size_t>(a) * attr_size;
                    if (at + 20 > offset + chunk || at + 20 > limit)
                        break;
                    uint32_t attr_name = rd32(data + at + 4);
                    uint32_t raw = rd32(data + at + 8);
                    AxmlAttribute attribute;
                    attribute.name = attr_name < strings.size() ? strings[attr_name] : "";
                    attribute.type = data[at + 15];
                    attribute.data = rd32(data + at + 16);
                    if (raw != 0xffffffffu && raw < strings.size())
                        attribute.text = strings[raw];
                    else if (attribute.type == 0x03 && attribute.data < strings.size())
                        attribute.text = strings[attribute.data];
                    element.attributes.push_back(std::move(attribute));
                }
            }
            int index = static_cast<int>(doc.elements.size());
            if (!stack.empty()) {
                element.parent = stack.back();
                doc.elements[static_cast<size_t>(element.parent)].children.push_back(index);
            } else if (doc.root < 0) {
                doc.root = index;
            }
            doc.elements.push_back(std::move(element));
            stack.push_back(index);
            offset += chunk;
            continue;
        }
        if (type == kResXmlEndElement) {
            if (!stack.empty())
                stack.pop_back();
            offset += chunk;
            continue;
        }
        offset += chunk;
    }
    if (doc.root < 0)
        doc.error = "AXML document has no root element";
    return doc;
}

// ---------------------------------------------------------------------------
// resources.arsc
// ---------------------------------------------------------------------------

bool ResourceTable::parse_string_pool(size_t offset, size_t limit, std::vector<std::string>* out,
                                      size_t* next) {
    return decode_string_pool(bytes_.data(), limit, offset, out, next);
}

bool ResourceTable::parse(std::vector<uint8_t> bytes, std::string* error) {
    loaded_ = false;
    bytes_ = std::move(bytes);
    global_strings_.clear();
    packages_.clear();
    entry_count_ = 0;
    if (bytes_.size() < 12 || rd16(bytes_.data()) != kResTable) {
        if (error)
            *error = "not a resources.arsc table";
        return false;
    }
    uint16_t header_size = rd16(bytes_.data() + 2);
    uint32_t table_size = rd32(bytes_.data() + 4);
    if (table_size < header_size || table_size > bytes_.size()) {
        if (error)
            *error = "resources.arsc size field is invalid";
        return false;
    }
    size_t limit = table_size;
    size_t offset = header_size;
    // The global string pool follows the table header.
    size_t next = 0;
    if (!parse_string_pool(offset, limit, &global_strings_, &next)) {
        if (error)
            *error = "invalid resources.arsc string pool";
        return false;
    }
    offset = next;
    while (offset + 8 <= limit) {
        uint16_t type = rd16(bytes_.data() + offset);
        uint32_t chunk = rd32(bytes_.data() + offset + 4);
        if (chunk < 8 || !in_bounds(offset, chunk, limit))
            break;
        if (type == kResStringPool) {
            offset += chunk;
            continue;
        }
        if (type != kResTablePackage) {
            offset += chunk;
            continue;
        }
        if (offset + 0x011c > limit) {
            if (error)
                *error = "resources.arsc package header is truncated";
            return false;
        }
        Package package;
        package.id = rd32(bytes_.data() + offset + 8);
        // UTF-16 package name, 128 code units.
        for (int c = 0; c < 128; ++c) {
            uint16_t unit = rd16(bytes_.data() + offset + 12 + 2 * c);
            if (unit == 0)
                break;
            if (unit < 0x80)
                package.name.push_back(static_cast<char>(unit));
        }
        uint32_t type_strings = rd32(bytes_.data() + offset + 0x10c);
        uint32_t key_strings = rd32(bytes_.data() + offset + 0x114);
        // ResTable_package stores headerSize at +2 and the chunk size at +4;
        // the type chunks start after the header, not after the chunk.
        uint32_t package_header = rd16(bytes_.data() + offset + 2);
        size_t type_offset = offset + type_strings;
        if (type_strings != 0 && !parse_string_pool(type_offset, offset + chunk,
                                                   &package.type_names, nullptr)) {
            if (error)
                *error = "invalid resource type string pool";
            return false;
        }
        size_t key_offset = offset + key_strings;
        if (key_strings != 0 &&
            !parse_string_pool(key_offset, offset + chunk, &package.key_names, nullptr)) {
            if (error)
                *error = "invalid resource key string pool";
            return false;
        }
        size_t cursor = offset + package_header;
        while (cursor + 8 <= offset + chunk) {
            uint16_t inner = rd16(bytes_.data() + cursor);
            uint32_t inner_size = rd32(bytes_.data() + cursor + 4);
            if (inner_size < 8 || !in_bounds(cursor, inner_size, offset + chunk))
                break;
            if (inner == kResTableTypeSpec) {
                cursor += inner_size;
                continue;
            }
            if (inner != kResTableType) {
                cursor += inner_size;
                continue;
            }
            if (cursor + 0x0014 > offset + chunk) {
                if (error)
                    *error = "truncated resource type chunk";
                return false;
            }
            TypeChunk chunk_data;
            chunk_data.type_id = bytes_[cursor + 8];
            uint8_t flags = bytes_[cursor + 9];
            uint32_t entry_count = rd32(bytes_.data() + cursor + 12);
            uint32_t entries_start = rd32(bytes_.data() + cursor + 16);
            uint32_t config_size = rd32(bytes_.data() + cursor + 20);
            if (config_size < 4 || cursor + 20 + config_size > offset + chunk) {
                if (error)
                    *error = "invalid resource configuration size";
                return false;
            }
            if (config_size >= 12) {
                chunk_data.config.has_locale =
                    bytes_[cursor + 20 + 8] != 0 || bytes_[cursor + 20 + 9] != 0;
            }
            if (config_size >= 16)
                chunk_data.config.density = rd16(bytes_.data() + cursor + 20 + 14);
            if (config_size >= 26)
                chunk_data.config.sdk_version = rd16(bytes_.data() + cursor + 20 + 24);
            chunk_data.config.size = config_size;
            if (entry_count > (1u << 20)) {
                if (error)
                    *error = "resource entry count is unreasonable";
                return false;
            }
            chunk_data.entries.resize(entry_count);
            chunk_data.present.assign(entry_count, false);
            size_t offsets_at = cursor + 20 + config_size;
            size_t entries_at = cursor + entries_start;
            for (uint32_t i = 0; i < entry_count; ++i) {
                uint32_t entry_offset = 0;
                if (flags & 0x01) { // sparse
                    if (offsets_at + 4 * i + 4 > cursor + inner_size)
                        break;
                    uint16_t index = rd16(bytes_.data() + offsets_at + 4 * i);
                    uint16_t raw = rd16(bytes_.data() + offsets_at + 4 * i + 2);
                    if (index != i)
                        continue;
                    entry_offset = static_cast<uint32_t>(raw) * 4;
                } else if (flags & 0x02) { // 16-bit offsets
                    if (offsets_at + 2 * i + 2 > cursor + inner_size)
                        break;
                    uint16_t raw = rd16(bytes_.data() + offsets_at + 2 * i);
                    if (raw == 0xffff)
                        continue;
                    entry_offset = static_cast<uint32_t>(raw) * 4;
                } else {
                    if (offsets_at + 4 * i + 4 > cursor + inner_size)
                        break;
                    uint32_t raw = rd32(bytes_.data() + offsets_at + 4 * i);
                    if (raw == 0xffffffffu)
                        continue;
                    entry_offset = raw;
                }
                size_t entry_at = entries_at + entry_offset;
                if (entry_at + 8 > cursor + inner_size)
                    continue;
                uint16_t entry_size = rd16(bytes_.data() + entry_at);
                uint16_t entry_flags = rd16(bytes_.data() + entry_at + 2);
                uint32_t key = rd32(bytes_.data() + entry_at + 4);
                Entry entry;
                entry.key = key;
                if (entry_flags & 0x0001) {
                    entry.complex = true;
                } else {
                    size_t value_at = entry_at + entry_size;
                    if (entry_size >= 8 && value_at + 8 <= cursor + inner_size) {
                        entry.type = bytes_[value_at + 3];
                        entry.data = rd32(bytes_.data() + value_at + 4);
                    }
                }
                chunk_data.entries[i] = entry;
                chunk_data.present[i] = true;
                ++entry_count_;
            }
            package.types.push_back(std::move(chunk_data));
            cursor += inner_size;
        }
        packages_.push_back(std::move(package));
        offset += chunk;
    }
    loaded_ = true;
    if (error)
        error->clear();
    return true;
}

const ResourceTable::TypeChunk* ResourceTable::best_chunk(const Package& package, uint8_t type_id,
                                                          uint32_t entry) const {
    const TypeChunk* best = nullptr;
    int best_score = -1;
    for (const auto& chunk : package.types) {
        if (chunk.type_id != type_id || entry >= chunk.entries.size() || !chunk.present[entry])
            continue;
        if (chunk.config.has_locale)
            continue; // only the default locale is supported
        int score = 0;
        if (chunk.config.sdk_version == 0)
            score += 1000; // prefer the default configuration
        else
            score += 1000 - static_cast<int>(chunk.config.sdk_version);
        int density = static_cast<int>(chunk.config.density);
        score += density == 0 ? 100 : 100 - std::min(100, std::abs(density - 160));
        if (score > best_score) {
            best_score = score;
            best = &chunk;
        }
    }
    return best;
}

bool ResourceTable::lookup(uint32_t id, ResolvedValue* out, std::string* error,
                           unsigned depth) const {
    if (depth > 8) {
        if (error)
            *error = "resource reference chain is too deep";
        return false;
    }
    uint8_t package_id = static_cast<uint8_t>(id >> 24);
    uint8_t type_id = static_cast<uint8_t>((id >> 16) & 0xff);
    uint16_t entry_id = static_cast<uint16_t>(id & 0xffff);
    for (const auto& package : packages_) {
        if (package.id != package_id)
            continue;
        const TypeChunk* chunk = best_chunk(package, type_id, entry_id);
        if (chunk == nullptr)
            continue;
        const Entry& entry = chunk->entries[entry_id];
        if (entry.complex) {
            if (error)
                *error = "complex resource entries are not supported";
            return false;
        }
        if (entry.type == 0x01) // reference
            return lookup(entry.data, out, error, depth + 1);
        *out = make_value(global_strings_, entry.type, entry.data);
        return true;
    }
    if (error)
        *error = "resource 0x" + std::to_string(id) + " is not present";
    return false;
}

bool ResourceTable::resolve(uint32_t id, ResolvedValue* out, std::string* error) const {
    if (!loaded_) {
        if (error)
            *error = "no resource table is loaded";
        return false;
    }
    if (out == nullptr) {
        if (error)
            *error = "null output value";
        return false;
    }
    return lookup(id, out, error, 0);
}

bool ResourceTable::resolve_string(uint32_t id, std::string* out, std::string* error) const {
    ResolvedValue value;
    if (!resolve(id, &value, error))
        return false;
    if (!value.is_string()) {
        if (error)
            *error = "resource is not a string";
        return false;
    }
    if (out)
        *out = value.text;
    return true;
}

std::string ResourceTable::describe() const {
    if (!loaded_)
        return "no resource table";
    std::string summary = std::to_string(packages_.size()) + " package(s), " +
                          std::to_string(entry_count_) + " entries, " +
                          std::to_string(global_strings_.size()) + " strings";
    return summary;
}

} // namespace android
} // namespace ps5droid
