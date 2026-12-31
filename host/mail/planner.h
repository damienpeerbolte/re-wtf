#pragma once

#include "ics.h"
#include "source.h"
#include "store.h"

#include <windows.h>

#include <winrt/Windows.Data.Json.h>

#include <atomic>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class Engine;
class PlannerSync;

// The calendar, contacts and tasks as the user works with them: what is shown, changes to it, invitations,
// reminders and calendars behind a link. All queries run on the quick thread; servers are left to PlannerSync.
class Planner {
public:
    using JsonObject = winrt::Windows::Data::Json::JsonObject;
    using Finish = std::function<void(bool ok, std::string json)>;

    explicit Planner(Engine &engine);
    ~Planner();
    void stop();

    static bool knows(const std::string &query);
    // An empty answer comes later, through finish.
    std::string answer(const std::string &query, const JsonObject &request, const Finish &finish);
    void wakeUp(); // something changed: look again when the next reminder is
    void refreshLinks(); // all calendars behind a link

private:
    // How a change gets to where the item lives. Work is given the source; null for this computer.
    using Work = std::function<int64_t(Source *)>;
    struct Letter {
        std::string method, calendar, subject, text;
        std::vector<ics::Person> to;
    };

    std::string load(int64_t from, int64_t to);
    std::string item(int64_t id, int64_t at);
    void at(const Collection &collection, const Work &work, const Finish &finish);
    void save(const JsonObject &request, const Finish &finish);
    void remove(const JsonObject &request, const Finish &finish);
    void respond(const JsonObject &request, const Finish &finish);
    void take(const Collection &collection, const std::vector<std::string> &items, const Finish &finish);
    void invitation(const JsonObject &request, const Finish &finish, bool answered);
    std::string shown(const Mail &mail, const std::string &data);
    void subscribe(const JsonObject &request, const Finish &finish);
    void fetchLink(const Collection &collection);
    std::string reminders();
    void run();

    // Writes to the source, or to the database for this computer. Gives the id here, 0 when it is not known yet.
    int64_t create(Source *source, const Collection &collection, const std::string &data);
    int64_t change(Source *source, const Collection &collection, const PlanItem &old, const std::string &data, bool all);
    void drop(Source *source, const Collection &collection, const PlanItem &old, bool all);
    int64_t keep(const Collection &collection, PlanItem item);
    void send(int64_t account, const Letter &letter);
    std::string addressOf(int64_t account); // 0: the first account
    bool isMe(int64_t account, const std::string &address);
    std::optional<PlanItem> byUid(int64_t account, const std::string &uid);
    Collection collectionOf(const JsonObject &request, const wchar_t *name = L"collection");

    Engine &engine_;
    std::mutex mutex_;
    std::condition_variable changed_;
    bool stopping_ = false, again_ = true;
    std::string told_; // the reminders the UI shows
    std::atomic<int64_t> next_ = 0;
    std::thread thread_;
};
