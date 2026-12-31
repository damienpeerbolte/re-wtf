#include "pst.h"

#include "compose.h"
#include "text.h"

#include <windows.h>

#include <algorithm>
#include <cstring>
#include <fstream>
#include <functional>
#include <map>
#include <set>
#include <unordered_map>

// The layout follows [MS-PST], the description that Microsoft publishes. Numbers are little-endian.
namespace pst {
    namespace {
        // How the encodings of a data file turn into plain bytes (MS-PST 5.1).
        constexpr uint8_t kPermute[256] = {
            65, 54, 19, 98, 168, 33, 110, 187, 244, 22, 204, 4, 127, 100, 232, 93, 30, 242, 203, 42,
            116, 197, 94, 53, 210, 149, 71, 158, 150, 45, 154, 136, 76, 125, 132, 63, 219, 172, 49, 182,
            72, 95, 246, 196, 216, 57, 139, 231, 35, 59, 56, 142, 200, 193, 223, 37, 177, 32, 165, 70,
            96, 78, 156, 251, 170, 211, 86, 81, 69, 124, 85, 0, 7, 201, 43, 157, 133, 155, 9, 160,
            143, 173, 179, 15, 99, 171, 137, 75, 215, 167, 21, 90, 113, 102, 66, 191, 38, 74, 107, 152,
            250, 234, 119, 83, 178, 112, 5, 44, 253, 89, 58, 134, 126, 206, 6, 235, 130, 120, 87, 199,
            141, 67, 175, 180, 28, 212, 91, 205, 226, 233, 39, 79, 195, 8, 114, 128, 207, 176, 239, 245,
            40, 109, 190, 48, 77, 52, 146, 213, 14, 60, 34, 50, 229, 228, 249, 159, 194, 209, 10, 129,
            18, 225, 238, 145, 131, 118, 227, 151, 230, 97, 138, 23, 121, 164, 183, 220, 144, 122, 92, 140,
            2, 166, 202, 105, 222, 80, 26, 17, 147, 185, 82, 135, 88, 252, 237, 29, 55, 73, 27, 106,
            224, 41, 51, 153, 189, 108, 217, 148, 243, 64, 84, 111, 240, 198, 115, 184, 214, 62, 101, 24,
            68, 31, 221, 103, 16, 241, 12, 25, 236, 174, 3, 161, 20, 123, 169, 11, 255, 248, 163, 192,
            162, 1, 247, 46, 188, 36, 104, 117, 13, 254, 186, 47, 181, 208, 218, 61,
        };
        constexpr uint8_t kSwap[256] = {
            20, 83, 15, 86, 179, 200, 122, 156, 235, 101, 72, 23, 22, 21, 159, 2, 204, 84, 124, 131,
            0, 13, 12, 11, 162, 98, 168, 118, 219, 217, 237, 199, 197, 164, 220, 172, 133, 116, 214, 208,
            167, 155, 174, 154, 150, 113, 102, 195, 99, 153, 184, 221, 115, 146, 142, 132, 125, 165, 94, 209,
            93, 147, 177, 87, 81, 80, 128, 137, 82, 148, 79, 78, 10, 107, 188, 141, 127, 110, 71, 70,
            65, 64, 68, 1, 17, 203, 3, 63, 247, 244, 225, 169, 143, 60, 58, 249, 251, 240, 25, 48,
            130, 9, 46, 201, 157, 160, 134, 73, 238, 111, 77, 109, 196, 45, 129, 52, 37, 135, 27, 136,
            170, 252, 6, 161, 18, 56, 253, 76, 66, 114, 100, 19, 55, 36, 106, 117, 119, 67, 255, 230,
            180, 75, 54, 92, 228, 216, 53, 61, 69, 185, 44, 236, 183, 49, 43, 41, 7, 104, 163, 14,
            105, 123, 24, 158, 33, 57, 190, 40, 26, 91, 120, 245, 35, 202, 42, 176, 175, 62, 254, 4,
            140, 231, 229, 152, 50, 149, 211, 246, 74, 232, 166, 234, 233, 243, 213, 47, 112, 32, 242, 31,
            5, 103, 173, 85, 16, 206, 205, 227, 39, 59, 218, 186, 215, 194, 38, 212, 145, 29, 210, 28,
            34, 51, 248, 250, 241, 90, 239, 207, 144, 182, 139, 181, 189, 192, 191, 8, 151, 30, 108, 226,
            97, 224, 198, 193, 89, 171, 187, 88, 222, 95, 223, 96, 121, 126, 178, 138,
        };
        constexpr uint8_t kRestore[256] = {
            71, 241, 180, 230, 11, 106, 114, 72, 133, 78, 158, 235, 226, 248, 148, 83, 224, 187, 160, 2,
            232, 90, 9, 171, 219, 227, 186, 198, 124, 195, 16, 221, 57, 5, 150, 48, 245, 55, 96, 130,
            140, 201, 19, 74, 107, 29, 243, 251, 143, 38, 151, 202, 145, 23, 1, 196, 50, 45, 110, 49,
            149, 255, 217, 35, 209, 0, 94, 121, 220, 68, 59, 26, 40, 197, 97, 87, 32, 144, 61, 131,
            185, 67, 190, 103, 210, 70, 66, 118, 192, 109, 91, 126, 178, 15, 22, 41, 60, 169, 3, 84,
            13, 218, 93, 223, 246, 183, 199, 98, 205, 141, 6, 211, 105, 92, 134, 214, 20, 247, 165, 102,
            117, 172, 177, 233, 69, 33, 112, 12, 135, 159, 116, 164, 34, 76, 111, 191, 31, 86, 170, 46,
            179, 120, 51, 80, 176, 163, 146, 188, 207, 25, 28, 167, 99, 203, 30, 77, 62, 75, 27, 155,
            79, 231, 240, 238, 173, 58, 181, 89, 4, 234, 64, 85, 37, 81, 229, 122, 137, 56, 104, 82,
            123, 252, 39, 174, 215, 189, 250, 7, 244, 204, 142, 95, 239, 53, 156, 132, 43, 21, 213, 119,
            52, 73, 182, 18, 10, 127, 113, 136, 253, 157, 24, 65, 125, 147, 216, 88, 44, 206, 254, 36,
            175, 222, 184, 54, 200, 161, 128, 166, 153, 152, 168, 47, 14, 129, 101, 115, 228, 194, 162, 138,
            212, 225, 17, 208, 8, 139, 42, 242, 237, 154, 100, 63, 193, 108, 249, 236,
        };

        constexpr size_t kPage = 512;
        constexpr size_t kMaxData = 256u << 20; // of one message or attachment
        constexpr size_t kMaxEntries = 4'000'000;
        constexpr int kMaxDepth = 12;
        constexpr int kMaxNested = 4; // mails inside mails

        constexpr uint32_t kStore = 0x21, kRoot = 0x122;
        constexpr uint32_t kHierarchy = 0x0d, kContents = 0x0e, kAttachment = 0x05, kRecipients = 0x692;

        [[noreturn]] void damaged() { throw Error("damaged"); }

        uint64_t number(std::string_view data, size_t at, size_t size) {
            if (at > data.size() || size > data.size() - at) damaged();
            uint64_t value = 0;
            for (size_t i = size; i-- > 0;) value = value << 8 | static_cast<unsigned char>(data[at + i]);
            return value;
        }
        uint16_t u16(std::string_view data, size_t at) { return uint16_t(number(data, at, 2)); }
        uint32_t u32(std::string_view data, size_t at) { return uint32_t(number(data, at, 4)); }
        uint8_t u8(std::string_view data, size_t at) { return uint8_t(number(data, at, 1)); }

        std::string_view piece(std::string_view data, size_t at, size_t size) {
            if (at > data.size() || size > data.size() - at) damaged();
            return data.substr(at, size);
        }

        std::string fromUtf16(std::string_view data) {
            std::wstring wide(data.size() / 2, L'\0');
            std::memcpy(wide.data(), data.data(), wide.size() * 2);
            while (!wide.empty() && wide.back() == L'\0') wide.pop_back();
            return text::narrow(wide);
        }

        std::string charsetOf(uint32_t page) { return page == CP_UTF8 ? "utf-8" : page == 0 ? "" : "windows-" + std::to_string(page); }

        std::string inPage(uint32_t page, std::string_view data) {
            if (page == CP_UTF8 || page == 0) return mime::toUtf8(charsetOf(page), data);
            const int size = MultiByteToWideChar(page, 0, data.data(), int(data.size()), nullptr, 0);
            if (size <= 0) return mime::toUtf8("", data);
            std::wstring wide(size_t(size), L'\0');
            MultiByteToWideChar(page, 0, data.data(), int(data.size()), wide.data(), size);
            return text::clean(text::narrow(wide));
        }
    }

    struct File::Reader {
        struct Node {
            uint64_t data = 0, sub = 0;
        };
        using Nodes = std::map<uint32_t, Node>;
        using Blocks = std::vector<std::string>;

        // A small file system inside a node: pieces of data known by number.
        struct Heap {
            Blocks blocks;
            Nodes nodes;
            uint8_t kind = 0;
            uint32_t root = 0;

            std::string_view item(uint32_t id) const {
                if (id == 0) return {};
                const size_t block = id >> 16, index = id >> 5 & 0x7ff;
                if ((id & 0x1f) || index == 0 || block >= blocks.size()) damaged();
                const std::string_view data = blocks[block];
                const size_t map = u16(data, 0);
                if (index > u16(data, map)) damaged();
                const size_t from = u16(data, map + 4 + (index - 1) * 2), to = u16(data, map + 4 + index * 2);
                if (to < from) damaged();
                return piece(data, from, to - from);
            }
        };

        struct Property {
            uint16_t type = 0;
            uint32_t value = 0;
        };
        struct Properties {
            Heap heap;
            std::map<uint16_t, Property> all;
            uint32_t page = 1252;
        };

        struct Column {
            uint32_t tag = 0;
            size_t at = 0, size = 0, bit = 0;
        };

        std::ifstream in;
        uint64_t size = 0;
        bool wide = true; // the format since Outlook 2003
        uint8_t coding = 0;
        uint64_t nodeRoot = 0, blockRoot = 0;
        std::unordered_map<uint64_t, std::string> pages;

        size_t word() const { return wide ? 8 : 4; }

        std::string at(uint64_t place, size_t count) {
            if (place > size || count > size - place) damaged();
            std::string data(count, '\0');
            in.clear();
            in.seekg(std::streamoff(place));
            if (!in.read(data.data(), std::streamsize(count))) throw Error("disk");
            return data;
        }

        const std::string &page(uint64_t place, uint8_t kind) {
            const auto found = pages.find(place);
            if (found != pages.end()) return found->second;
            if (pages.size() > 8192) pages.clear();
            std::string data = at(place, kPage);
            const size_t trailer = wide ? 496 : 500;
            if (u8(data, trailer) != kind || u8(data, trailer + 1) != kind) damaged();
            return pages.emplace(place, std::move(data)).first->second;
        }

        // The entry with this key, from one of the two indexes of the file.
        std::string find(uint64_t root, uint8_t kind, uint64_t key) {
            const uint64_t mask = kind == 0x80 ? ~uint64_t(1) : 0xffffffff;
            uint64_t place = root;
            for (int depth = 0; depth < kMaxDepth; ++depth) {
                const std::string &data = page(place, kind);
                const size_t info = wide ? 488 : 496, count = u8(data, info), step = u8(data, info + 2);
                if (step < 3 * word() - (kind == 0x80 ? 4 : 0) || count * step > info) damaged();
                const bool leaf = u8(data, info + 3) == 0;
                std::string_view best;
                for (size_t i = 0; i < count; ++i) {
                    const std::string_view entry = piece(data, i * step, step);
                    const uint64_t here = number(entry, 0, word()) & mask;
                    if (leaf ? here == key : here <= key) best = entry;
                    if (here >= key) break;
                }
                if (best.empty()) return {};
                if (leaf) return std::string(best);
                place = number(best, 2 * word(), word());
            }
            damaged();
        }

        std::string block(uint64_t id) {
            const std::string entry = find(blockRoot, 0x80, id & ~uint64_t(1));
            if (entry.empty()) damaged();
            const uint64_t place = number(entry, word(), word());
            const size_t count = u16(entry, 2 * word()), trailer = wide ? 16 : 12;
            const size_t whole = (count + trailer + 63) / 64 * 64;
            if (whole > 8192) damaged();
            std::string data = at(place, whole);
            if (u16(data, whole - trailer) != count) damaged();
            if ((number(data, whole - 8, word()) & ~uint64_t(1)) != (id & ~uint64_t(1))) damaged();
            data.resize(count);
            if (id & 2) return data; // describes other blocks, and is never encoded
            if (coding == 1) {
                for (char &c: data) c = char(kRestore[uint8_t(c)]);
            } else if (coding == 2) {
                const uint32_t key = uint32_t(id);
                uint16_t w = uint16_t(key ^ key >> 16);
                for (char &c: data) {
                    const auto low = uint8_t(w), high = uint8_t(w >> 8);
                    uint8_t b = kPermute[uint8_t(uint8_t(c) + low)];
                    b = kSwap[uint8_t(b + high)];
                    b = kRestore[uint8_t(b - high)];
                    c = char(uint8_t(b - low));
                    ++w;
                }
            }
            return data;
        }

        void collect(uint64_t id, Blocks &out, size_t &total, int depth) {
            if (id == 0) return;
            std::string data = block(id);
            if (!(id & 2)) {
                total += data.size();
                if (total > kMaxData) throw Error("damaged");
                out.push_back(std::move(data));
                return;
            }
            const uint8_t level = u8(data, 1);
            if (u8(data, 0) != 1 || level < 1 || level > 2 || depth > 2) damaged();
            const size_t count = u16(data, 2);
            for (size_t i = 0; i < count; ++i) collect(number(data, 8 + i * word(), word()), out, total, depth + 1);
        }

        Blocks blocks(uint64_t id) {
            Blocks out;
            size_t total = 0;
            collect(id, out, total, 0);
            return out;
        }

        std::string joined(uint64_t id) {
            std::string all;
            for (const std::string &part: blocks(id)) all += part;
            return all;
        }

        void under(uint64_t id, Nodes &out, int depth) {
            if (id == 0) return;
            const std::string data = block(id);
            const uint8_t level = u8(data, 1);
            if (u8(data, 0) != 2 || level > 1 || depth > 2) damaged();
            const size_t count = u16(data, 2), start = wide ? 8 : 4;
            for (size_t i = 0; i < count; ++i) {
                const size_t step = (level ? 2 : 3) * word(), from = start + i * step;
                const uint32_t node = uint32_t(number(data, from, word()));
                const uint64_t first = number(data, from + word(), word());
                if (level) under(first, out, depth + 1);
                else out[node] = {first, number(data, from + 2 * word(), word())};
                if (out.size() > 100'000) damaged();
            }
        }

        std::optional<Node> node(uint32_t id) {
            const std::string entry = find(nodeRoot, 0x81, id);
            if (entry.empty()) return std::nullopt;
            return Node{number(entry, word(), word()), number(entry, 2 * word(), word())};
        }

        Heap heap(const Node &node, uint8_t kind) {
            Heap heap;
            heap.blocks = blocks(node.data);
            under(node.sub, heap.nodes, 0);
            if (heap.blocks.empty() || u8(heap.blocks[0], 2) != 0xec || u8(heap.blocks[0], 3) != kind) damaged();
            heap.kind = kind;
            heap.root = u32(heap.blocks[0], 4);
            return heap;
        }

        // Every record of a sorted list in a heap: key and data in one piece.
        static void records(const Heap &heap, uint32_t header, const std::function<void(std::string_view, size_t)> &each) {
            const std::string_view head = heap.item(header);
            if (u8(head, 0) != 0xb5) damaged();
            const size_t key = u8(head, 1), data = u8(head, 2);
            const int levels = u8(head, 3);
            if (key == 0 || levels > kMaxDepth) damaged();
            size_t seen = 0;
            const std::function<void(uint32_t, int)> walk = [&](uint32_t id, int level) {
                const std::string_view list = heap.item(id);
                const size_t step = key + (level ? 4 : data);
                for (size_t from = 0; from + step <= list.size(); from += step) {
                    if (++seen > kMaxEntries) damaged();
                    if (level) walk(u32(list, from + key), level - 1);
                    else each(list.substr(from, step), key);
                }
            };
            if (const uint32_t first = u32(head, 4)) walk(first, levels);
        }

        std::string value(const Heap &heap, uint32_t id) {
            if (id == 0) return {};
            if ((id & 0x1f) == 0) return std::string(heap.item(id));
            const auto found = heap.nodes.find(id);
            if (found == heap.nodes.end()) damaged();
            return joined(found->second.data);
        }

        Properties properties(const Node &from) {
            Properties result;
            result.heap = heap(from, 0xbc);
            records(result.heap, result.heap.root, [&](std::string_view record, size_t key) {
                if (key != 2 || record.size() < 8) damaged();
                result.all[u16(record, 0)] = {u16(record, 2), u32(record, 4)};
            });
            for (const uint16_t id: {uint16_t(0x3ffd), uint16_t(0x3fde)}) { // of the message, else of its text
                if (const uint32_t page = integer(result, id); page && IsValidCodePage(page)) {
                    result.page = page;
                    break;
                }
            }
            return result;
        }

        static uint32_t integer(const Properties &from, uint16_t id) {
            const auto found = from.all.find(id);
            return found == from.all.end() || (found->second.type != 0x03 && found->second.type != 0x0b) ? 0 : found->second.value;
        }

        std::string bytes(const Properties &from, uint16_t id) {
            const auto found = from.all.find(id);
            return found == from.all.end() ? std::string() : value(from.heap, found->second.value);
        }

        std::string string(const Properties &from, uint16_t id) {
            const auto found = from.all.find(id);
            if (found == from.all.end()) return {};
            const std::string data = value(from.heap, found->second.value);
            if (found->second.type == 0x1f) return text::clean(fromUtf16(data));
            return found->second.type == 0x1e ? inPage(from.page, data) : std::string();
        }

        int64_t time(const Properties &from, uint16_t id) {
            const auto found = from.all.find(id);
            if (found == from.all.end() || found->second.type != 0x40) return 0;
            const std::string data = value(from.heap, found->second.value);
            const auto ticks = int64_t(number(data, 0, 8)); // of 100 ns, since 1601
            const int64_t seconds = ticks / 10'000'000 - 11'644'473'600;
            return seconds > 0 && seconds < 32'503'680'000 ? seconds : 0;
        }

        // The numbers of the rows; in the tables of folders these are the nodes of what is inside.
        std::vector<uint32_t> rows(uint32_t table) {
            std::vector<uint32_t> out;
            const std::optional<Node> found = node(table);
            if (!found) return out;
            const Heap from = heap(*found, 0x7c);
            records(from, u32(from.item(from.root), 10), [&](std::string_view record, size_t key) {
                if (key != 4) damaged();
                out.push_back(u32(record, 0));
            });
            return out;
        }

        void recipients(const Heap &message, uint32_t page, mime::Outgoing &mail) {
            const auto found = message.nodes.find(kRecipients);
            if (found == message.nodes.end()) return;
            const Heap from = heap(found->second, 0x7c);
            const std::string_view info = from.item(from.root);
            std::map<uint16_t, Column> columns;
            for (size_t i = 0; i < u8(info, 1); ++i) {
                const size_t start = 22 + i * 8;
                const uint32_t tag = u32(info, start);
                columns[uint16_t(tag >> 16)] = {tag, u16(info, start + 4), u8(info, start + 6), u8(info, start + 7)};
            }
            const size_t bits = u16(info, 6), width = u16(info, 8);
            if (width == 0 || bits > width) damaged();
            const uint32_t where = u32(info, 14);
            Blocks parts;
            if (where && (where & 0x1f) == 0) parts.push_back(std::string(from.item(where)));
            else if (const auto sub = from.nodes.find(where); sub != from.nodes.end()) parts = blocks(sub->second.data);
            const size_t each = (wide ? 8176 : 8180) / width;
            if (each == 0) damaged();

            std::vector<size_t> order;
            records(from, u32(info, 10), [&](std::string_view record, size_t key) { order.push_back(size_t(number(record, key, record.size() - key))); });
            if (order.size() > 20'000) damaged();
            for (const size_t index: order) {
                const size_t part = parts.size() == 1 ? 0 : index / each;
                if (part >= parts.size()) damaged();
                const std::string_view row = piece(parts[part], (parts.size() == 1 ? index : index % each) * width, width);
                const auto cell = [&](uint16_t id) -> std::optional<uint32_t> {
                    const auto column = columns.find(id);
                    if (column == columns.end() || column->second.size != 4) return std::nullopt;
                    if (!(u8(row, bits + column->second.bit / 8) & 1 << (7 - column->second.bit % 8))) return std::nullopt;
                    return u32(row, column->second.at);
                };
                const auto words = [&](uint16_t id) {
                    const auto at = cell(id);
                    if (!at) return std::string();
                    const std::string data = value(from, *at);
                    return (columns[id].tag & 0xffff) == 0x1f ? text::clean(fromUtf16(data)) : inPage(page, data);
                };
                std::string address = words(0x39fe);
                if (address.empty()) address = words(0x3003);
                const mime::Address who = person(words(0x3001), address);
                const uint32_t kind = cell(0x0c15).value_or(1) & 0xf;
                (kind == 2 ? mail.cc : kind == 3 ? mail.bcc : mail.to).push_back(who);
            }
        }

        // Inside a company, Outlook may keep a path in the directory instead of an address.
        static mime::Address person(const std::string &name, const std::string &address) {
            try {
                return {name, mime::wireAddress(address)};
            } catch (const std::invalid_argument &) {
                return {name.empty() ? address.substr(address.rfind('=') + 1) : name, "unknown@unknown.invalid"};
            }
        }

        static std::string identifier(const std::string &value) {
            const bool fine = value.size() > 4 && value.size() < 900 && value.front() == '<' && value.back() == '>' &&
                              std::ranges::all_of(value, [](unsigned char c) { return c > 0x20 && c < 0x7f; });
            return fine ? value : "";
        }

        std::optional<Message> message(const Node &from, int nested) {
            const Properties all = properties(from);
            const std::string kind = text::lower(string(all, 0x001a));
            if (!kind.empty() && !kind.starts_with("ipm.note") && !kind.starts_with("ipm.schedule") && !kind.starts_with("report.") && kind != "ipm") return std::nullopt;

            mime::Outgoing mail;
            const auto first = [&](std::initializer_list<uint16_t> ids) {
                for (const uint16_t id: ids) if (std::string found = string(all, id); !found.empty()) return found;
                return std::string();
            };
            const auto address = [&](std::initializer_list<uint16_t> ids) {
                std::string last;
                for (const uint16_t id: ids) {
                    std::string found = string(all, id);
                    if (found.find('@') != std::string::npos) return found;
                    if (!found.empty()) last = found;
                }
                return last;
            };
            mail.from = person(first({0x0042, 0x0c1a}), address({0x5d02, 0x0065, 0x5d01, 0x0c1f}));
            recipients(all.heap, all.page, mail);
            mail.subject = subject(all);
            mail.messageId = identifier(string(all, 0x1035));
            mail.inReplyTo = identifier(string(all, 0x1042));
            for (const char c: string(all, 0x1039)) mail.references += static_cast<unsigned char>(c) <= 0x20 ? ' ' : c;
            if (std::ranges::any_of(mail.references, [](unsigned char c) { return c >= 0x7f; })) mail.references.clear();
            const uint32_t priority = all.all.contains(0x0017) ? integer(all, 0x0017) : 1;
            if (priority == 0) mail.priority = "low";
            if (priority == 2) mail.priority = "high";
            mail.date = time(all, 0x0e06);
            const int64_t received = mail.date;
            if (const int64_t sent = time(all, 0x0039)) mail.date = sent;
            if (mail.date == 0) mail.date = time(all, 0x3007);

            mail.text = string(all, 0x1000);
            if (const auto html = all.all.find(0x1013); html != all.all.end()) {
                const uint32_t page = integer(all, 0x3fde);
                mail.html = html->second.type == 0x0102 ? inPage(IsValidCodePage(page) ? page : all.page, bytes(all, 0x1013)) : string(all, 0x1013);
            }
            if (mail.text.empty() && mail.html.empty()) {
                if (const std::string packed = bytes(all, 0x1009); !packed.empty()) mail.text = rtfText(unpackRtf(packed));
            }

            for (const auto &[id, node]: all.heap.nodes) if ((id & 0x1f) == kAttachment) attach(node, mail, nested);

            Message result;
            result.date = received ? received : mail.date;
            result.unread = !(integer(all, 0x0e07) & 1);
            result.flagged = integer(all, 0x1090) == 2;
            result.source = mime::compose(mail, true);
            return result;
        }

        // Its first characters may tell how long "RE: " is.
        std::string subject(const Properties &all) {
            const auto found = all.all.find(0x0037);
            if (found == all.all.end()) return {};
            std::string data = value(all.heap, found->second.value);
            const size_t unit = found->second.type == 0x1f ? 2 : 1;
            if (data.size() >= 2 * unit && number(data, 0, unit) == 1) data.erase(0, 2 * unit);
            return unit == 2 ? text::clean(fromUtf16(data)) : inPage(all.page, data);
        }

        void attach(const Node &from, mime::Outgoing &mail, int nested) {
            const Properties all = properties(from);
            const auto data = all.all.find(0x3701);
            if (data == all.all.end()) return; // a link to a file elsewhere
            mime::File file;
            file.name = string(all, 0x3707);
            if (file.name.empty()) file.name = string(all, 0x3704);
            if (integer(all, 0x3705) == 5 && data->second.type == 0x0d) {
                const std::string_view object = all.heap.item(data->second.value);
                const auto inner = all.heap.nodes.find(u32(object, 0));
                if (inner == all.heap.nodes.end()) damaged();
                if (nested >= kMaxNested) return;
                const std::optional<Message> found = message(inner->second, nested + 1);
                if (!found) return;
                file.data = found->source;
                file.type = "message/rfc822";
                if (file.name.empty()) file.name = string(all, 0x3001);
                file.name = (file.name.empty() ? "mail" : file.name) + ".eml";
            } else if (data->second.type == 0x0102) {
                file.data = bytes(all, 0x3701);
                file.type = text::lower(string(all, 0x370e));
                const bool fine = std::ranges::count(file.type, '/') == 1 && file.type.size() < 128 &&
                                  std::ranges::all_of(file.type, [](unsigned char c) { return isalnum(c) || strchr("/.+-_", c); });
                if (!fine) file.type = "application/octet-stream";
                const std::string content = string(all, 0x3712);
                if (!content.empty() && content.size() < 500 && mail.html.find("cid:" + content) != std::string::npos &&
                    std::ranges::all_of(content, [](unsigned char c) { return c > 0x20 && c < 0x7f && c != '<' && c != '>'; })) {
                    file.contentId = content;
                }
                if (file.name.empty()) file.name = "attachment";
            } else {
                return; // an object of another program, which only Outlook could show
            }
            mail.files.push_back(std::move(file));
        }
    };

    File::File(const std::filesystem::path &path) : reader_(std::make_unique<Reader>()) {
        Reader &reader = *reader_;
        std::error_code failed;
        reader.size = std::filesystem::file_size(path, failed);
        reader.in.open(path, std::ios::binary);
        if (failed || !reader.in) throw Error("disk");
        if (reader.size < 564) throw Error("format");
        const std::string head = reader.at(0, 564);
        if (!head.starts_with("!BDN") || head[8] != 'S' || head[9] != 'M') throw Error("format");
        const uint16_t version = u16(head, 10);
        if (version != 14 && version != 15 && version < 23) throw Error("format");
        reader.wide = version >= 23;
        reader.coding = u8(head, reader.wide ? 513 : 461);
        if (reader.coding == 0x10) throw Error("protected");
        if (reader.coding > 2) throw Error("format");
        reader.nodeRoot = number(head, reader.wide ? 224 : 188, reader.word());
        reader.blockRoot = number(head, reader.wide ? 240 : 196, reader.word());
    }

    File::~File() = default;

    std::vector<Folder> File::folders() {
        Reader &reader = *reader_;
        uint32_t top = kRoot;
        if (const auto store = reader.node(kStore)) {
            // Where the mail starts, above the folders that Outlook uses for itself.
            const std::string entry = reader.bytes(reader.properties(*store), 0x35e0);
            if (entry.size() == 24 && reader.node(u32(entry, 20))) top = u32(entry, 20);
        }
        std::vector<Folder> out;
        std::set<uint32_t> seen{top};
        const std::function<void(uint32_t, int, int)> walk = [&](uint32_t above, int parent, int depth) {
            if (depth > 40) damaged();
            for (const uint32_t id: reader.rows((above & ~0x1fu) | kHierarchy)) {
                if ((id & 0x1f) != 0x02 || !seen.insert(id).second || out.size() > 20'000) continue; // searches hold nothing themselves
                const auto node = reader.node(id);
                if (!node) continue;
                Folder folder;
                folder.name = reader.string(reader.properties(*node), 0x3001);
                folder.parent = parent;
                folder.items = reader.rows((id & ~0x1fu) | kContents);
                out.push_back(std::move(folder));
                walk(id, int(out.size()) - 1, depth + 1);
            }
        };
        walk(top, -1, 0);
        return out;
    }

    std::optional<Message> File::message(uint32_t item) {
        const auto node = reader_->node(item);
        if (!node) damaged();
        return reader_->message(*node, 0);
    }

    std::string unpackRtf(const std::string &data) {
        const uint32_t size = u32(data, 4), kind = u32(data, 8);
        if (size > kMaxData) damaged();
        if (kind == 0x414c454d) return data.substr(16, size); // kept as it is
        if (kind != 0x75465a4c) damaged();
        static const std::string start =
            "{\\rtf1\\ansi\\mac\\deff0\\deftab720{\\fonttbl;}{\\f0\\fnil \\froman \\fswiss \\fmodern \\fscript \\fdecor MS Sans SerifSymbolArialTimes New Roman"
            "Courier{\\colortbl\\red0\\green0\\blue0\r\n\\par \\pard\\plain\\f0\\fs20\\b\\i\\u\\tab\\tx";
        std::string window = start, out;
        window.resize(4096, ' ');
        size_t at = 16, write = start.size();
        const auto keep = [&](char c) {
            out += c;
            window[write] = c;
            write = (write + 1) % 4096;
        };
        while (at < data.size() && out.size() < size) {
            const uint8_t control = u8(data, at++);
            for (int bit = 0; bit < 8 && at < data.size() && out.size() < size; ++bit) {
                if (!(control >> bit & 1)) {
                    keep(data[at++]);
                    continue;
                }
                if (at + 1 >= data.size()) return out;
                const unsigned token = unsigned(u8(data, at)) << 8 | u8(data, at + 1);
                at += 2;
                size_t from = token >> 4;
                if (from == write) return out; // the end
                for (size_t left = (token & 0xf) + 2; left-- > 0; from = (from + 1) % 4096) keep(window[from]);
            }
        }
        return out;
    }

    std::string rtfText(const std::string &rtf) {
        struct Group {
            bool hidden = false;
            int skip = 1; // characters that stand in for one of \u
        };
        std::vector<Group> groups{{}};
        std::wstring out;
        std::string narrow; // bytes in the code page of the text
        UINT page = 1252;
        int pending = 0;
        bool first = false; // just inside a group
        const auto flush = [&] {
            if (narrow.empty()) return;
            const int size = MultiByteToWideChar(page, 0, narrow.data(), int(narrow.size()), nullptr, 0);
            const size_t had = out.size();
            out.resize(had + size_t(std::max(size, 0)));
            if (size > 0) MultiByteToWideChar(page, 0, narrow.data(), int(narrow.size()), out.data() + had, size);
            narrow.clear();
        };
        const auto add = [&](char c) {
            if (pending > 0) --pending;
            else if (!groups.back().hidden) narrow += c;
        };
        const auto put = [&](wchar_t c) {
            flush();
            if (!groups.back().hidden) out += c;
        };
        static const std::set<std::string> kHidden{"fonttbl", "colortbl", "stylesheet", "info", "pict", "object", "header", "footer", "htmltag", "themedata"};
        for (size_t i = 0; i < rtf.size();) {
            const char c = rtf[i++];
            if (c == '{') {
                if (groups.size() > 1000) break;
                groups.push_back(groups.back());
                first = true;
                continue;
            }
            if (c == '}') {
                if (groups.size() > 1) groups.pop_back();
                pending = 0;
            } else if (c == '\\' && i < rtf.size()) {
                if (!isalpha(static_cast<unsigned char>(rtf[i]))) {
                    const char symbol = rtf[i++];
                    if (symbol == '\'' && i + 2 <= rtf.size()) {
                        add(char(std::strtoul(rtf.substr(i, 2).c_str(), nullptr, 16)));
                        i += 2;
                    } else if (symbol == '*' && first) {
                        groups.back().hidden = true;
                    } else if (symbol == '~') {
                        put(L' ');
                    } else if (symbol == '\\' || symbol == '{' || symbol == '}') {
                        add(symbol);
                    }
                } else {
                    std::string word;
                    while (i < rtf.size() && isalpha(static_cast<unsigned char>(rtf[i]))) word += rtf[i++];
                    std::string digits;
                    while (i < rtf.size() && digits.size() < 9 && (isdigit(static_cast<unsigned char>(rtf[i])) || (digits.empty() && rtf[i] == '-'))) digits += rtf[i++];
                    if (i < rtf.size() && rtf[i] == ' ') ++i;
                    const int value = std::atoi(digits.c_str());
                    if (kHidden.contains(word)) groups.back().hidden = true;
                    else if (word == "par" || word == "line" || word == "row") put(L'\n');
                    else if (word == "tab" || word == "cell") put(L'\t');
                    else if (word == "ansicpg" && IsValidCodePage(UINT(value))) page = UINT(value);
                    else if (word == "uc") groups.back().skip = std::clamp(value, 0, 8);
                    else if (word == "htmlrtf") groups.back().hidden = digits != "0";
                    else if (word == "u") {
                        put(wchar_t(value));
                        pending = groups.back().skip;
                    }
                }
            } else if (c != '\r' && c != '\n') {
                add(c);
            }
            first = false;
        }
        flush();
        return text::clean(text::narrow(out));
    }
}
