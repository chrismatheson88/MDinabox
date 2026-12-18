#pragma once

#include <algorithm>
#include <cctype>
#include <sstream>
#include <string>
#include <vector>

namespace tracks {

struct StageViewPreset {
    std::string id;                    // URL slug, e.g. "lyrics", "chords", "back-wall-tv"
    std::string name;                  // Display name, e.g. "Confidence Lyrics"
    bool showSongHeader = true;        // Song title, artist, live BPM, live key, time sig
    bool showNowNextBanner = true;     // Split NOW / NEXT section banner + countdown
    bool showBeatPulse = true;         // Beat indicator dots / count-in pulse
    bool showWaveformTimeline = false; // Read-only waveform + section blocks + playhead
    bool showLyricsChords = true;      // Scrolling boundary-synced lyrics/chords teleprompter
    bool showMdNotes = true;           // Per-song set-specific MD notes callout (auto-hidden when empty)
    bool sheetMode = false;            // Printable-style one-screen-per-song chord sheet view (manual song scroll, no autoscroll)
    std::string chordMode = "both";    // "both", "lyrics", "chords"
    bool showSetlistSidebar = false;   // Read-only setlist panel
    std::string theme = "dark";        // "dark" or "black"
    std::string fontSize = "large";    // "small", "medium", "large", "xl"
    bool lockViewerControls = false;   // Hides viewer gear menu for unattended TVs/monitors
    bool allowRemoteControl = false;   // Opt-in interactive MD Remote controls (band views stay read-only)

    static std::string sanitizeSlug(const std::string& raw) {
        std::string out;
        out.reserve(raw.size());
        bool prevDash = true;
        for (unsigned char c : raw) {
            if (std::isalnum(c)) {
                out.push_back(static_cast<char>(std::tolower(c)));
                prevDash = false;
            } else if ((c == ' ' || c == '-' || c == '_') && !prevDash) {
                out.push_back('-');
                prevDash = true;
            }
        }
        while (!out.empty() && out.back() == '-') out.pop_back();
        if (out.empty()) return "view";
        if (out.size() > 32) out.resize(32);
        while (!out.empty() && out.back() == '-') out.pop_back();
        return out.empty() ? "view" : out;
    }

    static std::string jsonEscape(const std::string& s) {
        std::string out;
        out.reserve(s.size() + 8);
        for (unsigned char c : s) {
            switch (c) {
                case '\"': out += "\\\""; break;
                case '\\': out += "\\\\"; break;
                case '\b': out += "\\b"; break;
                case '\f': out += "\\f"; break;
                case '\n': out += "\\n"; break;
                case '\r': out += "\\r"; break;
                case '\t': out += "\\t"; break;
                default:
                    if (c < 0x20) {
                        char buf[8];
                        std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned int>(c));
                        out += buf;
                    } else {
                        out.push_back(static_cast<char>(c));
                    }
                    break;
            }
        }
        return out;
    }

    std::string toJson() const {
        std::ostringstream oss;
        oss << "{"
            << "\"id\":\"" << jsonEscape(id) << "\","
            << "\"name\":\"" << jsonEscape(name) << "\","
            << "\"showSongHeader\":" << (showSongHeader ? "true" : "false") << ","
            << "\"showNowNextBanner\":" << (showNowNextBanner ? "true" : "false") << ","
            << "\"showBeatPulse\":" << (showBeatPulse ? "true" : "false") << ","
            << "\"showWaveformTimeline\":" << (showWaveformTimeline ? "true" : "false") << ","
            << "\"showLyricsChords\":" << (showLyricsChords ? "true" : "false") << ","
            << "\"showMdNotes\":" << (showMdNotes ? "true" : "false") << ","
            << "\"sheetMode\":" << (sheetMode ? "true" : "false") << ","
            << "\"chordMode\":\"" << jsonEscape(chordMode) << "\","
            << "\"showSetlistSidebar\":" << (showSetlistSidebar ? "true" : "false") << ","
            << "\"theme\":\"" << jsonEscape(theme) << "\","
            << "\"fontSize\":\"" << jsonEscape(fontSize) << "\","
            << "\"lockViewerControls\":" << (lockViewerControls ? "true" : "false") << ","
            << "\"allowRemoteControl\":" << (allowRemoteControl ? "true" : "false")
            << "}";
        return oss.str();
    }
};

inline StageViewPreset makeDefaultChordSheetsPreset() {
    StageViewPreset p;
    p.id = "sheets";
    p.name = "Chord Sheets";
    p.showSongHeader = true;
    p.showNowNextBanner = false;
    p.showBeatPulse = false;
    p.showWaveformTimeline = false;
    p.showLyricsChords = true;
    p.showMdNotes = true;
    p.sheetMode = true;
    p.chordMode = "both";
    p.showSetlistSidebar = false;
    p.theme = "dark";
    p.fontSize = "medium";
    p.lockViewerControls = false;
    p.allowRemoteControl = false;
    return p;
}

inline StageViewPreset makeDefaultMdRemotePreset() {
    StageViewPreset p;
    p.id = "remote";
    p.name = "MD Remote";
    p.showSongHeader = true;
    p.showNowNextBanner = true;
    p.showBeatPulse = true;
    p.showWaveformTimeline = true;
    p.showLyricsChords = true;
    p.showMdNotes = true;
    p.sheetMode = false;
    p.chordMode = "both";
    p.showSetlistSidebar = true;
    p.theme = "dark";
    p.fontSize = "medium";
    p.lockViewerControls = false;
    p.allowRemoteControl = true;
    return p;
}

inline std::vector<StageViewPreset> getDefaultStageViewPresets() {
    std::vector<StageViewPreset> presets;

    {
        StageViewPreset p;
        p.id = "lyrics";
        p.name = "Confidence Lyrics";
        p.showSongHeader = true;
        p.showNowNextBanner = true;
        p.showBeatPulse = false;
        p.showWaveformTimeline = false;
        p.showLyricsChords = true;
        p.showMdNotes = true;
        p.chordMode = "lyrics";
        p.showSetlistSidebar = false;
        p.theme = "black";
        p.fontSize = "xl";
        p.lockViewerControls = false;
        presets.push_back(std::move(p));
    }
    {
        StageViewPreset p;
        p.id = "chords";
        p.name = "Band Chords";
        p.showSongHeader = true;
        p.showNowNextBanner = true;
        p.showBeatPulse = true;
        p.showWaveformTimeline = false;
        p.showLyricsChords = true;
        p.chordMode = "both";
        p.showSetlistSidebar = false;
        p.theme = "dark";
        p.fontSize = "large";
        p.lockViewerControls = false;
        presets.push_back(std::move(p));
    }
    presets.push_back(makeDefaultChordSheetsPreset());
    {
        StageViewPreset p;
        p.id = "cues";
        p.name = "Drummer Cues";
        p.showSongHeader = true;
        p.showNowNextBanner = true;
        p.showBeatPulse = true;
        p.showWaveformTimeline = true;
        p.showLyricsChords = false;
        p.chordMode = "both";
        p.showSetlistSidebar = true;
        p.theme = "black";
        p.fontSize = "xl";
        p.lockViewerControls = false;
        presets.push_back(std::move(p));
    }
    {
        StageViewPreset p;
        p.id = "live";
        p.name = "Play Live Mirror";
        p.showSongHeader = true;
        p.showNowNextBanner = true;
        p.showBeatPulse = true;
        p.showWaveformTimeline = true;
        p.showLyricsChords = true;
        p.chordMode = "both";
        p.showSetlistSidebar = true;
        p.theme = "dark";
        p.fontSize = "medium";
        p.lockViewerControls = false;
        presets.push_back(std::move(p));
    }
    presets.push_back(makeDefaultMdRemotePreset());

    return presets;
}

inline std::string serializeStageViewPresetsToJson(const std::vector<StageViewPreset>& presets) {
    std::ostringstream oss;
    oss << "[";
    for (size_t i = 0; i < presets.size(); ++i) {
        if (i > 0) oss << ",";
        oss << presets[i].toJson();
    }
    oss << "]";
    return oss.str();
}

} // namespace tracks
