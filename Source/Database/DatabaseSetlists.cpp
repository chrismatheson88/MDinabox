#include "DatabaseService.h"
#include "SqliteStatementGuard.h"
#include <algorithm>
#include <stdexcept>
#include <unordered_map>

namespace tracks {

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

} // namespace tracks
