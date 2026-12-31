#include "outbox.h"

#include "account_sync.h"
#include "engine.h"
#include "mail_json.h"
#include "smime.h"
#include "smtp.h"
#include "sql.h"
#include "text.h"

#include <winrt/Windows.Foundation.Collections.h>

#include <algorithm>
#include <chrono>
#include <map>

using namespace winrt::Windows::Data::Json;
using sql::Query;

namespace {
    constexpr size_t kMaxFiles = 100'000'000;
    constexpr int64_t kRetry[] = {30'000, 60'000, 300'000, 900'000};

    int64_t now() {
        return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    }

    std::string string(const JsonObject &json, const wchar_t *name) { return winrt::to_string(json.GetNamedString(name, L"")); }

    std::vector<mime::Address> addresses(const JsonObject &json, const wchar_t *name) {
        std::vector<mime::Address> result;
        if (!json.HasKey(name)) return result;
        for (const auto &item: json.GetNamedArray(name)) {
            const JsonObject one = item.GetObject();
            result.push_back({string(one, L"name"), string(one, L"address")});
        }
        return result;
    }

    std::string addressesJson(const std::vector<mime::Address> &all) {
        std::string out = "[";
        for (const mime::Address &one: all) {
            out += (out.size() > 1 ? "," : "") + (R"({"name":)" + text::json(one.name)) + R"(,"address":)" + text::json(one.address) + "}";
        }
        return out + "]";
    }

    std::string typeOf(const std::string &name) {
        static const std::map<std::string, std::string> known = {
            {"pdf", "application/pdf"}, {"txt", "text/plain"}, {"csv", "text/csv"}, {"html", "text/html"}, {"png", "image/png"},
            {"jpg", "image/jpeg"}, {"jpeg", "image/jpeg"}, {"gif", "image/gif"}, {"webp", "image/webp"}, {"svg", "image/svg+xml"},
            {"zip", "application/zip"}, {"json", "application/json"}, {"mp3", "audio/mpeg"}, {"mp4", "video/mp4"}, {"ics", "text/calendar"},
            {"vcf", "text/vcard"}, {"eml", "message/rfc822"}, {"doc", "application/msword"}, {"xls", "application/vnd.ms-excel"},
            {"docx", "application/vnd.openxmlformats-officedocument.wordprocessingml.document"},
            {"xlsx", "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet"},
            {"pptx", "application/vnd.openxmlformats-officedocument.presentationml.presentation"}};
        const size_t dot = name.rfind('.');
        const auto found = dot == std::string::npos ? known.end() : known.find(text::lower(name.substr(dot + 1)));
        return found == known.end() ? "application/octet-stream" : found->second;
    }

    // Pictures that sit in the text as data travel as separate parts, because many programs refuse data links.
    void takePictures(mime::Outgoing &mail) {
        const std::string mark = "src=\"data:image/";
        std::string out;
        size_t from = 0;
        for (size_t at; (at = mail.html.find(mark, from)) != std::string::npos;) {
            const size_t start = at + 5, end = mail.html.find('"', start);
            const size_t comma = mail.html.find(";base64,", start);
            if (end == std::string::npos) break;
            out.append(mail.html, from, start - from);
            if (comma == std::string::npos || comma > end) {
                out.append(mail.html, start, end - start);
            } else {
                const std::string type = mail.html.substr(start + 5, comma - start - 5);
                const std::string id = mime::random(12) + "@picture";
                const std::string extension = type.substr(6, type.find('+') - 6);
                mail.files.push_back({"picture." + extension, type, id, mime::base64(std::string_view(mail.html).substr(comma + 8, end - comma - 8))});
                out += "cid:" + id;
            }
            from = end;
        }
        mail.html = out + mail.html.substr(from);
    }

    // These keep a copy of what is sent by themselves.
    bool keepsSent(const AccountConfig &config) {
        const std::string host = text::lower(config.smtp.host);
        return host.ends_with("gmail.com") || host.ends_with("googlemail.com") || host.ends_with("office365.com") || host.ends_with("outlook.com");
    }
}

struct Outbox::Job {
    int64_t id = 0, tries = 0;
    AccountConfig config;
    std::shared_ptr<oauth::Access> access;
    std::string password;
    mime::Outgoing mail;
    bool delivery = false;
};

Outbox::Outbox(Engine &engine) : engine_(engine) {
    {
        const auto held = engine_.store_.hold();
        // The app was closed while this one was on its way. Sending it again could deliver it twice.
        Query(engine_.store_.database(), "UPDATE outbox SET state = 'failed', error = 'unsure' WHERE state = 'sending'").run();
    }
    next_ = now() + 1000;
    thread_ = std::thread([this] { run(); });
}

Outbox::~Outbox() {
    {
        std::lock_guard lock(mutex_);
        stopping_ = true;
    }
    wake_.notify_all();
    thread_.join();
}

// ---- Rows ----

std::vector<Outbox::Row> Outbox::rows(const std::string &where) {
    const auto held = engine_.store_.hold();
    std::vector<Row> result;
    Query query(engine_.store_.database(), "SELECT id, account, state, due, updated, message_id, content, tries, filed FROM outbox WHERE " + where);
    while (query.next()) {
        Row row;
        row.id = query.number(0);
        row.account = query.number(1);
        row.state = query.string(2);
        row.due = query.number(3);
        row.updated = query.number(4);
        row.messageId = query.string(5);
        row.content = query.string(6);
        row.tries = query.number(7);
        row.filed = query.flag(8);
        result.push_back(row);
    }
    return result;
}

Outbox::Row Outbox::row(int64_t id) {
    const std::vector<Row> found = rows("id = " + std::to_string(id));
    if (found.empty()) throw NetError("gone", "this mail was sent or thrown away");
    return found[0];
}

std::string Outbox::list() {
    const auto held = engine_.store_.hold();
    std::string out = "[";
    Query query(engine_.store_.database(), "SELECT id, account, state, due, updated, subject, recipients, error, detail, filed FROM outbox ORDER BY updated DESC");
    while (query.next()) {
        out += (out.size() > 1 ? "," : "") + (R"({"id":)" + std::to_string(query.number(0))) + R"(,"account":)" + std::to_string(query.number(1)) +
               R"(,"state":)" + text::json(query.string(2)) + R"(,"due":)" + std::to_string(query.number(3)) + R"(,"updated":)" +
               std::to_string(query.number(4)) + R"(,"subject":)" + text::json(query.string(5)) + R"(,"to":)" + text::json(query.string(6)) +
               R"(,"error":)" + text::json(query.string(7)) + R"(,"detail":)" + text::json(query.string(8)) + R"(,"onServer":)" +
               (query.flag(9) ? "true" : "false") + "}";
    }
    return out + "]";
}

std::string Outbox::files(int64_t draft) {
    const auto held = engine_.store_.hold();
    std::string out = "[";
    Query query(engine_.store_.database(), "SELECT id, name, length(data) FROM outbox_files WHERE draft = ? ORDER BY id");
    query.with(draft);
    while (query.next()) {
        out += (out.size() > 1 ? "," : "") + (R"({"id":)" + std::to_string(query.number(0))) + R"(,"name":)" + text::json(query.string(1)) +
               R"(,"size":)" + std::to_string(query.number(2)) + "}";
    }
    return out + "]";
}

std::string Outbox::open(int64_t id) {
    const Row found = row(id);
    return R"({"id":)" + std::to_string(id) + R"(,"content":)" + found.content + R"(,"files":)" + files(id) + "}";
}

int64_t Outbox::save(int64_t id, const JsonObject &content) {
    const auto account = int64_t(content.GetNamedNumber(L"account"));
    const JsonObject from = content.GetNamedObject(L"from");
    std::string people;
    for (const wchar_t *field: {L"to", L"cc", L"bcc"}) {
        for (const mime::Address &one: addresses(content, field)) people += (people.empty() ? "" : ", ") + (one.name.empty() ? one.address : one.name);
    }
    const std::string text = winrt::to_string(content.Stringify()), subject = text::clean(string(content, L"subject"));
    const auto held = engine_.store_.hold();
    sqlite3 *db = engine_.store_.database();
    if (id) {
        const Row old = row(id);
        if (old.state != "draft" && old.state != "failed") throw NetError("late", "this mail is already on its way");
        Query(db, "UPDATE outbox SET account = ?2, state = 'draft', due = 0, updated = ?3, subject = ?4, recipients = ?5, content = ?6, "
                  "error = '', detail = '', tries = 0, filed = 0 WHERE id = ?1")
            .with(id, account, now(), subject, people, text).run();
        return id;
    }
    std::string messageId;
    try {
        messageId = mime::newMessageId(string(from, L"address"));
    } catch (const std::invalid_argument &) {
        throw NetError("sender", "the address of the sender is not right");
    }
    Query(db, "INSERT INTO outbox(account, state, updated, message_id, subject, recipients, content) VALUES(?, 'draft', ?, ?, ?, ?, ?)")
        .with(account, now(), messageId, subject, people, text).run();
    return sqlite3_last_insert_rowid(db);
}

void Outbox::setState(int64_t id, const std::string &state, int64_t due, const std::string &error, const std::string &detail) {
    const auto held = engine_.store_.hold();
    Query(engine_.store_.database(), "UPDATE outbox SET state = ?2, due = ?3, error = ?4, detail = ?5 WHERE id = ?1").with(id, state, due, error, detail).run();
}

void Outbox::removeRow(int64_t id) {
    const auto held = engine_.store_.hold();
    Query(engine_.store_.database(), "DELETE FROM outbox WHERE id = ?").with(id).run();
}

void Outbox::changed() {
    engine_.emit(R"({"type":"outbox","items":)" + list() + "}");
    int64_t next = 0;
    {
        const auto held = engine_.store_.hold();
        Query query(engine_.store_.database(), "SELECT min(CASE state WHEN 'sent' THEN ?1 ELSE due END) FROM outbox WHERE state IN ('waiting', 'sent')");
        if (query.with(now() + 60'000).next()) next = query.number(0);
    }
    {
        std::lock_guard lock(mutex_);
        next_ = next;
    }
    wake_.notify_all();
}

// ---- Questions of the UI ----

bool Outbox::knows(const std::string &query) {
    return query.starts_with("outbox/") || query.starts_with("snippet/") || query == "people/suggest" || query == "mail/header";
}

// What an answer needs to know about a mail, and the header as the server has it.
// "MSIP_Label_1234_Name=Confidential; ..." as Microsoft 365 writes it, or the older header.
static std::string sensitivityOf(const std::string &labels, const std::string &sensitivity) {
    if (const size_t at = labels.find("_Name="); at != std::string::npos) return text::trim(labels.substr(at + 6, labels.find(';', at) - at - 6));
    return text::lower(sensitivity) == "normal" ? "" : text::trim(sensitivity);
}

static std::string percent(const std::string &value) {
    constexpr char digits[] = "0123456789ABCDEF";
    std::string result;
    for (const unsigned char c: value) {
        if (c < 0x80 && std::isalnum(c)) result += char(c);
        else result += {'%', digits[c >> 4], digits[c & 15]};
    }
    return result;
}

static std::string escaped(const std::string &value) {
    std::string result;
    for (const char c: value) result += c == '<' ? "&lt;" : c == '>' ? "&gt;" : c == '&' ? "&amp;" : c == '"' ? "&quot;" : std::string(1, c);
    return result;
}

// Voting buttons are links that write an answer, so they work in every mail program.
static void addVotes(mime::Outgoing &mail, const JsonArray &options) {
    std::string html, plain, header;
    for (const auto &item: options) {
        const std::string option = winrt::to_string(item.GetString());
        const std::string link = "mailto:" + mail.from.address + "?subject=" + percent(option + ": " + mail.subject);
        html += "<a href=\"" + escaped(link) + "\" style=\"display:inline-block;padding:8px 16px;margin:0 8px 8px 0;border:1px solid #444;"
                "color:#111;background:#eee;text-decoration:none\">" + escaped(option) + "</a>";
        plain += option + ": " + link + "\n";
        header += (header.empty() ? "" : "; ") + percent(option);
    }
    if (header.empty()) return;
    if (!mail.html.empty()) mail.html = "<div>" + html + "</div>" + mail.html;
    mail.text = plain + "\n" + mail.text;
    mail.extra.emplace_back("Vote-Options", header);
}

static std::string headerJson(const std::string &block) {
    const auto all = mime::headers(block);
    const auto value = [&](const char *name) {
        const auto found = all.find(name);
        return found == all.end() ? std::string() : found->second;
    };
    return R"({"messageId":)" + text::json(value("message-id")) + R"(,"references":)" + text::json(value("references")) +
           R"(,"from":)" + addressesJson(mime::addresses(value("from"))) + R"(,"replyTo":)" + addressesJson(mime::addresses(value("reply-to"))) +
           R"(,"to":)" + addressesJson(mime::addresses(value("to"))) + R"(,"cc":)" + addressesJson(mime::addresses(value("cc"))) +
           R"(,"receiptTo":)" + addressesJson(mime::addresses(value("disposition-notification-to"))) +
           R"(,"unsubscribe":)" + text::json(value("list-unsubscribe")) + R"(,"oneClick":)" + (value("list-unsubscribe-post").empty() ? "false" : "true") +
           R"(,"sensitivity":)" + text::json(sensitivityOf(value("msip_labels"), value("sensitivity"))) + R"(,"votes":)" + text::json(value("vote-options")) +
           R"(,"checks":)" + text::json(value("authentication-results")) + R"(,"source":)" + text::json(block) + "}";
}

std::string Outbox::answer(const std::string &query, const JsonObject &request, const Finish &finish) {
    const auto id = int64_t(request.GetNamedNumber(L"id", 0));
    if (query == "outbox/list") return list();
    if (query == "outbox/open") return open(id);
    if (query == "outbox/save") {
        const int64_t saved = save(id, request.GetNamedObject(L"content"));
        changed();
        return R"({"id":)" + std::to_string(saved) + "}";
    }
    if (query == "outbox/send") {
        const Row found = row(id);
        if (found.state != "draft" && found.state != "failed") throw NetError("late", "this mail is already on its way");
        // Everything that can go wrong with the text goes wrong now, not later in the background.
        const mime::Outgoing mail = outgoing(found);
        if (mail.to.empty() && mail.cc.empty() && mail.bcc.empty()) throw NetError("recipient", "");
        mime::compose(mail, false);
        setState(id, "waiting", std::max(now(), int64_t(request.GetNamedNumber(L"at", 0))));
        changed();
        return "{}";
    }
    if (query == "outbox/stop") {
        if (row(id).state != "waiting") throw NetError("late", "this mail is already on its way");
        setState(id, "draft", 0);
        changed();
        return "{}";
    }
    if (query == "outbox/remove") {
        const Row found = row(id);
        if (found.state == "sending") throw NetError("late", "this mail is already on its way");
        removeRow(id);
        if (found.state != "sent") putOnServer(found, true);
        changed();
        return "{}";
    }
    if (query == "outbox/close") {
        const Row found = row(id);
        if (found.state == "draft" && !found.filed) putOnServer(found, false);
        return "{}";
    }
    if (query == "outbox/edit") return editMail(int64_t(request.GetNamedNumber(L"mail")), finish);
    if (query == "outbox/addFile") {
        return addFile(id, string(request, L"name"), string(request, L"type"), mime::base64(string(request, L"data")));
    }
    if (query == "outbox/copyFiles") {
        const auto held = engine_.store_.hold();
        Query(engine_.store_.database(), "INSERT INTO outbox_files(draft, name, mime, data) SELECT ?1, name, mime, data FROM outbox_files WHERE draft = ?2 ORDER BY id")
            .with(id, int64_t(request.GetNamedNumber(L"from"))).run();
        return files(id);
    }
    if (query == "outbox/removeFile") {
        const auto held = engine_.store_.hold();
        Query(engine_.store_.database(), "DELETE FROM outbox_files WHERE id = ? AND draft = ?").with(int64_t(request.GetNamedNumber(L"file")), id).run();
        Query(engine_.store_.database(), "UPDATE outbox SET filed = 0 WHERE id = ?").with(id).run();
        return files(id);
    }
    if (query == "outbox/attachMail" || query == "outbox/attachFiles") {
        // The mail itself, or the files that came with it.
        const auto mail = int64_t(request.GetNamedNumber(L"mail"));
        const std::optional<Mail> found = engine_.store_.mail(mail);
        AccountSync *sync = found ? engine_.syncOf(found->account) : nullptr;
        if (!sync) throw NetError("offline", "the account is not running");
        const bool whole = query == "outbox/attachMail";
        if (request.HasKey(L"opened")) {
            // They came out of an encrypted mail and only exist here.
            std::string result = files(id);
            for (const auto &one: request.GetNamedArray(L"opened")) {
                const auto file = engine_.opened_.find(int64_t(one.GetNumber()));
                if (file == engine_.opened_.end()) throw NetError("gone", "open the mail again");
                result = addFile(id, file->second.name, "application/octet-stream", file->second.data);
            }
            return result;
        }
        sync->urgent([=, this](Imap &imap) {
            std::string result = files(id);
            if (whole) {
                result = addFile(id, (found->subject.empty() ? "mail" : found->subject.substr(0, 80)) + ".eml", "message/rfc822", sync->fetchRaw(imap, mail));
            } else {
                for (const Attachment &part: engine_.store_.attachments(mail)) {
                    if (part.part.kind != "attachment" || part.part.mime.ends_with("pkcs7-signature") || part.part.mime.ends_with("pkcs7-mime")) continue;
                    const std::string data = part.stored ? engine_.store_.attachmentData(part.id) : sync->fetchPart(imap, part);
                    result = addFile(id, part.part.name, part.part.mime, data);
                }
            }
            finish(true, result);
        }, [finish](const NetError &error) { finish(false, Engine::failure(error)); });
        return {};
    }
    if (query == "mail/header") {
        const std::optional<Mail> mail = engine_.store_.mail(id);
        if (!mail) throw NetError("gone", "the mail no longer exists");
        if (const std::string known = engine_.store_.header(id); !known.empty()) return headerJson(known);
        AccountSync *sync = engine_.syncOf(mail->account);
        if (!sync) throw NetError("offline", "the account is not running");
        sync->urgent([=, this](Imap &imap) {
            sync->fetchHeader(imap, id);
            finish(true, headerJson(engine_.store_.header(id)));
        }, [finish](const NetError &error) { finish(false, Engine::failure(error)); });
        return {};
    }
    if (query == "people/suggest") return suggest(string(request, L"text"));
    if (query == "snippet/list") return snippets();
    if (query == "snippet/save" || query == "snippet/remove") {
        const auto held = engine_.store_.hold();
        sqlite3 *db = engine_.store_.database();
        if (query == "snippet/remove") Query(db, "DELETE FROM snippets WHERE id = ?").with(id).run();
        else if (id) Query(db, "UPDATE snippets SET name = ?2, subject = ?3, html = ?4 WHERE id = ?1").with(id, string(request, L"name"), string(request, L"subject"), string(request, L"html")).run();
        else Query(db, "INSERT INTO snippets(kind, name, subject, html) VALUES(?, ?, ?, ?)").with(string(request, L"kind"), string(request, L"name"), string(request, L"subject"), string(request, L"html")).run();
        return snippets();
    }
    throw NetError("failed", "unknown query");
}

std::string Outbox::addFile(int64_t draft, const std::string &name, const std::string &type, const std::string &data) {
    const auto held = engine_.store_.hold();
    sqlite3 *db = engine_.store_.database();
    row(draft); // it may be sent meanwhile
    Query size(db, "SELECT coalesce(sum(length(data)), 0) FROM outbox_files WHERE draft = ?");
    size.with(draft).next();
    if (size_t(size.number(0)) + data.size() > kMaxFiles) throw NetError("tooLarge", "100 MB");
    const std::string shown = text::clean(name).empty() ? "file" : text::clean(name);
    Query(db, "INSERT INTO outbox_files(draft, name, mime, data) VALUES(?, ?, ?, CAST(? AS BLOB))").with(draft, shown, type.empty() ? typeOf(shown) : type, data).run();
    Query(db, "UPDATE outbox SET filed = 0 WHERE id = ?").with(draft).run();
    return files(draft);
}

int64_t Outbox::send(int64_t account, const std::string &content, int64_t due) {
    JsonObject json = JsonObject::Parse(winrt::to_hstring(content));
    json.SetNamedValue(L"account", JsonValue::CreateNumberValue(double(account)));
    const int64_t id = save(0, json);
    setState(id, "waiting", due);
    changed();
    return id;
}

// Opens a mail from the drafts folder. When it was written here, the draft that is kept here is used.
std::string Outbox::editMail(int64_t id, const Finish &finish) {
    const std::optional<Mail> mail = engine_.store_.mail(id);
    if (!mail) throw NetError("gone", "the mail no longer exists");
    {
        const auto held = engine_.store_.hold();
        Query query(engine_.store_.database(), "SELECT id FROM outbox WHERE account = ? AND message_id = ? AND state = 'draft'");
        if (query.with(mail->account, mail->messageId).next()) return open(query.number(0));
    }
    AccountSync *sync = engine_.syncOf(mail->account);
    if (!sync) throw NetError("offline", "the account is not running");
    sync->urgent([=, this](Imap &imap) {
        sync->fetchBody(imap, id);
        if (engine_.store_.header(id).empty()) sync->fetchHeader(imap, id);
        std::vector<mime::File> attached;
        for (const Attachment &part: engine_.store_.attachments(id)) {
            if (part.part.kind == "attachment") attached.push_back({part.part.name, part.part.mime, "", part.stored ? engine_.store_.attachmentData(part.id) : sync->fetchPart(imap, part)});
        }
        const auto headers = mime::headers(engine_.store_.header(id));
        const auto value = [&](const char *name) {
            const auto found = headers.find(name);
            return found == headers.end() ? std::string() : found->second;
        };
        const std::optional<Body> body = engine_.store_.body(id);
        const auto from = mime::addresses(value("from"));
        const std::string content =
            R"({"account":)" + std::to_string(mail->account) + R"(,"from":{"name":)" + text::json(from.empty() ? "" : from[0].name) + R"(,"address":)" +
            text::json(from.empty() ? sync->config().address : from[0].address) + R"(},"to":)" + addressesJson(mime::addresses(value("to"))) +
            R"(,"cc":)" + addressesJson(mime::addresses(value("cc"))) + R"(,"bcc":)" + addressesJson(mime::addresses(value("bcc"))) +
            R"(,"subject":)" + text::json(mail->subject) + R"(,"html":)" + text::json(body ? engine_.withPictures(id, body->html) : "") +
            R"(,"text":)" + text::json(body ? body->text : "") + R"(,"plain":)" + (body && body->html.empty() ? "true" : "false") +
            R"(,"inReplyTo":)" + text::json(value("in-reply-to")) + R"(,"references":)" + text::json(value("references")) + "}";
        const int64_t draft = save(0, JsonObject::Parse(winrt::to_hstring(content)));
        if (!mail->messageId.empty()) {
            const auto held = engine_.store_.hold();
            Query(engine_.store_.database(), "UPDATE outbox SET message_id = ? WHERE id = ?").with(mail->messageId, draft).run(); // replaces it on the server
        }
        for (const mime::File &file: attached) addFile(draft, file.name, file.type, file.data);
        finish(true, open(draft));
        changed();
    }, [finish](const NetError &error) { finish(false, Engine::failure(error)); });
    return {};
}

std::string Outbox::suggest(const std::string &text) {
    std::string pattern;
    for (const char c: text::trim(text)) {
        if (c == '%' || c == '_' || c == '\\') pattern += '\\';
        pattern += c;
    }
    if (pattern.empty()) return "[]";
    const std::string start = pattern + "%", word = "% " + pattern + "%";
    std::vector<mime::Address> result;
    std::set<std::string> known;
    const auto add = [&](const std::string &name, const std::string &address) {
        if (address.find('@') == std::string::npos || result.size() >= 8 || !known.insert(text::lower(address)).second) return;
        result.push_back({name == address ? "" : name, address});
    };
    const auto held = engine_.store_.hold();
    sqlite3 *db = engine_.store_.database();
    Query used(db, "SELECT name, address FROM people WHERE address LIKE ?1 ESCAPE '\\' OR name LIKE ?1 ESCAPE '\\' OR name LIKE ?2 ESCAPE '\\' ORDER BY uses DESC, last DESC LIMIT 8");
    used.with(start, word);
    while (used.next()) add(used.string(0), used.string(1));
    const std::string wanted = text::lower(text::trim(text));
    for (const PlanItem &item: engine_.store_.items("contact", 0, 0)) {
        if (text::lower(item.data).find(wanted) == std::string::npos) continue;
        for (const auto &[name, address]: Engine::contactAddresses(item.data)) {
            const std::string low = text::lower(name);
            if (low.starts_with(wanted) || low.find(" " + wanted) != std::string::npos || text::lower(address).starts_with(wanted)) add(name, address);
        }
    }
    if (result.size() < 8) {
        Query senders(db, "SELECT from_name, from_address, count(*) FROM mails WHERE bulk = 0 AND (from_address LIKE ?1 ESCAPE '\\' OR from_name LIKE ?1 ESCAPE '\\' "
                          "OR from_name LIKE ?2 ESCAPE '\\') GROUP BY lower(from_address) ORDER BY 3 DESC LIMIT 8");
        senders.with(start, word);
        while (senders.next()) add(senders.string(0), senders.string(1));
    }
    return addressesJson(result);
}

std::string Outbox::snippets() {
    const auto held = engine_.store_.hold();
    std::string out = "[";
    Query query(engine_.store_.database(), "SELECT id, kind, name, subject, html FROM snippets ORDER BY kind, name COLLATE NOCASE");
    while (query.next()) {
        out += (out.size() > 1 ? "," : "") + (R"({"id":)" + std::to_string(query.number(0))) + R"(,"kind":)" + text::json(query.string(1)) + R"(,"name":)" +
               text::json(query.string(2)) + R"(,"subject":)" + text::json(query.string(3)) + R"(,"html":)" + text::json(query.string(4)) + "}";
    }
    return out + "]";
}

// ---- Sending ----

// Only the address of the account and the aliases the user gave it.
bool Outbox::mayUse(int64_t account, const std::string &address) {
    const std::string wanted = text::lower(address);
    for (const AccountRow &known: engine_.store_.accounts()) {
        if (known.id != account) continue;
        const JsonObject config = JsonObject::Parse(winrt::to_hstring(known.config));
        if (text::lower(string(config, L"address")) == wanted) return true;
        for (const mime::Address &alias: addresses(config, L"aliases")) {
            if (text::lower(alias.address) == wanted) return true;
        }
    }
    return !senderFor(account, address).address.empty();
}

mime::Address Outbox::senderFor(int64_t account, const std::string &address) {
    const std::string wanted = text::lower(address);
    for (const AccountRow &known: engine_.store_.accounts()) {
        if (known.id != account) continue;
        const JsonObject config = JsonObject::Parse(winrt::to_hstring(known.config));
        for (const mime::Address &other: addresses(config, L"behalf")) {
            if (text::lower(other.address) != wanted) continue;
            // For a shared mailbox the login is the person, and the address the mailbox.
            const std::string login = string(config.GetNamedObject(L"smtp"), L"user"), own = string(config, L"address");
            const std::string self = login.find('@') != std::string::npos ? login : own;
            if (text::lower(self) != wanted) return {text::lower(self) == text::lower(own) ? string(config, L"name") : "", self};
        }
    }
    return {};
}

mime::Outgoing Outbox::outgoing(const Row &row, bool leaving) {
    const JsonObject content = JsonObject::Parse(winrt::to_hstring(row.content));
    mime::Outgoing mail;
    const JsonObject from = content.GetNamedObject(L"from");
    mail.from = {string(from, L"name"), string(from, L"address")};
    if (!mayUse(row.account, mail.from.address)) throw NetError("sender", "this address does not belong to the account");
    mail.sender = senderFor(row.account, mail.from.address);
    mail.replyTo = string(content, L"replyTo");
    mail.to = addresses(content, L"to");
    mail.cc = addresses(content, L"cc");
    mail.bcc = addresses(content, L"bcc");
    mail.subject = string(content, L"subject");
    mail.messageId = row.messageId;
    mail.inReplyTo = string(content, L"inReplyTo");
    mail.references = string(content, L"references");
    mail.date = (row.due ? row.due : now()) / 1000;
    mail.text = string(content, L"text");
    if (!content.GetNamedBoolean(L"plain", false)) mail.html = string(content, L"html");
    mail.calendar = string(content, L"calendar");
    mail.method = string(content, L"method");
    mail.priority = string(content, L"priority");
    mail.sensitivity = string(content, L"sensitivity");
    mail.receipt = content.GetNamedBoolean(L"receipt", false);
    if (content.HasKey(L"headers")) {
        for (const auto &item: content.GetNamedArray(L"headers")) mail.extra.emplace_back(string(item.GetObject(), L"name"), string(item.GetObject(), L"value"));
    }
    const auto held = engine_.store_.hold();
    Query query(engine_.store_.database(), "SELECT name, mime, data FROM outbox_files WHERE draft = ? ORDER BY id");
    query.with(row.id);
    while (query.next()) mail.files.push_back({query.string(0), query.string(1), "", query.string(2)});
    takePictures(mail);
    for (const std::vector<mime::Address> *list: {&mail.to, &mail.cc, &mail.bcc}) {
        for (const mime::Address &one: *list) {
            try {
                mime::wireAddress(one.address);
            } catch (const std::invalid_argument &) {
                throw NetError("recipient", one.address);
            }
        }
    }
    if (!leaving) return mail;
    if (content.HasKey(L"votes")) addVotes(mail, content.GetNamedArray(L"votes"));
    const bool sign = content.GetNamedBoolean(L"sign", false), encrypt = content.GetNamedBoolean(L"encrypt", false);
    // An encrypted mail lists every key that opens it, so it cannot hide anybody.
    if (encrypt && !mail.bcc.empty()) throw NetError("bcc", "");
    if (sign || encrypt) {
        std::vector<std::string> readers{mail.from.address};
        for (const std::vector<mime::Address> *list: {&mail.to, &mail.cc}) for (const mime::Address &one: *list) readers.push_back(one.address);
        mail.seal = [=, from = mail.from.address](const std::string &body) {
            const std::string inner = sign ? smime::sign(body, from) : body;
            return encrypt ? smime::encrypt(inner, readers) : inner;
        };
    }
    return mail;
}

void Outbox::putOnServer(const Row &row, bool remove) {
    AccountSync *sync = engine_.syncOf(row.account);
    if (!sync || sync->config().paused) return;
    std::string data;
    if (!remove) {
        // A draft may still have half an address in it.
        mime::Outgoing mail;
        try {
            mail = outgoing(row, false);
            // What will be encrypted does not go to the server as readable text.
            if (!JsonObject::Parse(winrt::to_hstring(row.content)).GetNamedBoolean(L"encrypt", false)) data = mime::compose(mail, true);
        } catch (const std::exception &) {
            return;
        }
    }
    sync->urgent([=, this](Imap &imap) {
        sync->putDraft(imap, row.messageId, data);
        if (remove) return;
        const auto held = engine_.store_.hold();
        Query(engine_.store_.database(), "UPDATE outbox SET filed = 1 WHERE id = ? AND updated = ?").with(row.id, row.updated).run();
        engine_.emit(R"({"type":"outbox","items":)" + list() + "}");
    }, [](const NetError &) {}); // it is kept here as well
}

void Outbox::collect() {
    for (const Row &found: rows("state = 'waiting' AND due <= " + std::to_string(now()))) {
        AccountSync *sync = engine_.syncOf(found.account);
        if (!sync) continue;
        const auto waiting = std::make_shared<Job>();
        Job &job = *waiting;
        job.id = found.id;
        job.tries = found.tries;
        job.config = sync->config();
        job.access = sync->access();
        if (!job.access) {
            job.password = engine_.store_.secret(found.account, "smtp");
            if (job.password.empty()) job.password = engine_.store_.secret(found.account, "imap");
        }
        try {
            job.mail = outgoing(found);
        } catch (const NetError &error) {
            setState(found.id, "failed", 0, error.code, error.what());
            continue;
        }
        job.delivery = JsonObject::Parse(winrt::to_hstring(found.content)).GetNamedBoolean(L"delivery", false);
        setState(found.id, "sending", found.due);
        std::lock_guard lock(mutex_);
        jobs_.push_back(waiting);
    }
    for (const Row &found: rows("state = 'sent'")) file(found.id);
    changed();
}

void Outbox::file(int64_t id) {
    if (filing_.contains(id)) return;
    const Row sent = row(id);
    AccountSync *sync = engine_.syncOf(sent.account);
    if (!sync || sync->config().paused) return;
    const JsonObject content = JsonObject::Parse(winrt::to_hstring(sent.content));
    const auto answered = int64_t(content.GetNamedNumber(L"answers", 0));
    const bool forwarded = string(content, L"how") == "forward";
    std::string data;
    try {
        if (!keepsSent(sync->config())) data = mime::compose(outgoing(sent), true);
    } catch (const NetError &error) { // the certificate was removed in the meantime
        engine_.emit(R"({"type":"outbox/notKept")" + errorFields(error) + "}");
    }
    filing_.insert(id);
    const auto finished = [this, id](bool done) {
        engine_.post(engine_.quick_, [this, id, done] {
            filing_.erase(id);
            if (done) {
                removeRow(id);
                changed();
            }
        });
    };
    sync->urgent([=, this](Imap &imap) {
        try {
            if (!data.empty()) sync->putSent(imap, sent.messageId, data);
            sync->putDraft(imap, sent.messageId, "");
            if (answered) sync->markAnswered(imap, answered, forwarded ? "$Forwarded" : "\\Answered");
        } catch (const NetError &error) {
            // The server is there but does not want it: trying again does not help.
            if (error.code != "server" && error.code != "nofolder" && error.code != "gone") {
                finished(false);
                throw;
            }
            engine_.emit(R"({"type":"outbox/notKept")" + errorFields(error) + "}");
        }
        finished(true);
        sync->syncSoon();
    }, [finished](const NetError &) { finished(false); });
}

void Outbox::run() {
    winrt::init_apartment(winrt::apartment_type::multi_threaded);
    std::unique_lock lock(mutex_);
    while (!stopping_) {
        if (!jobs_.empty()) {
            const std::shared_ptr<Job> job = jobs_.front();
            jobs_.pop_front();
            lock.unlock();
            deliver(*job);
            lock.lock();
            continue;
        }
        const int64_t moment = now();
        if (next_ && next_ <= moment) {
            next_ = 0;
            lock.unlock();
            engine_.post(engine_.quick_, [this] { collect(); });
            lock.lock();
            continue;
        }
        // Not longer than a minute at once: the computer may have slept.
        wake_.wait_for(lock, std::chrono::milliseconds(next_ ? std::min<int64_t>(next_ - moment, 60'000) : 60'000));
    }
    lock.unlock();
    winrt::uninit_apartment();
}

void Outbox::deliver(const Job &job) {
    std::string state = "sent", error, detail;
    int64_t due = now();
    try {
        const std::string data = mime::compose(job.mail, false);
        Envelope envelope{mime::wireAddress((job.mail.sender.address.empty() ? job.mail.from : job.mail.sender).address), {}, job.delivery};
        std::set<std::string> known;
        for (const std::vector<mime::Address> *list: {&job.mail.to, &job.mail.cc, &job.mail.bcc}) {
            for (const mime::Address &one: *list) {
                const std::string wire = mime::wireAddress(one.address);
                if (known.insert(text::lower(wire)).second) envelope.to.push_back(wire);
            }
        }
        sendSmtp(engine_.stop_, job.config.smtp, {job.config.smtpUser, job.access ? job.access->token(engine_.stop_, "mail") : job.password, job.access != nullptr}, envelope, data);
    } catch (const Stopped &) {
        state = "waiting"; // nothing was handed over yet
    } catch (const NetError &failure) {
        error = failure.code;
        detail = failure.what();
        state = "failed";
        for (const char *passing: {"offline", "host", "refused", "timeout", "closed", "busy"}) {
            if (failure.code != passing) continue;
            state = "waiting";
            due = now() + kRetry[std::min<int64_t>(job.tries, 3)];
        }
    } catch (const std::exception &failure) {
        state = "failed";
        error = "failed";
        detail = failure.what();
    }
    engine_.post(engine_.quick_, [this, id = job.id, state, due, error, detail, mail = job.mail] {
        setState(id, state, due, error, detail);
        {
            const auto held = engine_.store_.hold();
            sqlite3 *db = engine_.store_.database();
            Query(db, "UPDATE outbox SET tries = tries + 1 WHERE id = ?").with(id).run();
            if (state == "sent") {
                Query person(db, "INSERT INTO people(address, name, uses, last) VALUES(?1, ?2, 1, ?3) ON CONFLICT(address) DO UPDATE SET "
                                 "uses = uses + 1, last = ?3, name = CASE ?2 WHEN '' THEN name ELSE ?2 END");
                for (const std::vector<mime::Address> *list: {&mail.to, &mail.cc, &mail.bcc}) {
                    for (const mime::Address &one: *list) person.with(text::lower(one.address), one.name, now()).run();
                }
            }
        }
        if (state == "sent") {
            engine_.emit(R"({"type":"outbox/sent","id":)" + std::to_string(id) + R"(,"subject":)" + text::json(mail.subject) + "}");
            file(id);
        } else if (state == "failed") {
            engine_.emit(R"({"type":"outbox/failed","id":)" + std::to_string(id) + R"(,"subject":)" + text::json(mail.subject) + R"(,"code":)" + text::json(error) +
                         R"(,"detail":)" + text::json(detail) + "}");
        }
        changed();
    });
}
