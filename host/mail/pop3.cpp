#include "pop3.h"

#include "mime.h"
#include "smime.h"
#include "sql.h"
#include "store.h"
#include "text.h"

#include <algorithm>
#include <chrono>

using sql::Query;
using sql::Transaction;

namespace {
    constexpr int64_t kDay = 24 * 60 * 60'000;
    constexpr size_t kBiggest = 100 << 20;
    constexpr DWORD kLook = 5 * 60'000; // POP3 cannot tell that something arrived
    constexpr std::pair<const char *, const char *> kFolders[] = {{"INBOX", "inbox"}, {"Drafts", "drafts"}, {"Sent", "sent"},
        {"Archive", "archive"}, {"Junk", "junk"}, {"Trash", "trash"}};

    int64_t now() {
        return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    }

    Node word(std::string value) {
        Node node;
        node.text = std::move(value);
        return node;
    }

    Node list(std::vector<Node> items = {}) {
        Node node;
        node.list = true;
        node.items = std::move(items);
        return node;
    }

    // "text/plain; charset=utf-8" to the value and a list of names and values.
    std::pair<std::string, Node> field(const std::string &value) {
        Node settings = list();
        size_t at = value.find(';');
        const std::string first = text::trim(value.substr(0, at));
        while (at != std::string::npos && ++at < value.size()) {
            const size_t equals = value.find('=', at), end = value.find(';', at);
            if (equals == std::string::npos) break;
            if (end < equals) {
                at = end;
                continue;
            }
            const std::string name = text::trim(value.substr(at, equals - at));
            std::string content;
            at = value.find_first_not_of(" \t\r\n", equals + 1);
            if (at != std::string::npos && value[at] == '"') {
                for (++at; at < value.size() && value[at] != '"'; ++at) {
                    if (value[at] == '\\' && at + 1 < value.size()) ++at;
                    content += value[at];
                }
                at = value.find(';', at);
            } else if (at != std::string::npos) {
                const size_t stop = value.find(';', at);
                content = text::trim(value.substr(at, stop == std::string::npos ? stop : stop - at));
                at = stop;
            }
            settings.items.push_back(word(name));
            settings.items.push_back(word(content));
        }
        return {first, settings};
    }

    size_t bodyStart(std::string_view raw) {
        if (raw.starts_with("\r\n")) return 2;
        const size_t end = raw.find("\r\n\r\n");
        return end == std::string_view::npos ? raw.size() : end + 4;
    }

    std::vector<std::string_view> split(std::string_view body, const std::string &boundary) {
        std::vector<std::string_view> parts;
        const std::string line = "--" + boundary;
        size_t begin = std::string_view::npos;
        for (size_t at = body.find(line); at != std::string_view::npos; at = body.find(line, at + line.size())) {
            if (at != 0 && body[at - 1] != '\n') continue;
            const size_t after = at + line.size();
            const bool last = body.substr(after, 2) == "--";
            const size_t end = body.find('\n', after);
            // Another boundary can start with this one.
            if (!last && body.substr(after, end == std::string_view::npos ? end : end - after).find_first_not_of(" \t\r") != std::string_view::npos) continue;
            if (begin != std::string_view::npos) parts.push_back(body.substr(begin, at >= begin + 2 ? at - 2 - begin : 0));
            begin = std::string_view::npos;
            if (last || end == std::string_view::npos) break;
            begin = end + 1;
        }
        if (begin != std::string_view::npos && begin < body.size()) parts.push_back(body.substr(begin)); // cut off
        return parts;
    }

    // What an IMAP server would answer for BODYSTRUCTURE, and where the parts are.
    Node structure(std::string_view raw, const std::string &section, int depth, std::map<std::string, std::string_view> &parts) {
        const size_t start = bodyStart(raw);
        const auto headers = mime::headers(raw.substr(0, start));
        const auto header = [&](const char *name) {
            const auto found = headers.find(name);
            return found == headers.end() ? std::string() : found->second;
        };
        auto [type, settings] = field(header("content-type"));
        const std::string_view body = raw.substr(start);
        size_t slash = type.find('/');
        if (slash == std::string::npos) {
            type = "text/plain";
            slash = 4;
        }
        const std::string kind = text::lower(type.substr(0, slash)), sub = text::lower(type.substr(slash + 1));
        if (kind == "multipart" && depth < 20) {
            std::string boundary;
            for (size_t i = 0; i + 1 < settings.items.size(); i += 2) {
                if (text::lower(settings.items[i].text) == "boundary") boundary = settings.items[i + 1].text;
            }
            Node result = list();
            if (!boundary.empty()) {
                for (const std::string_view part: split(body, boundary)) {
                    const std::string number = std::to_string(result.items.size() + 1);
                    result.items.push_back(structure(part, section.empty() ? number : section + "." + number, depth + 1, parts));
                    if (result.items.size() >= 500) break;
                }
            }
            if (!result.items.empty()) {
                result.items.push_back(word(sub));
                return result;
            }
        }
        parts[section.empty() ? "1" : section] = body;
        const bool isText = kind == "text", isMail = kind == "message" && sub == "rfc822";
        const std::string encoding = text::lower(text::trim(header("content-transfer-encoding")));
        Node result = list({word(kind == "multipart" ? "text" : kind), word(kind == "multipart" ? "plain" : sub), settings,
                            word(text::trim(header("content-id"))), word(""), word(encoding.empty() ? "7bit" : encoding),
                            word(std::to_string(body.size()))});
        for (int i = 0; i < (isMail ? 3 : isText || kind == "multipart" ? 1 : 0); ++i) result.items.push_back(word("0"));
        result.items.push_back(word("")); // checksum
        const auto [placed, more] = field(header("content-disposition"));
        result.items.push_back(placed.empty() ? word("") : list({word(placed), more}));
        return result;
    }

    // "Tue, 14 Jul 2026 10:00:00 +0200" to ms since 1970; never in the future.
    int64_t dateOf(const std::map<std::string, std::string> &headers) {
        const auto found = headers.find("date");
        std::string value = found == headers.end() ? "" : text::trim(found->second.substr(found->second.find(',') + 1));
        for (int i = 0; i < 2; ++i) if (const size_t space = value.find(' '); space < 7) value[space] = '-';
        if (const size_t colon = value.find(':'); colon != std::string::npos && value.find(':', colon + 1) == std::string::npos) value.insert(colon + 3 < value.size() ? colon + 3 : value.size(), ":00");
        if (value.find_first_of("+-", value.find(':') == std::string::npos ? 0 : value.find(':')) == std::string::npos) {
            value = value.substr(0, value.find_last_of("0123456789") + 1) + " +0000";
        }
        const int64_t date = imap::date(value);
        return date > 0 ? std::min(date, now()) : now();
    }

    std::string messageIdOf(std::string value) {
        value = text::trim(value);
        if (value.starts_with('<')) value.erase(0, 1);
        if (value.ends_with('>')) value.pop_back();
        return value;
    }
}

namespace local {
    std::string_view head(std::string_view raw) { return raw.substr(0, bodyStart(raw)); }
    std::string_view body(std::string_view raw) { return raw.substr(bodyStart(raw)); }

    std::vector<Part> parts(std::string_view raw, std::map<std::string, std::string_view> &sections) {
        return imap::parts(structure(raw, "", 0, sections));
    }

    std::vector<std::string_view> children(std::string_view raw) {
        const auto headers = mime::headers(head(raw));
        const auto type = headers.find("content-type");
        if (type == headers.end()) return {};
        const Node settings = field(type->second).second;
        for (size_t i = 0; i + 1 < settings.items.size(); i += 2) {
            if (text::lower(settings.items[i].text) == "boundary" && !settings.items[i + 1].text.empty()) return split(body(raw), settings.items[i + 1].text);
        }
        return {};
    }
}

// ---- The server ----

std::string Pop3::ask(const std::string &command, const char *failure) {
    if (!command.empty()) stream_.write(command + "\r\n");
    const std::string line = stream_.line();
    if (text::startsWithNoCase(line, "+OK")) return line;
    if (text::startsWithNoCase(line, "-ERR")) {
        // Busy is not the same as a wrong password.
        const std::string low = text::lower(line);
        const bool busy = low.find("[in-use]") != std::string::npos || low.find("[sys/temp]") != std::string::npos || low.find("[login-delay]") != std::string::npos;
        throw NetError(busy ? "server" : failure, text::clean(line));
    }
    throw NetError("protocol", text::clean(line));
}

std::vector<std::string> Pop3::list(const std::string &command) {
    ask(command);
    std::vector<std::string> lines;
    for (std::string line; (line = stream_.line()) != ".";) lines.push_back(std::move(line));
    return lines;
}

void Pop3::signIn() {
    if (user_.find_first_of("\r\n") != std::string::npos || password_.find_first_of("\r\n") != std::string::npos) {
        throw NetError("login", "a line break in the name or password");
    }
    stream_.connect(server_);
    ask("");
    if (server_.security == Security::StartTls) {
        ask("STLS", "insecure");
        stream_.upgrade();
    }
    ask("USER " + user_, "login");
    ask("PASS " + password_, "login");
}

void Pop3::connect(const Server &server, const std::string &user, const std::string &password, bool token) {
    if (token) throw NetError("login", "signing in with the browser needs IMAP");
    server_ = server;
    user_ = user;
    password_ = password;
    capabilities_ = {"MOVE", "UIDPLUS"};
    if (store_) return;
    signIn();
    ask("QUIT");
    stream_.close();
}

void Pop3::collect() {
    signIn();
    sqlite3 *db = store_->database();
    std::map<std::string, int64_t> seen;
    {
        const auto held = store_->hold();
        Query row(db, "SELECT uidl, at FROM box_seen WHERE account = ?");
        for (row.with(account_); row.next();) seen[row.string(0)] = row.number(1);
    }
    std::set<std::string> present;
    for (const std::string &line: list("UIDL")) {
        const size_t space = line.find(' ');
        const int number = std::atoi(line.c_str());
        if (space == std::string::npos || number < 1) continue;
        const std::string uidl = text::trim(line.substr(space + 1));
        present.insert(uidl);
        const auto known = seen.find(uidl);
        int64_t at = known == seen.end() ? now() : known->second;
        if (known == seen.end()) {
            ask("RETR " + std::to_string(number));
            std::string mail;
            for (std::string part; (part = stream_.line()) != ".";) {
                mail.append(part.starts_with('.') ? part.substr(1) : part).append("\r\n");
                if (mail.size() > kBiggest) throw NetError("protocol", "a mail that is too large");
            }
            const auto held = store_->hold();
            Transaction transaction(db);
            keep("INBOX", "", mail, 0);
            Query(db, "INSERT INTO box_seen VALUES(?, ?, ?)").with(account_, uidl, at).run();
            transaction.done();
        }
        // Only what is safely stored here may go.
        if (leaveDays_ < 0 || (leaveDays_ > 0 && at < now() - leaveDays_ * kDay)) ask("DELE " + std::to_string(number));
    }
    ask("QUIT"); // only now the server deletes
    stream_.close();
    const auto held = store_->hold();
    Query forget(db, "DELETE FROM box_seen WHERE account = ? AND uidl = ?");
    for (const auto &[uidl, at]: seen) if (!present.contains(uidl)) forget.with(account_, uidl).run();
}

bool Pop3::idle(HANDLE wake, DWORD milliseconds) {
    const HANDLE handles[] = {stop_, wake};
    const DWORD result = WaitForMultipleObjects(2, handles, FALSE, std::min(milliseconds, kLook));
    if (result == WAIT_OBJECT_0) throw Stopped{};
    if (result != WAIT_TIMEOUT) return false;
    collect();
    return true;
}

// ---- The folders here ----

void Pop3::keep(const std::string &path, const std::string &flags, const std::string &mail, int64_t date) {
    const auto headers = mime::headers(std::string_view(mail).substr(0, bodyStart(mail)));
    const auto id = headers.find("message-id");
    Query(store_->database(), "INSERT INTO box_mails(account, path, seen, flagged, date, message_id, data) VALUES(?, ?, ?, ?, ?, ?, ?)")
        .with(account_, path, flags.find("\\Seen") != std::string::npos, flags.find("\\Flagged") != std::string::npos, date ? date : dateOf(headers), id == headers.end() ? std::string() : messageIdOf(id->second), mail).run();
}

const std::string &Pop3::prefix() { return none_; }

std::vector<MailFolder> Pop3::folders() {
    collect();
    std::vector<MailFolder> result;
    for (const auto &[path, role]: kFolders) {
        MailFolder folder;
        folder.path = folder.name = path;
        folder.role = role;
        result.push_back(folder);
    }
    const auto held = store_->hold();
    Query row(store_->database(), "SELECT path FROM box_folders WHERE account = ? ORDER BY path");
    for (row.with(account_); row.next();) {
        MailFolder folder;
        folder.path = row.string(0);
        folder.name = imap::decodeFolderName(folder.path);
        result.push_back(folder);
    }
    return result;
}

void Pop3::createFolder(const std::string &path) {
    const auto held = store_->hold();
    Query(store_->database(), "INSERT OR IGNORE INTO box_folders VALUES(?, ?)").with(account_, path).run();
}

void Pop3::renameFolder(const std::string &from, const std::string &to) {
    const auto held = store_->hold();
    Transaction transaction(store_->database());
    for (const char *table: {"box_folders", "box_mails"}) {
        Query(store_->database(), std::string("UPDATE OR REPLACE ") + table +
              " SET path = ?3 || substr(path, length(?2) + 1) WHERE account = ?1 AND (path = ?2 OR substr(path, 1, length(?2) + 1) = ?2 || '/')")
            .with(account_, from, to).run();
    }
    transaction.done();
}

void Pop3::deleteFolder(const std::string &path) {
    const auto held = store_->hold();
    Transaction transaction(store_->database());
    for (const char *table: {"box_folders", "box_mails"}) {
        Query(store_->database(), std::string("DELETE FROM ") + table + " WHERE account = ? AND path = ?").with(account_, path).run();
    }
    transaction.done();
}

Imap::Selected Pop3::select(const std::string &path) {
    const auto held = store_->hold();
    path_ = path;
    Selected result;
    result.uidValidity = 1;
    result.keywords = true;
    Query row(store_->database(), "SELECT COUNT(*), COALESCE(MAX(uid), 0) + 1 FROM box_mails WHERE account = ? AND path = ?");
    if (row.with(account_, path).next()) {
        result.exists = row.number(0);
        result.uidNext = row.number(1);
    }
    return result;
}

std::vector<int64_t> Pop3::picked(const std::string &uids) {
    std::vector<int64_t> result;
    Query row(store_->database(), "SELECT uid FROM box_mails WHERE account = ? AND path = ? AND uid BETWEEN ? AND ? ORDER BY uid");
    for (size_t at = 0; at < uids.size();) {
        const size_t end = std::min(uids.find(',', at), uids.size());
        const std::string part = uids.substr(at, end - at);
        const size_t colon = part.find(':');
        const int64_t first = std::strtoll(part.c_str(), nullptr, 10);
        const int64_t last = colon == std::string::npos ? first : part.substr(colon + 1) == "*" ? INT64_MAX : std::strtoll(part.c_str() + colon + 1, nullptr, 10);
        for (row.with(account_, path_, first, last); row.next();) result.push_back(row.number(0));
        at = end + 1;
    }
    return result;
}

std::set<int64_t> Pop3::search(const std::string &, const std::string &) {
    const auto held = store_->hold();
    const std::vector<int64_t> all = picked("1:*");
    return {all.begin(), all.end()};
}

std::vector<int64_t> Pop3::searchMessageId(const std::string &messageId) {
    const auto held = store_->hold();
    std::vector<int64_t> result;
    Query row(store_->database(), "SELECT uid FROM box_mails WHERE account = ? AND path = ? AND message_id = ?");
    for (row.with(account_, path_, messageIdOf(messageId)); row.next();) result.push_back(row.number(0));
    return result;
}

void Pop3::fetch(const std::string &uids, const std::string &what, const std::function<void(Item &)> &each) {
    const bool body = what.find("BODY") != std::string::npos;
    std::vector<int64_t> wanted;
    {
        const auto held = store_->hold();
        wanted = picked(uids);
    }
    for (const int64_t uid: wanted) {
        Item item;
        std::string raw;
        {
            const auto held = store_->hold();
            Query row(store_->database(), std::string("SELECT seen, flagged, labels, date") + (body ? ", data" : "") + " FROM box_mails WHERE uid = ?");
            if (!row.with(uid).next()) continue;
            item.uid = uid;
            item.hasFlags = what.find("FLAGS") != std::string::npos;
            item.unread = !row.flag(0);
            item.flagged = row.flag(1);
            item.labels = row.string(2);
            item.date = row.number(3);
            if (body) raw = row.string(4);
        }
        if (body) {
            item.headers = raw.substr(0, bodyStart(raw));
            std::map<std::string, std::string_view> parts;
            const Node node = structure(raw, "", 0, parts);
            if (what.find("BODYSTRUCTURE") != std::string::npos) item.parts = imap::parts(node);
            for (size_t at = 0; (at = what.find("BODY.PEEK[", at)) != std::string::npos;) {
                at += 10;
                const std::string section = what.substr(at, what.find(']', at) - at);
                if (section.empty()) item.sections[""] = raw;
                else if (const auto found = parts.find(section); found != parts.end()) item.sections[section] = std::string(found->second);
            }
        }
        each(item);
    }
}

void Pop3::storeFlag(const std::string &uids, const char *flag, bool on) {
    const std::string name = text::lower(flag);
    const auto held = store_->hold();
    Transaction transaction(store_->database());
    for (const int64_t uid: picked(uids)) {
        if (name == "\\seen" || name == "\\flagged") {
            Query(store_->database(), std::string("UPDATE box_mails SET ") + (name == "\\seen" ? "seen" : "flagged") + " = ? WHERE uid = ?").with(on, uid).run();
        } else if (!name.starts_with('\\')) {
            Query row(store_->database(), "SELECT labels FROM box_mails WHERE uid = ?");
            row.with(uid).next();
            std::set<std::string> labels;
            const std::string old = row.string(0) + " ";
            for (size_t at = 0, end; (end = old.find(' ', at)) != std::string::npos; at = end + 1) if (end > at) labels.insert(old.substr(at, end - at));
            if (on) labels.insert(name);
            else labels.erase(name);
            std::string all;
            for (const std::string &label: labels) all += (all.empty() ? "" : " ") + label;
            Query(store_->database(), "UPDATE box_mails SET labels = ? WHERE uid = ?").with(all, uid).run();
        }
    }
    transaction.done();
}

bool Pop3::expunge(const std::string &uids) {
    const auto held = store_->hold();
    Transaction transaction(store_->database());
    for (const int64_t uid: picked(uids)) Query(store_->database(), "DELETE FROM box_mails WHERE uid = ?").with(uid).run();
    transaction.done();
    return true;
}

std::map<int64_t, int64_t> Pop3::move(const std::string &uids, const std::string &path) {
    const auto held = store_->hold();
    std::map<int64_t, int64_t> result;
    Transaction transaction(store_->database());
    for (const int64_t uid: picked(uids)) {
        Query(store_->database(), "UPDATE box_mails SET path = ? WHERE uid = ?").with(path, uid).run();
        result[uid] = uid;
    }
    transaction.done();
    return result;
}

void Pop3::copy(const std::string &uids, const std::string &path) {
    const auto held = store_->hold();
    Transaction transaction(store_->database());
    for (const int64_t uid: picked(uids)) {
        Query(store_->database(), "INSERT INTO box_mails(account, path, seen, flagged, labels, date, message_id, data) "
                                  "SELECT account, ?, seen, flagged, labels, date, message_id, data FROM box_mails WHERE uid = ?").with(path, uid).run();
    }
    transaction.done();
}

void Pop3::append(const std::string &path, const std::string &flags, const std::string &mail, int64_t date) {
    const auto held = store_->hold();
    keep(path, flags, mail, date);
}
