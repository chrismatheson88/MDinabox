#pragma once

#include "PitchShiftUtils.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace tracks {

enum class AmbientPadPreset : int {
    Warm = 0,
    Shimmer = 1,
    Deep = 2
};

inline AmbientPadPreset clampAmbientPadPreset(int raw) {
    if (raw == 1) return AmbientPadPreset::Shimmer;
    if (raw == 2) return AmbientPadPreset::Deep;
    return AmbientPadPreset::Warm;
}

inline const char* ambientPadPresetName(AmbientPadPreset p) {
    switch (p) {
        case AmbientPadPreset::Shimmer: return "Shimmer";
        case AmbientPadPreset::Deep:    return "Deep";
        case AmbientPadPreset::Warm:
        default:                        return "Warm";
    }
}

inline const char* pitchClassToPadKeyName(int pc) {
    static constexpr const char* kNames[12] = {
        "C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B"
    };
    int norm = pc % 12;
    if (norm < 0) norm += 12;
    return kNames[norm];
}

// Immutable stereo audio buffer prepared for seamless loop-crossfaded playback in AmbientPadSynth.
struct AmbientPadSampleBuffer {
    std::vector<float> left;
    std::vector<float> right;
    double sampleRate = 44100.0;
    int loopStart = 0;      // start frame of steady-state loop region (skips initial chord attack)
    int loopXfadeLen = 0;   // equal-power loop crossfade length at end of buffer
    uint64_t versionId = 0; // unique monotonic id to detect buffer swaps

    int numFrames() const {
        return static_cast<int>(std::min(left.size(), right.size()));
    }

    bool isValid() const {
        return numFrames() >= 64;
    }
};

// Real-time, zero-allocation stereo key-following ambient pad engine.
// Supports both built-in synthesized pads (Warm, Shimmer, Deep) and imported custom audio pad
// packs (WAV/FLAC/MP3/M4A with seamless internal loop crossfades and automatic key pitch-shifting).
// Features dual-voice equal-power cosine crossfading between keys/sounds, smooth attack/release
// envelopes, organic slow LFO movement, and a per-voice stereo state-variable low-pass filter.
class AmbientPadSynth {
public:
    static constexpr int kNumLayers = 5;

    AmbientPadSynth() {
        reset(44100.0);
    }

    void setSampleRate(double sampleRate) {
        const double sr = std::clamp(sampleRate, 8000.0, 384000.0);
        sampleRate_.store(sr, std::memory_order_relaxed);
    }

    void reset(double sampleRate) {
        setSampleRate(sampleRate);
        for (auto& slot : slots_) {
            slot.resetPhases();
            slot.resetFilter();
            slot.active = false;
            slot.isSample = false;
            slot.sampleBuf.reset();
            slot.samplePos = 0;
            slot.pitchClass = 0;
        }
        activeSlot_ = 0;
        crossfadeProgress_ = 1.0;
        masterEnv_ = 0.0f;
        smoothedGain_ = targetGain_.load(std::memory_order_relaxed);
        smoothedTone_ = targetTone_.load(std::memory_order_relaxed);
        lastAppliedPitchClass_ = targetPitchClass_.load(std::memory_order_relaxed);
        lastAppliedPreset_ = targetPreset_.load(std::memory_order_relaxed);
        lastAppliedIsSample_ = false;
        lastAppliedSampleVersion_ = 0;
        audible_.store(false, std::memory_order_relaxed);
    }

    void setEnabled(bool enabled) {
        enabled_.store(enabled, std::memory_order_relaxed);
    }

    bool isEnabled() const {
        return enabled_.load(std::memory_order_relaxed);
    }

    bool isAudible() const {
        return audible_.load(std::memory_order_relaxed) || enabled_.load(std::memory_order_relaxed);
    }

    // Accepts any musical key string (e.g. "C", "G", "Eb", "F#m", "Am").
    // Returns true if the key string was parsed to a valid pitch class.
    bool setKey(const std::string& keyName) {
        auto pc = parseKeyToPitchClass(keyName);
        if (!pc.has_value()) return false;
        setPitchClass(*pc);
        return true;
    }

    void setPitchClass(int pitchClass) {
        int norm = pitchClass % 12;
        if (norm < 0) norm += 12;
        targetPitchClass_.store(norm, std::memory_order_relaxed);
    }

    int getPitchClass() const {
        return targetPitchClass_.load(std::memory_order_relaxed);
    }

    std::string getKeyName() const {
        return pitchClassToPadKeyName(getPitchClass());
    }

    void setGain(float gain) {
        targetGain_.store(std::clamp(gain, 0.0f, 1.5f), std::memory_order_relaxed);
    }

    float getGain() const {
        return targetGain_.load(std::memory_order_relaxed);
    }

    // Tone brightness in [0.0 (dark warm) .. 1.0 (open bright)]
    void setTone(float tone01) {
        targetTone_.store(std::clamp(tone01, 0.0f, 1.0f), std::memory_order_relaxed);
    }

    float getTone() const {
        return targetTone_.load(std::memory_order_relaxed);
    }

    void setPreset(AmbientPadPreset preset) {
        targetPreset_.store(static_cast<int>(preset), std::memory_order_relaxed);
    }

    AmbientPadPreset getPreset() const {
        return clampAmbientPadPreset(targetPreset_.load(std::memory_order_relaxed));
    }

    // Assigns a prepared stereo custom pad buffer for real-time looped playback (with crossfade).
    void setCustomSampleBuffer(std::shared_ptr<const AmbientPadSampleBuffer> buf) {
        if (!buf || !buf->isValid()) {
            clearCustomSample();
            return;
        }
        const uint64_t nextVer = sampleVersionCounter_.fetch_add(1, std::memory_order_relaxed) + 1;
        {
            std::lock_guard<std::mutex> lock(sampleMutex_);
            pendingSample_ = std::move(buf);
        }
        pendingSampleVersion_.store(nextVer, std::memory_order_release);
        useCustomSample_.store(true, std::memory_order_release);
    }

    void clearCustomSample() {
        useCustomSample_.store(false, std::memory_order_release);
        std::lock_guard<std::mutex> lock(sampleMutex_);
        pendingSample_.reset();
    }

    bool isUsingCustomSample() const {
        return useCustomSample_.load(std::memory_order_acquire);
    }

    // Fade / crossfade duration in seconds (clamped to [0.25 .. 8.0])
    void setFadeSeconds(float seconds) {
        fadeSeconds_.store(std::clamp(seconds, 0.25f, 8.0f), std::memory_order_relaxed);
    }

    float getFadeSeconds() const {
        return fadeSeconds_.load(std::memory_order_relaxed);
    }

    // Channel routing (0-indexed output channel; defaults to Ch 2 = index 1 mono to match Tracks R)
    void setOutputRouting(int channelZeroIdx, bool stereo) {
        outputChannel_.store(std::max(0, channelZeroIdx), std::memory_order_relaxed);
        stereoOutput_.store(stereo, std::memory_order_relaxed);
    }

    int getOutputChannel() const {
        return outputChannel_.load(std::memory_order_relaxed);
    }

    bool isStereoOutput() const {
        return stereoOutput_.load(std::memory_order_relaxed);
    }

    // Renders stereo pad samples and mixes them (scaled by externalGainScale) into outLeft / outRight.
    // Pass outRight == nullptr (or outRight == outLeft) for clean mono summing into outLeft.
    // Returns true if any non-silent audio was mixed.
    bool renderAdd(float* outLeft,
                   float* outRight,
                   int numSamples,
                   float externalGainScale = 1.0f) {
        if (numSamples <= 0 || outLeft == nullptr) {
            return false;
        }

        const bool wantOn = enabled_.load(std::memory_order_relaxed);
        if (!wantOn && masterEnv_ <= 1e-5f) {
            masterEnv_ = 0.0f;
            audible_.store(false, std::memory_order_relaxed);
            return false;
        }

        const double sr = std::max(8000.0, sampleRate_.load(std::memory_order_relaxed));
        const float srF = static_cast<float>(sr);
        const int reqPc = targetPitchClass_.load(std::memory_order_relaxed);
        const int reqPreset = targetPreset_.load(std::memory_order_relaxed);
        const bool wantSample = useCustomSample_.load(std::memory_order_acquire);
        const uint64_t reqSampleVer = pendingSampleVersion_.load(std::memory_order_acquire);
        const float goalGain = targetGain_.load(std::memory_order_relaxed);
        const float goalTone = targetTone_.load(std::memory_order_relaxed);
        const double fadeSec = static_cast<double>(std::clamp(fadeSeconds_.load(std::memory_order_relaxed), 0.25f, 8.0f));

        auto acquirePendingSample = [&]() -> std::shared_ptr<const AmbientPadSampleBuffer> {
            std::unique_lock<std::mutex> lock(sampleMutex_, std::try_to_lock);
            if (!lock.owns_lock()) return nullptr;
            return pendingSample_;
        };

        // Initialize active slot on first wake from silence (no crossfade needed when silent)
        if (masterEnv_ <= 1e-5f && wantOn) {
            activeSlot_ = 0;
            bool configuredSample = false;
            if (wantSample) {
                if (auto buf = acquirePendingSample(); buf && buf->isValid()) {
                    slots_[0].configureSample(std::move(buf), sr);
                    slots_[0].active = true;
                    lastAppliedIsSample_ = true;
                    lastAppliedSampleVersion_ = reqSampleVer;
                    configuredSample = true;
                }
            }
            if (!configuredSample) {
                slots_[0].configureSynth(reqPc, clampAmbientPadPreset(reqPreset), sr);
                slots_[0].active = true;
                lastAppliedIsSample_ = false;
            }
            slots_[1].active = false;
            crossfadeProgress_ = 1.0;
            lastAppliedPitchClass_ = reqPc;
            lastAppliedPreset_ = reqPreset;
        } else {
            const bool needSampleSwap = wantSample && (!lastAppliedIsSample_ || reqSampleVer != lastAppliedSampleVersion_);
            const bool needSynthSwap = !wantSample && (lastAppliedIsSample_ || reqPc != lastAppliedPitchClass_ || reqPreset != lastAppliedPreset_);
            if (needSampleSwap) {
                if (auto buf = acquirePendingSample(); buf && buf->isValid()) {
                    const int nextSlot = 1 - activeSlot_;
                    slots_[static_cast<size_t>(nextSlot)].configureSample(std::move(buf), sr);
                    slots_[static_cast<size_t>(nextSlot)].active = true;
                    activeSlot_ = nextSlot;
                    crossfadeProgress_ = 0.0;
                    lastAppliedIsSample_ = true;
                    lastAppliedSampleVersion_ = reqSampleVer;
                    lastAppliedPitchClass_ = reqPc;
                    lastAppliedPreset_ = reqPreset;
                }
            } else if (needSynthSwap) {
                const int nextSlot = 1 - activeSlot_;
                slots_[static_cast<size_t>(nextSlot)].configureSynth(reqPc, clampAmbientPadPreset(reqPreset), sr);
                slots_[static_cast<size_t>(nextSlot)].active = true;
                activeSlot_ = nextSlot;
                crossfadeProgress_ = 0.0;
                lastAppliedIsSample_ = false;
                lastAppliedPitchClass_ = reqPc;
                lastAppliedPreset_ = reqPreset;
            }
        }

        const float envStep = static_cast<float>(1.0 / std::max(1.0, fadeSec * sr));
        const double xfadeStep = 1.0 / std::max(1.0, fadeSec * sr);
        const float paramCoeff = 1.0f - std::exp(-1.0f / (0.040f * srF)); // 40ms zipper-free smoothing
        const bool monoMode = (outRight == nullptr || outRight == outLeft);

        constexpr double kHalfPi = 1.57079632679489661923;
        constexpr float kPi = 3.14159265358979323846f;
        // Balanced headroom so at 0 dB fader the pad sits warmly around -14..-11 dBFS
        constexpr float kBaseHeadroom = 0.24f;

        const int curIdx = activeSlot_;
        const int prevIdx = 1 - activeSlot_;

        for (int i = 0; i < numSamples; ++i) {
            if (wantOn) {
                masterEnv_ = std::min(1.0f, masterEnv_ + envStep);
            } else {
                masterEnv_ = std::max(0.0f, masterEnv_ - envStep);
            }

            smoothedGain_ += (goalGain - smoothedGain_) * paramCoeff;
            smoothedTone_ += (goalTone - smoothedTone_) * paramCoeff;

            // Smooth S-curve envelope for musical swell in & release out
            const float shapedEnv = masterEnv_ * masterEnv_ * (3.0f - 2.0f * masterEnv_);

            float sampleL = 0.0f;
            float sampleR = 0.0f;

            if (crossfadeProgress_ < 1.0 && slots_[static_cast<size_t>(prevIdx)].active) {
                crossfadeProgress_ = std::min(1.0, crossfadeProgress_ + xfadeStep);
                const float gNew = static_cast<float>(std::sin(crossfadeProgress_ * kHalfPi));
                const float gOld = static_cast<float>(std::cos(crossfadeProgress_ * kHalfPi));

                float nL = 0.0f, nR = 0.0f;
                float oL = 0.0f, oR = 0.0f;
                slots_[static_cast<size_t>(curIdx)].tick(smoothedTone_, srF, kPi, nL, nR);
                slots_[static_cast<size_t>(prevIdx)].tick(smoothedTone_, srF, kPi, oL, oR);
                sampleL = nL * gNew + oL * gOld;
                sampleR = nR * gNew + oR * gOld;

                if (crossfadeProgress_ >= 1.0) {
                    slots_[static_cast<size_t>(prevIdx)].active = false;
                    slots_[static_cast<size_t>(prevIdx)].sampleBuf.reset();
                }
            } else {
                slots_[static_cast<size_t>(curIdx)].tick(smoothedTone_, srF, kPi, sampleL, sampleR);
            }

            const float totalGain = shapedEnv * smoothedGain_ * kBaseHeadroom * externalGainScale;
            if (monoMode) {
                outLeft[i] += 0.70710678f * (sampleL + sampleR) * totalGain;
            } else {
                outLeft[i] += sampleL * totalGain;
                outRight[i] += sampleR * totalGain;
            }
        }

        const bool stillAudible = wantOn || (masterEnv_ > 1e-5f);
        audible_.store(stillAudible, std::memory_order_relaxed);
        return true;
    }

    // Maps pitch class [0..11] into the warm midrange root register F2 (MIDI 41) .. E3 (MIDI 52).
    static int pitchClassToRootMidiNote(int pc) {
        int norm = pc % 12;
        if (norm < 0) norm += 12;
        return (norm >= 5) ? (36 + norm) : (48 + norm);
    }

    static double midiNoteToHz(double midiNote) {
        return 440.0 * std::pow(2.0, (midiNote - 69.0) / 12.0);
    }

private:
    struct VoiceSlot {
        bool active = false;
        bool isSample = false;
        int pitchClass = 0;
        AmbientPadPreset preset = AmbientPadPreset::Warm;

        // Custom audio sample playback state
        std::shared_ptr<const AmbientPadSampleBuffer> sampleBuf;
        int samplePos = 0;

        // Per-layer stereo oscillator pair phases & phase increments
        std::array<double, kNumLayers> phaseL{};
        std::array<double, kNumLayers> phaseR{};
        std::array<double, kNumLayers> incL{};
        std::array<double, kNumLayers> incR{};
        std::array<float, kNumLayers> layerAmp{};

        // Slow organic LFOs for filter breathing & harmonic movement
        double lfoFilterPhase = 0.0;
        double lfoFilterInc = 0.0;
        double lfoMotionPhase = 0.0;
        double lfoMotionInc = 0.0;
        double lfoShimmerPhase = 0.0;
        double lfoShimmerInc = 0.0;

        // 2-pole stereo State Variable Filter state (low-pass)
        float lpL = 0.0f, bpL = 0.0f;
        float lpR = 0.0f, bpR = 0.0f;
        // Gentle DC / sub-rumble blocker (high-pass at ~32 Hz)
        float hpPrevInL = 0.0f, hpPrevOutL = 0.0f;
        float hpPrevInR = 0.0f, hpPrevOutR = 0.0f;
        float hpR = 0.995f;

        void resetPhases() {
            static constexpr double kInitL[kNumLayers] = { 0.03, 0.19, 0.41, 0.67, 0.83 };
            static constexpr double kInitR[kNumLayers] = { 0.27, 0.53, 0.71, 0.11, 0.37 };
            for (int i = 0; i < kNumLayers; ++i) {
                phaseL[static_cast<size_t>(i)] = kInitL[i];
                phaseR[static_cast<size_t>(i)] = kInitR[i];
            }
            lfoFilterPhase = 0.12;
            lfoMotionPhase = 0.48;
            lfoShimmerPhase = 0.77;
        }

        void resetFilter() {
            lpL = bpL = 0.0f;
            lpR = bpR = 0.0f;
            hpPrevInL = hpPrevOutL = 0.0f;
            hpPrevInR = hpPrevOutR = 0.0f;
        }

        void configureSample(std::shared_ptr<const AmbientPadSampleBuffer> buf, double sr) {
            isSample = true;
            sampleBuf = std::move(buf);
            samplePos = 0;
            resetFilter();
            hpR = std::exp(-2.0f * 3.14159265f * 28.0f / static_cast<float>(std::max(8000.0, sr)));
        }

        void configureSynth(int pc, AmbientPadPreset p, double sr) {
            isSample = false;
            sampleBuf.reset();
            samplePos = 0;
            pitchClass = pc;
            preset = p;
            resetPhases();
            resetFilter();

            const int rootMidi = pitchClassToRootMidiNote(pc);
            const double semitones[kNumLayers] = {
                -12.0,
                0.0,
                7.0,
                12.0,
                (p == AmbientPadPreset::Shimmer) ? 24.0 : 19.0
            };

            const double detuneCents[kNumLayers] = { 2.5, 5.5, 7.0, 8.5, 10.5 };

            if (p == AmbientPadPreset::Shimmer) {
                layerAmp = { 0.22f, 0.36f, 0.28f, 0.30f, 0.26f };
            } else if (p == AmbientPadPreset::Deep) {
                layerAmp = { 0.48f, 0.42f, 0.24f, 0.14f, 0.06f };
            } else {
                layerAmp = { 0.32f, 0.44f, 0.30f, 0.24f, 0.12f };
            }

            const double invSr = 1.0 / std::max(8000.0, sr);
            for (int i = 0; i < kNumLayers; ++i) {
                const double midi = static_cast<double>(rootMidi) + semitones[i];
                const double detL = -detuneCents[i] / 100.0;
                const double detR = +detuneCents[i] / 100.0;
                incL[static_cast<size_t>(i)] = midiNoteToHz(midi + detL) * invSr;
                incR[static_cast<size_t>(i)] = midiNoteToHz(midi + detR) * invSr;
            }

            lfoFilterInc = 0.09 * invSr;
            lfoMotionInc = 0.145 * invSr;
            lfoShimmerInc = 0.065 * invSr;
            hpR = std::exp(-2.0f * 3.14159265f * 32.0f / static_cast<float>(std::max(8000.0, sr)));
        }

        static inline float warmWave(double phase01, bool extraHarmonics) {
            constexpr double kTwoPi = 6.28318530717958647692;
            const double a = phase01 * kTwoPi;
            const float s1 = static_cast<float>(std::sin(a));
            const float s2 = static_cast<float>(std::sin(2.0 * a));
            if (extraHarmonics) {
                const float s3 = static_cast<float>(std::sin(3.0 * a));
                return 0.62f * s1 + 0.26f * s2 + 0.12f * s3;
            }
            return 0.78f * s1 + 0.22f * s2;
        }

        inline void tickSample(float tone01, float srF, float kPi, float& outL, float& outR) {
            if (!sampleBuf || !sampleBuf->isValid()) {
                outL = outR = 0.0f;
                return;
            }

            const int N = sampleBuf->numFrames();
            const int ls = std::clamp(sampleBuf->loopStart, 0, std::max(0, N - 2));
            const int xf = std::clamp(sampleBuf->loopXfadeLen, 0, std::max(0, (N - ls) / 2));
            const int fadeStart = N - xf;

            if (samplePos >= N || samplePos < 0) {
                samplePos = ls;
            }

            float rawL = 0.0f;
            float rawR = 0.0f;
            if (xf > 0 && samplePos >= fadeStart) {
                const int k = samplePos - fadeStart;
                const int inIdx = std::min(N - 1, ls + k);
                constexpr float kHalfPiF = 1.5707963267948966f;
                const float frac = (static_cast<float>(k) + 0.5f) / static_cast<float>(xf);
                const float gOut = std::cos(frac * kHalfPiF);
                const float gIn = std::sin(frac * kHalfPiF);
                rawL = sampleBuf->left[static_cast<size_t>(samplePos)] * gOut +
                       sampleBuf->left[static_cast<size_t>(inIdx)] * gIn;
                rawR = sampleBuf->right[static_cast<size_t>(samplePos)] * gOut +
                       sampleBuf->right[static_cast<size_t>(inIdx)] * gIn;
            } else {
                rawL = sampleBuf->left[static_cast<size_t>(samplePos)];
                rawR = sampleBuf->right[static_cast<size_t>(samplePos)];
            }

            ++samplePos;
            if (samplePos >= N) {
                samplePos = (xf > 0) ? std::min(N - 1, ls + xf) : ls;
            }

            // Match typical pre-recorded pad headroom (~2.6x * kBaseHeadroom(0.24) = ~0.625 unity)
            constexpr float kSampleGainMatch = 2.6f;
            rawL *= kSampleGainMatch;
            rawR *= kSampleGainMatch;

            // Tone filter for custom samples: full transparent pass at Tone >= 0.95, warm LP below
            if (tone01 >= 0.95f) {
                outL = rawL;
                outR = rawR;
                return;
            }

            const float cutoff = std::clamp(300.0f * std::pow(45.0f, tone01), 160.0f, std::min(14000.0f, srF * 0.24f));
            const float f = std::clamp(2.0f * std::sin(kPi * cutoff / srF), 0.001f, 0.92f);
            constexpr float q = 1.15f; // Smooth Butterworth-like damping (no resonant peak)

            const float hpL = rawL - lpL - q * bpL;
            bpL += f * hpL;
            lpL += f * bpL;

            const float hpRIn = rawR - lpR - q * bpR;
            bpR += f * hpRIn;
            lpR += f * bpR;

            outL = lpL;
            outR = lpR;
        }

        inline void tick(float tone01, float srF, float kPi, float& outL, float& outR) {
            if (isSample) {
                tickSample(tone01, srF, kPi, outL, outR);
                return;
            }

            constexpr double kTwoPi = 6.28318530717958647692;
            lfoFilterPhase += lfoFilterInc;
            if (lfoFilterPhase >= 1.0) lfoFilterPhase -= 1.0;
            lfoMotionPhase += lfoMotionInc;
            if (lfoMotionPhase >= 1.0) lfoMotionPhase -= 1.0;
            lfoShimmerPhase += lfoShimmerInc;
            if (lfoShimmerPhase >= 1.0) lfoShimmerPhase -= 1.0;

            const float fMod = 1.0f + 0.18f * static_cast<float>(std::sin(lfoFilterPhase * kTwoPi));
            const float motionSin = static_cast<float>(std::sin(lfoMotionPhase * kTwoPi));
            const float shimmerSwell = 0.65f + 0.35f * static_cast<float>(std::sin(lfoShimmerPhase * kTwoPi));

            float sumL = 0.0f;
            float sumR = 0.0f;

            for (int i = 0; i < kNumLayers; ++i) {
                const size_t idx = static_cast<size_t>(i);
                phaseL[idx] += incL[idx];
                if (phaseL[idx] >= 1.0) phaseL[idx] -= 1.0;
                phaseR[idx] += incR[idx];
                if (phaseR[idx] >= 1.0) phaseR[idx] -= 1.0;

                float amp = layerAmp[idx];
                if (i == 2) amp *= (0.90f + 0.10f * motionSin);
                if (i == 3) amp *= (0.90f - 0.10f * motionSin);
                if (i == 4) amp *= shimmerSwell;

                const bool rich = (i >= 1 && i <= 3) && (preset != AmbientPadPreset::Deep);
                sumL += warmWave(phaseL[idx], rich) * amp;
                sumR += warmWave(phaseR[idx], rich) * amp;
            }

            const float baseCutoffHz = 260.0f * std::pow(11.5f, tone01);
            float presetScale = 1.0f;
            if (preset == AmbientPadPreset::Deep) presetScale = 0.65f;
            else if (preset == AmbientPadPreset::Shimmer) presetScale = 1.35f;

            const float cutoff = std::clamp(baseCutoffHz * presetScale * fMod, 120.0f, std::min(6500.0f, srF * 0.22f));
            const float f = std::clamp(2.0f * std::sin(kPi * cutoff / srF), 0.001f, 0.85f);
            constexpr float q = 0.88f;

            const float hpL = sumL - lpL - q * bpL;
            bpL += f * hpL;
            lpL += f * bpL;

            const float hpRIn = sumR - lpR - q * bpR;
            bpR += f * hpRIn;
            lpR += f * bpR;

            const float yL = lpL - hpPrevInL + hpR * hpPrevOutL;
            hpPrevInL = lpL;
            hpPrevOutL = yL;

            const float yR = lpR - hpPrevInR + hpR * hpPrevOutR;
            hpPrevInR = lpR;
            hpPrevOutR = yR;

            outL = yL;
            outR = yR;
        }
    };

    std::array<VoiceSlot, 2> slots_{};
    int activeSlot_ = 0;
    double crossfadeProgress_ = 1.0;
    float masterEnv_ = 0.0f;
    float smoothedGain_ = 0.65f;
    float smoothedTone_ = 0.45f;
    int lastAppliedPitchClass_ = 0;
    int lastAppliedPreset_ = 0;
    bool lastAppliedIsSample_ = false;
    uint64_t lastAppliedSampleVersion_ = 0;

    std::mutex sampleMutex_;
    std::shared_ptr<const AmbientPadSampleBuffer> pendingSample_;
    std::atomic<uint64_t> sampleVersionCounter_{0};
    std::atomic<uint64_t> pendingSampleVersion_{0};
    std::atomic<bool> useCustomSample_{false};

    std::atomic<double> sampleRate_{44100.0};
    std::atomic<bool> enabled_{false};
    std::atomic<bool> audible_{false};
    std::atomic<int> targetPitchClass_{0};
    std::atomic<float> targetGain_{0.65f};
    std::atomic<float> targetTone_{0.45f};
    std::atomic<int> targetPreset_{0};
    std::atomic<float> fadeSeconds_{3.0f};
    std::atomic<int> outputChannel_{1};      // Default Ch 2 (Right) matching default Tracks R split routing
    std::atomic<bool> stereoOutput_{false};  // Default mono sum on Ch 2 (matches Tracks R until changed)
};

} // namespace tracks
