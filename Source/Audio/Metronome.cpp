#include "Metronome.h"
#include "../Services/MidiOutputService.h"
#include <cmath>
#include <algorithm>

namespace tracks {

Metronome::Metronome() {
    updateTimingParameters();
}

void Metronome::prepare(double sampleRate) {
    sampleRate_ = (sampleRate > 0.0) ? sampleRate : 44100.0;
    sampleRateAtomic_.store(sampleRate_, std::memory_order_relaxed);
    updateTimingParameters();
    reset();
}

void Metronome::reset() {
    metronomeFrame_ = 0;
    currentBeatInBar_ = 0;
    currentBar_ = 0;
    overrideAnnouncementBar_ = -1;
    overrideAnnouncementKey_.clear();
    activeSectionCueBar_ = -1;
    activeSectionCueEndFrame_ = -1;
    suppressGuideCues_ = false;
    manualSubdivisionOverrideSection_ = -2;
    const auto m = tempoMap_.getMeterAtBar(0);
    beatsPerBar_ = m.beatsPerBar;
    isCompoundAtomic_.store(m.isCompound, std::memory_order_relaxed);
    currentMeterNumAtomic_.store(m.beatsPerBar, std::memory_order_relaxed);
    currentMeterDenAtomic_.store(m.beatDivision, std::memory_order_relaxed);
    totalBarsElapsed_.store(0.0, std::memory_order_relaxed);
    activeSamples_.clear();
    syncEffectiveSubdivisionAtomicsForBar(0);
}

void Metronome::jumpToFrame(int64_t newFrame) {
    const int64_t clampedFrame = std::max<int64_t>(0, newFrame);
    const int64_t delta = clampedFrame - metronomeFrame_;

    // Shift ringing click / guide tails by delta so they finish smoothly across the jump
    // without cutting off abruptly or replaying later on the timeline.
    for (auto& sample : activeSamples_) {
        sample.startFrame += delta;
    }
    if (activeSectionCueEndFrame_ >= 0) {
        activeSectionCueBar_ = -1;
        activeSectionCueEndFrame_ = -1;
    }

    metronomeFrame_ = clampedFrame;
    const double pulse = tempoMap_.frameToPulse(metronomeFrame_);
    int barIdx = 0;
    double beatZero = 0.0;
    TempoMap::MeterInfo activeMeter;
    tempoMap_.pulseToBarAndBeat(pulse, barIdx, beatZero, &activeMeter);
    currentBar_ = barIdx;
    currentBeatInBar_ = std::clamp(static_cast<int>(std::floor(beatZero + 1e-6)), 0, std::max(0, activeMeter.pulseCountPerBar - 1));
    beatsPerBar_ = activeMeter.beatsPerBar;
    isCompoundAtomic_.store(activeMeter.isCompound, std::memory_order_relaxed);
    currentMeterNumAtomic_.store(activeMeter.beatsPerBar, std::memory_order_relaxed);
    currentMeterDenAtomic_.store(activeMeter.beatDivision, std::memory_order_relaxed);

    totalBarsElapsed_.store(tempoMap_.pulseToBarDouble(pulse),
                            std::memory_order_relaxed);
    syncEffectiveSubdivisionAtomicsForBar(currentBar_);
}

void Metronome::enterClickLoopAtCurrentBar(int lockedBpm, const std::string& lockedTimeSig) {
    const int64_t oldFrame = metronomeFrame_;
    const int clampedBpm = std::clamp(lockedBpm > 0 ? lockedBpm : tempo_, 20, 300);

    // Preserve whatever 8th/16th subdivision state was active right at the barline
    enableEighths_ = effectiveEighthsAtomic_.load(std::memory_order_relaxed);
    enableSixteenths_ = effectiveSixteenthsAtomic_.load(std::memory_order_relaxed);
    manualSubdivisionOverrideSection_ = -2;

    useSectionCountIn_ = false;
    suppressGuideCues_ = false;
    overrideAnnouncementBar_ = -1;
    overrideAnnouncementKey_.clear();
    activeSectionCueBar_ = -1;
    activeSectionCueEndFrame_ = -1;
    tempo_ = clampedBpm;
    baseTempo_ = clampedBpm;
    timeSignature_ = lockedTimeSig.empty() ? "4/4" : lockedTimeSig;
    tempoPoints_.clear();

    updateTimingParameters();

    // Jump straight to Bar 2 (post-count-in looping bar) so Click Loop plays immediately on Beat 1 with no count-in
    const int64_t bar2Frame = std::max<int64_t>(0, tempoMap_.barToFrame(2.0));
    const int64_t delta = bar2Frame - oldFrame;
    for (auto& sample : activeSamples_) {
        sample.startFrame += delta;
    }
    if (activeSectionCueEndFrame_ >= 0) {
        activeSectionCueBar_ = -1;
        activeSectionCueEndFrame_ = -1;
    }

    metronomeFrame_ = bar2Frame;
    const auto activeMeter = tempoMap_.getMeterAtBar(2);
    currentBar_ = 2;
    currentBeatInBar_ = 0;
    beatsPerBar_ = activeMeter.beatsPerBar;
    isCompoundAtomic_.store(activeMeter.isCompound, std::memory_order_relaxed);
    currentMeterNumAtomic_.store(activeMeter.beatsPerBar, std::memory_order_relaxed);
    currentMeterDenAtomic_.store(activeMeter.beatDivision, std::memory_order_relaxed);
    totalBarsElapsed_.store(2.0, std::memory_order_relaxed);
}

void Metronome::setTempo(int tempo) {
    const int clamped = std::max(20, std::min(300, tempo));
    if (clamped == tempo_) return;

    const int64_t oldFrame = metronomeFrame_;
    const double prevBars = tempoMap_.frameToBarDouble(oldFrame);

    tempo_ = clamped;
    if (!tempoMap_.hasTempoAutomation()) {
        baseTempo_ = clamped;
    }
    updateTimingParameters();

    if (oldFrame > 0) {
        const int64_t newFrame = std::max<int64_t>(0, tempoMap_.barToFrame(prevBars));
        const int64_t delta = newFrame - oldFrame;
        for (auto& sample : activeSamples_) {
            sample.startFrame += delta;
        }
        metronomeFrame_ = newFrame;
        const double pulse = tempoMap_.frameToPulse(metronomeFrame_);
        int barIdx = 0;
        double beatZero = 0.0;
        TempoMap::MeterInfo activeMeter;
        tempoMap_.pulseToBarAndBeat(pulse, barIdx, beatZero, &activeMeter);
        currentBar_ = barIdx;
        currentBeatInBar_ = std::clamp(static_cast<int>(std::floor(beatZero + 1e-6)), 0, std::max(0, activeMeter.pulseCountPerBar - 1));
        beatsPerBar_ = activeMeter.beatsPerBar;
        isCompoundAtomic_.store(activeMeter.isCompound, std::memory_order_relaxed);
        currentMeterNumAtomic_.store(activeMeter.beatsPerBar, std::memory_order_relaxed);
        currentMeterDenAtomic_.store(activeMeter.beatDivision, std::memory_order_relaxed);
        totalBarsElapsed_.store(tempoMap_.pulseToBarDouble(pulse),
                                std::memory_order_relaxed);
    }
}

void Metronome::setTempoMap(int baseTempo, const std::vector<TempoPoint>& points) {
    const int clampedBase = std::max(20, std::min(300, baseTempo > 0 ? baseTempo : tempo_));
    const int64_t oldFrame = metronomeFrame_;
    const double prevBars = tempoMap_.frameToBarDouble(oldFrame);

    baseTempo_ = clampedBase;
    tempoPoints_ = points;
    updateTimingParameters();

    if (oldFrame > 0) {
        const int64_t newFrame = std::max<int64_t>(0, tempoMap_.barToFrame(prevBars));
        const int64_t delta = newFrame - oldFrame;
        for (auto& sample : activeSamples_) {
            sample.startFrame += delta;
        }
        metronomeFrame_ = newFrame;
        const double pulse = tempoMap_.frameToPulse(metronomeFrame_);
        int barIdx = 0;
        double beatZero = 0.0;
        TempoMap::MeterInfo activeMeter;
        tempoMap_.pulseToBarAndBeat(pulse, barIdx, beatZero, &activeMeter);
        currentBar_ = barIdx;
        currentBeatInBar_ = std::clamp(static_cast<int>(std::floor(beatZero + 1e-6)), 0, std::max(0, activeMeter.pulseCountPerBar - 1));
        beatsPerBar_ = activeMeter.beatsPerBar;
        isCompoundAtomic_.store(activeMeter.isCompound, std::memory_order_relaxed);
        currentMeterNumAtomic_.store(activeMeter.beatsPerBar, std::memory_order_relaxed);
        currentMeterDenAtomic_.store(activeMeter.beatDivision, std::memory_order_relaxed);
        totalBarsElapsed_.store(tempoMap_.pulseToBarDouble(pulse),
                                std::memory_order_relaxed);
    }
}

void Metronome::clearTempoMap() {
    setTempoMap(tempo_, {});
}

int64_t Metronome::getFramesPerBarForTempo(int tempo) const {
    const int clampedTempo = std::max(20, std::min(300, tempo));
    const double sr = sampleRateAtomic_.load(std::memory_order_relaxed);
    const bool compound = isCompoundAtomic_.load(std::memory_order_relaxed);
    const int pulses = std::max(1, pulseCountPerBarAtomic_.load(std::memory_order_relaxed));

    int64_t bf = 1;
    if (compound) {
        double groupFrames = sr * 60.0 / static_cast<double>(clampedTempo);
        bf = std::max<int64_t>(1, static_cast<int64_t>(std::round(groupFrames / 3.0)));
    } else {
        bf = std::max<int64_t>(1, static_cast<int64_t>(std::round(sr * 60.0 / static_cast<double>(clampedTempo))));
    }
    return std::max<int64_t>(1, bf * pulses);
}

void Metronome::setTimeSignature(const std::string& timeSignature) {
    timeSignature_ = timeSignature.empty() ? "4/4" : timeSignature;
    updateTimingParameters();
}

void Metronome::setSections(const std::vector<SongSection>& sections) {
    sectionCountWindows_.clear();
    sectionAnnouncements_.clear();
    sectionSubdivisionSpans_.clear();
    sectionMidiTriggers_.clear();
    manualSubdivisionOverrideSection_ = -2;
    overrideAnnouncementBar_ = -1;
    overrideAnnouncementKey_.clear();
    activeSectionCueBar_ = -1;
    activeSectionCueEndFrame_ = -1;
    leadingCountBars_ = 0;
    leadingPreSongBars_ = 0;
    postPreSongCountBars_ = 0;

    // Detect leading "Pre Song" section(s) followed by manual-length "Count" section(s)
    size_t idx = 0;
    while (idx < sections.size() && sections[idx].isPreSongSection()) {
        leadingPreSongBars_ += std::max(1, sections[idx].lengthBars);
        ++idx;
    }

    if (leadingPreSongBars_ > 0) {
        while (idx < sections.size() && sections[idx].isCountSection()) {
            postPreSongCountBars_ += std::max(1, sections[idx].lengthBars);
            ++idx;
        }
    } else {
        // Standard song: count consecutive leading "count" sections from the start of the audio files
        while (idx < sections.size() && sections[idx].isCountSection()) {
            leadingCountBars_ += std::max(1, sections[idx].lengthBars);
            ++idx;
        }
    }

    const int prependedCountBars = (leadingPreSongBars_ > 0) ? 0 : std::max(0, 2 - leadingCountBars_);
    const int audioStartBar = prependedCountBars;
    if (prependedCountBars > 0) {
        // Ensure at least 2 bars of count-in at song start:
        // - 0 leading count bars -> prepend 2 bars [0, 2)
        // - 1 leading count bar  -> prepend 1 bar [0, 1), merging with the audio's 1-bar Count [1, 2) into [0, 2)
        sectionCountWindows_.push_back({ 0, prependedCountBars });
    }

    // Add count windows for every "count" section and announcements at bar (start - 1) for every non-count/non-pre-song section
    bool anySubOverride = false;
    int cursorBar = audioStartBar;
    for (const auto& sec : sections) {
        int len = std::max(1, sec.lengthBars);
        const int c8 = std::clamp(sec.clickEighths, -1, 1);
        const int c16 = std::clamp(sec.clickSixteenths, -1, 1);
        sectionSubdivisionSpans_.push_back({ cursorBar, cursorBar + len, c8, c16 });
        if (c8 >= 0 || c16 >= 0) {
            anySubOverride = true;
        }
        if (auto mc = sec.parsedMidiCue(); mc.isValid()) {
            sectionMidiTriggers_.push_back({ cursorBar, mc });
        }
        if (sec.isPreSongSection()) {
            // Silent click loop before song audio; never spoken as a count-in or section cue
        } else if (sec.isCountSection()) {
            if (!sectionCountWindows_.empty() &&
                sectionCountWindows_.back().startBar + sectionCountWindows_.back().lengthBars == cursorBar) {
                sectionCountWindows_.back().lengthBars += len;
            } else {
                sectionCountWindows_.push_back({ cursorBar, len });
            }
        } else {
            std::string key = sec.guideCueKey();
            if (!key.empty() && cursorBar >= 1) {
                sectionAnnouncements_.push_back({ cursorBar - 1, key });
            }
        }
        cursorBar += len;
    }
    hasSectionSubdivisionOverrides_.store(anySubOverride, std::memory_order_relaxed);

    updateTimingParameters();
    syncEffectiveSubdivisionAtomicsForBar(currentBar_);
}

void Metronome::clearSectionCues() {
    activeSamples_.clear();
    sectionCues_.clear();
    activeSectionCueBar_ = -1;
    activeSectionCueEndFrame_ = -1;
}

void Metronome::loadSectionCue(const std::string& normalizedKey, const juce::AudioBuffer<float>& buffer) {
    if (!normalizedKey.empty() && buffer.getNumSamples() > 0) {
        sectionCues_[normalizedKey] = buffer;
    }
}

const juce::AudioBuffer<float>* Metronome::findSectionCueBuffer(const std::string& normalizedKey) const {
    auto lookupWithDigitFallback = [&](const std::string& key) -> const juce::AudioBuffer<float>* {
        auto it = sectionCues_.find(key);
        if (it != sectionCues_.end() && it->second.getNumSamples() > 0) {
            return &it->second;
        }

        // Fallback: strip trailing number (e.g. "intro 1" -> "intro", "chorus 9" -> "chorus")
        auto lastSpace = key.rfind(' ');
        if (lastSpace != std::string::npos) {
            std::string tail = key.substr(lastSpace + 1);
            bool allDigits = !tail.empty() && std::all_of(tail.begin(), tail.end(),
                                                          [](unsigned char c) { return std::isdigit(c) != 0; });
            if (allDigits) {
                std::string baseKey = key.substr(0, lastSpace);
                auto baseIt = sectionCues_.find(baseKey);
                if (baseIt != sectionCues_.end() && baseIt->second.getNumSamples() > 0) {
                    return &baseIt->second;
                }
            }
        }
        return nullptr;
    };

    if (const auto* exact = lookupWithDigitFallback(normalizedKey)) {
        return exact;
    }

    // If this cue includes a custom direction ("chorus | drop down") whose TTS audio is still synthesizing,
    // gracefully fall back to the base section name ("chorus") so the cue is never silent.
    const auto sepPos = normalizedKey.find(" | ");
    if (sepPos != std::string::npos) {
        return lookupWithDigitFallback(normalizedKey.substr(0, sepPos));
    }

    return nullptr;
}

void Metronome::setQueuedAnnouncementOverride(int cueBar, const std::string& normalizedKey) {
    overrideAnnouncementBar_ = cueBar;
    overrideAnnouncementKey_ = normalizedKey;
}

void Metronome::clearQueuedAnnouncementOverride() {
    overrideAnnouncementBar_ = -1;
    overrideAnnouncementKey_.clear();
}

std::string Metronome::getScheduledGuideCueForBeat(int bar, int beatInBar) const {
    if (suppressGuideCues_) {
        return "";
    }
    static const char* countWords[12] = {
        "one", "two", "three", "four", "five", "six",
        "seven", "eight", "nine", "ten", "eleven", "twelve"
    };

    if (useSectionCountIn_ && overrideAnnouncementBar_ >= 0 && bar == overrideAnnouncementBar_) {
        if (overrideAnnouncementKey_.empty()) {
            // Target section is a "count" section: don't announce the skipped section
            return getCountInVoiceWordForBeat(bar, beatInBar);
        }
        if (beatInBar == 0) {
            return "section:" + overrideAnnouncementKey_;
        }
        if (beatInBar >= 1 && beatInBar < 12) {
            return countWords[beatInBar];
        }
        return "";
    }

    if (useSectionCountIn_ && !sectionAnnouncements_.empty()) {
        for (const auto& ann : sectionAnnouncements_) {
            if (ann.cueBar == bar) {
                if (beatInBar == 0) {
                    return "section:" + ann.normalizedKey;
                }
                if (beatInBar >= 1 && beatInBar < 12) {
                    return countWords[beatInBar];
                }
                return "";
            }
        }
    }

    return getCountInVoiceWordForBeat(bar, beatInBar);
}

void Metronome::setUseSectionCountIn(bool enabled) {
    useSectionCountIn_ = enabled;
    manualSubdivisionOverrideSection_ = -2;
    updateTimingParameters();
    syncEffectiveSubdivisionAtomicsForBar(currentBar_);
}

std::string Metronome::getCountInVoiceWordForBeat(int bar, int beatInBar) const {
    auto wordForWindow = [this](const CountWindow& w, int curBar, int curBeatInBar) -> std::string {
        int localBar = curBar - w.startBar;
        if (localBar < 0 || localBar >= w.lengthBars) return "";

        const auto barMeter = tempoMap_.getMeterAtBar(curBar);
        const int barPulses = barMeter.pulseCountPerBar;
        const bool barCompound = barMeter.isCompound;

        if (barPulses == 4) {
            if (w.lengthBars == 1) {
                const char* oneBar[4] = { "one", "two", "three", "four" };
                return (curBeatInBar >= 0 && curBeatInBar < 4) ? oneBar[curBeatInBar] : "";
            }
            // For 2-bar (or final 2 bars of longer) count sections:
            // Bar 1: one, [rest], two, [rest]; Bar 2: one, two, three, four
            int offsetFromEnd = w.lengthBars - 2;
            if (localBar >= offsetFromEnd) {
                int twoBarIdx = (localBar - offsetFromEnd) * 4 + curBeatInBar;
                const char* pattern[8] = { "one", "", "two", "", "one", "two", "three", "four" };
                return (twoBarIdx >= 0 && twoBarIdx < 8) ? pattern[twoBarIdx] : "";
            }
            return "";
        }

        if (barCompound && barPulses == 6) {
            if (w.lengthBars == 1) {
                const char* oneBar[6] = { "one", "two", "three", "four", "five", "six" };
                return (curBeatInBar >= 0 && curBeatInBar < 6) ? oneBar[curBeatInBar] : "";
            }
            // For 6/8 2-bar (or final 2 bars of longer) count sections:
            // Bar 1: one, [rest], [rest], two, [rest], [rest]; Bar 2: one, two, three, four, five, six
            int offsetFromEnd = w.lengthBars - 2;
            if (localBar >= offsetFromEnd) {
                int twoBarIdx = (localBar - offsetFromEnd) * 6 + curBeatInBar;
                const char* pattern[12] = {
                    "one", "", "", "two", "", "",
                    "one", "two", "three", "four", "five", "six"
                };
                return (twoBarIdx >= 0 && twoBarIdx < 12) ? pattern[twoBarIdx] : "";
            }
            return "";
        }

        if (barCompound && barPulses == 12) {
            if (w.lengthBars == 1) {
                const char* oneBar[12] = {
                    "one", "two", "three", "four", "five", "six",
                    "seven", "eight", "nine", "ten", "eleven", "twelve"
                };
                return (curBeatInBar >= 0 && curBeatInBar < 12) ? oneBar[curBeatInBar] : "";
            }
            // For 12/8 2-bar (or final 2 bars of longer) count sections:
            // Bar 1: one, -, -, two, -, -, three, -, -, four, -, -
            // Bar 2: one, two, three, four, five, six, seven, eight, nine, ten, eleven, twelve
            int offsetFromEnd = w.lengthBars - 2;
            if (localBar >= offsetFromEnd) {
                int twoBarIdx = (localBar - offsetFromEnd) * 12 + curBeatInBar;
                const char* pattern[24] = {
                    "one", "", "", "two", "", "", "three", "", "", "four", "", "",
                    "one", "two", "three", "four", "five", "six",
                    "seven", "eight", "nine", "ten", "eleven", "twelve"
                };
                return (twoBarIdx >= 0 && twoBarIdx < 24) ? pattern[twoBarIdx] : "";
            }
            return "";
        }

        const char* words[12] = {
            "one", "two", "three", "four", "five", "six",
            "seven", "eight", "nine", "ten", "eleven", "twelve"
        };
        return (curBeatInBar >= 0 && curBeatInBar < 12) ? words[curBeatInBar] : "";
    };

    if (useSectionCountIn_ && (!sectionCountWindows_.empty() || leadingPreSongBars_ > 0)) {
        for (const auto& w : sectionCountWindows_) {
            if (bar >= w.startBar && bar < w.startBar + w.lengthBars) {
                return wordForWindow(w, bar, beatInBar);
            }
        }
        return "";
    }

    // Default 2-bar count-in
    CountWindow defaultWin{ 0, 2 };
    return wordForWindow(defaultWin, bar, beatInBar);
}

void Metronome::setClickGain(float gain) {
    clickGain_ = std::max(0.0f, std::min(4.0f, gain));
}

void Metronome::setEighthClickGain(float gain) {
    eighthClickGain_ = std::max(0.0f, std::min(4.0f, gain));
}

void Metronome::setSixteenthClickGain(float gain) {
    sixteenthClickGain_ = std::max(0.0f, std::min(4.0f, gain));
}

void Metronome::setClickAccentEnabled(bool enabled) {
    enableAccent_ = enabled;
}

int Metronome::findSubdivisionSpanIndex(int bar) const {
    for (size_t i = 0; i < sectionSubdivisionSpans_.size(); ++i) {
        const auto& sp = sectionSubdivisionSpans_[i];
        if (bar >= sp.startBar && bar < sp.endBar) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

void Metronome::resolveEffectiveSubdivisionsForBar(int bar,
                                                   bool& outEighths,
                                                   bool& outSixteenths,
                                                   bool clearOverrideOnSectionChange) {
    if (!useSectionCountIn_ || sectionSubdivisionSpans_.empty()) {
        outEighths = enableEighths_;
        outSixteenths = enableSixteenths_;
        return;
    }

    const int secIdx = findSubdivisionSpanIndex(bar);
    const int n = static_cast<int>(sectionSubdivisionSpans_.size());

    // Live manual override stays sticky from the overridden section forward across "Keep" sections,
    // until playback reaches a later section with an explicit programmed change (or jumps earlier).
    if (manualSubdivisionOverrideSection_ != -2) {
        bool keepOverride = false;
        if (secIdx == manualSubdivisionOverrideSection_) {
            keepOverride = true;
        } else if (secIdx > manualSubdivisionOverrideSection_ && manualSubdivisionOverrideSection_ >= -1) {
            bool hitExplicitBetween = false;
            const int startCheck = std::max(0, manualSubdivisionOverrideSection_ + 1);
            const int endCheck = std::min(n - 1, secIdx);
            for (int i = startCheck; i <= endCheck; ++i) {
                const auto& sp = sectionSubdivisionSpans_[static_cast<size_t>(i)];
                if (sp.clickEighths >= 0 || sp.clickSixteenths >= 0) {
                    hitExplicitBetween = true;
                    break;
                }
            }
            keepOverride = !hitExplicitBetween;
        }
        if (keepOverride) {
            outEighths = manualOverrideEighths_;
            outSixteenths = manualOverrideSixteenths_;
            return;
        }
        if (clearOverrideOnSectionChange) {
            manualSubdivisionOverrideSection_ = -2;
        }
    }

    // Start from the song/Play Live tick boxes for Count-In & Section 1,
    // then carry forward every explicit section change to all following "Keep" sections.
    bool cur8 = enableEighths_;
    bool cur16 = enableSixteenths_;

    int walkEnd = -1;
    if (secIdx >= 0) {
        walkEnd = secIdx;
    } else if (!sectionSubdivisionSpans_.empty() && bar >= sectionSubdivisionSpans_.back().endBar) {
        // Past final section (e.g. trailing audio): carry forward final section's active subdivision
        walkEnd = n - 1;
    }

    for (int i = 0; i <= walkEnd && i < n; ++i) {
        const auto& sp = sectionSubdivisionSpans_[static_cast<size_t>(i)];
        if (sp.clickEighths >= 0 || sp.clickSixteenths >= 0) {
            cur8 = (sp.clickEighths >= 0) ? (sp.clickEighths != 0) : cur8;
            cur16 = (sp.clickSixteenths >= 0) ? (sp.clickSixteenths != 0) : cur16;
        }
    }

    outEighths = cur8;
    outSixteenths = cur16;
}

void Metronome::syncEffectiveSubdivisionAtomicsForBar(int bar) {
    bool e8 = false;
    bool e16 = false;
    resolveEffectiveSubdivisionsForBar(bar, e8, e16, false);
    effectiveEighthsAtomic_.store(e8, std::memory_order_relaxed);
    effectiveSixteenthsAtomic_.store(e16, std::memory_order_relaxed);
}

void Metronome::setClickSubdivisions(bool enableEighths, bool enableSixteenths, bool liveSectionOverride) {
    if (liveSectionOverride && useSectionCountIn_ && hasSectionSubdivisionOverrides_.load(std::memory_order_relaxed)) {
        manualOverrideEighths_ = enableEighths;
        manualOverrideSixteenths_ = enableSixteenths;
        manualSubdivisionOverrideSection_ = findSubdivisionSpanIndex(currentBar_);
    } else {
        enableEighths_ = enableEighths;
        enableSixteenths_ = enableSixteenths;
        manualSubdivisionOverrideSection_ = -2;
    }
    syncEffectiveSubdivisionAtomicsForBar(currentBar_);
}

void Metronome::setGuideGain(float gain) {
    guideGain_ = std::max(0.0f, std::min(8.0f, gain));
}

void Metronome::setClickChannel(int channel) {
    clickChannel_ = std::max(0, channel);
}

void Metronome::setGuideChannel(int channel) {
    guideChannel_ = std::max(0, channel);
}

void Metronome::loadClickSamples(const juce::AudioBuffer<float>& quarterClick,
                                const juce::AudioBuffer<float>& accentClick,
                                const juce::AudioBuffer<float>& eighthClick,
                                const juce::AudioBuffer<float>& sixteenthClick) {
    activeSamples_.clear();
    quarterClick_ = quarterClick;
    accentClick_ = accentClick;
    eighthClick_ = eighthClick;
    sixteenthClick_ = sixteenthClick;
}

void Metronome::loadVoiceWord(const std::string& word, const juce::AudioBuffer<float>& buffer) {
    activeSamples_.clear();
    voiceWords_[word] = buffer;
}

void Metronome::updateTimingParameters() {
    TempoMap::parseTimeSignature(timeSignature_, beatsPerBar_, beatDivision_, isCompound_, pulseCountPerBar_);
    isCompoundAtomic_.store(isCompound_, std::memory_order_relaxed);
    if (isCompound_) {
        // For compound time, tempo defines each set of 3 eighth notes
        double groupFrames = sampleRate_ * 60.0 / std::max(1, tempo_);
        beatFrames_ = std::max<int64_t>(1, static_cast<int64_t>(std::round(groupFrames / 3.0)));
    } else {
        beatFrames_ = std::max<int64_t>(1, static_cast<int64_t>(std::round(sampleRate_ * 60.0 / std::max(1, tempo_))));
    }
    pulseCountPerBarAtomic_.store(pulseCountPerBar_, std::memory_order_relaxed);
    sampleRateAtomic_.store(sampleRate_, std::memory_order_relaxed);

    const int effectiveLeadingPreSong = useSectionCountIn_ ? leadingPreSongBars_ : 0;
    const int effectivePostPreSongCount = useSectionCountIn_ ? postPreSongCountBars_ : 0;
    const int effectiveLeadingCount = useSectionCountIn_ ? leadingCountBars_ : 0;
    const int prependedCountBars = (effectiveLeadingPreSong > 0) ? 0 : std::max(0, 2 - effectiveLeadingCount);
    const int initialCountBars = (effectiveLeadingPreSong > 0)
                                     ? (effectiveLeadingPreSong + effectivePostPreSongCount)
                                     : std::max(2, effectiveLeadingCount);

    const bool hasTempoPoints = std::any_of(tempoPoints_.begin(), tempoPoints_.end(),
                                            [](const TempoPoint& p) { return p.hasTempoChange(); });
    const double effectiveBase = !hasTempoPoints
                                     ? static_cast<double>(std::max(1, tempo_))
                                     : static_cast<double>(std::max(1, baseTempo_));
    const double scale = !hasTempoPoints
                             ? 1.0
                             : (static_cast<double>(std::max(1, tempo_)) / effectiveBase);

    tempoMap_.rebuild(sampleRate_, effectiveBase, scale, timeSignature_, prependedCountBars, tempoPoints_);
    originalTempoMap_.rebuild(sampleRate_, effectiveBase, 1.0, timeSignature_, prependedCountBars, tempoPoints_);

    const auto curBarMeter = tempoMap_.getMeterAtBar(currentBar_);
    beatsPerBar_ = curBarMeter.beatsPerBar;
    isCompoundAtomic_.store(curBarMeter.isCompound, std::memory_order_relaxed);
    currentMeterNumAtomic_.store(curBarMeter.beatsPerBar, std::memory_order_relaxed);
    currentMeterDenAtomic_.store(curBarMeter.beatDivision, std::memory_order_relaxed);

    totalCountInFrames_ = tempoMap_.barToFrame(static_cast<double>(initialCountBars));
    int64_t framesPerBar = std::max<int64_t>(1, beatFrames_ * pulseCountPerBar_);
    framesPerBarAtomic_.store(framesPerBar, std::memory_order_relaxed);
    totalBarsElapsed_.store(tempoMap_.frameToBarDouble(metronomeFrame_), std::memory_order_relaxed);
}

void Metronome::renderBlock(juce::AudioBuffer<float>& outputBuffer, int startSample, int numSamples) {
    int numOutputChannels = outputBuffer.getNumChannels();
    int64_t blockStart = metronomeFrame_;
    int64_t blockEnd = blockStart + numSamples;

    // Trigger pulses and subdivisions that fall within this block using the TempoMap
    int64_t firstBeatIndex = std::max<int64_t>(0, static_cast<int64_t>(std::floor(tempoMap_.frameToPulse(blockStart))) - 1);
    int64_t lastBeatIndex = static_cast<int64_t>(std::ceil(tempoMap_.frameToPulse(blockEnd))) + 1;
    const int effClickCh = (numOutputChannels > 0) ? std::clamp(clickChannel_, 0, numOutputChannels - 1) : 0;
    const int effGuideCh = (numOutputChannels > 0) ? std::clamp(guideChannel_, 0, numOutputChannels - 1) : 0;
    const bool sendMidiClock = (midiOut_ != nullptr && midiOut_->isMidiClockEnabled());
    const bool sendSectionMidiCues = (midiOut_ != nullptr && midiOut_->isSectionCuesEnabled() && !sectionMidiTriggers_.empty());
    const double blockNowMs = (sendMidiClock || sendSectionMidiCues) ? juce::Time::getMillisecondCounterHiRes() : 0.0;

    auto resolveEighthBuf = [this]() -> const juce::AudioBuffer<float>& {
        return (eighthClick_.getNumSamples() > 0) ? eighthClick_ : quarterClick_;
    };
    auto resolveSixteenthBuf = [this]() -> const juce::AudioBuffer<float>& {
        return (sixteenthClick_.getNumSamples() > 0) ? sixteenthClick_ : quarterClick_;
    };

    for (int64_t beatIndex = firstBeatIndex; beatIndex <= lastBeatIndex; ++beatIndex) {
        int64_t beatStart = tempoMap_.pulseToFrame(static_cast<double>(beatIndex));
        int beatBar = 0;
        double beatZero = 0.0;
        TempoMap::MeterInfo beatMeter;
        tempoMap_.pulseToBarAndBeat(static_cast<double>(beatIndex), beatBar, beatZero, &beatMeter);
        int beatInBar = std::clamp(static_cast<int>(std::floor(beatZero + 1e-6)), 0, std::max(0, beatMeter.pulseCountPerBar - 1));

        bool beatEighths = enableEighths_;
        bool beatSixteenths = enableSixteenths_;
        const bool beatTriggersInBlock = (beatStart >= blockStart && beatStart < blockEnd);
        resolveEffectiveSubdivisionsForBar(beatBar, beatEighths, beatSixteenths, beatTriggersInBlock);

        if (beatTriggersInBlock) {
            currentBeatInBar_ = beatInBar;
            currentBar_ = beatBar;
            beatsPerBar_ = beatMeter.beatsPerBar;
            isCompoundAtomic_.store(beatMeter.isCompound, std::memory_order_relaxed);
            currentMeterNumAtomic_.store(beatMeter.beatsPerBar, std::memory_order_relaxed);
            currentMeterDenAtomic_.store(beatMeter.beatDivision, std::memory_order_relaxed);
            effectiveEighthsAtomic_.store(beatEighths, std::memory_order_relaxed);
            effectiveSixteenthsAtomic_.store(beatSixteenths, std::memory_order_relaxed);

            // Per-section outgoing MIDI cue on exact Beat 1 downbeat
            if (sendSectionMidiCues && beatInBar == 0) {
                const double offsetMs = (static_cast<double>(beatStart - blockStart) * 1000.0) / std::max(1.0, sampleRate_);
                for (const auto& trig : sectionMidiTriggers_) {
                    if (trig.startBar == currentBar_) {
                        midiOut_->enqueueSectionCueFromAudioThread(trig.cue, blockNowMs + offsetMs);
                    }
                }
            }

            const bool isSixEight = beatMeter.isCompound && beatMeter.pulseCountPerBar == 6;
            const bool isAccent = enableAccent_ && ((beatMeter.isCompound && !isSixEight) ? (beatInBar % 3 == 0) : (beatInBar == 0));
            const bool isCompoundSubdivision = beatMeter.isCompound && (beatInBar % 3 != 0);
            if (numOutputChannels > 0 && clickGain_ > 0.0f) {
                if (isAccent) {
                    if (accentClick_.getNumSamples() > 0) {
                        activeSamples_.push_back({ &accentClick_, beatStart, clickGain_, effClickCh });
                    }
                } else if (isCompoundSubdivision && beatEighths) {
                    const auto& buf = resolveEighthBuf();
                    if (buf.getNumSamples() > 0) {
                        activeSamples_.push_back({ &buf, beatStart, eighthClickGain_, effClickCh });
                    }
                } else {
                    if (quarterClick_.getNumSamples() > 0) {
                        activeSamples_.push_back({ &quarterClick_, beatStart, clickGain_, effClickCh });
                    }
                }
            }

            // Guide speech check: section announcements (bar prior to section start) + count-in
            if (numOutputChannels > 0) {
                std::string cue = getScheduledGuideCueForBeat(currentBar_, beatInBar);
                const juce::AudioBuffer<float>* cueBuf = nullptr;

                const std::string sectionPrefix = "section:";
                bool isSectionAnnouncementCue = false;
                if (cue.rfind(sectionPrefix, 0) == 0) {
                    isSectionAnnouncementCue = true;
                    std::string secKey = cue.substr(sectionPrefix.size());
                    cueBuf = findSectionCueBuffer(secKey);

                    // If the active guide pack has no audio clip for this section name and this
                    // bar is also a count-in bar, fall back to the count-in word (e.g. "one").
                    if (!cueBuf) {
                        isSectionAnnouncementCue = false;
                        std::string fallbackWord = getCountInVoiceWordForBeat(currentBar_, beatInBar);
                        if (!fallbackWord.empty()) {
                            auto it = voiceWords_.find(fallbackWord);
                            if (it != voiceWords_.end() && it->second.getNumSamples() > 0) {
                                cueBuf = &it->second;
                            }
                        }
                    }
                } else if (!cue.empty()) {
                    // Only speak count numbers after a section/direction announcement once the cue has finished
                    // (plus a tiny breathing gap), so longer directions like "Chorus, drop down" never get talked over.
                    const bool overlapsActiveSectionCue =
                        (currentBar_ == activeSectionCueBar_ && beatStart < activeSectionCueEndFrame_);
                    if (!overlapsActiveSectionCue) {
                        auto it = voiceWords_.find(cue);
                        if (it != voiceWords_.end() && it->second.getNumSamples() > 0) {
                            cueBuf = &it->second;
                        }
                    }
                }

                if (cueBuf != nullptr) {
                    activeSamples_.push_back({ cueBuf, beatStart, guideGain_, effGuideCh });
                    if (isSectionAnnouncementCue) {
                        activeSectionCueBar_ = currentBar_;
                        const int64_t breatheGapFrames = static_cast<int64_t>(std::llround(sampleRate_ * 0.035));
                        activeSectionCueEndFrame_ =
                            beatStart + static_cast<int64_t>(cueBuf->getNumSamples()) + breatheGapFrames;
                    }
                }
            }
        }

        // 24-PPQN MIDI Clock Out (24 pulses per quarter note, or 8 per eighth-note pulse in compound 6/8 & 12/8 meters)
        if (sendMidiClock) {
            const int clocksPerPulse = beatMeter.isCompound ? 8 : 24;
            for (int c = 0; c < clocksPerPulse; ++c) {
                const double frac = static_cast<double>(c) / static_cast<double>(clocksPerPulse);
                const int64_t clkFrame = tempoMap_.pulseToFrame(static_cast<double>(beatIndex) + frac);
                if (clkFrame >= blockStart && clkFrame < blockEnd) {
                    const double offsetMs = (static_cast<double>(clkFrame - blockStart) * 1000.0) / std::max(1.0, sampleRate_);
                    midiOut_->enqueueMidiClockFromAudioThread(blockNowMs + offsetMs);
                }
            }
        }

        // Eighth & sixteenth click subdivisions inside this beat (silenced together when Click is muted)
        if (numOutputChannels > 0 && clickGain_ > 0.0f && (beatEighths || beatSixteenths)) {
            if (beatMeter.isCompound) {
                // Compound meter (6/8, 12/8): 1 pulse is 1 eighth note; split in half for sixteenths
                if (beatSixteenths) {
                    int64_t subPos = tempoMap_.pulseToFrame(static_cast<double>(beatIndex) + 0.5);
                    if (subPos >= blockStart && subPos < blockEnd) {
                        const auto& buf = resolveSixteenthBuf();
                        if (buf.getNumSamples() > 0) {
                            activeSamples_.push_back({ &buf, subPos, sixteenthClickGain_, effClickCh });
                        }
                    }
                }
            } else {
                // Simple meter: 1 pulse is 1 quarter note -> 4 sixteenth steps (1 = e, 2 = &, 3 = a)
                for (int sub = 1; sub <= 3; ++sub) {
                    int64_t subPos = tempoMap_.pulseToFrame(static_cast<double>(beatIndex) + static_cast<double>(sub) * 0.25);
                    if (subPos < blockStart || subPos >= blockEnd)
                        continue;

                    if (sub == 2) {
                        if (beatEighths) {
                            const auto& buf = resolveEighthBuf();
                            if (buf.getNumSamples() > 0) {
                                activeSamples_.push_back({ &buf, subPos, eighthClickGain_, effClickCh });
                            }
                        } else if (beatSixteenths) {
                            const auto& buf = resolveSixteenthBuf();
                            if (buf.getNumSamples() > 0) {
                                activeSamples_.push_back({ &buf, subPos, sixteenthClickGain_, effClickCh });
                            }
                        }
                    } else if (beatSixteenths) {
                        const auto& buf = resolveSixteenthBuf();
                        if (buf.getNumSamples() > 0) {
                            activeSamples_.push_back({ &buf, subPos, sixteenthClickGain_, effClickCh });
                        }
                    }
                }
            }
        }
    }

    // Mix active samples
    std::vector<ActiveSample> stillActive;
    for (const auto& sample : activeSamples_) {
        if (!sample.buffer || sample.channel >= numOutputChannels)
            continue;

        int sampleLength = sample.buffer->getNumSamples();
        int64_t sampleEnd = sample.startFrame + sampleLength;

        int64_t overlapStart = std::max(blockStart, sample.startFrame);
        int64_t overlapEnd = std::min(blockEnd, sampleEnd);

        if (overlapEnd > overlapStart) {
            int outOffset = startSample + static_cast<int>(overlapStart - blockStart);
            int bufOffset = static_cast<int>(overlapStart - sample.startFrame);
            int copyCount = static_cast<int>(overlapEnd - overlapStart);

            const float* src = sample.buffer->getReadPointer(0) + bufOffset;
            float* dst = outputBuffer.getWritePointer(sample.channel) + outOffset;

            for (int i = 0; i < copyCount; ++i) {
                dst[i] += src[i] * sample.gain;
            }
        }

        if (sampleEnd > blockEnd) {
            stillActive.push_back(sample);
        }
    }
    activeSamples_ = std::move(stillActive);

    metronomeFrame_ = blockEnd;
    totalBarsElapsed_.store(tempoMap_.frameToBarDouble(metronomeFrame_), std::memory_order_relaxed);
}

} // namespace tracks
