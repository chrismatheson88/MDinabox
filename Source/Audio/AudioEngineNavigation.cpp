#include "AudioEngine.h"
#include <algorithm>
#include <cmath>

namespace tracks {

void AudioEngine::setTransitionConfig(SongTransitionMode mode, int crossfadeBars, bool hasNextSong) {
    transitionModeAtomic_.store(static_cast<int>(mode), std::memory_order_relaxed);
    transitionCrossfadeBarsAtomic_.store(clampCrossfadeBars(crossfadeBars), std::memory_order_relaxed);
    hasNextSongAtomic_.store(hasNextSong, std::memory_order_relaxed);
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


} // namespace tracks
