#include "imap.h"

#include "mime.h"
#include "oauth.h"
#include "text.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <ctime>
#include <utility>
#include <cstdio>

const Node &Node::operator[](size_t index) const {
    static const Node none{false, true, {}, {}};
    return index < items.size() ? items[index] : none;
}

namespace {
    constexpr int kMaxDepth = 60;
    constexpr int64_t kMaxLiteral = 200ll << 20;

    std::string upper(std::string_view value) {
        std::string result(value);
        for (char &c: result) if (c >= 'a' && c <= 'z') c = char(c - 32);
        return result;
    }

    int64_t number(std::string_view value) {
        int64_t result = 0;
        std::from_chars(value.data(), value.data() + value.size(), result);
        return result;
    }

    class Parser {
    public:
        explicit Parser(std::string_view in) : in_(in) {}

        std::vector<Node> items(int depth = 0) {
            if (depth > kMaxDepth) throw NetError("protocol", "answer nested too deeply");
            std::vector<Node> result;
            while (at_ < in_.size()) {
                const char c = in_[at_];
                if (c == ' ') {
                    ++at_;
                } else if (c == ')') {
                    if (depth > 0) return result;
                    ++at_;
                } else if (c == '(') {
                    ++at_;
                    Node list;
                    list.list = true;
                    list.items = items(depth + 1);
                    ++at_; // the ")"
                    result.push_back(std::move(list));
                } else {
                    result.push_back(word(c));
                }
            }
            return result;
        }

    private:
        Node word(char c) {
            Node node;
            if (c == '"') {
                for (++at_; at_ < in_.size() && in_[at_] != '"'; ++at_) {
                    if (in_[at_] == '\\' && at_ + 1 < in_.size()) ++at_;
                    node.text += in_[at_];
                }
                ++at_;
                return node;
            }
            if (c == '{') {
                const size_t end = in_.find("}\r\n", at_);
                if (end != std::string_view::npos) {
                    const size_t size = size_t(std::max<int64_t>(0, number(in_.substr(at_ + 1))));
                    node.text = in_.substr(std::min(in_.size(), end + 3), size);
                    at_ = std::min(in_.size(), end + 3 + size);
                    return node;
                }
            }
            // "BODY[HEADER.FIELDS (FROM TO)]" is one word.
            int bracket = 0;
            const size_t start = at_;
            for (; at_ < in_.size(); ++at_) {
                const char d = in_[at_];
                if (d == '[') ++bracket;
                else if (d == ']') --bracket;
                else if (bracket <= 0 && (d == ' ' || d == '(' || d == ')')) break;
            }
            node.text = in_.substr(start, at_ - start);
            node.nil = node.text == "NIL";
            if (node.nil) node.text.clear();
            return node;
        }

        std::string_view in_;
        size_t at_ = 0;
    };

    std::map<std::string, std::string> parameters(const Node &list) {
        std::map<std::string, std::string> result;
        for (size_t i = 0; i + 1 < list.items.size(); i += 2) result[text::lower(list[i].text)] = list[i + 1].text;
        return result;
    }

    // Plain, encoded ("name*") or cut in pieces ("name*0*").
    std::string parameter(const std::map<std::string, std::string> &all, const std::string &name) {
        if (const auto found = all.find(name + "*"); found != all.end()) return mime::extended(found->second);
        if (const auto found = all.find(name); found != all.end()) return mime::header(found->second);
        std::string joined;
        bool encoded = false;
        for (int i = 0;; ++i) {
            const std::string key = name + "*" + std::to_string(i);
            if (const auto found = all.find(key); found != all.end()) joined += found->second;
            else if (const auto star = all.find(key + "*"); star != all.end()) {
                joined += star->second;
                encoded = true;
            } else break;
        }
        return encoded ? mime::extended(joined) : mime::header(joined);
    }

    void walk(const Node &node, const std::string &section, const std::string &parent, std::vector<Part> &out) {
        if (node[0].list) {
            size_t count = 0;
            while (node[count].list) ++count;
            const std::string kind = text::lower(node[count].text);
            for (size_t i = 0; i < count; ++i) {
                walk(node[i], (section.empty() ? "" : section + ".") + std::to_string(i + 1), kind, out);
            }
            return;
        }
        const std::string type = text::lower(node[0].text), subtype = text::lower(node[1].text);
        const auto settings = parameters(node[2]);
        Part part;
        part.section = section.empty() ? "1" : section;
        part.mime = text::clean(type + "/" + subtype);
        part.contentId = text::clean(node[3].text);
        if (part.contentId.starts_with('<')) part.contentId = part.contentId.substr(1, part.contentId.size() - 2);
        part.encoding = text::lower(node[5].text);
        part.size = number(node[6].text);
        // Extra fields of text and mail parts come before the disposition.
        const size_t extra = type == "text" ? 8 : part.mime == "message/rfc822" ? 10 : 7;
        const Node &disposition = node[extra + 1];
        const std::string placed = text::lower(disposition[0].text);
        part.name = parameter(parameters(disposition[1]), "filename");
        if (part.name.empty()) part.name = parameter(settings, "name");
        if (const auto charset = settings.find("charset"); charset != settings.end()) part.charset = text::clean(charset->second);

        if (type == "text" && (subtype == "html" || subtype == "plain") && placed != "attachment" && part.name.empty()) {
            part.kind = subtype == "html" ? "html" : "text";
        } else if (type == "image" && !part.contentId.empty() && placed != "attachment" &&
                   (parent == "related" || placed == "inline")) {
            part.kind = "inline";
        } else {
            part.kind = "attachment";
        }
        out.push_back(std::move(part));
    }

    // "17-Jul-2026 02:44:25 -0700" to ms since 1970.
    int64_t internalDate(const std::string &value) {
        int day = 0, year = 0, hour = 0, minute = 0, second = 0, zone = 0;
        char month[4]{}, sign = '+';
        if (sscanf_s(value.c_str(), "%d-%3s-%d %d:%d:%d %c%d", &day, month, unsigned(sizeof month), &year, &hour,
                     &minute, &second, &sign, 1u, &zone) < 6) return 0;
        const size_t index = std::string_view("janfebmaraprmayjunjulaugsepoctnovdec").find(text::lower(month));
        if (index == std::string_view::npos) return 0;
        const std::chrono::year_month_day date{std::chrono::year(year), std::chrono::month(unsigned(index / 3 + 1)),
                                               std::chrono::day(unsigned(day))};
        if (!date.ok()) return 0;
        const int64_t offset = (zone / 100 * 60 + zone % 100) * (sign == '-' ? -1 : 1);
        const int64_t days = std::chrono::sys_days(date).time_since_epoch().count();
        return (((days * 24 + hour) * 60 + minute - offset) * 60 + second) * 1000;
    }

    std::string guessRole(const std::string &name) {
        static const std::map<std::string, std::string> known = {
            {"sent", "sent"}, {"sent items", "sent"}, {"sent messages", "sent"}, {"sent mail", "sent"},
            {"verzonden", "sent"}, {"verzonden items", "sent"}, {"verzonden berichten", "sent"},
            {"drafts", "drafts"}, {"draft", "drafts"}, {"concepten", "drafts"},
            {"trash", "trash"}, {"deleted items", "trash"}, {"deleted messages", "trash"}, {"deleted", "trash"},
            {"prullenbak", "trash"}, {"verwijderde items", "trash"},
            {"junk", "junk"}, {"junk email", "junk"}, {"junk e-mail", "junk"}, {"spam", "junk"},
            {"bulk mail", "junk"}, {"ongewenst", "junk"}, {"ongewenste e-mail", "junk"}, {"ongewenste reclame", "junk"},
            {"archive", "archive"}, {"archives", "archive"}, {"archief", "archive"},
        };
        const auto found = known.find(text::lower(name.substr(name.rfind('/') + 1)));
        return found == known.end() ? "" : found->second;
    }
}

// "17-Jul-2026 02:44:25 +0000" in quotes, with a space after it.
static std::string stamp(int64_t date) {
    const std::time_t seconds = date / 1000;
    std::tm time{};
    if (gmtime_s(&time, &seconds)) return "";
    static constexpr const char *kMonths[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    char text[64];
    std::snprintf(text, sizeof(text), "\"%02d-%s-%04d %02d:%02d:%02d +0000\" ", time.tm_mday, kMonths[time.tm_mon], time.tm_year + 1900,
                  time.tm_hour, time.tm_min, time.tm_sec);
    return text;
}

namespace imap {
    std::vector<Node> parse(std::string_view line) { return Parser(line).items(); }

    int64_t date(const std::string &value) { return internalDate(value); }

    std::string quote(std::string_view value) {
        std::string out = "\"";
        for (const char c: value) {
            if (c == '\r' || c == '\n' || c == '\0') throw NetError("protocol", "line break in a value");
            if (c == '"' || c == '\\') out += '\\';
            out += c;
        }
        return out + '"';
    }

    std::string decodeFolderName(std::string_view in) {
        std::string out;
        for (size_t i = 0; i < in.size(); ++i) {
            const size_t end = in[i] == '&' ? in.find('-', i) : std::string_view::npos;
            if (end == std::string_view::npos) {
                out += in[i];
                continue;
            }
            if (end == i + 1) out += '&';
            else {
                std::string encoded(in.substr(i + 1, end - i - 1));
                std::ranges::replace(encoded, ',', '/');
                const std::string bytes = mime::base64(encoded);
                std::wstring wide;
                for (size_t k = 0; k + 1 < bytes.size(); k += 2) {
                    wide += wchar_t(static_cast<unsigned char>(bytes[k]) << 8 | static_cast<unsigned char>(bytes[k + 1]));
                }
                out += text::narrow(wide);
            }
            i = end;
        }
        return text::clean(out);
    }

    std::string encodeFolderName(std::string_view in) {
        static constexpr char digits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+,";
        std::string out;
        uint32_t bits = 0;
        int count = 0;
        bool encoded = false;
        const auto close = [&] {
            if (!encoded) return;
            if (count > 0) out += digits[bits << (6 - count) & 63];
            out += '-';
            encoded = false;
            bits = 0;
            count = 0;
        };
        for (const wchar_t c: text::wide(in)) {
            if (c >= 0x20 && c <= 0x7e) {
                close();
                out += char(c);
                if (c == L'&') out += '-';
                continue;
            }
            if (!encoded) out += '&';
            encoded = true;
            bits = bits << 16 | uint16_t(c);
            for (count += 16; count >= 6; count -= 6) out += digits[bits >> (count - 6) & 63];
            bits &= (1u << count) - 1;
        }
        close();
        return out;
    }

    bool isKeyword(std::string_view text) {
        return !text.empty() && std::ranges::all_of(text, [](char c) {
            return c > 0x20 && c < 0x7f && std::string_view("(){%*\"\\]").find(c) == std::string_view::npos;
        });
    }

    std::vector<Part> parts(const Node &bodyStructure) {
        std::vector<Part> result;
        if (!bodyStructure.items.empty()) walk(bodyStructure, "", "", result);
        return result;
    }

    std::vector<int64_t> numbers(std::string_view set) {
        std::vector<int64_t> result;
        while (!set.empty()) {
            const std::string_view range = set.substr(0, set.find(','));
            set.remove_prefix(std::min(set.size(), range.size() + 1));
            const size_t colon = range.find(':');
            const int64_t first = number(range);
            const int64_t last = colon == std::string_view::npos ? first : number(range.substr(colon + 1));
            if (last - first > 1'000'000) throw NetError("protocol", "range too large");
            for (int64_t n = first; n <= last; ++n) result.push_back(n);
        }
        return result;
    }

    std::string set(const std::vector<int64_t> &sorted) {
        std::string out;
        for (size_t i = 0; i < sorted.size();) {
            size_t end = i;
            while (end + 1 < sorted.size() && sorted[end + 1] == sorted[end] + 1) ++end;
            if (!out.empty()) out += ',';
            out += std::to_string(sorted[i]);
            if (end > i) out += ":" + std::to_string(sorted[end]);
            i = end + 1;
        }
        return out;
    }
}

std::string Imap::response() {
    std::string whole = stream_.line();
    for (;;) {
        // A line that ends in {123} goes on with 123 raw bytes.
        const size_t open = whole.ends_with('}') ? whole.rfind('{') : std::string::npos;
        if (open == std::string::npos) return whole;
        int64_t size = 0;
        const char *end = whole.data() + whole.size() - 1;
        const auto parsed = std::from_chars(whole.data() + open + 1, end, size);
        if (parsed.ec != std::errc() || parsed.ptr != end) return whole;
        if (size < 0 || size > kMaxLiteral) throw NetError("protocol", "the server sends too much at once");
        whole += "\r\n";
        whole += stream_.bytes(size_t(size));
        std::string rest = stream_.line();
        // Keeps a literal that itself ends in "}" from being taken for the next one.
        if (!rest.ends_with('}')) return whole + rest;
        whole += rest;
    }
}

std::string Imap::command(const std::string &text, const Handler &untagged, const char *failure) {
    const std::string tag = "a" + std::to_string(++counter_);
    stream_.write(tag + " " + text + "\r\n");
    return answer(tag, untagged, failure);
}

std::string Imap::answer(const std::string &tag, const Handler &untagged, const char *failure) {
    for (;;) {
        const std::string line = response();
        if (line.starts_with("* ")) {
            if (text::startsWithNoCase(line, "* BYE")) throw NetError("closed", text::clean(line.substr(2)));
            std::vector<Node> nodes = imap::parse(std::string_view(line).substr(2));
            if (nodes.size() > 1) {
                const std::string kind = upper(nodes[1].text);
                news_ = news_ || kind == "EXISTS" || kind == "EXPUNGE";
            }
            if (untagged && !nodes.empty()) untagged(nodes);
        } else if (line.starts_with(tag + " ")) {
            const std::string result = line.substr(tag.size() + 1);
            if (text::startsWithNoCase(result, "OK")) return result;
            throw NetError(failure, text::clean(result));
        } else if (line.starts_with("+")) {
            stream_.write("\r\n"); // the server wants more of a login that failed
        }
    }
}

void Imap::readCapabilities(const std::vector<Node> &nodes, size_t from) {
    capabilities_.clear();
    for (size_t i = from; i < nodes.size(); ++i) capabilities_.insert(upper(nodes[i].text));
}

void Imap::askCapabilities() {
    command("CAPABILITY", [this](std::vector<Node> &nodes) {
        if (upper(nodes[0].text) == "CAPABILITY") readCapabilities(nodes, 1);
    });
}

void Imap::connect(const Server &server, const std::string &user, const std::string &password, bool token) {
    stream_.connect(server);
    const std::string greeting = response();
    if (!text::startsWithNoCase(greeting, "* OK")) throw NetError("protocol", text::clean(greeting));
    askCapabilities();
    if (server.security == Security::StartTls) {
        if (!has("STARTTLS")) throw NetError("insecure", server.host + " does not offer STARTTLS");
        command("STARTTLS");
        stream_.upgrade();
        askCapabilities();
    }

    if (token) {
        if (!has("AUTH=XOAUTH2")) throw NetError("login", "the server does not accept this kind of sign-in");
        const std::string tag = "a" + std::to_string(++counter_);
        stream_.write(tag + " AUTHENTICATE XOAUTH2\r\n");
        const std::string line = response();
        if (!line.starts_with("+")) throw NetError("login", text::clean(line));
        stream_.write(oauth::proof(user, password) + "\r\n");
        // A refusal comes as a question first; an empty line asks for the answer itself.
        bool asked = false;
        for (;;) {
            const std::string reply = response();
            if (reply.starts_with("+")) {
                if (std::exchange(asked, true)) throw NetError("login", "the server refused the sign-in");
                stream_.write("\r\n");
            } else if (reply.starts_with(tag + " ")) {
                if (!text::startsWithNoCase(reply, tag + " OK")) throw NetError("login", text::clean(reply.substr(tag.size() + 1)));
                break;
            }
        }
    } else if (has("AUTH=PLAIN")) {
        const std::string proof = mime::toBase64(std::string(1, '\0') + user + std::string(1, '\0') + password);
        if (has("SASL-IR")) {
            command("AUTHENTICATE PLAIN " + proof, {}, "login");
        } else {
            const std::string tag = "a" + std::to_string(++counter_);
            stream_.write(tag + " AUTHENTICATE PLAIN\r\n");
            const std::string line = response();
            if (!line.starts_with("+")) throw NetError("login", text::clean(line));
            stream_.write(proof + "\r\n");
            answer(tag, {}, "login");
        }
    } else if (!has("LOGINDISABLED")) {
        command("LOGIN " + imap::quote(user) + " " + imap::quote(password), {}, "login");
    } else {
        throw NetError("login", "the server does not accept passwords");
    }
    askCapabilities();
    if (has("ENABLE") && has("CONDSTORE")) command("ENABLE CONDSTORE");
}

const std::string &Imap::prefix() {
    if (!prefix_) {
        std::string found;
        if (has("NAMESPACE")) {
            command("NAMESPACE", [&](std::vector<Node> &nodes) {
                if (nodes.size() > 1 && upper(nodes[0].text) == "NAMESPACE") found = nodes[1][0][0].text;
                for (size_t at = 2; at < nodes.size() && at < 4; ++at) {
                    for (const Node &space: nodes[at].items) {
                        if (!space.items.empty() && !space.items[0].text.empty()) shared_.push_back(space.items[0].text);
                    }
                }
            });
        }
        prefix_ = found;
    }
    return *prefix_;
}

void Imap::createFolder(const std::string &path) { command("CREATE " + imap::quote(path)); }

void Imap::renameFolder(const std::string &from, const std::string &to) {
    command("RENAME " + imap::quote(from) + " " + imap::quote(to));
}

void Imap::deleteFolder(const std::string &path) { command("DELETE " + imap::quote(path)); }

void Imap::subscribe(const std::string &path, bool on) {
    try {
        command((on ? "SUBSCRIBE " : "UNSUBSCRIBE ") + imap::quote(path));
    } catch (const NetError &error) {
        if (error.code != "server") throw; // only decides what other programs show
    }
}

std::vector<MailFolder> Imap::folders() {
    const std::string &own = prefix();
    std::vector<MailFolder> result;
    std::set<std::string> taken;
    std::set<std::string> seen;
    std::string all;
    const auto others = [&](const std::string &path) {
        return std::any_of(shared_.begin(), shared_.end(), [&](const std::string &space) { return path.starts_with(space); });
    };
    const auto read = [&](const std::string &pattern) { command(std::string("LIST \"\" ") + imap::quote(pattern) + (has("SPECIAL-USE") && has("LIST-EXTENDED") ? " RETURN (SPECIAL-USE)" : ""),
            [&](std::vector<Node> &nodes) {
                if (upper(nodes[0].text) != "LIST" || nodes.size() < 4) return;
                MailFolder folder;
                folder.path = nodes[3].text;
                if (!seen.insert(folder.path).second) return;
                const bool prefixed = !own.empty() && folder.path.size() > own.size() && folder.path.starts_with(own);
                folder.name = imap::decodeFolderName(std::string_view(folder.path).substr(prefixed ? own.size() : 0));
                const std::string delimiter = nodes[2].text;
                folder.delimiter = delimiter;
                if (delimiter != "/") {
                    // A slash that is part of the name must not look like a level.
                    for (size_t at = 0; (at = folder.name.find('/', at)) != std::string::npos; at += 3) {
                        folder.name.replace(at, 1, "\xE2\x88\x95");
                    }
                }
                if (!delimiter.empty() && delimiter != "/") {
                    for (size_t at = 0; (at = folder.name.find(delimiter, at)) != std::string::npos; ++at) {
                        folder.name.replace(at, delimiter.size(), "/");
                    }
                }
                for (const Node &flag: nodes[1].items) {
                    const std::string name = text::lower(flag.text);
                    if (name == "\\noselect" || name == "\\nonexistent") return;
                    for (const char *role: {"sent", "drafts", "junk", "trash", "archive"}) {
                        if (name == std::string("\\") + role) folder.role = role;
                    }
                    if (name == "\\all") all = folder.path;
                }
                if (upper(folder.path) == "INBOX") folder.role = "inbox";
                // The sent mail of a colleague is not the place for yours.
                if (others(folder.path)) folder.role.clear();
                if (!folder.role.empty() && !taken.insert(folder.role).second) folder.role.clear();
                result.push_back(std::move(folder));
            }); };
    read("*");
    // Not every server names them unasked.
    for (const std::string &space: std::vector<std::string>(shared_)) {
        if (std::any_of(seen.begin(), seen.end(), [&](const std::string &path) { return path.starts_with(space); })) continue;
        try {
            read(space + "*");
        } catch (const NetError &error) {
            if (error.code != "server") throw;
        }
    }
    for (MailFolder &folder: result) {
        // Gmail has no archive folder: archived mail is what is left in "All Mail".
        if (folder.path == all && taken.insert("archive").second) folder.role = "archive";
    }
    for (MailFolder &folder: result) {
        if (!folder.role.empty() || folder.path == all || others(folder.path)) continue;
        const std::string role = guessRole(folder.name);
        if (!role.empty() && taken.insert(role).second) folder.role = role;
    }
    return result;
}

Imap::Selected Imap::select(const std::string &path) {
    Selected result;
    command("SELECT " + imap::quote(path) + (has("CONDSTORE") ? " (CONDSTORE)" : ""), [&](std::vector<Node> &nodes) {
        if (nodes.size() > 1 && upper(nodes[1].text) == "EXISTS") result.exists = number(nodes[0].text);
        if (nodes.size() < 2) return;
        // "[UIDVALIDITY 3857529045]" arrives as one word.
        const std::string code = upper(nodes[1].text);
        if (code.starts_with("[UIDVALIDITY ")) result.uidValidity = number(std::string_view(code).substr(13));
        if (code.starts_with("[UIDNEXT ")) result.uidNext = number(std::string_view(code).substr(9));
        if (code.starts_with("[PERMANENTFLAGS")) {
            for (const Node &node: nodes) {
                if (node.text.find("\\*") != std::string::npos) result.keywords = true;
                for (const Node &flag: node.items) if (flag.text == "\\*") result.keywords = true;
            }
        }
        if (code.starts_with("[HIGHESTMODSEQ ")) result.modSeq = number(std::string_view(code).substr(15));
    });
    news_ = false;
    return result;
}

std::set<int64_t> Imap::searchFor(const std::string &criteria) {
    std::set<int64_t> result;
    command("UID SEARCH " + criteria, [&](std::vector<Node> &nodes) {
        if (upper(nodes[0].text) != "SEARCH") return;
        for (size_t i = 1; i < nodes.size(); ++i) {
            if (const int64_t uid = number(nodes[i].text)) result.insert(uid);
        }
    });
    return result;
}

std::set<int64_t> Imap::search(const std::string &since, const std::string &gmail) {
    return searchFor("UNDELETED" + (since.empty() ? "" : " SINCE " + since) + (gmail.empty() ? "" : " X-GM-RAW " + imap::quote(gmail)));
}

std::set<int64_t> Imap::searchGmail(const std::string &terms) { return searchWith("X-GM-RAW ", terms); }
std::set<int64_t> Imap::searchText(const std::string &words) { return searchWith("UNDELETED TEXT ", words); }

std::set<int64_t> Imap::searchWith(const std::string &what, const std::string &terms) {
    const std::string quoted = imap::quote(terms); // refuses line breaks
    if (std::ranges::all_of(terms, [](unsigned char c) { return c < 0x80; })) return searchFor(what + quoted);
    // Only a literal may hold other characters. With "+" the server does not have to ask for it first.
    if (!has("LITERAL+") && !has("LITERAL-")) throw NetError("server", "this server cannot search for these characters");
    return searchFor("CHARSET UTF-8 " + what + "{" + std::to_string(terms.size()) + "+}\r\n" + terms);
}

std::vector<int64_t> Imap::searchMessageId(const std::string &messageId) {
    std::vector<int64_t> result;
    command("UID SEARCH UNDELETED HEADER Message-ID " + imap::quote(messageId), [&](std::vector<Node> &nodes) {
        if (upper(nodes[0].text) != "SEARCH") return;
        for (size_t i = 1; i < nodes.size(); ++i) result.push_back(number(nodes[i].text));
    });
    return result;
}

void Imap::fetch(const std::string &uids, const std::string &what, const std::function<void(Item &)> &each) {
    command("UID FETCH " + uids + " " + what, [&](std::vector<Node> &nodes) {
        if (nodes.size() < 3 || upper(nodes[1].text) != "FETCH") return;
        Item item;
        const Node &values = nodes[2];
        for (size_t i = 0; i + 1 < values.items.size(); i += 2) {
            const std::string name = upper(values[i].text);
            const Node &value = values[i + 1];
            if (name == "UID") item.uid = number(value.text);
            else if (name == "INTERNALDATE") item.date = internalDate(value.text);
            else if (name == "BODYSTRUCTURE") item.parts = imap::parts(value);
            else if (name.starts_with("BODY[HEADER")) item.headers = value.text;
            else if (name.starts_with("BODY[")) item.sections[name.substr(5, name.find(']') - 5)] = value.text;
            else if (name == "FLAGS") {
                item.hasFlags = item.unread = true;
                std::set<std::string> labels;
                for (const Node &flag: value.items) {
                    const std::string lowered = text::lower(flag.text);
                    if (lowered == "\\seen") item.unread = false;
                    if (lowered == "\\flagged") item.flagged = true;
                    if (imap::isKeyword(lowered)) labels.insert(lowered);
                }
                for (const std::string &label: labels) item.labels += (item.labels.empty() ? "" : " ") + label;
            }
        }
        if (item.uid) each(item);
    });
}

void Imap::storeFlag(const std::string &uids, const char *flag, bool on) {
    command("UID STORE " + uids + (on ? " +" : " -") + "FLAGS.SILENT (" + flag + ")");
}

std::map<int64_t, int64_t> Imap::move(const std::string &uids, const std::string &path) {
    std::map<int64_t, int64_t> result;
    const auto copied = [&](const std::string &text) {
        const size_t at = upper(text).find("[COPYUID ");
        if (at == std::string::npos) return;
        const std::vector<Node> code = imap::parse(std::string_view(text).substr(at + 9, text.find(']', at) - at - 9));
        if (code.size() < 3) return;
        const auto from = imap::numbers(code[1].text), to = imap::numbers(code[2].text);
        for (size_t i = 0; i < std::min(from.size(), to.size()); ++i) result[from[i]] = to[i];
    };
    if (has("MOVE")) {
        copied(command("UID MOVE " + uids + " " + imap::quote(path), [&](std::vector<Node> &nodes) {
            if (nodes.size() > 1 && upper(nodes[0].text) == "OK") copied(nodes[1].text);
        }));
        return result;
    }
    copied(command("UID COPY " + uids + " " + imap::quote(path)));
    storeFlag(uids, "\\Deleted", true);
    expunge(uids);
    return result;
}

void Imap::copy(const std::string &uids, const std::string &path) {
    command("UID COPY " + uids + " " + imap::quote(path));
}

Imap::Quota Imap::quota() {
    Quota result;
    if (!has("QUOTA")) return result;
    command("GETQUOTAROOT \"INBOX\"", [&](std::vector<Node> &nodes) {
        if (nodes.size() < 3 || upper(nodes[0].text) != "QUOTA") return;
        const std::vector<Node> &items = nodes[2].items;
        for (size_t i = 0; i + 2 < items.size(); i += 3) {
            if (upper(items[i].text) != "STORAGE") continue;
            result.used = std::strtoll(items[i + 1].text.c_str(), nullptr, 10) * 1024;
            result.limit = std::strtoll(items[i + 2].text.c_str(), nullptr, 10) * 1024;
        }
    });
    return result;
}

std::set<std::string> Imap::subscribed() {
    std::set<std::string> result;
    command(R"(LSUB "" "*")", [&](std::vector<Node> &nodes) {
        if (nodes.size() >= 4 && upper(nodes[0].text) == "LSUB") result.insert(nodes[3].text);
    });
    return result;
}

void Imap::append(const std::string &path, const std::string &flags, const std::string &mail, int64_t date) {
    const std::string tag = "a" + std::to_string(++counter_);
    stream_.write(tag + " APPEND " + imap::quote(path) + " (" + flags + ") " + (date ? stamp(date) : "") + "{" + std::to_string(mail.size()) + "}\r\n");
    for (;;) {
        const std::string line = response();
        if (line.starts_with("+")) break;
        if (text::startsWithNoCase(line, "* BYE")) throw NetError("closed", text::clean(line.substr(2)));
        if (line.starts_with(tag + " ")) throw NetError("server", text::clean(line.substr(tag.size() + 1)));
    }
    stream_.write(mail + "\r\n");
    answer(tag, {}, "server");
}

bool Imap::expunge(const std::string &uids) {
    if (has("UIDPLUS")) {
        command("UID EXPUNGE " + uids);
        return true;
    }
    // A plain EXPUNGE also wipes what other programs marked, so only when there is nothing of the sort.
    const std::vector<int64_t> ours = imap::numbers(uids);
    const std::set<int64_t> own(ours.begin(), ours.end()), marked = searchFor("DELETED");
    if (!std::ranges::includes(own, marked)) return false;
    if (!marked.empty()) command("EXPUNGE");
    return true;
}

bool Imap::idle(HANDLE wake, DWORD milliseconds) {
    if (!has("IDLE")) {
        // Nothing arrives by itself; the caller looks again when the time is up.
        const DWORD time = std::min<DWORD>(milliseconds, 120'000);
        const ULONGLONG start = GetTickCount64();
        stream_.waitForData(wake, time);
        return GetTickCount64() - start >= time;
    }
    if (std::exchange(news_, false)) return true;
    const std::string tag = "a" + std::to_string(++counter_);
    stream_.write(tag + " IDLE\r\n");
    bool news = false, open = false;
    while (!news && stream_.waitForData(wake, milliseconds)) {
        const std::string line = response();
        if (line.starts_with("+")) {
            open = true;
            continue;
        }
        if (line.starts_with(tag)) throw NetError("server", text::clean(line));
        const auto nodes = imap::parse(line);
        const std::string kind = nodes.size() > 2 ? upper(nodes[2].text) : "";
        news = kind == "EXISTS" || kind == "EXPUNGE" || kind == "FETCH";
    }
    while (!open) open = response().starts_with("+");
    stream_.write("DONE\r\n");
    answer(tag, [&](std::vector<Node> &nodes) {
        const std::string kind = nodes.size() > 1 ? upper(nodes[1].text) : "";
        news = news || kind == "EXISTS" || kind == "EXPUNGE" || kind == "FETCH";
    }, "server");
    return news;
}

void Imap::logout() {
    try {
        command("LOGOUT");
    } catch (const NetError &) {} // the server says goodbye and hangs up
    stream_.close();
}
