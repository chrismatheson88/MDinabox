#pragma once

#include <array>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace tracks {

struct CustomPadPack {
    std::string id;
    std::string name;
    // Absolute filesystem paths per pitch class 0..11 (C, C#, D, Eb, E, F, F#, G, Ab, A, Bb, B).
    // Empty string if that key is not natively included (auto pitch-shifted from nearest key).
    std::array<std::string, 12> keyFiles{};

    int nativeKeyCount() const {
        int count = 0;
        for (const auto& f : keyFiles) {
            if (!f.empty()) ++count;
        }
        return count;
    }

    // Resolves the best source audio file for targetPitchClass (0..11) plus the shortest
    // semitone shift [-6, +6] needed to reach targetPitchClass (0 when native file exists).
    std::pair<std::string, int> resolveFileAndSemitoneShift(int targetPitchClass) const;
};

class PadPackService {
public:
    static std::filesystem::path getDefaultPadPacksRoot();
    static std::filesystem::path getPadPacksRoot();
    static void setPadPacksRootOverride(const std::filesystem::path& customRoot);

    static bool isSupportedPadAudioExtension(const std::string& extension);
    static std::optional<int> detectPitchClassFromFilename(const std::string& filenameOrStem);

    static std::vector<CustomPadPack> listCustomPadPacks();
    static std::optional<CustomPadPack> findCustomPadPack(const std::string& packId);

    // Imports a single WAV/FLAC/MP3/M4A file (e.g., a Spitfire Audio bounce) as a Custom Pad Pack.
    // All other 11 keys are automatically pitch-shifted from basePitchClass on playback.
    static std::optional<CustomPadPack> importSinglePadFile(const std::filesystem::path& sourceFile,
                                                            const std::string& packName,
                                                            int basePitchClass,
                                                            std::string* errorOut = nullptr);

    // Imports a folder of WAV/FLAC/MP3/M4A pad files (1 to 12 keys), auto-detecting each file's key.
    static std::optional<CustomPadPack> importPadFolder(const std::filesystem::path& sourceFolder,
                                                        const std::string& packNameOverride = "",
                                                        std::string* errorOut = nullptr);

    static bool deleteCustomPadPack(const std::string& packId, std::string* errorOut = nullptr);
};

} // namespace tracks
