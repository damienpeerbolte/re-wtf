#include "store.h"

#include "secret.h"
#include "sql.h"
#include "text.h"

#include <algorithm>
#include <set>
#include <stdexcept>

using sql::Query;
using sql::Transaction;
using sql::failed;

namespace {
    constexpr const char *kSchema = R"(
        CREATE TABLE accounts(id INTEGER PRIMARY KEY AUTOINCREMENT, config TEXT NOT NULL);
        CREATE TABLE secrets(account INTEGER REFERENCES accounts ON DELETE CASCADE, purpose TEXT, data BLOB,
            PRIMARY KEY(account, purpose));
        CREATE TABLE folders(id INTEGER PRIMARY KEY AUTOINCREMENT,
            account INTEGER NOT NULL REFERENCES accounts ON DELETE CASCADE,
            path TEXT NOT NULL, name TEXT NOT NULL, role TEXT NOT NULL,
            uid_validity INTEGER NOT NULL DEFAULT 0, mod_seq INTEGER NOT NULL DEFAULT 0, UNIQUE(account, path));
        CREATE TABLE mails(id INTEGER PRIMARY KEY AUTOINCREMENT,
            account INTEGER NOT NULL REFERENCES accounts ON DELETE CASCADE,
            folder INTEGER NOT NULL, server_folder INTEGER NOT NULL, uid INTEGER NOT NULL,
            message_id TEXT NOT NULL, subject TEXT NOT NULL, from_name TEXT NOT NULL, from_address TEXT NOT NULL,
            recipients TEXT NOT NULL, preview TEXT NOT NULL, signals TEXT NOT NULL, date INTEGER NOT NULL,
            unread INTEGER NOT NULL, flagged INTEGER NOT NULL, pinned INTEGER NOT NULL DEFAULT 0,
            server_unread INTEGER NOT NULL, server_flagged INTEGER NOT NULL,
            to_me INTEGER NOT NULL, attachments INTEGER NOT NULL, has_body INTEGER NOT NULL DEFAULT 0);
        CREATE INDEX mails_uid ON mails(server_folder, uid);
        CREATE INDEX mails_date ON mails(date, id);
        CREATE INDEX mails_pending ON mails(account)
            WHERE folder <> server_folder OR unread <> server_unread OR flagged <> server_flagged;
        CREATE TABLE parts(id INTEGER PRIMARY KEY AUTOINCREMENT,
            mail INTEGER NOT NULL REFERENCES mails ON DELETE CASCADE,
            section TEXT, kind TEXT, mime TEXT, charset TEXT, encoding TEXT, name TEXT, content_id TEXT,
            size INTEGER, data BLOB);
        CREATE INDEX parts_mail ON parts(mail);
        CREATE TABLE bodies(mail INTEGER PRIMARY KEY REFERENCES mails ON DELETE CASCADE, html TEXT, text TEXT);
        CREATE VIRTUAL TABLE words USING fts5(subject, people, body, content='', contentless_delete=1,
            tokenize='unicode61 remove_diacritics 2');
        CREATE TRIGGER mails_gone AFTER DELETE ON mails BEGIN DELETE FROM words WHERE rowid = old.id; END;
        CREATE TABLE image_senders(address TEXT PRIMARY KEY);
        PRAGMA user_version = 1;
    )";

    // Conversations, categories, focused inbox and deleting for good.
    // mod_seq goes back to 0 so the keywords of known mails are read once.
    constexpr const char *kSchema2 = R"(
        ALTER TABLE folders ADD COLUMN delimiter TEXT NOT NULL DEFAULT '/';
        UPDATE folders SET mod_seq = 0;
        ALTER TABLE mails ADD COLUMN refs TEXT NOT NULL DEFAULT '';
        ALTER TABLE mails ADD COLUMN labels TEXT NOT NULL DEFAULT '';
        ALTER TABLE mails ADD COLUMN server_labels TEXT NOT NULL DEFAULT '';
        ALTER TABLE mails ADD COLUMN thread INTEGER NOT NULL DEFAULT 0;
        ALTER TABLE mails ADD COLUMN bulk INTEGER NOT NULL DEFAULT 0;
        ALTER TABLE mails ADD COLUMN deleted INTEGER NOT NULL DEFAULT 0;
        CREATE INDEX mails_thread ON mails(thread);
        DROP INDEX mails_pending;
        CREATE INDEX mails_pending ON mails(account) WHERE folder <> server_folder OR unread <> server_unread
            OR flagged <> server_flagged OR labels <> server_labels OR deleted <> 0;
        CREATE TABLE threads(account INTEGER NOT NULL REFERENCES accounts ON DELETE CASCADE,
            message_id TEXT NOT NULL, thread INTEGER NOT NULL, PRIMARY KEY(account, message_id)) WITHOUT ROWID;
        CREATE INDEX threads_thread ON threads(thread);
        CREATE TABLE categories(id INTEGER PRIMARY KEY AUTOINCREMENT, name TEXT NOT NULL, color TEXT NOT NULL,
            keyword TEXT NOT NULL UNIQUE);
        INSERT INTO categories(name, color, keyword) VALUES('Important', 'red', '$label1'), ('Work', 'orange', '$label2'),
            ('Personal', 'green', '$label3'), ('To do', 'blue', '$label4'), ('Later', 'purple', '$label5');
        CREATE TABLE focus_senders(address TEXT PRIMARY KEY, focused INTEGER NOT NULL);
        PRAGMA user_version = 2;
    )";

    // Calendars, contacts and tasks.
    constexpr const char *kSchema3 = R"(
        CREATE TABLE collections(id INTEGER PRIMARY KEY AUTOINCREMENT,
            account INTEGER NOT NULL REFERENCES accounts ON DELETE CASCADE, kind TEXT NOT NULL, remote TEXT NOT NULL,
            name TEXT NOT NULL, color TEXT NOT NULL, version TEXT NOT NULL DEFAULT '', UNIQUE(account, kind, remote));
        CREATE TABLE items(id INTEGER PRIMARY KEY AUTOINCREMENT,
            collection INTEGER NOT NULL REFERENCES collections ON DELETE CASCADE, remote TEXT NOT NULL,
            etag TEXT NOT NULL, kind TEXT NOT NULL, starts INTEGER NOT NULL, ends INTEGER NOT NULL, data TEXT NOT NULL,
            UNIQUE(collection, remote));
        CREATE INDEX items_time ON items(kind, starts);
        PRAGMA user_version = 3;
    )";

    // Calendars and lists that live on this computer or behind a link, and what was done with reminders.
    // Everything is fetched again: more of it is kept now.
    constexpr const char *kSchema6 = R"(
        CREATE TABLE collections2(id INTEGER PRIMARY KEY AUTOINCREMENT,
            account INTEGER REFERENCES accounts ON DELETE CASCADE, kind TEXT NOT NULL, remote TEXT NOT NULL,
            name TEXT NOT NULL, color TEXT NOT NULL, version TEXT NOT NULL DEFAULT '', UNIQUE(account, kind, remote));
        INSERT INTO collections2 SELECT id, account, kind, remote, name, color, '' FROM collections;
        DROP TABLE items;
        DROP TABLE collections;
        ALTER TABLE collections2 RENAME TO collections;
        CREATE TABLE items(id INTEGER PRIMARY KEY AUTOINCREMENT,
            collection INTEGER NOT NULL REFERENCES collections ON DELETE CASCADE, remote TEXT NOT NULL,
            etag TEXT NOT NULL, kind TEXT NOT NULL, starts INTEGER NOT NULL, ends INTEGER NOT NULL, data TEXT NOT NULL,
            UNIQUE(collection, remote));
        CREATE INDEX items_time ON items(kind, starts);
        CREATE TABLE alarms(item INTEGER NOT NULL REFERENCES items ON DELETE CASCADE, at INTEGER NOT NULL,
            again INTEGER NOT NULL, PRIMARY KEY(item, at));
        INSERT INTO collections(account, kind, remote, name, color) VALUES(NULL, 'calendar', '', '', '');
        INSERT INTO collections(account, kind, remote, name, color) VALUES(NULL, 'contacts', '', '', '');
        INSERT INTO collections(account, kind, remote, name, color) VALUES(NULL, 'tasks', '', '', '');
        PRAGMA user_version = 6;
    )";

    // Writing: drafts and mail that waits to be sent, with signatures and other texts to reuse.
    constexpr const char *kSchema4 = R"(
        CREATE TABLE headers(mail INTEGER PRIMARY KEY REFERENCES mails ON DELETE CASCADE, data TEXT NOT NULL);
        CREATE TABLE outbox(id INTEGER PRIMARY KEY AUTOINCREMENT,
            account INTEGER NOT NULL REFERENCES accounts ON DELETE CASCADE, state TEXT NOT NULL, due INTEGER NOT NULL DEFAULT 0,
            updated INTEGER NOT NULL, message_id TEXT NOT NULL, subject TEXT NOT NULL, recipients TEXT NOT NULL,
            content TEXT NOT NULL, error TEXT NOT NULL DEFAULT '', detail TEXT NOT NULL DEFAULT '',
            tries INTEGER NOT NULL DEFAULT 0, filed INTEGER NOT NULL DEFAULT 0);
        CREATE TABLE outbox_files(id INTEGER PRIMARY KEY AUTOINCREMENT,
            draft INTEGER NOT NULL REFERENCES outbox ON DELETE CASCADE, name TEXT NOT NULL, mime TEXT NOT NULL, data BLOB NOT NULL);
        CREATE INDEX outbox_files_draft ON outbox_files(draft);
        CREATE TABLE snippets(id INTEGER PRIMARY KEY AUTOINCREMENT, kind TEXT NOT NULL, name TEXT NOT NULL,
            subject TEXT NOT NULL, html TEXT NOT NULL);
        CREATE TABLE people(address TEXT PRIMARY KEY, name TEXT NOT NULL, uses INTEGER NOT NULL, last INTEGER NOT NULL);
        PRAGMA user_version = 4;
    )";

    // Keeping order: snoozed mail, what the user set up, and what the app remembers for that.
    constexpr const char *kSchema5 = R"(
        ALTER TABLE mails ADD COLUMN snoozed INTEGER NOT NULL DEFAULT 0;
        CREATE INDEX mails_snoozed ON mails(snoozed) WHERE snoozed > 0;
        CREATE TABLE lists(id INTEGER PRIMARY KEY AUTOINCREMENT, kind TEXT NOT NULL, position INTEGER NOT NULL, data TEXT NOT NULL);
        CREATE TABLE verdicts(address TEXT PRIMARY KEY, verdict TEXT NOT NULL);
        CREATE TABLE ignored(thread INTEGER PRIMARY KEY);
        CREATE TABLE replied(account INTEGER NOT NULL REFERENCES accounts ON DELETE CASCADE, address TEXT NOT NULL,
            at INTEGER NOT NULL, PRIMARY KEY(account, address)) WITHOUT ROWID;
        CREATE TABLE box_folders(account INTEGER NOT NULL REFERENCES accounts ON DELETE CASCADE, path TEXT NOT NULL,
            PRIMARY KEY(account, path)) WITHOUT ROWID;
        CREATE TABLE box_mails(uid INTEGER PRIMARY KEY AUTOINCREMENT, account INTEGER NOT NULL REFERENCES accounts ON DELETE CASCADE,
            path TEXT NOT NULL, seen INTEGER NOT NULL, flagged INTEGER NOT NULL, labels TEXT NOT NULL DEFAULT '',
            date INTEGER NOT NULL, message_id TEXT NOT NULL, data BLOB NOT NULL);
        CREATE INDEX box_mails_path ON box_mails(account, path);
        CREATE TABLE box_seen(account INTEGER NOT NULL REFERENCES accounts ON DELETE CASCADE, uidl TEXT NOT NULL,
            at INTEGER NOT NULL, PRIMARY KEY(account, uidl)) WITHOUT ROWID;
        PRAGMA user_version = 5;
    )";

    // Focused or Other as Microsoft sorted it. Kept apart from the mail: either may come in first.
    constexpr const char *kSchema7 = R"(
        CREATE TABLE inference(account INTEGER NOT NULL REFERENCES accounts ON DELETE CASCADE, remote TEXT NOT NULL,
            message_id TEXT NOT NULL, place INTEGER NOT NULL, PRIMARY KEY(account, remote)) WITHOUT ROWID;
        CREATE INDEX inference_message ON inference(account, message_id);
        CREATE TABLE inference_state(account INTEGER PRIMARY KEY REFERENCES accounts ON DELETE CASCADE, link TEXT NOT NULL);
        CREATE INDEX mails_message ON mails(account, message_id);
        PRAGMA user_version = 7;
    )";

    // Whether the text calls the user by name with an @. NULL: not looked at yet.
    constexpr const char *kSchema8 = R"(
        ALTER TABLE mails ADD COLUMN mentioned INTEGER;
        PRAGMA user_version = 8;
    )";

    // What each mail is according to the receipts drawer. An empty kind: looked at, nothing found.
    constexpr const char *kSchema9 = R"(
        CREATE TABLE receipts(mail INTEGER PRIMARY KEY REFERENCES mails ON DELETE CASCADE,
            kind TEXT NOT NULL, cents INTEGER NOT NULL, currency TEXT NOT NULL);
        PRAGMA user_version = 9;
    )";

    constexpr const char *kMailColumns =
        "id, account, folder, server_folder, uid, message_id, subject, from_name, from_address, recipients, preview, "
        "date, unread, flagged, pinned, server_unread, server_flagged, to_me, attachments, has_body, signals, "
        "refs, labels, server_labels, thread, bulk, deleted, snoozed, "
        "(SELECT place FROM inference i WHERE i.account = mails.account AND i.message_id = mails.message_id LIMIT 1), "
        "ifnull(mentioned, 0)";

    Mail readMail(const Query &row) {
        Mail mail;
        mail.id = row.number(0);
        mail.account = row.number(1);
        mail.folder = row.number(2);
        mail.serverFolder = row.number(3);
        mail.uid = row.number(4);
        mail.messageId = row.string(5);
        mail.subject = row.string(6);
        mail.fromName = row.string(7);
        mail.fromAddress = row.string(8);
        mail.to = row.string(9);
        mail.preview = row.string(10);
        mail.date = row.number(11);
        mail.unread = row.flag(12);
        mail.flagged = row.flag(13);
        mail.pinned = row.flag(14);
        mail.serverUnread = row.flag(15);
        mail.serverFlagged = row.flag(16);
        mail.toMe = row.flag(17);
        mail.attachments = row.flag(18);
        mail.hasBody = row.flag(19);
        mail.signals = row.string(20);
        mail.references = row.string(21);
        mail.labels = row.string(22);
        mail.serverLabels = row.string(23);
        mail.thread = row.number(24);
        mail.bulk = row.flag(25);
        mail.deleted = row.flag(26);
        mail.snoozed = row.number(27);
        mail.inference = int(row.number(28));
        mail.mentioned = row.flag(29);
        return mail;
    }

    constexpr const char *kPartColumns =
        "id, mail, section, kind, mime, charset, encoding, name, content_id, size, data IS NOT NULL";

    Attachment readPart(const Query &row) {
        Attachment result;
        result.id = row.number(0);
        result.mail = row.number(1);
        result.part = {row.string(2), row.string(3), row.string(4), row.string(5),
                       row.string(6), row.string(7), row.string(8), row.number(9)};
        result.stored = row.flag(10);
        return result;
    }

    std::string people(const Mail &mail) { return mail.fromName + " " + mail.fromAddress + " " + mail.to; }
}

Store::Store(const std::string &path) {
    if (sqlite3_open_v2(path.c_str(), &db_, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX,
                        nullptr) != SQLITE_OK) {
        const std::string reason = db_ ? sqlite3_errmsg(db_) : "out of memory";
        sqlite3_close(db_);
        throw std::runtime_error("database: " + reason);
    }
    sqlite3_busy_timeout(db_, 5000);
    run("PRAGMA journal_mode = WAL; PRAGMA synchronous = NORMAL; PRAGMA foreign_keys = ON; PRAGMA secure_delete = ON;");
    Query version(db_, "PRAGMA user_version");
    version.next();
    const int64_t found = version.number(0);
    version.next();
    if (found < 9) {
        Transaction transaction(db_);
        if (found < 1) run(kSchema);
        if (found < 2) run(kSchema2);
        if (found < 3) run(kSchema3);
        if (found < 4) run(kSchema4);
        if (found < 5) run(kSchema5);
        if (found < 6) run(kSchema6);
        if (found < 7) run(kSchema7);
        if (found < 8) run(kSchema8);
        run(kSchema9);
        transaction.done();
    }
}

Store::~Store() { sqlite3_close(db_); }

void Store::run(const char *sql) {
    if (sqlite3_exec(db_, sql, nullptr, nullptr, nullptr) != SQLITE_OK) failed(db_);
}

std::string Store::header(int64_t mail) {
    std::lock_guard lock(mutex_);
    Query row(db_, "SELECT data FROM headers WHERE mail = ?");
    return row.with(mail).next() ? row.string(0) : std::string();
}

void Store::setHeader(int64_t mail, const std::string &data) {
    std::lock_guard lock(mutex_);
    Query(db_, "INSERT OR REPLACE INTO headers(mail, data) SELECT id, ?2 FROM mails WHERE id = ?1").with(mail, data).run();
}

std::vector<AccountRow> Store::accounts() {
    std::lock_guard lock(mutex_);
    std::vector<AccountRow> result;
    for (Query row(db_, "SELECT id, config FROM accounts ORDER BY id"); row.next();) {
        result.push_back({row.number(0), row.string(1)});
    }
    return result;
}

int64_t Store::addAccount(const std::string &config) {
    std::lock_guard lock(mutex_);
    Query(db_, "INSERT INTO accounts(config) VALUES(?)").with(config).run();
    return sqlite3_last_insert_rowid(db_);
}

void Store::setConfig(int64_t account, const std::string &config) {
    std::lock_guard lock(mutex_);
    Query(db_, "UPDATE accounts SET config = ? WHERE id = ?").with(config, account).run();
}

void Store::removeAccount(int64_t account) {
    std::lock_guard lock(mutex_);
    Transaction transaction(db_);
    Query(db_, "DELETE FROM mails WHERE account = ?").with(account).run();
    Query(db_, "DELETE FROM accounts WHERE id = ?").with(account).run();
    transaction.done();
    sqlite3_exec(db_, "PRAGMA wal_checkpoint(TRUNCATE)", nullptr, nullptr, nullptr);
}

void Store::setSecret(int64_t account, const std::string &purpose, const std::string &plain) {
    const std::string data = secret::protect(plain);
    std::lock_guard lock(mutex_);
    Query(db_, "INSERT OR REPLACE INTO secrets VALUES(?, ?, CAST(? AS BLOB))").with(account, purpose, data).run();
}

std::string Store::secret(int64_t account, const std::string &purpose) {
    std::lock_guard lock(mutex_);
    Query row(db_, "SELECT data FROM secrets WHERE account = ? AND purpose = ?");
    return row.with(account, purpose).next() ? secret::reveal(row.string(0)) : std::string();
}

std::vector<MailFolder> Store::folders(int64_t account) {
    std::lock_guard lock(mutex_);
    std::vector<MailFolder> result;
    Query row(db_, "SELECT id, account, path, name, role, delimiter, uid_validity, mod_seq FROM folders WHERE account = ? ORDER BY id");
    for (row.with(account); row.next();) {
        result.push_back({row.number(0), row.number(1), row.string(2), row.string(3), row.string(4),
                          row.string(5), row.number(6), row.number(7)});
    }
    return result;
}

std::vector<int64_t> Store::replaceFolders(int64_t account, const std::vector<MailFolder> &folders) {
    std::lock_guard lock(mutex_);
    Transaction transaction(db_);
    std::vector<int64_t> gone;
    std::set<std::string> kept;
    Query upsert(db_, "INSERT INTO folders(account, path, name, role, delimiter) VALUES(?, ?, ?, ?, ?) "
                      "ON CONFLICT(account, path) DO UPDATE SET name = excluded.name, role = excluded.role, "
                      "delimiter = excluded.delimiter");
    for (const MailFolder &folder: folders) {
        upsert.with(account, folder.path, folder.name, folder.role, folder.delimiter).run();
        kept.insert(folder.path);
    }
    for (const MailFolder &old: this->folders(account)) {
        if (kept.contains(old.path)) continue;
        Query lost(db_, "SELECT id FROM mails WHERE server_folder = ?");
        for (lost.with(old.id); lost.next();) gone.push_back(lost.number(0));
        Query(db_, "DELETE FROM mails WHERE server_folder = ?").with(old.id).run();
        Query(db_, "UPDATE mails SET folder = server_folder WHERE folder = ?").with(old.id).run();
        Query(db_, "DELETE FROM folders WHERE id = ?").with(old.id).run();
    }
    transaction.done();
    return gone;
}

void Store::renameFolder(const MailFolder &folder, const std::string &path) {
    std::lock_guard lock(mutex_);
    Transaction transaction(db_);
    Query update(db_, "UPDATE folders SET path = ? WHERE id = ?");
    const std::string below = folder.path + folder.delimiter;
    for (const MailFolder &entry: folders(folder.account)) {
        if (entry.id == folder.id) update.with(path, entry.id).run();
        else if (!folder.delimiter.empty() && entry.path.starts_with(below)) update.with(path + entry.path.substr(folder.path.size()), entry.id).run();
    }
    transaction.done();
}

void Store::setSyncState(int64_t folder, int64_t uidValidity, int64_t modSeq) {
    std::lock_guard lock(mutex_);
    Query(db_, "UPDATE folders SET uid_validity = ?, mod_seq = ? WHERE id = ?").with(uidValidity, modSeq, folder).run();
}

std::vector<Mail> Store::page(int64_t beforeDate, int64_t beforeId, int limit) {
    std::lock_guard lock(mutex_);
    std::vector<Mail> result;
    Query row(db_, std::string("SELECT ") + kMailColumns +
                   " FROM mails WHERE (date, id) < (?, ?) AND deleted = 0 ORDER BY date DESC, id DESC LIMIT ?");
    for (row.with(beforeDate, beforeId, limit); row.next();) result.push_back(readMail(row));
    return result;
}

std::optional<Mail> Store::mail(int64_t id) {
    std::lock_guard lock(mutex_);
    Query row(db_, std::string("SELECT ") + kMailColumns + " FROM mails WHERE id = ?");
    if (!row.with(id).next()) return std::nullopt;
    Mail mail = readMail(row);
    for (Attachment &part: attachments(id)) mail.parts.push_back(std::move(part.part));
    return mail;
}

std::map<int64_t, int64_t> Store::uids(int64_t folder) {
    std::lock_guard lock(mutex_);
    std::map<int64_t, int64_t> result;
    Query row(db_, "SELECT uid, id FROM mails WHERE server_folder = ? AND uid > 0");
    for (row.with(folder); row.next();) result.emplace(row.number(0), row.number(1));
    return result;
}

void Store::add(std::vector<Mail> &mails) {
    std::lock_guard lock(mutex_);
    Transaction transaction(db_);
    Query moved(db_, "SELECT id FROM mails WHERE server_folder = ? AND uid = 0 AND message_id = ? AND message_id <> ''");
    Query claim(db_, "UPDATE mails SET uid = ? WHERE id = ?");
    Query insert(db_, "INSERT INTO mails(account, folder, server_folder, uid, message_id, subject, from_name, "
                      "from_address, recipients, preview, date, unread, flagged, server_unread, server_flagged, to_me, "
                      "attachments, signals, refs, labels, server_labels, bulk) "
                      "VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)");
    Query thread(db_, "UPDATE mails SET thread = ? WHERE id = ?");
    Query part(db_, "INSERT INTO parts(mail, section, kind, mime, charset, encoding, name, content_id, size) "
                    "VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?)");
    Query words(db_, "INSERT INTO words(rowid, subject, people, body) VALUES(?, ?, ?, '')");
    Query place(db_, "SELECT place FROM inference WHERE account = ? AND message_id = ? LIMIT 1");
    std::set<int64_t> changed;
    for (Mail &mail: mails) {
        if (moved.with(mail.serverFolder, mail.messageId).next()) {
            const int64_t id = moved.number(0);
            claim.with(mail.uid, id).run();
            serverFlags(id, mail.serverUnread, mail.serverFlagged, mail.serverLabels);
            mail = *this->mail(id);
            mail.known = true;
            continue;
        }
        insert.with(mail.account, mail.folder, mail.serverFolder, mail.uid, mail.messageId, mail.subject, mail.fromName,
                    mail.fromAddress, mail.to, mail.preview, mail.date, mail.unread, mail.flagged, mail.serverUnread,
                    mail.serverFlagged, mail.toMe, mail.attachments, mail.signals, mail.references, mail.labels,
                    mail.serverLabels, mail.bulk).run();
        mail.id = sqlite3_last_insert_rowid(db_);
        mail.thread = threadOf(mail.account, mail.messageId, mail.references, mail.id, changed);
        thread.with(mail.thread, mail.id).run();
        for (const Part &p: mail.parts) {
            part.with(mail.id, p.section, p.kind, p.mime, p.charset, p.encoding, p.name, p.contentId, p.size).run();
        }
        words.with(mail.id, mail.subject, people(mail)).run();
        if (place.with(mail.account, mail.messageId).next()) mail.inference = int(place.number(0));
    }
    for (Mail &mail: mails) {
        if (changed.erase(mail.id)) mail = *this->mail(mail.id);
    }
    for (const int64_t id: changed) mails.push_back(*this->mail(id));
    transaction.done();
}

int64_t Store::threadOf(int64_t account, const std::string &messageId, const std::string &references, int64_t id,
                        std::set<int64_t> &changed) {
    std::set<std::string> ids;
    if (!messageId.empty()) ids.insert(messageId);
    for (size_t start = 0; start < references.size();) {
        const size_t end = std::min(references.find(' ', start), references.size());
        if (end > start) ids.insert(references.substr(start, end - start));
        start = end + 1;
    }
    std::set<int64_t> threads;
    Query find(db_, "SELECT thread FROM threads WHERE account = ? AND message_id = ?");
    for (const std::string &one: ids) {
        if (find.with(account, one).next()) threads.insert(find.number(0));
    }
    const int64_t result = threads.empty() ? id : *threads.begin();
    for (const int64_t other: threads) {
        if (other == result) continue;
        Query members(db_, "SELECT id FROM mails WHERE thread = ?");
        for (members.with(other); members.next();) changed.insert(members.number(0));
        Query(db_, "UPDATE mails SET thread = ? WHERE thread = ?").with(result, other).run();
        Query(db_, "UPDATE threads SET thread = ? WHERE thread = ?").with(result, other).run();
        Query(db_, "UPDATE OR REPLACE ignored SET thread = ? WHERE thread = ?").with(result, other).run();
    }
    Query remember(db_, "INSERT OR IGNORE INTO threads VALUES(?, ?, ?)");
    for (const std::string &one: ids) remember.with(account, one, result).run();
    return result;
}

std::map<int64_t, int64_t> Store::withoutThread(int64_t folder) {
    std::lock_guard lock(mutex_);
    std::map<int64_t, int64_t> result;
    Query row(db_, "SELECT uid, id FROM mails WHERE thread = 0 AND server_folder = ? AND uid > 0");
    for (row.with(folder); row.next();) result.emplace(row.number(0), row.number(1));
    return result;
}

std::vector<Mail> Store::complete(const std::vector<Mail> &mails) {
    std::lock_guard lock(mutex_);
    Transaction transaction(db_);
    std::set<int64_t> changed;
    Query update(db_, "UPDATE mails SET refs = ?, bulk = ?, thread = ? WHERE id = ?");
    for (const Mail &mail: mails) {
        const std::optional<Mail> known = this->mail(mail.id);
        if (!known) continue;
        const int64_t thread = threadOf(known->account, known->messageId, mail.references, mail.id, changed);
        update.with(mail.references, mail.bulk, thread, mail.id).run();
        changed.insert(mail.id);
    }
    std::vector<Mail> result;
    for (const int64_t id: changed) result.push_back(*this->mail(id));
    transaction.done();
    return result;
}

std::vector<int64_t> Store::clearFolder(int64_t folder) {
    std::lock_guard lock(mutex_);
    std::vector<int64_t> ids;
    Query row(db_, "SELECT id FROM mails WHERE server_folder = ?");
    for (row.with(folder); row.next();) ids.push_back(row.number(0));
    remove(ids);
    return ids;
}

void Store::remove(const std::vector<int64_t> &ids) {
    std::lock_guard lock(mutex_);
    Transaction transaction(db_);
    Query gone(db_, "DELETE FROM mails WHERE id = ?");
    for (const int64_t id: ids) gone.with(id).run();
    transaction.done();
}

std::vector<int64_t> Store::unconfirmed(int64_t folder) {
    std::lock_guard lock(mutex_);
    std::vector<int64_t> ids;
    Query row(db_, "SELECT id FROM mails WHERE server_folder = ? AND uid = 0");
    for (row.with(folder); row.next();) ids.push_back(row.number(0));
    return ids;
}

void Store::revert(int64_t id) {
    std::lock_guard lock(mutex_);
    Query(db_, "UPDATE mails SET folder = server_folder, unread = server_unread, flagged = server_flagged, "
               "labels = server_labels, deleted = 0 WHERE id = ?")
        .with(id).run();
}

std::vector<int64_t> Store::change(const std::vector<Change> &changes) {
    std::lock_guard lock(mutex_);
    Transaction transaction(db_);
    std::set<int64_t> accounts;
    // A mail can only move to a folder of its own account here.
    Query move(db_, "UPDATE mails SET folder = ?1 WHERE id = ?2 AND "
                    "account = (SELECT account FROM folders WHERE id = ?1)");
    Query unread(db_, "UPDATE mails SET unread = ? WHERE id = ?");
    Query flagged(db_, "UPDATE mails SET flagged = ? WHERE id = ?");
    Query pinned(db_, "UPDATE mails SET pinned = ? WHERE id = ?");
    Query labels(db_, "UPDATE mails SET labels = ? WHERE id = ?");
    Query snoozed(db_, "UPDATE mails SET snoozed = ? WHERE id = ?");
    Query owner(db_, "SELECT account FROM mails WHERE id = ?");
    for (const Change &change: changes) {
        if (change.folder) move.with(*change.folder, change.id).run();
        if (change.unread) unread.with(*change.unread, change.id).run();
        if (change.flagged) flagged.with(*change.flagged, change.id).run();
        if (change.pinned) pinned.with(*change.pinned, change.id).run();
        if (change.labels) labels.with(*change.labels, change.id).run();
        if (change.snoozed) snoozed.with(*change.snoozed, change.id).run();
        if (owner.with(change.id).next()) accounts.insert(owner.number(0));
    }
    owner.with(int64_t{0});
    transaction.done();
    return {accounts.begin(), accounts.end()};
}

std::vector<int64_t> Store::markDeleted(const std::vector<int64_t> &ids) {
    std::lock_guard lock(mutex_);
    Transaction transaction(db_);
    std::set<int64_t> accounts;
    Query mark(db_, "UPDATE mails SET deleted = 1 WHERE id = ? AND "
                    "folder IN (SELECT id FROM folders WHERE role IN ('trash', 'junk')) RETURNING account");
    for (const int64_t id: ids) {
        for (mark.with(id); mark.next();) accounts.insert(mark.number(0));
    }
    transaction.done();
    return {accounts.begin(), accounts.end()};
}

std::vector<Mail> Store::pending(int64_t account) {
    std::lock_guard lock(mutex_);
    std::vector<Mail> result;
    // Mails without a uid wait until the next sync finds them in their new folder.
    Query row(db_, std::string("SELECT ") + kMailColumns +
                   " FROM mails WHERE account = ? AND uid > 0 AND "
                   "(folder <> server_folder OR unread <> server_unread OR flagged <> server_flagged "
                   "OR labels <> server_labels OR deleted <> 0) "
                   "ORDER BY server_folder, folder, uid");
    for (row.with(account); row.next();) result.push_back(readMail(row));
    return result;
}

void Store::confirmFlags(int64_t id, bool unread, bool flagged) {
    std::lock_guard lock(mutex_);
    Query(db_, "UPDATE mails SET server_unread = ?, server_flagged = ? WHERE id = ?").with(unread, flagged, id).run();
}

void Store::confirmLabels(int64_t id, const std::string &labels) {
    std::lock_guard lock(mutex_);
    Query(db_, "UPDATE mails SET server_labels = ? WHERE id = ?").with(labels, id).run();
}

void Store::confirmMove(int64_t id, int64_t folder, int64_t uid) {
    std::lock_guard lock(mutex_);
    Query(db_, "UPDATE mails SET server_folder = ?, uid = ? WHERE id = ?").with(folder, uid, id).run();
}

std::optional<Mail> Store::serverFlags(int64_t id, bool unread, bool flagged, const std::optional<std::string> &labels) {
    std::lock_guard lock(mutex_);
    // A local change that still has to be sent wins from what the server says.
    Query(db_, "UPDATE mails SET unread = CASE WHEN unread = server_unread THEN ?1 ELSE unread END, "
               "flagged = CASE WHEN flagged = server_flagged THEN ?2 ELSE flagged END, "
               "server_unread = ?1, server_flagged = ?2 "
               "WHERE id = ?3 AND (server_unread <> ?1 OR server_flagged <> ?2)").with(unread, flagged, id).run();
    bool changed = sqlite3_changes(db_) > 0;
    if (labels) {
        Query(db_, "UPDATE mails SET labels = CASE WHEN labels = server_labels THEN ?1 ELSE labels END, "
                   "server_labels = ?1 WHERE id = ?2 AND server_labels <> ?1").with(*labels, id).run();
        changed = changed || sqlite3_changes(db_) > 0;
    }
    if (!changed) return std::nullopt;
    return mail(id);
}

std::vector<int64_t> Store::withoutBody(int64_t account, int64_t since, int limit) {
    std::lock_guard lock(mutex_);
    std::vector<int64_t> ids;
    Query row(db_, "SELECT id FROM mails WHERE account = ? AND has_body = 0 AND deleted = 0 AND uid > 0 AND date >= ? "
                   "ORDER BY date DESC LIMIT ?");
    for (row.with(account, since, limit); row.next();) ids.push_back(row.number(0));
    return ids;
}

void Store::setBody(int64_t id, const Body &body, const std::string &preview, bool mentioned) {
    std::lock_guard lock(mutex_);
    const std::optional<Mail> mail = this->mail(id);
    if (!mail) return;
    Transaction transaction(db_);
    Query(db_, "INSERT OR REPLACE INTO bodies VALUES(?, ?, ?)").with(id, body.html, body.text).run();
    Query(db_, "UPDATE mails SET has_body = 1, preview = ?, mentioned = ? WHERE id = ?").with(preview, mentioned, id).run();
    Query(db_, "INSERT OR REPLACE INTO words(rowid, subject, people, body) VALUES(?, ?, ?, ?)")
        .with(id, mail->subject, people(*mail), body.text).run();
    transaction.done();
}

std::vector<int64_t> Store::unreadMentions(int64_t account, int limit) {
    std::lock_guard lock(mutex_);
    std::vector<int64_t> result;
    Query row(db_, "SELECT id FROM mails WHERE account = ? AND has_body = 1 AND mentioned IS NULL LIMIT ?");
    for (row.with(account, limit); row.next();) result.push_back(row.number(0));
    return result;
}

void Store::setMentioned(int64_t id, bool mentioned) {
    std::lock_guard lock(mutex_);
    Query(db_, "UPDATE mails SET mentioned = ? WHERE id = ?").with(mentioned, id).run();
}

std::optional<Body> Store::body(int64_t id) {
    std::lock_guard lock(mutex_);
    Query row(db_, "SELECT html, text FROM bodies WHERE mail = ?");
    if (!row.with(id).next()) return std::nullopt;
    return Body{row.string(0), row.string(1)};
}

std::vector<Attachment> Store::attachments(int64_t mail) {
    std::lock_guard lock(mutex_);
    std::vector<Attachment> result;
    Query row(db_, std::string("SELECT ") + kPartColumns + " FROM parts WHERE mail = ? ORDER BY id");
    for (row.with(mail); row.next();) result.push_back(readPart(row));
    return result;
}

std::optional<Attachment> Store::attachment(int64_t id) {
    std::lock_guard lock(mutex_);
    Query row(db_, std::string("SELECT ") + kPartColumns + " FROM parts WHERE id = ?");
    if (!row.with(id).next()) return std::nullopt;
    return readPart(row);
}

std::string Store::attachmentData(int64_t id) {
    std::lock_guard lock(mutex_);
    Query row(db_, "SELECT data FROM parts WHERE id = ?");
    return row.with(id).next() ? row.string(0) : std::string();
}

void Store::setAttachmentData(int64_t id, const std::string &data) {
    std::lock_guard lock(mutex_);
    Query(db_, "UPDATE parts SET data = CAST(? AS BLOB) WHERE id = ?").with(data, id).run();
}

std::vector<int64_t> Store::search(const std::string &words, int limit) {
    // Every word has to occur, the way it starts is enough: "fact jans" finds "factuur Jansen".
    std::string match, word;
    for (const char c: words + " ") {
        if (c == '"') continue;
        if (c != ' ' && c != '\t' && c != '\n') {
            word += c;
        } else if (!word.empty()) {
            match += "\"" + word + "\"* ";
            word.clear();
        }
    }
    std::vector<int64_t> ids;
    if (match.empty()) return ids;
    std::lock_guard lock(mutex_);
    Query row(db_, "SELECT words.rowid FROM words JOIN mails ON mails.id = words.rowid WHERE words MATCH ? AND mails.deleted = 0 "
                   "ORDER BY mails.date DESC LIMIT ?");
    for (row.with(match, limit); row.next();) ids.push_back(row.number(0));
    return ids;
}

std::vector<Category> Store::categories() {
    std::lock_guard lock(mutex_);
    std::vector<Category> result;
    for (Query row(db_, "SELECT id, name, color, keyword FROM categories ORDER BY id"); row.next();) {
        result.push_back({row.number(0), row.string(1), row.string(2), row.string(3)});
    }
    return result;
}

void Store::saveCategory(int64_t id, const std::string &name, const std::string &color) {
    std::lock_guard lock(mutex_);
    if (id) {
        // The keyword stays, or mails would lose the category.
        Query(db_, "UPDATE categories SET name = ?, color = ? WHERE id = ?").with(name, color, id).run();
        return;
    }
    // Servers only take plain letters in a keyword.
    std::string base;
    for (const char c: text::lower(name)) base += (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ? c : '_';
    if (base.find_first_not_of('_') == std::string::npos) base = "category";
    base.resize(std::min<size_t>(base.size(), 40));
    std::string keyword = base;
    Query taken(db_, "SELECT 1 FROM categories WHERE keyword = ?");
    for (int number = 2; taken.with(keyword).next(); ++number) keyword = base + "_" + std::to_string(number);
    Query(db_, "INSERT INTO categories(name, color, keyword) VALUES(?, ?, ?)").with(name, color, keyword).run();
}

void Store::removeCategory(int64_t id) {
    std::lock_guard lock(mutex_);
    Query(db_, "DELETE FROM categories WHERE id = ?").with(id).run();
}

std::vector<SenderChoice> Store::focusSenders() {
    std::lock_guard lock(mutex_);
    std::vector<SenderChoice> result;
    for (Query row(db_, "SELECT address, focused FROM focus_senders"); row.next();) {
        result.push_back({row.string(0), row.flag(1)});
    }
    return result;
}

void Store::setFocus(const std::string &address, bool focused) {
    std::lock_guard lock(mutex_);
    Query(db_, "INSERT OR REPLACE INTO focus_senders VALUES(?, ?)").with(text::lower(address), focused).run();
}

std::string Store::sortingLink(int64_t account) {
    std::lock_guard lock(mutex_);
    Query row(db_, "SELECT link FROM inference_state WHERE account = ?");
    return row.with(account).next() ? row.string(0) : std::string();
}

void Store::forgetSorting(int64_t account) {
    std::lock_guard lock(mutex_);
    Transaction transaction(db_);
    Query(db_, "DELETE FROM inference WHERE account = ?").with(account).run();
    Query(db_, "DELETE FROM inference_state WHERE account = ?").with(account).run();
    transaction.done();
}

std::vector<Mail> Store::sorted(int64_t account, const std::vector<Sorted> &places, const std::string &link) {
    std::lock_guard lock(mutex_);
    std::set<std::string> changed;
    Transaction transaction(db_);
    Query known(db_, "SELECT message_id, place FROM inference WHERE account = ? AND remote = ?");
    Query save(db_, "INSERT OR REPLACE INTO inference(account, remote, message_id, place) VALUES(?, ?, ?, ?)");
    Query remove(db_, "DELETE FROM inference WHERE account = ? AND remote = ?");
    for (const Sorted &one: places) {
        if (one.gone) {
            remove.with(account, one.remote).run();
            continue;
        }
        std::string message = one.messageId;
        int64_t before = 0;
        if (known.with(account, one.remote).next()) {
            if (message.empty()) message = known.string(0);
            before = known.number(1);
        }
        // A change may come without what stayed the same.
        if (message.empty() || one.place == 0 || one.place == before) continue;
        save.with(account, one.remote, message, one.place).run();
        changed.insert(message);
    }
    Query(db_, "INSERT OR REPLACE INTO inference_state(account, link) VALUES(?, ?)").with(account, link).run();
    transaction.done();
    std::vector<Mail> result;
    Query row(db_, std::string("SELECT ") + kMailColumns + " FROM mails WHERE account = ? AND message_id = ? AND deleted = 0");
    for (const std::string &message: changed) {
        for (row.with(account, message); row.next();) result.push_back(readMail(row));
    }
    return result;
}

std::vector<std::string> Store::imageSenders() {
    std::lock_guard lock(mutex_);
    std::vector<std::string> result;
    for (Query row(db_, "SELECT address FROM image_senders"); row.next();) result.push_back(row.string(0));
    return result;
}

void Store::allowImages(const std::string &address) {
    std::lock_guard lock(mutex_);
    Query(db_, "INSERT OR IGNORE INTO image_senders VALUES(?)").with(text::lower(address)).run();
}

std::vector<Collection> Store::collections(int64_t account) {
    std::lock_guard lock(mutex_);
    std::vector<Collection> result;
    Query row(db_, "SELECT id, COALESCE(account, 0), kind, remote, name, color, version FROM collections WHERE COALESCE(account, 0) = ? ORDER BY id");
    for (row.with(account); row.next();) {
        result.push_back({row.number(0), row.number(1), row.string(2), row.string(3), row.string(4), row.string(5), row.string(6)});
    }
    return result;
}

std::vector<Collection> Store::replaceCollections(int64_t account, const std::string &kind, const std::vector<Collection> &list) {
    std::lock_guard lock(mutex_);
    Transaction transaction(db_);
    std::set<std::string> kept;
    for (const Collection &entry: list) {
        kept.insert(entry.remote);
        Query(db_, "INSERT INTO collections(account, kind, remote, name, color) VALUES(?, ?, ?, ?, ?) "
                   "ON CONFLICT(account, kind, remote) DO UPDATE SET name = excluded.name, color = excluded.color")
            .with(account, kind, entry.remote, entry.name, entry.color).run();
    }
    std::vector<Collection> result;
    for (Collection &entry: collections(account)) {
        if (entry.kind != kind) continue;
        if (kept.contains(entry.remote)) result.push_back(std::move(entry));
        else Query(db_, "DELETE FROM collections WHERE id = ?").with(entry.id).run();
    }
    transaction.done();
    return result;
}

std::optional<Collection> Store::collection(int64_t id) {
    std::lock_guard lock(mutex_);
    Query row(db_, "SELECT id, COALESCE(account, 0), kind, remote, name, color, version FROM collections WHERE id = ?");
    if (!row.with(id).next()) return std::nullopt;
    return Collection{row.number(0), row.number(1), row.string(2), row.string(3), row.string(4), row.string(5), row.string(6)};
}

int64_t Store::addCollection(const std::string &kind, const std::string &remote, const std::string &name, const std::string &color) {
    std::lock_guard lock(mutex_);
    Query(db_, "INSERT INTO collections(account, kind, remote, name, color) VALUES(NULL, ?, ?, ?, ?)").with(kind, remote, name, color).run();
    return sqlite3_last_insert_rowid(db_);
}

std::optional<PlanItem> Store::planItem(int64_t id) {
    std::lock_guard lock(mutex_);
    Query row(db_, "SELECT id, collection, remote, etag, kind, starts, ends, data FROM items WHERE id = ?");
    if (!row.with(id).next()) return std::nullopt;
    return PlanItem{row.number(0), row.number(1), row.string(2), row.string(3), row.string(4), row.number(5), row.number(6), row.string(7)};
}

int64_t Store::planItemId(int64_t collection, const std::string &remote) {
    std::lock_guard lock(mutex_);
    Query row(db_, "SELECT id FROM items WHERE collection = ? AND remote = ?");
    return row.with(collection, remote).next() ? row.number(0) : 0;
}

std::vector<PlanItem> Store::allItems(int64_t collection) {
    std::lock_guard lock(mutex_);
    std::vector<PlanItem> result;
    Query row(db_, "SELECT id, collection, remote, etag, kind, starts, ends, data FROM items WHERE collection = ? ORDER BY starts, id");
    for (row.with(collection); row.next();) {
        result.push_back({row.number(0), row.number(1), row.string(2), row.string(3), row.string(4), row.number(5), row.number(6), row.string(7)});
    }
    return result;
}

void Store::setVersion(int64_t collection, const std::string &version) {
    std::lock_guard lock(mutex_);
    Query(db_, "UPDATE collections SET version = ? WHERE id = ?").with(version, collection).run();
}

std::map<std::string, std::string> Store::knownItems(int64_t collection) {
    std::lock_guard lock(mutex_);
    std::map<std::string, std::string> result;
    Query row(db_, "SELECT remote, etag FROM items WHERE collection = ?");
    for (row.with(collection); row.next();) result.emplace(row.string(0), row.string(1));
    return result;
}

void Store::putItems(int64_t collection, const std::vector<PlanItem> &changed, const std::vector<std::string> &gone) {
    std::lock_guard lock(mutex_);
    Transaction transaction(db_);
    for (const PlanItem &item: changed) {
        Query(db_, "INSERT INTO items(collection, remote, etag, kind, starts, ends, data) VALUES(?, ?, ?, ?, ?, ?, ?) "
                   "ON CONFLICT(collection, remote) DO UPDATE SET etag = excluded.etag, kind = excluded.kind, "
                   "starts = excluded.starts, ends = excluded.ends, data = excluded.data")
            .with(collection, item.remote, item.etag, item.kind, item.start, item.end, item.data).run();
    }
    for (const std::string &remote: gone) {
        Query(db_, "DELETE FROM items WHERE collection = ? AND remote = ?").with(collection, remote).run();
    }
    transaction.done();
}

std::vector<PlanItem> Store::items(const std::string &kind, int64_t from, int64_t to) {
    std::lock_guard lock(mutex_);
    const std::string list = kind == "event" ? "calendar" : kind == "task" ? "tasks" : "contacts";
    const bool always = kind != "event";
    std::vector<PlanItem> result;
    // One calendar may hold events and tasks; it is then in both lists with all its items.
    Query row(db_, "SELECT i.id, i.collection, i.remote, i.etag, i.kind, i.starts, i.ends, i.data FROM items i "
                   "JOIN collections c ON c.id = i.collection WHERE i.kind = ? AND c.kind = ? "
                   "AND (? OR (i.starts < ? AND i.ends >= ?))");
    for (row.with(kind, list, int64_t(always), to, from); row.next();) {
        result.push_back({row.number(0), row.number(1), row.string(2), row.string(3), row.string(4), row.number(5),
                          row.number(6), row.string(7)});
    }
    return result;
}
