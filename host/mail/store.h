#pragma once

#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

struct sqlite3;
struct sqlite3_stmt;

struct MailFolder {
    int64_t id = 0;
    int64_t account = 0;
    std::string path; // as the server spells it
    std::string name; // readable, "/" between levels
    std::string role; // inbox, drafts, sent, archive, junk, trash or empty
    std::string delimiter = "/"; // what the server puts between levels of a path
    int64_t uidValidity = 0;
    int64_t modSeq = 0;
};

// One part of a mail as the server describes it; its data is fetched when needed.
struct Part {
    std::string section; // "1.2"
    std::string kind; // html, text, inline or attachment
    std::string mime;
    std::string charset;
    std::string encoding;
    std::string name;
    std::string contentId;
    int64_t size = 0;
};

struct Mail {
    int64_t id = 0;
    int64_t account = 0;
    int64_t folder = 0; // where the user sees it
    int64_t serverFolder = 0; // where the server still has it
    int64_t uid = 0; // 0 while a move is not confirmed yet
    std::string messageId;
    std::string subject;
    std::string fromName;
    std::string fromAddress;
    std::string to;
    std::string preview;
    std::string signals; // why this mail may be fake: codes separated by spaces
    std::string references; // ids of the mails it answers, separated by spaces
    std::string labels; // sorted IMAP keywords, separated by spaces
    std::string serverLabels;
    int64_t thread = 0; // mails with the same number are one conversation; 0 when not worked out yet
    int64_t date = 0; // ms since 1970
    bool unread = false, flagged = false, pinned = false;
    bool serverUnread = false, serverFlagged = false;
    bool toMe = false;
    bool mentioned = false; // the text calls the user by name with an @
    bool attachments = false;
    bool hasBody = false;
    bool bulk = false; // sent by a machine or to a list
    bool deleted = false; // the user deleted it for good, the server does not know yet
    int64_t snoozed = 0; // hidden until this time; below zero: it came back at that time
    int inference = 0; // what Microsoft made of it: 1 focused, 2 other, 0 unknown
    bool known = false; // not stored: add() found that we moved it here ourselves
    std::vector<Part> parts;
};

struct Body {
    std::string html;
    std::string text;
};

struct Attachment {
    int64_t id = 0;
    int64_t mail = 0;
    Part part;
    bool stored = false;
};

struct AccountRow {
    int64_t id = 0;
    std::string config; // JSON, without secrets
};

struct Change {
    int64_t id = 0;
    std::optional<int64_t> folder;
    std::optional<bool> unread, flagged, pinned;
    std::optional<std::string> labels;
    std::optional<int64_t> snoozed;
};

struct Category {
    int64_t id = 0;
    std::string name;
    std::string color;
    std::string keyword; // how the server knows it
};

struct SenderChoice {
    std::string address;
    bool focused = false;
};

// Where Microsoft put a mail in the inbox.
struct Sorted {
    std::string remote; // its id there
    std::string messageId; // empty: as before
    int place = 0; // like Mail::inference
    bool gone = false;
};

// A calendar, address book or task list.
struct Collection {
    int64_t id = 0, account = 0;
    std::string kind; // calendar, contacts, tasks
    std::string remote; // how the server knows it
    std::string name, color;
    std::string version; // changes when something in it changes; empty when the server does not say
};

struct PlanItem {
    int64_t id = 0, collection = 0;
    std::string remote, etag;
    std::string kind; // event, task, contact
    int64_t start = 0, end = 0;
    std::string data; // iCalendar or vCard
};

// The local copy of every mailbox. Usable from any thread.
class Store {
public:
    explicit Store(const std::string &path);
    ~Store();
    Store(const Store &) = delete;
    Store &operator=(const Store &) = delete;

    // Keeps other threads out while a change and the message about it have to stay together.
    std::unique_lock<std::recursive_mutex> hold() { return std::unique_lock(mutex_); }

    sqlite3 *database() { return db_; } // only while holding

    // All header fields of a mail as the server has them; empty when they are not here yet.
    std::string header(int64_t mail);
    void setHeader(int64_t mail, const std::string &data);

    std::vector<AccountRow> accounts();
    int64_t addAccount(const std::string &config);
    void setConfig(int64_t account, const std::string &config);
    void removeAccount(int64_t account);
    void setSecret(int64_t account, const std::string &purpose, const std::string &plain);
    std::string secret(int64_t account, const std::string &purpose);

    std::vector<MailFolder> folders(int64_t account);
    // Makes the folder list equal to the server's. Existing folders keep their id.
    // Returns the mails that went away with their folder.
    std::vector<int64_t> replaceFolders(int64_t account, const std::vector<MailFolder> &folders);
    // The folder and everything below it got another path; ids and mails stay.
    void renameFolder(const MailFolder &folder, const std::string &path);
    void setSyncState(int64_t folder, int64_t uidValidity, int64_t modSeq);

    // Without parts; newest first, strictly before (date, id).
    std::vector<Mail> page(int64_t beforeDate, int64_t beforeId, int limit);
    std::optional<Mail> mail(int64_t id);
    // uid -> mail id of what the server has in this folder.
    std::map<int64_t, int64_t> uids(int64_t folder);
    // Adds mails and fills in their ids. A mail moved here by us keeps its old id.
    // Older mails whose conversation changed because of it are added at the end.
    void add(std::vector<Mail> &mails);
    // uid -> mail id of mails stored before conversations existed.
    std::map<int64_t, int64_t> withoutThread(int64_t folder);
    // Fills in what those lack. Returns every mail that looks different now.
    std::vector<Mail> complete(const std::vector<Mail> &mails);
    std::vector<int64_t> clearFolder(int64_t folder);
    void remove(const std::vector<int64_t> &ids);
    // Mails we moved into this folder that the server did not give a uid for.
    std::vector<int64_t> unconfirmed(int64_t folder);

    // Applies what the user did. Returns the accounts that have something to send.
    std::vector<int64_t> change(const std::vector<Change> &changes);
    // Marks mails to be deleted for good. Only mails in the trash or junk folder count.
    // Returns the accounts that have something to send.
    std::vector<int64_t> markDeleted(const std::vector<int64_t> &ids);
    // Mails whose local state differs from the server's.
    std::vector<Mail> pending(int64_t account);
    // The server took a flag change.
    void confirmFlags(int64_t id, bool unread, bool flagged);
    void confirmLabels(int64_t id, const std::string &labels);
    // The server moved the mail; uid is 0 when it did not say where to.
    void confirmMove(int64_t id, int64_t folder, int64_t uid);
    // The server refused: show the mail as the server has it.
    void revert(int64_t id);
    // Flags from the server. Returns the mail when something changed.
    // labels is empty when the server does not keep keywords.
    std::optional<Mail> serverFlags(int64_t id, bool unread, bool flagged, const std::optional<std::string> &labels);

    std::vector<int64_t> withoutBody(int64_t account, int64_t since, int limit);
    void setBody(int64_t id, const Body &body, const std::string &preview, bool mentioned = false);
    // Mail with its text here that nobody looked through for the name of the user yet.
    std::vector<int64_t> unreadMentions(int64_t account, int limit);
    void setMentioned(int64_t id, bool mentioned);
    std::optional<Body> body(int64_t id);
    std::vector<Attachment> attachments(int64_t mail);
    std::optional<Attachment> attachment(int64_t id);
    std::string attachmentData(int64_t id);
    void setAttachmentData(int64_t id, const std::string &data);

    std::vector<int64_t> search(const std::string &words, int limit);

    std::vector<Category> categories();
    // id 0 adds one.
    void saveCategory(int64_t id, const std::string &name, const std::string &color);
    void removeCategory(int64_t id);

    std::vector<SenderChoice> focusSenders();
    void setFocus(const std::string &address, bool focused);

    // Where the next question about Focused and Other goes on; empty from the start.
    std::string sortingLink(int64_t account);
    void forgetSorting(int64_t account);
    // Stores a page of answers. Gives the mail that is sorted differently now.
    std::vector<Mail> sorted(int64_t account, const std::vector<Sorted> &places, const std::string &link);

    std::vector<Collection> collections(int64_t account);
    // Makes the list of one kind equal to the server's. Known ones keep their id, version and items.
    std::vector<Collection> replaceCollections(int64_t account, const std::string &kind, const std::vector<Collection> &list);
    std::optional<Collection> collection(int64_t id);
    // One on this computer, or behind the link in remote. Account 0.
    int64_t addCollection(const std::string &kind, const std::string &remote, const std::string &name, const std::string &color);
    std::optional<PlanItem> planItem(int64_t id);
    int64_t planItemId(int64_t collection, const std::string &remote); // 0 when it is not there
    std::vector<PlanItem> allItems(int64_t collection);
    void setVersion(int64_t collection, const std::string &version);
    std::map<std::string, std::string> knownItems(int64_t collection); // remote to etag
    void putItems(int64_t collection, const std::vector<PlanItem> &changed, const std::vector<std::string> &gone);
    // Events that overlap the time; tasks and contacts always all.
    std::vector<PlanItem> items(const std::string &kind, int64_t from, int64_t to);

    std::vector<std::string> imageSenders();
    void allowImages(const std::string &address);

private:
    void run(const char *sql);
    // Finds the conversation these message ids belong to, joining conversations when needed.
    int64_t threadOf(int64_t account, const std::string &messageId, const std::string &references, int64_t id,
                     std::set<int64_t> &changed);

    std::recursive_mutex mutex_;
    sqlite3 *db_ = nullptr;
};
