#include "compose.h"

#include "text.h"

#include <windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <ctime>
#include <stdexcept>

namespace mime {
    namespace {
        constexpr size_t kLine = 76;

        bool ascii(std::string_view value) {
            return std::ranges::all_of(value, [](unsigned char c) { return c >= 0x20 && c < 0x7f; });
        }

        // Nothing the user or a mail supplies may start a new header.
        std::string oneLine(const std::string &value) {
            std::string out;
            for (const char c: value) {
                if (static_cast<unsigned char>(c) >= 0x20 && c != 0x7f) out += c;
                else if (!out.empty() && out.back() != ' ') out += ' ';
            }
            return text::trim(out);
        }

        std::string wrapped(std::string_view data) {
            const std::string encoded = toBase64(data);
            std::string out;
            out.reserve(encoded.size() + encoded.size() / kLine * 2 + 2);
            for (size_t i = 0; i < encoded.size(); i += kLine) out.append(encoded, i, kLine).append("\r\n");
            return out;
        }

        std::string quotedPrintable(std::string_view data) {
            static constexpr char kHex[] = "0123456789ABCDEF";
            std::string out;
            size_t line = 0;
            const auto put = [&](std::string_view piece) {
                if (line + piece.size() > kLine - 1) {
                    out += "=\r\n";
                    line = 0;
                }
                out += piece;
                line += piece.size();
            };
            for (size_t i = 0; i < data.size(); ++i) {
                const unsigned char c = static_cast<unsigned char>(data[i]);
                if (c == '\r') continue;
                if (c == '\n') {
                    out += "\r\n";
                    line = 0;
                    continue;
                }
                const bool last = i + 1 == data.size() || data[i + 1] == '\n' || data[i + 1] == '\r';
                // A dot or "From" at the start of a line is changed by some servers.
                const bool plain = (c > 0x20 && c < 0x7f && c != '=' && !(line == 0 && (c == '.' || c == 'F'))) || ((c == ' ' || c == '\t') && !last);
                if (plain) put(std::string_view(&data[i], 1));
                else put(std::string{'=', kHex[c >> 4], kHex[c & 15]});
            }
            if (line) out += "\r\n";
            return out;
        }

        std::string quoted(const std::string &value) {
            std::string out = "\"";
            for (const char c: value) {
                if (c == '"' || c == '\\') out += '\\';
                out += c;
            }
            return out + '"';
        }

        std::string written(const Address &address) {
            const std::string name = oneLine(address.name), where = wireAddress(address.address);
            if (name.empty() || name == address.address) return where;
            return (ascii(name) ? quoted(name) : encodedWords(name, 0)) + " <" + where + ">";
        }

        std::string list(const std::vector<Address> &all) {
            std::string out;
            for (const Address &one: all) out += (out.empty() ? "" : ",\r\n ") + written(one);
            return out;
        }

        // References may get long; a line stays under the limit of 998.
        std::string folded(const std::string &value) {
            std::string out = oneLine(value);
            size_t start = 0;
            while (out.size() - start > kLine) {
                size_t space = out.find(' ', start + 1);
                if (space == std::string::npos) break;
                out.insert(space, "\r\n");
                start = space + 2;
            }
            return out;
        }

        std::string parameter(const char *name, const std::string &value) {
            if (ascii(value)) return std::string("; ") + name + "=" + quoted(value);
            static constexpr char kHex[] = "0123456789ABCDEF";
            std::string out = std::string(";\r\n ") + name + "*=utf-8''";
            for (const unsigned char c: value) {
                if (isalnum(c) && c < 0x80 || c == '.' || c == '-' || c == '_') out += char(c);
                else out += std::string{'%', kHex[c >> 4], kHex[c & 15]};
            }
            return out;
        }

        std::string safeType(const std::string &type) {
            const bool ok = type.find('/') != std::string::npos && std::ranges::all_of(type, [](unsigned char c) {
                return c < 0x80 && (isalnum(c) || c == '/' || c == '-' || c == '.' || c == '+');
            });
            return ok ? text::lower(type) : "application/octet-stream";
        }

        bool sevenBit(const std::string &data) {
            size_t line = 0;
            for (const unsigned char c: data) {
                if (c >= 0x80 || c == 0) return false;
                line = c == '\n' ? 0 : line + 1;
                if (line > 990) return false;
            }
            return true;
        }

        std::string filePart(const File &file) {
            const std::string name = oneLine(file.name).empty() ? "file" : oneLine(file.name);
            std::string type = safeType(file.type);
            // A mail inside a mail may not be base64; one that needs it travels as an ordinary file.
            const bool raw = type == "message/rfc822" && sevenBit(file.data);
            if (type.starts_with("message/") && !raw || type.starts_with("multipart/")) type = "application/octet-stream";
            std::string out = "Content-Type: " + type + parameter("name", name) + "\r\n";
            out += file.contentId.empty() ? "Content-Disposition: attachment" : "Content-Disposition: inline";
            out += parameter("filename", name) + "\r\n";
            if (!file.contentId.empty()) out += "Content-ID: <" + oneLine(file.contentId) + ">\r\n";
            if (!raw) return out + "Content-Transfer-Encoding: base64\r\n\r\n" + wrapped(file.data);
            out += "Content-Transfer-Encoding: 7bit\r\n\r\n";
            for (const char c: file.data) {
                if (c == '\n' && !out.ends_with('\r')) out += '\r';
                out += c;
            }
            return out + "\r\n";
        }

        std::string multipart(const char *kind, const std::vector<std::string> &parts) {
            const std::string mark = "=_" + random(16); // "=_" never appears in quoted-printable or base64
            std::string out = std::string("Content-Type: multipart/") + kind + "; boundary=\"" + mark + "\"\r\n\r\n";
            for (const std::string &part: parts) {
                out += "--" + mark + "\r\n" + part;
                if (!out.ends_with("\r\n")) out += "\r\n";
            }
            return out + "--" + mark + "--\r\n";
        }

        std::string textPart(const char *kind, const std::string &content) {
            return std::string("Content-Type: text/") + kind + "; charset=utf-8\r\nContent-Transfer-Encoding: quoted-printable\r\n\r\n" +
                   quotedPrintable(content);
        }
    }

    std::string random(size_t bytes) {
        std::vector<unsigned char> data(bytes);
        if (BCryptGenRandom(nullptr, data.data(), ULONG(bytes), BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0) {
            throw std::runtime_error("no random numbers");
        }
        static constexpr char kHex[] = "0123456789abcdef";
        std::string out;
        for (const unsigned char c: data) out += {kHex[c >> 4], kHex[c & 15]};
        return out;
    }

    std::string newMessageId(const std::string &address) {
        const std::string wire = wireAddress(address);
        return "<" + random(16) + wire.substr(wire.rfind('@')) + ">";
    }

    std::string wireAddress(const std::string &address) {
        const std::string whole = text::trim(address);
        const size_t at = whole.rfind('@');
        const bool wrong = at == std::string::npos || at == 0 || at + 1 == whole.size() || whole.size() > 254 ||
                           std::ranges::any_of(whole, [](unsigned char c) { return c <= 0x20 || c == 0x7f || c == '<' || c == '>' || c == ',' || c == ';' || c == '"'; });
        if (wrong) throw std::invalid_argument(whole);
        const std::string domain = whole.substr(at + 1);
        if (ascii(domain)) return whole;
        const std::wstring wide = text::wide(domain);
        wchar_t converted[256];
        const int size = IdnToAscii(0, wide.c_str(), int(wide.size()), converted, 255);
        if (size <= 0) throw std::invalid_argument(whole);
        return whole.substr(0, at + 1) + text::narrow(std::wstring(converted, size_t(size)));
    }

    std::string encodedWords(const std::string &value, size_t used) {
        std::string out, piece;
        const auto flush = [&] {
            if (piece.empty()) return;
            out += (out.empty() ? "" : "\r\n ") + ("=?utf-8?B?" + toBase64(piece) + "?=");
            piece.clear();
            used = 0;
        };
        for (size_t i = 0; i < value.size();) {
            size_t next = i + 1;
            while (next < value.size() && (static_cast<unsigned char>(value[next]) & 0xc0) == 0x80) ++next;
            if (used + 14 + (piece.size() + next - i + 2) / 3 * 4 > kLine) flush();
            piece.append(value, i, next - i);
            i = next;
        }
        flush();
        return out;
    }

    std::string date(int64_t seconds) {
        static constexpr const char *kDays[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
        static constexpr const char *kMonths[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
        const time_t moment = time_t(seconds);
        tm local{};
        localtime_s(&local, &moment);
        const int offset = int((_mkgmtime64(&local) - moment) / 60);
        localtime_s(&local, &moment); // _mkgmtime64 may change it
        char out[64];
        snprintf(out, sizeof out, "%s, %d %s %d %02d:%02d:%02d %c%02d%02d", kDays[local.tm_wday], local.tm_mday, kMonths[local.tm_mon],
                 local.tm_year + 1900, local.tm_hour, local.tm_min, local.tm_sec, offset < 0 ? '-' : '+', abs(offset) / 60, abs(offset) % 60);
        return out;
    }

    std::string compose(const Outgoing &mail, bool showBcc) {
        std::string out = "From: " + written(mail.from) + "\r\n";
        const auto add = [&](const std::string &name, const std::string &value) {
            if (!value.empty()) out += name + ": " + value + "\r\n";
        };
        if (!mail.sender.address.empty()) add("Sender", written(mail.sender));
        add("To", list(mail.to));
        add("Cc", list(mail.cc));
        if (showBcc) add("Bcc", list(mail.bcc));
        if (!mail.replyTo.empty()) add("Reply-To", wireAddress(mail.replyTo));
        const std::string subject = oneLine(mail.subject);
        add("Subject", ascii(subject) && subject.size() < 900 ? folded(subject) : encodedWords(subject, 9));
        add("Date", date(mail.date));
        add("Message-ID", oneLine(mail.messageId));
        add("In-Reply-To", oneLine(mail.inReplyTo));
        add("References", folded(mail.references));
        if (mail.priority == "high") out += "Importance: High\r\nX-Priority: 1\r\n";
        if (mail.priority == "low") out += "Importance: Low\r\nX-Priority: 5\r\n";
        if (mail.sensitivity == "Personal" || mail.sensitivity == "Private" || mail.sensitivity == "Company-Confidential") add("Sensitivity", mail.sensitivity);
        if (mail.receipt) add("Disposition-Notification-To", written(mail.from));
        for (const auto &[name, value]: mail.extra) add(oneLine(name), folded(value));
        out += "MIME-Version: 1.0\r\n";

        std::string body = textPart("plain", mail.text);
        std::vector<std::string> attached;
        std::vector<std::string> related;
        for (const File &file: mail.files) (file.contentId.empty() || mail.html.empty() ? attached : related).push_back(filePart(file));
        if (!mail.html.empty()) {
            std::string html = textPart("html", mail.html);
            if (!related.empty()) {
                related.insert(related.begin(), html);
                html = multipart("related", related);
            }
            body = multipart("alternative", {body, html});
        } else if (!mail.calendar.empty()) {
            // Mail programs look for this very form to show the buttons of an invitation.
            std::string part = textPart("calendar", mail.calendar);
            part.insert(part.find("\r\n"), "; method=" + oneLine(mail.method));
            body = multipart("alternative", {body, part});
        }
        if (!attached.empty()) {
            attached.insert(attached.begin(), body);
            body = multipart("mixed", attached);
        }
        return out + (mail.seal ? mail.seal(body) : body);
    }
}
