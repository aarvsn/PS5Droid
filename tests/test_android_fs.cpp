// PS5Droid - Android filesystem and APK extraction tests.
#include "test_framework.h"

#include <cstring>
#include <string>
#include <vector>

#include <sys/stat.h>
#include <unistd.h>

#include "android/android_fs.h"
#include "android/apk_archive.h"
#include "platform/platform.h"

using namespace ps5droid::android;

namespace {

std::string fixture(const char* name) {
    return std::string(PS5DROID_TEST_FIXTURE_DIR) + "/" + name;
}

std::string unique_dir(const char* tag) {
    return "ps5droid_" + std::string(tag) + "_" + std::to_string(::getpid());
}

void remove_tree(const std::string& path) {
    for (const auto& name : ps5droid::platform::list_dir(path)) {
        std::string child = path + "/" + name;
        struct stat st{};
        if (::lstat(child.c_str(), &st) == 0 && S_ISDIR(st.st_mode))
            remove_tree(child);
        else
            ::unlink(child.c_str());
    }
    ::rmdir(path.c_str());
}

std::string read_text(const std::string& path) {
    std::string out;
    ps5droid::platform::read_file(path, &out);
    return out;
}

} // namespace

PS5DROID_TEST(android_path_normalization) {
    std::string out;
    CHECK_MSG(normalize_guest_path("/system/bin/../lib/./x", &out) == PathError::kNone &&
                  out == "/system/lib/x",
              "normalization mismatch");
    CHECK_MSG(normalize_guest_path("/", &out) == PathError::kNone && out == "/", "root mismatch");
    CHECK_MSG(normalize_guest_path("/a//b/", &out) == PathError::kNone && out == "/a/b",
              "empty component mismatch");
    CHECK_MSG(normalize_guest_path("relative", &out) == PathError::kNotAbsolute,
              "relative path accepted");
    CHECK_MSG(normalize_guest_path("", &out) == PathError::kEmpty, "empty path accepted");
    CHECK_MSG(normalize_guest_path("/a/../../etc/passwd", &out) == PathError::kTraversal,
              "traversal accepted");
    std::string long_component(300, 'a');
    CHECK_MSG(normalize_guest_path("/" + long_component, &out) == PathError::kInvalidComponent,
              "long component accepted");
    std::string long_path = "/" + std::string(5000, 'a');
    CHECK_MSG(normalize_guest_path(long_path, &out) == PathError::kTooLong, "long path accepted");
    CHECK_MSG(guest_path_is_within("/system", "/system/bin"), "child containment failed");
    CHECK_MSG(!guest_path_is_within("/system", "/system2/bin"), "prefix containment failed");
    CHECK_MSG(guest_path_is_within("/", "/anything"), "root containment failed");
}

PS5DROID_TEST(android_permission_model) {
    bool allowed = false;
    CHECK_MSG(check_permission(0100644, 1000, 2000, 1000, 3000, 6, &allowed) && allowed,
              "owner read/write must be allowed");
    CHECK_MSG(check_permission(0100644, 1000, 2000, 1000, 3000, 1, &allowed) && !allowed,
              "owner execute must be denied");
    CHECK_MSG(check_permission(0100644, 1000, 2000, 4000, 2000, 4, &allowed) && allowed,
              "group read must be allowed");
    CHECK_MSG(check_permission(0100644, 1000, 2000, 4000, 3000, 2, &allowed) && !allowed,
              "other write must be denied");
    CHECK_MSG(check_permission(0100600, 1000, 2000, 4000, 3000, 4, &allowed) && !allowed,
              "other read of 0600 must be denied");
    CHECK_MSG(check_permission(0100755, 1000, 2000, 0, 0, 1, &allowed) && allowed,
              "root execute on an executable file must be allowed");
    CHECK_MSG(check_permission(0100644, 1000, 2000, 0, 0, 1, &allowed) && !allowed,
              "root execute on a non-executable file must be denied");
    CHECK_MSG(check_permission(0100644, 1000, 2000, 4000, 3000, 0, &allowed) && allowed,
              "F_OK must always succeed");
    CHECK_MSG(!check_permission(0100644, 1000, 2000, 4000, 3000, 8, &allowed),
              "invalid access mode accepted");
}

PS5DROID_TEST(android_directory_mount_resolution_and_symlinks) {
    std::string root = unique_dir("fsroot");
    remove_tree(root);
    CHECK_MSG(ps5droid::platform::make_dir(root, 0755), "root mkdir failed");
    CHECK_MSG(ps5droid::platform::make_dir(root + "/system", 0755), "system mkdir failed");
    CHECK_MSG(ps5droid::platform::make_dir(root + "/system/bin", 0755), "bin mkdir failed");
    CHECK_MSG(ps5droid::platform::make_dir(root + "/vendor", 0755), "vendor mkdir failed");
    CHECK_MSG(ps5droid::platform::make_dir(root + "/data", 0755), "data mkdir failed");
    CHECK_MSG(ps5droid::platform::make_dir(root + "/apex", 0755), "apex mkdir failed");
    const std::string build_prop = "ro.build.version.sdk=34\n";
    CHECK_MSG(ps5droid::platform::write_file(root + "/system/build.prop", build_prop.data(),
                                             build_prop.size()),
              "write build.prop failed");
    const std::string bin_data = "#!/system/bin/sh\n";
    CHECK_MSG(
        ps5droid::platform::write_file(root + "/system/bin/sh", bin_data.data(), bin_data.size()),
        "write bin/sh failed");
    CHECK_MSG(::symlink("build.prop", (root + "/system/build_link").c_str()) == 0,
              "relative symlink failed");
    CHECK_MSG(::symlink("/etc/passwd", (root + "/system/escape").c_str()) == 0,
              "escape symlink failed");
    CHECK_MSG(::chmod((root + "/system/build.prop").c_str(), 0600) == 0, "chmod failed");

    AndroidRoot fs;
    std::string error;
    CHECK_MSG(fs.add_directory_mount("/", root, false, &error), error.c_str());
    CHECK_MSG(fs.add_directory_mount("/system", root + "/system", true, &error), error.c_str());
    CHECK_MSG(fs.add_directory_mount("/vendor", root + "/vendor", true, &error), error.c_str());
    CHECK_MSG(fs.add_directory_mount("/data", root + "/data", false, &error), error.c_str());
    CHECK_MSG(fs.add_directory_mount("/apex", root + "/apex", true, &error), error.c_str());
    CHECK_MSG(!fs.add_directory_mount("/system", root + "/vendor", true, &error),
              "duplicate mount accepted");
    CHECK_MSG(!fs.add_directory_mount("/missing", root + "/nope", true, &error),
              "missing host mount accepted");

    AndroidLayout layout = fs.layout();
    CHECK_MSG(layout.system && layout.vendor && layout.data && layout.apex && !layout.product,
              "layout flags mismatch");

    std::string text;
    CHECK_MSG(fs.read_text_file("/system/build.prop", &text, 4096, &error), error.c_str());
    CHECK_MSG(text == build_prop, "build.prop content mismatch");
    CHECK_MSG(fs.read_text_file("/system/build_link", &text, 4096, &error), error.c_str());
    CHECK_MSG(text == build_prop, "relative symlink was not followed");
    CHECK_MSG(!fs.read_text_file("/system/escape", &text, 4096, &error),
              "escaping symlink must be rejected");
    CHECK_MSG(error.find("escapes") != std::string::npos, "escape diagnostic mismatch");
    CHECK_MSG(!fs.read_text_file("/system/../../etc/passwd", &text, 4096, &error),
              "path traversal must be rejected");

    CHECK_MSG(fs.readlink("/system/build_link", &text, &error), error.c_str());
    CHECK_MSG(text == "build.prop", "readlink target mismatch");
    FileStat st{};
    CHECK_MSG(fs.stat("/system/build_link", &st, &error), error.c_str());
    CHECK_MSG(st.is_symlink && st.is_file, "stat must report the final symlink and target");
    CHECK_MSG(fs.stat("/system/bin/sh", &st, &error), error.c_str());
    CHECK_MSG(st.is_file && st.size == bin_data.size(), "bin/sh stat mismatch");

    std::vector<std::string> names;
    CHECK_MSG(fs.list_dir("/system", &names, &error), error.c_str());
    bool have_build = false, have_bin = false;
    for (const auto& name : names) {
        if (name == "build.prop")
            have_build = true;
        if (name == "bin")
            have_bin = true;
    }
    CHECK_MSG(have_build && have_bin, "directory listing mismatch");

    bool allowed = false;
    CHECK_MSG(fs.access("/system/build.prop", geteuid(), getegid(), 4, &allowed, &error),
              error.c_str());
    CHECK_MSG(allowed, "owner read access denied");
    CHECK_MSG(fs.access("/system/build.prop", geteuid(), getegid(), 2, &allowed, &error),
              error.c_str());
    CHECK_MSG(!allowed, "read-only mount must deny write access");
    CHECK_MSG(fs.access("/data", geteuid(), getegid(), 2, &allowed, &error), error.c_str());
    CHECK_MSG(allowed, "writable data mount must allow owner write");

    AndroidRoot narrow;
    CHECK_MSG(narrow.add_directory_mount("/system", root + "/system", true, &error), error.c_str());
    ResolvedPath resolved;
    CHECK_MSG(!narrow.resolve("/data/x", &resolved, &error), "unmounted path must not resolve");
    CHECK_MSG(error.find("no Android mount") != std::string::npos, "unmounted diagnostic mismatch");

    remove_tree(root);
}

PS5DROID_TEST(ext4_image_reader_fixture) {
    std::string error;
    auto image = Ext4Image::open(fixture("android_system.img"), &error);
    CHECK_MSG(image != nullptr, error.c_str());
    CHECK_MSG(image->block_size() == 1024, "ext4 block size mismatch");
    CHECK_MSG(image->inode_count() >= 16, "ext4 inode count mismatch");

    std::vector<uint8_t> data;
    CHECK_MSG(image->read_file("hello.txt", &data, 4096, &error), error.c_str());
    CHECK_MSG(std::string(data.begin(), data.end()) == "hello ext4\n", "hello.txt mismatch");
    CHECK_MSG(image->read_file("subdir/nested.txt", &data, 4096, &error), error.c_str());
    CHECK_MSG(std::string(data.begin(), data.end()) == "nested\n", "nested.txt mismatch");
    CHECK_MSG(image->read_file("hello_link", &data, 4096, &error), error.c_str());
    CHECK_MSG(std::string(data.begin(), data.end()) == "hello ext4\n", "relative symlink mismatch");
    CHECK_MSG(image->read_file("bin/sh_abs", &data, 4096, &error), error.c_str());
    CHECK_MSG(std::string(data.begin(), data.end()) == "#!/bin/sh\n", "absolute symlink mismatch");

    std::string target;
    CHECK_MSG(image->readlink("hello_link", &target, &error), error.c_str());
    CHECK_MSG(target == "hello.txt", "ext4 readlink mismatch");
    CHECK_MSG(image->readlink("bin/sh_abs", &target, &error), error.c_str());
    CHECK_MSG(target == "/bin/sh", "ext4 absolute readlink mismatch");

    FileStat st{};
    CHECK_MSG(image->stat("hello.txt", &st, &error), error.c_str());
    CHECK_MSG(st.is_file && st.size == 11 && (st.mode & 0777) == 0644, "ext4 stat mismatch");
    CHECK_MSG(image->stat("hello_link", &st, &error), error.c_str());
    CHECK_MSG(st.is_symlink && st.is_file, "ext4 stat must report symlink and target");
    CHECK_MSG(image->stat("bin", &st, &error), error.c_str());
    CHECK_MSG(st.is_dir, "ext4 directory stat mismatch");

    std::vector<std::string> names;
    CHECK_MSG(image->list_dir("", &names, &error), error.c_str());
    bool have_bin = false, have_hello = false, have_link = false;
    for (const auto& name : names) {
        if (name == "bin")
            have_bin = true;
        if (name == "hello.txt")
            have_hello = true;
        if (name == "hello_link")
            have_link = true;
    }
    CHECK_MSG(have_bin && have_hello && have_link, "ext4 root listing mismatch");
    CHECK_MSG(image->exists("hello.txt"), "ext4 exists mismatch");
    CHECK_MSG(!image->exists("missing.txt"), "missing ext4 file reported as existing");
    CHECK_MSG(!image->read_file("missing.txt", &data, 4096, &error), "missing file read succeeded");
    CHECK_MSG(!image->read_file("../hello.txt", &data, 4096, &error), "ext4 traversal accepted");

    std::string bad_path = unique_dir("badimg") + ".img";
    CHECK_MSG(ps5droid::platform::write_file(bad_path, "not ext4", 8), "bad image write failed");
    CHECK_MSG(Ext4Image::open(bad_path, &error) == nullptr, "invalid ext4 image accepted");
    ps5droid::platform::remove_file(bad_path);
}

PS5DROID_TEST(android_root_ext4_mount) {
    AndroidRoot root;
    std::string error;
    CHECK_MSG(root.add_image_mount("/system", fixture("android_system.img"), &error),
              error.c_str());
    CHECK_MSG(!root.add_image_mount("/system", fixture("android_system.img"), &error),
              "duplicate image mount accepted");

    std::string text;
    CHECK_MSG(root.read_text_file("/system/hello.txt", &text, 4096, &error), error.c_str());
    CHECK_MSG(text == "hello ext4\n", "image mount read mismatch");
    CHECK_MSG(root.read_text_file("/system/hello_link", &text, 4096, &error), error.c_str());
    CHECK_MSG(text == "hello ext4\n", "image symlink follow mismatch");
    CHECK_MSG(root.read_text_file("/system/bin/sh_abs", &text, 4096, &error), error.c_str());
    CHECK_MSG(text == "#!/bin/sh\n", "image absolute symlink mismatch");

    std::vector<std::string> names;
    CHECK_MSG(root.list_dir("/system", &names, &error), error.c_str());
    CHECK_MSG(names.size() >= 4, "image listing too small");
    CHECK_MSG(!root.read_text_file("/system/missing", &text, 4096, &error),
              "missing image file read succeeded");
    CHECK_MSG(!root.read_text_file("/system/../../etc/passwd", &text, 4096, &error),
              "image traversal accepted");

    bool allowed = false;
    CHECK_MSG(root.access("/system/hello.txt", 10001, 10001, 4, &allowed, &error), error.c_str());
    CHECK_MSG(allowed, "image read access denied");
    CHECK_MSG(root.access("/system/hello.txt", 10001, 10001, 2, &allowed, &error), error.c_str());
    CHECK_MSG(!allowed, "image write access must be denied");
}

PS5DROID_TEST(apk_archive_entries_and_extraction) {
    std::string error;
    auto apk = ApkArchive::open(fixture("sample.apk"), &error);
    CHECK_MSG(apk != nullptr, error.c_str());
    CHECK_MSG(apk->entries().size() == 6, "APK entry count mismatch");
    CHECK_MSG(apk->has_entry("AndroidManifest.xml"), "manifest entry missing");
    CHECK_MSG(apk->has_entry("lib/arm64-v8a/libdemo.so"), "arm64 library entry missing");

    std::vector<uint8_t> manifest;
    CHECK_MSG(apk->read_entry("AndroidManifest.xml", &manifest, 1u << 20, &error), error.c_str());
    CHECK_MSG(manifest.size() > 8 && manifest[0] == 0x03 && manifest[1] == 0x00,
              "manifest AXML header mismatch");

    std::vector<uint8_t> lib;
    CHECK_MSG(apk->read_entry("lib/arm64-v8a/libdemo.so", &lib, 1u << 20, &error), error.c_str());
    CHECK_MSG(std::string(lib.begin(), lib.end()) == "ELF-fake-arm64-native-library",
              "stored native library mismatch");

    std::vector<uint8_t> assets;
    CHECK_MSG(apk->read_entry("assets/data.txt", &assets, 1u << 20, &error), error.c_str());
    CHECK_MSG(std::string(assets.begin(), assets.end()) == "hello assets\n",
              "deflated asset mismatch");

    CHECK_MSG(!apk->read_entry("missing.entry", &assets, 1u << 20, &error),
              "missing entry read succeeded");

    std::string out_dir = unique_dir("apkout");
    remove_tree(out_dir);
    CHECK_MSG(ps5droid::platform::make_dir(out_dir, 0755), "extract root mkdir failed");
    std::vector<std::string> extracted;
    CHECK_MSG(apk->extract_native_libs("arm64-v8a", out_dir, &extracted, &error), error.c_str());
    CHECK_MSG(extracted.size() == 1, "arm64 extraction count mismatch");
    CHECK_MSG(read_text(extracted[0]) == "ELF-fake-arm64-native-library",
              "extracted native library mismatch");
    CHECK_MSG(!apk->extract_native_libs("../bad", out_dir, &extracted, &error),
              "invalid ABI accepted");
    CHECK_MSG(!apk->extract_entry("classes.dex", out_dir + "/../escape.dex", 1u << 20, &error),
              "traversal extraction path accepted");
    remove_tree(out_dir);
}

PS5DROID_TEST(apk_archive_rejects_unsafe_entries) {
    std::string error;
    CHECK_MSG(ApkArchive::open(fixture("traversal.apk"), &error) == nullptr,
              "traversal APK accepted");
    CHECK_MSG(error.find("unsafe ZIP entry") != std::string::npos,
              "unsafe entry diagnostic mismatch");
}

PS5DROID_TEST(app_package_metadata_and_native_extraction) {
    std::string out_dir = unique_dir("pkgout");
    remove_tree(out_dir);
    CHECK_MSG(ps5droid::platform::make_dir(out_dir, 0755), "package extract root mkdir failed");
    AppPackage package = inspect_and_extract_package(fixture("sample.apk"), out_dir, "arm64-v8a");
    CHECK_MSG(package.valid, package.failure_note.c_str());
    CHECK_MSG(package.package_name == "com.example.ps5droid.demo", "package name mismatch");
    CHECK_MSG(package.app_label == "TestApp", "app label mismatch");
    CHECK_MSG(package.min_sdk_version == 26 && package.target_sdk_version == 33, "SDK mismatch");
    CHECK_MSG(package.data_dir == "/data/data/com.example.ps5droid.demo", "data dir mismatch");
    CHECK_MSG(package.native_abis.size() == 2, "native ABI count mismatch");
    CHECK_MSG(package.extracted_native_libs.size() == 1,
              "native library extraction count mismatch");
    CHECK_MSG(read_text(package.extracted_native_libs[0]) == "ELF-fake-arm64-native-library",
              "package native library content mismatch");
    CHECK_MSG(!package.manifest_path.empty() &&
                  ps5droid::platform::file_exists(package.manifest_path),
              "manifest was not extracted");
    std::string archive_error;
    auto archive = ApkArchive::open(fixture("sample.apk"), &archive_error);
    CHECK_MSG(archive != nullptr, archive_error.c_str());
    std::vector<uint8_t> manifest;
    CHECK_MSG(archive->read_entry("AndroidManifest.xml", &manifest, 1u << 20, &archive_error),
              archive_error.c_str());
    std::string extracted_manifest = read_text(package.manifest_path);
    CHECK_MSG(extracted_manifest.size() == manifest.size() &&
                  std::memcmp(extracted_manifest.data(), manifest.data(), manifest.size()) == 0,
              "extracted manifest mismatch");
    bool have_permission = false;
    for (const auto& permission : package.permissions) {
        if (permission == "android.permission.INTERNET")
            have_permission = true;
    }
    CHECK_MSG(have_permission, "permission metadata missing");
    remove_tree(out_dir);
}
