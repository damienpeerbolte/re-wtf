#pragma once

#include "oauth.h"
#include "source.h"

#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

class Engine;
struct AccountConfig;

// Fetches the calendars, contacts and tasks of one account, on its own thread.
class PlannerSync {
public:
    // access is empty for accounts with a password.
    PlannerSync(Engine &engine, int64_t id, const AccountConfig &config, std::shared_ptr<oauth::Access> access);
    ~PlannerSync();
    PlannerSync(const PlannerSync &) = delete;
    PlannerSync &operator=(const PlannerSync &) = delete;

    void syncSoon();
    void sortSoon(); // new mail came in: ask what is Focused and what is Other
    std::string status(); // the last status event

    using Work = std::function<void(Source &)>;
    using Failed = std::function<void(const NetError &)>;
    // On the thread of this account, before the next round. The kind is fetched again after it, when given.
    void urgent(const std::string &kind, Work work, Failed failed);
    bool service() const { return access_ != nullptr; }
    // Fills in the kind and the times. False for something this app cannot read.
    static bool measure(PlanItem &item);

private:
    void run();
    // False when the user has to do something first.
    bool sync();
    std::unique_ptr<Source> open();
    void work();
    bool syncKind(Source &source, const std::string &kind);
    void sort(Source &source);
    void setStatus(const std::string &state);

    Engine &engine_;
    const int64_t id_;
    std::vector<std::string> kinds_;
    std::string caldav_, carddav_, user_, certificate_;
    std::shared_ptr<oauth::Access> access_;
    bool sorts_; // the server sorts the inbox of this account
    DWORD interval_;
    HANDLE stop_, wake_;
    std::map<std::string, NetError> failures_; // by kind
    std::mutex mutex_;
    std::string status_;
    struct Job {
        std::string kind;
        Work work;
        Failed failed;
    };
    std::deque<Job> jobs_;
    bool wanted_ = true; // a whole round
    std::thread thread_;
};
