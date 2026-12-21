#include "AudioEngine.h"
#include "../Services/AudioAttachmentService.h"
#include "../Services/MidiOutputService.h"
#include <algorithm>
#include <cmath>

namespace tracks {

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
