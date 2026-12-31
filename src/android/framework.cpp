// PS5Droid - Android framework model (implementation).
#include "android/framework.h"

#include <algorithm>
#include <chrono>
#include <cstdio>

namespace ps5droid {
namespace android {

namespace {

constexpr const char* kView = "Landroid/view/View;";
constexpr const char* kViewGroup = "Landroid/view/ViewGroup;";
constexpr const char* kTextView = "Landroid/widget/TextView;";
constexpr const char* kButton = "Landroid/widget/Button;";
constexpr const char* kEditText = "Landroid/widget/EditText;";
constexpr const char* kLinearLayout = "Landroid/widget/LinearLayout;";
constexpr const char* kFrameLayout = "Landroid/widget/FrameLayout;";
constexpr const char* kScrollView = "Landroid/widget/ScrollView;";
constexpr const char* kActivity = "Landroid/app/Activity;";
constexpr const char* kContext = "Landroid/content/Context;";
constexpr const char* kBundle = "Landroid/os/Bundle;";
constexpr const char* kIntent = "Landroid/content/Intent;";
constexpr const char* kString = "Ljava/lang/String;";
constexpr const char* kStringBuilder = "Ljava/lang/StringBuilder;";
constexpr const char* kObject = "Ljava/lang/Object;";

struct ClassLink {
    const char* name;
    const char* parent;
};

// Framework class hierarchy used for assignability, catch matching and
// virtual dispatch. Unlisted classes are unknown to the runtime.
const ClassLink kHierarchy[] = {
    {kActivity, "Landroid/view/ContextThemeWrapper;"},
    {"Landroid/view/ContextThemeWrapper;", "Landroid/content/ContextWrapper;"},
    {"Landroid/content/ContextWrapper;", kContext},
    {kContext, kObject},
    {kTextView, kView},
    {kButton, kTextView},
    {kEditText, kTextView},
    {"Landroid/widget/ImageButton;", kButton},
    {kLinearLayout, kViewGroup},
    {kFrameLayout, kViewGroup},
    {kScrollView, kFrameLayout},
    {kViewGroup, kView},
    {kView, kObject},
    {"Landroid/widget/ViewGroup$LayoutParams;", kObject},
    {"Landroid/widget/LinearLayout$LayoutParams;", "Landroid/widget/ViewGroup$LayoutParams;"},
    {"Landroid/widget/FrameLayout$LayoutParams;", "Landroid/widget/ViewGroup$LayoutParams;"},
    {kString, kObject},
    {kStringBuilder, kObject},
    {"Ljava/lang/Integer;", "Ljava/lang/Number;"},
    {"Ljava/lang/Number;", kObject},
    {"Ljava/lang/Boolean;", kObject},
    {kBundle, kObject},
    {kIntent, kObject},
    {"Landroid/util/Log;", kObject},
    {"Landroid/widget/Toast;", kObject},
    {"Landroid/content/Context;", kObject},
    {"Landroid/view/View$OnClickListener;", kObject},
    {"Landroid/view/View$OnLongClickListener;", kObject},
    {"Ljava/lang/Throwable;", kObject},
    {"Ljava/lang/Exception;", "Ljava/lang/Throwable;"},
    {"Ljava/lang/RuntimeException;", "Ljava/lang/Exception;"},
    {"Ljava/lang/ArithmeticException;", "Ljava/lang/RuntimeException;"},
    {"Ljava/lang/NullPointerException;", "Ljava/lang/RuntimeException;"},
    {"Ljava/lang/ClassCastException;", "Ljava/lang/RuntimeException;"},
    {"Ljava/lang/IllegalArgumentException;", "Ljava/lang/RuntimeException;"},
    {"Ljava/lang/IllegalStateException;", "Ljava/lang/RuntimeException;"},
    {"Ljava/lang/IndexOutOfBoundsException;", "Ljava/lang/RuntimeException;"},
    {"Ljava/lang/ArrayIndexOutOfBoundsException;", "Ljava/lang/IndexOutOfBoundsException;"},
    {"Ljava/lang/NegativeArraySizeException;", "Ljava/lang/RuntimeException;"},
    {"Ljava/lang/UnsupportedOperationException;", "Ljava/lang/RuntimeException;"},
};

const char* parent_of(const std::string& cls) {
    for (const auto& link : kHierarchy)
        if (cls == link.name)
            return link.parent;
    return nullptr;
}

} // namespace

AndroidFramework::AndroidFramework(std::string package_name, const FrameworkResources* resources)
    : package_name_(std::move(package_name)), resources_(resources) {}

const std::string* AndroidFramework::framework_superclass(const std::string& cls) const {
    const char* parent = parent_of(cls);
    if (parent == nullptr)
        return nullptr;
    static std::string value;
    value = parent;
    return &value;
}

bool AndroidFramework::is_framework_class(const std::string& cls) const {
    return parent_of(cls) != nullptr || cls == kObject || cls == "Ljava/lang/Throwable;";
}

bool AndroidFramework::container_type(const std::string& type) const {
    return type == kLinearLayout || type == kFrameLayout || type == kScrollView ||
           type == kViewGroup;
}

int AndroidFramework::view_of(const dex::Value& receiver) const {
    if (receiver.type != dex::ValueType::kObject)
        return -1;
    auto it = object_views_.find(receiver.ref);
    return it == object_views_.end() ? -1 : it->second;
}

int AndroidFramework::create_view(dex::ObjectRef object, const std::string& type) {
    ViewNode node;
    node.object = object;
    node.type = type;
    node.is_container = container_type(type);
    node.clickable = type == kButton || type == "Landroid/widget/ImageButton;";
    if (type == kScrollView)
        node.vertical = true;
    int index = static_cast<int>(views_.size());
    views_.push_back(node);
    object_views_[object] = index;
    return index;
}

void AndroidFramework::note_ignored(const std::string& attribute) {
    if (ignored_attributes_.size() >= 64)
        return;
    for (const auto& existing : ignored_attributes_)
        if (existing == attribute)
            return;
    ignored_attributes_.push_back(attribute);
    diagnostics_.push_back("layout attribute ignored (not modelled): " + attribute);
}

int AndroidFramework::find_view_by_id(int from, uint32_t id) const {
    if (from < 0 || static_cast<size_t>(from) >= views_.size())
        return -1;
    const ViewNode& node = views_[static_cast<size_t>(from)];
    if (id != 0 && node.id == id)
        return from;
    for (int child : node.children) {
        int found = find_view_by_id(child, id);
        if (found >= 0)
            return found;
    }
    return -1;
}

// ---------------------------------------------------------------------------
// Layout inflation
// ---------------------------------------------------------------------------

int AndroidFramework::inflate_element(dex::HostApi& api, const AxmlDocument& doc, int element,
                                      std::string* error) {
    const AxmlElement& node = doc.elements[static_cast<size_t>(element)];
    std::string type = "Landroid/widget/" + node.name + ";";
    bool container = node.name == "LinearLayout" || node.name == "FrameLayout" ||
                     node.name == "ScrollView" || node.name == "ViewGroup";
    bool leaf = node.name == "TextView" || node.name == "Button" || node.name == "EditText" ||
                node.name == "View" || node.name == "ImageButton";
    if (!container && !leaf) {
        if (error)
            *error = "unsupported layout element <" + node.name + ">";
        return -1;
    }
    if (node.name == "View")
        type = kView;
    else if (node.name == "ViewGroup")
        type = kViewGroup;
    dex::ObjectRef object = api.new_object(type);
    int index = create_view(object, type);
    ViewNode& view = views_[static_cast<size_t>(index)];

    for (const auto& attribute : node.attributes) {
        const std::string& attr = attribute.name;
        if (attr == "id") {
            if (attribute.is_int())
                view.id = attribute.data;
        } else if (attr == "text") {
            if (attribute.is_reference()) {
                std::string text;
                if (resources_ != nullptr && resources_->string(attribute.data, &text))
                    view.text = text;
                else
                    diagnostics_.push_back("unresolved string resource in layout");
            } else {
                view.text = attribute.text;
            }
        } else if (attr == "orientation") {
            if (attribute.is_int())
                view.vertical = attribute.data == 1;
        } else if (attr == "layout_width") {
            if (attribute.is_int())
                view.width = static_cast<int>(attribute.data);
        } else if (attr == "layout_height") {
            if (attribute.is_int())
                view.height = static_cast<int>(attribute.data);
        } else if (attr == "visibility") {
            if (attribute.is_int())
                view.visibility = static_cast<int>(attribute.data);
        } else if (attr == "clickable") {
            if (attribute.is_int() || attribute.type == 0x12)
                view.clickable = attribute.data != 0;
        } else if (attr == "enabled") {
            if (attribute.is_int() || attribute.type == 0x12)
                view.enabled = attribute.data != 0;
        } else {
            note_ignored(attr);
        }
    }
    for (int child : node.children) {
        int child_index = inflate_element(api, doc, child, error);
        if (child_index < 0)
            return -1;
        ViewNode& child_node = views_[static_cast<size_t>(child_index)];
        if (child_node.parent >= 0) {
            if (error)
                *error = "layout child already has a parent";
            return -1;
        }
        child_node.parent = index;
        view.children.push_back(child_index);
    }
    return index;
}

bool AndroidFramework::inflate_layout(dex::HostApi& api, uint32_t layout_id, std::string* error) {
    if (resources_ == nullptr) {
        if (error)
            *error = "setContentView(int) needs a resource table";
        return false;
    }
    std::string path;
    std::vector<uint8_t> bytes;
    if (!resources_->file(layout_id, &path, &bytes)) {
        if (error)
            *error = "cannot resolve layout resource";
        return false;
    }
    AxmlDocument doc = parse_axml_tree(bytes.data(), bytes.size());
    if (!doc.ok()) {
        if (error)
            *error = "layout " + path + " is not readable: " + doc.error;
        return false;
    }
    size_t before = views_.size();
    int root = inflate_element(api, doc, doc.root, error);
    if (root < 0) {
        views_.resize(before); // roll back partial inflation
        return false;
    }
    if (views_[static_cast<size_t>(root)].parent >= 0) {
        views_.resize(before);
        if (error)
            *error = "layout root has a parent";
        return false;
    }
    root_ = root;
    return true;
}

// ---------------------------------------------------------------------------
// Presentation
// ---------------------------------------------------------------------------

AndroidFramework::Presentation AndroidFramework::present() const {
    Presentation out;
    out.result.title = title_;
    if (root_ < 0 || static_cast<size_t>(root_) >= views_.size()) {
        out.result.text.clear();
        return out;
    }
    const ViewNode& root = views_[static_cast<size_t>(root_)];
    out.result.vertical = root.is_container ? root.vertical : true;
    std::vector<std::pair<int, int>> leaves; // view index, depth
    struct Walk {
        const std::vector<ViewNode>& views;
        std::vector<std::pair<int, int>>& out;
        void operator()(int index, int depth) const {
            if (index < 0 || static_cast<size_t>(index) >= views.size())
                return;
            const ViewNode& node = views[static_cast<size_t>(index)];
            if (node.visibility == 8)
                return;
            if (node.children.empty()) {
                out.emplace_back(index, depth);
                return;
            }
            for (int child : node.children)
                (*this)(child, depth + 1);
        }
    } walk{views_, leaves};
    walk(root_, 0);
    bool first = true;
    for (const auto& entry : leaves) {
        const ViewNode& node = views_[static_cast<size_t>(entry.first)];
        if (node.visibility == 4)
            continue;
        std::string text(static_cast<size_t>(entry.second) * 2, ' ');
        text += node.text;
        if (!first)
            out.result.text += out.result.vertical ? "\n" : " ";
        out.result.text += text;
        ActivityWidget widget;
        widget.text = node.text; // raw text; result.text carries the indentation
        widget.button = node.type == kButton || node.type == "Landroid/widget/ImageButton;";
        if (node.listener != dex::kNoObject && node.enabled && node.clickable) {
            out.action_views.push_back(entry.first);
            widget.action = static_cast<unsigned>(out.action_views.size());
        }
        out.result.widgets.push_back(std::move(widget));
        first = false;
    }
    return out;
}

// ---------------------------------------------------------------------------
// Bundles and intents
// ---------------------------------------------------------------------------

dex::ObjectRef AndroidFramework::create_intent(dex::HostApi& api) {
    dex::ObjectRef ref = api.new_object(kIntent);
    auto& data = intents_[ref];
    data.action = "android.intent.action.MAIN";
    data.categories.push_back("android.intent.category.LAUNCHER");
    return ref;
}

dex::ObjectRef AndroidFramework::create_bundle(dex::HostApi& api,
                                               const std::map<std::string, std::string>& state) {
    dex::ObjectRef ref = api.new_object(kBundle);
    auto& values = bundles_[ref];
    for (const auto& entry : state)
        values[entry.first] = dex::Value::of_object(api.new_string(entry.second));
    return ref;
}

void AndroidFramework::capture_saved_state(dex::ObjectRef bundle) {
    auto it = bundles_.find(bundle);
    if (it == bundles_.end())
        return;
    saved_state_.clear();
    for (const auto& entry : it->second) {
        const dex::Value& value = entry.second;
        if (value.type == dex::ValueType::kInt)
            saved_state_[entry.first] = std::to_string(value.as_int());
        else if (value.type == dex::ValueType::kObject)
            saved_state_[entry.first] = "object";
        else if (value.type == dex::ValueType::kNull)
            saved_state_[entry.first] = "null";
    }
}

// ---------------------------------------------------------------------------
// Framework static fields
// ---------------------------------------------------------------------------

bool AndroidFramework::static_field(dex::HostApi& api, const std::string& cls,
                                    const std::string& name, dex::Value* out) {
    if (out == nullptr)
        return false;
    auto integer = [&](int32_t value) {
        *out = dex::Value::of_int(value);
        return true;
    };
    auto text = [&](const char* value) {
        *out = dex::Value::of_object(api.new_string(value));
        return true;
    };
    if (cls == kView) {
        if (name == "VISIBLE")
            return integer(0);
        if (name == "INVISIBLE")
            return integer(4);
        if (name == "GONE")
            return integer(8);
        if (name == "NO_ID")
            return integer(-1);
        return false;
    }
    if (cls == kLinearLayout) {
        if (name == "HORIZONTAL")
            return integer(0);
        if (name == "VERTICAL")
            return integer(1);
        return false;
    }
    if (cls == "Landroid/widget/ViewGroup$LayoutParams;" ||
        cls == "Landroid/widget/LinearLayout$LayoutParams;" ||
        cls == "Landroid/widget/FrameLayout$LayoutParams;") {
        if (name == "MATCH_PARENT" || name == "FILL_PARENT")
            return integer(-1);
        if (name == "WRAP_CONTENT")
            return integer(-2);
        return false;
    }
    if (cls == "Landroid/widget/Toast;") {
        if (name == "LENGTH_SHORT")
            return integer(0);
        if (name == "LENGTH_LONG")
            return integer(1);
        return false;
    }
    if (cls == kIntent) {
        if (name == "ACTION_MAIN")
            return text("android.intent.action.MAIN");
        if (name == "ACTION_VIEW")
            return text("android.intent.action.VIEW");
        if (name == "ACTION_SEND")
            return text("android.intent.action.SEND");
        if (name == "CATEGORY_LAUNCHER")
            return text("android.intent.category.LAUNCHER");
        if (name == "CATEGORY_DEFAULT")
            return text("android.intent.category.DEFAULT");
        if (name == "FLAG_ACTIVITY_NEW_TASK")
            return integer(0x10000000);
        return false;
    }
    return false;
}

bool AndroidFramework::set_static_field(dex::HostApi&, const std::string&, const std::string&,
                                        const dex::Value&) {
    return false; // framework constants are read-only
}

// ---------------------------------------------------------------------------
// Native dispatch
// ---------------------------------------------------------------------------

bool AndroidFramework::call(dex::HostApi& api, const std::string& owner, const std::string& name,
                            const std::string& signature, const dex::Value& receiver,
                            const std::vector<dex::Value>& args, dex::Value* result,
                            std::string* error) {
    using dex::ObjectRef;
    using dex::Value;
    using dex::ValueType;

    auto fail = [&](const std::string& message) -> bool {
        if (error)
            *error = message;
        return false;
    };
    auto is = [&](const char* n, const char* s) { return name == n && signature == s; };
    auto arg_int = [&](size_t index, int32_t* out) -> bool {
        if (index >= args.size() || args[index].type != ValueType::kInt)
            return false;
        *out = args[index].as_int();
        return true;
    };
    auto arg_string = [&](size_t index, std::string* out) -> bool {
        if (index >= args.size())
            return false;
        if (args[index].type == ValueType::kNull) {
            out->clear();
            return true;
        }
        if (args[index].type != ValueType::kObject || !api.is_string(args[index].ref))
            return false;
        *out = api.string_value(args[index].ref);
        return true;
    };
    auto arg_object = [&](size_t index) -> ObjectRef {
        if (index >= args.size() || args[index].type != ValueType::kObject)
            return dex::kNoObject;
        return args[index].ref;
    };
    auto ret_int = [&](int32_t value) {
        if (result)
            *result = Value::of_int(value);
        return true;
    };
    auto ret_string = [&](const std::string& value) {
        if (result)
            *result = Value::of_object(api.new_string(value));
        return true;
    };
    auto ret_object = [&](ObjectRef ref) {
        if (result)
            *result = ref == dex::kNoObject ? Value::null() : Value::of_object(ref);
        return true;
    };
    auto ret_void = [&]() {
        if (result)
            *result = Value();
        return true;
    };
    if (result)
        *result = Value();

    // ---- statics -----------------------------------------------------------
    if (receiver.type != ValueType::kObject) {
        if (owner == "Landroid/util/Log;" && (is("d", "(Ljava/lang/String;Ljava/lang/String;)I") ||
                                              is("i", "(Ljava/lang/String;Ljava/lang/String;)I") ||
                                              is("w", "(Ljava/lang/String;Ljava/lang/String;)I") ||
                                              is("e", "(Ljava/lang/String;Ljava/lang/String;)I") ||
                                              is("v", "(Ljava/lang/String;Ljava/lang/String;)I"))) {
            std::string tag, message;
            if (!arg_string(0, &tag) || !arg_string(1, &message))
                return fail("Log." + name + " expects two strings");
            std::string line = (name == "e"   ? "E/"
                                : name == "w" ? "W/"
                                              : "I/") +
                               tag + ": " + message;
            log_.push_back(line);
            return ret_int(static_cast<int32_t>(line.size()));
        }
        if (owner == "Ljava/lang/Integer;") {
            if (is("toString", "(I)Ljava/lang/String;")) {
                int32_t value = 0;
                if (!arg_int(0, &value))
                    return fail("Integer.toString expects an int");
                return ret_string(std::to_string(value));
            }
            if (is("parseInt", "(Ljava/lang/String;)I")) {
                std::string text;
                if (!arg_string(0, &text))
                    return fail("Integer.parseInt expects a string");
                size_t used = 0;
                int value = 0;
                try {
                    value = std::stoi(text, &used, 10);
                } catch (const std::exception&) {
                    api.raise_exception("Ljava/lang/NumberFormatException;",
                                        "invalid integer: " + text);
                    return true;
                }
                if (used != text.size()) {
                    api.raise_exception("Ljava/lang/NumberFormatException;",
                                        "invalid integer: " + text);
                    return true;
                }
                return ret_int(value);
            }
            if (is("valueOf", "(I)Ljava/lang/Integer;"))
                return fail("Integer.valueOf is not supported (boxed types are not modelled)");
        }
        if (owner == kString) {
            if (is("valueOf", "(I)Ljava/lang/String;")) {
                int32_t value = 0;
                if (!arg_int(0, &value))
                    return fail("String.valueOf(int) expects an int");
                return ret_string(std::to_string(value));
            }
            if (is("valueOf", "(Z)Ljava/lang/String;")) {
                int32_t value = 0;
                if (!arg_int(0, &value))
                    return fail("String.valueOf(boolean) expects a boolean");
                return ret_string(value ? "true" : "false");
            }
            if (is("valueOf", "(C)Ljava/lang/String;")) {
                int32_t value = 0;
                if (!arg_int(0, &value))
                    return fail("String.valueOf(char) expects a char");
                return ret_string(std::string(1, static_cast<char>(value & 0xff)));
            }
            if (is("valueOf", "(J)Ljava/lang/String;")) {
                if (args.size() != 1 || args[0].type != ValueType::kWide)
                    return fail("String.valueOf(long) expects a long");
                return ret_string(std::to_string(args[0].as_wide()));
            }
        }
        if (owner == "Ljava/lang/Boolean;" && is("toString", "(Z)Ljava/lang/String;")) {
            int32_t value = 0;
            if (!arg_int(0, &value))
                return fail("Boolean.toString expects a boolean");
            return ret_string(value ? "true" : "false");
        }
        if (owner == "Ljava/lang/System;") {
            if (is("currentTimeMillis", "()J")) {
                if (result)
                    *result = Value::of_wide(static_cast<int64_t>(
                        std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::system_clock::now().time_since_epoch())
                            .count()));
                return true;
            }
            if (is("nanoTime", "()J")) {
                if (result)
                    *result = Value::of_wide(static_cast<int64_t>(
                        std::chrono::duration_cast<std::chrono::nanoseconds>(
                            std::chrono::steady_clock::now().time_since_epoch())
                            .count()));
                return true;
            }
            return fail("System." + name + " is not supported by the host runtime");
        }
        if (owner == "Ljava/lang/Math;") {
            int32_t left = 0, right = 0;
            if (is("abs", "(I)I") && arg_int(0, &left))
                return ret_int(left < 0 ? -left : left);
            if (is("max", "(II)I") && arg_int(0, &left) && arg_int(1, &right))
                return ret_int(left > right ? left : right);
            if (is("min", "(II)I") && arg_int(0, &left) && arg_int(1, &right))
                return ret_int(left < right ? left : right);
            return fail("Math." + name + signature + " is not supported");
        }
        if (owner == "Landroid/widget/Toast;" &&
            is("makeText",
               "(Landroid/content/Context;Ljava/lang/CharSequence;I)Landroid/widget/Toast;")) {
            std::string message;
            if (!arg_string(1, &message))
                return fail("Toast.makeText expects a CharSequence");
            ObjectRef ref = api.new_object("Landroid/widget/Toast;");
            pending_toasts_[ref] = message;
            return ret_object(ref);
        }
        return fail("unsupported framework static call " + owner + "->" + name + signature);
    }

    // ---- instance calls ----------------------------------------------------
    const ObjectRef self = receiver.ref;
    const std::string cls = api.object_class(self);
    auto view = [&]() -> int { return view_of(receiver); };

    if (name == "<init>") {
        if (api.object_is(self, kView)) {
            if (view() >= 0)
                return fail("view constructed twice");
            if (!is("<init>", "(Landroid/content/Context;)V"))
                return fail("unsupported view constructor " + signature);
            create_view(self, cls);
            return ret_void();
        }
        if (api.object_is(self, kStringBuilder)) {
            std::string initial;
            if (args.size() == 1 && !arg_string(0, &initial))
                return fail("StringBuilder constructor expects a string");
            builders_[self] = initial;
            return ret_void();
        }
        if (api.object_is(self, kBundle)) {
            bundles_[self];
            return ret_void();
        }
        if (api.object_is(self, kIntent)) {
            IntentData data;
            if (!(args.size() == 1 && arg_string(0, &data.action)))
                data.action = "android.intent.action.MAIN";
            intents_[self] = std::move(data);
            return ret_void();
        }
        if (owner == kObject)
            return ret_void(); // java.lang.Object.<init>
        if (api.object_is(self, kActivity) || api.object_is(self, kContext))
            return ret_void(); // base Activity/Context constructor
        if (!is_framework_class(cls))
            return fail("no DEX code for " + cls + ".<init>");
        return ret_void(); // Object.<init> for framework types
    }

    // java.lang.Object behaviour available on every framework object.
    if (is("equals", "(Ljava/lang/Object;)Z")) {
        ObjectRef other = arg_object(0);
        bool equal = other == self;
        if (!equal && other != dex::kNoObject && api.is_string(self) && api.is_string(other))
            equal = api.string_value(self) == api.string_value(other);
        return ret_int(equal ? 1 : 0);
    }
    if (is("hashCode", "()I"))
        return ret_int(static_cast<int32_t>(self));
    if (is("toString", "()Ljava/lang/String;")) {
        if (api.is_string(self))
            return ret_string(api.string_value(self));
        if (api.object_is(self, kStringBuilder))
            return ret_string(builders_[self]);
        return ret_string(cls + "@" + std::to_string(self));
    }

    // ---- java.lang.String --------------------------------------------------
    if (api.is_string(self)) {
        const std::string text = api.string_value(self);
        if (is("length", "()I"))
            return ret_int(static_cast<int32_t>(text.size()));
        if (is("isEmpty", "()Z"))
            return ret_int(text.empty() ? 1 : 0);
        if (is("charAt", "(I)C")) {
            int32_t index = 0;
            if (!arg_int(0, &index))
                return fail("String.charAt expects an int");
            if (index < 0 || static_cast<size_t>(index) >= text.size()) {
                api.raise_exception("Ljava/lang/IndexOutOfBoundsException;",
                                    "charAt index " + std::to_string(index));
                return true;
            }
            return ret_int(static_cast<uint8_t>(text[static_cast<size_t>(index)]));
        }
        if (is("concat", "(Ljava/lang/String;)Ljava/lang/String;")) {
            std::string other;
            if (!arg_string(0, &other))
                return fail("String.concat expects a string");
            return ret_string(text + other);
        }
        if (is("substring", "(I)Ljava/lang/String;")) {
            int32_t start = 0;
            if (!arg_int(0, &start))
                return fail("String.substring expects an int");
            if (start < 0 || static_cast<size_t>(start) > text.size()) {
                api.raise_exception("Ljava/lang/IndexOutOfBoundsException;", "substring start");
                return true;
            }
            return ret_string(text.substr(static_cast<size_t>(start)));
        }
        if (is("substring", "(II)Ljava/lang/String;")) {
            int32_t start = 0, end = 0;
            if (!arg_int(0, &start) || !arg_int(1, &end))
                return fail("String.substring expects two ints");
            if (start < 0 || end < start || static_cast<size_t>(end) > text.size()) {
                api.raise_exception("Ljava/lang/IndexOutOfBoundsException;", "substring range");
                return true;
            }
            return ret_string(
                text.substr(static_cast<size_t>(start), static_cast<size_t>(end - start)));
        }
        if (is("startsWith", "(Ljava/lang/String;)Z")) {
            std::string prefix;
            if (!arg_string(0, &prefix))
                return fail("String.startsWith expects a string");
            return ret_int(text.compare(0, prefix.size(), prefix) == 0 ? 1 : 0);
        }
        if (is("endsWith", "(Ljava/lang/String;)Z")) {
            std::string suffix;
            if (!arg_string(0, &suffix))
                return fail("String.endsWith expects a string");
            return ret_int(text.size() >= suffix.size() && text.compare(text.size() - suffix.size(),
                                                                        suffix.size(), suffix) == 0
                               ? 1
                               : 0);
        }
        if (is("contains", "(Ljava/lang/CharSequence;)Z")) {
            std::string needle;
            if (!arg_string(0, &needle))
                return fail("String.contains expects a CharSequence");
            return ret_int(text.find(needle) != std::string::npos ? 1 : 0);
        }
        if (is("indexOf", "(Ljava/lang/String;)I")) {
            std::string needle;
            if (!arg_string(0, &needle))
                return fail("String.indexOf expects a string");
            size_t at = text.find(needle);
            return ret_int(at == std::string::npos ? -1 : static_cast<int32_t>(at));
        }
        return fail("unsupported String call " + name + signature);
    }

    // ---- java.lang.StringBuilder -------------------------------------------
    if (api.object_is(self, kStringBuilder)) {
        auto& buffer = builders_[self];
        if (is("append", "(Ljava/lang/String;)Ljava/lang/StringBuilder;")) {
            std::string value;
            if (!arg_string(0, &value))
                return fail("StringBuilder.append expects a string");
            buffer += value;
            return ret_object(self);
        }
        if (is("append", "(I)Ljava/lang/StringBuilder;")) {
            int32_t value = 0;
            if (!arg_int(0, &value))
                return fail("StringBuilder.append(int) expects an int");
            buffer += std::to_string(value);
            return ret_object(self);
        }
        if (is("append", "(C)Ljava/lang/StringBuilder;")) {
            int32_t value = 0;
            if (!arg_int(0, &value))
                return fail("StringBuilder.append(char) expects a char");
            buffer.push_back(static_cast<char>(value & 0xff));
            return ret_object(self);
        }
        if (is("append", "(J)Ljava/lang/StringBuilder;")) {
            if (args.size() != 1 || args[0].type != ValueType::kWide)
                return fail("StringBuilder.append(long) expects a long");
            buffer += std::to_string(args[0].as_wide());
            return ret_object(self);
        }
        if (is("append", "(Ljava/lang/Object;)Ljava/lang/StringBuilder;")) {
            ObjectRef other = arg_object(0);
            if (other != dex::kNoObject && api.is_string(other))
                buffer += api.string_value(other);
            else if (other != dex::kNoObject)
                buffer += cls + "@" + std::to_string(other);
            return ret_object(self);
        }
        if (is("toString", "()Ljava/lang/String;"))
            return ret_string(buffer);
        if (is("length", "()I"))
            return ret_int(static_cast<int32_t>(buffer.size()));
        if (is("reverse", "()Ljava/lang/StringBuilder;")) {
            std::reverse(buffer.begin(), buffer.end());
            return ret_object(self);
        }
        return fail("unsupported StringBuilder call " + name + signature);
    }

    // ---- android.view.View and subclasses ---------------------------------
    if (api.object_is(self, kView)) {
        int index = view();
        if (index < 0)
            return fail("view object has no framework node");
        ViewNode& node = views_[static_cast<size_t>(index)];
        if (is("setOnClickListener", "(Landroid/view/View$OnClickListener;)V")) {
            node.listener = arg_object(0);
            node.clickable = true;
            return ret_void();
        }
        if (is("setVisibility", "(I)V")) {
            int32_t value = 0;
            if (!arg_int(0, &value))
                return fail("setVisibility expects an int");
            if (value != 0 && value != 4 && value != 8)
                return fail("setVisibility expects VISIBLE, INVISIBLE or GONE");
            node.visibility = value;
            return ret_void();
        }
        if (is("getVisibility", "()I"))
            return ret_int(node.visibility);
        if (is("setEnabled", "(Z)V")) {
            int32_t value = 0;
            if (!arg_int(0, &value))
                return fail("setEnabled expects a boolean");
            node.enabled = value != 0;
            return ret_void();
        }
        if (is("isEnabled", "()Z"))
            return ret_int(node.enabled ? 1 : 0);
        if (is("setId", "(I)V")) {
            int32_t value = 0;
            if (!arg_int(0, &value))
                return fail("setId expects an int");
            node.id = static_cast<uint32_t>(value);
            return ret_void();
        }
        if (is("getId", "()I"))
            return ret_int(static_cast<int32_t>(node.id));
        if (is("setClickable", "(Z)V")) {
            int32_t value = 0;
            if (!arg_int(0, &value))
                return fail("setClickable expects a boolean");
            node.clickable = value != 0;
            return ret_void();
        }
        if (is("isClickable", "()Z"))
            return ret_int(node.clickable ? 1 : 0);
        if (is("setTag", "(Ljava/lang/Object;)V")) {
            tags_[self] = args.empty() ? Value::null() : args[0];
            return ret_void();
        }
        if (is("getTag", "()Ljava/lang/Object;")) {
            auto it = tags_.find(self);
            if (it == tags_.end())
                return ret_object(dex::kNoObject);
            if (result)
                *result = it->second;
            return true;
        }
        if (is("performClick", "()Z")) {
            if (node.listener == dex::kNoObject)
                return ret_int(0);
            Value view_value = Value::of_object(self);
            std::string nested_error;
            if (!api.invoke_method(Value::of_object(node.listener), "onClick",
                                   "(Landroid/view/View;)V", {view_value}, nullptr, &nested_error))
                return fail("onClick failed: " + nested_error);
            return ret_int(1);
        }
        if (is("getParent", "()Landroid/view/ViewParent;")) {
            if (node.parent < 0)
                return ret_object(dex::kNoObject);
            return ret_object(views_[static_cast<size_t>(node.parent)].object);
        }
        if (is("setLayoutParams", "(Landroid/view/ViewGroup$LayoutParams;)V")) {
            ObjectRef params = arg_object(0);
            auto it = layout_params_.find(params);
            if (it == layout_params_.end())
                return fail("setLayoutParams expects LayoutParams built with <init>(II)");
            node.width = it->second.first;
            node.height = it->second.second;
            return ret_void();
        }
        if (is("invalidate", "()V") || is("requestLayout", "()V") || is("forceLayout", "()V"))
            return ret_void(); // presentation runs after every callback
        if (is("getWidth", "()I") || is("getHeight", "()I"))
            return fail("view measurement is not implemented (there is no layout pass)");
        if (is("setBackgroundColor", "(I)V") || is("setPadding", "(IIII)V") ||
            is("setMinimumHeight", "(I)V") || is("setAlpha", "(F)V"))
            return fail(name + " is not modelled by the framebuffer presenter");

        if (api.object_is(self, kTextView)) {
            if (is("setText", "(Ljava/lang/CharSequence;)V")) {
                std::string value;
                if (!arg_string(0, &value))
                    return fail("setText expects a CharSequence");
                node.text = value;
                return ret_void();
            }
            if (is("setText", "(I)V")) {
                int32_t id = 0;
                if (!arg_int(0, &id))
                    return fail("setText(int) expects a resource id");
                std::string value;
                if (resources_ == nullptr || !resources_->string(static_cast<uint32_t>(id), &value))
                    return fail("setText: string resource is not available");
                node.text = value;
                return ret_void();
            }
            if (is("getText", "()Ljava/lang/CharSequence;"))
                return ret_string(node.text);
            if (is("append", "(Ljava/lang/CharSequence;)V")) {
                std::string value;
                if (!arg_string(0, &value))
                    return fail("append expects a CharSequence");
                node.text += value;
                return ret_void();
            }
            if (is("length", "()I"))
                return ret_int(static_cast<int32_t>(node.text.size()));
            if (is("setTextSize", "(F)V") || is("setTextColor", "(I)V") ||
                is("setGravity", "(I)V") || is("setTypeface", "(Landroid/graphics/Typeface;)V") ||
                is("setHint", "(Ljava/lang/CharSequence;)V"))
                return fail(name + " is not modelled by the framebuffer presenter");
        }

        if (node.is_container) {
            if (is("setOrientation", "(I)V")) {
                int32_t value = 0;
                if (!arg_int(0, &value))
                    return fail("setOrientation expects an int");
                if (value != 0 && value != 1)
                    return fail("setOrientation expects HORIZONTAL or VERTICAL");
                node.vertical = value == 1;
                return ret_void();
            }
            if (is("getOrientation", "()I"))
                return ret_int(node.vertical ? 1 : 0);
            if (is("addView", "(Landroid/view/View;)V") ||
                is("addView", "(Landroid/view/View;Landroid/view/ViewGroup$LayoutParams;)V")) {
                ObjectRef child_object = arg_object(0);
                int child = -1;
                if (child_object != dex::kNoObject) {
                    auto it = object_views_.find(child_object);
                    if (it != object_views_.end())
                        child = it->second;
                }
                if (child < 0)
                    return fail("addView expects a constructed view");
                ViewNode& child_node = views_[static_cast<size_t>(child)];
                if (child_node.parent >= 0)
                    return fail("addView: the view already has a parent");
                if (child == index)
                    return fail("addView: a view cannot contain itself");
                child_node.parent = index;
                if (args.size() == 2) {
                    ObjectRef params = arg_object(1);
                    auto it = layout_params_.find(params);
                    if (it != layout_params_.end()) {
                        child_node.width = it->second.first;
                        child_node.height = it->second.second;
                    }
                }
                node.children.push_back(child);
                return ret_void();
            }
            if (is("getChildCount", "()I"))
                return ret_int(static_cast<int32_t>(node.children.size()));
            if (is("getChildAt", "(I)Landroid/view/View;")) {
                int32_t at = 0;
                if (!arg_int(0, &at))
                    return fail("getChildAt expects an int");
                if (at < 0 || static_cast<size_t>(at) >= node.children.size()) {
                    api.raise_exception("Ljava/lang/IndexOutOfBoundsException;",
                                        "getChildAt " + std::to_string(at));
                    return true;
                }
                return ret_object(
                    views_[static_cast<size_t>(node.children[static_cast<size_t>(at)])].object);
            }
            if (is("removeAllViews", "()V")) {
                for (int child : node.children)
                    views_[static_cast<size_t>(child)].parent = -1;
                node.children.clear();
                return ret_void();
            }
            if (is("removeView", "(Landroid/view/View;)V")) {
                ObjectRef child_object = arg_object(0);
                for (size_t i = 0; i < node.children.size(); ++i) {
                    ViewNode& child_node = views_[static_cast<size_t>(node.children[i])];
                    if (child_node.object != child_object)
                        continue;
                    child_node.parent = -1;
                    node.children.erase(node.children.begin() + static_cast<long>(i));
                    return ret_void();
                }
                return fail("removeView: the view is not a child of this container");
            }
            if (is("setGravity", "(I)V") || is("setWeightSum", "(F)V") ||
                is("setPadding", "(IIII)V"))
                return fail(name + " is not modelled by the framebuffer presenter");
        }
        return fail("unsupported View call " + cls + "->" + name + signature);
    }

    // ---- ViewGroup.LayoutParams -------------------------------------------
    if (api.object_is(self, "Landroid/widget/ViewGroup$LayoutParams;")) {
        if (is("<init>", "(II)V")) {
            int32_t width = 0, height = 0;
            if (!arg_int(0, &width) || !arg_int(1, &height))
                return fail("LayoutParams expects two ints");
            layout_params_[self] = {width, height};
            return ret_void();
        }
        return fail("unsupported LayoutParams call " + name + signature);
    }

    // ---- android.app.Activity / Context ------------------------------------
    if (api.object_is(self, kActivity) || api.object_is(self, kContext)) {
        if (is("setContentView", "(Landroid/view/View;)V")) {
            ObjectRef content = arg_object(0);
            int index = -1;
            if (content != dex::kNoObject) {
                auto it = object_views_.find(content);
                if (it != object_views_.end())
                    index = it->second;
            }
            if (index < 0)
                return fail("setContentView expects a constructed view");
            if (views_[static_cast<size_t>(index)].parent >= 0)
                return fail("setContentView: the view already has a parent");
            root_ = index;
            return ret_void();
        }
        if (is("setContentView", "(I)V")) {
            int32_t id = 0;
            if (!arg_int(0, &id))
                return fail("setContentView(int) expects a layout resource id");
            std::string inflate_error;
            if (!inflate_layout(api, static_cast<uint32_t>(id), &inflate_error))
                return fail("setContentView: " + inflate_error);
            return ret_void();
        }
        if (is("setTitle", "(Ljava/lang/CharSequence;)V")) {
            std::string value;
            if (!arg_string(0, &value))
                return fail("setTitle expects a CharSequence");
            title_ = value;
            return ret_void();
        }
        if (is("setTitle", "(I)V")) {
            int32_t id = 0;
            if (!arg_int(0, &id))
                return fail("setTitle(int) expects a resource id");
            std::string value;
            if (resources_ == nullptr || !resources_->string(static_cast<uint32_t>(id), &value))
                return fail("setTitle: string resource is not available");
            title_ = value;
            return ret_void();
        }
        if (is("getTitle", "()Ljava/lang/CharSequence;"))
            return ret_string(title_);
        if (is("findViewById", "(I)Landroid/view/View;")) {
            int32_t id = 0;
            if (!arg_int(0, &id))
                return fail("findViewById expects an int");
            int found = find_view_by_id(root_, static_cast<uint32_t>(id));
            if (found < 0)
                return ret_object(dex::kNoObject);
            return ret_object(views_[static_cast<size_t>(found)].object);
        }
        if (is("getPackageName", "()Ljava/lang/String;"))
            return ret_string(package_name_);
        if (is("getString", "(I)Ljava/lang/String;")) {
            int32_t id = 0;
            if (!arg_int(0, &id))
                return fail("getString expects a resource id");
            std::string value;
            if (resources_ == nullptr || !resources_->string(static_cast<uint32_t>(id), &value))
                return fail("getString: string resource is not available");
            return ret_string(value);
        }
        if (is("getIntent", "()Landroid/content/Intent;"))
            return ret_object(create_intent(api));
        if (is("getApplicationContext", "()Landroid/content/Context;") ||
            is("getBaseContext", "()Landroid/content/Context;") ||
            is("getContext", "()Landroid/content/Context;"))
            return ret_object(self);
        if (is("finish", "()V")) {
            finished_ = true;
            return ret_void();
        }
        if (is("isFinishing", "()Z"))
            return ret_int(finished_ ? 1 : 0);
        if (is("runOnUiThread", "(Ljava/lang/Runnable;)V")) {
            ObjectRef runnable = arg_object(0);
            if (runnable == dex::kNoObject)
                return fail("runOnUiThread expects a Runnable");
            std::string nested_error;
            if (!api.invoke_method(Value::of_object(runnable), "run", "()V", {}, nullptr,
                                   &nested_error))
                return fail("runOnUiThread: " + nested_error);
            return ret_void();
        }
        if (is("onCreate", "(Landroid/os/Bundle;)V") || is("onStart", "()V") ||
            is("onResume", "()V") || is("onPause", "()V") || is("onStop", "()V") ||
            is("onDestroy", "()V") || is("onRestart", "()V") ||
            is("onSaveInstanceState", "(Landroid/os/Bundle;)V") ||
            is("onRestoreInstanceState", "(Landroid/os/Bundle;)V"))
            return ret_void(); // base Activity callbacks are empty
        if (is("startActivity", "(Landroid/content/Intent;)V") ||
            is("startActivityForResult", "(Landroid/content/Intent;I)V") ||
            is("sendBroadcast", "(Landroid/content/Intent;)V") ||
            is("startService", "(Landroid/content/Intent;)Landroid/content/ComponentName;") ||
            is("bindService", "(Landroid/content/Intent;Landroid/content/ServiceConnection;I)Z"))
            return fail("startActivity/Service/Broadcast is not supported: the host runtime has "
                        "no ActivityManager, task stack or service manager client");
        if (is("setResult", "(I)V") || is("setResult", "(ILandroid/content/Intent;)V"))
            return fail("setResult is not supported: there is no calling Activity");
        return fail("unsupported Activity/Context call " + name + signature);
    }

    // ---- android.os.Bundle -------------------------------------------------
    if (api.object_is(self, kBundle)) {
        auto& values = bundles_[self];
        if (is("putInt", "(Ljava/lang/String;I)V")) {
            std::string key;
            int32_t value = 0;
            if (!arg_string(0, &key) || !arg_int(1, &value))
                return fail("Bundle.putInt expects (String, int)");
            values[key] = Value::of_int(value);
            return ret_void();
        }
        if (is("putString", "(Ljava/lang/String;Ljava/lang/String;)V")) {
            std::string key, value;
            if (!arg_string(0, &key) || !arg_string(1, &value))
                return fail("Bundle.putString expects (String, String)");
            values[key] = Value::of_object(api.new_string(value));
            return ret_void();
        }
        if (is("putBoolean", "(Ljava/lang/String;Z)V")) {
            std::string key;
            int32_t value = 0;
            if (!arg_string(0, &key) || !arg_int(1, &value))
                return fail("Bundle.putBoolean expects (String, boolean)");
            values[key] = Value::of_int(value);
            return ret_void();
        }
        if (is("getInt", "(Ljava/lang/String;I)I")) {
            std::string key;
            int32_t fallback = 0;
            if (!arg_string(0, &key) || !arg_int(1, &fallback))
                return fail("Bundle.getInt expects (String, int)");
            auto it = values.find(key);
            if (it == values.end() || it->second.type != ValueType::kInt)
                return ret_int(fallback);
            return ret_int(it->second.as_int());
        }
        if (is("getString", "(Ljava/lang/String;)Ljava/lang/String;")) {
            std::string key;
            if (!arg_string(0, &key))
                return fail("Bundle.getString expects a String");
            auto it = values.find(key);
            if (it == values.end() || it->second.type != ValueType::kObject)
                return ret_object(dex::kNoObject);
            return ret_object(it->second.ref);
        }
        if (is("getBoolean", "(Ljava/lang/String;Z)Z")) {
            std::string key;
            int32_t fallback = 0;
            if (!arg_string(0, &key) || !arg_int(1, &fallback))
                return fail("Bundle.getBoolean expects (String, boolean)");
            auto it = values.find(key);
            if (it == values.end() || it->second.type != ValueType::kInt)
                return ret_int(fallback);
            return ret_int(it->second.as_int());
        }
        if (is("containsKey", "(Ljava/lang/String;)Z")) {
            std::string key;
            if (!arg_string(0, &key))
                return fail("Bundle.containsKey expects a String");
            return ret_int(values.count(key) ? 1 : 0);
        }
        if (is("isEmpty", "()Z"))
            return ret_int(values.empty() ? 1 : 0);
        if (is("size", "()I"))
            return ret_int(static_cast<int32_t>(values.size()));
        if (is("remove", "(Ljava/lang/String;)V")) {
            std::string key;
            if (!arg_string(0, &key))
                return fail("Bundle.remove expects a String");
            values.erase(key);
            return ret_void();
        }
        if (is("clear", "()V")) {
            values.clear();
            return ret_void();
        }
        return fail("unsupported Bundle call " + name + signature);
    }

    // ---- android.content.Intent --------------------------------------------
    if (api.object_is(self, kIntent)) {
        auto& data = intents_[self];
        if (is("setAction", "(Ljava/lang/String;)Landroid/content/Intent;")) {
            std::string action;
            if (!arg_string(0, &action))
                return fail("Intent.setAction expects a String");
            data.action = action;
            return ret_object(self);
        }
        if (is("getAction", "()Ljava/lang/String;")) {
            if (data.action.empty())
                return ret_object(dex::kNoObject);
            return ret_string(data.action);
        }
        if (is("addCategory", "(Ljava/lang/String;)Landroid/content/Intent;")) {
            std::string category;
            if (!arg_string(0, &category))
                return fail("Intent.addCategory expects a String");
            data.categories.push_back(category);
            return ret_object(self);
        }
        if (is("hasCategory", "(Ljava/lang/String;)Z")) {
            std::string category;
            if (!arg_string(0, &category))
                return fail("Intent.hasCategory expects a String");
            bool found = std::find(data.categories.begin(), data.categories.end(), category) !=
                         data.categories.end();
            return ret_int(found ? 1 : 0);
        }
        if (is("putExtra", "(Ljava/lang/String;I)Landroid/content/Intent;")) {
            std::string key;
            int32_t value = 0;
            if (!arg_string(0, &key) || !arg_int(1, &value))
                return fail("Intent.putExtra expects (String, int)");
            data.extras[key] = Value::of_int(value);
            return ret_object(self);
        }
        if (is("putExtra", "(Ljava/lang/String;Ljava/lang/String;)Landroid/content/Intent;")) {
            std::string key, value;
            if (!arg_string(0, &key) || !arg_string(1, &value))
                return fail("Intent.putExtra expects (String, String)");
            data.extras[key] = Value::of_object(api.new_string(value));
            return ret_object(self);
        }
        if (is("putExtra", "(Ljava/lang/String;Z)Landroid/content/Intent;")) {
            std::string key;
            int32_t value = 0;
            if (!arg_string(0, &key) || !arg_int(1, &value))
                return fail("Intent.putExtra expects (String, boolean)");
            data.extras[key] = Value::of_int(value);
            return ret_object(self);
        }
        if (is("getIntExtra", "(Ljava/lang/String;I)I")) {
            std::string key;
            int32_t fallback = 0;
            if (!arg_string(0, &key) || !arg_int(1, &fallback))
                return fail("Intent.getIntExtra expects (String, int)");
            auto it = data.extras.find(key);
            if (it == data.extras.end() || it->second.type != ValueType::kInt)
                return ret_int(fallback);
            return ret_int(it->second.as_int());
        }
        if (is("getBooleanExtra", "(Ljava/lang/String;Z)Z")) {
            std::string key;
            int32_t fallback = 0;
            if (!arg_string(0, &key) || !arg_int(1, &fallback))
                return fail("Intent.getBooleanExtra expects (String, boolean)");
            auto it = data.extras.find(key);
            if (it == data.extras.end() || it->second.type != ValueType::kInt)
                return ret_int(fallback);
            return ret_int(it->second.as_int());
        }
        if (is("getStringExtra", "(Ljava/lang/String;)Ljava/lang/String;")) {
            std::string key;
            if (!arg_string(0, &key))
                return fail("Intent.getStringExtra expects a String");
            auto it = data.extras.find(key);
            if (it == data.extras.end() || it->second.type != ValueType::kObject)
                return ret_object(dex::kNoObject);
            return ret_object(it->second.ref);
        }
        if (is("hasExtra", "(Ljava/lang/String;)Z")) {
            std::string key;
            if (!arg_string(0, &key))
                return fail("Intent.hasExtra expects a String");
            return ret_int(data.extras.count(key) ? 1 : 0);
        }
        return fail("unsupported Intent call " + name + signature);
    }

    // ---- android.widget.Toast ----------------------------------------------
    if (api.object_is(self, "Landroid/widget/Toast;")) {
        if (is("show", "()V")) {
            auto it = pending_toasts_.find(self);
            if (it == pending_toasts_.end())
                return fail("Toast.show without makeText");
            toasts_.push_back(it->second);
            return ret_void();
        }
        if (is("cancel", "()V"))
            return ret_void();
        return fail("unsupported Toast call " + name + signature);
    }

    return fail("unsupported framework call " + owner + "->" + name + signature);
}

} // namespace android
} // namespace ps5droid
