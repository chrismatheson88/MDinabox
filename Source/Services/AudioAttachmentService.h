#pragma once

#include "../Models/SongTrack.h"
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace tracks {

class DatabaseService;

struct AudioDirectoryInspectionResult {
    std::vector<SongTrack> tracks;
    std::vector<std::string> mismatches;
    std::vector<std::string> channelDetails;
    std::optional<std::string> error;
};

struct AudioStorageStats {
    int totalFiles = 0;
    int wavFiles = 0;
    int flacFiles = 0;
    int otherFiles = 0;
    uint64_t totalBytes = 0;
    uint64_t wavBytes = 0;
    bool available = true;
};

struct WavCompressionResult {
    bool success = false;
    int convertedFiles = 0;
    int skippedFiles = 0;
    int failedFiles = 0;
    uint64_t bytesBefore = 0;
    uint64_t bytesAfter = 0;
    std::string message;
};

enum class StorageMigrationMode {
    MoveFiles,
    CopyFiles,
    PointOnly
};

struct StorageMigrationResult {
    bool success = false;
    int filesTransferred = 0;
    int pathsNormalized = 0;
    std::string message;
};

class AudioAttachmentService {
public:
    using ProgressCallback = std::function<void(const std::string& statusMessage)>;

    static constexpr const char* kAudioStorageRootSettingKey = "storage.audio_root";

    static std::filesystem::path getProjectRoot();
    static std::filesystem::path getDefaultAudioStorageRoot();
    static std::filesystem::path getAudioStorageRoot();
    static bool isUsingCustomAudioStorageRoot();
    static void setAudioStorageRoot(const std::filesystem::path& customRoot);
    static bool isAudioStorageAvailable();
    static bool isPathAvailable(const std::filesystem::path& rootPath);

    // Converts a stored track path (relative to active audio storage root or legacy absolute)
    // into an absolute filesystem path for reading.
    static std::string resolveTrackPath(const std::string& storedPath);

    // Converts an absolute path inside the active audio storage root into a portable
    // forward-slash relative path (e.g. "12_Song/5_Main/tracks/Drums.flac").
    // Paths outside the active storage root are returned as absolute paths.
    static std::string toStoredTrackPath(const std::filesystem::path& filePath);

    static bool isSupportedAudioExtension(const std::string& extension);
    static std::string sanitizeSongTitleForPath(const std::string& songTitle);
    static std::filesystem::path getSongStorageDir(int64_t songId, const std::string& songTitle = "");
    static std::filesystem::path getSongTracksDir(int64_t songId, const std::string& songTitle = "");
    static std::filesystem::path getArrangementStorageDir(int64_t songId,
                                                          const std::string& songTitle,
                                                          int64_t arrangementId,
                                                          const std::string& arrangementName = "");
    static std::filesystem::path getArrangementTracksDir(int64_t songId,
                                                         const std::string& songTitle,
                                                         int64_t arrangementId,
                                                         const std::string& arrangementName = "");
    static void removeSongStorage(int64_t songId);
    static void removeArrangementStorage(int64_t songId, int64_t arrangementId);
    static void cleanupStaleSongDirs(int64_t songId, const std::string& songTitle);
    static void clearSongTrackDirectory(int64_t songId, const std::string& songTitle = "");

    static AudioDirectoryInspectionResult inspectAudioDirectory(const std::string& directoryPath);
    static int getAudioChannelCount(const std::string& filePath);

    // Losslessly transcodes a WAV file to FLAC (16-bit or 24-bit matching source) atomically,
    // verifying sample count and channel count before replacing the destination file.
    static bool transcodeWavToFlac(const std::filesystem::path& srcWav,
                                   const std::filesystem::path& dstFlac,
                                   std::string* errorOut = nullptr);

    static std::vector<SongTrack> copyTracksToSongDirectory(int64_t songId,
                                                            const std::string& songTitle,
                                                            const std::vector<SongTrack>& tracks);
    static std::vector<SongTrack> copyTracksToArrangementDirectory(int64_t songId,
                                                                   const std::string& songTitle,
                                                                   int64_t arrangementId,
                                                                   const std::string& arrangementName,
                                                                   const std::vector<SongTrack>& tracks);

    static AudioStorageStats computeStorageStats();
    static AudioStorageStats computeStorageStats(DatabaseService& db);
    static std::string formatByteSize(uint64_t bytes);

    // Converts all existing WAV tracks in the library to lossless FLAC, updates SQLite
    // track paths to relative FLAC paths, and removes each old WAV only after verification.
    static WavCompressionResult compressLibraryWavsToFlac(DatabaseService& db,
                                                          ProgressCallback onProgress = nullptr);

    // Changes the active audio storage directory (e.g., to an external SSD), optionally
    // moving or copying existing audio files, normalizes track paths to relative paths,
    // and persists the new location in app_settings.
    static StorageMigrationResult migrateAudioStorage(DatabaseService& db,
                                                      const std::filesystem::path& newRoot,
                                                      StorageMigrationMode mode,
                                                      ProgressCallback onProgress = nullptr);
};

} // namespace tracks
