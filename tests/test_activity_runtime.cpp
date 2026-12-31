// PS5Droid - Activity runtime tests (framework model + lifecycle + clicks).
//
// Each Activity is real DEX bytecode that calls the framework model the same
// way a compiled Android application would. The tests assert on the presented
// view tree, the lifecycle trace, saved state and failure diagnostics.
#include "test_framework.h"

#include <string>
#include <vector>

#include "android/activity_host.h"
#include "android/framework.h"
#include "dex_builder.h"

using namespace ps5droid::android;

namespace {

struct Methods {
    int activity_init = -1;
    int activity_on_create = -1;
    int view_init = -1;
    int text_init = -1;
    int button_init = -1;
    int layout_init = -1;
    int set_text = -1;
    int add_view = -1;
    int set_click_listener = -1;
    int set_content_view = -1;
    int builder_init = -1;
    int builder_append_string = -1;
    int builder_append_int = -1;
    int builder_to_string = -1;
    int bundle_put_int = -1;
    int start_activity = -1;
    int intent_init = -1;
};

Methods declare_framework(dextest::DexBuilder& builder) {
    Methods m;
    m.activity_init = builder.method("Landroid/app/Activity;", "<init>", "V", {});
    m.activity_on_create = builder.method("Landroid/app/Activity;", "onCreate", "V",
                                          {"Landroid/os/Bundle;"});
    m.view_init = builder.method("Landroid/view/View;", "<init>", "V",
                                 {"Landroid/content/Context;"});
    m.text_init = builder.method("Landroid/widget/TextView;", "<init>", "V",
                                 {"Landroid/content/Context;"});
    m.button_init = builder.method("Landroid/widget/Button;", "<init>", "V",
                                   {"Landroid/content/Context;"});
    m.layout_init = builder.method("Landroid/widget/LinearLayout;", "<init>", "V",
                                   {"Landroid/content/Context;"});
    m.set_text = builder.method("Landroid/widget/TextView;", "setText", "V",
                                {"Ljava/lang/CharSequence;"});
    m.add_view = builder.method("Landroid/widget/LinearLayout;", "addView", "V",
                                {"Landroid/view/View;"});
    m.set_click_listener = builder.method("Landroid/view/View;", "setOnClickListener", "V",
                                          {"Landroid/view/View$OnClickListener;"});
    m.set_content_view = builder.method("Landroid/app/Activity;", "setContentView", "V",
                                        {"Landroid/view/View;"});
    m.builder_init = builder.method("Ljava/lang/StringBuilder;", "<init>", "V", {});
    m.builder_append_string = builder.method("Ljava/lang/StringBuilder;", "append",
                                             "Ljava/lang/StringBuilder;",
                                             {"Ljava/lang/String;"});
    m.builder_append_int = builder.method("Ljava/lang/StringBuilder;", "append",
                                          "Ljava/lang/StringBuilder;", {"I"});
    m.builder_to_string = builder.method("Ljava/lang/StringBuilder;", "toString",
                                         "Ljava/lang/String;", {});
    m.bundle_put_int = builder.method("Landroid/os/Bundle;", "putInt", "V",
                                      {"Ljava/lang/String;", "I"});
    m.start_activity = builder.method("Landroid/app/Activity;", "startActivity", "V",
                                      {"Landroid/content/Intent;"});
    m.intent_init = builder.method("Landroid/content/Intent;", "<init>", "V", {});
    return m;
}

// A small Activity: a vertical LinearLayout with a TextView and a Button whose
// click listener is the Activity itself (like android:onClick or a lambda).
std::vector<uint8_t> build_activity(const std::string& owner, bool with_start_activity) {
    dextest::DexBuilder builder;
    Methods m = declare_framework(builder);
    const std::string activity = "L" + owner + ";";
    auto init = builder.method(activity, "<init>", "V", {});
    auto on_create = builder.method(activity, "onCreate", "V", {"Landroid/os/Bundle;"});
    auto on_click = builder.method(activity, "onClick", "V", {"Landroid/view/View;"});
    auto on_save = builder.method(activity, "onSaveInstanceState", "V",
                                  {"Landroid/os/Bundle;"});
    auto on_start = builder.method(activity, "onStart", "V", {});
    auto on_resume = builder.method(activity, "onResume", "V", {});
    auto on_pause = builder.method(activity, "onPause", "V", {});
    auto on_stop = builder.method(activity, "onStop", "V", {});
    auto on_destroy = builder.method(activity, "onDestroy", "V", {});
    auto count = builder.field(activity, "clicks", "I");

    dextest::DexBuilder::Code ctor(1, 1);
    ctor.invoke_super({0}, {m.activity_init});
    ctor.return_void();

    // this = v6, savedInstanceState = v7
    dextest::DexBuilder::Code create(8, 2);
    create.invoke_super({6, 7}, {m.activity_on_create});
    create.new_instance(0, "Landroid/widget/LinearLayout;");
    create.invoke_direct({0, 6}, {m.layout_init});
    create.new_instance(1, "Landroid/widget/TextView;");
    create.invoke_direct({1, 6}, {m.text_init});
    create.const_string(2, "Hello from DEX");
    create.invoke_virtual({1, 2}, {m.set_text});
    create.invoke_virtual({0, 1}, {m.add_view});
    create.new_instance(2, "Landroid/widget/Button;");
    create.invoke_direct({2, 6}, {m.button_init});
    create.const_string(3, "Tap me");
    create.invoke_virtual({2, 3}, {m.set_text});
    create.invoke_virtual({2, 6}, {m.set_click_listener});
    create.invoke_virtual({0, 2}, {m.add_view});
    if (with_start_activity) {
        create.new_instance(3, "Landroid/content/Intent;");
        create.invoke_direct({3}, {m.intent_init});
        create.invoke_virtual({6, 3}, {m.start_activity});
    }
    create.invoke_virtual({6, 0}, {m.set_content_view});
    create.return_void();

    // this = v2, view = v3
    dextest::DexBuilder::Code click(4, 2);
    click.iget(0, 2, {count});
    click.add_int_lit8(0, 0, 1);
    click.iput(0, 2, {count});
    click.new_instance(1, "Ljava/lang/StringBuilder;");
    click.invoke_direct({1}, {m.builder_init});
    click.const_string(0, "Clicked ");
    click.invoke_virtual({1, 0}, {m.builder_append_string});
    click.iget(0, 2, {count});
    click.invoke_virtual({1, 0}, {m.builder_append_int});
    click.invoke_virtual({1}, {m.builder_to_string});
    click.move_result_object(0);
    click.invoke_virtual({3, 0}, {m.set_text});
    click.return_void();

    // this = v2, outState = v3
    dextest::DexBuilder::Code save(4, 2);
    save.iget(0, 2, {count});
    save.const_string(1, "clicks");
    save.invoke_virtual({3, 1, 0}, {m.bundle_put_int});
    save.return_void();

    dextest::DexBuilder::Code empty(1, 1);
    empty.return_void();
    using Spec = dextest::DexBuilder::MethodSpec;
    builder.class_def(activity, "Landroid/app/Activity;", {{count, 0x0002}}, {},
                      {Spec{init, 0x0001, &ctor}},
                      {Spec{on_create, 0x0001, &create}, Spec{on_click, 0x0001, &click},
                       Spec{on_save, 0x0001, &save}, Spec{on_start, 0x0001, &empty},
                       Spec{on_resume, 0x0001, &empty}, Spec{on_pause, 0x0001, &empty},
                       Spec{on_stop, 0x0001, &empty}, Spec{on_destroy, 0x0001, &empty}});
    return builder.build();
}

} // namespace

PS5DROID_TEST(activity_lifecycle_and_click_dispatch) {
    auto dex = build_activity("test/app/MainActivity", false);
    std::vector<unsigned> answers = {1, 0};
    size_t next = 0;
    size_t presented_widgets = 0;
    ActivityResult result = interpret_activity(
        dex, "test.app.MainActivity", [&](const ActivityResult& presented) {
            presented_widgets = presented.widgets.size();
            return next < answers.size() ? answers[next++] : 0u;
        });
    CHECK_MSG(result.error.empty(), result.error.c_str());
    CHECK_MSG(presented_widgets == 2, "the presented layout must have two widgets");
    const std::vector<std::string> expected = {"<init>",       "onCreate", "onStart",
                                               "onResume",     "onClick",  "onSaveInstanceState",
                                               "onPause",      "onStop",   "onDestroy"};
    CHECK_MSG(result.trace == expected, "lifecycle order must match the framework contract");
    bool clicked = false;
    for (const auto& line : result.trace)
        clicked |= line == "onClick";
    CHECK_MSG(clicked, "the click must be dispatched to the Activity");
    CHECK(result.widgets.size() == 2);
    CHECK_MSG(result.widgets[0].text == "Hello from DEX", result.text.c_str());
    CHECK(result.widgets[1].button);
    CHECK(result.widgets[1].action == 1);
    CHECK_MSG(result.text.find("Clicked 1") != std::string::npos, result.text.c_str());
    CHECK(result.vertical);
    CHECK(result.saved_state.size() == 1);
    CHECK(result.saved_state[0].first == "clicks");
    CHECK(result.saved_state[0].second == "1");
}

PS5DROID_TEST(activity_presents_without_interaction) {
    auto dex = build_activity("test/app/Quiet", false);
    ActivityResult result = interpret_activity(dex, "test.app.Quiet", [](const ActivityResult&) {
        return 0u;
    });
    CHECK_MSG(result.error.empty(), result.error.c_str());
    CHECK(result.widgets.size() == 2);
    CHECK(result.widgets[1].action == 1);
    CHECK(result.text.find("Hello from DEX") != std::string::npos);
    CHECK(result.saved_state.size() == 1);
    CHECK(result.saved_state[0].first == "clicks");
    CHECK(result.saved_state[0].second == "0");
}

PS5DROID_TEST(activity_unsupported_framework_call_is_reported) {
    auto dex = build_activity("test/app/Launcher", true);
    ActivityResult result = interpret_activity(dex, "test.app.Launcher", [](const ActivityResult&) {
        return 0u;
    });
    CHECK_MSG(!result.error.empty(), "startActivity must fail");
    CHECK_MSG(result.error.find("not supported") != std::string::npos, result.error.c_str());
}

PS5DROID_TEST(activity_missing_class_is_reported) {
    auto dex = build_activity("test/app/Real", false);
    ActivityResult result = interpret_activity(dex, "test.app.Missing", [](const ActivityResult&) {
        return 0u;
    });
    CHECK_MSG(!result.error.empty(), "a missing Activity must be reported");
    CHECK_MSG(result.error.find("not in the DEX files") != std::string::npos,
              result.error.c_str());
}
