#include "BeatPlayheadComponent.h"
#include "../../Audio/SectionJumpUtils.h"
#include "../../Common/AppTheme.h"
#include <algorithm>
#include <cmath>
#include <map>

namespace tracks {

BeatPlayheadComponent::BeatPlayheadComponent() {
    setOpaque(false);
}

void BeatPlayheadComponent::setWaveformData(std::vector<float> peaks) {
    waveformPeaks_ = std::move(peaks);
    ++waveformCacheRev_;
    repaint();
}

void BeatPlayheadComponent::setTimelineLayout(std::vector<double> barPositions,
                                              double waveformDurationFraction,
                                              double waveformStartFraction,
                                              std::vector<std::pair<int, std::string>> meterChanges) {
    barPositions_ = std::move(barPositions);
    meterChanges_ = std::move(meterChanges);
    waveformDurationFraction_ = std::clamp(waveformDurationFraction, 0.0, 2.0);
    waveformStartFraction_ = std::clamp(waveformStartFraction, -1.0, 1.0);
    ++waveformCacheRev_;
    repaint();
}

void BeatPlayheadComponent::setSections(std::vector<SongSection> sections) {
    sections_ = std::move(sections);
    sectionHitRects_.clear();
    hoveredSectionIndex_ = -1;
    hoveredAudioBar_ = -1;
    setMouseCursor(juce::MouseCursor::NormalCursor);
    setTooltip("");
    repaint();
}

void BeatPlayheadComponent::setScrubGranularity(ScrubGranularity mode, bool notify) {
    if (scrubGranularity_ == mode) return;
    scrubGranularity_ = mode;
    hoveredSectionIndex_ = -1;
    hoveredAudioBar_ = -1;
    isDraggingBar_ = false;
    lastDraggedBar_ = -1;
    updateHoverTooltip();
    repaint();
    if (notify && onScrubGranularityChanged) {
        onScrubGranularityChanged(scrubGranularity_);
    }
}

BeatPlayheadComponent::WaveformGeometry BeatPlayheadComponent::computeWaveformGeometry() const {
    WaveformGeometry g;
    const auto bounds = getLocalBounds().toFloat();
    g.isExpanded = (bounds.getWidth() >= 300.0f && bounds.getHeight() >= 68.0f);
    const float padX = g.isExpanded ? 12.0f : 8.0f;
    const float padY = 6.0f;
    g.contentX = bounds.getX() + padX;
    g.contentY = bounds.getY() + padY;
    g.contentW = std::max(1.0f, bounds.getWidth() - padX * 2.0f);
    g.contentH = std::max(1.0f, bounds.getHeight() - padY * 2.0f);

    g.waveformMode = showTracksWaveform_ && trackBarCount_ > 0 && (!waveformPeaks_.empty() || !sections_.empty());
    const float statusH = g.isExpanded ? 0.0f : 12.0f;
    const float headerRowH = g.isExpanded ? (g.waveformMode ? 24.0f : 15.0f) : (statusH + 5.0f);
    g.trackY = g.contentY + headerRowH;
    g.trackH = std::max(14.0f, g.contentY + g.contentH - g.trackY);

    if (g.waveformMode) {
        const int leadingPreSongBars = !sections_.empty() ? computeLeadingPreSongBars(sections_) : 0;
        const int leadingCountBars = (leadingPreSongBars == 0 && hasLeadingCountSection_ && !sections_.empty())
                                         ? computeLeadingCountBars(sections_)
                                         : 0;
        g.prependedCountBars = (leadingPreSongBars > 0) ? 0 : computePrependedCountBars(leadingCountBars);

        if (g.prependedCountBars > 0) {
            const float minCountInFrac = g.isExpanded ? (g.prependedCountBars == 1 ? 0.09f : 0.14f)
                                                      : (g.prependedCountBars == 1 ? 0.14f : 0.22f);
            const float naturalCountInFrac = static_cast<float>(g.prependedCountBars) /
                                             static_cast<float>(g.prependedCountBars + trackBarCount_);
            const float countInFrac = std::clamp(naturalCountInFrac, minCountInFrac, 0.40f);
            g.countInW = g.contentW * countInFrac;
        }
        g.tracksX = g.contentX + g.countInW;
        g.tracksW = std::max(1.0f, g.contentW - g.countInW);

        if (g.isExpanded && g.contentW >= 220.0f) {
            constexpr float kToggleW = 156.0f;
            constexpr float kSectionSegW = 87.0f;
            constexpr float kToggleH = 22.0f;
            g.toggleRect = juce::Rectangle<float>(g.contentX + g.contentW - kToggleW,
                                                  g.contentY - 2.0f,
                                                  kToggleW,
                                                  kToggleH);
            g.sectionToggleRect = juce::Rectangle<float>(g.toggleRect.getX(),
                                                         g.toggleRect.getY(),
                                                         kSectionSegW,
                                                         kToggleH);
            g.barToggleRect = juce::Rectangle<float>(g.toggleRect.getX() + kSectionSegW,
                                                     g.toggleRect.getY(),
                                                     kToggleW - kSectionSegW,
                                                     kToggleH);
        }
    }
    return g;
}

juce::Rectangle<float> BeatPlayheadComponent::getSectionToggleBounds() const {
    return computeWaveformGeometry().sectionToggleRect;
}

juce::Rectangle<float> BeatPlayheadComponent::getBarToggleBounds() const {
    return computeWaveformGeometry().barToggleRect;
}

float BeatPlayheadComponent::mapAudioBarToX(const WaveformGeometry& geom, double audioBarZeroIdx) const {
    if (trackBarCount_ <= 0) return geom.tracksX;
    const double clamped = std::clamp(audioBarZeroIdx, 0.0, static_cast<double>(trackBarCount_));
    if (static_cast<int>(barPositions_.size()) >= trackBarCount_ + 1) {
        const int lo = static_cast<int>(std::floor(clamped));
        const int hi = std::min(trackBarCount_, lo + 1);
        const double frac = clamped - static_cast<double>(lo);
        const double p0 = barPositions_[static_cast<size_t>(lo)];
        const double p1 = barPositions_[static_cast<size_t>(hi)];
        const double pos = p0 + (p1 - p0) * frac;
        return geom.tracksX + static_cast<float>(pos) * geom.tracksW;
    }
    return geom.tracksX + static_cast<float>(clamped / static_cast<double>(trackBarCount_)) * geom.tracksW;
}

int BeatPlayheadComponent::findAudioBarAtX(const WaveformGeometry& geom, float x) const {
    if (!geom.waveformMode || trackBarCount_ <= 0 || geom.tracksW <= 0.0f) return -1;
    const double norm = std::clamp(static_cast<double>(x - geom.tracksX) / static_cast<double>(geom.tracksW), 0.0, 0.999999);
    if (static_cast<int>(barPositions_.size()) >= trackBarCount_ + 1) {
        auto it = std::upper_bound(barPositions_.begin(),
                                   barPositions_.begin() + static_cast<std::ptrdiff_t>(trackBarCount_ + 1),
                                   norm);
        const int idx = static_cast<int>(std::distance(barPositions_.begin(), it)) - 1;
        return std::clamp(idx, 0, trackBarCount_ - 1);
    }
    return std::clamp(static_cast<int>(std::floor(norm * static_cast<double>(trackBarCount_))), 0, trackBarCount_ - 1);
}

int BeatPlayheadComponent::findSectionAtPosition(juce::Point<float> pos) const {
    for (const auto& hr : sectionHitRects_) {
        if (hr.bounds.contains(pos)) {
            return hr.sectionIndex;
        }
    }
    return -1;
}

void BeatPlayheadComponent::updateHoverTooltip() {
    if (hoveredToggleSegment_ == 0) {
        setTooltip("Section mode: click sections to select start or queue seamless section jumps");
        return;
    }
    if (hoveredToggleSegment_ == 1) {
        setTooltip("Bar mode: click or drag any bar on the waveform to audition mid-section");
        return;
    }

    if (scrubGranularity_ == ScrubGranularity::Bar) {
        if (hoveredAudioBar_ < 0 || hoveredAudioBar_ >= trackBarCount_) {
            setTooltip("");
            return;
        }
        juce::String barDesc = "Bar " + juce::String(hoveredAudioBar_ + 1);
        if (!sections_.empty()) {
            int cursor = 0;
            for (const auto& sec : sections_) {
                const int len = std::max(1, sec.lengthBars);
                if (hoveredAudioBar_ >= cursor && hoveredAudioBar_ < cursor + len) {
                    const int localBar = (hoveredAudioBar_ - cursor) + 1;
                    barDesc += " (" + juce::String(sec.name) + ", Bar " +
                               juce::String(localBar) + "/" + juce::String(len) + ")";
                    break;
                }
                cursor += len;
            }
        }
        if (isPlaying_) {
            setTooltip("Click or drag to jump to " + barDesc);
        } else if (hoveredAudioBar_ == selectedStartAudioBar_) {
            setTooltip("Click to clear start bar (" + barDesc + ")");
        } else {
            setTooltip("Click or drag to start at " + barDesc);
        }
        return;
    }

    if (hoveredSectionIndex_ < 0 || hoveredSectionIndex_ >= static_cast<int>(sections_.size())) {
        setTooltip("");
        return;
    }
    const juce::String secName(sections_[static_cast<size_t>(hoveredSectionIndex_)].name);
    if (isPlaying_) {
        if (hoveredSectionIndex_ == queuedSectionIndex_) {
            setTooltip("Click to cancel queued jump to " + secName);
        } else {
            setTooltip("Click to queue jump to " + secName);
        }
    } else {
        if (hoveredSectionIndex_ == selectedStartSectionIndex_) {
            setTooltip("Click to clear start section (" + secName + ")");
        } else {
            setTooltip("Click to start at " + secName);
        }
    }
}

void BeatPlayheadComponent::mouseMove(const juce::MouseEvent& e) {
    const auto geom = computeWaveformGeometry();

    int newToggleHover = -1;
    if (!geom.sectionToggleRect.isEmpty() && geom.sectionToggleRect.contains(e.position)) {
        newToggleHover = 0;
    } else if (!geom.barToggleRect.isEmpty() && geom.barToggleRect.contains(e.position)) {
        newToggleHover = 1;
    }

    int newSectionHover = -1;
    int newBarHover = -1;
    if (newToggleHover < 0) {
        if (scrubGranularity_ == ScrubGranularity::Bar) {
            const juce::Rectangle<float> tracksArea(geom.tracksX, geom.trackY, geom.tracksW, geom.trackH);
            if (geom.waveformMode && tracksArea.contains(e.position)) {
                newBarHover = findAudioBarAtX(geom, e.position.x);
            }
        } else {
            newSectionHover = findSectionAtPosition(e.position);
        }
    }

    if (newToggleHover != hoveredToggleSegment_ ||
        newSectionHover != hoveredSectionIndex_ ||
        newBarHover != hoveredAudioBar_) {
        hoveredToggleSegment_ = newToggleHover;
        hoveredSectionIndex_ = newSectionHover;
        hoveredAudioBar_ = newBarHover;
        const bool clickable = (newToggleHover >= 0 || newSectionHover >= 0 || newBarHover >= 0);
        setMouseCursor(clickable ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
        updateHoverTooltip();
        repaint();
    }
}

void BeatPlayheadComponent::mouseExit(const juce::MouseEvent&) {
    if (hoveredSectionIndex_ != -1 || hoveredAudioBar_ != -1 || hoveredToggleSegment_ != -1) {
        hoveredSectionIndex_ = -1;
        hoveredAudioBar_ = -1;
        hoveredToggleSegment_ = -1;
        setMouseCursor(juce::MouseCursor::NormalCursor);
        setTooltip("");
        repaint();
    }
}

void BeatPlayheadComponent::mouseDown(const juce::MouseEvent& e) {
    if (e.mods.isPopupMenu()) return;

    const auto geom = computeWaveformGeometry();
    if (!geom.sectionToggleRect.isEmpty() && geom.sectionToggleRect.contains(e.position)) {
        setScrubGranularity(ScrubGranularity::Section, true);
        return;
    }
    if (!geom.barToggleRect.isEmpty() && geom.barToggleRect.contains(e.position)) {
        setScrubGranularity(ScrubGranularity::Bar, true);
        return;
    }

    if (scrubGranularity_ == ScrubGranularity::Bar) {
        const juce::Rectangle<float> tracksArea(geom.tracksX, geom.trackY, geom.tracksW, geom.trackH);
        if (geom.waveformMode && tracksArea.contains(e.position)) {
            const int bar = findAudioBarAtX(geom, e.position.x);
            if (bar >= 0) {
                isDraggingBar_ = true;
                lastDraggedBar_ = bar;
                hoveredAudioBar_ = bar;
                if (onBarClicked) {
                    onBarClicked(bar, false);
                }
                repaint();
            }
        }
        return;
    }

    const int hit = findSectionAtPosition(e.position);
    if (hit >= 0 && onSectionClicked) {
        onSectionClicked(hit);
    }
}

void BeatPlayheadComponent::mouseDrag(const juce::MouseEvent& e) {
    if (!isDraggingBar_ || scrubGranularity_ != ScrubGranularity::Bar) return;
    const auto geom = computeWaveformGeometry();
    if (!geom.waveformMode || trackBarCount_ <= 0) return;

    const int bar = findAudioBarAtX(geom, e.position.x);
    if (bar >= 0 && bar != lastDraggedBar_) {
        lastDraggedBar_ = bar;
        hoveredAudioBar_ = bar;
        if (onBarClicked) {
            onBarClicked(bar, true);
        }
        updateHoverTooltip();
        repaint();
    }
}

void BeatPlayheadComponent::mouseUp(const juce::MouseEvent&) {
    isDraggingBar_ = false;
    lastDraggedBar_ = -1;
}

void BeatPlayheadComponent::rebuildWaveformCache(int logicalW,
                                                 int logicalH,
                                                 float scale,
                                                 bool isExpanded,
                                                 bool activeIsCount,
                                                 float durationFrac) {
    const int physW = std::max(1, static_cast<int>(std::ceil(static_cast<float>(logicalW) * scale)));
    const int physH = std::max(1, static_cast<int>(std::ceil(static_cast<float>(logicalH) * scale)));

    waveformUnplayedCache_ = juce::Image(juce::Image::ARGB, physW, physH, true);
    waveformPlayedCache_ = juce::Image(juce::Image::ARGB, physW, physH, true);

    if (!waveformPeaks_.empty() && logicalW > 0 && logicalH > 0) {
        juce::Graphics gUnplayed(waveformUnplayedCache_);
        juce::Graphics gPlayed(waveformPlayedCache_);
        gUnplayed.addTransform(juce::AffineTransform::scale(scale));
        gPlayed.addTransform(juce::AffineTransform::scale(scale));

        const float midY = static_cast<float>(logicalH) * 0.5f;
        const float waveformW = std::max(1.0f, static_cast<float>(logicalW) * durationFrac);
        const float maxHalfH = std::max(2.0f, (static_cast<float>(logicalH) - 6.0f) * 0.46f);
        const int numBins = static_cast<int>(waveformPeaks_.size());
        const int colStep = isExpanded ? 2 : 1;
        const float barDrawW = isExpanded ? 1.5f : 1.0f;

        const juce::Colour unplayedCol = AppTheme::primaryBlue.withAlpha(0.65f);
        const juce::Colour playedCol = activeIsCount ? AppTheme::warningAmber.withAlpha(0.85f)
                                                     : AppTheme::accentGreen.withAlpha(0.90f);
        gUnplayed.setColour(unplayedCol);
        gPlayed.setColour(playedCol);

        for (float dx = 0.0f; dx < waveformW; dx += static_cast<float>(colStep)) {
            int binStart = std::clamp(static_cast<int>((dx / waveformW) * static_cast<float>(numBins)), 0, numBins - 1);
            int binEnd = std::clamp(static_cast<int>(((dx + static_cast<float>(colStep)) / waveformW) * static_cast<float>(numBins)), binStart + 1, numBins);

            float peak = 0.0f;
            for (int bi = binStart; bi < binEnd; ++bi) {
                peak = std::max(peak, waveformPeaks_[static_cast<size_t>(bi)]);
            }

            const float halfH = std::max(1.0f, peak * maxHalfH);
            gUnplayed.fillRect(dx, midY - halfH, barDrawW, halfH * 2.0f);
            gPlayed.fillRect(dx, midY - halfH, barDrawW, halfH * 2.0f);
        }
    }

    builtCacheRev_ = waveformCacheRev_;
    builtCacheW_ = logicalW;
    builtCacheH_ = logicalH;
    builtCacheScale_ = scale;
    builtCacheIsExpanded_ = isExpanded;
    builtCacheActiveIsCount_ = activeIsCount;
    builtCacheBarCount_ = trackBarCount_;
    builtCacheDurationBars_ = trackDurationBars_;
    builtCacheDurationFrac_ = static_cast<double>(durationFrac);
}

void BeatPlayheadComponent::updatePlayhead(double totalBarsElapsed,
                                           int currentBeatInBar,
                                           int currentBar,
                                           int beatsPerBar,
                                           bool isPlaying,
                                           bool isPaused,
                                           bool isCompound,
                                           bool showTracksWaveform,
                                           double trackDurationBars,
                                           int trackBarCount,
                                           bool isLoadingTracks,
                                           bool hasLeadingCountSection,
                                           int queuedSectionIndex,
                                           int selectedStartSectionIndex,
                                           bool isSectionStartCountIn,
                                           bool clickLoopEnabled,
                                           bool isFadingOut,
                                           bool clickRestartQueued,
                                           int selectedStartAudioBar) {
    const double clampedBars = std::max(0.0, totalBarsElapsed);
    const int clampedBeatsPerBar = std::max(1, beatsPerBar);
    const double clampedDurBars = std::max(0.0, trackDurationBars);
    const int clampedBarCount = std::max(0, trackBarCount);

    const bool barsChanged = isPlaying
                                 ? (std::abs(clampedBars - totalBarsElapsed_) > 1e-4)
                                 : (clampedBars != totalBarsElapsed_);
    const bool stateChanged =
        barsChanged ||
        currentBeatInBar != currentBeatInBar_ ||
        currentBar != currentBar_ ||
        clampedBeatsPerBar != beatsPerBar_ ||
        isPlaying != isPlaying_ ||
        isPaused != isPaused_ ||
        isCompound != isCompound_ ||
        showTracksWaveform != showTracksWaveform_ ||
        isLoadingTracks != isLoadingTracks_ ||
        hasLeadingCountSection != hasLeadingCountSection_ ||
        queuedSectionIndex != queuedSectionIndex_ ||
        selectedStartSectionIndex != selectedStartSectionIndex_ ||
        selectedStartAudioBar != selectedStartAudioBar_ ||
        isSectionStartCountIn != isSectionStartCountIn_ ||
        clickLoopEnabled != clickLoopEnabled_ ||
        isFadingOut != isFadingOut_ ||
        clickRestartQueued != clickRestartQueued_ ||
        std::abs(clampedDurBars - trackDurationBars_) > 1e-4 ||
        clampedBarCount != trackBarCount_;

    if (!stateChanged) return;

    totalBarsElapsed_ = clampedBars;
    currentBeatInBar_ = currentBeatInBar;
    currentBar_ = currentBar;
    beatsPerBar_ = clampedBeatsPerBar;
    isPlaying_ = isPlaying;
    isPaused_ = isPaused;
    isCompound_ = isCompound;
    showTracksWaveform_ = showTracksWaveform;
    isLoadingTracks_ = isLoadingTracks;
    hasLeadingCountSection_ = hasLeadingCountSection;
    queuedSectionIndex_ = queuedSectionIndex;
    selectedStartSectionIndex_ = selectedStartSectionIndex;
    selectedStartAudioBar_ = selectedStartAudioBar;
    isSectionStartCountIn_ = isSectionStartCountIn;
    clickLoopEnabled_ = clickLoopEnabled;
    isFadingOut_ = isFadingOut;
    clickRestartQueued_ = clickRestartQueued;
    trackDurationBars_ = clampedDurBars;
    trackBarCount_ = clampedBarCount;
    if (hoveredSectionIndex_ >= 0 || hoveredAudioBar_ >= 0 || hoveredToggleSegment_ >= 0) {
        updateHoverTooltip();
    }
    repaint();
}

void BeatPlayheadComponent::paint(juce::Graphics& g) {
    sectionHitRects_.clear();
    auto bounds = getLocalBounds().toFloat();

    // Background container
    g.setColour(AppTheme::bgPanel);
    g.fillRoundedRectangle(bounds, 4.0f);
    g.setColour(AppTheme::borderCol);
    g.drawRoundedRectangle(bounds, 4.0f, 1.0f);

    const bool isExpanded = (bounds.getWidth() >= 300.0f && bounds.getHeight() >= 68.0f);
    const float padX = isExpanded ? 12.0f : 8.0f;
    const float padY = isExpanded ? 6.0f : 6.0f;
    const float contentX = bounds.getX() + padX;
    const float contentY = bounds.getY() + padY;
    const float contentW = std::max(1.0f, bounds.getWidth() - padX * 2.0f);
    const float contentH = std::max(1.0f, bounds.getHeight() - padY * 2.0f);

    const bool hasActivePosition = isPlaying_;
    const bool inCountIn = hasActivePosition && (totalBarsElapsed_ < 2.0);
    const int barIndex = static_cast<int>(std::floor(totalBarsElapsed_));
    const double barFraction = totalBarsElapsed_ - std::floor(totalBarsElapsed_);

    const bool waveformMode = showTracksWaveform_ && trackBarCount_ > 0 && (!waveformPeaks_.empty() || !sections_.empty());

    if (showTracksWaveform_ && isLoadingTracks_ && waveformPeaks_.empty()) {
        const float statusH = isExpanded ? 15.0f : 12.0f;
        g.setFont(juce::Font(juce::FontOptions(isExpanded ? 11.5f : 9.5f, juce::Font::bold)));
        g.setColour(AppTheme::warningAmber);
        g.drawText("LOADING TRACKS...", contentX, contentY, contentW, statusH,
                   isExpanded ? juce::Justification::centredLeft : juce::Justification::centred);

        const float trackY = contentY + statusH + (isExpanded ? 16.0f : 5.0f);
        const float trackH = std::max(14.0f, contentY + contentH - trackY);
        juce::Rectangle<float> trackRect(contentX, trackY, contentW, trackH);
        g.setColour(AppTheme::bgInput);
        g.fillRoundedRectangle(trackRect, 4.0f);
        g.setColour(AppTheme::borderCol);
        g.drawRoundedRectangle(trackRect, 4.0f, 1.0f);

        g.setFont(juce::Font(juce::FontOptions(isExpanded ? 12.0f : 10.0f, juce::Font::plain)));
        g.setColour(AppTheme::textMuted);
        g.drawText("Decoding audio stems in background...", trackRect, juce::Justification::centred, true);
        return;
    }

    const int leadingPreSongBars = (waveformMode && !sections_.empty())
                                       ? computeLeadingPreSongBars(sections_)
                                       : 0;
    const int leadingCountBars = (waveformMode && leadingPreSongBars == 0 && hasLeadingCountSection_ && !sections_.empty())
                                     ? computeLeadingCountBars(sections_)
                                     : 0;
    const int prependedCountBars = (leadingPreSongBars > 0) ? 0 : computePrependedCountBars(leadingCountBars);
    const bool hasPrependedCountIn = (prependedCountBars > 0);
    const bool inPrependedCountIn = hasActivePosition && hasPrependedCountIn && (totalBarsElapsed_ < static_cast<double>(prependedCountBars));

    // Determine active section (if sections are defined and we are inside the audio timeline)
    int activeSectionIdx = -1;
    int activeSectionLocalBar = 0;
    int activeSectionLength = 0;
    bool inCountSection = false;
    bool inPreSongSection = false;
    if (waveformMode && !sections_.empty() && hasActivePosition && !inPrependedCountIn) {
        int audioBarZeroIdx = std::max(0, barIndex - prependedCountBars);
        int cursor = 0;
        for (size_t i = 0; i < sections_.size(); ++i) {
            int len = std::max(1, sections_[i].lengthBars);
            if (audioBarZeroIdx >= cursor && audioBarZeroIdx < cursor + len) {
                activeSectionIdx = static_cast<int>(i);
                activeSectionLocalBar = (audioBarZeroIdx - cursor) + 1;
                activeSectionLength = len;
                inCountSection = sections_[i].isCountSection();
                inPreSongSection = sections_[i].isPreSongSection();
                break;
            }
            cursor += len;
        }
    }

    const bool hasValidStartSec = waveformMode &&
                                  selectedStartSectionIndex_ >= 0 &&
                                  selectedStartSectionIndex_ < static_cast<int>(sections_.size());
    const bool hasValidStartBar = waveformMode && !hasValidStartSec &&
                                  selectedStartAudioBar_ >= 0 &&
                                  selectedStartAudioBar_ < trackBarCount_;
    const bool inSectionStartCount = hasActivePosition && isSectionStartCountIn_ && hasValidStartSec;
    const bool activeIsCount = inPrependedCountIn || inCountSection || inSectionStartCount;
    const bool hasValidQueuedSec = waveformMode && hasActivePosition &&
                                   queuedSectionIndex_ >= 0 &&
                                   queuedSectionIndex_ < static_cast<int>(sections_.size());
    const int highlightedTargetSecIdx = hasValidQueuedSec
                                            ? queuedSectionIndex_
                                            : ((!hasActivePosition || inSectionStartCount) && hasValidStartSec
                                                   ? selectedStartSectionIndex_
                                                   : -1);
    const juce::Colour queuedAccent(0xff38bdf8); // Bright cyan-blue for queued / pre-selected section
    const auto geom = computeWaveformGeometry();

    // Status header
    juce::String statusText;
    juce::Colour statusCol = AppTheme::textMuted;
    if (isPlaying_) {
        if (isFadingOut_) {
            statusText = "FADING OUT...";
            statusCol = AppTheme::warningAmber;
        } else if (inSectionStartCount) {
            const auto& targetSec = sections_[static_cast<size_t>(selectedStartSectionIndex_)];
            statusText = (isPaused_ ? "PAUSED - COUNT-IN: " : "COUNT-IN - ") +
                         juce::String(targetSec.name).toUpperCase();
            statusCol = AppTheme::warningAmber;
        } else if (inPrependedCountIn) {
            if (!waveformMode) {
                if (clickRestartQueued_) {
                    statusText = "RESTARTING - COUNT-IN";
                    statusCol = queuedAccent;
                } else {
                    statusText = isPaused_ ? "PAUSED - COUNT-IN" : "COUNT-IN";
                    statusCol = AppTheme::warningAmber;
                }
            } else {
                statusText = (isPaused_ ? "PAUSED - COUNT-IN " : "COUNT-IN - BAR ") +
                             juce::String(std::min(2, barIndex + 1)) + "/2";
                statusCol = AppTheme::warningAmber;
            }
        } else if (waveformMode && activeSectionIdx >= 0) {
            const auto& sec = sections_[static_cast<size_t>(activeSectionIdx)];
            int audioBarNum = std::min(trackBarCount_, std::max(1, barIndex - prependedCountBars + 1));
            statusText = (isPaused_ ? "PAUSED - " : "") +
                         juce::String(sec.name).toUpperCase() +
                         " - BAR " + juce::String(activeSectionLocalBar) + "/" + juce::String(activeSectionLength) +
                         "  (Bar " + juce::String(audioBarNum) + "/" + juce::String(trackBarCount_) + ")";
            statusCol = (isPaused_ || inCountSection)
                            ? AppTheme::warningAmber
                            : (inPreSongSection ? AppTheme::tabLiveAccent.brighter(0.25f) : AppTheme::accentGreen);
        } else {
            int songBarNum = std::max(1, barIndex - prependedCountBars + 1);
            if (waveformMode) {
                songBarNum = std::min(trackBarCount_, songBarNum);
                statusText = (isPaused_ ? "PAUSED - BAR " : "BAR ") +
                             juce::String(songBarNum) + " / " + juce::String(trackBarCount_);
                statusCol = isPaused_ ? AppTheme::warningAmber : AppTheme::accentGreen;
            } else {
                const bool restartingBar = clickRestartQueued_;
                const bool endingBar = !restartingBar && !clickLoopEnabled_;
                statusText = isPaused_ ? "PAUSED"
                                       : (restartingBar ? "RESTARTING"
                                                        : (endingBar ? "ENDING" : "CLICK LOOP"));
                statusCol = isPaused_ ? AppTheme::warningAmber
                                      : (restartingBar ? queuedAccent
                                                       : (endingBar ? AppTheme::warningAmber : AppTheme::accentGreen));
            }
        }
    } else {
        if (waveformMode && !sections_.empty()) {
            statusText = "STOPPED - " + juce::String(sections_.size()) +
                         (sections_.size() == 1 ? " SECTION, " : " SECTIONS, ") +
                         juce::String(trackBarCount_) + (trackBarCount_ == 1 ? " BAR" : " BARS");
        } else {
            statusText = waveformMode
                             ? ("STOPPED - " + juce::String(trackBarCount_) + (trackBarCount_ == 1 ? " BAR" : " BARS"))
                             : "STOPPED";
        }
    }

    const float statusH = isExpanded ? 0.0f : 12.0f;
    const bool showBadge = hasValidQueuedSec || (!hasActivePosition && (hasValidStartSec || hasValidStartBar));
    float headerRightLimit = contentX + contentW;
    if (isExpanded && waveformMode && !geom.toggleRect.isEmpty()) {
        // Segmented [ Section | Bar ] scrub-mode toggle in top-right of expanded waveform header
        const bool isBarMode = (scrubGranularity_ == ScrubGranularity::Bar);
        g.setColour(AppTheme::bgInput);
        g.fillRoundedRectangle(geom.toggleRect, 5.0f);
        g.setColour(AppTheme::borderCol.brighter(0.20f));
        g.drawRoundedRectangle(geom.toggleRect, 5.0f, 1.0f);

        auto drawSeg = [&](const juce::Rectangle<float>& r, const juce::String& label, bool active, bool hovered, juce::Colour activeCol, juce::Colour activeTextCol) {
            if (active) {
                g.setColour(activeCol);
                g.fillRoundedRectangle(r.reduced(1.5f), 3.5f);
            } else if (hovered) {
                g.setColour(juce::Colours::white.withAlpha(0.08f));
                g.fillRoundedRectangle(r.reduced(1.5f), 3.5f);
            }
            g.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::bold)));
            g.setColour(active ? activeTextCol : (hovered ? AppTheme::textLight : AppTheme::textMuted));
            g.drawText(label, r, juce::Justification::centred, false);
        };

        drawSeg(geom.sectionToggleRect, "Section", !isBarMode, hoveredToggleSegment_ == 0,
                AppTheme::primaryBlue, juce::Colours::white);
        drawSeg(geom.barToggleRect, "Bar", isBarMode, hoveredToggleSegment_ == 1,
                AppTheme::warningAmber, AppTheme::bgDark);

        headerRightLimit = geom.toggleRect.getX() - 8.0f;
    }

    if (!isExpanded) {
        g.setFont(juce::Font(juce::FontOptions(9.5f, juce::Font::bold)));
        if (showBadge) {
            g.setColour(queuedAccent);
            juce::String badgeText;
            if (hasValidQueuedSec) {
                const auto& targetSec = sections_[static_cast<size_t>(queuedSectionIndex_)];
                badgeText = "NEXT: " + juce::String(targetSec.name).toUpperCase();
            } else if (hasValidStartSec) {
                const auto& targetSec = sections_[static_cast<size_t>(selectedStartSectionIndex_)];
                badgeText = "START: " + juce::String(targetSec.name).toUpperCase();
            } else {
                badgeText = "START: BAR " + juce::String(selectedStartAudioBar_ + 1);
            }
            g.drawText(badgeText, contentX, contentY, contentW, statusH, juce::Justification::centred, true);
        } else {
            g.setColour(statusCol);
            g.drawText(statusText, contentX, contentY, contentW, statusH,
                       juce::Justification::centred, true);
        }
    } else if (showBadge) {
        juce::String badgeText;
        if (hasValidQueuedSec) {
            const auto& targetSec = sections_[static_cast<size_t>(queuedSectionIndex_)];
            const bool isRepeat = (queuedSectionIndex_ == activeSectionIdx);
            juce::String prefix = isRepeat ? (targetSec.isPreSongSection() ? "LOOP: " : "REPEAT: ") : "NEXT: ";
            badgeText = prefix + juce::String(targetSec.name).toUpperCase();
        } else if (hasValidStartSec) {
            const auto& targetSec = sections_[static_cast<size_t>(selectedStartSectionIndex_)];
            badgeText = "START AT: " + juce::String(targetSec.name).toUpperCase();
        } else {
            badgeText = "START AT: BAR " + juce::String(selectedStartAudioBar_ + 1);
        }
        juce::Font badgeFont(juce::FontOptions(10.0f, juce::Font::bold));
        g.setFont(badgeFont);
        const float textW = juce::GlyphArrangement::getStringWidth(badgeFont, badgeText);
        const float badgeW = std::min(contentW * 0.36f, textW + 14.0f);
        const float badgeH = waveformMode ? 18.0f : 14.0f;
        const float badgeY = waveformMode ? (contentY + 0.0f) : (contentY - 1.0f);
        juce::Rectangle<float> badgeRect(headerRightLimit - badgeW, badgeY, badgeW, badgeH);
        g.setColour(queuedAccent.withAlpha(0.18f));
        g.fillRoundedRectangle(badgeRect, 4.0f);
        g.setColour(queuedAccent.withAlpha(0.85f));
        g.drawRoundedRectangle(badgeRect, 4.0f, 1.0f);
        g.setColour(queuedAccent.brighter(0.25f));
        g.drawText(badgeText, badgeRect.reduced(5.0f, 0.0f), juce::Justification::centred, true);
        headerRightLimit = badgeRect.getX() - 8.0f;
    }

    const float trackY = geom.trackY;
    const float trackH = geom.trackH;
    const juce::Rectangle<float> trackRect(contentX, trackY, contentW, trackH);

    // =========================================================================
    // MODE 1: Tracks Waveform Mode (with section splitting & count handling)
    // =========================================================================
    if (waveformMode) {
        float countInW = 0.0f;
        if (hasPrependedCountIn) {
            const float minCountInFrac = isExpanded ? (prependedCountBars == 1 ? 0.09f : 0.14f)
                                                    : (prependedCountBars == 1 ? 0.14f : 0.22f);
            const float naturalCountInFrac = static_cast<float>(prependedCountBars) /
                                             static_cast<float>(prependedCountBars + trackBarCount_);
            const float countInFrac = std::clamp(naturalCountInFrac, minCountInFrac, 0.40f);
            countInW = contentW * countInFrac;
        }

        const float countInBarW = (prependedCountBars > 0)
                                      ? (countInW / static_cast<float>(prependedCountBars))
                                      : 0.0f;
        const float tracksX = contentX + countInW;
        const float tracksW = std::max(1.0f, contentW - countInW);
        const float trackBarPx = tracksW / static_cast<float>(trackBarCount_);

        const bool hasNonUniformBars = (static_cast<int>(barPositions_.size()) >= trackBarCount_ + 1);
        auto audioBarToX = [&](double audioBarZeroIdx) -> float {
            double clamped = std::clamp(audioBarZeroIdx, 0.0, static_cast<double>(trackBarCount_));
            if (hasNonUniformBars) {
                int lo = static_cast<int>(std::floor(clamped));
                int hi = std::min(trackBarCount_, lo + 1);
                double frac = clamped - static_cast<double>(lo);
                double p0 = barPositions_[static_cast<size_t>(lo)];
                double p1 = barPositions_[static_cast<size_t>(hi)];
                double pos = p0 + (p1 - p0) * frac;
                return tracksX + static_cast<float>(pos) * tracksW;
            }
            return tracksX + static_cast<float>(clamped / static_cast<double>(trackBarCount_)) * tracksW;
        };

        // Compute playhead X (when stopped with a pre-selected start section or bar, park the cursor there)
        float playheadX = contentX;
        if (hasActivePosition) {
            if (hasPrependedCountIn && inPrependedCountIn) {
                playheadX = contentX + static_cast<float>(totalBarsElapsed_ / static_cast<double>(prependedCountBars)) * countInW;
            } else {
                double trackBarsElapsed = std::clamp(totalBarsElapsed_ - static_cast<double>(prependedCountBars),
                                                     0.0,
                                                     static_cast<double>(trackBarCount_));
                playheadX = audioBarToX(trackBarsElapsed);
            }
        } else if (hasValidStartSec) {
            int startAudioBar = 0;
            for (int i = 0; i < selectedStartSectionIndex_; ++i) {
                startAudioBar += std::max(1, sections_[static_cast<size_t>(i)].lengthBars);
            }
            playheadX = audioBarToX(static_cast<double>(startAudioBar));
        } else if (hasValidStartBar) {
            playheadX = audioBarToX(static_cast<double>(selectedStartAudioBar_));
        }

        // Section headers above track in expanded mode
        if (isExpanded) {
            const float secLabelY = contentY - 1.0f;
            const float secLabelH = 20.0f;
            g.setFont(juce::Font(juce::FontOptions(9.5f, juce::Font::bold)));

            if (hasPrependedCountIn) {
                g.setColour(inPrependedCountIn ? AppTheme::warningAmber : AppTheme::textMuted.withAlpha(0.75f));
                juce::String fullLbl = (prependedCountBars == 1) ? "COUNT-IN (1 BAR)" : "COUNT-IN (2 BARS)";
                g.drawText(countInW >= 110.0f ? fullLbl : "COUNT-IN",
                           contentX + 4.0f, secLabelY, countInW - 8.0f, secLabelH, juce::Justification::centredLeft, true);
            }

            juce::Colour tracksLblCol = (hasActivePosition && !activeIsCount)
                                            ? AppTheme::accentGreen
                                            : (activeIsCount && !inPrependedCountIn ? AppTheme::warningAmber : AppTheme::primaryBlue.brighter(0.2f));
            g.setColour(tracksLblCol);
            juce::String tracksTitle = (!sections_.empty()
                                            ? (waveformPeaks_.empty() ? "SECTIONS (" : "SECTIONS & TRACKS (")
                                            : "TRACKS (") +
                                       juce::String(trackBarCount_) +
                                       (trackBarCount_ == 1 ? " BAR)" : " BARS)");
            const float titleAvailW = std::max(0.0f, std::min(tracksW - 8.0f, headerRightLimit - (tracksX + 4.0f)));
            if (titleAvailW >= 24.0f) {
                g.drawText(tracksTitle, tracksX + 4.0f, secLabelY, titleAvailW, secLabelH, juce::Justification::centredLeft, true);
            }
        }

        // Track background
        g.setColour(AppTheme::bgInput);
        g.fillRoundedRectangle(trackRect, 4.0f);

        // Draw prepended count-in region (2 bars when no leading Count, 1 bar when leading Count is 1 bar)
        if (hasPrependedCountIn) {
            if (hasActivePosition && inPrependedCountIn) {
                float trailW = std::max(0.0f, playheadX - contentX);
                g.setColour(AppTheme::warningAmber.withAlpha(0.22f));
                g.fillRoundedRectangle(contentX, trackY, trailW, trackH, 3.0f);
            }

            const float countInBeatW = countInBarW / static_cast<float>(beatsPerBar_);
            const int activeCountInBar = inPrependedCountIn ? std::clamp(barIndex, 0, prependedCountBars - 1) : -1;
            const int activeBeatInBar = hasActivePosition
                                            ? std::clamp(static_cast<int>(std::floor(barFraction * beatsPerBar_)), 0, beatsPerBar_ - 1)
                                            : -1;

            for (int b = 0; b < prependedCountBars; ++b) {
                const float bx = contentX + static_cast<float>(b) * countInBarW;
                for (int beat = 0; beat < beatsPerBar_; ++beat) {
                    const float beatX = bx + static_cast<float>(beat) * countInBeatW;
                    const bool isAccentBeat = (isCompound_ && beatsPerBar_ != 6) ? (beat % 3 == 0) : (beat == 0);
                    if (b == activeCountInBar && beat == activeBeatInBar) {
                        g.setColour(AppTheme::warningAmber.withAlpha(0.24f));
                        g.fillRect(beatX + 0.5f, trackY + 1.0f, std::max(0.0f, countInBeatW - 1.0f), trackH - 2.0f);
                    }
                    if (beat > 0 && countInBeatW >= 6.0f) {
                        g.setColour(isAccentBeat ? AppTheme::borderCol.brighter(0.2f) : AppTheme::borderCol.withAlpha(0.45f));
                        g.drawVerticalLine(static_cast<int>(std::round(beatX)), trackY + 5.0f, trackY + trackH - 5.0f);
                    }
                    if (isExpanded && countInBeatW >= 18.0f) {
                        g.setFont(juce::Font(juce::FontOptions(isAccentBeat ? 11.0f : 9.5f, isAccentBeat ? juce::Font::bold : juce::Font::plain)));
                        g.setColour((b == activeCountInBar && beat == activeBeatInBar)
                                        ? AppTheme::textLight
                                        : (hasActivePosition && !inPrependedCountIn ? AppTheme::textMuted.withAlpha(0.30f) : AppTheme::textMuted.withAlpha(0.75f)));
                        g.drawText(juce::String(beat + 1), beatX, trackY, countInBeatW, trackH, juce::Justification::centred);
                    }
                }
            }
            if (prependedCountBars > 1) {
                g.setColour(AppTheme::borderCol.brighter(0.35f));
                g.fillRect(contentX + countInBarW - 0.5f, trackY, 1.0f, trackH);
            }
        }

        // Section background fills (splits the audio timeline cleanly into sections in order)
        const float sectionHeaderH = (!sections_.empty() && isExpanded && trackH >= 38.0f) ? 16.0f : 0.0f;
        if (!sections_.empty()) {
            int startBarZeroIdx = 0;
            for (size_t i = 0; i < sections_.size(); ++i) {
                const auto& sec = sections_[i];
                int len = std::max(1, sec.lengthBars);
                if (startBarZeroIdx >= trackBarCount_) break;

                const int endBarZeroIdx = std::min(trackBarCount_, startBarZeroIdx + len);
                float secX = audioBarToX(static_cast<double>(startBarZeroIdx));
                float secW = std::max(0.0f, audioBarToX(static_cast<double>(endBarZeroIdx)) - secX);
                const bool isCount = sec.isCountSection();
                const bool isPreSong = sec.isPreSongSection();
                const bool isActiveSec = !inSectionStartCount && (static_cast<int>(i) == activeSectionIdx);
                const bool isQueuedSec = (static_cast<int>(i) == highlightedTargetSecIdx);
                const bool isHoveredSec = (static_cast<int>(i) == hoveredSectionIndex_);

                sectionHitRects_.push_back({ static_cast<int>(i), juce::Rectangle<float>(secX, trackY, secW, trackH) });

                juce::Colour bgTint;
                if (isPreSong) {
                    bgTint = AppTheme::tabLiveAccent.withAlpha(isActiveSec ? 0.24f : 0.12f);
                } else if (isCount) {
                    bgTint = AppTheme::warningAmber.withAlpha(isActiveSec ? 0.22f : 0.10f);
                } else if (isActiveSec) {
                    bgTint = AppTheme::accentGreen.withAlpha(0.14f);
                } else if (isQueuedSec) {
                    bgTint = queuedAccent.withAlpha(0.18f);
                } else {
                    bgTint = (i % 2 == 0) ? AppTheme::primaryBlue.withAlpha(0.08f)
                                          : AppTheme::bgPanel.withAlpha(0.35f);
                }
                g.setColour(bgTint);
                g.fillRect(secX, trackY, secW, trackH);
                if (isHoveredSec) {
                    g.setColour(juce::Colours::white.withAlpha(0.07f));
                    g.fillRect(secX, trackY, secW, trackH);
                }

                if (sectionHeaderH > 0.0f) {
                    juce::Colour hdrBg = isQueuedSec
                                             ? queuedAccent.withAlpha(0.34f)
                                             : (isPreSong
                                                    ? AppTheme::tabLiveAccent.withAlpha(isActiveSec ? 0.40f : 0.22f)
                                                    : (isCount
                                                           ? AppTheme::warningAmber.withAlpha(isActiveSec ? 0.35f : 0.18f)
                                                           : (isActiveSec ? AppTheme::accentGreen.withAlpha(0.28f)
                                                                          : AppTheme::bgPanel.brighter(i % 2 == 0 ? 0.08f : 0.02f))));
                    if (isHoveredSec && !isQueuedSec) {
                        hdrBg = hdrBg.brighter(0.16f);
                    }
                    g.setColour(hdrBg);
                    g.fillRect(secX, trackY, secW, sectionHeaderH);
                }

                startBarZeroIdx += len;
            }
        } else {
            g.setColour(AppTheme::primaryBlue.withAlpha((hasActivePosition && !inPrependedCountIn) ? 0.10f : 0.05f));
            g.fillRect(tracksX, trackY, tracksW, trackH);
        }

        // Bar grid lines across the N track bars
        const float waveTopY = trackY + sectionHeaderH;
        const float waveH = std::max(10.0f, trackH - sectionHeaderH);
        int barGridStep = 1;
        if (trackBarPx < 5.0f) barGridStep = 4;
        if (trackBarPx < 2.0f) barGridStep = 8;

        int barLabelStep = 1;
        if (trackBarPx < 24.0f) barLabelStep = 4;
        if (trackBarPx < 10.0f) barLabelStep = 8;
        if (trackBarPx < 5.0f) barLabelStep = 16;

        for (int b = 0; b < trackBarCount_; ++b) {
            const float bx = audioBarToX(static_cast<double>(b));
            const float nextBx = audioBarToX(static_cast<double>(b + 1));
            const float thisBarPx = std::max(1.0f, nextBx - bx);
            if (b > 0 && (b % barGridStep == 0)) {
                const bool isPhrase = (b % 4 == 0);
                g.setColour(AppTheme::borderCol.withAlpha(isPhrase ? 0.55f : 0.25f));
                g.drawVerticalLine(static_cast<int>(std::round(bx)), waveTopY, trackY + trackH - 1.0f);
            }
            if (thisBarPx >= 48.0f) {
                const float beatPx = thisBarPx / static_cast<float>(beatsPerBar_);
                for (int beat = 1; beat < beatsPerBar_; ++beat) {
                    const float beatX = bx + static_cast<float>(beat) * beatPx;
                    g.setColour(AppTheme::borderCol.withAlpha(0.22f));
                    g.drawVerticalLine(static_cast<int>(std::round(beatX)), waveTopY + 4.0f, trackY + trackH - 4.0f);
                }
            }
        }

        // Draw summed waveform peaks from offscreen cache (or played-progress tint for trackless arrangements)
        if (!waveformPeaks_.empty()) {
            const float midY = waveTopY + waveH * 0.5f;
            g.setColour(AppTheme::borderCol.withAlpha(0.35f));
            g.drawHorizontalLine(static_cast<int>(std::round(midY)), tracksX + 1.0f, tracksX + tracksW - 1.0f);

            const float durationFrac = (waveformDurationFraction_ > 0.0)
                                           ? static_cast<float>(waveformDurationFraction_)
                                           : std::clamp(static_cast<float>(trackDurationBars_ / static_cast<double>(trackBarCount_)), 0.0f, 1.0f);
            const int logicalW = std::max(1, static_cast<int>(std::ceil(tracksW)));
            const int logicalH = std::max(1, static_cast<int>(std::ceil(waveH)));
            const float scale = std::clamp(g.getInternalContext().getPhysicalPixelScaleFactor(), 1.0f, 2.0f);

            const bool cacheStale =
                !waveformUnplayedCache_.isValid() ||
                builtCacheRev_ != waveformCacheRev_ ||
                builtCacheW_ != logicalW ||
                builtCacheH_ != logicalH ||
                std::abs(builtCacheScale_ - scale) > 0.01f ||
                builtCacheIsExpanded_ != isExpanded ||
                builtCacheActiveIsCount_ != activeIsCount ||
                builtCacheBarCount_ != trackBarCount_ ||
                std::abs(builtCacheDurationBars_ - trackDurationBars_) > 1e-4 ||
                std::abs(builtCacheDurationFrac_ - static_cast<double>(durationFrac)) > 1e-4;

            if (cacheStale) {
                rebuildWaveformCache(logicalW, logicalH, scale, isExpanded, activeIsCount, durationFrac);
            }

            const float waveOffsetPx = static_cast<float>(waveformStartFraction_) * tracksW;
            const juce::Rectangle<float> waveDest(tracksX + waveOffsetPx, waveTopY, static_cast<float>(logicalW), static_cast<float>(logicalH));
            // Clip waveform to the audio gate (after Pre Song), visually reflecting any cut-off pre-roll audio
            const float audioClipMinX = (leadingPreSongBars > 0)
                                            ? std::clamp(audioBarToX(static_cast<double>(leadingPreSongBars)),
                                                         tracksX,
                                                         tracksX + static_cast<float>(logicalW))
                                            : tracksX;
            const float audioClipMaxX = tracksX + static_cast<float>(logicalW);
            const float splitX = (hasActivePosition && !inPrependedCountIn)
                                     ? std::clamp(playheadX, audioClipMinX, audioClipMaxX)
                                     : audioClipMinX;

            if (splitX > audioClipMinX) {
                juce::Graphics::ScopedSaveState s(g);
                g.reduceClipRegion(juce::Rectangle<float>(audioClipMinX, waveTopY, splitX - audioClipMinX, static_cast<float>(logicalH)).toNearestInt());
                g.drawImage(waveformPlayedCache_, waveDest);
            }
            if (splitX < audioClipMaxX) {
                juce::Graphics::ScopedSaveState s(g);
                g.reduceClipRegion(juce::Rectangle<float>(splitX, waveTopY, audioClipMaxX - splitX, static_cast<float>(logicalH)).toNearestInt());
                g.drawImage(waveformUnplayedCache_, waveDest);
            }
        } else if (hasActivePosition && !inPrependedCountIn && playheadX > tracksX) {
            const float trailW = std::min(tracksW, playheadX - tracksX);
            juce::Colour playedCol = activeIsCount ? AppTheme::warningAmber.withAlpha(0.16f)
                                                   : AppTheme::accentGreen.withAlpha(0.14f);
            g.setColour(playedCol);
            g.fillRect(tracksX, waveTopY, trailW, waveH);
        }

        // Section dividers & header text (drawn cleanly on top)
        if (!sections_.empty()) {
            if (sectionHeaderH > 0.0f) {
                g.setColour(AppTheme::borderCol.withAlpha(0.75f));
                g.drawHorizontalLine(static_cast<int>(std::round(waveTopY)), tracksX, tracksX + tracksW);
            }

            int startBarZeroIdx = 0;
            for (size_t i = 0; i < sections_.size(); ++i) {
                const auto& sec = sections_[i];
                int len = std::max(1, sec.lengthBars);
                if (startBarZeroIdx >= trackBarCount_) break;

                const int endBarZeroIdx = std::min(trackBarCount_, startBarZeroIdx + len);
                float secX = audioBarToX(static_cast<double>(startBarZeroIdx));
                float secW = std::max(0.0f, audioBarToX(static_cast<double>(endBarZeroIdx)) - secX);
                const bool isCount = sec.isCountSection();
                const bool isPreSong = sec.isPreSongSection();
                const bool isActiveSec = !inSectionStartCount && (static_cast<int>(i) == activeSectionIdx);
                const bool isQueuedSec = (static_cast<int>(i) == highlightedTargetSecIdx);

                if (startBarZeroIdx > 0) {
                    g.setColour(isCount ? AppTheme::warningAmber.withAlpha(0.9f)
                                        : (isPreSong ? AppTheme::tabLiveAccent.withAlpha(0.9f)
                                                     : AppTheme::textMuted.withAlpha(0.85f)));
                    g.fillRect(secX - 0.75f, trackY + 1.0f, 1.5f, trackH - 2.0f);
                }

                if (isQueuedSec) {
                    g.setColour(queuedAccent.withAlpha(0.95f));
                    g.drawRect(secX + 0.5f, trackY + 0.5f, std::max(1.0f, secW - 1.0f), trackH - 1.0f, 2.0f);
                } else if (scrubGranularity_ == ScrubGranularity::Section &&
                           static_cast<int>(i) == hoveredSectionIndex_) {
                    g.setColour(queuedAccent.withAlpha(0.55f));
                    g.drawRect(secX + 0.5f, trackY + 0.5f, std::max(1.0f, secW - 1.0f), trackH - 1.0f, 1.25f);
                }

                if (sectionHeaderH > 0.0f && secW >= 16.0f) {
                    g.setFont(juce::Font(juce::FontOptions(9.5f, juce::Font::bold)));
                    g.setColour(isQueuedSec
                                    ? juce::Colours::white
                                    : (isActiveSec
                                           ? AppTheme::textLight
                                           : (isPreSong ? AppTheme::tabLiveAccent.brighter(0.30f)
                                                        : (isCount ? AppTheme::warningAmber : AppTheme::textLight.withAlpha(0.85f)))));
                    juce::String label = isQueuedSec ? (juce::String::fromUTF8("\xC2\xBB ") + juce::String(sec.name))
                                                     : juce::String(sec.name);
                    g.drawText(label, secX + 3.0f, trackY, secW - 6.0f, sectionHeaderH,
                               juce::Justification::centredLeft, true);
                }

                startBarZeroIdx += len;
            }
            // Trailing divider if sections end before the audio ends
            if (startBarZeroIdx > 0 && startBarZeroIdx < trackBarCount_) {
                float endX = audioBarToX(static_cast<double>(startBarZeroIdx));
                g.setColour(AppTheme::borderCol.brighter(0.25f));
                g.fillRect(endX - 0.5f, trackY + 1.0f, 1.0f, trackH - 2.0f);
            }
        } else if (isExpanded && trackH >= 38.0f) {
            g.setFont(juce::Font(juce::FontOptions(8.5f, juce::Font::bold)));
            g.setColour(AppTheme::textMuted.withAlpha(0.65f));
            for (int b = 0; b < trackBarCount_; b += barLabelStep) {
                const float bx = audioBarToX(static_cast<double>(b));
                if (bx + 18.0f <= tracksX + tracksW) {
                    g.drawText(juce::String(b + 1), bx + 2.0f, trackY + 1.0f, 22.0f, 10.0f, juce::Justification::centredLeft);
                }
            }
        }

        // Bold divider between prepended Count-In and Tracks Waveform (when present)
        if (hasPrependedCountIn) {
            g.setColour(AppTheme::primaryBlue.withAlpha(0.9f));
            g.fillRect(tracksX - 0.75f, trackY, 1.5f, trackH);
        }

        // Meter & click-subdivision change pills stacked in the bottom-left of each changing section/bar
        if (isExpanded && waveH >= 18.0f && (!meterChanges_.empty() || !sections_.empty())) {
            struct ChangePill {
                juce::String text;
                juce::Colour colour;
            };
            std::map<int, std::vector<ChangePill>> pillsByBar;
            const juce::Colour meterCol(0xff38bdf8);

            for (const auto& mc : meterChanges_) {
                const int barZeroIdx = mc.first;
                if (barZeroIdx < 0 || barZeroIdx >= trackBarCount_ || mc.second.empty()) continue;
                const float mx = audioBarToX(static_cast<double>(barZeroIdx));
                g.setColour(meterCol.withAlpha(0.75f));
                g.drawVerticalLine(static_cast<int>(std::round(mx)), waveTopY + 1.0f, trackY + trackH - 1.0f);
                pillsByBar[barZeroIdx].push_back({ juce::String::fromUTF8(mc.second.c_str()), meterCol });
            }

            {
                int secStartBar = 0;
                for (const auto& sec : sections_) {
                    const int len = std::max(1, sec.lengthBars);
                    if (secStartBar >= trackBarCount_) break;
                    if (sec.hasClickSubdivisionOverride()) {
                        juce::String badgeTxt;
                        juce::Colour badgeCol = AppTheme::warningAmber;
                        if (sec.clickEighths == 1 && sec.clickSixteenths == 1) {
                            badgeTxt = "8+16";
                            badgeCol = juce::Colour(0xff818cf8);
                        } else if (sec.clickEighths == 1) {
                            badgeTxt = "8ths";
                            badgeCol = juce::Colour(0xff34d399);
                        } else if (sec.clickSixteenths == 1) {
                            badgeTxt = "16ths";
                            badgeCol = AppTheme::tabLiveAccent.brighter(0.25f);
                        } else {
                            badgeTxt = "Qtr";
                            badgeCol = AppTheme::warningAmber;
                        }
                        pillsByBar[secStartBar].push_back({ badgeTxt, badgeCol });
                    }
                    secStartBar += len;
                }
            }

            if (!pillsByBar.empty()) {
                juce::Font pillFont(juce::FontOptions(8.8f, juce::Font::bold));
                g.setFont(pillFont);
                const float pillH = 12.5f;
                const float stackGap = 2.0f;
                const float bottomY = trackY + trackH - 2.5f;
                std::vector<float> rowLastRight;

                for (const auto& [barZeroIdx, pills] : pillsByBar) {
                    const float bx = audioBarToX(static_cast<double>(barZeroIdx));
                    float cursorBottom = bottomY;
                    for (size_t rowIdx = 0; rowIdx < pills.size(); ++rowIdx) {
                        const float pillY = cursorBottom - pillH;
                        if (pillY < waveTopY + 1.0f) break;

                        const auto& p = pills[rowIdx];
                        const float textW = juce::GlyphArrangement::getStringWidth(pillFont, p.text);
                        const float pillW = std::max(22.0f, textW + 8.0f);
                        const float pillX = std::clamp(bx + 3.0f,
                                                       tracksX + 2.0f,
                                                       std::max(tracksX + 2.0f, tracksX + tracksW - pillW - 2.0f));
                        if (rowIdx >= rowLastRight.size()) {
                            rowLastRight.resize(rowIdx + 1, -1.0e6f);
                        }
                        if (pillX < rowLastRight[rowIdx] + 2.0f) {
                            cursorBottom = pillY - stackGap;
                            continue;
                        }

                        juce::Rectangle<float> pill(pillX, pillY, pillW, pillH);
                        g.setColour(AppTheme::bgDark.withAlpha(0.88f));
                        g.fillRoundedRectangle(pill, 3.0f);
                        g.setColour(p.colour.withAlpha(0.85f));
                        g.drawRoundedRectangle(pill, 3.0f, 0.9f);
                        g.setColour(p.colour.brighter(0.25f));
                        g.drawText(p.text, pill, juce::Justification::centred, false);

                        rowLastRight[rowIdx] = pill.getRight();
                        cursorBottom = pillY - stackGap;
                    }
                }
            }
        }

        // Bar-level selection & hover overlays (when stopped with a selected bar, or hovering in Bar mode)
        if (!hasActivePosition && hasValidStartBar) {
            const float bx0 = audioBarToX(static_cast<double>(selectedStartAudioBar_));
            const float bx1 = audioBarToX(static_cast<double>(selectedStartAudioBar_ + 1));
            const float bw = std::max(2.0f, bx1 - bx0);
            g.setColour(queuedAccent.withAlpha(0.16f));
            g.fillRect(bx0, waveTopY, bw, waveH);
        }
        if (scrubGranularity_ == ScrubGranularity::Bar &&
            hoveredAudioBar_ >= 0 && hoveredAudioBar_ < trackBarCount_) {
            const float bx0 = audioBarToX(static_cast<double>(hoveredAudioBar_));
            const float bx1 = audioBarToX(static_cast<double>(hoveredAudioBar_ + 1));
            const float bw = std::max(2.0f, bx1 - bx0);
            g.setColour(AppTheme::warningAmber.withAlpha(0.22f));
            g.fillRect(bx0, waveTopY, bw, waveH);
            g.setColour(AppTheme::warningAmber.withAlpha(0.95f));
            g.fillRect(bx0 - 0.75f, trackY + 1.0f, 1.5f, trackH - 2.0f);

            if (isExpanded && waveH >= 16.0f) {
                const juce::String tagText = "Bar " + juce::String(hoveredAudioBar_ + 1);
                juce::Font tagFont(juce::FontOptions(8.8f, juce::Font::bold));
                g.setFont(tagFont);
                const float tagW = std::max(34.0f, juce::GlyphArrangement::getStringWidth(tagFont, tagText) + 10.0f);
                const float tagH = 13.0f;
                const float tagX = std::clamp(bx0 + 3.0f,
                                              tracksX + 2.0f,
                                              std::max(tracksX + 2.0f, tracksX + tracksW - tagW - 2.0f));
                const float tagY = waveTopY + 3.0f;
                juce::Rectangle<float> tagRect(tagX, tagY, tagW, tagH);
                g.setColour(AppTheme::bgDark.withAlpha(0.92f));
                g.fillRoundedRectangle(tagRect, 3.0f);
                g.setColour(AppTheme::warningAmber.withAlpha(0.95f));
                g.drawRoundedRectangle(tagRect, 3.0f, 1.0f);
                g.setColour(AppTheme::warningAmber.brighter(0.25f));
                g.drawText(tagText, tagRect, juce::Justification::centred, false);
            }
        }

        // Track outer border
        g.setColour(AppTheme::borderCol);
        g.drawRoundedRectangle(trackRect, 4.0f, 1.0f);

        // Moving playbar cursor (or cyan start-section/bar cue cursor while stopped)
        const float clampedPlayheadX = std::clamp(playheadX, contentX + 1.5f, contentX + contentW - 1.5f);
        const bool showStartCueCursor = !hasActivePosition && (hasValidStartSec || hasValidStartBar);
        const juce::Colour cursorGlow = hasActivePosition
                                            ? (activeIsCount ? AppTheme::warningAmber : AppTheme::accentGreen)
                                            : (showStartCueCursor ? queuedAccent : AppTheme::textMuted);

        if (hasActivePosition || showStartCueCursor) {
            g.setColour(cursorGlow.withAlpha(showStartCueCursor ? 0.28f : 0.35f));
            g.fillRect(clampedPlayheadX - 3.5f, trackY, 7.0f, trackH);
        }

        g.setColour(hasActivePosition
                        ? juce::Colours::white
                        : (showStartCueCursor ? queuedAccent.brighter(0.25f) : AppTheme::textMuted.withAlpha(0.6f)));
        g.fillRect(clampedPlayheadX - 1.25f, trackY - 1.0f, 2.5f, trackH + 2.0f);

        juce::Path cap;
        float capHalfW = isExpanded ? 5.0f : 3.5f;
        float capH = isExpanded ? 6.0f : 4.5f;
        cap.addTriangle(clampedPlayheadX - capHalfW, trackY - capH + 1.0f,
                        clampedPlayheadX + capHalfW, trackY - capH + 1.0f,
                        clampedPlayheadX, trackY + 2.0f);
        g.setColour(cursorGlow);
        g.fillPath(cap);
        return;
    }

    // =========================================================================
    // MODE 2: Click Loop Mode (2 count-in bars + 1 looping bar)
    // =========================================================================
    // Map continuous bar progress onto the 3 visual bars:
    // Bar 0 = Count-In 1 [0..1), Bar 1 = Count-In 2 [1..2), Bar 2 = Looping Song Bar [2..3)
    double visualBarPos = 0.0;
    int activeVisualBar = -1;
    if (hasActivePosition) {
        if (totalBarsElapsed_ < 2.0) {
            visualBarPos = totalBarsElapsed_;
            activeVisualBar = std::clamp(barIndex, 0, 1);
        } else {
            visualBarPos = 2.0 + barFraction;
            activeVisualBar = 2;
        }
    }

    const float barW = contentW / 3.0f;

    if (isExpanded) {
        const float secLabelY = contentY;
        const float secLabelH = 12.0f;
        g.setFont(juce::Font(juce::FontOptions(9.5f, juce::Font::bold)));

        const char* barTitles[3] = {
            "COUNT-IN 1",
            "COUNT-IN 2",
            clickRestartQueued_ ? "RESTART" : (clickLoopEnabled_ ? "LOOP" : "FINAL BAR")
        };
        for (int b = 0; b < 3; ++b) {
            float bx = contentX + static_cast<float>(b) * barW;
            juce::Colour lblCol = AppTheme::textMuted.withAlpha(0.75f);
            if (activeVisualBar == b) {
                if (clickRestartQueued_) {
                    lblCol = queuedAccent;
                } else {
                    lblCol = (b < 2 || !clickLoopEnabled_) ? AppTheme::warningAmber : AppTheme::accentGreen;
                }
            } else if (b == 2) {
                lblCol = clickRestartQueued_
                             ? queuedAccent
                             : (clickLoopEnabled_ ? AppTheme::primaryBlue.brighter(0.2f) : AppTheme::warningAmber.withAlpha(0.85f));
            }
            g.setColour(lblCol);
            g.drawText(barTitles[b], bx + 4.0f, secLabelY, barW - 8.0f, secLabelH, juce::Justification::centredLeft);
        }
    }

    // Track background
    g.setColour(AppTheme::bgInput);
    g.fillRoundedRectangle(trackRect, 4.0f);

    // Subtle distinct tint for the looping 3rd bar
    {
        juce::Rectangle<float> loopRect(contentX + barW * 2.0f, trackY, barW, trackH);
        g.setColour(AppTheme::primaryBlue.withAlpha(activeVisualBar == 2 ? 0.14f : 0.07f));
        g.fillRoundedRectangle(loopRect, 4.0f);
    }

    // Sweep trail behind the moving playbar
    if (hasActivePosition) {
        const float playheadX = contentX + static_cast<float>(visualBarPos / 3.0) * contentW;
        if (inCountIn) {
            float trailW = std::max(0.0f, playheadX - contentX);
            g.setColour(AppTheme::warningAmber.withAlpha(0.22f));
            g.fillRoundedRectangle(contentX, trackY, trailW, trackH, 3.0f);
        } else {
            // Dim completed count-in bars slightly, illuminate current progress inside Bar 3
            float loopStartX = contentX + barW * 2.0f;
            float trailW = std::max(0.0f, playheadX - loopStartX);
            g.setColour(AppTheme::accentGreen.withAlpha(0.24f));
            g.fillRoundedRectangle(loopStartX, trackY, trailW, trackH, 3.0f);
        }
    }

    // Active beat cell highlight + beat subdivisions + barlines
    const float beatW = barW / static_cast<float>(beatsPerBar_);
    const int activeBeatInBar = hasActivePosition
                                    ? std::clamp(static_cast<int>(std::floor(barFraction * beatsPerBar_)), 0, beatsPerBar_ - 1)
                                    : -1;

    for (int b = 0; b < 3; ++b) {
        const float bx = contentX + static_cast<float>(b) * barW;

        for (int beat = 0; beat < beatsPerBar_; ++beat) {
            const float beatX = bx + static_cast<float>(beat) * beatW;
            const bool isCurrentCell = (b == activeVisualBar && beat == activeBeatInBar);
            const bool isAccentBeat = (isCompound_ && beatsPerBar_ != 6) ? (beat % 3 == 0) : (beat == 0);

            if (isCurrentCell) {
                juce::Colour cellCol = (b < 2)
                                           ? AppTheme::warningAmber
                                           : (isAccentBeat ? AppTheme::accentGreen : AppTheme::primaryBlue);
                g.setColour(cellCol.withAlpha(0.22f));
                g.fillRect(beatX + 0.5f, trackY + 1.0f, std::max(0.0f, beatW - 1.0f), trackH - 2.0f);
            }

            // Beat subdivision tick (skip beat 0, which is a full barline)
            if (beat > 0) {
                g.setColour(isAccentBeat ? AppTheme::borderCol.brighter(0.25f) : AppTheme::borderCol.withAlpha(0.55f));
                float tickInset = isAccentBeat ? 3.0f : 6.0f;
                g.drawVerticalLine(static_cast<int>(std::round(beatX)), trackY + tickInset, trackY + trackH - tickInset);
            }

            // Beat numbers when wide enough
            if (isExpanded && beatW >= 18.0f) {
                g.setFont(juce::Font(juce::FontOptions(isAccentBeat ? 11.5f : 10.0f, isAccentBeat ? juce::Font::bold : juce::Font::plain)));
                if (isCurrentCell) {
                    g.setColour(AppTheme::textLight);
                } else if (hasActivePosition && !inCountIn && b < 2) {
                    g.setColour(AppTheme::textMuted.withAlpha(0.35f));
                } else {
                    g.setColour(isAccentBeat ? AppTheme::textLight.withAlpha(0.75f) : AppTheme::textMuted.withAlpha(0.7f));
                }
                g.drawText(juce::String(beat + 1), beatX, trackY, beatW, trackH, juce::Justification::centred);
            }
        }

        // Crisp barline separating Bar 1 | Bar 2 | Bar 3
        if (b > 0) {
            g.setColour(b == 2 ? AppTheme::primaryBlue.withAlpha(0.85f) : AppTheme::borderCol.brighter(0.35f));
            float lineX = bx;
            g.fillRect(lineX - 0.75f, trackY, 1.5f, trackH);
        }
    }

    // Track outer border (and subtle highlight around Bar 3 loop boundary)
    g.setColour(AppTheme::borderCol);
    g.drawRoundedRectangle(trackRect, 4.0f, 1.0f);

    if (activeVisualBar == 2) {
        juce::Rectangle<float> loopRect(contentX + barW * 2.0f, trackY, barW, trackH);
        const juce::Colour loopBorderCol = clickRestartQueued_
                                               ? queuedAccent
                                               : (clickLoopEnabled_ ? AppTheme::accentGreen : AppTheme::warningAmber);
        g.setColour(loopBorderCol.withAlpha(0.65f));
        g.drawRoundedRectangle(loopRect.reduced(0.5f), 3.0f, 1.25f);
    }

    // Moving playbar cursor
    const float playheadX = std::clamp(contentX + static_cast<float>(visualBarPos / 3.0) * contentW,
                                       contentX + 1.5f,
                                       contentX + contentW - 1.5f);
    const juce::Colour cursorGlow = hasActivePosition
                                        ? (inCountIn ? AppTheme::warningAmber : AppTheme::accentGreen)
                                        : AppTheme::textMuted;

    // Soft glow behind playbar
    if (hasActivePosition) {
        g.setColour(cursorGlow.withAlpha(0.35f));
        g.fillRect(playheadX - 3.5f, trackY, 7.0f, trackH);
    }

    // Solid playbar line
    g.setColour(hasActivePosition ? juce::Colours::white : AppTheme::textMuted.withAlpha(0.6f));
    g.fillRect(playheadX - 1.25f, trackY - 1.0f, 2.5f, trackH + 2.0f);

    // Top playhead triangle cap
    juce::Path cap;
    float capHalfW = isExpanded ? 5.0f : 3.5f;
    float capH = isExpanded ? 6.0f : 4.5f;
    cap.addTriangle(playheadX - capHalfW, trackY - capH + 1.0f,
                    playheadX + capHalfW, trackY - capH + 1.0f,
                    playheadX, trackY + 2.0f);
    g.setColour(cursorGlow);
    g.fillPath(cap);
}

} // namespace tracks
