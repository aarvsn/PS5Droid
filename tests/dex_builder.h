// PS5Droid - synthetic DEX builder for unit tests.
//
// Emits a structurally valid DEX image (sorted id tables, class data, code
// items with try/catch) from a small symbolic program description. It exists
// so the interpreter tests exercise real bytecode instead of a mock. The
// SHA-1 signature field is left zero: the loader in dex_runtime.cpp validates
// the Adler-32 checksum and header consistency but does not verify signatures,
// which is documented in docs/dex-runtime.md.
#pragma once

#include <cstdint>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace dextest {

class DexBuilder {
  public:
    struct FieldRef {
        int id = -1;
    };
    struct MethodRef {
        int id = -1;
    };

    // Symbolic program: instructions reference strings/types/fields/methods by
    // builder id; all tables are sorted and remapped at build().
    class Code {
      public:
        Code(uint16_t registers, uint16_t ins) : registers_(registers), ins_(ins) {}

        size_t pc() const { return pc_; }
        void label(const std::string& name);
        void nop();
        void move(int dst, int src);
        void move_object(int dst, int src);
        void move_result(int dst);
        void move_result_object(int dst);
        void move_exception(int dst);
        void const4(int dst, int value);
        void const16(int dst, int value);
        void const32(int dst, int32_t value);
        void const_wide(int dst, int64_t value);
        void const_string(int dst, const std::string& text);
        void const_class(int dst, const std::string& type);
        void return_void();
        void return_int(int src);
        void return_object(int src);
        void throw_object(int src);
        void check_cast(int reg, const std::string& type);
        void instance_of(int dst, int src, const std::string& type);
        void new_instance(int dst, const std::string& type);
        void new_array(int dst, int size_reg, const std::string& type);
        void array_length(int dst, int array_reg);
        void aget(int dst, int array, int index);
        void aput(int src, int array, int index);
        void aget_object(int dst, int array, int index);
        void aput_object(int src, int array, int index);
        void iget(int dst, int object, FieldRef field);
        void iput(int src, int object, FieldRef field);
        void sget(int dst, FieldRef field);
        void sput(int src, FieldRef field);
        void goto_(const std::string& target);
        void if_eq(int left, int right, const std::string& target);
        void if_ne(int left, int right, const std::string& target);
        void if_lt(int left, int right, const std::string& target);
        void if_ge(int left, int right, const std::string& target);
        void if_gt(int left, int right, const std::string& target);
        void if_le(int left, int right, const std::string& target);
        void if_eqz(int value, const std::string& target);
        void if_nez(int value, const std::string& target);
        void if_ltz(int value, const std::string& target);
        void if_gtz(int value, const std::string& target);
        void add_int(int dst, int left, int right);
        void sub_int(int dst, int left, int right);
        void mul_int(int dst, int left, int right);
        void div_int(int dst, int left, int right);
        void rem_int(int dst, int left, int right);
        void and_int(int dst, int left, int right);
        void or_int(int dst, int left, int right);
        void xor_int(int dst, int left, int right);
        void add_int_lit8(int dst, int left, int literal);
        void mul_int_lit8(int dst, int left, int literal);
        void shl_int_lit8(int dst, int left, int literal);
        void int_to_long(int dst, int src);
        void long_to_int(int dst, int src);
        void add_long(int dst, int left, int right);
        void cmp_long(int dst, int left, int right);
        void invoke_static(const std::vector<int>& registers, MethodRef method);
        void invoke_virtual(const std::vector<int>& registers, MethodRef method);
        void invoke_direct(const std::vector<int>& registers, MethodRef method);
        void invoke_super(const std::vector<int>& registers, MethodRef method);
        void packed_switch(int reg, int32_t first_key,
                           const std::vector<std::string>& targets);
        void fill_array_data(int array_reg, const std::vector<int32_t>& values);
        void try_catch(const std::string& start, const std::string& end,
                       const std::string& type, const std::string& handler);
        void try_catch_all(const std::string& start, const std::string& end,
                           const std::string& handler);
        // Raw escape hatch for tests of unsupported opcodes and malformed code.
        void raw(const std::vector<uint16_t>& words);

        struct Insn {
            uint8_t op = 0;
            int a = 0, b = 0, c = 0;
            int32_t literal = 0;
            int64_t literal64 = 0;
            std::string text; // string literal / type descriptor / label
            std::string text2;
            int ref = -1;
            std::vector<int> regs;
            std::vector<std::string> labels;
            std::vector<int32_t> data;
            std::vector<uint16_t> raw_words;
            bool payload = false;
            size_t payload_offset = 0;
        };
        struct Try {
            std::string start, end;
            std::vector<std::pair<std::string, std::string>> handlers; // type, label
            std::string catch_all;
        };

        const std::vector<Insn>& insns() const { return insns_; }
        const std::vector<Try>& tries() const { return tries_; }
        uint16_t registers() const { return registers_; }
        uint16_t ins() const { return ins_; }

      private:
        void emit(Insn insn);
        uint16_t registers_;
        uint16_t ins_;
        size_t pc_ = 0;
        std::vector<Insn> insns_;
        std::vector<Try> tries_;
    };

    struct MethodSpec {
        int method = -1;
        uint32_t access = 0x0001; // public
        Code* code = nullptr;
    };

    int str(const std::string& value);
    int type(const std::string& descriptor);
    int proto(const std::string& return_type, const std::vector<std::string>& params);
    int field(const std::string& owner, const std::string& name, const std::string& type);
    int method(const std::string& owner, const std::string& name, const std::string& return_type,
               const std::vector<std::string>& params);

    void class_def(const std::string& descriptor, const std::string& superclass,
                   const std::vector<std::pair<int, uint32_t>>& instance_fields,
                   const std::vector<std::pair<int, uint32_t>>& static_fields,
                   const std::vector<MethodSpec>& direct, const std::vector<MethodSpec>& virtuals);

    // Encoded static field values, in declaration order of static_fields.
    void static_int(int field_id, int32_t value);
    void static_string(int field_id, const std::string& value);
    void static_boolean(int field_id, bool value);
    void static_null(int field_id);

    std::vector<uint8_t> build();

  private:
    struct ProtoDef {
        int return_type = -1;
        std::vector<int> params;
        int shorty = -1;
    };
    struct FieldDef {
        int owner = -1;
        int name = -1;
        int type = -1;
    };
    struct MethodDef {
        int owner = -1;
        int name = -1;
        int proto = -1;
    };
    struct EncodedValue {
        uint8_t kind = 0x1e; // null by default
        int32_t int_value = 0;
        int64_t wide_value = 0;
        std::string text;
    };
    struct ClassDef {
        int descriptor = -1;
        int superclass = -1;
        std::vector<std::pair<int, uint32_t>> instance_fields;
        std::vector<std::pair<int, uint32_t>> static_fields;
        std::vector<MethodSpec> direct;
        std::vector<MethodSpec> virtuals;
        std::vector<std::pair<int, EncodedValue>> static_values;
    };

    int intern(std::vector<std::string>& table, const std::string& value);
    const std::string& type_descriptor(int type_id) const { return types_[type_id]; }
    int type_of(const std::string& descriptor) { return type(descriptor); }
    int proto_of(const std::string& return_type, const std::vector<std::string>& params) {
        return proto(return_type, params);
    }

    std::vector<std::string> strings_;
    std::vector<std::string> types_;
    std::vector<int> type_string_ids_;
    std::vector<ProtoDef> protos_;
    std::vector<FieldDef> fields_;
    std::vector<MethodDef> methods_;
    std::vector<ClassDef> classes_;
};

namespace detail {
inline void put8(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xff));
}
inline void put16(std::vector<uint8_t>& out, uint32_t v) {
    put8(out, v);
    put8(out, v >> 8);
}
inline void put32(std::vector<uint8_t>& out, uint32_t v) {
    put16(out, v & 0xffff);
    put16(out, v >> 16);
}
inline void patch32(std::vector<uint8_t>& out, size_t at, uint32_t v) {
    for (int i = 0; i < 4; ++i)
        out[at + static_cast<size_t>(i)] = static_cast<uint8_t>((v >> (8 * i)) & 0xff);
}
inline void uleb(std::vector<uint8_t>& out, uint32_t v) {
    do {
        uint8_t byte = static_cast<uint8_t>(v & 0x7f);
        v >>= 7;
        if (v)
            byte |= 0x80;
        out.push_back(byte);
    } while (v);
}
inline void sleb(std::vector<uint8_t>& out, int32_t v) {
    bool more = true;
    while (more) {
        uint8_t byte = static_cast<uint8_t>(v & 0x7f);
        v >>= 7;
        if ((v == 0 && !(byte & 0x40)) || (v == -1 && (byte & 0x40)))
            more = false;
        else
            byte |= 0x80;
        out.push_back(byte);
    }
}
inline void align(std::vector<uint8_t>& out, size_t alignment) {
    while (out.size() % alignment)
        out.push_back(0);
}
} // namespace detail

// ---------------------------------------------------------------------------
// Code builder
// ---------------------------------------------------------------------------

inline void DexBuilder::Code::label(const std::string& name) {
    Insn insn;
    insn.op = 0xfe; // pseudo: label marker (never emitted)
    insn.text = name;
    insn.payload = false;
    insns_.push_back(insn);
}

inline void DexBuilder::Code::emit(Insn insn) {
    insns_.push_back(std::move(insn));
    // Width bookkeeping only needs to be approximate here; build() recomputes.
    pc_ += 1;
}

inline void DexBuilder::Code::nop() {
    Insn i;
    i.op = 0x00;
    emit(i);
}

inline void DexBuilder::Code::move(int dst, int src) {
    Insn i;
    i.op = 0x01;
    i.a = dst;
    i.b = src;
    emit(i);
}

inline void DexBuilder::Code::move_object(int dst, int src) {
    Insn i;
    i.op = 0x07;
    i.a = dst;
    i.b = src;
    emit(i);
}

inline void DexBuilder::Code::move_result(int dst) {
    Insn i;
    i.op = 0x0a;
    i.a = dst;
    emit(i);
}

inline void DexBuilder::Code::move_result_object(int dst) {
    Insn i;
    i.op = 0x0c;
    i.a = dst;
    emit(i);
}

inline void DexBuilder::Code::move_exception(int dst) {
    Insn i;
    i.op = 0x0d;
    i.a = dst;
    emit(i);
}

inline void DexBuilder::Code::const4(int dst, int value) {
    if (value < -8 || value > 7)
        throw std::runtime_error("dex builder: const/4 literal out of range, use const16");
    Insn i;
    i.op = 0x12;
    i.a = dst;
    i.literal = value;
    emit(i);
}

inline void DexBuilder::Code::const16(int dst, int value) {
    Insn i;
    i.op = 0x13;
    i.a = dst;
    i.literal = value;
    emit(i);
}

inline void DexBuilder::Code::const32(int dst, int32_t value) {
    Insn i;
    i.op = 0x14;
    i.a = dst;
    i.literal = value;
    emit(i);
}

inline void DexBuilder::Code::const_wide(int dst, int64_t value) {
    Insn i;
    i.op = 0x18;
    i.a = dst;
    i.literal64 = value;
    emit(i);
}

inline void DexBuilder::Code::const_string(int dst, const std::string& text) {
    Insn i;
    i.op = 0x1a;
    i.a = dst;
    i.text = text;
    emit(i);
}

inline void DexBuilder::Code::const_class(int dst, const std::string& type) {
    Insn i;
    i.op = 0x1c;
    i.a = dst;
    i.text = type;
    emit(i);
}

inline void DexBuilder::Code::return_void() {
    Insn i;
    i.op = 0x0e;
    emit(i);
}

inline void DexBuilder::Code::return_int(int src) {
    Insn i;
    i.op = 0x0f;
    i.a = src;
    emit(i);
}

inline void DexBuilder::Code::return_object(int src) {
    Insn i;
    i.op = 0x11;
    i.a = src;
    emit(i);
}

inline void DexBuilder::Code::throw_object(int src) {
    Insn i;
    i.op = 0x27;
    i.a = src;
    emit(i);
}

inline void DexBuilder::Code::check_cast(int reg, const std::string& type) {
    Insn i;
    i.op = 0x1f;
    i.a = reg;
    i.text = type;
    emit(i);
}

inline void DexBuilder::Code::instance_of(int dst, int src, const std::string& type) {
    Insn i;
    i.op = 0x20;
    i.a = dst;
    i.b = src;
    i.text = type;
    emit(i);
}

inline void DexBuilder::Code::new_instance(int dst, const std::string& type) {
    Insn i;
    i.op = 0x22;
    i.a = dst;
    i.text = type;
    emit(i);
}

inline void DexBuilder::Code::new_array(int dst, int size_reg, const std::string& type) {
    Insn i;
    i.op = 0x23;
    i.a = dst;
    i.b = size_reg;
    i.text = type;
    emit(i);
}

inline void DexBuilder::Code::array_length(int dst, int array_reg) {
    Insn i;
    i.op = 0x21;
    i.a = dst;
    i.b = array_reg;
    emit(i);
}

inline void DexBuilder::Code::aget(int dst, int array, int index) {
    Insn i;
    i.op = 0x44;
    i.a = dst;
    i.b = array;
    i.c = index;
    emit(i);
}

inline void DexBuilder::Code::aput(int src, int array, int index) {
    Insn i;
    i.op = 0x4b;
    i.a = src;
    i.b = array;
    i.c = index;
    emit(i);
}

inline void DexBuilder::Code::aget_object(int dst, int array, int index) {
    Insn i;
    i.op = 0x46;
    i.a = dst;
    i.b = array;
    i.c = index;
    emit(i);
}

inline void DexBuilder::Code::aput_object(int src, int array, int index) {
    Insn i;
    i.op = 0x4d;
    i.a = src;
    i.b = array;
    i.c = index;
    emit(i);
}

inline void DexBuilder::Code::iget(int dst, int object, FieldRef field) {
    Insn i;
    i.op = 0x52;
    i.a = dst;
    i.b = object;
    i.ref = field.id;
    emit(i);
}

inline void DexBuilder::Code::iput(int src, int object, FieldRef field) {
    Insn i;
    i.op = 0x59;
    i.a = src;
    i.b = object;
    i.ref = field.id;
    emit(i);
}

inline void DexBuilder::Code::sget(int dst, FieldRef field) {
    Insn i;
    i.op = 0x60;
    i.a = dst;
    i.ref = field.id;
    emit(i);
}

inline void DexBuilder::Code::sput(int src, FieldRef field) {
    Insn i;
    i.op = 0x67;
    i.a = src;
    i.ref = field.id;
    emit(i);
}

inline void DexBuilder::Code::goto_(const std::string& target) {
    Insn i;
    i.op = 0x28;
    i.text = target;
    emit(i);
}

#define PS5DROID_IF_OP(name, opcode)                                                               \
    inline void DexBuilder::Code::name(int left, int right, const std::string& target) {           \
        Insn i;                                                                                    \
        i.op = opcode;                                                                             \
        i.a = left;                                                                                \
        i.b = right;                                                                               \
        i.text = target;                                                                           \
        emit(i);                                                                                   \
    }
PS5DROID_IF_OP(if_eq, 0x32)
PS5DROID_IF_OP(if_ne, 0x33)
PS5DROID_IF_OP(if_lt, 0x34)
PS5DROID_IF_OP(if_ge, 0x35)
PS5DROID_IF_OP(if_gt, 0x36)
PS5DROID_IF_OP(if_le, 0x37)
#undef PS5DROID_IF_OP

#define PS5DROID_IFZ_OP(name, opcode)                                                              \
    inline void DexBuilder::Code::name(int value, const std::string& target) {                     \
        Insn i;                                                                                    \
        i.op = opcode;                                                                             \
        i.a = value;                                                                               \
        i.text = target;                                                                           \
        emit(i);                                                                                   \
    }
PS5DROID_IFZ_OP(if_eqz, 0x38)
PS5DROID_IFZ_OP(if_nez, 0x39)
PS5DROID_IFZ_OP(if_ltz, 0x3a)
PS5DROID_IFZ_OP(if_gtz, 0x3c)
#undef PS5DROID_IFZ_OP

#define PS5DROID_BIN_OP(name, opcode)                                                              \
    inline void DexBuilder::Code::name(int dst, int left, int right) {                             \
        Insn i;                                                                                    \
        i.op = opcode;                                                                             \
        i.a = dst;                                                                                 \
        i.b = left;                                                                                \
        i.c = right;                                                                               \
        emit(i);                                                                                   \
    }
PS5DROID_BIN_OP(add_int, 0x90)
PS5DROID_BIN_OP(sub_int, 0x91)
PS5DROID_BIN_OP(mul_int, 0x92)
PS5DROID_BIN_OP(div_int, 0x93)
PS5DROID_BIN_OP(rem_int, 0x94)
PS5DROID_BIN_OP(and_int, 0x95)
PS5DROID_BIN_OP(or_int, 0x96)
PS5DROID_BIN_OP(xor_int, 0x97)
PS5DROID_BIN_OP(add_long, 0x9b)
PS5DROID_BIN_OP(cmp_long, 0x31)
#undef PS5DROID_BIN_OP

inline void DexBuilder::Code::add_int_lit8(int dst, int left, int literal) {
    Insn i;
    i.op = 0xd8;
    i.a = dst;
    i.b = left;
    i.literal = literal;
    emit(i);
}

inline void DexBuilder::Code::mul_int_lit8(int dst, int left, int literal) {
    Insn i;
    i.op = 0xda;
    i.a = dst;
    i.b = left;
    i.literal = literal;
    emit(i);
}

inline void DexBuilder::Code::shl_int_lit8(int dst, int left, int literal) {
    Insn i;
    i.op = 0xe0;
    i.a = dst;
    i.b = left;
    i.literal = literal;
    emit(i);
}

inline void DexBuilder::Code::int_to_long(int dst, int src) {
    Insn i;
    i.op = 0x81;
    i.a = dst;
    i.b = src;
    emit(i);
}

inline void DexBuilder::Code::long_to_int(int dst, int src) {
    Insn i;
    i.op = 0x84;
    i.a = dst;
    i.b = src;
    emit(i);
}

inline void DexBuilder::Code::invoke_static(const std::vector<int>& registers, MethodRef method) {
    Insn i;
    i.op = 0x71;
    i.regs = registers;
    i.ref = method.id;
    emit(i);
}

inline void DexBuilder::Code::invoke_virtual(const std::vector<int>& registers, MethodRef method) {
    Insn i;
    i.op = 0x6e;
    i.regs = registers;
    i.ref = method.id;
    emit(i);
}

inline void DexBuilder::Code::invoke_direct(const std::vector<int>& registers, MethodRef method) {
    Insn i;
    i.op = 0x70;
    i.regs = registers;
    i.ref = method.id;
    emit(i);
}

inline void DexBuilder::Code::invoke_super(const std::vector<int>& registers, MethodRef method) {
    Insn i;
    i.op = 0x6f;
    i.regs = registers;
    i.ref = method.id;
    emit(i);
}

inline void DexBuilder::Code::packed_switch(int reg, int32_t first_key,
                                            const std::vector<std::string>& targets) {
    Insn i;
    i.op = 0x2b;
    i.a = reg;
    i.literal = first_key;
    i.labels = targets;
    i.payload = true;
    emit(i);
}

inline void DexBuilder::Code::fill_array_data(int array_reg, const std::vector<int32_t>& values) {
    Insn i;
    i.op = 0x26;
    i.a = array_reg;
    i.data = values;
    i.payload = true;
    emit(i);
}

inline void DexBuilder::Code::try_catch(const std::string& start, const std::string& end,
                                        const std::string& type, const std::string& handler) {
    Try entry;
    entry.start = start;
    entry.end = end;
    entry.handlers.emplace_back(type, handler);
    tries_.push_back(std::move(entry));
}

inline void DexBuilder::Code::try_catch_all(const std::string& start, const std::string& end,
                                            const std::string& handler) {
    Try entry;
    entry.start = start;
    entry.end = end;
    entry.catch_all = handler;
    tries_.push_back(std::move(entry));
}

inline void DexBuilder::Code::raw(const std::vector<uint16_t>& words) {
    Insn i;
    i.raw_words = words;
    i.op = 0xff; // marker: raw words
    emit(i);
}

// ---------------------------------------------------------------------------
// Table registration
// ---------------------------------------------------------------------------

inline int DexBuilder::intern(std::vector<std::string>& table, const std::string& value) {
    for (size_t i = 0; i < table.size(); ++i)
        if (table[i] == value)
            return static_cast<int>(i);
    table.push_back(value);
    return static_cast<int>(table.size() - 1);
}

inline int DexBuilder::str(const std::string& value) {
    return intern(strings_, value);
}

inline int DexBuilder::type(const std::string& descriptor) {
    for (size_t i = 0; i < types_.size(); ++i)
        if (types_[i] == descriptor)
            return static_cast<int>(i);
    types_.push_back(descriptor);
    type_string_ids_.push_back(str(descriptor));
    return static_cast<int>(types_.size() - 1);
}

inline int DexBuilder::proto(const std::string& return_type,
                             const std::vector<std::string>& params) {
    ProtoDef def;
    def.return_type = type(return_type);
    for (const auto& param : params)
        def.params.push_back(type(param));
    for (size_t i = 0; i < protos_.size(); ++i) {
        if (protos_[i].return_type != def.return_type || protos_[i].params != def.params)
            continue;
        return static_cast<int>(i);
    }
    std::string shorty;
    auto shorty_char = [](const std::string& descriptor) {
        return descriptor.empty() ? 'L' : descriptor[0];
    };
    shorty.push_back(shorty_char(types_[static_cast<size_t>(def.return_type)]));
    for (int param : def.params)
        shorty.push_back(shorty_char(types_[static_cast<size_t>(param)]));
    def.shorty = str(shorty);
    protos_.push_back(std::move(def));
    return static_cast<int>(protos_.size() - 1);
}

inline int DexBuilder::field(const std::string& owner, const std::string& name,
                             const std::string& field_type) {
    FieldDef def;
    def.owner = type(owner);
    def.name = str(name);
    def.type = type(field_type);
    for (size_t i = 0; i < fields_.size(); ++i)
        if (fields_[i].owner == def.owner && fields_[i].name == def.name &&
            fields_[i].type == def.type)
            return static_cast<int>(i);
    fields_.push_back(std::move(def));
    return static_cast<int>(fields_.size() - 1);
}

inline int DexBuilder::method(const std::string& owner, const std::string& name,
                              const std::string& return_type,
                              const std::vector<std::string>& params) {
    MethodDef def;
    def.owner = type(owner);
    def.name = str(name);
    def.proto = proto(return_type, params);
    for (size_t i = 0; i < methods_.size(); ++i)
        if (methods_[i].owner == def.owner && methods_[i].name == def.name &&
            methods_[i].proto == def.proto)
            return static_cast<int>(i);
    methods_.push_back(std::move(def));
    return static_cast<int>(methods_.size() - 1);
}

inline void DexBuilder::class_def(const std::string& descriptor, const std::string& superclass,
                                  const std::vector<std::pair<int, uint32_t>>& instance_fields,
                                  const std::vector<std::pair<int, uint32_t>>& static_fields,
                                  const std::vector<MethodSpec>& direct,
                                  const std::vector<MethodSpec>& virtuals) {
    ClassDef def;
    def.descriptor = type(descriptor);
    def.superclass = superclass.empty() ? -1 : type(superclass);
    def.instance_fields = instance_fields;
    def.static_fields = static_fields;
    def.direct = direct;
    def.virtuals = virtuals;
    classes_.push_back(std::move(def));
}

inline void DexBuilder::static_int(int field_id, int32_t value) {
    EncodedValue encoded;
    encoded.kind = 0x04;
    encoded.int_value = value;
    classes_.back().static_values.emplace_back(field_id, encoded);
}

inline void DexBuilder::static_string(int field_id, const std::string& value) {
    EncodedValue encoded;
    encoded.kind = 0x17;
    encoded.text = value;
    classes_.back().static_values.emplace_back(field_id, encoded);
}

inline void DexBuilder::static_boolean(int field_id, bool value) {
    EncodedValue encoded;
    encoded.kind = 0x1f;
    encoded.int_value = value ? 1 : 0;
    classes_.back().static_values.emplace_back(field_id, encoded);
}

inline void DexBuilder::static_null(int field_id) {
    EncodedValue encoded;
    encoded.kind = 0x1e;
    classes_.back().static_values.emplace_back(field_id, encoded);
}

} // namespace dextest
