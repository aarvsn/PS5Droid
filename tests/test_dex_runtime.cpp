// PS5Droid - DEX runtime tests (parser, VM, limits, diagnostics).
//
// Every program below is real DEX 035 bytecode emitted by tests/dex_builder.h
// and executed by android/dex_runtime.h. No mocks stand in for the VM.
#include "test_framework.h"

#include <string>
#include <vector>

#include "android/dex_runtime.h"
#include "dex_builder.h"

using namespace ps5droid::android::dex;

namespace {

class NullBridge : public HostBridge {
  public:
    bool call(HostApi&, const std::string&, const std::string&, const std::string&, const Value&,
              const std::vector<Value>&, Value*, std::string* error) override {
        if (error)
            *error = "no framework bridge in this test";
        return false;
    }
    const std::string* framework_superclass(const std::string&) const override { return nullptr; }
    bool is_framework_class(const std::string&) const override { return false; }
    bool static_field(HostApi&, const std::string&, const std::string&, Value*) override {
        return false;
    }
    bool set_static_field(HostApi&, const std::string&, const std::string&,
                          const Value&) override {
        return false;
    }
};

std::vector<uint8_t> build_sum_program() {
    dextest::DexBuilder builder;
    const std::string owner = "Ltest/Sum;";
    auto calc = builder.method(owner, "calc", "I", {"I"});
    auto init = builder.method(owner, "init", "V", {});
    // Registers v0 (sum), v1 (i), v2 (parameter n: the last `ins` register).
    dextest::DexBuilder::Code code(3, 1);
    code.const4(0, 0);
    code.const4(1, 0);
    code.label("loop");
    code.if_ge(1, 2, "end");
    code.add_int(0, 0, 1);
    code.add_int_lit8(1, 1, 1);
    code.goto_("loop");
    code.label("end");
    code.return_int(0);
    dextest::DexBuilder::Code ctor(1, 1);
    ctor.invoke_direct({0}, {init});
    ctor.return_void();
    // Object.<init> lives in the framework; give the test a local one.
    auto object_init = builder.method("Ljava/lang/Object;", "<init>", "V", {});
    dextest::DexBuilder::Code object_code(1, 1);
    object_code.return_void();
    builder.class_def(owner, "Ljava/lang/Object;", {}, {},
                      {{init, 0x0001, &ctor}, {calc, 0x0009, &code}},
                      {});
    builder.class_def("Ljava/lang/Object;", "", {}, {}, {{object_init, 0x0001, &object_code}}, {});
    return builder.build();
}

} // namespace

PS5DROID_TEST(dex_pool_parses_tables) {
    auto bytes = build_sum_program();
    ClassPool pool;
    std::string error;
    CHECK_MSG(pool.add_dex(bytes, &error), error.c_str());
    CHECK(pool.dex_count() == 1);
    CHECK(pool.class_count() == 2);
    const ClassDef* cls = pool.find_class("Ltest/Sum;");
    CHECK(cls != nullptr);
    CHECK(cls->superclass == "Ljava/lang/Object;");
    CHECK(cls->direct_methods.size() == 2);
    CHECK_MSG(pool.find_method("Ltest/Sum;", "calc", "(I)I") != nullptr, "calc must resolve");
    CHECK_MSG(pool.find_method("Ltest/Sum;", "<init>", "()V") != nullptr, "constructor");
    CHECK(pool.find_method("Ltest/Sum;", "missing", "()V") == nullptr);
}

PS5DROID_TEST(dex_vm_runs_loop_and_branches) {
    auto bytes = build_sum_program();
    ClassPool pool;
    std::string error;
    CHECK_MSG(pool.add_dex(bytes, &error), error.c_str());
    NullBridge bridge;
    Vm vm(pool, &bridge);
    Value result;
    CHECK_MSG(vm.invoke("Ltest/Sum;", "calc", "(I)I", Value(), {Value::of_int(10)}, &result,
                        &error),
              error.c_str());
    CHECK(result.type == ValueType::kInt);
    CHECK(result.as_int() == 45);
    CHECK(vm.stats().steps > 20);
    CHECK(vm.stats().steps < 200);
}

PS5DROID_TEST(dex_vm_rejects_bad_checksum) {
    auto bytes = build_sum_program();
    bytes.back() ^= 0xff; // corrupt the data section without fixing the checksum
    ClassPool pool;
    std::string error;
    CHECK_MSG(!pool.add_dex(bytes, &error), "corrupt DEX must be rejected");
    CHECK_MSG(error.find("checksum") != std::string::npos, error.c_str());
}

PS5DROID_TEST(dex_vm_reports_unknown_method) {
    auto bytes = build_sum_program();
    ClassPool pool;
    std::string error;
    CHECK(pool.add_dex(bytes, &error));
    NullBridge bridge;
    Vm vm(pool, &bridge);
    Value result;
    CHECK_MSG(!vm.invoke("Ltest/Sum;", "nope", "()V", Value(), {}, &result, &error),
              "unknown method must fail");
    CHECK_MSG(error.find("unsupported call") != std::string::npos, error.c_str());
}

PS5DROID_TEST(dex_vm_step_budget_stops_infinite_loop) {
    dextest::DexBuilder builder;
    const std::string owner = "Ltest/Spin;";
    auto spin = builder.method(owner, "spin", "V", {});
    dextest::DexBuilder::Code code(1, 0);
    code.label("again");
    code.goto_("again");
    builder.class_def(owner, "", {}, {}, {{spin, 0x0009, &code}}, {});
    auto bytes = builder.build();

    ClassPool pool;
    std::string error;
    CHECK(pool.add_dex(bytes, &error));
    NullBridge bridge;
    Limits limits;
    limits.max_steps_per_call = 5000;
    Vm vm(pool, &bridge, limits);
    CHECK_MSG(!vm.invoke(owner, "spin", "()V", Value(), {}, nullptr, &error),
              "an infinite loop must be stopped");
    CHECK_MSG(error.find("instruction budget") != std::string::npos, error.c_str());
    CHECK(vm.stats().steps >= 5000);
}

PS5DROID_TEST(dex_vm_arrays_and_fields) {
    dextest::DexBuilder builder;
    const std::string owner = "Ltest/Arrays;";
    auto values = builder.field(owner, "values", "[I");
    auto count = builder.field(owner, "count", "I");
    auto run = builder.method(owner, "run", "I", {});
    auto init = builder.method(owner, "<init>", "V", {});
    dextest::DexBuilder::Code code(5, 1);
    code.const4(0, 4);
    code.new_array(1, 0, "I");
    code.const4(2, 0);
    code.label("fill");
    code.if_ge(2, 0, "done_fill");
    code.add_int_lit8(3, 2, 1);
    code.aput(3, 1, 2);
    code.add_int_lit8(2, 2, 1);
    code.goto_("fill");
    code.label("done_fill");
    code.iput(1, 4, {values});
    code.array_length(3, 1);
    code.iput(3, 4, {count});
    code.iget(3, 4, {count});
    code.return_int(3);
    dextest::DexBuilder::Code ctor(1, 1);
    ctor.return_void();
    builder.class_def(owner, "", {{values, 0x0002}, {count, 0x0002}}, {},
                      {{init, 0x0001, &ctor}, {run, 0x0001, &code}}, {});
    auto bytes = builder.build();

    ClassPool pool;
    std::string error;
    CHECK(pool.add_dex(bytes, &error));
    NullBridge bridge;
    Vm vm(pool, &bridge);
    ObjectRef instance = vm.new_object(owner);
    Value result;
    CHECK_MSG(vm.invoke(owner, "run", "()I", Value::of_object(instance), {}, &result, &error),
              error.c_str());
    CHECK_MSG(result.as_int() == 4, "array length must be stored through the field");
    Value stored;
    CHECK(vm.get_static_field(owner, "count", &stored) == false); // instance field, not static
}

PS5DROID_TEST(dex_vm_switch_and_fill_array_data) {
    dextest::DexBuilder builder;
    const std::string owner = "Ltest/Switch;";
    auto pick = builder.method(owner, "pick", "I", {"I"});
    auto table = builder.method(owner, "table", "I", {"I"});
    // v2 is the parameter; v0/v1 are temporaries.
    dextest::DexBuilder::Code code(3, 1);
    code.const16(0, 100);
    code.packed_switch(2, 0, {"zero", "one", "two"});
    code.return_int(0);
    code.label("zero");
    code.const16(0, 10);
    code.return_int(0);
    code.label("one");
    code.const16(0, 11);
    code.return_int(0);
    code.label("two");
    code.const16(0, 12);
    code.return_int(0);

    // v1 is the parameter, v0 the array.
    dextest::DexBuilder::Code table_code(2, 1);
    table_code.const4(1, 3);
    table_code.new_array(0, 1, "I");
    table_code.fill_array_data(0, {7, 8, 9});
    table_code.const4(1, 0);
    table_code.aget(0, 0, 1);
    table_code.return_int(0);
    builder.class_def(owner, "", {}, {}, {{pick, 0x0009, &code}, {table, 0x0009, &table_code}},
                      {});
    auto bytes = builder.build();

    ClassPool pool;
    std::string error;
    CHECK(pool.add_dex(bytes, &error));
    NullBridge bridge;
    Vm vm(pool, &bridge);
    Value result;
    CHECK_MSG(vm.invoke(owner, "pick", "(I)I", Value(), {Value::of_int(0)}, &result, &error),
              error.c_str());
    CHECK(result.as_int() == 10);
    CHECK(vm.invoke(owner, "pick", "(I)I", Value(), {Value::of_int(2)}, &result, &error));
    CHECK(result.as_int() == 12);
    CHECK(vm.invoke(owner, "pick", "(I)I", Value(), {Value::of_int(9)}, &result, &error));
    CHECK_MSG(result.as_int() == 100, "fall-through key must use the default path");
    CHECK(vm.invoke(owner, "table", "(I)I", Value(), {Value::of_int(0)}, &result, &error));
    CHECK_MSG(result.as_int() == 7, "fill-array-data must populate the array");
}

PS5DROID_TEST(dex_vm_try_catch_division_by_zero) {
    dextest::DexBuilder builder;
    const std::string owner = "Ltest/Guard;";
    auto divide = builder.method(owner, "divide", "I", {"I", "I"});
    dextest::DexBuilder::Code code(3, 2);
    code.try_catch("start", "end", "Ljava/lang/ArithmeticException;", "caught");
    code.label("start");
    code.div_int(0, 1, 2);
    code.label("end");
    code.return_int(0);
    code.label("caught");
    code.const4(0, -1);
    code.return_int(0);
    builder.class_def(owner, "", {}, {}, {{divide, 0x0009, &code}}, {});
    auto bytes = builder.build();

    ClassPool pool;
    std::string error;
    CHECK(pool.add_dex(bytes, &error));
    NullBridge bridge;
    Vm vm(pool, &bridge);
    Value result;
    CHECK_MSG(vm.invoke(owner, "divide", "(II)I", Value(),
                        {Value::of_int(7), Value::of_int(0)}, &result, &error),
              error.c_str());
    CHECK_MSG(result.as_int() == -1, "division by zero must be caught");
    CHECK(vm.invoke(owner, "divide", "(II)I", Value(), {Value::of_int(8), Value::of_int(2)},
                    &result, &error));
    CHECK(result.as_int() == 4);
    CHECK(vm.stats().exceptions >= 1);
}

PS5DROID_TEST(dex_vm_uncaught_exception_is_reported) {
    dextest::DexBuilder builder;
    const std::string owner = "Ltest/Boom;";
    auto boom = builder.method(owner, "boom", "V", {});
    auto make = builder.method("Ltest/MyError;", "<init>", "V", {"Ljava/lang/String;"});
    dextest::DexBuilder::Code code(2, 0);
    code.new_instance(0, "Ltest/MyError;");
    code.const_string(1, "kaboom");
    code.invoke_direct({0, 1}, {make});
    code.throw_object(0);
    dextest::DexBuilder::Code error_ctor(2, 2);
    error_ctor.return_void();
    builder.class_def("Ltest/MyError;", "Ljava/lang/RuntimeException;", {}, {},
                      {{make, 0x0001, &error_ctor}}, {});
    builder.class_def(owner, "", {}, {}, {{boom, 0x0009, &code}}, {});
    auto bytes = builder.build();

    ClassPool pool;
    std::string error;
    CHECK(pool.add_dex(bytes, &error));
    NullBridge bridge;
    Vm vm(pool, &bridge);
    CHECK_MSG(!vm.invoke(owner, "boom", "()V", Value(), {}, nullptr, &error),
              "an uncaught exception must fail the call");
    CHECK_MSG(error.find("uncaught exception") != std::string::npos, error.c_str());
}

PS5DROID_TEST(dex_vm_recursion_limit) {
    dextest::DexBuilder builder;
    const std::string owner = "Ltest/Deep;";
    auto recurse = builder.method(owner, "recurse", "I", {"I"});
    dextest::DexBuilder::Code code(3, 1);
    code.if_eqz(2, "base");
    code.add_int_lit8(1, 2, -1);
    code.invoke_static({1}, {recurse});
    code.move_result(0);
    code.return_int(0);
    code.label("base");
    code.const4(0, 0);
    code.return_int(0);
    builder.class_def(owner, "", {}, {}, {{recurse, 0x0009, &code}}, {});
    auto bytes = builder.build();

    ClassPool pool;
    std::string error;
    CHECK(pool.add_dex(bytes, &error));
    NullBridge bridge;
    Limits limits;
    limits.max_call_depth = 8;
    Vm vm(pool, &bridge, limits);
    Value result;
    CHECK_MSG(!vm.invoke(owner, "recurse", "(I)I", Value(), {Value::of_int(100)}, &result, &error),
              "runaway recursion must be stopped");
    CHECK_MSG(error.find("call depth") != std::string::npos, error.c_str());
    CHECK(vm.stats().peak_depth <= 8);
}

PS5DROID_TEST(dex_vm_unsupported_opcode_diagnostic) {
    dextest::DexBuilder builder;
    const std::string owner = "Ltest/Bad;";
    auto bad = builder.method(owner, "bad", "V", {});
    dextest::DexBuilder::Code code(1, 0);
    code.const_class(0, "Ljava/lang/String;"); // supported width, unsupported operation
    code.return_void();
    builder.class_def(owner, "", {}, {}, {{bad, 0x0009, &code}}, {});
    auto bytes = builder.build();

    ClassPool pool;
    std::string error;
    CHECK(pool.add_dex(bytes, &error));
    NullBridge bridge;
    Vm vm(pool, &bridge);
    CHECK_MSG(!vm.invoke(owner, "bad", "()V", Value(), {}, nullptr, &error),
              "const-class must be rejected");
    CHECK_MSG(error.find("const-class") != std::string::npos, error.c_str());
    CHECK_MSG(error.find("Ltest/Bad;->bad()V") != std::string::npos,
              "diagnostics must name the method");
}
