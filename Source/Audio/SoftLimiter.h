#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace tracks {

// Zero-latency, per-channel transparent brickwall soft limiter for live PA/IEM outputs.
//
// Design:
// - Strictly bit-transparent (gain = 1.0, zero harmonic coloration) for nominal signals
//   at or below `kThreshold` (0.85 / -1.4 dBFS).
// - Smooth per-channel peak envelope follower (0.15 ms attack, 60 ms release) gently rides
//   down sustained hot mixes without cross-channel ducking (so Click/Guide on L never ducks
//   backing tracks on R, and vice versa).
// - C1-continuous asymptotic soft-knee safety ceiling (`kCeiling = 0.96` / -0.35 dBFS) catches
//   instantaneous transients smoothly without hard-clipping flat tops or harsh odd harmonics,
//   and sanitizes any non-finite (NaN/Inf) samples safely to 0.0.
class SoftLimiter {
public:
    static constexpr int kMaxChannels = 32;
    static constexpr float kThreshold = 0.85f;
    static constexpr float kCeiling = 0.96f;
    static constexpr float kHeadroom = kCeiling - kThreshold; // 0.11f

    SoftLimiter() {
        prepare(44100.0);
    }

    void prepare(double sampleRate) {
        const double sr = (sampleRate > 1.0) ? sampleRate : 44100.0;
        // 0.15 ms fast attack, 60 ms smooth musical release
        attackCoeff_ = static_cast<float>(std::exp(-1.0 / (0.00015 * sr)));
        releaseCoeff_ = static_cast<float>(std::exp(-1.0 / (0.060 * sr)));
        reset();
    }

    void reset() {
        envelopes_.fill(0.0f);
        lastGainReduction_.fill(1.0f);
    }

    // Soft-limit `numSamples` in-place for hardware output channel `channelIndex`.
    void processChannel(int channelIndex, float* samples, int numSamples) noexcept {
        if (!samples || numSamples <= 0) return;

        const bool trackState = (channelIndex >= 0 && channelIndex < kMaxChannels);
        float env = trackState ? envelopes_[static_cast<size_t>(channelIndex)] : 0.0f;
        float minGain = 1.0f;
        const float atk = attackCoeff_;
        const float rel = releaseCoeff_;

        for (int i = 0; i < numSamples; ++i) {
            float x = samples[i];
            if (!std::isfinite(x)) {
                x = 0.0f;
            }

            const float absX = std::abs(x);
            if (absX > env) {
                env = absX + atk * (env - absX);
            } else {
                env = absX + rel * (env - absX);
            }

            float gain = 1.0f;
            if (env > kThreshold) {
                // Smoothly pull sustained hot levels toward the soft-knee ceiling
                const float excess = env - kThreshold;
                const float targetLevel = kThreshold + kHeadroom * (excess / (excess + kHeadroom));
                gain = targetLevel / env;
                if (gain < minGain) minGain = gain;
            }

            float y = x * gain;

            // C1-continuous brickwall soft-knee safety ceiling for ultra-fast 1-sample transients
            const float absY = std::abs(y);
            if (absY > kThreshold) {
                const float excessY = absY - kThreshold;
                const float limitedAbs = kThreshold + kHeadroom * (excessY / (excessY + kHeadroom));
                y = (y >= 0.0f) ? limitedAbs : -limitedAbs;
            }

            samples[i] = y;
        }

        if (trackState) {
            // Flush subnormals to zero
            envelopes_[static_cast<size_t>(channelIndex)] = (env > 1e-12f) ? env : 0.0f;
            lastGainReduction_[static_cast<size_t>(channelIndex)] = minGain;
        }
    }

    float getLastGainReduction(int channelIndex) const noexcept {
        if (channelIndex < 0 || channelIndex >= kMaxChannels) return 1.0f;
        return lastGainReduction_[static_cast<size_t>(channelIndex)];
    }

private:
    float attackCoeff_ = 0.85f;
    float releaseCoeff_ = 0.9996f;
    std::array<float, kMaxChannels> envelopes_{};
    std::array<float, kMaxChannels> lastGainReduction_{};
};

} // namespace tracks
