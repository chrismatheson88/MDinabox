#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>

namespace tracks {

class ChordProService {
public:
    static constexpr uint64_t kMaxChordSheetBytes = 2u * 1024u * 1024u; // 2 MB

    static std::filesystem::path getDefaultChordSheetsRoot();
    static std::filesystem::path getChordSheetsRoot();
    static void setChordSheetsRootOverride(const std::filesystem::path& customRoot);

    static bool isSupportedChordSheetExtension(const std::string& extension);
    static std::filesystem::path getSongChordSheetDir(int64_t songId, const std::string& songTitle = "");

    // Resolves a stored chord sheet path (relative to chord_sheets/ or legacy absolute)
    // into an absolute filesystem path for reading.
    static std::string resolveChordSheetPath(const std::string& storedPath);

    // Returns just the filename portion of a stored chord sheet path for UI display.
    static std::string getDisplayFileName(const std::string& storedPath);

    // Validates and copies a ChordPro file (.cho, .chordpro, .chopro, .crd, .txt) into
    // managed storage under chord_sheets/<songId>_<sanitizedTitle>/<filename>.
    // Returns the portable relative path on success, or std::nullopt on failure.
    static std::optional<std::string> importChordSheetForSong(int64_t songId,
                                                              const std::string& songTitle,
                                                              const std::filesystem::path& sourceFile,
                                                              std::string* errorOut = nullptr);

    // Saves manually authored or edited ChordPro text directly into managed storage under
    // chord_sheets/<songId>_<sanitizedTitle>/<filename>. If existingStoredPath is non-empty,
    // preserves its filename; otherwise creates <sanitizedSongTitle>.cho.
    static std::optional<std::string> saveChordSheetTextForSong(int64_t songId,
                                                                const std::string& songTitle,
                                                                const std::string& rawText,
                                                                const std::string& existingStoredPath = "",
                                                                std::string* errorOut = nullptr);

    // Builds a clean starter ChordPro template pre-populated with song metadata.
    static std::string buildChordProTemplate(const std::string& title,
                                             const std::string& artist,
                                             const std::string& key,
                                             int tempo,
                                             const std::string& timeSignature);

    // Removes any stored chord sheet directory for the given song ID.
    static void removeSongChordSheet(int64_t songId);

    // Reads the UTF-8 contents of a stored chord sheet (stripping optional UTF-8 BOM).
    static std::optional<std::string> readChordSheetText(const std::string& storedPath,
                                                         std::string* errorOut = nullptr);
};

} // namespace tracks
