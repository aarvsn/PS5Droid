// PS5Droid - Android framework model for the DEX interpreter.
//
// Implements the framework behaviour that the interpreter can actually
// exercise: views and containers, click dispatch, layout inflation, Activity
// lifecycle helpers, Bundle, Intent, resources, logging and toasts. Calls
// outside this set fail with a diagnostic instead of pretending to work.
// See docs/dex-runtime.md for the exact supported API list.
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "android/activity_host.h"
#include "android/dex_runtime.h"
#include "android/res_table.h"

namespace ps5droid {
namespace android {

// Resource access the framework needs. Implemented over an APK archive plus a
// parsed ResourceTable; the framework never reads files itself.
class FrameworkResources {
  public:
    virtual ~FrameworkResources() = default;
    // Resolves a string resource identifier.
    virtual bool string(uint32_t id, std::string* out) const = 0;
    // Resolves a file resource identifier to its APK path and contents.
    virtual bool file(uint32_t id, std::string* path, std::vector<uint8_t>* data) const = 0;
};

struct ViewNode {
    uint32_t id = 0; // android:id resource id (0 = none)
    std::string type;
    std::string text;
    int visibility = 0; // 0 visible, 4 invisible, 8 gone
    bool enabled = true;
    bool clickable = false;
    bool is_container = false;
    bool vertical = true; // LinearLayout orientation
    int width = -2;       // WRAP_CONTENT
    int height = -2;
    dex::ObjectRef object = dex::kNoObject;
    dex::ObjectRef listener = dex::kNoObject;
    int parent = -1;
    std::vector<int> children;
};

class AndroidFramework : public dex::HostBridge {
  public:
    AndroidFramework(std::string package_name, const FrameworkResources* resources);

    // HostBridge
    bool call(dex::HostApi& api, const std::string& owner, const std::string& name,
              const std::string& signature, const dex::Value& receiver,
              const std::vector<dex::Value>& args, dex::Value* result,
              std::string* error) override;
    const std::string* framework_superclass(const std::string& cls) const override;
    bool is_framework_class(const std::string& cls) const override;
    bool static_field(dex::HostApi& api, const std::string& cls, const std::string& name,
                      dex::Value* out) override;
    bool set_static_field(dex::HostApi& api, const std::string& cls, const std::string& name,
                          const dex::Value& value) override;

    // Activity model.
    void set_activity(dex::ObjectRef activity) { activity_ = activity; }
    dex::ObjectRef activity() const { return activity_; }
    dex::ObjectRef create_intent(dex::HostApi& api);
    dex::ObjectRef create_bundle(dex::HostApi& api,
                                 const std::map<std::string, std::string>& state);
    void capture_saved_state(dex::ObjectRef bundle);

    struct Presentation {
        ActivityResult result;
        std::vector<int> action_views; // one view index per action number
    };
    Presentation present() const;

    bool finished() const { return finished_; }
    void finish() { finished_ = true; }
    const std::vector<std::string>& log_lines() const { return log_; }
    const std::vector<std::string>& toasts() const { return toasts_; }
    const std::vector<std::string>& trace() const { return trace_; }
    const std::vector<std::string>& diagnostics() const { return diagnostics_; }
    const std::map<std::string, std::string>& saved_state() const { return saved_state_; }
    const std::vector<ViewNode>& views() const { return views_; }
    int root_view() const { return root_; }
    const std::string& package_name() const { return package_name_; }
    void record(const std::string& line) { trace_.push_back(line); }

  private:
    struct IntentData {
        std::string action;
        std::vector<std::string> categories;
        std::map<std::string, dex::Value> extras;
    };

    int view_of(const dex::Value& receiver) const;
    int create_view(dex::ObjectRef object, const std::string& type);
    bool inflate_layout(dex::HostApi& api, uint32_t layout_id, std::string* error);
    int inflate_element(dex::HostApi& api, const AxmlDocument& doc, int element,
                        std::string* error);
    void note_ignored(const std::string& attribute);
    bool container_type(const std::string& type) const;
    int find_view_by_id(int from, uint32_t id) const;

    std::string package_name_;
    const FrameworkResources* resources_ = nullptr;
    std::vector<ViewNode> views_;
    std::map<dex::ObjectRef, int> object_views_;
    std::map<dex::ObjectRef, std::pair<int, int>> layout_params_;
    std::map<dex::ObjectRef, dex::Value> tags_;
    std::map<dex::ObjectRef, std::map<std::string, dex::Value>> bundles_;
    std::map<dex::ObjectRef, IntentData> intents_;
    std::map<dex::ObjectRef, std::string> builders_;
    std::map<dex::ObjectRef, std::string> pending_toasts_;
    std::map<std::string, std::string> saved_state_;
    std::vector<std::string> log_;
    std::vector<std::string> toasts_;
    std::vector<std::string> trace_;
    std::vector<std::string> diagnostics_;
    std::vector<std::string> ignored_attributes_;
    std::string title_;
    dex::ObjectRef activity_ = dex::kNoObject;
    int root_ = -1;
    bool finished_ = false;
};

} // namespace android
} // namespace ps5droid
