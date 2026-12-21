#pragma once

#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_audio_basics/juce_audio_basics.h>
#include "../Models/Song.h"
#include "../Models/SetlistEntry.h"
#include "Metronome.h"
#include "StreamingAudioTrack.h"
#include "PitchShiftUtils.h"
#include "SectionJumpUtils.h"
#include "SoftLimiter.h"
#include "AmbientPadSynth.h"
#include "../Services/PadPackService.h"
#include <signalsmith-stretch.h>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>
#include <memory>
#include <atomic>
#include <mutex>
#include <condition_variable>
#include <deque>
#include <set>
#include <thread>
#include <unordered_map>
#include <optional>

namespace tracks {

class MidiOutputService;

struct AudioDeviceInfo {
    int index = 0;
    std::string name;
    int maxOutputChannels = 0;
    int maxInputChannels = 0;
    bool isDefault = false;
};

class AudioEngine : public juce::AudioIODeviceCallback,
                    private juce::AsyncUpdater,
                    private juce::ChangeListener {
public:
    static constexpr const char* kSystemDefaultDeviceId = "__system_default__";

    enum class TransitionTrigger : int {
        None = 0,
        CueNext = 1,
        AutoplayNext = 2,
        CrossfadeNext = 3
    };

    enum class ExclusiveOutputStatus : int {
        Off = 0,
        Active = 1,
        NoDevice = 2,
        Unsupported = 3,
        BusyByOtherApp = 4
    };

    explicit AudioEngine(bool openAudioDevice = true);
    ~AudioEngine() override;

    // Device Management
    static std::string resolveOutputDeviceSelection(bool followSystemDefault,
                                                    const std::string& preferredDeviceName,
                                                    const std::vector<std::string>& availableOutputDevices,
                                                    const std::string& systemDefaultDeviceName);
    std::vector<AudioDeviceInfo> getAvailableOutputDevices();
    bool selectOutputDevice(const std::string& deviceName, int preferredChannels = 32);
    void setFollowSystemDefaultOutput(bool follow);
    bool isFollowingSystemDefaultOutput() const;
    std::string getPreferredOutputDeviceName() const;
    std::string getSystemDefaultOutputDeviceName();
    std::string getCurrentOutputDeviceName() const;
    bool setExclusiveOutputEnabled(bool enabled);
    bool isExclusiveOutputEnabled() const;
    bool isExclusiveOutputActive() const;
    ExclusiveOutputStatus getExclusiveOutputStatus() const;
    std::string getExclusiveOutputStatusText() const;
    bool checkForAudioDeviceChanges(bool forceNotify = false);
    void triggerAudioDeviceReconcileFromHardware();
    std::function<void()> onAudioDeviceChanged;
    int getCurrentOutputChannels() const { return currentOutputChannels_.load(std::memory_order_relaxed); }
    void setOutputChannelsForTest(int numChannels);
    double getCurrentSampleRate() const { return currentSampleRate_.load(std::memory_order_relaxed); }
    juce::AudioDeviceManager& getDeviceManager() { return deviceManager_; }

    // Playback Controls
    void loadSong(const Song& song);
    void preloadSetlist(int64_t setlistId, const std::vector<Song>& songs);
    void invalidateCachedSong(int64_t songId);
    void clearAllCachedAudio();
    void play();
    void pause();
    void resume();
    void stop();
    void fadeOutAndStop(double durationSeconds = 4.0);

    bool isPlaying() const { return isPlaying_.load(); }
    bool isPaused() const { return isPaused_.load(); }
    bool isFadingOut() const { return fadeOutActive_.load(std::memory_order_relaxed); }
    bool isLoadingTracks() const { return isLoadingTracks_.load(std::memory_order_relaxed); }

    // Dynamic parameter adjustments
    void setMasterGain(float gain);
    void setClickGain(float gain);
    void setEighthClickGain(float gain);
    void setSixteenthClickGain(float gain);
    void setClickAccentEnabled(bool enabled);
    void setClickSubdivisions(bool enableEighths, bool enableSixteenths, bool liveSectionOverride = false);
    bool hasSectionSubdivisionAutomation() const { return metronome_.hasSectionSubdivisionAutomation(); }
    bool getEffectiveEighthsEnabled() const { return metronome_.getEffectiveEighthsEnabled(); }
    bool getEffectiveSixteenthsEnabled() const { return metronome_.getEffectiveSixteenthsEnabled(); }
    void setGuideGain(float gain);
    void setClickChannel(int channel);
    void setGuideChannel(int channel);
    void setMidiOutputService(MidiOutputService* midiOut);
    MidiOutputService* getMidiOutputService() const { return midiOut_; }
    int getClickChannel() const { return metronome_.getClickChannel(); }
    int getGuideChannel() const { return metronome_.getGuideChannel(); }

    // Built-in Key-Following Ambient Pad (runs independently of song play/stop/fade-out)
    void setAmbientPadEnabled(bool enabled) { ambientPad_.setEnabled(enabled); }
    bool isAmbientPadEnabled() const { return ambientPad_.isEnabled(); }
    bool isAmbientPadAudible() const { return ambientPad_.isAudible(); }
    bool setAmbientPadKey(const std::string& keyName);
    void setAmbientPadPitchClass(int pc);
    int getAmbientPadPitchClass() const { return ambientPad_.getPitchClass(); }
    std::string getAmbientPadKeyName() const { return ambientPad_.getKeyName(); }
    void setAmbientPadGain(float gain) { ambientPad_.setGain(gain); }
    float getAmbientPadGain() const { return ambientPad_.getGain(); }
    void setAmbientPadTone(float tone01) { ambientPad_.setTone(tone01); }
    float getAmbientPadTone() const { return ambientPad_.getTone(); }
    void setAmbientPadPreset(AmbientPadPreset preset);
    AmbientPadPreset getAmbientPadPreset() const { return ambientPad_.getPreset(); }
    bool selectAmbientPadCustomPack(const std::string& packId, bool loadSynchronously = false);
    void clearAmbientPadCustomPack();
    std::string getAmbientPadCustomPackId() const;
    bool isUsingCustomAmbientPadPack() const { return ambientPad_.isUsingCustomSample(); }
    void invalidateCustomPadCache(const std::string& packId = "");
    static std::shared_ptr<const AmbientPadSampleBuffer> prepareCustomPadBuffer(const std::string& filePath,
                                                                                int semitoneShift,
                                                                                double targetSampleRate);
    void setAmbientPadFadeSeconds(float seconds) { ambientPad_.setFadeSeconds(seconds); }
    float getAmbientPadFadeSeconds() const { return ambientPad_.getFadeSeconds(); }
    void setAmbientPadOutputRouting(int channelZeroIdx, bool stereo) { ambientPad_.setOutputRouting(channelZeroIdx, stereo); }
    int getAmbientPadOutputChannel() const { return ambientPad_.getOutputChannel(); }
    bool isAmbientPadStereoOutput() const { return ambientPad_.isStereoOutput(); }
    void setAmbientPadAutoStart(bool autoStart) { ambientPadAutoStart_.store(autoStart, std::memory_order_relaxed); }
    bool isAmbientPadAutoStart() const { return ambientPadAutoStart_.load(std::memory_order_relaxed); }

    // One-shot text-to-speech announcement routed directly to the Guide channel
    struct AnnouncementVoiceOption {
        std::string id;
        std::string displayName;
    };
    static std::vector<AnnouncementVoiceOption> getAvailableAnnouncementVoices();
    static bool isNeuralTtsAvailable();
    static std::string formatKeyForSpeech(const std::string& key);
    static std::string formatSongAnnouncement(const std::string& songTitle, const std::string& key);
    void setAnnouncementVoice(const std::string& voiceId);
    std::string getAnnouncementVoice() const;
    void speakGuideText(const std::string& text);
    void stopGuideAnnouncement();

    // Click & guide asset packs (Kokoro neural guide voices: 1+ preloaded, others cached on demand)
    struct GuideVoiceOption {
        std::string id;
        std::string displayName;
        bool isPreloaded = false;
        bool isCached = false;
    };
    std::vector<std::string> getAvailableClickPacks() const;
    std::vector<std::string> getAvailableVoicePacks() const;
    std::vector<GuideVoiceOption> getAvailableGuideVoices() const;
    bool isGuideVoicePreloaded(const std::string& voiceId) const;
    std::string getDefaultPreloadedGuideVoice() const;
    void preloadGuideVoice(const std::string& voiceId,
                           std::function<void(int, int, const std::string&)> onProgress = nullptr,
                           std::function<void(bool, const std::string&)> onFinished = nullptr);
    bool isPreloadingGuideVoice() const { return guideVoicePreloading_.load(std::memory_order_relaxed); }
    void testGuideVoice(const std::string& voiceId);
    std::string getActiveClickPack() const;
    std::string getActiveVoicePack() const;
    bool selectClickPack(const std::string& packName);
    bool selectVoicePack(const std::string& packName);

    void setTrackMuted(int trackIndex, bool muted);
    void setTrackGain(int trackIndex, float gain);
    void setTrackOutputChannel(int trackIndex, int channel, bool stereoOutput = true);
    std::pair<int, bool> getTrackOutputRouting(int trackIndex) const;
    void flushPendingWaveformRebuild();

    void setTempo(int tempo);
    void setOriginalTrackTempo(int originalTempo);
    int getOriginalTrackTempo() const { return originalTrackTempo_.load(std::memory_order_relaxed); }
    void setTimeSignature(const std::string& timeSignature);
    void setPitchSemitones(int semitones);
    int getPitchSemitones() const { return pitchSemitones_.load(std::memory_order_relaxed); }

    void setUseTracks(bool enabled);
    bool getUseTracks() const { return useTracks_.load(std::memory_order_relaxed); }
    bool hasLoadedTracks() const { return hasTracks_.load(std::memory_order_relaxed); }
    // True when playing a structured arrangement timeline (backing tracks enabled, OR trackless arrangement with sections)
    void setClickLoopMode(bool enabled);
    bool isClickLoopMode() const { return clickLoopMode_.load(std::memory_order_relaxed); }
    bool isStructuredTimelineMode() const {
        if (clickLoopMode_.load(std::memory_order_relaxed)) {
            return false;
        }
        const bool hasT = hasTracks_.load(std::memory_order_relaxed);
        return hasT ? useTracks_.load(std::memory_order_relaxed)
                    : (sectionTotalBars_.load(std::memory_order_relaxed) > 0);
    }
    bool shouldApplyTempoMap() const {
        if (clickLoopMode_.load(std::memory_order_relaxed)) {
            return false;
        }
        return hasTracks_.load(std::memory_order_relaxed) ? useTracks_.load(std::memory_order_relaxed) : true;
    }

    // Queued section navigation (executes seamlessly when the current section finishes)
    // Also supports selecting a starting section before playback begins.
    void skipSection(int delta);
    void selectOrQueueSection(int sectionIndex);
    void selectOrJumpToBar(int audioBarZeroIdx, bool allowToggleOff = true);
    void stepBar(int delta);
    void toggleRepeatCurrentSection();
    void clearQueuedSection();
    int getQueuedSectionIndex() const { return queuedSectionIndexAtomic_.load(std::memory_order_relaxed); }
    bool isPreSongLoopActive() const { return preSongLoopActiveAtomic_.load(std::memory_order_relaxed); }
    int getSelectedStartSectionIndex() const { return selectedStartSectionIndexAtomic_.load(std::memory_order_relaxed); }
    int getSelectedStartAudioBar() const { return selectedStartAudioBarAtomic_.load(std::memory_order_relaxed); }
    bool isInSectionStartCountIn() const { return isSectionStartCountInAtomic_.load(std::memory_order_relaxed); }
    int getSectionCount() const { return sectionCountAtomic_.load(std::memory_order_relaxed); }

    // Click-only loop control (when not using tracks: active by default; deselecting stops cleanly at end of bar)
    void toggleClickLoop();
    void setClickLoopEnabled(bool enabled);
    bool isClickLoopEnabled() const { return clickLoopEnabled_.load(std::memory_order_relaxed); }
    void toggleClickRestart();
    bool isClickRestartQueued() const { return clickRestartQueued_.load(std::memory_order_relaxed); }

    // Live "Go to Click": smoothly fades out backing tracks (extending by 1 bar if late in bar),
    // speaks "Reverting to click loop" on the Guide channel, and seamlessly switches to endless
    // Click Loop at the exact barline with no count-in and no lost beat.
    static constexpr const char* kGoToClickAnnouncement = "Reverting to click loop";
    void toggleGoToClick(bool announce = true);
    bool isGoToClickPending() const { return goToClickPending_.load(std::memory_order_relaxed); }
    int getGoToClickTargetBar() const { return goToClickTargetBarAtomic_.load(std::memory_order_relaxed); }
    void prewarmGuideText(const std::string& text);
    std::function<void(int lockedBpm, const std::string& lockedTimeSig)> onRevertedToClickLoop;

    // End-of-song / crossfade transitions between setlist songs
    void setTransitionConfig(SongTransitionMode mode, int crossfadeBars, bool hasNextSong);
    SongTransitionMode getTransitionMode() const {
        return clampTransitionMode(transitionModeAtomic_.load(std::memory_order_relaxed));
    }
    int getTransitionCrossfadeBars() const {
        return clampCrossfadeBars(transitionCrossfadeBarsAtomic_.load(std::memory_order_relaxed));
    }
    bool hasNextSong() const {
        return hasNextSongAtomic_.load(std::memory_order_relaxed);
    }
    bool isAudioDeviceOpen() const {
        auto* dev = deviceManager_.getCurrentAudioDevice();
        return dev != nullptr && dev->isOpen();
    }
    void setPreserveCrossfadeOnNextLoad(bool preserve) {
        preserveCrossfadeOnNextLoad_.store(preserve, std::memory_order_relaxed);
    }
    std::function<void(TransitionTrigger)> onSongTransitionTriggered;

    // Beat-grid anchor preview (plays selected arrangement audio mixed with click locked to anchorSeconds)
    bool startAnchorPreview(const std::vector<std::string>& trackPaths,
                            double startSeconds,
                            double anchorSeconds,
                            int tempoBpm,
                            const std::string& timeSignature);
    void updateAnchorPreviewGrid(double anchorSeconds, int tempoBpm, const std::string& timeSignature);
    void stopAnchorPreview(bool clearCache = false);
    bool isAnchorPreviewPlaying() const { return anchorPreviewActive_.load(std::memory_order_acquire); }
    double getAnchorPreviewPositionSeconds() const { return anchorPreviewPosSeconds_.load(std::memory_order_relaxed); }

    // Waveform & timeline query
    struct TimelineLayoutSnapshot {
        std::vector<double> barPositions;       // Normalized [0..1] X positions for audio bars 0..trackBarCount (empty = uniform)
        double waveformStartFraction = 0.0;     // Normalized horizontal start offset of WAV sample 0 relative to audio Bar 1
        double waveformDurationFraction = 1.0;  // Normalized [0..1] fraction of track area occupied by audio file
        std::vector<std::pair<int, std::string>> meterChanges; // (0-indexed audio bar, time signature label)
    };

    uint64_t getWaveformVersion() const { return waveformVersion_.load(std::memory_order_relaxed); }
    std::vector<float> getWaveformPeaks();
    TimelineLayoutSnapshot getTimelineLayout();
    double getTrackDurationInBars() const;
    int getTrackBarCount() const;
    int getPrependedCountBars() const { return metronome_.getPrependedCountBars(); }
    bool hasLeadingCountSection() const { return hasLeadingCountSection_.load(std::memory_order_relaxed); }
    bool hasTempoAutomation() const { return hasTempoAutomation_.load(std::memory_order_relaxed); }
    bool hasMeterChanges() const { return hasMeterChanges_.load(std::memory_order_relaxed); }

    // Metering
    std::vector<float> getOutputPeaks();

    // Metronome visual query
    int getCurrentBeatInBar() const { return metronome_.getCurrentBeatInBar(); }
    int getCurrentBar() const { return metronome_.getCurrentBar(); }
    int getBeatsPerBar() const { return metronome_.getBeatsPerBar(); }
    double getTotalBarsElapsed() const { return metronome_.getTotalBarsElapsed(); }
    bool isCompoundMeter() const { return metronome_.isCompoundMeter(); }
    std::string getCurrentTimeSignature() const { return metronome_.getCurrentTimeSignature(); }

    // AudioIODeviceCallback overrides
    void audioDeviceIOCallbackWithContext(const float* const* inputChannelData,
                                         int numInputChannels,
                                         float* const* outputChannelData,
                                         int numOutputChannels,
                                         int numSamples,
                                         const juce::AudioIODeviceCallbackContext& context) override;
    void audioDeviceAboutToStart(juce::AudioIODevice* device) override;
    void audioDeviceStopped() override;

private:
    struct LoadedTrack {
        SongTrack track;
        std::shared_ptr<StreamingAudioTrack> stream;
        int64_t position = 0;
        float smoothedCorrelation = 0.0f;
        float monoGainL = 0.70710678f;
        float monoGainR = 0.70710678f;
        bool pitchShiftExcluded = false;
    };

    struct StretchBusKey {
        int channelA = 0;
        bool routeAsStereo = true;
        bool pitchShiftExcluded = false;
        bool operator==(const StretchBusKey& o) const {
            return channelA == o.channelA &&
                   routeAsStereo == o.routeAsStereo &&
                   pitchShiftExcluded == o.pitchShiftExcluded;
        }
    };

    struct StretchBus {
        StretchBusKey key;
        std::shared_ptr<signalsmith::stretch::SignalsmithStretch<float>> stretcher;
        int64_t inputPos = 0;
        bool primed = false;
    };

    struct CachedSongAudio {
        int64_t songId = 0;
        double sampleRate = 44100.0;
        std::vector<std::string> trackPaths;
        std::vector<LoadedTrack> tracks;
        int64_t maxLengthFrames = 0;
        std::vector<float> waveformPeaks;
    };

    struct CrossfadeOutTail {
        bool active = false;
        std::vector<LoadedTrack> tracks;
        std::vector<StretchBus> stretchBuses;
        int64_t maxSongLengthFrames = 0;
        int64_t outTrackPos = 0;
        int64_t elapsedSamples = 0;
        int64_t totalFadeSamples = 0;
        double exactRate = 1.0;
        int semitones = 0;
    };

    juce::AudioDeviceManager deviceManager_;
    juce::AudioFormatManager formatManager_;
    Metronome metronome_;
    SoftLimiter outputLimiter_;
    AmbientPadSynth ambientPad_;
    std::atomic<bool> ambientPadAutoStart_{false};
    mutable std::mutex customPadMutex_;
    std::string customPadPackId_;
    std::optional<CustomPadPack> activeCustomPadPack_;
    std::unordered_map<std::string, std::shared_ptr<const AmbientPadSampleBuffer>> customPadBufferCache_;
    std::atomic<uint64_t> customPadLoadGen_{0};
    void triggerCustomPadBufferLoad(int pitchClass, bool loadSynchronously);
    bool renderAmbientPadIntoChannels(float* const* channelPtrs,
                                      int numChannels,
                                      int numSamples,
                                      float externalGainScale);
    MidiOutputService* midiOut_ = nullptr;

    std::vector<LoadedTrack> loadedTracks_;
    int64_t maxSongLengthFrames_ = 0;
    std::string activeCacheKey_;
    std::vector<std::string> activeTrackPaths_;
    std::optional<Song> lastLoadedSong_;

    std::atomic<bool> isPlaying_{false};
    std::atomic<bool> isPaused_{false};
    std::atomic<bool> fadeOutActive_{false};
    std::atomic<bool> pendingFadeStopCleanup_{false};
    std::atomic<bool> isLoadingTracks_{false};
    std::atomic<bool> useTracks_{true};
    std::atomic<bool> hasTracks_{false};
    std::atomic<bool> clickLoopMode_{false};
    std::atomic<bool> hasLeadingCountSection_{false};
    std::atomic<int> sectionTotalBars_{0};
    std::atomic<int> sectionCountAtomic_{0};
    std::atomic<int> queuedSectionIndexAtomic_{-1};
    std::atomic<int> selectedStartSectionIndexAtomic_{-1};
    std::atomic<int> selectedStartAudioBarAtomic_{-1};
    std::atomic<bool> isSectionStartCountInAtomic_{false};
    std::atomic<bool> clickLoopEnabled_{true};
    std::atomic<bool> clickRestartQueued_{false};
    std::atomic<bool> goToClickPending_{false};
    std::atomic<int> goToClickTargetBarAtomic_{-1};
    std::atomic<bool> pendingGoToClickNotify_{false};
    int64_t goToClickFadeStartFrame_ = 0;
    int64_t goToClickTargetFrame_ = 0;
    int revertedClickLoopBpm_ = 120;
    std::string revertedClickLoopTimeSig_ = "4/4";
    std::atomic<int> transitionModeAtomic_{0};
    std::atomic<int> transitionCrossfadeBarsAtomic_{1};
    std::atomic<bool> hasNextSongAtomic_{false};
    std::atomic<int> pendingTransitionTrigger_{0};
    std::atomic<bool> preserveCrossfadeOnNextLoad_{false};
    std::atomic<int64_t> maxSongLengthFramesAtomic_{0};
    std::atomic<float> masterGain_{1.0f};
    static constexpr float kGuideGainBoost = 2.0f; // +6 dB overall Guide channel boost (cues + announcements)
    std::atomic<float> guideGainAtomic_{kGuideGainBoost};
    std::atomic<int> pitchSemitones_{0};
    std::atomic<int> originalTrackTempo_{120};
    std::atomic<double> cachedTrackDurationBars_{0.0};
    std::atomic<bool> hasTempoAutomation_{false};
    std::atomic<bool> hasMeterChanges_{false};

    std::vector<TempoPoint> activeTempoPoints_;
    double activeAudioAnchorSeconds_ = 0.0;
    int activeAudioAnchorBar_ = 1;
    std::vector<SectionSpan> sectionSpans_;
    int queuedSectionIndex_ = -1;
    int queuedJumpBoundaryBar_ = -1;
    bool preSongLoopActive_ = false;
    std::atomic<bool> preSongLoopActiveAtomic_{false};
    int selectedStartSectionIndex_ = -1;
    int selectedStartAudioBar_ = -1;
    ClickLoopController clickLoop_;
    bool awaitingTransitionSwap_ = false;
    int64_t sectionStartFadeStartFrame_ = 0;
    int64_t sectionStartFadeEndFrame_ = 0;
    int trackJumpFadeSamplesRemaining_ = 0;
    static constexpr int kTrackJumpFadeSamples = 64;
    int64_t fadeOutElapsedSamples_ = 0;
    int64_t fadeOutTotalSamples_ = 0;

    std::atomic<int> currentOutputChannels_{2};
    std::atomic<double> currentSampleRate_{44100.0};

    static constexpr int kMaxMeterChannels = 32;
    mutable std::mutex audioMutex_;
    std::array<std::atomic<float>, kMaxMeterChannels> outputPeaksAtomic_{};
    std::atomic<int> activePeakChannels_{2};

    std::mutex waveformMutex_;
    std::vector<float> waveformPeaks_;
    TimelineLayoutSnapshot timelineLayout_;
    std::atomic<uint64_t> waveformVersion_{0};
    std::atomic<bool> waveformRebuildPending_{false};
    std::atomic<int64_t> lastWaveformDirtyMs_{0};

    // Setlist-scoped decoded audio cache & async loader
    mutable std::mutex cacheMutex_;
    std::condition_variable loaderCv_;
    std::optional<int64_t> cachedSetlistId_;
    std::unordered_map<std::string, std::shared_ptr<CachedSongAudio>> songAudioCache_;
    std::deque<Song> preloadQueue_;
    uint64_t preloadGeneration_ = 0;
    bool shuttingDown_ = false;
    std::thread loaderThread_;

    // Background disk streaming thread & active stream registry
    std::mutex streamControlMutex_;
    std::condition_variable streamerCv_;
    std::condition_variable streamerSyncCv_;
    std::vector<std::shared_ptr<StreamingAudioTrack>> activeStreamTracks_;
    bool streamerCloseReadersRequested_ = false;
    bool streamerShuttingDown_ = false;
    uint64_t streamerWakeSeq_ = 0;
    uint64_t streamerSyncRequest_ = 0;
    uint64_t streamerSyncCompleted_ = 0;
    std::thread streamerThread_;

    // Guide-channel text-to-speech playback & background synthesis worker
    std::atomic<bool> guideAnnouncementActive_{false};
    std::atomic<uint64_t> guideAnnouncementGen_{0};
    std::mutex guideAnnouncementMutex_;
    std::shared_ptr<const juce::AudioBuffer<float>> guideAnnouncementBuffer_;
    int guideAnnouncementPos_ = 0;

    struct PendingTtsJob {
        uint64_t generation = 0;
        std::string voice;
        std::string text;
        int sampleRate = 44100;
        bool playWhenReady = true;
    };
    struct GuideCueSynthJob {
        std::string voiceId;
        std::string outWavPath;
        std::string spokenText;
        std::string mode;        // "count" or "cue"
        std::string targetKey;   // count word ("one".."twelve") or normalized section key
        bool isCount = false;
    };
    struct GuideVoicePreloadJob {
        std::string voiceId;
        std::vector<GuideCueSynthJob> items;
        size_t nextIndex = 0;
        int succeeded = 0;
        int failed = 0;
        std::function<void(int, int, const std::string&)> onProgress;
        std::function<void(bool, const std::string&)> onFinished;
    };
    mutable std::mutex ttsMutex_;
    std::condition_variable ttsCv_;
    bool ttsShuttingDown_ = false;
    std::string announcementVoice_ = "af_heart";
    std::optional<PendingTtsJob> pendingTtsJob_;
    std::deque<PendingTtsJob> prewarmTtsQueue_;
    std::deque<GuideCueSynthJob> guideCueQueue_;
    std::set<std::string> queuedGuideCuePaths_;
    std::optional<GuideVoicePreloadJob> activePreloadJob_;
    std::atomic<bool> guideVoicePreloading_{false};
    std::unordered_map<std::string, std::shared_ptr<const juce::AudioBuffer<float>>> ttsCache_;
    std::deque<std::string> ttsCacheOrder_;
    std::thread ttsThread_;

    void ttsWorkerLoop();
    void enqueueGuideCueSynth(const GuideCueSynthJob& job);
    void onGuideCueSynthesized(const GuideCueSynthJob& job);
    std::shared_ptr<const juce::AudioBuffer<float>> loadAndNormalizeGuideWav(const std::string& wavPath, int targetSampleRate) const;
    std::shared_ptr<const juce::AudioBuffer<float>> synthesizeSystemTtsMonoBuffer(const std::string& text, int sampleRate) const;

    juce::AudioBuffer<float> renderScratchBuffer_;
    juce::AudioBuffer<float> crossfadeScratchBuffer_;
    juce::AudioBuffer<float> pitchInScratch_;
    juce::AudioBuffer<float> pitchOutScratch_;
    juce::AudioBuffer<float> pitchPrimeInScratch_;
    juce::AudioBuffer<float> pitchPrimeOutScratch_;
    std::vector<StretchBus> stretchBuses_;
    CrossfadeOutTail crossfadeOut_;

    void handleAsyncUpdate() override;
    void clearCrossfadeOutLocked();
    void renderCrossfadeOutLocked(int scratchOffset, int numSamples, int numOutputChannels);

    void preparePitchShiftersLocked();
    void rebuildSectionSpansLocked(const std::vector<SongSection>& sections);
    void updateTimelineMetricsLocked();
    int64_t getAudioStartFrameLocked() const;
    int64_t getAudioGateFrameLocked() const;
    void armPreSongLoopLocked();
    void clearQueuedSectionLocked();
    void clearSelectedStartSectionLocked();
    void clearGoToClickLocked();
    void executeGoToClickAtBoundaryLocked(bool& shouldTriggerAsync);
    void renderSegmentLocked(int scratchOffset,
                             int segmentSamples,
                             int numOutputChannels,
                             bool playTracks,
                             int64_t audioStartFrame,
                             int64_t audioGateFrame);

    // Beat-grid anchor preview state (audio-thread safe under anchorPreviewMutex_)
    struct AnchorPreviewState {
        std::shared_ptr<const juce::AudioBuffer<float>> audio;
        int64_t currentSample = 0;
        int64_t anchorSample = 0;
        double sampleRate = 44100.0;
        double samplesPerPulse = 22050.0;
        int pulsesPerBar = 4;
        bool isCompound68 = false;
        bool isCompound128 = false;
        int64_t lastTriggeredPulseIndex = -9223372036854775807LL;
        juce::AudioBuffer<float> quarterClick;
        juce::AudioBuffer<float> accentClick;
        bool activeClickIsAccent = false;
        bool activeClickPlaying = false;
        int activeClickPos = 0;
    };
    std::atomic<bool> anchorPreviewActive_{false};
    std::atomic<double> anchorPreviewPosSeconds_{0.0};
    std::mutex anchorPreviewMutex_;
    AnchorPreviewState anchorPreview_;
    std::vector<std::string> anchorPreviewCachePaths_;
    double anchorPreviewCacheSampleRate_ = 0.0;
    std::shared_ptr<const juce::AudioBuffer<float>> anchorPreviewCacheAudio_;

    bool openAudioDevice_ = true;
    mutable std::mutex deviceStateMutex_;
    bool followSystemDefaultOutput_ = true;
    std::string preferredOutputDeviceName_;
    std::vector<std::string> lastKnownOutputDevices_;
    std::string lastKnownSystemDefaultDevice_;
    std::string lastActiveOutputDeviceName_;
    int lastActiveOutputChannels_ = 0;
    bool exclusiveOutputEnabled_ = false;
    ExclusiveOutputStatus exclusiveOutputStatus_ = ExclusiveOutputStatus::Off;
    uint32_t hoggedAudioDeviceId_ = 0;
    uint32_t hoggedAudioScope_ = 0;
    std::string hoggedAudioDeviceName_;
    bool reconcilingAudioDevice_ = false;
    std::atomic<bool> pendingDeviceReconcile_{false};
    std::atomic<bool> delayedReconcileScheduled_{false};
    std::shared_ptr<std::atomic<bool>> aliveFlag_ = std::make_shared<std::atomic<bool>>(true);
    bool coreAudioListenersInstalled_ = false;

    void changeListenerCallback(juce::ChangeBroadcaster* source) override;
    void installCoreAudioDeviceListeners();
    void removeCoreAudioDeviceListeners();
    void releaseExclusiveOutputLock();
    ExclusiveOutputStatus applyExclusiveOutputToCurrentDevice(bool notifyIfChanged = true);
    void scheduleDelayedDeviceReconcile();
    bool openOutputDeviceByName(const std::string& deviceName, int preferredChannels);
    bool reconcileAudioOutputDevice(bool forceNotify);

    void loadEmbeddedAssets();
    void loadEmbeddedClicksLocked();
    void loadEmbeddedVoicesLocked();
    void syncSectionCuesForSections(const std::vector<SongSection>& sections);
    juce::AudioBuffer<float> loadMonoAssetFile(const std::string& filePath, double targetSampleRate) const;
    std::string activeClickPack_;
    std::string activeVoicePack_;
    std::map<std::string, std::string> sectionCueFilePaths_;
    std::map<std::string, juce::AudioBuffer<float>> sectionCueCache_;
    std::vector<SongSection> activeSections_;
    mutable std::mutex guideAssetsMutex_;
    void loaderLoop();
    void streamerLoop();
    void syncActiveStreamsLocked(bool notifyNow);
    void notifyStreamer(bool closeReaders = false);
    void waitForStreamerFlush();
    void updateSectionPrefetchLocked(int targetSectionIndex);
    void updateBarPrefetchLocked(int timelineBar);
    void jumpToAudioBarLocked(int audioBarZeroIdx);
    void enqueueSongLoadLocked(const Song& song, bool highPriority);
    void applyCachedAudio(const std::shared_ptr<CachedSongAudio>& cached, const Song* overrideSettings);
    void rebuildWaveformPeaksLocked();
    static std::string makeCacheKey(const Song& song);
    static std::vector<std::string> extractTrackPaths(const Song& song);
    static std::vector<float> computeWaveformPeaks(const std::vector<LoadedTrack>& tracks, int64_t maxLengthFrames);
    static std::shared_ptr<CachedSongAudio> decodeSongAudio(const Song& song, double targetSampleRate);
    static juce::AudioBuffer<float> loadAudioFileStatic(const std::string& filePath);
    juce::AudioBuffer<float> loadAudioFile(const std::string& filePath);
    juce::AudioBuffer<float> loadWavFromMemory(const void* data, size_t size);
};

} // namespace tracks
