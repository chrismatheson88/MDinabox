#include "AudioAttachmentService.h"
#include "../Database/DatabaseService.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <iomanip>
#include <mutex>
#include <set>
#include <sstream>

namespace fs = std::filesystem;

namespace tracks {

namespace {

std::mutex& storageRootMutex() {
    static std::mutex m;
    return m;
}

fs::path& customStorageRootState() {
    static fs::path p;
    return p;
}

std::string toLowerCopy(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

fs::path normalizeAbsolutePath(const fs::path& p) {
    std::error_code ec;
    fs::path absP = fs::absolute(p, ec);
    if (ec) absP = p;
    fs::path can = fs::weakly_canonical(absP, ec);
    return ec ? absP.lexically_normal() : can;
}

bool pathsReferToSameDirectory(const fs::path& a, const fs::path& b) {
    if (a.empty() || b.empty()) return false;
    std::error_code ec;
    if (fs::exists(a, ec) && fs::exists(b, ec)) {
        if (fs::equivalent(a, b, ec) && !ec) {
            return true;
        }
    }
    return normalizeAbsolutePath(a).generic_string() == normalizeAbsolutePath(b).generic_string();
}

bool isWavExtension(const fs::path& p) {
    return toLowerCopy(p.extension().string()) == ".wav";
}

bool copySingleFileVerified(const fs::path& src, const fs::path& dst, std::string* errorOut = nullptr) {
    std::error_code ec;
    if (dst.has_parent_path()) {
        fs::create_directories(dst.parent_path(), ec);
        if (ec) {
            if (errorOut) *errorOut = "Could not create directory: " + ec.message();
            return false;
        }
    }

    if (fs::exists(dst, ec) && fs::equivalent(src, dst, ec) && !ec) {
        return true;
    }

    const uint64_t expectedSize = fs::file_size(src, ec);
    if (ec) {
        if (errorOut) *errorOut = "Could not read source file size: " + ec.message();
        return false;
    }

    fs::path tmpDst = dst;
    tmpDst += ".tracks_copy_tmp";
    fs::remove(tmpDst, ec);
    ec.clear();

    fs::copy_file(src, tmpDst, fs::copy_options::overwrite_existing, ec);
    if (ec) {
        fs::remove(tmpDst, ec);
        if (errorOut) *errorOut = "Copy failed: " + ec.message();
        return false;
    }

    const uint64_t copiedSize = fs::file_size(tmpDst, ec);
    if (ec || copiedSize != expectedSize) {
        fs::remove(tmpDst, ec);
        if (errorOut) *errorOut = "Copied file size verification failed.";
        return false;
    }

    fs::remove(dst, ec);
    ec.clear();
    fs::rename(tmpDst, dst, ec);
    if (ec) {
        fs::remove(tmpDst, ec);
        if (errorOut) *errorOut = "Could not finalize destination file: " + ec.message();
        return false;
    }
    return true;
}

} // namespace

fs::path AudioAttachmentService::getProjectRoot() {
    // Navigate from app bundle or executable to repository/working root
    auto appFile = juce::File::getSpecialLocation(juce::File::currentExecutableFile);
    fs::path p(appFile.getFullPathName().toStdString());
    // In build/MDinabox_artefacts/..., walk up until we see 'CMakeLists.txt', 'audio_tracks', 'uploaded_tracks', or 'assets'
    fs::path cur = p.parent_path();
    while (!cur.empty() && cur != cur.parent_path()) {
        if (fs::exists(cur / "CMakeLists.txt") ||
            fs::exists(cur / "audio_tracks") ||
            fs::exists(cur / "uploaded_tracks") ||
            fs::exists(cur / "assets")) {
            return cur;
        }
        cur = cur.parent_path();
    }
    // Fallback to current working directory
    return fs::current_path();
}

fs::path AudioAttachmentService::getDefaultAudioStorageRoot() {
    return getProjectRoot() / "audio_tracks";
}

fs::path AudioAttachmentService::getAudioStorageRoot() {
    std::lock_guard<std::mutex> lock(storageRootMutex());
    const auto& custom = customStorageRootState();
    if (!custom.empty()) {
        return custom;
    }
    return getDefaultAudioStorageRoot();
}

bool AudioAttachmentService::isUsingCustomAudioStorageRoot() {
    std::lock_guard<std::mutex> lock(storageRootMutex());
    return !customStorageRootState().empty();
}

void AudioAttachmentService::setAudioStorageRoot(const fs::path& customRoot) {
    std::lock_guard<std::mutex> lock(storageRootMutex());
    if (customRoot.empty()) {
        customStorageRootState().clear();
        return;
    }
    const fs::path defRoot = getDefaultAudioStorageRoot();
    if (pathsReferToSameDirectory(customRoot, defRoot)) {
        customStorageRootState().clear();
        return;
    }
    customStorageRootState() = customRoot.lexically_normal();
}

bool AudioAttachmentService::isPathAvailable(const fs::path& rootPath) {
    if (rootPath.empty()) return false;
    std::error_code ec;
    if (fs::exists(rootPath, ec) && fs::is_directory(rootPath, ec)) {
        return true;
    }

    // On macOS, external disks mount under /Volumes/<VolumeName>/...
    // If the mount point itself does not exist, the external drive is disconnected.
    const std::string generic = rootPath.lexically_normal().generic_string();
    const std::string volumesPrefix = "/Volumes/";
    if (generic.rfind(volumesPrefix, 0) == 0) {
        size_t restStart = volumesPrefix.size();
        size_t slashPos = generic.find('/', restStart);
        std::string mountName = (slashPos == std::string::npos)
                                    ? generic.substr(restStart)
                                    : generic.substr(restStart, slashPos - restStart);
        if (mountName.empty()) {
            return false;
        }
        fs::path mountPoint = fs::path("/Volumes") / mountName;
        return fs::exists(mountPoint, ec) && fs::is_directory(mountPoint, ec);
    }

    // For local paths whose folder has not been created yet, check parent directory exists
    fs::path cur = rootPath.parent_path();
    while (!cur.empty() && cur != cur.parent_path()) {
        if (fs::exists(cur, ec)) {
            return fs::is_directory(cur, ec);
        }
        cur = cur.parent_path();
    }
    return false;
}

bool AudioAttachmentService::isAudioStorageAvailable() {
    return isPathAvailable(getAudioStorageRoot());
}

std::string AudioAttachmentService::resolveTrackPath(const std::string& storedPath) {
    if (storedPath.empty()) return "";

    std::string normalized = storedPath;
    for (char& ch : normalized) {
        if (ch == '\\') ch = '/';
    }

    fs::path p(normalized);
    if (p.is_relative()) {
        return (getAudioStorageRoot() / p).lexically_normal().string();
    }

    std::error_code ec;
    if (fs::exists(p, ec)) {
        return storedPath;
    }

    // Fallback for legacy absolute paths referencing ".../audio_tracks/<rel>" or ".../uploaded_tracks/<rel>"
    // after moving audio storage to another directory or drive.
    for (const std::string marker : { std::string("audio_tracks/"), std::string("uploaded_tracks/") }) {
        size_t pos = normalized.rfind(marker);
        if (pos != std::string::npos) {
            std::string rel = normalized.substr(pos + marker.size());
            if (!rel.empty()) {
                fs::path candidate = (getAudioStorageRoot() / fs::path(rel)).lexically_normal();
                if (fs::exists(candidate, ec)) {
                    return candidate.string();
                }
            }
        }
    }

    return storedPath;
}

std::string AudioAttachmentService::toStoredTrackPath(const fs::path& filePath) {
    if (filePath.empty()) return "";
    if (filePath.is_relative()) {
        return filePath.lexically_normal().generic_string();
    }

    const fs::path normFile = normalizeAbsolutePath(filePath);
    const fs::path normRoot = normalizeAbsolutePath(getAudioStorageRoot());

    std::error_code ec;
    fs::path rel = fs::relative(normFile, normRoot, ec);
    if (!ec && !rel.empty()) {
        const std::string relStr = rel.generic_string();
        if (relStr != "." && relStr.rfind("..", 0) != 0) {
            return relStr;
        }
    }

    // Fallback lexical check (handles cases where root does not yet exist on disk)
    fs::path lexRel = normFile.lexically_relative(normRoot);
    if (!lexRel.empty()) {
        const std::string lexStr = lexRel.generic_string();
        if (lexStr != "." && lexStr.rfind("..", 0) != 0) {
            return lexStr;
        }
    }

    return normFile.string();
}

bool AudioAttachmentService::isSupportedAudioExtension(const std::string& extension) {
    const std::string ext = toLowerCopy(extension);
    return ext == ".wav" || ext == ".flac" || ext == ".mp3" || ext == ".m4a";
}

std::string AudioAttachmentService::sanitizeSongTitleForPath(const std::string& songTitle) {
    std::string out;
    out.reserve(songTitle.size());
    bool lastWasUnderscore = false;

    for (unsigned char ch : songTitle) {
        if (std::isalnum(ch) || ch == '-') {
            out.push_back(static_cast<char>(ch));
            lastWasUnderscore = false;
        } else if (ch == ' ' || ch == '_' || !std::isalnum(ch)) {
            if (!out.empty() && !lastWasUnderscore) {
                out.push_back('_');
                lastWasUnderscore = true;
            }
        }
    }

    while (!out.empty() && out.back() == '_') {
        out.pop_back();
    }

    return out;
}

fs::path AudioAttachmentService::getSongStorageDir(int64_t songId, const std::string& songTitle) {
    std::string folderName = std::to_string(songId);
    std::string safeTitle = sanitizeSongTitleForPath(songTitle);
    if (!safeTitle.empty()) {
        folderName += "_" + safeTitle;
    }
    return getAudioStorageRoot() / folderName;
}

fs::path AudioAttachmentService::getSongTracksDir(int64_t songId, const std::string& songTitle) {
    return getSongStorageDir(songId, songTitle) / "tracks";
}

fs::path AudioAttachmentService::getArrangementStorageDir(int64_t songId,
                                                          const std::string& songTitle,
                                                          int64_t arrangementId,
                                                          const std::string& arrangementName) {
    std::string arrFolder = std::to_string(arrangementId);
    std::string safeName = sanitizeSongTitleForPath(arrangementName);
    if (!safeName.empty()) {
        arrFolder += "_" + safeName;
    }
    return getSongStorageDir(songId, songTitle) / arrFolder;
}

fs::path AudioAttachmentService::getArrangementTracksDir(int64_t songId,
                                                         const std::string& songTitle,
                                                         int64_t arrangementId,
                                                         const std::string& arrangementName) {
    return getArrangementStorageDir(songId, songTitle, arrangementId, arrangementName) / "tracks";
}

void AudioAttachmentService::removeSongStorage(int64_t songId) {
    auto root = getAudioStorageRoot();
    if (!fs::exists(root) || !fs::is_directory(root)) {
        return;
    }

    const std::string exactName = std::to_string(songId);
    const std::string prefix = exactName + "_";

    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(root, ec)) {
        if (!entry.is_directory()) continue;
        std::string name = entry.path().filename().string();
        if (name == exactName || name.rfind(prefix, 0) == 0) {
            fs::remove_all(entry.path(), ec);
        }
    }
}

void AudioAttachmentService::removeArrangementStorage(int64_t songId, int64_t arrangementId) {
    auto root = getAudioStorageRoot();
    if (!fs::exists(root) || !fs::is_directory(root)) {
        return;
    }

    const std::string songExact = std::to_string(songId);
    const std::string songPrefix = songExact + "_";
    const std::string arrExact = std::to_string(arrangementId);
    const std::string arrPrefix = arrExact + "_";

    std::error_code ec;
    for (const auto& songEntry : fs::directory_iterator(root, ec)) {
        if (!songEntry.is_directory()) continue;
        std::string sName = songEntry.path().filename().string();
        if (sName != songExact && sName.rfind(songPrefix, 0) != 0) continue;

        for (const auto& arrEntry : fs::directory_iterator(songEntry.path(), ec)) {
            if (!arrEntry.is_directory()) continue;
            std::string aName = arrEntry.path().filename().string();
            if (aName == arrExact || aName.rfind(arrPrefix, 0) == 0) {
                fs::remove_all(arrEntry.path(), ec);
            }
        }
    }
}

void AudioAttachmentService::cleanupStaleSongDirs(int64_t songId, const std::string& songTitle) {
    auto destSongDir = getSongStorageDir(songId, songTitle);
    auto root = getAudioStorageRoot();
    if (!fs::exists(root) || !fs::is_directory(root)) return;

    const std::string exactName = std::to_string(songId);
    const std::string prefix = exactName + "_";
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(root, ec)) {
        if (!entry.is_directory()) continue;
        std::string name = entry.path().filename().string();
        if ((name == exactName || name.rfind(prefix, 0) == 0) &&
            entry.path().filename() != destSongDir.filename()) {
            fs::remove_all(entry.path(), ec);
        }
    }
}

void AudioAttachmentService::clearSongTrackDirectory(int64_t songId, const std::string& songTitle) {
    auto dir = getSongTracksDir(songId, songTitle);
    if (fs::exists(dir)) {
        std::error_code ec;
        for (const auto& entry : fs::directory_iterator(dir, ec)) {
            if (entry.is_regular_file()) {
                if (isSupportedAudioExtension(entry.path().extension().string())) {
                    fs::remove(entry.path(), ec);
                }
            }
        }
    }
}

AudioDirectoryInspectionResult AudioAttachmentService::inspectAudioDirectory(const std::string& directoryPath) {
    AudioDirectoryInspectionResult result;
    fs::path dir(directoryPath);

    if (!fs::exists(dir) || !fs::is_directory(dir)) {
        result.error = "Select a valid directory.";
        return result;
    }

    std::vector<fs::path> audioFiles;
    for (const auto& entry : fs::directory_iterator(dir)) {
        if (entry.is_regular_file()) {
            if (isSupportedAudioExtension(entry.path().extension().string())) {
                audioFiles.push_back(entry.path());
            }
        }
    }

    if (audioFiles.empty()) {
        result.error = "No WAV, FLAC, MP3, or M4A files were found in the selected directory.";
        return result;
    }

    std::sort(audioFiles.begin(), audioFiles.end(), [](const fs::path& a, const fs::path& b) {
        return a.filename().string() < b.filename().string();
    });

    juce::AudioFormatManager formatManager;
    formatManager.registerBasicFormats();

    struct AudioDetails {
        std::string name;
        int64_t frames;
        double sampleRate;
        double duration;
    };
    std::vector<AudioDetails> details;

    for (const auto& file : audioFiles) {
        juce::File jFile(file.string());
        std::unique_ptr<juce::AudioFormatReader> reader(formatManager.createReaderFor(jFile));
        if (!reader) {
            result.mismatches.push_back(file.filename().string() + ": could not read audio file");
            continue;
        }

        int numChannels = static_cast<int>(reader->numChannels);
        int64_t lengthInSamples = reader->lengthInSamples;
        double sampleRate = reader->sampleRate;
        double duration = sampleRate > 0 ? static_cast<double>(lengthInSamples) / sampleRate : 0.0;

        details.push_back({ file.filename().string(), lengthInSamples, sampleRate, duration });

        std::string channelKind = (numChannels == 1) ? "mono" : (numChannels == 2) ? "stereo" : (std::to_string(numChannels) + "-channel");
        result.channelDetails.push_back(file.filename().string() + ": " + channelKind);

        SongTrack track;
        track.name = file.stem().string();
        track.filePath = fs::absolute(file).string();
        track.outputChannel = 1; // Default to Ch 2 (Right) until changed; Click & Guide default to Ch 1 (Left)
        track.stereoOutput = false;
        track.gain = 1.0f;
        track.muted = false;
        track.numChannels = numChannels;
        result.tracks.push_back(track);
    }

    if (result.tracks.empty()) {
        result.error = "No readable WAV, FLAC, MP3, or M4A files were found in the selected directory.";
        return result;
    }

    // Check duration consistency
    std::set<int64_t> roundedDurations;
    for (const auto& d : details) {
        roundedDurations.insert(static_cast<int64_t>(std::round(d.duration * 1000.0)));
    }

    if (roundedDurations.size() > 1) {
        std::ostringstream oss;
        oss << "Audio lengths differ:";
        for (const auto& d : details) {
            oss << "\n  - " << d.name << ": " << std::fixed << std::setprecision(3) << d.duration << "s";
        }
        result.mismatches.insert(result.mismatches.begin(), oss.str());
    }

    return result;
}

int AudioAttachmentService::getAudioChannelCount(const std::string& filePath) {
    const std::string resolved = resolveTrackPath(filePath);
    if (resolved.empty()) return 0;
    juce::File jFile(resolved);
    if (!jFile.existsAsFile()) return 0;

    juce::AudioFormatManager fm;
    fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader(fm.createReaderFor(jFile));
    return reader ? static_cast<int>(reader->numChannels) : 0;
}

bool AudioAttachmentService::transcodeWavToFlac(const fs::path& srcWav,
                                                const fs::path& dstFlac,
                                                std::string* errorOut) {
    std::error_code ec;
    if (!fs::exists(srcWav, ec) || !fs::is_regular_file(srcWav, ec)) {
        if (errorOut) *errorOut = "Source WAV file does not exist.";
        return false;
    }

    juce::AudioFormatManager fm;
    fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader(fm.createReaderFor(juce::File(srcWav.string())));
    if (!reader || reader->numChannels == 0 || reader->lengthInSamples <= 0 || reader->sampleRate <= 0.0) {
        if (errorOut) *errorOut = "Could not open source WAV for reading.";
        return false;
    }

    const int numChannels = static_cast<int>(reader->numChannels);
    const int64_t totalSamples = reader->lengthInSamples;
    const double sampleRate = reader->sampleRate;
    const int targetBits = (reader->bitsPerSample >= 24) ? 24 : 16;

    if (dstFlac.has_parent_path()) {
        fs::create_directories(dstFlac.parent_path(), ec);
        if (ec) {
            if (errorOut) *errorOut = "Could not create FLAC destination directory: " + ec.message();
            return false;
        }
    }

    fs::path tmpPath = dstFlac;
    tmpPath += ".tmp";
    fs::remove(tmpPath, ec);
    ec.clear();

    juce::FlacAudioFormat flacFormat;
    {
        auto outStream = std::make_unique<juce::FileOutputStream>(juce::File(tmpPath.string()));
        if (!outStream || !outStream->openedOk()) {
            if (errorOut) *errorOut = "Could not open temporary FLAC file for writing.";
            return false;
        }

        // Compression level 5 balances fast encoding (~20x realtime) and strong compression (~65% savings)
        std::unique_ptr<juce::AudioFormatWriter> writer(
            flacFormat.createWriterFor(outStream.get(), sampleRate, static_cast<unsigned int>(numChannels),
                                       targetBits, {}, 5));
        if (!writer) {
            fs::remove(tmpPath, ec);
            if (errorOut) *errorOut = "Could not initialize FLAC encoder.";
            return false;
        }
        // Writer now owns outStream
        outStream.release();

        constexpr int64_t kBlockSamples = 65536;
        int64_t offset = 0;
        while (offset < totalSamples) {
            const int64_t chunk = std::min<int64_t>(kBlockSamples, totalSamples - offset);
            if (!writer->writeFromAudioReader(*reader, offset, chunk)) {
                writer.reset();
                fs::remove(tmpPath, ec);
                if (errorOut) *errorOut = "Error while encoding FLAC audio stream.";
                return false;
            }
            offset += chunk;
        }
        writer->flush();
    }

    // Verify the written FLAC file before promoting it
    {
        std::unique_ptr<juce::AudioFormatReader> verifyReader(
            flacFormat.createReaderFor(new juce::FileInputStream(juce::File(tmpPath.string())), true));
        if (!verifyReader ||
            static_cast<int>(verifyReader->numChannels) != numChannels ||
            verifyReader->lengthInSamples != totalSamples) {
            fs::remove(tmpPath, ec);
            if (errorOut) *errorOut = "Encoded FLAC verification failed.";
            return false;
        }
    }

    fs::remove(dstFlac, ec);
    ec.clear();
    fs::rename(tmpPath, dstFlac, ec);
    if (ec) {
        fs::remove(tmpPath, ec);
        if (errorOut) *errorOut = "Could not finalize FLAC file: " + ec.message();
        return false;
    }

    return true;
}

std::vector<SongTrack> AudioAttachmentService::copyTracksToSongDirectory(int64_t songId,
                                                                         const std::string& songTitle,
                                                                         const std::vector<SongTrack>& tracks) {
    auto destSongDir = getSongStorageDir(songId, songTitle);
    auto destDir = destSongDir / "tracks";
    fs::create_directories(destDir);

    std::vector<SongTrack> copied;
    std::set<std::string> keptFilenames;

    for (const auto& track : tracks) {
        fs::path src(resolveTrackPath(track.filePath));
        std::error_code ec;
        if (!fs::exists(src, ec) || !fs::is_regular_file(src, ec)) {
            continue;
        }

        fs::path dest;
        if (isWavExtension(src)) {
            fs::path flacDest = destDir / (src.stem().string() + ".flac");
            if (transcodeWavToFlac(src, flacDest)) {
                dest = flacDest;
            } else {
                // Graceful fallback to WAV copy if transcoding fails
                dest = destDir / src.filename();
                bool sameFile = fs::exists(dest, ec) && fs::equivalent(src, dest, ec);
                if (!sameFile) {
                    fs::copy_file(src, dest, fs::copy_options::overwrite_existing, ec);
                }
            }
        } else {
            dest = destDir / src.filename();
            bool sameFile = fs::exists(dest, ec) && fs::equivalent(src, dest, ec);
            if (!sameFile) {
                fs::copy_file(src, dest, fs::copy_options::overwrite_existing, ec);
            }
        }

        keptFilenames.insert(dest.filename().string());

        SongTrack updated = track;
        updated.name = dest.stem().string();
        updated.filePath = toStoredTrackPath(dest);
        copied.push_back(updated);
    }

    // Remove any stale audio files in destDir that are no longer part of this song
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(destDir, ec)) {
        if (!entry.is_regular_file()) continue;
        if (isSupportedAudioExtension(entry.path().extension().string()) &&
            keptFilenames.find(entry.path().filename().string()) == keptFilenames.end()) {
            fs::remove(entry.path(), ec);
        }
    }

    // Clean up any legacy/renamed storage directories for this song ID (e.g. old "4" or "4_Old_Title")
    cleanupStaleSongDirs(songId, songTitle);

    return copied;
}

std::vector<SongTrack> AudioAttachmentService::copyTracksToArrangementDirectory(
    int64_t songId,
    const std::string& songTitle,
    int64_t arrangementId,
    const std::string& arrangementName,
    const std::vector<SongTrack>& tracks) {
    auto destSongDir = getSongStorageDir(songId, songTitle);
    auto destArrDir = getArrangementStorageDir(songId, songTitle, arrangementId, arrangementName);
    auto destDir = destArrDir / "tracks";
    fs::create_directories(destDir);

    std::vector<SongTrack> copied;
    std::set<std::string> keptFilenames;

    for (const auto& track : tracks) {
        fs::path src(resolveTrackPath(track.filePath));
        std::error_code ec;
        if (!fs::exists(src, ec) || !fs::is_regular_file(src, ec)) {
            continue;
        }

        fs::path dest;
        if (isWavExtension(src)) {
            fs::path flacDest = destDir / (src.stem().string() + ".flac");
            if (transcodeWavToFlac(src, flacDest)) {
                dest = flacDest;
            } else {
                dest = destDir / src.filename();
                bool sameFile = fs::exists(dest, ec) && fs::equivalent(src, dest, ec);
                if (!sameFile) {
                    fs::copy_file(src, dest, fs::copy_options::overwrite_existing, ec);
                }
            }
        } else {
            dest = destDir / src.filename();
            bool sameFile = fs::exists(dest, ec) && fs::equivalent(src, dest, ec);
            if (!sameFile) {
                fs::copy_file(src, dest, fs::copy_options::overwrite_existing, ec);
            }
        }

        keptFilenames.insert(dest.filename().string());

        SongTrack updated = track;
        updated.name = dest.stem().string();
        updated.filePath = toStoredTrackPath(dest);
        copied.push_back(updated);
    }

    // Remove stale audio files in destDir
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(destDir, ec)) {
        if (!entry.is_regular_file()) continue;
        if (isSupportedAudioExtension(entry.path().extension().string()) &&
            keptFilenames.find(entry.path().filename().string()) == keptFilenames.end()) {
            fs::remove(entry.path(), ec);
        }
    }

    // Clean up any renamed folders for this arrangement ID within destSongDir
    const std::string arrExact = std::to_string(arrangementId);
    const std::string arrPrefix = arrExact + "_";
    for (const auto& entry : fs::directory_iterator(destSongDir, ec)) {
        if (!entry.is_directory()) continue;
        std::string name = entry.path().filename().string();
        if ((name == arrExact || name.rfind(arrPrefix, 0) == 0) &&
            entry.path().filename() != destArrDir.filename()) {
            fs::remove_all(entry.path(), ec);
        }
    }

    return copied;
}

AudioStorageStats AudioAttachmentService::computeStorageStats() {
    AudioStorageStats stats;
    const fs::path root = getAudioStorageRoot();
    stats.available = isPathAvailable(root);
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
        const std::string ext = toLowerCopy(entry.path().extension().string());
        if (!isSupportedAudioExtension(ext)) continue;

        const uint64_t sz = entry.file_size(ec);
        if (ec) {
            ec.clear();
            continue;
        }
        stats.totalFiles++;
        stats.totalBytes += sz;
        if (ext == ".wav") {
            stats.wavFiles++;
            stats.wavBytes += sz;
        } else if (ext == ".flac") {
            stats.flacFiles++;
        } else {
            stats.otherFiles++;
        }
    }

    return stats;
}

AudioStorageStats AudioAttachmentService::computeStorageStats(DatabaseService& db) {
    AudioStorageStats stats;
    const fs::path root = getAudioStorageRoot();
    stats.available = isPathAvailable(root);
    if (!stats.available) {
        return stats;
    }

    std::set<std::string> seenPaths;
    std::error_code ec;
    for (const auto& rec : db.listAllTrackPaths()) {
        if (rec.filePath.empty()) continue;
        const fs::path resolved = fs::path(resolveTrackPath(rec.filePath)).lexically_normal();
        const std::string key = resolved.string();
        if (!seenPaths.insert(key).second) continue;

        if (!fs::exists(resolved, ec) || !fs::is_regular_file(resolved, ec)) {
            ec.clear();
            continue;
        }
        const std::string ext = toLowerCopy(resolved.extension().string());
        if (!isSupportedAudioExtension(ext)) continue;

        const uint64_t sz = fs::file_size(resolved, ec);
        if (ec) {
            ec.clear();
            continue;
        }
        stats.totalFiles++;
        stats.totalBytes += sz;
        if (ext == ".wav") {
            stats.wavFiles++;
            stats.wavBytes += sz;
        } else if (ext == ".flac") {
            stats.flacFiles++;
        } else {
            stats.otherFiles++;
        }
    }

    return stats;
}

std::string AudioAttachmentService::formatByteSize(uint64_t bytes) {
    constexpr double kKB = 1024.0;
    constexpr double kMB = 1024.0 * 1024.0;
    constexpr double kGB = 1024.0 * 1024.0 * 1024.0;

    std::ostringstream oss;
    oss << std::fixed;
    if (bytes >= static_cast<uint64_t>(kGB)) {
        oss << std::setprecision(2) << (static_cast<double>(bytes) / kGB) << " GB";
    } else if (bytes >= static_cast<uint64_t>(kMB)) {
        oss << std::setprecision(1) << (static_cast<double>(bytes) / kMB) << " MB";
    } else if (bytes >= static_cast<uint64_t>(kKB)) {
        oss << std::setprecision(0) << (static_cast<double>(bytes) / kKB) << " KB";
    } else {
        oss << bytes << " B";
    }
    return oss.str();
}

WavCompressionResult AudioAttachmentService::compressLibraryWavsToFlac(DatabaseService& db,
                                                                       ProgressCallback onProgress) {
    WavCompressionResult result;
    if (!isAudioStorageAvailable()) {
        result.message = "Audio storage folder is currently unavailable.";
        return result;
    }

    auto trackRows = db.listAllTrackPaths();
    std::vector<DatabaseService::TrackPathRecord> wavRows;
    for (const auto& rec : trackRows) {
        if (rec.filePath.empty()) continue;
        fs::path resolved(resolveTrackPath(rec.filePath));
        if (isWavExtension(resolved)) {
            wavRows.push_back(rec);
        }
    }

    if (wavRows.empty()) {
        // Still normalize any legacy absolute paths to clean relative paths
        db.normalizeTrackPathsToRelative({ getAudioStorageRoot().string(), getDefaultAudioStorageRoot().string() });
        result.success = true;
        result.message = "No WAV tracks found to compress.";
        return result;
    }

    const int total = static_cast<int>(wavRows.size());
    std::set<std::string> convertedWavPaths;

    for (int i = 0; i < total; ++i) {
        const auto& rec = wavRows[static_cast<size_t>(i)];
        const fs::path srcWav(resolveTrackPath(rec.filePath));
        if (onProgress) {
            onProgress("Compressing " + std::to_string(i + 1) + "/" + std::to_string(total) +
                       ": " + srcWav.filename().string() + "...");
        }

        std::error_code ec;
        if (!fs::exists(srcWav, ec) || !fs::is_regular_file(srcWav, ec)) {
            // Check if sibling FLAC already exists from a prior duplicate reference
            fs::path siblingFlac = srcWav;
            siblingFlac.replace_extension(".flac");
            if (fs::exists(siblingFlac, ec) && fs::is_regular_file(siblingFlac, ec)) {
                db.updateTrackFilePath(rec.id, toStoredTrackPath(siblingFlac));
                result.skippedFiles++;
            } else {
                result.failedFiles++;
            }
            continue;
        }

        const uint64_t wavSize = fs::file_size(srcWav, ec);
        if (ec) {
            result.failedFiles++;
            continue;
        }

        fs::path dstFlac = srcWav;
        dstFlac.replace_extension(".flac");

        std::string err;
        if (!transcodeWavToFlac(srcWav, dstFlac, &err)) {
            result.failedFiles++;
            continue;
        }

        const uint64_t flacSize = fs::file_size(dstFlac, ec);
        if (ec || flacSize == 0) {
            result.failedFiles++;
            continue;
        }

        db.updateTrackFilePath(rec.id, toStoredTrackPath(dstFlac));
        result.bytesBefore += wavSize;
        result.bytesAfter += flacSize;
        result.convertedFiles++;
        convertedWavPaths.insert(srcWav.string());
    }

    // Delete original WAV files only after all DB records referencing them have been updated
    for (const auto& wavStr : convertedWavPaths) {
        std::error_code ec;
        fs::remove(fs::path(wavStr), ec);
    }

    // Normalize any remaining absolute paths under storage root to relative
    db.normalizeTrackPathsToRelative({ getAudioStorageRoot().string(), getDefaultAudioStorageRoot().string() });

    result.success = (result.failedFiles == 0 || result.convertedFiles > 0);
    std::ostringstream oss;
    if (result.convertedFiles > 0) {
        const uint64_t saved = (result.bytesBefore > result.bytesAfter) ? (result.bytesBefore - result.bytesAfter) : 0;
        const int pct = (result.bytesBefore > 0)
                            ? static_cast<int>(std::llround(100.0 * static_cast<double>(saved) / static_cast<double>(result.bytesBefore)))
                            : 0;
        oss << "Compressed " << result.convertedFiles
            << (result.convertedFiles == 1 ? " WAV to FLAC" : " WAVs to FLAC")
            << " (saved " << formatByteSize(saved) << ", " << pct << "% smaller)";
        if (result.failedFiles > 0) {
            oss << "; " << result.failedFiles << " failed";
        }
        oss << ".";
    } else if (result.failedFiles > 0) {
        oss << "Could not compress " << result.failedFiles
            << (result.failedFiles == 1 ? " WAV file." : " WAV files.");
    } else {
        oss << "Library tracks are already in FLAC format.";
    }
    result.message = oss.str();
    return result;
}

StorageMigrationResult AudioAttachmentService::migrateAudioStorage(DatabaseService& db,
                                                                   const fs::path& newRootRaw,
                                                                   StorageMigrationMode mode,
                                                                   ProgressCallback onProgress) {
    StorageMigrationResult result;
    const fs::path oldRoot = getAudioStorageRoot();
    const fs::path defaultRoot = getDefaultAudioStorageRoot();
    const fs::path newRoot = newRootRaw.empty() ? defaultRoot : newRootRaw.lexically_normal();

    if (!isPathAvailable(newRoot)) {
        result.message = "Selected audio storage location is not accessible.";
        return result;
    }

    std::error_code ec;
    fs::create_directories(newRoot, ec);
    if (ec) {
        result.message = "Could not create audio storage folder: " + ec.message();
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
                if (entry.is_regular_file(ec)) {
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
                if (onProgress && (i % 3 == 0 || i + 1 == total)) {
                    onProgress((mode == StorageMigrationMode::MoveFiles ? "Moving audio (" : "Copying audio (") +
                               std::to_string(i + 1) + "/" + std::to_string(total) + "): " +
                               src.filename().string() + "...");
                }

                std::string err;
                if (!copySingleFileVerified(src, dst, &err)) {
                    result.message = "Failed transferring " + src.filename().string() + ": " + err;
                    return result;
                }
                result.filesTransferred++;
            }

            if (mode == StorageMigrationMode::MoveFiles) {
                if (onProgress) onProgress("Cleaning up previous audio folder...");
                for (const auto& src : filesToTransfer) {
                    fs::remove(src, ec);
                }
                // Remove empty subdirectories bottom-up (keep root folder cleanly removable if empty)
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

    if (onProgress) onProgress("Updating library track references...");

    // Activate new storage root and persist setting
    setAudioStorageRoot(newRoot);
    const std::string settingVal = isUsingCustomAudioStorageRoot() ? getAudioStorageRoot().string() : "";
    db.setAppSetting(kAudioStorageRootSettingKey, settingVal);

    // Normalize all managed track paths to portable relative paths
    result.pathsNormalized = db.normalizeTrackPathsToRelative({
        oldRoot.string(),
        newRoot.string(),
        defaultRoot.string()
    });

    result.success = true;
    std::ostringstream oss;
    if (sameDir) {
        oss << "Audio storage location confirmed.";
    } else if (mode == StorageMigrationMode::MoveFiles) {
        oss << "Moved " << result.filesTransferred
            << (result.filesTransferred == 1 ? " file" : " files")
            << " to new audio storage folder.";
    } else if (mode == StorageMigrationMode::CopyFiles) {
        oss << "Copied " << result.filesTransferred
            << (result.filesTransferred == 1 ? " file" : " files")
            << " to new audio storage folder.";
    } else {
        oss << "Switched audio storage folder (existing files left in place).";
    }
    result.message = oss.str();
    return result;
}

} // namespace tracks
