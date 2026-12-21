#include "AudioEngine.h"
#include "../Models/AvailableSections.h"
#include "../Services/AudioAttachmentService.h"
#include <BinaryData.h>
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <set>
#include <sstream>
#include <unordered_set>
#if JUCE_MAC || JUCE_LINUX
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace tracks {

void AudioEngine::loadEmbeddedClicksLocked() {
    auto quarterClick = loadWavFromMemory(BinaryData::quarter_wav, BinaryData::quarter_wavSize);
    auto accentClick = loadWavFromMemory(BinaryData::accent_wav, BinaryData::accent_wavSize);
    auto eighthClick = loadWavFromMemory(BinaryData::eighth_wav, BinaryData::eighth_wavSize);
    auto sixteenthClick = loadWavFromMemory(BinaryData::sixteenth_wav, BinaryData::sixteenth_wavSize);
    const float primaryBoost = juce::Decibels::decibelsToGain(6.0f);
    quarterClick.applyGain(primaryBoost);
    accentClick.applyGain(primaryBoost);
    metronome_.loadClickSamples(quarterClick, accentClick, eighthClick, sixteenthClick);
}

void AudioEngine::loadEmbeddedVoicesLocked() {
    metronome_.loadVoiceWord("one", loadWavFromMemory(BinaryData::count1_wav, BinaryData::count1_wavSize));
    metronome_.loadVoiceWord("two", loadWavFromMemory(BinaryData::count2_wav, BinaryData::count2_wavSize));
    metronome_.loadVoiceWord("three", loadWavFromMemory(BinaryData::count3_wav, BinaryData::count3_wavSize));
    metronome_.loadVoiceWord("four", loadWavFromMemory(BinaryData::count4_wav, BinaryData::count4_wavSize));
    metronome_.loadVoiceWord("five", loadWavFromMemory(BinaryData::count5_wav, BinaryData::count5_wavSize));
    metronome_.loadVoiceWord("six", loadWavFromMemory(BinaryData::count6_wav, BinaryData::count6_wavSize));
    metronome_.loadVoiceWord("seven", loadWavFromMemory(BinaryData::count7_wav, BinaryData::count7_wavSize));
    metronome_.loadVoiceWord("eight", loadWavFromMemory(BinaryData::count8_wav, BinaryData::count8_wavSize));
}

void AudioEngine::loadEmbeddedAssets() {
    std::lock_guard<std::mutex> lock(audioMutex_);
    loadEmbeddedClicksLocked();
    loadEmbeddedVoicesLocked();
}

juce::AudioBuffer<float> AudioEngine::loadMonoAssetFile(const std::string& filePath, double targetSampleRate) const {
    auto decoded = loadAudioFileStatic(filePath);
    if (decoded.getNumSamples() <= 0 || decoded.getNumChannels() <= 0) return {};

    // Read source sample rate to resample if needed
    double srcSampleRate = targetSampleRate;
    {
        juce::File file(filePath);
        juce::AudioFormatManager fm;
        fm.registerBasicFormats();
        if (std::unique_ptr<juce::AudioFormatReader> reader(fm.createReaderFor(file)); reader && reader->sampleRate > 0.0) {
            srcSampleRate = reader->sampleRate;
        }
    }

    const int srcSamples = decoded.getNumSamples();
    juce::AudioBuffer<float> mono(1, srcSamples);
    if (decoded.getNumChannels() >= 2) {
        const float* L = decoded.getReadPointer(0);
        const float* R = decoded.getReadPointer(1);
        float* dst = mono.getWritePointer(0);
        for (int i = 0; i < srcSamples; ++i) {
            dst[i] = 0.5f * (L[i] + R[i]);
        }
    } else {
        mono.copyFrom(0, 0, decoded, 0, 0, srcSamples);
    }

    if (targetSampleRate > 0.0 && srcSampleRate > 0.0 && std::abs(srcSampleRate - targetSampleRate) > 1.0) {
        const double ratio = srcSampleRate / targetSampleRate;
        const int dstSamples = std::max(1, static_cast<int>(std::round(static_cast<double>(srcSamples) / ratio)));
        juce::AudioBuffer<float> resampled(1, dstSamples);
        juce::LagrangeInterpolator interp;
        interp.reset();
        interp.process(ratio, mono.getReadPointer(0), resampled.getWritePointer(0), dstSamples);
        return resampled;
    }

    return mono;
}

namespace {

std::string matchCountInWordFromFilename(const std::string& fileStem) {
    std::string lower = fileStem;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

    // Require "count" in the filename so non-count guide cues (e.g. "verse-1", "chorus-2") aren't matched
    if (lower.find("count") == std::string::npos) {
        return "";
    }

    static const std::pair<const char*, const char*> wordMap[] = {
        { "1", "one" }, { "2", "two" }, { "3", "three" }, { "4", "four" },
        { "5", "five" }, { "6", "six" }, { "7", "seven" }, { "8", "eight" },
        { "9", "nine" }, { "10", "ten" }, { "11", "eleven" }, { "12", "twelve" },
        { "one", "one" }, { "two", "two" }, { "three", "three" }, { "four", "four" },
        { "five", "five" }, { "six", "six" }, { "seven", "seven" }, { "eight", "eight" },
        { "nine", "nine" }, { "ten", "ten" }, { "eleven", "eleven" }, { "twelve", "twelve" }
    };

    // Tokenize on non-alphanumeric delimiters so "count-1", "guidecue-count-en-female-12", etc. match cleanly
    std::vector<std::string> tokens;
    std::string current;
    for (unsigned char ch : lower) {
        if (std::isalnum(ch)) {
            current.push_back(static_cast<char>(ch));
        } else if (!current.empty()) {
            tokens.push_back(current);
            current.clear();
        }
    }
    if (!current.empty()) tokens.push_back(current);

    for (const auto& tok : tokens) {
        for (const auto& [key, canonical] : wordMap) {
            if (tok == key) return canonical;
        }
    }

    // Also handle compact forms like "count1".."count12"
    for (const auto& tok : tokens) {
        if (tok.rfind("count", 0) == 0 && tok.size() > 5) {
            std::string numPart = tok.substr(5);
            for (int i = 0; i < 12; ++i) {
                if (numPart == wordMap[i].first) {
                    return wordMap[i].second;
                }
            }
        }
    }

    return "";
}

std::string extractSectionKeyFromFilename(const std::string& fileStem) {
    std::string lower = fileStem;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

    // Custom section+direction cue filename: "section-<base_slug>--dir--<dir_slug>"
    if (lower.rfind("section-", 0) == 0) {
        const auto dirMarker = lower.find("--dir--");
        if (dirMarker != std::string::npos && dirMarker > 8) {
            const std::string basePart = fileStem.substr(8, dirMarker - 8);
            const std::string dirPart = fileStem.substr(dirMarker + 7);
            const std::string baseKey = SongSection::normalizeSectionName(basePart);
            const std::string dirKey = SongSection::normalizeSectionName(dirPart);
            if (!baseKey.empty() && !dirKey.empty()) {
                return baseKey + " | " + dirKey;
            }
        }
    }

    // Match Playback-style filenames like "guidecue-section-en-female-Pre Chorus 1"
    // by taking the segment after the last hyphen when "section-" is present.
    std::string candidate = fileStem;
    if (lower.find("section-") != std::string::npos || lower.find("section_") != std::string::npos) {
        auto lastDash = fileStem.rfind('-');
        if (lastDash != std::string::npos && lastDash + 1 < fileStem.size()) {
            candidate = fileStem.substr(lastDash + 1);
        }
    }
    return SongSection::normalizeSectionName(candidate);
}

} // namespace

std::vector<std::string> AudioEngine::getAvailableClickPacks() const {
    std::set<std::string> packs;
    auto clicksDir = AudioAttachmentService::getProjectRoot() / "assets" / "clicks";
    std::error_code ec;

    if (fs::exists(clicksDir, ec) && fs::is_directory(clicksDir, ec)) {
        for (const auto& entry : fs::directory_iterator(clicksDir, ec)) {
            if (!entry.is_directory()) continue;
            std::string dirName = entry.path().filename().string();
            if (dirName.empty() || dirName[0] == '.') continue;

            bool hasAudio = false;
            for (const auto& sub : fs::directory_iterator(entry.path(), ec)) {
                if (sub.is_regular_file() &&
                    AudioAttachmentService::isSupportedAudioExtension(sub.path().extension().string())) {
                    hasAudio = true;
                    break;
                }
            }
            if (hasAudio) {
                packs.insert(dirName);
            }
        }
    }

    std::vector<std::string> result(packs.begin(), packs.end());
    if (result.empty()) {
        result.push_back("tone");
    }
    return result;
}

namespace {

constexpr const char* kGuideCountWords[12] = {
    "one", "two", "three", "four", "five", "six",
    "seven", "eight", "nine", "ten", "eleven", "twelve"
};

const std::vector<std::pair<std::string, std::string>>& getEnglishKokoroVoices() {
    static const std::vector<std::pair<std::string, std::string>> kVoices = {
        // US Female (11)
        { "af_heart",    "Heart (US Female)" },
        { "af_bella",    "Bella (US Female)" },
        { "af_nova",     "Nova (US Female)" },
        { "af_sky",      "Sky (US Female)" },
        { "af_alloy",    "Alloy (US Female)" },
        { "af_aoede",    "Aoede (US Female)" },
        { "af_jessica",  "Jessica (US Female)" },
        { "af_kore",     "Kore (US Female)" },
        { "af_nicole",   "Nicole (US Female)" },
        { "af_river",    "River (US Female)" },
        { "af_sarah",    "Sarah (US Female)" },
        // UK Female (4)
        { "bf_emma",     "Emma (UK Female)" },
        { "bf_isabella", "Isabella (UK Female)" },
        { "bf_alice",    "Alice (UK Female)" },
        { "bf_lily",     "Lily (UK Female)" },
        // US Male (9)
        { "am_michael",  "Michael (US Male)" },
        { "am_adam",     "Adam (US Male)" },
        { "am_echo",     "Echo (US Male)" },
        { "am_eric",     "Eric (US Male)" },
        { "am_fenrir",   "Fenrir (US Male)" },
        { "am_liam",     "Liam (US Male)" },
        { "am_onyx",     "Onyx (US Male)" },
        { "am_puck",     "Puck (US Male)" },
        { "am_santa",    "Santa (US Male)" },
        // UK Male (4)
        { "bm_george",   "George (UK Male)" },
        { "bm_daniel",   "Daniel (UK Male)" },
        { "bm_fable",    "Fable (UK Male)" },
        { "bm_lewis",    "Lewis (UK Male)" }
    };
    return kVoices;
}

bool isKnownKokoroVoiceId(const std::string& id) {
    static const std::set<std::string> kIds = []() {
        std::set<std::string> s;
        for (const auto& [voiceId, _] : getEnglishKokoroVoices()) {
            s.insert(voiceId);
        }
        return s;
    }();
    return kIds.count(id) > 0;
}

std::string sectionKeyToFilenameSlug(const std::string& normalizedKey) {
    auto slugifyPart = [](const std::string& s) {
        std::string slug;
        slug.reserve(s.size());
        bool prevUnderscore = true;
        for (unsigned char ch : s) {
            if (std::isalnum(ch)) {
                slug.push_back(static_cast<char>(std::tolower(ch)));
                prevUnderscore = false;
            } else if (!prevUnderscore) {
                slug.push_back('_');
                prevUnderscore = true;
            }
        }
        while (!slug.empty() && slug.back() == '_') slug.pop_back();
        return slug;
    };

    const auto sepPos = normalizedKey.find(" | ");
    if (sepPos != std::string::npos) {
        std::string baseSlug = slugifyPart(normalizedKey.substr(0, sepPos));
        std::string dirSlug = slugifyPart(normalizedKey.substr(sepPos + 3));
        if (baseSlug.empty()) return "";
        if (dirSlug.empty()) return baseSlug;
        if (dirSlug.size() > 72) {
            uint64_t h = 1469598103934665603ULL;
            for (unsigned char c : normalizedKey) {
                h ^= static_cast<uint64_t>(c);
                h *= 1099511628211ULL;
            }
            char hexBuf[17];
            std::snprintf(hexBuf, sizeof(hexBuf), "%08x", static_cast<unsigned int>(h & 0xffffffffu));
            dirSlug = dirSlug.substr(0, 63) + "_" + hexBuf;
        }
        return baseSlug + "--dir--" + dirSlug;
    }

    return slugifyPart(normalizedKey);
}

std::string spokenTextForSectionCue(const std::string& sectionName) {
    std::string out = sectionName;
    const std::string needle = "1sus";
    size_t pos = out.find(needle);
    while (pos != std::string::npos) {
        out.replace(pos, needle.size(), "one sus");
        pos = out.find(needle, pos + 7);
    }
    return out;
}

} // namespace

bool AudioEngine::isGuideVoicePreloaded(const std::string& voiceId) const {
    if (voiceId.empty()) return false;
    const auto packDir = AudioAttachmentService::getProjectRoot() / "assets" / "guide" / voiceId;
    std::error_code ec;
    if (!fs::exists(packDir, ec) || !fs::is_directory(packDir, ec)) {
        return false;
    }
    int countFiles = 0;
    int sectionFiles = 0;
    for (const auto& entry : fs::directory_iterator(packDir, ec)) {
        if (!entry.is_regular_file(ec) ||
            !AudioAttachmentService::isSupportedAudioExtension(entry.path().extension().string())) {
            continue;
        }
        const std::string stem = entry.path().stem().string();
        if (!matchCountInWordFromFilename(stem).empty()) {
            ++countFiles;
        } else if (!extractSectionKeyFromFilename(stem).empty()) {
            ++sectionFiles;
        }
    }
    return countFiles >= 8 && sectionFiles >= 60;
}

std::string AudioEngine::getDefaultPreloadedGuideVoice() const {
    const auto voices = getAvailableGuideVoices();
    for (const auto& v : voices) {
        if (v.isPreloaded) {
            return v.id;
        }
    }
    return "af_heart";
}

std::vector<AudioEngine::GuideVoiceOption> AudioEngine::getAvailableGuideVoices() const {
    const auto& kNeuralVoices = getEnglishKokoroVoices();

    const auto root = AudioAttachmentService::getProjectRoot();
    const auto guideDir = root / "assets" / "guide";
    const auto cacheGuideDir = root / "tts_cache" / "guide";
    std::error_code ec;

    auto hasCachedCues = [&](const std::string& id) -> bool {
        const auto d = cacheGuideDir / id;
        if (!fs::exists(d, ec) || !fs::is_directory(d, ec)) return false;
        for (const auto& entry : fs::directory_iterator(d, ec)) {
            if (entry.is_regular_file(ec) &&
                AudioAttachmentService::isSupportedAudioExtension(entry.path().extension().string())) {
                return true;
            }
        }
        return false;
    };

    std::vector<GuideVoiceOption> options;
    std::set<std::string> seenIds;
    for (const auto& [id, label] : kNeuralVoices) {
        GuideVoiceOption opt;
        opt.id = id;
        opt.displayName = label;
        opt.isPreloaded = isGuideVoicePreloaded(id);
        opt.isCached = !opt.isPreloaded && hasCachedCues(id);
        options.push_back(std::move(opt));
        seenIds.insert(id);
    }

    // Also include any extra custom directory placed manually under assets/guide/
    if (fs::exists(guideDir, ec) && fs::is_directory(guideDir, ec)) {
        for (const auto& entry : fs::directory_iterator(guideDir, ec)) {
            if (!entry.is_directory(ec)) continue;
            const std::string dirName = entry.path().filename().string();
            if (dirName.empty() || dirName[0] == '.' || seenIds.count(dirName)) continue;
            GuideVoiceOption opt;
            opt.id = dirName;
            opt.displayName = dirName;
            opt.isPreloaded = true;
            opt.isCached = false;
            options.push_back(std::move(opt));
            seenIds.insert(dirName);
        }
    }

    return options;
}

std::vector<std::string> AudioEngine::getAvailableVoicePacks() const {
    const auto opts = getAvailableGuideVoices();
    std::vector<std::string> result;
    result.reserve(opts.size());
    for (const auto& opt : opts) {
        result.push_back(opt.id);
    }
    return result;
}

std::string AudioEngine::getActiveClickPack() const {
    std::lock_guard<std::mutex> gLock(guideAssetsMutex_);
    return activeClickPack_;
}

std::string AudioEngine::getActiveVoicePack() const {
    std::lock_guard<std::mutex> gLock(guideAssetsMutex_);
    return activeVoicePack_;
}

bool AudioEngine::selectClickPack(const std::string& packName) {
    {
        std::lock_guard<std::mutex> gLock(guideAssetsMutex_);
        activeClickPack_ = packName;
    }
    auto clicksDir = AudioAttachmentService::getProjectRoot() / "assets" / "clicks";
    fs::path quarterPath;
    fs::path accentPath;
    fs::path eighthPath;
    fs::path sixteenthPath;
    fs::path fallbackPath;
    std::error_code ec;

    auto subDir = clicksDir / packName;
    if (fs::exists(subDir, ec) && fs::is_directory(subDir, ec)) {
        for (const auto& entry : fs::directory_iterator(subDir, ec)) {
            if (!entry.is_regular_file() || !AudioAttachmentService::isSupportedAudioExtension(entry.path().extension().string()))
                continue;
            std::string lower = entry.path().stem().string();
            std::transform(lower.begin(), lower.end(), lower.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (lower == "accent" || lower.find("accent") != std::string::npos) {
                accentPath = entry.path();
            } else if (lower == "quarter" || lower.find("quarter") != std::string::npos) {
                quarterPath = entry.path();
            } else if (lower == "eighth" || lower.find("eighth") != std::string::npos) {
                eighthPath = entry.path();
            } else if (lower == "sixteenth" || lower.find("sixteenth") != std::string::npos) {
                sixteenthPath = entry.path();
            } else if (fallbackPath.empty()) {
                fallbackPath = entry.path();
            }
        }
    }

    if (quarterPath.empty()) {
        quarterPath = fallbackPath;
    }

    const double targetSr = currentSampleRate_.load(std::memory_order_relaxed);
    juce::AudioBuffer<float> quarterBuf = quarterPath.empty() ? juce::AudioBuffer<float>() : loadMonoAssetFile(quarterPath.string(), targetSr);
    juce::AudioBuffer<float> accentBuf = accentPath.empty() ? juce::AudioBuffer<float>() : loadMonoAssetFile(accentPath.string(), targetSr);
    juce::AudioBuffer<float> eighthBuf = eighthPath.empty() ? juce::AudioBuffer<float>() : loadMonoAssetFile(eighthPath.string(), targetSr);
    juce::AudioBuffer<float> sixteenthBuf = sixteenthPath.empty() ? juce::AudioBuffer<float>() : loadMonoAssetFile(sixteenthPath.string(), targetSr);

    if (quarterBuf.getNumSamples() == 0 && accentBuf.getNumSamples() > 0) quarterBuf = accentBuf;
    if (accentBuf.getNumSamples() == 0 && quarterBuf.getNumSamples() > 0) accentBuf = quarterBuf;
    if (eighthBuf.getNumSamples() == 0 && quarterBuf.getNumSamples() > 0) eighthBuf = quarterBuf;
    if (sixteenthBuf.getNumSamples() == 0 && quarterBuf.getNumSamples() > 0) sixteenthBuf = quarterBuf;

    // Boost accent and normal (quarter) clicks by +6 dB while leaving 8th/16th subdivisions unchanged
    const float primaryBoost = juce::Decibels::decibelsToGain(6.0f);
    if (quarterBuf.getNumSamples() > 0) quarterBuf.applyGain(primaryBoost);
    if (accentBuf.getNumSamples() > 0) accentBuf.applyGain(primaryBoost);

    std::lock_guard<std::mutex> lock(audioMutex_);
    if (quarterBuf.getNumSamples() > 0 && accentBuf.getNumSamples() > 0) {
        metronome_.loadClickSamples(quarterBuf, accentBuf, eighthBuf, sixteenthBuf);
        return true;
    }

    loadEmbeddedClicksLocked();
    return false;
}

bool AudioEngine::selectVoicePack(const std::string& packName) {
    const auto root = AudioAttachmentService::getProjectRoot();
    std::string resolvedVoice = packName;
    if (resolvedVoice.empty() || resolvedVoice == "playback_female" || resolvedVoice == "female") {
        resolvedVoice = getDefaultPreloadedGuideVoice();
    } else if (!isKnownKokoroVoiceId(resolvedVoice)) {
        std::error_code checkEc;
        if (!fs::exists(root / "assets" / "guide" / resolvedVoice, checkEc)) {
            resolvedVoice = getDefaultPreloadedGuideVoice();
        }
    }

    const fs::path preloadedDir = root / "assets" / "guide" / resolvedVoice;
    const fs::path cachedDir = root / "tts_cache" / "guide" / resolvedVoice;
    std::map<std::string, juce::AudioBuffer<float>> loadedWords;
    std::map<std::string, std::string> indexedSectionFiles;
    const double targetSr = currentSampleRate_.load(std::memory_order_relaxed);
    std::error_code ec;

    auto scanDir = [&](const fs::path& dir, bool overwriteExisting) {
        if (!fs::exists(dir, ec) || !fs::is_directory(dir, ec)) return;
        for (const auto& entry : fs::directory_iterator(dir, ec)) {
            if (!entry.is_regular_file(ec) ||
                !AudioAttachmentService::isSupportedAudioExtension(entry.path().extension().string())) {
                continue;
            }
            const std::string stem = entry.path().stem().string();
            const std::string word = matchCountInWordFromFilename(stem);
            if (!word.empty()) {
                if (overwriteExisting || !loadedWords.count(word)) {
                    auto buf = loadMonoAssetFile(entry.path().string(), targetSr);
                    if (buf.getNumSamples() > 0) {
                        loadedWords[word] = std::move(buf);
                    }
                }
            } else {
                const std::string secKey = extractSectionKeyFromFilename(stem);
                if (!secKey.empty() && (overwriteExisting || !indexedSectionFiles.count(secKey))) {
                    indexedSectionFiles[secKey] = entry.path().string();
                }
            }
        }
    };

    // Load cached on-demand cues first, then overlay permanent preloaded cues (preloaded takes precedence)
    scanDir(cachedDir, true);
    scanDir(preloadedDir, true);

    std::vector<SongSection> currentSectionsCopy;
    {
        std::lock_guard<std::mutex> gLock(guideAssetsMutex_);
        activeVoicePack_ = resolvedVoice;
        sectionCueFilePaths_ = std::move(indexedSectionFiles);
        sectionCueCache_.clear();
        currentSectionsCopy = activeSections_;
    }

    {
        std::lock_guard<std::mutex> lock(audioMutex_);
        // Load embedded count-in defaults first so any not-yet-cached number falls back seamlessly
        loadEmbeddedVoicesLocked();
        metronome_.clearSectionCues();
        for (const auto& [word, buf] : loadedWords) {
            metronome_.loadVoiceWord(word, buf);
        }
    }

    // If a non-preloaded Kokoro voice was selected, lazily synthesize & cache any missing count-in numbers on demand
    if (isKnownKokoroVoiceId(resolvedVoice) && isNeuralTtsAvailable()) {
        for (int i = 0; i < 12; ++i) {
            const std::string word = kGuideCountWords[i];
            if (!loadedWords.count(word)) {
                GuideCueSynthJob job;
                job.voiceId = resolvedVoice;
                job.outWavPath = (cachedDir / ("count-" + std::to_string(i + 1) + ".wav")).string();
                job.spokenText = word;
                job.mode = "count";
                job.targetKey = word;
                job.isCount = true;
                enqueueGuideCueSynth(job);
            }
        }
    }

    if (!currentSectionsCopy.empty()) {
        syncSectionCuesForSections(currentSectionsCopy);
    }

    return !loadedWords.empty() || isKnownKokoroVoiceId(resolvedVoice);
}

void AudioEngine::syncSectionCuesForSections(const std::vector<SongSection>& sections) {
    std::vector<std::string> keysToDecode;
    std::map<std::string, std::string> pathsToDecode;
    std::map<std::string, juce::AudioBuffer<float>> readyBuffers;
    std::vector<GuideCueSynthJob> missingJobs;
    std::string activeVoice;

    {
        std::lock_guard<std::mutex> gLock(guideAssetsMutex_);
        activeSections_ = sections;
        activeVoice = activeVoicePack_;

        auto findKeyInMap = [&](const std::string& rawKey) -> std::string {
            if (sectionCueFilePaths_.count(rawKey)) return rawKey;
            auto lastSpace = rawKey.rfind(' ');
            if (lastSpace != std::string::npos) {
                std::string tail = rawKey.substr(lastSpace + 1);
                bool allDigits = !tail.empty() && std::all_of(tail.begin(), tail.end(),
                                                              [](unsigned char c) { return std::isdigit(c) != 0; });
                if (allDigits) {
                    std::string baseKey = rawKey.substr(0, lastSpace);
                    if (sectionCueFilePaths_.count(baseKey)) return baseKey;
                }
            }
            return "";
        };

        const fs::path cacheDir = AudioAttachmentService::getProjectRoot() / "tts_cache" / "guide" / activeVoice;
        std::set<std::string> scheduledMissingKeys;

        auto queueKeyLoadOrSynth = [&](const std::string& lookupKey,
                                       const std::string& spokenText,
                                       bool allowDigitFallback) {
            if (lookupKey.empty()) return;

            std::string matchedKey;
            if (sectionCueFilePaths_.count(lookupKey)) {
                matchedKey = lookupKey;
            } else if (allowDigitFallback) {
                matchedKey = findKeyInMap(lookupKey);
            }

            // Also check the exact deterministic cache path on disk (covers long/hashed direction slugs)
            const std::string slug = sectionKeyToFilenameSlug(lookupKey);
            const fs::path expectedCachePath = !slug.empty() ? (cacheDir / ("section-" + slug + ".wav")) : fs::path{};
            if (matchedKey.empty() && !expectedCachePath.empty()) {
                std::error_code ec;
                if (fs::exists(expectedCachePath, ec) && fs::file_size(expectedCachePath, ec) > 44) {
                    sectionCueFilePaths_[lookupKey] = expectedCachePath.string();
                    matchedKey = lookupKey;
                }
            }

            if (!matchedKey.empty()) {
                auto cacheIt = sectionCueCache_.find(matchedKey);
                if (cacheIt != sectionCueCache_.end()) {
                    readyBuffers[matchedKey] = cacheIt->second;
                } else if (!pathsToDecode.count(matchedKey)) {
                    pathsToDecode[matchedKey] = sectionCueFilePaths_[matchedKey];
                    keysToDecode.push_back(matchedKey);
                }
            } else if (isKnownKokoroVoiceId(activeVoice) && !scheduledMissingKeys.count(lookupKey) && !slug.empty()) {
                scheduledMissingKeys.insert(lookupKey);
                GuideCueSynthJob job;
                job.voiceId = activeVoice;
                job.outWavPath = expectedCachePath.string();
                job.spokenText = spokenTextForSectionCue(spokenText);
                job.mode = "cue";
                job.targetKey = lookupKey;
                job.isCount = false;
                missingJobs.push_back(std::move(job));
            }
        };

        for (const auto& sec : sections) {
            if (sec.isCountSection() || sec.isPreSongSection()) continue;
            const std::string baseKey = sec.normalizedKey();
            const std::string cueKey = sec.guideCueKey();
            if (baseKey.empty() || cueKey.empty()) continue;

            if (cueKey != baseKey) {
                // Ensure the base section name is ready immediately as a fallback while custom direction synthesizes
                queueKeyLoadOrSynth(baseKey, sec.name, true);
                queueKeyLoadOrSynth(cueKey, sec.spokenCueText(), false);
            } else {
                queueKeyLoadOrSynth(baseKey, sec.name, true);
            }
        }
    }

    // Decode any uncached section cue files outside audioMutex_
    const double targetSr = currentSampleRate_.load(std::memory_order_relaxed);
    std::map<std::string, juce::AudioBuffer<float>> newlyDecoded;
    for (const auto& key : keysToDecode) {
        auto buf = loadMonoAssetFile(pathsToDecode[key], targetSr);
        if (buf.getNumSamples() > 0) {
            newlyDecoded[key] = std::move(buf);
        }
    }

    if (!newlyDecoded.empty()) {
        std::lock_guard<std::mutex> gLock(guideAssetsMutex_);
        for (const auto& [key, buf] : newlyDecoded) {
            sectionCueCache_[key] = buf;
            readyBuffers[key] = buf;
        }
    }

    if (!readyBuffers.empty()) {
        std::lock_guard<std::mutex> lock(audioMutex_);
        for (const auto& [key, buf] : readyBuffers) {
            metronome_.loadSectionCue(key, buf);
        }
    }

    // Queue on-demand Kokoro synthesis for any section cue not yet cached for this voice
    if (!missingJobs.empty() && isNeuralTtsAvailable()) {
        for (const auto& job : missingJobs) {
            enqueueGuideCueSynth(job);
        }
    }
}

void AudioEngine::enqueueGuideCueSynth(const GuideCueSynthJob& job) {
    if (job.outWavPath.empty() || job.spokenText.empty()) return;
    {
        std::lock_guard<std::mutex> lock(ttsMutex_);
        if (ttsShuttingDown_) return;
        if (!queuedGuideCuePaths_.insert(job.outWavPath).second) {
            return;
        }
        guideCueQueue_.push_back(job);
    }
    ttsCv_.notify_one();
}

void AudioEngine::onGuideCueSynthesized(const GuideCueSynthJob& job) {
    const double targetSr = currentSampleRate_.load(std::memory_order_relaxed);
    auto buf = loadMonoAssetFile(job.outWavPath, targetSr);
    if (buf.getNumSamples() <= 0) return;

    bool stillActiveVoice = false;
    {
        std::lock_guard<std::mutex> gLock(guideAssetsMutex_);
        stillActiveVoice = (activeVoicePack_ == job.voiceId);
        if (stillActiveVoice && !job.isCount) {
            sectionCueFilePaths_[job.targetKey] = job.outWavPath;
            sectionCueCache_[job.targetKey] = buf;
        }
    }

    if (stillActiveVoice) {
        std::lock_guard<std::mutex> lock(audioMutex_);
        if (job.isCount) {
            metronome_.loadVoiceWord(job.targetKey, buf);
        } else {
            metronome_.loadSectionCue(job.targetKey, buf);
        }
    }
}

void AudioEngine::preloadGuideVoice(const std::string& voiceId,
                                    std::function<void(int, int, const std::string&)> onProgress,
                                    std::function<void(bool, const std::string&)> onFinished) {
    if (!isKnownKokoroVoiceId(voiceId)) {
        if (onFinished) onFinished(false, "Selected voice is not a Kokoro neural voice.");
        return;
    }
    if (!isNeuralTtsAvailable()) {
        if (onFinished) onFinished(false, "Local Kokoro TTS model files are not installed in assets/tts/.");
        return;
    }
    if (guideVoicePreloading_.exchange(true, std::memory_order_acq_rel)) {
        if (onFinished) onFinished(false, "Another voice preload is already in progress.");
        return;
    }

    const fs::path outDir = AudioAttachmentService::getProjectRoot() / "assets" / "guide" / voiceId;
    GuideVoicePreloadJob preload;
    preload.voiceId = voiceId;
    preload.onProgress = std::move(onProgress);
    preload.onFinished = std::move(onFinished);

    for (int i = 0; i < 12; ++i) {
        GuideCueSynthJob item;
        item.voiceId = voiceId;
        item.outWavPath = (outDir / ("count-" + std::to_string(i + 1) + ".wav")).string();
        item.spokenText = kGuideCountWords[i];
        item.mode = "count";
        item.targetKey = kGuideCountWords[i];
        item.isCount = true;
        preload.items.push_back(std::move(item));
    }

    for (const auto& secName : getAvailableSections()) {
        const std::string norm = SongSection::normalizeSectionName(secName);
        if (norm.empty() || norm == "count" || norm == "pre song" || norm == "presong") continue;
        const std::string slug = sectionKeyToFilenameSlug(norm);
        if (slug.empty()) continue;
        GuideCueSynthJob item;
        item.voiceId = voiceId;
        item.outWavPath = (outDir / ("section-" + slug + ".wav")).string();
        item.spokenText = spokenTextForSectionCue(secName);
        item.mode = "cue";
        item.targetKey = norm;
        item.isCount = false;
        preload.items.push_back(std::move(item));
    }

    {
        std::lock_guard<std::mutex> lock(ttsMutex_);
        if (ttsShuttingDown_) {
            guideVoicePreloading_.store(false, std::memory_order_relaxed);
            return;
        }
        activePreloadJob_ = std::move(preload);
    }
    ttsCv_.notify_one();
}

void AudioEngine::testGuideVoice(const std::string& voiceId) {
    const std::string voice = voiceId.empty() ? getDefaultPreloadedGuideVoice() : voiceId;
    const double curSr = currentSampleRate_.load(std::memory_order_relaxed);
    const int sr = std::clamp(static_cast<int>(std::llround(curSr > 0.0 ? curSr : 44100.0)),
                              16000, 192000);
    const std::string sampleText = "Chorus, 1, 2, 3, 4";
    const uint64_t gen = guideAnnouncementGen_.fetch_add(1, std::memory_order_acq_rel) + 1;

    std::shared_ptr<const juce::AudioBuffer<float>> cachedBuf;
    {
        std::lock_guard<std::mutex> tLock(ttsMutex_);
        const std::string cacheKey = voice + ":" + sampleText + "@" + std::to_string(sr);
        auto it = ttsCache_.find(cacheKey);
        if (it != ttsCache_.end() && it->second && it->second->getNumSamples() > 0) {
            cachedBuf = it->second;
            pendingTtsJob_.reset();
        } else {
            pendingTtsJob_ = PendingTtsJob{ gen, voice, sampleText, sr };
        }
    }

    if (cachedBuf) {
        std::lock_guard<std::mutex> gLock(guideAnnouncementMutex_);
        guideAnnouncementBuffer_ = std::move(cachedBuf);
        guideAnnouncementPos_ = 0;
        guideAnnouncementActive_.store(true, std::memory_order_release);
        return;
    }

    guideAnnouncementActive_.store(false, std::memory_order_release);
    ttsCv_.notify_one();
}

juce::AudioBuffer<float> AudioEngine::loadWavFromMemory(const void* data, size_t size) {
    if (!data || size == 0) return {};
    auto stream = std::make_unique<juce::MemoryInputStream>(data, size, false);
    std::unique_ptr<juce::AudioFormatReader> reader(formatManager_.createReaderFor(std::move(stream)));
    if (!reader) return {};

    juce::AudioBuffer<float> buffer(static_cast<int>(reader->numChannels), static_cast<int>(reader->lengthInSamples));
    reader->read(&buffer, 0, static_cast<int>(reader->lengthInSamples), 0, true, true);
    return buffer;
}

juce::AudioBuffer<float> AudioEngine::loadAudioFileStatic(const std::string& filePath) {
    juce::File file(filePath);
    if (!file.existsAsFile()) return {};

    juce::AudioFormatManager fm;
    fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader(fm.createReaderFor(file));
    if (!reader) return {};

    juce::AudioBuffer<float> buffer(static_cast<int>(reader->numChannels), static_cast<int>(reader->lengthInSamples));
    reader->read(&buffer, 0, static_cast<int>(reader->lengthInSamples), 0, true, true);
    return buffer;
}

juce::AudioBuffer<float> AudioEngine::loadAudioFile(const std::string& filePath) {
    return loadAudioFileStatic(filePath);
}


std::vector<AudioEngine::AnnouncementVoiceOption> AudioEngine::getAvailableAnnouncementVoices() {
    std::vector<AnnouncementVoiceOption> options;
    const auto& neuralVoices = getEnglishKokoroVoices();
    options.reserve(neuralVoices.size() + 1);
    for (const auto& [id, label] : neuralVoices) {
        options.push_back({ id, label + " - Neural" });
    }
    options.push_back({ "system", "System Voice (macOS)" });
    return options;
}

bool AudioEngine::isNeuralTtsAvailable() {
    const auto root = AudioAttachmentService::getProjectRoot();
    std::error_code ec;
    return fs::exists(root / ".venv" / "bin" / "python3", ec) &&
           fs::exists(root / "scripts" / "kokoro_tts_worker.py", ec) &&
           fs::exists(root / "assets" / "tts" / "kokoro-v1.0.int8.onnx", ec) &&
           fs::exists(root / "assets" / "tts" / "voices-v1.0.bin", ec);
}

void AudioEngine::setAnnouncementVoice(const std::string& voiceId) {
    {
        std::lock_guard<std::mutex> tLock(ttsMutex_);
        announcementVoice_ = voiceId.empty() ? "af_heart" : voiceId;
    }
    if (openAudioDevice_) {
        prewarmGuideText(kGoToClickAnnouncement);
    }
}

void AudioEngine::prewarmGuideText(const std::string& text) {
    auto first = text.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return;
    auto last = text.find_last_not_of(" \t\r\n");
    std::string cleaned = text.substr(first, last - first + 1);
    if (cleaned.empty()) return;

    const double curSr = currentSampleRate_.load(std::memory_order_relaxed);
    const int sr = std::clamp(static_cast<int>(std::llround(curSr > 0.0 ? curSr : 44100.0)),
                              16000, 192000);
    {
        std::lock_guard<std::mutex> tLock(ttsMutex_);
        const std::string voice = announcementVoice_.empty() ? "af_heart" : announcementVoice_;
        const std::string cacheKey = voice + ":" + cleaned + "@" + std::to_string(sr);
        if (ttsCache_.find(cacheKey) != ttsCache_.end()) {
            return;
        }
        for (const auto& q : prewarmTtsQueue_) {
            if (q.voice == voice && q.text == cleaned && q.sampleRate == sr) {
                return;
            }
        }
        prewarmTtsQueue_.push_back(PendingTtsJob{ 0, voice, cleaned, sr, false });
    }
    ttsCv_.notify_one();
}

std::string AudioEngine::getAnnouncementVoice() const {
    std::lock_guard<std::mutex> tLock(ttsMutex_);
    return announcementVoice_;
}

void AudioEngine::stopGuideAnnouncement() {
    guideAnnouncementGen_.fetch_add(1, std::memory_order_acq_rel);
    guideAnnouncementActive_.store(false, std::memory_order_release);
    {
        std::lock_guard<std::mutex> gLock(guideAnnouncementMutex_);
        guideAnnouncementPos_ = 0;
    }
    {
        std::lock_guard<std::mutex> tLock(ttsMutex_);
        pendingTtsJob_.reset();
    }
}

std::string AudioEngine::formatKeyForSpeech(const std::string& key) {
    auto first = key.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    auto last = key.find_last_not_of(" \t\r\n");
    std::string trimmed = key.substr(first, last - first + 1);
    if (trimmed.empty()) return {};

    const char rawLetter = static_cast<char>(std::toupper(static_cast<unsigned char>(trimmed[0])));
    if (rawLetter < 'A' || rawLetter > 'G') {
        return {};
    }

    size_t pos = 1;
    std::string accidental;
    if (pos < trimmed.size()) {
        if (trimmed[pos] == '#') {
            accidental = "-sharp";
            pos += 1;
        } else if (trimmed[pos] == 'b') {
            accidental = "-flat";
            pos += 1;
        } else if (pos + 2 < trimmed.size() &&
                   static_cast<unsigned char>(trimmed[pos]) == 0xE2 &&
                   static_cast<unsigned char>(trimmed[pos + 1]) == 0x99 &&
                   static_cast<unsigned char>(trimmed[pos + 2]) == 0xAF) {
            // UTF-8 musical sharp sign (♯)
            accidental = "-sharp";
            pos += 3;
        } else if (pos + 2 < trimmed.size() &&
                   static_cast<unsigned char>(trimmed[pos]) == 0xE2 &&
                   static_cast<unsigned char>(trimmed[pos + 1]) == 0x99 &&
                   static_cast<unsigned char>(trimmed[pos + 2]) == 0xAD) {
            // UTF-8 musical flat sign (♭)
            accidental = "-flat";
            pos += 3;
        }
    }

    // Parse optional quality suffix (minor / major)
    std::string suffix = trimmed.substr(pos);
    auto sufFirst = suffix.find_first_not_of(" \t-");
    if (sufFirst != std::string::npos) {
        suffix = suffix.substr(sufFirst);
    } else {
        suffix.clear();
    }
    std::string lowerSuffix;
    lowerSuffix.reserve(suffix.size());
    for (unsigned char c : suffix) {
        lowerSuffix.push_back(static_cast<char>(std::tolower(c)));
    }

    bool isMinor = false;
    if (lowerSuffix == "m" || lowerSuffix == "min" || lowerSuffix == "minor") {
        isMinor = true;
    } else if (!lowerSuffix.empty() && lowerSuffix != "maj" && lowerSuffix != "major") {
        // Unrecognized trailing text — do not mangle
        return {};
    }

    std::string spoken(1, rawLetter);
    spoken += accidental;
    if (isMinor) {
        // Hyphenate bare "A-minor" so TTS phonemizers pronounce "Ay" (/eɪ/) rather than schwa "uh" (/ə/)
        if (rawLetter == 'A' && accidental.empty()) {
            spoken += "-minor";
        } else {
            spoken += " minor";
        }
    }
    return spoken;
}

std::string AudioEngine::formatSongAnnouncement(const std::string& songTitle, const std::string& key) {
    auto first = songTitle.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    auto last = songTitle.find_last_not_of(" \t\r\n");
    std::string cleanTitle = songTitle.substr(first, last - first + 1);
    if (cleanTitle.empty()) return {};

    std::string spokenKey = formatKeyForSpeech(key);
    if (spokenKey.empty()) {
        return cleanTitle;
    }
    return cleanTitle + " in " + spokenKey;
}

void AudioEngine::speakGuideText(const std::string& text) {
    // Trim whitespace; ignore blank strings
    auto first = text.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return;
    auto last = text.find_last_not_of(" \t\r\n");
    std::string cleaned = text.substr(first, last - first + 1);
    if (cleaned.empty()) return;

    const double curSr = currentSampleRate_.load(std::memory_order_relaxed);
    const int sr = std::clamp(static_cast<int>(std::llround(curSr > 0.0 ? curSr : 44100.0)),
                              16000, 192000);
    const uint64_t gen = guideAnnouncementGen_.fetch_add(1, std::memory_order_acq_rel) + 1;

    std::shared_ptr<const juce::AudioBuffer<float>> cachedBuf;
    {
        std::lock_guard<std::mutex> tLock(ttsMutex_);
        const std::string voice = announcementVoice_.empty() ? "af_heart" : announcementVoice_;
        const std::string cacheKey = voice + ":" + cleaned + "@" + std::to_string(sr);
        auto it = ttsCache_.find(cacheKey);
        if (it != ttsCache_.end() && it->second && it->second->getNumSamples() > 0) {
            cachedBuf = it->second;
            pendingTtsJob_.reset();
        } else {
            pendingTtsJob_ = PendingTtsJob{ gen, voice, cleaned, sr };
        }
    }

    if (cachedBuf) {
        std::lock_guard<std::mutex> gLock(guideAnnouncementMutex_);
        guideAnnouncementBuffer_ = std::move(cachedBuf);
        guideAnnouncementPos_ = 0;
        guideAnnouncementActive_.store(true, std::memory_order_release);
        return;
    }

    // Stop any previous announcement immediately while the new one synthesizes
    guideAnnouncementActive_.store(false, std::memory_order_release);
    ttsCv_.notify_one();
}

std::shared_ptr<const juce::AudioBuffer<float>> AudioEngine::loadAndNormalizeGuideWav(
    const std::string& wavPath,
    int targetSampleRate) const {
    auto mono = loadMonoAssetFile(wavPath, static_cast<double>(targetSampleRate));
    const int rawSamples = mono.getNumSamples();
    if (rawSamples <= 0 || mono.getNumChannels() <= 0) {
        return nullptr;
    }

    // Trim leading & trailing silence (< -50 dB) so playback starts crisply
    const float* m = mono.getReadPointer(0);
    constexpr float kThresh = 0.003f;
    int startIdx = 0;
    while (startIdx < rawSamples && std::abs(m[startIdx]) < kThresh) ++startIdx;
    int endIdx = rawSamples - 1;
    while (endIdx > startIdx && std::abs(m[endIdx]) < kThresh) --endIdx;
    if (startIdx >= endIdx) {
        return nullptr;
    }

    const int pad = std::min(256, targetSampleRate / 100);
    startIdx = std::max(0, startIdx - pad);
    endIdx = std::min(rawSamples - 1, endIdx + pad);
    const int trimmedLen = endIdx - startIdx + 1;

    auto out = std::make_shared<juce::AudioBuffer<float>>(1, trimmedLen);
    out->copyFrom(0, 0, mono, 0, startIdx, trimmedLen);

    // Match perceived loudness to the guide voice cues (~ -20 dBFS active RMS, peak capped at -6 dBFS)
    float peak = 0.0f;
    double sumSq = 0.0;
    int activeCount = 0;
    float* dst = out->getWritePointer(0);
    for (int i = 0; i < trimmedLen; ++i) {
        const float a = std::abs(dst[i]);
        peak = std::max(peak, a);
        if (a > 0.01f) {
            sumSq += static_cast<double>(dst[i]) * static_cast<double>(dst[i]);
            ++activeCount;
        }
    }
    if (peak > 1e-4f) {
        constexpr float kTargetActiveRms = 0.10f; // -20.0 dBFS (matches playback_female cues)
        constexpr float kMaxPeak = 0.50f;         //  -6.0 dBFS peak ceiling
        float gain = kMaxPeak / peak;
        if (activeCount > 0) {
            const float activeRms = static_cast<float>(std::sqrt(sumSq / static_cast<double>(activeCount)));
            if (activeRms > 1e-4f) {
                gain = std::min(kTargetActiveRms / activeRms, kMaxPeak / peak);
            }
        }
        gain = std::clamp(gain, 0.15f, 3.0f);
        juce::FloatVectorOperations::multiply(dst, gain, trimmedLen);
    }

    // Tiny fade-in/out to prevent clicks
    const int fadeLen = std::min(128, trimmedLen / 4);
    for (int i = 0; i < fadeLen; ++i) {
        const float g = static_cast<float>(i) / static_cast<float>(fadeLen);
        dst[i] *= g;
        dst[trimmedLen - 1 - i] *= g;
    }
    return out;
}

std::shared_ptr<const juce::AudioBuffer<float>> AudioEngine::synthesizeSystemTtsMonoBuffer(
    const std::string& text,
    int sampleRate) const {
#if JUCE_MAC
    const auto nowNs = std::chrono::steady_clock::now().time_since_epoch().count();
    auto tmpDir = fs::path(juce::File::getSpecialLocation(juce::File::tempDirectory).getFullPathName().toStdString());
    const fs::path txtPath = tmpDir / ("tracks_tts_" + std::to_string(nowNs) + ".txt");
    const fs::path wavPath = tmpDir / ("tracks_tts_" + std::to_string(nowNs) + ".wav");

    auto cleanup = [&]() {
        std::error_code ec;
        fs::remove(txtPath, ec);
        fs::remove(wavPath, ec);
    };

    {
        std::ofstream ofs(txtPath, std::ios::binary);
        if (!ofs) return nullptr;
        ofs << text;
    }

    juce::ChildProcess proc;
    juce::StringArray args;
    args.add("/usr/bin/say");
    args.add("-f");
    args.add(txtPath.string());
    args.add("-o");
    args.add(wavPath.string());
    args.add("--file-format=WAVE");
    args.add("--data-format=LEI16@" + juce::String(sampleRate));

    if (!proc.start(args)) {
        cleanup();
        return nullptr;
    }
    if (!proc.waitForProcessToFinish(4000)) {
        proc.kill();
        cleanup();
        return nullptr;
    }

    auto out = loadAndNormalizeGuideWav(wavPath.string(), sampleRate);
    cleanup();
    return out;
#else
    (void)text;
    (void)sampleRate;
    return nullptr;
#endif
}

namespace {

std::string fnv1a64Hex(const std::string& input) {
    uint64_t h = 14695981039346656037ULL;
    for (unsigned char c : input) {
        h ^= static_cast<uint64_t>(c);
        h *= 1099511628211ULL;
    }
    std::ostringstream oss;
    oss << std::hex << std::setw(16) << std::setfill('0') << h;
    return oss.str();
}

std::string sanitizeVoiceFilePrefix(const std::string& voice) {
    std::string out;
    out.reserve(voice.size());
    for (unsigned char c : voice) {
        if (std::isalnum(c) || c == '_' || c == '-') out.push_back(static_cast<char>(c));
    }
    return out.empty() ? "voice" : out;
}

#if JUCE_MAC || JUCE_LINUX
struct PersistentKokoroWorker {
    pid_t pid = -1;
    int writeFd = -1;
    int readFd = -1;
    std::string readBuf;

    ~PersistentKokoroWorker() { stop(); }

    void stop() {
        if (writeFd >= 0) {
            const char quitCmd[] = "QUIT\n";
            (void)::write(writeFd, quitCmd, sizeof(quitCmd) - 1);
            ::close(writeFd);
            writeFd = -1;
        }
        if (readFd >= 0) {
            ::close(readFd);
            readFd = -1;
        }
        readBuf.clear();
        if (pid > 0) {
            int status = 0;
            bool exited = false;
            for (int i = 0; i < 15; ++i) {
                pid_t r = ::waitpid(pid, &status, WNOHANG);
                if (r == pid || r < 0) { exited = true; break; }
                ::usleep(20000);
            }
            if (!exited) {
                ::kill(pid, SIGTERM);
                ::waitpid(pid, &status, 0);
            }
            pid = -1;
        }
    }

    bool readLineWithTimeout(std::string& outLine, int timeoutMs) {
        outLine.clear();
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        while (true) {
            auto nl = readBuf.find('\n');
            if (nl != std::string::npos) {
                outLine = readBuf.substr(0, nl);
                if (!outLine.empty() && outLine.back() == '\r') outLine.pop_back();
                readBuf.erase(0, nl + 1);
                return true;
            }
            const auto now = std::chrono::steady_clock::now();
            if (now >= deadline || readFd < 0) return false;
            const int remMs = static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
            struct pollfd pfd { readFd, POLLIN, 0 };
            int pr = ::poll(&pfd, 1, std::max(1, remMs));
            if (pr <= 0) return false;
            char buf[512];
            ssize_t n = ::read(readFd, buf, sizeof(buf));
            if (n <= 0) return false;
            readBuf.append(buf, static_cast<size_t>(n));
        }
    }

    bool ensureRunning(const fs::path& pythonPath,
                       const fs::path& scriptPath,
                       const fs::path& modelPath,
                       const fs::path& voicesPath) {
        if (pid > 0) {
            int status = 0;
            if (::waitpid(pid, &status, WNOHANG) == 0) {
                return true;
            }
            pid = -1;
            stop();
        }

        int inPipe[2] = { -1, -1 };
        int outPipe[2] = { -1, -1 };
        if (::pipe(inPipe) != 0) return false;
        if (::pipe(outPipe) != 0) {
            ::close(inPipe[0]);
            ::close(inPipe[1]);
            return false;
        }

        pid_t child = ::fork();
        if (child < 0) {
            ::close(inPipe[0]); ::close(inPipe[1]);
            ::close(outPipe[0]); ::close(outPipe[1]);
            return false;
        }

        if (child == 0) {
            ::dup2(inPipe[0], STDIN_FILENO);
            ::dup2(outPipe[1], STDOUT_FILENO);
            int devNull = ::open("/dev/null", O_WRONLY);
            if (devNull >= 0) {
                ::dup2(devNull, STDERR_FILENO);
                ::close(devNull);
            }
            ::close(inPipe[0]); ::close(inPipe[1]);
            ::close(outPipe[0]); ::close(outPipe[1]);

            std::string pyStr = pythonPath.string();
            std::string scStr = scriptPath.string();
            std::string moStr = modelPath.string();
            std::string voStr = voicesPath.string();
            char* const argv[] = {
                pyStr.data(),
                const_cast<char*>("-u"),
                scStr.data(),
                const_cast<char*>("--model"),
                moStr.data(),
                const_cast<char*>("--voices"),
                voStr.data(),
                nullptr
            };
            ::execv(pyStr.c_str(), argv);
            ::_exit(127);
        }

        ::close(inPipe[0]);
        ::close(outPipe[1]);
        pid = child;
        writeFd = inPipe[1];
        readFd = outPipe[0];
        ::fcntl(readFd, F_SETFL, O_NONBLOCK);

        std::string readyLine;
        if (!readLineWithTimeout(readyLine, 20000) || readyLine != "READY") {
            stop();
            return false;
        }
        return true;
    }

    bool synthesizeToWav(const std::string& voice,
                         const std::string& outWavPath,
                         const std::string& text,
                         const std::string& mode = "") {
        if (pid <= 0 || writeFd < 0 || readFd < 0) return false;
        std::string safeText = text;
        for (char& ch : safeText) {
            if (ch == '\t' || ch == '\r' || ch == '\n') ch = ' ';
        }
        std::string req = voice + "\t" + outWavPath + "\t" + safeText;
        if (!mode.empty()) {
            req += "\t" + mode;
        }
        req += "\n";
        const char* p = req.data();
        size_t rem = req.size();
        while (rem > 0) {
            ssize_t w = ::write(writeFd, p, rem);
            if (w <= 0) {
                stop();
                return false;
            }
            p += w;
            rem -= static_cast<size_t>(w);
        }

        std::string reply;
        if (!readLineWithTimeout(reply, 12000) || reply != "OK") {
            stop();
            return false;
        }
        return true;
    }
};
#endif

} // namespace

void AudioEngine::ttsWorkerLoop() {
    constexpr size_t kMaxCachedTtsItems = 64;
#if JUCE_MAC || JUCE_LINUX
    PersistentKokoroWorker kokoroWorker;
#endif
    const auto projectRoot = AudioAttachmentService::getProjectRoot();
    const fs::path pythonPath = projectRoot / ".venv" / "bin" / "python3";
    const fs::path scriptPath = projectRoot / "scripts" / "kokoro_tts_worker.py";
    const fs::path modelPath = projectRoot / "assets" / "tts" / "kokoro-v1.0.int8.onnx";
    const fs::path voicesPath = projectRoot / "assets" / "tts" / "voices-v1.0.bin";
    const fs::path diskCacheDir = projectRoot / "tts_cache";

    while (true) {
        std::optional<PendingTtsJob> songJob;
        std::optional<GuideCueSynthJob> cueJob;
        std::optional<GuideCueSynthJob> preloadItem;
        std::string preloadVoiceId;
        int preloadDoneBefore = 0;
        int preloadTotal = 0;
        std::function<void(int, int, const std::string&)> preloadProgressCb;

        {
            std::unique_lock<std::mutex> lock(ttsMutex_);
            ttsCv_.wait(lock, [this]() {
                return ttsShuttingDown_ || pendingTtsJob_.has_value() ||
                       !guideCueQueue_.empty() || activePreloadJob_.has_value() ||
                       !prewarmTtsQueue_.empty();
            });
            if (ttsShuttingDown_) break;

            // Priority 1: Live song title / test announcement (lowest latency)
            if (pendingTtsJob_.has_value()) {
                songJob = std::move(*pendingTtsJob_);
                pendingTtsJob_.reset();
            } else if (!guideCueQueue_.empty()) {
                // Priority 2: On-demand cached count-in or section cue for active voice
                cueJob = std::move(guideCueQueue_.front());
                guideCueQueue_.pop_front();
                queuedGuideCuePaths_.erase(cueJob->outWavPath);
            } else if (activePreloadJob_.has_value()) {
                // Priority 3: One item of full voice preload per iteration so live announcements stay instant
                auto& pj = *activePreloadJob_;
                preloadVoiceId = pj.voiceId;
                preloadTotal = static_cast<int>(pj.items.size());
                preloadDoneBefore = static_cast<int>(pj.nextIndex);
                preloadProgressCb = pj.onProgress;
                if (pj.nextIndex < pj.items.size()) {
                    preloadItem = pj.items[pj.nextIndex];
                    ++pj.nextIndex;
                }
            } else if (!prewarmTtsQueue_.empty()) {
                // Priority 4: Quiet background pre-warm of short live cues (e.g. "Reverting to click loop")
                songJob = std::move(prewarmTtsQueue_.front());
                prewarmTtsQueue_.pop_front();
            }
        }

        // --- Handle Priority 2: On-demand Guide Cue synthesis ---
        if (cueJob.has_value()) {
            std::error_code ec;
            bool readyOnDisk = fs::exists(cueJob->outWavPath, ec) && fs::file_size(cueJob->outWavPath, ec) > 44;
#if JUCE_MAC || JUCE_LINUX
            if (!readyOnDisk && fs::exists(pythonPath, ec) && fs::exists(scriptPath, ec) &&
                fs::exists(modelPath, ec) && fs::exists(voicesPath, ec)) {
                fs::create_directories(fs::path(cueJob->outWavPath).parent_path(), ec);
                if (kokoroWorker.ensureRunning(pythonPath, scriptPath, modelPath, voicesPath) &&
                    kokoroWorker.synthesizeToWav(cueJob->voiceId, cueJob->outWavPath, cueJob->spokenText, cueJob->mode)) {
                    readyOnDisk = fs::exists(cueJob->outWavPath, ec) && fs::file_size(cueJob->outWavPath, ec) > 44;
                }
            }
#endif
            if (readyOnDisk) {
                onGuideCueSynthesized(*cueJob);
            }
            continue;
        }

        // --- Handle Priority 3: Full Guide Voice Preload ---
        if (preloadItem.has_value()) {
            std::error_code ec;
            bool ok = fs::exists(preloadItem->outWavPath, ec) && fs::file_size(preloadItem->outWavPath, ec) > 44;
            if (!ok) {
                // Reuse already-cached file from tts_cache/guide/<voice>/ if available
                const fs::path cacheHit = diskCacheDir / "guide" / preloadItem->voiceId /
                                          fs::path(preloadItem->outWavPath).filename();
                if (fs::exists(cacheHit, ec) && fs::file_size(cacheHit, ec) > 44) {
                    fs::create_directories(fs::path(preloadItem->outWavPath).parent_path(), ec);
                    fs::copy_file(cacheHit, preloadItem->outWavPath, fs::copy_options::overwrite_existing, ec);
                    ok = !ec && fs::exists(preloadItem->outWavPath, ec);
                }
            }
#if JUCE_MAC || JUCE_LINUX
            if (!ok && fs::exists(pythonPath, ec) && fs::exists(scriptPath, ec) &&
                fs::exists(modelPath, ec) && fs::exists(voicesPath, ec)) {
                fs::create_directories(fs::path(preloadItem->outWavPath).parent_path(), ec);
                if (kokoroWorker.ensureRunning(pythonPath, scriptPath, modelPath, voicesPath) &&
                    kokoroWorker.synthesizeToWav(preloadItem->voiceId, preloadItem->outWavPath,
                                                 preloadItem->spokenText, preloadItem->mode)) {
                    ok = fs::exists(preloadItem->outWavPath, ec) && fs::file_size(preloadItem->outWavPath, ec) > 44;
                }
            }
#endif
            if (ok) {
                onGuideCueSynthesized(*preloadItem);
            }

            const int doneNow = preloadDoneBefore + 1;
            if (preloadProgressCb) {
                preloadProgressCb(doneNow, preloadTotal,
                                  "Preloading " + preloadVoiceId + " (" + std::to_string(doneNow) + "/" +
                                      std::to_string(preloadTotal) + "): " + preloadItem->spokenText);
            }

            std::function<void(bool, const std::string&)> finishCb;
            bool finishedNow = false;
            int totalSucceeded = 0;
            int totalFailed = 0;
            {
                std::lock_guard<std::mutex> lock(ttsMutex_);
                if (activePreloadJob_.has_value()) {
                    if (ok) activePreloadJob_->succeeded++;
                    else activePreloadJob_->failed++;
                    if (activePreloadJob_->nextIndex >= activePreloadJob_->items.size()) {
                        finishedNow = true;
                        totalSucceeded = activePreloadJob_->succeeded;
                        totalFailed = activePreloadJob_->failed;
                        finishCb = std::move(activePreloadJob_->onFinished);
                        activePreloadJob_.reset();
                        guideVoicePreloading_.store(false, std::memory_order_relaxed);
                    }
                }
            }
            if (finishedNow) {
                if (getActiveVoicePack() == preloadVoiceId) {
                    selectVoicePack(preloadVoiceId);
                }
                if (finishCb) {
                    const bool allOk = (totalFailed == 0 && totalSucceeded > 0);
                    const std::string msg = allOk
                        ? ("Preloaded " + std::to_string(totalSucceeded) + " guide cues for " + preloadVoiceId + ".")
                        : ("Preloaded " + std::to_string(totalSucceeded) + " cues (" +
                           std::to_string(totalFailed) + " failed).");
                    finishCb(allOk, msg);
                }
            }
            continue;
        }

        if (!songJob.has_value()) {
            continue;
        }
        const PendingTtsJob& job = *songJob;

        // Skip stale live jobs superseded before synthesis even started
        if (job.playWhenReady && job.generation != guideAnnouncementGen_.load(std::memory_order_acquire)) {
            continue;
        }

        std::shared_ptr<const juce::AudioBuffer<float>> buf;

        // 1. Try local Kokoro neural TTS (checking persistent disk cache first -> <1ms, zero Python launch!)
        if (job.voice != "system") {
            const fs::path cachedWav = diskCacheDir / (sanitizeVoiceFilePrefix(job.voice) + "_" + fnv1a64Hex(job.text) + ".wav");
            std::error_code ec;
            if (fs::exists(cachedWav, ec) && fs::file_size(cachedWav, ec) > 44) {
                buf = loadAndNormalizeGuideWav(cachedWav.string(), job.sampleRate);
            }
#if JUCE_MAC || JUCE_LINUX
            if (!buf && fs::exists(pythonPath, ec) && fs::exists(scriptPath, ec) &&
                fs::exists(modelPath, ec) && fs::exists(voicesPath, ec)) {
                fs::create_directories(diskCacheDir, ec);
                if (kokoroWorker.ensureRunning(pythonPath, scriptPath, modelPath, voicesPath) &&
                    kokoroWorker.synthesizeToWav(job.voice, cachedWav.string(), job.text)) {
                    buf = loadAndNormalizeGuideWav(cachedWav.string(), job.sampleRate);
                }
            }
#endif
        }

        // 2. Graceful fallback to macOS system voice
        if (!buf) {
            buf = synthesizeSystemTtsMonoBuffer(job.text, job.sampleRate);
        }

        if (!buf || buf->getNumSamples() <= 0) {
            continue;
        }

        const std::string cacheKey = job.voice + ":" + job.text + "@" + std::to_string(job.sampleRate);
        {
            std::lock_guard<std::mutex> lock(ttsMutex_);
            if (ttsShuttingDown_) break;
            if (ttsCache_.find(cacheKey) == ttsCache_.end()) {
                ttsCacheOrder_.push_back(cacheKey);
                while (ttsCacheOrder_.size() > kMaxCachedTtsItems) {
                    ttsCache_.erase(ttsCacheOrder_.front());
                    ttsCacheOrder_.pop_front();
                }
            }
            ttsCache_[cacheKey] = buf;
        }

        if (job.playWhenReady && job.generation == guideAnnouncementGen_.load(std::memory_order_acquire)) {
            std::lock_guard<std::mutex> gLock(guideAnnouncementMutex_);
            if (job.generation == guideAnnouncementGen_.load(std::memory_order_acquire)) {
                guideAnnouncementBuffer_ = std::move(buf);
                guideAnnouncementPos_ = 0;
                guideAnnouncementActive_.store(true, std::memory_order_release);
            }
        }
    }
}


} // namespace tracks
