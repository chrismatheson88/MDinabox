#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <algorithm>
#include <array>
#include <cctype>
#include <optional>
#include <string>

namespace tracks {

enum class ControlAction : int {
    // Core default controls (always visible in Settings)
    PlayPause = 0,
    Stop = 1,
    FadeOutStop = 2,
    RepeatSection = 3,
    SkipBackSection = 4,
    SkipForwardSection = 5,
    PreviousSong = 6,
    NextSong = 7,
    TapTempo = 8,

    // Optional Transport & Arrangement controls (unassigned by default)
    BackToStart = 9,
    TempoUp = 10,
    TempoDown = 11,
    KeyUp = 12,
    KeyDown = 13,
    ToggleJustClick = 14,
    ToggleEighths = 15,
    ToggleSixteenths = 16,
    CancelQueuedJump = 17,
    CycleTransitionMode = 18,
    ResetToDefaults = 19,

    // Optional Direct Section Jump controls (unassigned by default)
    JumpSection1 = 20,
    JumpSection2 = 21,
    JumpSection3 = 22,
    JumpSection4 = 23,
    JumpSection5 = 24,
    JumpSection6 = 25,
    JumpSection7 = 26,
    JumpSection8 = 27,

    // Optional Mixer Mute & Solo controls (unassigned by default)
    MuteClick = 28,
    SoloClick = 29,
    MuteGuide = 30,
    SoloGuide = 31,
    ClearAllSolos = 32,
    MuteTrack1 = 33,
    MuteTrack2 = 34,
    MuteTrack3 = 35,
    MuteTrack4 = 36,
    MuteTrack5 = 37,
    MuteTrack6 = 38,
    SoloTrack1 = 39,
    SoloTrack2 = 40,
    SoloTrack3 = 41,
    SoloTrack4 = 42,
    SoloTrack5 = 43,
    SoloTrack6 = 44,

    // Optional Continuous MIDI CC Volume Faders (0-127, unassigned by default)
    VolumeMaster = 45,
    VolumeClick = 46,
    VolumeGuide = 47,
    VolumeTrack1 = 48,
    VolumeTrack2 = 49,
    VolumeTrack3 = 50,
    VolumeTrack4 = 51,
    VolumeTrack5 = 52,
    VolumeTrack6 = 53,
    GoToClick = 54,
    ToggleAmbientPad = 55,

    Count = 56
};

struct ControlActionMeta {
    ControlAction action;
    const char* settingKey;
    const char* displayName;
    const char* shortcutLabel;
    const char* category;
    bool isDefaultVisible = true;
    bool isContinuousCc = false;
};

inline const std::array<ControlActionMeta, static_cast<size_t>(ControlAction::Count)>& getAllControlActionMeta() {
    static const std::array<ControlActionMeta, static_cast<size_t>(ControlAction::Count)> kMeta = {{
        // Core default controls
        { ControlAction::PlayPause,           "play_pause",      "Play / Pause",             "Space", "Core", true,  false },
        { ControlAction::Stop,                "stop",            "Stop",                     "Esc",   "Core", true,  false },
        { ControlAction::FadeOutStop,         "fade_out",        "Fade Out & Stop (4s)",     "F",     "Core", true,  false },
        { ControlAction::RepeatSection,       "repeat",          "Repeat / Click Loop",      "R",     "Core", true,  false },
        { ControlAction::SkipBackSection,     "skip_back",       "Previous Section",         "Left",  "Core", true,  false },
        { ControlAction::SkipForwardSection,  "skip_forward",    "Next Section",             "Right", "Core", true,  false },
        { ControlAction::PreviousSong,        "prev_song",       "Previous Song",            "[",     "Core", true,  false },
        { ControlAction::NextSong,            "next_song",       "Next Song",                "]",     "Core", true,  false },
        { ControlAction::TapTempo,            "tap_tempo",       "Tap Tempo",                "T",     "Core", true,  false },

        // Optional Transport & Arrangement
        { ControlAction::BackToStart,         "back_to_start",   "Back to Start (Click)",    "", "Transport & Arrangement", false, false },
        { ControlAction::TempoUp,             "tempo_up",        "Tempo +1 BPM",             "", "Transport & Arrangement", false, false },
        { ControlAction::TempoDown,           "tempo_down",      "Tempo -1 BPM",             "", "Transport & Arrangement", false, false },
        { ControlAction::KeyUp,               "key_up",          "Key +1 Semitone",          "", "Transport & Arrangement", false, false },
        { ControlAction::KeyDown,             "key_down",        "Key -1 Semitone",          "", "Transport & Arrangement", false, false },
        { ControlAction::ToggleJustClick,     "toggle_click_only","Toggle Click Loop",        "", "Transport & Arrangement", false, false },
        { ControlAction::ToggleEighths,       "toggle_eighths",  "Toggle 8th Click",         "", "Transport & Arrangement", false, false },
        { ControlAction::ToggleSixteenths,    "toggle_sixteenths","Toggle 16th Click",       "", "Transport & Arrangement", false, false },
        { ControlAction::CancelQueuedJump,    "cancel_jump",     "Cancel Queued Jump",       "", "Transport & Arrangement", false, false },
        { ControlAction::CycleTransitionMode, "cycle_transition","Cycle End Transition",     "", "Transport & Arrangement", false, false },
        { ControlAction::ResetToDefaults,     "reset_defaults",  "Reset Song to Defaults",   "", "Transport & Arrangement", false, false },

        // Optional Direct Section Jumps
        { ControlAction::JumpSection1,        "jump_sec_1",      "Jump to Section 1",        "", "Direct Section Jumps", false, false },
        { ControlAction::JumpSection2,        "jump_sec_2",      "Jump to Section 2",        "", "Direct Section Jumps", false, false },
        { ControlAction::JumpSection3,        "jump_sec_3",      "Jump to Section 3",        "", "Direct Section Jumps", false, false },
        { ControlAction::JumpSection4,        "jump_sec_4",      "Jump to Section 4",        "", "Direct Section Jumps", false, false },
        { ControlAction::JumpSection5,        "jump_sec_5",      "Jump to Section 5",        "", "Direct Section Jumps", false, false },
        { ControlAction::JumpSection6,        "jump_sec_6",      "Jump to Section 6",        "", "Direct Section Jumps", false, false },
        { ControlAction::JumpSection7,        "jump_sec_7",      "Jump to Section 7",        "", "Direct Section Jumps", false, false },
        { ControlAction::JumpSection8,        "jump_sec_8",      "Jump to Section 8",        "", "Direct Section Jumps", false, false },

        // Optional Mixer Mute & Solo
        { ControlAction::MuteClick,           "mute_click",      "Mute Click",               "", "Mixer Mute & Solo", false, false },
        { ControlAction::SoloClick,           "solo_click",      "Solo Click",               "", "Mixer Mute & Solo", false, false },
        { ControlAction::MuteGuide,           "mute_guide",      "Mute Guide",               "", "Mixer Mute & Solo", false, false },
        { ControlAction::SoloGuide,           "solo_guide",      "Solo Guide",               "", "Mixer Mute & Solo", false, false },
        { ControlAction::ClearAllSolos,       "clear_solos",     "Clear All Solos",          "", "Mixer Mute & Solo", false, false },
        { ControlAction::MuteTrack1,          "mute_track_1",    "Mute Track 1",             "", "Mixer Mute & Solo", false, false },
        { ControlAction::MuteTrack2,          "mute_track_2",    "Mute Track 2",             "", "Mixer Mute & Solo", false, false },
        { ControlAction::MuteTrack3,          "mute_track_3",    "Mute Track 3",             "", "Mixer Mute & Solo", false, false },
        { ControlAction::MuteTrack4,          "mute_track_4",    "Mute Track 4",             "", "Mixer Mute & Solo", false, false },
        { ControlAction::MuteTrack5,          "mute_track_5",    "Mute Track 5",             "", "Mixer Mute & Solo", false, false },
        { ControlAction::MuteTrack6,          "mute_track_6",    "Mute Track 6",             "", "Mixer Mute & Solo", false, false },
        { ControlAction::SoloTrack1,          "solo_track_1",    "Solo Track 1",             "", "Mixer Mute & Solo", false, false },
        { ControlAction::SoloTrack2,          "solo_track_2",    "Solo Track 2",             "", "Mixer Mute & Solo", false, false },
        { ControlAction::SoloTrack3,          "solo_track_3",    "Solo Track 3",             "", "Mixer Mute & Solo", false, false },
        { ControlAction::SoloTrack4,          "solo_track_4",    "Solo Track 4",             "", "Mixer Mute & Solo", false, false },
        { ControlAction::SoloTrack5,          "solo_track_5",    "Solo Track 5",             "", "Mixer Mute & Solo", false, false },
        { ControlAction::SoloTrack6,          "solo_track_6",    "Solo Track 6",             "", "Mixer Mute & Solo", false, false },

        // Optional Continuous MIDI CC Volume Faders
        { ControlAction::VolumeMaster,        "vol_master",      "Fader: Master Volume",     "", "MIDI CC Volume Faders", false, true },
        { ControlAction::VolumeClick,         "vol_click",       "Fader: Click Volume",      "", "MIDI CC Volume Faders", false, true },
        { ControlAction::VolumeGuide,         "vol_guide",       "Fader: Guide Volume",      "", "MIDI CC Volume Faders", false, true },
        { ControlAction::VolumeTrack1,        "vol_track_1",     "Fader: Track 1 Volume",    "", "MIDI CC Volume Faders", false, true },
        { ControlAction::VolumeTrack2,        "vol_track_2",     "Fader: Track 2 Volume",    "", "MIDI CC Volume Faders", false, true },
        { ControlAction::VolumeTrack3,        "vol_track_3",     "Fader: Track 3 Volume",    "", "MIDI CC Volume Faders", false, true },
        { ControlAction::VolumeTrack4,        "vol_track_4",     "Fader: Track 4 Volume",    "", "MIDI CC Volume Faders", false, true },
        { ControlAction::VolumeTrack5,        "vol_track_5",     "Fader: Track 5 Volume",    "", "MIDI CC Volume Faders", false, true },
        { ControlAction::VolumeTrack6,        "vol_track_6",     "Fader: Track 6 Volume",    "", "MIDI CC Volume Faders", false, true },
        { ControlAction::GoToClick,           "go_to_click",     "Go to Click (Revert)",     "", "Transport & Arrangement", false, false },
        { ControlAction::ToggleAmbientPad,    "toggle_pad",      "Toggle Ambient Pad",       "", "Transport & Arrangement", false, false }
    }};
    return kMeta;
}

inline const ControlActionMeta& getControlActionMeta(ControlAction action) {
    const auto& all = getAllControlActionMeta();
    const size_t idx = std::clamp<size_t>(static_cast<size_t>(action), 0, all.size() - 1);
    return all[idx];
}

enum class MidiBindingType : int {
    None = 0,
    NoteOn = 1,
    ControlChange = 2,
    ProgramChange = 3
};

struct MidiBinding {
    MidiBindingType type = MidiBindingType::None;
    int channel = 0; // 1..16, or 0 for Any
    int data1 = 0;   // Note number, CC number, or Program number (0..127)

    bool isValid() const {
        return type != MidiBindingType::None && channel >= 0 && channel <= 16 && data1 >= 0 && data1 <= 127;
    }

    bool operator==(const MidiBinding& o) const {
        return type == o.type && channel == o.channel && data1 == o.data1;
    }

    // Extract a trigger binding from an incoming MIDI message.
    // When continuousCc == true, accepts any CC value (0..127) for fader/knob mapping;
    // otherwise accepts Note On (vel > 0), CC (>= 64), or Program Change.
    static std::optional<MidiBinding> fromIncomingMessage(const juce::MidiMessage& msg, bool continuousCc = false) {
        if (continuousCc) {
            if (msg.isController()) {
                return MidiBinding{ MidiBindingType::ControlChange, msg.getChannel(), msg.getControllerNumber() };
            }
            return std::nullopt;
        }
        if (msg.isNoteOn(false)) { // velocity > 0 only
            return MidiBinding{ MidiBindingType::NoteOn, msg.getChannel(), msg.getNoteNumber() };
        }
        if (msg.isController() && msg.getControllerValue() >= 64) {
            return MidiBinding{ MidiBindingType::ControlChange, msg.getChannel(), msg.getControllerNumber() };
        }
        if (msg.isProgramChange()) {
            return MidiBinding{ MidiBindingType::ProgramChange, msg.getChannel(), msg.getProgramChangeNumber() };
        }
        return std::nullopt;
    }

    bool matches(const juce::MidiMessage& msg, bool continuousCc = false) const {
        if (!isValid()) return false;
        auto incoming = fromIncomingMessage(msg, continuousCc);
        if (!incoming.has_value()) return false;
        if (incoming->type != type || incoming->data1 != data1) return false;
        return (channel == 0 || incoming->channel == channel);
    }

    std::string serialize() const {
        if (!isValid()) return "";
        const char* prefix = "";
        switch (type) {
            case MidiBindingType::NoteOn:        prefix = "note"; break;
            case MidiBindingType::ControlChange: prefix = "cc"; break;
            case MidiBindingType::ProgramChange: prefix = "pc"; break;
            case MidiBindingType::None:
            default: return "";
        }
        return std::string(prefix) + ":" + std::to_string(channel) + ":" + std::to_string(data1);
    }

    static std::optional<MidiBinding> deserialize(const std::string& raw) {
        if (raw.empty()) return std::nullopt;
        const auto p1 = raw.find(':');
        if (p1 == std::string::npos) return std::nullopt;
        const auto p2 = raw.find(':', p1 + 1);
        if (p2 == std::string::npos) return std::nullopt;

        const std::string kind = raw.substr(0, p1);
        MidiBinding b;
        if (kind == "note") b.type = MidiBindingType::NoteOn;
        else if (kind == "cc") b.type = MidiBindingType::ControlChange;
        else if (kind == "pc") b.type = MidiBindingType::ProgramChange;
        else return std::nullopt;

        try {
            b.channel = std::stoi(raw.substr(p1 + 1, p2 - p1 - 1));
            b.data1 = std::stoi(raw.substr(p2 + 1));
        } catch (...) {
            return std::nullopt;
        }
        return b.isValid() ? std::optional<MidiBinding>(b) : std::nullopt;
    }

    std::string toDisplayString() const {
        if (!isValid()) return "--";
        std::string chPrefix = (channel > 0) ? ("Ch " + std::to_string(channel) + " ") : "Any ";
        switch (type) {
            case MidiBindingType::NoteOn: {
                static const char* kNotes[12] = { "C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B" };
                const int octave = (data1 / 12) - 1;
                return chPrefix + "Note " + std::string(kNotes[data1 % 12]) + std::to_string(octave) +
                       " (" + std::to_string(data1) + ")";
            }
            case MidiBindingType::ControlChange:
                return chPrefix + "CC " + std::to_string(data1);
            case MidiBindingType::ProgramChange:
                return chPrefix + "PC " + std::to_string(data1);
            case MidiBindingType::None:
            default:
                return "--";
        }
    }
};

struct KeyBinding {
    static constexpr int kModShift = 1 << 0;
    static constexpr int kModCtrl  = 1 << 1;
    static constexpr int kModAlt   = 1 << 2;
    static constexpr int kModCmd   = 1 << 3;

    int keyCode = 0;   // JUCE KeyPress keyCode (ASCII letters normalized to uppercase A-Z)
    int modifiers = 0; // Bitmask of kModShift | kModCtrl | kModAlt | kModCmd

    bool isValid() const { return keyCode != 0; }

    bool operator==(const KeyBinding& o) const {
        return keyCode == o.keyCode && modifiers == o.modifiers;
    }

    static int normalizeKeyCode(int kc) {
        if (kc >= 'a' && kc <= 'z') {
            return kc - 'a' + 'A';
        }
        return kc;
    }

    static KeyBinding defaultForAction(ControlAction action) {
        switch (action) {
            case ControlAction::PlayPause:          return { juce::KeyPress::spaceKey, 0 };
            case ControlAction::Stop:               return { juce::KeyPress::escapeKey, 0 };
            case ControlAction::FadeOutStop:        return { 'F', 0 };
            case ControlAction::RepeatSection:      return { 'R', 0 };
            case ControlAction::SkipBackSection:    return { juce::KeyPress::leftKey, 0 };
            case ControlAction::SkipForwardSection: return { juce::KeyPress::rightKey, 0 };
            case ControlAction::PreviousSong:       return { '[', 0 };
            case ControlAction::NextSong:           return { ']', 0 };
            case ControlAction::TapTempo:           return { 'T', 0 };
            case ControlAction::Count:
            default:                                return { 0, 0 };
        }
    }

    static std::optional<KeyBinding> fromKeyPress(const juce::KeyPress& kp) {
        int kc = normalizeKeyCode(kp.getKeyCode());
        if (kc == 0) {
            const auto ch = kp.getTextCharacter();
            if (ch > 0 && ch < 128) {
                kc = normalizeKeyCode(static_cast<int>(ch));
            }
        }
        if (kc == 0) return std::nullopt;

        const auto mods = kp.getModifiers();
        int m = 0;
        if (mods.isShiftDown())   m |= kModShift;
        if (mods.isCtrlDown())    m |= kModCtrl;
        if (mods.isAltDown())     m |= kModAlt;
        if (mods.isCommandDown()) m |= kModCmd;
        return KeyBinding{ kc, m };
    }

    bool matches(const juce::KeyPress& kp) const {
        if (!isValid()) return false;
        auto incoming = fromKeyPress(kp);
        return incoming.has_value() && (*incoming == *this);
    }

    std::string serialize() const {
        if (!isValid()) return "none";
        return std::to_string(modifiers) + ":" + std::to_string(keyCode);
    }

    static std::optional<KeyBinding> deserialize(const std::string& raw) {
        if (raw.empty() || raw == "none") return std::nullopt;
        const auto sep = raw.find(':');
        if (sep == std::string::npos) return std::nullopt;
        try {
            int m = std::stoi(raw.substr(0, sep));
            int kc = normalizeKeyCode(std::stoi(raw.substr(sep + 1)));
            if (kc == 0 || m < 0 || m > (kModShift | kModCtrl | kModAlt | kModCmd)) {
                return std::nullopt;
            }
            return KeyBinding{ kc, m };
        } catch (...) {
            return std::nullopt;
        }
    }

    std::string toDisplayString() const {
        if (!isValid()) return "--";
        std::string out;
        if (modifiers & kModCmd)   out += "Cmd+";
        if (modifiers & kModCtrl)  out += "Ctrl+";
        if (modifiers & kModAlt)   out += "Alt+";
        if (modifiers & kModShift) out += "Shift+";

        if (keyCode == juce::KeyPress::spaceKey)          out += "Space";
        else if (keyCode == juce::KeyPress::escapeKey)    out += "Esc";
        else if (keyCode == juce::KeyPress::returnKey)    out += "Enter";
        else if (keyCode == juce::KeyPress::tabKey)       out += "Tab";
        else if (keyCode == juce::KeyPress::backspaceKey) out += "Bksp";
        else if (keyCode == juce::KeyPress::deleteKey)    out += "Del";
        else if (keyCode == juce::KeyPress::leftKey)      out += "Left";
        else if (keyCode == juce::KeyPress::rightKey)     out += "Right";
        else if (keyCode == juce::KeyPress::upKey)        out += "Up";
        else if (keyCode == juce::KeyPress::downKey)      out += "Down";
        else if (keyCode == juce::KeyPress::pageUpKey)    out += "PgUp";
        else if (keyCode == juce::KeyPress::pageDownKey)  out += "PgDn";
        else if (keyCode == juce::KeyPress::homeKey)      out += "Home";
        else if (keyCode == juce::KeyPress::endKey)       out += "End";
        else if (keyCode >= juce::KeyPress::F1Key && keyCode <= juce::KeyPress::F12Key) {
            out += "F" + std::to_string(1 + (keyCode - juce::KeyPress::F1Key));
        } else if (keyCode >= 33 && keyCode <= 126) {
            out.push_back(static_cast<char>(keyCode));
        } else {
            out += "Key" + std::to_string(keyCode);
        }
        return out;
    }
};

} // namespace tracks
