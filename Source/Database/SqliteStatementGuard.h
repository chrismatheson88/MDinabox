#pragma once

#include <sqlite3.h>
#include <string>

namespace tracks {

// RAII wrapper for sqlite3_stmt* that guarantees sqlite3_finalize() on every exit path.
class SqliteStmt {
public:
    SqliteStmt() = default;
    SqliteStmt(sqlite3* db, const char* sql) { prepare(db, sql); }
    ~SqliteStmt() { finalize(); }

    SqliteStmt(const SqliteStmt&) = delete;
    SqliteStmt& operator=(const SqliteStmt&) = delete;

    SqliteStmt(SqliteStmt&& other) noexcept : stmt_(other.stmt_) { other.stmt_ = nullptr; }
    SqliteStmt& operator=(SqliteStmt&& other) noexcept {
        if (this != &other) {
            finalize();
            stmt_ = other.stmt_;
            other.stmt_ = nullptr;
        }
        return *this;
    }

    bool prepare(sqlite3* db, const char* sql) {
        finalize();
        if (!db || !sql) return false;
        if (sqlite3_prepare_v2(db, sql, -1, &stmt_, nullptr) != SQLITE_OK) {
            stmt_ = nullptr;
            return false;
        }
        return true;
    }

    void finalize() {
        if (stmt_) {
            sqlite3_finalize(stmt_);
            stmt_ = nullptr;
        }
    }

    sqlite3_stmt* get() const { return stmt_; }
    explicit operator bool() const { return stmt_ != nullptr; }
    operator sqlite3_stmt*() const { return stmt_; }

    int step() const { return stmt_ ? sqlite3_step(stmt_) : SQLITE_MISUSE; }
    void reset() const {
        if (stmt_) sqlite3_reset(stmt_);
    }

    static std::string columnText(sqlite3_stmt* stmt, int col) {
        if (!stmt) return {};
        const unsigned char* txt = sqlite3_column_text(stmt, col);
        return txt ? reinterpret_cast<const char*>(txt) : std::string{};
    }

private:
    sqlite3_stmt* stmt_ = nullptr;
};

} // namespace tracks
