#pragma once

#include "store.h"

#include <windows.h>

#include <winrt/Windows.Data.Json.h>

#include <condition_variable>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class Engine;

// Keeps order in the mailbox: rules, snoozed mail, blocked senders, clean-up and answers during absence.
class Organizer {
public:
    using JsonObject = winrt::Windows::Data::Json::JsonObject;
    // Fetches the text (body) or else all header fields of a mail.
    using Load = std::function<void(int64_t mail, bool body)>;

    explicit Organizer(Engine &engine);
    ~Organizer();
    void stop();

    static bool knows(const std::string &query);
    static bool usesNetwork(const std::string &query);
    std::string answer(const std::string &query, const JsonObject &request);

    // New mail in the inbox or the junk folder, on the thread of its account.
    void arrived(const MailFolder &folder, const std::vector<int64_t> &mails, const Load &load);
    // Something was snoozed: look again when the next one has to come back.
    void wakeUp();

private:
    struct Item {
        int64_t id = 0;
        std::string kind;
        JsonObject data{nullptr};
    };

    std::vector<Item> items(const std::string &kind);
    std::string load();
    std::string runRule(const JsonObject &request);
    std::string sendToServer(int64_t account);
    bool matches(const JsonObject &rule, const Mail &mail, const Load &load);
    // Adds what the rule does to the change. False when nothing after it may run.
    bool apply(const JsonObject &rule, const std::vector<MailFolder> &folders, Mail &mail, Change &change);
    std::string verdict(const std::string &address);
    void answerAbsent(const std::vector<Mail> &mails);
    void tick(); // on the quick thread
    void cleanUp();
    void run();

    Engine &engine_;
    std::mutex mutex_;
    std::condition_variable changed_;
    bool stopping_ = false;
    int64_t next_ = 0;
    int64_t cleaned_ = 0; // only on the quick thread
    std::thread thread_;
};
