#include "DatabaseService.h"
#include "SqliteStatementGuard.h"
#include "../Models/ChordProParser.h"
#include <algorithm>
#include <filesystem>
#include <unordered_map>

namespace tracks {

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

} // namespace tracks
