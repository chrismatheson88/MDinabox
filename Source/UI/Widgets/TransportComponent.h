#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include "AmbientPadPanelComponent.h"
#include "BeatPlayheadComponent.h"
#include "ConsoleFaderSlider.h"
#include "LiveChordPanelComponent.h"
#include "OutputMeterComponent.h"
#include "../../Audio/AudioEngine.h"
#include "../../Audio/TapTempoUtils.h"
#include "../../Common/MacSleepAssertion.h"
#include "../../Models/MidiBinding.h"
#include "../../Models/SongTrack.h"
#include <array>
#include <optional>
#include <vector>
#include <memory>

namespace tracks {

class TransportComponent : public juce::Component, private juce::Timer {
public:
    enum class LayoutMode {
        DockedBar,
        ExpandedPanel
    };

    enum class RightDrawerTab {
        None = 0,
        Lyrics = 1,
        Pads = 2,
        Meters = 3
    };

    explicit TransportComponent(AudioEngine& audioEngine);
    ~TransportComponent() override;

    void setLayoutMode(LayoutMode mode);
    LayoutMode getLayoutMode() const { return layoutMode_; }

    void setSongInfo(const std::string& title,
                     const std::string& artist,
                     int tempo,
                     const std::string& key,
                     const std::string& timeSignature);
    void syncTracksAvailability(std::optional<int64_t> songId,
                                const std::vector<SongTrack>& tracks,
                                bool hasLoadedTracks,
                                const std::vector<SongSection>& sections = {});
    void syncChordSheet(std::optional<int64_t> songId,
                        const std::string& chordSheetPath,
                        const std::string& chordFlow = "");
    void syncChordSheetOptions(const std::vector<SongChordSheet>& chordSheets,
                               std::optional<int64_t> activeChordSheetId);
    void syncSetNotes(const std::string& setNote,
                      const std::string& libraryNote,
                      bool hasActiveSong);
    std::string getCurrentSetNote() const { return currentSetNote_; }
    bool isMdNotePillVisible() const;
    juce::Rectangle<int> getMdNotePillBounds() const;
    bool isChordSheetPickerVisible() const { return chordSheetBox_.isVisible(); }
    bool isChordSheetPickerEnabled() const { return chordSheetBox_.isEnabled(); }
    bool isEditArrangementButtonVisible() const { return editArrangementButton_.isVisible(); }
    bool isEditArrangementButtonEnabled() const { return editArrangementButton_.isEnabled(); }
    int getChordSheetOptionCount() const { return static_cast<int>(currentChordSheets_.size()); }
    void selectChordSheetOptionByIndex(int index);
    void setLiveChordDisplayMode(LiveChordDisplayMode mode);
    LiveChordDisplayMode getLiveChordDisplayMode() const { return liveChordPanel_.getDisplayMode(); }
    void setClickScrollDurationSeconds(int seconds);
    void setActiveRightDrawer(RightDrawerTab tab, bool notify = false);
    RightDrawerTab getActiveRightDrawer() const { return activeRightDrawer_; }
    void setLyricsPanelExpanded(bool expanded, bool notify = false);
    bool isLyricsPanelExpanded() const { return activeRightDrawer_ == RightDrawerTab::Lyrics; }
    bool isPadsPanelExpanded() const { return activeRightDrawer_ == RightDrawerTab::Pads; }
    bool isMetersPanelExpanded() const { return activeRightDrawer_ == RightDrawerTab::Meters; }
    juce::Rectangle<int> getOutputMeterBounds() const { return outputMeter_.getBounds(); }
    void toggleAmbientPad();
    void setPadAutoStart(bool autoStart, bool notify = true);
    bool isPadAutoStart() const { return audioEngine_.isAmbientPadAutoStart(); }
    juce::Rectangle<int> getPadAutoStartButtonBounds() const { return padAutoStartButton_.getBounds(); }

    // Tour spotlight bounds (in TransportComponent local coordinates)
    juce::Rectangle<int> getLiveSongSettingsBounds() const;
    juce::Rectangle<int> getTransportDeckBounds() const { return transportDeckBounds_; }
    juce::Rectangle<int> getNowNextAndWaveformBounds() const {
        return nowNextBannerBounds_.getUnion(beatPlayhead_.getBounds());
    }
    juce::Rectangle<int> getFadersAndMetersBounds() const { return fadersAndMetersBounds_; }
    juce::Rectangle<int> getLyricsPulloutBounds() const;
    const LiveChordPanelComponent& getLiveChordPanel() const { return liveChordPanel_; }
    LiveChordPanelComponent& getLiveChordPanel() { return liveChordPanel_; }
    const AmbientPadPanelComponent& getAmbientPadPanel() const { return ambientPadPanel_; }
    AmbientPadPanelComponent& getAmbientPadPanel() { return ambientPadPanel_; }
    const std::vector<SectionSpan>& getCurrentSectionSpans() const { return currentSectionSpans_; }
    int getCurrentTempo() const { return currentTempo_; }
    const std::string& getCurrentKey() const { return currentKey_; }
    const std::string& getCurrentTimeSignature() const { return currentTimeSig_; }
    bool isTimeSignatureReadOnly() const { return !timeSigBox_.isEnabled(); }
    std::string getTimeSignatureTooltip() { return timeSigBox_.getTooltip().toStdString(); }
    bool isEighthsFaderVisible() const { return eighthClickSlider_.isVisible(); }
    bool isSixteenthsFaderVisible() const { return sixteenthClickSlider_.isVisible(); }
    juce::Rectangle<int> getMasterStripBounds() const { return faderStripBounds_.size() >= 1 ? faderStripBounds_[0] : juce::Rectangle<int>{}; }
    juce::Rectangle<int> getClickStripBounds() const { return faderStripBounds_.size() >= 2 ? faderStripBounds_[1] : juce::Rectangle<int>{}; }
    juce::Rectangle<int> getMasterSliderBounds() const { return masterSlider_.getBounds(); }
    juce::Rectangle<int> getClickSliderBounds() const { return clickSlider_.getBounds(); }
    juce::Rectangle<int> getGuideSliderBounds() const { return guideSlider_.getBounds(); }
    juce::Rectangle<int> getEighthClickSliderBounds() const { return eighthClickSlider_.getBounds(); }
    juce::Rectangle<int> getSixteenthClickSliderBounds() const { return sixteenthClickSlider_.getBounds(); }
    bool isEighthsToggleOn() const { return eighthsToggle_.getToggleState(); }
    bool isSixteenthsToggleOn() const { return sixteenthsToggle_.getToggleState(); }
    const NowNextBannerInfo& getNowNextBanner() const { return nowNextBanner_; }
    void syncArrangements(const std::vector<SongArrangement>& arrangements,
                          std::optional<int64_t> activeArrangementId,
                          PlaybackMode playbackMode,
                          int clickOnlyTempo,
                          const std::string& clickOnlyKey,
                          const std::string& clickOnlyTimeSig,
                          bool clickOnlyEighths,
                          bool clickOnlySixteenths,
                          float clickOnlyEighthsGain,
                          float clickOnlySixteenthsGain,
                          bool clickOnlyAccent = true);
    void syncClickSubdivisions(std::optional<int64_t> songId,
                               bool enableEighths,
                               bool enableSixteenths,
                               float eighthsGain,
                               float sixteenthsGain,
                               bool enableAccent = true);
    void syncClickAndGuideChannels(int clickChannel, int guideChannel);
    void applyResolvedChannelRoutings(int numChannels,
                                      int clickChannel,
                                      int guideChannel,
                                      const std::vector<std::pair<int, bool>>& trackRoutings);
    void setClickChannelSelection(int channelZeroIdx, bool notify = true);
    void setGuideChannelSelection(int channelZeroIdx, bool notify = true);
    void setTrackChannelSelection(int trackIndex, int channelZeroIdx, bool stereoOutput, bool notify = true);
    int getSelectedClickChannel() const;
    int getSelectedGuideChannel() const;
    std::pair<int, bool> getSelectedTrackChannel(int trackIndex) const;
    int getTrackStripCount() const { return static_cast<int>(trackStrips_.size()); }

    void setPlayingState(bool isPlaying, bool isPaused);
    void setSongNavigationState(bool canGoPrev, bool canGoNext);
    void setTransitionConfig(SongTransitionMode mode, int crossfadeBars);
    void setCurrentSetName(const std::string& setName);
    void setSaveToLibraryState(bool enabled, const std::string& tooltip = "");
    void setResetToDefaultsState(bool enabled, const std::string& tooltip = "");
    void setShortcutHints(const std::array<std::string, static_cast<size_t>(ControlAction::Count)>& hints);

    void toggleClickMute();
    void toggleClickSolo();
    void toggleGuideMute();
    void toggleGuideSolo();
    void toggleTrackMute(int trackIndex);
    void toggleTrackSolo(int trackIndex);
    void clearAllSolos();
    bool hasActiveSolo() const { return anySoloActive_; }
    void triggerTapTempo() { handleTapTempo(); }
    void nudgeTempo(int delta);
    void nudgeKey(int deltaSemitones);
    void toggleJustClickMode();
    void applyLiveRevertToClickLoop(int lockedBpm, const std::string& lockedTimeSig);
    bool isClickLoopMode() const { return isEffectiveClickOnlyMode(); }
    void setScrubGranularity(BeatPlayheadComponent::ScrubGranularity mode) { beatPlayhead_.setScrubGranularity(mode, true); }
    BeatPlayheadComponent::ScrubGranularity getScrubGranularity() const { return beatPlayhead_.getScrubGranularity(); }
    bool isBarScrubMode() const { return beatPlayhead_.getScrubGranularity() == BeatPlayheadComponent::ScrubGranularity::Bar; }
    PlaybackMode getPlaybackMode() const { return selectedPlaybackMode_; }
    bool isPlaybackModeItemEnabled(PlaybackMode mode) const;
    void toggleEighthsClick();
    void toggleSixteenthsClick();
    void cycleTransitionMode();
    void setMasterVolumeNormalized(float norm01);
    void setClickVolumeNormalized(float norm01);
    void setGuideVolumeNormalized(float norm01);
    void setTrackVolumeNormalized(int trackIndex, float norm01);
    float getMasterVolumeNormalized() const;
    float getClickVolumeNormalized() const;
    float getGuideVolumeNormalized() const;
    bool isClickMuted() const { return clickMuted_; }
    bool isClickSoloed() const { return clickSoloed_; }
    bool isGuideMuted() const { return guideMuted_; }
    bool isGuideSoloed() const { return guideSoloed_; }
    bool isTrackMuted(int trackIndex) const;
    bool isTrackSoloed(int trackIndex) const;

    // Callbacks
    std::function<void()> onPlayClicked;
    std::function<void()> onPauseClicked;
    std::function<void()> onStopClicked;
    std::function<void()> onPreviousSongClicked;
    std::function<void()> onNextSongClicked;
    std::function<void()> onSaveChangesToLibraryClicked;
    std::function<void()> onResetToDefaultsClicked;
    std::function<void(SongTransitionMode, int)> onTransitionChanged;
    std::function<void(float)> onMasterGainChanged;
    std::function<void(float)> onClickGainChanged;
    std::function<void(float)> onGuideGainChanged;
    std::function<void(int)> onClickChannelChanged;
    std::function<void(int)> onGuideChannelChanged;
    std::function<void(int64_t, float, int, bool)> onTrackMixChanged;
    std::function<void(int64_t, float)> onTrackGainChanged;
    std::function<void(int64_t, const SongTrack&, int, bool)> onTrackChannelChanged;
    std::function<void(int64_t, bool)> onTrackMutedChanged;
    std::function<void(int64_t, std::optional<int64_t>, bool, bool, float, float, bool)> onSongClickSubdivisionsChanged;
    std::function<void(std::optional<int64_t>, int, const std::string&, const std::string&)> onSongParamsChanged;
    std::function<void(std::optional<int64_t>)> onArrangementChanged;
    std::function<void(std::optional<int64_t>, std::optional<int64_t>)> onEditArrangementClicked;
    std::function<void(PlaybackMode)> onPlaybackModeChanged;
    std::function<void(std::optional<int64_t>)> onChordSheetChanged;
    std::function<void(const std::string&)> onSetNoteChanged;
    std::function<void(LiveChordDisplayMode)> onLiveChordDisplayModeChanged;
    std::function<void(bool)> onLyricsPanelExpandedChanged;
    std::function<void(RightDrawerTab)> onRightDrawerChanged;
    std::function<void()> onAmbientPadSettingsChanged;

    void resized() override;
    void paint(juce::Graphics& g) override;

private:
    AudioEngine& audioEngine_;

    class TransportIconButton;
    class CrossfadeBarsStepper;
    std::unique_ptr<TransportIconButton> backToStartButton_;
    std::unique_ptr<TransportIconButton> prevSongButton_;
    std::unique_ptr<TransportIconButton> skipBackButton_;
    std::unique_ptr<TransportIconButton> playPauseButton_;
    std::unique_ptr<TransportIconButton> stopButton_;
    std::unique_ptr<TransportIconButton> fadeOutButton_;
    std::unique_ptr<TransportIconButton> repeatSectionButton_;
    std::unique_ptr<TransportIconButton> goToClickButton_;
    std::unique_ptr<TransportIconButton> skipForwardButton_;
    std::unique_ptr<TransportIconButton> nextSongButton_;
    juce::ComboBox transitionBox_;
    std::unique_ptr<CrossfadeBarsStepper> crossfadeBarsStepper_;
    int currentCrossfadeBars_ = 1;

    juce::Label dockedHeaderLabel_{{}, "CURRENT LIVE SET"};
    juce::Label songTitleLabel_;
    juce::Label songArtistLabel_;
    class MdNotePillButton;
    std::unique_ptr<MdNotePillButton> mdNotePill_;
    std::string currentSetNote_;
    std::string currentLibraryNote_;
    bool hasActiveSongForNote_ = false;
    void openSetNotePopover();
    juce::TextButton resetToDefaultsButton_{"Reset"};
    juce::TextButton saveToLibraryButton_{"Save to Library"};

    juce::TextButton tempoDownButton_{"-"};
    juce::TextEditor tempoEditor_;
    juce::TextButton tempoUpButton_{"+"};
    juce::Label bpmSuffixLabel_{{}, "BPM"};
    juce::TextButton tapTempoButton_{"Tap"};
    TapTempoTracker tapTempoTracker_;
    int tapFlashTicks_ = 0;
    juce::Label keyPrefixLabel_{{}, "Key:"};
    juce::ComboBox keyBox_;
    juce::ComboBox timeSigBox_;
    class TimeSigLockOverlay;
    std::unique_ptr<TimeSigLockOverlay> timeSigLockOverlay_;
    juce::ComboBox arrangementBox_;
    juce::TextButton editArrangementButton_{"Edit"};
    juce::ComboBox playbackModeBox_;
    juce::ComboBox chordSheetBox_;
    juce::TextButton padAutoStartButton_{"Manual"};
    PlaybackMode selectedPlaybackMode_ = PlaybackMode::ClickLoop;
    juce::ToggleButton accentToggle_{"Accent"};
    juce::ToggleButton eighthsToggle_{"8ths"};
    juce::ToggleButton sixteenthsToggle_{"16ths"};
    bool baseEighthsEnabled_ = false;
    bool baseSixteenthsEnabled_ = false;
    int currentTempo_ = 120;
    std::string currentKey_ = "C";
    std::string currentTimeSig_ = "4/4";
    std::vector<SongArrangement> currentArrangements_;
    std::optional<int64_t> activeArrangementId_;
    std::vector<SongChordSheet> currentChordSheets_;
    std::optional<int64_t> activeChordSheetId_;
    int arrangementTargetTempo_ = 0;
    std::string arrangementTargetKey_;
    int clickOnlyTempo_ = 120;
    std::string clickOnlyKey_ = "C";
    std::string clickOnlyTimeSig_ = "4/4";
    bool clickOnlyAccent_ = true;
    bool clickOnlyEighths_ = false;
    bool clickOnlySixteenths_ = false;
    float clickOnlyEighthsGain_ = 1.0f;
    float clickOnlySixteenthsGain_ = 1.0f;

    ConsoleFaderSlider masterSlider_;
    juce::Label masterLabel_{{}, "Master"};

    ConsoleFaderSlider clickSlider_;
    juce::Label clickLabel_{{}, "Click"};
    juce::Label quarterClickSubLabel_{{}, "Quart"};
    juce::TextButton clickMuteButton_{"M"};
    juce::TextButton clickSoloButton_{"S"};
    bool clickMuted_ = false;
    bool clickSoloed_ = false;
    juce::ComboBox clickChannelBox_;

    ConsoleFaderSlider eighthClickSlider_;
    juce::Label eighthClickLabel_{{}, "8th"};

    ConsoleFaderSlider sixteenthClickSlider_;
    juce::Label sixteenthClickLabel_{{}, "16th"};

    ConsoleFaderSlider guideSlider_;
    juce::Label guideLabel_{{}, "Guide"};
    juce::TextButton guideMuteButton_{"M"};
    juce::TextButton guideSoloButton_{"S"};
    bool guideMuted_ = false;
    bool guideSoloed_ = false;
    juce::ComboBox guideChannelBox_;

    class TrackStripComponent;
    juce::Viewport trackStripsViewport_;
    std::unique_ptr<juce::Component> trackStripsContainer_;
    std::vector<std::unique_ptr<TrackStripComponent>> trackStrips_;
    std::vector<SongTrack> currentTracks_;
    std::vector<bool> trackSoloed_;
    bool anySoloActive_ = false;
    juce::TextButton clearSoloBannerButton_{"SOLO ACTIVE - Click to Clear"};
    std::array<std::string, static_cast<size_t>(ControlAction::Count)> shortcutHints_{};
    std::vector<SongSection> currentSections_;
    std::vector<SectionSpan> currentSectionSpans_;
    bool lastSectionLeadingCount_ = false;
    bool lastSectionClickLoopMode_ = false;

    BeatPlayheadComponent beatPlayhead_;
    OutputMeterComponent outputMeter_;
    LiveChordPanelComponent liveChordPanel_;
    AmbientPadPanelComponent ambientPadPanel_;
    class SideDrawerTabButton;
    std::unique_ptr<SideDrawerTabButton> lyricsToggleTab_;
    std::unique_ptr<SideDrawerTabButton> padsToggleTab_;
    std::unique_ptr<SideDrawerTabButton> metersToggleTab_;
    RightDrawerTab activeRightDrawer_ = RightDrawerTab::Lyrics;

    LayoutMode layoutMode_ = LayoutMode::DockedBar;
    struct SettingGroupBox {
        juce::String title;
        juce::Rectangle<int> bounds;
    };
    std::vector<SettingGroupBox> settingGroupBoxes_;
    juce::Rectangle<int> transportDeckBounds_;
    int transportDeckDividerY_ = -1;
    juce::Rectangle<int> transportTrayBounds_;
    juce::Rectangle<int> nowNextBannerBounds_;
    NowNextBannerInfo nowNextBanner_;
    juce::Rectangle<int> fadersAndMetersBounds_;
    std::vector<juce::Rectangle<int>> faderStripBounds_;
    MacSleepAssertion sleepAssertion_;
    uint64_t lastWaveformVersion_ = 0;
    std::optional<int64_t> lastSongId_;
    std::vector<std::string> lastTrackPaths_;
    bool lastHadTracks_ = false;
    int lastDeviceChannelCount_ = 0;
    int currentTimerHz_ = 0;
    bool lastPlayingState_ = false;
    bool lastPausedState_ = false;

    void refreshAvailableChannels(int numChannels);
    void syncPlaybackModeBoxOptions(bool hasArrangement, bool arrangementHasTracks);
    bool isEffectiveClickOnlyMode() const;
    bool isUsingTracks() const;
    bool activeArrangementHasMeterChanges() const;
    void rebuildTrackStrips();
    void updateTrackStripsEnabled();
    void applyMixerMuteAndSoloStates();
    void notifyClickSubdivisionsChanged();
    void notifySongParamsChanged();
    void applyActiveModeSettings();
    void populateKeyBoxOptions(bool filterByTrackKey, const std::string& trackSourceKey);
    void updateSongParamEditorsEnabled();
    void applyCurrentKeyPitchShift();
    int getActiveOriginalTrackTempo() const;
    std::pair<int, int> getCurrentAllowedTempoRange() const;
    void updateTempoControlsUi();
    void handleTapTempo();
    void commitTempoEditor(bool clampAndFormat);
    void paintNowNextBanner(juce::Graphics& g, juce::Rectangle<int> bounds) const;
    juce::String withShortcutHint(const juce::String& baseTip, ControlAction action) const;
    void refreshStaticTransportTooltips();
    void updatePadAutoStartButtonUi();
    bool anySectionUsesEighths() const;
    bool anySectionUsesSixteenths() const;
    bool shouldShowEighthsFader() const;
    bool shouldShowSixteenthsFader() const;
    void updateSubdivisionFaderVisibility();
    void updateLiveChordPanelSection();
    void refreshNowNextBanner();
    void layoutTrackStrips(int viewportWidth, int viewportHeight, int stripGap, int targetStripW, int extraPxCount);
    void timerCallback() override;
};

} // namespace tracks
