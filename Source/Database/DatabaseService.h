#pragma once

#include "../Models/Song.h"
#include "../Models/Setlist.h"
#include <string>
#include <vector>
#include <optional>
#include <unordered_map>
#include <mutex>

struct sqlite3;

namespace tracks {

class DatabaseService {
public:
    explicit DatabaseService(const std::string& dbPath);
    ~DatabaseService();

    // Disable copy
    DatabaseService(const DatabaseService&) = delete;
    DatabaseService& operator=(const DatabaseService&) = delete;

    void ensureSchema();
    const std::string& getDbPath() const { return dbPath_; }
    static bool migrateLegacyDatabaseFile(const std::string& legacyPath, const std::string& newPath);
    void exportSnapshotToFile(const std::string& destPath);
    void replaceDatabaseFromFile(const std::string& srcPath);
    void remapTrackPathsToStorageRoot(const std::string& audioTracksRoot);

    struct TrackPathRecord {
        int64_t id = 0;
        std::string filePath;
    };
    std::vector<TrackPathRecord> listAllTrackPaths();
    void updateTrackFilePath(int64_t trackId, const std::string& filePath);
    int normalizeTrackPathsToRelative(const std::vector<std::string>& knownRoots);

    // Songs
    Song saveSong(Song song);
    std::vector<Song> listSongs();
    std::optional<Song> loadSong(int64_t songId);
    std::vector<SongTrack> listTracksForSong(int64_t songId);
    void updateTrackMix(int64_t trackId, float gain, int outputChannel, bool stereoOutput = true);
    void updateTrackGain(int64_t trackId, float gain);
    void updateTrackMuted(int64_t trackId, bool muted);

    // Per-song, per-output-channel-count routing profiles (keyed by device channel count, not device name)
    struct ClickGuideRouting {
        int clickChannel = 0;
        int guideChannel = 0;
    };
    struct TrackChannelRouting {
        int outputChannel = 1;
        bool stereoOutput = false;
    };
    static std::string makeTrackRoutingKey(const SongTrack& track);
    std::optional<ClickGuideRouting> loadSongClickGuideRouting(int64_t songId, int outputChannelCount);
    void saveSongClickGuideRouting(int64_t songId, int outputChannelCount, int clickChannel, int guideChannel);
    std::unordered_map<std::string, TrackChannelRouting> loadTrackChannelRoutings(int64_t songId,
                                                                                  int64_t arrangementId,
                                                                                  int outputChannelCount);
    void saveTrackChannelRouting(int64_t songId,
                                 int64_t arrangementId,
                                 const std::string& trackKey,
                                 int outputChannelCount,
                                 int outputChannel,
                                 bool stereoOutput);
    void updateSongBaseParams(int64_t songId,
                              int tempo,
                              const std::string& key,
                              const std::string& timeSignature);
    void updateSongChordSheetPath(int64_t songId, const std::string& chordSheetPath);
    bool hasDuplicateChordSheetVersion(int64_t songId,
                                       const std::string& version,
                                       std::optional<int64_t> excludeChordSheetId = std::nullopt);
    SongChordSheet addSongChordSheet(int64_t songId,
                                     const std::string& name,
                                     const std::string& filePath,
                                     const std::string& version = "");
    bool updateSongChordSheet(int64_t songId,
                              int64_t chordSheetId,
                              const std::string& name,
                              const std::string& filePath,
                              const std::string& version = "");
    void deleteSongChordSheet(int64_t songId, int64_t chordSheetId);
    void updateSongPrintSettings(int64_t songId, const SongPrintSettings& settings);
    void updateArrangementBaseParams(int64_t arrangementId,
                                     int tempo,
                                     const std::string& key,
                                     const std::string& timeSignature);
    void updateSongClickSubdivisions(int64_t songId,
                                     bool clickEighths,
                                     bool clickSixteenths,
                                     float clickEighthsGain,
                                     float clickSixteenthsGain,
                                     bool clickAccent = true);
    void updateArrangementClickSubdivisions(int64_t arrangementId,
                                            bool clickEighths,
                                            bool clickSixteenths,
                                            float clickEighthsGain,
                                            float clickSixteenthsGain,
                                            bool clickAccent = true);
    void saveSongSections(int64_t songId, std::vector<SongSection>& sections);
    void saveArrangementSections(int64_t songId, int64_t arrangementId, std::vector<SongSection>& sections);
    void deleteSong(int64_t songId);

    // Setlists
    Setlist saveSetlist(Setlist setlist);
    std::vector<Setlist> listSetlists();
    std::optional<Setlist> loadSetlist(int64_t setlistId);
    std::vector<SetlistEntry> listSetlistEntries(int64_t setlistId);
    void updateSetlistItemPrintSettings(int64_t entryId, const SetlistEntry& entry);
    void updateSetlistItemNotes(int64_t entryId, const std::string& notes);
    void deleteSetlist(int64_t setlistId);

    // App Settings
    std::string getAppSetting(const std::string& key, const std::string& defaultValue = "");
    void setAppSetting(const std::string& key, const std::string& value);
    void deleteAppSetting(const std::string& key);
    std::vector<std::pair<std::string, std::string>> listAppSettingsWithPrefix(const std::string& prefix);

private:
    std::string dbPath_;
    sqlite3* db_ = nullptr;
    std::mutex dbMutex_;

    void connect();
    void close();
    void executeSimple(const char* sql);
    bool columnExists(const std::string& tableName, const std::string& columnName);
};

} // namespace tracks
