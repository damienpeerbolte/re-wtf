#pragma once

#include "imap.h"

class Store;

// An account that collects its mail over POP3. The server only hands over new mail; the folders are kept in
// the database here, and look to the rest of the app like those of an IMAP server.
class Pop3 : public Imap {
public:
    // Without a store it only signs in. leaveDays: how long mail stays on the server; 0 is for ever, -1 not at all.
    Pop3(HANDLE stop, Store *store, int64_t account, int leaveDays)
        : Imap(stop), stop_(stop), store_(store), account_(account), leaveDays_(leaveDays) {}

    void connect(const Server &server, const std::string &user, const std::string &password, bool token = false) override;
    std::vector<MailFolder> folders() override; // collects new mail first
    const std::string &prefix() override;
    void createFolder(const std::string &path) override;
    void renameFolder(const std::string &from, const std::string &to) override;
    void deleteFolder(const std::string &path) override;
    void subscribe(const std::string &, bool) override {}
    Selected select(const std::string &path) override;
    std::set<int64_t> search(const std::string &since, const std::string &gmail = {}) override;
    std::vector<int64_t> searchMessageId(const std::string &messageId) override;
    void fetch(const std::string &uids, const std::string &what, const std::function<void(Item &)> &each) override;
    void storeFlag(const std::string &uids, const char *flag, bool on) override;
    bool expunge(const std::string &uids) override;
    std::map<int64_t, int64_t> move(const std::string &uids, const std::string &path) override;
    void copy(const std::string &uids, const std::string &path) override;
    void append(const std::string &path, const std::string &flags, const std::string &mail, int64_t date = 0) override;
    Quota quota() override { return {}; }
    std::set<std::string> subscribed() override { return {}; }
    bool idle(HANDLE wake, DWORD milliseconds) override;
    void noop() override { collect(); }
    void logout() override {}

private:
    std::string ask(const std::string &command, const char *failure = "server");
    std::vector<std::string> list(const std::string &command);
    void signIn();
    void collect();
    std::vector<int64_t> picked(const std::string &uids);
    void keep(const std::string &path, const std::string &flags, const std::string &mail, int64_t date);

    HANDLE stop_;
    Store *store_;
    int64_t account_;
    int leaveDays_;
    Server server_;
    std::string user_, password_, path_ = "INBOX", none_;
};
