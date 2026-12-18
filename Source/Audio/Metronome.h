#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include "../Models/Song.h"
#include "TempoMap.h"
#include <string>
#include <vector>
#include <map>
#include <memory>
#include <atomic>

namespace tracks {

class MidiOutputService;

class Metronome {
public:
    Metronome();
    ~Metronome() = default;

    void prepare(double sampleRate);
    void reset();
    void jumpToFrame(int64_t newFrame);
    // Seamlessly switch into endless Click Loop mode at exact Bar 2 Beat 1 (no count-in),
    // preserving any ringing click/guide tails across the barline transition.
    void enterClickLoopAtCurrentBar(int lockedBpm, const std::string& lockedTimeSig);

    void setTempo(int tempo);
    void setTempoMap(int baseTempo, const std::vector<TempoPoint>& points);
    void clearTempoMap();
    bool hasTempoAutomation() const { return tempoMap_.hasTempoAutomation(); }
    bool hasMeterChanges() const { return tempoMap_.hasMeterChanges(); }
    bool hasAnyAutomation() const { return tempoMap_.hasAnyAutomation(); }
    const TempoMap& getTempoMap() const { return tempoMap_; }
    const TempoMap& getOriginalTempoMap() const { return originalTempoMap_; }
    std::string getCurrentTimeSignature() const {
        const int num = currentMeterNumAtomic_.load(std::memory_order_relaxed);
        const int den = currentMeterDenAtomic_.load(std::memory_order_relaxed);
        return std::to_string(std::max(1, num)) + "/" + std::to_string(std::max(1, den));
    }
    void setTimeSignature(const std::string& timeSignature);
    void setSections(const std::vector<SongSection>& sections);
    void setQueuedAnnouncementOverride(int cueBar, const std::string& normalizedKey);
    void clearQueuedAnnouncementOverride();
    void setSuppressGuideCues(bool suppress) { suppressGuideCues_ = suppress; }
    bool isSuppressGuideCues() const { return suppressGuideCues_; }
    void setUseSectionCountIn(bool enabled);
    bool hasLeadingCountSection() const { return leadingCountBars_ > 0; }
    int getLeadingCountBars() const { return leadingCountBars_; }
    bool hasLeadingPreSongSection() const { return useSectionCountIn_ && leadingPreSongBars_ > 0; }
    int getLeadingPreSongBars() const { return useSectionCountIn_ ? leadingPreSongBars_ : 0; }
    int getPostPreSongCountBars() const { return useSectionCountIn_ ? postPreSongCountBars_ : 0; }
    int getAudioGateBar() const { return getLeadingPreSongBars(); }
    int getAudioOriginBar() const {
        return (getLeadingPreSongBars() > 0)
                   ? (getLeadingPreSongBars() + getPostPreSongCountBars())
                   : getPrependedCountBars();
    }
    void setClickGain(float gain);
    void setEighthClickGain(float gain);
    void setSixteenthClickGain(float gain);
    void setClickAccentEnabled(bool enabled);
    bool isClickAccentEnabled() const { return enableAccent_; }
    void setClickSubdivisions(bool enableEighths, bool enableSixteenths, bool liveSectionOverride = false);
    bool isEighthsEnabled() const { return enableEighths_; }
    bool isSixteenthsEnabled() const { return enableSixteenths_; }
    bool hasSectionSubdivisionAutomation() const {
        return useSectionCountIn_ && hasSectionSubdivisionOverrides_.load(std::memory_order_relaxed);
    }
    bool getEffectiveEighthsEnabled() const { return effectiveEighthsAtomic_.load(std::memory_order_relaxed); }
    bool getEffectiveSixteenthsEnabled() const { return effectiveSixteenthsAtomic_.load(std::memory_order_relaxed); }
    void setGuideGain(float gain);
    void setClickChannel(int channel);
    void setGuideChannel(int channel);
    void setMidiOutputService(MidiOutputService* midiOut) { midiOut_ = midiOut; }
    int getClickChannel() const { return clickChannel_; }
    int getGuideChannel() const { return guideChannel_; }
    float getClickGain() const { return clickGain_; }
    const juce::AudioBuffer<float>& getQuarterClickBuffer() const { return quarterClick_; }
    const juce::AudioBuffer<float>& getAccentClickBuffer() const { return accentClick_; }

    void loadClickSamples(const juce::AudioBuffer<float>& quarterClick,
                          const juce::AudioBuffer<float>& accentClick,
                          const juce::AudioBuffer<float>& eighthClick = {},
                          const juce::AudioBuffer<float>& sixteenthClick = {});
    void loadVoiceWord(const std::string& word, const juce::AudioBuffer<float>& buffer);
    void clearSectionCues();
    void loadSectionCue(const std::string& normalizedKey, const juce::AudioBuffer<float>& buffer);

    // Query the guide cue token scheduled for a given bar/beat (useful for testing & diagnostics).
    // Returns "section:<key>" for a section announcement, "one".."eight" for a count number, or "".
    std::string getScheduledGuideCueForBeat(int bar, int beatInBar) const;

    // Render metronome clicks and count-in voices for the specified block of frames
    void renderBlock(juce::AudioBuffer<float>& outputBuffer, int startSample, int numSamples);

    int getCurrentBeatInBar() const { return currentBeatInBar_; }
    int getCurrentBar() const { return currentBar_; }
    int getBeatsPerBar() const { return beatsPerBar_; }
    bool isCountIn() const { return metronomeFrame_ < totalCountInFrames_; }
    int64_t getMetronomeFrame() const { return metronomeFrame_; }
    int64_t getTotalCountInFrames() const { return totalCountInFrames_; }
    int64_t getFramesPerBar() const { return framesPerBarAtomic_.load(std::memory_order_relaxed); }
    int64_t getFramesPerBarForTempo(int tempo) const;
    int64_t getFrameForBar(double timelineBar) const { return tempoMap_.barToFrame(timelineBar); }
    double getBarForFrame(int64_t frame) const { return tempoMap_.frameToBarDouble(frame); }
    int getPrependedCountBars() const { return tempoMap_.getPrependedCountBars(); }
    double getTempoScale() const { return tempoMap_.getTempoScale(); }
    int getPlaybackTempo() const { return tempo_; }
    double getAudioDurationBarsForOriginalFrames(int64_t originalFrames) const {
        return originalTempoMap_.audioFrameOffsetToBarDouble(originalFrames);
    }
    double getOriginalAudioBarFrameOffset(double audioBarZeroIdx) const {
        return originalTempoMap_.audioBarToFrameOffsetDouble(audioBarZeroIdx);
    }
    double getTotalBarsElapsed() const { return totalBarsElapsed_.load(std::memory_order_relaxed); }
    bool isCompoundMeter() const { return isCompoundAtomic_.load(std::memory_order_relaxed); }

private:
    double sampleRate_ = 44100.0;
    int baseTempo_ = 120;
    int tempo_ = 120;
    std::string timeSignature_ = "4/4";
    std::vector<TempoPoint> tempoPoints_;
    TempoMap tempoMap_;
    TempoMap originalTempoMap_;
    float clickGain_ = 1.0f;
    float eighthClickGain_ = 1.0f;
    float sixteenthClickGain_ = 1.0f;
    bool enableAccent_ = true;
    bool enableEighths_ = false;
    bool enableSixteenths_ = false;
    float guideGain_ = 1.0f;
    int clickChannel_ = 0;
    int guideChannel_ = 0;

    int beatsPerBar_ = 4;
    int beatDivision_ = 4;
    bool isCompound_ = false;
    int pulseCountPerBar_ = 4;
    int64_t beatFrames_ = 22050;
    int64_t totalCountInFrames_ = 0;

    int64_t metronomeFrame_ = 0;
    int currentBeatInBar_ = 0;
    int currentBar_ = 0;
    struct CountWindow {
        int startBar = 0;
        int lengthBars = 2;
    };
    struct SectionAnnouncement {
        int cueBar = 0;
        std::string normalizedKey;
    };
    struct SectionSubdivisionSpan {
        int startBar = 0;
        int endBar = 0;
        int clickEighths = -1;
        int clickSixteenths = -1;
    };
    struct SectionMidiTrigger {
        int startBar = 0;
        SectionMidiCue cue;
    };
    std::vector<CountWindow> sectionCountWindows_;
    std::vector<SectionAnnouncement> sectionAnnouncements_;
    std::vector<SectionSubdivisionSpan> sectionSubdivisionSpans_;
    std::vector<SectionMidiTrigger> sectionMidiTriggers_;
    MidiOutputService* midiOut_ = nullptr;
    int manualSubdivisionOverrideSection_ = -2;
    bool manualOverrideEighths_ = false;
    bool manualOverrideSixteenths_ = false;
    std::atomic<bool> hasSectionSubdivisionOverrides_{false};
    std::atomic<bool> effectiveEighthsAtomic_{false};
    std::atomic<bool> effectiveSixteenthsAtomic_{false};

    int findSubdivisionSpanIndex(int bar) const;
    void resolveEffectiveSubdivisionsForBar(int bar,
                                            bool& outEighths,
                                            bool& outSixteenths,
                                            bool clearOverrideOnSectionChange);
    void syncEffectiveSubdivisionAtomicsForBar(int bar);
    int overrideAnnouncementBar_ = -1;
    std::string overrideAnnouncementKey_;
    int activeSectionCueBar_ = -1;
    int64_t activeSectionCueEndFrame_ = -1;
    bool suppressGuideCues_ = false;
    bool useSectionCountIn_ = false;
    int leadingCountBars_ = 0;
    int leadingPreSongBars_ = 0;
    int postPreSongCountBars_ = 0;

    std::atomic<double> totalBarsElapsed_{0.0};
    std::atomic<int64_t> framesPerBarAtomic_{88200};
    std::atomic<double> sampleRateAtomic_{44100.0};
    std::atomic<int> pulseCountPerBarAtomic_{4};
    std::atomic<bool> isCompoundAtomic_{false};
    std::atomic<int> currentMeterNumAtomic_{4};
    std::atomic<int> currentMeterDenAtomic_{4};

    juce::AudioBuffer<float> quarterClick_;
    juce::AudioBuffer<float> accentClick_;
    juce::AudioBuffer<float> eighthClick_;
    juce::AudioBuffer<float> sixteenthClick_;
    std::map<std::string, juce::AudioBuffer<float>> voiceWords_;
    std::map<std::string, juce::AudioBuffer<float>> sectionCues_;

    struct ActiveSample {
        const juce::AudioBuffer<float>* buffer = nullptr;
        int64_t startFrame = 0;
        float gain = 1.0f;
        int channel = 0;
    };
    std::vector<ActiveSample> activeSamples_;

    void updateTimingParameters();
    std::string getCountInVoiceWordForBeat(int bar, int beatInBar) const;
    const juce::AudioBuffer<float>* findSectionCueBuffer(const std::string& normalizedKey) const;
};

} // namespace tracks
