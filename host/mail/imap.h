#pragma once

#include "store.h"
#include "stream.h"

#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

// A piece of a server answer: a word or string, or a list of pieces.
struct Node {
    bool list = false;
    bool nil = false;
    std::string text;
    std::vector<Node> items;

    const Node &operator[](size_t index) const; // an empty node when there is none
};

namespace imap {
    std::vector<Node> parse(std::string_view line);
    std::string quote(std::string_view value);
    int64_t date(const std::string &value); // "17-Jul-2026 02:44:25 -0700" to ms since 1970
    std::string decodeFolderName(std::string_view modifiedUtf7);
    std::string encodeFolderName(std::string_view utf8);
    // Whether a server takes this as a label. Anything else could smuggle in a command.
    bool isKeyword(std::string_view text);
    std::vector<Part> parts(const Node &bodyStructure);
    // "1:4,7" to numbers and back.
    std::vector<int64_t> numbers(std::string_view set);
    std::string set(const std::vector<int64_t> &sorted);
}

// Speaks IMAP over one connection. Failures throw NetError.
class Imap {
public:
    explicit Imap(HANDLE stop) : stream_(stop) {}
    virtual ~Imap() = default;

    // token: the password is a token from a sign-in in the browser.
    virtual void connect(const Server &server, const std::string &user, const std::string &password, bool token = false);
    bool has(const std::string &capability) const { return capabilities_.contains(capability); }

    virtual std::vector<MailFolder> folders();
    // What the server wants in front of every folder of the user, like "INBOX.".
    virtual const std::string &prefix();
    virtual void createFolder(const std::string &path);
    virtual void renameFolder(const std::string &from, const std::string &to);
    virtual void deleteFolder(const std::string &path);
    virtual void subscribe(const std::string &path, bool on);

    struct Selected {
        int64_t uidValidity = 0;
        int64_t modSeq = 0; // 0 when the server does not keep track
        int64_t exists = 0;
        int64_t uidNext = 0;
        bool keywords = false; // the server stores labels we make up
    };

    virtual Selected select(const std::string &path);

    // since: "1-Jan-2026" or empty for everything.
    virtual std::set<int64_t> search(const std::string &since, const std::string &gmail = {}); // gmail: search terms of Gmail itself
    std::set<int64_t> searchText(const std::string &words); // anywhere in the mail
    std::set<int64_t> searchGmail(const std::string &terms); // as typed in the search box of Gmail
    virtual std::vector<int64_t> searchMessageId(const std::string &messageId);

    struct Item {
        int64_t uid = 0;
        bool hasFlags = false, unread = false, flagged = false;
        std::string labels; // sorted keywords in lower case, separated by spaces
        int64_t date = 0;
        std::string headers;
        std::vector<Part> parts;
        std::map<std::string, std::string> sections;
    };

    virtual void fetch(const std::string &uids, const std::string &what, const std::function<void(Item &)> &each);

    virtual void storeFlag(const std::string &uids, const char *flag, bool on);
    // Deletes mails for good. False when they could only be hidden, because the server
    // cannot leave alone what other programs marked.
    virtual bool expunge(const std::string &uids);
    // Old uid to new uid, as far as the server tells.
    virtual std::map<int64_t, int64_t> move(const std::string &uids, const std::string &path);
    virtual void copy(const std::string &uids, const std::string &path);
    // Puts a whole mail in a folder.
    // date: when it came in, in ms since 1970; 0 is now.
    virtual void append(const std::string &path, const std::string &flags, const std::string &mail, int64_t date = 0);

    // Returns when the server reports news, wake is set or the time is up. True on news.
    struct Quota {
        int64_t used = 0, limit = 0; // bytes; limit 0: unknown
    };
    virtual Quota quota();
    virtual std::set<std::string> subscribed(); // paths
    virtual bool idle(HANDLE wake, DWORD milliseconds);
    virtual void noop() { command("NOOP"); }
    virtual void logout();


protected:
    Stream stream_;
    std::set<int64_t> searchWith(const std::string &what, const std::string &terms);

    std::set<std::string> capabilities_;

private:
    using Handler = std::function<void(std::vector<Node> &)>;
    std::string command(const std::string &text, const Handler &untagged = {}, const char *failure = "server");
    std::string answer(const std::string &tag, const Handler &untagged, const char *failure);
    std::string response(); // one line with its literals
    void readCapabilities(const std::vector<Node> &nodes, size_t from);
    void askCapabilities();
    std::set<int64_t> searchFor(const std::string &criteria);

    std::optional<std::string> prefix_;
    std::vector<std::string> shared_; // where folders of others begin; filled together with prefix_
    int counter_ = 0;
    bool news_ = false; // the server mentioned a change in between other answers
};
