// PS5Droid - Android Activity execution on the DEX runtime.
//
// Orchestrates one APK: binary manifest -> Activity selection -> resources ->
// DEX class pool -> lifecycle (onCreate/onStart/onResume, click dispatch,
// onSaveInstanceState/onPause/onStop/onDestroy). The framework model lives in
// android/framework.cpp and the bytecode engine in android/dex_runtime.cpp;
// this file only wires them together and reports failures.
#include "android/activity_host.h"

#include <algorithm>
#include <cstring>

#include "android/apk_archive.h"
#include "android/dex_runtime.h"
#include "android/framework.h"
#include "android/image_manager.h"
#include "android/res_table.h"

namespace ps5droid {
namespace android {
namespace {

constexpr size_t kDexLimit = 8 * 1024 * 1024;
constexpr size_t kMaxDexFiles = 8;
constexpr size_t kResourceLimit = 16 * 1024 * 1024;
constexpr unsigned kMaxClickRounds = 64;

ActivityResult error_result(const std::string& message) {
    ActivityResult result;
    result.error = message;
    return result;
}

// FrameworkResources over an APK archive and its resource table.
class ApkResources : public FrameworkResources {
  public:
    ApkResources(const ApkArchive& archive, const ResourceTable& table)
        : archive_(archive), table_(table) {}

    bool string(uint32_t id, std::string* out) const override {
        return table_.resolve_string(id, out, nullptr);
    }
    bool file(uint32_t id, std::string* path, std::vector<uint8_t>* data) const override {
        std::string entry;
        if (!table_.resolve_string(id, &entry, nullptr))
            return false;
        if (path)
            *path = entry;
        if (data == nullptr)
            return true;
        return archive_.read_entry(entry, data, kResourceLimit, nullptr);
    }

  private:
    const ApkArchive& archive_;
    const ResourceTable& table_;
};

struct NullResources : FrameworkResources {
    bool string(uint32_t, std::string*) const override { return false; }
    bool file(uint32_t, std::string*, std::vector<uint8_t>*) const override { return false; }
};

// Resolves a manifest activity name against the package.
std::string qualify(const std::string& package, std::string name) {
    if (name.empty())
        return name;
    if (name.front() == '.')
        return package + name;
    if (name.find('.') == std::string::npos)
        return package + "." + name;
    return name;
}

std::string descriptor_of(const std::string& name) {
    std::string owner = "L" + name + ";";
    std::replace(owner.begin(), owner.end(), '.', '/');
    return owner;
}

struct ManifestSelection {
    std::string package_name;
    std::string activity_name;
    std::string error;
};

// Chooses the Activity to run: the first launcher Activity, otherwise the only
// declared Activity.
ManifestSelection select_activity(const AxmlDocument& manifest) {
    ManifestSelection out;
    std::vector<std::pair<std::string, bool>> activities; // qualified name, launcher
    for (const auto& element : manifest.elements) {
        if (element.name == "manifest") {
            if (const AxmlAttribute* attr = element.attribute("package"))
                out.package_name = attr->text;
            continue;
        }
        if (element.name != "activity" && element.name != "activity-alias")
            continue;
        const AxmlAttribute* name = element.attribute("name");
        if (name == nullptr || name->text.empty())
            continue;
        bool launcher = false;
        for (int child : element.children) {
            const AxmlElement& inner = manifest.elements[static_cast<size_t>(child)];
            if (inner.name != "intent-filter")
                continue;
            bool main_action = false, launcher_category = false;
            for (int leaf : inner.children) {
                const AxmlElement& entry = manifest.elements[static_cast<size_t>(leaf)];
                const AxmlAttribute* value = entry.attribute("name");
                if (value == nullptr)
                    continue;
                if (entry.name == "action" && value->text == "android.intent.action.MAIN")
                    main_action = true;
                if (entry.name == "category" &&
                    value->text == "android.intent.category.LAUNCHER")
                    launcher_category = true;
            }
            launcher |= main_action && launcher_category;
        }
        activities.emplace_back(qualify(out.package_name, name->text), launcher);
    }
    if (out.package_name.empty()) {
        out.error = "AndroidManifest.xml has no package name";
        return out;
    }
    for (const auto& entry : activities) {
        if (entry.second) {
            out.activity_name = entry.first;
            break;
        }
    }
    if (out.activity_name.empty() && activities.size() == 1)
        out.activity_name = activities.front().first;
    if (out.activity_name.empty())
        out.error = activities.empty() ? "AndroidManifest.xml declares no Activity"
                                       : "AndroidManifest.xml has no single launcher Activity";
    return out;
}

// Runs one lifecycle callback. Missing callbacks are skipped; a failing
// callback aborts the session with its diagnostic.
bool call_lifecycle(dex::Vm& vm, const std::string& owner, const std::string& name,
                    const std::string& signature, dex::ObjectRef activity,
                    const std::vector<dex::Value>& args, ActivityResult* result,
                    std::string* error) {
    if (!vm.has_method(owner, name, signature))
        return true;
    result->trace.push_back(name);
    dex::Value ignored;
    std::string failure;
    if (!vm.invoke(owner, name, signature, dex::Value::of_object(activity), args, &ignored,
                   &failure)) {
        *error = failure;
        return false;
    }
    return true;
}

ActivityResult run_interpreted(dex::ClassPool& pool, const std::string& class_name,
                               const std::string& package_name,
                               const FrameworkResources* resources, const ActivityInput& input) {
    const std::string owner = descriptor_of(class_name);
    if (pool.find_class(owner) == nullptr)
        return error_result("Activity class " + owner + " is not in the DEX files");

    ActivityResult result;
    result.activity = class_name;
    AndroidFramework framework(package_name, resources);
    dex::Vm vm(pool, &framework);
    dex::ObjectRef activity = vm.new_object(owner);
    framework.set_activity(activity);

    std::string error;
    dex::Value ignored;
    if (!vm.invoke(owner, "<init>", "()V", dex::Value::of_object(activity), {}, &ignored, &error))
        return error_result(error);
    result.trace.push_back("<init>");

    // onCreate(savedState) -> onStart -> onRestoreInstanceState -> onResume
    dex::ObjectRef bundle = framework.create_bundle(vm, {});
    if (!call_lifecycle(vm, owner, "onCreate", "(Landroid/os/Bundle;)V", activity,
                        {dex::Value::of_object(bundle)}, &result, &error))
        return error_result(error);
    if (!call_lifecycle(vm, owner, "onStart", "()V", activity, {}, &result, &error))
        return error_result(error);
    if (!call_lifecycle(vm, owner, "onRestoreInstanceState", "(Landroid/os/Bundle;)V", activity,
                        {dex::Value::of_object(bundle)}, &result, &error))
        return error_result(error);
    if (!call_lifecycle(vm, owner, "onResume", "()V", activity, {}, &result, &error))
        return error_result(error);

    // Interaction loop: present, ask the host for a button, dispatch onClick.
    for (unsigned round = 0; round < kMaxClickRounds; ++round) {
        AndroidFramework::Presentation presentation = framework.present();
        presentation.result.activity = class_name;
        unsigned choice = input ? input(presentation.result) : 0;
        if (choice == 0)
            break;
        if (choice > presentation.action_views.size())
            return error_result("button number is not available");
        int view_index = presentation.action_views[choice - 1];
        const ViewNode& view = framework.views()[static_cast<size_t>(view_index)];
        if (view.listener == dex::kNoObject)
            return error_result("the selected button has no click listener");
        result.trace.push_back("onClick");
        std::string click_error;
        if (!vm.invoke_method(dex::Value::of_object(view.listener), "onClick",
                              "(Landroid/view/View;)V", {dex::Value::of_object(view.object)},
                              nullptr, &click_error))
            return error_result(click_error);
        if (framework.finished())
            break;
    }

    // Teardown: onSaveInstanceState(outState) -> onPause -> onStop -> onDestroy
    if (vm.has_method(owner, "onSaveInstanceState", "(Landroid/os/Bundle;)V")) {
        dex::ObjectRef state = framework.create_bundle(vm, {});
        if (!call_lifecycle(vm, owner, "onSaveInstanceState", "(Landroid/os/Bundle;)V", activity,
                            {dex::Value::of_object(state)}, &result, &error))
            return error_result(error);
        framework.capture_saved_state(state);
    }
    if (!call_lifecycle(vm, owner, "onPause", "()V", activity, {}, &result, &error))
        return error_result(error);
    if (!call_lifecycle(vm, owner, "onStop", "()V", activity, {}, &result, &error))
        return error_result(error);
    if (!call_lifecycle(vm, owner, "onDestroy", "()V", activity, {}, &result, &error))
        return error_result(error);

    AndroidFramework::Presentation final_state = framework.present();
    result.title = final_state.result.title;
    result.text = final_state.result.text;
    result.widgets = final_state.result.widgets;
    result.vertical = final_state.result.vertical;
    result.log = framework.log_lines();
    result.toasts = framework.toasts();
    for (const auto& entry : framework.saved_state())
        result.saved_state.emplace_back(entry.first, entry.second);
    return result;
}

} // namespace

ActivityResult run_activity_bundle(const ActivityBundle& bundle, const ActivityInput& input) {
    if (bundle.manifest.empty())
        return error_result("APK has no AndroidManifest.xml");
    if (bundle.dex_files.empty())
        return error_result("APK has no classes.dex");
    if (bundle.dex_files.size() > kMaxDexFiles)
        return error_result("too many DEX files (limit " + std::to_string(kMaxDexFiles) + ")");

    AxmlDocument manifest = parse_axml_tree(bundle.manifest.data(), bundle.manifest.size());
    if (!manifest.ok())
        return error_result("AndroidManifest.xml: " + manifest.error);
    ManifestSelection selection = select_activity(manifest);
    if (!selection.error.empty())
        return error_result(selection.error);

    dex::ClassPool pool;
    for (const auto& bytes : bundle.dex_files) {
        std::string dex_error;
        if (!pool.add_dex(bytes, &dex_error))
            return error_result("DEX: " + dex_error);
    }
    // Without an APK archive the framework cannot resolve file resources; the
    // interpreter still runs and reports unresolved resource calls.
    NullResources resources;
    return run_interpreted(pool, selection.activity_name, selection.package_name, &resources,
                           input);
}

ActivityResult run_activity_data(const std::vector<uint8_t>& xml, const std::vector<uint8_t>& dex,
                                 const ActivityInput& input) {
    ActivityBundle bundle;
    bundle.manifest = xml;
    bundle.dex_files.push_back(dex);
    return run_activity_bundle(bundle, input);
}

ActivityResult interpret_activity(const std::vector<uint8_t>& dex, const std::string& class_name,
                                  const ActivityInput& input) {
    dex::ClassPool pool;
    std::string error;
    if (!pool.add_dex(dex, &error))
        return error_result(error);
    NullResources resources;
    std::string package = "host.test";
    const std::string owner = descriptor_of(class_name);
    size_t slash = owner.find_last_of('/');
    if (slash != std::string::npos && slash > 1) {
        package = owner.substr(1, slash - 1);
        std::replace(package.begin(), package.end(), '/', '.');
    }
    return run_interpreted(pool, class_name, package, &resources, input);
}

ActivityResult run_activity(const std::string& path, const ActivityInput& input) {
    std::string error;
    auto archive = ApkArchive::open(path, &error);
    if (!archive)
        return error_result(error);
    ActivityBundle bundle;
    if (!archive->read_entry("AndroidManifest.xml", &bundle.manifest, 256 * 1024, &error))
        return error_result(error);
    // classes.dex, then classes2.dex .. classesN.dex.
    for (size_t index = 1; index <= kMaxDexFiles; ++index) {
        std::string name = index == 1 ? "classes.dex" : "classes" + std::to_string(index) + ".dex";
        if (!archive->has_entry(name))
            break;
        std::vector<uint8_t> bytes;
        if (!archive->read_entry(name, &bytes, kDexLimit, &error))
            return error_result(name + ": " + error);
        bundle.dex_files.push_back(std::move(bytes));
    }
    if (bundle.dex_files.empty())
        return error_result("APK has no classes.dex");
    if (archive->has_entry("resources.arsc") &&
        !archive->read_entry("resources.arsc", &bundle.resources, kResourceLimit, &error))
        return error_result("resources.arsc: " + error);

    AxmlDocument manifest = parse_axml_tree(bundle.manifest.data(), bundle.manifest.size());
    if (!manifest.ok())
        return error_result("AndroidManifest.xml: " + manifest.error);
    ManifestSelection selection = select_activity(manifest);
    if (!selection.error.empty())
        return error_result(selection.error);

    dex::ClassPool pool;
    for (const auto& bytes : bundle.dex_files) {
        if (!pool.add_dex(bytes, &error))
            return error_result("DEX: " + error);
    }
    ResourceTable table;
    if (!bundle.resources.empty() && !table.parse(bundle.resources, &error))
        return error_result("resources.arsc: " + error);
    ApkResources resources(*archive, table);
    return run_interpreted(pool, selection.activity_name, selection.package_name, &resources,
                           input);
}

} // namespace android
} // namespace ps5droid
