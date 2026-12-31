#include "mime.h"

#include "text.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <cstdlib>

namespace mime {
    namespace {
        constexpr std::string_view kDigits = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

        int hex(char c) {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'A' && c <= 'F') return c - 'A' + 10;
            if (c >= 'a' && c <= 'f') return c - 'a' + 10;
            return -1;
        }

        bool isSpace(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

        // "=41" or "%41" to "A".
        std::string unescape(std::string_view data, char mark, bool underscoreIsSpace) {
            std::string out;
            out.reserve(data.size());
            for (size_t i = 0; i < data.size(); ++i) {
                if (data[i] == mark && i + 2 < data.size() && hex(data[i + 1]) >= 0 && hex(data[i + 2]) >= 0) {
                    out += char(hex(data[i + 1]) * 16 + hex(data[i + 2]));
                    i += 2;
                } else if (underscoreIsSpace && data[i] == '_') {
                    out += ' ';
                } else {
                    out += data[i];
                }
            }
            return out;
        }

        std::string quotedPrintable(std::string_view data) {
            std::string joined;
            joined.reserve(data.size());
            for (size_t i = 0; i < data.size(); ++i) {
                if (data[i] == '=') {
                    size_t end = i + 1;
                    while (end < data.size() && (data[end] == ' ' || data[end] == '\t' || data[end] == '\r')) ++end;
                    if (end == data.size() || data[end] == '\n') {
                        i = end;
                        continue;
                    }
                }
                joined += data[i];
            }
            return unescape(joined, '=', false);
        }

        UINT codePage(std::string_view charset) {
            static const std::map<std::string, UINT> known = {
                {"", 0}, {"utf-8", CP_UTF8}, {"utf8", CP_UTF8}, {"us-ascii", 0}, {"ascii", 0},
                {"iso-8859-1", 1252}, {"latin1", 1252}, {"cp1252", 1252}, {"iso-8859-9", 1254}, {"koi8-r", 20866},
                {"koi8-u", 21866}, {"gb2312", 936}, {"gbk", 936}, {"gb18030", 54936}, {"big5", 950},
                {"shift_jis", 932}, {"shift-jis", 932}, {"euc-jp", 20932}, {"iso-2022-jp", 50220}, {"euc-kr", 949},
                {"ks_c_5601-1987", 949}, {"tis-620", 874}, {"macintosh", 10000},
            };
            const std::string name = text::lower(charset);
            if (const auto found = known.find(name); found != known.end()) return found->second;
            if (name.starts_with("iso-8859-")) return 28590u + UINT(std::atoi(name.c_str() + 9));
            if (name.starts_with("windows-")) return UINT(std::atoi(name.c_str() + 8));
            return 0;
        }

        bool isUtf8(std::string_view data) {
            return data.empty() || MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, data.data(), int(data.size()),
                                                       nullptr, 0) > 0;
        }

        // Host of the first web address in the text, without "www.".
        std::string siteIn(std::string_view value) {
            const std::string s = text::lower(text::trim(value));
            size_t start = 0;
            if (const size_t scheme = s.find("://"); scheme != std::string::npos) start = scheme + 3;
            else if (!s.starts_with("www.")) return {};
            std::string host = s.substr(start, s.find_first_of("/?#: \"'<>", start) - start);
            if (const size_t user = host.rfind('@'); user != std::string::npos) host.erase(0, user + 1);
            if (host.starts_with("www.")) host.erase(0, 4);
            return host.find('.') == std::string::npos ? std::string() : host;
        }

        // Reads "&amp;" and the like; i is at the "&" and ends at the ";".
        std::string entity(std::string_view html, size_t &i) {
            static const std::map<std::string_view, std::string_view> known = {
                {"amp", "&"}, {"lt", "<"}, {"gt", ">"}, {"quot", "\""}, {"apos", "'"}, {"nbsp", " "}, {"euro", "€"},
                {"copy", "©"}, {"reg", "®"}, {"hellip", "…"}, {"ndash", "–"}, {"mdash", "—"}, {"lsquo", "‘"},
                {"rsquo", "’"}, {"ldquo", "“"}, {"rdquo", "”"}, {"bull", "•"}, {"middot", "·"}, {"eacute", "é"},
                {"egrave", "è"}, {"euml", "ë"}, {"iuml", "ï"}, {"ouml", "ö"}, {"uuml", "ü"}, {"auml", "ä"},
                {"zwnj", ""}, {"zwj", ""}, {"shy", ""},
            };
            const size_t end = html.find(';', i);
            if (end == std::string_view::npos || end - i > 10) return "&";
            const std::string_view name = html.substr(i + 1, end - i - 1);
            std::string result;
            if (const auto found = known.find(name); found != known.end()) {
                result = found->second;
            } else if (name.size() > 1 && name[0] == '#') {
                const bool isHex = name[1] == 'x' || name[1] == 'X';
                const unsigned long code =
                    std::strtoul(std::string(name.substr(isHex ? 2 : 1)).c_str(), nullptr, isHex ? 16 : 10);
                const bool invisible = code == 0x200B || code == 0x200C || code == 0x200D || code == 0xFEFF ||
                                       code == 0x34F || code == 0xAD;
                if (code > 0xFFFF && code < 0x110000) {
                    const wchar_t pair[] = {wchar_t(0xD7C0 + (code >> 10)), wchar_t(0xDC00 + (code & 0x3FF))};
                    result = text::narrow({pair, 2});
                } else if (code >= 32 && code <= 0xFFFF && !invisible) {
                    const wchar_t one = code == 0xA0 ? L' ' : wchar_t(code);
                    result = text::narrow({&one, 1});
                }
            } else {
                return "&";
            }
            i = end;
            return result;
        }
    }

    std::string base64(std::string_view encoded) {
        static const std::array<signed char, 256> values = [] {
            std::array<signed char, 256> table{};
            table.fill(-1);
            for (size_t i = 0; i < kDigits.size(); ++i) table[size_t(kDigits[i])] = static_cast<signed char>(i);
            return table;
        }();
        std::string out;
        out.reserve(encoded.size() * 3 / 4);
        unsigned bits = 0;
        int count = 0;
        for (const char c: encoded) {
            const int value = values[static_cast<unsigned char>(c)];
            if (value < 0) continue;
            bits = bits << 6 | unsigned(value);
            if ((count += 6) >= 8) out += char(bits >> (count -= 8) & 0xFF);
        }
        return out;
    }

    std::string toBase64(std::string_view data) {
        std::string out;
        for (size_t i = 0; i < data.size(); i += 3) {
            unsigned bits = 0;
            for (size_t k = 0; k < 3; ++k) bits = bits << 8 | (i + k < data.size() ? static_cast<unsigned char>(data[i + k]) : 0u);
            for (size_t k = 0; k < 4; ++k) out += i + k <= data.size() ? kDigits[bits >> (18 - 6 * k) & 63] : '=';
        }
        return out;
    }

    std::string decode(std::string_view encoding, std::string_view data) {
        const std::string name = text::lower(encoding);
        if (name == "base64") return base64(data);
        if (name == "quoted-printable") return quotedPrintable(data);
        return std::string(data);
    }

    std::string toUtf8(std::string_view charset, std::string_view data) {
        UINT page = codePage(charset);
        // Senders often leave the charset out or get it wrong; valid UTF-8 is rarely an accident.
        if (page == 0 || (page == 1252 && isUtf8(data))) page = isUtf8(data) ? CP_UTF8 : 1252;
        if (page == CP_UTF8) return text::clean(data);
        const int size = MultiByteToWideChar(page, 0, data.data(), int(data.size()), nullptr, 0);
        if (size <= 0) return text::clean(data);
        std::wstring wide(size_t(size), L'\0');
        MultiByteToWideChar(page, 0, data.data(), int(data.size()), wide.data(), size);
        return text::clean(text::narrow(wide));
    }

    std::string header(std::string_view value) {
        std::string out, plain, encoded, charset;
        const auto flushEncoded = [&] {
            if (!encoded.empty()) out += toUtf8(charset, encoded);
            encoded.clear();
        };
        for (size_t i = 0; i < value.size();) {
            const size_t q1 = value.substr(i, 2) == "=?" ? value.find('?', i + 2) : std::string_view::npos;
            const size_t end = q1 != std::string_view::npos && q1 + 3 < value.size() && value[q1 + 2] == '?'
                                   ? value.find("?=", q1 + 3)
                                   : std::string_view::npos;
            if (end == std::string_view::npos) {
                plain += value[i++];
                continue;
            }
            // White space between two encoded words does not count.
            const bool onlySpace = std::all_of(plain.begin(), plain.end(), isSpace);
            std::string name(value.substr(i + 2, q1 - i - 2));
            name = name.substr(0, name.find('*'));
            if (!(onlySpace && !encoded.empty())) {
                flushEncoded();
                out += toUtf8("", plain);
            } else if (name != charset) {
                flushEncoded();
            }
            plain.clear();
            charset = name;
            const std::string_view data = value.substr(q1 + 3, end - q1 - 3);
            encoded += value[q1 + 1] == 'b' || value[q1 + 1] == 'B' ? base64(data) : unescape(data, '=', true);
            i = end + 2;
        }
        flushEncoded();
        out += toUtf8("", plain);
        std::erase(out, '\n');
        return text::trim(out);
    }

    std::string extended(std::string_view value) {
        const size_t first = value.find('\'');
        const size_t second = first == std::string_view::npos ? first : value.find('\'', first + 1);
        if (second == std::string_view::npos) return toUtf8("", unescape(value, '%', false));
        return toUtf8(value.substr(0, first), unescape(value.substr(second + 1), '%', false));
    }

    std::vector<Address> addresses(std::string_view value) {
        std::vector<Address> result;
        std::string plain, inside;
        bool quoted = false, angle = false, hasAngle = false;
        int comment = 0;
        const auto finish = [&] {
            Address address{hasAngle ? header(plain) : std::string(), text::clean(text::trim(hasAngle ? inside : plain))};
            if (!address.address.empty()) result.push_back(std::move(address));
            plain.clear();
            inside.clear();
            hasAngle = false;
        };
        for (size_t i = 0; i < value.size(); ++i) {
            const char c = value[i];
            if (quoted) {
                if (c == '\\' && i + 1 < value.size()) plain += value[++i];
                else if (c == '"') quoted = false;
                else plain += c;
            } else if (comment > 0) {
                comment += c == '(' ? 1 : c == ')' ? -1 : 0;
            } else if (angle) {
                if (c == '>') angle = false;
                else inside += c;
            } else if (c == '"') quoted = true;
            else if (c == '(') ++comment;
            else if (c == '<') angle = hasAngle = true;
            else if (c == ',' || c == ';') finish();
            else if (c == ':') plain.clear(); // "Group: a@x, b@x;"
            else plain += c;
        }
        finish();
        return result;
    }

    std::map<std::string, std::string> headers(std::string_view block) {
        std::map<std::string, std::string> result;
        std::string name, value;
        const auto finish = [&] {
            if (!name.empty()) result.emplace(name, text::trim(value));
            name.clear();
            value.clear();
        };
        for (size_t start = 0; start < block.size();) {
            size_t end = block.find('\n', start);
            if (end == std::string_view::npos) end = block.size();
            std::string_view line = block.substr(start, end - start);
            start = end + 1;
            if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
            if (!line.empty() && (line[0] == ' ' || line[0] == '\t')) {
                value += line;
                continue;
            }
            finish();
            const size_t colon = line.find(':');
            if (colon == std::string_view::npos) continue;
            name = text::lower(text::trim(line.substr(0, colon)));
            value = line.substr(colon + 1);
        }
        finish();
        return result;
    }

    std::string htmlToText(std::string_view html) {
        const std::string low = text::lower(html);
        std::string out;
        const auto space = [&](char c) {
            while (c == '\n' && !out.empty() && out.back() == ' ') out.pop_back();
            if (!out.empty() && out.back() != '\n' && !(c == ' ' && out.back() == ' ')) out += c;
        };
        for (size_t i = 0; i < html.size(); ++i) {
            if (html[i] == '<') {
                if (low.compare(i, 4, "<!--") == 0) {
                    const size_t end = low.find("-->", i + 4);
                    if (end == std::string::npos) break;
                    i = end + 2;
                    continue;
                }
                bool skipped = false;
                for (const std::string_view tag: {"style", "script", "title", "head"}) {
                    if (low.compare(i + 1, tag.size(), tag) != 0 || i + 1 + tag.size() >= low.size() ||
                        std::isalpha(static_cast<unsigned char>(low[i + 1 + tag.size()]))) continue;
                    const size_t end = low.find("</" + std::string(tag), i);
                    if (end == std::string::npos) return text::trim(out);
                    i = low.find('>', end);
                    skipped = true;
                    break;
                }
                if (skipped) {
                    if (i == std::string::npos) break;
                    continue;
                }
                const size_t end = low.find('>', i);
                if (end == std::string::npos) break;
                size_t nameStart = i + 1;
                if (low[nameStart] == '/') ++nameStart;
                const std::string name = low.substr(nameStart, low.find_first_of(" \t\r\n/>", nameStart) - nameStart);
                static constexpr std::string_view blocks[] = {"p", "div", "br", "tr", "li", "h1", "h2", "h3", "h4", "table", "ul", "ol", "hr", "blockquote"};
                if (std::ranges::find(blocks, name) != std::end(blocks)) space('\n');
                else if (name == "td") space(' ');
                i = end;
            } else if (html[i] == '&') {
                const std::string decoded = entity(html, i);
                if (decoded == " ") space(' ');
                else out += decoded;
            } else if (isSpace(html[i])) {
                space(' ');
            } else {
                out += html[i];
            }
        }
        return text::trim(out);
    }

    bool mentions(std::string_view html, std::string_view text, const std::string &address) {
        const std::string own = text::lower(address);
        if (own.empty()) return false;
        const std::string low = text::lower(html), link = "mailto:" + own;
        for (size_t at = low.find(link); at != std::string::npos; at = low.find(link, at + 1)) {
            const size_t after = at + link.size();
            if (after >= low.size() || std::string_view("\"'?> ").find(low[after]) == std::string_view::npos) continue;
            const size_t open = low.find('>', after);
            const size_t close = open == std::string::npos ? open : low.find("</a", open);
            if (close == std::string::npos) return false;
            if (text::trim(htmlToText(std::string_view(html).substr(open + 1, close - open - 1))).starts_with('@')) return true;
        }
        const std::string plain = text::lower(text);
        return plain.starts_with("@" + own) || plain.find(" @" + own) != std::string::npos || plain.find("\n@" + own) != std::string::npos;
    }

    std::string preview(std::string_view text) {
        constexpr size_t kLength = 160;
        std::string out;
        for (const char c: text) {
            if (isSpace(c)) {
                if (!out.empty() && out.back() != ' ') out += ' ';
            } else {
                // Stop between characters, not inside one.
                if (out.size() >= kLength && (static_cast<unsigned char>(c) & 0xC0) != 0x80) break;
                out += c;
            }
        }
        return text::trim(out);
    }

    bool hasMisleadingLink(std::string_view html) {
        const std::string low = text::lower(html);
        for (size_t i = low.find("<a"); i != std::string::npos; i = low.find("<a", i + 2)) {
            if (i + 2 >= low.size() || !isSpace(low[i + 2])) continue;
            const size_t open = low.find('>', i), close = open == std::string::npos ? open : low.find("</a", open);
            if (close == std::string::npos) return false;
            const std::string_view tag = std::string_view(low).substr(i, open - i);
            const size_t href = tag.find("href=");
            if (href == std::string_view::npos) continue;
            std::string_view target = tag.substr(href + 5);
            if (!target.empty() && (target[0] == '"' || target[0] == '\'')) target.remove_prefix(1);
            const std::string goes = siteIn(target);
            const std::string shows = siteIn(htmlToText(std::string_view(low).substr(open + 1, close - open - 1)));
            if (goes.empty() || shows.empty() || goes == shows) continue;
            if (goes.ends_with("." + shows) || shows.ends_with("." + goes)) continue;
            return true;
        }
        return false;
    }
}
