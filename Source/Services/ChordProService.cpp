#include "ChordProService.h"
#include "AudioAttachmentService.h"
#include "../Database/DatabaseService.h"
#include "../Models/ChordProParser.h"
#include <algorithm>
#include <cctype>
#include <fstream>
#include <mutex>
#include <sstream>
#include <vector>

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

namespace {

bool pathsReferToSameDirectory(const fs::path& a, const fs::path& b) {
    std::error_code ec;
    if (fs::exists(a, ec) && fs::exists(b, ec)) {
        std::error_code eqEc;
        if (fs::equivalent(a, b, eqEc) && !eqEc) {
            return true;
        }
    }
    return a.lexically_normal() == b.lexically_normal();
}

bool copySingleChordFileVerified(const fs::path& src, const fs::path& dst, std::string* errorOut) {
    std::error_code ec;
    if (!fs::exists(src, ec) || !fs::is_regular_file(src, ec)) {
        if (errorOut) *errorOut = "Source chord sheet file not found.";
        return false;
    }
    if (fs::exists(dst, ec)) {
        std::error_code eqEc;
        if (fs::equivalent(src, dst, eqEc) && !eqEc) {
            return true;
        }
    }
    if (dst.has_parent_path()) {
        fs::create_directories(dst.parent_path(), ec);
        if (ec) {
            if (errorOut) *errorOut = "Could not create destination folder: " + ec.message();
            return false;
        }
    }
    const uint64_t expectedBytes = fs::file_size(src, ec);
    if (ec) {
        if (errorOut) *errorOut = "Could not stat source file: " + ec.message();
        return false;
    }
    fs::path tmpDst = dst;
    tmpDst += ".tmp_copy";
    fs::copy_file(src, tmpDst, fs::copy_options::overwrite_existing, ec);
    if (ec) {
        fs::remove(tmpDst, ec);
        if (errorOut) *errorOut = "Copy failed: " + ec.message();
        return false;
    }
    const uint64_t copiedBytes = fs::file_size(tmpDst, ec);
    if (ec || copiedBytes != expectedBytes) {
        fs::remove(tmpDst, ec);
        if (errorOut) *errorOut = "Copied file size verification failed.";
        return false;
    }
    fs::rename(tmpDst, dst, ec);
    if (ec) {
        ec.clear();
        fs::copy_file(tmpDst, dst, fs::copy_options::overwrite_existing, ec);
        fs::remove(tmpDst, ec);
        if (ec) {
            if (errorOut) *errorOut = "Could not finalize destination file: " + ec.message();
            return false;
        }
    }
    return true;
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

bool ChordProService::isUsingCustomChordSheetsRoot() {
    std::lock_guard<std::mutex> lock(chordRootMutex());
    if (chordRootOverride().empty()) {
        return false;
    }
    return !pathsReferToSameDirectory(chordRootOverride(), getDefaultChordSheetsRoot());
}

void ChordProService::setChordSheetsRootOverride(const fs::path& customRoot) {
    std::lock_guard<std::mutex> lock(chordRootMutex());
    if (customRoot.empty() || pathsReferToSameDirectory(customRoot, getDefaultChordSheetsRoot())) {
        chordRootOverride().clear();
    } else {
        chordRootOverride() = customRoot.lexically_normal();
    }
}

bool ChordProService::isChordSheetsStorageAvailable() {
    return AudioAttachmentService::isPathAvailable(getChordSheetsRoot());
}

ChordSheetStorageStats ChordProService::computeStorageStats() {
    ChordSheetStorageStats stats;
    const fs::path root = getChordSheetsRoot();
    stats.available = AudioAttachmentService::isPathAvailable(root);
    if (!stats.available) {
        return stats;
    }

    std::error_code ec;
    if (!fs::exists(root, ec) || !fs::is_directory(root, ec)) {
        return stats;
    }

    for (const auto& entry : fs::recursive_directory_iterator(root, ec)) {
        if (ec) {
            ec.clear();
            continue;
        }
        if (!entry.is_regular_file(ec)) continue;
        const std::string ext = entry.path().extension().string();
        if (!isSupportedChordSheetExtension(ext)) continue;

        const uint64_t sz = entry.file_size(ec);
        if (ec) {
            ec.clear();
            continue;
        }
        stats.totalFiles++;
        stats.totalBytes += sz;
    }

    return stats;
}

StorageMigrationResult ChordProService::migrateChordSheetsStorage(
    DatabaseService& db,
    const fs::path& newRootRaw,
    StorageMigrationMode mode,
    AudioAttachmentService::ProgressCallback onProgress) {
    StorageMigrationResult result;
    const fs::path oldRoot = getChordSheetsRoot();
    const fs::path defaultRoot = getDefaultChordSheetsRoot();
    const fs::path newRoot = newRootRaw.empty() ? defaultRoot : newRootRaw.lexically_normal();

    if (!AudioAttachmentService::isPathAvailable(newRoot)) {
        result.message = "Selected chord sheets folder is not accessible.";
        return result;
    }

    std::error_code ec;
    fs::create_directories(newRoot, ec);
    if (ec) {
        result.message = "Could not create chord sheets folder: " + ec.message();
        return result;
    }

    const bool sameDir = pathsReferToSameDirectory(oldRoot, newRoot);
    if (!sameDir && (mode == StorageMigrationMode::MoveFiles || mode == StorageMigrationMode::CopyFiles)) {
        if (fs::exists(oldRoot, ec) && fs::is_directory(oldRoot, ec)) {
            std::vector<fs::path> filesToTransfer;
            for (const auto& entry : fs::recursive_directory_iterator(oldRoot, ec)) {
                if (ec) {
                    ec.clear();
                    continue;
                }
                if (entry.is_regular_file(ec) &&
                    isSupportedChordSheetExtension(entry.path().extension().string())) {
                    filesToTransfer.push_back(entry.path());
                }
            }

            const int total = static_cast<int>(filesToTransfer.size());
            for (int i = 0; i < total; ++i) {
                const auto& src = filesToTransfer[static_cast<size_t>(i)];
                fs::path rel = fs::relative(src, oldRoot, ec);
                if (ec || rel.empty()) {
                    result.message = "Failed to compute relative path for " + src.filename().string();
                    return result;
                }
                fs::path dst = newRoot / rel;
                if (onProgress && (i % 5 == 0 || i + 1 == total)) {
                    onProgress((mode == StorageMigrationMode::MoveFiles ? "Moving chord sheets (" : "Copying chord sheets (") +
                               std::to_string(i + 1) + "/" + std::to_string(total) + "): " +
                               src.filename().string() + "...");
                }

                std::string err;
                if (!copySingleChordFileVerified(src, dst, &err)) {
                    result.message = "Failed transferring " + src.filename().string() + ": " + err;
                    return result;
                }
                result.filesTransferred++;
            }

            if (mode == StorageMigrationMode::MoveFiles) {
                if (onProgress) onProgress("Cleaning up previous chord sheets folder...");
                for (const auto& src : filesToTransfer) {
                    fs::remove(src, ec);
                }
                std::vector<fs::path> dirs;
                for (const auto& entry : fs::recursive_directory_iterator(oldRoot, ec)) {
                    if (entry.is_directory(ec)) {
                        dirs.push_back(entry.path());
                    }
                }
                std::sort(dirs.begin(), dirs.end(), [](const fs::path& a, const fs::path& b) {
                    return a.generic_string().size() > b.generic_string().size();
                });
                for (const auto& d : dirs) {
                    if (fs::is_empty(d, ec) && !ec) {
                        fs::remove(d, ec);
                    }
                }
            }
        }
    }

    if (onProgress) onProgress("Updating library chord sheet references...");

    setChordSheetsRootOverride(newRoot);
    const std::string settingVal = isUsingCustomChordSheetsRoot() ? getChordSheetsRoot().string() : "";
    db.setAppSetting(kChordSheetsStorageRootSettingKey, settingVal);

    // Normalize any legacy absolute chord sheet paths under old/new/default roots to portable relative paths
    const std::vector<fs::path> roots = { oldRoot.lexically_normal(), newRoot.lexically_normal(), defaultRoot.lexically_normal() };
    auto normalizePathStr = [&](const std::string& stored) -> std::optional<std::string> {
        if (stored.empty()) return std::nullopt;
        fs::path p(stored);
        if (p.is_relative()) return std::nullopt;
        fs::path norm = p.lexically_normal();
        for (const auto& r : roots) {
            std::error_code relEc;
            fs::path rel = fs::relative(norm, r, relEc);
            if (!relEc && !rel.empty()) {
                const std::string relStr = rel.generic_string();
                if (relStr.rfind("..", 0) != 0) {
                    return relStr;
                }
            }
        }
        return std::nullopt;
    };

    for (const auto& song : db.listSongs()) {
        if (!song.id.has_value()) continue;
        for (const auto& cs : song.chordSheets) {
            if (!cs.id.has_value()) continue;
            if (auto rel = normalizePathStr(cs.filePath); rel.has_value()) {
                db.updateSongChordSheet(*song.id, *cs.id, cs.name, *rel, cs.version);
                result.pathsNormalized++;
            }
        }
        if (auto relPrimary = normalizePathStr(song.chordSheetPath); relPrimary.has_value()) {
            db.updateSongChordSheetPath(*song.id, *relPrimary);
            result.pathsNormalized++;
        }
    }

    result.success = true;
    std::ostringstream oss;
    if (sameDir) {
        oss << "Chord sheets folder confirmed.";
    } else if (mode == StorageMigrationMode::MoveFiles) {
        oss << "Moved " << result.filesTransferred
            << (result.filesTransferred == 1 ? " chord sheet" : " chord sheets")
            << " to new folder.";
    } else if (mode == StorageMigrationMode::CopyFiles) {
        oss << "Copied " << result.filesTransferred
            << (result.filesTransferred == 1 ? " chord sheet" : " chord sheets")
            << " to new folder.";
    } else {
        oss << "Switched chord sheets folder (existing files left in place).";
    }
    result.message = oss.str();
    return result;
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

std::string ChordProService::deriveChordSheetName(const std::string& storedPath) {
    if (storedPath.empty()) return "Main Chart";
    std::string stem = fs::path(storedPath).stem().string();
    for (char& ch : stem) {
        if (ch == '_') ch = ' ';
    }
    // Trim leading/trailing spaces
    while (!stem.empty() && stem.front() == ' ') stem.erase(stem.begin());
    while (!stem.empty() && stem.back() == ' ') stem.pop_back();
    return stem.empty() ? "Main Chart" : stem;
}

std::string ChordProService::buildChordSheetFileName(const std::string& chartTitle,
                                                     const std::string& version) {
    std::string cleanTitle = AudioAttachmentService::sanitizeSongTitleForPath(chartTitle);
    if (cleanTitle.empty()) {
        cleanTitle = "chart";
    }
    const std::string trimmedVer = ChordProParser::trim(version);
    if (trimmedVer.empty()) {
        return cleanTitle + ".txt";
    }
    std::string cleanVer = AudioAttachmentService::sanitizeSongTitleForPath(trimmedVer);
    if (cleanVer.empty()) {
        return cleanTitle + ".txt";
    }
    return cleanTitle + "_" + cleanVer + ".txt";
}

namespace {

std::string chooseAvailableFlatFileName(const fs::path& rootDir,
                                        const std::string& desiredFileName,
                                        const fs::path* sameSourcePath = nullptr) {
    std::error_code ec;
    const fs::path desiredPath = rootDir / desiredFileName;
    if (!fs::exists(desiredPath, ec)) {
        return desiredFileName;
    }
    if (sameSourcePath != nullptr && !sameSourcePath->empty()) {
        std::error_code eqEc;
        if (fs::exists(*sameSourcePath, ec) && fs::equivalent(*sameSourcePath, desiredPath, eqEc)) {
            return desiredFileName;
        }
    }
    const std::string stem = fs::path(desiredFileName).stem().string();
    int suffix = 2;
    while (true) {
        std::string candidate = stem + "_" + std::to_string(suffix++) + ".txt";
        if (!fs::exists(rootDir / candidate, ec)) {
            return candidate;
        }
    }
}

} // namespace

std::optional<std::string> ChordProService::importChordSheetForSong(int64_t songId,
                                                                    const std::string& chartTitle,
                                                                    const fs::path& sourceFile,
                                                                    std::string* errorOut,
                                                                    const std::string& version) {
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
        return fail("Unsupported file format. Please choose a .cho, .chordpro, .chopro, .crd, .pro, or .txt file.");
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
    fs::create_directories(rootDir, ec);
    if (ec) {
        return fail("Could not create chord sheet storage directory: " + ec.message());
    }

    const std::string effectiveTitle = !ChordProParser::trim(chartTitle).empty()
        ? chartTitle
        : sourceFile.stem().string();
    const std::string desiredFileName = buildChordSheetFileName(effectiveTitle, version);
    const std::string destFileName = chooseAvailableFlatFileName(rootDir, desiredFileName);
    const fs::path destPath = rootDir / destFileName;
    const fs::path tmpPath = rootDir / (destFileName + ".tmp");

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
        ec.clear();
        fs::copy_file(tmpPath, destPath, fs::copy_options::overwrite_existing, ec);
        fs::remove(tmpPath, ec);
        if (ec) {
            return fail("Could not finalize chord sheet file: " + ec.message());
        }
    }

    return destFileName;
}

std::optional<std::string> ChordProService::saveChordSheetTextForSong(int64_t songId,
                                                                      const std::string& chartTitle,
                                                                      const std::string& rawText,
                                                                      const std::string& existingStoredPath,
                                                                      std::string* errorOut,
                                                                      const std::string& version) {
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
    fs::create_directories(rootDir, ec);
    if (ec) {
        return fail("Could not create chord sheet storage directory: " + ec.message());
    }

    // Always store flat in chord_sheets/ with .txt extension.
    // If editing an existing file, target its canonical flat .txt name (or keep existing flat .txt name).
    std::string destFileName;
    fs::path oldResolvedPath;
    if (!existingStoredPath.empty()) {
        oldResolvedPath = fs::path(resolveChordSheetPath(existingStoredPath));
        const std::string existingGeneric = fs::path(existingStoredPath).generic_string();
        const bool isAlreadyFlatTxt = (existingGeneric.find('/') == std::string::npos) &&
                                      (toLowerCopy(fs::path(existingGeneric).extension().string()) == ".txt");
        if (isAlreadyFlatTxt) {
            destFileName = existingGeneric;
        } else {
            const std::string desired = buildChordSheetFileName(chartTitle, version);
            destFileName = chooseAvailableFlatFileName(rootDir, desired, &oldResolvedPath);
        }
    } else {
        const std::string desired = buildChordSheetFileName(chartTitle, version);
        destFileName = chooseAvailableFlatFileName(rootDir, desired);
    }

    const fs::path destPath = rootDir / destFileName;
    const fs::path tmpPath = rootDir / (destFileName + ".tmp");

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

    fs::rename(tmpPath, destPath, ec);
    if (ec) {
        ec.clear();
        fs::copy_file(tmpPath, destPath, fs::copy_options::overwrite_existing, ec);
        fs::remove(tmpPath, ec);
        if (ec) {
            return fail("Could not finalize chord sheet file: " + ec.message());
        }
    }

    // If we migrated an edited file out of a legacy subfolder or non-.txt extension, remove the old copy
    if (!oldResolvedPath.empty() && fs::exists(oldResolvedPath, ec)) {
        std::error_code eqEc;
        if (!fs::equivalent(oldResolvedPath, destPath, eqEc)) {
            removeChordSheetFile(existingStoredPath);
        }
    }

    return destFileName;
}

std::optional<std::string> ChordProService::renameChordSheetFile(const std::string& currentStoredPath,
                                                                 const std::string& newChartTitle,
                                                                 const std::string& newVersion,
                                                                 std::string* errorOut) {
    auto fail = [&](const std::string& msg) -> std::optional<std::string> {
        if (errorOut) *errorOut = msg;
        return std::nullopt;
    };

    if (currentStoredPath.empty()) {
        return fail("No chord sheet file to rename.");
    }

    std::error_code ec;
    const fs::path rootDir = getChordSheetsRoot();
    fs::create_directories(rootDir, ec);
    if (ec) {
        return fail("Could not access chord sheet storage directory: " + ec.message());
    }

    const fs::path srcPath(resolveChordSheetPath(currentStoredPath));
    if (!fs::exists(srcPath, ec) || !fs::is_regular_file(srcPath, ec)) {
        return fail("Chord sheet file could not be found on disk.");
    }

    const std::string desiredFileName = buildChordSheetFileName(newChartTitle, newVersion);
    const std::string targetFileName = chooseAvailableFlatFileName(rootDir, desiredFileName, &srcPath);
    const fs::path dstPath = rootDir / targetFileName;

    // Exact match already in flat root with exact casing?
    const std::string currentGeneric = fs::path(currentStoredPath).generic_string();
    if (currentGeneric == targetFileName) {
        std::error_code eqEc;
        if (fs::exists(dstPath, ec) && fs::equivalent(srcPath, dstPath, eqEc) &&
            srcPath.filename().string() == targetFileName) {
            return targetFileName;
        }
    }

    const fs::path srcParent = srcPath.parent_path();

    // Handle case-only rename on case-insensitive APFS/HFS+ cleanly via intermediate temp name
    std::error_code eqEc;
    const bool sameUnderlyingFile = fs::exists(dstPath, ec) && fs::equivalent(srcPath, dstPath, eqEc);
    if (sameUnderlyingFile) {
        const fs::path tempRename = rootDir / (targetFileName + ".renaming.tmp");
        fs::rename(srcPath, tempRename, ec);
        if (!ec) {
            fs::rename(tempRename, dstPath, ec);
        }
        if (ec) {
            fs::rename(tempRename, srcPath, ec);
            return fail("Could not rename chord sheet file: " + ec.message());
        }
        return targetFileName;
    }

    fs::rename(srcPath, dstPath, ec);
    if (ec) {
        ec.clear();
        fs::copy_file(srcPath, dstPath, fs::copy_options::overwrite_existing, ec);
        if (ec) {
            return fail("Could not rename chord sheet file: " + ec.message());
        }
        fs::remove(srcPath, ec);
    }

    // Clean up now-empty legacy subfolder (never delete rootDir itself)
    if (!srcParent.empty() && fs::exists(srcParent, ec) && fs::is_directory(srcParent, ec)) {
        std::error_code rootEqEc;
        if (!fs::equivalent(srcParent, rootDir, rootEqEc) && fs::is_empty(srcParent, ec)) {
            fs::remove(srcParent, ec);
        }
    }

    return targetFileName;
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

void ChordProService::removeChordSheetFile(const std::string& storedPath) {
    if (storedPath.empty()) return;
    std::error_code ec;
    const fs::path resolved(resolveChordSheetPath(storedPath));
    if (fs::exists(resolved, ec) && fs::is_regular_file(resolved, ec)) {
        fs::remove(resolved, ec);
    }
    const fs::path parent = resolved.parent_path();
    const fs::path rootDir = getChordSheetsRoot();
    std::error_code eqEc;
    if (!parent.empty() && fs::exists(parent, ec) && fs::is_directory(parent, ec) &&
        !fs::equivalent(parent, rootDir, eqEc)) {
        if (fs::is_empty(parent, ec)) {
            fs::remove(parent, ec);
        }
    }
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

bool ChordProService::updateChordSheetTempo(const std::string& storedPath,
                                            int tempoBpm,
                                            std::string* errorOut) {
    if (storedPath.empty() || tempoBpm <= 0) {
        return false;
    }

    const std::string resolved = resolveChordSheetPath(storedPath);
    std::error_code ec;
    if (!fs::exists(resolved, ec) || !fs::is_regular_file(resolved, ec)) {
        if (errorOut) *errorOut = "Chord sheet file could not be found in app storage.";
        return false;
    }

    std::string original;
    {
        std::ifstream in(resolved, std::ios::binary);
        if (!in) {
            if (errorOut) *errorOut = "Could not read chord sheet file.";
            return false;
        }
        std::ostringstream oss;
        oss << in.rdbuf();
        original = oss.str();
    }

    const std::string updated = ChordProParser::upsertTempoDirective(original, tempoBpm);
    if (updated == original) {
        return true;
    }

    const fs::path destPath(resolved);
    const fs::path tmpPath = destPath.string() + ".tmp";
    {
        std::ofstream out(tmpPath, std::ios::binary | std::ios::trunc);
        if (!out) {
            if (errorOut) *errorOut = "Could not open temporary chord sheet file for writing.";
            return false;
        }
        out.write(updated.data(), static_cast<std::streamsize>(updated.size()));
        out.flush();
        if (!out.good()) {
            out.close();
            fs::remove(tmpPath, ec);
            if (errorOut) *errorOut = "Failed to write updated chord sheet tempo.";
            return false;
        }
    }

    fs::rename(tmpPath, destPath, ec);
    if (ec) {
        ec.clear();
        fs::copy_file(tmpPath, destPath, fs::copy_options::overwrite_existing, ec);
        fs::remove(tmpPath, ec);
        if (ec) {
            if (errorOut) *errorOut = "Could not finalize updated chord sheet file.";
            return false;
        }
    }
    return true;
}

} // namespace tracks
