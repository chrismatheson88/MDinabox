#pragma once

#include "../../Audio/SectionJumpUtils.h"
#include "../../Models/ChordProParser.h"
#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>
#include <string>
#include <vector>

namespace tracks {

enum class LiveChordDisplayMode {
    Both = 0,
    LyricsOnly = 1,
    ChordsOnly = 2
};

class LiveChordPanelComponent : public juce::Component {
public:
    LiveChordPanelComponent();
    ~LiveChordPanelComponent() override;

    void setChordProText(const std::string& rawText,
                         const std::string& fallbackKey = "",
                         const std::string& chordFlow = "");
    void setChordFlow(const std::string& chordFlow);
    void clearChordSheet();
    bool hasChordSheet() const { return !sections_.empty(); }

    void setTargetKey(const std::string& key);
    std::string getTargetKey() const { return targetKey_; }
    int getTransposeSemitones() const { return transposeSemitones_; }

    void setDisplayMode(LiveChordDisplayMode mode, bool notify = false);
    LiveChordDisplayMode getDisplayMode() const { return displayMode_; }

    void setAutoScrollEnabled(bool enabled);
    bool isAutoScrollEnabled() const { return autoScrollEnabled_; }
    void setClickLoopMode(bool enabled);
    bool isClickLoopMode() const { return clickLoopMode_; }
    void scrollByPixels(float deltaPx);
    void setClickScrollDurationSeconds(int seconds);
    int getClickScrollDurationSeconds() const { return clickScrollDurationSeconds_; }
    void setPlaybackMeterContext(int tempoBpm, int beatsPerBar, bool compoundMeter);

    // Supplies the song's ordered timeline spans so the teleprompter builds a continuous
    // scroll document matching the song's exact section sequence (e.g. V1 -> Ch -> V2 -> Ch).
    void setTimelineSpans(const std::vector<SectionSpan>& spans, bool hasStructuredTimeline);

    // Updates continuous fractional playback position (30 Hz during playback) to smoothly
    // scroll each section from its start gap boundary to its end gap boundary at vertical centre.
    void updatePlaybackPosition(double totalBarsElapsed,
                                bool isPlaying,
                                int selectedStartSectionIndex,
                                bool inSectionStartCountIn,
                                int queuedSectionIndex);

    // Legacy/convenience helper for tests & non-timeline matching
    void setActivePlaybackSection(const std::string& nowSectionName,
                                  const std::string& nextSectionName,
                                  bool hasStructuredSections);

    int getDisplayedSectionIndex() const { return activeBlockIndex_; }
    std::string getDisplayedSectionHeader() const;
    std::string getNextDisplayedSectionHeader() const;
    bool isShowingUpcomingPreview() const { return isUpcomingPreview_; }
    int getSectionCount() const { return static_cast<int>(blocks_.size()); }

    // Introspection helpers for verifying exact teleprompter scroll timing in tests
    float getCurrentFocalY() const { return currentFocalY_; }
    float getBlockStartBoundaryY(int blockIndex) const;
    float getBlockEndBoundaryY(int blockIndex) const;
    float getBlockTitleTopY(int blockIndex) const;
    float getBlockLyricsTopY(int blockIndex) const;
    bool isBlockLitUp(int blockIndex) const;

    std::function<void(LiveChordDisplayMode)> onDisplayModeChanged;
    std::function<void()> onDisplayedSectionChanged;

    void paint(juce::Graphics& g) override;
    void resized() override;
    void mouseWheelMove(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel) override;

private:
    struct VisualRun {
        std::string chord;
        std::string lyric;
        float x = 0.0f;
    };

    struct VisualLine {
        enum class Kind {
            Blank,
            Comment,
            TabLine,
            ChordGrid,
            LyricWithChords
        };
        Kind kind = Kind::LyricWithChords;
        std::string text;
        std::vector<VisualRun> runs;
        ChordProParser::ParsedGridRow gridRow;
        int gridAlignedBars = 4;
        bool hasChord = false;
        bool hasLyric = false;
        float height = 0.0f;
    };

    struct TimelineBlock {
        std::string displayHeader;
        ChordProBlockType blockType = ChordProBlockType::Normal;
        int chordSectionIndex = -1; // Index into sections_, or -1 for unmatched timeline span (Count/Intro/Inst)
        int startBar = 0;
        int endBar = 0;
        bool isCount = false;
        bool isPreSong = false;

        // Pre-laid-out visual geometry inside the continuous scroll document
        std::vector<VisualLine> visualLines;
        float startBoundaryY = 0.0f; // Focal Y at t = 0 (aligned to lyricsTopY so title sits above centre)
        float contentTopY = 0.0f;    // Top of this block's header pill (or marker card)
        float lyricsTopY = 0.0f;     // Top of this block's first lyric/chord line
        float contentBottomY = 0.0f; // Bottom of this block's last line
        float endBoundaryY = 0.0f;   // Focal Y at t = 1 (equals next block's startBoundaryY for seamless scroll)
    };

    static constexpr int kHeaderHeight = 36;
    static constexpr float kSectionGap = 18.0f;

    void recomputeTransposition();
    void rebuildTimelineBlocks();
    void layoutBlocks();
    void updateSectionButtons();
    void updateAutoScrollButtonStyle();
    void stepManualSection(int delta);
    void applyPlaybackFocalTarget(bool snapImmediately);
    void anchorClickLoopToFocalY(float focalY);
    void clearClickLoopAnchor();
    double focalYToVirtualBar(float focalY) const;
    double computeCurrentClickElapsedSeconds(double bars) const;
    void updateActiveBlockFromFocalY();
    float computeMaxFocalY() const;
    float computeMinFocalY() const;

    ChordProDocument document_;
    std::vector<ChordProSection> sections_;
    std::string chordFlow_;
    std::vector<SectionSpan> timelineSpans_;
    bool hasStructuredTimeline_ = false;
    std::vector<TimelineBlock> blocks_;
    float totalContentHeight_ = 0.0f;

    std::string baseKey_;
    std::string targetKey_;
    int transposeSemitones_ = 0;
    bool preferFlats_ = false;

    LiveChordDisplayMode displayMode_ = LiveChordDisplayMode::Both;

    // Continuous playback tracking state
    double lastTotalBarsElapsed_ = 0.0;
    bool lastIsPlaying_ = false;
    int lastSelectedStartSection_ = -1;
    bool lastInSectionStartCountIn_ = false;
    int lastQueuedSection_ = -1;

    int activeBlockIndex_ = -1;
    bool isUpcomingPreview_ = false;
    bool autoScrollEnabled_ = true;
    bool clickLoopMode_ = false;
    bool hasClickLoopAnchor_ = false;
    double clickLoopBarOffset_ = 0.0;
    double clickLoopSecOffset_ = 0.0;
    float clickLoopAnchorFocalY_ = 0.0f;
    int clickScrollDurationSeconds_ = 240;
    int playbackTempoBpm_ = 120;
    int playbackBeatsPerBar_ = 4;
    bool playbackCompoundMeter_ = false;
    float currentFocalY_ = 0.0f;
    float targetFocalY_ = 0.0f;

    juce::ComboBox displayModeBox_;
    juce::TextButton autoScrollBtn_{"Auto"};
    juce::TextButton prevSectionBtn_{"<"};
    juce::TextButton nextSectionBtn_{">"};

    bool updatingControls_ = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(LiveChordPanelComponent)
};

} // namespace tracks
