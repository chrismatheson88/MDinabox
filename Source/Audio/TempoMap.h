#pragma once

#include "../Models/Song.h"
#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

namespace tracks {

// Analytical piecewise constant / linear-ramp tempo & variable-meter map converting bidirectionally
// between musical bar/pulse coordinates and audio sample frames with zero cumulative drift.
class TempoMap {
public:
    struct MeterInfo {
        std::string timeSignature = "4/4";
        int beatsPerBar = 4;
        int beatDivision = 4;
        bool isCompound = false;
        int pulseCountPerBar = 4;
        double pulsesPerTempoBeat = 1.0; // 3.0 for 6/8 & 12/8 (dotted quarter), 1.0 otherwise
    };

    struct MeterSegment {
        int startBar = 0;       // Inclusive 0-indexed timeline bar (includes prependedCountBars)
        int endBar = INT_MAX;   // Exclusive 0-indexed timeline bar (INT_MAX for final segment)
        double startPulse = 0.0;
        double endPulse = std::numeric_limits<double>::infinity();
        MeterInfo meter;
    };

    struct Segment {
        double startPulse = 0.0;
        double endPulse = std::numeric_limits<double>::infinity();
        double startBpm = 120.0;
        double endBpm = 120.0;
        double pulsesPerTempoBeat = 1.0;
        double startTimeSec = 0.0;
        double endTimeSec = std::numeric_limits<double>::infinity();
    };

    TempoMap() {
        rebuild(44100.0, 120.0, 1.0, "4/4", 2, {});
    }

    static void parseTimeSignature(const std::string& timeSignature,
                                   int& outBeatsPerBar,
                                   int& outBeatDivision,
                                   bool& outIsCompound,
                                   int& outPulseCountPerBar) {
        int bpb = 4;
        int div = 4;
        auto slashPos = timeSignature.find('/');
        if (slashPos != std::string::npos) {
            try {
                bpb = std::stoi(timeSignature.substr(0, slashPos));
                div = std::stoi(timeSignature.substr(slashPos + 1));
            } catch (...) {
                bpb = 4;
                div = 4;
            }
        }
        outBeatsPerBar = std::max(1, bpb);
        outBeatDivision = std::max(1, div);
        outIsCompound = (outBeatDivision == 8 && (outBeatsPerBar == 6 || outBeatsPerBar == 12));
        outPulseCountPerBar = outIsCompound ? ((outBeatsPerBar / 3) * 3) : outBeatsPerBar;
    }

    static MeterInfo makeMeterInfo(const std::string& timeSignature) {
        MeterInfo info;
        parseTimeSignature(timeSignature, info.beatsPerBar, info.beatDivision, info.isCompound, info.pulseCountPerBar);
        info.timeSignature = std::to_string(info.beatsPerBar) + "/" + std::to_string(info.beatDivision);
        info.pulsesPerTempoBeat = info.isCompound ? 3.0 : 1.0;
        return info;
    }

    void rebuild(double sampleRate,
                 double baseBpm,
                 double tempoScale,
                 const std::string& timeSignature,
                 int prependedCountBars,
                 const std::vector<TempoPoint>& points) {
        sampleRate_ = (sampleRate > 0.0) ? sampleRate : 44100.0;
        baseBpm_ = std::clamp(baseBpm > 0.0 ? baseBpm : 120.0, 20.0, 300.0);
        tempoScale_ = std::clamp(tempoScale > 0.0 ? tempoScale : 1.0, 0.25, 4.0);
        prependedCountBars_ = std::max(0, prependedCountBars);
        baseMeter_ = makeMeterInfo(timeSignature.empty() ? "4/4" : timeSignature);

        // 1. Resolve piecewise MeterSegments across timeline bars (0-indexed)
        struct RawMeterChange {
            int timelineBar = 0;
            MeterInfo meter;
            size_t originalOrder = 0;
        };
        std::vector<RawMeterChange> meterEvents;
        for (size_t i = 0; i < points.size(); ++i) {
            const auto& pt = points[i];
            if (!pt.hasTimeSignatureChange()) continue;
            int audioBarOneIdx = std::max(1, pt.bar);
            int tlBar = prependedCountBars_ + (audioBarOneIdx - 1);
            meterEvents.push_back({ tlBar, makeMeterInfo(pt.timeSignature), i });
        }
        std::stable_sort(meterEvents.begin(), meterEvents.end(),
                         [](const RawMeterChange& a, const RawMeterChange& b) {
                             if (a.timelineBar != b.timelineBar) return a.timelineBar < b.timelineBar;
                             return a.originalOrder < b.originalOrder;
                         });

        std::vector<RawMeterChange> dedupedMeters;
        for (const auto& ev : meterEvents) {
            if (!dedupedMeters.empty() && dedupedMeters.back().timelineBar == ev.timelineBar) {
                dedupedMeters.back() = ev;
            } else {
                dedupedMeters.push_back(ev);
            }
        }

        hasMeterChanges_ = !dedupedMeters.empty();

        // If a meter change is defined right at Audio Bar 1, let prepended count-in match it
        MeterInfo initialMeter = baseMeter_;
        size_t meterStartIdx = 0;
        if (!dedupedMeters.empty() && dedupedMeters.front().timelineBar == prependedCountBars_) {
            initialMeter = dedupedMeters.front().meter;
            meterStartIdx = 1;
        }

        meterSegments_.clear();
        int curBar = 0;
        double curMeterPulse = 0.0;
        MeterInfo curMeter = initialMeter;

        for (size_t i = meterStartIdx; i < dedupedMeters.size(); ++i) {
            const auto& ev = dedupedMeters[i];
            if (ev.timelineBar > curBar) {
                MeterSegment ms;
                ms.startBar = curBar;
                ms.endBar = ev.timelineBar;
                ms.startPulse = curMeterPulse;
                ms.endPulse = curMeterPulse + static_cast<double>(ev.timelineBar - curBar) * static_cast<double>(curMeter.pulseCountPerBar);
                ms.meter = curMeter;
                meterSegments_.push_back(ms);
                curMeterPulse = ms.endPulse;
                curBar = ev.timelineBar;
            }
            curMeter = ev.meter;
        }
        {
            MeterSegment tailMeter;
            tailMeter.startBar = curBar;
            tailMeter.endBar = INT_MAX;
            tailMeter.startPulse = curMeterPulse;
            tailMeter.endPulse = std::numeric_limits<double>::infinity();
            tailMeter.meter = curMeter;
            meterSegments_.push_back(tailMeter);
        }

        // Sync convenience fields to initial meter
        beatsPerBar_ = initialMeter.beatsPerBar;
        beatDivision_ = initialMeter.beatDivision;
        isCompound_ = initialMeter.isCompound;
        pulseCountPerBar_ = initialMeter.pulseCountPerBar;
        pulsesPerTempoBeat_ = initialMeter.pulsesPerTempoBeat;

        // 2. Resolve tempo points onto cumulative pulse coordinates using the meter map
        struct ResolvedTempoPoint {
            double pulse = 0.0;
            double bpm = 120.0;
            double rampPulses = 0.0;
            size_t originalOrder = 0;
        };

        std::vector<ResolvedTempoPoint> resolved;
        for (size_t i = 0; i < points.size(); ++i) {
            const auto& pt = points[i];
            if (!pt.hasTempoChange()) continue;
            const int clampedBar = std::max(1, pt.bar);
            const int tlBar = prependedCountBars_ + (clampedBar - 1);
            const MeterInfo barMeter = getMeterAtBar(tlBar);
            const double clampedBeat = std::clamp(pt.beat, 1.0, static_cast<double>(barMeter.pulseCountPerBar) + 0.9999);
            const double beatZero = clampedBeat - 1.0;
            const double timelinePulse = barToStartPulse(tlBar) + beatZero;
            const double clampedBpm = std::clamp(pt.bpm, 20.0, 300.0);

            double rampPulses = 0.0;
            if (pt.rampBars > 1e-6) {
                const double startBarDouble = static_cast<double>(tlBar) + (beatZero / static_cast<double>(barMeter.pulseCountPerBar));
                const double endPulse = barDoubleToPulse(startBarDouble + pt.rampBars);
                rampPulses = std::max(0.0, endPulse - timelinePulse);
            }
            resolved.push_back({ timelinePulse, clampedBpm, rampPulses, i });
        }

        std::stable_sort(resolved.begin(), resolved.end(),
                         [](const ResolvedTempoPoint& a, const ResolvedTempoPoint& b) {
                             if (std::abs(a.pulse - b.pulse) > 1e-6) return a.pulse < b.pulse;
                             return a.originalOrder < b.originalOrder;
                         });

        // Deduplicate exact same start pulse (keep last)
        std::vector<ResolvedTempoPoint> deduped;
        deduped.reserve(resolved.size());
        for (const auto& rp : resolved) {
            if (!deduped.empty() && std::abs(deduped.back().pulse - rp.pulse) <= 1e-6) {
                deduped.back() = rp;
            } else {
                deduped.push_back(rp);
            }
        }

        hasTempoAutomation_ = !deduped.empty();

        // Collect all finite meter boundary pulses so every tempo segment has a single constant pulsesPerTempoBeat
        std::vector<double> meterBoundaries;
        for (size_t i = 1; i < meterSegments_.size(); ++i) {
            meterBoundaries.push_back(meterSegments_[i].startPulse);
        }

        // Initial BPM for count-in & pre-first-event span:
        // If there's an instant Step event right at Audio Bar 1 Beat 1, count-in matches that tempo;
        // otherwise it uses baseBpm_.
        const double audioStartPulse = barToStartPulse(prependedCountBars_);
        double initialRawBpm = baseBpm_;
        if (!deduped.empty() && std::abs(deduped.front().pulse - audioStartPulse) <= 1e-6 && deduped.front().rampPulses <= 1e-6) {
            initialRawBpm = deduped.front().bpm;
        }

        segments_.clear();
        double curPulse = 0.0;
        double curRawBpm = initialRawBpm;

        auto pushAtomicSegment = [&](double p0, double p1, double rawB0, double rawB1, double pulsesPerBeat) {
            if (p1 <= p0 + 1e-9) return;
            Segment seg;
            seg.startPulse = p0;
            seg.endPulse = p1;
            seg.startBpm = std::clamp(rawB0 * tempoScale_, 5.0, 1200.0);
            seg.endBpm = std::clamp(rawB1 * tempoScale_, 5.0, 1200.0);
            seg.pulsesPerTempoBeat = pulsesPerBeat;
            seg.startTimeSec = segments_.empty() ? 0.0 : segments_.back().endTimeSec;
            seg.endTimeSec = seg.startTimeSec + segmentDurationSec(p1 - p0, seg.startBpm, seg.endBpm, seg.pulsesPerTempoBeat);
            segments_.push_back(seg);
        };

        // Splits any finite span [p0, p1) across meter boundaries so each emitted Segment has constant pulsesPerTempoBeat
        auto pushSegment = [&](double p0, double p1, double rawB0, double rawB1) {
            if (p1 <= p0 + 1e-9) return;
            const double totalDp = p1 - p0;
            double subStart = p0;
            for (double bPulse : meterBoundaries) {
                if (bPulse <= subStart + 1e-9) continue;
                if (bPulse >= p1 - 1e-9) break;
                const double f0 = (subStart - p0) / totalDp;
                const double f1 = (bPulse - p0) / totalDp;
                const double bSub0 = rawB0 + (rawB1 - rawB0) * f0;
                const double bSub1 = rawB0 + (rawB1 - rawB0) * f1;
                const double ppb = getMeterAtPulse(subStart + 1e-6).pulsesPerTempoBeat;
                pushAtomicSegment(subStart, bPulse, bSub0, bSub1, ppb);
                subStart = bPulse;
            }
            const double f0 = (subStart - p0) / totalDp;
            const double bSub0 = rawB0 + (rawB1 - rawB0) * f0;
            const double ppb = getMeterAtPulse(subStart + 1e-6).pulsesPerTempoBeat;
            pushAtomicSegment(subStart, p1, bSub0, rawB1, ppb);
        };

        for (size_t i = 0; i < deduped.size(); ++i) {
            const auto& pt = deduped[i];
            if (pt.pulse > curPulse + 1e-9) {
                pushSegment(curPulse, pt.pulse, curRawBpm, curRawBpm);
                curPulse = pt.pulse;
            }

            if (pt.rampPulses > 1e-6) {
                double rampEnd = pt.pulse + pt.rampPulses;
                if (i + 1 < deduped.size() && deduped[i + 1].pulse < rampEnd) {
                    double nextPulse = std::max(pt.pulse, deduped[i + 1].pulse);
                    double frac = (nextPulse - pt.pulse) / pt.rampPulses;
                    double midBpm = curRawBpm + (pt.bpm - curRawBpm) * frac;
                    pushSegment(pt.pulse, nextPulse, curRawBpm, midBpm);
                    curPulse = nextPulse;
                    curRawBpm = midBpm;
                } else {
                    pushSegment(pt.pulse, rampEnd, curRawBpm, pt.bpm);
                    curPulse = rampEnd;
                    curRawBpm = pt.bpm;
                }
            } else {
                curRawBpm = pt.bpm;
            }
        }

        // Split the trailing constant tempo across any remaining future meter boundaries
        for (double bPulse : meterBoundaries) {
            if (bPulse <= curPulse + 1e-9) continue;
            const double ppb = getMeterAtPulse(curPulse + 1e-6).pulsesPerTempoBeat;
            pushAtomicSegment(curPulse, bPulse, curRawBpm, curRawBpm, ppb);
            curPulse = bPulse;
        }

        // Trailing infinite constant segment from curPulse onwards
        Segment tail;
        tail.startPulse = curPulse;
        tail.endPulse = std::numeric_limits<double>::infinity();
        tail.startBpm = std::clamp(curRawBpm * tempoScale_, 5.0, 1200.0);
        tail.endBpm = tail.startBpm;
        tail.pulsesPerTempoBeat = getMeterAtPulse(curPulse + 1e-6).pulsesPerTempoBeat;
        tail.startTimeSec = segments_.empty() ? 0.0 : segments_.back().endTimeSec;
        tail.endTimeSec = std::numeric_limits<double>::infinity();
        segments_.push_back(tail);

        audioStartTimeSec_ = pulseToSeconds(audioStartPulse);
    }

    MeterInfo getMeterAtBar(int timelineBar) const {
        if (meterSegments_.empty()) return baseMeter_;
        const int clamped = std::max(0, timelineBar);
        auto it = std::upper_bound(meterSegments_.begin(), meterSegments_.end(), clamped,
                                   [](int b, const MeterSegment& s) { return b < s.endBar; });
        if (it == meterSegments_.end()) return meterSegments_.back().meter;
        return it->meter;
    }

    MeterInfo getMeterAtPulse(double pulse) const {
        if (meterSegments_.empty()) return baseMeter_;
        const double p = std::max(0.0, pulse);
        auto it = std::upper_bound(meterSegments_.begin(), meterSegments_.end(), p,
                                   [](double val, const MeterSegment& s) { return val < s.endPulse; });
        if (it == meterSegments_.end()) return meterSegments_.back().meter;
        return it->meter;
    }

    double barToStartPulse(int timelineBar) const {
        if (meterSegments_.empty()) {
            return static_cast<double>(std::max(0, timelineBar)) * static_cast<double>(pulseCountPerBar_);
        }
        const int b = std::max(0, timelineBar);
        auto it = std::upper_bound(meterSegments_.begin(), meterSegments_.end(), b,
                                   [](int barVal, const MeterSegment& s) { return barVal < s.endBar; });
        const MeterSegment& seg = (it == meterSegments_.end()) ? meterSegments_.back() : *it;
        return seg.startPulse + static_cast<double>(b - seg.startBar) * static_cast<double>(seg.meter.pulseCountPerBar);
    }

    double barDoubleToPulse(double timelineBar) const {
        if (timelineBar <= 0.0) return 0.0;
        const int barInt = static_cast<int>(std::floor(timelineBar));
        const double frac = timelineBar - static_cast<double>(barInt);
        const MeterInfo m = getMeterAtBar(barInt);
        return barToStartPulse(barInt) + frac * static_cast<double>(m.pulseCountPerBar);
    }

    void pulseToBarAndBeat(double pulse, int& outBar, double& outBeatZeroIndexed, MeterInfo* outMeter = nullptr) const {
        if (pulse <= 0.0 || meterSegments_.empty()) {
            outBar = 0;
            outBeatZeroIndexed = 0.0;
            if (outMeter) *outMeter = meterSegments_.empty() ? baseMeter_ : meterSegments_.front().meter;
            return;
        }
        auto it = std::upper_bound(meterSegments_.begin(), meterSegments_.end(), pulse,
                                   [](double p, const MeterSegment& s) { return p < s.endPulse; });
        const MeterSegment& seg = (it == meterSegments_.end()) ? meterSegments_.back() : *it;
        const double relPulses = std::max(0.0, pulse - seg.startPulse);
        const int ppb = std::max(1, seg.meter.pulseCountPerBar);
        const int barOff = static_cast<int>(std::floor(relPulses / static_cast<double>(ppb) + 1e-9));
        outBar = seg.startBar + barOff;
        outBeatZeroIndexed = std::max(0.0, relPulses - static_cast<double>(barOff) * static_cast<double>(ppb));
        if (outBeatZeroIndexed >= static_cast<double>(ppb) - 1e-9) {
            outBar += 1;
            outBeatZeroIndexed = 0.0;
            if (outMeter) *outMeter = getMeterAtBar(outBar);
            return;
        }
        if (outMeter) *outMeter = seg.meter;
    }

    double pulseToBarDouble(double pulse) const {
        if (pulse <= 0.0) return 0.0;
        int bar = 0;
        double beatZero = 0.0;
        MeterInfo meter;
        pulseToBarAndBeat(pulse, bar, beatZero, &meter);
        return static_cast<double>(bar) + (beatZero / static_cast<double>(std::max(1, meter.pulseCountPerBar)));
    }

    double pulseToSeconds(double pulse) const {
        if (pulse <= 0.0 || segments_.empty()) return 0.0;
        const Segment& seg = findSegmentByPulse(pulse);
        return seg.startTimeSec + segmentElapsedSec(seg, pulse);
    }

    double pulseToFrameDouble(double pulse) const {
        return pulseToSeconds(pulse) * sampleRate_;
    }

    int64_t pulseToFrame(double pulse) const {
        if (pulse <= 0.0) return 0;
        return static_cast<int64_t>(std::llround(pulseToFrameDouble(pulse)));
    }

    double secondsToPulse(double sec) const {
        if (sec <= 0.0 || segments_.empty()) return 0.0;
        const Segment& seg = findSegmentByTime(sec);
        return segmentPulseAtTime(seg, sec);
    }

    double frameToPulse(int64_t frame) const {
        if (frame <= 0) return 0.0;
        return secondsToPulse(static_cast<double>(frame) / sampleRate_);
    }

    int64_t barToFrame(double timelineBar) const {
        return pulseToFrame(barDoubleToPulse(timelineBar));
    }

    double barToFrameDouble(double timelineBar) const {
        return pulseToFrameDouble(barDoubleToPulse(timelineBar));
    }

    double frameToBarDouble(int64_t frame) const {
        if (frame <= 0) return 0.0;
        return pulseToBarDouble(frameToPulse(frame));
    }

    // Offset in frames relative to the start of the audio file (Audio Bar 0 = timeline bar prependedCountBars_)
    double audioBarToFrameOffsetDouble(double audioBarZeroIdx) const {
        const double p = barDoubleToPulse(static_cast<double>(prependedCountBars_) + std::max(0.0, audioBarZeroIdx));
        const double tSec = std::max(0.0, pulseToSeconds(p) - audioStartTimeSec_);
        return tSec * sampleRate_;
    }

    double audioFrameOffsetToBarDouble(int64_t audioFrameOffset) const {
        if (audioFrameOffset <= 0) return 0.0;
        const double tSec = audioStartTimeSec_ + (static_cast<double>(audioFrameOffset) / sampleRate_);
        const double pulse = secondsToPulse(tSec);
        const double timelineBar = pulseToBarDouble(pulse);
        return std::max(0.0, timelineBar - static_cast<double>(prependedCountBars_));
    }

    double getBpmAtPulse(double pulse) const {
        if (segments_.empty()) return baseBpm_ * tempoScale_;
        const Segment& seg = findSegmentByPulse(std::max(0.0, pulse));
        if (!std::isfinite(seg.endPulse) || seg.endPulse <= seg.startPulse + 1e-9 ||
            std::abs(seg.endBpm - seg.startBpm) <= 1e-6) {
            return seg.startBpm;
        }
        double frac = std::clamp((pulse - seg.startPulse) / (seg.endPulse - seg.startPulse), 0.0, 1.0);
        return seg.startBpm + (seg.endBpm - seg.startBpm) * frac;
    }

    bool hasTempoAutomation() const { return hasTempoAutomation_; }
    bool hasMeterChanges() const { return hasMeterChanges_; }
    bool hasAnyAutomation() const { return hasTempoAutomation_ || hasMeterChanges_; }
    double getSampleRate() const { return sampleRate_; }
    double getBaseBpm() const { return baseBpm_; }
    double getTempoScale() const { return tempoScale_; }
    int getBeatsPerBar() const { return beatsPerBar_; }
    int getBeatDivision() const { return beatDivision_; }
    bool isCompound() const { return isCompound_; }
    int getPulseCountPerBar() const { return pulseCountPerBar_; }
    int getPrependedCountBars() const { return prependedCountBars_; }
    const std::vector<Segment>& getSegments() const { return segments_; }
    const std::vector<MeterSegment>& getMeterSegments() const { return meterSegments_; }

private:
    double sampleRate_ = 44100.0;
    double baseBpm_ = 120.0;
    double tempoScale_ = 1.0;
    MeterInfo baseMeter_;
    int beatsPerBar_ = 4;
    int beatDivision_ = 4;
    bool isCompound_ = false;
    int pulseCountPerBar_ = 4;
    double pulsesPerTempoBeat_ = 1.0;
    int prependedCountBars_ = 2;
    bool hasTempoAutomation_ = false;
    bool hasMeterChanges_ = false;
    double audioStartTimeSec_ = 0.0;
    std::vector<MeterSegment> meterSegments_;
    std::vector<Segment> segments_;

    static double segmentDurationSec(double deltaPulse, double b0, double b1, double pulsesPerTempoBeat) {
        if (deltaPulse <= 0.0) return 0.0;
        const double k = 60.0 / pulsesPerTempoBeat;
        if (std::abs(b1 - b0) <= 1e-6) {
            return (k / b0) * deltaPulse;
        }
        return k * (deltaPulse / (b1 - b0)) * std::log(b1 / b0);
    }

    static double segmentElapsedSec(const Segment& seg, double pulse) {
        const double dp = std::max(0.0, pulse - seg.startPulse);
        if (dp <= 0.0) return 0.0;
        const double k = 60.0 / seg.pulsesPerTempoBeat;
        if (!std::isfinite(seg.endPulse) || std::abs(seg.endBpm - seg.startBpm) <= 1e-6) {
            return (k / seg.startBpm) * dp;
        }
        const double segPulses = seg.endPulse - seg.startPulse;
        const double dB = seg.endBpm - seg.startBpm;
        const double bpmAtP = seg.startBpm + (dB / segPulses) * dp;
        return k * (segPulses / dB) * std::log(bpmAtP / seg.startBpm);
    }

    static double segmentPulseAtTime(const Segment& seg, double timeSec) {
        const double dt = std::max(0.0, timeSec - seg.startTimeSec);
        if (dt <= 0.0) return seg.startPulse;
        const double k = 60.0 / seg.pulsesPerTempoBeat;
        if (!std::isfinite(seg.endPulse) || std::abs(seg.endBpm - seg.startBpm) <= 1e-6) {
            return seg.startPulse + (seg.startBpm / k) * dt;
        }
        const double segPulses = seg.endPulse - seg.startPulse;
        const double dB = seg.endBpm - seg.startBpm;
        const double bpmAtT = seg.startBpm * std::exp((dB / (k * segPulses)) * dt);
        return seg.startPulse + (segPulses / dB) * (bpmAtT - seg.startBpm);
    }

    const Segment& findSegmentByPulse(double pulse) const {
        auto it = std::upper_bound(segments_.begin(), segments_.end(), pulse,
                                   [](double p, const Segment& s) { return p < s.endPulse; });
        if (it == segments_.end()) return segments_.back();
        return *it;
    }

    const Segment& findSegmentByTime(double timeSec) const {
        auto it = std::upper_bound(segments_.begin(), segments_.end(), timeSec,
                                   [](double t, const Segment& s) { return t < s.endTimeSec; });
        if (it == segments_.end()) return segments_.back();
        return *it;
    }
};

} // namespace tracks
