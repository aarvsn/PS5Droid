// PS5Droid - DEX bytecode runtime.
//
// A deterministic, bounds-checked interpreter for a documented subset of
// DEX 035-039 bytecode plus the class/field/method model needed to run it.
// It is not ART: there is no JIT, no verification, no garbage collector,
// no class loader hierarchy and no Java exception table beyond DEX
// try/catch items. Framework behaviour is supplied by a HostBridge
// implementation (android/framework.h) so the VM stays portable and
// host-testable.
//
// Supported instruction families are listed in docs/dex-runtime.md. Any
// other opcode raises a diagnostic that names the method, program counter
// and opcode instead of silently continuing.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace ps5droid {
namespace android {
namespace dex {

// ---------------------------------------------------------------------------
// Values and objects
// ---------------------------------------------------------------------------

enum class ValueType : uint8_t {
    kEmpty,
    kInt,    // 32-bit integer, boolean, byte, char, short
    kWide,   // 64-bit long
    kFloat,
    kDouble,
    kObject, // instance or array reference
    kNull,
};

using ObjectRef = uint32_t;
inline constexpr ObjectRef kNoObject = 0xffffffffu;

struct Value {
    ValueType type = ValueType::kEmpty;
    int64_t bits = 0;    // numeric payload (float/double stored bit-exact)
    ObjectRef ref = kNoObject;

    static Value empty() { return {}; }
    static Value of_int(int32_t v) {
        Value out;
        out.type = ValueType::kInt;
        out.bits = static_cast<uint32_t>(v);
        return out;
    }
    static Value of_wide(int64_t v) {
        Value out;
        out.type = ValueType::kWide;
        out.bits = v;
        return out;
    }
    static Value of_float(float v);
    static Value of_double(double v);
    static Value of_object(ObjectRef r) {
        Value out;
        out.type = ValueType::kObject;
        out.ref = r;
        return out;
    }
    static Value null() {
        Value out;
        out.type = ValueType::kNull;
        return out;
    }

    int32_t as_int() const { return static_cast<int32_t>(bits); }
    int64_t as_wide() const { return bits; }
    float as_float() const;
    double as_double() const;
    bool is_reference() const { return type == ValueType::kObject || type == ValueType::kNull; }
    bool is_numeric() const {
        return type == ValueType::kInt || type == ValueType::kWide || type == ValueType::kFloat ||
               type == ValueType::kDouble;
    }
};

const char* value_type_name(ValueType type);

// ---------------------------------------------------------------------------
// Class model
// ---------------------------------------------------------------------------

struct FieldDef {
    std::string owner;
    std::string name;
    std::string type; // DEX type descriptor
    uint32_t access = 0;
    bool is_static = false;
    Value initial; // decoded numeric static value, or empty
    std::string initial_text;
    bool has_initial_text = false;
};

struct MethodDef {
    std::string owner;
    std::string name;
    std::string signature; // "(I)Ljava/lang/String;"
    uint32_t access = 0;
    uint32_t code_offset = 0; // 0 for abstract/native methods
    uint32_t registers = 0;
    uint32_t ins = 0;
    uint32_t insns_units = 0;
    const uint8_t* insns = nullptr;
    bool is_static = false;
    bool is_direct = false;
    // Parsed lazily on first execution (methods live in a shared class pool).
    mutable bool tries_parsed = false;
    mutable std::vector<uint8_t> try_data;
    mutable bool code_scanned = false;
    mutable std::vector<uint8_t> boundary; // one flag per 16-bit code unit
};

struct ClassDef {
    std::string descriptor;
    std::string superclass;
    uint32_t access = 0;
    std::vector<FieldDef> instance_fields;
    std::vector<FieldDef> static_fields;
    std::vector<MethodDef> direct_methods;
    std::vector<MethodDef> virtual_methods;
    const void* dex = nullptr; // owning DexFile (opaque here)

    const MethodDef* find_direct(const std::string& name, const std::string& sig) const;
    const MethodDef* find_virtual(const std::string& name, const std::string& sig) const;
    const FieldDef* find_instance_field(const std::string& name) const;
    const FieldDef* find_static_field(const std::string& name) const;
};

class DexFile;

// Holds every parsed DEX file and the merged class table. Multi-DEX input
// (classes.dex, classes2.dex, ...) shares one pool, so cross-file calls work.
class ClassPool {
  public:
    ClassPool();
    ~ClassPool();
    ClassPool(const ClassPool&) = delete;
    ClassPool& operator=(const ClassPool&) = delete;

    // Parses one DEX image. Validates magic, checksum, header consistency and
    // every table it indexes. Returns false with a precise diagnostic.
    bool add_dex(std::vector<uint8_t> bytes, std::string* error);

    const ClassDef* find_class(const std::string& descriptor) const;
    // Resolves a method by walking the superclass chain inside the pool.
    const MethodDef* find_method(const std::string& descriptor, const std::string& name,
                                 const std::string& signature) const;

    size_t class_count() const { return class_count_; }
    size_t dex_count() const { return files_.size(); }
    std::vector<std::string> class_names() const;
    const std::vector<std::unique_ptr<DexFile>>& files() const { return files_; }

  private:
    friend class Vm;
    std::vector<std::unique_ptr<DexFile>> files_;
    std::unordered_map<std::string, const ClassDef*> classes_;
    size_t class_count_ = 0;
};

// ---------------------------------------------------------------------------
// Host bridge: framework natives and class hierarchy
// ---------------------------------------------------------------------------

class HostApi;

// Framework natives. `call` returns true when the call was handled; on failure
// it fills *error with a diagnostic and the VM stops with that message.
class HostBridge {
  public:
    virtual ~HostBridge() = default;
    virtual bool call(HostApi& api, const std::string& owner, const std::string& name,
                      const std::string& signature, const Value& receiver,
                      const std::vector<Value>& args, Value* result, std::string* error) = 0;
    // Superclass of a framework class, or nullptr when the class is unknown.
    virtual const std::string* framework_superclass(const std::string& cls) const = 0;
    // True when the class is a framework class (no DEX class definition).
    virtual bool is_framework_class(const std::string& cls) const = 0;
    // Framework static fields (for example View.VISIBLE or
    // ViewGroup.LayoutParams.MATCH_PARENT). Return false when unknown.
    virtual bool static_field(HostApi& api, const std::string& cls, const std::string& name,
                              Value* out) = 0;
    virtual bool set_static_field(HostApi& api, const std::string& cls,
                                  const std::string& name, const Value& value) = 0;
};

// Operations the bridge may perform on the VM (including re-entrant calls).
class HostApi {
  public:
    virtual ~HostApi() = default;
    virtual ObjectRef new_object(const std::string& cls) = 0;
    virtual ObjectRef new_string(const std::string& text) = 0;
    virtual bool is_string(ObjectRef ref) const = 0;
    virtual std::string string_value(ObjectRef ref) const = 0;
    virtual bool object_is(ObjectRef ref, const std::string& cls) const = 0;
    virtual std::string object_class(ObjectRef ref) const = 0;
    virtual std::string describe_value(const Value& value) const = 0;
    // Re-entrant virtual dispatch (used by framework helpers such as
    // View.performClick). Returns false on an uncaught exception or fault.
    virtual bool invoke_method(const Value& receiver, const std::string& name,
                               const std::string& signature, const std::vector<Value>& args,
                               Value* result, std::string* error) = 0;
    // Throws a Java-style exception object through the VM (used by framework
    // natives that must fail as the real API would).
    virtual void raise_exception(const std::string& cls, const std::string& message) = 0;
};

// ---------------------------------------------------------------------------
// Virtual machine
// ---------------------------------------------------------------------------

struct Limits {
    uint64_t max_steps_per_call = 2000000;
    uint32_t max_call_depth = 32;
    uint32_t max_heap_objects = 4096;
    uint32_t max_array_length = 65536;
    uint32_t max_string_length = 4096;
    uint32_t max_frame_registers = 512;
};

struct Stats {
    uint64_t steps = 0;
    uint64_t calls = 0;
    uint64_t native_calls = 0;
    uint64_t allocations = 0;
    uint64_t exceptions = 0;
    uint32_t peak_depth = 0;
};

class Vm : public HostApi {
  public:
    Vm(const ClassPool& pool, HostBridge* bridge, Limits limits = {});
    ~Vm() override;
    Vm(const Vm&) = delete;
    Vm& operator=(const Vm&) = delete;

    // Invokes a method. `owner` is a class descriptor; when `receiver` is an
    // object the virtual dispatch starts at its runtime class. Returns false
    // with *error set on a fault or an uncaught Java exception.
    bool invoke(const std::string& owner, const std::string& name, const std::string& signature,
                const Value& receiver, const std::vector<Value>& args, Value* result,
                std::string* error);

    bool has_method(const std::string& owner, const std::string& name,
                    const std::string& signature) const;

    // HostApi
    ObjectRef new_object(const std::string& cls) override;
    ObjectRef new_string(const std::string& text) override;
    bool is_string(ObjectRef ref) const override;
    std::string string_value(ObjectRef ref) const override;
    bool object_is(ObjectRef ref, const std::string& cls) const override;
    std::string object_class(ObjectRef ref) const override;
    std::string describe_value(const Value& value) const override;
    bool invoke_method(const Value& receiver, const std::string& name, const std::string& signature,
                       const std::vector<Value>& args, Value* result, std::string* error) override;
    void raise_exception(const std::string& cls, const std::string& message) override;

    const Stats& stats() const { return stats_; }
    const Limits& limits() const { return limits_; }
    bool is_assignable(const std::string& cls, const std::string& target) const;
    // Runtime view of a static field (for diagnostics and tests).
    bool get_static_field(const std::string& owner, const std::string& name, Value* out);

  private:
    struct Object;
    struct Frame;
    struct CallContext;

    Object& heap(ObjectRef ref);
    const Object& heap(ObjectRef ref) const;
    ObjectRef allocate(const std::string& cls);
    ObjectRef allocate_array(const std::string& element_type, uint32_t length);
    Value default_for(const std::string& dex_type) const;
    const std::vector<Value>& statics_for(const ClassDef* cls);
    bool run(CallContext& ctx, std::string* error);
    bool push_frame(const ClassDef* cls, const MethodDef* method,
                    const std::vector<Value>& args);
    bool unwind(CallContext& ctx, std::string* error);
    bool find_handler(Frame& frame, uint32_t pc, uint32_t* target);
    const MethodDef* resolve_from(const ClassDef* start, const std::string& name,
                                  const std::string& signature) const;
    const ClassDef* class_of(const Value& value) const;

    const ClassPool& pool_;
    HostBridge* bridge_;
    Limits limits_;
    Stats stats_;
    std::vector<std::unique_ptr<Object>> heap_;
    std::unordered_map<const ClassDef*, std::vector<Value>> statics_;
    std::vector<Frame> frames_;
    Value pending_result_;
    Value pending_exception_;
    bool has_pending_exception_ = false;
    uint64_t budget_ = 0;
    uint32_t invoke_depth_ = 0;
};

} // namespace dex
} // namespace android
} // namespace ps5droid
