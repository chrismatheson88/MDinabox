#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>
#include <deque>
#include <optional>

namespace tracks {

class TapTempoTracker {
public:
    static constexpr double kMaxIntervalSeconds = 2.5;
    static constexpr double kMinIntervalSeconds = 0.15; // 400 BPM ceiling before clamping
    static constexpr size_t kMaxWindowIntervals = 6;

    void reset() {
        lastTapSeconds_.reset();
        intervals_.clear();
        tapCount_ = 0;
    }

    int getTapCount() const { return tapCount_; }

    // Records a tap at timestamp `nowSeconds`. Returns computed BPM once at least 2 taps
    // have occurred within kMaxIntervalSeconds, clamped to [minBpm, maxBpm].
    std::optional<int> tapAtSeconds(double nowSeconds, int minBpm = 20, int maxBpm = 300) {
        if (minBpm > maxBpm) std::swap(minBpm, maxBpm);

        if (!lastTapSeconds_.has_value()) {
            lastTapSeconds_ = nowSeconds;
            intervals_.clear();
            tapCount_ = 1;
            return std::nullopt;
        }

        const double dt = nowSeconds - *lastTapSeconds_;
        if (dt <= 0.0 || dt > kMaxIntervalSeconds) {
            // Pause too long or clock jump: start a fresh tap sequence
            lastTapSeconds_ = nowSeconds;
            intervals_.clear();
            tapCount_ = 1;
            return std::nullopt;
        }

        lastTapSeconds_ = nowSeconds;
        ++tapCount_;

        if (dt < kMinIntervalSeconds) {
            // Ignore accidental double-bounce faster than 400 BPM
            return std::nullopt;
        }

        intervals_.push_back(dt);
        while (intervals_.size() > kMaxWindowIntervals) {
            intervals_.pop_front();
        }

        double sum = 0.0;
        for (double iv : intervals_) {
            sum += iv;
        }
        const double avgInterval = sum / static_cast<double>(intervals_.size());
        if (avgInterval <= 0.0) {
            return std::nullopt;
        }

        const int bpm = static_cast<int>(std::llround(60.0 / avgInterval));
        return std::clamp(bpm, minBpm, maxBpm);
    }

    std::optional<int> tapNow(int minBpm = 20, int maxBpm = 300) {
        using Clock = std::chrono::steady_clock;
        const double nowSec = std::chrono::duration<double>(Clock::now().time_since_epoch()).count();
        return tapAtSeconds(nowSec, minBpm, maxBpm);
    }

private:
    std::optional<double> lastTapSeconds_;
    std::deque<double> intervals_;
    int tapCount_ = 0;
};

} // namespace tracks
