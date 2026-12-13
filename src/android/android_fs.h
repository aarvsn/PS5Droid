// PS5Droid - Android filesystem abstraction.
//
// Provides safe guest-path normalization, a mount table for the Android
// directory layout, read-only ext4 image access (no mounting required) and
// POSIX permission checks. Path resolution never maps an unmounted Android
// path onto an arbitrary host path, and symlink resolution cannot escape a
// mount root.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace ps5droid {
namespace android {

enum class PathError {
    kNone,
    kEmpty,
    kNotAbsolute,
    kTooLong,
    kTraversal,
    kInvalidComponent,
};

// Normalizes an absolute guest path: collapses '.', empty components and
// resolves '..' without allowing escape above '/'. Returns kNone on success.
PathError normalize_guest_path(const std::string& input, std::string* out);

// True when `path` equals `root` or is a child of it (both normalized).
bool guest_path_is_within(const std::string& root, const std::string& path);

struct FileStat {
    bool exists = false;
    bool is_file = false;
    bool is_dir = false;
    bool is_symlink = false;
    uint32_t mode = 0;
    uint32_t uid = 0;
    uint32_t gid = 0;
    uint64_t size = 0;
    int64_t mtime = 0;
};

// POSIX permission check. access_mode uses Linux R_OK=4, W_OK=2, X_OK=1,
// F_OK=0. Returns false for an invalid mode.
bool check_permission(uint32_t mode, uint32_t file_uid, uint32_t file_gid, uint32_t uid,
                      uint32_t gid, int access_mode, bool* allowed);

// Read-only ext4 filesystem image (extents, block maps, 64-bit groups).
class Ext4Image {
  public:
    static std::unique_ptr<Ext4Image> open(const std::string& path, std::string* error);
    ~Ext4Image();
    Ext4Image(const Ext4Image&) = delete;
    Ext4Image& operator=(const Ext4Image&) = delete;

    bool read_file(const std::string& path, std::vector<uint8_t>* out, size_t max_size,
                   std::string* error) const;
    bool list_dir(const std::string& path, std::vector<std::string>* names,
                  std::string* error) const;
    bool stat(const std::string& path, FileStat* out, std::string* error) const;
    bool readlink(const std::string& path, std::string* target, std::string* error) const;
    bool exists(const std::string& path) const;

    uint32_t block_size() const;
    uint64_t block_count() const;
    uint32_t inode_count() const;
    const std::string& volume_label() const;

  private:
    struct Impl;
    explicit Ext4Image(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

enum class MountType {
    kDirectory,
    kImage,
};

struct MountPoint {
    std::string guest_path;
    std::string host_path; // directory mounts only
    MountType type = MountType::kDirectory;
    bool read_only = true;
    std::shared_ptr<Ext4Image> image;
};

struct ResolvedPath {
    const MountPoint* mount = nullptr;
    std::string guest_path;
    std::string relative;  // path inside the mount ("" at the mount root)
    std::string host_path; // lexical host path for directory mounts
};

struct AndroidLayout {
    bool system = false;
    bool vendor = false;
    bool product = false;
    bool data = false;
    bool apex = false;
};

class AndroidRoot {
  public:
    AndroidRoot() = default;
    AndroidRoot(const AndroidRoot&) = delete;
    AndroidRoot& operator=(const AndroidRoot&) = delete;

    bool add_directory_mount(const std::string& guest_path, const std::string& host_path,
                             bool read_only, std::string* error);
    bool add_image_mount(const std::string& guest_path, const std::string& image_path,
                         std::string* error);

    bool resolve(const std::string& guest_path, ResolvedPath* out, std::string* error) const;
    bool stat(const std::string& guest_path, FileStat* out, std::string* error) const;
    bool read_file(const std::string& guest_path, std::vector<uint8_t>* out, size_t max_size,
                   std::string* error) const;
    bool read_text_file(const std::string& guest_path, std::string* out, size_t max_size,
                        std::string* error) const;
    bool list_dir(const std::string& guest_path, std::vector<std::string>* names,
                  std::string* error) const;
    bool readlink(const std::string& guest_path, std::string* target, std::string* error) const;
    bool access(const std::string& guest_path, uint32_t uid, uint32_t gid, int mode, bool* allowed,
                std::string* error) const;

    const std::vector<MountPoint>& mounts() const { return mounts_; }
    AndroidLayout layout() const;
    std::string describe() const;

  private:
    bool secure_directory_path(const MountPoint& mount, const std::string& relative,
                               bool follow_final, std::string* host_path, std::string* error) const;
    const MountPoint* find_mount(const std::string& guest_path) const;

    std::vector<MountPoint> mounts_;
};

} // namespace android
} // namespace ps5droid
