// PS5Droid - Android resource support (binary XML tree + resources.arsc).
//
// Two read-only parsers:
//   * parse_axml_tree() builds the full element/attribute tree of a binary
//     Android XML document (manifest, layout) with typed attribute values.
//   * ResourceTable parses resources.arsc and resolves resource identifiers
//     to values (strings, integers, references, file paths).
//
// Configuration matching is deliberately narrow and documented in
// docs/filesystem.md: the default locale is assumed, and among candidates the
// default (all-zero) configuration wins, then the highest sdkVersion, then the
// density closest to mdpi. Complex (bag) entries resolve as "unresolved".
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace ps5droid {
namespace android {

struct AxmlAttribute {
    std::string name;
    uint8_t type = 0;   // Res_value dataType
    uint32_t data = 0;  // Res_value data
    std::string text;   // raw string value when present

    bool is_reference() const { return type == 0x01; }
    bool is_string() const { return type == 0x03; }
    bool is_int() const { return type >= 0x10 && type <= 0x1f; }
};

struct AxmlElement {
    std::string name;
    std::vector<AxmlAttribute> attributes;
    int parent = -1;
    std::vector<int> children;

    const AxmlAttribute* attribute(const std::string& name) const;
};

struct AxmlDocument {
    std::vector<AxmlElement> elements;
    int root = -1;
    std::string error;

    bool ok() const { return error.empty() && root >= 0; }
    // Element indices whose tag name matches.
    std::vector<int> find(const std::string& name) const;
    // True when the element has an <intent-filter> child declaring the action
    // and category (values are compared against android:name attributes).
    bool has_intent_filter(const std::string& action, const std::string& category) const;
};

// Parses binary Android XML. Bounds-checked; malformed input sets error.
AxmlDocument parse_axml_tree(const uint8_t* data, size_t size);

struct ResolvedValue {
    uint8_t type = 0;
    uint32_t data = 0;
    std::string text; // populated for string values

    bool is_string() const { return type == 0x03; }
    bool is_int() const { return type >= 0x10 && type <= 0x1f; }
};

class ResourceTable {
  public:
    ResourceTable() = default;

    bool parse(std::vector<uint8_t> bytes, std::string* error);
    // Resolves a 0xPPTTEEEE identifier, following references (bounded).
    bool resolve(uint32_t id, ResolvedValue* out, std::string* error) const;
    // Resolves an identifier to a string value (directly or via references).
    bool resolve_string(uint32_t id, std::string* out, std::string* error) const;

    bool loaded() const { return loaded_; }
    size_t package_count() const { return packages_.size(); }
    size_t entry_count() const { return entry_count_; }
    size_t string_count() const { return global_strings_.size(); }
    std::string describe() const;

  private:
    struct Config {
        uint32_t size = 0;
        uint16_t density = 0;
        uint16_t sdk_version = 0;
        bool has_locale = false;
    };
    struct Entry {
        bool complex = false;
        uint8_t type = 0;
        uint32_t data = 0;
        uint32_t key = 0;
    };
    struct TypeChunk {
        uint8_t type_id = 0;
        Config config;
        std::vector<Entry> entries; // empty entry: type 0, data 0
        std::vector<bool> present;
    };
    struct Package {
        uint32_t id = 0;
        std::string name;
        std::vector<TypeChunk> types;
        std::vector<std::string> type_names;
        std::vector<std::string> key_names;
    };

    bool parse_string_pool(size_t offset, size_t limit, std::vector<std::string>* out,
                           size_t* next);
    const TypeChunk* best_chunk(const Package& package, uint8_t type_id, uint32_t entry) const;
    bool lookup(uint32_t id, ResolvedValue* out, std::string* error, unsigned depth) const;

    bool loaded_ = false;
    std::vector<uint8_t> bytes_;
    std::vector<std::string> global_strings_;
    std::vector<Package> packages_;
    size_t entry_count_ = 0;
};

} // namespace android
} // namespace ps5droid
