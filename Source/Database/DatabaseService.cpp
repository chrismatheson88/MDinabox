#include "DatabaseService.h"
#include "../Models/ChordProParser.h"
#include <sqlite3.h>
#include <filesystem>
#include <set>
#include <stdexcept>
#include <iostream>
#include <unordered_map>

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

void DatabaseService::ensureSchema() {
    std::lock_guard<std::mutex> lock(dbMutex_);

    executeSimple(
        "CREATE TABLE IF NOT EXISTS songs ("
        "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  title TEXT NOT NULL,"
        "  artist TEXT NOT NULL,"
        "  tempo INTEGER NOT NULL,"
        "  key TEXT NOT NULL,"
        "  notes TEXT DEFAULT '',"
        "  time_signature TEXT NOT NULL DEFAULT '4/4',"
        "  click_eighths INTEGER NOT NULL DEFAULT 0,"
        "  click_sixteenths INTEGER NOT NULL DEFAULT 0,"
        "  click_eighths_gain REAL NOT NULL DEFAULT 1.0,"
        "  click_sixteenths_gain REAL NOT NULL DEFAULT 1.0"
        ");"
    );

    if (!columnExists("songs", "time_signature")) {
        executeSimple("ALTER TABLE songs ADD COLUMN time_signature TEXT NOT NULL DEFAULT '4/4';");
    }
    if (!columnExists("songs", "click_eighths")) {
        executeSimple("ALTER TABLE songs ADD COLUMN click_eighths INTEGER NOT NULL DEFAULT 0;");
    }
    if (!columnExists("songs", "click_sixteenths")) {
        executeSimple("ALTER TABLE songs ADD COLUMN click_sixteenths INTEGER NOT NULL DEFAULT 0;");
    }
    if (!columnExists("songs", "click_eighths_gain")) {
        executeSimple("ALTER TABLE songs ADD COLUMN click_eighths_gain REAL NOT NULL DEFAULT 1.0;");
    }
    if (!columnExists("songs", "click_sixteenths_gain")) {
        executeSimple("ALTER TABLE songs ADD COLUMN click_sixteenths_gain REAL NOT NULL DEFAULT 1.0;");
    }
    if (!columnExists("songs", "chord_sheet_path")) {
        executeSimple("ALTER TABLE songs ADD COLUMN chord_sheet_path TEXT NOT NULL DEFAULT '';");
    }
    if (!columnExists("songs", "click_accent")) {
        executeSimple("ALTER TABLE songs ADD COLUMN click_accent INTEGER NOT NULL DEFAULT 1;");
    }
    if (!columnExists("songs", "print_columns")) {
        executeSimple("ALTER TABLE songs ADD COLUMN print_columns INTEGER NOT NULL DEFAULT -1;");
    }
    if (!columnExists("songs", "print_font_size")) {
        executeSimple("ALTER TABLE songs ADD COLUMN print_font_size REAL NOT NULL DEFAULT 0.0;");
    }
    if (!columnExists("songs", "print_capo")) {
        executeSimple("ALTER TABLE songs ADD COLUMN print_capo INTEGER NOT NULL DEFAULT 0;");
    }
    if (!columnExists("songs", "print_key")) {
        executeSimple("ALTER TABLE songs ADD COLUMN print_key TEXT NOT NULL DEFAULT '';");
    }

    executeSimple(
        "CREATE TABLE IF NOT EXISTS arrangements ("
        "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  song_id INTEGER NOT NULL,"
        "  name TEXT NOT NULL DEFAULT 'Main',"
        "  tempo INTEGER NOT NULL DEFAULT 120,"
        "  key TEXT NOT NULL DEFAULT 'C',"
        "  time_signature TEXT NOT NULL DEFAULT '4/4',"
        "  click_eighths INTEGER NOT NULL DEFAULT 0,"
        "  click_sixteenths INTEGER NOT NULL DEFAULT 0,"
        "  click_eighths_gain REAL NOT NULL DEFAULT 1.0,"
        "  click_sixteenths_gain REAL NOT NULL DEFAULT 1.0,"
        "  audio_anchor_seconds REAL NOT NULL DEFAULT 0.0,"
        "  audio_anchor_bar INTEGER NOT NULL DEFAULT 1,"
        "  order_index INTEGER NOT NULL DEFAULT 0,"
        "  FOREIGN KEY(song_id) REFERENCES songs(id) ON DELETE CASCADE"
        ");"
    );

    if (!columnExists("arrangements", "audio_anchor_seconds")) {
        executeSimple("ALTER TABLE arrangements ADD COLUMN audio_anchor_seconds REAL NOT NULL DEFAULT 0.0;");
    }
    if (!columnExists("arrangements", "audio_anchor_bar")) {
        executeSimple("ALTER TABLE arrangements ADD COLUMN audio_anchor_bar INTEGER NOT NULL DEFAULT 1;");
    }
    if (!columnExists("arrangements", "click_accent")) {
        executeSimple("ALTER TABLE arrangements ADD COLUMN click_accent INTEGER NOT NULL DEFAULT 1;");
    }
    if (!columnExists("arrangements", "chord_flow")) {
        executeSimple("ALTER TABLE arrangements ADD COLUMN chord_flow TEXT NOT NULL DEFAULT '';");
    }
    if (!columnExists("arrangements", "click_only")) {
        executeSimple("ALTER TABLE arrangements ADD COLUMN click_only INTEGER NOT NULL DEFAULT 0;");
    }

    executeSimple(
        "CREATE TABLE IF NOT EXISTS tracks ("
        "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  song_id INTEGER NOT NULL,"
        "  arrangement_id INTEGER,"
        "  name TEXT NOT NULL,"
        "  file_path TEXT NOT NULL,"
        "  output_channel INTEGER NOT NULL DEFAULT 1,"
        "  gain REAL NOT NULL DEFAULT 1.0,"
        "  muted INTEGER NOT NULL DEFAULT 0,"
        "  track_key TEXT DEFAULT '',"
        "  num_channels INTEGER NOT NULL DEFAULT 0,"
        "  stereo_output INTEGER NOT NULL DEFAULT 0,"
        "  FOREIGN KEY(song_id) REFERENCES songs(id) ON DELETE CASCADE,"
        "  FOREIGN KEY(arrangement_id) REFERENCES arrangements(id) ON DELETE CASCADE"
        ");"
    );

    if (!columnExists("tracks", "arrangement_id")) {
        executeSimple("ALTER TABLE tracks ADD COLUMN arrangement_id INTEGER REFERENCES arrangements(id) ON DELETE CASCADE;");
    }
    if (!columnExists("tracks", "track_key")) {
        executeSimple("ALTER TABLE tracks ADD COLUMN track_key TEXT DEFAULT '';");
    }
    if (!columnExists("tracks", "num_channels")) {
        executeSimple("ALTER TABLE tracks ADD COLUMN num_channels INTEGER NOT NULL DEFAULT 0;");
    }
    if (!columnExists("tracks", "stereo_output")) {
        executeSimple("ALTER TABLE tracks ADD COLUMN stereo_output INTEGER NOT NULL DEFAULT 1;");
    }

    executeSimple(
        "CREATE TABLE IF NOT EXISTS song_sections ("
        "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  song_id INTEGER NOT NULL,"
        "  arrangement_id INTEGER,"
        "  name TEXT NOT NULL,"
        "  length_bars INTEGER NOT NULL DEFAULT 4,"
        "  order_index INTEGER NOT NULL DEFAULT 0,"
        "  click_eighths INTEGER NOT NULL DEFAULT -1,"
        "  click_sixteenths INTEGER NOT NULL DEFAULT -1,"
        "  direction TEXT NOT NULL DEFAULT '',"
        "  midi_cue TEXT NOT NULL DEFAULT '',"
        "  FOREIGN KEY(song_id) REFERENCES songs(id) ON DELETE CASCADE,"
        "  FOREIGN KEY(arrangement_id) REFERENCES arrangements(id) ON DELETE CASCADE"
        ");"
    );

    if (!columnExists("song_sections", "arrangement_id")) {
        executeSimple("ALTER TABLE song_sections ADD COLUMN arrangement_id INTEGER REFERENCES arrangements(id) ON DELETE CASCADE;");
    }
    if (!columnExists("song_sections", "click_eighths")) {
        executeSimple("ALTER TABLE song_sections ADD COLUMN click_eighths INTEGER NOT NULL DEFAULT -1;");
    }
    if (!columnExists("song_sections", "click_sixteenths")) {
        executeSimple("ALTER TABLE song_sections ADD COLUMN click_sixteenths INTEGER NOT NULL DEFAULT -1;");
    }
    if (!columnExists("song_sections", "direction")) {
        executeSimple("ALTER TABLE song_sections ADD COLUMN direction TEXT NOT NULL DEFAULT '';");
    }
    if (!columnExists("song_sections", "midi_cue")) {
        executeSimple("ALTER TABLE song_sections ADD COLUMN midi_cue TEXT NOT NULL DEFAULT '';");
    }

    // Unified arrangements migration: convert any legacy Just Click arrangements (click_only=1 or
    // chord_flow-only without song_sections) into standard bar-based song_sections (8 bars each).
    {
        struct LegacyFlowArr { int64_t arrId; int64_t songId; std::string flow; };
        std::vector<LegacyFlowArr> legacyFlowArrs;
        const char* findFlowSql =
            "SELECT a.id, a.song_id, a.chord_flow FROM arrangements a "
            "WHERE (a.click_only != 0 OR a.chord_flow != '') "
            "AND NOT EXISTS (SELECT 1 FROM song_sections s WHERE s.arrangement_id = a.id);";
        sqlite3_stmt* fStmt = nullptr;
        if (sqlite3_prepare_v2(db_, findFlowSql, -1, &fStmt, nullptr) == SQLITE_OK) {
            while (sqlite3_step(fStmt) == SQLITE_ROW) {
                const unsigned char* fl = sqlite3_column_text(fStmt, 2);
                std::string flowStr = fl ? reinterpret_cast<const char*>(fl) : "";
                if (!flowStr.empty()) {
                    legacyFlowArrs.push_back({
                        sqlite3_column_int64(fStmt, 0),
                        sqlite3_column_int64(fStmt, 1),
                        std::move(flowStr)
                    });
                }
            }
            sqlite3_finalize(fStmt);
        }
        if (!legacyFlowArrs.empty()) {
            sqlite3_stmt* insSec = nullptr;
            const char* insSecSql =
                "INSERT INTO song_sections (song_id, arrangement_id, name, length_bars, order_index) VALUES (?, ?, ?, ?, ?);";
            if (sqlite3_prepare_v2(db_, insSecSql, -1, &insSec, nullptr) == SQLITE_OK) {
                for (const auto& item : legacyFlowArrs) {
                    const auto secs = ChordProParser::buildGuidedSectionsFromFlow(item.flow, 8);
                    for (size_t i = 0; i < secs.size(); ++i) {
                        sqlite3_reset(insSec);
                        sqlite3_bind_int64(insSec, 1, item.songId);
                        sqlite3_bind_int64(insSec, 2, item.arrId);
                        sqlite3_bind_text(insSec, 3, secs[i].name.c_str(), -1, SQLITE_TRANSIENT);
                        sqlite3_bind_int(insSec, 4, std::max(1, secs[i].lengthBars));
                        sqlite3_bind_int(insSec, 5, static_cast<int>(i));
                        sqlite3_step(insSec);
                    }
                }
                sqlite3_finalize(insSec);
            }
        }
        executeSimple("UPDATE arrangements SET click_only = 0 WHERE click_only != 0;");
    }

    executeSimple(
        "CREATE TABLE IF NOT EXISTS arrangement_tempo_points ("
        "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  song_id INTEGER NOT NULL,"
        "  arrangement_id INTEGER NOT NULL,"
        "  bar INTEGER NOT NULL DEFAULT 1,"
        "  beat REAL NOT NULL DEFAULT 1.0,"
        "  bpm REAL NOT NULL DEFAULT 0.0,"
        "  ramp_bars REAL NOT NULL DEFAULT 0.0,"
        "  order_index INTEGER NOT NULL DEFAULT 0,"
        "  time_signature TEXT NOT NULL DEFAULT '',"
        "  FOREIGN KEY(song_id) REFERENCES songs(id) ON DELETE CASCADE,"
        "  FOREIGN KEY(arrangement_id) REFERENCES arrangements(id) ON DELETE CASCADE"
        ");"
    );

    if (!columnExists("arrangement_tempo_points", "time_signature")) {
        executeSimple("ALTER TABLE arrangement_tempo_points ADD COLUMN time_signature TEXT NOT NULL DEFAULT '';");
    }

    executeSimple(
        "CREATE TABLE IF NOT EXISTS setlists ("
        "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  name TEXT NOT NULL,"
        "  set_date TEXT DEFAULT '',"
        "  set_time TEXT DEFAULT '',"
        "  notes TEXT DEFAULT ''"
        ");"
    );

    if (!columnExists("setlists", "set_date")) {
        executeSimple("ALTER TABLE setlists ADD COLUMN set_date TEXT DEFAULT '';");
    }
    if (!columnExists("setlists", "set_time")) {
        executeSimple("ALTER TABLE setlists ADD COLUMN set_time TEXT DEFAULT '';");
    }

    executeSimple(
        "CREATE TABLE IF NOT EXISTS song_chord_sheets ("
        "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  song_id INTEGER NOT NULL,"
        "  name TEXT NOT NULL DEFAULT '',"
        "  version TEXT NOT NULL DEFAULT 'v1',"
        "  file_path TEXT NOT NULL DEFAULT '',"
        "  order_index INTEGER NOT NULL DEFAULT 0,"
        "  FOREIGN KEY(song_id) REFERENCES songs(id) ON DELETE CASCADE"
        ");"
    );

    bool addedChordSheetVersionCol = false;
    if (!columnExists("song_chord_sheets", "version")) {
        executeSimple("ALTER TABLE song_chord_sheets ADD COLUMN version TEXT NOT NULL DEFAULT '';");
        addedChordSheetVersionCol = true;
    }

    executeSimple(
        "CREATE TABLE IF NOT EXISTS setlist_items ("
        "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  setlist_id INTEGER NOT NULL,"
        "  song_id INTEGER NOT NULL,"
        "  order_index INTEGER NOT NULL,"
        "  override_tempo INTEGER,"
        "  override_key TEXT,"
        "  override_time_signature TEXT,"
        "  arrangement_id INTEGER,"
        "  chord_sheet_id INTEGER,"
        "  just_click INTEGER NOT NULL DEFAULT 0,"
        "  playback_mode INTEGER,"
        "  transition_mode INTEGER NOT NULL DEFAULT 1,"
        "  transition_crossfade_bars INTEGER NOT NULL DEFAULT 1,"
        "  FOREIGN KEY(setlist_id) REFERENCES setlists(id) ON DELETE CASCADE,"
        "  FOREIGN KEY(song_id) REFERENCES songs(id) ON DELETE CASCADE,"
        "  FOREIGN KEY(arrangement_id) REFERENCES arrangements(id) ON DELETE SET NULL,"
        "  FOREIGN KEY(chord_sheet_id) REFERENCES song_chord_sheets(id) ON DELETE SET NULL"
        ");"
    );

    if (!columnExists("setlist_items", "override_tempo")) {
        executeSimple("ALTER TABLE setlist_items ADD COLUMN override_tempo INTEGER;");
    }
    if (!columnExists("setlist_items", "override_key")) {
        executeSimple("ALTER TABLE setlist_items ADD COLUMN override_key TEXT;");
    }
    if (!columnExists("setlist_items", "override_time_signature")) {
        executeSimple("ALTER TABLE setlist_items ADD COLUMN override_time_signature TEXT;");
    }
    if (!columnExists("setlist_items", "arrangement_id")) {
        executeSimple("ALTER TABLE setlist_items ADD COLUMN arrangement_id INTEGER REFERENCES arrangements(id) ON DELETE SET NULL;");
    }
    if (!columnExists("setlist_items", "chord_sheet_id")) {
        executeSimple("ALTER TABLE setlist_items ADD COLUMN chord_sheet_id INTEGER REFERENCES song_chord_sheets(id) ON DELETE SET NULL;");
    }
    if (!columnExists("setlist_items", "just_click")) {
        executeSimple("ALTER TABLE setlist_items ADD COLUMN just_click INTEGER NOT NULL DEFAULT 0;");
    }
    if (!columnExists("setlist_items", "playback_mode")) {
        executeSimple("ALTER TABLE setlist_items ADD COLUMN playback_mode INTEGER;");
    }
    if (!columnExists("setlist_items", "transition_mode")) {
        executeSimple("ALTER TABLE setlist_items ADD COLUMN transition_mode INTEGER NOT NULL DEFAULT 1;");
    }
    if (!columnExists("setlist_items", "transition_crossfade_bars")) {
        executeSimple("ALTER TABLE setlist_items ADD COLUMN transition_crossfade_bars INTEGER NOT NULL DEFAULT 1;");
    }
    if (!columnExists("setlist_items", "print_columns_override")) {
        executeSimple("ALTER TABLE setlist_items ADD COLUMN print_columns_override INTEGER;");
    }
    if (!columnExists("setlist_items", "print_font_size_override")) {
        executeSimple("ALTER TABLE setlist_items ADD COLUMN print_font_size_override REAL;");
    }
    if (!columnExists("setlist_items", "print_capo_override")) {
        executeSimple("ALTER TABLE setlist_items ADD COLUMN print_capo_override INTEGER;");
    }
    if (!columnExists("setlist_items", "print_key_override")) {
        executeSimple("ALTER TABLE setlist_items ADD COLUMN print_key_override TEXT;");
    }
    if (!columnExists("setlist_items", "print_included")) {
        executeSimple("ALTER TABLE setlist_items ADD COLUMN print_included INTEGER NOT NULL DEFAULT 1;");
    }
    if (!columnExists("setlist_items", "custom_notes")) {
        executeSimple("ALTER TABLE setlist_items ADD COLUMN custom_notes TEXT;");
    }

    executeSimple(
        "CREATE TABLE IF NOT EXISTS song_channel_routings ("
        "  song_id INTEGER NOT NULL,"
        "  output_channel_count INTEGER NOT NULL,"
        "  click_channel INTEGER NOT NULL DEFAULT 0,"
        "  guide_channel INTEGER NOT NULL DEFAULT 0,"
        "  PRIMARY KEY (song_id, output_channel_count),"
        "  FOREIGN KEY(song_id) REFERENCES songs(id) ON DELETE CASCADE"
        ");"
    );

    executeSimple(
        "CREATE TABLE IF NOT EXISTS track_channel_routings ("
        "  song_id INTEGER NOT NULL,"
        "  arrangement_id INTEGER NOT NULL DEFAULT 0,"
        "  track_key TEXT NOT NULL,"
        "  output_channel_count INTEGER NOT NULL,"
        "  output_channel INTEGER NOT NULL DEFAULT 1,"
        "  stereo_output INTEGER NOT NULL DEFAULT 0,"
        "  PRIMARY KEY (song_id, arrangement_id, track_key, output_channel_count),"
        "  FOREIGN KEY(song_id) REFERENCES songs(id) ON DELETE CASCADE"
        ");"
    );

    executeSimple(
        "CREATE TABLE IF NOT EXISTS app_settings ("
        "  key TEXT PRIMARY KEY,"
        "  value TEXT NOT NULL"
        ");"
    );

    // Indexes on foreign-key lookup columns to keep bulk & per-song queries fast
    executeSimple("CREATE INDEX IF NOT EXISTS idx_arrangements_song_id ON arrangements(song_id);");
    executeSimple("CREATE INDEX IF NOT EXISTS idx_tracks_song_id ON tracks(song_id);");
    executeSimple("CREATE INDEX IF NOT EXISTS idx_song_sections_song_id ON song_sections(song_id);");
    executeSimple("CREATE INDEX IF NOT EXISTS idx_tempo_points_song_id ON arrangement_tempo_points(song_id);");
    executeSimple("CREATE INDEX IF NOT EXISTS idx_song_chord_sheets_song_id ON song_chord_sheets(song_id);");
    executeSimple("CREATE INDEX IF NOT EXISTS idx_setlist_items_setlist_id ON setlist_items(setlist_id);");
    executeSimple("CREATE INDEX IF NOT EXISTS idx_song_channel_routings_song_id ON song_channel_routings(song_id);");
    executeSimple("CREATE INDEX IF NOT EXISTS idx_track_channel_routings_song_id ON track_channel_routings(song_id);");

    // One-time backfill: copy any existing songs.chord_sheet_path into song_chord_sheets
    {
        struct LegacySheetRow { int64_t songId; std::string title; std::string relPath; };
        std::vector<LegacySheetRow> legacySheets;
        const char* findSql =
            "SELECT s.id, s.title, s.chord_sheet_path FROM songs s "
            "WHERE s.chord_sheet_path != '' "
            "AND NOT EXISTS (SELECT 1 FROM song_chord_sheets cs WHERE cs.song_id = s.id);";
        sqlite3_stmt* fStmt = nullptr;
        if (sqlite3_prepare_v2(db_, findSql, -1, &fStmt, nullptr) == SQLITE_OK) {
            while (sqlite3_step(fStmt) == SQLITE_ROW) {
                int64_t sid = sqlite3_column_int64(fStmt, 0);
                const unsigned char* ttl = sqlite3_column_text(fStmt, 1);
                const unsigned char* fp = sqlite3_column_text(fStmt, 2);
                if (fp && *fp != '\0') {
                    legacySheets.push_back({ sid, ttl ? reinterpret_cast<const char*>(ttl) : "", reinterpret_cast<const char*>(fp) });
                }
            }
            sqlite3_finalize(fStmt);
        }
        if (!legacySheets.empty()) {
            sqlite3_stmt* insCs = nullptr;
            const char* insSql = "INSERT INTO song_chord_sheets (song_id, name, version, file_path, order_index) VALUES (?, ?, 'v1', ?, 0);";
            if (sqlite3_prepare_v2(db_, insSql, -1, &insCs, nullptr) == SQLITE_OK) {
                for (const auto& row : legacySheets) {
                    std::string chartTitle = row.title;
                    if (chartTitle.empty()) {
                        chartTitle = std::filesystem::path(row.relPath).stem().string();
                        for (char& ch : chartTitle) {
                            if (ch == '_') ch = ' ';
                        }
                        if (chartTitle.empty()) chartTitle = "Main Chart";
                    }
                    sqlite3_reset(insCs);
                    sqlite3_bind_int64(insCs, 1, row.songId);
                    sqlite3_bind_text(insCs, 2, chartTitle.c_str(), -1, SQLITE_TRANSIENT);
                    sqlite3_bind_text(insCs, 3, row.relPath.c_str(), -1, SQLITE_TRANSIENT);
                    sqlite3_step(insCs);
                }
                sqlite3_finalize(insCs);
            }
        }
    }

    // One-time backfill for pre-existing song_chord_sheets rows created before the version column existed
    if (addedChordSheetVersionCol) {
        struct ExistingCsRow { int64_t id; int64_t songId; std::string name; std::string songTitle; std::string filePath; };
        std::vector<ExistingCsRow> rows;
        const char* selSql =
            "SELECT cs.id, cs.song_id, cs.name, s.title, cs.file_path "
            "FROM song_chord_sheets cs LEFT JOIN songs s ON s.id = cs.song_id "
            "ORDER BY cs.song_id ASC, cs.order_index ASC, cs.id ASC;";
        sqlite3_stmt* sStmt = nullptr;
        if (sqlite3_prepare_v2(db_, selSql, -1, &sStmt, nullptr) == SQLITE_OK) {
            while (sqlite3_step(sStmt) == SQLITE_ROW) {
                ExistingCsRow r;
                r.id = sqlite3_column_int64(sStmt, 0);
                r.songId = sqlite3_column_int64(sStmt, 1);
                const unsigned char* nm = sqlite3_column_text(sStmt, 2);
                const unsigned char* st = sqlite3_column_text(sStmt, 3);
                const unsigned char* fp = sqlite3_column_text(sStmt, 4);
                r.name = nm ? reinterpret_cast<const char*>(nm) : "";
                r.songTitle = st ? reinterpret_cast<const char*>(st) : "";
                r.filePath = fp ? reinterpret_cast<const char*>(fp) : "";
                rows.push_back(std::move(r));
            }
            sqlite3_finalize(sStmt);
        }
        std::unordered_map<int64_t, int> countBySong;
        sqlite3_stmt* updStmt = nullptr;
        if (sqlite3_prepare_v2(db_, "UPDATE song_chord_sheets SET name = ?, version = ? WHERE id = ?;", -1, &updStmt, nullptr) == SQLITE_OK) {
            for (const auto& r : rows) {
                const int idx = ++countBySong[r.songId];
                const std::string ver = "v" + std::to_string(idx);
                std::string stem = std::filesystem::path(r.filePath).stem().string();
                for (char& ch : stem) { if (ch == '_') ch = ' '; }
                std::string newName = r.name;
                if ((newName.empty() || newName == stem) && !r.songTitle.empty()) {
                    newName = r.songTitle;
                }
                sqlite3_reset(updStmt);
                sqlite3_bind_text(updStmt, 1, newName.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(updStmt, 2, ver.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_int64(updStmt, 3, r.id);
                sqlite3_step(updStmt);
            }
            sqlite3_finalize(updStmt);
        }
    }

    // One-time automatic migration: attach any legacy song tracks/sections with arrangement_id IS NULL
    // to a default "Main" arrangement inheriting that song's tempo, key, time signature, and click subdivisions.
    std::vector<int64_t> legacySongIds;
    {
        const char* findLegacySql =
            "SELECT DISTINCT song_id FROM ("
            "  SELECT song_id FROM tracks WHERE arrangement_id IS NULL "
            "  UNION "
            "  SELECT song_id FROM song_sections WHERE arrangement_id IS NULL"
            ");";
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(db_, findLegacySql, -1, &stmt, nullptr) == SQLITE_OK) {
            while (sqlite3_step(stmt) == SQLITE_ROW) {
                legacySongIds.push_back(sqlite3_column_int64(stmt, 0));
            }
            sqlite3_finalize(stmt);
        }
    }

    for (int64_t songId : legacySongIds) {
        int64_t arrId = 0;
        {
            sqlite3_stmt* checkStmt = nullptr;
            if (sqlite3_prepare_v2(db_, "SELECT id FROM arrangements WHERE song_id = ? ORDER BY order_index ASC, id ASC LIMIT 1;", -1, &checkStmt, nullptr) == SQLITE_OK) {
                sqlite3_bind_int64(checkStmt, 1, songId);
                if (sqlite3_step(checkStmt) == SQLITE_ROW) {
                    arrId = sqlite3_column_int64(checkStmt, 0);
                }
                sqlite3_finalize(checkStmt);
            }
        }

        if (arrId == 0) {
            int tempo = 120;
            std::string key = "C";
            std::string sig = "4/4";
            int c8 = 0, c16 = 0;
            double g8 = 1.0, g16 = 1.0;

            sqlite3_stmt* sStmt = nullptr;
            if (sqlite3_prepare_v2(db_, "SELECT tempo, key, time_signature, click_eighths, click_sixteenths, click_eighths_gain, click_sixteenths_gain FROM songs WHERE id = ?;", -1, &sStmt, nullptr) == SQLITE_OK) {
                sqlite3_bind_int64(sStmt, 1, songId);
                if (sqlite3_step(sStmt) == SQLITE_ROW) {
                    tempo = sqlite3_column_int(sStmt, 0);
                    const unsigned char* k = sqlite3_column_text(sStmt, 1);
                    if (k) key = reinterpret_cast<const char*>(k);
                    const unsigned char* ts = sqlite3_column_text(sStmt, 2);
                    if (ts) sig = reinterpret_cast<const char*>(ts);
                    c8 = sqlite3_column_int(sStmt, 3);
                    c16 = sqlite3_column_int(sStmt, 4);
                    g8 = sqlite3_column_double(sStmt, 5);
                    g16 = sqlite3_column_double(sStmt, 6);
                }
                sqlite3_finalize(sStmt);
            }

            // Prefer non-empty track_key from existing tracks if present
            sqlite3_stmt* tkStmt = nullptr;
            if (sqlite3_prepare_v2(db_, "SELECT track_key FROM tracks WHERE song_id = ? AND track_key != '' LIMIT 1;", -1, &tkStmt, nullptr) == SQLITE_OK) {
                sqlite3_bind_int64(tkStmt, 1, songId);
                if (sqlite3_step(tkStmt) == SQLITE_ROW) {
                    const unsigned char* tk = sqlite3_column_text(tkStmt, 0);
                    if (tk && tk[0] != '\0') key = reinterpret_cast<const char*>(tk);
                }
                sqlite3_finalize(tkStmt);
            }

            sqlite3_stmt* insStmt = nullptr;
            const char* insSql = "INSERT INTO arrangements (song_id, name, tempo, key, time_signature, click_eighths, click_sixteenths, click_eighths_gain, click_sixteenths_gain, order_index) VALUES (?, 'Main', ?, ?, ?, ?, ?, ?, ?, 0);";
            if (sqlite3_prepare_v2(db_, insSql, -1, &insStmt, nullptr) == SQLITE_OK) {
                sqlite3_bind_int64(insStmt, 1, songId);
                sqlite3_bind_int(insStmt, 2, tempo);
                sqlite3_bind_text(insStmt, 3, key.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(insStmt, 4, sig.empty() ? "4/4" : sig.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_int(insStmt, 5, c8);
                sqlite3_bind_int(insStmt, 6, c16);
                sqlite3_bind_double(insStmt, 7, g8);
                sqlite3_bind_double(insStmt, 8, g16);
                if (sqlite3_step(insStmt) == SQLITE_DONE) {
                    arrId = sqlite3_last_insert_rowid(db_);
                }
                sqlite3_finalize(insStmt);
            }
        }

        if (arrId > 0) {
            sqlite3_stmt* upT = nullptr;
            if (sqlite3_prepare_v2(db_, "UPDATE tracks SET arrangement_id = ? WHERE song_id = ? AND arrangement_id IS NULL;", -1, &upT, nullptr) == SQLITE_OK) {
                sqlite3_bind_int64(upT, 1, arrId);
                sqlite3_bind_int64(upT, 2, songId);
                sqlite3_step(upT);
                sqlite3_finalize(upT);
            }
            sqlite3_stmt* upS = nullptr;
            if (sqlite3_prepare_v2(db_, "UPDATE song_sections SET arrangement_id = ? WHERE song_id = ? AND arrangement_id IS NULL;", -1, &upS, nullptr) == SQLITE_OK) {
                sqlite3_bind_int64(upS, 1, arrId);
                sqlite3_bind_int64(upS, 2, songId);
                sqlite3_step(upS);
                sqlite3_finalize(upS);
            }
        }
    }
}

Song DatabaseService::saveSong(Song song) {
    std::lock_guard<std::mutex> lock(dbMutex_);
    executeSimple("BEGIN TRANSACTION;");

    auto deriveSheetName = [](const std::string& path) -> std::string {
        std::string stem = std::filesystem::path(path).stem().string();
        for (char& ch : stem) {
            if (ch == '_') ch = ' ';
        }
        return stem.empty() ? "Main Chart" : stem;
    };

    if (song.chordSheets.empty() && !song.chordSheetPath.empty()) {
        SongChordSheet cs;
        cs.name = !song.title.empty() ? song.title : deriveSheetName(song.chordSheetPath);
        cs.version = "v1";
        cs.filePath = song.chordSheetPath;
        cs.orderIndex = 0;
        song.chordSheets.push_back(std::move(cs));
    } else if (!song.chordSheets.empty()) {
        song.chordSheetPath = song.chordSheets.front().filePath;
    }

    try {
        if (!song.id.has_value()) {
            sqlite3_stmt* stmt = nullptr;
            const char* sql = "INSERT INTO songs (title, artist, tempo, key, notes, time_signature, click_eighths, click_sixteenths, click_eighths_gain, click_sixteenths_gain, chord_sheet_path, click_accent, print_columns, print_font_size, print_capo, print_key) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?);";
            if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK)
                throw std::runtime_error("Prepare failed for INSERT INTO songs");

            sqlite3_bind_text(stmt, 1, song.title.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(stmt, 2, song.artist.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_int(stmt, 3, song.tempo);
            sqlite3_bind_text(stmt, 4, song.key.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(stmt, 5, song.notes.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(stmt, 6, song.timeSignature.empty() ? "4/4" : song.timeSignature.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_int(stmt, 7, song.clickEighths ? 1 : 0);
            sqlite3_bind_int(stmt, 8, song.clickSixteenths ? 1 : 0);
            sqlite3_bind_double(stmt, 9, static_cast<double>(song.clickEighthsGain));
            sqlite3_bind_double(stmt, 10, static_cast<double>(song.clickSixteenthsGain));
            sqlite3_bind_text(stmt, 11, song.chordSheetPath.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_int(stmt, 12, song.clickAccent ? 1 : 0);
            sqlite3_bind_int(stmt, 13, (song.printSettings.columns == 1 || song.printSettings.columns == 2) ? song.printSettings.columns : -1);
            sqlite3_bind_double(stmt, 14, song.printSettings.fontSizePt > 0.0f ? static_cast<double>(std::clamp(song.printSettings.fontSizePt, 7.0f, 15.0f)) : 0.0);
            sqlite3_bind_int(stmt, 15, std::clamp(song.printSettings.capoFret, 0, 11));
            sqlite3_bind_text(stmt, 16, song.printSettings.key.c_str(), -1, SQLITE_TRANSIENT);

            if (sqlite3_step(stmt) != SQLITE_DONE) {
                sqlite3_finalize(stmt);
                throw std::runtime_error("Step failed for INSERT INTO songs");
            }
            sqlite3_finalize(stmt);
            song.id = sqlite3_last_insert_rowid(db_);
        } else {
            sqlite3_stmt* stmt = nullptr;
            const char* sql = "UPDATE songs SET title = ?, artist = ?, tempo = ?, key = ?, notes = ?, time_signature = ?, click_eighths = ?, click_sixteenths = ?, click_eighths_gain = ?, click_sixteenths_gain = ?, chord_sheet_path = ?, click_accent = ?, print_columns = ?, print_font_size = ?, print_capo = ?, print_key = ? WHERE id = ?;";
            if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK)
                throw std::runtime_error("Prepare failed for UPDATE songs");

            sqlite3_bind_text(stmt, 1, song.title.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(stmt, 2, song.artist.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_int(stmt, 3, song.tempo);
            sqlite3_bind_text(stmt, 4, song.key.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(stmt, 5, song.notes.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(stmt, 6, song.timeSignature.empty() ? "4/4" : song.timeSignature.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_int(stmt, 7, song.clickEighths ? 1 : 0);
            sqlite3_bind_int(stmt, 8, song.clickSixteenths ? 1 : 0);
            sqlite3_bind_double(stmt, 9, static_cast<double>(song.clickEighthsGain));
            sqlite3_bind_double(stmt, 10, static_cast<double>(song.clickSixteenthsGain));
            sqlite3_bind_text(stmt, 11, song.chordSheetPath.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_int(stmt, 12, song.clickAccent ? 1 : 0);
            sqlite3_bind_int(stmt, 13, (song.printSettings.columns == 1 || song.printSettings.columns == 2) ? song.printSettings.columns : -1);
            sqlite3_bind_double(stmt, 14, song.printSettings.fontSizePt > 0.0f ? static_cast<double>(std::clamp(song.printSettings.fontSizePt, 7.0f, 15.0f)) : 0.0);
            sqlite3_bind_int(stmt, 15, std::clamp(song.printSettings.capoFret, 0, 11));
            sqlite3_bind_text(stmt, 16, song.printSettings.key.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_int64(stmt, 17, *song.id);

            if (sqlite3_step(stmt) != SQLITE_DONE) {
                sqlite3_finalize(stmt);
                throw std::runtime_error("Step failed for UPDATE songs");
            }
            sqlite3_finalize(stmt);

            // Recreate tracks & sections (re-inserted per arrangement below)
            sqlite3_stmt* delStmt = nullptr;
            if (sqlite3_prepare_v2(db_, "DELETE FROM tracks WHERE song_id = ?;", -1, &delStmt, nullptr) == SQLITE_OK) {
                sqlite3_bind_int64(delStmt, 1, *song.id);
                sqlite3_step(delStmt);
                sqlite3_finalize(delStmt);
            }

            sqlite3_stmt* delSecStmt = nullptr;
            if (sqlite3_prepare_v2(db_, "DELETE FROM song_sections WHERE song_id = ?;", -1, &delSecStmt, nullptr) == SQLITE_OK) {
                sqlite3_bind_int64(delSecStmt, 1, *song.id);
                sqlite3_step(delSecStmt);
                sqlite3_finalize(delSecStmt);
            }

            sqlite3_stmt* delTempoStmt = nullptr;
            if (sqlite3_prepare_v2(db_, "DELETE FROM arrangement_tempo_points WHERE song_id = ?;", -1, &delTempoStmt, nullptr) == SQLITE_OK) {
                sqlite3_bind_int64(delTempoStmt, 1, *song.id);
                sqlite3_step(delTempoStmt);
                sqlite3_finalize(delTempoStmt);
            }
        }

        // Backwards compatibility: if caller populated legacy song.tracks / song.sections without arrangements,
        // wrap them into a default "Main" arrangement so everything is stored uniformly.
        if (song.arrangements.empty() && (!song.tracks.empty() || !song.sections.empty() || !song.tempoPoints.empty())) {
            SongArrangement mainArr;
            mainArr.name = "Main";
            mainArr.tempo = song.tempo;
            mainArr.key = song.key;
            mainArr.timeSignature = song.timeSignature.empty() ? "4/4" : song.timeSignature;
            mainArr.clickAccent = song.clickAccent;
            mainArr.clickEighths = song.clickEighths;
            mainArr.clickSixteenths = song.clickSixteenths;
            mainArr.clickEighthsGain = song.clickEighthsGain;
            mainArr.clickSixteenthsGain = song.clickSixteenthsGain;
            mainArr.audioAnchorSeconds = std::max(0.0, song.audioAnchorSeconds);
            mainArr.audioAnchorBar = std::max(1, song.audioAnchorBar);
            mainArr.tracks = song.tracks;
            mainArr.sections = song.sections;
            mainArr.tempoPoints = song.tempoPoints;
            song.arrangements.push_back(std::move(mainArr));
        }

        // Upsert arrangements while preserving existing IDs so setlist_items.arrangement_id stays intact
        std::set<int64_t> keptArrangementIds;
        sqlite3_stmt* insArrStmt = nullptr;
        const char* insArrSql = "INSERT INTO arrangements (song_id, name, tempo, key, time_signature, click_eighths, click_sixteenths, click_eighths_gain, click_sixteenths_gain, audio_anchor_seconds, audio_anchor_bar, order_index, click_accent, chord_flow, click_only) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?);";
        if (sqlite3_prepare_v2(db_, insArrSql, -1, &insArrStmt, nullptr) != SQLITE_OK)
            throw std::runtime_error("Prepare failed for INSERT INTO arrangements");

        sqlite3_stmt* updArrStmt = nullptr;
        const char* updArrSql = "UPDATE arrangements SET name = ?, tempo = ?, key = ?, time_signature = ?, click_eighths = ?, click_sixteenths = ?, click_eighths_gain = ?, click_sixteenths_gain = ?, audio_anchor_seconds = ?, audio_anchor_bar = ?, order_index = ?, click_accent = ?, chord_flow = ?, click_only = ? WHERE id = ? AND song_id = ?;";
        if (sqlite3_prepare_v2(db_, updArrSql, -1, &updArrStmt, nullptr) != SQLITE_OK) {
            sqlite3_finalize(insArrStmt);
            throw std::runtime_error("Prepare failed for UPDATE arrangements");
        }

        for (size_t i = 0; i < song.arrangements.size(); ++i) {
            auto& arr = song.arrangements[i];
            std::string arrName = arr.name.empty() ? "Main" : arr.name;
            std::string arrKey = arr.key.empty() ? (song.key.empty() ? "C" : song.key) : arr.key;
            std::string arrSig = arr.timeSignature.empty() ? (song.timeSignature.empty() ? "4/4" : song.timeSignature) : arr.timeSignature;
            int arrTempo = (arr.tempo > 0) ? arr.tempo : song.tempo;
            arr.audioAnchorSeconds = std::max(0.0, arr.audioAnchorSeconds);
            arr.audioAnchorBar = std::max(1, arr.audioAnchorBar);

            bool updatedExisting = false;
            if (arr.id.has_value()) {
                sqlite3_reset(updArrStmt);
                sqlite3_bind_text(updArrStmt, 1, arrName.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_int(updArrStmt, 2, arrTempo);
                sqlite3_bind_text(updArrStmt, 3, arrKey.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(updArrStmt, 4, arrSig.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_int(updArrStmt, 5, arr.clickEighths ? 1 : 0);
                sqlite3_bind_int(updArrStmt, 6, arr.clickSixteenths ? 1 : 0);
                sqlite3_bind_double(updArrStmt, 7, static_cast<double>(arr.clickEighthsGain));
                sqlite3_bind_double(updArrStmt, 8, static_cast<double>(arr.clickSixteenthsGain));
                sqlite3_bind_double(updArrStmt, 9, arr.audioAnchorSeconds);
                sqlite3_bind_int(updArrStmt, 10, arr.audioAnchorBar);
                sqlite3_bind_int(updArrStmt, 11, static_cast<int>(i));
                sqlite3_bind_int(updArrStmt, 12, arr.clickAccent ? 1 : 0);
                sqlite3_bind_text(updArrStmt, 13, arr.chordFlow.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_int(updArrStmt, 14, arr.clickOnly ? 1 : 0);
                sqlite3_bind_int64(updArrStmt, 15, *arr.id);
                sqlite3_bind_int64(updArrStmt, 16, *song.id);
                if (sqlite3_step(updArrStmt) == SQLITE_DONE && sqlite3_changes(db_) > 0) {
                    updatedExisting = true;
                    keptArrangementIds.insert(*arr.id);
                }
            }

            if (!updatedExisting) {
                sqlite3_reset(insArrStmt);
                sqlite3_bind_int64(insArrStmt, 1, *song.id);
                sqlite3_bind_text(insArrStmt, 2, arrName.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_int(insArrStmt, 3, arrTempo);
                sqlite3_bind_text(insArrStmt, 4, arrKey.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(insArrStmt, 5, arrSig.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_int(insArrStmt, 6, arr.clickEighths ? 1 : 0);
                sqlite3_bind_int(insArrStmt, 7, arr.clickSixteenths ? 1 : 0);
                sqlite3_bind_double(insArrStmt, 8, static_cast<double>(arr.clickEighthsGain));
                sqlite3_bind_double(insArrStmt, 9, static_cast<double>(arr.clickSixteenthsGain));
                sqlite3_bind_double(insArrStmt, 10, arr.audioAnchorSeconds);
                sqlite3_bind_int(insArrStmt, 11, arr.audioAnchorBar);
                sqlite3_bind_int(insArrStmt, 12, static_cast<int>(i));
                sqlite3_bind_int(insArrStmt, 13, arr.clickAccent ? 1 : 0);
                sqlite3_bind_text(insArrStmt, 14, arr.chordFlow.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_int(insArrStmt, 15, arr.clickOnly ? 1 : 0);
                if (sqlite3_step(insArrStmt) == SQLITE_DONE) {
                    arr.id = sqlite3_last_insert_rowid(db_);
                    keptArrangementIds.insert(*arr.id);
                }
            }
        }
        sqlite3_finalize(insArrStmt);
        sqlite3_finalize(updArrStmt);

        // Delete arrangements that were removed from this song
        {
            std::vector<int64_t> existingIds;
            sqlite3_stmt* qStmt = nullptr;
            if (sqlite3_prepare_v2(db_, "SELECT id FROM arrangements WHERE song_id = ?;", -1, &qStmt, nullptr) == SQLITE_OK) {
                sqlite3_bind_int64(qStmt, 1, *song.id);
                while (sqlite3_step(qStmt) == SQLITE_ROW) {
                    existingIds.push_back(sqlite3_column_int64(qStmt, 0));
                }
                sqlite3_finalize(qStmt);
            }
            sqlite3_stmt* delArrStmt = nullptr;
            sqlite3_stmt* delTrackRouteStmt = nullptr;
            sqlite3_prepare_v2(db_, "DELETE FROM track_channel_routings WHERE song_id = ? AND arrangement_id = ?;", -1, &delTrackRouteStmt, nullptr);
            if (sqlite3_prepare_v2(db_, "DELETE FROM arrangements WHERE id = ?;", -1, &delArrStmt, nullptr) == SQLITE_OK) {
                for (int64_t existingId : existingIds) {
                    if (keptArrangementIds.find(existingId) == keptArrangementIds.end()) {
                        sqlite3_reset(delArrStmt);
                        sqlite3_bind_int64(delArrStmt, 1, existingId);
                        sqlite3_step(delArrStmt);
                        if (delTrackRouteStmt) {
                            sqlite3_reset(delTrackRouteStmt);
                            sqlite3_bind_int64(delTrackRouteStmt, 1, *song.id);
                            sqlite3_bind_int64(delTrackRouteStmt, 2, existingId);
                            sqlite3_step(delTrackRouteStmt);
                        }
                    }
                }
                sqlite3_finalize(delArrStmt);
            }
            if (delTrackRouteStmt) sqlite3_finalize(delTrackRouteStmt);
        }

        // Insert tracks and sections for every arrangement
        sqlite3_stmt* trackStmt = nullptr;
        const char* insertTrackSql = "INSERT INTO tracks (song_id, arrangement_id, name, file_path, output_channel, gain, muted, track_key, num_channels, stereo_output) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?);";
        if (sqlite3_prepare_v2(db_, insertTrackSql, -1, &trackStmt, nullptr) != SQLITE_OK)
            throw std::runtime_error("Prepare failed for INSERT INTO tracks");

        sqlite3_stmt* secStmt = nullptr;
        const char* insertSecSql = "INSERT INTO song_sections (song_id, arrangement_id, name, length_bars, order_index, click_eighths, click_sixteenths, direction, midi_cue) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?);";
        if (sqlite3_prepare_v2(db_, insertSecSql, -1, &secStmt, nullptr) != SQLITE_OK) {
            sqlite3_finalize(trackStmt);
            throw std::runtime_error("Prepare failed for INSERT INTO song_sections");
        }

        sqlite3_stmt* tempoStmt = nullptr;
        const char* insertTempoSql = "INSERT INTO arrangement_tempo_points (song_id, arrangement_id, bar, beat, bpm, ramp_bars, order_index, time_signature) VALUES (?, ?, ?, ?, ?, ?, ?, ?);";
        if (sqlite3_prepare_v2(db_, insertTempoSql, -1, &tempoStmt, nullptr) != SQLITE_OK) {
            sqlite3_finalize(trackStmt);
            sqlite3_finalize(secStmt);
            throw std::runtime_error("Prepare failed for INSERT INTO arrangement_tempo_points");
        }

        for (auto& arr : song.arrangements) {
            if (!arr.id.has_value()) continue;

            for (auto& track : arr.tracks) {
                sqlite3_reset(trackStmt);
                sqlite3_bind_int64(trackStmt, 1, *song.id);
                sqlite3_bind_int64(trackStmt, 2, *arr.id);
                sqlite3_bind_text(trackStmt, 3, track.name.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(trackStmt, 4, track.filePath.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_int(trackStmt, 5, track.outputChannel);
                sqlite3_bind_double(trackStmt, 6, static_cast<double>(track.gain));
                sqlite3_bind_int(trackStmt, 7, track.muted ? 1 : 0);
                sqlite3_bind_text(trackStmt, 8, track.trackKey.empty() ? arr.key.c_str() : track.trackKey.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_int(trackStmt, 9, track.numChannels);
                sqlite3_bind_int(trackStmt, 10, track.stereoOutput ? 1 : 0);

                if (sqlite3_step(trackStmt) == SQLITE_DONE) {
                    track.id = sqlite3_last_insert_rowid(db_);
                }
            }

            for (size_t i = 0; i < arr.sections.size(); ++i) {
                auto& sec = arr.sections[i];
                sec.orderIndex = static_cast<int>(i);
                sqlite3_reset(secStmt);
                sqlite3_bind_int64(secStmt, 1, *song.id);
                sqlite3_bind_int64(secStmt, 2, *arr.id);
                sqlite3_bind_text(secStmt, 3, sec.name.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_int(secStmt, 4, std::max(1, sec.lengthBars));
                sqlite3_bind_int(secStmt, 5, sec.orderIndex);
                sqlite3_bind_int(secStmt, 6, std::clamp(sec.clickEighths, -1, 1));
                sqlite3_bind_int(secStmt, 7, std::clamp(sec.clickSixteenths, -1, 1));
                const std::string dirTrimmed = sec.trimmedDirection();
                sqlite3_bind_text(secStmt, 8, dirTrimmed.c_str(), -1, SQLITE_TRANSIENT);
                const std::string midiCueSer = sec.parsedMidiCue().serialize();
                sqlite3_bind_text(secStmt, 9, midiCueSer.c_str(), -1, SQLITE_TRANSIENT);

                if (sqlite3_step(secStmt) == SQLITE_DONE) {
                    sec.id = sqlite3_last_insert_rowid(db_);
                }
            }

            for (size_t i = 0; i < arr.tempoPoints.size(); ++i) {
                auto& pt = arr.tempoPoints[i];
                pt.orderIndex = static_cast<int>(i);
                const double persistedBpm = pt.hasTempoChange() ? std::clamp(pt.bpm, 20.0, 300.0) : 0.0;
                const double persistedRamp = pt.hasTempoChange() ? std::max(0.0, pt.rampBars) : 0.0;
                sqlite3_reset(tempoStmt);
                sqlite3_bind_int64(tempoStmt, 1, *song.id);
                sqlite3_bind_int64(tempoStmt, 2, *arr.id);
                sqlite3_bind_int(tempoStmt, 3, std::max(1, pt.bar));
                sqlite3_bind_double(tempoStmt, 4, std::max(1.0, pt.beat));
                sqlite3_bind_double(tempoStmt, 5, persistedBpm);
                sqlite3_bind_double(tempoStmt, 6, persistedRamp);
                sqlite3_bind_int(tempoStmt, 7, pt.orderIndex);
                sqlite3_bind_text(tempoStmt, 8, pt.timeSignature.c_str(), -1, SQLITE_TRANSIENT);

                if (sqlite3_step(tempoStmt) == SQLITE_DONE) {
                    pt.id = sqlite3_last_insert_rowid(db_);
                }
            }
        }

        sqlite3_finalize(trackStmt);
        sqlite3_finalize(secStmt);
        sqlite3_finalize(tempoStmt);

        // Upsert song_chord_sheets while preserving existing IDs so setlist_items.chord_sheet_id stays intact
        {
            std::set<int64_t> keptSheetIds;
            sqlite3_stmt* insCsStmt = nullptr;
            const char* insCsSql = "INSERT INTO song_chord_sheets (song_id, name, version, file_path, order_index) VALUES (?, ?, ?, ?, ?);";
            if (sqlite3_prepare_v2(db_, insCsSql, -1, &insCsStmt, nullptr) != SQLITE_OK)
                throw std::runtime_error("Prepare failed for INSERT INTO song_chord_sheets");

            sqlite3_stmt* updCsStmt = nullptr;
            const char* updCsSql = "UPDATE song_chord_sheets SET name = ?, version = ?, file_path = ?, order_index = ? WHERE id = ? AND song_id = ?;";
            if (sqlite3_prepare_v2(db_, updCsSql, -1, &updCsStmt, nullptr) != SQLITE_OK) {
                sqlite3_finalize(insCsStmt);
                throw std::runtime_error("Prepare failed for UPDATE song_chord_sheets");
            }

            for (size_t i = 0; i < song.chordSheets.size(); ++i) {
                auto& cs = song.chordSheets[i];
                cs.orderIndex = static_cast<int>(i);
                std::string csName = cs.name.empty()
                    ? (!song.title.empty() ? song.title : deriveSheetName(cs.filePath))
                    : cs.name;
                cs.name = csName;
                if (cs.version.empty()) {
                    cs.version = "v" + std::to_string(i + 1);
                }

                bool updatedExisting = false;
                if (cs.id.has_value()) {
                    sqlite3_reset(updCsStmt);
                    sqlite3_bind_text(updCsStmt, 1, csName.c_str(), -1, SQLITE_TRANSIENT);
                    sqlite3_bind_text(updCsStmt, 2, cs.version.c_str(), -1, SQLITE_TRANSIENT);
                    sqlite3_bind_text(updCsStmt, 3, cs.filePath.c_str(), -1, SQLITE_TRANSIENT);
                    sqlite3_bind_int(updCsStmt, 4, cs.orderIndex);
                    sqlite3_bind_int64(updCsStmt, 5, *cs.id);
                    sqlite3_bind_int64(updCsStmt, 6, *song.id);
                    if (sqlite3_step(updCsStmt) == SQLITE_DONE && sqlite3_changes(db_) > 0) {
                        updatedExisting = true;
                        keptSheetIds.insert(*cs.id);
                    }
                }
                if (!updatedExisting) {
                    sqlite3_reset(insCsStmt);
                    sqlite3_bind_int64(insCsStmt, 1, *song.id);
                    sqlite3_bind_text(insCsStmt, 2, csName.c_str(), -1, SQLITE_TRANSIENT);
                    sqlite3_bind_text(insCsStmt, 3, cs.version.c_str(), -1, SQLITE_TRANSIENT);
                    sqlite3_bind_text(insCsStmt, 4, cs.filePath.c_str(), -1, SQLITE_TRANSIENT);
                    sqlite3_bind_int(insCsStmt, 5, cs.orderIndex);
                    if (sqlite3_step(insCsStmt) == SQLITE_DONE) {
                        cs.id = sqlite3_last_insert_rowid(db_);
                        keptSheetIds.insert(*cs.id);
                    }
                }
            }
            sqlite3_finalize(insCsStmt);
            sqlite3_finalize(updCsStmt);

            // Delete chord sheet rows removed from this song
            std::vector<int64_t> existingSheetIds;
            sqlite3_stmt* selCsStmt = nullptr;
            if (sqlite3_prepare_v2(db_, "SELECT id FROM song_chord_sheets WHERE song_id = ?;", -1, &selCsStmt, nullptr) == SQLITE_OK) {
                sqlite3_bind_int64(selCsStmt, 1, *song.id);
                while (sqlite3_step(selCsStmt) == SQLITE_ROW) {
                    existingSheetIds.push_back(sqlite3_column_int64(selCsStmt, 0));
                }
                sqlite3_finalize(selCsStmt);
            }
            sqlite3_stmt* delCsStmt = nullptr;
            if (sqlite3_prepare_v2(db_, "DELETE FROM song_chord_sheets WHERE id = ? AND song_id = ?;", -1, &delCsStmt, nullptr) == SQLITE_OK) {
                for (int64_t exId : existingSheetIds) {
                    if (keptSheetIds.find(exId) == keptSheetIds.end()) {
                        sqlite3_reset(delCsStmt);
                        sqlite3_bind_int64(delCsStmt, 1, exId);
                        sqlite3_bind_int64(delCsStmt, 2, *song.id);
                        sqlite3_step(delCsStmt);
                    }
                }
                sqlite3_finalize(delCsStmt);
            }
        }

        // Keep legacy top-level mirrors in sync with first arrangement
        if (!song.arrangements.empty()) {
            song.tracks = song.arrangements.front().tracks;
            song.sections = song.arrangements.front().sections;
            song.tempoPoints = song.arrangements.front().tempoPoints;
            song.audioAnchorSeconds = song.arrangements.front().audioAnchorSeconds;
            song.audioAnchorBar = song.arrangements.front().audioAnchorBar;
        } else {
            song.tracks.clear();
            song.sections.clear();
            song.tempoPoints.clear();
            song.audioAnchorSeconds = 0.0;
            song.audioAnchorBar = 1;
        }

        executeSimple("COMMIT;");
    } catch (...) {
        executeSimple("ROLLBACK;");
        throw;
    }

    return song;
}

std::vector<SongTrack> DatabaseService::listTracksForSong(int64_t songId) {
    std::lock_guard<std::mutex> lock(dbMutex_);
    std::vector<SongTrack> tracks;

    const char* sql = "SELECT id, name, file_path, output_channel, gain, muted, track_key, num_channels, stereo_output FROM tracks WHERE song_id = ? ORDER BY output_channel ASC, id ASC;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK)
        return tracks;

    sqlite3_bind_int64(stmt, 1, songId);
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        SongTrack t;
        t.id = sqlite3_column_int64(stmt, 0);
        const unsigned char* name = sqlite3_column_text(stmt, 1);
        t.name = name ? reinterpret_cast<const char*>(name) : "";
        const unsigned char* fp = sqlite3_column_text(stmt, 2);
        t.filePath = fp ? reinterpret_cast<const char*>(fp) : "";
        t.outputChannel = sqlite3_column_int(stmt, 3);
        t.gain = static_cast<float>(sqlite3_column_double(stmt, 4));
        t.muted = sqlite3_column_int(stmt, 5) != 0;
        const unsigned char* tk = sqlite3_column_text(stmt, 6);
        t.trackKey = tk ? reinterpret_cast<const char*>(tk) : "";
        t.numChannels = sqlite3_column_int(stmt, 7);
        t.stereoOutput = sqlite3_column_int(stmt, 8) != 0;
        tracks.push_back(t);
    }
    sqlite3_finalize(stmt);
    return tracks;
}

void DatabaseService::updateTrackMix(int64_t trackId, float gain, int outputChannel, bool stereoOutput) {
    std::lock_guard<std::mutex> lock(dbMutex_);
    const char* sql = "UPDATE tracks SET gain = ?, output_channel = ?, stereo_output = ? WHERE id = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_double(stmt, 1, static_cast<double>(gain));
        sqlite3_bind_int(stmt, 2, outputChannel);
        sqlite3_bind_int(stmt, 3, stereoOutput ? 1 : 0);
        sqlite3_bind_int64(stmt, 4, trackId);
        sqlite3_step(stmt);
        sqlite3_finalize(stmt);
    }
}

void DatabaseService::updateTrackGain(int64_t trackId, float gain) {
    std::lock_guard<std::mutex> lock(dbMutex_);
    const char* sql = "UPDATE tracks SET gain = ? WHERE id = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_double(stmt, 1, static_cast<double>(gain));
        sqlite3_bind_int64(stmt, 2, trackId);
        sqlite3_step(stmt);
        sqlite3_finalize(stmt);
    }
}

std::string DatabaseService::makeTrackRoutingKey(const SongTrack& track) {
    if (!track.filePath.empty()) {
        std::string normalized = track.filePath;
        for (char& ch : normalized) {
            if (ch == '\\') ch = '/';
        }
        std::string fname = std::filesystem::path(normalized).filename().string();
        if (!fname.empty()) {
            return fname;
        }
        return normalized;
    }
    return track.name;
}

std::optional<DatabaseService::ClickGuideRouting> DatabaseService::loadSongClickGuideRouting(int64_t songId,
                                                                                             int outputChannelCount) {
    std::lock_guard<std::mutex> lock(dbMutex_);
    const int chCount = std::max(1, outputChannelCount);
    const char* sql =
        "SELECT click_channel, guide_channel FROM song_channel_routings "
        "WHERE song_id = ? AND output_channel_count = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) {
        return std::nullopt;
    }
    sqlite3_bind_int64(stmt, 1, songId);
    sqlite3_bind_int(stmt, 2, chCount);
    std::optional<ClickGuideRouting> result;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        ClickGuideRouting r;
        r.clickChannel = std::clamp(sqlite3_column_int(stmt, 0), 0, chCount - 1);
        r.guideChannel = std::clamp(sqlite3_column_int(stmt, 1), 0, chCount - 1);
        result = r;
    }
    sqlite3_finalize(stmt);
    return result;
}

void DatabaseService::saveSongClickGuideRouting(int64_t songId,
                                                int outputChannelCount,
                                                int clickChannel,
                                                int guideChannel) {
    std::lock_guard<std::mutex> lock(dbMutex_);
    const int chCount = std::max(1, outputChannelCount);
    const int safeClick = std::clamp(clickChannel, 0, chCount - 1);
    const int safeGuide = std::clamp(guideChannel, 0, chCount - 1);
    const char* sql =
        "INSERT INTO song_channel_routings (song_id, output_channel_count, click_channel, guide_channel) "
        "VALUES (?, ?, ?, ?) "
        "ON CONFLICT(song_id, output_channel_count) DO UPDATE SET "
        "click_channel = excluded.click_channel, guide_channel = excluded.guide_channel;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_int64(stmt, 1, songId);
        sqlite3_bind_int(stmt, 2, chCount);
        sqlite3_bind_int(stmt, 3, safeClick);
        sqlite3_bind_int(stmt, 4, safeGuide);
        sqlite3_step(stmt);
        sqlite3_finalize(stmt);
    }
}

std::unordered_map<std::string, DatabaseService::TrackChannelRouting> DatabaseService::loadTrackChannelRoutings(
    int64_t songId,
    int64_t arrangementId,
    int outputChannelCount) {
    std::lock_guard<std::mutex> lock(dbMutex_);
    std::unordered_map<std::string, TrackChannelRouting> result;
    const int chCount = std::max(1, outputChannelCount);
    const char* sql =
        "SELECT track_key, output_channel, stereo_output FROM track_channel_routings "
        "WHERE song_id = ? AND arrangement_id = ? AND output_channel_count = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) {
        return result;
    }
    sqlite3_bind_int64(stmt, 1, songId);
    sqlite3_bind_int64(stmt, 2, arrangementId);
    sqlite3_bind_int(stmt, 3, chCount);
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        const unsigned char* tk = sqlite3_column_text(stmt, 0);
        if (!tk || *tk == '\0') continue;
        TrackChannelRouting r;
        const bool wantStereo = (sqlite3_column_int(stmt, 2) != 0) && (chCount >= 2);
        r.stereoOutput = wantStereo;
        r.outputChannel = wantStereo
                              ? std::clamp(sqlite3_column_int(stmt, 1), 0, chCount - 2)
                              : std::clamp(sqlite3_column_int(stmt, 1), 0, chCount - 1);
        result[reinterpret_cast<const char*>(tk)] = r;
    }
    sqlite3_finalize(stmt);
    return result;
}

void DatabaseService::saveTrackChannelRouting(int64_t songId,
                                              int64_t arrangementId,
                                              const std::string& trackKey,
                                              int outputChannelCount,
                                              int outputChannel,
                                              bool stereoOutput) {
    if (trackKey.empty()) return;
    std::lock_guard<std::mutex> lock(dbMutex_);
    const int chCount = std::max(1, outputChannelCount);
    const bool safeStereo = stereoOutput && (chCount >= 2);
    const int safeCh = safeStereo
                           ? std::clamp(outputChannel, 0, chCount - 2)
                           : std::clamp(outputChannel, 0, chCount - 1);
    const char* sql =
        "INSERT INTO track_channel_routings "
        "(song_id, arrangement_id, track_key, output_channel_count, output_channel, stereo_output) "
        "VALUES (?, ?, ?, ?, ?, ?) "
        "ON CONFLICT(song_id, arrangement_id, track_key, output_channel_count) DO UPDATE SET "
        "output_channel = excluded.output_channel, stereo_output = excluded.stereo_output;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_int64(stmt, 1, songId);
        sqlite3_bind_int64(stmt, 2, arrangementId);
        sqlite3_bind_text(stmt, 3, trackKey.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_int(stmt, 4, chCount);
        sqlite3_bind_int(stmt, 5, safeCh);
        sqlite3_bind_int(stmt, 6, safeStereo ? 1 : 0);
        sqlite3_step(stmt);
        sqlite3_finalize(stmt);
    }
}

void DatabaseService::updateTrackMuted(int64_t trackId, bool muted) {
    std::lock_guard<std::mutex> lock(dbMutex_);
    const char* sql = "UPDATE tracks SET muted = ? WHERE id = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_int(stmt, 1, muted ? 1 : 0);
        sqlite3_bind_int64(stmt, 2, trackId);
        sqlite3_step(stmt);
        sqlite3_finalize(stmt);
    }
}

void DatabaseService::updateSongBaseParams(int64_t songId,
                                           int tempo,
                                           const std::string& key,
                                           const std::string& timeSignature) {
    std::lock_guard<std::mutex> lock(dbMutex_);
    const char* sql = "UPDATE songs SET tempo = ?, key = ?, time_signature = ? WHERE id = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_int(stmt, 1, std::clamp(tempo, 20, 300));
        sqlite3_bind_text(stmt, 2, key.empty() ? "C" : key.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(stmt, 3, timeSignature.empty() ? "4/4" : timeSignature.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_int64(stmt, 4, songId);
        sqlite3_step(stmt);
        sqlite3_finalize(stmt);
    }
}

void DatabaseService::updateSongChordSheetPath(int64_t songId, const std::string& chordSheetPath) {
    std::lock_guard<std::mutex> lock(dbMutex_);
    executeSimple("BEGIN TRANSACTION;");
    try {
        {
            const char* sql = "UPDATE songs SET chord_sheet_path = ? WHERE id = ?;";
            sqlite3_stmt* stmt = nullptr;
            if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) == SQLITE_OK) {
                sqlite3_bind_text(stmt, 1, chordSheetPath.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_int64(stmt, 2, songId);
                sqlite3_step(stmt);
                sqlite3_finalize(stmt);
            }
        }
        if (chordSheetPath.empty()) {
            sqlite3_stmt* delStmt = nullptr;
            if (sqlite3_prepare_v2(db_, "DELETE FROM song_chord_sheets WHERE song_id = ?;", -1, &delStmt, nullptr) == SQLITE_OK) {
                sqlite3_bind_int64(delStmt, 1, songId);
                sqlite3_step(delStmt);
                sqlite3_finalize(delStmt);
            }
        } else {
            int64_t firstId = 0;
            sqlite3_stmt* selStmt = nullptr;
            if (sqlite3_prepare_v2(db_, "SELECT id FROM song_chord_sheets WHERE song_id = ? ORDER BY order_index ASC, id ASC LIMIT 1;", -1, &selStmt, nullptr) == SQLITE_OK) {
                sqlite3_bind_int64(selStmt, 1, songId);
                if (sqlite3_step(selStmt) == SQLITE_ROW) {
                    firstId = sqlite3_column_int64(selStmt, 0);
                }
                sqlite3_finalize(selStmt);
            }
            std::string songTitle;
            {
                sqlite3_stmt* titleStmt = nullptr;
                if (sqlite3_prepare_v2(db_, "SELECT title FROM songs WHERE id = ?;", -1, &titleStmt, nullptr) == SQLITE_OK) {
                    sqlite3_bind_int64(titleStmt, 1, songId);
                    if (sqlite3_step(titleStmt) == SQLITE_ROW) {
                        const unsigned char* tt = sqlite3_column_text(titleStmt, 0);
                        if (tt) songTitle = reinterpret_cast<const char*>(tt);
                    }
                    sqlite3_finalize(titleStmt);
                }
            }
            std::string derived = songTitle;
            if (derived.empty()) {
                derived = std::filesystem::path(chordSheetPath).stem().string();
                for (char& ch : derived) {
                    if (ch == '_') ch = ' ';
                }
                if (derived.empty()) derived = "Main Chart";
            }

            if (firstId > 0) {
                sqlite3_stmt* updStmt = nullptr;
                if (sqlite3_prepare_v2(db_, "UPDATE song_chord_sheets SET file_path = ? WHERE id = ?;", -1, &updStmt, nullptr) == SQLITE_OK) {
                    sqlite3_bind_text(updStmt, 1, chordSheetPath.c_str(), -1, SQLITE_TRANSIENT);
                    sqlite3_bind_int64(updStmt, 2, firstId);
                    sqlite3_step(updStmt);
                    sqlite3_finalize(updStmt);
                }
            } else {
                sqlite3_stmt* insStmt = nullptr;
                if (sqlite3_prepare_v2(db_, "INSERT INTO song_chord_sheets (song_id, name, version, file_path, order_index) VALUES (?, ?, 'v1', ?, 0);", -1, &insStmt, nullptr) == SQLITE_OK) {
                    sqlite3_bind_int64(insStmt, 1, songId);
                    sqlite3_bind_text(insStmt, 2, derived.c_str(), -1, SQLITE_TRANSIENT);
                    sqlite3_bind_text(insStmt, 3, chordSheetPath.c_str(), -1, SQLITE_TRANSIENT);
                    sqlite3_step(insStmt);
                    sqlite3_finalize(insStmt);
                }
            }
        }
        executeSimple("COMMIT;");
    } catch (...) {
        executeSimple("ROLLBACK;");
        throw;
    }
}

namespace {

std::string normalizeVersionKey(const std::string& raw) {
    size_t start = 0;
    while (start < raw.size() && std::isspace(static_cast<unsigned char>(raw[start]))) ++start;
    size_t end = raw.size();
    while (end > start && std::isspace(static_cast<unsigned char>(raw[end - 1]))) --end;
    std::string out = raw.substr(start, end - start);
    for (char& ch : out) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return out;
}

} // namespace

bool DatabaseService::hasDuplicateChordSheetVersion(int64_t songId,
                                                   const std::string& version,
                                                   std::optional<int64_t> excludeChordSheetId) {
    std::lock_guard<std::mutex> lock(dbMutex_);
    const std::string targetKey = normalizeVersionKey(version);
    sqlite3_stmt* stmt = nullptr;
    bool duplicate = false;
    if (sqlite3_prepare_v2(db_, "SELECT id, version FROM song_chord_sheets WHERE song_id = ?;", -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_int64(stmt, 1, songId);
        while (sqlite3_step(stmt) == SQLITE_ROW) {
            const int64_t rowId = sqlite3_column_int64(stmt, 0);
            if (excludeChordSheetId.has_value() && rowId == *excludeChordSheetId) {
                continue;
            }
            const unsigned char* vTxt = sqlite3_column_text(stmt, 1);
            const std::string rowKey = normalizeVersionKey(vTxt ? reinterpret_cast<const char*>(vTxt) : "");
            if (rowKey == targetKey) {
                duplicate = true;
                break;
            }
        }
        sqlite3_finalize(stmt);
    }
    return duplicate;
}

SongChordSheet DatabaseService::addSongChordSheet(int64_t songId,
                                                  const std::string& name,
                                                  const std::string& filePath,
                                                  const std::string& version) {
    std::lock_guard<std::mutex> lock(dbMutex_);
    SongChordSheet out;
    out.name = name;
    out.version = version;
    out.filePath = filePath;

    executeSimple("BEGIN TRANSACTION;");
    try {
        if (out.name.empty()) {
            sqlite3_stmt* titleStmt = nullptr;
            if (sqlite3_prepare_v2(db_, "SELECT title FROM songs WHERE id = ?;", -1, &titleStmt, nullptr) == SQLITE_OK) {
                sqlite3_bind_int64(titleStmt, 1, songId);
                if (sqlite3_step(titleStmt) == SQLITE_ROW) {
                    const unsigned char* tt = sqlite3_column_text(titleStmt, 0);
                    if (tt) out.name = reinterpret_cast<const char*>(tt);
                }
                sqlite3_finalize(titleStmt);
            }
            if (out.name.empty()) {
                std::string derived = std::filesystem::path(filePath).stem().string();
                for (char& ch : derived) {
                    if (ch == '_') ch = ' ';
                }
                out.name = derived.empty() ? "Main Chart" : derived;
            }
        }

        int nextOrder = 0;
        int existingCount = 0;
        int maxV = 0;
        std::set<std::string> existingVersionKeys;
        {
            sqlite3_stmt* exStmt = nullptr;
            if (sqlite3_prepare_v2(db_, "SELECT order_index, version FROM song_chord_sheets WHERE song_id = ?;", -1, &exStmt, nullptr) == SQLITE_OK) {
                sqlite3_bind_int64(exStmt, 1, songId);
                while (sqlite3_step(exStmt) == SQLITE_ROW) {
                    ++existingCount;
                    nextOrder = std::max(nextOrder, sqlite3_column_int(exStmt, 0) + 1);
                    const unsigned char* vTxt = sqlite3_column_text(exStmt, 1);
                    std::string vStr = vTxt ? reinterpret_cast<const char*>(vTxt) : "";
                    existingVersionKeys.insert(normalizeVersionKey(vStr));
                    if (vStr.size() >= 2 && (vStr[0] == 'v' || vStr[0] == 'V')) {
                        bool digits = true;
                        for (size_t i = 1; i < vStr.size(); ++i) {
                            if (vStr[i] < '0' || vStr[i] > '9') { digits = false; break; }
                        }
                        if (digits) {
                            try { maxV = std::max(maxV, std::stoi(vStr.substr(1))); } catch (...) {}
                        }
                    }
                }
                sqlite3_finalize(exStmt);
            }
        }
        out.orderIndex = nextOrder;
        const std::string requestedKey = normalizeVersionKey(out.version);
        if (requestedKey.empty() || existingVersionKeys.count(requestedKey) > 0) {
            int candidateNum = std::max(maxV + 1, existingCount + 1);
            while (existingVersionKeys.count("v" + std::to_string(candidateNum)) > 0) {
                ++candidateNum;
            }
            out.version = "v" + std::to_string(candidateNum);
        }

        {
            sqlite3_stmt* insStmt = nullptr;
            if (sqlite3_prepare_v2(db_, "INSERT INTO song_chord_sheets (song_id, name, version, file_path, order_index) VALUES (?, ?, ?, ?, ?);", -1, &insStmt, nullptr) == SQLITE_OK) {
                sqlite3_bind_int64(insStmt, 1, songId);
                sqlite3_bind_text(insStmt, 2, out.name.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(insStmt, 3, out.version.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(insStmt, 4, out.filePath.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_int(insStmt, 5, out.orderIndex);
                if (sqlite3_step(insStmt) == SQLITE_DONE) {
                    out.id = sqlite3_last_insert_rowid(db_);
                }
                sqlite3_finalize(insStmt);
            }
        }

        // Sync songs.chord_sheet_path with the primary (first) sheet
        std::string primaryPath = out.filePath;
        {
            sqlite3_stmt* firstStmt = nullptr;
            if (sqlite3_prepare_v2(db_, "SELECT file_path FROM song_chord_sheets WHERE song_id = ? ORDER BY order_index ASC, id ASC LIMIT 1;", -1, &firstStmt, nullptr) == SQLITE_OK) {
                sqlite3_bind_int64(firstStmt, 1, songId);
                if (sqlite3_step(firstStmt) == SQLITE_ROW) {
                    const unsigned char* fp = sqlite3_column_text(firstStmt, 0);
                    if (fp) primaryPath = reinterpret_cast<const char*>(fp);
                }
                sqlite3_finalize(firstStmt);
            }
        }
        {
            sqlite3_stmt* updSong = nullptr;
            if (sqlite3_prepare_v2(db_, "UPDATE songs SET chord_sheet_path = ? WHERE id = ?;", -1, &updSong, nullptr) == SQLITE_OK) {
                sqlite3_bind_text(updSong, 1, primaryPath.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_int64(updSong, 2, songId);
                sqlite3_step(updSong);
                sqlite3_finalize(updSong);
            }
        }
        executeSimple("COMMIT;");
    } catch (...) {
        executeSimple("ROLLBACK;");
        throw;
    }
    return out;
}

bool DatabaseService::updateSongChordSheet(int64_t songId,
                                           int64_t chordSheetId,
                                           const std::string& name,
                                           const std::string& filePath,
                                           const std::string& version) {
    std::lock_guard<std::mutex> lock(dbMutex_);
    // Reject duplicate version name on the same song (case-insensitive)
    const std::string targetKey = normalizeVersionKey(version);
    {
        sqlite3_stmt* dupStmt = nullptr;
        if (sqlite3_prepare_v2(db_, "SELECT id, version FROM song_chord_sheets WHERE song_id = ?;", -1, &dupStmt, nullptr) == SQLITE_OK) {
            sqlite3_bind_int64(dupStmt, 1, songId);
            bool dup = false;
            while (sqlite3_step(dupStmt) == SQLITE_ROW) {
                if (sqlite3_column_int64(dupStmt, 0) == chordSheetId) continue;
                const unsigned char* vTxt = sqlite3_column_text(dupStmt, 1);
                if (normalizeVersionKey(vTxt ? reinterpret_cast<const char*>(vTxt) : "") == targetKey) {
                    dup = true;
                    break;
                }
            }
            sqlite3_finalize(dupStmt);
            if (dup) {
                return false;
            }
        }
    }

    executeSimple("BEGIN TRANSACTION;");
    try {
        {
            sqlite3_stmt* updStmt = nullptr;
            if (sqlite3_prepare_v2(db_, "UPDATE song_chord_sheets SET name = ?, version = ?, file_path = ? WHERE id = ? AND song_id = ?;", -1, &updStmt, nullptr) == SQLITE_OK) {
                sqlite3_bind_text(updStmt, 1, name.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(updStmt, 2, version.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(updStmt, 3, filePath.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_int64(updStmt, 4, chordSheetId);
                sqlite3_bind_int64(updStmt, 5, songId);
                sqlite3_step(updStmt);
                sqlite3_finalize(updStmt);
            }
        }
        std::string primaryPath;
        {
            sqlite3_stmt* firstStmt = nullptr;
            if (sqlite3_prepare_v2(db_, "SELECT file_path FROM song_chord_sheets WHERE song_id = ? ORDER BY order_index ASC, id ASC LIMIT 1;", -1, &firstStmt, nullptr) == SQLITE_OK) {
                sqlite3_bind_int64(firstStmt, 1, songId);
                if (sqlite3_step(firstStmt) == SQLITE_ROW) {
                    const unsigned char* fp = sqlite3_column_text(firstStmt, 0);
                    if (fp) primaryPath = reinterpret_cast<const char*>(fp);
                }
                sqlite3_finalize(firstStmt);
            }
        }
        {
            sqlite3_stmt* updSong = nullptr;
            if (sqlite3_prepare_v2(db_, "UPDATE songs SET chord_sheet_path = ? WHERE id = ?;", -1, &updSong, nullptr) == SQLITE_OK) {
                sqlite3_bind_text(updSong, 1, primaryPath.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_int64(updSong, 2, songId);
                sqlite3_step(updSong);
                sqlite3_finalize(updSong);
            }
        }
        executeSimple("COMMIT;");
    } catch (...) {
        executeSimple("ROLLBACK;");
        throw;
    }
    return true;
}

void DatabaseService::deleteSongChordSheet(int64_t songId, int64_t chordSheetId) {
    std::lock_guard<std::mutex> lock(dbMutex_);
    executeSimple("BEGIN TRANSACTION;");
    try {
        {
            sqlite3_stmt* delStmt = nullptr;
            if (sqlite3_prepare_v2(db_, "DELETE FROM song_chord_sheets WHERE id = ? AND song_id = ?;", -1, &delStmt, nullptr) == SQLITE_OK) {
                sqlite3_bind_int64(delStmt, 1, chordSheetId);
                sqlite3_bind_int64(delStmt, 2, songId);
                sqlite3_step(delStmt);
                sqlite3_finalize(delStmt);
            }
        }
        std::string primaryPath;
        {
            sqlite3_stmt* firstStmt = nullptr;
            if (sqlite3_prepare_v2(db_, "SELECT file_path FROM song_chord_sheets WHERE song_id = ? ORDER BY order_index ASC, id ASC LIMIT 1;", -1, &firstStmt, nullptr) == SQLITE_OK) {
                sqlite3_bind_int64(firstStmt, 1, songId);
                if (sqlite3_step(firstStmt) == SQLITE_ROW) {
                    const unsigned char* fp = sqlite3_column_text(firstStmt, 0);
                    if (fp) primaryPath = reinterpret_cast<const char*>(fp);
                }
                sqlite3_finalize(firstStmt);
            }
        }
        {
            sqlite3_stmt* updSong = nullptr;
            if (sqlite3_prepare_v2(db_, "UPDATE songs SET chord_sheet_path = ? WHERE id = ?;", -1, &updSong, nullptr) == SQLITE_OK) {
                sqlite3_bind_text(updSong, 1, primaryPath.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_int64(updSong, 2, songId);
                sqlite3_step(updSong);
                sqlite3_finalize(updSong);
            }
        }
        executeSimple("COMMIT;");
    } catch (...) {
        executeSimple("ROLLBACK;");
        throw;
    }
}

void DatabaseService::updateSongPrintSettings(int64_t songId, const SongPrintSettings& settings) {
    std::lock_guard<std::mutex> lock(dbMutex_);
    const char* sql = "UPDATE songs SET print_columns = ?, print_font_size = ?, print_capo = ?, print_key = ? WHERE id = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_int(stmt, 1, (settings.columns == 1 || settings.columns == 2) ? settings.columns : -1);
        sqlite3_bind_double(stmt, 2, settings.fontSizePt > 0.0f ? static_cast<double>(std::clamp(settings.fontSizePt, 7.0f, 15.0f)) : 0.0);
        sqlite3_bind_int(stmt, 3, std::clamp(settings.capoFret, 0, 11));
        sqlite3_bind_text(stmt, 4, settings.key.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_int64(stmt, 5, songId);
        sqlite3_step(stmt);
        sqlite3_finalize(stmt);
    }
}

void DatabaseService::updateArrangementBaseParams(int64_t arrangementId,
                                                  int tempo,
                                                  const std::string& key,
                                                  const std::string& timeSignature) {
    std::lock_guard<std::mutex> lock(dbMutex_);
    const char* sql = "UPDATE arrangements SET tempo = ?, key = ?, time_signature = ? WHERE id = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_int(stmt, 1, std::clamp(tempo, 20, 300));
        sqlite3_bind_text(stmt, 2, key.empty() ? "C" : key.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(stmt, 3, timeSignature.empty() ? "4/4" : timeSignature.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_int64(stmt, 4, arrangementId);
        sqlite3_step(stmt);
        sqlite3_finalize(stmt);
    }
}

void DatabaseService::updateSongClickSubdivisions(int64_t songId,
                                                  bool clickEighths,
                                                  bool clickSixteenths,
                                                  float clickEighthsGain,
                                                  float clickSixteenthsGain,
                                                  bool clickAccent) {
    std::lock_guard<std::mutex> lock(dbMutex_);
    const char* sql = "UPDATE songs SET click_eighths = ?, click_sixteenths = ?, click_eighths_gain = ?, click_sixteenths_gain = ?, click_accent = ? WHERE id = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_int(stmt, 1, clickEighths ? 1 : 0);
        sqlite3_bind_int(stmt, 2, clickSixteenths ? 1 : 0);
        sqlite3_bind_double(stmt, 3, static_cast<double>(clickEighthsGain));
        sqlite3_bind_double(stmt, 4, static_cast<double>(clickSixteenthsGain));
        sqlite3_bind_int(stmt, 5, clickAccent ? 1 : 0);
        sqlite3_bind_int64(stmt, 6, songId);
        sqlite3_step(stmt);
        sqlite3_finalize(stmt);
    }
}

void DatabaseService::updateArrangementClickSubdivisions(int64_t arrangementId,
                                                         bool clickEighths,
                                                         bool clickSixteenths,
                                                         float clickEighthsGain,
                                                         float clickSixteenthsGain,
                                                         bool clickAccent) {
    std::lock_guard<std::mutex> lock(dbMutex_);
    const char* sql = "UPDATE arrangements SET click_eighths = ?, click_sixteenths = ?, click_eighths_gain = ?, click_sixteenths_gain = ?, click_accent = ? WHERE id = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_int(stmt, 1, clickEighths ? 1 : 0);
        sqlite3_bind_int(stmt, 2, clickSixteenths ? 1 : 0);
        sqlite3_bind_double(stmt, 3, static_cast<double>(clickEighthsGain));
        sqlite3_bind_double(stmt, 4, static_cast<double>(clickSixteenthsGain));
        sqlite3_bind_int(stmt, 5, clickAccent ? 1 : 0);
        sqlite3_bind_int64(stmt, 6, arrangementId);
        sqlite3_step(stmt);
        sqlite3_finalize(stmt);
    }
}

void DatabaseService::saveArrangementSections(int64_t songId, int64_t arrangementId, std::vector<SongSection>& sections) {
    std::lock_guard<std::mutex> lock(dbMutex_);
    executeSimple("BEGIN TRANSACTION;");
    try {
        sqlite3_stmt* delStmt = nullptr;
        if (sqlite3_prepare_v2(db_, "DELETE FROM song_sections WHERE arrangement_id = ?;", -1, &delStmt, nullptr) == SQLITE_OK) {
            sqlite3_bind_int64(delStmt, 1, arrangementId);
            sqlite3_step(delStmt);
            sqlite3_finalize(delStmt);
        }

        sqlite3_stmt* secStmt = nullptr;
        const char* insertSecSql = "INSERT INTO song_sections (song_id, arrangement_id, name, length_bars, order_index, click_eighths, click_sixteenths, direction, midi_cue) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?);";
        if (sqlite3_prepare_v2(db_, insertSecSql, -1, &secStmt, nullptr) != SQLITE_OK)
            throw std::runtime_error("Prepare failed for INSERT INTO song_sections");

        for (size_t i = 0; i < sections.size(); ++i) {
            auto& sec = sections[i];
            sec.orderIndex = static_cast<int>(i);
            sqlite3_reset(secStmt);
            sqlite3_bind_int64(secStmt, 1, songId);
            sqlite3_bind_int64(secStmt, 2, arrangementId);
            sqlite3_bind_text(secStmt, 3, sec.name.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_int(secStmt, 4, std::max(1, sec.lengthBars));
            sqlite3_bind_int(secStmt, 5, sec.orderIndex);
            sqlite3_bind_int(secStmt, 6, std::clamp(sec.clickEighths, -1, 1));
            sqlite3_bind_int(secStmt, 7, std::clamp(sec.clickSixteenths, -1, 1));
            const std::string dirTrimmed = sec.trimmedDirection();
            sqlite3_bind_text(secStmt, 8, dirTrimmed.c_str(), -1, SQLITE_TRANSIENT);
            const std::string midiCueSer = sec.parsedMidiCue().serialize();
            sqlite3_bind_text(secStmt, 9, midiCueSer.c_str(), -1, SQLITE_TRANSIENT);

            if (sqlite3_step(secStmt) == SQLITE_DONE) {
                sec.id = sqlite3_last_insert_rowid(db_);
            }
        }
        sqlite3_finalize(secStmt);

        executeSimple("COMMIT;");
    } catch (...) {
        executeSimple("ROLLBACK;");
        throw;
    }
}

void DatabaseService::saveSongSections(int64_t songId, std::vector<SongSection>& sections) {
    // Route to the song's first arrangement if one exists, otherwise store on song_id directly
    int64_t firstArrId = 0;
    {
        std::lock_guard<std::mutex> lock(dbMutex_);
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(db_, "SELECT id FROM arrangements WHERE song_id = ? ORDER BY order_index ASC, id ASC LIMIT 1;", -1, &stmt, nullptr) == SQLITE_OK) {
            sqlite3_bind_int64(stmt, 1, songId);
            if (sqlite3_step(stmt) == SQLITE_ROW) {
                firstArrId = sqlite3_column_int64(stmt, 0);
            }
            sqlite3_finalize(stmt);
        }
    }
    if (firstArrId > 0) {
        saveArrangementSections(songId, firstArrId, sections);
        return;
    }

    std::lock_guard<std::mutex> lock(dbMutex_);
    executeSimple("BEGIN TRANSACTION;");
    try {
        sqlite3_stmt* delStmt = nullptr;
        if (sqlite3_prepare_v2(db_, "DELETE FROM song_sections WHERE song_id = ?;", -1, &delStmt, nullptr) == SQLITE_OK) {
            sqlite3_bind_int64(delStmt, 1, songId);
            sqlite3_step(delStmt);
            sqlite3_finalize(delStmt);
        }

        sqlite3_stmt* secStmt = nullptr;
        const char* insertSecSql = "INSERT INTO song_sections (song_id, name, length_bars, order_index, click_eighths, click_sixteenths, direction, midi_cue) VALUES (?, ?, ?, ?, ?, ?, ?, ?);";
        if (sqlite3_prepare_v2(db_, insertSecSql, -1, &secStmt, nullptr) != SQLITE_OK)
            throw std::runtime_error("Prepare failed for INSERT INTO song_sections");

        for (size_t i = 0; i < sections.size(); ++i) {
            auto& sec = sections[i];
            sec.orderIndex = static_cast<int>(i);
            sqlite3_reset(secStmt);
            sqlite3_bind_int64(secStmt, 1, songId);
            sqlite3_bind_text(secStmt, 2, sec.name.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_int(secStmt, 3, std::max(1, sec.lengthBars));
            sqlite3_bind_int(secStmt, 4, sec.orderIndex);
            sqlite3_bind_int(secStmt, 5, std::clamp(sec.clickEighths, -1, 1));
            sqlite3_bind_int(secStmt, 6, std::clamp(sec.clickSixteenths, -1, 1));
            const std::string dirTrimmed = sec.trimmedDirection();
            sqlite3_bind_text(secStmt, 7, dirTrimmed.c_str(), -1, SQLITE_TRANSIENT);
            const std::string midiCueSer = sec.parsedMidiCue().serialize();
            sqlite3_bind_text(secStmt, 8, midiCueSer.c_str(), -1, SQLITE_TRANSIENT);

            if (sqlite3_step(secStmt) == SQLITE_DONE) {
                sec.id = sqlite3_last_insert_rowid(db_);
            }
        }
        sqlite3_finalize(secStmt);

        executeSimple("COMMIT;");
    } catch (...) {
        executeSimple("ROLLBACK;");
        throw;
    }
}

std::vector<Song> DatabaseService::listSongs() {
    std::lock_guard<std::mutex> lock(dbMutex_);
    std::vector<Song> songs;

    const char* sql = "SELECT id, title, artist, tempo, key, notes, time_signature, click_eighths, click_sixteenths, click_eighths_gain, click_sixteenths_gain, chord_sheet_path, click_accent, print_columns, print_font_size, print_capo, print_key FROM songs ORDER BY title ASC;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK)
        return songs;

    while (sqlite3_step(stmt) == SQLITE_ROW) {
        Song s;
        s.id = sqlite3_column_int64(stmt, 0);
        const unsigned char* title = sqlite3_column_text(stmt, 1);
        s.title = title ? reinterpret_cast<const char*>(title) : "";
        const unsigned char* artist = sqlite3_column_text(stmt, 2);
        s.artist = artist ? reinterpret_cast<const char*>(artist) : "";
        s.tempo = sqlite3_column_int(stmt, 3);
        const unsigned char* key = sqlite3_column_text(stmt, 4);
        s.key = key ? reinterpret_cast<const char*>(key) : "";
        const unsigned char* notes = sqlite3_column_text(stmt, 5);
        s.notes = notes ? reinterpret_cast<const char*>(notes) : "";
        const unsigned char* sig = sqlite3_column_text(stmt, 6);
        s.timeSignature = sig ? reinterpret_cast<const char*>(sig) : "4/4";
        s.clickEighths = sqlite3_column_int(stmt, 7) != 0;
        s.clickSixteenths = sqlite3_column_int(stmt, 8) != 0;
        s.clickEighthsGain = static_cast<float>(sqlite3_column_double(stmt, 9));
        s.clickSixteenthsGain = static_cast<float>(sqlite3_column_double(stmt, 10));
        const unsigned char* csPath = sqlite3_column_text(stmt, 11);
        s.chordSheetPath = csPath ? reinterpret_cast<const char*>(csPath) : "";
        s.clickAccent = sqlite3_column_int(stmt, 12) != 0;
        const int pCols = sqlite3_column_int(stmt, 13);
        s.printSettings.columns = (pCols == 1 || pCols == 2) ? pCols : -1;
        const float pFont = static_cast<float>(sqlite3_column_double(stmt, 14));
        s.printSettings.fontSizePt = pFont > 0.0f ? std::clamp(pFont, 7.0f, 15.0f) : 0.0f;
        s.printSettings.capoFret = std::clamp(sqlite3_column_int(stmt, 15), 0, 11);
        const unsigned char* pKey = sqlite3_column_text(stmt, 16);
        s.printSettings.key = pKey ? reinterpret_cast<const char*>(pKey) : "";
        songs.push_back(s);
    }
    sqlite3_finalize(stmt);

    if (songs.empty()) {
        return songs;
    }

    // Bulk-load all child rows in 4 queries (eliminates 4*N N+1 queries as the library grows)
    std::unordered_map<int64_t, size_t> songIndexById;
    songIndexById.reserve(songs.size());
    for (size_t i = 0; i < songs.size(); ++i) {
        if (songs[i].id.has_value()) {
            songIndexById[*songs[i].id] = i;
        }
    }

    std::unordered_map<int64_t, std::pair<size_t, size_t>> arrLocById;
    {
        const char* arrSql = "SELECT id, song_id, name, tempo, key, time_signature, click_eighths, click_sixteenths, click_eighths_gain, click_sixteenths_gain, audio_anchor_seconds, audio_anchor_bar, click_accent, chord_flow, click_only FROM arrangements ORDER BY song_id ASC, order_index ASC, id ASC;";
        sqlite3_stmt* aStmt = nullptr;
        if (sqlite3_prepare_v2(db_, arrSql, -1, &aStmt, nullptr) == SQLITE_OK) {
            while (sqlite3_step(aStmt) == SQLITE_ROW) {
                int64_t songId = sqlite3_column_int64(aStmt, 1);
                auto sIt = songIndexById.find(songId);
                if (sIt == songIndexById.end()) continue;

                SongArrangement arr;
                arr.id = sqlite3_column_int64(aStmt, 0);
                const unsigned char* name = sqlite3_column_text(aStmt, 2);
                arr.name = name ? reinterpret_cast<const char*>(name) : "Main";
                arr.tempo = sqlite3_column_int(aStmt, 3);
                const unsigned char* k = sqlite3_column_text(aStmt, 4);
                arr.key = k ? reinterpret_cast<const char*>(k) : "C";
                const unsigned char* ts = sqlite3_column_text(aStmt, 5);
                arr.timeSignature = ts ? reinterpret_cast<const char*>(ts) : "4/4";
                arr.clickEighths = sqlite3_column_int(aStmt, 6) != 0;
                arr.clickSixteenths = sqlite3_column_int(aStmt, 7) != 0;
                arr.clickEighthsGain = static_cast<float>(sqlite3_column_double(aStmt, 8));
                arr.clickSixteenthsGain = static_cast<float>(sqlite3_column_double(aStmt, 9));
                arr.audioAnchorSeconds = std::max(0.0, sqlite3_column_double(aStmt, 10));
                arr.audioAnchorBar = std::max(1, sqlite3_column_int(aStmt, 11));
                arr.clickAccent = sqlite3_column_int(aStmt, 12) != 0;
                const unsigned char* cf = sqlite3_column_text(aStmt, 13);
                arr.chordFlow = cf ? reinterpret_cast<const char*>(cf) : "";
                arr.clickOnly = sqlite3_column_int(aStmt, 14) != 0;

                auto& song = songs[sIt->second];
                size_t arrIdx = song.arrangements.size();
                arrLocById[*arr.id] = { sIt->second, arrIdx };
                song.arrangements.push_back(std::move(arr));
            }
            sqlite3_finalize(aStmt);
        }
    }

    {
        const char* trackSql = "SELECT id, song_id, name, file_path, output_channel, gain, muted, track_key, num_channels, stereo_output, arrangement_id FROM tracks ORDER BY song_id ASC, output_channel ASC, id ASC;";
        sqlite3_stmt* tStmt = nullptr;
        if (sqlite3_prepare_v2(db_, trackSql, -1, &tStmt, nullptr) == SQLITE_OK) {
            while (sqlite3_step(tStmt) == SQLITE_ROW) {
                int64_t songId = sqlite3_column_int64(tStmt, 1);
                auto sIt = songIndexById.find(songId);
                if (sIt == songIndexById.end()) continue;

                SongTrack t;
                t.id = sqlite3_column_int64(tStmt, 0);
                const unsigned char* name = sqlite3_column_text(tStmt, 2);
                t.name = name ? reinterpret_cast<const char*>(name) : "";
                const unsigned char* fp = sqlite3_column_text(tStmt, 3);
                t.filePath = fp ? reinterpret_cast<const char*>(fp) : "";
                t.outputChannel = sqlite3_column_int(tStmt, 4);
                t.gain = static_cast<float>(sqlite3_column_double(tStmt, 5));
                t.muted = sqlite3_column_int(tStmt, 6) != 0;
                const unsigned char* tk = sqlite3_column_text(tStmt, 7);
                t.trackKey = tk ? reinterpret_cast<const char*>(tk) : "";
                t.numChannels = sqlite3_column_int(tStmt, 8);
                t.stereoOutput = sqlite3_column_int(tStmt, 9) != 0;

                bool placed = false;
                if (sqlite3_column_type(tStmt, 10) != SQLITE_NULL) {
                    int64_t arrId = sqlite3_column_int64(tStmt, 10);
                    auto aIt = arrLocById.find(arrId);
                    if (aIt != arrLocById.end() && aIt->second.first == sIt->second) {
                        songs[aIt->second.first].arrangements[aIt->second.second].tracks.push_back(std::move(t));
                        placed = true;
                    }
                }
                if (!placed) {
                    auto& song = songs[sIt->second];
                    if (!song.arrangements.empty()) song.arrangements.front().tracks.push_back(std::move(t));
                    else song.tracks.push_back(std::move(t));
                }
            }
            sqlite3_finalize(tStmt);
        }
    }

    {
        const char* secSql = "SELECT id, song_id, name, length_bars, order_index, arrangement_id, click_eighths, click_sixteenths, direction, midi_cue FROM song_sections ORDER BY song_id ASC, order_index ASC, id ASC;";
        sqlite3_stmt* sStmt = nullptr;
        if (sqlite3_prepare_v2(db_, secSql, -1, &sStmt, nullptr) == SQLITE_OK) {
            while (sqlite3_step(sStmt) == SQLITE_ROW) {
                int64_t songId = sqlite3_column_int64(sStmt, 1);
                auto sIt = songIndexById.find(songId);
                if (sIt == songIndexById.end()) continue;

                SongSection sec;
                sec.id = sqlite3_column_int64(sStmt, 0);
                const unsigned char* name = sqlite3_column_text(sStmt, 2);
                sec.name = name ? reinterpret_cast<const char*>(name) : "";
                sec.lengthBars = std::max(1, sqlite3_column_int(sStmt, 3));
                sec.orderIndex = sqlite3_column_int(sStmt, 4);
                sec.clickEighths = std::clamp(sqlite3_column_int(sStmt, 6), -1, 1);
                sec.clickSixteenths = std::clamp(sqlite3_column_int(sStmt, 7), -1, 1);
                const unsigned char* dir = sqlite3_column_text(sStmt, 8);
                sec.direction = dir ? reinterpret_cast<const char*>(dir) : "";
                const unsigned char* mc = sqlite3_column_text(sStmt, 9);
                sec.midiCue = mc ? reinterpret_cast<const char*>(mc) : "";

                bool placed = false;
                if (sqlite3_column_type(sStmt, 5) != SQLITE_NULL) {
                    int64_t arrId = sqlite3_column_int64(sStmt, 5);
                    auto aIt = arrLocById.find(arrId);
                    if (aIt != arrLocById.end() && aIt->second.first == sIt->second) {
                        songs[aIt->second.first].arrangements[aIt->second.second].sections.push_back(std::move(sec));
                        placed = true;
                    }
                }
                if (!placed) {
                    auto& song = songs[sIt->second];
                    if (!song.arrangements.empty()) song.arrangements.front().sections.push_back(std::move(sec));
                    else song.sections.push_back(std::move(sec));
                }
            }
            sqlite3_finalize(sStmt);
        }
    }

    {
        const char* tempoSql = "SELECT id, song_id, bar, beat, bpm, ramp_bars, order_index, arrangement_id, time_signature FROM arrangement_tempo_points ORDER BY song_id ASC, bar ASC, beat ASC, order_index ASC, id ASC;";
        sqlite3_stmt* tpStmt = nullptr;
        if (sqlite3_prepare_v2(db_, tempoSql, -1, &tpStmt, nullptr) == SQLITE_OK) {
            while (sqlite3_step(tpStmt) == SQLITE_ROW) {
                int64_t songId = sqlite3_column_int64(tpStmt, 1);
                auto sIt = songIndexById.find(songId);
                if (sIt == songIndexById.end()) continue;

                TempoPoint pt;
                pt.id = sqlite3_column_int64(tpStmt, 0);
                pt.bar = std::max(1, sqlite3_column_int(tpStmt, 2));
                pt.beat = std::max(1.0, sqlite3_column_double(tpStmt, 3));
                const double rawBpm = sqlite3_column_double(tpStmt, 4);
                pt.bpm = (rawBpm > 0.0) ? std::clamp(rawBpm, 20.0, 300.0) : 0.0;
                pt.rampBars = std::max(0.0, sqlite3_column_double(tpStmt, 5));
                pt.orderIndex = sqlite3_column_int(tpStmt, 6);
                int64_t arrId = sqlite3_column_int64(tpStmt, 7);
                if (auto* ts = sqlite3_column_text(tpStmt, 8)) {
                    pt.timeSignature = reinterpret_cast<const char*>(ts);
                }
                auto aIt = arrLocById.find(arrId);
                if (aIt != arrLocById.end() && aIt->second.first == sIt->second) {
                    songs[aIt->second.first].arrangements[aIt->second.second].tempoPoints.push_back(std::move(pt));
                }
            }
            sqlite3_finalize(tpStmt);
        }
    }

    {
        const char* csSql = "SELECT id, song_id, name, version, file_path, order_index FROM song_chord_sheets ORDER BY song_id ASC, order_index ASC, id ASC;";
        sqlite3_stmt* csStmt = nullptr;
        if (sqlite3_prepare_v2(db_, csSql, -1, &csStmt, nullptr) == SQLITE_OK) {
            while (sqlite3_step(csStmt) == SQLITE_ROW) {
                int64_t sid = sqlite3_column_int64(csStmt, 1);
                auto sIt = songIndexById.find(sid);
                if (sIt == songIndexById.end()) continue;
                SongChordSheet cs;
                cs.id = sqlite3_column_int64(csStmt, 0);
                const unsigned char* nm = sqlite3_column_text(csStmt, 2);
                cs.name = nm ? reinterpret_cast<const char*>(nm) : "";
                const unsigned char* ver = sqlite3_column_text(csStmt, 3);
                cs.version = ver ? reinterpret_cast<const char*>(ver) : "";
                const unsigned char* fp = sqlite3_column_text(csStmt, 4);
                cs.filePath = fp ? reinterpret_cast<const char*>(fp) : "";
                cs.orderIndex = sqlite3_column_int(csStmt, 5);
                songs[sIt->second].chordSheets.push_back(std::move(cs));
            }
            sqlite3_finalize(csStmt);
        }
    }

    for (auto& s : songs) {
        if (!s.chordSheets.empty()) {
            s.chordSheetPath = s.chordSheets.front().filePath;
        }
        if (!s.arrangements.empty()) {
            s.tracks = s.arrangements.front().tracks;
            s.sections = s.arrangements.front().sections;
            s.tempoPoints = s.arrangements.front().tempoPoints;
            s.audioAnchorSeconds = s.arrangements.front().audioAnchorSeconds;
            s.audioAnchorBar = s.arrangements.front().audioAnchorBar;
        }
    }

    return songs;
}

std::optional<Song> DatabaseService::loadSong(int64_t songId) {
    std::lock_guard<std::mutex> lock(dbMutex_);
    const char* sql = "SELECT id, title, artist, tempo, key, notes, time_signature, click_eighths, click_sixteenths, click_eighths_gain, click_sixteenths_gain, chord_sheet_path, click_accent, print_columns, print_font_size, print_capo, print_key FROM songs WHERE id = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK)
        return std::nullopt;

    sqlite3_bind_int64(stmt, 1, songId);
    if (sqlite3_step(stmt) != SQLITE_ROW) {
        sqlite3_finalize(stmt);
        return std::nullopt;
    }

    Song s;
    s.id = sqlite3_column_int64(stmt, 0);
    const unsigned char* title = sqlite3_column_text(stmt, 1);
    s.title = title ? reinterpret_cast<const char*>(title) : "";
    const unsigned char* artist = sqlite3_column_text(stmt, 2);
    s.artist = artist ? reinterpret_cast<const char*>(artist) : "";
    s.tempo = sqlite3_column_int(stmt, 3);
    const unsigned char* key = sqlite3_column_text(stmt, 4);
    s.key = key ? reinterpret_cast<const char*>(key) : "";
    const unsigned char* notes = sqlite3_column_text(stmt, 5);
    s.notes = notes ? reinterpret_cast<const char*>(notes) : "";
    const unsigned char* sig = sqlite3_column_text(stmt, 6);
    s.timeSignature = sig ? reinterpret_cast<const char*>(sig) : "4/4";
    s.clickEighths = sqlite3_column_int(stmt, 7) != 0;
    s.clickSixteenths = sqlite3_column_int(stmt, 8) != 0;
    s.clickEighthsGain = static_cast<float>(sqlite3_column_double(stmt, 9));
    s.clickSixteenthsGain = static_cast<float>(sqlite3_column_double(stmt, 10));
    const unsigned char* csPath = sqlite3_column_text(stmt, 11);
    s.chordSheetPath = csPath ? reinterpret_cast<const char*>(csPath) : "";
    s.clickAccent = sqlite3_column_int(stmt, 12) != 0;
    const int pCols = sqlite3_column_int(stmt, 13);
    s.printSettings.columns = (pCols == 1 || pCols == 2) ? pCols : -1;
    const float pFont = static_cast<float>(sqlite3_column_double(stmt, 14));
    s.printSettings.fontSizePt = pFont > 0.0f ? std::clamp(pFont, 7.0f, 15.0f) : 0.0f;
    s.printSettings.capoFret = std::clamp(sqlite3_column_int(stmt, 15), 0, 11);
    const unsigned char* pKey = sqlite3_column_text(stmt, 16);
    s.printSettings.key = pKey ? reinterpret_cast<const char*>(pKey) : "";
    sqlite3_finalize(stmt);

    // Fetch arrangements
    const char* arrSql = "SELECT id, name, tempo, key, time_signature, click_eighths, click_sixteenths, click_eighths_gain, click_sixteenths_gain, audio_anchor_seconds, audio_anchor_bar, click_accent, chord_flow, click_only FROM arrangements WHERE song_id = ? ORDER BY order_index ASC, id ASC;";
    sqlite3_stmt* aStmt = nullptr;
    if (sqlite3_prepare_v2(db_, arrSql, -1, &aStmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_int64(aStmt, 1, songId);
        while (sqlite3_step(aStmt) == SQLITE_ROW) {
            SongArrangement arr;
            arr.id = sqlite3_column_int64(aStmt, 0);
            const unsigned char* name = sqlite3_column_text(aStmt, 1);
            arr.name = name ? reinterpret_cast<const char*>(name) : "Main";
            arr.tempo = sqlite3_column_int(aStmt, 2);
            const unsigned char* k = sqlite3_column_text(aStmt, 3);
            arr.key = k ? reinterpret_cast<const char*>(k) : "C";
            const unsigned char* ts = sqlite3_column_text(aStmt, 4);
            arr.timeSignature = ts ? reinterpret_cast<const char*>(ts) : "4/4";
            arr.clickEighths = sqlite3_column_int(aStmt, 5) != 0;
            arr.clickSixteenths = sqlite3_column_int(aStmt, 6) != 0;
            arr.clickEighthsGain = static_cast<float>(sqlite3_column_double(aStmt, 7));
            arr.clickSixteenthsGain = static_cast<float>(sqlite3_column_double(aStmt, 8));
            arr.audioAnchorSeconds = std::max(0.0, sqlite3_column_double(aStmt, 9));
            arr.audioAnchorBar = std::max(1, sqlite3_column_int(aStmt, 10));
            arr.clickAccent = sqlite3_column_int(aStmt, 11) != 0;
            const unsigned char* cf = sqlite3_column_text(aStmt, 12);
            arr.chordFlow = cf ? reinterpret_cast<const char*>(cf) : "";
            arr.clickOnly = sqlite3_column_int(aStmt, 13) != 0;
            s.arrangements.push_back(std::move(arr));
        }
        sqlite3_finalize(aStmt);
    }

    // Fetch tracks
    const char* trackSql = "SELECT id, name, file_path, output_channel, gain, muted, track_key, num_channels, stereo_output, arrangement_id FROM tracks WHERE song_id = ? ORDER BY output_channel ASC, id ASC;";
    sqlite3_stmt* tStmt = nullptr;
    if (sqlite3_prepare_v2(db_, trackSql, -1, &tStmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_int64(tStmt, 1, songId);
        while (sqlite3_step(tStmt) == SQLITE_ROW) {
            SongTrack t;
            t.id = sqlite3_column_int64(tStmt, 0);
            const unsigned char* name = sqlite3_column_text(tStmt, 1);
            t.name = name ? reinterpret_cast<const char*>(name) : "";
            const unsigned char* fp = sqlite3_column_text(tStmt, 2);
            t.filePath = fp ? reinterpret_cast<const char*>(fp) : "";
            t.outputChannel = sqlite3_column_int(tStmt, 3);
            t.gain = static_cast<float>(sqlite3_column_double(tStmt, 4));
            t.muted = sqlite3_column_int(tStmt, 5) != 0;
            const unsigned char* tk = sqlite3_column_text(tStmt, 6);
            t.trackKey = tk ? reinterpret_cast<const char*>(tk) : "";
            t.numChannels = sqlite3_column_int(tStmt, 7);
            t.stereoOutput = sqlite3_column_int(tStmt, 8) != 0;
            bool placed = false;
            if (sqlite3_column_type(tStmt, 9) != SQLITE_NULL) {
                int64_t arrId = sqlite3_column_int64(tStmt, 9);
                for (auto& arr : s.arrangements) {
                    if (arr.id.has_value() && *arr.id == arrId) {
                        arr.tracks.push_back(t);
                        placed = true;
                        break;
                    }
                }
            }
            if (!placed) {
                if (!s.arrangements.empty()) s.arrangements.front().tracks.push_back(t);
                else s.tracks.push_back(t);
            }
        }
        sqlite3_finalize(tStmt);
    }

    // Fetch sections
    const char* secSql = "SELECT id, name, length_bars, order_index, arrangement_id, click_eighths, click_sixteenths, direction, midi_cue FROM song_sections WHERE song_id = ? ORDER BY order_index ASC, id ASC;";
    sqlite3_stmt* sStmt = nullptr;
    if (sqlite3_prepare_v2(db_, secSql, -1, &sStmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_int64(sStmt, 1, songId);
        while (sqlite3_step(sStmt) == SQLITE_ROW) {
            SongSection sec;
            sec.id = sqlite3_column_int64(sStmt, 0);
            const unsigned char* name = sqlite3_column_text(sStmt, 1);
            sec.name = name ? reinterpret_cast<const char*>(name) : "";
            sec.lengthBars = std::max(1, sqlite3_column_int(sStmt, 2));
            sec.orderIndex = sqlite3_column_int(sStmt, 3);
            sec.clickEighths = std::clamp(sqlite3_column_int(sStmt, 5), -1, 1);
            sec.clickSixteenths = std::clamp(sqlite3_column_int(sStmt, 6), -1, 1);
            const unsigned char* dir = sqlite3_column_text(sStmt, 7);
            sec.direction = dir ? reinterpret_cast<const char*>(dir) : "";
            const unsigned char* mc = sqlite3_column_text(sStmt, 8);
            sec.midiCue = mc ? reinterpret_cast<const char*>(mc) : "";
            bool placed = false;
            if (sqlite3_column_type(sStmt, 4) != SQLITE_NULL) {
                int64_t arrId = sqlite3_column_int64(sStmt, 4);
                for (auto& arr : s.arrangements) {
                    if (arr.id.has_value() && *arr.id == arrId) {
                        arr.sections.push_back(sec);
                        placed = true;
                        break;
                    }
                }
            }
            if (!placed) {
                if (!s.arrangements.empty()) s.arrangements.front().sections.push_back(sec);
                else s.sections.push_back(sec);
            }
        }
        sqlite3_finalize(sStmt);
    }

    // Fetch tempo points
    const char* tempoSql = "SELECT id, bar, beat, bpm, ramp_bars, order_index, arrangement_id, time_signature FROM arrangement_tempo_points WHERE song_id = ? ORDER BY bar ASC, beat ASC, order_index ASC, id ASC;";
    sqlite3_stmt* tpStmt = nullptr;
    if (sqlite3_prepare_v2(db_, tempoSql, -1, &tpStmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_int64(tpStmt, 1, songId);
        while (sqlite3_step(tpStmt) == SQLITE_ROW) {
            TempoPoint pt;
            pt.id = sqlite3_column_int64(tpStmt, 0);
            pt.bar = std::max(1, sqlite3_column_int(tpStmt, 1));
            pt.beat = std::max(1.0, sqlite3_column_double(tpStmt, 2));
            const double rawBpm = sqlite3_column_double(tpStmt, 3);
            pt.bpm = (rawBpm > 0.0) ? std::clamp(rawBpm, 20.0, 300.0) : 0.0;
            pt.rampBars = std::max(0.0, sqlite3_column_double(tpStmt, 4));
            pt.orderIndex = sqlite3_column_int(tpStmt, 5);
            int64_t arrId = sqlite3_column_int64(tpStmt, 6);
            if (auto* ts = sqlite3_column_text(tpStmt, 7)) {
                pt.timeSignature = reinterpret_cast<const char*>(ts);
            }
            for (auto& arr : s.arrangements) {
                if (arr.id.has_value() && *arr.id == arrId) {
                    arr.tempoPoints.push_back(pt);
                    break;
                }
            }
        }
        sqlite3_finalize(tpStmt);
    }

    // Fetch chord sheets
    {
        const char* csSql = "SELECT id, name, version, file_path, order_index FROM song_chord_sheets WHERE song_id = ? ORDER BY order_index ASC, id ASC;";
        sqlite3_stmt* csStmt = nullptr;
        if (sqlite3_prepare_v2(db_, csSql, -1, &csStmt, nullptr) == SQLITE_OK) {
            sqlite3_bind_int64(csStmt, 1, songId);
            while (sqlite3_step(csStmt) == SQLITE_ROW) {
                SongChordSheet cs;
                cs.id = sqlite3_column_int64(csStmt, 0);
                const unsigned char* nm = sqlite3_column_text(csStmt, 1);
                cs.name = nm ? reinterpret_cast<const char*>(nm) : "";
                const unsigned char* ver = sqlite3_column_text(csStmt, 2);
                cs.version = ver ? reinterpret_cast<const char*>(ver) : "";
                const unsigned char* fp = sqlite3_column_text(csStmt, 3);
                cs.filePath = fp ? reinterpret_cast<const char*>(fp) : "";
                cs.orderIndex = sqlite3_column_int(csStmt, 4);
                s.chordSheets.push_back(std::move(cs));
            }
            sqlite3_finalize(csStmt);
        }
        if (!s.chordSheets.empty()) {
            s.chordSheetPath = s.chordSheets.front().filePath;
        }
    }

    if (!s.arrangements.empty()) {
        s.tracks = s.arrangements.front().tracks;
        s.sections = s.arrangements.front().sections;
        s.tempoPoints = s.arrangements.front().tempoPoints;
        s.audioAnchorSeconds = s.arrangements.front().audioAnchorSeconds;
        s.audioAnchorBar = s.arrangements.front().audioAnchorBar;
    }

    return s;
}

void DatabaseService::deleteSong(int64_t songId) {
    std::lock_guard<std::mutex> lock(dbMutex_);
    const char* sql = "DELETE FROM songs WHERE id = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_int64(stmt, 1, songId);
        sqlite3_step(stmt);
        sqlite3_finalize(stmt);
    }
}

Setlist DatabaseService::saveSetlist(Setlist setlist) {
    std::lock_guard<std::mutex> lock(dbMutex_);
    executeSimple("BEGIN TRANSACTION;");

    try {
        if (!setlist.id.has_value()) {
            sqlite3_stmt* stmt = nullptr;
            const char* sql = "INSERT INTO setlists (name, set_date, set_time, notes) VALUES (?, ?, ?, ?);";
            if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK)
                throw std::runtime_error("Prepare failed for INSERT INTO setlists");

            sqlite3_bind_text(stmt, 1, setlist.name.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(stmt, 2, setlist.setDate.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(stmt, 3, setlist.setTime.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(stmt, 4, setlist.notes.c_str(), -1, SQLITE_TRANSIENT);

            if (sqlite3_step(stmt) != SQLITE_DONE) {
                sqlite3_finalize(stmt);
                throw std::runtime_error("Step failed for INSERT INTO setlists");
            }
            sqlite3_finalize(stmt);
            setlist.id = sqlite3_last_insert_rowid(db_);
        } else {
            sqlite3_stmt* stmt = nullptr;
            const char* sql = "UPDATE setlists SET name = ?, set_date = ?, set_time = ?, notes = ? WHERE id = ?;";
            if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK)
                throw std::runtime_error("Prepare failed for UPDATE setlists");

            sqlite3_bind_text(stmt, 1, setlist.name.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(stmt, 2, setlist.setDate.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(stmt, 3, setlist.setTime.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(stmt, 4, setlist.notes.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_int64(stmt, 5, *setlist.id);

            if (sqlite3_step(stmt) != SQLITE_DONE) {
                sqlite3_finalize(stmt);
                throw std::runtime_error("Step failed for UPDATE setlists");
            }
            sqlite3_finalize(stmt);

            // Recreate entries
            sqlite3_stmt* delStmt = nullptr;
            if (sqlite3_prepare_v2(db_, "DELETE FROM setlist_items WHERE setlist_id = ?;", -1, &delStmt, nullptr) == SQLITE_OK) {
                sqlite3_bind_int64(delStmt, 1, *setlist.id);
                sqlite3_step(delStmt);
                sqlite3_finalize(delStmt);
            }
        }

        // Insert items
        sqlite3_stmt* itemStmt = nullptr;
        const char* insertItemSql = "INSERT INTO setlist_items (setlist_id, song_id, order_index, override_tempo, override_key, override_time_signature, arrangement_id, just_click, transition_mode, transition_crossfade_bars, print_columns_override, print_font_size_override, print_capo_override, print_key_override, print_included, chord_sheet_id, playback_mode, custom_notes) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?);";
        if (sqlite3_prepare_v2(db_, insertItemSql, -1, &itemStmt, nullptr) != SQLITE_OK)
            throw std::runtime_error("Prepare failed for INSERT INTO setlist_items");

        for (auto& entry : setlist.entries) {
            sqlite3_reset(itemStmt);
            sqlite3_bind_int64(itemStmt, 1, *setlist.id);
            sqlite3_bind_int64(itemStmt, 2, entry.songId);
            sqlite3_bind_int(itemStmt, 3, entry.orderIndex);

            if (entry.overrideTempo.has_value())
                sqlite3_bind_int(itemStmt, 4, *entry.overrideTempo);
            else
                sqlite3_bind_null(itemStmt, 4);

            if (entry.overrideKey.has_value())
                sqlite3_bind_text(itemStmt, 5, entry.overrideKey->c_str(), -1, SQLITE_TRANSIENT);
            else
                sqlite3_bind_null(itemStmt, 5);

            if (entry.overrideTimeSignature.has_value())
                sqlite3_bind_text(itemStmt, 6, entry.overrideTimeSignature->c_str(), -1, SQLITE_TRANSIENT);
            else
                sqlite3_bind_null(itemStmt, 6);

            if (entry.arrangementId.has_value())
                sqlite3_bind_int64(itemStmt, 7, *entry.arrangementId);
            else
                sqlite3_bind_null(itemStmt, 7);

            const PlaybackMode savedMode = entry.getRequestedPlaybackMode();
            sqlite3_bind_int(itemStmt, 8, savedMode == PlaybackMode::ClickLoop ? 1 : 0);
            sqlite3_bind_int(itemStmt, 9, static_cast<int>(entry.transitionMode));
            sqlite3_bind_int(itemStmt, 10, clampCrossfadeBars(entry.transitionCrossfadeBars));

            if (entry.printColumnsOverride.has_value() && (*entry.printColumnsOverride == 1 || *entry.printColumnsOverride == 2))
                sqlite3_bind_int(itemStmt, 11, *entry.printColumnsOverride);
            else
                sqlite3_bind_null(itemStmt, 11);

            if (entry.printFontSizeOverride.has_value() && *entry.printFontSizeOverride > 0.0f)
                sqlite3_bind_double(itemStmt, 12, static_cast<double>(std::clamp(*entry.printFontSizeOverride, 7.0f, 15.0f)));
            else
                sqlite3_bind_null(itemStmt, 12);

            if (entry.printCapoOverride.has_value())
                sqlite3_bind_int(itemStmt, 13, std::clamp(*entry.printCapoOverride, 0, 11));
            else
                sqlite3_bind_null(itemStmt, 13);

            if (entry.printKeyOverride.has_value() && !entry.printKeyOverride->empty())
                sqlite3_bind_text(itemStmt, 14, entry.printKeyOverride->c_str(), -1, SQLITE_TRANSIENT);
            else
                sqlite3_bind_null(itemStmt, 14);

            sqlite3_bind_int(itemStmt, 15, entry.printIncluded ? 1 : 0);

            if (entry.chordSheetId.has_value())
                sqlite3_bind_int64(itemStmt, 16, *entry.chordSheetId);
            else
                sqlite3_bind_null(itemStmt, 16);

            sqlite3_bind_int(itemStmt, 17, static_cast<int>(savedMode));

            if (entry.customNotes.has_value())
                sqlite3_bind_text(itemStmt, 18, entry.customNotes->c_str(), -1, SQLITE_TRANSIENT);
            else
                sqlite3_bind_null(itemStmt, 18);

            if (sqlite3_step(itemStmt) == SQLITE_DONE) {
                entry.id = sqlite3_last_insert_rowid(db_);
                entry.setlistId = *setlist.id;
            }
        }
        sqlite3_finalize(itemStmt);

        executeSimple("COMMIT;");
    } catch (...) {
        executeSimple("ROLLBACK;");
        throw;
    }

    return setlist;
}

std::vector<SetlistEntry> DatabaseService::listSetlistEntries(int64_t setlistId) {
    // Note: this function does not lock dbMutex_ directly if loadSong locks it, but we lock inside.
    // To allow loadSong to run cleanly, let's read the items, then unlock, then fetch songs.
    std::vector<SetlistEntry> entries;
    {
        std::lock_guard<std::mutex> lock(dbMutex_);
        const char* sql = "SELECT id, setlist_id, song_id, order_index, override_tempo, override_key, override_time_signature, arrangement_id, just_click, transition_mode, transition_crossfade_bars, print_columns_override, print_font_size_override, print_capo_override, print_key_override, print_included, chord_sheet_id, playback_mode, custom_notes FROM setlist_items WHERE setlist_id = ? ORDER BY order_index ASC, id ASC;";
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) == SQLITE_OK) {
            sqlite3_bind_int64(stmt, 1, setlistId);
            while (sqlite3_step(stmt) == SQLITE_ROW) {
                SetlistEntry e;
                e.id = sqlite3_column_int64(stmt, 0);
                e.setlistId = sqlite3_column_int64(stmt, 1);
                e.songId = sqlite3_column_int64(stmt, 2);
                e.orderIndex = sqlite3_column_int(stmt, 3);
                if (sqlite3_column_type(stmt, 4) != SQLITE_NULL)
                    e.overrideTempo = sqlite3_column_int(stmt, 4);
                if (sqlite3_column_type(stmt, 5) != SQLITE_NULL) {
                    const unsigned char* k = sqlite3_column_text(stmt, 5);
                    e.overrideKey = k ? reinterpret_cast<const char*>(k) : "";
                }
                if (sqlite3_column_type(stmt, 6) != SQLITE_NULL) {
                    const unsigned char* s = sqlite3_column_text(stmt, 6);
                    e.overrideTimeSignature = s ? reinterpret_cast<const char*>(s) : "";
                }
                if (sqlite3_column_type(stmt, 7) != SQLITE_NULL)
                    e.arrangementId = sqlite3_column_int64(stmt, 7);
                e.justClick = (sqlite3_column_type(stmt, 8) != SQLITE_NULL && sqlite3_column_int(stmt, 8) != 0);
                int rawMode = static_cast<int>(SongTransitionMode::CueNextSong);
                if (sqlite3_column_type(stmt, 9) != SQLITE_NULL)
                    rawMode = sqlite3_column_int(stmt, 9);
                e.transitionMode = clampTransitionMode(rawMode);
                int rawXf = (sqlite3_column_type(stmt, 10) != SQLITE_NULL) ? sqlite3_column_int(stmt, 10) : 1;
                if (rawMode == 4 && rawXf == 1) rawXf = 2; // Preserve legacy Crossfade2Bar rows
                e.transitionCrossfadeBars = clampCrossfadeBars(rawXf);
                if (sqlite3_column_type(stmt, 11) != SQLITE_NULL) {
                    const int c = sqlite3_column_int(stmt, 11);
                    if (c == 1 || c == 2) e.printColumnsOverride = c;
                }
                if (sqlite3_column_type(stmt, 12) != SQLITE_NULL) {
                    const float f = static_cast<float>(sqlite3_column_double(stmt, 12));
                    if (f > 0.0f) e.printFontSizeOverride = std::clamp(f, 7.0f, 15.0f);
                }
                if (sqlite3_column_type(stmt, 13) != SQLITE_NULL) {
                    e.printCapoOverride = std::clamp(sqlite3_column_int(stmt, 13), 0, 11);
                }
                if (sqlite3_column_type(stmt, 14) != SQLITE_NULL) {
                    const unsigned char* pk = sqlite3_column_text(stmt, 14);
                    std::string pkStr = pk ? reinterpret_cast<const char*>(pk) : "";
                    if (!pkStr.empty()) e.printKeyOverride = std::move(pkStr);
                }
                e.printIncluded = (sqlite3_column_type(stmt, 15) == SQLITE_NULL) || (sqlite3_column_int(stmt, 15) != 0);
                if (sqlite3_column_type(stmt, 16) != SQLITE_NULL)
                    e.chordSheetId = sqlite3_column_int64(stmt, 16);
                if (sqlite3_column_type(stmt, 17) != SQLITE_NULL) {
                    e.setPlaybackMode(clampPlaybackMode(sqlite3_column_int(stmt, 17)));
                } else {
                    e.setPlaybackMode(e.justClick ? PlaybackMode::ClickLoop : PlaybackMode::Tracks);
                }
                if (sqlite3_column_type(stmt, 18) != SQLITE_NULL) {
                    const unsigned char* cn = sqlite3_column_text(stmt, 18);
                    e.customNotes = cn ? reinterpret_cast<const char*>(cn) : "";
                }
                entries.push_back(e);
            }
            sqlite3_finalize(stmt);
        }
    }

    // Now populate the song for each entry
    for (auto& entry : entries) {
        entry.song = loadSong(entry.songId);
    }

    return entries;
}

void DatabaseService::updateSetlistItemPrintSettings(int64_t entryId, const SetlistEntry& entry) {
    std::lock_guard<std::mutex> lock(dbMutex_);
    const char* sql = "UPDATE setlist_items SET print_columns_override = ?, print_font_size_override = ?, print_capo_override = ?, print_key_override = ?, print_included = ? WHERE id = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) == SQLITE_OK) {
        if (entry.printColumnsOverride.has_value() && (*entry.printColumnsOverride == 1 || *entry.printColumnsOverride == 2))
            sqlite3_bind_int(stmt, 1, *entry.printColumnsOverride);
        else
            sqlite3_bind_null(stmt, 1);

        if (entry.printFontSizeOverride.has_value() && *entry.printFontSizeOverride > 0.0f)
            sqlite3_bind_double(stmt, 2, static_cast<double>(std::clamp(*entry.printFontSizeOverride, 7.0f, 15.0f)));
        else
            sqlite3_bind_null(stmt, 2);

        if (entry.printCapoOverride.has_value())
            sqlite3_bind_int(stmt, 3, std::clamp(*entry.printCapoOverride, 0, 11));
        else
            sqlite3_bind_null(stmt, 3);

        if (entry.printKeyOverride.has_value() && !entry.printKeyOverride->empty())
            sqlite3_bind_text(stmt, 4, entry.printKeyOverride->c_str(), -1, SQLITE_TRANSIENT);
        else
            sqlite3_bind_null(stmt, 4);

        sqlite3_bind_int(stmt, 5, entry.printIncluded ? 1 : 0);
        sqlite3_bind_int64(stmt, 6, entryId);
        sqlite3_step(stmt);
        sqlite3_finalize(stmt);
    }
}

void DatabaseService::updateSetlistItemNotes(int64_t entryId, const std::string& notes) {
    std::lock_guard<std::mutex> lock(dbMutex_);
    const char* sql = "UPDATE setlist_items SET custom_notes = ? WHERE id = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_text(stmt, 1, notes.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_int64(stmt, 2, entryId);
        sqlite3_step(stmt);
        sqlite3_finalize(stmt);
    }
}

std::vector<Setlist> DatabaseService::listSetlists() {
    std::vector<Setlist> setlists;
    {
        std::lock_guard<std::mutex> lock(dbMutex_);
        const char* sql = "SELECT id, name, set_date, set_time, notes FROM setlists ORDER BY id ASC;";
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) == SQLITE_OK) {
            while (sqlite3_step(stmt) == SQLITE_ROW) {
                Setlist s;
                s.id = sqlite3_column_int64(stmt, 0);
                const unsigned char* name = sqlite3_column_text(stmt, 1);
                s.name = name ? reinterpret_cast<const char*>(name) : "";
                const unsigned char* dt = sqlite3_column_text(stmt, 2);
                s.setDate = dt ? reinterpret_cast<const char*>(dt) : "";
                const unsigned char* tm = sqlite3_column_text(stmt, 3);
                s.setTime = tm ? reinterpret_cast<const char*>(tm) : "";
                const unsigned char* notes = sqlite3_column_text(stmt, 4);
                s.notes = notes ? reinterpret_cast<const char*>(notes) : "";
                setlists.push_back(s);
            }
            sqlite3_finalize(stmt);
        }
    }

    for (auto& s : setlists) {
        if (s.id.has_value()) {
            s.entries = listSetlistEntries(*s.id);
        }
    }

    return setlists;
}

std::optional<Setlist> DatabaseService::loadSetlist(int64_t setlistId) {
    Setlist s;
    {
        std::lock_guard<std::mutex> lock(dbMutex_);
        const char* sql = "SELECT id, name, set_date, set_time, notes FROM setlists WHERE id = ?;";
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK)
            return std::nullopt;

        sqlite3_bind_int64(stmt, 1, setlistId);
        if (sqlite3_step(stmt) != SQLITE_ROW) {
            sqlite3_finalize(stmt);
            return std::nullopt;
        }

        s.id = sqlite3_column_int64(stmt, 0);
        const unsigned char* name = sqlite3_column_text(stmt, 1);
        s.name = name ? reinterpret_cast<const char*>(name) : "";
        const unsigned char* dt = sqlite3_column_text(stmt, 2);
        s.setDate = dt ? reinterpret_cast<const char*>(dt) : "";
        const unsigned char* tm = sqlite3_column_text(stmt, 3);
        s.setTime = tm ? reinterpret_cast<const char*>(tm) : "";
        const unsigned char* notes = sqlite3_column_text(stmt, 4);
        s.notes = notes ? reinterpret_cast<const char*>(notes) : "";
        sqlite3_finalize(stmt);
    }

    s.entries = listSetlistEntries(setlistId);
    return s;
}

void DatabaseService::deleteSetlist(int64_t setlistId) {
    std::lock_guard<std::mutex> lock(dbMutex_);
    const char* sql = "DELETE FROM setlists WHERE id = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_int64(stmt, 1, setlistId);
        sqlite3_step(stmt);
        sqlite3_finalize(stmt);
    }
}

std::string DatabaseService::getAppSetting(const std::string& key, const std::string& defaultValue) {
    std::lock_guard<std::mutex> lock(dbMutex_);
    const char* sql = "SELECT value FROM app_settings WHERE key = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK)
        return defaultValue;

    sqlite3_bind_text(stmt, 1, key.c_str(), -1, SQLITE_TRANSIENT);
    std::string val = defaultValue;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        const unsigned char* text = sqlite3_column_text(stmt, 0);
        if (text) val = reinterpret_cast<const char*>(text);
    }
    sqlite3_finalize(stmt);
    return val;
}

void DatabaseService::setAppSetting(const std::string& key, const std::string& value) {
    std::lock_guard<std::mutex> lock(dbMutex_);
    const char* sql = "INSERT INTO app_settings (key, value) VALUES (?, ?) ON CONFLICT(key) DO UPDATE SET value = excluded.value;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_text(stmt, 1, key.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(stmt, 2, value.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_step(stmt);
        sqlite3_finalize(stmt);
    }
}

void DatabaseService::deleteAppSetting(const std::string& key) {
    std::lock_guard<std::mutex> lock(dbMutex_);
    const char* sql = "DELETE FROM app_settings WHERE key = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_text(stmt, 1, key.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_step(stmt);
        sqlite3_finalize(stmt);
    }
}

std::vector<std::pair<std::string, std::string>> DatabaseService::listAppSettingsWithPrefix(const std::string& prefix) {
    std::lock_guard<std::mutex> lock(dbMutex_);
    std::vector<std::pair<std::string, std::string>> results;
    if (!db_) return results;

    const char* sql = "SELECT key, value FROM app_settings WHERE substr(key, 1, ?) = ? ORDER BY key ASC;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_int(stmt, 1, static_cast<int>(prefix.size()));
        sqlite3_bind_text(stmt, 2, prefix.c_str(), -1, SQLITE_TRANSIENT);
        while (sqlite3_step(stmt) == SQLITE_ROW) {
            const unsigned char* k = sqlite3_column_text(stmt, 0);
            const unsigned char* v = sqlite3_column_text(stmt, 1);
            results.emplace_back(k ? reinterpret_cast<const char*>(k) : "",
                                 v ? reinterpret_cast<const char*>(v) : "");
        }
        sqlite3_finalize(stmt);
    }
    return results;
}

} // namespace tracks
