// PS5Droid - APK archive extraction and application metadata.
//
// Parses the ZIP central directory, validates local headers and CRCs, inflates
// DEFLATE entries through the in-repo decoder and extracts native libraries and
// manifest files. It does not execute DEX code; package metadata comes from the
// existing binary-AXML inspector.
#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace ps5droid {
namespace android {

struct ApkEntry {
    std::string name;
    uint16_t method = 0;
    uint16_t flags = 0;
    uint32_t crc32 = 0;
    uint32_t compressed_size = 0;
    uint32_t uncompressed_size = 0;
    uint32_t local_header_offset = 0;
};

class ApkArchive {
  public:
    static std::unique_ptr<ApkArchive> open(const std::string& path, std::string* error);
    ~ApkArchive();
    ApkArchive(const ApkArchive&) = delete;
    ApkArchive& operator=(const ApkArchive&) = delete;

    const std::vector<ApkEntry>& entries() const { return entries_; }
    bool has_entry(const std::string& name) const;
    bool read_entry(const std::string& name, std::vector<uint8_t>* out, size_t max_size,
                    std::string* error) const;
    bool extract_entry(const std::string& name, const std::string& out_path, size_t max_size,
                       std::string* error) const;
    bool extract_native_libs(const std::string& abi, const std::string& out_dir,
                             std::vector<std::string>* extracted, std::string* error) const;

  private:
    ApkArchive() = default;

    int fd_ = -1;
    uint64_t file_size_ = 0;
    std::vector<ApkEntry> entries_;
    std::map<std::string, size_t> index_;
};

struct AppPackage {
    bool valid = false;
    std::string apk_path;
    std::string package_name;
    std::string app_label;
    int version_code = 0;
    std::string version_name;
    int min_sdk_version = 0;
    int target_sdk_version = 0;
    std::vector<std::string> permissions;
    std::vector<std::string> native_abis;
    std::vector<std::string> extracted_native_libs;
    std::string manifest_path;
    std::string data_dir;
    std::string failure_note;
};

// Inspects an APK and extracts its manifest and the selected ABI's native
// libraries under `extract_root`. Returns a representation of the application;
// check `valid` and `failure_note` before using it.
AppPackage inspect_and_extract_package(const std::string& apk_path, const std::string& extract_root,
                                       const std::string& abi);

} // namespace android
} // namespace ps5droid
