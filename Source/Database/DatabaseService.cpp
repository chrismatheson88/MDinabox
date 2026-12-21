#include "DatabaseService.h"
#include "SqliteStatementGuard.h"
#include <filesystem>
#include <iostream>
#include <stdexcept>

namespace tracks {

DatabaseService::DatabaseService(const std::string& dbPath)
    : dbPath_(dbPath) {
    connect();
    ensureSchema();
}

DatabaseService::~DatabaseService() {
    close();
}

void DatabaseService::connect() {
    std::lock_guard<std::mutex> lock(dbMutex_);
    if (db_ != nullptr) return;

    int rc = sqlite3_open(dbPath_.c_str(), &db_);
    if (rc != SQLITE_OK) {
        std::string err = db_ ? sqlite3_errmsg(db_) : "Unknown SQLite error";
        close();
        throw std::runtime_error("Failed to open SQLite database at " + dbPath_ + ": " + err);
    }

    // Always enforce foreign keys and enable WAL mode for faster, smoother auto-saves
    char* errMsg = nullptr;
    rc = sqlite3_exec(db_, "PRAGMA foreign_keys = ON; PRAGMA journal_mode = WAL; PRAGMA synchronous = NORMAL;", nullptr, nullptr, &errMsg);
    if (rc != SQLITE_OK) {
        std::string err = errMsg ? errMsg : "Unknown error";
        sqlite3_free(errMsg);
        throw std::runtime_error("Failed to configure SQLite pragmas: " + err);
    }
}

void DatabaseService::close() {
    if (db_ != nullptr) {
        sqlite3_close(db_);
        db_ = nullptr;
    }
}

bool DatabaseService::migrateLegacyDatabaseFile(const std::string& legacyPath, const std::string& newPath) {
    namespace fs = std::filesystem;
    if (legacyPath.empty() || newPath.empty() || legacyPath == newPath) return false;
    std::error_code ec;
    if (fs::exists(newPath, ec) || !fs::exists(legacyPath, ec)) {
        return false;
    }

    // Flush any pending WAL frames into the main database file before renaming so zero data is lost
    sqlite3* conn = nullptr;
    if (sqlite3_open_v2(legacyPath.c_str(), &conn, SQLITE_OPEN_READWRITE, nullptr) == SQLITE_OK && conn != nullptr) {
        sqlite3_exec(conn, "PRAGMA wal_checkpoint(TRUNCATE);", nullptr, nullptr, nullptr);
        sqlite3_close(conn);
        conn = nullptr;
    } else if (conn != nullptr) {
        sqlite3_close(conn);
        conn = nullptr;
    }

    fs::rename(legacyPath, newPath, ec);
    if (ec) {
        return false;
    }

    // Move or clean up any lingering WAL/SHM sidecar files alongside the legacy path
    for (const char* suffix : { "-wal", "-shm" }) {
        fs::path oldSidecar(legacyPath + suffix);
        if (fs::exists(oldSidecar, ec)) {
            const auto sz = fs::file_size(oldSidecar, ec);
            if (!ec && sz > 0) {
                fs::rename(oldSidecar, fs::path(newPath + suffix), ec);
            } else {
                fs::remove(oldSidecar, ec);
            }
        }
    }
    return true;
}

void DatabaseService::exportSnapshotToFile(const std::string& destPath) {
    std::lock_guard<std::mutex> lock(dbMutex_);
    if (!db_) {
        throw std::runtime_error("Database connection is not open.");
    }

    std::error_code ec;
    std::filesystem::path dst(destPath);
    if (dst.has_parent_path()) {
        std::filesystem::create_directories(dst.parent_path(), ec);
    }
    std::filesystem::remove(dst, ec);

    sqlite3* destDb = nullptr;
    int rc = sqlite3_open(destPath.c_str(), &destDb);
    if (rc != SQLITE_OK || !destDb) {
        std::string err = destDb ? sqlite3_errmsg(destDb) : "Unable to open destination database";
        if (destDb) sqlite3_close(destDb);
        throw std::runtime_error("Failed to create snapshot database: " + err);
    }

    sqlite3_backup* backup = sqlite3_backup_init(destDb, "main", db_, "main");
    if (!backup) {
        std::string err = sqlite3_errmsg(destDb);
        sqlite3_close(destDb);
        throw std::runtime_error("Failed to initialize SQLite backup: " + err);
    }

    rc = sqlite3_backup_step(backup, -1);
    int finishRc = sqlite3_backup_finish(backup);
    if (rc == SQLITE_DONE && finishRc == SQLITE_OK) {
        // Convert snapshot out of WAL mode so the single-file backup is self-contained
        // and readable via SQLITE_OPEN_READONLY without -wal/-shm sidecar files.
        char* errMsg = nullptr;
        sqlite3_exec(destDb, "PRAGMA journal_mode = DELETE;", nullptr, nullptr, &errMsg);
        if (errMsg) sqlite3_free(errMsg);
    }
    sqlite3_close(destDb);
    std::filesystem::remove(destPath + "-wal", ec);
    std::filesystem::remove(destPath + "-shm", ec);
    std::filesystem::remove(destPath + "-journal", ec);

    if (rc != SQLITE_DONE || finishRc != SQLITE_OK) {
        std::filesystem::remove(dst, ec);
        throw std::runtime_error("SQLite backup failed with error code " + std::to_string(rc));
    }
}

void DatabaseService::replaceDatabaseFromFile(const std::string& srcPath) {
    namespace fs = std::filesystem;
    {
        std::lock_guard<std::mutex> lock(dbMutex_);
        if (!fs::exists(srcPath) || !fs::is_regular_file(srcPath)) {
            throw std::runtime_error("Import database file does not exist.");
        }

        // Validate source file is a readable SQLite database before touching current DB
        sqlite3* testDb = nullptr;
        int testRc = sqlite3_open_v2(srcPath.c_str(), &testDb, SQLITE_OPEN_READONLY, nullptr);
        bool validSchema = false;
        if (testRc == SQLITE_OK && testDb) {
            sqlite3_stmt* stmt = nullptr;
            if (sqlite3_prepare_v2(testDb,
                                   "SELECT name FROM sqlite_master WHERE type='table' AND name='songs';",
                                   -1, &stmt, nullptr) == SQLITE_OK) {
                validSchema = (sqlite3_step(stmt) == SQLITE_ROW);
                sqlite3_finalize(stmt);
            }
        }
        if (testDb) sqlite3_close(testDb);
        if (!validSchema) {
            throw std::runtime_error("Backup archive does not contain a valid Tracks library database.");
        }

        close();

        fs::path targetPath(dbPath_);
        fs::path rollbackPath(dbPath_ + ".pre_import_bak");
        std::error_code ec;

        // Clean any SQLite sidecar journal/WAL files
        fs::remove(dbPath_ + "-wal", ec);
        fs::remove(dbPath_ + "-shm", ec);
        fs::remove(dbPath_ + "-journal", ec);

        bool hadOriginal = fs::exists(targetPath, ec);
        if (hadOriginal) {
            fs::remove(rollbackPath, ec);
            fs::copy_file(targetPath, rollbackPath, fs::copy_options::overwrite_existing, ec);
        }

        try {
            fs::copy_file(srcPath, targetPath, fs::copy_options::overwrite_existing);
            int rc = sqlite3_open(dbPath_.c_str(), &db_);
            if (rc != SQLITE_OK || !db_) {
                throw std::runtime_error("Failed to open restored SQLite database.");
            }
            executeSimple("PRAGMA foreign_keys = ON; PRAGMA journal_mode = WAL; PRAGMA synchronous = NORMAL;");
            if (hadOriginal) {
                fs::remove(rollbackPath, ec);
            }
        } catch (...) {
            close();
            if (hadOriginal && fs::exists(rollbackPath, ec)) {
                fs::copy_file(rollbackPath, targetPath, fs::copy_options::overwrite_existing, ec);
                fs::remove(rollbackPath, ec);
            }
            sqlite3_open(dbPath_.c_str(), &db_);
            if (db_) {
                char* errMsg = nullptr;
                sqlite3_exec(db_, "PRAGMA foreign_keys = ON; PRAGMA journal_mode = WAL; PRAGMA synchronous = NORMAL;", nullptr, nullptr, &errMsg);
                if (errMsg) sqlite3_free(errMsg);
            }
            throw;
        }
    }

    // Run migrations cleanly on the restored database
    ensureSchema();
}

void DatabaseService::remapTrackPathsToStorageRoot(const std::string& audioTracksRoot) {
    namespace fs = std::filesystem;
    std::lock_guard<std::mutex> lock(dbMutex_);
    if (!db_ || audioTracksRoot.empty()) return;

    fs::path rootPath = fs::absolute(fs::path(audioTracksRoot));

    std::vector<std::pair<int64_t, std::string>> updates;
    sqlite3_stmt* selStmt = nullptr;
    if (sqlite3_prepare_v2(db_, "SELECT id, file_path FROM tracks;", -1, &selStmt, nullptr) == SQLITE_OK) {
        while (sqlite3_step(selStmt) == SQLITE_ROW) {
            int64_t id = sqlite3_column_int64(selStmt, 0);
            const unsigned char* txt = sqlite3_column_text(selStmt, 1);
            if (!txt) continue;
            std::string oldPath(reinterpret_cast<const char*>(txt));
            if (oldPath.empty()) continue;

            // Normalize slashes to find "audio_tracks/" or legacy "uploaded_tracks/" marker for portability
            std::string normalized = oldPath;
            for (char& ch : normalized) {
                if (ch == '\\') ch = '/';
            }
            std::string rel;
            for (const std::string marker : { std::string("audio_tracks/"), std::string("uploaded_tracks/") }) {
                size_t pos = normalized.rfind(marker);
                if (pos != std::string::npos) {
                    rel = normalized.substr(pos + marker.size());
                    break;
                }
            }
            if (!rel.empty()) {
                fs::path mapped = rootPath / fs::path(rel);
                std::string mappedStr = mapped.string();
                if (mappedStr != oldPath) {
                    updates.emplace_back(id, std::move(mappedStr));
                }
            } else if (fs::path(normalized).is_relative()) {
                fs::path mapped = rootPath / fs::path(normalized);
                std::string mappedStr = mapped.string();
                if (mappedStr != oldPath) {
                    updates.emplace_back(id, std::move(mappedStr));
                }
            }
        }
        sqlite3_finalize(selStmt);
    }

    if (updates.empty()) return;

    executeSimple("BEGIN TRANSACTION;");
    try {
        sqlite3_stmt* updStmt = nullptr;
        if (sqlite3_prepare_v2(db_, "UPDATE tracks SET file_path = ? WHERE id = ?;", -1, &updStmt, nullptr) == SQLITE_OK) {
            for (const auto& [id, newPath] : updates) {
                sqlite3_reset(updStmt);
                sqlite3_clear_bindings(updStmt);
                sqlite3_bind_text(updStmt, 1, newPath.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_int64(updStmt, 2, id);
                sqlite3_step(updStmt);
            }
            sqlite3_finalize(updStmt);
        }
        executeSimple("COMMIT;");
    } catch (...) {
        executeSimple("ROLLBACK;");
        throw;
    }
}

std::vector<DatabaseService::TrackPathRecord> DatabaseService::listAllTrackPaths() {
    std::lock_guard<std::mutex> lock(dbMutex_);
    std::vector<TrackPathRecord> rows;
    if (!db_) return rows;

    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, "SELECT id, file_path FROM tracks ORDER BY id ASC;", -1, &stmt, nullptr) == SQLITE_OK) {
        while (sqlite3_step(stmt) == SQLITE_ROW) {
            TrackPathRecord rec;
            rec.id = sqlite3_column_int64(stmt, 0);
            const unsigned char* fp = sqlite3_column_text(stmt, 1);
            rec.filePath = fp ? reinterpret_cast<const char*>(fp) : "";
            rows.push_back(std::move(rec));
        }
        sqlite3_finalize(stmt);
    }
    return rows;
}

void DatabaseService::updateTrackFilePath(int64_t trackId, const std::string& filePath) {
    std::lock_guard<std::mutex> lock(dbMutex_);
    if (!db_) return;
    const char* sql = "UPDATE tracks SET file_path = ? WHERE id = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_text(stmt, 1, filePath.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_int64(stmt, 2, trackId);
        sqlite3_step(stmt);
        sqlite3_finalize(stmt);
    }
}

int DatabaseService::normalizeTrackPathsToRelative(const std::vector<std::string>& knownRoots) {
    namespace fs = std::filesystem;
    std::lock_guard<std::mutex> lock(dbMutex_);
    if (!db_) return 0;

    std::vector<std::string> normalizedRoots;
    normalizedRoots.reserve(knownRoots.size());
    for (const auto& r : knownRoots) {
        if (r.empty()) continue;
        std::error_code ec;
        fs::path p = fs::weakly_canonical(fs::path(r), ec);
        if (ec) p = fs::path(r).lexically_normal();
        std::string s = p.generic_string();
        while (s.size() > 1 && s.back() == '/') s.pop_back();
        if (!s.empty()) {
            normalizedRoots.push_back(s + "/");
        }
        // Also keep raw lexically_normal form in case symlinks differ (e.g. /var vs /private/var)
        std::string rawNorm = fs::path(r).lexically_normal().generic_string();
        while (rawNorm.size() > 1 && rawNorm.back() == '/') rawNorm.pop_back();
        if (!rawNorm.empty() && rawNorm + "/" != normalizedRoots.back()) {
            normalizedRoots.push_back(rawNorm + "/");
        }
    }

    std::vector<std::pair<int64_t, std::string>> updates;
    sqlite3_stmt* selStmt = nullptr;
    if (sqlite3_prepare_v2(db_, "SELECT id, file_path FROM tracks;", -1, &selStmt, nullptr) == SQLITE_OK) {
        while (sqlite3_step(selStmt) == SQLITE_ROW) {
            int64_t id = sqlite3_column_int64(selStmt, 0);
            const unsigned char* txt = sqlite3_column_text(selStmt, 1);
            if (!txt) continue;
            std::string oldPath(reinterpret_cast<const char*>(txt));
            if (oldPath.empty()) continue;

            std::string normalized = oldPath;
            for (char& ch : normalized) {
                if (ch == '\\') ch = '/';
            }
            if (fs::path(normalized).is_relative()) {
                // Already relative; just normalize slashes if needed
                if (normalized != oldPath) {
                    updates.emplace_back(id, normalized);
                }
                continue;
            }

            std::string rel;
            // 1. Check against known storage root prefixes
            for (const auto& prefix : normalizedRoots) {
                if (normalized.size() > prefix.size() &&
                    normalized.compare(0, prefix.size(), prefix) == 0) {
                    rel = normalized.substr(prefix.size());
                    break;
                }
            }
            // 2. Fallback: look for standard "audio_tracks/" or legacy "uploaded_tracks/" marker
            if (rel.empty()) {
                for (const std::string marker : { std::string("audio_tracks/"), std::string("uploaded_tracks/") }) {
                    size_t pos = normalized.rfind(marker);
                    if (pos != std::string::npos) {
                        rel = normalized.substr(pos + marker.size());
                        break;
                    }
                }
            }

            if (!rel.empty() && rel.rfind("..", 0) != 0 && rel != oldPath) {
                updates.emplace_back(id, std::move(rel));
            }
        }
        sqlite3_finalize(selStmt);
    }

    if (updates.empty()) return 0;

    executeSimple("BEGIN TRANSACTION;");
    try {
        sqlite3_stmt* updStmt = nullptr;
        if (sqlite3_prepare_v2(db_, "UPDATE tracks SET file_path = ? WHERE id = ?;", -1, &updStmt, nullptr) == SQLITE_OK) {
            for (const auto& [id, newPath] : updates) {
                sqlite3_reset(updStmt);
                sqlite3_clear_bindings(updStmt);
                sqlite3_bind_text(updStmt, 1, newPath.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_int64(updStmt, 2, id);
                sqlite3_step(updStmt);
            }
            sqlite3_finalize(updStmt);
        }
        executeSimple("COMMIT;");
    } catch (...) {
        executeSimple("ROLLBACK;");
        throw;
    }

    return static_cast<int>(updates.size());
}

void DatabaseService::executeSimple(const char* sql) {
    char* errMsg = nullptr;
    int rc = sqlite3_exec(db_, sql, nullptr, nullptr, &errMsg);
    if (rc != SQLITE_OK) {
        std::string err = errMsg ? errMsg : "Unknown error";
        sqlite3_free(errMsg);
        throw std::runtime_error("SQLite error executing: " + std::string(sql) + " - " + err);
    }
}

bool DatabaseService::columnExists(const std::string& tableName, const std::string& columnName) {
    std::string query = "PRAGMA table_info(" + tableName + ");";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, query.c_str(), -1, &stmt, nullptr) != SQLITE_OK)
        return false;

    bool found = false;
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        const unsigned char* name = sqlite3_column_text(stmt, 1);
        if (name && columnName == reinterpret_cast<const char*>(name)) {
            found = true;
            break;
        }
    }
    sqlite3_finalize(stmt);
    return found;
}

std::string DatabaseService::getAppSetting(const std::string& key, const std::string& defaultValue) {
    std::lock_guard<std::mutex> lock(dbMutex_);
    SqliteStmt stmt(db_, "SELECT value FROM app_settings WHERE key = ?;");
    if (!stmt) return defaultValue;
    sqlite3_bind_text(stmt, 1, key.c_str(), -1, SQLITE_TRANSIENT);
    if (stmt.step() == SQLITE_ROW) {
        return SqliteStmt::columnText(stmt, 0);
    }
    return defaultValue;
}

void DatabaseService::setAppSetting(const std::string& key, const std::string& value) {
    std::lock_guard<std::mutex> lock(dbMutex_);
    SqliteStmt stmt(db_, "INSERT OR REPLACE INTO app_settings (key, value) VALUES (?, ?);");
    if (stmt) {
        sqlite3_bind_text(stmt, 1, key.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(stmt, 2, value.c_str(), -1, SQLITE_TRANSIENT);
        stmt.step();
    }
}

void DatabaseService::deleteAppSetting(const std::string& key) {
    std::lock_guard<std::mutex> lock(dbMutex_);
    SqliteStmt stmt(db_, "DELETE FROM app_settings WHERE key = ?;");
    if (stmt) {
        sqlite3_bind_text(stmt, 1, key.c_str(), -1, SQLITE_TRANSIENT);
        stmt.step();
    }
}

std::vector<std::pair<std::string, std::string>> DatabaseService::listAppSettingsWithPrefix(const std::string& prefix) {
    std::lock_guard<std::mutex> lock(dbMutex_);
    std::vector<std::pair<std::string, std::string>> rows;
    SqliteStmt stmt(db_, "SELECT key, value FROM app_settings WHERE key LIKE ? ORDER BY key ASC;");
    if (!stmt) return rows;
    std::string pattern = prefix + "%";
    sqlite3_bind_text(stmt, 1, pattern.c_str(), -1, SQLITE_TRANSIENT);
    while (stmt.step() == SQLITE_ROW) {
        rows.emplace_back(SqliteStmt::columnText(stmt, 0), SqliteStmt::columnText(stmt, 1));
    }
    return rows;
}

} // namespace tracks
