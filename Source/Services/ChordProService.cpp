#include "ChordProService.h"
#include "AudioAttachmentService.h"
#include "../Models/ChordProParser.h"
#include <algorithm>
#include <cctype>
#include <fstream>
#include <mutex>
#include <sstream>

namespace fs = std::filesystem;

namespace tracks {

namespace {

std::mutex& chordRootMutex() {
    static std::mutex m;
    return m;
}

fs::path& chordRootOverride() {
    static fs::path overridePath;
    return overridePath;
}

std::string toLowerCopy(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

bool matchesSongDirName(const std::string& dirName, int64_t songId) {
    const std::string idStr = std::to_string(songId);
    if (dirName == idStr) return true;
    const std::string prefix = idStr + "_";
    return dirName.rfind(prefix, 0) == 0;
}

} // namespace

fs::path ChordProService::getDefaultChordSheetsRoot() {
    return AudioAttachmentService::getProjectRoot() / "chord_sheets";
}

fs::path ChordProService::getChordSheetsRoot() {
    std::lock_guard<std::mutex> lock(chordRootMutex());
    if (!chordRootOverride().empty()) {
        return chordRootOverride();
    }
    return getDefaultChordSheetsRoot();
}

void ChordProService::setChordSheetsRootOverride(const fs::path& customRoot) {
    std::lock_guard<std::mutex> lock(chordRootMutex());
    chordRootOverride() = customRoot;
}

bool ChordProService::isSupportedChordSheetExtension(const std::string& extension) {
    std::string ext = toLowerCopy(extension);
    if (!ext.empty() && ext.front() != '.') {
        ext.insert(ext.begin(), '.');
    }
    return ext == ".cho" || ext == ".chordpro" || ext == ".chopro" || ext == ".crd" || ext == ".pro" || ext == ".txt";
}

fs::path ChordProService::getSongChordSheetDir(int64_t songId, const std::string& songTitle) {
    std::string folderName = std::to_string(songId);
    std::string sanitized = AudioAttachmentService::sanitizeSongTitleForPath(songTitle);
    if (!sanitized.empty() && sanitized != "song") {
        folderName += "_" + sanitized;
    } else if (!songTitle.empty()) {
        folderName += "_" + sanitized;
    }
    return getChordSheetsRoot() / folderName;
}

std::string ChordProService::resolveChordSheetPath(const std::string& storedPath) {
    if (storedPath.empty()) return {};

    fs::path p(storedPath);
    if (p.is_relative()) {
        return (getChordSheetsRoot() / p).lexically_normal().string();
    }

    std::error_code ec;
    if (fs::exists(p, ec)) {
        return p.string();
    }

    // Fallback for portable migration if an absolute path contained "/chord_sheets/"
    std::string generic = p.generic_string();
    const std::string marker = "/chord_sheets/";
    size_t pos = generic.rfind(marker);
    if (pos != std::string::npos) {
        std::string rel = generic.substr(pos + marker.size());
        if (!rel.empty()) {
            return (getChordSheetsRoot() / fs::path(rel)).lexically_normal().string();
        }
    }

    return storedPath;
}

std::string ChordProService::getDisplayFileName(const std::string& storedPath) {
    if (storedPath.empty()) return {};
    return fs::path(storedPath).filename().string();
}

std::optional<std::string> ChordProService::importChordSheetForSong(int64_t songId,
                                                                    const std::string& songTitle,
                                                                    const fs::path& sourceFile,
                                                                    std::string* errorOut) {
    auto fail = [&](const std::string& msg) -> std::optional<std::string> {
        if (errorOut) *errorOut = msg;
        return std::nullopt;
    };

    if (songId <= 0) {
        return fail("Song must be saved before attaching a chord sheet.");
    }

    std::error_code ec;
    if (sourceFile.empty() || !fs::exists(sourceFile, ec) || !fs::is_regular_file(sourceFile, ec)) {
        return fail("Selected chord sheet file does not exist.");
    }

    const std::string ext = toLowerCopy(sourceFile.extension().string());
    if (!isSupportedChordSheetExtension(ext)) {
        return fail("Unsupported file format. Please choose a .cho, .chordpro, .chopro, .crd, or .txt file.");
    }

    const uint64_t fileSize = fs::file_size(sourceFile, ec);
    if (ec) {
        return fail("Could not inspect chord sheet file size.");
    }
    if (fileSize == 0) {
        return fail("Selected chord sheet file is empty.");
    }
    if (fileSize > kMaxChordSheetBytes) {
        return fail("Chord sheet file is too large (maximum supported size is 2 MB).");
    }

    // Read file contents first so we validate text readability and avoid clobbering if source == dest
    std::string content;
    {
        std::ifstream in(sourceFile, std::ios::binary);
        if (!in) {
            return fail("Could not open chord sheet file for reading.");
        }
        std::ostringstream oss;
        oss << in.rdbuf();
        content = oss.str();
    }

    if (content.empty()) {
        return fail("Selected chord sheet file is empty.");
    }
    if (content.find('\0') != std::string::npos) {
        return fail("Selected file appears to be binary rather than a text ChordPro chart.");
    }

    // Automatically convert plain-text chords-above-lyrics files to ChordPro on import
    const auto converted = ChordProParser::convertToChordProIfNeeded(content);
    content = converted.chordProText;

    const fs::path rootDir = getChordSheetsRoot();
    const fs::path targetDir = getSongChordSheetDir(songId, songTitle);

    fs::create_directories(targetDir, ec);
    if (ec) {
        return fail("Could not create chord sheet storage directory: " + ec.message());
    }

    // Clean up any stale chord_sheets/<songId>_* directories (e.g. after a song rename)
    if (fs::exists(rootDir, ec) && fs::is_directory(rootDir, ec)) {
        for (const auto& entry : fs::directory_iterator(rootDir, ec)) {
            if (!entry.is_directory()) continue;
            if (matchesSongDirName(entry.path().filename().string(), songId)) {
                std::error_code eqEc;
                if (!fs::equivalent(entry.path(), targetDir, eqEc)) {
                    fs::remove_all(entry.path(), ec);
                }
            }
        }
    }

    // Remove previous chord sheet files inside targetDir
    for (const auto& entry : fs::directory_iterator(targetDir, ec)) {
        if (entry.is_regular_file()) {
            fs::remove(entry.path(), ec);
        }
    }

    std::string stem = AudioAttachmentService::sanitizeSongTitleForPath(sourceFile.stem().string());
    if (stem.empty()) {
        stem = "chart";
    }
    const std::string destFileName = stem + ext;
    const fs::path destPath = targetDir / destFileName;
    const fs::path tmpPath = targetDir / (destFileName + ".tmp");

    {
        std::ofstream out(tmpPath, std::ios::binary | std::ios::trunc);
        if (!out) {
            return fail("Could not write chord sheet into app storage.");
        }
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
        out.flush();
        if (!out.good()) {
            fs::remove(tmpPath, ec);
            return fail("Failed while saving chord sheet into app storage.");
        }
    }

    fs::rename(tmpPath, destPath, ec);
    if (ec) {
        fs::copy_file(tmpPath, destPath, fs::copy_options::overwrite_existing, ec);
        fs::remove(tmpPath, ec);
        if (ec) {
            return fail("Could not finalize chord sheet file: " + ec.message());
        }
    }

    fs::path relPath = fs::relative(destPath, rootDir, ec);
    if (ec || relPath.empty()) {
        return (targetDir.filename() / destFileName).generic_string();
    }
    return relPath.generic_string();
}

std::optional<std::string> ChordProService::saveChordSheetTextForSong(int64_t songId,
                                                                      const std::string& songTitle,
                                                                      const std::string& rawText,
                                                                      const std::string& existingStoredPath,
                                                                      std::string* errorOut) {
    auto fail = [&](const std::string& msg) -> std::optional<std::string> {
        if (errorOut) *errorOut = msg;
        return std::nullopt;
    };

    if (songId <= 0) {
        return fail("Song must be saved before storing a chord sheet.");
    }

    bool hasVisibleContent = false;
    for (unsigned char c : rawText) {
        if (!std::isspace(c)) {
            hasVisibleContent = true;
            break;
        }
    }
    if (!hasVisibleContent) {
        return fail("Chord sheet text cannot be empty.");
    }
    if (rawText.size() > kMaxChordSheetBytes) {
        return fail("Chord sheet text is too large (maximum supported size is 2 MB).");
    }
    if (rawText.find('\0') != std::string::npos) {
        return fail("Chord sheet text contains invalid binary characters.");
    }

    std::error_code ec;
    const fs::path rootDir = getChordSheetsRoot();
    const fs::path targetDir = getSongChordSheetDir(songId, songTitle);

    fs::create_directories(targetDir, ec);
    if (ec) {
        return fail("Could not create chord sheet storage directory: " + ec.message());
    }

    // Clean up any stale chord_sheets/<songId>_* directories (e.g. after a song rename)
    if (fs::exists(rootDir, ec) && fs::is_directory(rootDir, ec)) {
        for (const auto& entry : fs::directory_iterator(rootDir, ec)) {
            if (!entry.is_directory()) continue;
            if (matchesSongDirName(entry.path().filename().string(), songId)) {
                std::error_code eqEc;
                if (!fs::equivalent(entry.path(), targetDir, eqEc)) {
                    fs::remove_all(entry.path(), ec);
                }
            }
        }
    }

    // Preserve existing filename when editing an uploaded/saved chart, else create <songTitle>.cho
    std::string destFileName;
    if (!existingStoredPath.empty()) {
        fs::path existingFile(existingStoredPath);
        std::string ext = toLowerCopy(existingFile.extension().string());
        if (!isSupportedChordSheetExtension(ext)) {
            ext = ".cho";
        }
        std::string stem = AudioAttachmentService::sanitizeSongTitleForPath(existingFile.stem().string());
        if (stem.empty()) stem = "chart";
        destFileName = stem + ext;
    } else {
        std::string stem = AudioAttachmentService::sanitizeSongTitleForPath(songTitle);
        if (stem.empty()) stem = "chart";
        destFileName = stem + ".cho";
    }

    const fs::path destPath = targetDir / destFileName;
    const fs::path tmpPath = targetDir / (destFileName + ".tmp");

    {
        std::ofstream out(tmpPath, std::ios::binary | std::ios::trunc);
        if (!out) {
            return fail("Could not write chord sheet into app storage.");
        }
        out.write(rawText.data(), static_cast<std::streamsize>(rawText.size()));
        out.flush();
        if (!out.good()) {
            fs::remove(tmpPath, ec);
            return fail("Failed while saving chord sheet into app storage.");
        }
    }

    // Remove any other stale chart files in targetDir (preserving our tmp file)
    for (const auto& entry : fs::directory_iterator(targetDir, ec)) {
        if (!entry.is_regular_file()) continue;
        std::error_code eqEc;
        if (!fs::equivalent(entry.path(), tmpPath, eqEc) &&
            !fs::equivalent(entry.path(), destPath, eqEc)) {
            fs::remove(entry.path(), ec);
        }
    }

    fs::rename(tmpPath, destPath, ec);
    if (ec) {
        fs::copy_file(tmpPath, destPath, fs::copy_options::overwrite_existing, ec);
        fs::remove(tmpPath, ec);
        if (ec) {
            return fail("Could not finalize chord sheet file: " + ec.message());
        }
    }

    fs::path relPath = fs::relative(destPath, rootDir, ec);
    if (ec || relPath.empty()) {
        return (targetDir.filename() / destFileName).generic_string();
    }
    return relPath.generic_string();
}

std::string ChordProService::buildChordProTemplate(const std::string& title,
                                                   const std::string& artist,
                                                   const std::string& key,
                                                   int tempo,
                                                   const std::string& timeSignature) {
    std::ostringstream oss;
    oss << "{title: " << (title.empty() ? "Untitled Song" : title) << "}\n";
    if (!artist.empty()) {
        oss << "{artist: " << artist << "}\n";
    }
    oss << "{key: " << (key.empty() ? "C" : key) << "}\n";
    if (tempo > 0) {
        oss << "{tempo: " << tempo << "}\n";
    }
    oss << "{time: " << (timeSignature.empty() ? "4/4" : timeSignature) << "}\n\n";
    oss << "{comment: Verse 1}\n";
    oss << "[" << (key.empty() ? "C" : key) << "]Type your lyrics here with chords in brackets\n\n";
    oss << "{soc: Chorus}\n";
    oss << "[" << (key.empty() ? "C" : key) << "]Chorus lyrics here\n";
    oss << "{eoc}\n";
    return oss.str();
}

void ChordProService::removeSongChordSheet(int64_t songId) {
    if (songId <= 0) return;
    std::error_code ec;
    const fs::path rootDir = getChordSheetsRoot();
    if (!fs::exists(rootDir, ec) || !fs::is_directory(rootDir, ec)) {
        return;
    }

    std::vector<fs::path> toRemove;
    for (const auto& entry : fs::directory_iterator(rootDir, ec)) {
        if (!entry.is_directory()) continue;
        if (matchesSongDirName(entry.path().filename().string(), songId)) {
            toRemove.push_back(entry.path());
        }
    }
    for (const auto& dir : toRemove) {
        fs::remove_all(dir, ec);
    }
}

std::optional<std::string> ChordProService::readChordSheetText(const std::string& storedPath,
                                                               std::string* errorOut) {
    if (storedPath.empty()) {
        if (errorOut) *errorOut = "No chord sheet attached.";
        return std::nullopt;
    }

    const std::string resolved = resolveChordSheetPath(storedPath);
    std::error_code ec;
    if (!fs::exists(resolved, ec) || !fs::is_regular_file(resolved, ec)) {
        if (errorOut) *errorOut = "Chord sheet file could not be found in app storage.";
        return std::nullopt;
    }

    std::ifstream in(resolved, std::ios::binary);
    if (!in) {
        if (errorOut) *errorOut = "Could not open chord sheet file.";
        return std::nullopt;
    }

    std::ostringstream oss;
    oss << in.rdbuf();
    std::string text = oss.str();

    // Strip optional UTF-8 BOM
    if (text.size() >= 3 &&
        static_cast<unsigned char>(text[0]) == 0xEF &&
        static_cast<unsigned char>(text[1]) == 0xBB &&
        static_cast<unsigned char>(text[2]) == 0xBF) {
        text.erase(0, 3);
    }

    return text;
}

} // namespace tracks
