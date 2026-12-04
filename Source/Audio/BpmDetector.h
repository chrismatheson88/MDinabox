#pragma once

#include "../Services/AudioAttachmentService.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <numeric>
#include <string>
#include <vector>

namespace tracks {

struct BpmDetectionResult {
    int bpm = 0;               // 0 when detection failed or audio was silent/too short
    double confidence = 0.0;   // 0.0 .. 1.0
    std::string sourceStemName;
};

class BpmDetector {
public:
    static constexpr double kMaxAnalyzeSeconds = 90.0;
    static constexpr double kMinAnalyzeSeconds = 3.0;

    static BpmDetectionResult detectFromOnsetEnvelope(const std::vector<float>& rawFlux, double framesPerSecond) {
        BpmDetectionResult result;
        if (framesPerSecond <= 10.0 || rawFlux.size() < static_cast<size_t>(framesPerSecond * kMinAnalyzeSeconds)) {
            return result;
        }

        const size_t n = rawFlux.size();

        // Subtract local ~200ms moving average & half-wave rectify to isolate sharp beat transients
        const int halfWin = std::max(2, static_cast<int>(std::llround(framesPerSecond * 0.10)));
        std::vector<double> prefix(n + 1, 0.0);
        for (size_t i = 0; i < n; ++i) {
            prefix[i + 1] = prefix[i] + static_cast<double>(rawFlux[i]);
        }

        std::vector<double> onset(n, 0.0);
        double energySum = 0.0;
        for (size_t i = 0; i < n; ++i) {
            const size_t lo = (i > static_cast<size_t>(halfWin)) ? (i - static_cast<size_t>(halfWin)) : 0;
            const size_t hi = std::min(n, i + static_cast<size_t>(halfWin) + 1);
            const double localMean = (prefix[hi] - prefix[lo]) / static_cast<double>(std::max<size_t>(1, hi - lo));
            const double v = std::max(0.0, static_cast<double>(rawFlux[i]) - localMean);
            onset[i] = v;
            energySum += v * v;
        }

        if (energySum < 1e-9) {
            return result;
        }

        // Autocorrelation over lags covering up to 4 beats at 60 BPM (~4.0s)
        const int maxLag = std::min(static_cast<int>(n / 2),
                                    static_cast<int>(std::ceil(framesPerSecond * 4.2)));
        const int minLag = std::max(1, static_cast<int>(std::floor(framesPerSecond * 60.0 / 220.0)));
        if (maxLag <= minLag + 4) {
            return result;
        }

        std::vector<double> ac(static_cast<size_t>(maxLag + 1), 0.0);
        for (int lag = minLag; lag <= maxLag; ++lag) {
            double sum = 0.0;
            const size_t count = n - static_cast<size_t>(lag);
            for (size_t i = 0; i < count; ++i) {
                sum += onset[i] * onset[i + static_cast<size_t>(lag)];
            }
            ac[static_cast<size_t>(lag)] = sum / static_cast<double>(count);
        }

        auto sampleAc = [&](double lag) -> double {
            if (lag < static_cast<double>(minLag) || lag >= static_cast<double>(maxLag)) {
                return 0.0;
            }
            const int i0 = static_cast<int>(std::floor(lag));
            const int i1 = std::min(maxLag, i0 + 1);
            const double frac = lag - static_cast<double>(i0);
            return ac[static_cast<size_t>(i0)] * (1.0 - frac) + ac[static_cast<size_t>(i1)] * frac;
        };

        // Score integer BPM candidates in [60, 180] using harmonic beat/bar comb + mild perceptual prior
        int bestBpm = 0;
        double bestScore = 0.0;
        double scoreSum = 0.0;
        int scoreCount = 0;

        for (int bpm = 60; bpm <= 180; ++bpm) {
            const double lag1 = framesPerSecond * 60.0 / static_cast<double>(bpm);
            const double c1 = sampleAc(lag1);
            const double c2 = sampleAc(lag1 * 2.0);
            const double c3 = sampleAc(lag1 * 3.0);
            const double c4 = sampleAc(lag1 * 4.0);
            double rawScore = c1 + 0.55 * c2 + 0.25 * c3 + 0.30 * c4;

            // Gentle prior centered around 115 BPM (sigma = 55 BPM) to resolve 2x / 0.5x octave ties
            const double diff = (static_cast<double>(bpm) - 115.0) / 55.0;
            const double prior = 0.85 + 0.15 * std::exp(-0.5 * diff * diff);
            const double score = rawScore * prior;

            scoreSum += score;
            ++scoreCount;
            if (score > bestScore) {
                bestScore = score;
                bestBpm = bpm;
            }
        }

        if (bestBpm <= 0 || bestScore <= 1e-12 || scoreCount <= 0) {
            return result;
        }

        // Resolve half-time octave ambiguity (common when Kick on 1&3 and Snare on 2&4 make the
        // 2-beat period slightly stronger than the 1-beat period): if there is a strong pulse
        // directly at 2x BPM (half the lag), promote to the true beat tempo.
        if (bestBpm <= 90 && bestBpm * 2 <= 180) {
            const double curLag = framesPerSecond * 60.0 / static_cast<double>(bestBpm);
            const double dblLag = curLag * 0.5;
            const double curPeak = sampleAc(curLag);
            const double dblPeak = sampleAc(dblLag);
            if (curPeak > 1e-12 && dblPeak >= 0.55 * curPeak) {
                bestBpm *= 2;
            }
        }

        const double meanScore = scoreSum / static_cast<double>(scoreCount);
        const double ratio = (meanScore > 1e-12) ? (bestScore / meanScore) : 0.0;
        result.bpm = bestBpm;
        result.confidence = std::clamp((ratio - 1.2) / 3.5, 0.0, 1.0);
        return result;
    }

    static BpmDetectionResult detectFromMonoSamples(const float* samples, size_t numSamples, double sampleRate) {
        BpmDetectionResult result;
        if (!samples || numSamples == 0 || sampleRate < 8000.0) {
            return result;
        }

        const size_t maxSamples = std::min(numSamples, static_cast<size_t>(std::llround(sampleRate * kMaxAnalyzeSeconds)));
        const int hop = std::max(1, static_cast<int>(std::llround(sampleRate / 100.0)));
        const double fps = sampleRate / static_cast<double>(hop);

        // Simple 1-pole low-pass at ~220 Hz to separate kick/bass transients from snare/strum transients
        const double alpha = 1.0 - std::exp(-2.0 * 3.14159265358979323846 * 220.0 / sampleRate);
        double lpState = 0.0;
        double prevLogLow = 0.0;
        double prevLogHigh = 0.0;

        std::vector<float> flux;
        flux.reserve(maxSamples / static_cast<size_t>(hop) + 1);

        for (size_t pos = 0; pos + static_cast<size_t>(hop) <= maxSamples; pos += static_cast<size_t>(hop)) {
            double lowSq = 0.0;
            double highSq = 0.0;
            for (int i = 0; i < hop; ++i) {
                const double x = static_cast<double>(samples[pos + static_cast<size_t>(i)]);
                lpState += alpha * (x - lpState);
                const double hi = x - lpState;
                lowSq += lpState * lpState;
                highSq += hi * hi;
            }
            const double lowRms = std::sqrt(lowSq / static_cast<double>(hop));
            const double highRms = std::sqrt(highSq / static_cast<double>(hop));
            const double logLow = std::log1p(25.0 * lowRms);
            const double logHigh = std::log1p(25.0 * highRms);
            const double fLow = std::max(0.0, logLow - prevLogLow);
            const double fHigh = std::max(0.0, logHigh - prevLogHigh);
            prevLogLow = logLow;
            prevLogHigh = logHigh;
            flux.push_back(static_cast<float>(1.4 * fLow + fHigh));
        }

        return detectFromOnsetEnvelope(flux, fps);
    }

    static BpmDetectionResult detectFromAudioFiles(const std::vector<std::string>& filePaths) {
        BpmDetectionResult result;
        if (filePaths.empty()) return result;

        // Prefer Drums/Percussion stem if available (sharpest transients + fastest scan)
        std::string chosenPath;
        std::string chosenStem;
        auto toLower = [](std::string s) {
            std::transform(s.begin(), s.end(), s.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return s;
        };

        for (const auto& rawPath : filePaths) {
            if (rawPath.empty()) continue;
            const std::string resolved = AudioAttachmentService::resolveTrackPath(rawPath);
            std::string stem = std::filesystem::path(resolved).stem().string();
            std::string low = toLower(stem);
            if (low.find("drum") != std::string::npos || low.find("perc") != std::string::npos ||
                low.find("click") != std::string::npos || low.find("loop") != std::string::npos) {
                chosenPath = resolved;
                chosenStem = stem;
                break;
            }
        }

        juce::AudioFormatManager fm;
        fm.registerBasicFormats();

        auto analyzeSingleFile = [&](const std::string& path, const std::string& stemName) -> BpmDetectionResult {
            juce::File file(path);
            if (!file.existsAsFile()) return {};
            std::unique_ptr<juce::AudioFormatReader> reader(fm.createReaderFor(file));
            if (!reader || reader->sampleRate < 8000.0 || reader->lengthInSamples <= 0) return {};

            const double sr = reader->sampleRate;
            const int64_t totalToRead = std::min<int64_t>(
                reader->lengthInSamples,
                static_cast<int64_t>(std::llround(sr * kMaxAnalyzeSeconds)));
            if (totalToRead < static_cast<int64_t>(sr * kMinAnalyzeSeconds)) return {};

            const int hop = std::max(1, static_cast<int>(std::llround(sr / 100.0)));
            const double fps = sr / static_cast<double>(hop);
            const double alpha = 1.0 - std::exp(-2.0 * 3.14159265358979323846 * 220.0 / sr);

            double lpState = 0.0;
            double prevLogLow = 0.0;
            double prevLogHigh = 0.0;
            double lowSq = 0.0;
            double highSq = 0.0;
            int hopCursor = 0;

            std::vector<float> flux;
            flux.reserve(static_cast<size_t>(totalToRead / hop) + 2);

            constexpr int kBlockSamples = 65536;
            const int numCh = std::min(2, static_cast<int>(reader->numChannels));
            juce::AudioBuffer<float> buf(numCh, kBlockSamples);

            int64_t pos = 0;
            while (pos < totalToRead) {
                const int nRead = static_cast<int>(std::min<int64_t>(kBlockSamples, totalToRead - pos));
                buf.clear(0, nRead);
                if (!reader->read(&buf, 0, nRead, pos, true, numCh >= 2)) break;

                const float* L = buf.getReadPointer(0);
                const float* R = (numCh >= 2) ? buf.getReadPointer(1) : nullptr;
                for (int i = 0; i < nRead; ++i) {
                    const double x = R ? (0.5 * (static_cast<double>(L[i]) + static_cast<double>(R[i])))
                                       : static_cast<double>(L[i]);
                    lpState += alpha * (x - lpState);
                    const double hi = x - lpState;
                    lowSq += lpState * lpState;
                    highSq += hi * hi;
                    if (++hopCursor >= hop) {
                        const double lowRms = std::sqrt(lowSq / static_cast<double>(hop));
                        const double highRms = std::sqrt(highSq / static_cast<double>(hop));
                        const double logLow = std::log1p(25.0 * lowRms);
                        const double logHigh = std::log1p(25.0 * highRms);
                        const double fLow = std::max(0.0, logLow - prevLogLow);
                        const double fHigh = std::max(0.0, logHigh - prevLogHigh);
                        prevLogLow = logLow;
                        prevLogHigh = logHigh;
                        flux.push_back(static_cast<float>(1.4 * fLow + fHigh));
                        lowSq = 0.0;
                        highSq = 0.0;
                        hopCursor = 0;
                    }
                }
                pos += nRead;
            }

            auto res = detectFromOnsetEnvelope(flux, fps);
            res.sourceStemName = stemName;
            return res;
        };

        if (!chosenPath.empty()) {
            auto drumRes = analyzeSingleFile(chosenPath, chosenStem);
            if (drumRes.bpm > 0 && drumRes.confidence >= 0.12) {
                return drumRes;
            }
        }

        // Otherwise analyze the first readable stems and pick the highest-confidence rhythmic stem
        BpmDetectionResult best;
        int checked = 0;
        for (const auto& rawPath : filePaths) {
            if (rawPath.empty() || checked >= 4) continue;
            const std::string resolved = AudioAttachmentService::resolveTrackPath(rawPath);
            std::string stem = std::filesystem::path(resolved).stem().string();
            auto res = analyzeSingleFile(resolved, stem);
            ++checked;
            if (res.bpm > 0 && res.confidence > best.confidence) {
                best = res;
            }
        }
        return best;
    }
};

} // namespace tracks
