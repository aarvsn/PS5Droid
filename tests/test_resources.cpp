#include "test_framework.h"

#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "android/activity_host.h"
#include "android/framework.h"
#include "android/res_table.h"

using namespace ps5droid::android;

namespace {

void put16(std::vector<uint8_t>& out, uint32_t value) {
    out.push_back(static_cast<uint8_t>(value & 0xff));
    out.push_back(static_cast<uint8_t>((value >> 8) & 0xff));
}
void put32(std::vector<uint8_t>& out, uint32_t value) {
    put16(out, value & 0xffff);
    put16(out, value >> 16);
}
void patch32(std::vector<uint8_t>& out, size_t at, uint32_t value) {
    for (int i = 0; i < 4; ++i)
        out[at + static_cast<size_t>(i)] = static_cast<uint8_t>((value >> (8 * i)) & 0xff);
}

// UTF-8 string pool chunk (ResStringPool).
std::vector<uint8_t> string_pool(const std::vector<std::string>& strings) {
    std::vector<uint8_t> chunk;
    put16(chunk, 0x0001);
    put16(chunk, 28);
    put32(chunk, 0); // size patched later
    put32(chunk, static_cast<uint32_t>(strings.size()));
    put32(chunk, 0);
    put32(chunk, 0x0100); // UTF-8
    put32(chunk, 28 + 4 * static_cast<uint32_t>(strings.size()));
    put32(chunk, 0);
    std::vector<uint32_t> offsets;
    std::vector<uint8_t> data;
    for (const auto& text : strings) {
        offsets.push_back(static_cast<uint32_t>(data.size()));
        data.push_back(static_cast<uint8_t>(text.size()));
        data.push_back(static_cast<uint8_t>(text.size()));
        for (char c : text)
            data.push_back(static_cast<uint8_t>(c));
        data.push_back(0);
    }
    for (uint32_t offset : offsets)
        put32(chunk, offset);
    chunk.insert(chunk.end(), data.begin(), data.end());
    while (chunk.size() % 4)
        chunk.push_back(0);
    patch32(chunk, 4, static_cast<uint32_t>(chunk.size()));
    return chunk;
}

// resources.arsc with one package (0x7f) and one type (1 = string):
//   0x7f010000 -> string "Hello"
//   0x7f010001 -> reference to 0x7f010000
//   0x7f010002 -> int 42
std::vector<uint8_t> resource_table() {
    std::vector<uint8_t> out;
    put16(out, 0x0002);
    put16(out, 12);
    put32(out, 0); // size patched later
    put32(out, 1); // package count
    std::vector<uint8_t> global = string_pool({"Hello", "file", "res/layout/main.xml"});
    out.insert(out.end(), global.begin(), global.end());

    std::vector<uint8_t> package;
    put16(package, 0x0200);
    put16(package, 0x011c);
    put32(package, 0); // size patched later
    put32(package, 0x7f);
    for (int i = 0; i < 128; ++i)
        put16(package, i == 0 ? 'a' : 0);
    size_t type_strings_at = package.size();
    put32(package, 0); // typeStrings (patched)
    put32(package, 1); // lastPublicType
    size_t key_strings_at = package.size();
    put32(package, 0); // keyStrings (patched)
    put32(package, 1); // lastPublicKey

    size_t type_pool_at = package.size();
    std::vector<uint8_t> type_pool = string_pool({"string"});
    package.insert(package.end(), type_pool.begin(), type_pool.end());
    size_t key_pool_at = package.size();
    std::vector<uint8_t> key_pool = string_pool({"hello", "greeting", "answer"});
    package.insert(package.end(), key_pool.begin(), key_pool.end());
    patch32(package, type_strings_at, static_cast<uint32_t>(type_pool_at));
    patch32(package, key_strings_at, static_cast<uint32_t>(key_pool_at));

    // ResTable_typeSpec (skipped by the parser but part of a valid table).
    put16(package, 0x0202);
    put16(package, 16);
    put32(package, 16 + 12);
    package.push_back(1);   // type id
    package.push_back(0);   // res0
    put16(package, 0);      // res1
    put32(package, 3);      // entry count
    put32(package, 0);
    put32(package, 0);
    put32(package, 0);

    // ResTable_type with a zeroed 64-byte configuration.
    size_t type_at = package.size();
    put16(package, 0x0201);
    put16(package, 0x14 + 64);
    put32(package, 0); // size patched later
    package.push_back(1); // type id
    package.push_back(0); // flags
    put16(package, 0);
    put32(package, 3); // entry count
    uint32_t entries_start = 0x14 + 64 + 12;
    put32(package, entries_start);
    put32(package, 64); // config size
    while (package.size() - type_at < 0x14 + 64)
        package.push_back(0);

    std::vector<uint8_t> entries;
    auto entry = [&](uint32_t key, uint8_t type, uint32_t data) {
        put16(entries, 8);
        put16(entries, 0);
        put32(entries, key);
        put16(entries, 8);
        entries.push_back(0);
        entries.push_back(type);
        put32(entries, data);
    };
    entry(0, 0x03, 0); // "Hello"
    entry(1, 0x01, 0x7f010000);
    entry(2, 0x10, 42);
    uint32_t offsets[3] = {0, 16, 32};
    for (uint32_t offset : offsets)
        put32(package, offset);
    package.insert(package.end(), entries.begin(), entries.end());
    patch32(package, type_at + 4, static_cast<uint32_t>(package.size() - type_at));
    patch32(package, 4, static_cast<uint32_t>(package.size()));
    out.insert(out.end(), package.begin(), package.end());
    patch32(out, 4, static_cast<uint32_t>(out.size()));
    return out;
}

// Minimal binary XML document: manifest > application > activity > intent-filter.
struct AxmlNode {
    std::string name;
    std::vector<std::pair<std::string, std::string>> attributes;
    std::vector<AxmlNode> children;
};

std::vector<uint8_t> binary_xml(const AxmlNode& root) {
    std::vector<std::string> strings;
    auto intern = [&](const std::string& value) {
        for (size_t i = 0; i < strings.size(); ++i)
            if (strings[i] == value)
                return static_cast<uint32_t>(i);
        strings.push_back(value);
        return static_cast<uint32_t>(strings.size() - 1);
    };
    intern("android");
    std::vector<uint8_t> body;
    std::vector<std::pair<uint32_t, uint32_t>> pending;
    auto emit = [&](const AxmlNode& node, auto&& self) -> void {
        put16(body, 0x0102);
        put16(body, 16);
        put32(body, 36 + 20 * static_cast<uint32_t>(node.attributes.size()));
        put32(body, 1); // line
        put32(body, 0xffffffffu); // comment
        put32(body, 0xffffffffu); // namespace
        put32(body, intern(node.name));
        put16(body, 20); // attribute start
        put16(body, 20); // attribute size
        put16(body, static_cast<uint32_t>(node.attributes.size()));
        put16(body, 0);
        put16(body, 0);
        put16(body, 0);
        for (const auto& attribute : node.attributes) {
            put32(body, intern("android"));
            put32(body, intern(attribute.first));
            put32(body, 0xffffffffu); // raw value
            put16(body, 8);
            body.push_back(0);
            body.push_back(0x03); // TYPE_STRING
            put32(body, intern(attribute.second));
        }
        for (const auto& child : node.children)
            self(child, self);
        put16(body, 0x0103);
        put16(body, 16);
        put32(body, 24);
        put32(body, 1);
        put32(body, 0xffffffffu);
        put32(body, 0xffffffffu);
        put32(body, intern(node.name));
    };
    emit(root, emit);

    std::vector<uint8_t> out;
    put16(out, 0x0003);
    put16(out, 8);
    put32(out, 0); // size patched later
    std::vector<uint8_t> pool = string_pool(strings);
    out.insert(out.end(), pool.begin(), pool.end());
    out.insert(out.end(), body.begin(), body.end());
    patch32(out, 4, static_cast<uint32_t>(out.size()));
    return out;
}

// Framework resources backed by fixed bytes, used to test layout inflation.
class MapResources : public FrameworkResources {
  public:
    std::map<uint32_t, std::string> strings;
    std::map<uint32_t, std::vector<uint8_t>> files;
    bool string(uint32_t id, std::string* out) const override {
        auto it = strings.find(id);
        if (it == strings.end())
            return false;
        *out = it->second;
        return true;
    }
    bool file(uint32_t id, std::string* path, std::vector<uint8_t>* data) const override {
        auto it = files.find(id);
        if (it == files.end())
            return false;
        if (path)
            *path = "res/layout/main.xml";
        if (data)
            *data = it->second;
        return true;
    }
};

} // namespace

PS5DROID_TEST(resource_table_resolves_values) {
    ResourceTable table;
    std::string error;
    CHECK_MSG(table.parse(resource_table(), &error), error.c_str());
    CHECK(table.loaded());
    CHECK(table.package_count() == 1);
    CHECK_MSG(table.entry_count() == 3, table.describe().c_str());
    CHECK(table.string_count() == 3);

    ResolvedValue value;
    CHECK_MSG(table.resolve(0x7f010000, &value, &error), error.c_str());
    CHECK(value.is_string());
    CHECK(value.text == "Hello");

    CHECK_MSG(table.resolve(0x7f010001, &value, &error), error.c_str());
    CHECK_MSG(value.is_string() && value.text == "Hello", "references must be followed");

    CHECK(table.resolve(0x7f010002, &value, &error));
    CHECK(value.is_int());
    CHECK(value.data == 42);

    std::string text;
    CHECK(table.resolve_string(0x7f010000, &text, &error));
    CHECK(text == "Hello");
    CHECK_MSG(!table.resolve_string(0x7f010002, &text, &error),
              "an int resource is not a string");
    CHECK_MSG(!table.resolve(0x7f020000, &value, &error), "unknown type must fail");
    CHECK_MSG(error.find("not present") != std::string::npos, error.c_str());
}

PS5DROID_TEST(resource_table_rejects_truncated_input) {
    auto bytes = resource_table();
    bytes.resize(bytes.size() / 2);
    ResourceTable table;
    std::string error;
    CHECK_MSG(!table.parse(bytes, &error), "truncated resources.arsc must be rejected");
    CHECK(!error.empty());
    CHECK(!table.loaded());

    std::vector<uint8_t> not_a_table = {1, 2, 3, 4};
    CHECK(!table.parse(not_a_table, &error));
    CHECK_MSG(error.find("resources.arsc") != std::string::npos, error.c_str());
}

PS5DROID_TEST(axml_tree_parses_manifest) {
    AxmlNode activity{"activity", {{"name", ".MainActivity"}}, {}};
    AxmlNode filter{"intent-filter", {}, {}};
    filter.children.push_back(AxmlNode{"action", {{"name", "android.intent.action.MAIN"}}, {}});
    filter.children.push_back(
        AxmlNode{"category", {{"name", "android.intent.category.LAUNCHER"}}, {}});
    activity.children.push_back(filter);
    AxmlNode application{"application", {{"label", "Demo"}}, {activity}};
    AxmlNode manifest{"manifest", {{"package", "test.demo"}}, {application}};
    auto bytes = binary_xml(manifest);

    AxmlDocument doc = parse_axml_tree(bytes.data(), bytes.size());
    CHECK_MSG(doc.ok(), doc.error.c_str());
    CHECK(doc.root == 0);
    CHECK(doc.elements[0].name == "manifest");
    const AxmlAttribute* package = doc.elements[0].attribute("package");
    CHECK(package != nullptr);
    CHECK(package->text == "test.demo");
    auto activities = doc.find("activity");
    CHECK(activities.size() == 1);
    CHECK_MSG(doc.has_intent_filter("android.intent.action.MAIN",
                                    "android.intent.category.LAUNCHER"),
              "the launcher intent filter must be detected");
    CHECK(!doc.has_intent_filter("android.intent.action.VIEW",
                                 "android.intent.category.LAUNCHER"));
    CHECK(doc.elements[1].parent == 0);
    CHECK(doc.elements[1].children.size() == 1);
}

PS5DROID_TEST(axml_rejects_bad_magic_and_truncation) {
    AxmlNode root{"manifest", {}, {}};
    auto bytes = binary_xml(root);
    AxmlDocument doc = parse_axml_tree(bytes.data(), bytes.size());
    CHECK(doc.ok());

    std::vector<uint8_t> bad_magic = bytes;
    bad_magic[0] = 0x00;
    AxmlDocument bad = parse_axml_tree(bad_magic.data(), bad_magic.size());
    CHECK(!bad.ok());
    CHECK_MSG(bad.error.find("not binary AXML") != std::string::npos, bad.error.c_str());

    AxmlDocument truncated = parse_axml_tree(bytes.data(), 6);
    CHECK(!truncated.ok());
    CHECK_MSG(!truncated.error.empty(), "truncation must be reported");
}
