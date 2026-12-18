#pragma once

#include "../Models/Song.h"
#include "../Models/SetlistEntry.h"
#include <algorithm>
#include <string>
#include <vector>

namespace tracks {

struct SectionSpan {
    std::string name;
    std::string normalizedKey;
    bool isCount = false;
    int startBar = 0; // Metronome bar index (inclusive)
    int endBar = 0;   // Metronome bar index (exclusive)
    bool isPreSong = false;
    std::string direction;
    std::string cueKey;
    std::string midiCue;
};

struct SectionContext {
    int currentSectionIndex = -1; // -1 when in prepended 2-bar count-in before Section 0
    int naturalNextIndex = 0;     // Section index that will play naturally when current finishes (or N for song end)
    int boundaryBar = 0;          // Metronome bar where current section finishes
};

inline int computeLeadingPreSongBars(const std::vector<SongSection>& sections) {
    int bars = 0;
    size_t idx = 0;
    while (idx < sections.size() && sections[idx].isPreSongSection()) {
        bars += std::max(1, sections[idx].lengthBars);
        ++idx;
    }
    return bars;
}

inline int computePostPreSongCountBars(const std::vector<SongSection>& sections) {
    size_t idx = 0;
    while (idx < sections.size() && sections[idx].isPreSongSection()) {
        ++idx;
    }
    if (idx == 0) return 0;
    int bars = 0;
    while (idx < sections.size() && sections[idx].isCountSection()) {
        bars += std::max(1, sections[idx].lengthBars);
        ++idx;
    }
    return bars;
}

// Duplicates the section at `index` directly below it (`index + 1`), reindexes orderIndex,
// and returns the newly inserted index (or -1 if `index` is out of range).
inline int duplicateSectionAt(std::vector<SongSection>& sections, int index) {
    const int n = static_cast<int>(sections.size());
    if (index < 0 || index >= n) return -1;
    SongSection copy;
    copy.name = sections[static_cast<size_t>(index)].name;
    copy.lengthBars = std::max(1, sections[static_cast<size_t>(index)].lengthBars);
    copy.clickEighths = sections[static_cast<size_t>(index)].clickEighths;
    copy.clickSixteenths = sections[static_cast<size_t>(index)].clickSixteenths;
    copy.direction = sections[static_cast<size_t>(index)].direction;
    copy.midiCue = sections[static_cast<size_t>(index)].midiCue;
    const int insertIdx = index + 1;
    sections.insert(sections.begin() + insertIdx, std::move(copy));
    for (size_t i = 0; i < sections.size(); ++i) {
        sections[i].orderIndex = static_cast<int>(i);
    }
    return insertIdx;
}

// Reorders the section at `fromIndex` to the drop insertion slot `insertSlot` (in [0, sections.size()]),
// reindexes orderIndex, and returns the resulting index of the moved section (or -1 if invalid).
inline int reorderSectionToInsertionSlot(std::vector<SongSection>& sections, int fromIndex, int insertSlot) {
    const int n = static_cast<int>(sections.size());
    if (fromIndex < 0 || fromIndex >= n || insertSlot < 0 || insertSlot > n) return -1;
    int destIndex = (insertSlot > fromIndex) ? (insertSlot - 1) : insertSlot;
    destIndex = std::clamp(destIndex, 0, n - 1);
    if (destIndex == fromIndex) return destIndex;

    SongSection moved = std::move(sections[static_cast<size_t>(fromIndex)]);
    sections.erase(sections.begin() + fromIndex);
    sections.insert(sections.begin() + destIndex, std::move(moved));
    for (size_t i = 0; i < sections.size(); ++i) {
        sections[i].orderIndex = static_cast<int>(i);
    }
    return destIndex;
}

inline int computeLeadingCountBars(const std::vector<SongSection>& sections) {
    int bars = 0;
    size_t idx = 0;
    while (idx < sections.size() && sections[idx].isCountSection()) {
        bars += std::max(1, sections[idx].lengthBars);
        ++idx;
    }
    return bars;
}

inline int computePrependedCountBars(int leadingCountBars) {
    return std::max(0, 2 - std::max(0, leadingCountBars));
}

inline std::vector<SectionSpan> buildSectionSpans(const std::vector<SongSection>& sections,
                                                  int prependedCountBars) {
    std::vector<SectionSpan> spans;
    spans.reserve(sections.size());
    int cursorBar = std::max(0, prependedCountBars);
    for (const auto& sec : sections) {
        int len = std::max(1, sec.lengthBars);
        SectionSpan span;
        span.name = sec.name;
        span.normalizedKey = sec.normalizedKey();
        span.direction = sec.trimmedDirection();
        span.cueKey = sec.guideCueKey();
        span.midiCue = sec.midiCue;
        span.isCount = sec.isCountSection();
        span.isPreSong = sec.isPreSongSection();
        span.startBar = cursorBar;
        span.endBar = cursorBar + len;
        spans.push_back(std::move(span));
        cursorBar = span.endBar;
    }
    return spans;
}

inline std::vector<SectionSpan> buildSectionSpans(const std::vector<SongSection>& sections,
                                                  bool hasLeadingCountSection) {
    const int prepended = (computeLeadingPreSongBars(sections) > 0)
                              ? 0
                              : (hasLeadingCountSection
                                     ? computePrependedCountBars(computeLeadingCountBars(sections))
                                     : 2);
    return buildSectionSpans(sections, prepended);
}

// Builds section spans aligned to Click Loop playback's fixed 2-bar count-in [0, 2).
// Skips leading Pre Song / Count scaffolding so bar 2 aligns with the first musical section.
inline std::vector<SectionSpan> buildClickLoopSectionSpans(const std::vector<SongSection>& sections) {
    size_t idx = 0;
    while (idx < sections.size() && (sections[idx].isPreSongSection() || sections[idx].isCountSection())) {
        ++idx;
    }
    if (idx >= sections.size()) {
        return {};
    }
    std::vector<SongSection> musical(sections.begin() + static_cast<std::ptrdiff_t>(idx), sections.end());
    return buildSectionSpans(musical, 2);
}

inline SectionContext computeSectionContext(const std::vector<SectionSpan>& spans, int currentBar) {
    SectionContext ctx;
    const int n = static_cast<int>(spans.size());
    if (n == 0) {
        return ctx;
    }

    if (currentBar < spans.front().startBar) {
        ctx.currentSectionIndex = -1;
        ctx.naturalNextIndex = 0;
        ctx.boundaryBar = spans.front().startBar;
        return ctx;
    }

    for (int i = 0; i < n; ++i) {
        if (currentBar >= spans[static_cast<size_t>(i)].startBar &&
            currentBar < spans[static_cast<size_t>(i)].endBar) {
            ctx.currentSectionIndex = i;
            ctx.naturalNextIndex = i + 1;
            ctx.boundaryBar = spans[static_cast<size_t>(i)].endBar;
            return ctx;
        }
    }

    // Past the last defined section (trailing audio tail): jump at the end of the current bar.
    ctx.currentSectionIndex = n - 1;
    ctx.naturalNextIndex = n;
    ctx.boundaryBar = currentBar + 1;
    return ctx;
}

// Compute the updated queued section index (-1 means no override / play natural next)
// given the current section context, currently queued section (-1 if none), and delta (-1 or +1).
inline int computeNextQueuedSection(int sectionCount,
                                    const SectionContext& ctx,
                                    int currentQueuedIndex,
                                    int delta) {
    if (sectionCount <= 0 || delta == 0) {
        return -1;
    }

    const int cursor = (currentQueuedIndex >= 0 && currentQueuedIndex < sectionCount)
                           ? currentQueuedIndex
                           : ctx.naturalNextIndex;

    const int maxTarget = (ctx.naturalNextIndex >= sectionCount) ? sectionCount : (sectionCount - 1);
    const int nextTarget = std::clamp(cursor + delta, 0, maxTarget);

    if (nextTarget == ctx.naturalNextIndex || nextTarget >= sectionCount) {
        return -1;
    }
    return nextTarget;
}

inline bool canSkipSectionInDirection(int sectionCount,
                                      const SectionContext& ctx,
                                      int currentQueuedIndex,
                                      int delta) {
    if (sectionCount <= 0 || delta == 0) {
        return false;
    }

    const int cursor = (currentQueuedIndex >= 0 && currentQueuedIndex < sectionCount)
                           ? currentQueuedIndex
                           : ctx.naturalNextIndex;
    const int maxTarget = (ctx.naturalNextIndex >= sectionCount) ? sectionCount : (sectionCount - 1);
    const int nextTarget = std::clamp(cursor + delta, 0, maxTarget);
    return nextTarget != cursor;
}

inline bool canRepeatCurrentSection(int sectionCount, const SectionContext& ctx) {
    return sectionCount > 0 && ctx.currentSectionIndex >= 0 && ctx.currentSectionIndex < sectionCount;
}

// Return the index of the first non-count section (the section that naturally begins after any leading count-in),
// or 0 if all sections are count sections, or -1 if spans is empty.
inline int getDefaultStartSectionIndex(const std::vector<SectionSpan>& spans) {
    const int n = static_cast<int>(spans.size());
    if (n == 0) return -1;
    for (int i = 0; i < n; ++i) {
        if (!spans[static_cast<size_t>(i)].isCount) {
            return i;
        }
    }
    return 0;
}

// Compute the updated pre-play start section index (-1 means normal start from the beginning of the song)
// when stepping back/forward while stopped.
inline int computeNextStartSection(const std::vector<SectionSpan>& spans,
                                   int currentStartIndex,
                                   int delta) {
    const int n = static_cast<int>(spans.size());
    if (n == 0 || delta == 0) return -1;

    const int baseIdx = getDefaultStartSectionIndex(spans);
    if (baseIdx < 0) return -1;

    const int cursor = (currentStartIndex >= baseIdx && currentStartIndex < n) ? currentStartIndex : baseIdx;
    const int next = std::clamp(cursor + delta, baseIdx, n - 1);
    return (next == baseIdx) ? -1 : next;
}

inline bool canStepStartSection(const std::vector<SectionSpan>& spans,
                                int currentStartIndex,
                                int delta) {
    const int n = static_cast<int>(spans.size());
    if (n == 0 || delta == 0) return false;

    const int baseIdx = getDefaultStartSectionIndex(spans);
    if (baseIdx < 0) return false;

    const int cursor = (currentStartIndex >= baseIdx && currentStartIndex < n) ? currentStartIndex : baseIdx;
    const int next = std::clamp(cursor + delta, baseIdx, n - 1);
    return next != cursor;
}

// Toggle repeating the currently playing section:
// - If already queued to repeat currentSectionIndex, cancels and returns -1.
// - Otherwise queues currentSectionIndex (or returns -1 if not currently inside a section).
inline int computeToggleRepeatCurrentSection(int sectionCount,
                                             const SectionContext& ctx,
                                             int currentQueuedIndex) {
    if (!canRepeatCurrentSection(sectionCount, ctx)) {
        return -1;
    }
    if (currentQueuedIndex == ctx.currentSectionIndex) {
        return -1;
    }
    return ctx.currentSectionIndex;
}

// Compute the updated pre-play start section index when clicking a specific section directly while stopped.
// Clicking the default first non-count section, a leading count section before it, or the already-selected
// start section resets back to normal song start (-1).
inline int computeDirectStartSection(const std::vector<SectionSpan>& spans,
                                     int currentStartIndex,
                                     int clickedIndex) {
    const int n = static_cast<int>(spans.size());
    if (n == 0 || clickedIndex < 0 || clickedIndex >= n) return -1;

    const int baseIdx = getDefaultStartSectionIndex(spans);
    if (baseIdx < 0 || clickedIndex <= baseIdx) return -1;
    if (currentStartIndex == clickedIndex) return -1;
    return clickedIndex;
}

// Compute the updated queued section index when clicking a specific section directly while playing.
// Clicking the already-queued section or the section that will naturally play next cancels any override (-1).
// Clicking the currently playing section queues a repeat of that section.
inline int computeDirectQueuedSection(int sectionCount,
                                      const SectionContext& ctx,
                                      int currentQueuedIndex,
                                      int clickedIndex) {
    if (sectionCount <= 0 || clickedIndex < 0 || clickedIndex >= sectionCount) {
        return -1;
    }
    if (clickedIndex == currentQueuedIndex || clickedIndex == ctx.naturalNextIndex) {
        return -1;
    }
    return clickedIndex;
}

struct SongTransitionTriggerPlan {
    int64_t endBar = 0;       // Timeline bar where the current song ends
    int64_t triggerBar = 0;   // Timeline bar where transition fires (< endBar for Crossfade 1/2 bar)
    bool isCrossfade = false; // True when firing early with outgoing track fade-out
};

inline SongTransitionTriggerPlan computeSongTransitionPlan(int64_t prependedCountBars,
                                                           int64_t trackBars,
                                                           SongTransitionMode mode,
                                                           int crossfadeBars,
                                                           bool hasNextSong) {
    SongTransitionTriggerPlan plan;
    const int64_t safePrepended = std::max<int64_t>(0, prependedCountBars);
    const int64_t safeTrackBars = std::max<int64_t>(1, trackBars);
    plan.endBar = safePrepended + safeTrackBars;
    plan.triggerBar = plan.endBar;
    plan.isCrossfade = false;

    if (!hasNextSong) {
        return plan;
    }

    const int xfBars = getCrossfadeBarsForTransition(mode, crossfadeBars);
    if (xfBars > 0 && safeTrackBars > 1) {
        const int64_t effectiveXf = std::min<int64_t>(xfBars, safeTrackBars - 1);
        plan.triggerBar = plan.endBar - effectiveXf;
        plan.isCrossfade = true;
    }
    return plan;
}

// State machine for click-only ("Just click") bar looping and queued "Back to Start" restarts.
struct ClickLoopController {
    bool loopEnabled = true;
    int stopBar = -1;
    bool restartQueued = false;
    int restartBoundaryBar = -1;
    bool restoreLoopAfterRestart = true;

    void reset() {
        loopEnabled = true;
        stopBar = -1;
        restartQueued = false;
        restartBoundaryBar = -1;
        restoreLoopAfterRestart = true;
    }

    void onPlayStarted(bool structuredTimeline) {
        restartQueued = false;
        restartBoundaryBar = -1;
        restoreLoopAfterRestart = true;
        stopBar = (!structuredTimeline && !loopEnabled) ? 3 : -1;
    }

    void cancelRestartKeepingCurrentState(bool isPlaying, int currentBar) {
        if (!restartQueued) return;
        restartQueued = false;
        restartBoundaryBar = -1;
        loopEnabled = restoreLoopAfterRestart;
        restoreLoopAfterRestart = true;
        if (loopEnabled) {
            stopBar = -1;
        } else {
            stopBar = isPlaying ? ((currentBar < 2) ? 3 : (currentBar + 1)) : 3;
        }
    }

    void setLoopEnabled(bool enabled, bool isPlaying, int currentBar) {
        restartQueued = false;
        restartBoundaryBar = -1;
        restoreLoopAfterRestart = true;
        loopEnabled = enabled;
        if (enabled) {
            stopBar = -1;
        } else if (isPlaying) {
            stopBar = (currentBar < 2) ? 3 : (currentBar + 1);
        } else {
            stopBar = 3;
        }
    }

    // Toggle "Back to Start" in click-only mode:
    // Temporarily cancels the loop (if active) and queues a jump to frame 0 at the end of the current bar.
    // Clicking again before the bar finishes cancels the restart and restores the prior loop state.
    bool toggleBackToStart(bool isPlaying, bool isPaused, bool structuredTimeline, int currentBar) {
        if (!isPlaying || isPaused || structuredTimeline) {
            return false;
        }
        if (restartQueued) {
            cancelRestartKeepingCurrentState(isPlaying, currentBar);
            return false;
        }
        restoreLoopAfterRestart = loopEnabled;
        loopEnabled = false;
        stopBar = -1;
        restartQueued = true;
        restartBoundaryBar = std::max(0, currentBar) + 1;
        return true;
    }

    void onRestartExecuted() {
        restartQueued = false;
        restartBoundaryBar = -1;
        loopEnabled = true; // Always reinstate looping after restarting from the beginning
        restoreLoopAfterRestart = true;
        stopBar = -1;
    }
};

struct NowNextBannerInfo {
    enum class NextKind {
        Normal,
        Repeat,
        Jump,
        Ending,
        Warning,
        Idle
    };

    std::string nowLabel;      // e.g. "Verse 2", "Count In", "Click Loop"
    std::string nowSubtext;    // e.g. "Bar 3 / 8" or "Ready - 4 bars"
    std::string nextLabel;     // e.g. "NEXT: Chorus 1" or "REPEAT: Chorus 1"
    std::string nextCountdown; // e.g. "in 2 bars" or "in 1 bar"
    int nextSectionBars = 0;   // Length in bars of the upcoming section (0 if N/A)
    NextKind nextKind = NextKind::Idle;
    bool isCountIn = false;
    bool isUrgent = false;     // True on the final bar before a transition
};

inline std::string formatBarsCountdown(int barsRemaining) {
    const int b = std::max(1, barsRemaining);
    return (b == 1) ? "in 1 bar" : ("in " + std::to_string(b) + " bars");
}

// Find the section index containing a 0-indexed audio bar (relative to the start of the audio
// timeline, i.e. after any prepended count-in bars). Returns -1 if spans is empty or out of range.
inline int findSectionForAudioBar(const std::vector<SectionSpan>& spans,
                                  int audioBarZeroIdx,
                                  int* outLocalBar1Based = nullptr,
                                  int* outSectionLenBars = nullptr) {
    if (spans.empty() || audioBarZeroIdx < 0) return -1;
    const int timelineBar = spans.front().startBar + audioBarZeroIdx;
    for (int i = 0; i < static_cast<int>(spans.size()); ++i) {
        const auto& sp = spans[static_cast<size_t>(i)];
        if (timelineBar >= sp.startBar && timelineBar < sp.endBar) {
            const int len = std::max(1, sp.endBar - sp.startBar);
            if (outLocalBar1Based) *outLocalBar1Based = std::clamp(timelineBar - sp.startBar + 1, 1, len);
            if (outSectionLenBars) *outSectionLenBars = len;
            return i;
        }
    }
    return -1;
}

inline NowNextBannerInfo computeNowNextBanner(const std::vector<SectionSpan>& spans,
                                              bool structuredTimeline,
                                              bool isPlaying,
                                              bool isPaused,
                                              int currentBar,
                                              int totalTrackBars,
                                              int queuedSectionIndex,
                                              int selectedStartSectionIndex,
                                              bool inSectionStartCountIn,
                                              bool fadingOut,
                                              bool clickLoopEnabled,
                                              bool clickRestartQueued,
                                              SongTransitionMode transitionMode,
                                              bool hasNextSong,
                                              int selectedStartAudioBar = -1) {
    using NextKind = NowNextBannerInfo::NextKind;
    NowNextBannerInfo info;
    const int secCount = static_cast<int>(spans.size());

    if (structuredTimeline && secCount > 0) {
        if (!isPlaying) {
            if (selectedStartSectionIndex < 0 && selectedStartAudioBar >= 0) {
                int localBar = 1;
                int secLen = 1;
                const int barSecIdx = findSectionForAudioBar(spans, selectedStartAudioBar, &localBar, &secLen);
                if (barSecIdx >= 0 && barSecIdx < secCount) {
                    const auto& startSpan = spans[static_cast<size_t>(barSecIdx)];
                    info.nowLabel = startSpan.name;
                    info.nowSubtext = "Start Bar " + std::to_string(selectedStartAudioBar + 1) +
                                      " (Sec " + std::to_string(localBar) + "/" + std::to_string(secLen) + ")";
                    info.isCountIn = startSpan.isCount;
                    if (barSecIdx + 1 < secCount) {
                        const auto& nextSpan = spans[static_cast<size_t>(barSecIdx + 1)];
                        info.nextLabel = "NEXT: " + nextSpan.name;
                        info.nextSectionBars = std::max(1, nextSpan.endBar - nextSpan.startBar);
                        info.nextKind = NextKind::Idle;
                    } else {
                        info.nextLabel = "Final section";
                        info.nextKind = NextKind::Idle;
                    }
                } else {
                    info.nowLabel = "Bar " + std::to_string(selectedStartAudioBar + 1);
                    info.nowSubtext = "Start here - Bar " + std::to_string(selectedStartAudioBar + 1) +
                                      (totalTrackBars > 0 ? (" / " + std::to_string(totalTrackBars)) : "");
                    info.nextLabel = "Bar audition ready";
                    info.nextKind = NextKind::Idle;
                }
                return info;
            }

            const int startIdx = (selectedStartSectionIndex >= 0 && selectedStartSectionIndex < secCount)
                                     ? selectedStartSectionIndex
                                     : 0;
            const auto& startSpan = spans[static_cast<size_t>(startIdx)];
            const int startLen = std::max(1, startSpan.endBar - startSpan.startBar);
            info.nowLabel = startSpan.name;
            info.nowSubtext = (selectedStartSectionIndex >= 0 ? "Start here - " : "Ready - ") +
                              std::to_string(startLen) + (startLen == 1 ? " bar" : " bars");
            info.isCountIn = startSpan.isCount;
            if (startIdx + 1 < secCount) {
                const auto& nextSpan = spans[static_cast<size_t>(startIdx + 1)];
                info.nextLabel = "NEXT: " + nextSpan.name;
                info.nextSectionBars = std::max(1, nextSpan.endBar - nextSpan.startBar);
                info.nextKind = NextKind::Idle;
            } else {
                info.nextLabel = "Final section";
                info.nextKind = NextKind::Idle;
            }
            return info;
        }

        if (inSectionStartCountIn && selectedStartSectionIndex >= 0 && selectedStartSectionIndex < secCount) {
            const auto& selSpan = spans[static_cast<size_t>(selectedStartSectionIndex)];
            info.nowLabel = "Count In";
            info.nowSubtext = isPaused ? "Paused" : "1-bar cue";
            info.nextLabel = "NEXT: " + selSpan.name;
            info.nextSectionBars = std::max(1, selSpan.endBar - selSpan.startBar);
            info.nextCountdown = "in 1 bar";
            info.nextKind = NextKind::Jump;
            info.isCountIn = true;
            info.isUrgent = true;
            return info;
        }

        const SectionContext ctx = computeSectionContext(spans, std::max(0, currentBar));
        const int barsRem = std::max(1, ctx.boundaryBar - std::max(0, currentBar));
        info.isUrgent = (barsRem == 1);

        if (ctx.currentSectionIndex < 0) {
            const int countLen = std::max(1, spans.front().startBar);
            const int barInCount = std::clamp(currentBar + 1, 1, countLen);
            info.nowLabel = "Count In";
            info.nowSubtext = "Bar " + std::to_string(barInCount) + " / " + std::to_string(countLen);
            info.isCountIn = true;
        } else {
            const auto& cur = spans[static_cast<size_t>(ctx.currentSectionIndex)];
            const int secLen = std::max(1, cur.endBar - cur.startBar);
            const int barInSec = std::clamp(currentBar - cur.startBar + 1, 1, secLen);
            info.nowLabel = cur.name;
            info.nowSubtext = isPaused
                                  ? ("Paused - Bar " + std::to_string(barInSec) + " / " + std::to_string(secLen))
                                  : ("Bar " + std::to_string(barInSec) + " / " + std::to_string(secLen));
            info.isCountIn = cur.isCount;
        }

        if (fadingOut) {
            info.nextLabel = "FADING OUT";
            info.nextCountdown = "";
            info.nextKind = NextKind::Warning;
            return info;
        }

        if (queuedSectionIndex >= 0 && queuedSectionIndex < secCount) {
            const auto& qSpan = spans[static_cast<size_t>(queuedSectionIndex)];
            if (queuedSectionIndex == ctx.currentSectionIndex) {
                info.nextLabel = (qSpan.isPreSong ? "LOOP: " : "REPEAT: ") + qSpan.name;
                info.nextKind = NextKind::Repeat;
            } else {
                info.nextLabel = "JUMP -> " + qSpan.name;
                info.nextKind = NextKind::Jump;
            }
            info.nextSectionBars = std::max(1, qSpan.endBar - qSpan.startBar);
            info.nextCountdown = formatBarsCountdown(barsRem);
            return info;
        }

        if (ctx.naturalNextIndex >= 0 && ctx.naturalNextIndex < secCount) {
            const auto& nextSpan = spans[static_cast<size_t>(ctx.naturalNextIndex)];
            info.nextLabel = "NEXT: " + nextSpan.name;
            info.nextSectionBars = std::max(1, nextSpan.endBar - nextSpan.startBar);
            info.nextCountdown = formatBarsCountdown(barsRem);
            info.nextKind = NextKind::Normal;
            return info;
        }

        // Last section in the song
        info.nextCountdown = formatBarsCountdown(barsRem);
        info.nextKind = NextKind::Ending;
        if (!hasNextSong || transitionMode == SongTransitionMode::StayInCurrentSong) {
            info.nextLabel = "END OF SONG";
        } else if (transitionMode == SongTransitionMode::CueNextSong) {
            info.nextLabel = "CUE NEXT SONG";
        } else if (transitionMode == SongTransitionMode::AutoplayNextSong) {
            info.nextLabel = "AUTOPLAY NEXT";
        } else {
            info.nextLabel = "CROSSFADE NEXT";
        }
        return info;
    }

    if (structuredTimeline) {
        if (!isPlaying && selectedStartAudioBar >= 0) {
            info.nowLabel = "Bar " + std::to_string(selectedStartAudioBar + 1);
            info.nowSubtext = "Start here - Bar " + std::to_string(selectedStartAudioBar + 1) +
                              (totalTrackBars > 0 ? (" / " + std::to_string(totalTrackBars)) : "");
            info.nextLabel = "Bar audition ready";
            info.nextKind = NextKind::Idle;
            return info;
        }
        info.nowLabel = !isPlaying ? "Tracks Ready" : (isPaused ? "Paused" : (currentBar < 2 ? "Count In" : "Playing Tracks"));
        info.isCountIn = isPlaying && currentBar < 2;
        if (isPlaying && totalTrackBars > 0) {
            const int shownBar = std::max(1, currentBar - 1);
            info.nowSubtext = (currentBar < 2)
                                  ? ("Bar " + std::to_string(currentBar + 1) + " / 2")
                                  : ("Bar " + std::to_string(shownBar) + " / " + std::to_string(totalTrackBars));
        } else {
            info.nowSubtext = "No sections configured";
        }
        if (fadingOut) {
            info.nextLabel = "FADING OUT";
            info.nextKind = NextKind::Warning;
        } else if (isPlaying && currentBar < 2) {
            info.nextLabel = "NEXT: Tracks Start";
            info.nextCountdown = formatBarsCountdown(2 - currentBar);
            info.nextKind = NextKind::Normal;
            info.isUrgent = (2 - currentBar == 1);
        } else {
            info.nextLabel = isPlaying ? "Add sections in Song Library for cues" : "Ready to play";
            info.nextKind = NextKind::Idle;
        }
        return info;
    }

    // Click-only / Click Loop mode (optionally timed to an arrangement's sections for live autoscroll)
    if (!isPlaying) {
        info.nowLabel = (secCount > 0) ? "Click Loop" : "Click Only";
        info.nowSubtext = (secCount > 0)
                              ? ("2-bar count-in - " + spans.front().name)
                              : "2-bar count-in";
        info.nextLabel = clickLoopEnabled ? "LOOP ACTIVE" : "1-BAR CLICK (NO LOOP)";
        info.nextKind = NextKind::Idle;
        return info;
    }

    if (currentBar < 2) {
        info.nowLabel = "Count In";
        info.nowSubtext = "Bar " + std::to_string(currentBar + 1) + " / 2";
        info.isCountIn = true;
        if (fadingOut) {
            info.nextLabel = "FADING OUT";
            info.nextCountdown = "";
            info.nextKind = NextKind::Warning;
        } else if (secCount > 0) {
            info.nextLabel = "NEXT: " + spans.front().name;
            info.nextSectionBars = std::max(1, spans.front().endBar - spans.front().startBar);
            info.nextCountdown = formatBarsCountdown(2 - currentBar);
            info.nextKind = NextKind::Normal;
        } else {
            info.nextLabel = "NEXT: Click Loop";
            info.nextCountdown = formatBarsCountdown(2 - currentBar);
            info.nextKind = NextKind::Normal;
        }
        info.isUrgent = (currentBar == 1);
        return info;
    }

    if (secCount > 0 && currentBar < spans.back().endBar) {
        const SectionContext ctx = computeSectionContext(spans, currentBar);
        if (ctx.currentSectionIndex >= 0 && ctx.currentSectionIndex < secCount) {
            const auto& cur = spans[static_cast<size_t>(ctx.currentSectionIndex)];
            const int secLen = std::max(1, cur.endBar - cur.startBar);
            const int barInSec = std::clamp(currentBar - cur.startBar + 1, 1, secLen);
            const int barsRem = std::max(1, ctx.boundaryBar - currentBar);
            info.nowLabel = cur.name;
            info.nowSubtext = isPaused
                                  ? ("Paused - Bar " + std::to_string(barInSec) + " / " + std::to_string(secLen))
                                  : ("Bar " + std::to_string(barInSec) + " / " + std::to_string(secLen));
            info.isCountIn = cur.isCount;

            if (fadingOut) {
                info.nextLabel = "FADING OUT";
                info.nextKind = NextKind::Warning;
            } else if (clickRestartQueued) {
                info.nextLabel = "RESTART COUNT";
                info.nextCountdown = "after this bar";
                info.nextKind = NextKind::Repeat;
                info.isUrgent = true;
            } else if (!clickLoopEnabled) {
                info.nextLabel = "STOPPING";
                info.nextCountdown = "after this bar";
                info.nextKind = NextKind::Warning;
                info.isUrgent = true;
            } else if (ctx.naturalNextIndex >= 0 && ctx.naturalNextIndex < secCount) {
                const auto& nextSpan = spans[static_cast<size_t>(ctx.naturalNextIndex)];
                info.nextLabel = "NEXT: " + nextSpan.name;
                info.nextSectionBars = std::max(1, nextSpan.endBar - nextSpan.startBar);
                info.nextCountdown = formatBarsCountdown(barsRem);
                info.nextKind = NextKind::Normal;
                info.isUrgent = (barsRem == 1);
            } else {
                info.nextLabel = "CLICK LOOP";
                info.nextCountdown = formatBarsCountdown(barsRem);
                info.nextKind = NextKind::Normal;
                info.isUrgent = (barsRem == 1);
            }
            return info;
        }
    }

    info.nowLabel = isPaused ? "Paused" : "Click Loop";
    info.nowSubtext = "Bar " + std::to_string(currentBar - 1);
    if (fadingOut) {
        info.nextLabel = "FADING OUT";
        info.nextKind = NextKind::Warning;
    } else if (clickRestartQueued) {
        info.nextLabel = "RESTART COUNT";
        info.nextCountdown = "after this bar";
        info.nextKind = NextKind::Repeat;
        info.isUrgent = true;
    } else if (!clickLoopEnabled) {
        info.nextLabel = "STOPPING";
        info.nextCountdown = "after this bar";
        info.nextKind = NextKind::Warning;
        info.isUrgent = true;
    } else {
        info.nextLabel = "LOOPING";
        info.nextKind = NextKind::Normal;
    }
    return info;
}

} // namespace tracks
