#include "planner_sync.h"

#include "account_sync.h"
#include "dav.h"
#include "engine.h"
#include "ics.h"
#include "mail_json.h"
#include "services.h"
#include "text.h"

#include <winrt/base.h>

#include <algorithm>
#include <optional>
#include <utility>

namespace {
    const std::vector<std::string> kKinds = {"calendar", "contacts", "tasks"};
}

PlannerSync::PlannerSync(Engine &engine, int64_t id, const AccountConfig &config, std::shared_ptr<oauth::Access> access)
    : engine_(engine), id_(id), kinds_(config.parts), caldav_(config.caldav), carddav_(config.carddav),
      user_(config.davUser.empty() ? config.imapUser : config.davUser), certificate_(config.davCertificate),
      access_(std::move(access)),
      // The service only tells about the mailbox of who signed in, not about a shared one.
      sorts_(access_ && access_->provider().name == "microsoft" && text::lower(config.imapUser) == text::lower(config.smtpUser)),
      interval_(DWORD(config.pollMinutes > 0 ? config.pollMinutes : 15) * 60'000),
      stop_(CreateEventW(nullptr, TRUE, FALSE, nullptr)), wake_(CreateEventW(nullptr, FALSE, FALSE, nullptr)) {
    // Permissions among the parts, such as recalling mail, are nothing to fetch.
    std::erase_if(kinds_, [](const std::string &kind) { return std::ranges::find(kKinds, kind) == kKinds.end(); });
    if (!access_) {
        std::erase_if(kinds_, [&](const std::string &kind) { return (kind == "contacts" ? carddav_ : caldav_).empty(); });
    }
    // What was switched off goes away here; the server keeps it.
    for (const std::string &kind: kKinds) {
        if (std::ranges::find(kinds_, kind) == kinds_.end()) engine_.store_.replaceCollections(id_, kind, {});
    }
    setStatus(kinds_.empty() ? "none" : config.paused ? "paused" : "syncing");
    if ((!kinds_.empty() || access_) && !config.paused) thread_ = std::thread([this] { run(); });
}

PlannerSync::~PlannerSync() {
    SetEvent(stop_);
    if (thread_.joinable()) thread_.join();
    CloseHandle(stop_);
    CloseHandle(wake_);
}

void PlannerSync::syncSoon() {
    {
        std::lock_guard lock(mutex_);
        wanted_ = true;
    }
    SetEvent(wake_);
}

void PlannerSync::sortSoon() {
    if (sorts_) urgent("", [this](Source &source) { sort(source); }, [](const NetError &) {});
}

// Never a problem to show: without an answer the app sorts by itself, and the next round asks again.
void PlannerSync::sort(Source &source) {
    const auto ask = [&] {
        source.sorting(engine_.store_.sortingLink(id_), [&](const std::vector<Sorted> &places, const std::string &link) {
            const auto held = engine_.store_.hold();
            const std::vector<Mail> changed = engine_.store_.sorted(id_, places, link);
            if (!changed.empty()) engine_.emit(mailsEvent(changed));
        });
    };
    try {
        try {
            ask();
        } catch (const NetError &error) {
            if (error.code != "gone") throw;
            engine_.store_.forgetSorting(id_); // the server no longer knows where we were
            ask();
        }
    } catch (const NetError &) {
    } catch (const std::exception &) {
    } catch (const winrt::hresult_error &) {
    }
}

void PlannerSync::urgent(const std::string &kind, Work work, Failed failed) {
    if (!thread_.joinable()) return failed(NetError("offline", "the account is paused"));
    {
        std::lock_guard lock(mutex_);
        jobs_.push_back({kind, std::move(work), std::move(failed)});
    }
    SetEvent(wake_);
}

void PlannerSync::work() {
    std::unique_ptr<Source> source;
    for (;;) {
        Job job;
        {
            std::lock_guard lock(mutex_);
            if (jobs_.empty()) return;
            job = std::move(jobs_.front());
            jobs_.pop_front();
        }
        bool refresh = !job.kind.empty();
        const auto guarded = [&](const std::function<void()> &run, const Failed &failed) {
            try {
                run();
            } catch (const NetError &error) {
                failed(error);
            } catch (const Stopped &) {
                failed(NetError("offline", "the app is closing"));
                throw;
            } catch (const std::exception &error) {
                failed(NetError("failed", error.what()));
            } catch (const winrt::hresult_error &error) {
                failed(NetError("failed", describe(DWORD(error.code().value))));
            }
        };
        guarded([&] {
            if (!source) source = open();
            job.work(*source);
        }, [&](const NetError &error) {
            refresh = refresh && (error.code == "changed" || error.code == "gone");
            job.failed(error);
        });
        if (!refresh) continue;
        // The change itself is done, so a failure here only waits for the next round.
        guarded([&] {
            for (const Collection &entry: engine_.store_.collections(id_)) if (entry.kind == job.kind) engine_.store_.setVersion(entry.id, "");
            if (syncKind(*source, job.kind)) engine_.planned(id_);
        }, [](const NetError &) {});
    }
}

bool PlannerSync::measure(PlanItem &item) {
    try {
        item.kind = ics::kind(item.data);
        const ics::Span span = ics::span(item.data);
        item.start = span.start;
        item.end = span.end;
        return !item.kind.empty();
    } catch (const std::exception &) {
        return false; // one broken item must not keep the rest away
    }
}

std::string PlannerSync::status() {
    std::lock_guard lock(mutex_);
    return status_;
}

void PlannerSync::setStatus(const std::string &state) {
    std::string json = R"({"type":"planner/status","account":)" + std::to_string(id_) + R"(,"state":)" + text::json(state);
    json += R"(,"problems":[)";
    bool first = true;
    for (const auto &[kind, error]: failures_) {
        json += std::string(first ? "" : ",") + R"({"kind":)" + text::json(kind) + errorFields(error) + "}";
        first = false;
    }
    json += "]}";
    {
        std::lock_guard lock(mutex_);
        status_ = json;
    }
    engine_.emit(json);
}

void PlannerSync::run() {
    winrt::init_apartment(winrt::apartment_type::multi_threaded);
    try {
        // A refused password is not tried again by itself: that may lock the account.
        bool again = true;
        ULONGLONG last = 0;
        for (;;) {
            work();
            bool wanted;
            {
                std::lock_guard lock(mutex_);
                wanted = std::exchange(wanted_, false);
            }
            const ULONGLONG between = failures_.empty() ? interval_ : std::min<DWORD>(interval_, 5 * 60'000);
            if (wanted || (again && GetTickCount64() - last >= between)) {
                again = sync();
                last = GetTickCount64();
                continue; // something may have come in during the round
            }
            const HANDLE handles[] = {stop_, wake_};
            const ULONGLONG passed = GetTickCount64() - last;
            const DWORD pause = !again ? INFINITE : passed >= between ? 0 : DWORD(between - passed);
            if (WaitForMultipleObjects(2, handles, FALSE, pause) == WAIT_OBJECT_0) break;
        }
    } catch (const Stopped &) {
    }
    winrt::uninit_apartment();
}

std::unique_ptr<Source> PlannerSync::open() {
    if (access_) return openService(stop_, access_);
    std::string password = engine_.store_.secret(id_, "dav");
    if (password.empty()) password = engine_.store_.secret(id_, "imap");
    return std::make_unique<Dav>(stop_, Dav::Login{caldav_, carddav_, user_, password, certificate_});
}

bool PlannerSync::sync() {
    failures_.clear();
    setStatus("syncing");
    const std::unique_ptr<Source> source = open();
    bool blocked = false;
    for (const std::string &kind: kinds_) {
        // One part that does not work must not keep the others away.
        std::optional<NetError> failure;
        bool changed = true;
        try {
            changed = syncKind(*source, kind);
        } catch (const NetError &error) {
            failure = error;
        } catch (const std::exception &error) {
            failure = NetError("failed", error.what());
        } catch (const winrt::hresult_error &error) {
            failure = NetError("failed", describe(DWORD(error.code().value)));
        }
        if (failure) {
            failures_.emplace(kind, *failure);
            blocked |= failure->code == "login" || failure->code == "certificate";
        }
        if (changed) engine_.planned(id_);
        if (blocked) break;
    }
    setStatus(failures_.empty() ? "ready" : "error");
    if (sorts_ && !blocked) sort(*source);
    return !blocked;
}

bool PlannerSync::syncKind(Source &source, const std::string &kind) {
    std::vector<Collection> before;
    for (Collection &entry: engine_.store_.collections(id_)) if (entry.kind == kind) before.push_back(std::move(entry));
    const std::vector<Collection> remote = source.collections(kind);
    const std::vector<Collection> local = engine_.store_.replaceCollections(id_, kind, remote);
    bool changed = !std::ranges::equal(before, local, [](const Collection &a, const Collection &b) {
        return a.id == b.id && a.name == b.name && a.color == b.color;
    });
    for (const Collection &entry: local) {
        const auto there = std::ranges::find(remote, entry.remote, &Collection::remote);
        if (!there->version.empty() && there->version == entry.version) continue;
        Source::Update update = source.items(entry, engine_.store_.knownItems(entry.id));
        std::erase_if(update.changed, [](PlanItem &item) { return !measure(item); });
        if (!update.changed.empty() || !update.gone.empty()) {
            engine_.store_.putItems(entry.id, update.changed, update.gone);
            changed = true;
        }
        engine_.store_.setVersion(entry.id, there->version);
    }
    return changed;
}
