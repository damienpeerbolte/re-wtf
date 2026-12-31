#pragma once

#include <windows.h>

#include <winsqlite/winsqlite3.h>

#include <cstdint>
#include <stdexcept>
#include <string>

// Small helpers around SQLite.
namespace sql {
    [[noreturn]] inline void failed(sqlite3 *db) { throw std::runtime_error(std::string("database: ") + sqlite3_errmsg(db)); }

    class Query {
    public:
        Query(sqlite3 *db, const std::string &sql) : db_(db) {
            if (sqlite3_prepare_v2(db, sql.c_str(), int(sql.size()), &statement_, nullptr) != SQLITE_OK) failed(db);
        }

        ~Query() { sqlite3_finalize(statement_); }
        Query(const Query &) = delete;
        Query &operator=(const Query &) = delete;

        // Starts over with new values.
        template<class... Values>
        Query &with(const Values &...values) {
            sqlite3_reset(statement_);
            int index = 0;
            (bind(++index, values), ...);
            return *this;
        }

        bool next() {
            const int code = sqlite3_step(statement_);
            if (code != SQLITE_ROW && code != SQLITE_DONE) failed(db_);
            return code == SQLITE_ROW;
        }

        void run() { while (next()) {} }

        int64_t number(int column) const { return sqlite3_column_int64(statement_, column); }
        bool flag(int column) const { return number(column) != 0; }

        std::string string(int column) const {
            const auto *data = static_cast<const char *>(sqlite3_column_blob(statement_, column));
            return data ? std::string(data, size_t(sqlite3_column_bytes(statement_, column))) : std::string();
        }

    private:
        void bind(int index, int64_t value) { sqlite3_bind_int64(statement_, index, value); }
        void bind(int index, int value) { sqlite3_bind_int64(statement_, index, value); }
        void bind(int index, bool value) { sqlite3_bind_int64(statement_, index, value); }

        void bind(int index, const std::string &value) {
            sqlite3_bind_text(statement_, index, value.data(), int(value.size()), SQLITE_TRANSIENT);
        }

        sqlite3 *db_;
        sqlite3_stmt *statement_ = nullptr;
    };

    // Rolls back unless done() was reached.
    class Transaction {
    public:
        explicit Transaction(sqlite3 *db) : db_(db) { Query(db_, "BEGIN IMMEDIATE").run(); }
        ~Transaction() { if (!done_) sqlite3_exec(db_, "ROLLBACK", nullptr, nullptr, nullptr); }
        void done() {
            Query(db_, "COMMIT").run();
            done_ = true;
        }

    private:
        sqlite3 *db_;
        bool done_ = false;
    };
}
