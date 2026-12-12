#pragma once

#include "../Database/DatabaseService.h"
#include <filesystem>
#include <functional>
#include <string>

namespace tracks {

struct BackupResult {
    bool success = false;
    std::string message;
    int songCount = 0;
    int setlistCount = 0;
    int audioFileCount = 0;
};

class LibraryBackupService {
public:
    using ProgressCallback = std::function<void(const std::string& status)>;

    // Exports song_library.sqlite3, manifest.json, audio_tracks, and chord_sheets
    // into a single compressed ZIP archive at outputZipPath.
    static BackupResult exportBackup(DatabaseService& db,
                                     const std::string& outputZipPath,
                                     const std::filesystem::path& audioTracksRoot,
                                     ProgressCallback onProgress = nullptr);

    // Extracts a compressed backup ZIP archive (supports MDinabox, StageMD, and legacy Tracks archives),
    // replaces the local library database and audio_tracks directory atomically, and normalizes track paths.
    static BackupResult importBackup(DatabaseService& db,
                                     const std::string& inputZipPath,
                                     const std::filesystem::path& audioTracksRoot,
                                     std::function<void()> onBeforeReplace = nullptr,
                                     ProgressCallback onProgress = nullptr);
};

} // namespace tracks
