#pragma once

#include "compose.h"

#include <windows.h>

#include <winrt/Windows.Data.Json.h>

#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>

class Engine;

// Drafts, mail that waits to be sent, and the texts to write with.
class Outbox {
public:
    using JsonObject = winrt::Windows::Data::Json::JsonObject;
    using Finish = std::function<void(bool ok, const std::string &json)>;

    explicit Outbox(Engine &engine);
    ~Outbox();

    static bool knows(const std::string &query);
    // On the quick thread. Empty when finish is called later.
    std::string answer(const std::string &query, const JsonObject &request, const Finish &finish);
    // Gives the list of files of the draft.
    std::string addFile(int64_t draft, const std::string &name, const std::string &type, const std::string &data);
    // Puts a finished mail in line, for answers that the app makes by itself.
    int64_t send(int64_t account, const std::string &content, int64_t due);

    // Whether the account has this address, itself or as an alias.
    bool mayUse(int64_t account, const std::string &address);
    // Who sends it, when the account writes on behalf of this address.
    mime::Address senderFor(int64_t account, const std::string &address);

private:
    struct Row {
        int64_t id = 0, account = 0, due = 0, updated = 0, tries = 0;
        std::string state, messageId, content;
        bool filed = false;
    };
    struct Job;

    Row row(int64_t id);
    std::vector<Row> rows(const std::string &where);
    std::string list();
    std::string open(int64_t id);
    std::string files(int64_t draft);
    int64_t save(int64_t id, const JsonObject &content);
    void setState(int64_t id, const std::string &state, int64_t due, const std::string &error = {}, const std::string &detail = {});
    void removeRow(int64_t id);
    std::string editMail(int64_t mail, const Finish &finish);
    std::string editMailNow(int64_t mail);
    std::string suggest(const std::string &text);
    std::string snippets();
    mime::Outgoing outgoing(const Row &row, bool leaving = true); // leaving: not a draft any more
    void putOnServer(const Row &row, bool remove);
    void changed(); // tells the UI and looks when the next one has to go
    void collect(); // on the quick thread: takes what is due
    void file(int64_t id); // on the quick thread: keeps a copy of what was sent
    void run();
    void deliver(const Job &job);

    Engine &engine_;
    std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<std::shared_ptr<Job>> jobs_;
    std::set<int64_t> filing_;
    int64_t next_ = 0; // when something has to go; 0 for nothing
    bool stopping_ = false;
    std::thread thread_;
};
