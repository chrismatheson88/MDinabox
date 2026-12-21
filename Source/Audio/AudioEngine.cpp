#include "AudioEngine.h"
#include "../Models/AvailableSections.h"
#include "../Services/AudioAttachmentService.h"
#include "../Services/MidiOutputService.h"
#include <BinaryData.h>
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <future>
#include <iomanip>
#include <set>
#include <sstream>
#include <unordered_set>
#if JUCE_MAC
#include <CoreAudio/AudioHardware.h>
#endif
#if JUCE_MAC || JUCE_LINUX
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace tracks {

#if JUCE_MAC
namespace {

OSStatus mdinaboxCoreAudioPropertyListener(AudioObjectID /*inObjectID*/,
                                           UInt32 /*inNumberAddresses*/,
                                           const AudioObjectPropertyAddress* /*inAddresses*/,
                                           void* inClientData) {
    if (auto* engine = static_cast<AudioEngine*>(inClientData)) {
        engine->triggerAudioDeviceReconcileFromHardware();
    }
    return noErr;
}

int getCoreAudioOutputChannelCount(AudioDeviceID deviceId) {
    AudioObjectPropertyAddress streamCfgAddr {
        kAudioDevicePropertyStreamConfiguration,
        kAudioDevicePropertyScopeOutput,
        static_cast<AudioObjectPropertyElement>(0)
    };
    UInt32 dataSize = 0;
    if (AudioObjectGetPropertyDataSize(deviceId, &streamCfgAddr, 0, nullptr, &dataSize) != noErr || dataSize == 0) {
        return 0;
    }
    std::vector<uint8_t> raw(dataSize, 0);
    if (AudioObjectGetPropertyData(deviceId, &streamCfgAddr, 0, nullptr, &dataSize, raw.data()) != noErr) {
        return 0;
    }
    const auto* abl = reinterpret_cast<const AudioBufferList*>(raw.data());
    int totalChannels = 0;
    for (UInt32 i = 0; i < abl->mNumberBuffers; ++i) {
        totalChannels += static_cast<int>(abl->mBuffers[i].mNumberChannels);
    }
    return totalChannels;
}

AudioDeviceID findCoreAudioOutputDeviceIdByName(const std::string& targetName) {
    if (targetName.empty()) return kAudioObjectUnknown;

    AudioObjectPropertyAddress devicesAddr {
        kAudioHardwarePropertyDevices,
        kAudioObjectPropertyScopeGlobal,
        static_cast<AudioObjectPropertyElement>(0)
    };
    UInt32 dataSize = 0;
    if (AudioObjectGetPropertyDataSize(kAudioObjectSystemObject, &devicesAddr, 0, nullptr, &dataSize) != noErr ||
        dataSize < sizeof(AudioDeviceID)) {
        return kAudioObjectUnknown;
    }

    const size_t count = dataSize / sizeof(AudioDeviceID);
    std::vector<AudioDeviceID> deviceIds(count, kAudioObjectUnknown);
    if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &devicesAddr, 0, nullptr, &dataSize, deviceIds.data()) != noErr) {
        return kAudioObjectUnknown;
    }

    // Match JUCE's CoreAudioIODeviceType enumeration & duplicate disambiguation exactly
    juce::StringArray outputNames;
    std::vector<AudioDeviceID> outputIds;
    outputIds.reserve(count);

    AudioObjectPropertyAddress nameAddr {
        kAudioDevicePropertyDeviceNameCFString,
        kAudioObjectPropertyScopeWildcard,
        static_cast<AudioObjectPropertyElement>(0)
    };

    for (AudioDeviceID devId : deviceIds) {
        if (devId == kAudioObjectUnknown) continue;
        if (getCoreAudioOutputChannelCount(devId) <= 0) continue;

        CFStringRef cfName = nullptr;
        UInt32 nameSize = sizeof(cfName);
        if (AudioObjectGetPropertyData(devId, &nameAddr, 0, nullptr, &nameSize, &cfName) == noErr && cfName != nullptr) {
            const juce::String jName = juce::String::fromCFString(cfName);
            CFRelease(cfName);
            outputNames.add(jName);
            outputIds.push_back(devId);
        }
    }

    outputNames.appendNumbersToDuplicates(false, true);

    const juce::String wanted = juce::String::fromUTF8(targetName.c_str());
    for (int i = 0; i < outputNames.size(); ++i) {
        if (outputNames[i] == wanted) {
            return outputIds[static_cast<size_t>(i)];
        }
    }
    return kAudioObjectUnknown;
}

bool resolveCoreAudioHogModeAddress(AudioDeviceID deviceId, AudioObjectPropertyAddress& outAddr) {
    if (deviceId == kAudioObjectUnknown) return false;
    const AudioObjectPropertyScope scopes[2] = {
        kAudioDevicePropertyScopeOutput,
        kAudioObjectPropertyScopeGlobal
    };
    for (AudioObjectPropertyScope scope : scopes) {
        AudioObjectPropertyAddress candidate {
            kAudioDevicePropertyHogMode,
            scope,
            static_cast<AudioObjectPropertyElement>(0)
        };
        if (!AudioObjectHasProperty(deviceId, &candidate)) continue;
        Boolean settable = false;
        if (AudioObjectIsPropertySettable(deviceId, &candidate, &settable) == noErr && settable) {
            outAddr = candidate;
            return true;
        }
    }
    return false;
}

AudioEngine::ExclusiveOutputStatus acquireCoreAudioHogMode(AudioDeviceID deviceId, AudioObjectPropertyScope& outScope) {
    AudioObjectPropertyAddress addr{};
    if (!resolveCoreAudioHogModeAddress(deviceId, addr)) {
        return AudioEngine::ExclusiveOutputStatus::Unsupported;
    }

    const pid_t selfPid = getpid();
    pid_t currentOwner = -1;
    UInt32 pidSize = sizeof(pid_t);
    if (AudioObjectGetPropertyData(deviceId, &addr, 0, nullptr, &pidSize, &currentOwner) == noErr) {
        if (currentOwner == selfPid) {
            outScope = addr.mScope;
            return AudioEngine::ExclusiveOutputStatus::Active;
        }
        if (currentOwner != -1 && currentOwner != selfPid) {
            return AudioEngine::ExclusiveOutputStatus::BusyByOtherApp;
        }
    }

    pid_t desiredOwner = selfPid;
    OSStatus setStatus = AudioObjectSetPropertyData(deviceId, &addr, 0, nullptr, sizeof(pid_t), &desiredOwner);
    if (setStatus != noErr) {
        return AudioEngine::ExclusiveOutputStatus::Unsupported;
    }

    pid_t verifiedOwner = -1;
    pidSize = sizeof(pid_t);
    if (AudioObjectGetPropertyData(deviceId, &addr, 0, nullptr, &pidSize, &verifiedOwner) == noErr &&
        verifiedOwner == selfPid) {
        outScope = addr.mScope;
        return AudioEngine::ExclusiveOutputStatus::Active;
    }
    return AudioEngine::ExclusiveOutputStatus::Unsupported;
}

void releaseCoreAudioHogMode(AudioDeviceID deviceId, AudioObjectPropertyScope scope) {
    if (deviceId == kAudioObjectUnknown) return;
    AudioObjectPropertyAddress addr {
        kAudioDevicePropertyHogMode,
        scope,
        static_cast<AudioObjectPropertyElement>(0)
    };
    if (!AudioObjectHasProperty(deviceId, &addr)) return;

    const pid_t selfPid = getpid();
    pid_t currentOwner = -1;
    UInt32 pidSize = sizeof(pid_t);
    if (AudioObjectGetPropertyData(deviceId, &addr, 0, nullptr, &pidSize, &currentOwner) == noErr &&
        currentOwner == selfPid) {
        pid_t released = -1;
        AudioObjectSetPropertyData(deviceId, &addr, 0, nullptr, sizeof(pid_t), &released);
    }
}

} // namespace
#endif

AudioEngine::AudioEngine(bool openAudioDevice)
    : openAudioDevice_(openAudioDevice) {
    formatManager_.registerBasicFormats();

    if (openAudioDevice_) {
        deviceManager_.initialiseWithDefaultDevices(0, 32);
        deviceManager_.addAudioCallback(this);
        deviceManager_.addChangeListener(this);
        installCoreAudioDeviceListeners();
        reconcileAudioOutputDevice(false);
    }

    auto* curDev = openAudioDevice ? deviceManager_.getCurrentAudioDevice() : nullptr;
    const double initialSr = (curDev && curDev->getCurrentSampleRate() > 1.0) ? curDev->getCurrentSampleRate() : 44100.0;
    currentSampleRate_.store(initialSr, std::memory_order_relaxed);
    int chCount = curDev ? curDev->getActiveOutputChannels().countNumberOfSetBits() : 2;
    chCount = std::max(1, chCount);
    currentOutputChannels_.store(chCount, std::memory_order_relaxed);

    activePeakChannels_.store(std::min(chCount, kMaxMeterChannels), std::memory_order_relaxed);
    for (auto& p : outputPeaksAtomic_) p.store(0.0f, std::memory_order_relaxed);
    metronome_.prepare(initialSr);
    outputLimiter_.prepare(initialSr);
    metronome_.setGuideGain(kGuideGainBoost);
    renderScratchBuffer_.setSize(chCount, 2048);
    crossfadeScratchBuffer_.setSize(chCount, 2048);
    pitchInScratch_.setSize(2, 8192);
    pitchOutScratch_.setSize(2, 4096);
    pitchPrimeInScratch_.setSize(2, 32768);
    pitchPrimeOutScratch_.setSize(2, 32768);

    loadEmbeddedAssets();
    loaderThread_ = std::thread([this]() { loaderLoop(); });
    streamerThread_ = std::thread([this]() { streamerLoop(); });
    ttsThread_ = std::thread([this]() { ttsWorkerLoop(); });
    if (openAudioDevice_) {
        prewarmGuideText(kGoToClickAnnouncement);
    }
}

AudioEngine::~AudioEngine() {
    if (aliveFlag_) {
        aliveFlag_->store(false, std::memory_order_release);
    }
    removeCoreAudioDeviceListeners();
    deviceManager_.removeChangeListener(this);
    cancelPendingUpdate();
    {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        shuttingDown_ = true;
        preloadQueue_.clear();
    }
    loaderCv_.notify_all();
    {
        std::lock_guard<std::mutex> sLock(streamControlMutex_);
        streamerShuttingDown_ = true;
        activeStreamTracks_.clear();
    }
    streamerCv_.notify_all();
    {
        std::lock_guard<std::mutex> tLock(ttsMutex_);
        ttsShuttingDown_ = true;
        pendingTtsJob_.reset();
        guideCueQueue_.clear();
        queuedGuideCuePaths_.clear();
        activePreloadJob_.reset();
    }
    ttsCv_.notify_all();
    if (loaderThread_.joinable()) {
        loaderThread_.join();
    }
    if (streamerThread_.joinable()) {
        streamerThread_.join();
    }
    if (ttsThread_.joinable()) {
        ttsThread_.join();
    }
    stopAnchorPreview(true);
    releaseExclusiveOutputLock();
    deviceManager_.removeAudioCallback(this);
}

void AudioEngine::setTransitionConfig(SongTransitionMode mode, int crossfadeBars, bool hasNextSong) {
    transitionModeAtomic_.store(static_cast<int>(mode), std::memory_order_relaxed);
    transitionCrossfadeBarsAtomic_.store(clampCrossfadeBars(crossfadeBars), std::memory_order_relaxed);
    hasNextSongAtomic_.store(hasNextSong, std::memory_order_relaxed);
}

void AudioEngine::handleAsyncUpdate() {
    if (pendingDeviceReconcile_.exchange(false, std::memory_order_acq_rel)) {
        reconcileAudioOutputDevice(false);
        scheduleDelayedDeviceReconcile();
    }
    if (pendingFadeStopCleanup_.exchange(false, std::memory_order_acq_rel)) {
        bool keepStartPrefetch = false;
        {
            std::lock_guard<std::mutex> lock(audioMutex_);
            if (!isPlaying_.load()) {
                for (auto& t : loadedTracks_) {
                    if (t.stream) t.stream->trimToIntroOnly();
                }
                if (selectedStartSectionIndex_ >= 0) {
                    updateSectionPrefetchLocked(selectedStartSectionIndex_);
                    keepStartPrefetch = true;
                } else if (selectedStartAudioBar_ >= 0) {
                    updateBarPrefetchLocked(metronome_.getPrependedCountBars() + selectedStartAudioBar_);
                    keepStartPrefetch = true;
                }
                syncActiveStreamsLocked(false);
            }
        }
        if (!isPlaying_.load()) {
            notifyStreamer(!keepStartPrefetch);
        }
    }
    if (pendingGoToClickNotify_.exchange(false, std::memory_order_acq_rel)) {
        int bpm = 120;
        std::string sig = "4/4";
        {
            std::lock_guard<std::mutex> lock(audioMutex_);
            bpm = revertedClickLoopBpm_;
            sig = revertedClickLoopTimeSig_;
            for (auto& t : loadedTracks_) {
                if (t.stream) t.stream->trimToIntroOnly();
            }
            syncActiveStreamsLocked(false);
        }
        notifyStreamer(true);
        if (onRevertedToClickLoop) {
            onRevertedToClickLoop(bpm, sig);
        }
    }
    const int raw = pendingTransitionTrigger_.exchange(0, std::memory_order_acq_rel);
    if (raw != 0 && onSongTransitionTriggered) {
        onSongTransitionTriggered(static_cast<TransitionTrigger>(raw));
    }
}

void AudioEngine::clearCrossfadeOutLocked() {
    crossfadeOut_.active = false;
    crossfadeOut_.tracks.clear();
    crossfadeOut_.stretchBuses.clear();
    crossfadeOut_.maxSongLengthFrames = 0;
    crossfadeOut_.outTrackPos = 0;
    crossfadeOut_.elapsedSamples = 0;
    crossfadeOut_.totalFadeSamples = 0;
}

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

std::string AudioEngine::resolveOutputDeviceSelection(bool followSystemDefault,
                                                      const std::string& preferredDeviceName,
                                                      const std::vector<std::string>& availableOutputDevices,
                                                      const std::string& systemDefaultDeviceName) {
    if (availableOutputDevices.empty()) {
        return {};
    }

    auto isAvailable = [&](const std::string& name) {
        return !name.empty() &&
               std::find(availableOutputDevices.begin(), availableOutputDevices.end(), name) != availableOutputDevices.end();
    };

    const std::string systemFallback = isAvailable(systemDefaultDeviceName)
                                           ? systemDefaultDeviceName
                                           : availableOutputDevices.front();

    if (followSystemDefault || preferredDeviceName.empty() || preferredDeviceName == kSystemDefaultDeviceId) {
        return systemFallback;
    }

    if (isAvailable(preferredDeviceName)) {
        return preferredDeviceName;
    }

    // Preferred device was disconnected — fall back cleanly to macOS system default output
    return systemFallback;
}

void AudioEngine::installCoreAudioDeviceListeners() {
#if JUCE_MAC
    if (!openAudioDevice_ || coreAudioListenersInstalled_) return;
    AudioObjectPropertyAddress devicesAddr {
        kAudioHardwarePropertyDevices,
        kAudioObjectPropertyScopeGlobal,
        static_cast<AudioObjectPropertyElement>(0)
    };
    AudioObjectPropertyAddress defaultOutAddr {
        kAudioHardwarePropertyDefaultOutputDevice,
        kAudioObjectPropertyScopeGlobal,
        static_cast<AudioObjectPropertyElement>(0)
    };
    AudioObjectAddPropertyListener(kAudioObjectSystemObject, &devicesAddr, mdinaboxCoreAudioPropertyListener, this);
    AudioObjectAddPropertyListener(kAudioObjectSystemObject, &defaultOutAddr, mdinaboxCoreAudioPropertyListener, this);
    coreAudioListenersInstalled_ = true;
#endif
}

void AudioEngine::removeCoreAudioDeviceListeners() {
#if JUCE_MAC
    if (!coreAudioListenersInstalled_) return;
    AudioObjectPropertyAddress devicesAddr {
        kAudioHardwarePropertyDevices,
        kAudioObjectPropertyScopeGlobal,
        static_cast<AudioObjectPropertyElement>(0)
    };
    AudioObjectPropertyAddress defaultOutAddr {
        kAudioHardwarePropertyDefaultOutputDevice,
        kAudioObjectPropertyScopeGlobal,
        static_cast<AudioObjectPropertyElement>(0)
    };
    AudioObjectRemovePropertyListener(kAudioObjectSystemObject, &devicesAddr, mdinaboxCoreAudioPropertyListener, this);
    AudioObjectRemovePropertyListener(kAudioObjectSystemObject, &defaultOutAddr, mdinaboxCoreAudioPropertyListener, this);
    coreAudioListenersInstalled_ = false;
#endif
}

void AudioEngine::triggerAudioDeviceReconcileFromHardware() {
    if (!openAudioDevice_) return;
    pendingDeviceReconcile_.store(true, std::memory_order_release);
    triggerAsyncUpdate();
}

void AudioEngine::changeListenerCallback(juce::ChangeBroadcaster* source) {
    if (source != &deviceManager_ || !openAudioDevice_ || reconcilingAudioDevice_) {
        return;
    }
    pendingDeviceReconcile_.store(true, std::memory_order_release);
    triggerAsyncUpdate();
}

void AudioEngine::scheduleDelayedDeviceReconcile() {
    if (!openAudioDevice_) return;
    if (delayedReconcileScheduled_.exchange(true, std::memory_order_acq_rel)) {
        return;
    }
    auto alive = aliveFlag_;
    juce::Timer::callAfterDelay(350, [this, alive]() {
        if (!alive || !alive->load(std::memory_order_acquire)) return;
        delayedReconcileScheduled_.store(false, std::memory_order_release);
        reconcileAudioOutputDevice(false);
    });
}

std::string AudioEngine::getSystemDefaultOutputDeviceName() {
    auto* currentDeviceType = deviceManager_.getCurrentDeviceTypeObject();
    if (!currentDeviceType) return {};
    currentDeviceType->scanForDevices();
    auto deviceNames = currentDeviceType->getDeviceNames(false);
    const int defIdx = currentDeviceType->getDefaultDeviceIndex(false);
    if (defIdx >= 0 && defIdx < deviceNames.size()) {
        return deviceNames[defIdx].toStdString();
    }
    return deviceNames.isEmpty() ? std::string{} : deviceNames[0].toStdString();
}

std::string AudioEngine::getCurrentOutputDeviceName() const {
    auto* curDev = deviceManager_.getCurrentAudioDevice();
    if (curDev != nullptr && curDev->isOpen()) {
        return curDev->getName().toStdString();
    }
    return {};
}

bool AudioEngine::isFollowingSystemDefaultOutput() const {
    std::lock_guard<std::mutex> lock(deviceStateMutex_);
    return followSystemDefaultOutput_;
}

std::string AudioEngine::getPreferredOutputDeviceName() const {
    std::lock_guard<std::mutex> lock(deviceStateMutex_);
    return preferredOutputDeviceName_;
}

void AudioEngine::setFollowSystemDefaultOutput(bool follow) {
    {
        std::lock_guard<std::mutex> lock(deviceStateMutex_);
        followSystemDefaultOutput_ = follow;
        if (follow) {
            preferredOutputDeviceName_.clear();
        }
    }
    if (openAudioDevice_) {
        reconcileAudioOutputDevice(true);
    }
}

void AudioEngine::releaseExclusiveOutputLock() {
    uint32_t prevId = 0;
    uint32_t prevScope = 0;
    {
        std::lock_guard<std::mutex> lock(deviceStateMutex_);
        prevId = hoggedAudioDeviceId_;
        prevScope = hoggedAudioScope_;
        hoggedAudioDeviceId_ = 0;
        hoggedAudioScope_ = 0;
        hoggedAudioDeviceName_.clear();
    }
#if JUCE_MAC
    if (openAudioDevice_ && prevId != 0 && prevId != kAudioObjectUnknown) {
        releaseCoreAudioHogMode(static_cast<AudioDeviceID>(prevId),
                                static_cast<AudioObjectPropertyScope>(prevScope));
    }
#else
    (void)prevId;
    (void)prevScope;
#endif
}

AudioEngine::ExclusiveOutputStatus AudioEngine::applyExclusiveOutputToCurrentDevice(bool notifyIfChanged) {
    bool wantExclusive = false;
    ExclusiveOutputStatus prevStatus = ExclusiveOutputStatus::Off;
    std::string prevHoggedName;
    uint32_t prevHoggedId = 0;
    {
        std::lock_guard<std::mutex> lock(deviceStateMutex_);
        wantExclusive = exclusiveOutputEnabled_;
        prevStatus = exclusiveOutputStatus_;
        prevHoggedName = hoggedAudioDeviceName_;
        prevHoggedId = hoggedAudioDeviceId_;
    }

    if (!wantExclusive) {
        releaseExclusiveOutputLock();
        {
            std::lock_guard<std::mutex> lock(deviceStateMutex_);
            exclusiveOutputStatus_ = ExclusiveOutputStatus::Off;
        }
        if (notifyIfChanged && prevStatus != ExclusiveOutputStatus::Off && onAudioDeviceChanged) {
            onAudioDeviceChanged();
        }
        return ExclusiveOutputStatus::Off;
    }

    if (!openAudioDevice_) {
        // Headless test mode: simulate Active without touching macOS hardware
        {
            std::lock_guard<std::mutex> lock(deviceStateMutex_);
            exclusiveOutputStatus_ = ExclusiveOutputStatus::Active;
        }
        if (notifyIfChanged && prevStatus != ExclusiveOutputStatus::Active && onAudioDeviceChanged) {
            onAudioDeviceChanged();
        }
        return ExclusiveOutputStatus::Active;
    }

    const std::string activeName = getCurrentOutputDeviceName();
    if (activeName.empty()) {
        releaseExclusiveOutputLock();
        {
            std::lock_guard<std::mutex> lock(deviceStateMutex_);
            exclusiveOutputStatus_ = ExclusiveOutputStatus::NoDevice;
        }
        if (notifyIfChanged && prevStatus != ExclusiveOutputStatus::NoDevice && onAudioDeviceChanged) {
            onAudioDeviceChanged();
        }
        return ExclusiveOutputStatus::NoDevice;
    }

    ExclusiveOutputStatus nextStatus = ExclusiveOutputStatus::Unsupported;
#if JUCE_MAC
    const AudioDeviceID devId = findCoreAudioOutputDeviceIdByName(activeName);
    if (prevHoggedId != 0 && (prevHoggedId != static_cast<uint32_t>(devId) || prevHoggedName != activeName)) {
        releaseExclusiveOutputLock();
    }

    if (devId == kAudioObjectUnknown) {
        nextStatus = ExclusiveOutputStatus::Unsupported;
    } else {
        AudioObjectPropertyScope acquiredScope = kAudioDevicePropertyScopeOutput;
        nextStatus = acquireCoreAudioHogMode(devId, acquiredScope);
        if (nextStatus == ExclusiveOutputStatus::Active) {
            {
                std::lock_guard<std::mutex> lock(deviceStateMutex_);
                hoggedAudioDeviceId_ = static_cast<uint32_t>(devId);
                hoggedAudioScope_ = static_cast<uint32_t>(acquiredScope);
                hoggedAudioDeviceName_ = activeName;
            }
            if (auto* curDev = deviceManager_.getCurrentAudioDevice();
                curDev != nullptr && (!curDev->isOpen() || !curDev->isPlaying())) {
                scheduleDelayedDeviceReconcile();
            }
        }
    }
#else
    (void)prevHoggedName;
    (void)prevHoggedId;
    nextStatus = ExclusiveOutputStatus::Unsupported;
#endif

    {
        std::lock_guard<std::mutex> lock(deviceStateMutex_);
        exclusiveOutputStatus_ = nextStatus;
    }
    if (notifyIfChanged && nextStatus != prevStatus && onAudioDeviceChanged) {
        onAudioDeviceChanged();
    }
    return nextStatus;
}

bool AudioEngine::setExclusiveOutputEnabled(bool enabled) {
    bool wasEnabled = false;
    {
        std::lock_guard<std::mutex> lock(deviceStateMutex_);
        wasEnabled = exclusiveOutputEnabled_;
        exclusiveOutputEnabled_ = enabled;
    }
    const ExclusiveOutputStatus status = applyExclusiveOutputToCurrentDevice(false);
    if ((wasEnabled != enabled || status != ExclusiveOutputStatus::Off) && onAudioDeviceChanged) {
        onAudioDeviceChanged();
    }
    return !enabled || (status == ExclusiveOutputStatus::Active);
}

bool AudioEngine::isExclusiveOutputEnabled() const {
    std::lock_guard<std::mutex> lock(deviceStateMutex_);
    return exclusiveOutputEnabled_;
}

bool AudioEngine::isExclusiveOutputActive() const {
    std::lock_guard<std::mutex> lock(deviceStateMutex_);
    return exclusiveOutputEnabled_ && exclusiveOutputStatus_ == ExclusiveOutputStatus::Active;
}

AudioEngine::ExclusiveOutputStatus AudioEngine::getExclusiveOutputStatus() const {
    std::lock_guard<std::mutex> lock(deviceStateMutex_);
    return exclusiveOutputStatus_;
}

std::string AudioEngine::getExclusiveOutputStatusText() const {
    std::lock_guard<std::mutex> lock(deviceStateMutex_);
    if (!exclusiveOutputEnabled_) {
        return "Off - macOS alerts and other apps can share this output.";
    }
    switch (exclusiveOutputStatus_) {
        case ExclusiveOutputStatus::Active:
            return "Active (CoreAudio Hog Mode) - System alerts and other apps are blocked on this output.";
        case ExclusiveOutputStatus::NoDevice:
            return "Armed - will lock output exclusively once an audio device connects.";
        case ExclusiveOutputStatus::BusyByOtherApp:
            return "Another app currently holds exclusive control of this output device.";
        case ExclusiveOutputStatus::Unsupported:
            return "Not supported by this output device - macOS may still play alerts here.";
        case ExclusiveOutputStatus::Off:
        default:
            return "Off - macOS alerts and other apps can share this output.";
    }
}

bool AudioEngine::checkForAudioDeviceChanges(bool forceNotify) {
    if (!openAudioDevice_) return false;
    return reconcileAudioOutputDevice(forceNotify);
}

bool AudioEngine::openOutputDeviceByName(const std::string& deviceName, int preferredChannels) {
    if (!openAudioDevice_ || deviceName.empty()) return false;

    auto* currentDeviceType = deviceManager_.getCurrentDeviceTypeObject();
    if (!currentDeviceType) return false;
    currentDeviceType->scanForDevices();

    auto deviceNames = currentDeviceType->getDeviceNames(false);
    bool exists = false;
    for (int i = 0; i < deviceNames.size(); ++i) {
        if (deviceNames[i].toStdString() == deviceName) {
            exists = true;
            break;
        }
    }
    if (!exists) return false;

    if (auto* curDev = deviceManager_.getCurrentAudioDevice();
        curDev != nullptr && curDev->isOpen() && curDev->isPlaying() &&
        curDev->getName().toStdString() == deviceName) {
        int activeCh = curDev->getActiveOutputChannels().countNumberOfSetBits();
        if (activeCh <= 0) {
            activeCh = curDev->getOutputChannelNames().size();
        }
        currentOutputChannels_.store(std::max(1, activeCh), std::memory_order_relaxed);
        applyExclusiveOutputToCurrentDevice(false);
        return true;
    }

    // Release exclusive Hog Mode on any previous device before switching outputs
    releaseExclusiveOutputLock();

    auto tryOpen = [&](bool useDefaultChannels) -> bool {
        juce::AudioDeviceManager::AudioDeviceSetup setup;
        deviceManager_.getAudioDeviceSetup(setup);
        setup.inputDeviceName.clear();
        setup.useDefaultInputChannels = false;
        setup.inputChannels.clear();
        setup.outputDeviceName = deviceName;
        // Let CoreAudio select the new device's native sample rate and buffer size
        setup.sampleRate = 0;
        setup.bufferSize = 0;
        setup.useDefaultOutputChannels = useDefaultChannels;
        setup.outputChannels.clear();
        if (!useDefaultChannels) {
            for (int ch = 0; ch < preferredChannels; ++ch) {
                setup.outputChannels.setBit(ch);
            }
        }
        auto error = deviceManager_.setAudioDeviceSetup(setup, true);
        auto* dev = deviceManager_.getCurrentAudioDevice();
        if (error.isEmpty() && dev != nullptr && dev->isOpen()) {
            int activeCh = dev->getActiveOutputChannels().countNumberOfSetBits();
            if (activeCh <= 0) {
                activeCh = dev->getOutputChannelNames().size();
            }
            currentOutputChannels_.store(std::max(1, activeCh), std::memory_order_relaxed);
            applyExclusiveOutputToCurrentDevice(false);
            return true;
        }
        return false;
    };

    if (tryOpen(false)) return true;
    return tryOpen(true);
}

bool AudioEngine::reconcileAudioOutputDevice(bool forceNotify) {
    if (!openAudioDevice_ || reconcilingAudioDevice_) {
        return false;
    }

    reconcilingAudioDevice_ = true;
    struct ReconcileGuard {
        bool& flag;
        ~ReconcileGuard() { flag = false; }
    } guard{ reconcilingAudioDevice_ };

    auto* currentDeviceType = deviceManager_.getCurrentDeviceTypeObject();
    if (!currentDeviceType) {
        return false;
    }

    currentDeviceType->scanForDevices();
    auto juceNames = currentDeviceType->getDeviceNames(false);
    std::vector<std::string> availableNames;
    availableNames.reserve(static_cast<size_t>(juceNames.size()));
    for (int i = 0; i < juceNames.size(); ++i) {
        availableNames.push_back(juceNames[i].toStdString());
    }

    const int defIdx = currentDeviceType->getDefaultDeviceIndex(false);
    const std::string sysDefaultName =
        (defIdx >= 0 && defIdx < static_cast<int>(availableNames.size()))
            ? availableNames[static_cast<size_t>(defIdx)]
            : (availableNames.empty() ? std::string{} : availableNames.front());

    bool followSystem = true;
    std::string preferredName;
    {
        std::lock_guard<std::mutex> lock(deviceStateMutex_);
        followSystem = followSystemDefaultOutput_;
        preferredName = preferredOutputDeviceName_;
    }

    auto* curDev = deviceManager_.getCurrentAudioDevice();
    const std::string curActiveName = (curDev != nullptr && curDev->isOpen()) ? curDev->getName().toStdString() : "";
    const bool curStillPresent = !curActiveName.empty() &&
                                 std::find(availableNames.begin(), availableNames.end(), curActiveName) != availableNames.end();
    const bool curHealthy = (curDev != nullptr && curDev->isOpen() && curDev->isPlaying() && curStillPresent);

    const std::string desiredName =
        resolveOutputDeviceSelection(followSystem, preferredName, availableNames, sysDefaultName);

    if (!desiredName.empty() && (!curHealthy || curActiveName != desiredName)) {
        bool opened = openOutputDeviceByName(desiredName, 32);
        if (!opened && !sysDefaultName.empty() && sysDefaultName != desiredName) {
            opened = openOutputDeviceByName(sysDefaultName, 32);
        }
        if (!opened) {
            for (const auto& candidate : availableNames) {
                if (candidate == desiredName || candidate == sysDefaultName) continue;
                if (openOutputDeviceByName(candidate, 32)) {
                    opened = true;
                    break;
                }
            }
        }
        if (!opened) {
            scheduleDelayedDeviceReconcile();
        }
    } else if (desiredName.empty() && curDev != nullptr) {
        releaseExclusiveOutputLock();
        deviceManager_.closeAudioDevice();
    }

    const ExclusiveOutputStatus prevExclusiveStatus = getExclusiveOutputStatus();
    const ExclusiveOutputStatus newExclusiveStatus = applyExclusiveOutputToCurrentDevice(false);

    auto* finalDev = deviceManager_.getCurrentAudioDevice();
    const std::string newActiveName =
        (finalDev != nullptr && finalDev->isOpen()) ? finalDev->getName().toStdString() : "";
    int newActiveCh = currentOutputChannels_.load(std::memory_order_relaxed);
    if (finalDev != nullptr && finalDev->isOpen()) {
        int activeCh = finalDev->getActiveOutputChannels().countNumberOfSetBits();
        if (activeCh <= 0) {
            activeCh = finalDev->getOutputChannelNames().size();
        }
        newActiveCh = std::max(1, activeCh);
        currentOutputChannels_.store(newActiveCh, std::memory_order_relaxed);
    }

    bool changed = forceNotify || (newExclusiveStatus != prevExclusiveStatus);
    {
        std::lock_guard<std::mutex> lock(deviceStateMutex_);
        if (availableNames != lastKnownOutputDevices_ ||
            sysDefaultName != lastKnownSystemDefaultDevice_ ||
            newActiveName != lastActiveOutputDeviceName_ ||
            newActiveCh != lastActiveOutputChannels_) {
            lastKnownOutputDevices_ = availableNames;
            lastKnownSystemDefaultDevice_ = sysDefaultName;
            lastActiveOutputDeviceName_ = newActiveName;
            lastActiveOutputChannels_ = newActiveCh;
            changed = true;
        }
    }

    if (changed && onAudioDeviceChanged) {
        onAudioDeviceChanged();
    }
    return changed;
}

std::vector<AudioDeviceInfo> AudioEngine::getAvailableOutputDevices() {
    std::vector<AudioDeviceInfo> result;
    auto* currentDeviceType = deviceManager_.getCurrentDeviceTypeObject();
    if (!currentDeviceType) return result;

    currentDeviceType->scanForDevices();
    auto deviceNames = currentDeviceType->getDeviceNames(false); // output devices

    int currentIndex = 0;
    auto* curDev = deviceManager_.getCurrentAudioDevice();
    std::string activeName = (curDev != nullptr && curDev->isOpen()) ? curDev->getName().toStdString() : "";

    for (int i = 0; i < deviceNames.size(); ++i) {
        AudioDeviceInfo info;
        info.index = currentIndex++;
        info.name = deviceNames[i].toStdString();
        info.isDefault = (info.name == activeName);

        // Query max channels if possible
        info.maxOutputChannels = 8;
        info.maxInputChannels = 0;
        result.push_back(info);
    }
    return result;
}

bool AudioEngine::selectOutputDevice(const std::string& deviceName, int preferredChannels) {
    if (deviceName.empty() || deviceName == kSystemDefaultDeviceId) {
        setFollowSystemDefaultOutput(true);
        return isAudioDeviceOpen();
    }

    {
        std::lock_guard<std::mutex> lock(deviceStateMutex_);
        followSystemDefaultOutput_ = false;
        preferredOutputDeviceName_ = deviceName;
    }

    if (!openAudioDevice_) {
        return true;
    }

    reconcilingAudioDevice_ = true;
    bool opened = openOutputDeviceByName(deviceName, preferredChannels);
    reconcilingAudioDevice_ = false;

    if (!opened) {
        // Preferred device couldn't be opened — auto-failover to macOS system default instead of staying stuck
        reconcileAudioOutputDevice(true);
        return false;
    }

    reconcileAudioOutputDevice(true);
    return true;
}

std::vector<std::string> AudioEngine::extractTrackPaths(const Song& song) {
    std::vector<std::string> paths;
    paths.reserve(song.tracks.size());
    for (const auto& t : song.tracks) {
        if (!t.filePath.empty()) {
            paths.push_back(AudioAttachmentService::resolveTrackPath(t.filePath));
        }
    }
    return paths;
}

std::vector<float> AudioEngine::computeWaveformPeaks(const std::vector<LoadedTrack>& tracks, int64_t maxLengthFrames) {
    constexpr int kNumBins = StreamingAudioTrack::kWaveformBins;
    std::vector<float> peaks;

    if (!tracks.empty() && maxLengthFrames > 0) {
        peaks.assign(kNumBins, 0.0f);
        float globalMax = 0.0f;

        for (int b = 0; b < kNumBins; ++b) {
            const double binStartFrac = static_cast<double>(b) / static_cast<double>(kNumBins);
            const double binEndFrac = static_cast<double>(b + 1) / static_cast<double>(kNumBins);
            float sum = 0.0f;
            for (const auto& lt : tracks) {
                if (lt.track.muted || !lt.stream) continue;
                const int64_t trackLen = lt.stream->getTotalSamples();
                if (trackLen <= 0) continue;

                const double startF = binStartFrac * static_cast<double>(maxLengthFrames);
                if (startF >= static_cast<double>(trackLen)) continue;

                const double endF = std::min(static_cast<double>(trackLen), binEndFrac * static_cast<double>(maxLengthFrames));
                const int tb0 = std::clamp(static_cast<int>(std::floor((startF / static_cast<double>(trackLen)) * kNumBins)), 0, kNumBins - 1);
                const int tb1 = std::clamp(static_cast<int>(std::floor(((endF - 1.0) / static_cast<double>(trackLen)) * kNumBins)), tb0, kNumBins - 1);
                float trackPeak = 0.0f;
                for (int tb = tb0; tb <= tb1; ++tb) {
                    trackPeak = std::max(trackPeak, lt.stream->getWaveformBin(tb));
                }
                sum += trackPeak * lt.track.gain;
            }
            peaks[static_cast<size_t>(b)] = sum;
            globalMax = std::max(globalMax, sum);
        }

        if (globalMax > 1e-5f) {
            const float invScale = 1.0f / std::max(0.05f, globalMax);
            for (float& p : peaks) {
                p = std::clamp(p * invScale, 0.0f, 1.0f);
            }
        }
    }

    return peaks;
}

std::shared_ptr<AudioEngine::CachedSongAudio> AudioEngine::decodeSongAudio(const Song& song, double targetSampleRate) {
    auto cached = std::make_shared<CachedSongAudio>();
    cached->songId = song.id.value_or(-1);
    cached->sampleRate = (targetSampleRate > 1.0) ? targetSampleRate : 44100.0;
    cached->trackPaths = extractTrackPaths(song);

    // Index stems & decode only Chunk 0 (~256 KB/stem, resampled to device sample rate if needed)
    // + 512-bin waveform peaks in parallel. Remaining chunks stream on demand via streamerThread_.
    std::vector<SongTrack> validTracks;
    for (const auto& t : song.tracks) {
        if (!t.filePath.empty()) {
            validTracks.push_back(t);
        }
    }

    const size_t maxConcurrent = std::max<size_t>(1, std::min<size_t>(4, std::thread::hardware_concurrency()));
    std::vector<std::shared_ptr<StreamingAudioTrack>> streams(validTracks.size());

    for (size_t offset = 0; offset < validTracks.size(); offset += maxConcurrent) {
        size_t batchEnd = std::min(validTracks.size(), offset + maxConcurrent);
        std::vector<std::future<std::shared_ptr<StreamingAudioTrack>>> futures;
        futures.reserve(batchEnd - offset);

        for (size_t i = offset; i < batchEnd; ++i) {
            std::string path = AudioAttachmentService::resolveTrackPath(validTracks[i].filePath);
            double sr = cached->sampleRate;
            futures.push_back(std::async(std::launch::async, [path, sr]() {
                return StreamingAudioTrack::createFromFile(path, sr);
            }));
        }

        for (size_t i = offset; i < batchEnd; ++i) {
            streams[i] = futures[i - offset].get();
        }
    }

    for (size_t i = 0; i < validTracks.size(); ++i) {
        if (streams[i] && streams[i]->getTotalSamples() > 0) {
            LoadedTrack lt;
            lt.track = validTracks[i];
            lt.stream = std::move(streams[i]);
            lt.position = 0;
            cached->maxLengthFrames = std::max(cached->maxLengthFrames, lt.stream->getTotalSamples());
            cached->tracks.push_back(std::move(lt));
        }
    }

    cached->waveformPeaks = computeWaveformPeaks(cached->tracks, cached->maxLengthFrames);
    return cached;
}

void AudioEngine::applyCachedAudio(const std::shared_ptr<CachedSongAudio>& cached, const Song* overrideSettings) {
    {
        std::lock_guard<std::mutex> lock(audioMutex_);
        loadedTracks_.clear();
        maxSongLengthFrames_ = 0;

        if (cached) {
            loadedTracks_.reserve(cached->tracks.size());
            std::vector<const SongTrack*> overrideFileTracks;
            if (overrideSettings) {
                overrideFileTracks.reserve(overrideSettings->tracks.size());
                for (const auto& ov : overrideSettings->tracks) {
                    if (!ov.filePath.empty()) {
                        overrideFileTracks.push_back(&ov);
                    }
                }
            }
            for (size_t i = 0; i < cached->tracks.size(); ++i) {
                const auto& srcTrack = cached->tracks[i];
                LoadedTrack lt;
                lt.track = srcTrack.track;
                if (i < overrideFileTracks.size() && overrideFileTracks[i] != nullptr) {
                    const SongTrack& ov = *overrideFileTracks[i];
                    lt.track.gain = ov.gain;
                    lt.track.muted = ov.muted;
                    lt.track.outputChannel = ov.outputChannel;
                    lt.track.stereoOutput = ov.stereoOutput;
                }
                lt.stream = srcTrack.stream;
                lt.position = 0;
                if (lt.stream) {
                    lt.stream->setPlayheadFrame(0);
                    lt.stream->clearPrefetch();
                }
                loadedTracks_.push_back(std::move(lt));
            }
            maxSongLengthFrames_ = cached->maxLengthFrames;
            preparePitchShiftersLocked();
            for (auto& bus : stretchBuses_) {
                bus.primed = false;
                bus.inputPos = 0;
            }
        } else {
            stretchBuses_.clear();
        }

        if (overrideSettings) {
            const auto* activeArr = overrideSettings->findArrangement(overrideSettings->activeArrangementId);
            int origTempo = (activeArr && activeArr->tempo > 0) ? activeArr->tempo : overrideSettings->tempo;
            const int clampedOrigTempo = std::clamp(origTempo > 0 ? origTempo : 120, 20, 300);
            originalTrackTempo_.store(clampedOrigTempo, std::memory_order_relaxed);
            activeTempoPoints_ = (activeArr && !activeArr->tempoPoints.empty())
                                     ? activeArr->tempoPoints
                                     : overrideSettings->tempoPoints;
            activeAudioAnchorSeconds_ = std::max(0.0, activeArr ? activeArr->audioAnchorSeconds
                                                                : overrideSettings->audioAnchorSeconds);
            activeAudioAnchorBar_ = std::max(1, activeArr ? activeArr->audioAnchorBar
                                                          : overrideSettings->audioAnchorBar);
            const bool clickLoop = clickLoopMode_.load(std::memory_order_relaxed);
            const bool hasTracksNow = !loadedTracks_.empty();
            const bool hasSections = !overrideSettings->sections.empty();
            const bool applySections = !clickLoop && (hasTracksNow ? useTracks_.load(std::memory_order_relaxed) : hasSections);
            const bool applyTempoMap = !clickLoop && (hasTracksNow ? useTracks_.load(std::memory_order_relaxed) : true);
            metronome_.setTempo(overrideSettings->tempo);
            metronome_.setTimeSignature(overrideSettings->timeSignature);
            metronome_.setSections(overrideSettings->sections);
            metronome_.setClickAccentEnabled(overrideSettings->clickAccent);
            metronome_.setClickSubdivisions(overrideSettings->clickEighths, overrideSettings->clickSixteenths);
            metronome_.setEighthClickGain(overrideSettings->clickEighthsGain);
            metronome_.setSixteenthClickGain(overrideSettings->clickSixteenthsGain);
            metronome_.setUseSectionCountIn(applySections);
            metronome_.setTempoMap(clampedOrigTempo, applyTempoMap ? activeTempoPoints_ : std::vector<TempoPoint>{});
            metronome_.reset();
            hasLeadingCountSection_.store(metronome_.hasLeadingCountSection(), std::memory_order_relaxed);
            rebuildSectionSpansLocked(overrideSettings->sections);
            int totalSecBars = 0;
            for (const auto& sec : overrideSettings->sections) {
                totalSecBars += std::max(1, sec.lengthBars);
            }
            sectionTotalBars_.store(totalSecBars, std::memory_order_relaxed);
        }

        hasTracks_.store(!loadedTracks_.empty(), std::memory_order_relaxed);
        maxSongLengthFramesAtomic_.store(maxSongLengthFrames_, std::memory_order_relaxed);
        if (!overrideSettings) {
            const bool applySections = isStructuredTimelineMode();
            const bool applyTempoMap = shouldApplyTempoMap();
            metronome_.setUseSectionCountIn(applySections);
            metronome_.setTempoMap(originalTrackTempo_.load(std::memory_order_relaxed),
                                   applyTempoMap ? activeTempoPoints_ : std::vector<TempoPoint>{});
        }
        updateTimelineMetricsLocked();
        syncActiveStreamsLocked(isPlaying_.load(std::memory_order_relaxed));
    }

    {
        std::lock_guard<std::mutex> wfLock(waveformMutex_);
        waveformPeaks_ = cached ? cached->waveformPeaks : std::vector<float>{};
    }
    waveformVersion_.fetch_add(1, std::memory_order_relaxed);
    isLoadingTracks_.store(false, std::memory_order_relaxed);
}

std::string AudioEngine::makeCacheKey(const Song& song) {
    if (!song.id.has_value()) return "";
    return std::to_string(*song.id) + ":" + std::to_string(song.activeArrangementId.value_or(0));
}

void AudioEngine::enqueueSongLoadLocked(const Song& song, bool highPriority) {
    std::string key = makeCacheKey(song);
    if (key.empty() || extractTrackPaths(song).empty()) return;

    auto targetPaths = extractTrackPaths(song);

    auto cacheIt = songAudioCache_.find(key);
    const double curSr = currentSampleRate_.load(std::memory_order_relaxed);
    if (cacheIt != songAudioCache_.end() && cacheIt->second &&
        cacheIt->second->trackPaths == targetPaths &&
        std::abs(cacheIt->second->sampleRate - curSr) <= 1.0) {
        return; // Already cached at current sample rate
    }

    // Remove duplicate queued entry for this (songId, arrangementId) key
    preloadQueue_.erase(
        std::remove_if(preloadQueue_.begin(), preloadQueue_.end(),
                       [&key](const Song& queued) { return makeCacheKey(queued) == key; }),
        preloadQueue_.end());

    if (highPriority) {
        preloadQueue_.push_front(song);
    } else {
        preloadQueue_.push_back(song);
    }
}

void AudioEngine::loaderLoop() {
    while (true) {
        Song nextSong;
        uint64_t gen = 0;

        {
            std::unique_lock<std::mutex> lock(cacheMutex_);
            loaderCv_.wait(lock, [this]() { return shuttingDown_ || !preloadQueue_.empty(); });
            if (shuttingDown_) return;

            nextSong = std::move(preloadQueue_.front());
            preloadQueue_.pop_front();
            gen = preloadGeneration_;
        }

        const double targetSr = currentSampleRate_.load(std::memory_order_relaxed);
        auto decoded = decodeSongAudio(nextSong, targetSr);
        std::string nextKey = makeCacheKey(nextSong);

        bool shouldApplyToActive = false;
        std::optional<Song> latestActiveSong;
        {
            std::lock_guard<std::mutex> lock(cacheMutex_);
            if (shuttingDown_) return;

            // Keep result if it belongs to the current setlist generation OR is the active song/arrangement
            bool isActiveSong = !nextKey.empty() && !activeCacheKey_.empty() &&
                                (nextKey == activeCacheKey_) &&
                                (activeTrackPaths_.empty() || decoded->trackPaths == activeTrackPaths_);

            if (gen == preloadGeneration_ || isActiveSong) {
                if (isActiveSong && lastLoadedSong_.has_value()) {
                    latestActiveSong = lastLoadedSong_;
                    std::vector<const SongTrack*> latestFileTracks;
                    latestFileTracks.reserve(latestActiveSong->tracks.size());
                    for (const auto& t : latestActiveSong->tracks) {
                        if (!t.filePath.empty()) latestFileTracks.push_back(&t);
                    }
                    for (size_t i = 0; i < decoded->tracks.size() && i < latestFileTracks.size(); ++i) {
                        decoded->tracks[i].track.gain = latestFileTracks[i]->gain;
                        decoded->tracks[i].track.muted = latestFileTracks[i]->muted;
                        decoded->tracks[i].track.outputChannel = latestFileTracks[i]->outputChannel;
                        decoded->tracks[i].track.stereoOutput = latestFileTracks[i]->stereoOutput;
                    }
                }
                if (!nextKey.empty()) {
                    songAudioCache_[nextKey] = decoded;
                }
                if (isActiveSong) {
                    activeTrackPaths_ = decoded->trackPaths;
                    shouldApplyToActive = true;
                }
            }
        }

        if (shouldApplyToActive) {
            applyCachedAudio(decoded, nullptr);
        }
    }
}

void AudioEngine::syncActiveStreamsLocked(bool notifyNow) {
    std::vector<std::shared_ptr<StreamingAudioTrack>> active;
    active.reserve(loadedTracks_.size() + crossfadeOut_.tracks.size());
    for (const auto& lt : loadedTracks_) {
        if (lt.stream) active.push_back(lt.stream);
    }
    if (crossfadeOut_.active) {
        for (const auto& lt : crossfadeOut_.tracks) {
            if (lt.stream) active.push_back(lt.stream);
        }
    }
    {
        std::lock_guard<std::mutex> sLock(streamControlMutex_);
        activeStreamTracks_ = std::move(active);
        if (notifyNow) {
            ++streamerWakeSeq_;
        }
    }
    if (notifyNow) {
        streamerCv_.notify_one();
    }
}

void AudioEngine::notifyStreamer(bool closeReaders) {
    {
        std::lock_guard<std::mutex> sLock(streamControlMutex_);
        ++streamerWakeSeq_;
        if (closeReaders) {
            streamerCloseReadersRequested_ = true;
        }
    }
    streamerCv_.notify_one();
}

void AudioEngine::waitForStreamerFlush() {
    uint64_t target = 0;
    {
        std::lock_guard<std::mutex> sLock(streamControlMutex_);
        streamerCloseReadersRequested_ = true;
        target = ++streamerSyncRequest_;
    }
    streamerCv_.notify_one();
    std::unique_lock<std::mutex> sLock(streamControlMutex_);
    streamerSyncCv_.wait(sLock, [&]() {
        return streamerShuttingDown_ || streamerSyncCompleted_ >= target;
    });
}

void AudioEngine::updateBarPrefetchLocked(int timelineBar) {
    if (timelineBar < 0 || loadedTracks_.empty()) {
        for (auto& lt : loadedTracks_) {
            if (lt.stream) lt.stream->clearPrefetch();
        }
        return;
    }

    const int64_t audioStartFrame = getAudioStartFrameLocked();
    const int64_t audioGateFrame = getAudioGateFrameLocked();
    const int64_t targetTimelineFrame = metronome_.getFrameForBar(static_cast<double>(timelineBar));
    const int64_t effectiveFrame = std::max(targetTimelineFrame, audioGateFrame);
    const int64_t targetOutTrackFrame = std::max<int64_t>(0, effectiveFrame - audioStartFrame);

    const int origTempo = originalTrackTempo_.load(std::memory_order_relaxed);
    const int playTempo = metronome_.getPlaybackTempo();
    const double rawRate = (origTempo > 0 && playTempo > 0)
                               ? (static_cast<double>(playTempo) / static_cast<double>(origTempo))
                               : 1.0;
    const double exactRate = std::clamp(rawRate, kEngineMinSpeedRatio, kEngineMaxSpeedRatio);
    const int64_t targetSrcFrame = static_cast<int64_t>(std::llround(static_cast<double>(targetOutTrackFrame) * exactRate));

    for (auto& lt : loadedTracks_) {
        if (lt.stream) {
            lt.stream->setPrefetchFrame(targetSrcFrame);
        }
    }
    notifyStreamer(false);
}

void AudioEngine::updateSectionPrefetchLocked(int targetSectionIndex) {
    if (targetSectionIndex < 0 || targetSectionIndex >= static_cast<int>(sectionSpans_.size()) || loadedTracks_.empty()) {
        for (auto& lt : loadedTracks_) {
            if (lt.stream) lt.stream->clearPrefetch();
        }
        return;
    }

    const auto& targetSpan = sectionSpans_[static_cast<size_t>(targetSectionIndex)];
    // When pre-selecting a start section before playback, prefetch 1 bar earlier so the
    // 1-bar count-in fade-in audio is already resident in memory when Play is pressed.
    const int prefetchBar = (!isPlaying_.load() && !targetSpan.isCount && targetSpan.startBar >= 1)
                                ? (targetSpan.startBar - 1)
                                : targetSpan.startBar;
    updateBarPrefetchLocked(prefetchBar);
}

void AudioEngine::streamerLoop() {
    juce::AudioFormatManager fm;
    fm.registerBasicFormats();
    std::unordered_map<uint64_t, std::unique_ptr<juce::AudioFormatReader>> openReaders;
    juce::AudioBuffer<float> readScratch(2, StreamingAudioTrack::kChunkSamples);

    while (true) {
        std::vector<std::shared_ptr<StreamingAudioTrack>> activeList;
        bool closeReaders = false;
        uint64_t syncTarget = 0;
        uint64_t seenWakeSeq = 0;

        {
            std::unique_lock<std::mutex> lock(streamControlMutex_);
            if (streamerShuttingDown_) break;
            activeList = activeStreamTracks_;
            closeReaders = streamerCloseReadersRequested_;
            streamerCloseReadersRequested_ = false;
            syncTarget = streamerSyncRequest_;
            seenWakeSeq = streamerWakeSeq_;
        }

        if (closeReaders) {
            openReaders.clear();
        } else if (!openReaders.empty()) {
            // Prune open readers for tracks no longer in the active set
            std::unordered_set<uint64_t> activeUids;
            activeUids.reserve(activeList.size());
            for (const auto& t : activeList) {
                if (t) activeUids.insert(t->getUid());
            }
            for (auto it = openReaders.begin(); it != openReaders.end(); ) {
                if (activeUids.find(it->first) == activeUids.end()) {
                    it = openReaders.erase(it);
                } else {
                    ++it;
                }
            }
        }

        if (syncTarget > 0) {
            std::lock_guard<std::mutex> lock(streamControlMutex_);
            if (streamerSyncCompleted_ < syncTarget) {
                streamerSyncCompleted_ = syncTarget;
                streamerSyncCv_.notify_all();
            }
        }

        const bool playing = isPlaying_.load(std::memory_order_relaxed);
        bool didWork = false;

        for (const auto& track : activeList) {
            if (!track) continue;
            const bool hasPrefetch = (track->getPrefetchChunk() >= 0);
            const bool needsSvc = track->consumeNeedsService();
            if (!playing && !hasPrefetch && !needsSvc) {
                continue;
            }

            const int64_t nextChunk = track->findNextChunkToLoadAndEvict(playing);
            if (nextChunk <= 0) continue;

            auto rIt = openReaders.find(track->getUid());
            if (rIt == openReaders.end() || !rIt->second) {
                juce::File file(track->getFilePath());
                if (!file.existsAsFile()) continue;
                std::unique_ptr<juce::AudioFormatReader> reader(fm.createReaderFor(file));
                if (!reader) continue;
                rIt = openReaders.emplace(track->getUid(), std::move(reader)).first;
            }

            if (track->loadChunkFromReader(nextChunk, *rIt->second, readScratch)) {
                didWork = true;
            }
        }

        if (!didWork) {
            // If stopped and no prefetch is pending, close any idle file handles right away
            if (!playing && !openReaders.empty()) {
                bool anyPrefetch = false;
                for (const auto& t : activeList) {
                    if (t && t->getPrefetchChunk() >= 0) { anyPrefetch = true; break; }
                }
                if (!anyPrefetch) {
                    openReaders.clear();
                }
            }

            std::unique_lock<std::mutex> lock(streamControlMutex_);
            if (streamerShuttingDown_) break;
            if (streamerWakeSeq_ != seenWakeSeq || streamerCloseReadersRequested_ ||
                streamerSyncRequest_ > streamerSyncCompleted_) {
                continue;
            }
            if (isPlaying_.load(std::memory_order_relaxed) && !activeStreamTracks_.empty()) {
                streamerCv_.wait_for(lock, std::chrono::milliseconds(20), [&]() {
                    return streamerShuttingDown_ || streamerWakeSeq_ != seenWakeSeq ||
                           streamerCloseReadersRequested_ ||
                           streamerSyncRequest_ > streamerSyncCompleted_;
                });
            } else {
                streamerCv_.wait(lock, [&]() {
                    return streamerShuttingDown_ || streamerWakeSeq_ != seenWakeSeq ||
                           streamerCloseReadersRequested_ ||
                           streamerSyncRequest_ > streamerSyncCompleted_ ||
                           (isPlaying_.load(std::memory_order_relaxed) && !activeStreamTracks_.empty());
                });
            }
        }
    }

    openReaders.clear();
}

void AudioEngine::preloadSetlist(int64_t setlistId, const std::vector<Song>& songs) {
    std::unordered_set<std::string> neededKeys;
    for (const auto& s : songs) {
        std::string key = makeCacheKey(s);
        if (!key.empty() && !extractTrackPaths(s).empty()) {
            neededKeys.insert(key);
        }
    }

    {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        bool setChanged = (!cachedSetlistId_.has_value() || *cachedSetlistId_ != setlistId);
        cachedSetlistId_ = setlistId;

        if (setChanged) {
            preloadGeneration_++;
            preloadQueue_.clear();
        }

        // Evict cached items that are not part of this setlist
        for (auto it = songAudioCache_.begin(); it != songAudioCache_.end(); ) {
            if (neededKeys.find(it->first) == neededKeys.end()) {
                it = songAudioCache_.erase(it);
            } else {
                ++it;
            }
        }

        // Queue any songs/arrangements in this setlist not yet cached (or whose files changed)
        for (const auto& s : songs) {
            enqueueSongLoadLocked(s, false);
        }
    }
    loaderCv_.notify_one();
}

void AudioEngine::invalidateCachedSong(int64_t songId) {
    std::lock_guard<std::mutex> lock(cacheMutex_);
    std::string prefix = std::to_string(songId) + ":";
    for (auto it = songAudioCache_.begin(); it != songAudioCache_.end(); ) {
        if (it->first.rfind(prefix, 0) == 0) {
            it = songAudioCache_.erase(it);
        } else {
            ++it;
        }
    }
    if (activeCacheKey_.rfind(prefix, 0) == 0) {
        activeTrackPaths_.clear();
    }
}

void AudioEngine::clearAllCachedAudio() {
    stop();
    {
        std::lock_guard<std::mutex> cacheLock(cacheMutex_);
        preloadGeneration_++;
        preloadQueue_.clear();
        songAudioCache_.clear();
        cachedSetlistId_.reset();
        activeCacheKey_.clear();
        activeTrackPaths_.clear();
    }
    {
        std::lock_guard<std::mutex> audioLock(audioMutex_);
        loadedTracks_.clear();
        stretchBuses_.clear();
        sectionSpans_.clear();
        activeTempoPoints_.clear();
        metronome_.clearTempoMap();
        clearQueuedSectionLocked();
        clearSelectedStartSectionLocked();
        clearCrossfadeOutLocked();
        awaitingTransitionSwap_ = false;
        pendingTransitionTrigger_.store(0, std::memory_order_relaxed);
        clickLoop_.reset();
        clickLoopEnabled_.store(true, std::memory_order_relaxed);
        clickRestartQueued_.store(false, std::memory_order_relaxed);
        sectionStartFadeStartFrame_ = 0;
        sectionStartFadeEndFrame_ = 0;
        isSectionStartCountInAtomic_.store(false, std::memory_order_relaxed);
        maxSongLengthFrames_ = 0;
        hasTracks_.store(false, std::memory_order_relaxed);
        hasLeadingCountSection_.store(false, std::memory_order_relaxed);
        hasTempoAutomation_.store(false, std::memory_order_relaxed);
        hasMeterChanges_.store(false, std::memory_order_relaxed);
        cachedTrackDurationBars_.store(0.0, std::memory_order_relaxed);
        sectionCountAtomic_.store(0, std::memory_order_relaxed);
        sectionTotalBars_.store(0, std::memory_order_relaxed);
        maxSongLengthFramesAtomic_.store(0, std::memory_order_relaxed);
        syncActiveStreamsLocked(false);
    }
    waitForStreamerFlush();
    {
        std::lock_guard<std::mutex> wfLock(waveformMutex_);
        waveformPeaks_.clear();
        timelineLayout_ = TimelineLayoutSnapshot{};
    }
    isLoadingTracks_.store(false, std::memory_order_relaxed);
    waveformVersion_.fetch_add(1, std::memory_order_relaxed);
}

void AudioEngine::loadSong(const Song& song) {
    clickLoopMode_.store(song.justClickMode, std::memory_order_relaxed);
    const bool keepCrossfade = preserveCrossfadeOnNextLoad_.exchange(false, std::memory_order_acq_rel);
    fadeOutActive_.store(false, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> cacheLock(cacheMutex_);
        lastLoadedSong_ = song;
    }
    if (!keepCrossfade) {
        std::lock_guard<std::mutex> audioLock(audioMutex_);
        fadeOutElapsedSamples_ = 0;
        fadeOutTotalSamples_ = 0;
        clearCrossfadeOutLocked();
        awaitingTransitionSwap_ = false;
    }
    syncSectionCuesForSections(song.sections);
    auto newPaths = extractTrackPaths(song);
    std::string cacheKey = makeCacheKey(song);

    // Fast path 1: Same song/arrangement and identical track files at the current sample rate
    const double curSr = currentSampleRate_.load(std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> cacheLock(cacheMutex_);
        auto cacheIt = !cacheKey.empty() ? songAudioCache_.find(cacheKey) : songAudioCache_.end();
        const bool rateMatches = (cacheIt == songAudioCache_.end() || !cacheIt->second ||
                                  std::abs(cacheIt->second->sampleRate - curSr) <= 1.0);
        if (!cacheKey.empty() && !activeCacheKey_.empty() &&
            cacheKey == activeCacheKey_ && newPaths == activeTrackPaths_ && rateMatches) {
            std::lock_guard<std::mutex> audioLock(audioMutex_);
            {
                std::vector<const SongTrack*> songFileTracks;
                songFileTracks.reserve(song.tracks.size());
                for (const auto& t : song.tracks) {
                    if (!t.filePath.empty()) songFileTracks.push_back(&t);
                }
                bool routingChanged = false;
                for (size_t i = 0; i < loadedTracks_.size() && i < songFileTracks.size(); ++i) {
                    const SongTrack& src = *songFileTracks[i];
                    if (loadedTracks_[i].track.outputChannel != src.outputChannel ||
                        loadedTracks_[i].track.stereoOutput != src.stereoOutput) {
                        routingChanged = true;
                    }
                    loadedTracks_[i].track.gain = src.gain;
                    loadedTracks_[i].track.muted = src.muted;
                    loadedTracks_[i].track.outputChannel = src.outputChannel;
                    loadedTracks_[i].track.stereoOutput = src.stereoOutput;
                    if (cacheIt != songAudioCache_.end() && cacheIt->second && i < cacheIt->second->tracks.size()) {
                        cacheIt->second->tracks[i].track.gain = src.gain;
                        cacheIt->second->tracks[i].track.muted = src.muted;
                        cacheIt->second->tracks[i].track.outputChannel = src.outputChannel;
                        cacheIt->second->tracks[i].track.stereoOutput = src.stereoOutput;
                    }
                }
                if (routingChanged) {
                    preparePitchShiftersLocked();
                }
            }
            const auto* activeArr = song.findArrangement(song.activeArrangementId);
            int origTempo = (activeArr && activeArr->tempo > 0) ? activeArr->tempo : song.tempo;
            const int clampedOrigTempo = std::clamp(origTempo > 0 ? origTempo : 120, 20, 300);
            originalTrackTempo_.store(clampedOrigTempo, std::memory_order_relaxed);
            activeTempoPoints_ = (activeArr && !activeArr->tempoPoints.empty())
                                     ? activeArr->tempoPoints
                                     : song.tempoPoints;
            activeAudioAnchorSeconds_ = std::max(0.0, activeArr ? activeArr->audioAnchorSeconds
                                                                : song.audioAnchorSeconds);
            activeAudioAnchorBar_ = std::max(1, activeArr ? activeArr->audioAnchorBar
                                                          : song.audioAnchorBar);
            const bool clickLoop = clickLoopMode_.load(std::memory_order_relaxed);
            const bool hasTracksNow = hasTracks_.load(std::memory_order_relaxed);
            const bool hasSections = !song.sections.empty();
            const bool applySections = !clickLoop && (hasTracksNow ? useTracks_.load(std::memory_order_relaxed) : hasSections);
            const bool applyTempoMap = !clickLoop && (hasTracksNow ? useTracks_.load(std::memory_order_relaxed) : true);
            metronome_.setTempo(song.tempo);
            metronome_.setTimeSignature(song.timeSignature);
            metronome_.setSections(song.sections);
            metronome_.setClickAccentEnabled(song.clickAccent);
            metronome_.setClickSubdivisions(song.clickEighths, song.clickSixteenths);
            metronome_.setEighthClickGain(song.clickEighthsGain);
            metronome_.setSixteenthClickGain(song.clickSixteenthsGain);
            metronome_.setUseSectionCountIn(applySections);
            metronome_.setTempoMap(clampedOrigTempo, applyTempoMap ? activeTempoPoints_ : std::vector<TempoPoint>{});
            hasLeadingCountSection_.store(metronome_.hasLeadingCountSection(), std::memory_order_relaxed);
            rebuildSectionSpansLocked(song.sections);
            int totalSecBars = 0;
            for (const auto& sec : song.sections) {
                totalSecBars += std::max(1, sec.lengthBars);
            }
            sectionTotalBars_.store(totalSecBars, std::memory_order_relaxed);
            updateTimelineMetricsLocked();
            waveformVersion_.fetch_add(1, std::memory_order_relaxed);
            return;
        }
    }

    // No tracks on this song -> instant reset
    if (newPaths.empty()) {
        {
            std::lock_guard<std::mutex> cacheLock(cacheMutex_);
            activeCacheKey_ = cacheKey;
            activeTrackPaths_.clear();
        }
        applyCachedAudio(nullptr, &song);
        return;
    }

    // Fast path 2: Already decoded in the setlist cache -> instant pointer swap!
    std::shared_ptr<CachedSongAudio> cachedHit;
    {
        std::lock_guard<std::mutex> cacheLock(cacheMutex_);
        activeCacheKey_ = cacheKey;
        activeTrackPaths_ = newPaths;

        if (!cacheKey.empty()) {
            auto it = songAudioCache_.find(cacheKey);
            if (it != songAudioCache_.end() && it->second &&
                it->second->trackPaths == newPaths &&
                std::abs(it->second->sampleRate - curSr) <= 1.0) {
                cachedHit = it->second;
            }
        }

        if (!cachedHit) {
            // Not yet decoded -> prioritize on background thread immediately (non-blocking UI!)
            enqueueSongLoadLocked(song, true);
        }
    }

    if (cachedHit) {
        applyCachedAudio(cachedHit, &song);
        return;
    }

    // Clear previous song's buffers immediately and mark loading while background thread decodes
    {
        std::lock_guard<std::mutex> audioLock(audioMutex_);
        loadedTracks_.clear();
        maxSongLengthFrames_ = 0;
        const auto* activeArr = song.findArrangement(song.activeArrangementId);
        int origTempo = (activeArr && activeArr->tempo > 0) ? activeArr->tempo : song.tempo;
        const int clampedOrigTempo = std::clamp(origTempo > 0 ? origTempo : 120, 20, 300);
        originalTrackTempo_.store(clampedOrigTempo, std::memory_order_relaxed);
        activeTempoPoints_ = (activeArr && !activeArr->tempoPoints.empty())
                                 ? activeArr->tempoPoints
                                 : song.tempoPoints;
        activeAudioAnchorSeconds_ = std::max(0.0, activeArr ? activeArr->audioAnchorSeconds
                                                            : song.audioAnchorSeconds);
        activeAudioAnchorBar_ = std::max(1, activeArr ? activeArr->audioAnchorBar
                                                      : song.audioAnchorBar);
        const bool clickLoop = clickLoopMode_.load(std::memory_order_relaxed);
        const bool applyTrackMap = !clickLoop && useTracks_.load(std::memory_order_relaxed);
        metronome_.setTempo(song.tempo);
        metronome_.setTimeSignature(song.timeSignature);
        metronome_.setSections(song.sections);
        metronome_.setClickAccentEnabled(song.clickAccent);
        metronome_.setClickSubdivisions(song.clickEighths, song.clickSixteenths);
        metronome_.setEighthClickGain(song.clickEighthsGain);
        metronome_.setSixteenthClickGain(song.clickSixteenthsGain);
        metronome_.setUseSectionCountIn(applyTrackMap);
        metronome_.setTempoMap(clampedOrigTempo, applyTrackMap ? activeTempoPoints_ : std::vector<TempoPoint>{});
        metronome_.reset();
        hasTracks_.store(true, std::memory_order_relaxed);
        hasLeadingCountSection_.store(metronome_.hasLeadingCountSection(), std::memory_order_relaxed);
        rebuildSectionSpansLocked(song.sections);
        int totalSecBars = 0;
        for (const auto& sec : song.sections) {
            totalSecBars += std::max(1, sec.lengthBars);
        }
        sectionTotalBars_.store(totalSecBars, std::memory_order_relaxed);
        maxSongLengthFramesAtomic_.store(0, std::memory_order_relaxed);
        updateTimelineMetricsLocked();
        syncActiveStreamsLocked(false);
    }
    {
        std::lock_guard<std::mutex> wfLock(waveformMutex_);
        waveformPeaks_.clear();
    }
    isLoadingTracks_.store(true, std::memory_order_relaxed);
    waveformVersion_.fetch_add(1, std::memory_order_relaxed);
    loaderCv_.notify_one();
}

void AudioEngine::rebuildWaveformPeaksLocked() {
    auto peaks = computeWaveformPeaks(loadedTracks_, maxSongLengthFrames_);
    {
        std::lock_guard<std::mutex> lock(waveformMutex_);
        waveformPeaks_ = std::move(peaks);
    }
    waveformVersion_.fetch_add(1, std::memory_order_relaxed);
}

void AudioEngine::setUseTracks(bool enabled) {
    useTracks_.store(enabled, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lock(audioMutex_);
    clearGoToClickLocked();
    const bool applySections = isStructuredTimelineMode();
    const bool applyTempoMap = shouldApplyTempoMap();
    metronome_.setUseSectionCountIn(applySections);
    metronome_.setTempoMap(originalTrackTempo_.load(std::memory_order_relaxed),
                           applyTempoMap ? activeTempoPoints_ : std::vector<TempoPoint>{});
    updateTimelineMetricsLocked();
    waveformVersion_.fetch_add(1, std::memory_order_relaxed);
    if (!applySections) {
        clearQueuedSectionLocked();
        clearSelectedStartSectionLocked();
        clickLoop_.reset();
        clickLoopEnabled_.store(true, std::memory_order_relaxed);
        clickRestartQueued_.store(false, std::memory_order_relaxed);
        sectionStartFadeStartFrame_ = 0;
        sectionStartFadeEndFrame_ = 0;
        isSectionStartCountInAtomic_.store(false, std::memory_order_relaxed);
    }
}

void AudioEngine::setClickLoopMode(bool enabled) {
    clickLoopMode_.store(enabled, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lock(audioMutex_);
    clearGoToClickLocked();
    const bool applySections = isStructuredTimelineMode();
    const bool applyTempoMap = shouldApplyTempoMap();
    metronome_.setUseSectionCountIn(applySections);
    metronome_.setTempoMap(originalTrackTempo_.load(std::memory_order_relaxed),
                           applyTempoMap ? activeTempoPoints_ : std::vector<TempoPoint>{});
    updateTimelineMetricsLocked();
    waveformVersion_.fetch_add(1, std::memory_order_relaxed);
    if (!applySections) {
        clearQueuedSectionLocked();
        clearSelectedStartSectionLocked();
        clickLoop_.reset();
        clickLoopEnabled_.store(true, std::memory_order_relaxed);
        clickRestartQueued_.store(false, std::memory_order_relaxed);
        sectionStartFadeStartFrame_ = 0;
        sectionStartFadeEndFrame_ = 0;
        isSectionStartCountInAtomic_.store(false, std::memory_order_relaxed);
    }
}

void AudioEngine::rebuildSectionSpansLocked(const std::vector<SongSection>& sections) {
    sectionSpans_ = buildSectionSpans(sections, metronome_.hasLeadingCountSection());
    sectionCountAtomic_.store(static_cast<int>(sectionSpans_.size()), std::memory_order_relaxed);
    clearQueuedSectionLocked();
    clearSelectedStartSectionLocked();
}

void AudioEngine::armPreSongLoopLocked() {
    if (sectionSpans_.empty() || !sectionSpans_[0].isPreSong) {
        preSongLoopActive_ = false;
        preSongLoopActiveAtomic_.store(false, std::memory_order_relaxed);
        return;
    }
    preSongLoopActive_ = true;
    preSongLoopActiveAtomic_.store(true, std::memory_order_relaxed);
    queuedSectionIndex_ = 0;
    queuedJumpBoundaryBar_ = sectionSpans_[0].endBar;
    queuedSectionIndexAtomic_.store(0, std::memory_order_relaxed);
    if (sectionSpans_[0].endBar >= 1) {
        // Suppress any guide announcement at the end of Pre Song while looping
        metronome_.setQueuedAnnouncementOverride(sectionSpans_[0].endBar - 1, "");
    } else {
        metronome_.clearQueuedAnnouncementOverride();
    }
}

void AudioEngine::clearQueuedSectionLocked() {
    queuedSectionIndex_ = -1;
    queuedJumpBoundaryBar_ = -1;
    preSongLoopActive_ = false;
    preSongLoopActiveAtomic_.store(false, std::memory_order_relaxed);
    queuedSectionIndexAtomic_.store(-1, std::memory_order_relaxed);
    metronome_.clearQueuedAnnouncementOverride();
    if (isPlaying_.load(std::memory_order_relaxed)) {
        for (auto& lt : loadedTracks_) {
            if (lt.stream) lt.stream->clearPrefetch();
        }
    }
}

void AudioEngine::clearSelectedStartSectionLocked() {
    selectedStartSectionIndex_ = -1;
    selectedStartSectionIndexAtomic_.store(-1, std::memory_order_relaxed);
    selectedStartAudioBar_ = -1;
    selectedStartAudioBarAtomic_.store(-1, std::memory_order_relaxed);
    if (!isPlaying_.load(std::memory_order_relaxed)) {
        for (auto& lt : loadedTracks_) {
            if (lt.stream) lt.stream->clearPrefetch();
        }
    }
}

void AudioEngine::clearQueuedSection() {
    std::lock_guard<std::mutex> lock(audioMutex_);
    clearQueuedSectionLocked();
}

void AudioEngine::skipSection(int delta) {
    if (delta == 0) return;

    std::lock_guard<std::mutex> lock(audioMutex_);
    const int n = static_cast<int>(sectionSpans_.size());
    if (n == 0 || !isStructuredTimelineMode()) {
        return;
    }

    // Before playback starts: step the selected starting section
    if (!isPlaying_.load()) {
        selectedStartAudioBar_ = -1;
        selectedStartAudioBarAtomic_.store(-1, std::memory_order_relaxed);
        const int nextStart = computeNextStartSection(sectionSpans_, selectedStartSectionIndex_, delta);
        selectedStartSectionIndex_ = nextStart;
        selectedStartSectionIndexAtomic_.store(nextStart, std::memory_order_relaxed);
        updateSectionPrefetchLocked(nextStart);
        return;
    }

    const int currentBar = static_cast<int>(std::floor(std::max(0.0, metronome_.getBarForFrame(metronome_.getMetronomeFrame()))));
    const SectionContext ctx = computeSectionContext(sectionSpans_, currentBar);
    const int nextQueued = computeNextQueuedSection(n, ctx, queuedSectionIndex_, delta);

    if (nextQueued < 0) {
        clearQueuedSectionLocked();
        return;
    }

    if (nextQueued == 0 && ctx.currentSectionIndex == 0 && sectionSpans_[0].isPreSong) {
        armPreSongLoopLocked();
        return;
    }

    preSongLoopActive_ = false;
    preSongLoopActiveAtomic_.store(false, std::memory_order_relaxed);
    queuedSectionIndex_ = nextQueued;
    queuedJumpBoundaryBar_ = ctx.boundaryBar;
    queuedSectionIndexAtomic_.store(nextQueued, std::memory_order_relaxed);
    updateSectionPrefetchLocked(nextQueued);

    const auto& targetSpan = sectionSpans_[static_cast<size_t>(nextQueued)];
    const int cueBar = ctx.boundaryBar - 1;
    if (cueBar >= 0) {
        const std::string cueKey = targetSpan.cueKey.empty() ? targetSpan.normalizedKey : targetSpan.cueKey;
        metronome_.setQueuedAnnouncementOverride(cueBar, (targetSpan.isCount || targetSpan.isPreSong) ? "" : cueKey);
    } else {
        metronome_.clearQueuedAnnouncementOverride();
    }
}

void AudioEngine::toggleClickLoop() {
    setClickLoopEnabled(!clickLoopEnabled_.load(std::memory_order_relaxed));
}

void AudioEngine::setClickLoopEnabled(bool enabled) {
    std::lock_guard<std::mutex> lock(audioMutex_);
    const bool playing = isPlaying_.load();
    const int curBar = playing
                           ? static_cast<int>(std::floor(std::max(0.0, metronome_.getBarForFrame(metronome_.getMetronomeFrame()))))
                           : 0;
    clickLoop_.setLoopEnabled(enabled, playing, curBar);
    clickLoopEnabled_.store(clickLoop_.loopEnabled, std::memory_order_relaxed);
    clickRestartQueued_.store(clickLoop_.restartQueued, std::memory_order_relaxed);
}

void AudioEngine::toggleClickRestart() {
    std::lock_guard<std::mutex> lock(audioMutex_);
    if (fadeOutActive_.load(std::memory_order_relaxed)) {
        return;
    }
    const bool playing = isPlaying_.load();
    const bool paused = isPaused_.load();
    const bool structured = isStructuredTimelineMode();
    const int curBar = playing
                           ? static_cast<int>(std::floor(std::max(0.0, metronome_.getBarForFrame(metronome_.getMetronomeFrame()))))
                           : 0;
    clickLoop_.toggleBackToStart(playing, paused, structured, curBar);
    clickLoopEnabled_.store(clickLoop_.loopEnabled, std::memory_order_relaxed);
    clickRestartQueued_.store(clickLoop_.restartQueued, std::memory_order_relaxed);
}

void AudioEngine::clearGoToClickLocked() {
    goToClickPending_.store(false, std::memory_order_release);
    goToClickTargetBarAtomic_.store(-1, std::memory_order_relaxed);
    goToClickFadeStartFrame_ = 0;
    goToClickTargetFrame_ = 0;
    metronome_.setSuppressGuideCues(false);
}

void AudioEngine::toggleGoToClick(bool announce) {
    bool shouldSpeak = false;
    bool shouldStopSpeak = false;
    {
        std::lock_guard<std::mutex> lock(audioMutex_);
        if (!isPlaying_.load() || isPaused_.load() || fadeOutActive_.load(std::memory_order_relaxed)) {
            return;
        }
        if (clickLoopMode_.load(std::memory_order_relaxed)) {
            return;
        }

        if (goToClickPending_.load(std::memory_order_relaxed)) {
            // Pressing Go to Click again before the barline cancels the pending revert cleanly
            clearGoToClickLocked();
            const bool playTracksNow = useTracks_.load(std::memory_order_relaxed) &&
                                       hasTracks_.load(std::memory_order_relaxed);
            if (playTracksNow) {
                trackJumpFadeSamplesRemaining_ = kTrackJumpFadeSamples;
            }
            shouldStopSpeak = true;
        } else {
            const int64_t curFrame = metronome_.getMetronomeFrame();
            const double totalBars = std::max(0.0, metronome_.getBarForFrame(curFrame));
            const int curBar = static_cast<int>(std::floor(totalBars));
            const double barFrac = totalBars - std::floor(totalBars);

            const bool playTracksNow = useTracks_.load(std::memory_order_relaxed) &&
                                       hasTracks_.load(std::memory_order_relaxed);
            // If backing tracks are playing and we are already past halfway through the bar,
            // extend the fade by 1 extra bar so tracks fade out smoothly instead of cutting abruptly.
            const int targetBar = (playTracksNow && barFrac > 0.5) ? (curBar + 2) : (curBar + 1);
            const int64_t targetFrame = metronome_.getFrameForBar(static_cast<double>(targetBar));

            goToClickFadeStartFrame_ = curFrame;
            goToClickTargetFrame_ = std::max(curFrame + 1, targetFrame);
            goToClickTargetBarAtomic_.store(targetBar, std::memory_order_relaxed);
            clearQueuedSectionLocked();
            sectionStartFadeStartFrame_ = 0;
            sectionStartFadeEndFrame_ = 0;
            isSectionStartCountInAtomic_.store(false, std::memory_order_relaxed);
            metronome_.setSuppressGuideCues(true);
            goToClickPending_.store(true, std::memory_order_release);
            shouldSpeak = announce;
        }
    }

    if (shouldStopSpeak) {
        stopGuideAnnouncement();
    } else if (shouldSpeak) {
        speakGuideText(kGoToClickAnnouncement);
    }
}

void AudioEngine::executeGoToClickAtBoundaryLocked(bool& shouldTriggerAsync) {
    const int targetBar = std::max(0, goToClickTargetBarAtomic_.load(std::memory_order_relaxed));
    const auto& curMap = metronome_.getTempoMap();
    const double pulseAtTarget = curMap.barToStartPulse(targetBar);
    const double bpmAtTarget = curMap.getBpmAtPulse(pulseAtTarget);
    const int lockedBpm = std::clamp(
        static_cast<int>(std::llround(bpmAtTarget > 0.0 ? bpmAtTarget : static_cast<double>(metronome_.getPlaybackTempo()))),
        20, 300);
    const std::string lockedTimeSig = curMap.getMeterAtBar(targetBar).timeSignature;

    clearGoToClickLocked();
    clearQueuedSectionLocked();
    clearCrossfadeOutLocked();
    sectionStartFadeStartFrame_ = 0;
    sectionStartFadeEndFrame_ = 0;
    isSectionStartCountInAtomic_.store(false, std::memory_order_relaxed);
    trackJumpFadeSamplesRemaining_ = 0;
    awaitingTransitionSwap_ = false;
    pendingTransitionTrigger_.store(0, std::memory_order_relaxed);

    clickLoopMode_.store(true, std::memory_order_relaxed);
    useTracks_.store(false, std::memory_order_relaxed);
    clickLoop_.onPlayStarted(false);
    clickLoopEnabled_.store(true, std::memory_order_relaxed);
    clickRestartQueued_.store(false, std::memory_order_relaxed);

    metronome_.enterClickLoopAtCurrentBar(lockedBpm, lockedTimeSig);
    updateTimelineMetricsLocked();
    waveformVersion_.fetch_add(1, std::memory_order_relaxed);

    for (auto& t : loadedTracks_) {
        t.position = 0;
    }
    for (auto& bus : stretchBuses_) {
        bus.primed = false;
        bus.inputPos = 0;
    }

    revertedClickLoopBpm_ = lockedBpm;
    revertedClickLoopTimeSig_ = lockedTimeSig;
    pendingGoToClickNotify_.store(true, std::memory_order_release);
    shouldTriggerAsync = true;
}

void AudioEngine::toggleRepeatCurrentSection() {
    std::lock_guard<std::mutex> lock(audioMutex_);
    const int n = static_cast<int>(sectionSpans_.size());
    if (n == 0 || !isPlaying_.load() || !isStructuredTimelineMode()) {
        return;
    }

    const int currentBar = static_cast<int>(std::floor(std::max(0.0, metronome_.getBarForFrame(metronome_.getMetronomeFrame()))));
    const SectionContext ctx = computeSectionContext(sectionSpans_, currentBar);
    if (!canRepeatCurrentSection(n, ctx)) {
        return;
    }

    const int nextQueued = computeToggleRepeatCurrentSection(n, ctx, queuedSectionIndex_);
    if (nextQueued < 0) {
        clearQueuedSectionLocked();
        return;
    }

    if (nextQueued == 0 && ctx.currentSectionIndex == 0 && sectionSpans_[0].isPreSong) {
        armPreSongLoopLocked();
        return;
    }

    preSongLoopActive_ = false;
    preSongLoopActiveAtomic_.store(false, std::memory_order_relaxed);
    queuedSectionIndex_ = nextQueued;
    queuedJumpBoundaryBar_ = ctx.boundaryBar;
    queuedSectionIndexAtomic_.store(nextQueued, std::memory_order_relaxed);
    updateSectionPrefetchLocked(nextQueued);

    const auto& targetSpan = sectionSpans_[static_cast<size_t>(nextQueued)];
    const int cueBar = ctx.boundaryBar - 1;
    if (cueBar >= 0) {
        const std::string cueKey = targetSpan.cueKey.empty() ? targetSpan.normalizedKey : targetSpan.cueKey;
        metronome_.setQueuedAnnouncementOverride(cueBar, (targetSpan.isCount || targetSpan.isPreSong) ? "" : cueKey);
    } else {
        metronome_.clearQueuedAnnouncementOverride();
    }
}

void AudioEngine::selectOrQueueSection(int sectionIndex) {
    std::lock_guard<std::mutex> lock(audioMutex_);
    const int n = static_cast<int>(sectionSpans_.size());
    if (n == 0 || sectionIndex < 0 || sectionIndex >= n || !isStructuredTimelineMode()) {
        return;
    }

    // Before playback starts: directly select or toggle off the starting section
    if (!isPlaying_.load()) {
        selectedStartAudioBar_ = -1;
        selectedStartAudioBarAtomic_.store(-1, std::memory_order_relaxed);
        const int nextStart = computeDirectStartSection(sectionSpans_, selectedStartSectionIndex_, sectionIndex);
        selectedStartSectionIndex_ = nextStart;
        selectedStartSectionIndexAtomic_.store(nextStart, std::memory_order_relaxed);
        updateSectionPrefetchLocked(nextStart);
        return;
    }

    // While playing: directly queue jumping to (or repeating) the clicked section at the current section boundary
    const int currentBar = static_cast<int>(std::floor(std::max(0.0, metronome_.getBarForFrame(metronome_.getMetronomeFrame()))));
    const SectionContext ctx = computeSectionContext(sectionSpans_, currentBar);
    const int nextQueued = computeDirectQueuedSection(n, ctx, queuedSectionIndex_, sectionIndex);

    if (nextQueued < 0) {
        clearQueuedSectionLocked();
        return;
    }

    if (nextQueued == 0 && ctx.currentSectionIndex == 0 && sectionSpans_[0].isPreSong) {
        armPreSongLoopLocked();
        return;
    }

    preSongLoopActive_ = false;
    preSongLoopActiveAtomic_.store(false, std::memory_order_relaxed);
    queuedSectionIndex_ = nextQueued;
    queuedJumpBoundaryBar_ = ctx.boundaryBar;
    queuedSectionIndexAtomic_.store(nextQueued, std::memory_order_relaxed);
    updateSectionPrefetchLocked(nextQueued);

    const auto& targetSpan = sectionSpans_[static_cast<size_t>(nextQueued)];
    const int cueBar = ctx.boundaryBar - 1;
    if (cueBar >= 0) {
        const std::string cueKey = targetSpan.cueKey.empty() ? targetSpan.normalizedKey : targetSpan.cueKey;
        metronome_.setQueuedAnnouncementOverride(cueBar, (targetSpan.isCount || targetSpan.isPreSong) ? "" : cueKey);
    } else {
        metronome_.clearQueuedAnnouncementOverride();
    }
}

void AudioEngine::jumpToAudioBarLocked(int audioBarZeroIdx) {
    const int trackBars = getTrackBarCount();
    if (trackBars <= 0) return;

    const int clampedAudioBar = std::clamp(audioBarZeroIdx, 0, trackBars - 1);
    const int prepended = metronome_.getPrependedCountBars();
    const int targetTimelineBar = prepended + clampedAudioBar;
    const int64_t targetFrame = metronome_.getFrameForBar(static_cast<double>(targetTimelineBar));

    clearQueuedSectionLocked();
    clearGoToClickLocked();
    clearCrossfadeOutLocked();
    sectionStartFadeStartFrame_ = 0;
    sectionStartFadeEndFrame_ = 0;
    isSectionStartCountInAtomic_.store(false, std::memory_order_relaxed);
    awaitingTransitionSwap_ = false;
    pendingTransitionTrigger_.store(0, std::memory_order_relaxed);

    metronome_.jumpToFrame(targetFrame);
    trackJumpFadeSamplesRemaining_ = kTrackJumpFadeSamples;

    for (auto& bus : stretchBuses_) {
        bus.primed = false;
        bus.inputPos = 0;
    }

    const int64_t audioStartFrame = getAudioStartFrameLocked();
    const int64_t audioGateFrame = getAudioGateFrameLocked();
    const int64_t effectiveFrame = std::max(targetFrame, audioGateFrame);
    const int64_t startTrackFrame = std::max<int64_t>(0, effectiveFrame - audioStartFrame);
    const int origTempo = originalTrackTempo_.load(std::memory_order_relaxed);
    const int playTempo = metronome_.getPlaybackTempo();
    const double rawRate = (origTempo > 0 && playTempo > 0)
                               ? (static_cast<double>(playTempo) / static_cast<double>(origTempo))
                               : 1.0;
    const double exactRate = std::clamp(rawRate, kEngineMinSpeedRatio, kEngineMaxSpeedRatio);
    const int64_t startSrcFrame = static_cast<int64_t>(std::llround(static_cast<double>(startTrackFrame) * exactRate));

    for (auto& t : loadedTracks_) {
        t.position = startSrcFrame;
        if (t.stream) {
            t.stream->setPlayheadFrame(startSrcFrame);
            t.stream->setPrefetchFrame(startSrcFrame);
        }
    }
    notifyStreamer(false);
}

void AudioEngine::selectOrJumpToBar(int audioBarZeroIdx, bool allowToggleOff) {
    std::lock_guard<std::mutex> lock(audioMutex_);
    if (!isStructuredTimelineMode()) {
        return;
    }
    const int trackBars = getTrackBarCount();
    if (trackBars <= 0) {
        return;
    }
    const int clampedBar = std::clamp(audioBarZeroIdx, 0, trackBars - 1);

    // Before playback starts: park the start cursor on the chosen bar (bar 0 or clicking the same bar resets to song start)
    if (!isPlaying_.load()) {
        selectedStartSectionIndex_ = -1;
        selectedStartSectionIndexAtomic_.store(-1, std::memory_order_relaxed);
        if (clampedBar <= 0 || (allowToggleOff && clampedBar == selectedStartAudioBar_)) {
            selectedStartAudioBar_ = -1;
            selectedStartAudioBarAtomic_.store(-1, std::memory_order_relaxed);
            for (auto& lt : loadedTracks_) {
                if (lt.stream) lt.stream->clearPrefetch();
            }
            return;
        }
        selectedStartAudioBar_ = clampedBar;
        selectedStartAudioBarAtomic_.store(clampedBar, std::memory_order_relaxed);
        updateBarPrefetchLocked(metronome_.getPrependedCountBars() + clampedBar);
        return;
    }

    // While playing or paused: jump immediately to Beat 1 of the target bar for instant bar-level audition
    jumpToAudioBarLocked(clampedBar);
}

void AudioEngine::stepBar(int delta) {
    if (delta == 0) return;
    std::lock_guard<std::mutex> lock(audioMutex_);
    if (!isStructuredTimelineMode()) {
        return;
    }
    const int trackBars = getTrackBarCount();
    if (trackBars <= 0) {
        return;
    }

    const int prepended = metronome_.getPrependedCountBars();

    if (!isPlaying_.load()) {
        int curAudioBar = 0;
        if (selectedStartAudioBar_ >= 0) {
            curAudioBar = selectedStartAudioBar_;
        } else if (selectedStartSectionIndex_ >= 0 &&
                   selectedStartSectionIndex_ < static_cast<int>(sectionSpans_.size())) {
            curAudioBar = std::max(0, sectionSpans_[static_cast<size_t>(selectedStartSectionIndex_)].startBar - prepended);
        }
        const int nextBar = std::clamp(curAudioBar + delta, 0, trackBars - 1);
        selectedStartSectionIndex_ = -1;
        selectedStartSectionIndexAtomic_.store(-1, std::memory_order_relaxed);
        if (nextBar <= 0) {
            selectedStartAudioBar_ = -1;
            selectedStartAudioBarAtomic_.store(-1, std::memory_order_relaxed);
            for (auto& lt : loadedTracks_) {
                if (lt.stream) lt.stream->clearPrefetch();
            }
        } else {
            selectedStartAudioBar_ = nextBar;
            selectedStartAudioBarAtomic_.store(nextBar, std::memory_order_relaxed);
            updateBarPrefetchLocked(prepended + nextBar);
        }
        return;
    }

    const int curTimelineBar = static_cast<int>(std::floor(std::max(0.0, metronome_.getBarForFrame(metronome_.getMetronomeFrame()))));
    const int curAudioBar = std::clamp(curTimelineBar - prepended, 0, trackBars - 1);
    const int nextAudioBar = std::clamp(curAudioBar + delta, 0, trackBars - 1);
    jumpToAudioBarLocked(nextAudioBar);
}

std::vector<float> AudioEngine::getWaveformPeaks() {
    std::lock_guard<std::mutex> lock(waveformMutex_);
    return waveformPeaks_;
}

AudioEngine::TimelineLayoutSnapshot AudioEngine::getTimelineLayout() {
    std::lock_guard<std::mutex> lock(waveformMutex_);
    return timelineLayout_;
}

int64_t AudioEngine::getAudioStartFrameLocked() const {
    const bool structuredTimeline = isStructuredTimelineMode();
    const int audioOriginBar = structuredTimeline ? metronome_.getAudioOriginBar() : 2;
    const double anchorSec = std::max(0.0, activeAudioAnchorSeconds_);
    const int anchorBar = std::max(1, activeAudioAnchorBar_);

    if (anchorSec <= 1e-6 && anchorBar <= 1) {
        return metronome_.getFrameForBar(static_cast<double>(audioOriginBar));
    }

    const double anchorTimelineBar = static_cast<double>(audioOriginBar + (anchorBar - 1));
    const int64_t anchorTimelineFrame = metronome_.getFrameForBar(anchorTimelineBar);

    const double sr = currentSampleRate_.load(std::memory_order_relaxed);
    const double effSr = (sr > 0.0) ? sr : 44100.0;
    const int origTempo = originalTrackTempo_.load(std::memory_order_relaxed);
    const int playTempo = metronome_.getPlaybackTempo();
    const double rawRate = (origTempo > 0 && playTempo > 0)
                               ? (static_cast<double>(playTempo) / static_cast<double>(origTempo))
                               : 1.0;
    const double exactRate = std::clamp(rawRate, kEngineMinSpeedRatio, kEngineMaxSpeedRatio);

    const double anchorSrcFrames = anchorSec * effSr;
    const int64_t anchorOutFrames = static_cast<int64_t>(std::llround(anchorSrcFrames / exactRate));
    return anchorTimelineFrame - anchorOutFrames;
}

int64_t AudioEngine::getAudioGateFrameLocked() const {
    if (!isStructuredTimelineMode()) return 0;
    const int gateBar = metronome_.getAudioGateBar();
    return (gateBar > 0) ? metronome_.getFrameForBar(static_cast<double>(gateBar)) : 0;
}

void AudioEngine::updateTimelineMetricsLocked() {
    const bool hasTempoAuto = metronome_.hasTempoAutomation();
    const bool hasMeters = metronome_.hasMeterChanges();
    const bool hasMap = hasTempoAuto || hasMeters;
    hasTempoAutomation_.store(hasTempoAuto, std::memory_order_relaxed);
    hasMeterChanges_.store(hasMeters, std::memory_order_relaxed);

    const double sr = currentSampleRate_.load(std::memory_order_relaxed);
    const double effSr = (sr > 0.0) ? sr : 44100.0;
    const int origTempo = originalTrackTempo_.load(std::memory_order_relaxed);
    const int64_t origFpb = (origTempo > 0) ? metronome_.getFramesPerBarForTempo(origTempo)
                                            : metronome_.getFramesPerBar();
    const double anchorSec = std::max(0.0, activeAudioAnchorSeconds_);
    const int anchorBar = std::max(1, activeAudioAnchorBar_);
    const double anchorSrcFrames = anchorSec * effSr;
    const int audioOriginInSectionGrid = isStructuredTimelineMode()
                                             ? std::max(0, metronome_.getAudioOriginBar() - metronome_.getPrependedCountBars())
                                             : 0;

    // Offset (in original-tempo frames) of WAV sample 0 relative to Bar 0 of the section grid
    double origAudioStartOffsetFrames = 0.0;
    if (anchorSec > 1e-6 || anchorBar > 1 || audioOriginInSectionGrid > 0) {
        const double anchorBarZeroInGrid = static_cast<double>(audioOriginInSectionGrid + (anchorBar - 1));
        const double anchorBarOrigFrames = hasMap
                                               ? metronome_.getOriginalAudioBarFrameOffset(anchorBarZeroInGrid)
                                               : (anchorBarZeroInGrid * static_cast<double>(std::max<int64_t>(1, origFpb)));
        origAudioStartOffsetFrames = anchorBarOrigFrames - anchorSrcFrames;
    }

    const int64_t maxFrames = maxSongLengthFrames_;
    double durationBars = 0.0;
    double rawAudioDurationBars = 0.0;
    if (maxFrames > 0) {
        const double audioEndOrigFrames = std::max(0.0, origAudioStartOffsetFrames + static_cast<double>(maxFrames));
        if (hasMap) {
            durationBars = metronome_.getAudioDurationBarsForOriginalFrames(static_cast<int64_t>(std::llround(audioEndOrigFrames)));
            rawAudioDurationBars = metronome_.getAudioDurationBarsForOriginalFrames(maxFrames);
        } else if (origFpb > 0) {
            durationBars = audioEndOrigFrames / static_cast<double>(origFpb);
            rawAudioDurationBars = static_cast<double>(maxFrames) / static_cast<double>(origFpb);
        }
    }
    cachedTrackDurationBars_.store(std::max(0.0, durationBars), std::memory_order_relaxed);

    TimelineLayoutSnapshot snap;
    const int secBars = sectionTotalBars_.load(std::memory_order_relaxed);
    const int audioBars = (maxFrames > 0) ? std::max(1, static_cast<int>(std::ceil(durationBars))) : 0;
    const int trackBars = std::max(audioBars, secBars);

    if (hasMap && (maxFrames > 0 || secBars > 0) && trackBars > 0) {
        const double audioEndOrigFrames = std::max(0.0, origAudioStartOffsetFrames + static_cast<double>(maxFrames));
        const double totalBarEndFrames = std::max(audioEndOrigFrames,
                                                  metronome_.getOriginalAudioBarFrameOffset(static_cast<double>(trackBars)));
        if (totalBarEndFrames > 0.0) {
            snap.barPositions.resize(static_cast<size_t>(trackBars + 1), 0.0);
            for (int b = 0; b <= trackBars; ++b) {
                double f = metronome_.getOriginalAudioBarFrameOffset(static_cast<double>(b));
                snap.barPositions[static_cast<size_t>(b)] = std::clamp(f / totalBarEndFrames, 0.0, 1.0);
            }
            snap.waveformStartFraction = std::clamp(origAudioStartOffsetFrames / totalBarEndFrames, -1.0, 1.0);
            snap.waveformDurationFraction = (maxFrames > 0)
                                                ? std::clamp(static_cast<double>(maxFrames) / totalBarEndFrames, 0.0, 2.0)
                                                : 1.0;
        }
    } else if (maxFrames > 0 && trackBars > 0 && origFpb > 0) {
        const double totalGridFrames = static_cast<double>(trackBars) * static_cast<double>(origFpb);
        snap.waveformStartFraction = std::clamp(origAudioStartOffsetFrames / totalGridFrames, -1.0, 1.0);
        snap.waveformDurationFraction = std::clamp(rawAudioDurationBars / static_cast<double>(trackBars), 0.0, 2.0);
    }

    if (hasMeters) {
        const auto& mSegs = metronome_.getOriginalTempoMap().getMeterSegments();
        const int prepended = metronome_.getPrependedCountBars();
        for (size_t i = 1; i < mSegs.size(); ++i) {
            const int audioBarZero = mSegs[i].startBar - prepended;
            if (audioBarZero >= 0 && (trackBars <= 0 || audioBarZero < trackBars)) {
                snap.meterChanges.emplace_back(audioBarZero, mSegs[i].meter.timeSignature);
            }
        }
    }

    std::lock_guard<std::mutex> wfLock(waveformMutex_);
    timelineLayout_ = std::move(snap);
}

double AudioEngine::getTrackDurationInBars() const {
    return cachedTrackDurationBars_.load(std::memory_order_relaxed);
}

int AudioEngine::getTrackBarCount() const {
    const int secBars = sectionTotalBars_.load(std::memory_order_relaxed);
    double bars = getTrackDurationInBars();
    if (bars <= 0.0) {
        return (!hasTracks_.load(std::memory_order_relaxed) && secBars > 0) ? secBars : 0;
    }
    int audioBars = std::max(1, static_cast<int>(std::ceil(bars)));
    return std::max(audioBars, secBars);
}

void AudioEngine::preparePitchShiftersLocked() {
    const int semitones = pitchSemitones_.load(std::memory_order_relaxed);
    const int origTempo = originalTrackTempo_.load(std::memory_order_relaxed);
    const int playTempo = metronome_.getPlaybackTempo();
    const bool needsTimeStretch = (origTempo > 0 && playTempo > 0 && playTempo != origTempo);

    // Always tag pitch-excluded tracks (cheap string check)
    for (auto& lt : loadedTracks_) {
        lt.pitchShiftExcluded = shouldExcludeFromPitchShift(lt.track.name);
    }

    // Lazy allocation: skip allocating SignalsmithStretch FFT engines when pitch=0 and tempo=original
    if (semitones == 0 && !needsTimeStretch) {
        stretchBuses_.clear();
        return;
    }

    const double curSr = currentSampleRate_.load(std::memory_order_relaxed);
    const float sr = static_cast<float>(curSr > 0.0 ? curSr : 44100.0);
    const int numOutCh = std::max(1, currentOutputChannels_.load(std::memory_order_relaxed));

    std::vector<StretchBusKey> neededKeys;
    for (auto& lt : loadedTracks_) {
        if (!lt.stream || lt.stream->getNumChannels() <= 0) continue;

        const int channelA = std::clamp(lt.track.outputChannel, 0, std::max(0, numOutCh - 1));
        const bool routeAsStereo = (lt.stream->getNumChannels() >= 2) && lt.track.stereoOutput && (channelA + 1 < numOutCh);

        StretchBusKey key{ channelA, routeAsStereo, lt.pitchShiftExcluded };
        if (std::find(neededKeys.begin(), neededKeys.end(), key) == neededKeys.end()) {
            neededKeys.push_back(key);
        }
    }

    std::vector<StretchBus> updatedBuses;
    updatedBuses.reserve(neededKeys.size());
    for (const auto& key : neededKeys) {
        auto existingIt = std::find_if(stretchBuses_.begin(), stretchBuses_.end(),
                                       [&key](const StretchBus& b) { return b.key == key; });
        if (existingIt != stretchBuses_.end() && existingIt->stretcher) {
            existingIt->stretcher->setTransposeSemitones(key.pitchShiftExcluded ? 0.0f : static_cast<float>(semitones));
            updatedBuses.push_back(std::move(*existingIt));
        } else {
            StretchBus bus;
            bus.key = key;
            bus.stretcher = std::make_shared<signalsmith::stretch::SignalsmithStretch<float>>();
            const int busCh = key.routeAsStereo ? 2 : 1;
            bus.stretcher->presetDefault(busCh, sr, true /* splitComputation */);
            bus.stretcher->setTransposeSemitones(key.pitchShiftExcluded ? 0.0f : static_cast<float>(semitones));
            updatedBuses.push_back(std::move(bus));
        }
    }
    stretchBuses_ = std::move(updatedBuses);
}

void AudioEngine::setPitchSemitones(int semitones) {
    int clamped = std::clamp(semitones, -12, 12);
    int prev = pitchSemitones_.exchange(clamped, std::memory_order_relaxed);
    if (prev == clamped) return;

    std::lock_guard<std::mutex> lock(audioMutex_);
    if (clamped != 0 && stretchBuses_.empty() && !loadedTracks_.empty()) {
        preparePitchShiftersLocked();
        return;
    }
    for (auto& bus : stretchBuses_) {
        if (bus.stretcher && !bus.key.pitchShiftExcluded) {
            bus.stretcher->setTransposeSemitones(static_cast<float>(clamped));
        }
    }
}

void AudioEngine::play() {
    stopAnchorPreview(false);
    fadeOutActive_.store(false, std::memory_order_relaxed);
    pendingFadeStopCleanup_.store(false, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lock(audioMutex_);
        fadeOutElapsedSamples_ = 0;
        fadeOutTotalSamples_ = 0;
        metronome_.reset();
        outputLimiter_.reset();
        clearQueuedSectionLocked();
        clearGoToClickLocked();
        awaitingTransitionSwap_ = false;
        pendingTransitionTrigger_.store(0, std::memory_order_relaxed);
        sectionStartFadeStartFrame_ = 0;
        sectionStartFadeEndFrame_ = 0;
        isSectionStartCountInAtomic_.store(false, std::memory_order_relaxed);
        trackJumpFadeSamplesRemaining_ = 0;
        for (auto& t : loadedTracks_) {
            t.position = 0;
            if (t.stream) {
                t.stream->setPlayheadFrame(0);
            }
        }
        for (auto& bus : stretchBuses_) {
            bus.primed = false;
            bus.inputPos = 0;
        }

        // If a later starting section was pre-selected while stopped, begin 1 bar earlier
        // for that section's normal bar count-in ("<Section>, 2, 3, 4") while smoothly fading
        // backing tracks in over that count-in bar so they reach 100% on Beat 1.
        const bool structuredTimeline = isStructuredTimelineMode();
        clickLoop_.onPlayStarted(structuredTimeline);
        clickLoopEnabled_.store(clickLoop_.loopEnabled, std::memory_order_relaxed);
        clickRestartQueued_.store(false, std::memory_order_relaxed);
        if (structuredTimeline && selectedStartSectionIndex_ >= 0 &&
            selectedStartSectionIndex_ < static_cast<int>(sectionSpans_.size())) {
            const auto& targetSpan = sectionSpans_[static_cast<size_t>(selectedStartSectionIndex_)];
            int64_t streamStartTimelineFrame = metronome_.getFrameForBar(static_cast<double>(targetSpan.startBar));
            if (!targetSpan.isCount && targetSpan.startBar >= 1) {
                const int64_t countInStartFrame = metronome_.getFrameForBar(static_cast<double>(targetSpan.startBar - 1));
                const int64_t sectionStartFrame = metronome_.getFrameForBar(static_cast<double>(targetSpan.startBar));
                metronome_.jumpToFrame(countInStartFrame);
                sectionStartFadeStartFrame_ = countInStartFrame;
                sectionStartFadeEndFrame_ = sectionStartFrame;
                isSectionStartCountInAtomic_.store(true, std::memory_order_relaxed);
                streamStartTimelineFrame = countInStartFrame;
            } else if (targetSpan.startBar > 0) {
                const int64_t sectionStartFrame = metronome_.getFrameForBar(static_cast<double>(targetSpan.startBar));
                metronome_.jumpToFrame(sectionStartFrame);
                trackJumpFadeSamplesRemaining_ = kTrackJumpFadeSamples;
            }
            const int64_t audioStartFrame = getAudioStartFrameLocked();
            const int64_t startTrackFrame = std::max<int64_t>(0, streamStartTimelineFrame - audioStartFrame);
            const int origTempo = originalTrackTempo_.load(std::memory_order_relaxed);
            const int playTempo = metronome_.getPlaybackTempo();
            const double rawRate = (origTempo > 0 && playTempo > 0)
                                       ? (static_cast<double>(playTempo) / static_cast<double>(origTempo))
                                       : 1.0;
            const double exactRate = std::clamp(rawRate, kEngineMinSpeedRatio, kEngineMaxSpeedRatio);
            const int64_t startSrcFrame = static_cast<int64_t>(std::llround(static_cast<double>(startTrackFrame) * exactRate));
            for (auto& t : loadedTracks_) {
                if (t.stream) {
                    t.stream->setPlayheadFrame(startSrcFrame);
                    t.stream->setPrefetchFrame(startSrcFrame);
                }
            }
        } else if (structuredTimeline && selectedStartAudioBar_ >= 0) {
            const int prepended = metronome_.getPrependedCountBars();
            const int targetTimelineBar = prepended + selectedStartAudioBar_;
            const int64_t targetFrame = metronome_.getFrameForBar(static_cast<double>(targetTimelineBar));
            metronome_.jumpToFrame(targetFrame);
            trackJumpFadeSamplesRemaining_ = kTrackJumpFadeSamples;

            const int64_t audioStartFrame = getAudioStartFrameLocked();
            const int64_t audioGateFrame = getAudioGateFrameLocked();
            const int64_t effectiveFrame = std::max(targetFrame, audioGateFrame);
            const int64_t startTrackFrame = std::max<int64_t>(0, effectiveFrame - audioStartFrame);
            const int origTempo = originalTrackTempo_.load(std::memory_order_relaxed);
            const int playTempo = metronome_.getPlaybackTempo();
            const double rawRate = (origTempo > 0 && playTempo > 0)
                                       ? (static_cast<double>(playTempo) / static_cast<double>(origTempo))
                                       : 1.0;
            const double exactRate = std::clamp(rawRate, kEngineMinSpeedRatio, kEngineMaxSpeedRatio);
            const int64_t startSrcFrame = static_cast<int64_t>(std::llround(static_cast<double>(startTrackFrame) * exactRate));
            for (auto& t : loadedTracks_) {
                if (t.stream) {
                    t.stream->setPlayheadFrame(startSrcFrame);
                    t.stream->setPrefetchFrame(startSrcFrame);
                }
            }
        } else if (structuredTimeline) {
            // If this arrangement starts with a "Pre Song" section, default to continuous loop ON
            // until the user manually disables Repeat/Loop to continue into Count and the song.
            if (!sectionSpans_.empty() && sectionSpans_[0].isPreSong) {
                armPreSongLoopLocked();
            }

            const int64_t audioStartFrame = getAudioStartFrameLocked();
            const int64_t audioGateFrame = getAudioGateFrameLocked();
            const int64_t effectiveStart = std::max(audioStartFrame, audioGateFrame);
            if (effectiveStart > audioStartFrame) {
                // Pre-roll audio exceeds the available Count length -> pre-position/prefetch at the cut-in offset
                const int origTempo = originalTrackTempo_.load(std::memory_order_relaxed);
                const int playTempo = metronome_.getPlaybackTempo();
                const double rawRate = (origTempo > 0 && playTempo > 0)
                                           ? (static_cast<double>(playTempo) / static_cast<double>(origTempo))
                                           : 1.0;
                const double exactRate = std::clamp(rawRate, kEngineMinSpeedRatio, kEngineMaxSpeedRatio);
                const int64_t startSrcFrame = static_cast<int64_t>(std::llround(static_cast<double>(effectiveStart - audioStartFrame) * exactRate));
                for (auto& t : loadedTracks_) {
                    if (t.stream) {
                        t.stream->setPlayheadFrame(startSrcFrame);
                        t.stream->setPrefetchFrame(startSrcFrame);
                    }
                }
                if (audioGateFrame == 0) {
                    trackJumpFadeSamplesRemaining_ = kTrackJumpFadeSamples;
                }
            }
        }
        syncActiveStreamsLocked(false);
    }
    isPaused_.store(false);
    isPlaying_.store(true);
    if (ambientPadAutoStart_.load(std::memory_order_relaxed)) {
        ambientPad_.setEnabled(true);
    }
    if (midiOut_) {
        midiOut_->enqueueMidiStartFromAudioThread(juce::Time::getMillisecondCounterHiRes());
    }
    notifyStreamer(false);
}

void AudioEngine::pause() {
    isPaused_.store(true);
    if (midiOut_) {
        midiOut_->sendMidiStopNow();
    }
}

void AudioEngine::resume() {
    isPaused_.store(false);
    if (ambientPadAutoStart_.load(std::memory_order_relaxed)) {
        ambientPad_.setEnabled(true);
    }
    if (midiOut_) {
        midiOut_->enqueueMidiStartFromAudioThread(juce::Time::getMillisecondCounterHiRes());
    }
    notifyStreamer(false);
}

void AudioEngine::stop() {
    const bool wasPlaying = isPlaying_.exchange(false);
    isPaused_.store(false);
    if (ambientPadAutoStart_.load(std::memory_order_relaxed)) {
        ambientPad_.setEnabled(false);
    }
    if (wasPlaying && midiOut_) {
        midiOut_->sendMidiStopNow();
    }
    stopAnchorPreview(false);
    fadeOutActive_.store(false, std::memory_order_relaxed);
    pendingFadeStopCleanup_.store(false, std::memory_order_relaxed);
    stopGuideAnnouncement();
    pendingTransitionTrigger_.store(0, std::memory_order_relaxed);
    preserveCrossfadeOnNextLoad_.store(false, std::memory_order_relaxed);
    bool keepStartPrefetch = false;
    {
        std::lock_guard<std::mutex> lock(audioMutex_);
        fadeOutElapsedSamples_ = 0;
        fadeOutTotalSamples_ = 0;
        metronome_.reset();
        outputLimiter_.reset();
        clearQueuedSectionLocked();
        clearGoToClickLocked();
        clearCrossfadeOutLocked();
        awaitingTransitionSwap_ = false;
        clickLoop_.reset();
        clickLoopEnabled_.store(true, std::memory_order_relaxed);
        clickRestartQueued_.store(false, std::memory_order_relaxed);
        sectionStartFadeStartFrame_ = 0;
        sectionStartFadeEndFrame_ = 0;
        isSectionStartCountInAtomic_.store(false, std::memory_order_relaxed);
        if (!wasPlaying) {
            // Pressing Stop while already stopped clears the pre-selected start section back to bar 1
            clearSelectedStartSectionLocked();
        }
        trackJumpFadeSamplesRemaining_ = 0;
        for (auto& t : loadedTracks_) {
            t.position = 0;
            if (t.stream) {
                t.stream->trimToIntroOnly();
            }
        }
        if (selectedStartSectionIndex_ >= 0) {
            updateSectionPrefetchLocked(selectedStartSectionIndex_);
            keepStartPrefetch = true;
        } else if (selectedStartAudioBar_ >= 0) {
            updateBarPrefetchLocked(metronome_.getPrependedCountBars() + selectedStartAudioBar_);
            keepStartPrefetch = true;
        }
        for (auto& bus : stretchBuses_) {
            bus.primed = false;
            bus.inputPos = 0;
        }
        syncActiveStreamsLocked(false);
    }
    notifyStreamer(!keepStartPrefetch);
    for (auto& p : outputPeaksAtomic_) {
        p.store(0.0f, std::memory_order_relaxed);
    }
}

bool AudioEngine::startAnchorPreview(const std::vector<std::string>& trackPaths,
                                     double startSeconds,
                                     double anchorSeconds,
                                     int tempoBpm,
                                     const std::string& timeSignature) {
    if (trackPaths.empty()) {
        return false;
    }

    if (isPlaying_.load()) {
        stop();
    }

    const double sr = currentSampleRate_.load(std::memory_order_relaxed);
    const double targetSr = (sr > 0.0) ? sr : 44100.0;

    std::shared_ptr<const juce::AudioBuffer<float>> mixAudio;
    {
        std::lock_guard<std::mutex> pLock(anchorPreviewMutex_);
        if (anchorPreviewCacheAudio_ &&
            anchorPreviewCachePaths_ == trackPaths &&
            std::abs(anchorPreviewCacheSampleRate_ - targetSr) <= 1.0) {
            mixAudio = anchorPreviewCacheAudio_;
        }
    }

    if (!mixAudio) {
        juce::AudioFormatManager fm;
        fm.registerBasicFormats();

        struct DecodedFile {
            juce::AudioBuffer<float> buf;
            double sr = 44100.0;
        };
        std::vector<DecodedFile> decoded;
        int64_t maxTargetFrames = 0;

        for (const auto& path : trackPaths) {
            juce::File f(path);
            if (!f.existsAsFile()) continue;
            std::unique_ptr<juce::AudioFormatReader> reader(fm.createReaderFor(f));
            if (!reader || reader->lengthInSamples <= 0 || reader->sampleRate <= 0.0) continue;

            const int numCh = std::min(2, static_cast<int>(reader->numChannels));
            const int srcLen = static_cast<int>(std::min<int64_t>(reader->lengthInSamples, 44100LL * 60LL * 25LL));
            if (numCh <= 0 || srcLen <= 0) continue;

            DecodedFile df;
            df.sr = reader->sampleRate;
            df.buf.setSize(2, srcLen);
            df.buf.clear();
            reader->read(&df.buf, 0, srcLen, 0, true, numCh >= 2);
            if (numCh == 1) {
                df.buf.copyFrom(1, 0, df.buf, 0, 0, srcLen);
            }

            const int64_t outLen = (std::abs(df.sr - targetSr) <= 1.0)
                                       ? static_cast<int64_t>(srcLen)
                                       : static_cast<int64_t>(std::llround(static_cast<double>(srcLen) * (targetSr / df.sr)));
            maxTargetFrames = std::max(maxTargetFrames, outLen);
            decoded.push_back(std::move(df));
        }

        if (decoded.empty() || maxTargetFrames <= 0) {
            return false;
        }

        auto mixed = std::make_shared<juce::AudioBuffer<float>>(2, static_cast<int>(maxTargetFrames));
        mixed->clear();

        for (const auto& df : decoded) {
            const int srcLen = df.buf.getNumSamples();
            if (std::abs(df.sr - targetSr) <= 1.0) {
                const int n = std::min(srcLen, mixed->getNumSamples());
                mixed->addFrom(0, 0, df.buf, 0, 0, n);
                mixed->addFrom(1, 0, df.buf, 1, 0, n);
            } else {
                const double ratio = df.sr / targetSr;
                const int outLen = std::min(mixed->getNumSamples(),
                                            static_cast<int>(std::llround(static_cast<double>(srcLen) / ratio)));
                const float* sL = df.buf.getReadPointer(0);
                const float* sR = df.buf.getReadPointer(1);
                float* dL = mixed->getWritePointer(0);
                float* dR = mixed->getWritePointer(1);
                for (int i = 0; i < outLen; ++i) {
                    const double srcPos = static_cast<double>(i) * ratio;
                    const int i0 = std::clamp(static_cast<int>(std::floor(srcPos)), 0, srcLen - 1);
                    const int i1 = std::min(srcLen - 1, i0 + 1);
                    const float frac = static_cast<float>(srcPos - static_cast<double>(i0));
                    dL[i] += sL[i0] + (sL[i1] - sL[i0]) * frac;
                    dR[i] += sR[i0] + (sR[i1] - sR[i0]) * frac;
                }
            }
        }

        // Keep multi-stem preview headroom clean so click stays clearly audible
        const float peak = mixed->getMagnitude(0, mixed->getNumSamples());
        if (peak > 0.75f) {
            mixed->applyGain(0.75f / peak);
        }
        mixAudio = mixed;
    }

    // Copy active click pack samples once under audioMutex_
    juce::AudioBuffer<float> qClick;
    juce::AudioBuffer<float> aClick;
    {
        std::lock_guard<std::mutex> aLock(audioMutex_);
        qClick.makeCopyOf(metronome_.getQuarterClickBuffer());
        aClick.makeCopyOf(metronome_.getAccentClickBuffer());
    }

    int bpb = 4, div = 4, pulsesPerBar = 4;
    bool isComp = false;
    TempoMap::parseTimeSignature(timeSignature.empty() ? "4/4" : timeSignature, bpb, div, isComp, pulsesPerBar);
    const int clampedTempo = std::clamp(tempoBpm > 0 ? tempoBpm : 120, 20, 300);
    const double secondsPerPulse = isComp
                                       ? (60.0 / (static_cast<double>(clampedTempo) * 3.0))
                                       : (60.0 / static_cast<double>(clampedTempo));

    {
        std::lock_guard<std::mutex> pLock(anchorPreviewMutex_);
        anchorPreviewCachePaths_ = trackPaths;
        anchorPreviewCacheSampleRate_ = targetSr;
        anchorPreviewCacheAudio_ = mixAudio;

        anchorPreview_.audio = mixAudio;
        anchorPreview_.sampleRate = targetSr;
        anchorPreview_.anchorSample = static_cast<int64_t>(std::llround(std::max(0.0, anchorSeconds) * targetSr));
        const int64_t clampedStart = std::clamp<int64_t>(
            static_cast<int64_t>(std::llround(std::max(0.0, startSeconds) * targetSr)),
            0,
            std::max<int64_t>(0, mixAudio->getNumSamples() - 1));
        anchorPreview_.currentSample = clampedStart;
        anchorPreview_.samplesPerPulse = std::max(1.0, secondsPerPulse * targetSr);
        anchorPreview_.pulsesPerBar = std::max(1, pulsesPerBar);
        anchorPreview_.isCompound68 = (isComp && pulsesPerBar == 6);
        anchorPreview_.isCompound128 = (isComp && pulsesPerBar == 12);
        anchorPreview_.lastTriggeredPulseIndex = -9223372036854775807LL;
        anchorPreview_.quarterClick = std::move(qClick);
        anchorPreview_.accentClick = std::move(aClick);
        anchorPreview_.activeClickPlaying = false;
        anchorPreview_.activeClickPos = 0;

        anchorPreviewPosSeconds_.store(static_cast<double>(clampedStart) / targetSr, std::memory_order_relaxed);
    }

    anchorPreviewActive_.store(true, std::memory_order_release);
    return true;
}

void AudioEngine::updateAnchorPreviewGrid(double anchorSeconds, int tempoBpm, const std::string& timeSignature) {
    int bpb = 4, div = 4, pulsesPerBar = 4;
    bool isComp = false;
    TempoMap::parseTimeSignature(timeSignature.empty() ? "4/4" : timeSignature, bpb, div, isComp, pulsesPerBar);
    const int clampedTempo = std::clamp(tempoBpm > 0 ? tempoBpm : 120, 20, 300);
    const double secondsPerPulse = isComp
                                       ? (60.0 / (static_cast<double>(clampedTempo) * 3.0))
                                       : (60.0 / static_cast<double>(clampedTempo));

    std::lock_guard<std::mutex> pLock(anchorPreviewMutex_);
    const double sr = (anchorPreview_.sampleRate > 0.0) ? anchorPreview_.sampleRate : 44100.0;
    anchorPreview_.anchorSample = static_cast<int64_t>(std::llround(std::max(0.0, anchorSeconds) * sr));
    anchorPreview_.samplesPerPulse = std::max(1.0, secondsPerPulse * sr);
    anchorPreview_.pulsesPerBar = std::max(1, pulsesPerBar);
    anchorPreview_.isCompound68 = (isComp && pulsesPerBar == 6);
    anchorPreview_.isCompound128 = (isComp && pulsesPerBar == 12);
    anchorPreview_.lastTriggeredPulseIndex = -9223372036854775807LL;
}

void AudioEngine::stopAnchorPreview(bool clearCache) {
    anchorPreviewActive_.store(false, std::memory_order_release);
    std::lock_guard<std::mutex> pLock(anchorPreviewMutex_);
    anchorPreview_.activeClickPlaying = false;
    anchorPreview_.activeClickPos = 0;
    if (clearCache) {
        anchorPreview_.audio.reset();
        anchorPreviewCacheAudio_.reset();
        anchorPreviewCachePaths_.clear();
        anchorPreviewCacheSampleRate_ = 0.0;
    }
}

void AudioEngine::fadeOutAndStop(double durationSeconds) {
    if (!isPlaying_.load()) {
        return;
    }
    if (isPaused_.load() || fadeOutActive_.load(std::memory_order_relaxed)) {
        // Clicking Fade-Out while paused or already fading out performs an immediate hard stop
        stop();
        return;
    }

    const double clampedSec = std::clamp(durationSeconds, 0.1, 10.0);
    {
        std::lock_guard<std::mutex> lock(audioMutex_);
        const double curSr = currentSampleRate_.load(std::memory_order_relaxed);
        const double sr = (curSr > 0.0) ? curSr : 44100.0;
        fadeOutElapsedSamples_ = 0;
        fadeOutTotalSamples_ = std::max<int64_t>(1, static_cast<int64_t>(std::llround(clampedSec * sr)));
        clearQueuedSectionLocked();
        clearGoToClickLocked();
        clickLoop_.restartQueued = false;
        clickLoop_.restartBoundaryBar = -1;
        clickRestartQueued_.store(false, std::memory_order_relaxed);
        fadeOutActive_.store(true, std::memory_order_release);
    }
    if (ambientPadAutoStart_.load(std::memory_order_relaxed)) {
        ambientPad_.setEnabled(false);
    }
}

void AudioEngine::setMasterGain(float gain) {
    masterGain_.store(std::max(0.0f, std::min(4.0f, gain)));
}

void AudioEngine::setClickGain(float gain) {
    metronome_.setClickGain(gain);
}

void AudioEngine::setEighthClickGain(float gain) {
    metronome_.setEighthClickGain(gain);
}

void AudioEngine::setSixteenthClickGain(float gain) {
    metronome_.setSixteenthClickGain(gain);
}

void AudioEngine::setClickAccentEnabled(bool enabled) {
    std::lock_guard<std::mutex> lock(audioMutex_);
    metronome_.setClickAccentEnabled(enabled);
}

void AudioEngine::setClickSubdivisions(bool enableEighths, bool enableSixteenths, bool liveSectionOverride) {
    std::lock_guard<std::mutex> lock(audioMutex_);
    metronome_.setClickSubdivisions(enableEighths, enableSixteenths, liveSectionOverride);
}

void AudioEngine::setGuideGain(float gain) {
    const float boosted = std::clamp(gain * kGuideGainBoost, 0.0f, 8.0f);
    guideGainAtomic_.store(boosted, std::memory_order_relaxed);
    metronome_.setGuideGain(boosted);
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

void AudioEngine::setClickChannel(int channel) {
    metronome_.setClickChannel(channel);
}

void AudioEngine::setGuideChannel(int channel) {
    metronome_.setGuideChannel(channel);
}

void AudioEngine::setMidiOutputService(MidiOutputService* midiOut) {
    std::lock_guard<std::mutex> lock(audioMutex_);
    midiOut_ = midiOut;
    metronome_.setMidiOutputService(midiOut);
}

void AudioEngine::setTempo(int tempo) {
    std::lock_guard<std::mutex> lock(audioMutex_);
    metronome_.setTempo(tempo);
    const int origTempo = originalTrackTempo_.load(std::memory_order_relaxed);
    if (origTempo > 0 && metronome_.getPlaybackTempo() != origTempo && stretchBuses_.empty() && !loadedTracks_.empty()) {
        preparePitchShiftersLocked();
    }
}

void AudioEngine::setOriginalTrackTempo(int originalTempo) {
    int clamped = std::clamp(originalTempo > 0 ? originalTempo : 120, 20, 300);
    originalTrackTempo_.store(clamped, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lock(audioMutex_);
    const bool applyTempoMap = shouldApplyTempoMap();
    metronome_.setTempoMap(clamped, applyTempoMap ? activeTempoPoints_ : std::vector<TempoPoint>{});
    if (metronome_.getPlaybackTempo() != clamped && stretchBuses_.empty() && !loadedTracks_.empty()) {
        preparePitchShiftersLocked();
    }
    updateTimelineMetricsLocked();
}

void AudioEngine::setTimeSignature(const std::string& timeSignature) {
    std::lock_guard<std::mutex> lock(audioMutex_);
    metronome_.setTimeSignature(timeSignature);
    updateTimelineMetricsLocked();
    waveformVersion_.fetch_add(1, std::memory_order_relaxed);
}

void AudioEngine::setTrackMuted(int trackIndex, bool muted) {
    std::vector<LoadedTrack> tracksSnapshot;
    int64_t maxFrames = 0;
    bool updatedLoaded = false;
    {
        std::lock_guard<std::mutex> lock(audioMutex_);
        if (trackIndex >= 0 && trackIndex < static_cast<int>(loadedTracks_.size())) {
            loadedTracks_[trackIndex].track.muted = muted;
            tracksSnapshot = loadedTracks_;
            maxFrames = maxSongLengthFrames_;
            updatedLoaded = true;
        }
    }

    if (updatedLoaded) {
        auto peaks = computeWaveformPeaks(tracksSnapshot, maxFrames);
        {
            std::lock_guard<std::mutex> wfLock(waveformMutex_);
            waveformPeaks_ = peaks;
        }
        waveformVersion_.fetch_add(1, std::memory_order_relaxed);

        std::lock_guard<std::mutex> cacheLock(cacheMutex_);
        if (!activeCacheKey_.empty()) {
            auto it = songAudioCache_.find(activeCacheKey_);
            if (it != songAudioCache_.end() && it->second &&
                trackIndex < static_cast<int>(it->second->tracks.size())) {
                it->second->tracks[trackIndex].track.muted = muted;
                it->second->waveformPeaks = std::move(peaks);
            }
        }
        if (lastLoadedSong_.has_value()) {
            int fileIdx = 0;
            for (auto& t : lastLoadedSong_->tracks) {
                if (t.filePath.empty()) continue;
                if (fileIdx == trackIndex) {
                    t.muted = muted;
                    break;
                }
                ++fileIdx;
            }
        }
    } else {
        std::lock_guard<std::mutex> cacheLock(cacheMutex_);
        if (lastLoadedSong_.has_value()) {
            int fileIdx = 0;
            for (auto& t : lastLoadedSong_->tracks) {
                if (t.filePath.empty()) continue;
                if (fileIdx == trackIndex) {
                    t.muted = muted;
                    break;
                }
                ++fileIdx;
            }
        }
    }
}

void AudioEngine::setTrackGain(int trackIndex, float gain) {
    bool updatedLoaded = false;
    {
        std::lock_guard<std::mutex> lock(audioMutex_);
        if (trackIndex >= 0 && trackIndex < static_cast<int>(loadedTracks_.size())) {
            loadedTracks_[trackIndex].track.gain = gain;
            updatedLoaded = true;
        }
    }

    {
        std::lock_guard<std::mutex> cacheLock(cacheMutex_);
        if (!activeCacheKey_.empty()) {
            auto it = songAudioCache_.find(activeCacheKey_);
            if (it != songAudioCache_.end() && it->second &&
                trackIndex < static_cast<int>(it->second->tracks.size())) {
                it->second->tracks[trackIndex].track.gain = gain;
            }
        }
        if (lastLoadedSong_.has_value()) {
            int fileIdx = 0;
            for (auto& t : lastLoadedSong_->tracks) {
                if (t.filePath.empty()) continue;
                if (fileIdx == trackIndex) {
                    t.gain = gain;
                    break;
                }
                ++fileIdx;
            }
        }
    }

    if (!updatedLoaded) return;

    // Debounce waveform peak recomputation so dragging faders never blocks the GUI thread
    lastWaveformDirtyMs_.store(static_cast<int64_t>(juce::Time::getMillisecondCounterHiRes()), std::memory_order_relaxed);
    waveformRebuildPending_.store(true, std::memory_order_release);
}

void AudioEngine::flushPendingWaveformRebuild() {
    if (!waveformRebuildPending_.load(std::memory_order_acquire)) return;
    const int64_t nowMs = static_cast<int64_t>(juce::Time::getMillisecondCounterHiRes());
    if (nowMs - lastWaveformDirtyMs_.load(std::memory_order_relaxed) < 120) return;

    if (!waveformRebuildPending_.exchange(false, std::memory_order_acq_rel)) return;

    std::vector<LoadedTrack> tracksSnapshot;
    int64_t maxFrames = 0;
    {
        std::lock_guard<std::mutex> lock(audioMutex_);
        tracksSnapshot = loadedTracks_;
        maxFrames = maxSongLengthFrames_;
    }

    auto peaks = computeWaveformPeaks(tracksSnapshot, maxFrames);
    {
        std::lock_guard<std::mutex> wfLock(waveformMutex_);
        waveformPeaks_ = peaks;
    }
    waveformVersion_.fetch_add(1, std::memory_order_relaxed);

    std::lock_guard<std::mutex> cacheLock(cacheMutex_);
    if (!activeCacheKey_.empty()) {
        auto it = songAudioCache_.find(activeCacheKey_);
        if (it != songAudioCache_.end() && it->second) {
            it->second->waveformPeaks = std::move(peaks);
        }
    }
}

void AudioEngine::setTrackOutputChannel(int trackIndex, int channel, bool stereoOutput) {
    {
        std::lock_guard<std::mutex> lock(audioMutex_);
        if (trackIndex >= 0 && trackIndex < static_cast<int>(loadedTracks_.size())) {
            loadedTracks_[trackIndex].track.outputChannel = channel;
            loadedTracks_[trackIndex].track.stereoOutput = stereoOutput;
            preparePitchShiftersLocked();
        }
    }

    std::lock_guard<std::mutex> cacheLock(cacheMutex_);
    if (!activeCacheKey_.empty()) {
        auto it = songAudioCache_.find(activeCacheKey_);
        if (it != songAudioCache_.end() && it->second &&
            trackIndex >= 0 && trackIndex < static_cast<int>(it->second->tracks.size())) {
            it->second->tracks[trackIndex].track.outputChannel = channel;
            it->second->tracks[trackIndex].track.stereoOutput = stereoOutput;
        }
    }
    if (lastLoadedSong_.has_value()) {
        int fileIdx = 0;
        for (auto& t : lastLoadedSong_->tracks) {
            if (t.filePath.empty()) continue;
            if (fileIdx == trackIndex) {
                t.outputChannel = channel;
                t.stereoOutput = stereoOutput;
                break;
            }
            ++fileIdx;
        }
    }
}

std::pair<int, bool> AudioEngine::getTrackOutputRouting(int trackIndex) const {
    {
        std::lock_guard<std::mutex> lock(audioMutex_);
        if (trackIndex >= 0 && trackIndex < static_cast<int>(loadedTracks_.size())) {
            return { loadedTracks_[trackIndex].track.outputChannel,
                     loadedTracks_[trackIndex].track.stereoOutput };
        }
    }
    std::lock_guard<std::mutex> cacheLock(cacheMutex_);
    if (lastLoadedSong_.has_value()) {
        int fileIdx = 0;
        for (const auto& t : lastLoadedSong_->tracks) {
            if (t.filePath.empty()) continue;
            if (fileIdx == trackIndex) {
                return { t.outputChannel, t.stereoOutput };
            }
            ++fileIdx;
        }
    }
    return { -1, false };
}

void AudioEngine::setOutputChannelsForTest(int numChannels) {
    const int clamped = std::max(1, numChannels);
    currentOutputChannels_.store(clamped, std::memory_order_relaxed);
    activePeakChannels_.store(std::min(clamped, kMaxMeterChannels), std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lock(deviceStateMutex_);
        lastActiveOutputChannels_ = clamped;
    }
    if (onAudioDeviceChanged) {
        onAudioDeviceChanged();
    }
}

std::vector<float> AudioEngine::getOutputPeaks() {
    const int n = std::clamp(activePeakChannels_.load(std::memory_order_relaxed), 1, kMaxMeterChannels);
    std::vector<float> out(static_cast<size_t>(n), 0.0f);
    for (int i = 0; i < n; ++i) {
        out[static_cast<size_t>(i)] = outputPeaksAtomic_[static_cast<size_t>(i)].load(std::memory_order_relaxed);
    }
    return out;
}

void AudioEngine::audioDeviceAboutToStart(juce::AudioIODevice* device) {
    int chCount = currentOutputChannels_.load(std::memory_order_relaxed);
    const double prevSampleRate = currentSampleRate_.load(std::memory_order_relaxed);
    double newSampleRate = prevSampleRate;
    if (device) {
        newSampleRate = device->getCurrentSampleRate();
        if (newSampleRate > 1.0) {
            currentSampleRate_.store(newSampleRate, std::memory_order_relaxed);
        }
        int activeCh = device->getActiveOutputChannels().countNumberOfSetBits();
        if (activeCh <= 0) {
            activeCh = device->getOutputChannelNames().size();
        }
        chCount = std::max(1, activeCh);
        currentOutputChannels_.store(chCount, std::memory_order_relaxed);
    }
    outputLimiter_.prepare(newSampleRate > 1.0 ? newSampleRate : 44100.0);
    ambientPad_.setSampleRate(newSampleRate > 1.0 ? newSampleRate : 44100.0);
    const bool sampleRateChanged = std::abs(newSampleRate - prevSampleRate) > 1.0;
    if (sampleRateChanged && !getAmbientPadCustomPackId().empty()) {
        triggerCustomPadBufferLoad(ambientPad_.getPitchClass(), false);
    }

    renderScratchBuffer_.setSize(chCount, 2048);
    crossfadeScratchBuffer_.setSize(chCount, 2048);
    {
        std::lock_guard<std::mutex> aLock(audioMutex_);
        if (sampleRateChanged || !isPlaying_.load()) {
            metronome_.prepare(currentSampleRate_.load(std::memory_order_relaxed));
        }
        stretchBuses_.clear(); // Recreate stretchers cleanly for the new sample rate / channel count
        preparePitchShiftersLocked();
        updateTimelineMetricsLocked();
    }

    activePeakChannels_.store(std::min(chCount, kMaxMeterChannels), std::memory_order_relaxed);
    for (auto& p : outputPeaksAtomic_) {
        p.store(0.0f, std::memory_order_relaxed);
    }

    // If the audio device sample rate changed (e.g. switching between 44.1 kHz interface and 48 kHz AirPods),
    // re-resample cached stems and click/guide packs so backing tracks stay 100% locked to the click.
    if (sampleRateChanged) {
        std::optional<Song> songToReload;
        {
            std::lock_guard<std::mutex> cLock(cacheMutex_);
            preloadGeneration_++;
            preloadQueue_.clear();
            songAudioCache_.clear();
            activeCacheKey_.clear();
            activeTrackPaths_.clear();
            songToReload = lastLoadedSong_;
        }
        std::string clickPackToReload;
        std::string voicePackToReload;
        {
            std::lock_guard<std::mutex> gLock(guideAssetsMutex_);
            clickPackToReload = activeClickPack_;
            voicePackToReload = activeVoicePack_;
        }
        if (!clickPackToReload.empty()) {
            selectClickPack(clickPackToReload);
        }
        if (!voicePackToReload.empty()) {
            selectVoicePack(voicePackToReload);
        }
        if (songToReload.has_value()) {
            loadSong(*songToReload);
        }
    }
}

void AudioEngine::audioDeviceStopped() {
    for (auto& p : outputPeaksAtomic_) {
        p.store(0.0f, std::memory_order_relaxed);
    }
    // If CoreAudio stopped our stream unexpectedly (e.g. headphones/interface yanked), trigger hot-plug recovery
    if (openAudioDevice_ && !reconcilingAudioDevice_) {
        pendingDeviceReconcile_.store(true, std::memory_order_release);
        triggerAsyncUpdate();
    }
}

void AudioEngine::renderSegmentLocked(int scratchOffset,
                                      int segmentSamples,
                                      int numOutputChannels,
                                      bool playTracks,
                                      int64_t audioStartFrame,
                                      int64_t audioGateFrame) {
    const int64_t blockStartFrame = metronome_.getMetronomeFrame();
    const int64_t blockEndFrame = blockStartFrame + segmentSamples;
    const int64_t effectiveAudioStart = std::max(audioStartFrame, audioGateFrame);

    if (playTracks && blockEndFrame > effectiveAudioStart) {
        if (audioGateFrame > audioStartFrame &&
            blockStartFrame <= audioGateFrame &&
            blockEndFrame > audioGateFrame &&
            trackJumpFadeSamplesRemaining_ <= 0) {
            // Smooth 1.4ms micro-fade-in when cutting into mid-audio right at the end of Pre Song
            trackJumpFadeSamplesRemaining_ = kTrackJumpFadeSamples;
        }
        const int relOutOffset = static_cast<int>(std::max<int64_t>(0, effectiveAudioStart - blockStartFrame));
        const int outOffset = scratchOffset + relOutOffset;
        const int samplesForTrack = segmentSamples - relOutOffset;
        const int64_t playTimelineStart = blockStartFrame + relOutOffset;
        const int64_t outTrackStartPos = std::max<int64_t>(0, playTimelineStart - audioStartFrame);
        const int semitones = pitchSemitones_.load(std::memory_order_relaxed);

        // Compute exact source-samples-per-output-sample ratio so backing tracks stay 100% locked
        // to the metronome grid across both constant tempo and tempo-mapped ritardandos/accelerandos.
        const int origTempo = originalTrackTempo_.load(std::memory_order_relaxed);
        const int playTempo = metronome_.getPlaybackTempo();
        const double rawRate = (origTempo > 0 && playTempo > 0)
                                   ? (static_cast<double>(playTempo) / static_cast<double>(origTempo))
                                   : 1.0;
        const double exactRate = std::clamp(rawRate, kEngineMinSpeedRatio, kEngineMaxSpeedRatio);
        const bool isTimeStretched = std::abs(exactRate - 1.0) > 1e-6;

        if ((isTimeStretched || semitones != 0) && pitchOutScratch_.getNumSamples() < samplesForTrack) {
            pitchOutScratch_.setSize(2, samplesForTrack, false, false, true);
        }

        // Helper to mix a single track directly (bypassing Signalsmith Stretch) into renderScratchBuffer_
        constexpr float kInt16Scale = 1.0f / 32768.0f;
        auto mixTrackDirect = [&](LoadedTrack& lt, int64_t trackSamples, int available, int channelA) {
            const int trackChannels = lt.stream->getNumChannels();
            const float gain = lt.track.gain;
            const float scaledGain = gain * kInt16Scale;

            if (trackChannels >= 2) {
                const bool routeAsStereo = lt.track.stereoOutput && (channelA + 1 < numOutputChannels);
                if (routeAsStereo) {
                    lt.stream->forEachSlice(outTrackStartPos, available, [&](const int16_t* srcL, const int16_t* srcR, int sliceOff, int sliceLen) {
                        float* dstL = renderScratchBuffer_.getWritePointer(channelA) + outOffset + sliceOff;
                        float* dstR = renderScratchBuffer_.getWritePointer(channelA + 1) + outOffset + sliceOff;
                        if (srcR != nullptr) {
                            for (int i = 0; i < sliceLen; ++i) {
                                dstL[i] += static_cast<float>(srcL[i]) * scaledGain;
                                dstR[i] += static_cast<float>(srcR[i]) * scaledGain;
                            }
                        } else {
                            for (int i = 0; i < sliceLen; ++i) {
                                const float v = static_cast<float>(srcL[i]) * scaledGain;
                                dstL[i] += v;
                                dstR[i] += v;
                            }
                        }
                    });
                } else if (channelA < numOutputChannels) {
                    float* dst = renderScratchBuffer_.getWritePointer(channelA) + outOffset;
                    double sumEnergy = 0.0;
                    double diffEnergy = 0.0;
                    lt.stream->forEachSlice(outTrackStartPos, available, [&](const int16_t* srcL, const int16_t* srcR, int, int sliceLen) {
                        if (!srcR) return;
                        for (int i = 0; i < sliceLen; ++i) {
                            const float l = static_cast<float>(srcL[i]) * kInt16Scale;
                            const float r = static_cast<float>(srcR[i]) * kInt16Scale;
                            const float s = l + r;
                            const float d = l - r;
                            sumEnergy += static_cast<double>(s) * static_cast<double>(s);
                            diffEnergy += static_cast<double>(d) * static_cast<double>(d);
                        }
                    });
                    const double totalEnergy = sumEnergy + diffEnergy;
                    if (totalEnergy > 1e-10) {
                        const float blockCorr = static_cast<float>((sumEnergy - diffEnergy) / totalEnergy);
                        lt.smoothedCorrelation = lt.smoothedCorrelation * 0.85f + blockCorr * 0.15f;
                    }
                    const float posCorr = std::clamp(lt.smoothedCorrelation, 0.0f, 1.0f);
                    const float rmsSumGain = 1.0f / std::sqrt(2.0f * (1.0f + posCorr));
                    const float antiPhaseBlend = std::clamp(-lt.smoothedCorrelation, 0.0f, 1.0f);
                    const float targetGainL = (1.0f - antiPhaseBlend) * rmsSumGain + antiPhaseBlend;
                    const float targetGainR = (1.0f - antiPhaseBlend) * rmsSumGain;
                    const float startGainL = lt.monoGainL;
                    const float startGainR = lt.monoGainR;
                    const float invN = (available > 1) ? (1.0f / static_cast<float>(available - 1)) : 0.0f;
                    lt.stream->forEachSlice(outTrackStartPos, available, [&](const int16_t* srcL, const int16_t* srcR, int sliceOff, int sliceLen) {
                        if (srcR != nullptr) {
                            for (int i = 0; i < sliceLen; ++i) {
                                const float t = static_cast<float>(sliceOff + i) * invN;
                                const float gL = (startGainL + (targetGainL - startGainL) * t) * scaledGain;
                                const float gR = (startGainR + (targetGainR - startGainR) * t) * scaledGain;
                                dst[sliceOff + i] += static_cast<float>(srcL[i]) * gL + static_cast<float>(srcR[i]) * gR;
                            }
                        } else {
                            for (int i = 0; i < sliceLen; ++i) {
                                dst[sliceOff + i] += static_cast<float>(srcL[i]) * scaledGain;
                            }
                        }
                    });
                    lt.monoGainL = targetGainL;
                    lt.monoGainR = targetGainR;
                }
            } else if (channelA < numOutputChannels) {
                lt.stream->forEachSlice(outTrackStartPos, available, [&](const int16_t* srcL, const int16_t*, int sliceOff, int sliceLen) {
                    float* dst = renderScratchBuffer_.getWritePointer(channelA) + outOffset + sliceOff;
                    for (int i = 0; i < sliceLen; ++i) {
                        dst[i] += static_cast<float>(srcL[i]) * scaledGain;
                    }
                });
            }
            (void)trackSamples;
        };

        // Fast bypass when neither time-stretching nor pitch-shifting is active (0% DSP overhead)
        if (!isTimeStretched && semitones == 0) {
            for (auto& bus : stretchBuses_) {
                bus.primed = false;
            }
            for (auto& lt : loadedTracks_) {
                if (lt.track.muted || !lt.stream || lt.stream->getTotalSamples() == 0)
                    continue;
                const int64_t trackSamples = lt.stream->getTotalSamples();
                if (outTrackStartPos >= trackSamples)
                    continue;
                const int available = static_cast<int>(std::min<int64_t>(samplesForTrack, trackSamples - outTrackStartPos));
                if (available <= 0)
                    continue;
                const int channelA = std::clamp(lt.track.outputChannel, 0, std::max(0, numOutputChannels - 1));
                mixTrackDirect(lt, trackSamples, available, channelA);
                lt.position = outTrackStartPos + available;
            }
        } else {
            // 1. Mix any unstretched tracks directly (e.g. Drums/FX when pitch-shifting only at original tempo)
            if (!isTimeStretched) {
                for (auto& lt : loadedTracks_) {
                    if (!lt.pitchShiftExcluded || lt.track.muted || !lt.stream || lt.stream->getTotalSamples() == 0)
                        continue;
                    const int64_t trackSamples = lt.stream->getTotalSamples();
                    if (outTrackStartPos >= trackSamples)
                        continue;
                    const int available = static_cast<int>(std::min<int64_t>(samplesForTrack, trackSamples - outTrackStartPos));
                    if (available <= 0)
                        continue;
                    const int channelA = std::clamp(lt.track.outputChannel, 0, std::max(0, numOutputChannels - 1));
                    mixTrackDirect(lt, trackSamples, available, channelA);
                    lt.position = outTrackStartPos + available;
                }
            }

            // 2. Process each active StretchBus (sums all tracks sharing the same routing + pitch group
            //    BEFORE running Signalsmith Stretch -> ~8x-16x lower CPU than per-stem stretching!).
            const int64_t maxOutSamplesSong = isTimeStretched
                                                  ? static_cast<int64_t>(std::ceil(static_cast<double>(maxSongLengthFrames_) / exactRate))
                                                  : maxSongLengthFrames_;
            const int busAvailable = (outTrackStartPos < maxOutSamplesSong)
                                         ? static_cast<int>(std::min<int64_t>(samplesForTrack, maxOutSamplesSong - outTrackStartPos))
                                         : 0;

            for (auto& bus : stretchBuses_) {
                const bool busNeedsStretch = isTimeStretched || (!bus.key.pitchShiftExcluded && semitones != 0);
                if (!busNeedsStretch || !bus.stretcher || busAvailable <= 0) {
                    bus.primed = false;
                    continue;
                }

                // Helper that sums all unmuted tracks belonging to this bus across [srcStart .. srcStart + count)
                const int busCh = bus.key.routeAsStereo ? 2 : 1;
                auto fillBusFromTracks = [&](juce::AudioBuffer<float>& dst, int64_t srcStart, int count, bool& hasAnyTrack) {
                    hasAnyTrack = false;
                    for (int c = 0; c < busCh; ++c) {
                        juce::FloatVectorOperations::clear(dst.getWritePointer(c), count);
                    }
                    for (auto& lt : loadedTracks_) {
                        if (lt.track.muted || !lt.stream || lt.stream->getTotalSamples() == 0)
                            continue;
                        const int channelA = std::clamp(lt.track.outputChannel, 0, std::max(0, numOutputChannels - 1));
                        const int trkCh = lt.stream->getNumChannels();
                        const bool routeStereo = (trkCh >= 2) && lt.track.stereoOutput && (channelA + 1 < numOutputChannels);
                        if (channelA != bus.key.channelA ||
                            routeStereo != bus.key.routeAsStereo ||
                            lt.pitchShiftExcluded != bus.key.pitchShiftExcluded) {
                            continue;
                        }

                        hasAnyTrack = true;
                        const int64_t trackSamples = lt.stream->getTotalSamples();
                        const int64_t copyStart = std::max<int64_t>(0, srcStart);
                        const int64_t copyEnd = std::min<int64_t>(trackSamples, srcStart + count);
                        if (copyEnd <= copyStart) continue;

                        const int dstOff = static_cast<int>(copyStart - srcStart);
                        const int nCopy = static_cast<int>(copyEnd - copyStart);
                        const float scaledGain = lt.track.gain * kInt16Scale;

                        lt.stream->forEachSlice(copyStart, nCopy, [&](const int16_t* sL, const int16_t* sR, int sliceOff, int sliceLen) {
                            if (bus.key.routeAsStereo) {
                                float* dL = dst.getWritePointer(0) + dstOff + sliceOff;
                                float* dR = dst.getWritePointer(1) + dstOff + sliceOff;
                                if (sR != nullptr) {
                                    for (int i = 0; i < sliceLen; ++i) {
                                        dL[i] += static_cast<float>(sL[i]) * scaledGain;
                                        dR[i] += static_cast<float>(sR[i]) * scaledGain;
                                    }
                                } else {
                                    for (int i = 0; i < sliceLen; ++i) {
                                        const float v = static_cast<float>(sL[i]) * scaledGain;
                                        dL[i] += v;
                                        dR[i] += v;
                                    }
                                }
                            } else {
                                float* dM = dst.getWritePointer(0) + dstOff + sliceOff;
                                if (sR != nullptr) {
                                    const float g = scaledGain * 0.70710678f;
                                    for (int i = 0; i < sliceLen; ++i) {
                                        dM[i] += static_cast<float>(static_cast<int>(sL[i]) + static_cast<int>(sR[i])) * g;
                                    }
                                } else {
                                    for (int i = 0; i < sliceLen; ++i) {
                                        dM[i] += static_cast<float>(sL[i]) * scaledGain;
                                    }
                                }
                            }
                        });
                    }
                };

                auto& shifter = *bus.stretcher;
                const int inLat = shifter.inputLatency();
                const int outLat = shifter.outputLatency();
                const int outLatSrc = static_cast<int>(std::round(exactRate * static_cast<double>(outLat)));
                const int totalLatSrc = inLat + outLatSrc;

                const double desiredSrcStart = static_cast<double>(outTrackStartPos) * exactRate + static_cast<double>(totalLatSrc);
                const double desiredSrcEnd = static_cast<double>(outTrackStartPos + busAvailable) * exactRate + static_cast<double>(totalLatSrc);

                if (!bus.primed || std::abs(static_cast<double>(bus.inputPos) - desiredSrcStart) > 512.0) {
                    shifter.reset();
                    shifter.setTransposeSemitones(bus.key.pitchShiftExcluded ? 0.0f : static_cast<float>(semitones));
                    const int64_t primeSrcStart = static_cast<int64_t>(std::llround(static_cast<double>(outTrackStartPos) * exactRate));
                    const int primeIn = std::max(0, inLat + outLatSrc);
                    const int primeOut = std::max(0, static_cast<int>(std::round(static_cast<double>(inLat) / exactRate)) + outLat);
                    if (primeIn > 0 && primeOut > 0) {
                        if (pitchPrimeInScratch_.getNumSamples() < primeIn) {
                            pitchPrimeInScratch_.setSize(2, primeIn, false, false, true);
                        }
                        if (pitchPrimeOutScratch_.getNumSamples() < primeOut) {
                            pitchPrimeOutScratch_.setSize(2, primeOut, false, false, true);
                        }
                        bool anyPrime = false;
                        fillBusFromTracks(pitchPrimeInScratch_, primeSrcStart, primeIn, anyPrime);
                        if (!anyPrime) {
                            bus.primed = false;
                            continue;
                        }
                        float* pInPtrs[2] = { pitchPrimeInScratch_.getWritePointer(0), pitchPrimeInScratch_.getWritePointer(1) };
                        float* pOutPtrs[2] = { pitchPrimeOutScratch_.getWritePointer(0), pitchPrimeOutScratch_.getWritePointer(1) };
                        shifter.process(pInPtrs, primeIn, pOutPtrs, primeOut);
                    }
                    bus.primed = true;
                    bus.inputPos = primeSrcStart + primeIn;
                }

                const int64_t blockInStart = bus.inputPos;
                const int64_t blockInEnd = static_cast<int64_t>(std::llround(desiredSrcEnd));
                const int inputCount = std::max(0, static_cast<int>(blockInEnd - blockInStart));

                if (pitchInScratch_.getNumSamples() < std::max(1, inputCount)) {
                    pitchInScratch_.setSize(2, std::max(1, inputCount), false, false, true);
                }
                bool anyActive = false;
                if (inputCount > 0) {
                    fillBusFromTracks(pitchInScratch_, blockInStart, inputCount, anyActive);
                } else {
                    anyActive = true;
                }
                if (!anyActive) {
                    bus.primed = false;
                    continue;
                }

                float* inPtrs[2] = { pitchInScratch_.getWritePointer(0), pitchInScratch_.getWritePointer(1) };
                float* outPtrs[2] = { pitchOutScratch_.getWritePointer(0), pitchOutScratch_.getWritePointer(1) };
                shifter.process(inPtrs, inputCount, outPtrs, busAvailable);
                bus.inputPos = blockInStart + inputCount;

                const int chA = bus.key.channelA;
                if (bus.key.routeAsStereo && chA + 1 < numOutputChannels) {
                    juce::FloatVectorOperations::add(renderScratchBuffer_.getWritePointer(chA) + outOffset,
                                                     pitchOutScratch_.getReadPointer(0), busAvailable);
                    juce::FloatVectorOperations::add(renderScratchBuffer_.getWritePointer(chA + 1) + outOffset,
                                                     pitchOutScratch_.getReadPointer(1), busAvailable);
                } else if (chA < numOutputChannels) {
                    juce::FloatVectorOperations::add(renderScratchBuffer_.getWritePointer(chA) + outOffset,
                                                     pitchOutScratch_.getReadPointer(0), busAvailable);
                }
            }

            const int64_t srcPosNow = static_cast<int64_t>(std::llround(static_cast<double>(outTrackStartPos + busAvailable) * exactRate));
            for (auto& lt : loadedTracks_) {
                if (isTimeStretched || !lt.pitchShiftExcluded) {
                    lt.position = srcPosNow;
                }
            }
        }

        // Smooth 1-bar raised-cosine fade-in when starting partway through the song during the count-in bar
        if (sectionStartFadeEndFrame_ > sectionStartFadeStartFrame_ &&
            blockStartFrame < sectionStartFadeEndFrame_ && samplesForTrack > 0) {
            constexpr double kPi = 3.14159265358979323846;
            const double fadeStart = static_cast<double>(sectionStartFadeStartFrame_);
            const double invFadeLen = 1.0 / static_cast<double>(sectionStartFadeEndFrame_ - sectionStartFadeStartFrame_);
            const int64_t trackBlockStartFrame = blockStartFrame + relOutOffset;
            for (int i = 0; i < samplesForTrack; ++i) {
                const double t = std::clamp((static_cast<double>(trackBlockStartFrame + i) - fadeStart) * invFadeLen, 0.0, 1.0);
                const float env = static_cast<float>(0.5 * (1.0 - std::cos(kPi * t)));
                for (int ch = 0; ch < numOutputChannels; ++ch) {
                    renderScratchBuffer_.getWritePointer(ch)[outOffset + i] *= env;
                }
            }
        }

        // Apply a brief de-click fade-in to backing tracks right after a section jump
        if (trackJumpFadeSamplesRemaining_ > 0 && samplesForTrack > 0) {
            const int fadeCount = std::min(samplesForTrack, trackJumpFadeSamplesRemaining_);
            const int alreadyFaded = kTrackJumpFadeSamples - trackJumpFadeSamplesRemaining_;
            for (int ch = 0; ch < numOutputChannels; ++ch) {
                float* dst = renderScratchBuffer_.getWritePointer(ch) + outOffset;
                for (int i = 0; i < fadeCount; ++i) {
                    const float t = static_cast<float>(alreadyFaded + i) / static_cast<float>(kTrackJumpFadeSamples);
                    dst[i] *= t;
                }
            }
            trackJumpFadeSamplesRemaining_ -= fadeCount;
        }

        // Smooth raised-cosine fade-out of backing tracks ONLY when reverting to Click Loop
        // (Metronome click and Guide voice render afterwards at full volume)
        if (goToClickPending_.load(std::memory_order_relaxed) &&
            goToClickTargetFrame_ > goToClickFadeStartFrame_ && samplesForTrack > 0) {
            constexpr double kPi = 3.14159265358979323846;
            const double fadeStart = static_cast<double>(goToClickFadeStartFrame_);
            const double invFadeLen = 1.0 / static_cast<double>(goToClickTargetFrame_ - goToClickFadeStartFrame_);
            const int64_t trackBlockStartFrame = blockStartFrame + relOutOffset;
            for (int i = 0; i < samplesForTrack; ++i) {
                const double t = std::clamp((static_cast<double>(trackBlockStartFrame + i) - fadeStart) * invFadeLen, 0.0, 1.0);
                const float env = static_cast<float>(0.5 * (1.0 + std::cos(kPi * t)));
                for (int ch = 0; ch < numOutputChannels; ++ch) {
                    renderScratchBuffer_.getWritePointer(ch)[outOffset + i] *= env;
                }
            }
        }
    }

    // Render metronome and count-in on top (never faded by track jump fade-in)
    metronome_.renderBlock(renderScratchBuffer_, scratchOffset, segmentSamples);
}

void AudioEngine::renderCrossfadeOutLocked(int scratchOffset, int numSamples, int numOutputChannels) {
    if (!crossfadeOut_.active || numSamples <= 0 || numOutputChannels <= 0) {
        return;
    }

    const int64_t remainingFade = crossfadeOut_.totalFadeSamples - crossfadeOut_.elapsedSamples;
    if (remainingFade <= 0) {
        clearCrossfadeOutLocked();
        return;
    }

    const int samplesToRender = static_cast<int>(std::min<int64_t>(numSamples, remainingFade));
    if (samplesToRender <= 0) {
        clearCrossfadeOutLocked();
        return;
    }

    if (crossfadeScratchBuffer_.getNumChannels() != numOutputChannels ||
        crossfadeScratchBuffer_.getNumSamples() < samplesToRender) {
        crossfadeScratchBuffer_.setSize(numOutputChannels, samplesToRender, false, false, true);
    }
    crossfadeScratchBuffer_.clear();

    const int64_t outTrackStartPos = crossfadeOut_.outTrackPos;
    const double exactRate = std::clamp(crossfadeOut_.exactRate, kEngineMinSpeedRatio, kEngineMaxSpeedRatio);
    const int semitones = crossfadeOut_.semitones;
    const bool isTimeStretched = std::abs(exactRate - 1.0) > 1e-6;

    if ((isTimeStretched || semitones != 0) && pitchOutScratch_.getNumSamples() < samplesToRender) {
        pitchOutScratch_.setSize(2, samplesToRender, false, false, true);
    }

    constexpr float kInt16Scale = 1.0f / 32768.0f;
    auto mixTrackDirect = [&](LoadedTrack& lt, int available, int channelA) {
        const int trackChannels = lt.stream->getNumChannels();
        const float scaledGain = lt.track.gain * kInt16Scale;

        lt.stream->forEachSlice(outTrackStartPos, available, [&](const int16_t* srcL, const int16_t* srcR, int sliceOff, int sliceLen) {
            if (trackChannels >= 2 && srcR != nullptr) {
                const bool routeAsStereo = lt.track.stereoOutput && (channelA + 1 < numOutputChannels);
                if (routeAsStereo) {
                    float* dstL = crossfadeScratchBuffer_.getWritePointer(channelA) + sliceOff;
                    float* dstR = crossfadeScratchBuffer_.getWritePointer(channelA + 1) + sliceOff;
                    for (int i = 0; i < sliceLen; ++i) {
                        dstL[i] += static_cast<float>(srcL[i]) * scaledGain;
                        dstR[i] += static_cast<float>(srcR[i]) * scaledGain;
                    }
                } else if (channelA < numOutputChannels) {
                    float* dst = crossfadeScratchBuffer_.getWritePointer(channelA) + sliceOff;
                    const float g = scaledGain * 0.70710678f;
                    for (int i = 0; i < sliceLen; ++i) {
                        dst[i] += static_cast<float>(static_cast<int>(srcL[i]) + static_cast<int>(srcR[i])) * g;
                    }
                }
            } else if (channelA < numOutputChannels) {
                float* dst = crossfadeScratchBuffer_.getWritePointer(channelA) + sliceOff;
                for (int i = 0; i < sliceLen; ++i) {
                    dst[i] += static_cast<float>(srcL[i]) * scaledGain;
                }
            }
        });
    };

    if (!isTimeStretched && semitones == 0) {
        for (auto& lt : crossfadeOut_.tracks) {
            if (lt.track.muted || !lt.stream || lt.stream->getTotalSamples() == 0) continue;
            const int64_t trackSamples = lt.stream->getTotalSamples();
            if (outTrackStartPos >= trackSamples) continue;
            const int available = static_cast<int>(std::min<int64_t>(samplesToRender, trackSamples - outTrackStartPos));
            if (available <= 0) continue;
            const int channelA = std::clamp(lt.track.outputChannel, 0, std::max(0, numOutputChannels - 1));
            mixTrackDirect(lt, available, channelA);
        }
    } else {
        if (!isTimeStretched) {
            for (auto& lt : crossfadeOut_.tracks) {
                if (!lt.pitchShiftExcluded || lt.track.muted || !lt.stream || lt.stream->getTotalSamples() == 0) continue;
                const int64_t trackSamples = lt.stream->getTotalSamples();
                if (outTrackStartPos >= trackSamples) continue;
                const int available = static_cast<int>(std::min<int64_t>(samplesToRender, trackSamples - outTrackStartPos));
                if (available <= 0) continue;
                const int channelA = std::clamp(lt.track.outputChannel, 0, std::max(0, numOutputChannels - 1));
                mixTrackDirect(lt, available, channelA);
            }
        }

        const int64_t maxOutSamplesSong = isTimeStretched
                                              ? static_cast<int64_t>(std::ceil(static_cast<double>(crossfadeOut_.maxSongLengthFrames) / exactRate))
                                              : crossfadeOut_.maxSongLengthFrames;
        const int busAvailable = (outTrackStartPos < maxOutSamplesSong)
                                     ? static_cast<int>(std::min<int64_t>(samplesToRender, maxOutSamplesSong - outTrackStartPos))
                                     : 0;

        for (auto& bus : crossfadeOut_.stretchBuses) {
            const bool busNeedsStretch = isTimeStretched || (!bus.key.pitchShiftExcluded && semitones != 0);
            if (!busNeedsStretch || !bus.stretcher || busAvailable <= 0) continue;

            const int busCh = bus.key.routeAsStereo ? 2 : 1;
            auto fillBus = [&](juce::AudioBuffer<float>& dst, int64_t srcStart, int count, bool& hasAny) {
                hasAny = false;
                for (int c = 0; c < busCh; ++c) {
                    juce::FloatVectorOperations::clear(dst.getWritePointer(c), count);
                }
                for (auto& lt : crossfadeOut_.tracks) {
                    if (lt.track.muted || !lt.stream || lt.stream->getTotalSamples() == 0) continue;
                    const int channelA = std::clamp(lt.track.outputChannel, 0, std::max(0, numOutputChannels - 1));
                    const int trkCh = lt.stream->getNumChannels();
                    const bool routeStereo = (trkCh >= 2) && lt.track.stereoOutput && (channelA + 1 < numOutputChannels);
                    if (channelA != bus.key.channelA || routeStereo != bus.key.routeAsStereo ||
                        lt.pitchShiftExcluded != bus.key.pitchShiftExcluded) {
                        continue;
                    }
                    hasAny = true;
                    const int64_t trackSamples = lt.stream->getTotalSamples();
                    const int64_t copyStart = std::max<int64_t>(0, srcStart);
                    const int64_t copyEnd = std::min<int64_t>(trackSamples, srcStart + count);
                    if (copyEnd <= copyStart) continue;
                    const int dstOff = static_cast<int>(copyStart - srcStart);
                    const int nCopy = static_cast<int>(copyEnd - copyStart);
                    const float scaledGain = lt.track.gain * kInt16Scale;
                    lt.stream->forEachSlice(copyStart, nCopy, [&](const int16_t* sL, const int16_t* sR, int sliceOff, int sliceLen) {
                        if (bus.key.routeAsStereo) {
                            float* dL = dst.getWritePointer(0) + dstOff + sliceOff;
                            float* dR = dst.getWritePointer(1) + dstOff + sliceOff;
                            if (sR) {
                                for (int i = 0; i < sliceLen; ++i) { dL[i] += static_cast<float>(sL[i]) * scaledGain; dR[i] += static_cast<float>(sR[i]) * scaledGain; }
                            } else {
                                for (int i = 0; i < sliceLen; ++i) { const float v = static_cast<float>(sL[i]) * scaledGain; dL[i] += v; dR[i] += v; }
                            }
                        } else {
                            float* dM = dst.getWritePointer(0) + dstOff + sliceOff;
                            if (sR) {
                                const float g = scaledGain * 0.70710678f;
                                for (int i = 0; i < sliceLen; ++i) dM[i] += static_cast<float>(static_cast<int>(sL[i]) + static_cast<int>(sR[i])) * g;
                            } else {
                                for (int i = 0; i < sliceLen; ++i) dM[i] += static_cast<float>(sL[i]) * scaledGain;
                            }
                        }
                    });
                }
            };

            auto& shifter = *bus.stretcher;
            const int inLat = shifter.inputLatency();
            const int outLat = shifter.outputLatency();
            const int totalLatSrc = inLat + static_cast<int>(std::round(exactRate * static_cast<double>(outLat)));
            const double desiredSrcEnd = static_cast<double>(outTrackStartPos + busAvailable) * exactRate + static_cast<double>(totalLatSrc);
            const int64_t blockInStart = bus.inputPos;
            const int64_t blockInEnd = static_cast<int64_t>(std::llround(desiredSrcEnd));
            const int inputCount = std::max(0, static_cast<int>(blockInEnd - blockInStart));

            if (pitchInScratch_.getNumSamples() < std::max(1, inputCount)) {
                pitchInScratch_.setSize(2, std::max(1, inputCount), false, false, true);
            }
            bool anyActive = false;
            if (inputCount > 0) fillBus(pitchInScratch_, blockInStart, inputCount, anyActive);
            else anyActive = true;
            if (!anyActive) continue;

            float* inPtrs[2] = { pitchInScratch_.getWritePointer(0), pitchInScratch_.getWritePointer(1) };
            float* outPtrs[2] = { pitchOutScratch_.getWritePointer(0), pitchOutScratch_.getWritePointer(1) };
            shifter.process(inPtrs, inputCount, outPtrs, busAvailable);
            bus.inputPos = blockInStart + inputCount;

            const int chA = bus.key.channelA;
            if (bus.key.routeAsStereo && chA + 1 < numOutputChannels) {
                float* dstL = crossfadeScratchBuffer_.getWritePointer(chA);
                float* dstR = crossfadeScratchBuffer_.getWritePointer(chA + 1);
                const float* sL = pitchOutScratch_.getReadPointer(0);
                const float* sR = pitchOutScratch_.getReadPointer(1);
                for (int i = 0; i < busAvailable; ++i) { dstL[i] += sL[i]; dstR[i] += sR[i]; }
            } else if (chA < numOutputChannels) {
                float* dst = crossfadeScratchBuffer_.getWritePointer(chA);
                const float* sM = pitchOutScratch_.getReadPointer(0);
                for (int i = 0; i < busAvailable; ++i) dst[i] += sM[i];
            }
        }
    }

    // Apply smooth raised-cosine fade-out envelope (1.0 -> 0.0) and sum into renderScratchBuffer_
    const double invTotal = 1.0 / static_cast<double>(std::max<int64_t>(1, crossfadeOut_.totalFadeSamples));
    constexpr double kPi = 3.14159265358979323846;
    for (int ch = 0; ch < numOutputChannels; ++ch) {
        const float* src = crossfadeScratchBuffer_.getReadPointer(ch);
        float* dst = renderScratchBuffer_.getWritePointer(ch) + scratchOffset;
        for (int i = 0; i < samplesToRender; ++i) {
            const double p = std::clamp(static_cast<double>(crossfadeOut_.elapsedSamples + i) * invTotal, 0.0, 1.0);
            const float env = static_cast<float>(0.5 * (1.0 + std::cos(kPi * p)));
            dst[i] += src[i] * env;
        }
    }

    crossfadeOut_.outTrackPos += samplesToRender;
    crossfadeOut_.elapsedSamples += samplesToRender;
    if (crossfadeOut_.elapsedSamples >= crossfadeOut_.totalFadeSamples) {
        clearCrossfadeOutLocked();
    }
}

bool AudioEngine::setAmbientPadKey(const std::string& keyName) {
    auto pc = parseKeyToPitchClass(keyName);
    if (!pc.has_value()) return false;
    setAmbientPadPitchClass(*pc);
    return true;
}

void AudioEngine::setAmbientPadPitchClass(int pc) {
    int norm = pc % 12;
    if (norm < 0) norm += 12;
    const bool changed = (ambientPad_.getPitchClass() != norm);
    ambientPad_.setPitchClass(norm);
    if (changed && !getAmbientPadCustomPackId().empty()) {
        triggerCustomPadBufferLoad(norm, false);
    }
}

void AudioEngine::setAmbientPadPreset(AmbientPadPreset preset) {
    ambientPad_.setPreset(preset);
    clearAmbientPadCustomPack();
}

bool AudioEngine::selectAmbientPadCustomPack(const std::string& packId, bool loadSynchronously) {
    auto packOpt = PadPackService::findCustomPadPack(packId);
    if (!packOpt.has_value()) {
        clearAmbientPadCustomPack();
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(customPadMutex_);
        customPadPackId_ = packOpt->id;
        activeCustomPadPack_ = *packOpt;
    }
    triggerCustomPadBufferLoad(ambientPad_.getPitchClass(), loadSynchronously);
    return true;
}

void AudioEngine::clearAmbientPadCustomPack() {
    customPadLoadGen_.fetch_add(1, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lock(customPadMutex_);
        customPadPackId_.clear();
        activeCustomPadPack_.reset();
    }
    ambientPad_.clearCustomSample();
}

std::string AudioEngine::getAmbientPadCustomPackId() const {
    std::lock_guard<std::mutex> lock(customPadMutex_);
    return customPadPackId_;
}

void AudioEngine::invalidateCustomPadCache(const std::string& packId) {
    bool clearedActive = false;
    {
        std::lock_guard<std::mutex> lock(customPadMutex_);
        if (packId.empty()) {
            customPadBufferCache_.clear();
        } else {
            const std::string prefix = packId + "|";
            for (auto it = customPadBufferCache_.begin(); it != customPadBufferCache_.end(); ) {
                if (it->first.rfind(prefix, 0) == 0) {
                    it = customPadBufferCache_.erase(it);
                } else {
                    ++it;
                }
            }
            if (customPadPackId_ == packId) {
                customPadPackId_.clear();
                activeCustomPadPack_.reset();
                clearedActive = true;
            }
        }
    }
    if (clearedActive) {
        customPadLoadGen_.fetch_add(1, std::memory_order_relaxed);
        ambientPad_.clearCustomSample();
    }
}

std::shared_ptr<const AmbientPadSampleBuffer> AudioEngine::prepareCustomPadBuffer(const std::string& filePath,
                                                                                  int semitoneShift,
                                                                                  double targetSampleRate) {
    if (filePath.empty()) return nullptr;
    const double dstSr = std::clamp(targetSampleRate > 1.0 ? targetSampleRate : 44100.0, 8000.0, 384000.0);

    juce::AudioFormatManager fm;
    fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader(fm.createReaderFor(juce::File(filePath)));
    if (!reader || reader->lengthInSamples <= 0 || reader->sampleRate <= 0.0) {
        return nullptr;
    }

    const double srcSr = reader->sampleRate;
    // Cap decoded length to 5 minutes so huge files never consume excessive RAM
    const int64_t maxSrcFrames = static_cast<int64_t>(std::llround(srcSr * 300.0));
    const int srcFrames = static_cast<int>(std::min<int64_t>(reader->lengthInSamples, maxSrcFrames));
    if (srcFrames < 64) return nullptr;

    const int srcCh = std::max(1, static_cast<int>(reader->numChannels));
    juce::AudioBuffer<float> raw(std::min(2, srcCh), srcFrames);
    if (!reader->read(&raw, 0, srcFrames, 0, true, srcCh > 1)) {
        return nullptr;
    }

    std::vector<float> stereoL(static_cast<size_t>(srcFrames), 0.0f);
    std::vector<float> stereoR(static_cast<size_t>(srcFrames), 0.0f);
    const float* r0 = raw.getReadPointer(0);
    const float* r1 = (raw.getNumChannels() > 1) ? raw.getReadPointer(1) : r0;
    std::copy(r0, r0 + srcFrames, stereoL.begin());
    std::copy(r1, r1 + srcFrames, stereoR.begin());

    // Resample to target output sample rate using 4-point cubic Hermite interpolation when needed
    if (std::abs(srcSr - dstSr) > 1.0) {
        const double ratio = srcSr / dstSr;
        const int dstFrames = std::max(64, static_cast<int>(std::llround(static_cast<double>(srcFrames) / ratio)));
        std::vector<float> resL(static_cast<size_t>(dstFrames), 0.0f);
        std::vector<float> resR(static_cast<size_t>(dstFrames), 0.0f);

        auto hermite = [](const std::vector<float>& s, double pos) -> float {
            const int n = static_cast<int>(s.size());
            const int i1 = std::clamp(static_cast<int>(std::floor(pos)), 0, n - 1);
            const float t = static_cast<float>(pos - static_cast<double>(i1));
            const float xm1 = s[static_cast<size_t>(std::max(0, i1 - 1))];
            const float x0  = s[static_cast<size_t>(i1)];
            const float x1  = s[static_cast<size_t>(std::min(n - 1, i1 + 1))];
            const float x2  = s[static_cast<size_t>(std::min(n - 1, i1 + 2))];
            const float c0 = x0;
            const float c1 = 0.5f * (x1 - xm1);
            const float c2 = xm1 - 2.5f * x0 + 2.0f * x1 - 0.5f * x2;
            const float c3 = 0.5f * (x2 - xm1) + 1.5f * (x0 - x1);
            return ((c3 * t + c2) * t + c1) * t + c0;
        };

        for (int i = 0; i < dstFrames; ++i) {
            const double srcPos = static_cast<double>(i) * ratio;
            resL[static_cast<size_t>(i)] = hermite(stereoL, srcPos);
            resR[static_cast<size_t>(i)] = hermite(stereoR, srcPos);
        }
        stereoL = std::move(resL);
        stereoR = std::move(resR);
    }

    // Offline polyphonic pitch-shift via Signalsmith Stretch when transposing from a different key
    const int clampedSemi = std::clamp(semitoneShift, -6, 6);
    if (clampedSemi != 0) {
        const int totalFrames = static_cast<int>(stereoL.size());
        signalsmith::stretch::SignalsmithStretch<float> stretch;
        stretch.presetDefault(2, static_cast<float>(dstSr), false);
        stretch.setTransposeSemitones(static_cast<float>(clampedSemi));

        const int inLat = stretch.inputLatency();
        const int outLat = stretch.outputLatency();
        const int totalLat = inLat + outLat;

        std::vector<float> shiftedL(static_cast<size_t>(totalFrames), 0.0f);
        std::vector<float> shiftedR(static_cast<size_t>(totalFrames), 0.0f);

        constexpr int kBlock = 2048;
        std::vector<float> inB0(kBlock, 0.0f), inB1(kBlock, 0.0f);
        std::vector<float> outB0(kBlock, 0.0f), outB1(kBlock, 0.0f);

        // Prime stretcher latency
        int srcRead = 0;
        int written = 0;
        int discard = totalLat;
        while (written < totalFrames) {
            for (int i = 0; i < kBlock; ++i) {
                const int idx = (srcRead < totalFrames) ? srcRead : (totalFrames - 1);
                inB0[static_cast<size_t>(i)] = stereoL[static_cast<size_t>(idx)];
                inB1[static_cast<size_t>(i)] = stereoR[static_cast<size_t>(idx)];
                ++srcRead;
            }
            float* inPtrs[2] = { inB0.data(), inB1.data() };
            float* outPtrs[2] = { outB0.data(), outB1.data() };
            stretch.process(inPtrs, kBlock, outPtrs, kBlock);

            int start = 0;
            if (discard > 0) {
                const int skip = std::min(discard, kBlock);
                discard -= skip;
                start = skip;
            }
            for (int i = start; i < kBlock && written < totalFrames; ++i, ++written) {
                shiftedL[static_cast<size_t>(written)] = outB0[static_cast<size_t>(i)];
                shiftedR[static_cast<size_t>(written)] = outB1[static_cast<size_t>(i)];
            }
        }
        stereoL = std::move(shiftedL);
        stereoR = std::move(shiftedR);
    }

    auto buf = std::make_shared<AmbientPadSampleBuffer>();
    buf->sampleRate = dstSr;
    buf->left = std::move(stereoL);
    buf->right = std::move(stereoR);

    const int n = buf->numFrames();
    if (n < 64) return nullptr;

    // Seamless internal loop framing: skip initial attack transient (~1s or 10%), then equal-power
    // crossfade the tail (~2.5s or 30%) cleanly back into loopStart so any DAW/Spitfire bounce loops endlessly.
    buf->loopStart = std::min(static_cast<int>(std::llround(dstSr * 1.0)), n / 10);
    const int loopBody = std::max(0, n - buf->loopStart);
    buf->loopXfadeLen = std::min(static_cast<int>(std::llround(dstSr * 2.5)), loopBody / 3);
    if (buf->loopStart + buf->loopXfadeLen * 2 > n) {
        buf->loopXfadeLen = std::max(0, (n - buf->loopStart) / 2 - 1);
    }
    return buf;
}

void AudioEngine::triggerCustomPadBufferLoad(int pitchClass, bool loadSynchronously) {
    int normPc = pitchClass % 12;
    if (normPc < 0) normPc += 12;

    const double curSr = currentSampleRate_.load(std::memory_order_relaxed);
    const double sr = (curSr > 1.0) ? curSr : 44100.0;

    std::string packId;
    std::string filePath;
    int semitoneShift = 0;
    std::string cacheKey;
    std::shared_ptr<const AmbientPadSampleBuffer> cached;

    {
        std::lock_guard<std::mutex> lock(customPadMutex_);
        if (!activeCustomPadPack_.has_value() || customPadPackId_.empty()) {
            return;
        }
        packId = customPadPackId_;
        cacheKey = packId + "|" + std::to_string(normPc) + "|" + std::to_string(static_cast<int>(std::llround(sr)));
        auto it = customPadBufferCache_.find(cacheKey);
        if (it != customPadBufferCache_.end() && it->second && it->second->isValid()) {
            cached = it->second;
        } else {
            auto resolved = activeCustomPadPack_->resolveFileAndSemitoneShift(normPc);
            filePath = resolved.first;
            semitoneShift = resolved.second;
        }
    }

    if (cached) {
        ambientPad_.setCustomSampleBuffer(std::move(cached));
        return;
    }
    if (filePath.empty()) {
        return;
    }

    const uint64_t gen = customPadLoadGen_.fetch_add(1, std::memory_order_relaxed) + 1;
    if (loadSynchronously) {
        auto prepared = prepareCustomPadBuffer(filePath, semitoneShift, sr);
        if (prepared && prepared->isValid()) {
            {
                std::lock_guard<std::mutex> lock(customPadMutex_);
                if (customPadPackId_ == packId) {
                    customPadBufferCache_[cacheKey] = prepared;
                }
            }
            if (customPadLoadGen_.load(std::memory_order_relaxed) == gen) {
                ambientPad_.setCustomSampleBuffer(std::move(prepared));
            }
        }
        return;
    }

    auto alive = aliveFlag_;
    std::thread([this, alive, gen, packId, cacheKey, filePath, semitoneShift, sr]() {
        auto prepared = prepareCustomPadBuffer(filePath, semitoneShift, sr);
        if (!alive->load(std::memory_order_acquire) || !prepared || !prepared->isValid()) {
            return;
        }
        {
            std::lock_guard<std::mutex> lock(customPadMutex_);
            if (customPadPackId_ != packId) return;
            customPadBufferCache_[cacheKey] = prepared;
        }
        if (customPadLoadGen_.load(std::memory_order_relaxed) == gen) {
            ambientPad_.setCustomSampleBuffer(std::move(prepared));
        }
    }).detach();
}

bool AudioEngine::renderAmbientPadIntoChannels(float* const* channelPtrs,
                                               int numChannels,
                                               int numSamples,
                                               float externalGainScale) {
    if (channelPtrs == nullptr || numChannels <= 0 || numSamples <= 0) {
        return false;
    }
    if (!ambientPad_.isAudible()) {
        return false;
    }
    const int chA = std::clamp(ambientPad_.getOutputChannel(), 0, numChannels - 1);
    const bool useStereo = ambientPad_.isStereoOutput() && (chA + 1 < numChannels) && (channelPtrs[chA + 1] != nullptr);
    float* outL = channelPtrs[chA];
    float* outR = useStereo ? channelPtrs[chA + 1] : nullptr;
    if (outL == nullptr) {
        return false;
    }
    return ambientPad_.renderAdd(outL, outR, numSamples, externalGainScale);
}

void AudioEngine::audioDeviceIOCallbackWithContext(const float* const*,
                                                   int,
                                                   float* const* outputChannelData,
                                                   int numOutputChannels,
                                                   int numSamples,
                                                   const juce::AudioIODeviceCallbackContext&) {
    // 1. Zero all hardware output channels to avoid stale buffer artifacts
    for (int ch = 0; ch < numOutputChannels; ++ch) {
        if (outputChannelData[ch]) {
            juce::FloatVectorOperations::clear(outputChannelData[ch], numSamples);
        }
    }

    if (!isPlaying_.load() || isPaused_.load()) {
        float guidePeak = 0.0f;
        const int guideCh = std::clamp(metronome_.getGuideChannel(), 0, std::max(0, numOutputChannels - 1));
        if (anchorPreviewActive_.load(std::memory_order_acquire)) {
            std::unique_lock<std::mutex> pLock(anchorPreviewMutex_, std::try_to_lock);
            if (pLock.owns_lock() && anchorPreview_.audio && anchorPreview_.audio->getNumSamples() > 0) {
                const auto& buf = *anchorPreview_.audio;
                const int64_t totalSamples = buf.getNumSamples();
                const int64_t pos = anchorPreview_.currentSample;
                const int toRender = static_cast<int>(std::min<int64_t>(numSamples, std::max<int64_t>(0, totalSamples - pos)));
                const float mGain = masterGain_.load(std::memory_order_relaxed);
                const float cGain = metronome_.getClickGain() * mGain;
                const int clickCh = std::clamp(metronome_.getClickChannel(), 0, std::max(0, numOutputChannels - 1));

                if (toRender > 0) {
                    const float* srcL = buf.getReadPointer(0) + pos;
                    const float* srcR = (buf.getNumChannels() > 1) ? (buf.getReadPointer(1) + pos) : srcL;

                    if (numOutputChannels >= 2 && outputChannelData[0] && outputChannelData[1]) {
                        for (int i = 0; i < toRender; ++i) {
                            outputChannelData[0][i] += srcL[i] * mGain;
                            outputChannelData[1][i] += srcR[i] * mGain;
                        }
                    } else if (numOutputChannels >= 1 && outputChannelData[0]) {
                        for (int i = 0; i < toRender; ++i) {
                            outputChannelData[0][i] += 0.5f * (srcL[i] + srcR[i]) * mGain;
                        }
                    }

                    // Render beat-grid click pulses locked to anchorSample
                    const double spp = std::max(1.0, anchorPreview_.samplesPerPulse);
                    const int ppb = std::max(1, anchorPreview_.pulsesPerBar);
                    for (int i = 0; i < toRender; ++i) {
                        const int64_t sampleIdx = pos + i;
                        const double rel = static_cast<double>(sampleIdx - anchorPreview_.anchorSample);
                        const int64_t pulseIdx = static_cast<int64_t>(std::floor(rel / spp));
                        const int64_t pulseStartSample = anchorPreview_.anchorSample +
                                                         static_cast<int64_t>(std::llround(static_cast<double>(pulseIdx) * spp));

                        if (sampleIdx >= pulseStartSample && pulseIdx != anchorPreview_.lastTriggeredPulseIndex) {
                            anchorPreview_.lastTriggeredPulseIndex = pulseIdx;
                            int beatInBar = static_cast<int>(pulseIdx % ppb);
                            if (beatInBar < 0) beatInBar += ppb;

                            bool isAccent = false;
                            bool shouldPlay = true;
                            if (anchorPreview_.isCompound68) {
                                isAccent = (beatInBar == 0);
                                shouldPlay = (beatInBar == 0 || beatInBar == 3);
                            } else if (anchorPreview_.isCompound128) {
                                isAccent = (beatInBar % 3 == 0);
                                shouldPlay = (beatInBar % 3 == 0);
                            } else {
                                isAccent = (beatInBar == 0);
                            }

                            if (shouldPlay) {
                                anchorPreview_.activeClickIsAccent = isAccent;
                                anchorPreview_.activeClickPlaying = true;
                                anchorPreview_.activeClickPos = 0;
                            }
                        }

                        if (anchorPreview_.activeClickPlaying) {
                            const auto& cBuf = anchorPreview_.activeClickIsAccent
                                                   ? anchorPreview_.accentClick
                                                   : anchorPreview_.quarterClick;
                            if (cBuf.getNumChannels() > 0 && anchorPreview_.activeClickPos < cBuf.getNumSamples()) {
                                const float cs = cBuf.getSample(0, anchorPreview_.activeClickPos) * cGain;
                                if (outputChannelData[clickCh]) {
                                    outputChannelData[clickCh][i] += cs;
                                }
                                // In stereo desktop setups where clickCh == 0, also mirror lightly on Ch 1 for balanced headphones preview
                                if (clickCh == 0 && numOutputChannels >= 2 && outputChannelData[1]) {
                                    outputChannelData[1][i] += cs;
                                }
                                ++anchorPreview_.activeClickPos;
                                if (anchorPreview_.activeClickPos >= cBuf.getNumSamples()) {
                                    anchorPreview_.activeClickPlaying = false;
                                }
                            } else {
                                anchorPreview_.activeClickPlaying = false;
                            }
                        }
                    }

                    for (int ch = 0; ch < numOutputChannels; ++ch) {
                        if (outputChannelData[ch]) {
                            outputLimiter_.processChannel(ch, outputChannelData[ch], toRender);
                        }
                    }

                    anchorPreview_.currentSample = pos + toRender;
                    anchorPreviewPosSeconds_.store(
                        static_cast<double>(anchorPreview_.currentSample) / std::max(1.0, anchorPreview_.sampleRate),
                        std::memory_order_relaxed);
                }

                if (anchorPreview_.currentSample >= totalSamples) {
                    anchorPreviewActive_.store(false, std::memory_order_release);
                }
            }
        }
        if (guideAnnouncementActive_.load(std::memory_order_acquire)) {
            std::unique_lock<std::mutex> gLock(guideAnnouncementMutex_, std::try_to_lock);
            if (gLock.owns_lock() && guideAnnouncementBuffer_ && guideAnnouncementBuffer_->getNumSamples() > 0) {
                const int total = guideAnnouncementBuffer_->getNumSamples();
                const int remaining = std::max(0, total - guideAnnouncementPos_);
                const int toCopy = std::min(numSamples, remaining);
                if (toCopy > 0 && guideCh < numOutputChannels && outputChannelData[guideCh]) {
                    const float gGain = guideGainAtomic_.load(std::memory_order_relaxed) * masterGain_.load();
                    const float* src = guideAnnouncementBuffer_->getReadPointer(0) + guideAnnouncementPos_;
                    float* dst = outputChannelData[guideCh];
                    juce::FloatVectorOperations::addWithMultiply(dst, src, gGain, toCopy);
                    outputLimiter_.processChannel(guideCh, dst, toCopy);
                    auto range = juce::FloatVectorOperations::findMinAndMax(dst, toCopy);
                    guidePeak = std::max(std::abs(range.getStart()), std::abs(range.getEnd()));
                }
                guideAnnouncementPos_ += toCopy;
                if (guideAnnouncementPos_ >= total) {
                    guideAnnouncementActive_.store(false, std::memory_order_release);
                }
            }
        }

        const bool padRendered = renderAmbientPadIntoChannels(outputChannelData,
                                                              numOutputChannels,
                                                              numSamples,
                                                              masterGain_.load(std::memory_order_relaxed));
        if (padRendered) {
            const int padChA = std::clamp(ambientPad_.getOutputChannel(), 0, std::max(0, numOutputChannels - 1));
            if (outputChannelData[padChA]) {
                outputLimiter_.processChannel(padChA, outputChannelData[padChA], numSamples);
            }
            if (ambientPad_.isStereoOutput() && padChA + 1 < numOutputChannels && outputChannelData[padChA + 1]) {
                outputLimiter_.processChannel(padChA + 1, outputChannelData[padChA + 1], numSamples);
            }
        }

        const int meterCh = std::min(numOutputChannels, kMaxMeterChannels);
        if (meterCh > 0) {
            activePeakChannels_.store(std::max(1, meterCh), std::memory_order_relaxed);
        }
        const int n = std::clamp(activePeakChannels_.load(std::memory_order_relaxed), 1, kMaxMeterChannels);
        for (int ch = 0; ch < n; ++ch) {
            const float prev = outputPeaksAtomic_[static_cast<size_t>(ch)].load(std::memory_order_relaxed);
            float next = (prev > 1e-4f) ? (prev * 0.82f) : 0.0f;
            if (padRendered && ch < numOutputChannels && outputChannelData[ch]) {
                auto range = juce::FloatVectorOperations::findMinAndMax(outputChannelData[ch], numSamples);
                const float chPeak = std::max(std::abs(range.getStart()), std::abs(range.getEnd()));
                if (chPeak > next) next = chPeak;
            }
            if (ch == guideCh && guidePeak > next) {
                next = guidePeak;
            }
            if (next != prev) {
                outputPeaksAtomic_[static_cast<size_t>(ch)].store(next, std::memory_order_relaxed);
            }
        }
        return;
    }

    // Ensure scratch buffer matches output channel count and sample size
    if (renderScratchBuffer_.getNumChannels() != numOutputChannels ||
        renderScratchBuffer_.getNumSamples() < numSamples) {
        renderScratchBuffer_.setSize(numOutputChannels, numSamples, false, false, true);
    }
    renderScratchBuffer_.clear();

    // 2. Render backing tracks & metronome (splitting cleanly at section jumps, click stops, Go to Click, or song transitions)
    bool playTracks = !clickLoopMode_.load(std::memory_order_relaxed) &&
                      useTracks_.load(std::memory_order_relaxed) &&
                      hasTracks_.load(std::memory_order_relaxed);
    bool structuredTimeline = isStructuredTimelineMode();
    const SongTransitionMode transitionMode = clampTransitionMode(transitionModeAtomic_.load(std::memory_order_relaxed));
    const int transitionCrossfadeBars = clampCrossfadeBars(transitionCrossfadeBarsAtomic_.load(std::memory_order_relaxed));
    const bool hasNextSong = hasNextSongAtomic_.load(std::memory_order_relaxed) &&
                             !fadeOutActive_.load(std::memory_order_relaxed);

    {
        std::unique_lock<std::mutex> lock(audioMutex_, std::try_to_lock);
        if (lock.owns_lock()) {
            const int64_t audioStartFrame = getAudioStartFrameLocked();
            const int64_t audioGateFrame = getAudioGateFrameLocked();

            int crossfadeRenderStart = 0;
            bool shouldTriggerAsync = false;

            if (!awaitingTransitionSwap_) {
                // Compute song end / crossfade plan when playing a structured timeline (tracks or trackless arrangement with sections)
                bool hasTrackPlan = false;
                SongTransitionTriggerPlan trackPlan;
                int64_t trackTriggerFrame = 0;
                int64_t trackEndFrame = 0;
                if (structuredTimeline) {
                    const int64_t maxFrames = maxSongLengthFramesAtomic_.load(std::memory_order_relaxed);
                    const int64_t secBars = static_cast<int64_t>(sectionTotalBars_.load(std::memory_order_relaxed));
                    int64_t trackBars = 0;
                    if (playTracks && maxFrames > 0) {
                        const double audioDurationBars = cachedTrackDurationBars_.load(std::memory_order_relaxed);
                        const int64_t audioBars = std::max<int64_t>(1, static_cast<int64_t>(std::ceil(audioDurationBars)));
                        trackBars = std::max(audioBars, secBars);
                    } else if (!playTracks && secBars > 0) {
                        trackBars = secBars;
                    }
                    if (trackBars > 0) {
                        trackPlan = computeSongTransitionPlan(metronome_.getPrependedCountBars(),
                                                              trackBars,
                                                              transitionMode,
                                                              transitionCrossfadeBars,
                                                              hasNextSong);
                        trackTriggerFrame = metronome_.getFrameForBar(static_cast<double>(trackPlan.triggerBar));
                        trackEndFrame = metronome_.getFrameForBar(static_cast<double>(trackPlan.endBar));
                        hasTrackPlan = (trackEndFrame > 0 && trackTriggerFrame > 0);
                    }
                }

                auto handleTrackTriggerAtFrame = [&](int64_t reachedFrame, int renderedOffset) {
                    if (trackPlan.isCrossfade && hasNextSong) {
                        // Snapshot outgoing song's backing tracks into CrossfadeOutTail for smooth fade-out
                        const int origTempo = originalTrackTempo_.load(std::memory_order_relaxed);
                        const int playTempo = metronome_.getPlaybackTempo();
                        const double rawRate = (origTempo > 0 && playTempo > 0)
                                                   ? (static_cast<double>(playTempo) / static_cast<double>(origTempo))
                                                   : 1.0;
                        crossfadeOut_.tracks = loadedTracks_;
                        crossfadeOut_.stretchBuses = std::move(stretchBuses_);
                        crossfadeOut_.maxSongLengthFrames = maxSongLengthFrames_;
                        crossfadeOut_.outTrackPos = std::max<int64_t>(0, reachedFrame - audioStartFrame);
                        crossfadeOut_.elapsedSamples = 0;
                        crossfadeOut_.totalFadeSamples = std::max<int64_t>(1, trackEndFrame - reachedFrame);
                        crossfadeOut_.exactRate = std::clamp(rawRate, kEngineMinSpeedRatio, kEngineMaxSpeedRatio);
                        crossfadeOut_.semitones = pitchSemitones_.load(std::memory_order_relaxed);
                        crossfadeOut_.active = !crossfadeOut_.tracks.empty();

                        metronome_.reset();
                        clearQueuedSectionLocked();
                        sectionStartFadeStartFrame_ = 0;
                        sectionStartFadeEndFrame_ = 0;
                        isSectionStartCountInAtomic_.store(false, std::memory_order_relaxed);
                        trackJumpFadeSamplesRemaining_ = 0;
                        awaitingTransitionSwap_ = true;
                        crossfadeRenderStart = renderedOffset;
                        pendingTransitionTrigger_.store(static_cast<int>(TransitionTrigger::CrossfadeNext), std::memory_order_release);
                        shouldTriggerAsync = true;
                    } else if (hasNextSong && transitionMode == SongTransitionMode::AutoplayNextSong) {
                        metronome_.reset();
                        clearQueuedSectionLocked();
                        sectionStartFadeStartFrame_ = 0;
                        sectionStartFadeEndFrame_ = 0;
                        isSectionStartCountInAtomic_.store(false, std::memory_order_relaxed);
                        trackJumpFadeSamplesRemaining_ = 0;
                        awaitingTransitionSwap_ = true;
                        pendingTransitionTrigger_.store(static_cast<int>(TransitionTrigger::AutoplayNext), std::memory_order_release);
                        shouldTriggerAsync = true;
                    } else if (hasNextSong && transitionMode == SongTransitionMode::CueNextSong) {
                        isPlaying_.store(false);
                        isPaused_.store(false);
                        if (midiOut_) midiOut_->enqueueMidiStopFromAudioThread(juce::Time::getMillisecondCounterHiRes());
                        metronome_.reset();
                        clearQueuedSectionLocked();
                        sectionStartFadeStartFrame_ = 0;
                        sectionStartFadeEndFrame_ = 0;
                        isSectionStartCountInAtomic_.store(false, std::memory_order_relaxed);
                        trackJumpFadeSamplesRemaining_ = 0;
                        pendingTransitionTrigger_.store(static_cast<int>(TransitionTrigger::CueNext), std::memory_order_release);
                        shouldTriggerAsync = true;
                    } else {
                        isPlaying_.store(false);
                        isPaused_.store(false);
                        if (midiOut_) midiOut_->enqueueMidiStopFromAudioThread(juce::Time::getMillisecondCounterHiRes());
                        metronome_.reset();
                        clearQueuedSectionLocked();
                        sectionStartFadeStartFrame_ = 0;
                        sectionStartFadeEndFrame_ = 0;
                        isSectionStartCountInAtomic_.store(false, std::memory_order_relaxed);
                        trackJumpFadeSamplesRemaining_ = 0;
                    }
                };

                int rendered = 0;
                while (rendered < numSamples) {
                    const int remaining = numSamples - rendered;
                    const int64_t curFrame = metronome_.getMetronomeFrame();

                    int segmentSamples = remaining;
                    bool jumpAfterSegment = false;
                    int jumpTargetIdx = -1;
                    int64_t jumpTargetFrame = 0;

                    if (structuredTimeline && sectionStartFadeEndFrame_ > 0) {
                        if (curFrame >= sectionStartFadeEndFrame_) {
                            sectionStartFadeStartFrame_ = 0;
                            sectionStartFadeEndFrame_ = 0;
                            isSectionStartCountInAtomic_.store(false, std::memory_order_relaxed);
                        } else if (curFrame + segmentSamples > sectionStartFadeEndFrame_) {
                            segmentSamples = static_cast<int>(sectionStartFadeEndFrame_ - curFrame);
                        }
                    }

                    if (structuredTimeline && queuedSectionIndex_ >= 0 && queuedJumpBoundaryBar_ >= 0) {
                        const int64_t boundaryFrame = metronome_.getFrameForBar(static_cast<double>(queuedJumpBoundaryBar_));
                        const int targetIdx = queuedSectionIndex_;
                        if (targetIdx < 0 || targetIdx >= static_cast<int>(sectionSpans_.size())) {
                            clearQueuedSectionLocked();
                        } else if (curFrame >= boundaryFrame) {
                            const bool keepPreSongLoop = preSongLoopActive_ && targetIdx == 0 && sectionSpans_[0].isPreSong;
                            jumpTargetFrame = metronome_.getFrameForBar(static_cast<double>(sectionSpans_[static_cast<size_t>(targetIdx)].startBar));
                            metronome_.jumpToFrame(jumpTargetFrame);
                            if (keepPreSongLoop) {
                                armPreSongLoopLocked();
                            } else {
                                clearQueuedSectionLocked();
                                trackJumpFadeSamplesRemaining_ = kTrackJumpFadeSamples;
                            }
                            sectionStartFadeStartFrame_ = 0;
                            sectionStartFadeEndFrame_ = 0;
                            isSectionStartCountInAtomic_.store(false, std::memory_order_relaxed);
                            continue;
                        } else if (curFrame + segmentSamples >= boundaryFrame) {
                            segmentSamples = static_cast<int>(boundaryFrame - curFrame);
                            jumpAfterSegment = true;
                            jumpTargetIdx = targetIdx;
                            jumpTargetFrame = metronome_.getFrameForBar(static_cast<double>(sectionSpans_[static_cast<size_t>(targetIdx)].startBar));
                        }
                    }

                    bool goToClickAfterSegment = false;
                    if (goToClickPending_.load(std::memory_order_acquire) && goToClickTargetFrame_ > 0) {
                        if (curFrame >= goToClickTargetFrame_) {
                            executeGoToClickAtBoundaryLocked(shouldTriggerAsync);
                            playTracks = false;
                            structuredTimeline = false;
                            hasTrackPlan = false;
                            continue;
                        }
                        if (curFrame + segmentSamples >= goToClickTargetFrame_) {
                            segmentSamples = static_cast<int>(goToClickTargetFrame_ - curFrame);
                            goToClickAfterSegment = true;
                        }
                    }

                    bool triggerTrackTransitionAfterSegment = false;
                    if (hasTrackPlan && !jumpAfterSegment && !goToClickPending_.load(std::memory_order_relaxed)) {
                        if (curFrame >= trackTriggerFrame) {
                            handleTrackTriggerAtFrame(curFrame, rendered);
                            break;
                        }
                        if (curFrame + segmentSamples >= trackTriggerFrame) {
                            segmentSamples = static_cast<int>(trackTriggerFrame - curFrame);
                            triggerTrackTransitionAfterSegment = true;
                        }
                    }

                    bool restartClickAfterSegment = false;
                    if (!structuredTimeline && clickLoop_.restartQueued && clickLoop_.restartBoundaryBar > 0) {
                        const int64_t restartFrame = metronome_.getFrameForBar(static_cast<double>(clickLoop_.restartBoundaryBar));
                        if (curFrame >= restartFrame) {
                            metronome_.jumpToFrame(0);
                            clickLoop_.onRestartExecuted();
                            clickLoopEnabled_.store(clickLoop_.loopEnabled, std::memory_order_relaxed);
                            clickRestartQueued_.store(false, std::memory_order_relaxed);
                            continue;
                        }
                        if (curFrame + segmentSamples >= restartFrame) {
                            segmentSamples = static_cast<int>(restartFrame - curFrame);
                            restartClickAfterSegment = true;
                        }
                    }

                    bool stopClickAfterSegment = false;
                    if (!structuredTimeline && !restartClickAfterSegment && clickLoop_.stopBar > 0) {
                        const int64_t stopFrame = metronome_.getFrameForBar(static_cast<double>(clickLoop_.stopBar));
                        if (curFrame >= stopFrame) {
                            clickLoop_.reset();
                            clickLoopEnabled_.store(true, std::memory_order_relaxed);
                            clickRestartQueued_.store(false, std::memory_order_relaxed);
                            metronome_.reset();
                            if (hasNextSong && (transitionMode == SongTransitionMode::AutoplayNextSong ||
                                                transitionMode == SongTransitionMode::Crossfade)) {
                                awaitingTransitionSwap_ = true;
                                pendingTransitionTrigger_.store(static_cast<int>(TransitionTrigger::AutoplayNext), std::memory_order_release);
                                shouldTriggerAsync = true;
                            } else if (hasNextSong && transitionMode == SongTransitionMode::CueNextSong) {
                                isPlaying_.store(false);
                                isPaused_.store(false);
                                if (midiOut_) midiOut_->enqueueMidiStopFromAudioThread(juce::Time::getMillisecondCounterHiRes());
                                pendingTransitionTrigger_.store(static_cast<int>(TransitionTrigger::CueNext), std::memory_order_release);
                                shouldTriggerAsync = true;
                            } else {
                                isPlaying_.store(false);
                                isPaused_.store(false);
                                if (midiOut_) midiOut_->enqueueMidiStopFromAudioThread(juce::Time::getMillisecondCounterHiRes());
                            }
                            break;
                        }
                        if (curFrame + segmentSamples >= stopFrame) {
                            segmentSamples = static_cast<int>(stopFrame - curFrame);
                            stopClickAfterSegment = true;
                        }
                    }

                    renderSegmentLocked(rendered, segmentSamples, numOutputChannels, playTracks, audioStartFrame, audioGateFrame);
                    rendered += segmentSamples;

                    if (goToClickAfterSegment) {
                        executeGoToClickAtBoundaryLocked(shouldTriggerAsync);
                        playTracks = false;
                        structuredTimeline = false;
                        hasTrackPlan = false;
                        continue;
                    }

                    if (restartClickAfterSegment) {
                        metronome_.jumpToFrame(0);
                        clickLoop_.onRestartExecuted();
                        clickLoopEnabled_.store(clickLoop_.loopEnabled, std::memory_order_relaxed);
                        clickRestartQueued_.store(false, std::memory_order_relaxed);
                        continue;
                    }

                    if (stopClickAfterSegment) {
                        clickLoop_.reset();
                        clickLoopEnabled_.store(true, std::memory_order_relaxed);
                        clickRestartQueued_.store(false, std::memory_order_relaxed);
                        metronome_.reset();
                        if (hasNextSong && (transitionMode == SongTransitionMode::AutoplayNextSong ||
                                            transitionMode == SongTransitionMode::Crossfade)) {
                            awaitingTransitionSwap_ = true;
                            pendingTransitionTrigger_.store(static_cast<int>(TransitionTrigger::AutoplayNext), std::memory_order_release);
                            shouldTriggerAsync = true;
                        } else if (hasNextSong && transitionMode == SongTransitionMode::CueNextSong) {
                            isPlaying_.store(false);
                            isPaused_.store(false);
                            if (midiOut_) midiOut_->enqueueMidiStopFromAudioThread(juce::Time::getMillisecondCounterHiRes());
                            pendingTransitionTrigger_.store(static_cast<int>(TransitionTrigger::CueNext), std::memory_order_release);
                            shouldTriggerAsync = true;
                        } else {
                            isPlaying_.store(false);
                            isPaused_.store(false);
                            if (midiOut_) midiOut_->enqueueMidiStopFromAudioThread(juce::Time::getMillisecondCounterHiRes());
                        }
                        break;
                    }

                    if (triggerTrackTransitionAfterSegment) {
                        handleTrackTriggerAtFrame(trackTriggerFrame, rendered);
                        break;
                    }

                    if (jumpAfterSegment) {
                        const bool keepPreSongLoop = preSongLoopActive_ && jumpTargetIdx == 0 &&
                                                     !sectionSpans_.empty() && sectionSpans_[0].isPreSong;
                        metronome_.jumpToFrame(jumpTargetFrame);
                        if (keepPreSongLoop) {
                            armPreSongLoopLocked();
                        } else {
                            clearQueuedSectionLocked();
                            trackJumpFadeSamplesRemaining_ = kTrackJumpFadeSamples;
                        }
                        sectionStartFadeStartFrame_ = 0;
                        sectionStartFadeEndFrame_ = 0;
                        isSectionStartCountInAtomic_.store(false, std::memory_order_relaxed);
                    }
                }
            }

            // Mix any active outgoing crossfade tail smoothly underneath the incoming song
            if (crossfadeOut_.active && crossfadeRenderStart < numSamples) {
                renderCrossfadeOutLocked(crossfadeRenderStart, numSamples - crossfadeRenderStart, numOutputChannels);
            }

            // Mix any active one-shot Guide TTS song announcement onto the Guide channel
            if (guideAnnouncementActive_.load(std::memory_order_acquire)) {
                std::unique_lock<std::mutex> gLock(guideAnnouncementMutex_, std::try_to_lock);
                if (gLock.owns_lock() && guideAnnouncementBuffer_ && guideAnnouncementBuffer_->getNumSamples() > 0) {
                    const int total = guideAnnouncementBuffer_->getNumSamples();
                    const int remaining = std::max(0, total - guideAnnouncementPos_);
                    const int toCopy = std::min(numSamples, remaining);
                    const int guideCh = std::clamp(metronome_.getGuideChannel(), 0, std::max(0, numOutputChannels - 1));
                    if (toCopy > 0 && guideCh < renderScratchBuffer_.getNumChannels()) {
                        const float gGain = guideGainAtomic_.load(std::memory_order_relaxed);
                        const float* src = guideAnnouncementBuffer_->getReadPointer(0) + guideAnnouncementPos_;
                        float* dst = renderScratchBuffer_.getWritePointer(guideCh);
                        juce::FloatVectorOperations::addWithMultiply(dst, src, gGain, toCopy);
                    }
                    guideAnnouncementPos_ += toCopy;
                    if (guideAnnouncementPos_ >= total) {
                        guideAnnouncementActive_.store(false, std::memory_order_release);
                    }
                }
            }

            // Apply smooth raised-cosine fade-out envelope when Fade-Out Stop is active
            if (fadeOutActive_.load(std::memory_order_relaxed) && fadeOutTotalSamples_ > 0) {
                const double invTotal = 1.0 / static_cast<double>(fadeOutTotalSamples_);
                constexpr double kPi = 3.14159265358979323846;
                const int64_t remaining = std::max<int64_t>(0, fadeOutTotalSamples_ - fadeOutElapsedSamples_);
                const int fadeCount = static_cast<int>(std::min<int64_t>(numSamples, remaining));

                for (int ch = 0; ch < numOutputChannels; ++ch) {
                    float* buf = renderScratchBuffer_.getWritePointer(ch);
                    for (int i = 0; i < fadeCount; ++i) {
                        const double p = std::clamp(static_cast<double>(fadeOutElapsedSamples_ + i) * invTotal, 0.0, 1.0);
                        const float env = static_cast<float>(0.5 * (1.0 + std::cos(kPi * p)));
                        buf[i] *= env;
                    }
                    if (fadeCount < numSamples) {
                        juce::FloatVectorOperations::clear(buf + fadeCount, numSamples - fadeCount);
                    }
                }

                fadeOutElapsedSamples_ += fadeCount;
                if (fadeOutElapsedSamples_ >= fadeOutTotalSamples_) {
                    fadeOutActive_.store(false, std::memory_order_relaxed);
                    fadeOutElapsedSamples_ = 0;
                    fadeOutTotalSamples_ = 0;
                    isPlaying_.store(false);
                    isPaused_.store(false);
                    if (midiOut_) midiOut_->enqueueMidiStopFromAudioThread(juce::Time::getMillisecondCounterHiRes());
                    metronome_.reset();
                    clearQueuedSectionLocked();
                    clearCrossfadeOutLocked();
                    awaitingTransitionSwap_ = false;
                    clickLoop_.reset();
                    clickLoopEnabled_.store(true, std::memory_order_relaxed);
                    clickRestartQueued_.store(false, std::memory_order_relaxed);
                    sectionStartFadeStartFrame_ = 0;
                    sectionStartFadeEndFrame_ = 0;
                    isSectionStartCountInAtomic_.store(false, std::memory_order_relaxed);
                    trackJumpFadeSamplesRemaining_ = 0;
                    for (auto& t : loadedTracks_) {
                        t.position = 0;
                    }
                    for (auto& bus : stretchBuses_) {
                        bus.primed = false;
                        bus.inputPos = 0;
                    }
                    pendingFadeStopCleanup_.store(true, std::memory_order_release);
                    shouldTriggerAsync = true;
                }
            }

            if (shouldTriggerAsync) {
                triggerAsyncUpdate();
            }
        }
    }

    // 3.5. Mix key-following Ambient Pad after song Fade-Out so the pad stays smoothly on
    // across song endings, fade-outs, and transitions in Manual mode (or fades out cleanly
    // when playback stops in Auto mode), while still respecting Master gain & limiter.
    if (!isPlaying_.load(std::memory_order_relaxed) && ambientPadAutoStart_.load(std::memory_order_relaxed)) {
        ambientPad_.setEnabled(false);
    }
    if (ambientPad_.isAudible()) {
        renderAmbientPadIntoChannels(renderScratchBuffer_.getArrayOfWritePointers(),
                                     renderScratchBuffer_.getNumChannels(),
                                     numSamples,
                                     1.0f);
    }

    // 4. Apply master gain and transparent per-channel soft limiting (ceiling -0.35 dBFS)
    const float mg = masterGain_.load();
    for (int ch = 0; ch < numOutputChannels; ++ch) {
        float* dst = outputChannelData[ch];
        const float* src = renderScratchBuffer_.getReadPointer(ch);
        if (!dst) continue;
        juce::FloatVectorOperations::copyWithMultiply(dst, src, mg, numSamples);
        outputLimiter_.processChannel(ch, dst, numSamples);
    }

    // 5. Lock-free atomic peak metering
    const int meterCh = std::min(numOutputChannels, kMaxMeterChannels);
    activePeakChannels_.store(std::max(1, meterCh), std::memory_order_relaxed);
    for (int ch = 0; ch < meterCh; ++ch) {
        float peak = 0.0f;
        if (outputChannelData[ch]) {
            auto range = juce::FloatVectorOperations::findMinAndMax(outputChannelData[ch], numSamples);
            peak = std::max(std::abs(range.getStart()), std::abs(range.getEnd()));
        }
        const float prev = outputPeaksAtomic_[static_cast<size_t>(ch)].load(std::memory_order_relaxed);
        outputPeaksAtomic_[static_cast<size_t>(ch)].store(std::max(prev * 0.82f, peak), std::memory_order_relaxed);
    }
}

} // namespace tracks
