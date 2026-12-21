#include "DatabaseService.h"
#include "SqliteStatementGuard.h"
#include <algorithm>
#include <filesystem>
#include <set>
#include <stdexcept>
#include <unordered_map>

namespace tracks {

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

} // namespace tracks
