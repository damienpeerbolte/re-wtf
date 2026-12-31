#pragma once

#include "imap.h"
#include "oauth.h"

#include <windows.h>

#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

class Engine;

struct AccountConfig {
    std::string address, name;
    Server imap, smtp;
    std::string imapUser, smtpUser;
    bool pop = false; // POP3 instead of IMAP
    int sievePort = 0; // filters on the server; 0 is the usual port
    int leaveDays = 0; // POP3: how long mail stays on the server; 0 is for ever, -1 not at all
    int days = 0; // how far back; 0 is everything
    int offlineDays = 30; // mail this recent is downloaded completely
    int pollMinutes = 0; // 0 listens for new mail
    bool paused = false;
    std::vector<std::string> parts; // what comes along besides mail: calendar, contacts, tasks
    std::string caldav, carddav, davUser, davCertificate;
    std::optional<oauth::Provider> signIn; // instead of a password

    static AccountConfig parse(const std::string &json);
};

// Everything that happens on the network for one account, on its own thread.
class AccountSync {
public:
    // access is empty for accounts with a password.
    AccountSync(Engine &engine, int64_t id, AccountConfig config, std::shared_ptr<oauth::Access> access);
    ~AccountSync();
    AccountSync(const AccountSync &) = delete;
    AccountSync &operator=(const AccountSync &) = delete;

    // Work that needs the connection and goes before everything else.
    // failed is called instead when there is no connection.
    void urgent(std::function<void(Imap &)> work, std::function<void(const NetError &)> failed);
    void sendSoon();
    void syncSoon();
    std::string status(); // the last status event

    void fetchBody(Imap &imap, int64_t mail);
    std::string fetchPart(Imap &imap, const Attachment &attachment);
    // Folder work; only from urgent. parent 0 is the top level.
    int64_t createFolder(Imap &imap, int64_t parent, const std::string &name);
    void renameFolder(Imap &imap, int64_t id, int64_t parent, const std::string &name);
    // Everything in it goes to the trash first.
    void deleteFolder(Imap &imap, int64_t id);
    void copyMails(Imap &imap, const std::vector<int64_t> &ids, int64_t target);
    // Mail on this computer that Gmail finds. Like Gmail itself it leaves out spam and trash.
    // By the server; gives what is here as well.
    std::vector<int64_t> searchServer(Imap &imap, const std::string &terms, bool gmail, int64_t only = 0);

    const AccountConfig &config() const { return config_; }
    std::shared_ptr<oauth::Access> access() const { return access_; }

    // These run in urgent work.
    void fetchHeader(Imap &imap, int64_t mail);
    std::string fetchRaw(Imap &imap, int64_t mail); // the whole mail as it was sent
    // Replaces the copy of a draft on the server; without data it is only removed.
    void putDraft(Imap &imap, const std::string &messageId, const std::string &data);
    void putSent(Imap &imap, const std::string &messageId, const std::string &data);
    void markAnswered(Imap &imap, int64_t mail, const char *flag);

private:
    struct Urgent {
        std::function<void(Imap &)> work;
        std::function<void(const NetError &)> failed;
    };

    void run();
    void connect(Imap &imap);
    void session();
    void serveUrgent(Imap &imap);
    void sendChanges(Imap &imap);
    void sendFlag(Imap &imap, const std::vector<Mail> &mails, bool seen);
    void sendLabels(Imap &imap, const std::vector<Mail> &mails);
    void sendMoves(Imap &imap, const std::vector<Mail> &mails);
    void sendDeletions(Imap &imap, const std::vector<Mail> &mails);
    void refused(const std::vector<Mail> &mails);
    void refreshFolders(Imap &imap);
    MailFolder folderOf(int64_t id);
    std::string pathFor(Imap &imap, int64_t parent, const std::string &name);
    void emptyIntoTrash(Imap &imap, const MailFolder &folder, const MailFolder &trash);
    void openInbox(Imap &imap);
    void syncFolders(Imap &imap);
    void syncFolder(Imap &imap, MailFolder folder);
    void syncFlags(Imap &imap, const MailFolder &folder, const Imap::Selected &selected);
    void findConversations(Imap &imap, const MailFolder &folder);
    void downloadBodies(Imap &imap);
    bool mentions(const Body &body) const;
    void findMentions();
    Mail toMail(const Imap::Item &item, const MailFolder &folder) const;
    const Imap::Selected &open(Imap &imap, int64_t folder, bool again = false);
    void setStatus(const std::string &state, const std::string &extra = {});
    void failUrgent(const NetError &error);

    Engine &engine_;
    const int64_t id_;
    const AccountConfig config_;
    const std::shared_ptr<oauth::Access> access_;
    HANDLE stop_, wake_;
    std::mutex mutex_;
    std::deque<Urgent> urgent_;
    bool sendAsked_ = true, syncAsked_ = true;
    std::string status_;
    // Only on the sync thread.
    int64_t opened_ = 0;
    Imap::Selected selected_;
    int64_t inboxExists_ = 0, inboxNext_ = 0, inboxModSeq_ = 0; // when the inbox was last looked through
    std::map<int64_t, int64_t> lastNext_; // by folder: the first uid not seen yet
    std::set<int64_t> stale_; // folders to look at again after a move
    int attempts_ = 0;
    std::thread thread_;
};
