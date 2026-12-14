// Host-only interpreter for a straight-line Android Activity and a small view hierarchy.
#include "android/activity_host.h"

#include <algorithm>
#include <cstring>
#include <stdexcept>

#include "android/apk_archive.h"
#include "android/image_manager.h"

namespace ps5droid::android {
namespace {
constexpr size_t kDexLimit = 8 * 1024 * 1024;
constexpr char kActivity[] = "Landroid/app/Activity;";
constexpr char kText[] = "Landroid/widget/TextView;";
constexpr char kLayout[] = "Landroid/widget/LinearLayout;";
constexpr char kCreate[] = "onCreate(Landroid/os/Bundle;)V";

void require(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}

struct Method {
    std::string owner, signature;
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

    // Restrict class layout so no static initializers, fields or overrides are skipped.
    std::pair<size_t, size_t> entry_points(const std::string& owner) const {
        require(bytes.size() >= 112 && bytes.size() <= kDexLimit &&
                    std::memcmp(bytes.data(), "dex\n035\0", 8) == 0 && dword(32) == bytes.size() &&
                    dword(36) == 112 && dword(40) == 0x12345678,
                "expected little-endian DEX 035");
        require(dword(96) == 1, "expected one DEX class");
        size_t def = row(96, 32, 0);
        require(type(dword(def)) == owner && type(dword(def + 8)) == kActivity,
                "manifest Activity does not match DEX class or superclass");
        size_t p = dword(def + 24);
        require(p && uleb(p) == 0 && uleb(p) == 0 && uleb(p) == 1 && uleb(p) == 1,
                "expected only a constructor and onCreate");
        auto code = [&](const char* signature) {
            auto m = method(uleb(p)); // first method in each list has absolute index
            require(m.owner == owner && m.signature == signature && !(uleb(p) & 0x508),
                    "unexpected Activity method or flags");
            size_t offset = uleb(p);
            require(offset >= 112 && offset % 4 == 0, "invalid code offset");
            return offset;
        };
        return {code("<init>()V"), code(kCreate)};
    }
};

enum class Kind { Empty, Activity, Bundle, String, Integer, NewView, View };
struct Register {
    Kind kind = Kind::Empty;
    std::string text;
    unsigned value = 0; // View index or const/4 bits.
};

struct View {
    bool layout;
    bool vertical = false;
    bool parented = false;
    std::string text;
    std::vector<unsigned> children;
};

struct Frame {
    const Dex& dex;
    const std::string& owner;
    ActivityResult& result;

    void execute(size_t code, bool constructor) {
        unsigned count = dex.word(code), inputs = constructor ? 1 : 2;
        require(count >= inputs && count <= 16 && dex.word(code + 2) == inputs &&
                    dex.word(code + 6) == 0,
                "unsupported DEX frame");
        std::vector<Register> regs(count);
        regs[count - inputs].kind = Kind::Activity;
        if (!constructor)
            regs.back().kind = Kind::Bundle;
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
        // Registers can be reused while attached views remain live.
        std::vector<View> views;
        constexpr unsigned limit = 32;
        unsigned root = limit;
        bool super = false;
        while (pc < end) {
            unsigned ins = next(), op = ins & 255, a = ins >> 8;
            if (op == 0x0e) { // return-void
                require(!a && pc == end && super && (constructor || root != limit),
                        "incomplete Activity lifecycle");
                if (!constructor) {
                    const auto& content = views[root];
                    if (!content.layout)
                        result.text = content.text;
                    else {
                        for (size_t i = 0; i < content.children.size(); ++i) {
                            if (i)
                                result.text += content.vertical ? "\n" : " ";
                            result.text += views[content.children[i]].text;
                        }
                    }
                }
                return;
            }
            if (op == 0x12 && !constructor) { // const/4
                reg(a & 15) = {Kind::Integer, {}, a >> 4};
                continue;
            }
            if (op == 0x1a && !constructor) { // const-string
                reg(a) = {Kind::String, dex.string_at(next())};
                continue;
            }
            if (op == 0x22 && !constructor) { // new-instance
                auto type = dex.type(next());
                require(views.size() < limit && (type == kText || type == kLayout),
                        "unsupported view or view limit exceeded");
                reg(a) = {Kind::NewView, {}, static_cast<unsigned>(views.size())};
                views.push_back({type == kLayout, false, false, {}, {}});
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
                       m.owner == (views[self.value].layout ? kLayout : kText) &&
                       m.signature == "<init>(Landroid/content/Context;)V") {
                self.kind = Kind::View;
            } else if (op == 0x6e && self.kind == Kind::View && arg.kind == Kind::String &&
                       !views[self.value].layout && m.owner == kText &&
                       m.signature == "setText(Ljava/lang/CharSequence;)V") {
                views[self.value].text = arg.text;
            } else if (op == 0x6e && self.kind == Kind::View && views[self.value].layout &&
                       m.owner == kLayout) {
                auto& layout = views[self.value];
                if (m.signature == "setOrientation(I)V" && arg.kind == Kind::Integer &&
                    arg.value <= 1)
                    layout.vertical = arg.value == 1;
                else if (m.signature == "addView(Landroid/view/View;)V" && arg.kind == Kind::View) {
                    auto& child = views[arg.value];
                    require(!child.layout && !child.parented && arg.value != root,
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

ActivityResult interpret_activity(const std::vector<uint8_t>& bytes, const std::string& name) {
    try {
        std::string owner = "L" + name + ";";
        std::replace(owner.begin(), owner.end(), '.', '/');
        Dex dex{bytes};
        auto [ctor, create] = dex.entry_points(owner);
        ActivityResult result{name, {}, {}, {}};
        Frame frame{dex, owner, result};
        frame.execute(ctor, true);
        frame.execute(create, false);
        return result;
    } catch (const std::runtime_error& e) {
        return {{}, {}, {}, e.what()};
    }
}

ActivityResult run_activity(const std::string& path) {
    std::string error;
    auto archive = ApkArchive::open(path, &error);
    std::vector<uint8_t> xml, dex;
    if (!archive || !archive->read_entry("AndroidManifest.xml", &xml, 256 * 1024, &error) ||
        !archive->read_entry("classes.dex", &dex, kDexLimit, &error))
        return {{}, {}, {}, error};
    auto manifest = parse_binary_axml(xml.data(), xml.size());
    std::string name = manifest.activity_name;
    if (!manifest.ok || manifest.package_name.empty() || manifest.activity_count != 1 ||
        name.empty() || archive->has_entry("classes2.dex"))
        return {{}, {}, {}, "expected a single named Activity and one DEX file"};
    if (name.front() == '.')
        name = manifest.package_name + name;
    else if (name.find('.') == std::string::npos)
        name = manifest.package_name + "." + name;
    return interpret_activity(dex, name);
}
} // namespace ps5droid::android
