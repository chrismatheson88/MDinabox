#pragma once

#include "AudioAttachmentService.h"
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>

namespace tracks {

class DatabaseService;

struct ChordSheetStorageStats {
    int totalFiles = 0;
    uint64_t totalBytes = 0;
    bool available = true;
};

class ChordProService {
public:
    static constexpr const char* kChordSheetsStorageRootSettingKey = "storage.chord_sheets_root";
    static constexpr uint64_t kMaxChordSheetBytes = 2u * 1024u * 1024u; // 2 MB

    static std::filesystem::path getDefaultChordSheetsRoot();
    static std::filesystem::path getChordSheetsRoot();
    static bool isUsingCustomChordSheetsRoot();
    static void setChordSheetsRootOverride(const std::filesystem::path& customRoot);
    static bool isChordSheetsStorageAvailable();

    static ChordSheetStorageStats computeStorageStats();
    static StorageMigrationResult migrateChordSheetsStorage(
        DatabaseService& db,
        const std::filesystem::path& newRoot,
        StorageMigrationMode mode,
        AudioAttachmentService::ProgressCallback onProgress = nullptr);

    static bool isSupportedChordSheetExtension(const std::string& extension);
    static std::filesystem::path getSongChordSheetDir(int64_t songId, const std::string& songTitle = "");

    // Resolves a stored chord sheet path (relative to chord_sheets/ or legacy absolute)
    // into an absolute filesystem path for reading.
    static std::string resolveChordSheetPath(const std::string& storedPath);

    // Returns just the filename portion of a stored chord sheet path for UI display.
    static std::string getDisplayFileName(const std::string& storedPath);

    // Derives a clean human-readable display name from a stored chord sheet path (stem with '_' -> space).
    static std::string deriveChordSheetName(const std::string& storedPath);

    // Builds the canonical flat filename: "<Sanitized_Title>_<Sanitized_Version>.txt"
    // (or "<Sanitized_Title>.txt" if version is empty).
    static std::string buildChordSheetFileName(const std::string& chartTitle,
                                               const std::string& version = "v1");

    // Validates and imports a ChordPro file (.cho, .chordpro, .chopro, .crd, .pro, .txt) into
    // flat managed storage under chord_sheets/<Sanitized_Title>_<Sanitized_Version>.txt.
    // Always saves with a .txt extension and disambiguates only if another file already uses that exact name.
    // Returns the portable relative filename on success, or std::nullopt on failure.
    static std::optional<std::string> importChordSheetForSong(int64_t songId,
                                                              const std::string& chartTitle,
                                                              const std::filesystem::path& sourceFile,
                                                              std::string* errorOut = nullptr,
                                                              const std::string& version = "v1");

    // Saves manually authored or edited ChordPro text directly into flat managed storage under
    // chord_sheets/<Sanitized_Title>_<Sanitized_Version>.txt.
    // If existingStoredPath is non-empty and already flat .txt, updates it in place; otherwise writes
    // a new flat .txt file named from chartTitle and version.
    static std::optional<std::string> saveChordSheetTextForSong(int64_t songId,
                                                                const std::string& chartTitle,
                                                                const std::string& rawText,
                                                                const std::string& existingStoredPath = "",
                                                                std::string* errorOut = nullptr,
                                                                const std::string& version = "v1");

    // Renames (or moves from a legacy subfolder) an existing stored chord sheet file to
    // flat chord_sheets/<Sanitized_Title>_<Sanitized_Version>.txt.
    // Cleans up any now-empty legacy subfolder and returns the new portable relative path.
    static std::optional<std::string> renameChordSheetFile(const std::string& currentStoredPath,
                                                           const std::string& newChartTitle,
                                                           const std::string& newVersion,
                                                           std::string* errorOut = nullptr);

    // Builds a clean starter ChordPro template pre-populated with song metadata.
    static std::string buildChordProTemplate(const std::string& title,
                                             const std::string& artist,
                                             const std::string& key,
                                             int tempo,
                                             const std::string& timeSignature);

    // Removes a single stored chord sheet file (and cleans up its parent song folder if now empty).
    static void removeChordSheetFile(const std::string& storedPath);

    // Removes any stored chord sheet directory for the given song ID.
    static void removeSongChordSheet(int64_t songId);

    // Reads the UTF-8 contents of a stored chord sheet (stripping optional UTF-8 BOM).
    static std::optional<std::string> readChordSheetText(const std::string& storedPath,
                                                         std::string* errorOut = nullptr);

    // Updates (or inserts) the {tempo: <bpm>} directive inside an existing stored chord sheet file.
    // Returns true if updated or already matching; false if no file exists or write fails.
    static bool updateChordSheetTempo(const std::string& storedPath,
                                      int tempoBpm,
                                      std::string* errorOut = nullptr);
};

} // namespace tracks
