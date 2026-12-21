#include "AudioEngine.h"
#include "../Services/AudioAttachmentService.h"
#include <algorithm>
#include <cmath>
#include <future>

namespace tracks {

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


std::vector<float> AudioEngine::getWaveformPeaks() {
    std::lock_guard<std::mutex> lock(waveformMutex_);
    return waveformPeaks_;
}

AudioEngine::TimelineLayoutSnapshot AudioEngine::getTimelineLayout() {
    std::lock_guard<std::mutex> lock(waveformMutex_);
    return timelineLayout_;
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


} // namespace tracks
