#pragma once

#include "Song.h"
#include <optional>
#include <string>
#include <memory>

namespace tracks {

enum class SongTransitionMode : int {
    StayInCurrentSong = 0,
    CueNextSong = 1,
    AutoplayNextSong = 2,
    Crossfade = 3
};

inline SongTransitionMode clampTransitionMode(int raw) {
    if (raw == 4) return SongTransitionMode::Crossfade; // Legacy Crossfade2Bar value
    if (raw < 0 || raw > 3) return SongTransitionMode::StayInCurrentSong;
    return static_cast<SongTransitionMode>(raw);
}

inline int clampCrossfadeBars(int bars) {
    return (bars < 1) ? 1 : ((bars > 4) ? 4 : bars);
}

inline int getCrossfadeBarsForTransition(SongTransitionMode mode, int crossfadeBars) {
    if (mode == SongTransitionMode::Crossfade) {
        return clampCrossfadeBars(crossfadeBars);
    }
    return 0;
}

struct SetlistEntry {
    std::optional<int64_t> id;
    std::optional<int64_t> setlistId;
    int64_t songId = 0;
    int orderIndex = 0;
    std::optional<int> overrideTempo;
    std::optional<std::string> overrideKey;
    std::optional<std::string> overrideTimeSignature;
    std::optional<int64_t> arrangementId;
    std::optional<int64_t> chordSheetId;
    bool justClick = false;
    PlaybackMode playbackMode = PlaybackMode::Tracks;
    SongTransitionMode transitionMode = SongTransitionMode::StayInCurrentSong;
    int transitionCrossfadeBars = 1;

    // Optional per-set Printable View overrides (nullopt inherits from song->printSettings / entry key)
    std::optional<int> printColumnsOverride;     // 1 or 2
    std::optional<float> printFontSizeOverride;  // 7.0..15.0 pt
    std::optional<int> printCapoOverride;        // 0..11
    std::optional<std::string> printKeyOverride; // Non-empty overrides set effective key for printing
    bool printIncluded = true;

    // Set-specific MD note (copied from song.notes when added to a set; independent thereafter,
    // including when explicitly cleared to ""). nullopt = legacy row inheriting song.notes.
    std::optional<std::string> customNotes;

    std::optional<Song> song;

    bool hasAnyPrintOverride() const {
        return printColumnsOverride.has_value() ||
               printFontSizeOverride.has_value() ||
               printCapoOverride.has_value() ||
               (printKeyOverride.has_value() && !printKeyOverride->empty());
    }

    SongPrintSettings getEffectivePrintSettings() const {
        SongPrintSettings eff = song.has_value() ? song->printSettings : SongPrintSettings{};
        if (printColumnsOverride.has_value()) {
            const int c = *printColumnsOverride;
            eff.columns = (c == 1 || c == 2) ? c : -1;
        }
        if (printFontSizeOverride.has_value()) {
            eff.fontSizePt = (*printFontSizeOverride > 0.0f)
                ? std::clamp(*printFontSizeOverride, 7.0f, 15.0f)
                : 0.0f;
        }
        if (printCapoOverride.has_value()) {
            eff.capoFret = std::clamp(*printCapoOverride, 0, 11);
        }
        if (printKeyOverride.has_value() && !printKeyOverride->empty()) {
            eff.key = *printKeyOverride;
        } else {
            // In a setlist, default print key follows the setlist entry's effective key
            eff.key = getEffectiveKey();
        }
        return eff;
    }

    // Returns the selected arrangement regardless of playback mode,
    // so arrangement sections, timed autoscroll, tempo/key, and chord sheet flow remain available in Click Loop & Just Guide modes.
    const SongArrangement* getSelectedArrangement() const {
        if (!song.has_value()) return nullptr;
        return song->findArrangement(arrangementId);
    }

    PlaybackMode getRequestedPlaybackMode() const {
        if (playbackMode != PlaybackMode::Tracks) return playbackMode;
        return justClick ? PlaybackMode::ClickLoop : PlaybackMode::Tracks;
    }

    PlaybackMode getEffectivePlaybackMode() const {
        const auto* arr = getSelectedArrangement();
        if (arr == nullptr) {
            return PlaybackMode::ClickLoop;
        }
        const PlaybackMode req = getRequestedPlaybackMode();
        if (req == PlaybackMode::Tracks && arr->tracks.empty()) {
            return PlaybackMode::JustGuide;
        }
        return req;
    }

    void setPlaybackMode(PlaybackMode mode) {
        playbackMode = mode;
        justClick = (mode == PlaybackMode::ClickLoop);
    }

    const SongChordSheet* getSelectedChordSheet() const {
        if (!song.has_value()) return nullptr;
        return song->findChordSheet(chordSheetId);
    }

    std::string getEffectiveChordSheetPath() const {
        if (!song.has_value()) return {};
        return song->getEffectiveChordSheetPath(chordSheetId);
    }

    int getEffectiveTempo() const {
        if (overrideTempo.has_value() && *overrideTempo > 0)
            return *overrideTempo;
        if (const auto* arr = getSelectedArrangement(); arr != nullptr && arr->tempo > 0)
            return arr->tempo;
        return song ? song->tempo : 120;
    }

    std::string getEffectiveKey() const {
        if (overrideKey.has_value() && !overrideKey->empty())
            return *overrideKey;
        if (const auto* arr = getSelectedArrangement(); arr != nullptr && !arr->key.empty())
            return arr->key;
        return song ? song->key : "C";
    }

    std::string getEffectiveTimeSignature() const {
        if (overrideTimeSignature.has_value() && !overrideTimeSignature->empty())
            return *overrideTimeSignature;
        if (const auto* arr = getSelectedArrangement(); arr != nullptr && !arr->timeSignature.empty())
            return arr->timeSignature;
        return song ? song->timeSignature : "4/4";
    }

    std::string getEffectiveNotes() const {
        if (customNotes.has_value())
            return *customNotes;
        return song ? song->notes : "";
    }
};

} // namespace tracks
