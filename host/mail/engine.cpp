#include "engine.h"

#include "account_sync.h"
#include "dav.h"
#include "discovery.h"
#include "ics.h"
#include "mail_json.h"
#include "mime.h"
#include "smime.h"
#include "oauth.h"
#include "http.h"
#include "organizer.h"
#include "receipts.h"
#include "pop3.h"
#include "outbox.h"
#include "planner.h"
#include "planner_sync.h"
#include "pst.h"
#include "smtp.h"
#include "text.h"

#include <atomic>
#include <set>
#include <sstream>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>

namespace {
    using winrt::Windows::Data::Json::JsonObject;
    using winrt::Windows::Data::Json::JsonValueType;

    constexpr int kPage = 1000;
    constexpr int kMaxFound = 200;
    constexpr size_t kMaxCached = 25 << 20;

    std::string string(const JsonObject &json, const wchar_t *name) { return winrt::to_string(json.GetNamedString(name, L"")); }

    std::string failure(const NetError &error) { return "{" + errorFields(error).substr(1) + "}"; }

    // Runs work and turns every kind of failure into a NetError for fail.
    template<class Work, class Fail>
    void guarded(const Work &work, const Fail &fail) {
        try {
            work();
        } catch (const NetError &error) {
            fail(error);
        } catch (const Stopped &) {
            fail(NetError("closed", "the app is closing"));
        } catch (const std::exception &error) {
            fail(NetError("failed", error.what()));
        } catch (const winrt::hresult_error &error) {
            fail(NetError("failed", describe(DWORD(error.code().value))));
        }
    }

    std::string serverJson(const Server &server, const std::string &user) {
        const char *security = server.security == Security::Tls ? "tls" : server.security == Security::StartTls ? "starttls" : "none";
        return R"({"host":)" + text::json(server.host) + R"(,"port":)" + std::to_string(server.port) + R"(,"security":)" +
               text::json(security) + R"(,"user":)" + text::json(user) + "}";
    }

    template<class Work>
    std::string attempt(const Work &work) {
        std::string result = R"({"ok":true})";
        guarded(work, [&](const NetError &error) { result = R"({"ok":false)" + errorFields(error) + "}"; });
        return result;
    }

    std::vector<Change> changesOf(const JsonObject &request) {
        std::vector<Change> changes;
        for (const auto &item: request.GetNamedArray(L"changes")) {
            const JsonObject json = item.GetObject();
            Change change;
            change.id = int64_t(json.GetNamedNumber(L"id"));
            if (json.HasKey(L"folder")) change.folder = std::stoll(string(json, L"folder"));
            if (json.HasKey(L"unread")) change.unread = json.GetNamedBoolean(L"unread");
            if (json.HasKey(L"flagged")) change.flagged = json.GetNamedBoolean(L"flagged");
            if (json.HasKey(L"pinned")) change.pinned = json.GetNamedBoolean(L"pinned");
            if (json.HasKey(L"snoozed")) change.snoozed = int64_t(json.GetNamedNumber(L"snoozed"));
            if (json.HasKey(L"labels")) {
                // Always the same order, so that equal labels compare equal.
                std::set<std::string> labels;
                std::istringstream words(text::lower(string(json, L"labels")));
                for (std::string word; words >> word;) if (imap::isKeyword(word)) labels.insert(word);
                change.labels.emplace();
                for (const std::string &label: labels) *change.labels += (change.labels->empty() ? "" : " ") + label;
            }
            changes.push_back(change);
        }
        return changes;
    }

    // Puts the images that came with the mail into its HTML.
    std::string withInlineImages(std::string html, const std::vector<Attachment> &parts, Store &store) {
        for (const Attachment &part: parts) {
            if (part.part.contentId.empty() || !part.stored || !part.part.mime.starts_with("image/")) continue;
            const std::string reference = "cid:" + part.part.contentId;
            if (html.find(reference) == std::string::npos) continue;
            const std::string data = "data:" + part.part.mime + ";base64," + mime::toBase64(store.attachmentData(part.id));
            for (size_t at = 0; (at = html.find(reference, at)) != std::string::npos; at += data.size()) {
                html.replace(at, reference.size(), data);
            }
        }
        return html;
    }
}

Engine::Engine(const std::string &databasePath, Output output)
    : stop_(CreateEventW(nullptr, TRUE, FALSE, nullptr)), store_(databasePath), output_(std::move(output)),
      cancel_(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {
    quick_.thread = std::thread([this] { serve(quick_); });
    slow_.thread = std::thread([this] { serve(slow_); });
    web_.thread = std::thread([this] { serve(web_); });
    outbox_ = std::make_unique<Outbox>(*this);
    organizer_ = std::make_unique<Organizer>(*this);
    planner_ = std::make_unique<Planner>(*this);
    post(quick_, [this] { for (const AccountRow &account: store_.accounts()) start(account); });
}

Engine::~Engine() {
    {
        std::lock_guard lock(mutex_);
        stopping_ = true;
    }
    SetEvent(stop_);
    changed_.notify_all();
    organizer_->stop();
    planner_->stop();
    quick_.thread.join();
    slow_.thread.join();
    web_.thread.join();
    planners_.clear();
    accounts_.clear();
    organizer_.reset();
    planner_.reset();
    outbox_.reset(); // the last one: the others may still report to it
    CloseHandle(cancel_);
    CloseHandle(stop_);
}

void Engine::post(Queue &queue, std::function<void()> work) {
    {
        std::lock_guard lock(mutex_);
        queue.work.push_back(std::move(work));
    }
    changed_.notify_all();
}

void Engine::sortSoon(int64_t account) {
    post(quick_, [this, account] {
        if (const auto planner = planners_.find(account); planner != planners_.end()) planner->second->sortSoon();
    });
}

void Engine::serve(Queue &queue) {
    winrt::init_apartment(winrt::apartment_type::multi_threaded);
    for (;;) {
        std::function<void()> work;
        {
            std::unique_lock lock(mutex_);
            changed_.wait(lock, [&] { return stopping_ || !queue.work.empty(); });
            if (queue.work.empty()) break; // finishes what the user did before closing
            work = std::move(queue.work.front());
            queue.work.pop_front();
        }
        guarded(work, [this](const NetError &error) { emit(R"({"type":"failed")" + errorFields(error) + "}"); });
    }
    winrt::uninit_apartment();
}

void Engine::start(const AccountRow &account) {
    accounts_.erase(account.id); // the old connection has to be closed first
    planners_.erase(account.id);
    const AccountConfig config = AccountConfig::parse(account.config);
    const std::shared_ptr<oauth::Access> access = accessFor(config, account.id, {});
    accounts_.emplace(account.id, std::make_unique<AccountSync>(*this, account.id, config, access));
    planners_.emplace(account.id, std::make_unique<PlannerSync>(*this, account.id, config, access));
}

std::shared_ptr<oauth::Access> Engine::accessFor(const AccountConfig &config, int64_t account, const std::string &handle) {
    if (!config.signIn) return nullptr;
    oauth::Provider provider = *config.signIn;
    if (handle.empty()) {
        provider.secret = store_.secret(account, "client");
        return std::make_shared<oauth::Access>(provider, store_.secret(account, "refresh"),
                                               [this, account](const std::string &next) { store_.setSecret(account, "refresh", next); });
    }
    std::lock_guard lock(freshMutex_);
    const auto found = fresh_.find(handle);
    if (found == fresh_.end()) throw NetError("login", "sign in again");
    provider.secret = found->second.secret;
    return std::make_shared<oauth::Access>(provider, found->second.refreshToken, [this, handle](const std::string &next) {
        std::lock_guard lock(freshMutex_);
        if (const auto entry = fresh_.find(handle); entry != fresh_.end()) entry->second.refreshToken = next;
    });
}

std::string Engine::signIn(const oauth::Provider &provider, const std::string &hint) {
    ResetEvent(cancel_);
    const oauth::SignedIn who = oauth::signIn(stop_, cancel_, provider, hint, output_.browse);
    static std::atomic<int> counter = 0;
    const std::string handle = "signin-" + std::to_string(++counter);
    {
        std::lock_guard lock(freshMutex_);
        fresh_.clear(); // only the last one can still be saved
        fresh_[handle] = {provider.secret, who.refreshToken};
    }
    const Discovered servers = serversOf(provider.name, who.address);
    return R"({"handle":)" + text::json(handle) + R"(,"address":)" + text::json(who.address) + R"(,"name":)" + text::json(who.name) +
           R"(,"imap":)" + serverJson(servers.imap, servers.imapUser) + R"(,"smtp":)" + serverJson(servers.smtp, servers.smtpUser) + "}";
}

void Engine::planned(int64_t account) {
    emit(R"({"type":"planner/changed","account":)" + std::to_string(account) + "}");
    planner_->wakeUp();
}

AccountSync *Engine::syncOf(int64_t account) {
    const auto found = accounts_.find(account);
    return found == accounts_.end() ? nullptr : found->second.get();
}

std::string Engine::overview() {
    std::string accounts, folders, statuses, senders;
    const auto append = [](std::string &list, const std::string &item) { list += (list.empty() ? "" : ",") + item; };
    for (const AccountRow &account: store_.accounts()) {
        append(accounts, R"({"id":)" + std::to_string(account.id) + R"(,"config":)" + account.config + "}");
        const std::string own = foldersJson(store_.folders(account.id));
        if (own.size() > 2) append(folders, own.substr(1, own.size() - 2));
        if (AccountSync *sync = syncOf(account.id)) append(statuses, sync->status());
    }
    for (const std::string &sender: store_.imageSenders()) append(senders, text::json(sender));
    return R"({"accounts":[)" + accounts + R"(],"folders":[)" + folders + R"(],"statuses":[)" + statuses +
           R"(],"imageSenders":[)" + senders + R"(],"categories":)" + categoriesJson(store_.categories()) +
           R"(,"focusSenders":)" + sendersJson(store_.focusSenders()) + "}";
}

void Engine::sendMails() {
    int64_t date = INT64_MAX, id = INT64_MAX;
    for (;;) {
        const auto held = store_.hold();
        const std::vector<Mail> page = store_.page(date, id, kPage);
        if (page.empty()) break;
        emit(mailsEvent(page));
        date = page.back().date;
        id = page.back().id;
    }
    emit(R"({"type":"mails/loaded"})");
}

std::string Engine::failure(const NetError &error) { return ::failure(error); }

std::vector<std::pair<std::string, std::string>> Engine::contactAddresses(const std::string &card) {
    const ics::Contact contact = ics::contact(card);
    std::vector<std::pair<std::string, std::string>> result;
    for (const std::string &email: contact.emails) result.emplace_back(contact.name, email);
    return result;
}

std::string Engine::withPictures(int64_t mail, const std::string &html) { return withInlineImages(html, store_.attachments(mail), store_); }

void Engine::attach(int64_t draft, std::vector<File> files, Done done) {
    const auto finish = [this, done](bool ok, const std::string &json) { output_.onMainThread([=] { done(ok, json); }); };
    post(quick_, [=, this, files = std::move(files)] {
        guarded([&] {
            std::string list = "[]";
            for (const File &file: files) list = outbox_->addFile(draft, file.name, "", file.data);
            finish(true, list);
        }, [&](const NetError &error) { finish(false, failure(error)); });
    });
}

std::string Engine::readBody(int64_t id) {
    const std::optional<Mail> mail = store_.mail(id);
    const std::optional<Body> body = store_.body(id);
    if (!mail || !body) throw NetError("gone", "the mail no longer exists");
    const std::vector<Attachment> parts = store_.attachments(id);
    std::string files, secure;
    bool invitation = false;
    for (const Attachment &part: parts) {
        if (part.part.section == "1" && part.part.mime.ends_with("pkcs7-mime")) secure = "wrapped";
        if (part.part.section.find('.') == std::string::npos && part.part.mime.ends_with("pkcs7-signature")) secure = "signed";
    }
    for (const Attachment &part: parts) {
        if (!secure.empty() && (part.part.mime.ends_with("pkcs7-mime") || part.part.mime.ends_with("pkcs7-signature"))) continue;
        invitation = invitation || part.part.mime == "text/calendar" || part.part.mime == "application/ics";
        // An image the text does not show anywhere is an attachment after all.
        const bool shown = part.part.kind == "inline" && body->html.find("cid:" + part.part.contentId) != std::string::npos;
        if (shown || part.part.kind == "html" || part.part.kind == "text") continue;
        files += (files.empty() ? "" : ",") + (R"({"id":)" + std::to_string(part.id)) + R"(,"name":)" +
                 text::json(part.part.name.empty() ? "attachment" : part.part.name) + R"(,"size":)" +
                 std::to_string(part.part.encoding == "base64" ? part.part.size * 3 / 4 : part.part.size) + "}";
    }
    return R"({"html":)" + text::json(withInlineImages(body->html, parts, store_)) + R"(,"text":)" + text::json(body->text) +
           R"(,"misleadingLink":)" + text::json(mime::hasMisleadingLink(body->html)) + R"(,"invitation":)" + text::json(invitation) + R"(,"secure":)" + text::json(secure) + R"(,"attachments":[)" + files + "]}";
}

std::string Engine::openSecure(const Mail &mail, const std::string &raw) {
    const smime::Opened inside = smime::open(raw, mail.fromAddress, mail.date);
    std::map<std::string, std::string_view> sections;
    std::string html, plain, files;
    std::vector<std::pair<std::string, std::string>> pictures;
    if (opened_.size() > 100) opened_.clear();
    for (const Part &part: local::parts(inside.content, sections)) {
        const auto found = sections.find(part.section);
        if (found == sections.end()) continue;
        const std::string data = mime::decode(part.encoding, found->second);
        if (part.kind == "html" || part.kind == "text") {
            std::string &target = part.kind == "html" ? html : plain;
            if (!target.empty()) target += part.kind == "html" ? "<hr>" : "\n\n";
            target += mime::toUtf8(part.charset, data);
            continue;
        }
        if (part.kind == "inline" && !part.contentId.empty() && part.mime.starts_with("image/")) {
            pictures.emplace_back("cid:" + part.contentId, "data:" + part.mime + ";base64," + mime::toBase64(data));
        }
        const std::string name = part.name.empty() ? "attachment" : part.name;
        opened_[++lastOpened_] = {name, data};
        if (part.kind != "inline") {
            files += (files.empty() ? "" : ",") + (R"({"id":)" + std::to_string(lastOpened_)) + R"(,"name":)" + text::json(name) + R"(,"size":)" +
                     std::to_string(data.size()) + "}";
        }
    }
    for (const auto &[from, to]: pictures) {
        for (size_t at = 0; (at = html.find(from, at)) != std::string::npos; at += to.size()) html.replace(at, from.size(), to);
    }
    if (plain.empty()) plain = mime::htmlToText(html);
    std::string signer = "null";
    if (inside.signer) {
        signers_[mail.id] = inside.signer->status == "good" ? inside.signer->certificate : "";
        signer = R"({"status":)" + text::json(inside.signer->status) + R"(,"name":)" + text::json(inside.signer->name) + R"(,"address":)" +
                 text::json(inside.signer->address) + R"(,"issuer":)" + text::json(inside.signer->issuer) + R"(,"known":)" +
                 text::json(smime::canEncrypt(mail.fromAddress)) + "}";
    }
    return R"({"encrypted":)" + text::json(inside.encrypted) + R"(,"signer":)" + signer + R"(,"html":)" + text::json(html) + R"(,"text":)" + text::json(plain) +
           R"(,"misleadingLink":)" + text::json(mime::hasMisleadingLink(html)) + R"(,"attachments":[)" + files + "]}";
}

struct Engine::Import {
    explicit Import(const std::filesystem::path &path) : file(path), folders(file.folders()), title(text::narrow(path.stem().wstring())) {
        // Folders without any mail in or below them are left out.
        std::vector<bool> wanted(folders.size());
        for (size_t i = folders.size(); i-- > 0;) {
            if (!folders[i].items.empty()) wanted[i] = true;
            if (wanted[i] && folders[i].parent >= 0) wanted[size_t(folders[i].parent)] = true;
            total += folders[i].items.size();
        }
        for (size_t i = 0; i < folders.size(); ++i) if (wanted[i]) order.push_back(i);
        targets.resize(folders.size());
        paths.resize(folders.size());
    }

    pst::File file;
    std::vector<pst::Folder> folders;
    std::string title;
    int64_t account = 0;
    std::vector<size_t> order; // the folders to make, parents first
    std::vector<int64_t> targets; // on the server
    std::vector<std::string> paths;
    int64_t top = 0;
    size_t at = 0, item = 0; // where it is now
    size_t total = 0, done = 0, added = 0, skipped = 0, failed = 0;
};

bool Engine::query(const std::string &name, const std::string &payload, Done done) {
    const auto finish = [this, done](bool ok, const std::string &json) {
        output_.onMainThread([done, ok, json] { done(ok, json); });
    };
    using Handler = std::function<std::string(const JsonObject &)>;
    const auto answer = [&](Queue &queue, Handler handler) {
        post(queue, [=, handler = std::move(handler)] {
            guarded([&] {
                        const JsonObject request = payload.empty() || payload == "null" || payload == "undefined"
                                                       ? JsonObject()
                                                       : JsonObject::Parse(winrt::to_hstring(payload));
                        const std::string json = handler(request);
                        if (!json.empty()) finish(true, json); // empty: it answers later
                    },
                    [&](const NetError &error) { finish(false, failure(error)); });
        });
        return true;
    };
    if (Outbox::knows(name)) {
        return answer(quick_, [this, name, finish](const JsonObject &request) { return outbox_->answer(name, request, finish); });
    }
    if (Planner::knows(name)) {
        return answer(quick_, [this, name, finish](const JsonObject &request) { return planner_->answer(name, request, finish); });
    }
    if (receipts::knows(name)) {
        return answer(quick_, [this, name](const JsonObject &request) { return receipts::answer(store_, name, request); });
    }
    if (Organizer::knows(name)) {
        const bool web = Organizer::usesNetwork(name);
        return answer(web ? slow_ : quick_, [this, name](const JsonObject &request) { return organizer_->answer(name, request); });
    }
    const auto idOf = [](const JsonObject &request) { return int64_t(request.GetNamedNumber(L"id")); };

    if (name == "app/load") {
        return answer(quick_, [this](const JsonObject &) {
            post(quick_, [this] { sendMails(); });
            return overview();
        });
    }
    if (name == "account/discover") {
        return answer(slow_, [this](const JsonObject &request) {
            const Discovered found = discover(stop_, string(request, L"address"));
            return R"({"found":)" + text::json(found.found) + R"(,"provider":)" + text::json(found.provider) + R"(,"imap":)" +
                   serverJson(found.imap, found.imapUser) + R"(,"smtp":)" + serverJson(found.smtp, found.smtpUser) + "}";
        });
    }
    if (name == "account/dav") {
        return answer(web_, [this](const JsonObject &request) {
            const DavAddresses found = discoverDav(stop_, string(request, L"address"), string(request, L"host"));
            return R"({"caldav":)" + text::json(found.caldav) + R"(,"carddav":)" + text::json(found.carddav) + "}";
        });
    }
    if (name == "account/signin") {
        SetEvent(cancel_); // an earlier one the user walked away from
        return answer(web_, [this](const JsonObject &request) {
            const auto id = int64_t(request.GetNamedNumber(L"id", 0));
            oauth::Provider provider = *AccountConfig::parse(winrt::to_string(request.GetNamedObject(L"config").Stringify())).signIn;
            provider.secret = string(request, L"secret");
            if (provider.secret.empty() && id) provider.secret = store_.secret(id, "client");
            return signIn(provider, string(request, L"address"));
        });
    }
    if (name == "account/signin/cancel") {
        SetEvent(cancel_);
        finish(true, "{}");
        return true;
    }
    if (name == "account/test") {
        return answer(slow_, [this](const JsonObject &request) {
            const AccountConfig config = AccountConfig::parse(winrt::to_string(request.GetNamedObject(L"config").Stringify()));
            std::string password = string(request, L"password"), outgoing = string(request, L"smtpPassword");
            const auto id = int64_t(request.GetNamedNumber(L"id", 0));
            if (password.empty() && id) password = store_.secret(id, "imap");
            if (outgoing.empty() && id) outgoing = store_.secret(id, "smtp");
            if (outgoing.empty()) outgoing = password;
            const std::shared_ptr<oauth::Access> access = accessFor(config, id, string(request, L"signIn"));
            const std::string imap = attempt([&] {
                std::unique_ptr<Imap> connection;
                if (config.pop) connection = std::make_unique<Pop3>(stop_, nullptr, 0, 0);
                else connection = std::make_unique<Imap>(stop_);
                connection->connect(config.imap, config.imapUser, access ? access->token(stop_, "mail") : password, access != nullptr);
                connection->logout();
            });
            const std::string smtp = attempt([&] {
                testSmtp(stop_, config.smtp, {config.smtpUser, access ? access->token(stop_, "mail") : outgoing, access != nullptr});
            });
            const bool own = !access && !(config.caldav + config.carddav).empty() && !config.parts.empty();
            const std::string dav = !own ? R"({"ok":true})" : attempt([&] {
                std::string secret = string(request, L"davPassword");
                if (secret.empty() && id) secret = store_.secret(id, "dav");
                Dav source(stop_, {config.caldav, config.carddav, config.davUser.empty() ? config.imapUser : config.davUser,
                                   secret.empty() ? password : secret, config.davCertificate});
                if (!config.caldav.empty()) source.collections("calendar");
                if (!config.carddav.empty()) source.collections("contacts");
            });
            return R"({"imap":)" + imap + R"(,"smtp":)" + smtp + R"(,"dav":)" + dav + "}";
        });
    }
    if (name == "account/save") {
        return answer(quick_, [this](const JsonObject &request) {
            const std::string config = winrt::to_string(request.GetNamedObject(L"config").Stringify());
            AccountConfig::parse(config); // refuses nonsense before anything is stored
            auto id = int64_t(request.GetNamedNumber(L"id", 0));
            if (id) store_.setConfig(id, config);
            else id = store_.addAccount(config);
            const std::string password = string(request, L"password"), outgoing = string(request, L"smtpPassword");
            if (!password.empty()) store_.setSecret(id, "imap", password);
            if (!outgoing.empty()) store_.setSecret(id, "smtp", outgoing);
            if (const std::string dav = string(request, L"davPassword"); !dav.empty()) store_.setSecret(id, "dav", dav);
            if (const std::string handle = string(request, L"signIn"); !handle.empty()) {
                std::lock_guard lock(freshMutex_);
                if (const auto found = fresh_.find(handle); found != fresh_.end()) {
                    store_.setSecret(id, "refresh", found->second.refreshToken);
                    store_.setSecret(id, "client", found->second.secret);
                    fresh_.erase(found);
                }
            }
            start({id, config});
            return R"({"id":)" + std::to_string(id) + "}";
        });
    }
    if (name == "account/remove") {
        return answer(quick_, [this, idOf](const JsonObject &request) {
            planners_.erase(idOf(request));
            accounts_.erase(idOf(request));
            store_.removeAccount(idOf(request));
            return std::string("{}");
        });
    }
    if (name == "sync/now") {
        return answer(quick_, [this](const JsonObject &) {
            for (const auto &[id, sync]: accounts_) sync->syncSoon();
            for (const auto &[id, planner]: planners_) planner->syncSoon();
            planner_->refreshLinks();
            return std::string("{}");
        });
    }
    if (name == "mails/change") {
        return answer(quick_, [this](const JsonObject &request) {
            organizer_->wakeUp();
            for (const int64_t account: store_.change(changesOf(request))) {
                if (AccountSync *sync = syncOf(account)) sync->sendSoon();
            }
            return std::string("{}");
        });
    }
    if (name == "mails/delete") {
        return answer(quick_, [this](const JsonObject &request) {
            std::vector<int64_t> ids, removed;
            for (const auto &id: request.GetNamedArray(L"ids")) ids.push_back(int64_t(id.GetNumber()));
            const auto held = store_.hold();
            const std::vector<int64_t> accounts = store_.markDeleted(ids);
            for (const int64_t id: ids) {
                const std::optional<Mail> mail = store_.mail(id);
                if (!mail || mail->deleted) removed.push_back(id);
            }
            emit(removedEvent(removed));
            for (const int64_t account: accounts) if (AccountSync *sync = syncOf(account)) sync->sendSoon();
            return std::string("{}");
        });
    }
    if (name == "mails/transfer") {
        return answer(quick_, [=, this](const JsonObject &request) -> std::string {
            auto ids = std::make_shared<std::vector<int64_t>>();
            for (const auto &id: request.GetNamedArray(L"ids")) ids->push_back(int64_t(id.GetNumber()));
            const int64_t folder = std::atoll(string(request, L"folder").c_str());
            for (const AccountRow &row: store_.accounts()) {
                for (const MailFolder &entry: store_.folders(row.id)) {
                    if (entry.id != folder) continue;
                    transfer(ids, 0, entry, finish);
                    return {};
                }
            }
            throw NetError("gone", "the folder no longer exists");
        });
    }
    if (name == "import/file") { // the host calls this one, with a file that the user chose
        return answer(slow_, [=, this](const JsonObject &request) -> std::string {
            if (importing_.exchange(true)) throw NetError("busy", "an import is running");
            stopImport_ = false;
            try {
                auto job = std::make_shared<Import>(text::wide(string(request, L"path")));
                job->account = int64_t(request.GetNamedNumber(L"account"));
                post(quick_, [=, this] { import(job); });
            } catch (const pst::Error &error) {
                importing_ = false;
                throw NetError(std::string("pst.") + error.what(), "");
            } catch (...) {
                importing_ = false;
                throw;
            }
            return "{}";
        });
    }
    if (name == "import/stop") {
        stopImport_ = true;
        finish(true, "{}");
        return true;
    }
    if (name == "mail/unsubscribe") {
        return answer(slow_, [=, this](const JsonObject &request) -> std::string {
            unsubscribe(int64_t(request.GetNamedNumber(L"id")));
            return "{}";
        });
    }
    if (name == "account/server" || name == "folder/subscribe") {
        return answer(quick_, [=, this](const JsonObject &request) -> std::string {
            const auto account = int64_t(request.GetNamedNumber(L"account"));
            AccountSync *sync = syncOf(account);
            if (!sync) throw NetError("offline", "the account is not running");
            const int64_t id = std::atoll(string(request, L"id").c_str());
            const bool on = request.GetNamedBoolean(L"on", false);
            sync->urgent([=, this](Imap &imap) {
                const std::vector<MailFolder> folders = store_.folders(account);
                if (name == "folder/subscribe") {
                    for (const MailFolder &folder: folders) if (folder.id == id) imap.subscribe(folder.path, on);
                    return finish(true, "{}");
                }
                const Imap::Quota quota = imap.quota();
                const std::set<std::string> known = imap.subscribed();
                std::string ids;
                for (const MailFolder &folder: folders) {
                    if (known.contains(folder.path)) ids += (ids.empty() ? "\"" : ",\"") + std::to_string(folder.id) + "\"";
                }
                finish(true, R"({"used":)" + std::to_string(quota.used) + R"(,"limit":)" + std::to_string(quota.limit) + R"(,"subscribed":[)" + ids + "]}");
            }, [finish](const NetError &error) { finish(false, failure(error)); });
            return {};
        });
    }
    if (name == "mails/copy") {
        return answer(quick_, [=, this](const JsonObject &request) -> std::string {
            std::vector<int64_t> ids;
            for (const auto &id: request.GetNamedArray(L"ids")) ids.push_back(int64_t(id.GetNumber()));
            const int64_t folder = std::atoll(string(request, L"folder").c_str());
            AccountSync *sync = syncOf(int64_t(request.GetNamedNumber(L"account")));
            if (!sync) throw NetError("offline", "the account is not running");
            sync->urgent([=](Imap &imap) {
                sync->copyMails(imap, ids, folder);
                finish(true, "{}");
            }, [finish](const NetError &error) { finish(false, failure(error)); });
            return {};
        });
    }
    if (name == "mail/secure") {
        return answer(quick_, [=, this](const JsonObject &request) -> std::string {
            const std::optional<Mail> mail = store_.mail(int64_t(request.GetNamedNumber(L"id")));
            AccountSync *sync = mail ? syncOf(mail->account) : nullptr;
            if (!sync) throw NetError("offline", "the account is not running");
            const auto failed = [finish](const NetError &error) { finish(false, failure(error)); };
            sync->urgent([=, this](Imap &imap) {
                const auto raw = std::make_shared<std::string>(sync->fetchRaw(imap, mail->id));
                post(quick_, [=, this] { guarded([&] { finish(true, openSecure(*mail, *raw)); }, failed); });
            }, failed);
            return {};
        });
    }
    if (name == "secure/status") {
        return answer(quick_, [](const JsonObject &request) {
            const std::string from = string(request, L"from");
            std::string missing;
            std::vector<std::string> wanted{from};
            for (const auto &one: request.GetNamedArray(L"addresses")) wanted.push_back(winrt::to_string(one.GetString()));
            for (const std::string &address: wanted) {
                if (!smime::canEncrypt(address)) missing += (missing.empty() ? "" : ",") + text::json(address);
            }
            return R"({"sign":)" + text::json(smime::canSign(from)) + R"(,"missing":[)" + missing + "]}";
        });
    }
    if (name == "secure/check") {
        return answer(quick_, [=, this](const JsonObject &request) -> std::string {
            const auto found = signers_.find(int64_t(request.GetNamedNumber(L"id")));
            if (found == signers_.end() || found->second.empty()) throw NetError("gone", "there is no certificate to check");
            post(slow_, [=, certificate = found->second] { finish(true, R"({"state":")" + smime::revocation(certificate) + R"("})"); });
            return "";
        });
    }
    if (name == "secure/keep") {
        return answer(quick_, [this](const JsonObject &request) -> std::string {
            const auto found = signers_.find(int64_t(request.GetNamedNumber(L"id")));
            if (found == signers_.end() || found->second.empty()) throw NetError("gone", "there is no certificate to trust");
            smime::keep(found->second);
            return "{}";
        });
    }
    if (name == "mails/searchGmail" || name == "mails/searchServer") {
        return answer(quick_, [=, this](const JsonObject &request) -> std::string {
            const std::string terms = string(request, L"text");
            const int64_t only = std::atoll(string(request, L"folder").c_str());
            AccountSync *sync = syncOf(int64_t(request.GetNamedNumber(L"account")));
            if (!sync) throw NetError("offline", "the account is not running");
            sync->urgent([=](Imap &imap) { finish(true, numbersJson(sync->searchServer(imap, terms, name == "mails/searchGmail", only))); },
                         [finish](const NetError &error) { finish(false, failure(error)); });
            return {};
        });
    }
    if (name == "folder/create" || name == "folder/rename" || name == "folder/delete") {
        return answer(quick_, [=, this](const JsonObject &request) -> std::string {
            // The UI knows folders by text, as it has some of its own besides these.
            const int64_t id = std::atoll(string(request, L"id").c_str()), parent = std::atoll(string(request, L"parent").c_str());
            const std::string title = string(request, L"name");
            AccountSync *sync = syncOf(int64_t(request.GetNamedNumber(L"account")));
            if (!sync) throw NetError("offline", "the account is not running");
            const auto failed = [finish](const NetError &error) { finish(false, failure(error)); };
            sync->urgent([=](Imap &imap) {
                int64_t result = id;
                if (name == "folder/create") result = sync->createFolder(imap, parent, title);
                else if (name == "folder/rename") sync->renameFolder(imap, id, parent, title);
                else sync->deleteFolder(imap, id);
                finish(true, R"({"id":")" + std::to_string(result) + "\"}");
            }, failed);
            return {};
        });
    }
    if (name == "category/save" || name == "category/remove") {
        return answer(quick_, [=, this](const JsonObject &request) {
            const auto id = int64_t(request.GetNamedNumber(L"id", 0));
            if (name == "category/remove") {
                store_.removeCategory(id);
            } else {
                const std::string title = text::trim(text::clean(string(request, L"name")));
                if (title.empty()) throw NetError("name", "a category needs a name");
                store_.saveCategory(id, title, string(request, L"color"));
            }
            return categoriesJson(store_.categories());
        });
    }
    if (name == "focus/set") {
        return answer(quick_, [this](const JsonObject &request) {
            store_.setFocus(string(request, L"address"), request.GetNamedBoolean(L"focused"));
            return std::string("{}");
        });
    }
    if (name == "mails/search") {
        return answer(quick_, [this](const JsonObject &request) {
            return numbersJson(store_.search(string(request, L"text"), kMaxFound));
        });
    }
    if (name == "images/allow") {
        return answer(quick_, [this](const JsonObject &request) {
            store_.allowImages(string(request, L"address"));
            return std::string("{}");
        });
    }
    if (name == "mail/body") {
        return answer(quick_, [this, finish, idOf](const JsonObject &request) -> std::string {
            const int64_t id = idOf(request);
            const std::optional<Mail> mail = store_.mail(id);
            if (!mail) throw NetError("gone", "the mail no longer exists");
            if (mail->hasBody) return readBody(id);
            AccountSync *sync = syncOf(mail->account);
            if (!sync) throw NetError("offline", "the account is not running");
            const auto failed = [finish](const NetError &error) { finish(false, failure(error)); };
            sync->urgent([=, this](Imap &imap) {
                sync->fetchBody(imap, id);
                finish(true, readBody(id));
            }, failed);
            return {};
        });
    }
    return false;
}

void Engine::raw(int64_t id, FileDone done) {
    const auto finish = [this, done](bool ok, const std::string &code, File file) {
        output_.onMainThread([=] { done(ok, code, file); });
    };
    const auto failed = [finish](const NetError &error) { finish(false, error.code, {}); };
    post(quick_, [=, this] {
        guarded([&] {
            const std::optional<Mail> mail = store_.mail(id);
            AccountSync *sync = mail ? syncOf(mail->account) : nullptr;
            if (!sync) throw NetError("offline", "the account is not running");
            sync->urgent([=](Imap &imap) { finish(true, "", {"mail.eml", sync->fetchRaw(imap, id)}); }, failed);
        }, failed);
    });
}

void Engine::transfer(std::shared_ptr<std::vector<int64_t>> ids, size_t at, const MailFolder &target, Done finish) {
    const auto failed = [finish](const NetError &error) { finish(false, failure(error)); };
    guarded([&] {
        if (at == ids->size()) {
            if (AccountSync *sync = syncOf(target.account)) sync->syncSoon();
            return finish(true, "{}");
        }
        const std::optional<Mail> mail = store_.mail((*ids)[at]);
        if (!mail) throw NetError("gone", "the mail no longer exists");
        AccountSync *from = syncOf(mail->account), *to = syncOf(target.account);
        if (!from || !to) throw NetError("offline", "the account is not running");
        from->urgent([=, this](Imap &source) {
            auto data = std::make_shared<std::string>(from->fetchRaw(source, mail->id));
            to->urgent([=, this](Imap &imap) {
                std::string flags = mail->unread ? "" : "\\Seen";
                if (mail->flagged) flags += flags.empty() ? "\\Flagged" : " \\Flagged";
                imap.append(target.path, flags, *data, mail->date);
                post(quick_, [=, this] { transfer(ids, at + 1, target, finish); });
            }, failed);
        }, failed);
    }, failed);
}

void Engine::imported(const std::shared_ptr<Import> &job, const std::string &problem) {
    importing_ = false;
    emit(R"({"type":"import/done","added":)" + std::to_string(job->added) + R"(,"skipped":)" + std::to_string(job->skipped) +
         R"(,"failed":)" + std::to_string(job->failed) + R"(,"stopped":)" + text::json(stopImport_.load()) + R"(,"problem":)" + text::json(problem) + "}");
    post(quick_, [this, account = job->account] {
        if (AccountSync *sync = syncOf(account)) sync->syncSoon();
    });
}

void Engine::import(std::shared_ptr<Import> job) {
    AccountSync *sync = syncOf(job->account);
    if (!sync) return imported(job, "offline");
    sync->urgent([=, this](Imap &imap) {
        // A name that the server does not take, or that is there already, gets a small change.
        const auto create = [&](int64_t parent, std::string name) {
            for (char &c: name) if (static_cast<unsigned char>(c) < 0x20 || strchr("/%*\\.", c)) c = '-';
            name = text::trim(name);
            if (text::wide(name).size() > 100) name = text::trim(text::clean(text::narrow(text::wide(name).substr(0, 100))));
            if (name.empty()) name = "-";
            for (int round = 1;; ++round) {
                try {
                    return sync->createFolder(imap, parent, round == 1 ? name : name + " " + std::to_string(round));
                } catch (const NetError &error) {
                    if (error.code != "exists" || round == 50) throw;
                }
            }
        };
        if (job->top == 0 && !job->order.empty() && !stopImport_) job->top = create(0, "Import " + job->title);
        for (int count = 0; count < 5 && job->at < job->order.size() && !stopImport_;) {
            const size_t index = job->order[job->at];
            const pst::Folder &folder = job->folders[index];
            if (job->targets[index] == 0) {
                const int64_t parent = folder.parent < 0 ? job->top : job->targets[size_t(folder.parent)];
                job->targets[index] = create(parent, folder.name);
                for (const MailFolder &made: store_.folders(job->account)) if (made.id == job->targets[index]) job->paths[index] = made.path;
                if (job->paths[index].empty()) throw NetError("server", "the folder was not made");
                ++count;
            }
            if (job->item == folder.items.size()) {
                ++job->at;
                job->item = 0;
                continue;
            }
            const uint32_t item = folder.items[job->item++];
            ++job->done;
            ++count;
            std::optional<pst::Message> mail;
            try {
                mail = job->file.message(item);
                if (!mail) {
                    ++job->skipped;
                    continue;
                }
            } catch (const std::exception &) { // one damaged mail does not stop the others
                ++job->failed;
                continue;
            }
            try {
                std::string flags = mail->unread ? "" : "\\Seen";
                if (mail->flagged) flags += flags.empty() ? "\\Flagged" : " \\Flagged";
                imap.append(job->paths[index], flags, mail->source, mail->date);
                ++job->added;
            } catch (const NetError &error) {
                if (error.code != "server") throw;
                ++job->failed;
            }
        }
        if (stopImport_ || job->at == job->order.size()) return imported(job, "");
        emit(R"({"type":"import/progress","done":)" + std::to_string(job->done) + R"(,"total":)" + std::to_string(job->total) + "}");
        post(quick_, [=, this] { import(job); });
    }, [=, this](const NetError &error) { imported(job, error.code); });
}

void Engine::unsubscribe(int64_t id) {
    const std::optional<Mail> mail = store_.mail(id);
    if (!mail) throw NetError("gone", "the mail no longer exists");
    const auto headers = mime::headers(store_.header(id));
    const auto links = headers.find("list-unsubscribe");
    if (links == headers.end() || !headers.contains("list-unsubscribe-post")) throw NetError("server", "no one-click address");
    AccountConfig config;
    for (const AccountRow &row: store_.accounts()) if (row.id == mail->account) config = AccountConfig::parse(row.config);
    const bool local = config.imap.host == "localhost" || config.imap.host == "127.0.0.1"; // a server on this computer, as in the tests
    for (size_t at = 0; (at = links->second.find('<', at)) != std::string::npos; ++at) {
        const std::string link = links->second.substr(at + 1, links->second.find('>', at) - at - 1);
        if (!text::startsWithNoCase(link, "https:") && !(local && text::startsWithNoCase(link, "http:"))) continue;
        const HttpReply reply = Http(stop_).send("POST", Url::parse(link), {{"Content-Type", "application/x-www-form-urlencoded"}},
                                                 "List-Unsubscribe=One-Click");
        if (reply.status < 200 || reply.status > 299) throw NetError("server", "HTTP " + std::to_string(reply.status));
        return;
    }
    throw NetError("server", "no one-click address");
}

void Engine::file(int64_t id, FileDone done) {
    const auto finish = [this, done](bool ok, const std::string &code, File file) {
        output_.onMainThread([=] { done(ok, code, file); });
    };
    const auto failed = [finish](const NetError &error) { finish(false, error.code, {}); };
    post(quick_, [=, this] {
        guarded([&] {
            if (const auto found = opened_.find(id); found != opened_.end()) return finish(true, "", found->second);
            const std::optional<Attachment> attachment = store_.attachment(id);
            if (!attachment) throw NetError("gone", "the attachment no longer exists");
            const std::string name = attachment->part.name.empty() ? "attachment" : attachment->part.name;
            if (attachment->stored) return finish(true, "", {name, store_.attachmentData(id)});
            const std::optional<Mail> mail = store_.mail(attachment->mail);
            AccountSync *sync = mail ? syncOf(mail->account) : nullptr;
            if (!sync) throw NetError("offline", "the account is not running");
            sync->urgent([=, this](Imap &imap) {
                std::string data = sync->fetchPart(imap, *attachment);
                if (data.size() <= kMaxCached) store_.setAttachmentData(id, data);
                finish(true, "", {name, std::move(data)});
            }, failed);
        }, failed);
    });
}
