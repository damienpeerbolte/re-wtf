#include "account_sync.h"

#include "engine.h"
#include "organizer.h"
#include "pop3.h"
#include "mail_json.h"
#include "mime.h"
#include "text.h"

#include <sstream>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>

#include <algorithm>
#include <chrono>

namespace {
    using winrt::Windows::Data::Json::JsonObject;

    constexpr size_t kBatch = 400;
    constexpr size_t kMoveBatch = 200;
    constexpr int64_t kMaxInline = 10 << 20;
    constexpr int64_t kDay = 86'400'000;
    constexpr DWORD kIdleTime = 9 * 60'000; // servers may hang up after half an hour, routers sooner

    constexpr const char *kHeaderFields =
        "(UID FLAGS INTERNALDATE BODYSTRUCTURE BODY.PEEK[HEADER.FIELDS "
        "(FROM TO CC SUBJECT MESSAGE-ID REPLY-TO LIST-ID AUTHENTICATION-RESULTS "
        "IN-REPLY-TO REFERENCES LIST-UNSUBSCRIBE PRECEDENCE AUTO-SUBMITTED)])";
    constexpr const char *kConversationFields =
        "(UID BODY.PEEK[HEADER.FIELDS (FROM IN-REPLY-TO REFERENCES LIST-ID LIST-UNSUBSCRIBE PRECEDENCE AUTO-SUBMITTED)])";
    constexpr size_t kMaxReferences = 30;
    constexpr size_t kMaxFolderName = 100;

    int64_t now() {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
    }

    std::string imapDate(int64_t ms) {
        const std::chrono::year_month_day date{
            std::chrono::floor<std::chrono::days>(std::chrono::sys_time<std::chrono::milliseconds>(std::chrono::milliseconds(ms)))};
        static constexpr const char *months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
        return std::to_string(unsigned(date.day())) + "-" + months[unsigned(date.month()) - 1] + "-" +
               std::to_string(int(date.year()));
    }

    // "news.shop.nl" to "shop.nl". Good enough to compare two senders.
    std::string site(const std::string &address) {
        const std::string host = text::lower(address.substr(address.find('@') + 1));
        const size_t last = host.rfind('.');
        if (last == std::string::npos || last == 0) return host;
        const size_t before = host.rfind('.', last - 1);
        return before == std::string::npos ? host : host.substr(before + 1);
    }

    using Headers = std::map<std::string, std::string>;

    std::string headerOf(const Headers &headers, const char *name) {
        const auto found = headers.find(name);
        return found == headers.end() ? std::string() : found->second;
    }

    // The ids of the mails this one answers: the first and the most recent ones.
    std::string referencesOf(const Headers &headers) {
        std::vector<std::string> ids;
        const std::string all = headerOf(headers, "references") + " " + headerOf(headers, "in-reply-to");
        for (size_t at = 0; (at = all.find('<', at)) != std::string::npos;) {
            const size_t end = all.find('>', at);
            if (end == std::string::npos) break;
            std::string id;
            for (const char c: all.substr(at, end - at + 1)) if (static_cast<unsigned char>(c) > ' ') id += c;
            if (id.size() > 2 && std::ranges::find(ids, id) == ids.end()) ids.push_back(id);
            at = end;
        }
        if (ids.size() > kMaxReferences) ids.erase(ids.begin() + 1, ids.end() - ptrdiff_t(kMaxReferences - 1));
        std::string result;
        for (const std::string &id: ids) result += (result.empty() ? "" : " ") + id;
        return text::clean(result);
    }

    // Newsletters, lists and mail from machines.
    bool isBulk(const Headers &headers, const std::string &from) {
        if (!headerOf(headers, "list-unsubscribe").empty() || !headerOf(headers, "list-id").empty()) return true;
        const std::string precedence = text::lower(text::trim(headerOf(headers, "precedence")));
        if (precedence == "bulk" || precedence == "list" || precedence == "junk") return true;
        const std::string automatic = text::lower(text::trim(headerOf(headers, "auto-submitted")));
        if (!automatic.empty() && !automatic.starts_with("no")) return true;
        std::string name;
        for (const char c: text::lower(from.substr(0, from.find('@')))) if (c != '-' && c != '_' && c != '.') name += c;
        return name.starts_with("noreply") || name.starts_with("donotreply") || name.ends_with("noreply");
    }

    // Problems with the request itself; the connection is still fine.
    bool harmless(const std::string &code) {
        for (const char *one: {"server", "gone", "name", "exists", "system", "notrash", "nofolder"}) if (code == one) return true;
        return false;
    }

    std::vector<std::string> words(const std::string &list) {
        std::vector<std::string> result;
        std::istringstream in(list);
        for (std::string word; in >> word;) result.push_back(word);
        return result;
    }

    // What looks wrong about the sender.
    std::string signalsOf(const std::map<std::string, std::string> &headers, const mime::Address &from) {
        const auto value = [&](const char *name) {
            const auto found = headers.find(name);
            return found == headers.end() ? std::string() : found->second;
        };
        std::string signals;
        const std::string checks = text::lower(value("authentication-results"));
        const auto says = [&](const char *what) { return checks.find(what) != std::string::npos; };
        if (says("dmarc=fail") || (!says("dmarc=") && says("spf=fail") && !says("dkim=pass"))) signals += "auth ";

        const size_t at = from.name.find('@');
        if (at != std::string::npos && at > 0 && from.name.find('.', at) != std::string::npos) {
            const size_t start = from.name.find_last_of(" \"'<(", at) + 1;
            const std::string claimed = from.name.substr(start, from.name.find_first_of(" \"'>)", at) - start);
            if (site(claimed) != site(from.address)) signals += "name ";
        }
        const auto replies = mime::addresses(value("reply-to"));
        if (!replies.empty() && value("list-id").empty() && site(replies[0].address) != site(from.address)) signals += "reply ";
        return text::trim(signals);
    }

    Server server(const JsonObject &json) {
        const std::string security = winrt::to_string(json.GetNamedString(L"security", L"tls"));
        return {text::trim(winrt::to_string(json.GetNamedString(L"host", L""))), int(json.GetNamedNumber(L"port", 0)),
                security == "none" ? Security::None : security == "starttls" ? Security::StartTls : Security::Tls,
                winrt::to_string(json.GetNamedString(L"certificate", L""))};
    }
}

AccountConfig AccountConfig::parse(const std::string &text) {
    const JsonObject json = JsonObject::Parse(winrt::to_hstring(text));
    const auto string = [](const JsonObject &from, const wchar_t *name) {
        return winrt::to_string(from.GetNamedString(name, L""));
    };
    AccountConfig config;
    config.address = string(json, L"address");
    config.name = string(json, L"name");
    const JsonObject imap = json.GetNamedObject(L"imap"), smtp = json.GetNamedObject(L"smtp");
    config.imap = server(imap);
    config.smtp = server(smtp);
    config.imapUser = string(imap, L"user");
    config.smtpUser = string(smtp, L"user");
    config.pop = string(imap, L"protocol") == "pop3";
    config.sievePort = int(imap.GetNamedNumber(L"sievePort", 0));
    config.leaveDays = int(imap.GetNamedNumber(L"leaveDays", 0));
    config.days = int(json.GetNamedNumber(L"days", 0));
    config.offlineDays = int(json.GetNamedNumber(L"offlineDays", 30));
    config.pollMinutes = int(json.GetNamedNumber(L"pollMinutes", 0));
    config.paused = json.GetNamedBoolean(L"paused", false);
    if (json.HasKey(L"parts")) {
        for (const auto &part: json.GetNamedArray(L"parts")) config.parts.push_back(winrt::to_string(part.GetString()));
    }
    config.caldav = text::trim(string(json, L"caldav"));
    config.carddav = text::trim(string(json, L"carddav"));
    config.davUser = string(json, L"davUser");
    config.davCertificate = string(json, L"davCertificate");
    if (json.HasKey(L"signIn")) {
        const JsonObject signIn = json.GetNamedObject(L"signIn");
        config.signIn = oauth::Provider{string(signIn, L"provider"), text::trim(string(signIn, L"client")), {}, string(signIn, L"test"), config.parts};
    }
    return config;
}

AccountSync::AccountSync(Engine &engine, int64_t id, AccountConfig config, std::shared_ptr<oauth::Access> access)
    : engine_(engine), id_(id), config_(std::move(config)), access_(std::move(access)), stop_(CreateEventW(nullptr, TRUE, FALSE, nullptr)),
      wake_(CreateEventW(nullptr, FALSE, FALSE, nullptr)) {
    setStatus(config_.paused ? "paused" : "connecting");
    if (!config_.paused) thread_ = std::thread([this] { run(); });
}

AccountSync::~AccountSync() {
    SetEvent(stop_);
    if (thread_.joinable()) thread_.join();
    failUrgent(NetError("offline", "the account was closed"));
    CloseHandle(stop_);
    CloseHandle(wake_);
}

void AccountSync::urgent(std::function<void(Imap &)> work, std::function<void(const NetError &)> failed) {
    if (config_.paused) return failed(NetError("paused", "the account is paused"));
    {
        std::lock_guard lock(mutex_);
        urgent_.push_back({std::move(work), std::move(failed)});
    }
    SetEvent(wake_);
}

void AccountSync::sendSoon() {
    {
        std::lock_guard lock(mutex_);
        sendAsked_ = true;
    }
    SetEvent(wake_);
}

void AccountSync::syncSoon() {
    {
        std::lock_guard lock(mutex_);
        syncAsked_ = true;
    }
    SetEvent(wake_);
}

std::string AccountSync::status() {
    std::lock_guard lock(mutex_);
    return status_;
}

void AccountSync::setStatus(const std::string &state, const std::string &extra) {
    const std::string json = R"({"type":"account/status","id":)" + std::to_string(id_) + R"(,"state":)" +
                             text::json(state) + extra + "}";
    {
        std::lock_guard lock(mutex_);
        status_ = json;
    }
    engine_.emit(json);
}

void AccountSync::failUrgent(const NetError &error) {
    std::deque<Urgent> waiting;
    {
        std::lock_guard lock(mutex_);
        waiting.swap(urgent_);
    }
    for (const Urgent &item: waiting) item.failed(error);
}

void AccountSync::run() {
    static constexpr DWORD kRetry[] = {5'000, 15'000, 60'000, 300'000};
    winrt::init_apartment(winrt::apartment_type::multi_threaded);
    for (bool running = true; running;) {
        DWORD pause = 0;
        std::optional<NetError> blocked;
        try {
            session();
        } catch (const Stopped &) {
            break;
        } catch (const NetError &error) {
            // A wrong password does not get better by itself, and trying again may lock the account.
            const bool final = error.code == "login" || error.code == "certificate" || error.code == "insecure";
            if (final) blocked = error;
            else pause = kRetry[std::min(attempts_++, 3)];
            setStatus(final ? "error" : "offline", errorFields(error));
            failUrgent(error);
        } catch (const std::exception &error) {
            pause = kRetry[std::min(attempts_++, 3)];
            const NetError wrapped("failed", error.what());
            setStatus("error", errorFields(wrapped));
            failUrgent(wrapped);
        } catch (const winrt::hresult_error &error) {
            pause = kRetry[std::min(attempts_++, 3)];
            const NetError wrapped("failed", describe(DWORD(error.code().value)));
            setStatus("error", errorFields(wrapped));
            failUrgent(wrapped);
        }
        opened_ = 0;
        const HANDLE handles[] = {stop_, wake_};
        const auto waited = [&](DWORD milliseconds) { return WaitForMultipleObjects(2, handles, FALSE, milliseconds) != WAIT_OBJECT_0; };
        if (blocked) {
            // Only when the user asks for it: opening a mail must not try a wrong password again.
            const auto asked = [&] {
                std::lock_guard lock(mutex_);
                return syncAsked_;
            };
            {
                std::lock_guard lock(mutex_);
                syncAsked_ = false;
            }
            while (running && !asked()) {
                running = waited(INFINITE);
                if (running && !asked()) failUrgent(*blocked);
            }
        } else {
            running = waited(pause);
        }
        std::lock_guard lock(mutex_);
        syncAsked_ = true;
    }
    winrt::uninit_apartment();
}

void AccountSync::connect(Imap &imap) {
    if (access_) return imap.connect(config_.imap, config_.imapUser, access_->token(stop_, "mail"), true);
    std::string password = engine_.store_.secret(id_, "imap");
    imap.connect(config_.imap, config_.imapUser, password);
    SecureZeroMemory(password.data(), password.size());
}

void AccountSync::session() {
    if (attempts_ == 0) setStatus("connecting");
    std::unique_ptr<Imap> connection;
    if (config_.pop) connection = std::make_unique<Pop3>(stop_, &engine_.store_, id_, config_.leaveDays);
    else connection = std::make_unique<Imap>(stop_);
    try {
        connect(*connection);
    } catch (const NetError &error) {
        if (!access_ || error.code != "login") throw;
        // The token may have been withdrawn early; a new one tells whether the sign-in itself still counts.
        access_->forget(access_->token(stop_, "mail"));
        connection = std::make_unique<Imap>(stop_);
        connect(*connection);
    }
    Imap &imap = *connection;
    attempts_ = 0;
    ULONGLONG lastFull = 0;
    const DWORD interval = config_.pollMinutes > 0 ? DWORD(config_.pollMinutes) * 60'000 : kIdleTime;
    for (;;) {
        serveUrgent(imap);
        bool full = false;
        {
            std::lock_guard lock(mutex_);
            full = std::exchange(syncAsked_, false);
        }
        if (full || GetTickCount64() - lastFull >= interval) {
            syncFolders(imap);
            lastFull = GetTickCount64();
            setStatus("ready", R"(,"at":)" + std::to_string(now()));
            downloadBodies(imap);
            continue; // something may have come in meanwhile
        }
        const std::vector<MailFolder> folders = engine_.store_.folders(id_);
        if (!stale_.empty()) {
            for (const MailFolder &folder: folders) if (stale_.erase(folder.id)) syncFolder(imap, folder);
            stale_.clear();
            sendChanges(imap);
            continue;
        }
        const auto inbox = std::ranges::find(folders, std::string("inbox"), &MailFolder::role);
        if (inbox == folders.end()) throw NetError("protocol", "the server has no inbox");
        // Mail that arrived while other folders were open is not announced again.
        const Imap::Selected &inboxNow = open(imap, inbox->id, true);
        const bool missed = inboxNow.exists != inboxExists_ || inboxNow.uidNext != inboxNext_ ||
                            inboxNow.modSeq != inboxModSeq_;
        {
            std::lock_guard lock(mutex_);
            if (!urgent_.empty() || sendAsked_ || syncAsked_) continue;
        }
        if (config_.pollMinutes > 0) {
            const HANDLE handles[] = {stop_, wake_};
            const DWORD result = WaitForMultipleObjects(2, handles, FALSE, std::min(interval, kIdleTime));
            if (result == WAIT_OBJECT_0) throw Stopped{};
            if (result == WAIT_TIMEOUT) imap.noop();
        } else if (missed || imap.idle(wake_, interval)) {
            syncFolder(imap, *inbox);
            setStatus("ready", R"(,"at":)" + std::to_string(now()));
            downloadBodies(imap);
        }
    }
}

const Imap::Selected &AccountSync::open(Imap &imap, int64_t folder, bool again) {
    if (opened_ == folder && !again) return selected_;
    for (const MailFolder &entry: engine_.store_.folders(id_)) {
        if (entry.id != folder) continue;
        opened_ = 0;
        selected_ = imap.select(entry.path);
        opened_ = folder;
        return selected_;
    }
    throw NetError("gone", "the folder no longer exists");
}

void AccountSync::serveUrgent(Imap &imap) {
    for (;;) {
        Urgent item;
        {
            std::lock_guard lock(mutex_);
            if (urgent_.empty()) break;
            item = std::move(urgent_.front());
            urgent_.pop_front();
        }
        try {
            item.work(imap);
        } catch (const NetError &error) {
            item.failed(error);
            if (!harmless(error.code)) throw;
        }
    }
    bool send = false;
    {
        std::lock_guard lock(mutex_);
        send = std::exchange(sendAsked_, false);
    }
    if (send) sendChanges(imap);
}

// ---- What the user did ----

void AccountSync::sendChanges(Imap &imap) {
    // A mail that was moved to the trash and deleted there has to arrive first: hence two rounds.
    for (int round = 0; round < 2; ++round) {
        std::map<int64_t, std::vector<Mail>> byFolder;
        bool again = false;
        for (Mail &mail: engine_.store_.pending(id_)) {
            again = again || (mail.deleted && mail.folder != mail.serverFolder);
            byFolder[mail.serverFolder].push_back(std::move(mail));
        }
        for (const auto &[folder, mails]: byFolder) {
            open(imap, folder);
            sendFlag(imap, mails, true);
            sendFlag(imap, mails, false);
            sendLabels(imap, mails);
            sendMoves(imap, mails);
            sendDeletions(imap, mails);
        }
        if (!again) return;
    }
}

void AccountSync::sendLabels(Imap &imap, const std::vector<Mail> &mails) {
    std::map<std::pair<std::string, bool>, std::vector<int64_t>> steps;
    std::vector<Mail> group;
    for (const Mail &mail: mails) {
        if (mail.labels == mail.serverLabels) continue;
        group.push_back(mail);
        const std::vector<std::string> wanted = words(mail.labels), server = words(mail.serverLabels);
        for (const std::string &label: wanted) {
            if (std::ranges::find(server, label) == server.end()) steps[{label, true}].push_back(mail.uid);
        }
        for (const std::string &label: server) {
            if (std::ranges::find(wanted, label) == wanted.end()) steps[{label, false}].push_back(mail.uid);
        }
    }
    if (group.empty()) return;
    if (selected_.keywords) { // otherwise the labels exist on this computer only
        try {
            for (auto &[step, uids]: steps) {
                if (!imap::isKeyword(step.first)) continue;
                std::ranges::sort(uids);
                imap.storeFlag(imap::set(uids), step.first.c_str(), step.second);
            }
        } catch (const NetError &error) {
            if (error.code != "server") throw;
            return refused(group);
        }
    }
    const auto held = engine_.store_.hold();
    for (const Mail &mail: group) engine_.store_.confirmLabels(mail.id, mail.labels);
}

void AccountSync::sendDeletions(Imap &imap, const std::vector<Mail> &mails) {
    std::vector<Mail> all;
    for (const Mail &mail: mails) if (mail.deleted && mail.folder == mail.serverFolder && mail.uid) all.push_back(mail);
    std::ranges::sort(all, {}, &Mail::uid);
    for (size_t start = 0; start < all.size(); start += kMoveBatch) {
        const std::vector<Mail> group(all.begin() + ptrdiff_t(start),
                                      all.begin() + ptrdiff_t(std::min(all.size(), start + kMoveBatch)));
        std::vector<int64_t> uids, ids;
        for (const Mail &mail: group) {
            uids.push_back(mail.uid);
            ids.push_back(mail.id);
        }
        try {
            imap.storeFlag(imap::set(uids), "\\Deleted", true);
            imap.expunge(imap::set(uids));
        } catch (const NetError &error) {
            if (error.code != "server") throw;
            refused(group);
            continue;
        }
        const auto held = engine_.store_.hold();
        engine_.store_.remove(ids);
    }
}

void AccountSync::sendFlag(Imap &imap, const std::vector<Mail> &mails, bool seen) {
    for (const bool value: {true, false}) {
        std::vector<Mail> group;
        for (const Mail &mail: mails) {
            const bool wanted = seen ? !mail.unread : mail.flagged;
            const bool server = seen ? !mail.serverUnread : mail.serverFlagged;
            if (wanted != server && wanted == value) group.push_back(mail);
        }
        if (group.empty()) continue;
        std::vector<int64_t> uids;
        for (const Mail &mail: group) uids.push_back(mail.uid);
        try {
            imap.storeFlag(imap::set(uids), seen ? "\\Seen" : "\\Flagged", value);
        } catch (const NetError &error) {
            if (error.code != "server") throw;
            refused(group);
            continue;
        }
        const auto held = engine_.store_.hold();
        for (const Mail &mail: group) {
            const auto current = engine_.store_.mail(mail.id);
            if (!current) continue;
            engine_.store_.confirmFlags(mail.id, seen ? !value : current->serverUnread, seen ? current->serverFlagged : value);
        }
    }
}

void AccountSync::sendMoves(Imap &imap, const std::vector<Mail> &mails) {
    std::map<int64_t, std::vector<Mail>> byTarget;
    for (const Mail &mail: mails) if (mail.folder != mail.serverFolder) byTarget[mail.folder].push_back(mail);
    const std::vector<MailFolder> folders = engine_.store_.folders(id_);
    for (const auto &[target, all]: byTarget) {
        const auto folder = std::ranges::find(folders, target, &MailFolder::id);
        if (folder == folders.end()) {
            refused(all);
            continue;
        }
        for (size_t start = 0; start < all.size(); start += kMoveBatch) {
            const std::vector<Mail> group(all.begin() + ptrdiff_t(start),
                                          all.begin() + ptrdiff_t(std::min(all.size(), start + kMoveBatch)));
            std::vector<int64_t> uids;
            for (const Mail &mail: group) uids.push_back(mail.uid);
            std::map<int64_t, int64_t> moved;
            try {
                moved = imap.move(imap::set(uids), folder->path);
            } catch (const NetError &error) {
                if (error.code != "server") throw;
                refused(group);
                continue;
            }
            const auto held = engine_.store_.hold();
            for (const Mail &mail: group) {
                const auto found = moved.find(mail.uid);
                engine_.store_.confirmMove(mail.id, target, found == moved.end() ? 0 : found->second);
                if (found == moved.end()) stale_.insert(target);
            }
        }
    }
}

void AccountSync::refused(const std::vector<Mail> &mails) {
    const auto held = engine_.store_.hold();
    std::vector<Mail> shown;
    for (const Mail &mail: mails) {
        engine_.store_.revert(mail.id);
        if (auto current = engine_.store_.mail(mail.id)) shown.push_back(std::move(*current));
    }
    engine_.emit(mailsEvent(shown));
    engine_.emit(R"({"type":"mails/refused","count":)" + std::to_string(mails.size()) + "}");
}

// ---- Folders ----

void AccountSync::refreshFolders(Imap &imap) {
    const std::vector<MailFolder> folders = imap.folders();
    const auto held = engine_.store_.hold();
    const std::vector<int64_t> gone = engine_.store_.replaceFolders(id_, folders);
    if (!gone.empty()) engine_.emit(removedEvent(gone));
    engine_.emit(foldersEvent(id_, engine_.store_.folders(id_)));
}

MailFolder AccountSync::folderOf(int64_t id) {
    for (MailFolder &folder: engine_.store_.folders(id_)) if (folder.id == id) return folder;
    throw NetError("gone", "the folder no longer exists");
}

// The server refuses to touch a folder that is open.
std::vector<int64_t> AccountSync::searchServer(Imap &imap, const std::string &terms, bool gmail, int64_t only) {
    if (gmail && !imap.has("X-GM-EXT-1")) throw NetError("server", "this is not a Gmail server");
    if (!gmail && !imap.has("IMAP4REV1") && !imap.has("IMAP4REV2")) throw NetError("server", "this server cannot search");
    std::vector<int64_t> result;
    for (const MailFolder &folder: engine_.store_.folders(id_)) {
        if (only ? folder.id != only : folder.role == "junk" || folder.role == "trash") continue;
        const std::map<int64_t, int64_t> known = engine_.store_.uids(folder.id);
        if (known.empty()) continue;
        open(imap, folder.id);
        for (const int64_t uid: gmail ? imap.searchGmail(terms) : imap.searchText(terms)) {
            if (const auto found = known.find(uid); found != known.end()) result.push_back(found->second);
        }
    }
    return result;
}

void AccountSync::openInbox(Imap &imap) {
    for (const MailFolder &folder: engine_.store_.folders(id_)) if (folder.role == "inbox") open(imap, folder.id, true);
}

std::string AccountSync::pathFor(Imap &imap, int64_t parent, const std::string &wanted) {
    const std::string name = text::trim(wanted);
    std::string delimiter;
    std::string start = imap.prefix();
    if (parent) {
        const MailFolder folder = folderOf(parent);
        delimiter = folder.delimiter;
        if (delimiter.empty()) throw NetError("name", "the server has no folders in folders");
        start = folder.path + delimiter;
    } else {
        for (const MailFolder &folder: engine_.store_.folders(id_)) if (!folder.delimiter.empty()) delimiter = folder.delimiter;
    }
    const bool odd = std::ranges::any_of(name, [](char c) {
        return static_cast<unsigned char>(c) < 0x20 || c == 0x7f || c == '/' || c == '%' || c == '*';
    });
    if (name.empty() || text::wide(name).size() > kMaxFolderName || odd ||
        (!delimiter.empty() && name.find(delimiter) != std::string::npos)) {
        throw NetError("name", "this name cannot be used");
    }
    const std::string path = start + imap::encodeFolderName(name);
    for (const MailFolder &folder: engine_.store_.folders(id_)) {
        if (text::lower(folder.path) == text::lower(path)) throw NetError("exists", folder.path);
    }
    return path;
}

int64_t AccountSync::createFolder(Imap &imap, int64_t parent, const std::string &name) {
    const std::string path = pathFor(imap, parent, name);
    imap.createFolder(path);
    imap.subscribe(path, true);
    refreshFolders(imap);
    for (const MailFolder &folder: engine_.store_.folders(id_)) if (folder.path == path) return folder.id;
    return 0;
}

void AccountSync::renameFolder(Imap &imap, int64_t id, int64_t parent, const std::string &name) {
    const MailFolder folder = folderOf(id);
    if (!folder.role.empty()) throw NetError("system", "mail programs rely on this folder");
    const std::string below = folder.path + folder.delimiter;
    if (parent && (parent == id || (!folder.delimiter.empty() && folderOf(parent).path.starts_with(below)))) {
        throw NetError("name", "a folder cannot be inside itself");
    }
    const std::string path = pathFor(imap, parent, name);
    sendChanges(imap);
    openInbox(imap);
    imap.renameFolder(folder.path, path);
    imap.subscribe(folder.path, false);
    imap.subscribe(path, true);
    engine_.store_.renameFolder(folder, path);
    refreshFolders(imap);
}

void AccountSync::emptyIntoTrash(Imap &imap, const MailFolder &folder, const MailFolder &trash) {
    Store &store = engine_.store_;
    for (int round = 0; round < 3; ++round) { // new mail may come in meanwhile
        open(imap, folder.id, true);
        const std::set<int64_t> found = imap.search("");
        if (found.empty()) return;
        const std::vector<int64_t> all(found.begin(), found.end());
        for (size_t start = 0; start < all.size(); start += kMoveBatch) {
            const std::vector<int64_t> uids(all.begin() + ptrdiff_t(start),
                                            all.begin() + ptrdiff_t(std::min(all.size(), start + kMoveBatch)));
            const std::map<int64_t, int64_t> moved = imap.move(imap::set(uids), trash.path);
            const auto held = store.hold();
            const std::map<int64_t, int64_t> known = store.uids(folder.id);
            std::vector<Mail> shown;
            for (const int64_t uid: uids) {
                const auto mail = known.find(uid);
                if (mail == known.end()) continue;
                Change change;
                change.id = mail->second;
                change.folder = trash.id;
                store.change({change});
                const auto to = moved.find(uid);
                store.confirmMove(mail->second, trash.id, to == moved.end() ? 0 : to->second);
                if (auto current = store.mail(mail->second)) shown.push_back(std::move(*current));
            }
            stale_.insert(trash.id);
            engine_.emit(mailsEvent(shown));
        }
    }
    throw NetError("server", "the folder keeps receiving mail");
}

void AccountSync::copyMails(Imap &imap, const std::vector<int64_t> &ids, int64_t target) {
    const std::string path = folderOf(target).path;
    sendChanges(imap); // a mail that was just moved has to be where we copy it from
    std::map<int64_t, std::vector<int64_t>> uids; // by folder
    for (const int64_t id: ids) {
        const std::optional<Mail> mail = engine_.store_.mail(id);
        if (mail && mail->account == id_ && !mail->deleted && mail->uid > 0) uids[mail->serverFolder].push_back(mail->uid);
    }
    if (uids.empty()) throw NetError("gone", "the mail is not on the server");
    for (const auto &[folder, all]: uids) {
        open(imap, folder);
        for (size_t start = 0; start < all.size(); start += kMoveBatch) {
            const std::vector<int64_t> batch(all.begin() + ptrdiff_t(start),
                                             all.begin() + ptrdiff_t(std::min(all.size(), start + kMoveBatch)));
            stale_.insert(target); // the copies come in with the next look at that folder
            imap.copy(imap::set(batch), path);
        }
    }
}

void AccountSync::deleteFolder(Imap &imap, int64_t id) {
    const MailFolder folder = folderOf(id);
    sendChanges(imap);
    std::vector<MailFolder> doomed;
    std::optional<MailFolder> trash;
    for (const MailFolder &entry: engine_.store_.folders(id_)) {
        if (entry.role == "trash") trash = entry;
        const bool below = !folder.delimiter.empty() && entry.path.starts_with(folder.path + folder.delimiter);
        if (entry.id != id && !below) continue;
        if (!entry.role.empty()) throw NetError("system", "mail programs rely on " + entry.path);
        doomed.push_back(entry);
    }
    // Deepest first.
    std::ranges::sort(doomed, std::greater(), [](const MailFolder &entry) { return entry.path.size(); });
    // Gmail folders are labels: without the label the mails are still in All Mail.
    const bool onlyLabels = imap.has("X-GM-EXT-1");
    if (!onlyLabels && !trash) throw NetError("notrash", "the account has no trash folder");
    try {
        for (const MailFolder &entry: doomed) {
            if (!onlyLabels) emptyIntoTrash(imap, entry, *trash);
            openInbox(imap);
            imap.deleteFolder(entry.path);
            imap.subscribe(entry.path, false);
        }
    } catch (const NetError &) {
        syncSoon(); // part of it may be done
        throw;
    }
    refreshFolders(imap);
}

// ---- What the server has ----

void AccountSync::syncFolders(Imap &imap) {
    refreshFolders(imap);

    std::vector<MailFolder> folders = engine_.store_.folders(id_);
    static constexpr std::string_view kOrder[] = {"inbox", "sent", "drafts", "", "archive", "junk", "trash"};
    std::ranges::stable_sort(folders, {}, [](const MailFolder &folder) { return std::ranges::find(kOrder, folder.role) - kOrder; });
    for (const MailFolder &folder: folders) {
        try {
            syncFolder(imap, folder);
        } catch (const NetError &error) {
            // One folder that cannot be opened must not block the rest.
            if ((error.code != "server" && error.code != "gone") || folder.role == "inbox") throw;
            opened_ = 0;
        }
    }
}

void AccountSync::syncFolder(Imap &imap, MailFolder folder) {
    Store &store = engine_.store_;
    for (const MailFolder &entry: store.folders(id_)) if (entry.id == folder.id) folder = entry;
    const Imap::Selected selected = open(imap, folder.id, true);
    if (folder.role == "inbox") {
        inboxExists_ = selected.exists;
        inboxNext_ = selected.uidNext;
        inboxModSeq_ = selected.modSeq;
    }
    const std::vector<int64_t> unconfirmed = store.unconfirmed(folder.id);
    // The first time everything is new; rules and notifications are for what comes in after that.
    const bool settled = folder.uidValidity != 0 && folder.uidValidity == selected.uidValidity;

    if (folder.uidValidity != 0 && folder.uidValidity != selected.uidValidity) {
        // The server renumbered everything; what we know no longer matches.
        const auto held = store.hold();
        engine_.emit(removedEvent(store.clearFolder(folder.id)));
        folder.modSeq = 0;
    }
    store.setSyncState(folder.id, selected.uidValidity, folder.modSeq);

    // "All Mail" of Gmail holds everything. Only what is in no other folder counts as archived.
    const bool leftOvers = folder.role == "archive" && imap.has("X-GM-EXT-1");
    const std::set<int64_t> onServer = imap.search(config_.days > 0 ? imapDate(now() - config_.days * kDay) : "",
        leftOvers ? "has:nouserlabels -in:inbox -in:sent -in:drafts" : "");
    const std::map<int64_t, int64_t> known = store.uids(folder.id);
    // What we moved here ourselves may have a higher number than mail that came in before it.
    const auto last = lastNext_.find(folder.id);
    const int64_t newest = last != lastNext_.end() ? last->second - 1 : known.empty() ? 0 : known.rbegin()->first;
    if (selected.uidNext) lastNext_[folder.id] = selected.uidNext;
    std::vector<int64_t> gone, fresh, arrived;
    for (const auto &[uid, id]: known) if (!onServer.contains(uid)) gone.push_back(id);
    for (const int64_t uid: onServer) if (!known.contains(uid)) fresh.push_back(uid);
    if (!gone.empty()) {
        const auto held = store.hold();
        store.remove(gone);
        engine_.emit(removedEvent(gone));
    }

    // Newest first, so the user can start reading while the rest comes in.
    const size_t total = fresh.size();
    while (!fresh.empty()) {
        const size_t count = std::min(kBatch, fresh.size());
        const std::vector<int64_t> batch(fresh.end() - ptrdiff_t(count), fresh.end());
        fresh.resize(fresh.size() - count);
        open(imap, folder.id);
        std::vector<Mail> mails;
        imap.fetch(imap::set(batch), kHeaderFields, [&](Imap::Item &item) { mails.push_back(toMail(item, folder)); });
        {
            const auto held = store.hold();
            const size_t added = mails.size(); // conversations that changed come after these
            store.add(mails);
            engine_.emit(mailsEvent(mails));
            for (size_t i = 0; settled && i < added; ++i) {
                if (!mails[i].known && mails[i].uid > newest) arrived.push_back(mails[i].id);
            }
        }
        if (total > kBatch) {
            setStatus("syncing", R"(,"folder":)" + std::to_string(folder.id) + R"(,"done":)" +
                                 std::to_string(total - fresh.size()) + R"(,"total":)" + std::to_string(total));
        }
        serveUrgent(imap);
    }
    if (!arrived.empty()) {
        if (folder.role == "inbox") engine_.sortSoon(id_);
        engine_.organizer_->arrived(folder, arrived, [&](int64_t mail, bool body) {
            if (body) fetchBody(imap, mail);
            else fetchHeader(imap, mail);
        });
        sendSoon();
    }

    if (!known.empty()) {
        open(imap, folder.id);
        syncFlags(imap, folder, selected);
        findConversations(imap, folder);
    }
    store.setSyncState(folder.id, selected.uidValidity, selected.modSeq);

    // Moved here, but the server does not have it: someone else took it away again.
    std::vector<int64_t> lost;
    const std::vector<int64_t> still = store.unconfirmed(folder.id);
    std::ranges::set_intersection(unconfirmed, still, std::back_inserter(lost));
    if (!lost.empty()) {
        const auto held = store.hold();
        store.remove(lost);
        engine_.emit(removedEvent(lost));
    }
}

// Mails stored by an older version of the app lack what is needed to group them.
void AccountSync::findConversations(Imap &imap, const MailFolder &folder) {
    Store &store = engine_.store_;
    const std::map<int64_t, int64_t> known = store.withoutThread(folder.id);
    std::vector<int64_t> left;
    for (const auto &[uid, id]: known) left.push_back(uid);
    while (!left.empty()) {
        const size_t count = std::min(kBatch, left.size());
        const std::vector<int64_t> batch(left.end() - ptrdiff_t(count), left.end());
        left.resize(left.size() - count);
        open(imap, folder.id);
        std::vector<Mail> mails;
        imap.fetch(imap::set(batch), kConversationFields, [&](Imap::Item &item) {
            const auto found = known.find(item.uid);
            if (found == known.end()) return;
            const Headers headers = mime::headers(item.headers);
            const auto from = mime::addresses(headerOf(headers, "from"));
            Mail mail;
            mail.id = found->second;
            mail.references = referencesOf(headers);
            mail.bulk = isBulk(headers, from.empty() ? "" : from[0].address);
            mails.push_back(std::move(mail));
        });
        {
            const auto held = store.hold();
            engine_.emit(mailsEvent(store.complete(mails)));
        }
        serveUrgent(imap);
    }
}

void AccountSync::syncFlags(Imap &imap, const MailFolder &folder, const Imap::Selected &selected) {
    const bool tracked = selected.modSeq != 0 && folder.modSeq != 0;
    if (tracked && selected.modSeq == folder.modSeq) return;
    std::vector<Imap::Item> items;
    imap.fetch("1:*", tracked ? "(FLAGS) (CHANGEDSINCE " + std::to_string(folder.modSeq) + ")" : "(FLAGS)",
               [&](Imap::Item &item) { if (item.hasFlags) items.push_back(std::move(item)); });

    const auto held = engine_.store_.hold();
    const std::map<int64_t, int64_t> known = engine_.store_.uids(folder.id);
    std::vector<Mail> changed;
    for (const Imap::Item &item: items) {
        const auto found = known.find(item.uid);
        if (found == known.end()) continue;
        const auto labels = selected.keywords ? std::optional(item.labels) : std::nullopt;
        if (auto mail = engine_.store_.serverFlags(found->second, item.unread, item.flagged, labels)) {
            changed.push_back(std::move(*mail));
        }
    }
    if (!changed.empty()) engine_.emit(mailsEvent(changed));
}

Mail AccountSync::toMail(const Imap::Item &item, const MailFolder &folder) const {
    const auto headers = mime::headers(item.headers);
    const auto value = [&](const char *name) {
        const auto found = headers.find(name);
        return found == headers.end() ? std::string() : found->second;
    };
    Mail mail;
    mail.account = id_;
    mail.folder = mail.serverFolder = folder.id;
    mail.uid = item.uid;
    mail.messageId = text::clean(value("message-id"));
    mail.subject = mime::header(value("subject"));
    const auto from = mime::addresses(value("from"));
    if (!from.empty()) {
        mail.fromAddress = from[0].address;
        mail.fromName = from[0].name.empty() ? from[0].address : from[0].name;
        mail.signals = signalsOf(headers, from[0]);
    }
    mail.references = referencesOf(headers);
    mail.bulk = isBulk(headers, mail.fromAddress);
    if (selected_.keywords) mail.labels = mail.serverLabels = item.labels;
    for (const char *field: {"to", "cc"}) {
        for (const mime::Address &to: mime::addresses(value(field))) {
            if (!mail.to.empty()) mail.to += ", ";
            mail.to += to.name.empty() ? to.address : to.name;
            if (text::lower(to.address) == text::lower(config_.address)) mail.toMe = true;
        }
    }
    mail.date = item.date;
    mail.unread = mail.serverUnread = item.unread;
    mail.flagged = mail.serverFlagged = item.flagged;
    mail.parts = item.parts;
    mail.attachments = std::ranges::any_of(item.parts, [](const Part &part) { return part.kind == "attachment"; });
    return mail;
}

// ---- Content ----

void AccountSync::downloadBodies(Imap &imap) {
    findMentions();
    if (config_.offlineDays <= 0) return;
    const int64_t since = now() - config_.offlineDays * kDay;
    std::set<int64_t> tried;
    for (;;) {
        bool any = false;
        for (const int64_t mail: engine_.store_.withoutBody(id_, since, 50)) {
            if (!tried.insert(mail).second) continue;
            any = true;
            try {
                fetchBody(imap, mail);
            } catch (const NetError &error) {
                if (error.code != "gone" && error.code != "server") throw;
            }
            {
                std::lock_guard lock(mutex_);
                if (syncAsked_) return;
            }
            serveUrgent(imap);
        }
        if (!any) return;
    }
}

bool AccountSync::mentions(const Body &body) const {
    return mime::mentions(body.html, body.text, config_.address);
}

// Mail that was here before the app looked for mentions.
void AccountSync::findMentions() {
    Store &store = engine_.store_;
    for (std::vector<int64_t> ids; !(ids = store.unreadMentions(id_, 200)).empty();) {
        std::vector<Mail> found;
        for (const int64_t id: ids) {
            const std::optional<Body> body = store.body(id);
            const bool mentioned = body && mentions(*body);
            store.setMentioned(id, mentioned);
            if (!mentioned) continue;
            if (auto mail = store.mail(id)) found.push_back(std::move(*mail));
        }
        if (!found.empty()) engine_.emit(mailsEvent(found));
    }
}

void AccountSync::fetchBody(Imap &imap, int64_t id) {
    Store &store = engine_.store_;
    const std::optional<Mail> mail = store.mail(id);
    if (!mail || mail->uid == 0) throw NetError("gone", "the mail is being moved");
    if (mail->hasBody) return;
    std::vector<Attachment> wanted;
    std::string sections;
    int64_t inlineSize = 0;
    for (Attachment &part: store.attachments(id)) {
        if (part.part.kind == "attachment") continue;
        if (part.part.kind == "inline" && (inlineSize += part.part.size) > kMaxInline) continue;
        sections += (sections.empty() ? "" : " ") + ("BODY.PEEK[" + part.part.section + "]");
        wanted.push_back(std::move(part));
    }
    std::map<std::string, std::string> received;
    if (!wanted.empty()) {
        bool found = false;
        open(imap, mail->serverFolder);
        imap.fetch(std::to_string(mail->uid), "(UID BODY.PEEK[HEADER] " + sections + ")", [&](Imap::Item &item) {
            if (item.uid != mail->uid) return;
            found = true;
            store.setHeader(id, item.headers);
            received.merge(item.sections);
        });
        if (!found) throw NetError("gone", "the server no longer has this mail");
    }
    Body body;
    for (const Attachment &part: wanted) {
        const std::string data = mime::decode(part.part.encoding, received[part.part.section]);
        if (part.part.kind == "inline") {
            store.setAttachmentData(part.id, data);
        } else {
            std::string &target = part.part.kind == "html" ? body.html : body.text;
            if (!target.empty()) target += part.part.kind == "html" ? "<hr>" : "\n\n";
            target += mime::toUtf8(part.part.charset, data);
        }
    }
    if (body.text.empty()) body.text = mime::htmlToText(body.html);
    const auto held = store.hold();
    store.setBody(id, body, mime::preview(body.text), mentions(body));
    if (auto updated = store.mail(id)) engine_.emit(mailsEvent({*updated}));
}

std::string AccountSync::fetchPart(Imap &imap, const Attachment &attachment) {
    const std::optional<Mail> mail = engine_.store_.mail(attachment.mail);
    if (!mail || mail->uid == 0) throw NetError("gone", "the mail is being moved");
    open(imap, mail->serverFolder);
    std::optional<std::string> data;
    imap.fetch(std::to_string(mail->uid), "(UID BODY.PEEK[" + attachment.part.section + "])", [&](Imap::Item &item) {
        if (item.uid == mail->uid && !item.sections.empty()) data = std::move(item.sections.begin()->second);
    });
    if (!data) throw NetError("gone", "the server no longer has this mail");
    return mime::decode(attachment.part.encoding, *data);
}

void AccountSync::fetchHeader(Imap &imap, int64_t id) {
    const std::optional<Mail> mail = engine_.store_.mail(id);
    if (!mail || mail->uid == 0) throw NetError("gone", "the mail is being moved");
    open(imap, mail->serverFolder);
    bool found = false;
    imap.fetch(std::to_string(mail->uid), "(UID BODY.PEEK[HEADER])", [&](Imap::Item &item) {
        if (item.uid != mail->uid) return;
        found = true;
        engine_.store_.setHeader(id, item.headers);
    });
    if (!found) throw NetError("gone", "the server no longer has this mail");
}

std::string AccountSync::fetchRaw(Imap &imap, int64_t id) {
    const std::optional<Mail> mail = engine_.store_.mail(id);
    if (!mail || mail->uid == 0) throw NetError("gone", "the mail is being moved");
    open(imap, mail->serverFolder);
    std::optional<std::string> data;
    imap.fetch(std::to_string(mail->uid), "(UID BODY.PEEK[])", [&](Imap::Item &item) {
        if (item.uid == mail->uid && !item.sections.empty()) data = std::move(item.sections.begin()->second);
    });
    if (!data) throw NetError("gone", "the server no longer has this mail");
    return *data;
}

void AccountSync::putDraft(Imap &imap, const std::string &messageId, const std::string &data) {
    for (const MailFolder &folder: engine_.store_.folders(id_)) {
        if (folder.role != "drafts") continue;
        open(imap, folder.id);
        const std::vector<int64_t> old = imap.searchMessageId(messageId);
        if (!data.empty()) imap.append(folder.path, "\\Draft \\Seen", data);
        if (!old.empty()) {
            imap.storeFlag(imap::set(old), "\\Deleted", true);
            imap.expunge(imap::set(old));
        }
        stale_.insert(folder.id);
        return;
    }
    if (!data.empty()) throw NetError("nofolder", "there is no folder for drafts");
}

void AccountSync::putSent(Imap &imap, const std::string &messageId, const std::string &data) {
    for (const MailFolder &folder: engine_.store_.folders(id_)) {
        if (folder.role != "sent") continue;
        open(imap, folder.id);
        // Some servers keep a copy by themselves, and an earlier try may have worked after all.
        if (imap.searchMessageId(messageId).empty()) imap.append(folder.path, "\\Seen", data);
        stale_.insert(folder.id);
        return;
    }
    throw NetError("nofolder", "there is no folder for sent mail");
}

void AccountSync::markAnswered(Imap &imap, int64_t id, const char *flag) {
    const std::optional<Mail> mail = engine_.store_.mail(id);
    if (!mail || mail->account != id_ || mail->uid == 0) return;
    open(imap, mail->serverFolder);
    imap.storeFlag(std::to_string(mail->uid), flag, true);
}
