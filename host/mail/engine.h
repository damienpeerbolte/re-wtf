#pragma once

#include "store.h"
#include "stream.h"

#include <windows.h>

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <thread>

class AccountSync;
class Outbox;
class Organizer;
class Planner;
class PlannerSync;
struct AccountConfig;

namespace oauth {
    struct Provider;
    class Access;
}

// Keeps the local mailboxes equal to the servers and answers the UI.
class Engine {
public:
    struct Output {
        // All are called from background threads and must keep the order.
        std::function<void(std::string json)> event;
        std::function<void(std::function<void()>)> onMainThread;
        // Opens the browser of the user for a sign-in.
        std::function<void(std::string url)> browse;
    };

    using Done = std::function<void(bool ok, std::string json)>;

    struct File {
        std::string name;
        std::string data;
    };

    using FileDone = std::function<void(bool ok, std::string code, File file)>;

    Engine(const std::string &databasePath, Output output);
    ~Engine();
    Engine(const Engine &) = delete;
    Engine &operator=(const Engine &) = delete;

    // False when the name is not a mail query. done arrives on the main thread.
    // A failure is {"code":...,"detail":...}.
    bool query(const std::string &name, const std::string &payload, Done done);

    // An attachment, fetched when it is not here yet. done arrives on the main thread.
    void file(int64_t attachment, FileDone done);

    // Adds files to a draft. done gets the list of its files.
    void raw(int64_t mail, FileDone done); // the whole mail as it was sent
    void attach(int64_t draft, std::vector<File> files, Done done);

    static std::string failure(const NetError &error);
    // Name and address of everyone on a contact card.
    static std::vector<std::pair<std::string, std::string>> contactAddresses(const std::string &card);

private:
    friend class AccountSync;
    friend class Outbox;
    friend class Organizer;
    friend class PlannerSync;
    friend class Planner;

    struct Queue {
        std::deque<std::function<void()>> work;
        std::thread thread;
    };

    void post(Queue &queue, std::function<void()> work);
    void serve(Queue &queue);
    void start(const AccountRow &account);
    void emit(const std::string &json) const { output_.event(json); }
    std::string overview();
    void sortSoon(int64_t account); // new mail in the inbox
    void planned(int64_t account); // something in the calendar, contacts or tasks is different
    std::string signIn(const oauth::Provider &provider, const std::string &hint);
    // Tokens for a sign-in that was just done, or for a stored account. Empty for accounts with a password.
    std::shared_ptr<oauth::Access> accessFor(const AccountConfig &config, int64_t account, const std::string &handle);
    void sendMails();
    std::string readBody(int64_t id);
    std::string withPictures(int64_t mail, const std::string &html);
    // Copies mail to a folder of another account, one by one, with its date and flags.
    void transfer(std::shared_ptr<std::vector<int64_t>> ids, size_t at, const MailFolder &target, Done finish);
    // Mail from an Outlook data file goes to new folders on the server, a few at a time so other work can go in between.
    struct Import;
    void import(std::shared_ptr<Import> job);
    void imported(const std::shared_ptr<Import> &job, const std::string &problem);
    void unsubscribe(int64_t mail);
    std::string openSecure(const Mail &mail, const std::string &raw);
    AccountSync *syncOf(int64_t account); // only on the quick thread

    HANDLE stop_;
    Store store_;
    Output output_;
    std::mutex mutex_;
    std::condition_variable changed_;
    bool stopping_ = false;
    Queue quick_; // reads and writes the database
    Queue slow_; // finds and tests servers
    Queue web_; // waits for the browser, and looks for calendar servers
    // What came out of encrypted mail stays in memory and is never written to the database. Only on the quick thread.
    std::map<int64_t, File> opened_;
    int64_t lastOpened_ = int64_t(1) << 48; // far above the numbers of stored attachments
    std::map<int64_t, std::string> signers_; // certificates, by mail
    HANDLE cancel_; // the sign-in that is going on
    struct Fresh {
        std::string secret, refreshToken;
    };
    std::mutex freshMutex_;
    std::map<std::string, Fresh> fresh_; // sign-ins that are not saved yet; the UI only gets the key
    std::map<int64_t, std::unique_ptr<AccountSync>> accounts_; // only on the quick thread
    std::map<int64_t, std::unique_ptr<PlannerSync>> planners_; // same
    std::atomic<bool> importing_ = false, stopImport_ = false;
    std::unique_ptr<Outbox> outbox_;
    std::unique_ptr<Organizer> organizer_;
    std::unique_ptr<Planner> planner_;
};
