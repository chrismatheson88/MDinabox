#pragma once

#include "SongTrack.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <string>
#include <vector>
#include <optional>
#include <sstream>

namespace tracks {

enum class PlaybackMode : int {
    Tracks = 0,
    ClickLoop = 1,
    JustGuide = 2
};

inline PlaybackMode clampPlaybackMode(int raw) {
    if (raw == static_cast<int>(PlaybackMode::ClickLoop)) return PlaybackMode::ClickLoop;
    if (raw == static_cast<int>(PlaybackMode::JustGuide)) return PlaybackMode::JustGuide;
    return PlaybackMode::Tracks;
}

struct SongPrintSettings {
    int columns = -1;        // -1 = auto (1 col if fits on 1 A4 page, else 2 cols), 1 = 1 col, 2 = 2 cols
    float fontSizePt = 0.0f; // 0.0f = default from viewer font size, else explicit A4 print pt (7.0..15.0)
    int capoFret = 0;        // 0 = Off, 1..11 = capo fret shown in brackets
    std::string key;         // "" = follow song/chart key, non-empty = saved printable key override

    bool operator==(const SongPrintSettings& other) const {
        return columns == other.columns &&
               std::abs(fontSizePt - other.fontSizePt) < 0.01f &&
               capoFret == other.capoFret &&
               key == other.key;
    }
    bool operator!=(const SongPrintSettings& other) const { return !(*this == other); }
};

enum class MidiCueType : int {
    None = 0,
    ProgramChange = 1, // Channel 1..16, Program 0..127
    ControlChange = 2, // Channel 1..16, CC# 0..127, Value 0..127
    NoteOn = 3         // Channel 1..16, Note# 0..127, Velocity 1..127 (auto NoteOff)
};

struct SectionMidiCue {
    MidiCueType type = MidiCueType::None;
    int channel = 1; // 1..16
    int data1 = 0;   // Program / CC# / Note# (0..127)
    int data2 = 127; // CC value / Note velocity (0..127)

    bool isValid() const {
        return type != MidiCueType::None;
    }

    bool operator==(const SectionMidiCue& other) const {
        if (type == MidiCueType::None && other.type == MidiCueType::None) return true;
        return type == other.type && channel == other.channel && data1 == other.data1 &&
               (type == MidiCueType::ProgramChange || data2 == other.data2);
    }
    bool operator!=(const SectionMidiCue& other) const { return !(*this == other); }

    std::string serialize() const {
        if (type == MidiCueType::None) return "";
        const int ch = std::clamp(channel, 1, 16);
        const int d1 = std::clamp(data1, 0, 127);
        const int d2 = std::clamp(data2, 0, 127);
        if (type == MidiCueType::ProgramChange) {
            return "PC:" + std::to_string(ch) + ":" + std::to_string(d1);
        }
        if (type == MidiCueType::ControlChange) {
            return "CC:" + std::to_string(ch) + ":" + std::to_string(d1) + ":" + std::to_string(d2);
        }
        if (type == MidiCueType::NoteOn) {
            return "NOTE:" + std::to_string(ch) + ":" + std::to_string(d1) + ":" + std::to_string(std::max(1, d2));
        }
        return "";
    }

    static SectionMidiCue parse(const std::string& raw) {
        SectionMidiCue out;
        if (raw.empty()) return out;
        std::vector<std::string> parts;
        std::stringstream ss(raw);
        std::string tok;
        while (std::getline(ss, tok, ':')) {
            parts.push_back(tok);
        }
        if (parts.size() < 3) return out;
        std::string kind = parts[0];
        std::transform(kind.begin(), kind.end(), kind.begin(),
                       [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
        try {
            const int ch = std::clamp(std::stoi(parts[1]), 1, 16);
            const int d1 = std::clamp(std::stoi(parts[2]), 0, 127);
            const int d2 = (parts.size() >= 4) ? std::clamp(std::stoi(parts[3]), 0, 127) : 127;
            if (kind == "PC") {
                out.type = MidiCueType::ProgramChange;
                out.channel = ch;
                out.data1 = d1;
                out.data2 = 0;
            } else if (kind == "CC") {
                out.type = MidiCueType::ControlChange;
                out.channel = ch;
                out.data1 = d1;
                out.data2 = d2;
            } else if (kind == "NOTE") {
                out.type = MidiCueType::NoteOn;
                out.channel = ch;
                out.data1 = d1;
                out.data2 = std::max(1, d2);
            }
        } catch (...) {
            return {};
        }
        return out;
    }

    std::string shortBadge() const {
        if (type == MidiCueType::ProgramChange) return "PC " + std::to_string(std::clamp(data1, 0, 127));
        if (type == MidiCueType::ControlChange) return "CC " + std::to_string(std::clamp(data1, 0, 127));
        if (type == MidiCueType::NoteOn) return "N" + std::to_string(std::clamp(data1, 0, 127));
        return "";
    }

    std::string displayLabel() const {
        const int ch = std::clamp(channel, 1, 16);
        const int d1 = std::clamp(data1, 0, 127);
        const int d2 = std::clamp(data2, 0, 127);
        if (type == MidiCueType::ProgramChange) {
            return "PC " + std::to_string(d1) + " (Ch " + std::to_string(ch) + ")";
        }
        if (type == MidiCueType::ControlChange) {
            return "CC " + std::to_string(d1) + "=" + std::to_string(d2) + " (Ch " + std::to_string(ch) + ")";
        }
        if (type == MidiCueType::NoteOn) {
            return "Note " + std::to_string(d1) + " v" + std::to_string(std::max(1, d2)) + " (Ch " + std::to_string(ch) + ")";
        }
        return "None";
    }
};

struct SongSection {
    std::optional<int64_t> id;
    std::string name;
    int lengthBars = 4;
    int orderIndex = 0;
    // Per-section click subdivision overrides: -1 = inherit arrangement default, 0 = force off, 1 = force on
    int clickEighths = -1;
    int clickSixteenths = -1;
    // Optional free-text spoken direction announced after section name (e.g. "drop down" -> "Chorus, drop down")
    std::string direction;
    // Optional outgoing MIDI cue fired on Beat 1 of this section (serialized SectionMidiCue, e.g. "PC:1:12")
    std::string midiCue;

    SectionMidiCue parsedMidiCue() const {
        return SectionMidiCue::parse(midiCue);
    }

    bool hasMidiCue() const {
        return parsedMidiCue().isValid();
    }

    bool hasClickSubdivisionOverride() const {
        return clickEighths >= 0 || clickSixteenths >= 0;
    }

    static std::string trimDirectionText(const std::string& raw) {
        size_t start = 0;
        while (start < raw.size() && std::isspace(static_cast<unsigned char>(raw[start]))) {
            ++start;
        }
        size_t end = raw.size();
        while (end > start && std::isspace(static_cast<unsigned char>(raw[end - 1]))) {
            --end;
        }
        return raw.substr(start, end - start);
    }

    std::string trimmedDirection() const {
        return trimDirectionText(direction);
    }

    static std::string normalizeSectionName(const std::string& raw) {
        std::string out;
        out.reserve(raw.size());
        bool prevSpace = true;
        for (unsigned char ch : raw) {
            if (std::isalnum(ch)) {
                out.push_back(static_cast<char>(std::tolower(ch)));
                prevSpace = false;
            } else if (std::isspace(ch) || ch == '-' || ch == '_') {
                if (!prevSpace) {
                    out.push_back(' ');
                    prevSpace = true;
                }
            }
        }
        while (!out.empty() && out.back() == ' ') {
            out.pop_back();
        }
        return out;
    }

    std::string normalizedKey() const {
        return normalizeSectionName(name);
    }

    // Guide cue lookup key combining section name and optional direction (preserves normalizedKey() for ChordPro matching)
    std::string guideCueKey() const {
        const std::string base = normalizedKey();
        if (base.empty()) return "";
        const std::string dirNorm = normalizeSectionName(direction);
        if (dirNorm.empty()) return base;
        return base + " | " + dirNorm;
    }

    std::string spokenCueText() const {
        const std::string dir = trimmedDirection();
        if (dir.empty()) return name;
        return name + ", " + dir;
    }

    bool isCountSection() const {
        return normalizedKey() == "count";
    }

    bool isPreSongSection() const {
        const std::string key = normalizedKey();
        return key == "pre song" || key == "presong";
    }
};

struct TempoPoint {
    std::optional<int64_t> id;
    int bar = 1;               // 1-indexed musical bar in the arrangement's audio timeline
    double beat = 1.0;         // 1-indexed beat/pulse within the bar (meter changes apply at beat 1.0)
    double bpm = 120.0;        // Target BPM (20.0 .. 300.0), or <= 0.0 for meter-only change
    double rampBars = 0.0;     // 0.0 = instant Step at (bar, beat); > 0 = linear ramp starting at (bar, beat) over rampBars bars
    int orderIndex = 0;
    std::string timeSignature; // Optional meter change at bar downbeat (e.g. "2/4", "6/8"); empty = unchanged

    bool hasTempoChange() const { return bpm >= 20.0; }
    bool hasTimeSignatureChange() const { return !timeSignature.empty(); }
    bool isRamp() const { return hasTempoChange() && rampBars > 1e-4; }
};

struct SongArrangement {
    std::optional<int64_t> id;
    std::string name = "Main";
    int tempo = 120;
    std::string key = "C";
    std::string timeSignature = "4/4";
    bool clickAccent = true;
    bool clickEighths = false;
    bool clickSixteenths = false;
    float clickEighthsGain = 1.0f;
    float clickSixteenthsGain = 1.0f;
    double audioAnchorSeconds = 0.0; // Timestamp in WAV (at original tempo) aligned to audioAnchorBar Beat 1
    int audioAnchorBar = 1;          // 1-indexed musical bar aligned to audioAnchorSeconds
    bool clickOnly = false;          // Legacy DB column (all arrangements now use unified bar-based sections)
    std::string chordFlow;           // Legacy DB column (effective chord flow is derived from sections)
    std::vector<SongTrack> tracks;
    std::vector<SongSection> sections;
    std::vector<TempoPoint> tempoPoints;

    bool hasMeterChanges() const {
        for (const auto& pt : tempoPoints) {
            if (pt.hasTimeSignatureChange()) return true;
        }
        return false;
    }

    bool hasSectionSubdivisionAutomation() const {
        for (const auto& sec : sections) {
            if (sec.hasClickSubdivisionOverride()) return true;
        }
        return false;
    }

    bool anySectionEnablesEighths() const {
        for (const auto& sec : sections) {
            if (sec.clickEighths == 1) return true;
        }
        return false;
    }

    bool anySectionEnablesSixteenths() const {
        for (const auto& sec : sections) {
            if (sec.clickSixteenths == 1) return true;
        }
        return false;
    }

    // Effective chord sheet section flow for this arrangement:
    // Derived directly from Sections (excluding Pre Song & Count),
    // falling back to legacy chordFlow if no sections are defined.
    std::string getEffectiveChordFlow() const {
        std::string out;
        for (const auto& sec : sections) {
            if (sec.isPreSongSection() || sec.isCountSection() || sec.name.empty()) {
                continue;
            }
            if (!out.empty()) out += ", ";
            out += sec.name;
        }
        if (!out.empty()) return out;
        return chordFlow;
    }

    std::string toDisplayLabel() const {
        std::ostringstream oss;
        oss << (name.empty() ? "Main" : name)
            << " (" << tempo << " BPM, " << (key.empty() ? "C" : key)
            << ", " << (timeSignature.empty() ? "4/4" : timeSignature) << ")";
        return oss.str();
    }
};

struct SongChordSheet {
    std::optional<int64_t> id;
    std::string name;      // Editable chart title (defaults to song title)
    std::string version;   // Editable version tag (defaults to "v1", "v2", ...)
    std::string filePath;  // Portable path relative to chord_sheets/ (e.g. "12_Song/chart.cho")
    int orderIndex = 0;

    std::string toDisplayLabel(const std::string& fallbackTitle = "") const {
        const std::string base = !name.empty() ? name : (!fallbackTitle.empty() ? fallbackTitle : "Chart");
        if (!version.empty()) {
            return base + " - " + version;
        }
        return base;
    }
};

struct Song {
    std::optional<int64_t> id;
    std::string title;
    std::string artist;
    int tempo = 120;
    std::string key = "C";
    std::string notes;
    std::string chordSheetPath; // Primary / active chord sheet path relative to chord_sheets/ (synced with chordSheets)
    std::vector<SongChordSheet> chordSheets; // Independent ChordPro sheets attached to this song
    SongPrintSettings printSettings; // Per-song A4 Printable View settings (columns, font size, capo, key)
    std::string timeSignature = "4/4";
    bool clickAccent = true;
    bool clickEighths = false;
    bool clickSixteenths = false;
    float clickEighthsGain = 1.0f;
    float clickSixteenthsGain = 1.0f;
    double audioAnchorSeconds = 0.0; // Timestamp in WAV (at original tempo) aligned to audioAnchorBar Beat 1
    int audioAnchorBar = 1;          // 1-indexed musical bar aligned to audioAnchorSeconds
    std::vector<SongTrack> tracks;
    std::vector<SongSection> sections;
    std::vector<TempoPoint> tempoPoints;

    bool hasMeterChanges() const {
        for (const auto& pt : tempoPoints) {
            if (pt.hasTimeSignatureChange()) return true;
        }
        return false;
    }

    bool hasSectionSubdivisionAutomation() const {
        for (const auto& sec : sections) {
            if (sec.hasClickSubdivisionOverride()) return true;
        }
        return false;
    }

    bool anySectionEnablesEighths() const {
        for (const auto& sec : sections) {
            if (sec.clickEighths == 1) return true;
        }
        return false;
    }

    bool anySectionEnablesSixteenths() const {
        for (const auto& sec : sections) {
            if (sec.clickSixteenths == 1) return true;
        }
        return false;
    }
    std::vector<SongArrangement> arrangements;
    std::optional<int64_t> activeArrangementId; // Runtime selection for playback & caching
    std::optional<int64_t> activeChordSheetId;  // Runtime selection for Live lyrics, Stage Display & printing
    std::string activeChordFlow;                // Runtime chord sheet flow from selected arrangement
    bool justClickMode = false;                 // Runtime flag when Click Loop is active
    PlaybackMode playbackMode = PlaybackMode::Tracks; // Runtime playback mode (Tracks / ClickLoop / JustGuide)

    PlaybackMode getEffectivePlaybackMode() const {
        if (playbackMode != PlaybackMode::Tracks) return playbackMode;
        return justClickMode ? PlaybackMode::ClickLoop : PlaybackMode::Tracks;
    }

    void addTrack(const SongTrack& track) {
        tracks.push_back(track);
    }

    const SongChordSheet* findChordSheet(std::optional<int64_t> sheetId) const {
        if (chordSheets.empty()) return nullptr;
        if (sheetId.has_value()) {
            for (const auto& cs : chordSheets) {
                if (cs.id.has_value() && *cs.id == *sheetId) {
                    return &cs;
                }
            }
        }
        return &chordSheets.front();
    }

    SongChordSheet* findChordSheet(std::optional<int64_t> sheetId) {
        if (chordSheets.empty()) return nullptr;
        if (sheetId.has_value()) {
            for (auto& cs : chordSheets) {
                if (cs.id.has_value() && *cs.id == *sheetId) {
                    return &cs;
                }
            }
        }
        return &chordSheets.front();
    }

    std::string getEffectiveChordSheetPath(std::optional<int64_t> sheetId = std::nullopt) const {
        if (const auto* cs = findChordSheet(sheetId.has_value() ? sheetId : activeChordSheetId);
            cs != nullptr && !cs->filePath.empty()) {
            return cs->filePath;
        }
        return chordSheetPath;
    }

    bool hasAnyChordSheet() const {
        return !chordSheets.empty() || !chordSheetPath.empty();
    }

    std::string nextDefaultChordSheetVersion() const {
        int maxV = 0;
        for (const auto& cs : chordSheets) {
            if (cs.version.size() >= 2 && (cs.version[0] == 'v' || cs.version[0] == 'V')) {
                bool allDigits = true;
                for (size_t i = 1; i < cs.version.size(); ++i) {
                    if (cs.version[i] < '0' || cs.version[i] > '9') {
                        allDigits = false;
                        break;
                    }
                }
                if (allDigits) {
                    try {
                        maxV = std::max(maxV, std::stoi(cs.version.substr(1)));
                    } catch (...) {}
                }
            }
        }
        const int nextNum = std::max(maxV + 1, static_cast<int>(chordSheets.size()) + 1);
        return "v" + std::to_string(nextNum);
    }

    const SongArrangement* findArrangement(std::optional<int64_t> arrId) const {
        if (arrangements.empty()) return nullptr;
        if (arrId.has_value()) {
            for (const auto& arr : arrangements) {
                if (arr.id.has_value() && *arr.id == *arrId) {
                    return &arr;
                }
            }
        }
        return &arrangements.front();
    }

    SongArrangement* findArrangement(std::optional<int64_t> arrId) {
        if (arrangements.empty()) return nullptr;
        if (arrId.has_value()) {
            for (auto& arr : arrangements) {
                if (arr.id.has_value() && *arr.id == *arrId) {
                    return &arr;
                }
            }
        }
        return &arrangements.front();
    }

    bool hasAnyTracks() const {
        for (const auto& arr : arrangements) {
            if (!arr.tracks.empty()) return true;
        }
        return !tracks.empty();
    }

    std::string toSummary() const {
        std::ostringstream oss;
        oss << title << " - " << artist << " (" << tempo << " BPM, " << key << ", " << timeSignature << ")";
        return oss.str();
    }
};

} // namespace tracks
