#include "LiveChordPanelComponent.h"
#include "ChordGridRenderer.h"
#include "../../Common/AppTheme.h"
#include <algorithm>
#include <cmath>

namespace tracks {

namespace {

float measureTextWidth(const juce::Font& font, const juce::String& text) {
    if (text.isEmpty()) return 0.0f;
    juce::GlyphArrangement ga;
    ga.addLineOfText(font, text, 0.0f, 0.0f);
    return ga.getBoundingBox(0, -1, true).getWidth();
}

float measureTextAdvance(const juce::Font& font, const juce::String& text) {
    if (text.isEmpty()) return 0.0f;
    const float withSentinel = measureTextWidth(font, text + "|");
    const float sentinelOnly = measureTextWidth(font, "|");
    return std::max(0.0f, withSentinel - sentinelOnly);
}

juce::Colour sectionAccentColour(const std::string& headerText, ChordProBlockType blockType, bool isUpcoming) {
    if (isUpcoming) return AppTheme::accentGreen;
    const std::string lower = ChordProParser::toLower(headerText);
    if (blockType == ChordProBlockType::Chorus || lower.find("chorus") != std::string::npos) {
        return AppTheme::tabLiveAccent;
    }
    if (blockType == ChordProBlockType::Bridge || lower.find("bridge") != std::string::npos) {
        return AppTheme::warningAmber;
    }
    if (blockType == ChordProBlockType::Verse || lower.find("verse") != std::string::npos) {
        return AppTheme::primaryBlue;
    }
    return AppTheme::accentGreen;
}

} // namespace

// ============================================================================
// LiveChordPanelComponent
// ============================================================================
LiveChordPanelComponent::LiveChordPanelComponent() {
    setOpaque(false);

    prevSectionBtn_.setWantsKeyboardFocus(false);
    prevSectionBtn_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel);
    prevSectionBtn_.setTooltip("Previous section");
    prevSectionBtn_.onClick = [this]() { stepManualSection(-1); };
    addAndMakeVisible(prevSectionBtn_);

    nextSectionBtn_.setWantsKeyboardFocus(false);
    nextSectionBtn_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel);
    nextSectionBtn_.setTooltip("Next section");
    nextSectionBtn_.onClick = [this]() { stepManualSection(1); };
    addAndMakeVisible(nextSectionBtn_);

    autoScrollBtn_.setWantsKeyboardFocus(false);
    autoScrollBtn_.setTooltip("Toggle Auto-Scroll (manual scrolling automatically switches Auto-Scroll off)");
    autoScrollBtn_.onClick = [this]() { setAutoScrollEnabled(!autoScrollEnabled_); };
    addAndMakeVisible(autoScrollBtn_);
    updateAutoScrollButtonStyle();

    displayModeBox_.setWantsKeyboardFocus(false);
    displayModeBox_.addItem("Both", 1);
    displayModeBox_.addItem("Lyrics Only", 2);
    displayModeBox_.addItem("Chords Only", 3);
    displayModeBox_.setSelectedId(1, juce::dontSendNotification);
    displayModeBox_.setTooltip("Choose whether to display lyrics, chords, or both");
    displayModeBox_.onChange = [this]() {
        if (updatingControls_) return;
        const int id = displayModeBox_.getSelectedId();
        LiveChordDisplayMode nextMode = LiveChordDisplayMode::Both;
        if (id == 2) nextMode = LiveChordDisplayMode::LyricsOnly;
        else if (id == 3) nextMode = LiveChordDisplayMode::ChordsOnly;
        setDisplayMode(nextMode, true);
    };
    addAndMakeVisible(displayModeBox_);

    updateSectionButtons();
}

LiveChordPanelComponent::~LiveChordPanelComponent() = default;

void LiveChordPanelComponent::setChordProText(const std::string& rawText,
                                              const std::string& fallbackKey,
                                              const std::string& chordFlow) {
    document_ = ChordProParser::parse(rawText);
    sections_ = ChordProParser::extractSections(document_);
    chordFlow_ = chordFlow;
    baseKey_ = !document_.key.empty() ? document_.key : fallbackKey;
    if (baseKey_.empty()) baseKey_ = "C";
    if (targetKey_.empty()) targetKey_ = baseKey_;

    recomputeTransposition();
    rebuildTimelineBlocks();
    layoutBlocks();
    clearClickLoopAnchor();
    if (!clickLoopMode_ && !autoScrollEnabled_) {
        autoScrollEnabled_ = true;
        updateAutoScrollButtonStyle();
    }
    if (autoScrollEnabled_) {
        applyPlaybackFocalTarget(true);
    } else if (!blocks_.empty()) {
        activeBlockIndex_ = 0;
        currentFocalY_ = targetFocalY_ = blocks_[0].startBoundaryY;
    }
    updateSectionButtons();
    repaint();
}

void LiveChordPanelComponent::setChordFlow(const std::string& chordFlow) {
    if (chordFlow_ == chordFlow) return;
    chordFlow_ = chordFlow;
    if (!hasStructuredTimeline_) {
        rebuildTimelineBlocks();
        layoutBlocks();
        clearClickLoopAnchor();
        if (autoScrollEnabled_) {
            applyPlaybackFocalTarget(true);
        } else if (!blocks_.empty()) {
            activeBlockIndex_ = 0;
            currentFocalY_ = targetFocalY_ = blocks_[0].startBoundaryY;
        }
        updateSectionButtons();
        repaint();
    }
}

void LiveChordPanelComponent::clearChordSheet() {
    document_ = ChordProDocument{};
    sections_.clear();
    chordFlow_.clear();
    blocks_.clear();
    baseKey_.clear();
    activeBlockIndex_ = -1;
    isUpcomingPreview_ = false;
    clearClickLoopAnchor();
    currentFocalY_ = 0.0f;
    targetFocalY_ = 0.0f;
    totalContentHeight_ = 0.0f;
    updateSectionButtons();
    repaint();
}

void LiveChordPanelComponent::setTargetKey(const std::string& key) {
    if (key.empty() || key == targetKey_) return;
    targetKey_ = key;
    recomputeTransposition();
    layoutBlocks();
    applyPlaybackFocalTarget(true);
    repaint();
}

void LiveChordPanelComponent::recomputeTransposition() {
    if (!baseKey_.empty() && !targetKey_.empty()) {
        transposeSemitones_ = ChordProParser::semitonesBetweenKeys(baseKey_, targetKey_);
        preferFlats_ = ChordProParser::keyPrefersFlats(targetKey_);
    } else {
        transposeSemitones_ = 0;
        preferFlats_ = ChordProParser::keyPrefersFlats(baseKey_);
    }
}

void LiveChordPanelComponent::setDisplayMode(LiveChordDisplayMode mode, bool notify) {
    displayMode_ = mode;
    updatingControls_ = true;
    displayModeBox_.setSelectedId(static_cast<int>(mode) + 1, juce::dontSendNotification);
    updatingControls_ = false;

    layoutBlocks();
    applyPlaybackFocalTarget(true);
    repaint();

    if (notify && onDisplayModeChanged) {
        onDisplayModeChanged(displayMode_);
    }
}

void LiveChordPanelComponent::setTimelineSpans(const std::vector<SectionSpan>& spans, bool hasStructuredTimeline) {
    bool changed = (hasStructuredTimeline != hasStructuredTimeline_) || (spans.size() != timelineSpans_.size());
    if (!changed) {
        for (size_t i = 0; i < spans.size(); ++i) {
            if (spans[i].name != timelineSpans_[i].name ||
                spans[i].startBar != timelineSpans_[i].startBar ||
                spans[i].endBar != timelineSpans_[i].endBar ||
                spans[i].isCount != timelineSpans_[i].isCount ||
                spans[i].isPreSong != timelineSpans_[i].isPreSong) {
                changed = true;
                break;
            }
        }
    }
    if (!changed) return;

    timelineSpans_ = spans;
    hasStructuredTimeline_ = hasStructuredTimeline;
    clearClickLoopAnchor();
    rebuildTimelineBlocks();
    layoutBlocks();
    if (autoScrollEnabled_) {
        applyPlaybackFocalTarget(true);
    }
    updateSectionButtons();
    repaint();
}

void LiveChordPanelComponent::setClickLoopMode(bool enabled) {
    if (clickLoopMode_ == enabled) return;
    clickLoopMode_ = enabled;
    clearClickLoopAnchor();
    if (!clickLoopMode_ && !autoScrollEnabled_) {
        autoScrollEnabled_ = true;
    }
    updateAutoScrollButtonStyle();
    if (autoScrollEnabled_ && !blocks_.empty()) {
        applyPlaybackFocalTarget(true);
    }
    repaint();
}

void LiveChordPanelComponent::setAutoScrollEnabled(bool enabled) {
    if (autoScrollEnabled_ == enabled) return;
    autoScrollEnabled_ = enabled;
    updateAutoScrollButtonStyle();
    if (autoScrollEnabled_ && !blocks_.empty()) {
        if (clickLoopMode_) {
            anchorClickLoopToFocalY(currentFocalY_);
            updateActiveBlockFromFocalY();
            updateSectionButtons();
        } else {
            clearClickLoopAnchor();
            applyPlaybackFocalTarget(true);
        }
    }
    repaint();
}

void LiveChordPanelComponent::setClickScrollDurationSeconds(int seconds) {
    clickScrollDurationSeconds_ = std::clamp(seconds, 15, 1800);
    if (autoScrollEnabled_ && !hasStructuredTimeline_ && lastIsPlaying_ && !blocks_.empty()) {
        applyPlaybackFocalTarget(false);
    }
}

void LiveChordPanelComponent::setPlaybackMeterContext(int tempoBpm, int beatsPerBar, bool compoundMeter) {
    playbackTempoBpm_ = std::clamp(tempoBpm, 20, 300);
    playbackBeatsPerBar_ = std::max(1, beatsPerBar);
    playbackCompoundMeter_ = compoundMeter;
}

void LiveChordPanelComponent::updateAutoScrollButtonStyle() {
    if (autoScrollEnabled_) {
        autoScrollBtn_.setColour(juce::TextButton::buttonColourId, AppTheme::accentGreen.darker(0.22f));
        autoScrollBtn_.setColour(juce::TextButton::textColourOffId, juce::Colours::white);
        autoScrollBtn_.setTooltip(
            clickLoopMode_
                ? "Auto-Scroll ON (Click Loop) - manual scrolling continues from the new position; click to stop Auto-Scroll"
                : "Auto-Scroll ON - click to pause (manual scrolling also pauses Auto-Scroll)");
    } else {
        autoScrollBtn_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel);
        autoScrollBtn_.setColour(juce::TextButton::textColourOffId, AppTheme::textMuted);
        autoScrollBtn_.setTooltip(
            clickLoopMode_
                ? "Auto-Scroll OFF (Manual) - click to resume Auto-Scroll from current position"
                : "Auto-Scroll OFF (Manual) - click to jump back to live playback position");
    }
}

void LiveChordPanelComponent::rebuildTimelineBlocks() {
    blocks_.clear();
    if (sections_.empty()) {
        activeBlockIndex_ = -1;
        return;
    }

    if (hasStructuredTimeline_ && !timelineSpans_.empty()) {
        blocks_.reserve(timelineSpans_.size());
        for (const auto& span : timelineSpans_) {
            TimelineBlock blk;
            blk.startBar = span.startBar;
            blk.endBar = span.endBar;
            blk.isCount = span.isCount;
            blk.isPreSong = span.isPreSong;
            blk.chordSectionIndex = span.isPreSong ? -1 : ChordProParser::matchSectionIndex(sections_, span.name);
            if (blk.chordSectionIndex >= 0) {
                const auto& sec = sections_[static_cast<size_t>(blk.chordSectionIndex)];
                blk.displayHeader = span.name.empty() ? sec.header : span.name;
                blk.blockType = sec.blockType;
            } else {
                blk.displayHeader = span.name.empty() ? "Section" : span.name;
                blk.blockType = ChordProBlockType::Normal;
            }
            blocks_.push_back(std::move(blk));
        }
    } else {
        // Unsectioned / Click-Loop mode: if arrangement defines a Chord Flow, expand EVERY step in full!
        const auto flowTokens = ChordProParser::parseFlowTokens(chordFlow_);
        if (!flowTokens.empty()) {
            blocks_.reserve(flowTokens.size());
            int stepIdx = 0;
            for (const auto& tok : flowTokens) {
                const int matchIdx = ChordProParser::matchSectionIndex(sections_, tok);
                if (matchIdx >= 0 && matchIdx < static_cast<int>(sections_.size())) {
                    const auto& sec = sections_[static_cast<size_t>(matchIdx)];
                    TimelineBlock blk;
                    blk.displayHeader = sec.header.empty() ? tok : sec.header;
                    blk.blockType = sec.blockType;
                    blk.chordSectionIndex = matchIdx;
                    blk.startBar = stepIdx;
                    blk.endBar = stepIdx + 1;
                    blocks_.push_back(std::move(blk));
                    ++stepIdx;
                }
            }
        }
        if (blocks_.empty()) {
            // Fall back to all ChordPro sections in written chart order
            blocks_.reserve(sections_.size());
            for (size_t i = 0; i < sections_.size(); ++i) {
                TimelineBlock blk;
                blk.displayHeader = sections_[i].header;
                blk.blockType = sections_[i].blockType;
                blk.chordSectionIndex = static_cast<int>(i);
                blk.startBar = static_cast<int>(i);
                blk.endBar = static_cast<int>(i + 1);
                blocks_.push_back(std::move(blk));
            }
        }
    }

    if (activeBlockIndex_ < 0 || activeBlockIndex_ >= static_cast<int>(blocks_.size())) {
        activeBlockIndex_ = blocks_.empty() ? -1 : 0;
    }
}

void LiveChordPanelComponent::layoutBlocks() {
    if (blocks_.empty()) {
        totalContentHeight_ = 0.0f;
        return;
    }

    const float padX = 18.0f;
    const float bodyW = std::max(180.0f, static_cast<float>(getWidth()) - 2.0f * padX - 10.0f);

    const float lyricPt = (displayMode_ == LiveChordDisplayMode::LyricsOnly) ? 18.0f : 16.0f;
    const float chordPt = (displayMode_ == LiveChordDisplayMode::ChordsOnly) ? 18.5f : 15.0f;
    const juce::Font lyricFont { juce::FontOptions(lyricPt) };
    const juce::Font chordFont { juce::FontOptions(chordPt, juce::Font::bold) };
    const juce::Font commentFont { juce::FontOptions(13.0f, juce::Font::italic) };
    const juce::Font tabFont { juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), 12.5f, juce::Font::plain) };

    const float chordLineH = chordFont.getHeight() + 2.0f;
    const float lyricLineH = lyricFont.getHeight() + 3.0f;
    const float lineGap = (displayMode_ == LiveChordDisplayMode::ChordsOnly) ? 9.0f : 6.0f;
    const float chordGap = std::max(8.0f, chordFont.getHeight() * 0.52f);
    const float headerPillH = 22.0f;
    const float headerBottomGap = 8.0f;

    // Lay out all blocks sequentially in content-space, then anchor each section's startBoundaryY
    // to its first lyric/chord line (lyricsTopY) so the section title pill sits right above the
    // vertical centre and the actual lyrics/chords begin dead-centre at the section boundary.
    float cursorY = 0.0f;
    bool laidOutAny = false;

    for (size_t bIdx = 0; bIdx < blocks_.size(); ++bIdx) {
        auto& blk = blocks_[bIdx];
        blk.visualLines.clear();
        if (blk.isPreSong) {
            // Pre Song has no lyrics and occupies zero scroll height
            blk.contentTopY = cursorY;
            blk.lyricsTopY = cursorY;
            blk.contentBottomY = cursorY;
            continue;
        }
        if (laidOutAny) {
            cursorY += kSectionGap;
        }
        laidOutAny = true;
        blk.contentTopY = cursorY;

        if (blk.chordSectionIndex < 0 || blk.chordSectionIndex >= static_cast<int>(sections_.size())) {
            // Compact marker card for unmatched timeline spans (Count / Intro / Instrumental / Turnaround)
            blk.lyricsTopY = blk.contentTopY;
            cursorY += 38.0f;
            blk.contentBottomY = cursorY;
            continue;
        }

        const auto& sec = sections_[static_cast<size_t>(blk.chordSectionIndex)];
        cursorY += headerPillH + headerBottomGap;
        blk.lyricsTopY = cursorY;

        const bool hasAccentBar = (blk.blockType == ChordProBlockType::Chorus ||
                                   blk.blockType == ChordProBlockType::Bridge);
        const float maxLineW = std::max(120.0f, bodyW - (hasAccentBar ? 12.0f : 0.0f));

        int sectionMaxGridBars = 0;
        for (const auto& line : sec.lines) {
            if (line.kind == ChordProLineKind::ChordGrid) {
                const auto parsedGrid = ChordProParser::groupGridTokensIntoMeasures(line.gridTokens);
                sectionMaxGridBars = std::max(sectionMaxGridBars, static_cast<int>(parsedGrid.bars.size()));
            }
        }
        if (sectionMaxGridBars <= 0) sectionMaxGridBars = 4;

        for (const auto& line : sec.lines) {
            if (line.kind == ChordProLineKind::Blank) {
                VisualLine vl;
                vl.kind = VisualLine::Kind::Blank;
                vl.height = 8.0f;
                cursorY += vl.height;
                blk.visualLines.push_back(std::move(vl));
                continue;
            }

            if (line.kind == ChordProLineKind::Comment) {
                if (displayMode_ == LiveChordDisplayMode::ChordsOnly) continue;
                VisualLine vl;
                vl.kind = VisualLine::Kind::Comment;
                vl.text = line.text;
                vl.height = commentFont.getHeight() + 6.0f;
                cursorY += vl.height;
                blk.visualLines.push_back(std::move(vl));
                continue;
            }

            if (line.kind == ChordProLineKind::TabLine) {
                if (displayMode_ == LiveChordDisplayMode::LyricsOnly) continue;
                VisualLine vl;
                vl.kind = VisualLine::Kind::TabLine;
                vl.text = line.text;
                vl.height = tabFont.getHeight() + 3.0f;
                cursorY += vl.height;
                blk.visualLines.push_back(std::move(vl));
                continue;
            }

            if (line.kind == ChordProLineKind::ChordGrid) {
                if (displayMode_ == LiveChordDisplayMode::LyricsOnly) continue;
                auto parsedGrid = ChordProParser::groupGridTokensIntoMeasures(line.gridTokens);
                if (!parsedGrid.bars.empty()) {
                    VisualLine vl;
                    vl.kind = VisualLine::Kind::ChordGrid;
                    vl.gridRow = std::move(parsedGrid);
                    vl.gridAlignedBars = sectionMaxGridBars;
                    vl.height = std::max(32.0f, chordFont.getHeight() + 16.0f);
                    cursorY += vl.height;
                    blk.visualLines.push_back(std::move(vl));
                }
                continue;
            }

            if (line.kind == ChordProLineKind::LyricWithChords) {
                if (displayMode_ == LiveChordDisplayMode::LyricsOnly) {
                    std::string fullLyric;
                    for (const auto& seg : line.segments) fullLyric += seg.lyric;
                    std::string trimmed = ChordProParser::trim(fullLyric);
                    if (trimmed.empty()) continue;

                    size_t pos = 0;
                    std::string built;
                    auto pushLyricRow = [&](const std::string& rowText) {
                        VisualLine vl;
                        vl.kind = VisualLine::Kind::LyricWithChords;
                        vl.hasLyric = true;
                        vl.runs.push_back({ "", rowText, 0.0f });
                        vl.height = lyricLineH + lineGap;
                        cursorY += vl.height;
                        blk.visualLines.push_back(std::move(vl));
                    };
                    while (pos < trimmed.size()) {
                        size_t nextSp = trimmed.find(' ', pos);
                        std::string word = (nextSp == std::string::npos)
                            ? trimmed.substr(pos)
                            : trimmed.substr(pos, nextSp - pos);
                        std::string candidate = built.empty() ? word : (built + " " + word);
                        if (!built.empty() && maxLineW > 100.0f &&
                            measureTextWidth(lyricFont, juce::String::fromUTF8(candidate.c_str())) > maxLineW) {
                            pushLyricRow(built);
                            built = word;
                        } else {
                            built = std::move(candidate);
                        }
                        if (nextSp == std::string::npos) break;
                        pos = nextSp + 1;
                        while (pos < trimmed.size() && trimmed[pos] == ' ') ++pos;
                    }
                    if (!built.empty()) pushLyricRow(built);
                } else if (displayMode_ == LiveChordDisplayMode::ChordsOnly) {
                    VisualLine current;
                    current.kind = VisualLine::Kind::LyricWithChords;
                    float x = 0.0f;
                    auto flushChords = [&]() {
                        if (!current.runs.empty()) {
                            current.height = chordLineH + lineGap;
                            cursorY += current.height;
                            blk.visualLines.push_back(std::move(current));
                            current = VisualLine{};
                            current.kind = VisualLine::Kind::LyricWithChords;
                        }
                        x = 0.0f;
                    };
                    for (const auto& seg : line.segments) {
                        if (seg.chord.empty()) continue;
                        const std::string chordStr = ChordProParser::transposeChord(seg.chord, transposeSemitones_, preferFlats_);
                        const float w = measureTextWidth(chordFont, juce::String::fromUTF8(chordStr.c_str()));
                        if (!current.runs.empty() && maxLineW > 100.0f && (x + w) > maxLineW) {
                            flushChords();
                        }
                        current.hasChord = true;
                        current.runs.push_back({ chordStr, "", x });
                        x += w + chordGap * 1.4f;
                    }
                    flushChords();
                } else {
                    // Both: chords directly above lyrics with soft wrapping
                    VisualLine current;
                    current.kind = VisualLine::Kind::LyricWithChords;
                    float x = 0.0f;
                    float chordRightX = 0.0f;
                    auto flushBoth = [&]() {
                        if (!current.runs.empty()) {
                            if (current.hasChord && current.hasLyric) {
                                current.height = chordLineH + lyricLineH + lineGap;
                            } else if (current.hasChord) {
                                current.height = chordLineH + lineGap;
                            } else {
                                current.height = lyricLineH + lineGap;
                            }
                            cursorY += current.height;
                            blk.visualLines.push_back(std::move(current));
                            current = VisualLine{};
                            current.kind = VisualLine::Kind::LyricWithChords;
                        }
                        x = 0.0f;
                        chordRightX = 0.0f;
                    };
                    for (const auto& seg : line.segments) {
                        const std::string chordStr = seg.chord.empty()
                            ? std::string{}
                            : ChordProParser::transposeChord(seg.chord, transposeSemitones_, preferFlats_);
                        const std::string& lyricStr = seg.lyric;
                        const float chordW = chordStr.empty()
                            ? 0.0f
                            : measureTextWidth(chordFont, juce::String::fromUTF8(chordStr.c_str()));
                        const float lyricW = lyricStr.empty()
                            ? 0.0f
                            : measureTextAdvance(lyricFont, juce::String::fromUTF8(lyricStr.c_str()));

                        float drawX = chordStr.empty() ? x : std::max(x, chordRightX);
                        const float segRight = std::max(drawX + lyricW, chordStr.empty() ? 0.0f : (drawX + chordW));

                        if (!current.runs.empty() && maxLineW > 120.0f && segRight > maxLineW) {
                            flushBoth();
                            drawX = 0.0f;
                        }

                        if (!chordStr.empty()) {
                            current.hasChord = true;
                            chordRightX = drawX + chordW + chordGap;
                        }
                        for (unsigned char c : lyricStr) {
                            if (!std::isspace(c)) {
                                current.hasLyric = true;
                                break;
                            }
                        }

                        current.runs.push_back({ chordStr, lyricStr, drawX });
                        x = drawX + lyricW;
                        if (lyricStr.empty() && !chordStr.empty()) {
                            x = chordRightX;
                        }
                    }
                    flushBoth();
                }
            }
        }

        // Remove trailing lineGap on the final line so the visual gap between sections is symmetric
        if (!blk.visualLines.empty() && blk.visualLines.back().kind == VisualLine::Kind::LyricWithChords) {
            cursorY -= lineGap;
        }
        blk.contentBottomY = std::max(blk.contentTopY + headerPillH, cursorY);
        cursorY = blk.contentBottomY;
    }

    // Set continuous section boundaries:
    // - startBoundaryY[i] = lyricsTopY[i] (so title pill is above vertical centre and lyrics start AT centre)
    // - endBoundaryY[i] = startBoundaryY[i + 1] (zero discontinuity across boundaries!)
    // - final block ends at its own contentBottomY so its last line finishes at vertical centre
    for (size_t i = 0; i < blocks_.size(); ++i) {
        blocks_[i].startBoundaryY = blocks_[i].lyricsTopY;
    }
    for (size_t i = 0; i < blocks_.size(); ++i) {
        if (blocks_[i].isPreSong) {
            // Hold scroll completely stationary during Pre Song (startBoundaryY == endBoundaryY)
            size_t nextVis = i + 1;
            while (nextVis < blocks_.size() && blocks_[nextVis].isPreSong) {
                ++nextVis;
            }
            const float holdY = (nextVis < blocks_.size())
                                    ? blocks_[nextVis].startBoundaryY
                                    : blocks_[i].contentBottomY;
            blocks_[i].startBoundaryY = holdY;
            blocks_[i].endBoundaryY = holdY;
        } else {
            size_t nextVis = i + 1;
            while (nextVis < blocks_.size() && blocks_[nextVis].isPreSong) {
                ++nextVis;
            }
            blocks_[i].endBoundaryY = (nextVis < blocks_.size())
                                          ? blocks_[nextVis].startBoundaryY
                                          : blocks_[i].contentBottomY;
        }
    }

    totalContentHeight_ = blocks_.back().endBoundaryY;
}

float LiveChordPanelComponent::computeMinFocalY() const {
    return 0.0f;
}

float LiveChordPanelComponent::computeMaxFocalY() const {
    return std::max(0.0f, totalContentHeight_);
}

void LiveChordPanelComponent::clearClickLoopAnchor() {
    hasClickLoopAnchor_ = false;
    clickLoopBarOffset_ = 0.0;
    clickLoopSecOffset_ = 0.0;
    clickLoopAnchorFocalY_ = 0.0f;
}

double LiveChordPanelComponent::computeCurrentClickElapsedSeconds(double bars) const {
    const double effectiveBpb = playbackCompoundMeter_
        ? (static_cast<double>(playbackBeatsPerBar_) / 3.0)
        : static_cast<double>(playbackBeatsPerBar_);
    const double secondsPerBar = (60.0 / static_cast<double>(std::max(20, playbackTempoBpm_))) *
                                 std::max(1.0, effectiveBpb);
    return std::max(0.0, (bars - 2.0) * secondsPerBar);
}

double LiveChordPanelComponent::focalYToVirtualBar(float focalY) const {
    if (blocks_.empty()) return 2.0;
    size_t firstVis = 0;
    while (firstVis + 1 < blocks_.size() && blocks_[firstVis].isPreSong) {
        ++firstVis;
    }
    if (focalY <= blocks_[firstVis].startBoundaryY) {
        return static_cast<double>(blocks_[firstVis].startBar);
    }
    if (focalY >= blocks_.back().endBoundaryY) {
        return static_cast<double>(blocks_.back().endBar);
    }
    for (size_t i = firstVis; i < blocks_.size(); ++i) {
        const auto& blk = blocks_[i];
        if (blk.isPreSong) continue;
        if (focalY >= blk.startBoundaryY && focalY <= blk.endBoundaryY) {
            const double spanPx = std::max(1e-3, static_cast<double>(blk.endBoundaryY - blk.startBoundaryY));
            const double t = std::clamp(static_cast<double>(focalY - blk.startBoundaryY) / spanPx, 0.0, 1.0);
            return static_cast<double>(blk.startBar) +
                   t * static_cast<double>(std::max(1, blk.endBar - blk.startBar));
        }
    }
    return static_cast<double>(blocks_.back().endBar);
}

void LiveChordPanelComponent::anchorClickLoopToFocalY(float focalY) {
    if (blocks_.empty()) return;
    const float clampedY = std::clamp(focalY, computeMinFocalY(), computeMaxFocalY());
    clickLoopAnchorFocalY_ = clampedY;
    hasClickLoopAnchor_ = true;

    if (hasStructuredTimeline_ && !timelineSpans_.empty()) {
        const double virtualBar = focalYToVirtualBar(clampedY);
        const double baseBars = (lastIsPlaying_ && lastTotalBarsElapsed_ >= 2.0) ? lastTotalBarsElapsed_ : 2.0;
        clickLoopBarOffset_ = virtualBar - baseBars;
    } else {
        const float firstY = blocks_[0].startBoundaryY;
        const float lastY = blocks_.back().endBoundaryY;
        const double spanPx = std::max(1e-3, static_cast<double>(lastY - firstY));
        const double progress = std::clamp(static_cast<double>(clampedY - firstY) / spanPx, 0.0, 1.0);
        const double durSec = static_cast<double>(std::max(15, clickScrollDurationSeconds_));
        const double targetElapsedSec = progress * durSec;
        const double baseElapsedSec = (lastIsPlaying_ && lastTotalBarsElapsed_ >= 2.0)
                                          ? computeCurrentClickElapsedSeconds(lastTotalBarsElapsed_)
                                          : 0.0;
        clickLoopSecOffset_ = targetElapsedSec - baseElapsedSec;
    }
}

void LiveChordPanelComponent::updateActiveBlockFromFocalY() {
    if (blocks_.empty()) {
        activeBlockIndex_ = -1;
        return;
    }
    int found = -1;
    for (int i = 0; i < static_cast<int>(blocks_.size()); ++i) {
        const auto& blk = blocks_[static_cast<size_t>(i)];
        if (blk.isPreSong) continue;
        if (currentFocalY_ >= blk.startBoundaryY && currentFocalY_ <= blk.endBoundaryY) {
            found = i;
            break;
        }
    }
    if (found < 0) {
        size_t firstVis = 0;
        while (firstVis + 1 < blocks_.size() && blocks_[firstVis].isPreSong) ++firstVis;
        found = (currentFocalY_ <= blocks_[firstVis].startBoundaryY)
                    ? static_cast<int>(firstVis)
                    : (static_cast<int>(blocks_.size()) - 1);
    }
    activeBlockIndex_ = found;
}

void LiveChordPanelComponent::updatePlaybackPosition(double totalBarsElapsed,
                                                     bool isPlaying,
                                                     int selectedStartSectionIndex,
                                                     bool inSectionStartCountIn,
                                                     int queuedSectionIndex) {
    const bool playStateChanged = (isPlaying != lastIsPlaying_);
    const bool startSelectionChanged = (selectedStartSectionIndex != lastSelectedStartSection_);
    const bool countInChanged = (inSectionStartCountIn != lastInSectionStartCountIn_);
    const bool barMoved = std::abs(totalBarsElapsed - lastTotalBarsElapsed_) > 1e-4;

    if (!playStateChanged && !startSelectionChanged && !countInChanged && !barMoved &&
        queuedSectionIndex == lastQueuedSection_) {
        return;
    }

    const bool stoppedNow = (lastIsPlaying_ && !isPlaying);
    const bool restartedFromBackToStart =
        (lastIsPlaying_ && isPlaying && lastTotalBarsElapsed_ >= 2.0 && totalBarsElapsed < 2.0);
    if (stoppedNow || restartedFromBackToStart) {
        clearClickLoopAnchor();
    }

    lastTotalBarsElapsed_ = totalBarsElapsed;
    lastIsPlaying_ = isPlaying;
    lastSelectedStartSection_ = selectedStartSectionIndex;
    lastInSectionStartCountIn_ = inSectionStartCountIn;
    lastQueuedSection_ = queuedSectionIndex;

    if (blocks_.empty()) return;

    if (!autoScrollEnabled_) {
        return;
    }

    const bool snap = (!isPlaying || startSelectionChanged || playStateChanged);
    applyPlaybackFocalTarget(snap);
}

void LiveChordPanelComponent::applyPlaybackFocalTarget(bool snapImmediately) {
    if (blocks_.empty()) {
        activeBlockIndex_ = -1;
        isUpcomingPreview_ = false;
        return;
    }

    const int blockCount = static_cast<int>(blocks_.size());
    int newActive = activeBlockIndex_;
    bool newUpcoming = false;
    float newTargetFocal = targetFocalY_;

    auto findBlockForY = [this, blockCount](float y) -> int {
        for (int i = 0; i < blockCount; ++i) {
            const auto& blk = blocks_[static_cast<size_t>(i)];
            if (blk.isPreSong) continue;
            if (y >= blk.startBoundaryY && y <= blk.endBoundaryY) {
                return i;
            }
        }
        return (y <= blocks_[0].startBoundaryY) ? 0 : (blockCount - 1);
    };

    if (!hasStructuredTimeline_ || timelineSpans_.empty()) {
        // Unsectioned Click Loop mode: hold during the 2-bar count-in (or at user's scrolled anchor),
        // then smoothly scroll across the chart over clickScrollDurationSeconds_.
        const float firstY = blocks_[0].startBoundaryY;
        const float lastY = blocks_.back().endBoundaryY;
        if (!lastIsPlaying_ || lastTotalBarsElapsed_ < 2.0) {
            if (clickLoopMode_ && hasClickLoopAnchor_) {
                newTargetFocal = clickLoopAnchorFocalY_;
                newActive = findBlockForY(newTargetFocal);
                newUpcoming = lastIsPlaying_ && (lastTotalBarsElapsed_ < 2.0);
            } else {
                newActive = 0;
                newTargetFocal = firstY;
                newUpcoming = lastIsPlaying_ && (lastTotalBarsElapsed_ < 2.0);
            }
        } else {
            const double elapsedSec = computeCurrentClickElapsedSeconds(lastTotalBarsElapsed_) +
                                      (clickLoopMode_ && hasClickLoopAnchor_ ? clickLoopSecOffset_ : 0.0);
            const double durSec = static_cast<double>(std::max(15, clickScrollDurationSeconds_));
            const double progress = std::clamp(elapsedSec / durSec, 0.0, 1.0);
            newTargetFocal = firstY + static_cast<float>(progress) * std::max(0.0f, lastY - firstY);
            newActive = findBlockForY(newTargetFocal);
            if (progress >= 1.0) newActive = blockCount - 1;
            newUpcoming = false;
        }
    } else if (!lastIsPlaying_) {
        if (clickLoopMode_ && hasClickLoopAnchor_) {
            newTargetFocal = clickLoopAnchorFocalY_;
            newActive = findBlockForY(newTargetFocal);
            newUpcoming = false;
        } else {
            // Stopped / Pre-play: center on selected start section (or first non-Pre-Song, non-Count musical section)
            int defaultIdx = 0;
            while (defaultIdx + 1 < blockCount &&
                   (blocks_[static_cast<size_t>(defaultIdx)].isPreSong ||
                    blocks_[static_cast<size_t>(defaultIdx)].isCount)) {
                ++defaultIdx;
            }
            int startIdx = (lastSelectedStartSection_ >= 0 && lastSelectedStartSection_ < blockCount &&
                            !blocks_[static_cast<size_t>(lastSelectedStartSection_)].isPreSong)
                ? lastSelectedStartSection_
                : defaultIdx;
            newActive = std::clamp(startIdx, 0, blockCount - 1);
            newTargetFocal = blocks_[static_cast<size_t>(newActive)].startBoundaryY;
            newUpcoming = false;
        }
    } else if (lastInSectionStartCountIn_) {
        // 1-bar pre-roll count-in into a chosen start section: hold at its start boundary ready to go
        int startIdx = std::clamp(lastSelectedStartSection_, 0, blockCount - 1);
        newActive = startIdx;
        newTargetFocal = blocks_[static_cast<size_t>(startIdx)].startBoundaryY;
        newUpcoming = true;
    } else if (clickLoopMode_ && hasClickLoopAnchor_ && lastTotalBarsElapsed_ < 2.0) {
        // Click Loop 2-bar count-in with user-scrolled anchor: hold at user's scrolled spot until bar 2 begins
        newTargetFocal = clickLoopAnchorFocalY_;
        newActive = findBlockForY(newTargetFocal);
        newUpcoming = true;
    } else {
        // Active continuous playback: interpolate smoothly between startBoundaryY and endBoundaryY
        const double bars = std::max(
            0.0, lastTotalBarsElapsed_ + (clickLoopMode_ && hasClickLoopAnchor_ ? clickLoopBarOffset_ : 0.0));
        if (bars < static_cast<double>(blocks_[0].startBar)) {
            // Prepended 2-bar count-in before Section 0: hold at boundary 0 ready for downbeat
            newActive = 0;
            newTargetFocal = blocks_[0].startBoundaryY;
            newUpcoming = true;
        } else if (bars >= static_cast<double>(blocks_.back().endBar)) {
            newActive = blockCount - 1;
            newTargetFocal = blocks_.back().endBoundaryY;
            newUpcoming = false;
        } else {
            int foundIdx = blockCount - 1;
            for (int i = 0; i < blockCount; ++i) {
                if (bars >= static_cast<double>(blocks_[static_cast<size_t>(i)].startBar) &&
                    bars < static_cast<double>(blocks_[static_cast<size_t>(i)].endBar)) {
                    foundIdx = i;
                    break;
                }
            }
            const auto& blk = blocks_[static_cast<size_t>(foundIdx)];
            const double spanLen = static_cast<double>(std::max(1, blk.endBar - blk.startBar));
            const double t = std::clamp((bars - static_cast<double>(blk.startBar)) / spanLen, 0.0, 1.0);
            newActive = foundIdx;
            newTargetFocal = blk.startBoundaryY + static_cast<float>(t) * (blk.endBoundaryY - blk.startBoundaryY);

            // If we are on Pre Song or an explicit Count-In section, badge shows UP NEXT for the following musical block
            if ((blk.isPreSong || blk.isCount) && foundIdx + 1 < blockCount) {
                newUpcoming = true;
            } else {
                newUpcoming = false;
            }
        }
    }

    const bool headerChanged = (newActive != activeBlockIndex_) || (newUpcoming != isUpcomingPreview_);
    activeBlockIndex_ = newActive;
    isUpcomingPreview_ = newUpcoming;
    targetFocalY_ = std::clamp(newTargetFocal, computeMinFocalY(), computeMaxFocalY());

    const float prevFocal = currentFocalY_;
    if (snapImmediately || std::abs(targetFocalY_ - currentFocalY_) > 240.0f) {
        currentFocalY_ = targetFocalY_;
    } else {
        // Direct steady tracking during continuous playback; gentle smoothing only on tiny jumps
        currentFocalY_ = targetFocalY_;
    }

    if (headerChanged) {
        updateSectionButtons();
        if (onDisplayedSectionChanged) {
            onDisplayedSectionChanged();
        }
    }
    if (headerChanged || std::abs(currentFocalY_ - prevFocal) > 0.05f) {
        repaint();
    }
}

void LiveChordPanelComponent::setActivePlaybackSection(const std::string& nowSectionName,
                                                       const std::string& nextSectionName,
                                                       bool hasStructuredSections) {
    if (sections_.empty()) return;

    // Convenience path when callers haven't set full SectionSpans (e.g. standalone widget tests)
    if (!hasStructuredTimeline_ || timelineSpans_.empty()) {
        if (blocks_.empty()) {
            rebuildTimelineBlocks();
            layoutBlocks();
        }
        if (!hasStructuredSections) {
            if (activeBlockIndex_ < 0 && !blocks_.empty()) {
                activeBlockIndex_ = 0;
                currentFocalY_ = targetFocalY_ = blocks_[0].startBoundaryY;
            }
            isUpcomingPreview_ = false;
            updateSectionButtons();
            repaint();
            return;
        }

        const int nowIdx = ChordProParser::matchSectionIndex(sections_, nowSectionName);
        const int nextIdx = ChordProParser::matchSectionIndex(sections_, nextSectionName);
        if (nowIdx >= 0 && nowIdx < static_cast<int>(blocks_.size())) {
            activeBlockIndex_ = nowIdx;
            isUpcomingPreview_ = false;
            currentFocalY_ = targetFocalY_ = blocks_[static_cast<size_t>(nowIdx)].startBoundaryY;
        } else if (nextIdx >= 0 && nextIdx < static_cast<int>(blocks_.size())) {
            activeBlockIndex_ = nextIdx;
            isUpcomingPreview_ = true;
            currentFocalY_ = targetFocalY_ = blocks_[static_cast<size_t>(nextIdx)].startBoundaryY;
        } else {
            activeBlockIndex_ = -1;
            isUpcomingPreview_ = false;
        }
        updateSectionButtons();
        repaint();
    }
}

void LiveChordPanelComponent::stepManualSection(int delta) {
    if (blocks_.empty()) return;
    if (!clickLoopMode_ && autoScrollEnabled_) {
        autoScrollEnabled_ = false;
        updateAutoScrollButtonStyle();
    }
    isUpcomingPreview_ = false;

    const int count = static_cast<int>(blocks_.size());
    int nextIdx = activeBlockIndex_;
    if (nextIdx < 0) {
        nextIdx = (delta >= 0) ? 0 : (count - 1);
    } else {
        nextIdx = std::clamp(nextIdx + delta, 0, count - 1);
    }
    const int stepDir = (delta >= 0) ? 1 : -1;
    while (nextIdx >= 0 && nextIdx < count && blocks_[static_cast<size_t>(nextIdx)].isPreSong) {
        nextIdx += stepDir;
    }
    if (nextIdx < 0 || nextIdx >= count || blocks_[static_cast<size_t>(nextIdx)].isPreSong) {
        return;
    }
    activeBlockIndex_ = nextIdx;

    targetFocalY_ = blocks_[static_cast<size_t>(activeBlockIndex_)].startBoundaryY;
    currentFocalY_ = targetFocalY_;
    if (clickLoopMode_ && autoScrollEnabled_) {
        anchorClickLoopToFocalY(currentFocalY_);
    }
    updateSectionButtons();
    if (onDisplayedSectionChanged) {
        onDisplayedSectionChanged();
    }
    repaint();
}

std::string LiveChordPanelComponent::getDisplayedSectionHeader() const {
    if (activeBlockIndex_ >= 0 && activeBlockIndex_ < static_cast<int>(blocks_.size())) {
        const auto& cur = blocks_[static_cast<size_t>(activeBlockIndex_)];
        if (isUpcomingPreview_ && (cur.isPreSong || cur.isCount)) {
            int nextIdx = activeBlockIndex_ + 1;
            while (nextIdx < static_cast<int>(blocks_.size()) &&
                   (blocks_[static_cast<size_t>(nextIdx)].isPreSong ||
                    (cur.isPreSong && blocks_[static_cast<size_t>(nextIdx)].isCount))) {
                ++nextIdx;
            }
            if (nextIdx < static_cast<int>(blocks_.size())) {
                return blocks_[static_cast<size_t>(nextIdx)].displayHeader;
            }
        }
        return cur.displayHeader;
    }
    return {};
}

std::string LiveChordPanelComponent::getNextDisplayedSectionHeader() const {
    if (activeBlockIndex_ < 0 || activeBlockIndex_ >= static_cast<int>(blocks_.size())) {
        return {};
    }
    int curIdx = activeBlockIndex_;
    while (curIdx + 1 < static_cast<int>(blocks_.size()) &&
           blocks_[static_cast<size_t>(curIdx)].isPreSong) {
        ++curIdx;
    }
    int nextIdx = curIdx + 1;
    while (nextIdx < static_cast<int>(blocks_.size()) &&
           blocks_[static_cast<size_t>(nextIdx)].isPreSong) {
        ++nextIdx;
    }
    if (nextIdx < static_cast<int>(blocks_.size())) {
        return blocks_[static_cast<size_t>(nextIdx)].displayHeader;
    }
    return {};
}

float LiveChordPanelComponent::getBlockStartBoundaryY(int blockIndex) const {
    if (blockIndex < 0 || blockIndex >= static_cast<int>(blocks_.size())) return 0.0f;
    return blocks_[static_cast<size_t>(blockIndex)].startBoundaryY;
}

float LiveChordPanelComponent::getBlockEndBoundaryY(int blockIndex) const {
    if (blockIndex < 0 || blockIndex >= static_cast<int>(blocks_.size())) return 0.0f;
    return blocks_[static_cast<size_t>(blockIndex)].endBoundaryY;
}

float LiveChordPanelComponent::getBlockTitleTopY(int blockIndex) const {
    if (blockIndex < 0 || blockIndex >= static_cast<int>(blocks_.size())) return 0.0f;
    return blocks_[static_cast<size_t>(blockIndex)].contentTopY;
}

float LiveChordPanelComponent::getBlockLyricsTopY(int blockIndex) const {
    if (blockIndex < 0 || blockIndex >= static_cast<int>(blocks_.size())) return 0.0f;
    return blocks_[static_cast<size_t>(blockIndex)].lyricsTopY;
}

bool LiveChordPanelComponent::isBlockLitUp(int blockIndex) const {
    if (blockIndex < 0 || blockIndex >= static_cast<int>(blocks_.size())) return false;
    if (blocks_[static_cast<size_t>(blockIndex)].isPreSong) return false;

    // On a Click Loop, keep all visible sections fully lit up at 100% brightness
    if (clickLoopMode_) {
        return true;
    }

    if (activeBlockIndex_ < 0) return false;

    if (blockIndex == activeBlockIndex_) {
        return true;
    }

    // During structured playback, light up the upcoming section as soon as its count-in starts:
    //  - Throughout an explicit leading "Count" section, light up the section it counts into.
    //  - During the final 1 bar of the current section ("<Next>, 2, 3, 4"), light up the
    //    upcoming section (or queued jump target if one is armed).
    //  - Never light up upcoming lyrics during Pre Song (Pre Song loops without scrolling).
    if (lastIsPlaying_ && hasStructuredTimeline_ && !lastInSectionStartCountIn_) {
        const auto& activeBlk = blocks_[static_cast<size_t>(activeBlockIndex_)];
        if (activeBlk.isPreSong) {
            return false;
        }
        const int targetNextIdx = (lastQueuedSection_ >= 0 && lastQueuedSection_ < static_cast<int>(blocks_.size()))
            ? lastQueuedSection_
            : (activeBlockIndex_ + 1);

        if (blockIndex == targetNextIdx) {
            if (activeBlk.isCount) {
                return true;
            }
            const double bars = std::max(
                0.0, lastTotalBarsElapsed_ + (clickLoopMode_ && hasClickLoopAnchor_ ? clickLoopBarOffset_ : 0.0));
            if (bars >= static_cast<double>(activeBlk.endBar) - 1.0 &&
                bars < static_cast<double>(activeBlk.endBar)) {
                return true;
            }
        }
    }

    return false;
}

void LiveChordPanelComponent::updateSectionButtons() {
    const int count = static_cast<int>(blocks_.size());
    int firstVis = 0;
    while (firstVis < count && blocks_[static_cast<size_t>(firstVis)].isPreSong) ++firstVis;
    int lastVis = count - 1;
    while (lastVis >= 0 && blocks_[static_cast<size_t>(lastVis)].isPreSong) --lastVis;
    prevSectionBtn_.setEnabled(firstVis < lastVis && activeBlockIndex_ > firstVis);
    nextSectionBtn_.setEnabled(firstVis < lastVis && activeBlockIndex_ < lastVis);
}

void LiveChordPanelComponent::scrollByPixels(float deltaPx) {
    if (blocks_.empty()) return;

    if (!clickLoopMode_ && autoScrollEnabled_) {
        autoScrollEnabled_ = false;
        updateAutoScrollButtonStyle();
    }
    const int prevActive = activeBlockIndex_;
    currentFocalY_ = std::clamp(currentFocalY_ + deltaPx, computeMinFocalY(), computeMaxFocalY());
    targetFocalY_ = currentFocalY_;
    updateActiveBlockFromFocalY();

    if (clickLoopMode_ && autoScrollEnabled_) {
        anchorClickLoopToFocalY(currentFocalY_);
    }
    updateSectionButtons();
    if (activeBlockIndex_ != prevActive && onDisplayedSectionChanged) {
        onDisplayedSectionChanged();
    }
    repaint();
}

void LiveChordPanelComponent::mouseWheelMove(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel) {
    if (blocks_.empty()) {
        juce::Component::mouseWheelMove(event, wheel);
        return;
    }

    const float deltaPx = (wheel.isReversed ? 1.0f : -1.0f) * wheel.deltaY * 140.0f;
    scrollByPixels(deltaPx);
}

void LiveChordPanelComponent::paint(juce::Graphics& g) {
    auto bounds = getLocalBounds().toFloat().reduced(0.5f);

    g.setColour(juce::Colour(0xFF131620));
    g.fillRoundedRectangle(bounds, 5.0f);

    // Header strip background
    auto headerArea = getLocalBounds().removeFromTop(kHeaderHeight);
    {
        juce::Graphics::ScopedSaveState state(g);
        juce::Path clip;
        clip.addRoundedRectangle(bounds, 5.0f);
        g.reduceClipRegion(clip);
        g.setColour(juce::Colour(0xFF1A1E2B));
        g.fillRect(headerArea);
    }

    // Header section pill + live key pill
    auto leftArea = headerArea.reduced(10, 6);
    leftArea.removeFromRight(222);

    const std::string headerText = getDisplayedSectionHeader();
    if (!headerText.empty() && activeBlockIndex_ >= 0 && activeBlockIndex_ < static_cast<int>(blocks_.size())) {
        int badgeIdx = activeBlockIndex_;
        const auto& activeCur = blocks_[static_cast<size_t>(activeBlockIndex_)];
        if (isUpcomingPreview_ && (activeCur.isPreSong || activeCur.isCount)) {
            int nextIdx = activeBlockIndex_ + 1;
            while (nextIdx < static_cast<int>(blocks_.size()) &&
                   (blocks_[static_cast<size_t>(nextIdx)].isPreSong ||
                    (activeCur.isPreSong && blocks_[static_cast<size_t>(nextIdx)].isCount))) {
                ++nextIdx;
            }
            if (nextIdx < static_cast<int>(blocks_.size())) {
                badgeIdx = nextIdx;
            }
        }
        const auto& blk = blocks_[static_cast<size_t>(badgeIdx)];
        const juce::String badgeText = (isUpcomingPreview_ ? "UP NEXT: " : "") +
            juce::String::fromUTF8(headerText.c_str()).toUpperCase();
        const juce::Font badgeFont { juce::FontOptions(11.5f, juce::Font::bold) };
        const int pillW = std::min(leftArea.getWidth(),
                                   static_cast<int>(std::ceil(measureTextWidth(badgeFont, badgeText))) + 18);
        auto pill = leftArea.removeFromLeft(std::max(54, pillW)).toFloat();
        const juce::Colour accent = sectionAccentColour(blk.displayHeader, blk.blockType, isUpcomingPreview_);

        g.setColour(accent.withAlpha(0.22f));
        g.fillRoundedRectangle(pill, 4.0f);
        g.setColour(accent.withAlpha(0.75f));
        g.drawRoundedRectangle(pill, 4.0f, 1.0f);
        g.setColour(accent.brighter(0.60f));
        g.setFont(badgeFont);
        g.drawText(badgeText, pill.toNearestInt(), juce::Justification::centred, true);

        leftArea.removeFromLeft(8);

        if (displayMode_ != LiveChordDisplayMode::LyricsOnly && !targetKey_.empty() && leftArea.getWidth() >= 48) {
            const juce::String keyText = "Key: " + juce::String::fromUTF8(targetKey_.c_str());
            const juce::Font keyFont { juce::FontOptions(11.0f, juce::Font::bold) };
            const int keyW = std::min(leftArea.getWidth(),
                                      static_cast<int>(std::ceil(measureTextWidth(keyFont, keyText))) + 14);
            auto keyPill = leftArea.removeFromLeft(keyW).toFloat();
            const juce::Colour keyCol = (transposeSemitones_ != 0) ? AppTheme::tabLiveAccent : juce::Colour(0xFF475569);
            g.setColour(keyCol.withAlpha(0.24f));
            g.fillRoundedRectangle(keyPill, 4.0f);
            g.setColour(keyCol.brighter(0.65f));
            g.setFont(keyFont);
            g.drawText(keyText, keyPill.toNearestInt(), juce::Justification::centred, true);
        }
    } else {
        g.setColour(AppTheme::textMuted);
        g.setFont(juce::FontOptions(12.0f, juce::Font::bold));
        g.drawText("LYRICS & CHORDS", leftArea, juce::Justification::centredLeft, true);
    }

    // Body teleprompter viewport area
    auto bodyArea = getLocalBounds().withTrimmedTop(kHeaderHeight + 1).reduced(1, 1);
    {
        juce::Graphics::ScopedSaveState state(g);
        g.reduceClipRegion(bodyArea);

        if (sections_.empty()) {
            auto box = bodyArea.reduced(20);
            g.setColour(AppTheme::textMuted.withAlpha(0.85f));
            g.setFont(juce::FontOptions(14.0f, juce::Font::bold));
            g.drawText("No chord sheet attached",
                       box.removeFromTop(26), juce::Justification::centred, true);
            g.setFont(juce::FontOptions(12.0f));
            g.setColour(AppTheme::textMuted.withAlpha(0.60f));
            g.drawFittedText("Import or create a ChordPro chart in Song Library to see scrolling live lyrics and chords here.",
                             box.removeFromTop(44), juce::Justification::centredTop, 3);
        } else if (!blocks_.empty()) {
            const float bodyTop = static_cast<float>(bodyArea.getY());
            const float bodyBottom = static_cast<float>(bodyArea.getBottom());
            const float bodyMidY = bodyTop + static_cast<float>(bodyArea.getHeight()) * 0.5f;
            const float padX = 18.0f;
            const float bodyW = std::max(140.0f, static_cast<float>(bodyArea.getWidth()) - 2.0f * padX - 8.0f);

            // Subtle centre reading-position focus indicator on left margin & faint guide line
            g.setColour(AppTheme::tabLiveAccent.withAlpha(0.06f));
            g.fillRect(static_cast<float>(bodyArea.getX()), bodyMidY - 1.0f,
                       static_cast<float>(bodyArea.getWidth()), 2.0f);
            {
                juce::Path marker;
                const float mx = static_cast<float>(bodyArea.getX()) + 3.0f;
                marker.addTriangle(mx, bodyMidY - 4.5f, mx, bodyMidY + 4.5f, mx + 6.5f, bodyMidY);
                g.setColour(AppTheme::tabLiveAccent.withAlpha(0.75f));
                g.fillPath(marker);
            }

            const float lyricPt = (displayMode_ == LiveChordDisplayMode::LyricsOnly) ? 18.0f : 16.0f;
            const float chordPt = (displayMode_ == LiveChordDisplayMode::ChordsOnly) ? 18.5f : 15.0f;
            const juce::Font lyricFont { juce::FontOptions(lyricPt) };
            const juce::Font chordFont { juce::FontOptions(chordPt, juce::Font::bold) };
            const juce::Font pillFont { juce::FontOptions(11.0f, juce::Font::bold) };
            const juce::Font commentFont { juce::FontOptions(13.0f, juce::Font::italic) };
            const juce::Font tabFont { juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), 12.5f, juce::Font::plain) };
            const float chordLineH = chordFont.getHeight() + 2.0f;

            // Render every visible block translated so content coordinate currentFocalY_ sits at bodyMidY
            for (int i = 0; i < static_cast<int>(blocks_.size()); ++i) {
                const auto& blk = blocks_[static_cast<size_t>(i)];
                if (blk.isPreSong) {
                    continue;
                }
                const float screenTop = bodyMidY + (blk.contentTopY - currentFocalY_);
                const float screenBottom = bodyMidY + (blk.contentBottomY - currentFocalY_);

                // Cull blocks completely outside visible body
                if (screenBottom < bodyTop - 24.0f || screenTop > bodyBottom + 24.0f) {
                    continue;
                }

                // Lit-up section (active or currently being counted in): full 100% brightness + subtle luminous highlight.
                // Upcoming sections before count-in: 50% preview; completed sections: 28% dimmed.
                const bool litUp = isBlockLitUp(i);
                float alpha = 1.0f;
                if (!litUp && activeBlockIndex_ >= 0) {
                    alpha = (i < activeBlockIndex_) ? 0.28f : 0.50f;
                }

                const float startX = static_cast<float>(bodyArea.getX()) + padX;
                const juce::Colour accent = sectionAccentColour(blk.displayHeader, blk.blockType, false);

                if (blk.chordSectionIndex >= 0 && litUp) {
                    juce::Rectangle<float> glowRect(startX - 8.0f, screenTop - 5.0f,
                                                    bodyW + 16.0f, (screenBottom - screenTop) + 10.0f);
                    g.setColour(accent.withAlpha(0.09f));
                    g.fillRoundedRectangle(glowRect, 6.0f);
                }

                if (blk.chordSectionIndex < 0) {
                    // Compact marker card for Count / Intro / Instrumental / Turnaround
                    const int barCount = std::max(1, blk.endBar - blk.startBar);
                    juce::String label = juce::String::fromUTF8(blk.displayHeader.c_str()).toUpperCase();
                    if (!blk.isCount) {
                        label += "  (" + juce::String(barCount) + (barCount == 1 ? " bar)" : " bars)");
                    }
                    juce::Rectangle<float> card(startX, screenTop + 4.0f, bodyW, 30.0f);
                    g.setColour(AppTheme::bgPanel.withAlpha(0.75f * alpha));
                    g.fillRoundedRectangle(card, 5.0f);
                    g.setColour(AppTheme::borderCol.withAlpha(0.70f * alpha));
                    g.drawRoundedRectangle(card, 5.0f, 1.0f);
                    g.setColour(AppTheme::textMuted.brighter(0.25f).withAlpha(alpha));
                    g.setFont(pillFont);
                    g.drawText(label, card.toNearestInt(), juce::Justification::centred, true);
                    continue;
                }

                // Draw section header pill
                const juce::String pillText = juce::String::fromUTF8(blk.displayHeader.c_str()).toUpperCase();
                const float pillW = std::min(bodyW, measureTextWidth(pillFont, pillText) + 18.0f);
                juce::Rectangle<float> pill(startX, screenTop, pillW, 22.0f);
                g.setColour(accent.withAlpha(0.18f * alpha));
                g.fillRoundedRectangle(pill, 4.0f);
                g.setColour(accent.withAlpha(0.65f * alpha));
                g.drawRoundedRectangle(pill, 4.0f, 1.0f);
                g.setColour(accent.brighter(0.55f).withAlpha(alpha));
                g.setFont(pillFont);
                g.drawText(pillText, pill.toNearestInt(), juce::Justification::centred, true);

                const bool hasAccentBar = (blk.blockType == ChordProBlockType::Chorus ||
                                           blk.blockType == ChordProBlockType::Bridge);
                const float lineX = startX + (hasAccentBar ? 12.0f : 0.0f);
                const float lineW = std::max(120.0f, bodyW - (hasAccentBar ? 12.0f : 0.0f));

                float y = screenTop + 22.0f + 8.0f;
                const float barStartY = y;

                for (const auto& vl : blk.visualLines) {
                    if (y + vl.height >= bodyTop - 10.0f && y <= bodyBottom + 10.0f) {
                        if (vl.kind == VisualLine::Kind::Comment) {
                            g.setColour(AppTheme::textMuted.withAlpha(0.85f * alpha));
                            g.setFont(commentFont);
                            g.drawText(juce::String::fromUTF8(vl.text.c_str()),
                                       static_cast<int>(lineX), static_cast<int>(y),
                                       static_cast<int>(lineW), static_cast<int>(vl.height),
                                       juce::Justification::centredLeft, true);
                        } else if (vl.kind == VisualLine::Kind::TabLine) {
                            g.setColour(juce::Colour(0xFF93C5FD).withAlpha(alpha));
                            g.setFont(tabFont);
                            g.drawText(juce::String::fromUTF8(vl.text.c_str()),
                                       static_cast<int>(lineX), static_cast<int>(y),
                                       static_cast<int>(lineW), static_cast<int>(vl.height),
                                       juce::Justification::centredLeft, false);
                        } else if (vl.kind == VisualLine::Kind::ChordGrid) {
                            ChordGridRenderer::drawChordGridRow(
                                g, vl.gridRow, vl.gridAlignedBars,
                                lineX, y, lineW, vl.height - 4.0f,
                                chordFont, transposeSemitones_, preferFlats_, alpha);
                        } else if (vl.kind == VisualLine::Kind::LyricWithChords) {
                            const float chordY = y;
                            const float lyricY = vl.hasChord ? (y + chordLineH) : y;

                            if (vl.hasChord) {
                                const juce::Colour chordCol = litUp ? juce::Colour(0xFF7DD3FC) : juce::Colour(0xFF60A5FA);
                                g.setColour(chordCol.withAlpha(alpha));
                                g.setFont(chordFont);
                                for (const auto& run : vl.runs) {
                                    if (!run.chord.empty()) {
                                        g.drawSingleLineText(juce::String::fromUTF8(run.chord.c_str()),
                                                             static_cast<int>(std::round(lineX + run.x)),
                                                             static_cast<int>(std::round(chordY + chordFont.getAscent())));
                                    }
                                }
                            }
                            if (vl.hasLyric) {
                                const juce::Colour lyricCol = litUp ? juce::Colours::white : AppTheme::textLight;
                                g.setColour(lyricCol.withAlpha(alpha));
                                g.setFont(lyricFont);
                                for (const auto& run : vl.runs) {
                                    if (!run.lyric.empty()) {
                                        g.drawSingleLineText(juce::String::fromUTF8(run.lyric.c_str()),
                                                             static_cast<int>(std::round(lineX + run.x)),
                                                             static_cast<int>(std::round(lyricY + lyricFont.getAscent())));
                                    }
                                }
                            }
                        }
                    }
                    y += vl.height;
                }

                if (hasAccentBar && screenBottom > barStartY + 6.0f) {
                    const juce::Colour barCol = (blk.blockType == ChordProBlockType::Chorus)
                        ? AppTheme::tabLiveAccent
                        : AppTheme::warningAmber;
                    g.setColour(barCol.withAlpha(0.75f * alpha));
                    g.fillRoundedRectangle(startX + 1.0f, barStartY, 3.5f, screenBottom - barStartY, 2.0f);
                }
            }

            // Subtle top & bottom fade gradients so scrolling lyrics enter and exit smoothly
            const float fadeH = 18.0f;
            const juce::Colour bgCol(0xFF131620);
            g.setGradientFill(juce::ColourGradient(bgCol, 0.0f, bodyTop,
                                                   bgCol.withAlpha(0.0f), 0.0f, bodyTop + fadeH, false));
            g.fillRect(static_cast<float>(bodyArea.getX()), bodyTop,
                       static_cast<float>(bodyArea.getWidth()), fadeH);

            g.setGradientFill(juce::ColourGradient(bgCol.withAlpha(0.0f), 0.0f, bodyBottom - fadeH,
                                                   bgCol, 0.0f, bodyBottom, false));
            g.fillRect(static_cast<float>(bodyArea.getX()), bodyBottom - fadeH,
                       static_cast<float>(bodyArea.getWidth()), fadeH);

            // Subtle scroll position indicator along the right edge
            if (totalContentHeight_ > 1.0f) {
                const float trackX = static_cast<float>(bodyArea.getRight() - 5);
                const float trackTop = bodyTop + 6.0f;
                const float trackH = std::max(20.0f, static_cast<float>(bodyArea.getHeight()) - 12.0f);
                const float thumbH = std::clamp(trackH * (static_cast<float>(bodyArea.getHeight()) /
                                                          (totalContentHeight_ + static_cast<float>(bodyArea.getHeight()))),
                                                18.0f, trackH * 0.45f);
                const float frac = std::clamp(currentFocalY_ / totalContentHeight_, 0.0f, 1.0f);
                const float thumbY = trackTop + frac * (trackH - thumbH);

                g.setColour(AppTheme::borderCol.withAlpha(0.35f));
                g.fillRoundedRectangle(trackX, trackTop, 3.0f, trackH, 1.5f);
                g.setColour(AppTheme::tabLiveAccent.withAlpha(0.75f));
                g.fillRoundedRectangle(trackX, thumbY, 3.0f, thumbH, 1.5f);
            }
        }
    }

    // Crisp outer border & header separator on top
    g.setColour(AppTheme::borderCol.interpolatedWith(AppTheme::tabLiveAccent, 0.25f));
    g.drawHorizontalLine(kHeaderHeight, 1.0f, static_cast<float>(getWidth() - 1));
    g.drawRoundedRectangle(bounds, 5.0f, 1.0f);
}

void LiveChordPanelComponent::resized() {
    auto header = getLocalBounds().removeFromTop(kHeaderHeight).reduced(8, 6);

    displayModeBox_.setBounds(header.removeFromRight(96));
    header.removeFromRight(5);
    autoScrollBtn_.setBounds(header.removeFromRight(46));
    header.removeFromRight(5);
    nextSectionBtn_.setBounds(header.removeFromRight(22));
    header.removeFromRight(3);
    prevSectionBtn_.setBounds(header.removeFromRight(22));

    layoutBlocks();
    if (autoScrollEnabled_) {
        applyPlaybackFocalTarget(true);
    }
    repaint();
}

} // namespace tracks
