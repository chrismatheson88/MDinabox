#pragma once

#include "../Models/Song.h"
#include "TempoMap.h"
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_core/juce_core.h>
#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <vector>

namespace tracks {

struct MidiTempoImportResult {
    bool success = false;
    std::string message;
    std::optional<int> detectedBaseTempo;
    std::optional<std::string> detectedBaseTimeSignature;
    std::vector<TempoPoint> points;
};

inline MidiTempoImportResult parseMidiTempoMap(const juce::MidiFile& midiFile,
                                               const std::string& timeSignature,
                                               int fallbackBaseTempo = 120) {
    MidiTempoImportResult result;

    const short timeFormat = midiFile.getTimeFormat();
    if (timeFormat <= 0) {
        result.message = "Unsupported MIDI timing format (SMPTE timecode is not supported; export using ticks-per-quarter-note).";
        return result;
    }

    const double tpq = static_cast<double>(timeFormat);
    TempoMap::MeterInfo initialMeter = TempoMap::makeMeterInfo(timeSignature.empty() ? "4/4" : timeSignature);

    struct RawMidiMeta {
        double tick = 0.0;
        bool isTimeSig = false; // Sort TimeSig before Tempo at identical ticks
        double secPerQuarter = 0.5;
        std::string timeSig;
        size_t order = 0;
    };

    std::vector<RawMidiMeta> rawEvents;
    size_t seqOrder = 0;
    for (int t = 0; t < midiFile.getNumTracks(); ++t) {
        const auto* track = midiFile.getTrack(t);
        if (!track) continue;
        for (int e = 0; e < track->getNumEvents(); ++e) {
            const auto* ev = track->getEventPointer(e);
            if (!ev) continue;
            const auto& msg = ev->message;
            if (msg.isTimeSignatureMetaEvent()) {
                int num = 4;
                int den = 4;
                msg.getTimeSignatureInfo(num, den);
                if (num > 0 && den > 0) {
                    RawMidiMeta m;
                    m.tick = std::max(0.0, msg.getTimeStamp());
                    m.isTimeSig = true;
                    m.timeSig = std::to_string(num) + "/" + std::to_string(den);
                    m.order = seqOrder++;
                    rawEvents.push_back(std::move(m));
                }
            } else if (msg.isTempoMetaEvent()) {
                const double secPerQuarter = msg.getTempoSecondsPerQuarterNote();
                if (secPerQuarter <= 0.0) continue;
                RawMidiMeta m;
                m.tick = std::max(0.0, msg.getTimeStamp());
                m.isTimeSig = false;
                m.secPerQuarter = secPerQuarter;
                m.order = seqOrder++;
                rawEvents.push_back(std::move(m));
            }
        }
    }

    if (rawEvents.empty()) {
        result.message = "No tempo or time signature events found in the selected MIDI file.";
        return result;
    }

    std::stable_sort(rawEvents.begin(), rawEvents.end(),
                     [](const RawMidiMeta& a, const RawMidiMeta& b) {
                         if (std::abs(a.tick - b.tick) > 1e-6) return a.tick < b.tick;
                         if (a.isTimeSig != b.isTimeSig) return a.isTimeSig; // TimeSig before Tempo at same tick
                         return a.order < b.order;
                     });

    // Deduplicate same-type events at identical ticks (keep last)
    std::vector<RawMidiMeta> dedupedEvents;
    dedupedEvents.reserve(rawEvents.size());
    for (const auto& ev : rawEvents) {
        if (!dedupedEvents.empty() &&
            std::abs(dedupedEvents.back().tick - ev.tick) <= 1e-6 &&
            dedupedEvents.back().isTimeSig == ev.isTimeSig) {
            dedupedEvents.back() = ev;
        } else {
            dedupedEvents.push_back(ev);
        }
    }

    TempoMap::MeterInfo curMeter = initialMeter;
    double baseTempo = static_cast<double>(std::clamp(fallbackBaseTempo > 0 ? fallbackBaseTempo : 120, 20, 300));
    std::string lastEmittedTimeSig = curMeter.timeSignature;
    double lastEmittedBpm = baseTempo;

    // Advance musical bar/quarter position across ticks using the active time signature
    double prevTick = 0.0;
    int curBarZero = 0;
    double curQuartersInBar = 0.0;

    auto quartersPerBarFor = [](const TempoMap::MeterInfo& m) -> double {
        return std::max(0.25, static_cast<double>(m.beatsPerBar) * (4.0 / static_cast<double>(m.beatDivision)));
    };

    auto advanceToTick = [&](double targetTick) {
        const double dq = std::max(0.0, targetTick - prevTick) / tpq;
        prevTick = targetTick;
        if (dq <= 0.0) return;
        const double qpb = quartersPerBarFor(curMeter);
        curQuartersInBar += dq;
        while (curQuartersInBar >= qpb - 1e-6) {
            curQuartersInBar -= qpb;
            curBarZero += 1;
        }
        if (curQuartersInBar < 1e-6) curQuartersInBar = 0.0;
    };

    int tempoChangeCount = 0;
    int meterChangeCount = 0;

    for (const auto& ev : dedupedEvents) {
        advanceToTick(ev.tick);
        const double qpb = quartersPerBarFor(curMeter);

        if (ev.isTimeSig) {
            auto nextMeter = TempoMap::makeMeterInfo(ev.timeSig);
            if (ev.tick <= 1e-6) {
                curMeter = nextMeter;
                lastEmittedTimeSig = nextMeter.timeSignature;
                result.detectedBaseTimeSignature = nextMeter.timeSignature;
                continue;
            }

            // Snap near-barline meter events cleanly to Beat 1 of the bar
            int meterBarZero = curBarZero;
            if (curQuartersInBar > qpb * 0.5) {
                meterBarZero += 1;
            }
            curBarZero = meterBarZero;
            curQuartersInBar = 0.0;
            curMeter = nextMeter;

            if (nextMeter.timeSignature == lastEmittedTimeSig) {
                continue;
            }

            const int barOne = meterBarZero + 1;
            if (!result.points.empty() &&
                result.points.back().bar == barOne &&
                std::abs(result.points.back().beat - 1.0) <= 1e-3) {
                result.points.back().timeSignature = nextMeter.timeSignature;
            } else {
                TempoPoint pt;
                pt.bar = barOne;
                pt.beat = 1.0;
                pt.bpm = 0.0; // Meter-only unless a Tempo event at this same bar merges into it
                pt.rampBars = 0.0;
                pt.orderIndex = static_cast<int>(result.points.size());
                pt.timeSignature = nextMeter.timeSignature;
                result.points.push_back(std::move(pt));
            }
            lastEmittedTimeSig = nextMeter.timeSignature;
            ++meterChangeCount;
            continue;
        }

        // Tempo meta-event: in compound meters (6/8, 12/8), BPM is dotted-quarter (= 1.5 quarters)
        double rawBpm = curMeter.isCompound ? (40.0 / ev.secPerQuarter) : (60.0 / ev.secPerQuarter);
        rawBpm = std::clamp(rawBpm, 20.0, 300.0);
        double roundedBpm = std::round(rawBpm * 100.0) / 100.0;

        if (ev.tick <= 1e-6) {
            int roundedFirst = std::clamp(static_cast<int>(std::lround(rawBpm)), 20, 300);
            result.detectedBaseTempo = roundedFirst;
            baseTempo = static_cast<double>(roundedFirst);
            lastEmittedBpm = baseTempo;
            continue;
        }

        const double fracBar = std::clamp(curQuartersInBar / qpb, 0.0, 0.999999);
        int barOne = curBarZero + 1;
        double beatOneIndexed = 1.0 + fracBar * static_cast<double>(curMeter.pulseCountPerBar);
        beatOneIndexed = std::round(beatOneIndexed * 100.0) / 100.0;
        if (beatOneIndexed >= static_cast<double>(curMeter.pulseCountPerBar) + 0.995) {
            barOne += 1;
            beatOneIndexed = 1.0;
        }

        // Skip redundant initial tempo event at Bar 1 Beat 1 matching detected integer base tempo
        if (barOne == 1 && std::abs(beatOneIndexed - 1.0) <= 1e-3 &&
            std::abs(roundedBpm - baseTempo) <= 0.05) {
            lastEmittedBpm = baseTempo;
            continue;
        }

        // Skip consecutive events with essentially identical BPM
        if (tempoChangeCount > 0 && std::abs(roundedBpm - lastEmittedBpm) < 0.05) {
            continue;
        }
        if (tempoChangeCount == 0 && std::abs(roundedBpm - baseTempo) < 0.05) {
            continue;
        }

        // Merge with an existing meter-only event at the exact same bar & beat 1
        if (!result.points.empty() &&
            result.points.back().bar == barOne &&
            std::abs(result.points.back().beat - beatOneIndexed) <= 1e-3 &&
            !result.points.back().hasTempoChange()) {
            result.points.back().bpm = roundedBpm;
        } else {
            TempoPoint pt;
            pt.bar = barOne;
            pt.beat = beatOneIndexed;
            pt.bpm = roundedBpm;
            pt.rampBars = 0.0;
            pt.orderIndex = static_cast<int>(result.points.size());
            result.points.push_back(std::move(pt));
        }
        lastEmittedBpm = roundedBpm;
        ++tempoChangeCount;
    }

    result.success = true;
    if (result.points.empty()) {
        std::string msg = "Imported constant MIDI timing (" +
                          std::to_string(result.detectedBaseTempo.value_or(fallbackBaseTempo)) + " BPM";
        if (result.detectedBaseTimeSignature.has_value()) {
            msg += ", " + *result.detectedBaseTimeSignature;
        }
        msg += ", no mid-song changes).";
        result.message = msg;
    } else {
        std::string parts;
        if (tempoChangeCount > 0) {
            parts += std::to_string(tempoChangeCount) + (tempoChangeCount == 1 ? " tempo change" : " tempo changes");
        }
        if (meterChangeCount > 0) {
            if (!parts.empty()) parts += " and ";
            parts += std::to_string(meterChangeCount) + (meterChangeCount == 1 ? " time signature change" : " time signature changes");
        }
        result.message = "Imported " + parts + " from MIDI.";
    }
    return result;
}

inline MidiTempoImportResult importMidiTempoMapFromFile(const std::string& midiFilePath,
                                                        const std::string& timeSignature,
                                                        int fallbackBaseTempo = 120) {
    MidiTempoImportResult result;
    juce::File file(midiFilePath);
    if (!file.existsAsFile()) {
        result.message = "Selected MIDI file does not exist.";
        return result;
    }

    juce::FileInputStream stream(file);
    if (!stream.openedOk()) {
        result.message = "Could not open the selected MIDI file.";
        return result;
    }

    juce::MidiFile midiFile;
    if (!midiFile.readFrom(stream)) {
        result.message = "Selected file is not a valid Standard MIDI File (.mid).";
        return result;
    }

    return parseMidiTempoMap(midiFile, timeSignature, fallbackBaseTempo);
}

} // namespace tracks
