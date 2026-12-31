#include "organizer.h"

#include "account_sync.h"
#include "engine.h"
#include "mail_json.h"
#include "outbox.h"
#include "sieve.h"
#include "sql.h"
#include "text.h"

#include <algorithm>
#include <chrono>
#include <set>
#include <sstream>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>

using sql::Query;
using sql::Transaction;

namespace {
    using winrt::Windows::Data::Json::JsonArray;
    using winrt::Windows::Data::Json::JsonObject;
    using winrt::Windows::Data::Json::JsonValue;

    constexpr int64_t kMinute = 60'000, kDay = 24 * 60 * kMinute;
    constexpr int64_t kAnswerAgain = 4 * kDay; // the same person gets one answer in this time

    int64_t now() {
        return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    }

    std::string string(const JsonObject &json, const wchar_t *name) { return winrt::to_string(json.GetNamedString(name, L"")); }
    int64_t number(const JsonObject &json, const wchar_t *name) { return int64_t(json.GetNamedNumber(name, 0)); }

    // Lower case for every alphabet.
    std::string fold(const std::string &value) {
        std::wstring wide = text::wide(value);
        CharLowerBuffW(wide.data(), DWORD(wide.size()));
        return text::narrow(wide);
    }

    // "a; b" is a or b.
    std::vector<std::string> choices(const std::string &value) {
        std::vector<std::string> result;
        std::istringstream parts(fold(value));
        for (std::string part; std::getline(parts, part, ';');) if (part = text::trim(part); !part.empty()) result.push_back(part);
        return result;
    }

    bool compare(const std::string &op, const std::vector<std::string> &fields, const std::string &value) {
        const std::vector<std::string> wanted = choices(value);
        if (wanted.empty()) return false; // half a rule never touches mail
        const bool found = std::ranges::any_of(fields, [&](const std::string &raw) {
            const std::string field = fold(raw);
            return std::ranges::any_of(wanted, [&](const std::string &one) {
                if (op == "is") return field == one;
                if (op == "starts") return field.starts_with(one);
                if (op == "ends") return field.ends_with(one);
                return field.find(one) != std::string::npos;
            });
        });
        return op == "not" ? !found : found;
    }

    int64_t roleFolder(const std::vector<MailFolder> &folders, const std::string &role) {
        const auto found = std::ranges::find(folders, role, &MailFolder::role);
        return found == folders.end() ? 0 : found->id;
    }

    std::string withLabel(const std::string &labels, const std::string &label) {
        if (!imap::isKeyword(label)) return labels;
        std::set<std::string> all;
        std::istringstream words(labels + " " + text::lower(label));
        for (std::string word; words >> word;) all.insert(word);
        std::string result;
        for (const std::string &word: all) result += (result.empty() ? "" : " ") + word;
        return result;
    }

    bool any(const Change &change) {
        return change.folder || change.unread || change.flagged || change.pinned || change.labels || change.snoozed;
    }

    bool isMachine(const std::string &address) {
        const std::string low = text::lower(address);
        for (const char *word: {"noreply", "no-reply", "donotreply", "do-not-reply", "mailer-daemon", "postmaster", "bounce"}) {
            if (low.find(word) != std::string::npos) return true;
        }
        return false;
    }
}

Organizer::Organizer(Engine &engine) : engine_(engine), thread_([this] { run(); }) {}

Organizer::~Organizer() { stop(); }

void Organizer::stop() {
    {
        std::lock_guard lock(mutex_);
        stopping_ = true;
    }
    changed_.notify_all();
    if (thread_.joinable()) thread_.join();
}

void Organizer::wakeUp() {
    {
        std::lock_guard lock(mutex_);
        next_ = 0;
    }
    changed_.notify_all();
}

void Organizer::run() {
    std::unique_lock lock(mutex_);
    while (!stopping_) {
        const int64_t left = next_ - now();
        if (left > 0) {
            changed_.wait_for(lock, std::chrono::milliseconds(left));
            continue;
        }
        next_ = now() + kMinute; // tick may make it sooner
        lock.unlock();
        engine_.post(engine_.quick_, [this] { tick(); });
        lock.lock();
    }
}

bool Organizer::knows(const std::string &query) {
    return query.starts_with("organize/") || query == "sender/verdict" || query == "thread/ignore";
}

bool Organizer::usesNetwork(const std::string &query) { return query == "organize/server"; }

std::vector<Organizer::Item> Organizer::items(const std::string &kind) {
    const auto held = engine_.store_.hold();
    std::vector<Item> result;
    Query row(engine_.store_.database(), "SELECT id, kind, data FROM lists WHERE kind = ?1 OR ?1 = '' ORDER BY position, id");
    for (row.with(kind); row.next();) {
        JsonObject data{nullptr};
        if (JsonObject::TryParse(winrt::to_hstring(row.string(2)), data)) result.push_back({row.number(0), row.string(1), data});
    }
    return result;
}

std::string Organizer::load() {
    std::string lists, verdicts;
    for (const Item &item: items("")) {
        lists += (lists.empty() ? "" : ",") + (R"({"id":)" + std::to_string(item.id)) + R"(,"kind":)" + text::json(item.kind) +
                 R"(,"data":)" + winrt::to_string(item.data.Stringify()) + "}";
    }
    const auto held = engine_.store_.hold();
    Query row(engine_.store_.database(), "SELECT address, verdict FROM verdicts ORDER BY address");
    while (row.next()) {
        verdicts += (verdicts.empty() ? "" : ",") + (R"({"address":)" + text::json(row.string(0))) + R"(,"verdict":)" +
                    text::json(row.string(1)) + "}";
    }
    std::vector<int64_t> ignored;
    Query thread(engine_.store_.database(), "SELECT thread FROM ignored");
    while (thread.next()) ignored.push_back(thread.number(0));
    return R"({"lists":[)" + lists + R"(],"verdicts":[)" + verdicts + R"(],"ignored":)" + numbersJson(ignored) + "}";
}

std::string Organizer::answer(const std::string &name, const JsonObject &request) {
    Store &store = engine_.store_;
    if (name == "organize/load") return load();
    if (name == "organize/run") return runRule(request);
    if (name == "organize/server") return sendToServer(number(request, L"account"));
    const auto held = store.hold();
    sqlite3 *db = store.database();
    if (name == "organize/save") {
        int64_t id = number(request, L"id");
        const std::string data = winrt::to_string(request.GetNamedObject(L"data").Stringify());
        if (id) {
            Query(db, "UPDATE lists SET data = ? WHERE id = ?").with(data, id).run();
        } else {
            Query(db, "INSERT INTO lists(kind, position, data) VALUES(?1, (SELECT COALESCE(MAX(position), 0) + 1 FROM lists), ?2)")
                .with(string(request, L"kind"), data).run();
            id = sqlite3_last_insert_rowid(db);
        }
        return R"({"id":)" + std::to_string(id) + "}";
    }
    if (name == "organize/remove") {
        Query(db, "DELETE FROM lists WHERE id = ?").with(number(request, L"id")).run();
        return "{}";
    }
    if (name == "organize/order") {
        Transaction transaction(db);
        Query place(db, "UPDATE lists SET position = ? WHERE id = ?");
        int64_t position = 0;
        for (const auto &id: request.GetNamedArray(L"ids")) place.with(++position, int64_t(id.GetNumber())).run();
        transaction.done();
        return "{}";
    }
    if (name == "sender/verdict") {
        const std::string address = text::lower(text::trim(string(request, L"address"))), verdict = string(request, L"verdict");
        if (address.find('@') == std::string::npos) throw NetError("recipient", address);
        if (verdict == "blocked" || verdict == "safe") {
            Query(db, "INSERT OR REPLACE INTO verdicts VALUES(?, ?)").with(address, verdict).run();
        } else {
            Query(db, "DELETE FROM verdicts WHERE address = ?").with(address).run();
        }
        return "{}";
    }
    if (name == "thread/ignore") {
        Query(db, request.GetNamedBoolean(L"on") ? "INSERT OR IGNORE INTO ignored VALUES(?)" : "DELETE FROM ignored WHERE thread = ?")
            .with(number(request, L"thread")).run();
        return "{}";
    }
    throw NetError("failed", "unknown request " + name);
}

// ---- Rules ----

bool Organizer::matches(const JsonObject &rule, const Mail &mail, const Load &load) {
    const int64_t account = number(rule, L"account");
    if (account && account != mail.account) return false;
    const JsonArray conditions = rule.GetNamedArray(L"when", JsonArray());
    if (conditions.Size() == 0) return false;
    const bool all = rule.GetNamedBoolean(L"all", true);
    Store &store = engine_.store_;
    for (const auto &entry: conditions) {
        const JsonObject condition = entry.GetObject();
        const std::string field = string(condition, L"field"), op = string(condition, L"op"), value = string(condition, L"value");
        bool fits = false;
        if (field == "attachment") fits = mail.attachments != (op == "not");
        else if (field == "toMe") fits = mail.toMe != (op == "not");
        else if (field == "bulk") fits = mail.bulk != (op == "not");
        else if (field == "from") fits = compare(op, {mail.fromName, mail.fromAddress}, value);
        else if (field == "subject") fits = compare(op, {mail.subject}, value);
        else if (field == "to") {
            if (store.header(mail.id).empty()) load(mail.id, false);
            std::vector<std::string> people{mail.to};
            const auto headers = mime::headers(store.header(mail.id));
            for (const char *name: {"to", "cc"}) {
                if (const auto found = headers.find(name); found != headers.end()) {
                    for (const mime::Address &one: mime::addresses(found->second)) people.insert(people.end(), {one.name, one.address});
                }
            }
            fits = compare(op, people, value);
        } else if (field == "text") {
            if (!store.body(mail.id)) load(mail.id, true);
            const std::optional<Body> body = store.body(mail.id);
            // A mail whose text could not be read does not fit, also not for "does not contain".
            fits = body && compare(op, {mail.subject + "\n" + (body->text.empty() ? mime::htmlToText(body->html) : body->text)}, value);
        }
        if (fits != all) return fits; // any: the first that fits decides; all: the first that does not
    }
    return all;
}

bool Organizer::apply(const JsonObject &rule, const std::vector<MailFolder> &folders, Mail &mail, Change &change) {
    const auto moveTo = [&](int64_t folder) {
        const bool own = std::ranges::any_of(folders, [&](const MailFolder &entry) { return entry.id == folder; });
        if (own && folder != mail.folder) change.folder = mail.folder = folder;
    };
    for (const auto &entry: rule.GetNamedArray(L"do", JsonArray())) {
        const JsonObject action = entry.GetObject();
        const std::string kind = string(action, L"kind"), value = string(action, L"value");
        if (kind == "move") moveTo(std::strtoll(value.c_str(), nullptr, 10));
        else if (kind == "archive" || kind == "junk") moveTo(roleFolder(folders, kind));
        else if (kind == "delete") moveTo(roleFolder(folders, "trash"));
        else if (kind == "read" && mail.unread) change.unread = mail.unread = false;
        else if (kind == "flag" && !mail.flagged) change.flagged = mail.flagged = true;
        else if (kind == "pin" && !mail.pinned) change.pinned = mail.pinned = true;
        else if (kind == "label") {
            if (const std::string labels = withLabel(mail.labels, value); labels != mail.labels) change.labels = mail.labels = labels;
        }
    }
    return !rule.GetNamedBoolean(L"stop", false);
}

// What the rule would do in a folder. The UI carries it out, so that it can be undone like everything else.
std::string Organizer::runRule(const JsonObject &request) {
    const JsonObject rule = request.GetNamedObject(L"rule");
    const int64_t folder = std::strtoll(string(request, L"folder").c_str(), nullptr, 10);
    std::vector<int64_t> ids;
    {
        const auto held = engine_.store_.hold();
        Query row(engine_.store_.database(), "SELECT id FROM mails WHERE folder = ? AND deleted = 0");
        for (row.with(folder); row.next();) ids.push_back(row.number(0));
    }
    std::string out;
    std::vector<MailFolder> folders;
    for (const int64_t id: ids) {
        std::optional<Mail> mail = engine_.store_.mail(id);
        if (!mail || !matches(rule, *mail, [](int64_t, bool) {})) continue;
        if (folders.empty()) folders = engine_.store_.folders(mail->account);
        Change change;
        apply(rule, folders, *mail, change);
        if (!any(change)) continue;
        out += (out.empty() ? "" : ",") + (R"({"id":)" + std::to_string(id));
        if (change.folder) out += R"(,"folder":")" + std::to_string(*change.folder) + "\"";
        if (change.unread) out += R"(,"unread":)" + text::json(*change.unread);
        if (change.flagged) out += R"(,"flagged":)" + text::json(*change.flagged);
        if (change.pinned) out += R"(,"pinned":)" + text::json(*change.pinned);
        if (change.labels) out += R"(,"labels":)" + text::json(*change.labels);
        out += "}";
    }
    return R"({"changes":[)" + out + "]}";
}

// The address itself goes before its domain.
std::string Organizer::verdict(const std::string &sender) {
    const std::string address = text::lower(sender);
    const auto held = engine_.store_.hold();
    Query row(engine_.store_.database(), "SELECT verdict FROM verdicts WHERE address = ?");
    if (row.with(address).next()) return row.string(0);
    const size_t at = address.rfind('@');
    if (at != std::string::npos && row.with(address.substr(at)).next()) return row.string(0);
    return {};
}

void Organizer::arrived(const MailFolder &folder, const std::vector<int64_t> &mails, const Load &load) {
    const bool junk = folder.role == "junk";
    if (folder.role != "inbox" && !junk) return;
    const std::vector<MailFolder> folders = engine_.store_.folders(folder.account);
    std::vector<Item> rules = junk ? std::vector<Item>() : items("rule");
    std::erase_if(rules, [](const Item &rule) { return !rule.data.GetNamedBoolean(L"on", true); });

    std::vector<Mail> shown, welcome;
    for (const int64_t id: mails) {
        std::optional<Mail> mail = engine_.store_.mail(id);
        if (!mail || mail->folder != folder.id) continue; // the user was faster
        Change change;
        change.id = id;
        const std::string known = verdict(mail->fromAddress);
        if (junk) {
            if (known != "safe" || mail->signals.find("auth") != std::string::npos) continue; // a forged name is not that sender
            change.folder = mail->folder = roleFolder(folders, "inbox");
        } else if (known == "blocked") {
            if (const int64_t target = roleFolder(folders, "junk")) change.folder = mail->folder = target;
        } else {
            bool ignored = false;
            {
                const auto held = engine_.store_.hold();
                Query row(engine_.store_.database(), "SELECT 1 FROM ignored WHERE thread = ?");
                ignored = row.with(mail->thread).next();
            }
            if (ignored) {
                if (const int64_t target = roleFolder(folders, "trash")) change.folder = mail->folder = target;
            } else {
                for (const Item &rule: rules) {
                    try {
                        if (matches(rule.data, *mail, load) && !apply(rule.data, folders, *mail, change)) break;
                    } catch (const NetError &error) {
                        // One mail the server will not give must not stop the rest; a lost connection must.
                        if (error.code != "server" && error.code != "gone") throw;
                    } catch (const winrt::hresult_error &) {} // a rule that is not in order
                }
            }
        }
        const auto held = engine_.store_.hold();
        if (any(change)) engine_.store_.change({change});
        const std::optional<Mail> result = engine_.store_.mail(id);
        if (!result) continue;
        if (any(change)) shown.push_back(*result);
        if (result->folder == roleFolder(folders, "inbox")) welcome.push_back(*result);
    }
    if (!shown.empty()) engine_.emit(mailsEvent(shown));
    std::vector<int64_t> unread;
    for (const Mail &mail: welcome) if (mail.unread) unread.push_back(mail.id);
    if (!unread.empty()) engine_.emit(R"({"type":"mails/new","ids":)" + numbersJson(unread) + "}");
    answerAbsent(welcome);
}

// ---- Absence ----

void Organizer::answerAbsent(const std::vector<Mail> &mails) {
    if (mails.empty()) return;
    for (const Item &item: items("vacation")) {
        const JsonObject &data = item.data;
        const int64_t account = number(data, L"account"), from = number(data, L"from"), to = number(data, L"to");
        const int64_t at = now();
        if (!data.GetNamedBoolean(L"on", false) || data.GetNamedBoolean(L"server", false) || account != mails[0].account) continue;
        if (at < from || (to && at > to)) continue;
        AccountConfig config;
        for (const AccountRow &row: engine_.store_.accounts()) if (row.id == account) config = AccountConfig::parse(row.config);
        const std::string own = text::lower(config.address);
        for (const Mail &mail: mails) {
            const std::string address = text::lower(mail.fromAddress);
            // Never to lists, machines, copies or suspicious mail: that only makes noise, or confirms the address to spammers.
            if (!mail.toMe || mail.bulk || !mail.signals.empty() || address == own || isMachine(address) || mail.date < from) continue;
            {
                const auto held = engine_.store_.hold();
                sqlite3 *db = engine_.store_.database();
                Query last(db, "SELECT 1 FROM replied WHERE account = ? AND address = ? AND at > ?");
                if (last.with(account, address, std::max(from, at - kAnswerAgain)).next()) continue;
                Query(db, "INSERT OR REPLACE INTO replied VALUES(?, ?, ?)").with(account, address, at).run();
            }
            JsonObject reply;
            const auto set = [&](const wchar_t *name, const std::string &value) {
                reply.SetNamedValue(name, JsonValue::CreateStringValue(winrt::to_hstring(value)));
            };
            JsonObject person, header, self;
            self.SetNamedValue(L"name", JsonValue::CreateStringValue(winrt::to_hstring(config.name)));
            self.SetNamedValue(L"address", JsonValue::CreateStringValue(winrt::to_hstring(config.address)));
            reply.SetNamedValue(L"account", JsonValue::CreateNumberValue(double(account)));
            reply.SetNamedValue(L"from", self);
            person.SetNamedValue(L"name", JsonValue::CreateStringValue(winrt::to_hstring(mail.fromName)));
            person.SetNamedValue(L"address", JsonValue::CreateStringValue(winrt::to_hstring(mail.fromAddress)));
            JsonArray people, headers;
            people.Append(person);
            header.SetNamedValue(L"name", JsonValue::CreateStringValue(L"Auto-Submitted"));
            header.SetNamedValue(L"value", JsonValue::CreateStringValue(L"auto-replied"));
            headers.Append(header);
            reply.SetNamedValue(L"to", people);
            reply.SetNamedValue(L"headers", headers);
            reply.SetNamedValue(L"plain", JsonValue::CreateBooleanValue(true));
            const std::string subject = string(data, L"subject");
            set(L"subject", subject.empty() ? "Re: " + mail.subject : subject);
            set(L"text", string(data, L"text"));
            set(L"inReplyTo", mail.messageId);
            set(L"references", mail.messageId);
            engine_.post(engine_.quick_, [this, account, json = winrt::to_string(reply.Stringify())] {
                engine_.outbox_->send(account, json, now());
            });
        }
    }
}

// Rules and the answer during absence as a script on the mail server, so that they work with the app closed.
std::string Organizer::sendToServer(int64_t account) {
    AccountConfig config;
    for (const AccountRow &row: engine_.store_.accounts()) if (row.id == account) config = AccountConfig::parse(row.config);
    if (config.address.empty() || config.signIn) throw NetError("server", "this account has no filters of this kind");
    std::vector<JsonObject> rules;
    for (const Item &item: items("rule")) {
        const int64_t only = number(item.data, L"account");
        if (item.data.GetNamedBoolean(L"on", true) && (!only || only == account)) rules.push_back(item.data);
    }
    std::optional<JsonObject> vacation;
    for (const Item &item: items("vacation")) {
        if (number(item.data, L"account") == account && item.data.GetNamedBoolean(L"on", false)) vacation = item.data;
    }
    const sieve::Script script = sieve::write(rules, vacation, engine_.store_.folders(account), config.address);
    sieve::Client client(engine_.stop_);
    client.connect(config.imap, config.imapUser, engine_.store_.secret(account, "imap"), config.sievePort);
    client.install(script);
    return R"({"skipped":)" + std::to_string(script.skipped) + "}";
}

// ---- Time ----

void Organizer::tick() {
    Store &store = engine_.store_;
    std::vector<Mail> back;
    {
        const auto held = store.hold();
        sqlite3 *db = store.database();
        std::vector<Change> changes;
        Query due(db, "SELECT id, snoozed FROM mails WHERE snoozed > 0 AND snoozed <= ?");
        for (due.with(now()); due.next();) {
            Change change;
            change.id = due.number(0);
            change.snoozed = -due.number(1);
            change.unread = true;
            changes.push_back(change);
        }
        if (!changes.empty()) {
            for (const int64_t account: store.change(changes)) if (AccountSync *sync = engine_.syncOf(account)) sync->sendSoon();
            for (const Change &change: changes) if (const auto mail = store.mail(change.id)) back.push_back(*mail);
        }
        Query next(db, "SELECT MIN(snoozed) FROM mails WHERE snoozed > 0");
        if (next.next() && next.number(0)) {
            {
                std::lock_guard lock(mutex_);
                next_ = std::min(next_, next.number(0));
            }
            changed_.notify_all();
        }
    }
    if (!back.empty()) {
        engine_.emit(mailsEvent(back));
        std::vector<int64_t> ids;
        for (const Mail &mail: back) ids.push_back(mail.id);
        engine_.emit(R"({"type":"mails/new","snoozed":true,"ids":)" + numbersJson(ids) + "}");
    }
    if (now() - cleaned_ > 60 * kMinute) {
        cleaned_ = now();
        cleanUp();
    }
}

void Organizer::cleanUp() {
    Store &store = engine_.store_;
    for (const Item &item: items("cleanup")) {
        const int64_t days = number(item.data, L"days");
        const int64_t folder = std::strtoll(string(item.data, L"folder").c_str(), nullptr, 10);
        if (!item.data.GetNamedBoolean(L"on", true) || days < 1) continue;
        const auto held = store.hold();
        std::vector<int64_t> ids;
        int64_t account = 0;
        Query old(store.database(), "SELECT id, account FROM mails WHERE folder = ? AND date < ? AND flagged = 0 AND pinned = 0 "
                                    "AND snoozed <= 0 AND deleted = 0");
        for (old.with(folder, now() - days * kDay); old.next();) {
            ids.push_back(old.number(0));
            account = old.number(1);
        }
        if (ids.empty()) continue;
        const std::vector<MailFolder> folders = store.folders(account);
        const auto self = std::ranges::find(folders, folder, &MailFolder::id);
        if (self == folders.end()) continue;
        if (self->role == "trash" || self->role == "junk") {
            store.markDeleted(ids);
            engine_.emit(removedEvent(ids));
        } else {
            const int64_t target = roleFolder(folders, string(item.data, L"action") == "archive" ? "archive" : "trash");
            if (!target) continue;
            std::vector<Change> changes;
            for (const int64_t id: ids) {
                Change change;
                change.id = id;
                change.folder = target;
                changes.push_back(change);
            }
            store.change(changes);
            std::vector<Mail> moved;
            for (const int64_t id: ids) if (const auto mail = store.mail(id)) moved.push_back(*mail);
            engine_.emit(mailsEvent(moved));
        }
        if (AccountSync *sync = engine_.syncOf(account)) sync->sendSoon();
    }
}
