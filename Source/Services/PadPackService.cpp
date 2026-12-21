#include "PadPackService.h"
#include "AudioAttachmentService.h"
#include "../Audio/PitchShiftUtils.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_core/juce_core.h>
#include <algorithm>
#include <cctype>
#include <fstream>
#include <mutex>

namespace fs = std::filesystem;

namespace tracks {

namespace {

std::mutex& padRootMutex() {
    static std::mutex m;
    return m;
}

fs::path& padRootOverride() {
    static fs::path p;
    return p;
}

std::string toLowerAscii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

std::string sanitizePackSegment(const std::string& raw) {
    std::string out;
    out.reserve(raw.size());
    bool prevUnderscore = false;
    for (unsigned char c : raw) {
        if (std::isalnum(c)) {
            out.push_back(static_cast<char>(c));
            prevUnderscore = false;
        } else if (c == '-' || c == '_') {
            if (!out.empty() && !prevUnderscore) {
                out.push_back(static_cast<char>(c));
                prevUnderscore = (c == '_');
            }
        } else if (std::isspace(c)) {
            if (!out.empty() && !prevUnderscore) {
                out.push_back('_');
                prevUnderscore = true;
            }
        }
    }
    while (!out.empty() && (out.back() == '_' || out.back() == '-')) {
        out.pop_back();
    }
    if (out.empty()) out = "Custom_Pad";
    return out;
}

bool isValidAudioFileReadable(const fs::path& filePath, std::string* errorOut) {
    std::error_code ec;
    if (!fs::exists(filePath, ec) || !fs::is_regular_file(filePath, ec)) {
        if (errorOut) *errorOut = "Audio file does not exist: " + filePath.filename().string();
        return false;
    }
    if (!PadPackService::isSupportedPadAudioExtension(filePath.extension().string())) {
        if (errorOut) *errorOut = "Unsupported audio format: " + filePath.extension().string() + " (use WAV, FLAC, MP3, or M4A).";
        return false;
    }

    juce::AudioFormatManager fm;
    fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader(fm.createReaderFor(juce::File(filePath.string())));
    if (!reader || reader->lengthInSamples <= 0 || reader->sampleRate <= 0.0) {
        if (errorOut) *errorOut = "Could not decode audio file: " + filePath.filename().string();
        return false;
    }
    return true;
}

std::optional<int> parseStandaloneKeyToken(const std::string& rawToken, bool allowSingleLowerA) {
    if (rawToken.empty()) return std::nullopt;

    // Strip UTF-8 sharp/flat symbols into ASCII # / b
    std::string tok;
    for (size_t i = 0; i < rawToken.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(rawToken[i]);
        if (c == 0xE2 && i + 2 < rawToken.size() &&
            static_cast<unsigned char>(rawToken[i + 1]) == 0x99) {
            const unsigned char third = static_cast<unsigned char>(rawToken[i + 2]);
            if (third == 0xAF) { tok.push_back('#'); i += 2; continue; } // ♯
            if (third == 0xAD) { tok.push_back('b'); i += 2; continue; } // ♭
        }
        tok.push_back(static_cast<char>(c));
    }
    if (tok.empty()) return std::nullopt;

    // Avoid mistaking English lowercase article "a" inside phrases like "a warm pad"
    if (tok.size() == 1 && tok[0] == 'a' && !allowSingleLowerA) {
        return std::nullopt;
    }

    char letter = static_cast<char>(std::toupper(static_cast<unsigned char>(tok[0])));
    int base = -1;
    switch (letter) {
        case 'C': base = 0; break;
        case 'D': base = 2; break;
        case 'E': base = 4; break;
        case 'F': base = 5; break;
        case 'G': base = 7; break;
        case 'A': base = 9; break;
        case 'B': base = 11; break;
        default: return std::nullopt;
    }

    std::string rest = tok.substr(1);
    std::string restLower = toLowerAscii(rest);

    size_t pos = 0;
    if (pos < restLower.size()) {
        if (restLower[pos] == '#') {
            base = (base + 1) % 12;
            pos += 1;
        } else if (restLower[pos] == 'b' && (restLower.size() == 1 || restLower.rfind("b", 0) == 0)) {
            // Only treat 'b' as flat if followed by end, digit, 'm', "min", "maj"
            const std::string afterB = restLower.substr(1);
            if (afterB.empty() || afterB == "m" || afterB == "min" || afterB == "minor" ||
                afterB == "maj" || afterB == "major" ||
                (afterB.size() == 1 && std::isdigit(static_cast<unsigned char>(afterB[0])))) {
                base = (base + 11) % 12;
                pos += 1;
            }
        } else if (restLower.rfind("sharp", 0) == 0) {
            base = (base + 1) % 12;
            pos += 5;
        } else if (restLower.rfind("flat", 0) == 0) {
            base = (base + 11) % 12;
            pos += 4;
        }
    }

    std::string tail = restLower.substr(pos);
    if (tail.empty() || tail == "m" || tail == "min" || tail == "minor" ||
        tail == "maj" || tail == "major" ||
        (tail.size() == 1 && tail[0] >= '0' && tail[0] <= '7')) {
        return base;
    }

    return std::nullopt;
}

fs::path createUniquePackDir(const fs::path& root, const std::string& displayName) {
    std::error_code ec;
    fs::create_directories(root, ec);
    const std::string baseId = sanitizePackSegment(displayName);
    fs::path candidate = root / baseId;
    int suffix = 2;
    while (fs::exists(candidate, ec)) {
        candidate = root / (baseId + "_" + std::to_string(suffix++));
    }
    fs::create_directories(candidate, ec);
    return candidate;
}

bool writePackManifest(const fs::path& packDir,
                       const std::string& displayName,
                       const std::array<std::string, 12>& relativeKeyFiles) {
    auto* rootObj = new juce::DynamicObject();
    rootObj->setProperty("name", juce::String::fromUTF8(displayName.c_str()));
    auto* keysObj = new juce::DynamicObject();
    for (int pc = 0; pc < 12; ++pc) {
        if (!relativeKeyFiles[static_cast<size_t>(pc)].empty()) {
            keysObj->setProperty(juce::String(pc),
                                 juce::String::fromUTF8(relativeKeyFiles[static_cast<size_t>(pc)].c_str()));
        }
    }
    rootObj->setProperty("keys", juce::var(keysObj));

    const juce::String json = juce::JSON::toString(juce::var(rootObj), false);
    juce::File manifestFile((packDir / "pack.json").string());
    return manifestFile.replaceWithText(json);
}

std::optional<CustomPadPack> loadPackFromDirectory(const fs::path& packDir) {
    std::error_code ec;
    if (!fs::exists(packDir, ec) || !fs::is_directory(packDir, ec)) {
        return std::nullopt;
    }

    CustomPadPack pack;
    pack.id = packDir.filename().string();
    pack.name = pack.id;
    std::replace(pack.name.begin(), pack.name.end(), '_', ' ');

    const fs::path manifestPath = packDir / "pack.json";
    if (fs::exists(manifestPath, ec) && fs::is_regular_file(manifestPath, ec)) {
        const juce::String text = juce::File(manifestPath.string()).loadFileAsString();
        const juce::var parsed = juce::JSON::parse(text);
        if (auto* obj = parsed.getDynamicObject()) {
            const juce::String n = obj->getProperty("name").toString().trim();
            if (n.isNotEmpty()) pack.name = n.toStdString();
            if (auto* keysObj = obj->getProperty("keys").getDynamicObject()) {
                for (int pc = 0; pc < 12; ++pc) {
                    const juce::String rel = keysObj->getProperty(juce::String(pc)).toString().trim();
                    if (rel.isEmpty()) continue;
                    fs::path abs = packDir / fs::path(rel.toStdString()).filename();
                    if (fs::exists(abs, ec) && fs::is_regular_file(abs, ec)) {
                        pack.keyFiles[static_cast<size_t>(pc)] = abs.string();
                    }
                }
            }
        }
    }

    // Fallback: auto-discover audio files dropped directly into custom_pads/<pack>/ without pack.json
    if (pack.nativeKeyCount() == 0) {
        std::vector<fs::path> audioFiles;
        for (const auto& entry : fs::directory_iterator(packDir, ec)) {
            if (!entry.is_regular_file()) continue;
            const std::string fname = entry.path().filename().string();
            if (fname.empty() || fname[0] == '.') continue;
            if (PadPackService::isSupportedPadAudioExtension(entry.path().extension().string())) {
                audioFiles.push_back(entry.path());
            }
        }
        std::sort(audioFiles.begin(), audioFiles.end());
        for (const auto& f : audioFiles) {
            if (auto pc = PadPackService::detectPitchClassFromFilename(f.filename().string()); pc.has_value()) {
                if (pack.keyFiles[static_cast<size_t>(*pc)].empty()) {
                    pack.keyFiles[static_cast<size_t>(*pc)] = f.string();
                }
            }
        }
        if (pack.nativeKeyCount() == 0 && audioFiles.size() == 1) {
            pack.keyFiles[0] = audioFiles.front().string(); // Single unnamed file -> base C
        }
    }

    if (pack.nativeKeyCount() == 0) {
        return std::nullopt;
    }
    return pack;
}

} // namespace

std::pair<std::string, int> CustomPadPack::resolveFileAndSemitoneShift(int targetPitchClass) const {
    int target = targetPitchClass % 12;
    if (target < 0) target += 12;

    if (!keyFiles[static_cast<size_t>(target)].empty()) {
        return { keyFiles[static_cast<size_t>(target)], 0 };
    }

    int bestShift = 99;
    std::string bestPath;
    for (int src = 0; src < 12; ++src) {
        if (keyFiles[static_cast<size_t>(src)].empty()) continue;
        int diff = (target - src) % 12;
        if (diff < 0) diff += 12;
        if (diff > 6) diff -= 12;
        if (std::abs(diff) < std::abs(bestShift)) {
            bestShift = diff;
            bestPath = keyFiles[static_cast<size_t>(src)];
        }
    }
    if (bestPath.empty()) return { "", 0 };
    return { bestPath, bestShift };
}

fs::path PadPackService::getDefaultPadPacksRoot() {
    fs::path audioDefault = AudioAttachmentService::getDefaultAudioStorageRoot();
    if (audioDefault.has_parent_path()) {
        return audioDefault.parent_path() / "custom_pads";
    }
    return fs::current_path() / "custom_pads";
}

fs::path PadPackService::getPadPacksRoot() {
    std::lock_guard<std::mutex> lock(padRootMutex());
    if (!padRootOverride().empty()) {
        return padRootOverride();
    }
    return getDefaultPadPacksRoot();
}

void PadPackService::setPadPacksRootOverride(const fs::path& customRoot) {
    std::lock_guard<std::mutex> lock(padRootMutex());
    padRootOverride() = customRoot;
}

bool PadPackService::isSupportedPadAudioExtension(const std::string& extension) {
    const std::string ext = toLowerAscii(extension);
    return ext == ".wav" || ext == ".flac" || ext == ".mp3" || ext == ".m4a" || ext == ".aif" || ext == ".aiff";
}

std::optional<int> PadPackService::detectPitchClassFromFilename(const std::string& filenameOrStem) {
    fs::path p(filenameOrStem);
    std::string stem = filenameOrStem;
    if (isSupportedPadAudioExtension(p.extension().string())) {
        stem = p.stem().string();
    }

    // Tokenize on common filename delimiters
    std::vector<std::string> tokens;
    std::string cur;
    for (char ch : stem) {
        const bool isSep = (ch == ' ' || ch == '_' || ch == '-' || ch == '.' ||
                            ch == '(' || ch == ')' || ch == '[' || ch == ']' ||
                            ch == ',' || ch == '/' || ch == '\\');
        if (isSep) {
            if (!cur.empty()) {
                tokens.push_back(cur);
                cur.clear();
            }
        } else {
            cur.push_back(ch);
        }
    }
    if (!cur.empty()) tokens.push_back(cur);
    if (tokens.empty()) return std::nullopt;

    // Combine two-token accidental forms like ["F", "sharp"] or ["B", "flat"]
    std::vector<std::string> merged;
    merged.reserve(tokens.size());
    for (size_t i = 0; i < tokens.size(); ++i) {
        if (i + 1 < tokens.size() && tokens[i].size() == 1) {
            const std::string nextLow = toLowerAscii(tokens[i + 1]);
            if (nextLow == "sharp" || nextLow == "flat") {
                merged.push_back(tokens[i] + nextLow);
                ++i;
                continue;
            }
        }
        merged.push_back(tokens[i]);
    }

    const bool soleToken = (merged.size() == 1);
    std::optional<int> lastMatch;
    for (const auto& tok : merged) {
        if (auto pc = parseStandaloneKeyToken(tok, soleToken); pc.has_value()) {
            lastMatch = pc;
        }
    }
    return lastMatch;
}

std::vector<CustomPadPack> PadPackService::listCustomPadPacks() {
    std::vector<CustomPadPack> packs;
    const fs::path root = getPadPacksRoot();
    std::error_code ec;
    if (!fs::exists(root, ec) || !fs::is_directory(root, ec)) {
        return packs;
    }

    for (const auto& entry : fs::directory_iterator(root, ec)) {
        if (!entry.is_directory()) continue;
        const std::string dirName = entry.path().filename().string();
        if (dirName.empty() || dirName[0] == '.') continue;
        if (auto pack = loadPackFromDirectory(entry.path()); pack.has_value()) {
            packs.push_back(std::move(*pack));
        }
    }

    std::sort(packs.begin(), packs.end(), [](const CustomPadPack& a, const CustomPadPack& b) {
        return toLowerAscii(a.name) < toLowerAscii(b.name);
    });
    return packs;
}

std::optional<CustomPadPack> PadPackService::findCustomPadPack(const std::string& packId) {
    if (packId.empty() || packId.find('/') != std::string::npos ||
        packId.find('\\') != std::string::npos || packId.find("..") != std::string::npos) {
        return std::nullopt;
    }
    return loadPackFromDirectory(getPadPacksRoot() / packId);
}

std::optional<CustomPadPack> PadPackService::importSinglePadFile(const fs::path& sourceFile,
                                                                 const std::string& packName,
                                                                 int basePitchClass,
                                                                 std::string* errorOut) {
    if (!isValidAudioFileReadable(sourceFile, errorOut)) {
        return std::nullopt;
    }

    int normPc = basePitchClass % 12;
    if (normPc < 0) normPc += 12;

    std::string displayName = packName;
    if (displayName.empty()) {
        displayName = sourceFile.stem().string();
        std::replace(displayName.begin(), displayName.end(), '_', ' ');
    }
    if (displayName.empty()) displayName = "Custom Pad";

    const fs::path packDir = createUniquePackDir(getPadPacksRoot(), displayName);
    const std::string destFileName = sourceFile.filename().string();
    const fs::path destFile = packDir / destFileName;

    std::error_code ec;
    fs::copy_file(sourceFile, destFile, fs::copy_options::overwrite_existing, ec);
    if (ec) {
        fs::remove_all(packDir, ec);
        if (errorOut) *errorOut = "Could not copy pad audio file: " + ec.message();
        return std::nullopt;
    }

    std::array<std::string, 12> relKeys{};
    relKeys[static_cast<size_t>(normPc)] = destFileName;
    if (!writePackManifest(packDir, displayName, relKeys)) {
        fs::remove_all(packDir, ec);
        if (errorOut) *errorOut = "Could not save pad pack manifest.";
        return std::nullopt;
    }

    return loadPackFromDirectory(packDir);
}

std::optional<CustomPadPack> PadPackService::importPadFolder(const fs::path& sourceFolder,
                                                             const std::string& packNameOverride,
                                                             std::string* errorOut) {
    std::error_code ec;
    if (!fs::exists(sourceFolder, ec) || !fs::is_directory(sourceFolder, ec)) {
        if (errorOut) *errorOut = "Selected pad folder does not exist.";
        return std::nullopt;
    }

    std::vector<fs::path> candidates;
    for (const auto& entry : fs::directory_iterator(sourceFolder, ec)) {
        if (!entry.is_regular_file()) continue;
        const std::string fname = entry.path().filename().string();
        if (fname.empty() || fname[0] == '.') continue;
        if (isSupportedPadAudioExtension(entry.path().extension().string())) {
            candidates.push_back(entry.path());
        }
    }
    std::sort(candidates.begin(), candidates.end());

    if (candidates.empty()) {
        if (errorOut) *errorOut = "No supported audio files (WAV, FLAC, MP3, M4A, AIFF) were found in that folder.";
        return std::nullopt;
    }

    std::array<fs::path, 12> detectedFiles{};
    int detectedCount = 0;
    for (const auto& f : candidates) {
        std::string readErr;
        if (!isValidAudioFileReadable(f, &readErr)) continue;
        if (auto pc = detectPitchClassFromFilename(f.filename().string()); pc.has_value()) {
            if (detectedFiles[static_cast<size_t>(*pc)].empty()) {
                detectedFiles[static_cast<size_t>(*pc)] = f;
                ++detectedCount;
            }
        }
    }

    if (detectedCount == 0 && candidates.size() == 1) {
        std::string readErr;
        if (!isValidAudioFileReadable(candidates.front(), &readErr)) {
            if (errorOut) *errorOut = readErr;
            return std::nullopt;
        }
        detectedFiles[0] = candidates.front();
        detectedCount = 1;
    }

    if (detectedCount == 0) {
        if (errorOut) {
            *errorOut = "Could not detect musical keys from filenames in that folder. "
                        "Name files with keys like \"C.wav\", \"Warm Pad - Eb.mp3\", or use \"Import Single Audio File\".";
        }
        return std::nullopt;
    }

    std::string displayName = packNameOverride.empty() ? sourceFolder.filename().string() : packNameOverride;
    std::replace(displayName.begin(), displayName.end(), '_', ' ');
    if (displayName.empty()) displayName = "Custom Pad Pack";

    const fs::path packDir = createUniquePackDir(getPadPacksRoot(), displayName);
    std::array<std::string, 12> relKeys{};
    for (int pc = 0; pc < 12; ++pc) {
        const auto& src = detectedFiles[static_cast<size_t>(pc)];
        if (src.empty()) continue;
        const std::string fname = src.filename().string();
        fs::copy_file(src, packDir / fname, fs::copy_options::overwrite_existing, ec);
        if (ec) {
            fs::remove_all(packDir, ec);
            if (errorOut) *errorOut = "Could not copy pad file \"" + fname + "\": " + ec.message();
            return std::nullopt;
        }
        relKeys[static_cast<size_t>(pc)] = fname;
    }

    if (!writePackManifest(packDir, displayName, relKeys)) {
        fs::remove_all(packDir, ec);
        if (errorOut) *errorOut = "Could not save pad pack manifest.";
        return std::nullopt;
    }

    return loadPackFromDirectory(packDir);
}

bool PadPackService::deleteCustomPadPack(const std::string& packId, std::string* errorOut) {
    if (packId.empty() || packId.find('/') != std::string::npos ||
        packId.find('\\') != std::string::npos || packId.find("..") != std::string::npos) {
        if (errorOut) *errorOut = "Invalid pad pack ID.";
        return false;
    }
    const fs::path target = getPadPacksRoot() / packId;
    std::error_code ec;
    if (!fs::exists(target, ec)) {
        return true;
    }
    fs::remove_all(target, ec);
    if (ec) {
        if (errorOut) *errorOut = "Could not delete pad pack: " + ec.message();
        return false;
    }
    return true;
}

} // namespace tracks
