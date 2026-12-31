// PS5Droid - synthetic DEX builder (serializer).
#include "dex_builder.h"

#include <algorithm>
#include <cstring>
#include <numeric>

namespace dextest {

namespace {

using detail::align;
using detail::patch32;
using detail::put16;
using detail::put32;
using detail::put8;
using detail::sleb;
using detail::uleb;

uint32_t adler32(const uint8_t* data, size_t size) {
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < size; ++i) {
        a = (a + data[i]) % 65521u;
        b = (b + a) % 65521u;
    }
    return (b << 16) | a;
}

uint32_t width_of(uint8_t op) {
    switch (op) {
    case 0x01:
    case 0x04:
    case 0x07:
    case 0x0a:
    case 0x0b:
    case 0x0c:
    case 0x0d:
    case 0x0e:
    case 0x0f:
    case 0x10:
    case 0x11:
    case 0x12:
    case 0x21:
    case 0x27:
    case 0x28:
    case 0x81:
    case 0x84:
        return 1;
    case 0x02:
    case 0x05:
    case 0x08:
    case 0x13:
    case 0x16:
    case 0x1a:
    case 0x1c:
    case 0x1f:
    case 0x20:
    case 0x22:
    case 0x23:
    case 0x29:
    case 0x2d:
    case 0x2e:
    case 0x2f:
    case 0x30:
    case 0x31:
    case 0x32:
    case 0x33:
    case 0x34:
    case 0x35:
    case 0x36:
    case 0x37:
    case 0x38:
    case 0x39:
    case 0x3a:
    case 0x3b:
    case 0x3c:
    case 0x3d:
    case 0x44:
    case 0x45:
    case 0x46:
    case 0x47:
    case 0x48:
    case 0x49:
    case 0x4a:
    case 0x4b:
    case 0x4c:
    case 0x4d:
    case 0x4e:
    case 0x4f:
    case 0x50:
    case 0x51:
    case 0x52:
    case 0x53:
    case 0x54:
    case 0x55:
    case 0x56:
    case 0x57:
    case 0x58:
    case 0x59:
    case 0x5a:
    case 0x5b:
    case 0x5c:
    case 0x5d:
    case 0x5e:
    case 0x5f:
    case 0x60:
    case 0x61:
    case 0x62:
    case 0x63:
    case 0x64:
    case 0x65:
    case 0x66:
    case 0x67:
    case 0x68:
    case 0x69:
    case 0x6a:
    case 0x6b:
    case 0x6c:
    case 0x6d:
    case 0x90:
    case 0x91:
    case 0x92:
    case 0x93:
    case 0x94:
    case 0x95:
    case 0x96:
    case 0x97:
    case 0x98:
    case 0x99:
    case 0x9a:
    case 0x9b:
    case 0x9c:
    case 0x9d:
    case 0x9e:
    case 0x9f:
    case 0xa0:
    case 0xa1:
    case 0xa2:
    case 0xa3:
    case 0xa4:
    case 0xa5:
    case 0xa6:
    case 0xa7:
    case 0xa8:
    case 0xa9:
    case 0xaa:
    case 0xab:
    case 0xac:
    case 0xad:
    case 0xae:
    case 0xaf:
    case 0xb0:
    case 0xb1:
    case 0xb2:
    case 0xb3:
    case 0xb4:
    case 0xb5:
    case 0xb6:
    case 0xb7:
    case 0xb8:
    case 0xb9:
    case 0xba:
    case 0xbb:
    case 0xbc:
    case 0xbd:
    case 0xbe:
    case 0xbf:
    case 0xc0:
    case 0xc1:
    case 0xc2:
    case 0xc3:
    case 0xc4:
    case 0xc5:
    case 0xc6:
    case 0xc7:
    case 0xc8:
    case 0xc9:
    case 0xca:
    case 0xcb:
    case 0xcc:
    case 0xcd:
    case 0xce:
    case 0xcf:
    case 0xd0:
    case 0xd1:
    case 0xd2:
    case 0xd3:
    case 0xd4:
    case 0xd5:
    case 0xd6:
    case 0xd7:
    case 0xd8:
    case 0xd9:
    case 0xda:
    case 0xdb:
    case 0xdc:
    case 0xdd:
    case 0xde:
    case 0xdf:
    case 0xe0:
    case 0xe1:
    case 0xe2:
    case 0x7b:
    case 0x7c:
    case 0x7d:
    case 0x7e:
    case 0x7f:
    case 0x80:
    case 0x82:
    case 0x83:
    case 0x85:
    case 0x86:
    case 0x87:
    case 0x88:
    case 0x89:
    case 0x8a:
    case 0x8b:
    case 0x8c:
    case 0x8d:
    case 0x8e:
    case 0x8f:
        return 2;
    case 0x03:
    case 0x06:
    case 0x09:
    case 0x14:
    case 0x17:
    case 0x1b:
    case 0x26:
    case 0x2a:
    case 0x2b:
    case 0x2c:
    case 0x6e:
    case 0x6f:
    case 0x70:
    case 0x71:
    case 0x72:
        return 3;
    case 0x18:
        return 5;
    default:
        return 0;
    }
}

void put_string_data(std::vector<uint8_t>& out, const std::string& text) {
    // Modified UTF-8: BMP code points encode directly, supplementary pairs
    // arrive as two 3-byte surrogates. The builder accepts UTF-8 input.
    std::vector<uint16_t> units;
    for (size_t i = 0; i < text.size();) {
        unsigned char c = static_cast<unsigned char>(text[i]);
        uint32_t cp = 0;
        size_t length = 1;
        if (c < 0x80) {
            cp = c;
        } else if ((c & 0xe0) == 0xc0 && i + 1 < text.size()) {
            cp = ((c & 0x1f) << 6) | (text[i + 1] & 0x3f);
            length = 2;
        } else if ((c & 0xf0) == 0xe0 && i + 2 < text.size()) {
            cp = ((c & 0x0f) << 12) | ((text[i + 1] & 0x3f) << 6) | (text[i + 2] & 0x3f);
            length = 3;
        } else if ((c & 0xf8) == 0xf0 && i + 3 < text.size()) {
            cp = ((c & 0x07) << 18) | ((text[i + 1] & 0x3f) << 12) | ((text[i + 2] & 0x3f) << 6) |
                 (text[i + 3] & 0x3f);
            length = 4;
        } else {
            cp = '?';
        }
        i += length;
        if (cp >= 0x10000) {
            cp -= 0x10000;
            units.push_back(static_cast<uint16_t>(0xd800 + (cp >> 10)));
            units.push_back(static_cast<uint16_t>(0xdc00 + (cp & 0x3ff)));
        } else {
            units.push_back(static_cast<uint16_t>(cp));
        }
    }
    uleb(out, static_cast<uint32_t>(units.size()));
    for (uint16_t unit : units) {
        if (unit != 0 && unit < 0x80) {
            out.push_back(static_cast<uint8_t>(unit));
        } else if (unit < 0x800) {
            out.push_back(static_cast<uint8_t>(0xc0 | (unit >> 6)));
            out.push_back(static_cast<uint8_t>(0x80 | (unit & 0x3f)));
        } else {
            out.push_back(static_cast<uint8_t>(0xe0 | (unit >> 12)));
            out.push_back(static_cast<uint8_t>(0x80 | ((unit >> 6) & 0x3f)));
            out.push_back(static_cast<uint8_t>(0x80 | (unit & 0x3f)));
        }
    }
    out.push_back(0);
}

} // namespace

std::vector<uint8_t> DexBuilder::build() {
    // Intern every symbol referenced from code and try items before the id
    // tables are sorted; otherwise a symbol first seen during serialization
    // would get an index outside the remap table.
    for (const auto& cls : classes_) {
        auto scan = [&](const Code* code) {
            if (code == nullptr)
                return;
            for (const auto& insn : code->insns()) {
                switch (insn.op) {
                case 0x1a:
                    str(insn.text);
                    break;
                case 0x1c:
                case 0x1f:
                case 0x20:
                case 0x22:
                case 0x23:
                    type(insn.text);
                    break;
                default:
                    break;
                }
            }
            for (const auto& entry : code->tries())
                for (const auto& handler : entry.handlers)
                    type(handler.first);
        };
        for (const auto& spec : cls.direct)
            scan(spec.code);
        for (const auto& spec : cls.virtuals)
            scan(spec.code);
    }

    const size_t string_count = strings_.size();
    const size_t type_count = types_.size();
    const size_t proto_count = protos_.size();
    const size_t field_count = fields_.size();
    const size_t method_count = methods_.size();
    const size_t class_count = classes_.size();

    // --- sort and remap every id table -------------------------------------
    std::vector<size_t> string_order(string_count);
    std::iota(string_order.begin(), string_order.end(), 0);
    std::sort(string_order.begin(), string_order.end(),
              [&](size_t a, size_t b) { return strings_[a] < strings_[b]; });
    std::vector<uint32_t> string_remap(string_count);
    for (size_t i = 0; i < string_order.size(); ++i)
        string_remap[string_order[i]] = static_cast<uint32_t>(i);

    std::vector<size_t> type_order(type_count);
    std::iota(type_order.begin(), type_order.end(), 0);
    std::sort(type_order.begin(), type_order.end(), [&](size_t a, size_t b) {
        return string_remap[static_cast<size_t>(type_string_ids_[a])] <
               string_remap[static_cast<size_t>(type_string_ids_[b])];
    });
    std::vector<uint32_t> type_remap(type_count);
    for (size_t i = 0; i < type_order.size(); ++i)
        type_remap[type_order[i]] = static_cast<uint32_t>(i);

    std::vector<size_t> proto_order(proto_count);
    std::iota(proto_order.begin(), proto_order.end(), 0);
    std::sort(proto_order.begin(), proto_order.end(), [&](size_t a, size_t b) {
        if (protos_[a].return_type != protos_[b].return_type)
            return type_remap[static_cast<size_t>(protos_[a].return_type)] <
                   type_remap[static_cast<size_t>(protos_[b].return_type)];
        return protos_[a].params < protos_[b].params;
    });
    std::vector<uint32_t> proto_remap(proto_count);
    for (size_t i = 0; i < proto_order.size(); ++i)
        proto_remap[proto_order[i]] = static_cast<uint32_t>(i);

    std::vector<size_t> field_order(field_count);
    std::iota(field_order.begin(), field_order.end(), 0);
    std::sort(field_order.begin(), field_order.end(), [&](size_t a, size_t b) {
        if (fields_[a].owner != fields_[b].owner)
            return type_remap[static_cast<size_t>(fields_[a].owner)] <
                   type_remap[static_cast<size_t>(fields_[b].owner)];
        if (fields_[a].name != fields_[b].name)
            return string_remap[static_cast<size_t>(fields_[a].name)] <
                   string_remap[static_cast<size_t>(fields_[b].name)];
        return type_remap[static_cast<size_t>(fields_[a].type)] <
               type_remap[static_cast<size_t>(fields_[b].type)];
    });
    std::vector<uint32_t> field_remap(field_count);
    for (size_t i = 0; i < field_order.size(); ++i)
        field_remap[field_order[i]] = static_cast<uint32_t>(i);

    std::vector<size_t> method_order(method_count);
    std::iota(method_order.begin(), method_order.end(), 0);
    std::sort(method_order.begin(), method_order.end(), [&](size_t a, size_t b) {
        if (methods_[a].owner != methods_[b].owner)
            return type_remap[static_cast<size_t>(methods_[a].owner)] <
                   type_remap[static_cast<size_t>(methods_[b].owner)];
        if (methods_[a].name != methods_[b].name)
            return string_remap[static_cast<size_t>(methods_[a].name)] <
                   string_remap[static_cast<size_t>(methods_[b].name)];
        return proto_remap[static_cast<size_t>(methods_[a].proto)] <
               proto_remap[static_cast<size_t>(methods_[b].proto)];
    });
    std::vector<uint32_t> method_remap(method_count);
    for (size_t i = 0; i < method_order.size(); ++i)
        method_remap[method_order[i]] = static_cast<uint32_t>(i);

    // --- section layout -----------------------------------------------------
    const uint32_t string_ids_off = 112;
    const uint32_t type_ids_off = string_ids_off + static_cast<uint32_t>(4 * string_count);
    const uint32_t proto_ids_off = type_ids_off + static_cast<uint32_t>(4 * type_count);
    const uint32_t field_ids_off = proto_ids_off + static_cast<uint32_t>(12 * proto_count);
    const uint32_t method_ids_off = field_ids_off + static_cast<uint32_t>(8 * field_count);
    const uint32_t class_defs_off = method_ids_off + static_cast<uint32_t>(8 * method_count);
    const uint32_t data_off = class_defs_off + static_cast<uint32_t>(32 * class_count);

    std::vector<uint8_t> data;
    auto position = [&]() { return data_off + static_cast<uint32_t>(data.size()); };

    // Type lists for protos.
    std::vector<uint32_t> type_list_offsets(proto_count, 0);
    for (size_t i = 0; i < protos_.size(); ++i) {
        if (protos_[i].params.empty())
            continue;
        align(data, 4);
        type_list_offsets[i] = position();
        put32(data, static_cast<uint32_t>(protos_[i].params.size()));
        for (int param : protos_[i].params)
            put16(data, type_remap[static_cast<size_t>(param)]);
        align(data, 4);
    }

    // Code items.
    std::vector<uint32_t> code_offsets(method_count, 0);
    for (size_t m = 0; m < methods_.size(); ++m) {
        const MethodSpec* spec = nullptr;
        for (const auto& cls : classes_) {
            for (const auto& candidate : cls.direct)
                if (candidate.method == static_cast<int>(m) && candidate.code)
                    spec = &candidate;
            for (const auto& candidate : cls.virtuals)
                if (candidate.method == static_cast<int>(m) && candidate.code)
                    spec = &candidate;
        }
        if (spec == nullptr)
            continue;
        const Code& code = *spec->code;

        // Pass 1: positions of labels, instructions and payloads.
        std::map<std::string, uint32_t> labels;
        std::vector<uint32_t> positions(code.insns().size(), 0);
        std::vector<uint32_t> payload_positions(code.insns().size(), 0);
        uint32_t pc = 0;
        for (size_t i = 0; i < code.insns().size(); ++i) {
            const auto& insn = code.insns()[i];
            if (insn.op == 0xfe && insn.raw_words.empty()) { // label
                labels[insn.text] = pc;
                positions[i] = pc;
                continue;
            }
            if (!insn.raw_words.empty()) {
                positions[i] = pc;
                pc += static_cast<uint32_t>(insn.raw_words.size());
                continue;
            }
            positions[i] = pc;
            if (insn.op == 0x2b || insn.op == 0x26) {
                pc += 3; // payloads are appended after the method body
            } else {
                uint32_t width = width_of(insn.op);
                if (width == 0)
                    throw std::runtime_error("dex builder: unknown opcode width");
                pc += width;
            }
        }
        // Payloads live at the end of the method, so linear execution never
        // runs into one (the DEX convention).
        for (size_t i = 0; i < code.insns().size(); ++i) {
            const auto& insn = code.insns()[i];
            if (insn.op != 0x2b && insn.op != 0x26)
                continue;
            if (pc & 1)
                pc += 1;
            payload_positions[i] = pc;
            pc += insn.op == 0x2b ? 4 + 2 * static_cast<uint32_t>(insn.labels.size())
                                  : 4 + (static_cast<uint32_t>(insn.data.size()) * 4 + 1) / 2;
        }
        const uint32_t units = pc;

        // Pass 2: emit.
        std::vector<uint16_t> words;
        for (size_t i = 0; i < code.insns().size(); ++i) {
            const auto& insn = code.insns()[i];
            if (insn.op == 0xfe && insn.raw_words.empty())
                continue;
            if (!insn.raw_words.empty()) {
                words.insert(words.end(), insn.raw_words.begin(), insn.raw_words.end());
                continue;
            }
            uint32_t at = static_cast<uint32_t>(words.size());
            auto push = [&](uint16_t value) { words.push_back(value); };
            auto delta16 = [&](const std::string& target) -> int16_t {
                auto it = labels.find(target);
                if (it == labels.end())
                    throw std::runtime_error("dex builder: unknown label " + target);
                return static_cast<int16_t>(static_cast<int32_t>(it->second) -
                                            static_cast<int32_t>(at));
            };
            switch (insn.op) {
            case 0x01:
                push(static_cast<uint16_t>(0x01 | (insn.a << 8) | (insn.b << 12)));
                break;
            case 0x07:
                push(static_cast<uint16_t>(0x07 | (insn.a << 8) | (insn.b << 12)));
                break;
            case 0x0a:
                push(static_cast<uint16_t>(0x0a | (insn.a << 8)));
                break;
            case 0x0c:
                push(static_cast<uint16_t>(0x0c | (insn.a << 8)));
                break;
            case 0x0d:
                push(static_cast<uint16_t>(0x0d | (insn.a << 8)));
                break;
            case 0x0e:
                push(0x000e);
                break;
            case 0x0f:
                push(static_cast<uint16_t>(0x0f | (insn.a << 8)));
                break;
            case 0x11:
                push(static_cast<uint16_t>(0x11 | (insn.a << 8)));
                break;
            case 0x12:
                push(static_cast<uint16_t>(0x12 | (insn.a << 8) | ((insn.literal & 0xf) << 12)));
                break;
            case 0x13:
                push(static_cast<uint16_t>(0x13 | (insn.a << 8)));
                push(static_cast<uint16_t>(insn.literal & 0xffff));
                break;
            case 0x14:
                push(static_cast<uint16_t>(0x14 | (insn.a << 8)));
                push(static_cast<uint16_t>(insn.literal & 0xffff));
                push(static_cast<uint16_t>((static_cast<uint32_t>(insn.literal) >> 16) & 0xffff));
                break;
            case 0x18:
                push(static_cast<uint16_t>(0x18 | (insn.a << 8)));
                for (int w = 0; w < 4; ++w)
                    push(static_cast<uint16_t>((static_cast<uint64_t>(insn.literal64) >> (16 * w)) &
                                               0xffff));
                break;
            case 0x1a:
                push(static_cast<uint16_t>(0x1a | (insn.a << 8)));
                push(static_cast<uint16_t>(string_remap[static_cast<size_t>(str(insn.text))]));
                break;
            case 0x1c:
                push(static_cast<uint16_t>(0x1c | (insn.a << 8)));
                push(static_cast<uint16_t>(type_remap[static_cast<size_t>(type(insn.text))]));
                break;
            case 0x1f:
                push(static_cast<uint16_t>(0x1f | (insn.a << 8)));
                push(static_cast<uint16_t>(type_remap[static_cast<size_t>(type(insn.text))]));
                break;
            case 0x20:
                push(static_cast<uint16_t>(0x20 | ((insn.a & 0xf) << 8) | (insn.b << 12)));
                push(static_cast<uint16_t>(type_remap[static_cast<size_t>(type(insn.text))]));
                break;
            case 0x21:
                push(static_cast<uint16_t>(0x21 | ((insn.a & 0xf) << 8) | (insn.b << 12)));
                break;
            case 0x22:
                push(static_cast<uint16_t>(0x22 | (insn.a << 8)));
                push(static_cast<uint16_t>(type_remap[static_cast<size_t>(type(insn.text))]));
                break;
            case 0x23:
                push(static_cast<uint16_t>(0x23 | ((insn.a & 0xf) << 8) | (insn.b << 12)));
                push(static_cast<uint16_t>(type_remap[static_cast<size_t>(type(insn.text))]));
                break;
            case 0x27:
                push(static_cast<uint16_t>(0x27 | (insn.a << 8)));
                break;
            case 0x28: {
                int16_t delta = delta16(insn.text);
                if (delta < -128 || delta > 127)
                    throw std::runtime_error("dex builder: goto offset out of range");
                push(static_cast<uint16_t>(0x28 | ((delta & 0xff) << 8)));
                break;
            }
            case 0x31:
            case 0x44:
            case 0x46:
            case 0x4b:
            case 0x4d:
                push(static_cast<uint16_t>(insn.op | (insn.a << 8)));
                push(static_cast<uint16_t>(insn.b | (insn.c << 8)));
                break;
            case 0x32:
            case 0x33:
            case 0x34:
            case 0x35:
            case 0x36:
            case 0x37:
                push(static_cast<uint16_t>(insn.op | ((insn.a & 0xf) << 8) | (insn.b << 12)));
                push(static_cast<uint16_t>(delta16(insn.text)));
                break;
            case 0x38:
            case 0x39:
            case 0x3a:
            case 0x3b:
            case 0x3c:
            case 0x3d:
                push(static_cast<uint16_t>(insn.op | (insn.a << 8)));
                push(static_cast<uint16_t>(delta16(insn.text)));
                break;
            case 0x52:
            case 0x59:
                push(static_cast<uint16_t>(insn.op | ((insn.a & 0xf) << 8) | (insn.b << 12)));
                push(static_cast<uint16_t>(field_remap[static_cast<size_t>(insn.ref)]));
                break;
            case 0x60:
            case 0x67:
                push(static_cast<uint16_t>(insn.op | (insn.a << 8)));
                push(static_cast<uint16_t>(field_remap[static_cast<size_t>(insn.ref)]));
                break;
            case 0x90:
            case 0x91:
            case 0x92:
            case 0x93:
            case 0x94:
            case 0x95:
            case 0x96:
            case 0x97:
            case 0x98:
            case 0x99:
            case 0x9a:
            case 0x9b:
            case 0x9c:
            case 0x9d:
            case 0x9e:
            case 0x9f:
            case 0xa0:
            case 0xa1:
            case 0xa2:
            case 0xa3:
            case 0xa4:
            case 0xa5:
            case 0xa6:
            case 0xa7:
            case 0xa8:
            case 0xa9:
            case 0xaa:
            case 0xab:
            case 0xac:
            case 0xad:
            case 0xae:
            case 0xaf:
                push(static_cast<uint16_t>(insn.op | (insn.a << 8)));
                push(static_cast<uint16_t>(insn.b | (insn.c << 8)));
                break;
            case 0xd8:
            case 0xd9:
            case 0xda:
            case 0xdb:
            case 0xdc:
            case 0xdd:
            case 0xde:
            case 0xdf:
            case 0xe0:
            case 0xe1:
            case 0xe2:
                push(static_cast<uint16_t>(insn.op | (insn.a << 8)));
                push(static_cast<uint16_t>(insn.b | ((insn.literal & 0xff) << 8)));
                break;
            case 0x81:
            case 0x84:
                push(static_cast<uint16_t>(insn.op | ((insn.a & 0xf) << 8) | (insn.b << 12)));
                break;
            case 0x6e:
            case 0x6f:
            case 0x70:
            case 0x71: {
                if (insn.regs.size() > 5)
                    throw std::runtime_error("dex builder: invoke register list too long");
                uint16_t count = static_cast<uint16_t>(insn.regs.size());
                push(static_cast<uint16_t>(insn.op | (count << 8)));
                push(static_cast<uint16_t>(method_remap[static_cast<size_t>(insn.ref)]));
                uint16_t packed = 0;
                for (size_t r = 0; r < insn.regs.size(); ++r)
                    packed = static_cast<uint16_t>(packed | ((insn.regs[r] & 0xf) << (4 * r)));
                push(packed);
                break;
            }
            case 0x2b:
            case 0x26: {
                push(static_cast<uint16_t>(insn.op | (insn.a << 8)));
                int32_t offset =
                    static_cast<int32_t>(payload_positions[i]) - static_cast<int32_t>(positions[i]);
                push(static_cast<uint16_t>(offset & 0xffff));
                push(static_cast<uint16_t>((static_cast<uint32_t>(offset) >> 16) & 0xffff));
                break;
            }
            default:
                throw std::runtime_error("dex builder: unhandled opcode in serializer");
            }
        }
        for (size_t i = 0; i < code.insns().size(); ++i) {
            const auto& insn = code.insns()[i];
            if (insn.op != 0x2b && insn.op != 0x26)
                continue;
            while (words.size() < payload_positions[i])
                words.push_back(0);
            if (insn.op == 0x2b) {
                words.push_back(0x0100);
                words.push_back(static_cast<uint16_t>(insn.labels.size()));
                words.push_back(static_cast<uint16_t>(insn.literal & 0xffff));
                words.push_back(
                    static_cast<uint16_t>((static_cast<uint32_t>(insn.literal) >> 16) & 0xffff));
                for (const auto& target : insn.labels) {
                    auto it = labels.find(target);
                    if (it == labels.end())
                        throw std::runtime_error("dex builder: unknown switch label");
                    int32_t delta =
                        static_cast<int32_t>(it->second) - static_cast<int32_t>(positions[i]);
                    words.push_back(static_cast<uint16_t>(delta & 0xffff));
                    words.push_back(
                        static_cast<uint16_t>((static_cast<uint32_t>(delta) >> 16) & 0xffff));
                }
            } else {
                words.push_back(0x0300);
                words.push_back(4); // element width
                words.push_back(static_cast<uint16_t>(insn.data.size()));
                words.push_back(static_cast<uint16_t>((insn.data.size() >> 16) & 0xffff));
                for (int32_t value : insn.data) {
                    words.push_back(static_cast<uint16_t>(static_cast<uint32_t>(value) & 0xffff));
                    words.push_back(
                        static_cast<uint16_t>((static_cast<uint32_t>(value) >> 16) & 0xffff));
                }
            }
        }
        if (static_cast<uint32_t>(words.size()) != units)
            throw std::runtime_error("dex builder: code size mismatch for method " +
                                     std::to_string(m) + " (" + std::to_string(words.size()) +
                                     " emitted vs " + std::to_string(units) + " planned)");

        // Try items and their handler lists.
        std::vector<uint32_t> try_start;
        std::vector<uint32_t> try_end;
        std::vector<std::vector<std::pair<uint32_t, uint32_t>>> handlers;
        std::vector<std::string> catch_all;
        for (const auto& entry : code.tries()) {
            auto start = labels.find(entry.start);
            auto end = labels.find(entry.end);
            if (start == labels.end() || end == labels.end())
                throw std::runtime_error("dex builder: unknown try label");
            std::vector<std::pair<uint32_t, uint32_t>> list;
            for (const auto& handler : entry.handlers) {
                auto target = labels.find(handler.second);
                if (target == labels.end())
                    throw std::runtime_error("dex builder: unknown handler label");
                list.emplace_back(type_remap[static_cast<size_t>(type(handler.first))],
                                  target->second);
            }
            try_start.push_back(start->second);
            try_end.push_back(end->second);
            handlers.push_back(std::move(list));
            catch_all.push_back(entry.catch_all);
        }

        align(data, 4);
        uint32_t code_off = position();
        code_offsets[m] = code_off;
        std::vector<uint8_t> item;
        put16(item, code.registers());
        put16(item, code.ins());
        put16(item, 0); // outs
        put16(item, static_cast<uint16_t>(try_start.size()));
        put32(item, 0); // debug info
        put32(item, units);
        for (uint16_t w : words)
            put16(item, w);
        if ((units & 1) && !try_start.empty())
            put16(item, 0);
        uint32_t handler_base =
            static_cast<uint32_t>(item.size()) + static_cast<uint32_t>(try_start.size() * 8);
        std::vector<uint8_t> handler_blob;
        std::vector<uint32_t> handler_offsets;
        for (size_t t = 0; t < try_start.size(); ++t) {
            handler_offsets.push_back(handler_base + static_cast<uint32_t>(handler_blob.size()));
            int32_t typed = static_cast<int32_t>(handlers[t].size());
            bool has_all = !catch_all[t].empty();
            sleb(handler_blob, has_all ? -typed : typed);
            for (const auto& handler : handlers[t]) {
                uleb(handler_blob, handler.first + 1);
                uleb(handler_blob, handler.second);
            }
            if (has_all) {
                auto target = labels.find(catch_all[t]);
                if (target == labels.end())
                    throw std::runtime_error("dex builder: unknown catch-all label");
                uleb(handler_blob, target->second);
            }
        }
        // Try items must be ordered by start address.
        std::vector<size_t> order(try_start.size());
        std::iota(order.begin(), order.end(), 0);
        std::sort(order.begin(), order.end(),
                  [&](size_t a, size_t b) { return try_start[a] < try_start[b]; });
        for (size_t index : order) {
            put32(item, try_start[index]);
            put16(item, static_cast<uint16_t>(try_end[index] - try_start[index]));
            put16(item, static_cast<uint16_t>(handler_offsets[index]));
        }
        item.insert(item.end(), handler_blob.begin(), handler_blob.end());
        data.insert(data.end(), item.begin(), item.end());
    }

    // Class data and static values.
    std::vector<uint32_t> class_data_offsets(class_count, 0);
    std::vector<uint32_t> static_value_offsets(class_count, 0);
    for (size_t c = 0; c < classes_.size(); ++c) {
        const ClassDef& cls = classes_[c];
        if (!cls.static_fields.empty() || !cls.instance_fields.empty() || !cls.direct.empty() ||
            !cls.virtuals.empty()) {
            std::vector<std::pair<uint32_t, uint32_t>> static_fields;
            for (const auto& entry : cls.static_fields)
                static_fields.emplace_back(field_remap[static_cast<size_t>(entry.first)],
                                           entry.second);
            std::sort(static_fields.begin(), static_fields.end());
            std::vector<std::pair<uint32_t, uint32_t>> instance_fields;
            for (const auto& entry : cls.instance_fields)
                instance_fields.emplace_back(field_remap[static_cast<size_t>(entry.first)],
                                             entry.second);
            std::sort(instance_fields.begin(), instance_fields.end());
            std::vector<std::pair<uint32_t, const MethodSpec*>> direct;
            for (const auto& spec : cls.direct)
                direct.emplace_back(method_remap[static_cast<size_t>(spec.method)], &spec);
            std::sort(direct.begin(), direct.end(),
                      [](const auto& a, const auto& b) { return a.first < b.first; });
            std::vector<std::pair<uint32_t, const MethodSpec*>> virtuals;
            for (const auto& spec : cls.virtuals)
                virtuals.emplace_back(method_remap[static_cast<size_t>(spec.method)], &spec);
            std::sort(virtuals.begin(), virtuals.end(),
                      [](const auto& a, const auto& b) { return a.first < b.first; });

            class_data_offsets[c] = position();
            uleb(data, static_cast<uint32_t>(static_fields.size()));
            uleb(data, static_cast<uint32_t>(instance_fields.size()));
            uleb(data, static_cast<uint32_t>(direct.size()));
            uleb(data, static_cast<uint32_t>(virtuals.size()));
            uint32_t previous = 0;
            for (const auto& entry : static_fields) {
                uleb(data, entry.first - previous);
                uleb(data, entry.second);
                previous = entry.first;
            }
            previous = 0;
            for (const auto& entry : instance_fields) {
                uleb(data, entry.first - previous);
                uleb(data, entry.second);
                previous = entry.first;
            }
            auto emit_methods =
                [&](const std::vector<std::pair<uint32_t, const MethodSpec*>>& list) {
                    uint32_t last = 0;
                    for (const auto& entry : list) {
                        uleb(data, entry.first - last);
                        uleb(data, entry.second->access);
                        uint32_t code = 0;
                        if (entry.second->code != nullptr) {
                            size_t logical = 0;
                            for (size_t i = 0; i < methods_.size(); ++i) {
                                // method_remap is a permutation: find the logical id.
                                if (method_remap[i] == entry.first) {
                                    logical = i;
                                    break;
                                }
                            }
                            code = code_offsets[logical];
                        }
                        uleb(data, code);
                        last = entry.first;
                    }
                };
            emit_methods(direct);
            emit_methods(virtuals);
        }
        if (!cls.static_values.empty()) {
            std::vector<std::pair<uint32_t, EncodedValue>> values;
            for (const auto& entry : cls.static_values)
                values.emplace_back(field_remap[static_cast<size_t>(entry.first)], entry.second);
            std::sort(values.begin(), values.end(),
                      [](const auto& a, const auto& b) { return a.first < b.first; });
            static_value_offsets[c] = position();
            uleb(data, static_cast<uint32_t>(values.size()));
            for (const auto& entry : values) {
                const EncodedValue& value = entry.second;
                if (value.kind == 0x1e) {
                    put8(data, 0x1e);
                } else if (value.kind == 0x1f) {
                    put8(data, static_cast<uint32_t>((value.int_value ? 1 : 0) << 5 | 0x1f));
                } else if (value.kind == 0x04) {
                    put8(data, (3u << 5) | 0x04);
                    put32(data, static_cast<uint32_t>(value.int_value));
                } else if (value.kind == 0x17) {
                    put8(data, (3u << 5) | 0x17);
                    put32(data, string_remap[static_cast<size_t>(str(value.text))]);
                }
            }
        }
    }

    // String data (sorted order).
    std::vector<uint32_t> string_offsets(string_count, 0);
    for (size_t i = 0; i < string_order.size(); ++i) {
        string_offsets[i] = position();
        put_string_data(data, strings_[string_order[i]]);
    }

    // --- assemble -----------------------------------------------------------
    const uint32_t file_size = data_off + static_cast<uint32_t>(data.size());
    std::vector<uint8_t> out;
    out.reserve(file_size);
    out.push_back('d');
    out.push_back('e');
    out.push_back('x');
    out.push_back('\n');
    out.push_back('0');
    out.push_back('3');
    out.push_back('5');
    out.push_back(0);
    put32(out, 0); // checksum (patched)
    for (int i = 0; i < 20; ++i)
        put8(out, 0); // SHA-1 signature (not verified by the loader)
    put32(out, file_size);
    put32(out, 112);
    put32(out, 0x12345678);
    put32(out, 0); // link size
    put32(out, 0); // link offset
    put32(out, 0); // map offset
    put32(out, static_cast<uint32_t>(string_count));
    put32(out, string_ids_off);
    put32(out, static_cast<uint32_t>(type_count));
    put32(out, type_ids_off);
    put32(out, static_cast<uint32_t>(proto_count));
    put32(out, proto_ids_off);
    put32(out, static_cast<uint32_t>(field_count));
    put32(out, field_ids_off);
    put32(out, static_cast<uint32_t>(method_count));
    put32(out, method_ids_off);
    put32(out, static_cast<uint32_t>(class_count));
    put32(out, class_defs_off);
    put32(out, static_cast<uint32_t>(data.size()));
    put32(out, data_off);

    for (size_t i = 0; i < string_order.size(); ++i)
        put32(out, string_offsets[i]);
    for (size_t i = 0; i < type_order.size(); ++i)
        put32(out, string_remap[static_cast<size_t>(type_string_ids_[type_order[i]])]);
    for (size_t i = 0; i < proto_order.size(); ++i) {
        const ProtoDef& def = protos_[proto_order[i]];
        put32(out, string_remap[static_cast<size_t>(def.shorty)]);
        put32(out, type_remap[static_cast<size_t>(def.return_type)]);
        put32(out, type_list_offsets[proto_order[i]]);
    }
    for (size_t i = 0; i < field_order.size(); ++i) {
        const FieldDef& def = fields_[field_order[i]];
        put16(out, static_cast<uint16_t>(type_remap[static_cast<size_t>(def.owner)]));
        put16(out, static_cast<uint16_t>(type_remap[static_cast<size_t>(def.type)]));
        put32(out, string_remap[static_cast<size_t>(def.name)]);
    }
    for (size_t i = 0; i < method_order.size(); ++i) {
        const MethodDef& def = methods_[method_order[i]];
        put16(out, static_cast<uint16_t>(type_remap[static_cast<size_t>(def.owner)]));
        put16(out, static_cast<uint16_t>(proto_remap[static_cast<size_t>(def.proto)]));
        put32(out, string_remap[static_cast<size_t>(def.name)]);
    }
    for (size_t c = 0; c < classes_.size(); ++c) {
        const ClassDef& cls = classes_[c];
        put32(out, type_remap[static_cast<size_t>(cls.descriptor)]);
        put32(out, 0x0001); // ACC_PUBLIC
        put32(out,
              cls.superclass < 0 ? 0xffffffffu : type_remap[static_cast<size_t>(cls.superclass)]);
        put32(out, 0);           // interfaces
        put32(out, 0xffffffffu); // source file
        put32(out, 0);           // annotations
        put32(out, class_data_offsets[c]);
        put32(out, static_value_offsets[c]);
    }
    out.insert(out.end(), data.begin(), data.end());
    if (out.size() != file_size)
        throw std::runtime_error("dex builder: size accounting mismatch");
    patch32(out, 8, adler32(out.data() + 12, out.size() - 12));
    return out;
}

} // namespace dextest
