#include "DatabaseService.h"
#include "SqliteStatementGuard.h"
#include <algorithm>
#include <filesystem>

namespace tracks {

std::vector<SongTrack> DatabaseService::listTracksForSong(int64_t songId) {
    std::lock_guard<std::mutex> lock(dbMutex_);
    std::vector<SongTrack> tracks;
    SqliteStmt stmt(
        db_,
        "SELECT id, name, file_path, output_channel, gain, muted, track_key, num_channels, stereo_output "
        "FROM tracks WHERE song_id = ? ORDER BY output_channel ASC, id ASC;");
    if (!stmt) return tracks;

    sqlite3_bind_int64(stmt, 1, songId);
    while (stmt.step() == SQLITE_ROW) {
        SongTrack t;
        t.id = sqlite3_column_int64(stmt, 0);
        t.name = SqliteStmt::columnText(stmt, 1);
        t.filePath = SqliteStmt::columnText(stmt, 2);
        t.outputChannel = sqlite3_column_int(stmt, 3);
        t.gain = static_cast<float>(sqlite3_column_double(stmt, 4));
        t.muted = sqlite3_column_int(stmt, 5) != 0;
        t.trackKey = SqliteStmt::columnText(stmt, 6);
        t.numChannels = sqlite3_column_int(stmt, 7);
        t.stereoOutput = sqlite3_column_int(stmt, 8) != 0;
        tracks.push_back(std::move(t));
    }
    return tracks;
}

void DatabaseService::updateTrackMix(int64_t trackId, float gain, int outputChannel, bool stereoOutput) {
    std::lock_guard<std::mutex> lock(dbMutex_);
    SqliteStmt stmt(db_, "UPDATE tracks SET gain = ?, output_channel = ?, stereo_output = ? WHERE id = ?;");
    if (stmt) {
        sqlite3_bind_double(stmt, 1, static_cast<double>(gain));
        sqlite3_bind_int(stmt, 2, outputChannel);
        sqlite3_bind_int(stmt, 3, stereoOutput ? 1 : 0);
        sqlite3_bind_int64(stmt, 4, trackId);
        stmt.step();
    }
}

void DatabaseService::updateTrackGain(int64_t trackId, float gain) {
    std::lock_guard<std::mutex> lock(dbMutex_);
    SqliteStmt stmt(db_, "UPDATE tracks SET gain = ? WHERE id = ?;");
    if (stmt) {
        sqlite3_bind_double(stmt, 1, static_cast<double>(gain));
        sqlite3_bind_int64(stmt, 2, trackId);
        stmt.step();
    }
}

void DatabaseService::updateTrackMuted(int64_t trackId, bool muted) {
    std::lock_guard<std::mutex> lock(dbMutex_);
    SqliteStmt stmt(db_, "UPDATE tracks SET muted = ? WHERE id = ?;");
    if (stmt) {
        sqlite3_bind_int(stmt, 1, muted ? 1 : 0);
        sqlite3_bind_int64(stmt, 2, trackId);
        stmt.step();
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

std::optional<DatabaseService::ClickGuideRouting> DatabaseService::loadSongClickGuideRouting(
    int64_t songId,
    int outputChannelCount) {
    std::lock_guard<std::mutex> lock(dbMutex_);
    const int chCount = std::max(1, outputChannelCount);
    SqliteStmt stmt(
        db_,
        "SELECT click_channel, guide_channel FROM song_channel_routings "
        "WHERE song_id = ? AND output_channel_count = ?;");
    if (!stmt) return std::nullopt;

    sqlite3_bind_int64(stmt, 1, songId);
    sqlite3_bind_int(stmt, 2, chCount);
    if (stmt.step() == SQLITE_ROW) {
        ClickGuideRouting r;
        r.clickChannel = std::clamp(sqlite3_column_int(stmt, 0), 0, chCount - 1);
        r.guideChannel = std::clamp(sqlite3_column_int(stmt, 1), 0, chCount - 1);
        return r;
    }
    return std::nullopt;
}

void DatabaseService::saveSongClickGuideRouting(int64_t songId,
                                                int outputChannelCount,
                                                int clickChannel,
                                                int guideChannel) {
    std::lock_guard<std::mutex> lock(dbMutex_);
    const int chCount = std::max(1, outputChannelCount);
    const int safeClick = std::clamp(clickChannel, 0, chCount - 1);
    const int safeGuide = std::clamp(guideChannel, 0, chCount - 1);
    SqliteStmt stmt(
        db_,
        "INSERT INTO song_channel_routings (song_id, output_channel_count, click_channel, guide_channel) "
        "VALUES (?, ?, ?, ?) "
        "ON CONFLICT(song_id, output_channel_count) DO UPDATE SET "
        "click_channel = excluded.click_channel, guide_channel = excluded.guide_channel;");
    if (stmt) {
        sqlite3_bind_int64(stmt, 1, songId);
        sqlite3_bind_int(stmt, 2, chCount);
        sqlite3_bind_int(stmt, 3, safeClick);
        sqlite3_bind_int(stmt, 4, safeGuide);
        stmt.step();
    }
}

std::unordered_map<std::string, DatabaseService::TrackChannelRouting> DatabaseService::loadTrackChannelRoutings(
    int64_t songId,
    int64_t arrangementId,
    int outputChannelCount) {
    std::lock_guard<std::mutex> lock(dbMutex_);
    std::unordered_map<std::string, TrackChannelRouting> result;
    const int chCount = std::max(1, outputChannelCount);
    SqliteStmt stmt(
        db_,
        "SELECT track_key, output_channel, stereo_output FROM track_channel_routings "
        "WHERE song_id = ? AND arrangement_id = ? AND output_channel_count = ?;");
    if (!stmt) return result;

    sqlite3_bind_int64(stmt, 1, songId);
    sqlite3_bind_int64(stmt, 2, arrangementId);
    sqlite3_bind_int(stmt, 3, chCount);
    while (stmt.step() == SQLITE_ROW) {
        const std::string key = SqliteStmt::columnText(stmt, 0);
        if (key.empty()) continue;
        TrackChannelRouting r;
        const bool wantStereo = (sqlite3_column_int(stmt, 2) != 0) && (chCount >= 2);
        r.stereoOutput = wantStereo;
        r.outputChannel = wantStereo
                              ? std::clamp(sqlite3_column_int(stmt, 1), 0, chCount - 2)
                              : std::clamp(sqlite3_column_int(stmt, 1), 0, chCount - 1);
        result[key] = r;
    }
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
    SqliteStmt stmt(
        db_,
        "INSERT INTO track_channel_routings "
        "(song_id, arrangement_id, track_key, output_channel_count, output_channel, stereo_output) "
        "VALUES (?, ?, ?, ?, ?, ?) "
        "ON CONFLICT(song_id, arrangement_id, track_key, output_channel_count) DO UPDATE SET "
        "output_channel = excluded.output_channel, stereo_output = excluded.stereo_output;");
    if (stmt) {
        sqlite3_bind_int64(stmt, 1, songId);
        sqlite3_bind_int64(stmt, 2, arrangementId);
        sqlite3_bind_text(stmt, 3, trackKey.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_int(stmt, 4, chCount);
        sqlite3_bind_int(stmt, 5, safeCh);
        sqlite3_bind_int(stmt, 6, safeStereo ? 1 : 0);
        stmt.step();
    }
}

} // namespace tracks
