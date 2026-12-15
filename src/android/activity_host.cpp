// Portable interpreter for an interactive Android Activity and a small view hierarchy.
#include "android/activity_host.h"

#include <algorithm>
#include <cstring>
#include <map>
#include <stdexcept>

#include "android/apk_archive.h"
#include "android/image_manager.h"

namespace ps5droid::android {
namespace {
constexpr size_t kDexLimit = 8 * 1024 * 1024;
constexpr char kActivity[] = "Landroid/app/Activity;";
constexpr char kText[] = "Landroid/widget/TextView;";
constexpr char kLayout[] = "Landroid/widget/LinearLayout;";
constexpr char kButton[] = "Landroid/widget/Button;";
constexpr char kClick[] = "onClick(Landroid/view/View;)V";
constexpr char kCreate[] = "onCreate(Landroid/os/Bundle;)V";

void require(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}

struct Method {
    std::string owner, signature;
};

enum class Kind { Empty, Activity, Bundle, String, Integer, NewView, View };
struct Register {
    Kind kind = Kind::Empty;
    std::string text;
    uint32_t value = 0; // View index or Java int bits.
};

struct View {
    std::string type;
    bool listener = false;
    bool vertical = false;
    bool parented = false;
    std::string text;
    std::vector<unsigned> children;
};

struct Field {
    std::string type;
    Register value;
};
struct Program {
    size_t constructor = 0, create = 0, click = 0;
    std::map<unsigned, Field> fields;
};

// DEX 035 uses byte offsets, except for instruction counts (16-bit units).
struct Dex {
    const std::vector<uint8_t>& bytes;

    void check(size_t pos, size_t count) const {
        require(pos <= bytes.size() && count <= bytes.size() - pos, "truncated DEX data");
    }
    uint16_t word(size_t pos) const {
        check(pos, 2);
        return bytes[pos] | (bytes[pos + 1] << 8);
    }
    uint32_t dword(size_t pos) const { return word(pos) | (uint32_t(word(pos + 2)) << 16); }
    uint32_t uleb(size_t& pos) const {
        uint32_t value = 0;
        for (unsigned shift = 0; shift <= 28; shift += 7) {
            check(pos, 1);
            uint8_t b = bytes[pos++];
            require(shift != 28 || b < 16, "invalid DEX ULEB128");
            value |= uint32_t(b & 127) << shift;
            if (!(b & 128))
                return value;
        }
        throw std::runtime_error("invalid DEX ULEB128");
    }
    size_t row(size_t header, size_t stride, size_t id) const {
        size_t count = dword(header), base = dword(header + 4);
        require(id < count && base >= 112 && count <= bytes.size() / stride,
                "invalid DEX table index");
        check(base, count * stride);
        return base + stride * id;
    }
    std::string string_at(uint32_t id) const {
        size_t pos = dword(row(56, 4, id));
        size_t n = uleb(pos);
        require(n <= 1024, "DEX string too long");
        // DEX modified UTF-8 counts UTF-16 units. Supplementary characters
        // arrive as two encoded surrogates and need one UTF-8 sequence.
        auto byte = [&]() {
            check(pos, 1);
            return bytes[pos++];
        };
        auto continuation = [&]() {
            unsigned b = byte();
            require((b & 0xc0) == 0x80, "invalid DEX continuation byte");
            return b & 63;
        };
        auto unit = [&]() -> unsigned {
            unsigned b = byte();
            if (b < 128)
                return b;
            require(b >= 0xc2 && b < 0xf0, "invalid DEX string encoding");
            if (b < 0xe0)
                return ((b & 31) << 6) | continuation();
            unsigned hi = continuation();
            unsigned u = ((b & 15) << 12) | (hi << 6) | continuation();
            require(u >= 0x800, "overlong DEX string encoding");
            return u;
        };
        std::string out;
        auto tail = [&](unsigned u) { out.push_back(static_cast<char>(0x80 | (u & 63))); };
        for (size_t i = 0; i < n; ++i) {
            unsigned u = unit();
            require(u >= 32 && (u < 127 || u >= 160), "control character in DEX string");
            if (u >= 0xd800 && u <= 0xdfff) {
                require(u < 0xdc00 && ++i < n, "unpaired DEX surrogate");
                unsigned low = unit();
                require(low >= 0xdc00 && low <= 0xdfff, "unpaired DEX surrogate");
                u = 0x10000 + ((u - 0xd800) << 10) + (low - 0xdc00);
            }
            if (u < 128) {
                out.push_back(static_cast<char>(u));
                continue;
            }
            if (u >= 0x10000) {
                out.push_back(static_cast<char>(0xf0 | (u >> 18)));
                tail(u >> 12);
            } else if (u >= 0x800)
                out.push_back(static_cast<char>(0xe0 | (u >> 12)));
            else
                out.push_back(static_cast<char>(0xc0 | (u >> 6)));
            if (u >= 0x800)
                tail(u >> 6);
            tail(u);
        }
        require(byte() == 0, "unterminated DEX string");
        return out;
    }
    std::string type(uint32_t id) const { return string_at(dword(row(64, 4, id))); }
    Method method(uint32_t id) const {
        size_t m = row(88, 8, id), proto = row(72, 12, word(m + 2));
        std::string sig = string_at(dword(m + 4)) + "(";
        size_t params = dword(proto + 8);
        if (params) {
            require(dword(params) == 1, "unsupported method arity");
            sig += type(word(params + 4));
        }
        return {type(word(m)), sig + ")" + type(dword(proto + 4))};
    }

    Program entry_points(const std::string& owner) const {
        require(bytes.size() >= 112 && bytes.size() <= kDexLimit &&
                    std::memcmp(bytes.data(), "dex\n035\0", 8) == 0 && dword(32) == bytes.size() &&
                    dword(36) == 112 && dword(40) == 0x12345678,
                "expected little-endian DEX 035");
        require(dword(96) == 1, "expected one DEX class");
        size_t def = row(96, 32, 0);
        require(type(dword(def)) == owner && type(dword(def + 8)) == kActivity,
                "manifest Activity does not match DEX class or superclass");
        size_t p = dword(def + 24);
        require(p && uleb(p) == 0, "static fields are unsupported");
        unsigned fields = uleb(p), direct = uleb(p), virtuals = uleb(p);
        require(fields <= 64 && direct == 1 && (virtuals == 1 || virtuals == 2),
                "unsupported Activity class layout");
        Program program;
        // Each encoded field/method list independently delta-encodes its IDs.
        auto index = [&](unsigned previous, unsigned position) {
            unsigned delta = uleb(p);
            require((!position || delta) && delta <= 65535 - previous, "invalid DEX member index");
            return previous + delta;
        };
        unsigned id = 0;
        for (unsigned n = 0; n < fields; ++n) {
            id = index(id, n);
            size_t f = row(80, 8, id);
            require(type(word(f)) == owner && !(uleb(p) & 8), "unexpected field owner or flags");
            auto t = type(word(f + 2));
            require(t == "I" || t == "Z" || t == kButton || t == kText || t == kLayout,
                    "unsupported Activity field type");
            Field field{t, {}};
            if (t == "I" || t == "Z")
                field.value.kind = Kind::Integer;
            program.fields.emplace(id, field);
        }
        auto code = [&](unsigned method_id, const char* expected) {
            auto m = method(method_id);
            require(m.owner == owner && m.signature == expected && !(uleb(p) & 0x508),
                    "unexpected Activity method or flags");
            size_t offset = uleb(p);
            require(offset >= 112 && offset % 4 == 0, "invalid code offset");
            return offset;
        };
        program.constructor = code(index(0, 0), "<init>()V");
        id = 0;
        for (unsigned n = 0; n < virtuals; ++n) {
            id = index(id, n);
            if (method(id).signature == kClick && !program.click)
                program.click = code(id, kClick);
            else {
                require(!program.create, "duplicate onCreate");
                program.create = code(id, kCreate);
            }
        }
        require(program.create, "missing onCreate");
        require(program.constructor != program.create && program.click != program.create &&
                    program.click != program.constructor,
                "overlapping Activity entry points");
        return program;
    }
};

// Validate forward branch destinations against instruction boundaries before execution.
// Back edges are intentionally unsupported so a callback always terminates.
unsigned width(unsigned op) {
    switch (op) {
    case 0x0c:
    case 0x0e:
    case 0x12:
    case 0x28:
    case 0xb0:
    case 0xb1:
    case 0xb2:
        return 1;
    case 0x13:
    case 0x1a:
    case 0x22:
    case 0x32:
    case 0x33:
    case 0x38:
    case 0x39:
    case 0x52:
    case 0x54:
    case 0x55:
    case 0x59:
    case 0x5b:
    case 0x5c:
    case 0x90:
    case 0x91:
    case 0x92:
    case 0xd8:
    case 0xdf:
        return 2;
    case 0x6e:
    case 0x6f:
    case 0x70:
    case 0x71:
        return 3;
    default:
        throw std::runtime_error("unsupported DEX opcode " + std::to_string(op));
    }
}

struct Session {
    const Dex& dex;
    const std::string& owner;
    ActivityResult& result;
    Program program;
    std::vector<View> views;
    static constexpr unsigned limit = 32;
    unsigned root = limit;

    unsigned present(const ActivityInput& input) {
        result.text.clear();
        result.widgets.clear();
        const auto& content = views.at(root);
        result.vertical = content.vertical;
        std::vector<unsigned> actions;
        auto append = [&](unsigned id) {
            const auto& v = views.at(id);
            if (!result.widgets.empty())
                result.text += content.vertical ? "\n" : " ";
            result.text += v.text;
            if (v.listener)
                actions.push_back(id);
            result.widgets.push_back({v.text,
                                      v.listener ? static_cast<unsigned>(actions.size()) : 0,
                                      v.type == kButton});
        };
        if (content.type == kLayout)
            for (unsigned id : content.children)
                append(id);
        else
            append(root);
        unsigned choice = input ? input(result) : 0;
        require(choice <= actions.size(), "button number is not available");
        return choice ? actions[choice - 1] : limit;
    }

    void run(const ActivityInput& input) {
        execute(program.constructor);
        execute(program.create);
        for (;;) {
            unsigned target = present(input);
            if (target == limit)
                return;
            execute(program.click, target);
        }
    }

    void execute(size_t code, unsigned target = limit) {
        bool constructor = code == program.constructor;
        bool callback = target != limit;
        unsigned count = dex.word(code), inputs = constructor ? 1 : 2;
        require(count >= inputs && count <= 16 && dex.word(code + 2) == inputs &&
                    dex.word(code + 6) == 0,
                "unsupported DEX frame");
        std::vector<Register> regs(count);
        regs[count - inputs].kind = Kind::Activity;
        if (!constructor)
            regs.back() =
                callback ? Register{Kind::View, {}, target} : Register{Kind::Bundle, {}, 0};
        size_t units = dex.dword(code + 12);
        require(units && units <= 256, "invalid DEX instruction count");
        size_t pc = code + 16, end = pc + 2 * units;
        dex.check(pc, 2 * units);
        auto next = [&]() {
            require(pc < end, "truncated DEX instruction");
            pc += 2;
            return dex.word(pc - 2);
        };
        auto reg = [&](unsigned i) -> Register& {
            require(i < count, "invalid DEX register");
            return regs[i];
        };
        size_t start = pc;
        std::vector<bool> boundary(units);
        for (size_t i = 0; i < units;) {
            boundary[i] = true;
            i += width(dex.word(start + 2 * i) & 255);
            require(i <= units, "truncated DEX instruction");
        }
        bool super = callback;
        while (pc < end) {
            size_t here = pc;
            unsigned ins = next(), op = ins & 255, a = ins >> 8;
            auto branch = [&](unsigned delta) {
                size_t unit = (here - start) / 2 + delta;
                require(delta && unit < units && boundary[unit] &&
                            dex.word(start + 2 * unit) % 256 != 0x0c,
                        "invalid branch target");
                pc = start + 2 * unit;
            };
            if (op == 0x0e) {
                require(!a && super && (constructor || root != limit),
                        "incomplete Activity lifecycle");
                return;
            }
            if (op == 0x28) {
                require(a < 128, "backward branch unsupported");
                branch(a);
                continue;
            }
            if (op == 0x32 || op == 0x33 || op == 0x38 || op == 0x39) {
                unsigned delta = next();
                bool equal;
                if (op < 0x38) {
                    const auto& left = reg(a & 15);
                    const auto& right = reg(a >> 4);
                    require(left.kind == right.kind &&
                                (left.kind == Kind::View || left.kind == Kind::Integer),
                            "invalid comparison");
                    equal = left.value == right.value;
                } else {
                    require(reg(a).kind == Kind::Integer, "expected integer condition");
                    equal = reg(a).value == 0;
                }
                if (equal == (op == 0x32 || op == 0x38))
                    branch(delta);
                continue;
            }
            if (op >= 0x52 && op <= 0x5c) {
                auto it = program.fields.find(next());
                require(it != program.fields.end() && reg(a >> 4).kind == Kind::Activity,
                        "invalid Activity field");
                Field& f = it->second;
                auto& r = reg(a & 15);
                unsigned get = op >= 0x59 ? op - 7 : op;
                require(get == (f.type == "I"   ? 0x52u
                                : f.type == "Z" ? 0x55u
                                                : 0x54u),
                        "field opcode mismatch");
                if (op == get) {
                    require(f.value.kind != Kind::Empty, "uninitialized view field");
                    r = f.value;
                } else {
                    if (get == 0x54)
                        require(r.kind == Kind::View && views.at(r.value).type == f.type,
                                "invalid view field assignment");
                    else
                        require(r.kind == Kind::Integer && (get != 0x55 || r.value <= 1),
                                "invalid primitive field assignment");
                    f.value = r;
                }
                continue;
            }
            if (op == 0x13) {
                reg(a) = {Kind::Integer, {}, static_cast<uint32_t>(static_cast<int16_t>(next()))};
                continue;
            }
            bool twoAddress = op >= 0xb0 && op <= 0xb2;
            if (twoAddress || op == 0xd8 || op == 0xdf || (op >= 0x90 && op <= 0x92)) {
                // Normalize the compact /2addr form to the three-register instruction.
                unsigned operands;
                if (twoAddress) {
                    operands = (a & 15) | ((a >> 4) << 8);
                    a &= 15;
                    op -= 0x20;
                } else {
                    operands = next();
                }
                auto integer = [&](unsigned id) {
                    auto& r = reg(id);
                    require(r.kind == Kind::Integer, "expected integer operand");
                    return r.value;
                };
                uint32_t left = integer(operands & 255);
                uint32_t right = op >= 0xd8
                                     ? static_cast<uint32_t>(static_cast<int8_t>(operands >> 8))
                                     : integer(operands >> 8);
                // Dalvik int arithmetic wraps modulo 2^32.
                uint32_t value = left + right;
                if (op == 0xdf)
                    value = left ^ right;
                if (op == 0x91)
                    value = left - right;
                if (op == 0x92)
                    value = left * right;
                reg(a) = {Kind::Integer, {}, value};
                continue;
            }
            if (op == 0x71) {
                auto m = dex.method(next());
                unsigned args = next();
                require(a == 0x10 && dex.word(code + 4) >= 1 && m.owner == "Ljava/lang/Integer;" &&
                            m.signature == "toString(I)Ljava/lang/String;" &&
                            reg(args & 15).kind == Kind::Integer,
                        "unsupported static invocation");
                uint32_t bits = reg(args & 15).value;
                auto dest = next();
                require((dest & 255) == 0x0c, "expected move-result-object");
                reg(dest >> 8) = {Kind::String, std::to_string(static_cast<int32_t>(bits))};
                continue;
            }
            if (op == 0x12 && !constructor) { // const/4
                reg(a & 15) = {Kind::Integer, {}, (a >> 4) >= 8 ? (a >> 4) | 0xfffffff0u : a >> 4};
                continue;
            }
            if (op == 0x1a && !constructor) { // const-string
                reg(a) = {Kind::String, dex.string_at(next())};
                continue;
            }
            if (op == 0x22 && !constructor) { // new-instance
                auto type = dex.type(next());
                require(views.size() < limit &&
                            (type == kText || type == kLayout || type == kButton),
                        "unsupported view or view limit exceeded");
                reg(a) = {Kind::NewView, {}, static_cast<unsigned>(views.size())};
                views.push_back({type, false, false, false, {}, {}});
                continue;
            }
            if (op != 0x70 && op != 0x6f && op != 0x6e)
                throw std::runtime_error("unsupported DEX opcode " + std::to_string(op));
            // invoke-direct, invoke-super and invoke-virtual (format 35c).
            auto m = dex.method(next());
            if (!constructor && a == 0x10 && op == 0x6e)
                throw std::runtime_error("unsupported virtual call: " + m.owner + "->" +
                                         m.signature);
            require(a == (constructor ? 0x10 : 0x20) && dex.word(code + 4) >= inputs,
                    "invalid invoke register count");
            unsigned args = next();
            auto& self = reg(args & 15);
            if (constructor) {
                require(!super && op == 0x70 && self.kind == Kind::Activity &&
                            m.owner == kActivity && m.signature == "<init>()V",
                        "unsupported constructor");
                super = true;
                continue;
            }
            const auto& arg = reg((args >> 4) & 15);
            if (!super) {
                require(op == 0x6f && self.kind == Kind::Activity && arg.kind == Kind::Bundle &&
                            m.owner == kActivity && m.signature == kCreate,
                        "expected super.onCreate");
                super = true;
            } else if (op == 0x70 && self.kind == Kind::NewView && arg.kind == Kind::Activity &&
                       m.owner == views[self.value].type &&
                       m.signature == "<init>(Landroid/content/Context;)V") {
                self.kind = Kind::View;
            } else if (op == 0x6e && self.kind == Kind::View && arg.kind == Kind::Activity &&
                       views[self.value].type == kButton && m.owner == kButton &&
                       m.signature == "setOnClickListener(Landroid/view/View$OnClickListener;)V") {
                require(program.click, "missing onClick callback");
                views[self.value].listener = true;
            } else if (op == 0x6e && self.kind == Kind::View && arg.kind == Kind::String &&
                       views[self.value].type != kLayout && m.owner == views[self.value].type &&
                       m.signature == "setText(Ljava/lang/CharSequence;)V") {
                views[self.value].text = arg.text;
            } else if (op == 0x6e && self.kind == Kind::View && views[self.value].type == kLayout &&
                       m.owner == kLayout) {
                auto& layout = views[self.value];
                if (m.signature == "setOrientation(I)V" && arg.kind == Kind::Integer &&
                    arg.value <= 1)
                    layout.vertical = arg.value == 1;
                else if (m.signature == "addView(Landroid/view/View;)V" && arg.kind == Kind::View) {
                    auto& child = views[arg.value];
                    require(child.type != kLayout && !child.parented && arg.value != root,
                            "expected unattached TextView");
                    layout.children.push_back(arg.value);
                    child.parented = true;
                } else
                    throw std::runtime_error("unsupported LinearLayout call");
            } else if (op == 0x6e && self.kind == Kind::Activity &&
                       (m.owner == owner || m.owner == kActivity)) {
                if (m.signature == "setTitle(Ljava/lang/CharSequence;)V" &&
                    arg.kind == Kind::String)
                    result.title = arg.text;
                else if (m.signature == "setContentView(Landroid/view/View;)V" &&
                         arg.kind == Kind::View && !views[arg.value].parented)
                    root = arg.value;
                else
                    throw std::runtime_error("unsupported Activity call");
            } else
                throw std::runtime_error("unsupported DEX invocation");
        }
        throw std::runtime_error("missing return-void");
    }
};
} // namespace

ActivityResult interpret_activity(const std::vector<uint8_t>& bytes, const std::string& name,
                                  const ActivityInput& input) {
    try {
        std::string owner = "L" + name + ";";
        std::replace(owner.begin(), owner.end(), '.', '/');
        Dex dex{bytes};
        ActivityResult result;
        result.activity = name;
        Session session{dex, owner, result, dex.entry_points(owner), {}};
        session.run(input);
        return result;
    } catch (const std::runtime_error& e) {
        return {{}, {}, {}, e.what(), {}};
    }
}

ActivityResult run_activity(const std::string& path, const ActivityInput& input) {
    std::string error;
    auto archive = ApkArchive::open(path, &error);
    std::vector<uint8_t> xml, dex;
    if (!archive || !archive->read_entry("AndroidManifest.xml", &xml, 256 * 1024, &error) ||
        !archive->read_entry("classes.dex", &dex, kDexLimit, &error))
        return {{}, {}, {}, error, {}};
    if (archive->has_entry("classes2.dex"))
        return {{}, {}, {}, "expected one DEX file", {}};
    return run_activity_data(xml, dex, input);
}

ActivityResult run_activity_data(const std::vector<uint8_t>& xml, const std::vector<uint8_t>& dex,
                                 const ActivityInput& input) {
    auto manifest = parse_binary_axml(xml.data(), xml.size());
    std::string name = manifest.activity_name;
    if (!manifest.ok || manifest.package_name.empty() || manifest.activity_count != 1 ||
        name.empty())
        return {{}, {}, {}, "expected a single named Activity and one DEX file", {}};
    if (name.front() == '.')
        name = manifest.package_name + name;
    else if (name.find('.') == std::string::npos)
        name = manifest.package_name + "." + name;
    return interpret_activity(dex, name, input);
}
} // namespace ps5droid::android
