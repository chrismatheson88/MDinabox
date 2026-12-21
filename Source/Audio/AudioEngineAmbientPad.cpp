#include "AudioEngine.h"
#include <algorithm>
#include <cmath>

namespace tracks {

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


} // namespace tracks
