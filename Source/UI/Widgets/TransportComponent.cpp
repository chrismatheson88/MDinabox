#include "TransportSubWidgets.h"
#include "../../Services/ChordProService.h"

namespace tracks {

namespace {

class SetNotePopoverContent : public juce::Component, private juce::Timer {
public:
    SetNotePopoverContent(const std::string& initialSetNote,
                          const std::string& libraryNote,
                          std::function<void(const std::string&)> onCommit)
        : libraryNote_(libraryNote),
          lastCommitted_(initialSetNote),
          onCommit_(std::move(onCommit)) {
        setSize(410, 226);

        titleLabel_.setText("SET NOTE", juce::dontSendNotification);
        titleLabel_.setFont(juce::FontOptions(12.0f, juce::Font::bold));
        titleLabel_.setColour(juce::Label::textColourId, AppTheme::warningAmber.brighter(0.2f));
        titleLabel_.setBorderSize(juce::BorderSize<int>(0));
        addAndMakeVisible(titleLabel_);

        hintLabel_.setText("Set-specific (Song Library note stays untouched)", juce::dontSendNotification);
        hintLabel_.setFont(juce::FontOptions(10.5f, juce::Font::plain));
        hintLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
        hintLabel_.setJustificationType(juce::Justification::centredRight);
        hintLabel_.setBorderSize(juce::BorderSize<int>(0));
        addAndMakeVisible(hintLabel_);

        editor_.setMultiLine(true, true);
        editor_.setReturnKeyStartsNewLine(true);
        editor_.setScrollbarsShown(true);
        editor_.setFont(juce::FontOptions(13.5f, juce::Font::plain));
        editor_.setColour(juce::TextEditor::backgroundColourId, AppTheme::bgInput);
        editor_.setColour(juce::TextEditor::textColourId, AppTheme::textLight);
        editor_.setColour(juce::TextEditor::outlineColourId, AppTheme::borderCol);
        editor_.setColour(juce::TextEditor::focusedOutlineColourId, AppTheme::warningAmber);
        editor_.setTextToShowWhenEmpty("Add performance notes for this set (e.g. Acoustic starts solo, big build into Bridge 2)...",
                                       AppTheme::textMuted.withAlpha(0.75f));
        editor_.setText(juce::String::fromUTF8(initialSetNote.c_str()), false);
        editor_.onTextChange = [this]() {
            dirty_ = true;
            updateButtonStates();
            startTimer(180);
        };
        addAndMakeVisible(editor_);

        clearBtn_.setButtonText("Clear");
        clearBtn_.setTooltip("Remove note from this set only");
        clearBtn_.onClick = [this]() {
            editor_.setText("", false);
            dirty_ = true;
            flushCommit();
            updateButtonStates();
        };
        addAndMakeVisible(clearBtn_);

        resetToSongBtn_.setButtonText("Reset to Song Note");
        resetToSongBtn_.setTooltip("Restore this song's default note from Song Library");
        resetToSongBtn_.onClick = [this]() {
            editor_.setText(juce::String::fromUTF8(libraryNote_.c_str()), false);
            dirty_ = true;
            flushCommit();
            updateButtonStates();
        };
        addAndMakeVisible(resetToSongBtn_);

        doneBtn_.setButtonText("Done");
        doneBtn_.setColour(juce::TextButton::buttonColourId, AppTheme::primaryBlue);
        doneBtn_.onClick = [this]() {
            flushCommit();
            if (auto* box = findParentComponentOfClass<juce::CallOutBox>()) {
                box->dismiss();
            }
        };
        addAndMakeVisible(doneBtn_);

        updateButtonStates();
        juce::MessageManager::callAsync([safe = juce::Component::SafePointer<SetNotePopoverContent>(this)]() {
            if (safe != nullptr) {
                safe->editor_.grabKeyboardFocus();
                safe->editor_.moveCaretToEnd();
            }
        });
    }

    ~SetNotePopoverContent() override {
        stopTimer();
        flushCommit();
    }

    void paint(juce::Graphics& g) override {
        g.fillAll(AppTheme::bgDark);
    }

    void resized() override {
        auto r = getLocalBounds().reduced(12, 10);
        auto header = r.removeFromTop(20);
        titleLabel_.setBounds(header.removeFromLeft(84));
        hintLabel_.setBounds(header);

        r.removeFromTop(6);
        auto footer = r.removeFromBottom(28);
        clearBtn_.setBounds(footer.removeFromLeft(66));
        footer.removeFromLeft(6);
        resetToSongBtn_.setBounds(footer.removeFromLeft(138));
        doneBtn_.setBounds(footer.removeFromRight(68));

        r.removeFromBottom(8);
        editor_.setBounds(r);
    }

private:
    void timerCallback() override {
        stopTimer();
        flushCommit();
    }

    void flushCommit() {
        if (!dirty_) return;
        dirty_ = false;
        const std::string text = editor_.getText().toStdString();
        if (text != lastCommitted_) {
            lastCommitted_ = text;
            if (onCommit_) {
                onCommit_(text);
            }
        }
    }

    void updateButtonStates() {
        const std::string cur = editor_.getText().toStdString();
        clearBtn_.setEnabled(!cur.empty());
        resetToSongBtn_.setEnabled(cur != libraryNote_);
    }

    std::string libraryNote_;
    std::string lastCommitted_;
    std::function<void(const std::string&)> onCommit_;
    bool dirty_ = false;

    juce::Label titleLabel_;
    juce::Label hintLabel_;
    juce::TextEditor editor_;
    juce::TextButton clearBtn_;
    juce::TextButton resetToSongBtn_;
    juce::TextButton doneBtn_;
};

} // namespace


TransportComponent::TransportComponent(AudioEngine& audioEngine)
    : audioEngine_(audioEngine),
      ambientPadPanel_(audioEngine),
      sleepAssertion_(audioEngine.isAudioDeviceOpen()) {
    setOpaque(true);

    // Back to Start button (shown only in "Just click" arrangement, to the left of Previous Song)
    backToStartButton_ = std::make_unique<TransportIconButton>("Back to Start", TransportIconButton::IconType::BackToStart, AppTheme::bgPanel);
    backToStartButton_->setEnabled(false);
    backToStartButton_->onClick = [this]() {
        audioEngine_.toggleClickRestart();
    };
    addChildComponent(backToStartButton_.get());

    // Previous song button
    prevSongButton_ = std::make_unique<TransportIconButton>("Previous Song", TransportIconButton::IconType::Previous, AppTheme::bgPanel);
    prevSongButton_->setEnabled(false);
    prevSongButton_->onClick = [this]() {
        if (onPreviousSongClicked) onPreviousSongClicked();
    };
    addChildComponent(prevSongButton_.get());

    // Skip back section/bar button (queues previous section in Section mode, or jumps back 1 bar in Bar mode)
    skipBackButton_ = std::make_unique<TransportIconButton>("Skip Back Section", TransportIconButton::IconType::SkipBack, AppTheme::bgPanel);
    skipBackButton_->setEnabled(false);
    skipBackButton_->onClick = [this]() {
        if (isBarScrubMode()) {
            audioEngine_.stepBar(-1);
        } else {
            audioEngine_.skipSection(-1);
        }
    };
    addAndMakeVisible(skipBackButton_.get());

    // Play/Pause button
    playPauseButton_ = std::make_unique<TransportIconButton>("Play", TransportIconButton::IconType::Play, AppTheme::primaryBlue);
    playPauseButton_->onClick = [this]() {
        if (!audioEngine_.isPlaying()) {
            if (onPlayClicked) onPlayClicked();
        } else if (audioEngine_.isPaused()) {
            if (onPlayClicked) onPlayClicked(); // Resume
        } else {
            if (onPauseClicked) onPauseClicked();
        }
    };
    addAndMakeVisible(playPauseButton_.get());

    // Stop button
    stopButton_ = std::make_unique<TransportIconButton>("Stop", TransportIconButton::IconType::Stop, AppTheme::bgPanel);
    stopButton_->onClick = [this]() {
        if (onStopClicked) onStopClicked();
    };
    addAndMakeVisible(stopButton_.get());

    // Fade-Out Stop button (smooth 4-second raised-cosine fade-out; click again for immediate stop)
    fadeOutButton_ = std::make_unique<TransportIconButton>("Fade Out & Stop (4s)", TransportIconButton::IconType::FadeOut, AppTheme::bgPanel);
    fadeOutButton_->setPillLabel("Fade Out");
    fadeOutButton_->setEnabled(false);
    fadeOutButton_->onClick = [this]() {
        audioEngine_.fadeOutAndStop(4.0);
    };
    addAndMakeVisible(fadeOutButton_.get());

    // Repeat current section button (with tracks) / Click Loop toggle (without tracks)
    repeatSectionButton_ = std::make_unique<TransportIconButton>("Repeat / Loop", TransportIconButton::IconType::Repeat, AppTheme::bgPanel);
    repeatSectionButton_->setPillLabel("Loop");
    repeatSectionButton_->setEnabled(false);
    repeatSectionButton_->onClick = [this]() {
        if (audioEngine_.isStructuredTimelineMode()) {
            audioEngine_.toggleRepeatCurrentSection();
        } else {
            audioEngine_.toggleClickLoop();
        }
    };
    addAndMakeVisible(repeatSectionButton_.get());

    // Go to Click button (fades backing tracks out, announces "Reverting to click loop", switches to Click Loop at barline with no count-in)
    goToClickButton_ = std::make_unique<TransportIconButton>("Go to Click", TransportIconButton::IconType::GoToClick, AppTheme::bgPanel);
    goToClickButton_->setPillLabel("Go to Click");
    goToClickButton_->setEnabled(false);
    goToClickButton_->onClick = [this]() {
        audioEngine_.toggleGoToClick();
    };
    addAndMakeVisible(goToClickButton_.get());

    // Skip forward section/bar button (queues next section in Section mode, or jumps forward 1 bar in Bar mode)
    skipForwardButton_ = std::make_unique<TransportIconButton>("Skip Forward Section", TransportIconButton::IconType::SkipForward, AppTheme::bgPanel);
    skipForwardButton_->setEnabled(false);
    skipForwardButton_->onClick = [this]() {
        if (isBarScrubMode()) {
            audioEngine_.stepBar(1);
        } else {
            audioEngine_.skipSection(1);
        }
    };
    addAndMakeVisible(skipForwardButton_.get());

    // Next song button
    nextSongButton_ = std::make_unique<TransportIconButton>("Next Song", TransportIconButton::IconType::Next, AppTheme::bgPanel);
    nextSongButton_->setEnabled(false);
    nextSongButton_->onClick = [this]() {
        if (onNextSongClicked) onNextSongClicked();
    };
    addChildComponent(nextSongButton_.get());

    // Song end transition dropdown (shown in Tier 2 of right Transport Deck in ExpandedPanel)
    transitionBox_.addItem("Stay in current song", 1);
    transitionBox_.addItem("Cue next song", 2);
    transitionBox_.addItem("Autoplay next song", 3);
    transitionBox_.addItem("Crossfade", 4);
    transitionBox_.setSelectedId(2, juce::dontSendNotification);
    transitionBox_.getProperties().set("lightBluePill", true);
    transitionBox_.getProperties().set("pillTag", "AT END");
    transitionBox_.setColour(juce::ComboBox::textColourId, juce::Colour(0xff38bdf8).brighter(0.28f));
    transitionBox_.setTooltip("Song end transition");
    transitionBox_.onChange = [this]() {
        int id = transitionBox_.getSelectedId();
        if (id >= 1 && id <= 4) {
            auto mode = clampTransitionMode(id - 1);
            resized();
            repaint();
            if (onTransitionChanged) {
                onTransitionChanged(mode, currentCrossfadeBars_);
            }
        }
    };
    addChildComponent(transitionBox_);

    crossfadeBarsStepper_ = std::make_unique<CrossfadeBarsStepper>();
    crossfadeBarsStepper_->setValue(1);
    crossfadeBarsStepper_->setTooltip("Bars to crossfade (1-4)");
    crossfadeBarsStepper_->onValueChanged = [this](int bars) {
        currentCrossfadeBars_ = clampCrossfadeBars(bars);
        if (onTransitionChanged && transitionBox_.getSelectedId() == 4) {
            onTransitionChanged(SongTransitionMode::Crossfade, currentCrossfadeBars_);
        }
    };
    addChildComponent(crossfadeBarsStepper_.get());

    // Docked bar header label ("CURRENT LIVE SET")
    dockedHeaderLabel_.setFont(juce::Font(juce::FontOptions(10.5f, juce::Font::bold)));
    dockedHeaderLabel_.setColour(juce::Label::textColourId, AppTheme::tabLiveAccent.brighter(0.32f));
    dockedHeaderLabel_.setJustificationType(juce::Justification::centredLeft);
    dockedHeaderLabel_.setBorderSize(juce::BorderSize<int>(0));
    addChildComponent(dockedHeaderLabel_);

    // Song info labels
    songTitleLabel_.setFont(juce::Font(juce::FontOptions(15.0f, juce::Font::bold)));
    songTitleLabel_.setColour(juce::Label::textColourId, AppTheme::textLight);
    songTitleLabel_.setText("No Song Selected", juce::dontSendNotification);
    addAndMakeVisible(songTitleLabel_);

    songArtistLabel_.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::plain)));
    songArtistLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
    songArtistLabel_.setText("Select a song from Live set", juce::dontSendNotification);
    addAndMakeVisible(songArtistLabel_);

    resetToDefaultsButton_.setWantsKeyboardFocus(false);
    resetToDefaultsButton_.setEnabled(false);
    resetToDefaultsButton_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel);
    resetToDefaultsButton_.setColour(juce::TextButton::textColourOffId, AppTheme::textMuted);
    resetToDefaultsButton_.setTooltip("Song is already at its Library defaults");
    resetToDefaultsButton_.onClick = [this]() {
        if (onResetToDefaultsClicked) {
            onResetToDefaultsClicked();
        }
    };
    addChildComponent(resetToDefaultsButton_);

    saveToLibraryButton_.setWantsKeyboardFocus(false);
    saveToLibraryButton_.setEnabled(false);
    saveToLibraryButton_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel);
    saveToLibraryButton_.setColour(juce::TextButton::textColourOffId, AppTheme::textMuted);
    saveToLibraryButton_.setTooltip("No unsaved Live changes for this song");
    saveToLibraryButton_.onClick = [this]() {
        if (onSaveChangesToLibraryClicked) {
            onSaveChangesToLibraryClicked();
        }
    };
    addChildComponent(saveToLibraryButton_);

    // Editable BPM / Key / Time Signature controls
    tempoDownButton_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel);
    tempoDownButton_.setTooltip("Decrease tempo by 1 BPM");
    tempoDownButton_.onClick = [this]() { nudgeTempo(-1); };
    addChildComponent(tempoDownButton_);

    tempoEditor_.setFont(juce::Font(juce::FontOptions(11.5f, juce::Font::bold)));
    tempoEditor_.setJustification(juce::Justification::centred);
    tempoEditor_.setInputRestrictions(3, "0123456789");
    tempoEditor_.setText("120", false);
    tempoEditor_.onTextChange = [this]() { commitTempoEditor(false); };
    tempoEditor_.onReturnKey = [this]() {
        commitTempoEditor(true);
        unfocusAllComponents();
    };
    tempoEditor_.onFocusLost = [this]() { commitTempoEditor(true); };
    addAndMakeVisible(tempoEditor_);

    tempoUpButton_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel);
    tempoUpButton_.setTooltip("Increase tempo by 1 BPM");
    tempoUpButton_.onClick = [this]() { nudgeTempo(1); };
    addChildComponent(tempoUpButton_);

    bpmSuffixLabel_.setFont(juce::Font(juce::FontOptions(11.0f, juce::Font::bold)));
    bpmSuffixLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
    bpmSuffixLabel_.setJustificationType(juce::Justification::centredLeft);
    addAndMakeVisible(bpmSuffixLabel_);

    tapTempoButton_.setWantsKeyboardFocus(false);
    tapTempoButton_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel);
    tapTempoButton_.setColour(juce::TextButton::textColourOffId, AppTheme::textLight);
    tapTempoButton_.setTooltip("Tap repeatedly to set tempo");
    tapTempoButton_.onClick = [this]() { handleTapTempo(); };
    addChildComponent(tapTempoButton_);

    keyPrefixLabel_.setFont(juce::Font(juce::FontOptions(11.0f, juce::Font::bold)));
    keyPrefixLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
    keyPrefixLabel_.setJustificationType(juce::Justification::centredRight);
    addChildComponent(keyPrefixLabel_);

    populateKeyBoxOptions(false, "");
    keyBox_.setSelectedId(1, juce::dontSendNotification);
    keyBox_.onChange = [this]() {
        std::string newKey = keyBox_.getText().toStdString();
        if (!newKey.empty() && newKey != currentKey_) {
            currentKey_ = newKey;
            liveChordPanel_.setTargetKey(currentKey_);
            ambientPadPanel_.setSongKey(currentKey_);
            if (isUsingTracks()) {
                arrangementTargetKey_ = newKey;
                applyCurrentKeyPitchShift();
            }
            notifySongParamsChanged();
        }
    };
    addAndMakeVisible(keyBox_);

    const char* sigs[] = { "4/4", "3/4", "6/8", "12/8", "2/4", "5/4", "7/8" };
    int sid = 1;
    for (const char* s : sigs) {
        timeSigBox_.addItem(s, sid++);
    }
    timeSigBox_.setSelectedId(1, juce::dontSendNotification);
    timeSigBox_.onChange = [this]() {
        std::string newSig = timeSigBox_.getText().toStdString();
        if (!newSig.empty() && newSig != currentTimeSig_) {
            currentTimeSig_ = newSig;
            audioEngine_.setTimeSignature(currentTimeSig_);
            notifySongParamsChanged();
        }
    };
    addAndMakeVisible(timeSigBox_);

    timeSigLockOverlay_ = std::make_unique<TimeSigLockOverlay>();
    addChildComponent(timeSigLockOverlay_.get());

    audioEngine_.setUseTracks(false);
    audioEngine_.setClickLoopMode(true);
    arrangementBox_.setTextWhenNothingSelected("No arrangement");
    arrangementBox_.setTextWhenNoChoicesAvailable("No arrangement");
    arrangementBox_.setTooltip("Arrangement - selects sections (for cues & timed autoscroll), optional audio stems, tempo, key, and time signature");
    arrangementBox_.setEnabled(false);
    arrangementBox_.onChange = [this]() {
        const int idx = arrangementBox_.getSelectedId() - 1;
        if (idx >= 0 && idx < static_cast<int>(currentArrangements_.size())) {
            const auto& arr = currentArrangements_[static_cast<size_t>(idx)];
            activeArrangementId_ = arr.id;
            const bool arrHasTracks = !arr.tracks.empty();
            if (selectedPlaybackMode_ == PlaybackMode::Tracks && !arrHasTracks) {
                selectedPlaybackMode_ = PlaybackMode::JustGuide;
            }
            syncPlaybackModeBoxOptions(true, arrHasTracks);
            audioEngine_.setClickLoopMode(selectedPlaybackMode_ == PlaybackMode::ClickLoop);
            audioEngine_.setUseTracks(selectedPlaybackMode_ == PlaybackMode::Tracks && arrHasTracks);
            if (arr.id.has_value() && onArrangementChanged) {
                onArrangementChanged(arr.id);
            } else {
                applyActiveModeSettings();
                updateTrackStripsEnabled();
                resized();
                repaint();
            }
        }
    };
    addAndMakeVisible(arrangementBox_);

    editArrangementButton_.setWantsKeyboardFocus(false);
    editArrangementButton_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel);
    editArrangementButton_.setTooltip("Edit this arrangement (sections, click subdivisions, tempo & meter, beat grid, tracks)");
    editArrangementButton_.setEnabled(false);
    editArrangementButton_.onClick = [this]() {
        if (onEditArrangementClicked && lastSongId_.has_value() && !currentArrangements_.empty()) {
            onEditArrangementClicked(lastSongId_, activeArrangementId_);
        }
    };
    addChildComponent(editArrangementButton_);

    playbackModeBox_.addItem("Click Loop", 1);
    playbackModeBox_.addItem("Guide", 2);
    playbackModeBox_.addItem("Tracks", 3);
    playbackModeBox_.setWantsKeyboardFocus(false);
    playbackModeBox_.setTooltip("Playback Mode - Click Loop (continuous click only), Guide (uses arrangement cues without loading audio files), or Tracks (full backing stems & cues)");
    syncPlaybackModeBoxOptions(false, false);
    playbackModeBox_.onChange = [this]() {
        const int selId = playbackModeBox_.getSelectedId();
        PlaybackMode requested = PlaybackMode::ClickLoop;
        if (selId == 2) requested = PlaybackMode::JustGuide;
        else if (selId == 3) requested = PlaybackMode::Tracks;

        bool activeArrHasTracks = false;
        if (activeArrangementId_.has_value()) {
            for (const auto& arr : currentArrangements_) {
                if (arr.id.has_value() && *arr.id == *activeArrangementId_) {
                    activeArrHasTracks = !arr.tracks.empty();
                    break;
                }
            }
        }
        if (currentArrangements_.empty()) {
            requested = PlaybackMode::ClickLoop;
        } else if (requested == PlaybackMode::Tracks && !activeArrHasTracks) {
            requested = PlaybackMode::JustGuide;
        }
        selectedPlaybackMode_ = requested;
        syncPlaybackModeBoxOptions(!currentArrangements_.empty(), activeArrHasTracks);

        audioEngine_.setClickLoopMode(selectedPlaybackMode_ == PlaybackMode::ClickLoop);
        audioEngine_.setUseTracks(selectedPlaybackMode_ == PlaybackMode::Tracks && activeArrHasTracks);
        if (onPlaybackModeChanged) {
            onPlaybackModeChanged(selectedPlaybackMode_);
        } else {
            applyActiveModeSettings();
            updateTrackStripsEnabled();
            resized();
            repaint();
        }
    };
    addAndMakeVisible(playbackModeBox_);

    chordSheetBox_.setWantsKeyboardFocus(false);
    chordSheetBox_.setTextWhenNothingSelected("No chord sheet");
    chordSheetBox_.setTextWhenNoChoicesAvailable("No chord sheet");
    chordSheetBox_.setTooltip("Chord Sheet - choose which ChordPro chart to display and print for this song (independent of arrangement)");
    chordSheetBox_.onChange = [this]() {
        const int idx = chordSheetBox_.getSelectedId() - 1;
        if (idx >= 0 && idx < static_cast<int>(currentChordSheets_.size())) {
            const auto& sheet = currentChordSheets_[static_cast<size_t>(idx)];
            activeChordSheetId_ = sheet.id;
            if (onChordSheetChanged) {
                onChordSheetChanged(sheet.id);
            }
        }
    };
    addChildComponent(chordSheetBox_);

    padAutoStartButton_.setWantsKeyboardFocus(false);
    padAutoStartButton_.setMouseCursor(juce::MouseCursor::PointingHandCursor);
    padAutoStartButton_.onClick = [this]() {
        const bool nextAuto = !audioEngine_.isAmbientPadAutoStart();
        setPadAutoStart(nextAuto, true);
        if (nextAuto && audioEngine_.isPlaying() && !audioEngine_.isPaused()) {
            ambientPadPanel_.setPadEnabled(true, true);
        }
    };
    updatePadAutoStartButtonUi();
    addChildComponent(padAutoStartButton_);

    accentToggle_.setToggleState(true, juce::dontSendNotification);
    accentToggle_.setTooltip("Accent the downbeat at the start of each bar (uncheck for even clicks on every beat)");
    accentToggle_.onClick = [this]() {
        audioEngine_.setClickAccentEnabled(accentToggle_.getToggleState());
        notifyClickSubdivisionsChanged();
    };
    addAndMakeVisible(accentToggle_);

    eighthsToggle_.setToggleState(false, juce::dontSendNotification);
    eighthsToggle_.onClick = [this]() {
        const bool e8 = eighthsToggle_.getToggleState();
        const bool e16 = sixteenthsToggle_.getToggleState();
        const bool liveOverride = audioEngine_.isPlaying() && audioEngine_.hasSectionSubdivisionAutomation();
        audioEngine_.setClickSubdivisions(e8, e16, liveOverride);
        if (!liveOverride) {
            baseEighthsEnabled_ = e8;
            baseSixteenthsEnabled_ = e16;
            notifyClickSubdivisionsChanged();
        }
        updateSubdivisionFaderVisibility();
        resized();
        repaint();
    };
    addAndMakeVisible(eighthsToggle_);

    sixteenthsToggle_.setToggleState(false, juce::dontSendNotification);
    sixteenthsToggle_.onClick = [this]() {
        const bool e8 = eighthsToggle_.getToggleState();
        const bool e16 = sixteenthsToggle_.getToggleState();
        const bool liveOverride = audioEngine_.isPlaying() && audioEngine_.hasSectionSubdivisionAutomation();
        audioEngine_.setClickSubdivisions(e8, e16, liveOverride);
        if (!liveOverride) {
            baseEighthsEnabled_ = e8;
            baseSixteenthsEnabled_ = e16;
            notifyClickSubdivisionsChanged();
        }
        updateSubdivisionFaderVisibility();
        resized();
        repaint();
    };
    addAndMakeVisible(sixteenthsToggle_);

    // Sliders
    auto setupSlider = [this](juce::Slider& s, juce::Label& l, bool initiallyVisible = true) {
        s.setSliderStyle(juce::Slider::LinearHorizontal);
        s.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
        s.setTextValueSuffix(" dB");
        s.setScrollWheelEnabled(false);
        s.setColour(juce::Slider::textBoxTextColourId, AppTheme::textMuted);
        s.setColour(juce::Slider::textBoxBackgroundColourId, juce::Colours::transparentBlack);
        s.setColour(juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
        s.setRange(-30.0, 6.0, 0.5);
        s.setDoubleClickReturnValue(true, 0.0);
        s.setValue(0.0);
        if (initiallyVisible) addAndMakeVisible(s);
        else addChildComponent(s);

        l.setFont(juce::Font(juce::FontOptions(10.0f, juce::Font::plain)));
        l.setColour(juce::Label::textColourId, AppTheme::textMuted);
        l.setJustificationType(juce::Justification::centredLeft);
        l.setMinimumHorizontalScale(0.7f);
        if (initiallyVisible) addAndMakeVisible(l);
        else addChildComponent(l);
    };

    setupSlider(masterSlider_, masterLabel_);
    masterSlider_.onValueChange = [this]() {
        float db = static_cast<float>(masterSlider_.getValue());
        float linear = (db <= -30.0f) ? 0.0f : std::pow(10.0f, db / 20.0f);
        if (onMasterGainChanged) onMasterGainChanged(linear);
    };

    setupSlider(clickSlider_, clickLabel_);
    clickSlider_.onValueChange = [this]() {
        applyMixerMuteAndSoloStates();
    };

    quarterClickSubLabel_.setFont(juce::Font(juce::FontOptions(9.5f, juce::Font::bold)));
    quarterClickSubLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted.brighter(0.25f));
    quarterClickSubLabel_.setJustificationType(juce::Justification::centred);
    quarterClickSubLabel_.setBorderSize(juce::BorderSize<int>(0));
    addChildComponent(quarterClickSubLabel_);

    clickMuteButton_.setWantsKeyboardFocus(false);
    clickMuteButton_.onClick = [this]() { toggleClickMute(); };
    addChildComponent(clickMuteButton_);

    clickSoloButton_.setWantsKeyboardFocus(false);
    clickSoloButton_.onClick = [this]() { toggleClickSolo(); };
    addChildComponent(clickSoloButton_);

    setupSlider(eighthClickSlider_, eighthClickLabel_, false);
    eighthClickSlider_.onValueChange = [this]() {
        float linear = sliderDbToLinear(static_cast<float>(eighthClickSlider_.getValue()));
        audioEngine_.setEighthClickGain(linear);
        notifyClickSubdivisionsChanged();
    };

    setupSlider(sixteenthClickSlider_, sixteenthClickLabel_, false);
    sixteenthClickSlider_.onValueChange = [this]() {
        float linear = sliderDbToLinear(static_cast<float>(sixteenthClickSlider_.getValue()));
        audioEngine_.setSixteenthClickGain(linear);
        notifyClickSubdivisionsChanged();
    };

    setupSlider(guideSlider_, guideLabel_);
    guideSlider_.onValueChange = [this]() {
        applyMixerMuteAndSoloStates();
    };

    guideMuteButton_.setWantsKeyboardFocus(false);
    guideMuteButton_.onClick = [this]() { toggleGuideMute(); };
    addChildComponent(guideMuteButton_);

    guideSoloButton_.setWantsKeyboardFocus(false);
    guideSoloButton_.onClick = [this]() { toggleGuideSolo(); };
    addChildComponent(guideSoloButton_);

    styleMuteSoloButtons(clickMuteButton_, clickSoloButton_, false, false, false);
    styleMuteSoloButtons(guideMuteButton_, guideSoloButton_, false, false, false);

    clearSoloBannerButton_.setWantsKeyboardFocus(false);
    clearSoloBannerButton_.setColour(juce::TextButton::buttonColourId, AppTheme::warningAmber.darker(0.10f));
    clearSoloBannerButton_.setColour(juce::TextButton::textColourOffId, juce::Colour(0xff111116));
    clearSoloBannerButton_.setColour(juce::TextButton::textColourOnId, juce::Colour(0xff111116));
    clearSoloBannerButton_.setTooltip("One or more mixer channels are soloed - click to clear all solos");
    clearSoloBannerButton_.onClick = [this]() { clearAllSolos(); };
    addChildComponent(clearSoloBannerButton_);

    lastDeviceChannelCount_ = std::max(1, audioEngine_.getCurrentOutputChannels());
    populateChannelCombo(clickChannelBox_, lastDeviceChannelCount_);
    clickChannelBox_.getProperties().set("hideDropdownArrow", true);
    clickChannelBox_.setJustificationType(juce::Justification::centred);
    clickChannelBox_.setSelectedId(std::clamp(audioEngine_.getClickChannel() + 1, 1, lastDeviceChannelCount_), juce::dontSendNotification);
    clickChannelBox_.onChange = [this]() {
        clickChannelBox_.resized();
        int ch = std::max(0, clickChannelBox_.getSelectedId() - 1);
        audioEngine_.setClickChannel(ch);
        if (onClickChannelChanged) onClickChannelChanged(ch);
    };
    addChildComponent(clickChannelBox_);

    populateChannelCombo(guideChannelBox_, lastDeviceChannelCount_);
    guideChannelBox_.getProperties().set("hideDropdownArrow", true);
    guideChannelBox_.setJustificationType(juce::Justification::centred);
    guideChannelBox_.setSelectedId(std::clamp(audioEngine_.getGuideChannel() + 1, 1, lastDeviceChannelCount_), juce::dontSendNotification);
    guideChannelBox_.onChange = [this]() {
        guideChannelBox_.resized();
        int ch = std::max(0, guideChannelBox_.getSelectedId() - 1);
        audioEngine_.setGuideChannel(ch);
        if (onGuideChannelChanged) onGuideChannelChanged(ch);
    };
    addChildComponent(guideChannelBox_);

    trackStripsViewport_.setScrollBarsShown(false, true);
    trackStripsViewport_.setScrollBarThickness(8);
    trackStripsContainer_ = std::make_unique<juce::Component>();
    trackStripsViewport_.setViewedComponent(trackStripsContainer_.get(), false);
    addChildComponent(trackStripsViewport_);

    beatPlayhead_.onSectionClicked = [this](int sectionIdx) {
        audioEngine_.selectOrQueueSection(sectionIdx);
    };
    beatPlayhead_.onBarClicked = [this](int audioBarZeroIdx, bool fromDrag) {
        audioEngine_.selectOrJumpToBar(audioBarZeroIdx, !fromDrag);
    };
    beatPlayhead_.onScrubGranularityChanged = [this](BeatPlayheadComponent::ScrubGranularity) {
        timerCallback();
    };
    addAndMakeVisible(beatPlayhead_);
    addAndMakeVisible(outputMeter_);

    liveChordPanel_.onDisplayModeChanged = [this](LiveChordDisplayMode mode) {
        if (onLiveChordDisplayModeChanged) {
            onLiveChordDisplayModeChanged(mode);
        }
    };
    liveChordPanel_.onDisplayedSectionChanged = [this]() {
        if (layoutMode_ == LayoutMode::ExpandedPanel && audioEngine_.isClickLoopMode()) {
            refreshNowNextBanner();
        }
    };
    addChildComponent(liveChordPanel_);

    ambientPadPanel_.onSettingsChanged = [this]() {
        if (onAmbientPadSettingsChanged) {
            onAmbientPadSettingsChanged();
        }
    };
    ambientPadPanel_.onPadStateChanged = [this](bool enabled) {
        if (padsToggleTab_) {
            padsToggleTab_->setLiveActiveGlow(enabled);
            padsToggleTab_->setStatusDotActive(audioEngine_.isAmbientPadAudible());
        }
        if (enabled && currentTimerHz_ != 30) {
            currentTimerHz_ = 30;
            startTimerHz(30);
        }
    };
    addChildComponent(ambientPadPanel_);

    lyricsToggleTab_ = std::make_unique<SideDrawerTabButton>(
        "LYRICS",
        AppTheme::tabLiveAccent,
        AppTheme::accentGreen,
        "Expand Lyrics & Chords panel",
        "Collapse Lyrics & Chords panel");
    lyricsToggleTab_->setExpanded(activeRightDrawer_ == RightDrawerTab::Lyrics);
    lyricsToggleTab_->onClick = [this]() {
        setActiveRightDrawer(activeRightDrawer_ == RightDrawerTab::Lyrics ? RightDrawerTab::None : RightDrawerTab::Lyrics, true);
    };
    addChildComponent(lyricsToggleTab_.get());

    padsToggleTab_ = std::make_unique<SideDrawerTabButton>(
        "PADS",
        AmbientPadPanelComponent::kPadAccent,
        AmbientPadPanelComponent::kPadAccent,
        "Expand Ambient Pads panel",
        "Collapse Ambient Pads panel");
    padsToggleTab_->setExpanded(activeRightDrawer_ == RightDrawerTab::Pads);
    padsToggleTab_->onClick = [this]() {
        setActiveRightDrawer(activeRightDrawer_ == RightDrawerTab::Pads ? RightDrawerTab::None : RightDrawerTab::Pads, true);
    };
    addChildComponent(padsToggleTab_.get());

    metersToggleTab_ = std::make_unique<SideDrawerTabButton>(
        "METERS",
        AppTheme::accentGreen,
        AppTheme::accentGreen,
        "Expand Output Meters panel",
        "Collapse Output Meters panel");
    metersToggleTab_->setExpanded(activeRightDrawer_ == RightDrawerTab::Meters);
    metersToggleTab_->onClick = [this]() {
        setActiveRightDrawer(activeRightDrawer_ == RightDrawerTab::Meters ? RightDrawerTab::None : RightDrawerTab::Meters, true);
    };
    addChildComponent(metersToggleTab_.get());

    mdNotePill_ = std::make_unique<MdNotePillButton>();
    mdNotePill_->onClick = [this]() {
        openSetNotePopover();
    };
    addChildComponent(mdNotePill_.get());

    currentTimerHz_ = 10;
    startTimerHz(currentTimerHz_); // Adaptive timer: 30 Hz during playback/metering, 5 Hz when idle
}

TransportComponent::~TransportComponent() {
    stopTimer();
}

void TransportComponent::syncSetNotes(const std::string& setNote,
                                      const std::string& libraryNote,
                                      bool hasActiveSong) {
    currentSetNote_ = setNote;
    currentLibraryNote_ = libraryNote;
    hasActiveSongForNote_ = hasActiveSong;
    if (mdNotePill_) {
        mdNotePill_->setNoteText(currentSetNote_);
    }
    if (layoutMode_ == LayoutMode::ExpandedPanel) {
        resized();
    }
}

bool TransportComponent::isMdNotePillVisible() const {
    return mdNotePill_ && mdNotePill_->isVisible();
}

juce::Rectangle<int> TransportComponent::getMdNotePillBounds() const {
    return mdNotePill_ ? mdNotePill_->getBounds() : juce::Rectangle<int>{};
}

void TransportComponent::openSetNotePopover() {
    if (!hasActiveSongForNote_ || !mdNotePill_) return;
    juce::Component::SafePointer<TransportComponent> safeThis(this);
    auto content = std::make_unique<SetNotePopoverContent>(
        currentSetNote_,
        currentLibraryNote_,
        [safeThis](const std::string& updatedNote) {
            if (safeThis == nullptr) return;
            safeThis->currentSetNote_ = updatedNote;
            if (safeThis->mdNotePill_) {
                safeThis->mdNotePill_->setNoteText(updatedNote);
            }
            if (safeThis->layoutMode_ == LayoutMode::ExpandedPanel) {
                safeThis->resized();
            }
            if (safeThis->onSetNoteChanged) {
                safeThis->onSetNoteChanged(updatedNote);
            }
        });
    auto* topLevel = getTopLevelComponent();
    if (!topLevel) return;
    const auto screenRect = topLevel->getLocalArea(this, mdNotePill_->getBounds());
    juce::CallOutBox::launchAsynchronously(std::move(content), screenRect, topLevel);
}

void TransportComponent::setSongInfo(const std::string& title,
                                     const std::string& artist,
                                     int tempo,
                                     const std::string& key,
                                     const std::string& timeSignature) {
    songTitleLabel_.setText(title.empty() ? "No Song Selected" : title, juce::dontSendNotification);
    songArtistLabel_.setText(artist.empty() ? "-" : artist, juce::dontSendNotification);
    if (layoutMode_ == LayoutMode::ExpandedPanel) {
        resized();
    }

    currentTempo_ = std::clamp(tempo > 0 ? tempo : 120, 20, 300);
    currentKey_ = key.empty() ? "C" : key;
    currentTimeSig_ = timeSignature.empty() ? "4/4" : timeSignature;

    tempoEditor_.setText(juce::String(currentTempo_), false);

    auto selectOrAddComboItem = [](juce::ComboBox& box, const std::string& value) {
        juce::String target(value);
        for (int i = 0; i < box.getNumItems(); ++i) {
            if (box.getItemText(i) == target) {
                box.setSelectedItemIndex(i, juce::dontSendNotification);
                return;
            }
        }
        int newId = box.getNumItems() + 1;
        box.addItem(target, newId);
        box.setSelectedId(newId, juce::dontSendNotification);
    };

    selectOrAddComboItem(keyBox_, currentKey_);
    selectOrAddComboItem(timeSigBox_, currentTimeSig_);
    liveChordPanel_.setTargetKey(currentKey_);
    ambientPadPanel_.setSongKey(currentKey_);
}

int TransportComponent::getActiveOriginalTrackTempo() const {
    if (!currentArrangements_.empty()) {
        const SongArrangement* activeArr = nullptr;
        if (activeArrangementId_.has_value()) {
            for (const auto& arr : currentArrangements_) {
                if (arr.id.has_value() && *arr.id == *activeArrangementId_) {
                    activeArr = &arr;
                    break;
                }
            }
        }
        if (!activeArr) activeArr = &currentArrangements_.front();
        if (activeArr && activeArr->tempo > 0) {
            return std::clamp(activeArr->tempo, 20, 300);
        }
    }
    return std::clamp(clickOnlyTempo_ > 0 ? clickOnlyTempo_ : 120, 20, 300);
}

void TransportComponent::syncPlaybackModeBoxOptions(bool hasArrangement, bool arrangementHasTracks) {
    playbackModeBox_.setItemEnabled(1, true);
    playbackModeBox_.setItemEnabled(2, hasArrangement);
    playbackModeBox_.setItemEnabled(3, hasArrangement && arrangementHasTracks);
    playbackModeBox_.setEnabled(hasArrangement);

    int targetId = 1;
    if (hasArrangement) {
        if (selectedPlaybackMode_ == PlaybackMode::Tracks && arrangementHasTracks) {
            targetId = 3;
        } else if (selectedPlaybackMode_ == PlaybackMode::JustGuide ||
                   (selectedPlaybackMode_ == PlaybackMode::Tracks && !arrangementHasTracks)) {
            targetId = 2;
        }
    }
    playbackModeBox_.setSelectedId(targetId, juce::dontSendNotification);
}

bool TransportComponent::isPlaybackModeItemEnabled(PlaybackMode mode) const {
    const int itemId = (mode == PlaybackMode::Tracks) ? 3 : ((mode == PlaybackMode::JustGuide) ? 2 : 1);
    return playbackModeBox_.isItemEnabled(itemId);
}

bool TransportComponent::isEffectiveClickOnlyMode() const {
    return selectedPlaybackMode_ == PlaybackMode::ClickLoop || currentArrangements_.empty();
}

bool TransportComponent::isUsingTracks() const {
    if (selectedPlaybackMode_ != PlaybackMode::Tracks || currentArrangements_.empty()) return false;
    return !currentTracks_.empty() || audioEngine_.hasLoadedTracks();
}

std::pair<int, int> TransportComponent::getCurrentAllowedTempoRange() const {
    if (isUsingTracks()) {
        return getAllowedTrackTempoRange(getActiveOriginalTrackTempo());
    }
    return { 20, 300 };
}

void TransportComponent::updateTempoControlsUi() {
    const bool usingTracks = isUsingTracks();
    const auto [minBpm, maxBpm] = getCurrentAllowedTempoRange();
    tempoDownButton_.setEnabled(currentTempo_ > minBpm);
    tempoUpButton_.setEnabled(currentTempo_ < maxBpm);

    if (usingTracks) {
        const int origTempo = getActiveOriginalTrackTempo();
        const int delta = currentTempo_ - origTempo;
        const double pct = (origTempo > 0) ? (100.0 * static_cast<double>(currentTempo_) / static_cast<double>(origTempo)) : 100.0;
        juce::String rangeStr = " (allowed: " + juce::String(minBpm) + "-" + juce::String(maxBpm) + " BPM)";
        if (delta != 0) {
            juce::String sign = (delta > 0) ? "+" : "";
            tempoEditor_.setTooltip("Time-stretched " + sign + juce::String(delta) + " BPM (" +
                                    juce::String(pct, 1) + "%) from " + juce::String(origTempo) + " BPM" + rangeStr);
        } else {
            tempoEditor_.setTooltip("Original arrangement tempo: " + juce::String(origTempo) + " BPM" + rangeStr);
        }
        tempoDownButton_.setTooltip("Decrease tempo by 1 BPM (min " + juce::String(minBpm) + " BPM)");
        tempoUpButton_.setTooltip("Increase tempo by 1 BPM (max " + juce::String(maxBpm) + " BPM)");
    } else {
        tempoEditor_.setTooltip("Song Tempo (20-300 BPM)");
        tempoDownButton_.setTooltip("Decrease tempo by 1 BPM");
        tempoUpButton_.setTooltip("Increase tempo by 1 BPM");
    }
}

void TransportComponent::nudgeTempo(int delta) {
    const auto [minBpm, maxBpm] = getCurrentAllowedTempoRange();
    int nextTempo = std::clamp(currentTempo_ + delta, minBpm, maxBpm);
    if (nextTempo == currentTempo_) return;

    currentTempo_ = nextTempo;
    if (isUsingTracks()) {
        arrangementTargetTempo_ = currentTempo_;
    }
    tempoEditor_.setText(juce::String(currentTempo_), false);
    audioEngine_.setTempo(currentTempo_);
    updateTempoControlsUi();
    notifySongParamsChanged();
}

void TransportComponent::handleTapTempo() {
    const auto [minBpm, maxBpm] = getCurrentAllowedTempoRange();
    tapFlashTicks_ = 4;
    tapTempoButton_.setColour(juce::TextButton::buttonColourId, AppTheme::tabLiveAccent);
    tapTempoButton_.setColour(juce::TextButton::textColourOffId, juce::Colours::white);
    tapTempoButton_.repaint();

    auto tapped = tapTempoTracker_.tapNow(minBpm, maxBpm);
    if (!tapped.has_value()) {
        return;
    }

    const int nextTempo = *tapped;
    if (nextTempo == currentTempo_) {
        return;
    }

    currentTempo_ = nextTempo;
    if (isUsingTracks()) {
        arrangementTargetTempo_ = currentTempo_;
    }
    tempoEditor_.setText(juce::String(currentTempo_), false);
    audioEngine_.setTempo(currentTempo_);
    updateTempoControlsUi();
    notifySongParamsChanged();
}

void TransportComponent::nudgeKey(int deltaSemitones) {
    const int count = keyBox_.getNumItems();
    if (count <= 1 || deltaSemitones == 0) return;
    const int curIdx = keyBox_.getSelectedItemIndex();
    if (curIdx < 0) return;

    // When full 24-key list is populated (12 major [0..11], 12 minor [12..23]), stay within major/minor group
    int nextIdx = curIdx;
    if (count == 24) {
        const int base = (curIdx < 12) ? 0 : 12;
        const int local = ((curIdx - base + deltaSemitones) % 12 + 12) % 12;
        nextIdx = base + local;
    } else {
        nextIdx = ((curIdx + deltaSemitones) % count + count) % count;
    }
    if (nextIdx != curIdx) {
        keyBox_.setSelectedItemIndex(nextIdx, juce::sendNotificationSync);
    }
}

void TransportComponent::toggleJustClickMode() {
    if (currentArrangements_.empty()) {
        return;
    }
    bool activeArrHasTracks = false;
    if (activeArrangementId_.has_value()) {
        for (const auto& arr : currentArrangements_) {
            if (arr.id.has_value() && *arr.id == *activeArrangementId_) {
                activeArrHasTracks = !arr.tracks.empty();
                break;
            }
        }
    }
    const int nextId = (selectedPlaybackMode_ == PlaybackMode::ClickLoop)
                           ? (activeArrHasTracks ? 3 : 2)
                           : 1;
    playbackModeBox_.setSelectedId(nextId, juce::sendNotificationSync);
}

void TransportComponent::toggleEighthsClick() {
    eighthsToggle_.setToggleState(!eighthsToggle_.getToggleState(), juce::sendNotificationSync);
}

void TransportComponent::toggleSixteenthsClick() {
    sixteenthsToggle_.setToggleState(!sixteenthsToggle_.getToggleState(), juce::sendNotificationSync);
}

void TransportComponent::cycleTransitionMode() {
    const int curId = std::clamp(transitionBox_.getSelectedId(), 1, 4);
    const int nextId = (curId % 4) + 1;
    transitionBox_.setSelectedId(nextId, juce::sendNotificationSync);
}


void TransportComponent::commitTempoEditor(bool clampAndFormat) {
    auto text = tempoEditor_.getText().trim();
    int parsed = text.getIntValue();
    const auto [minBpm, maxBpm] = getCurrentAllowedTempoRange();
    const bool usingTracks = isUsingTracks();

    if (clampAndFormat) {
        if (text.isEmpty() || parsed <= 0) {
            tempoEditor_.setText(juce::String(currentTempo_), false);
            return;
        }
        int clamped = std::clamp(parsed, minBpm, maxBpm);
        tempoEditor_.setText(juce::String(clamped), false);
        if (clamped != currentTempo_) {
            currentTempo_ = clamped;
            if (usingTracks) {
                arrangementTargetTempo_ = currentTempo_;
            }
            audioEngine_.setTempo(currentTempo_);
            updateTempoControlsUi();
            notifySongParamsChanged();
        }
    } else if (parsed >= minBpm && parsed <= maxBpm && parsed != currentTempo_) {
        currentTempo_ = parsed;
        if (usingTracks) {
            arrangementTargetTempo_ = currentTempo_;
        }
        audioEngine_.setTempo(currentTempo_);
        updateTempoControlsUi();
        notifySongParamsChanged();
    }
}

void TransportComponent::notifySongParamsChanged() {
    if (!isUsingTracks()) {
        clickOnlyTempo_ = currentTempo_;
        clickOnlyKey_ = currentKey_;
        clickOnlyTimeSig_ = currentTimeSig_;
    }
    if (onSongParamsChanged) {
        onSongParamsChanged(lastSongId_, currentTempo_, currentKey_, currentTimeSig_);
    }
}

bool TransportComponent::activeArrangementHasMeterChanges() const {
    if (isEffectiveClickOnlyMode()) return false;
    if (audioEngine_.hasMeterChanges()) return true;
    if (currentArrangements_.empty()) return false;
    const SongArrangement* activeArr = nullptr;
    if (activeArrangementId_.has_value()) {
        for (const auto& arr : currentArrangements_) {
            if (arr.id.has_value() && *arr.id == *activeArrangementId_) {
                activeArr = &arr;
                break;
            }
        }
    }
    if (!activeArr) activeArr = &currentArrangements_.front();
    return activeArr && activeArr->hasMeterChanges();
}

void TransportComponent::updateSongParamEditorsEnabled() {
    const bool usingTracks = isUsingTracks();
    const bool meterLocked = activeArrangementHasMeterChanges();
    const bool timeSigReadOnly = usingTracks || meterLocked;

    tempoEditor_.setEnabled(true); // Tempo can be varied live (limited to +/-10 BPM when tracks are enabled)
    keyBox_.setEnabled(true);      // Key can be transposed live via real-time pitch shifting (Drums & FX excluded)
    timeSigBox_.setEnabled(!timeSigReadOnly);

    juce::String lockTitle = "Time Signature Locked";
    juce::String lockTip = "Time Signature";
    if (meterLocked) {
        lockTitle = "Meter Controlled by Arrangement";
        lockTip = "Time signature is read-only because this arrangement has programmed meter changes. "
                  "Edit meter changes in Song Library -> Edit Arrangement -> Tempo & Meter.";
    } else if (usingTracks) {
        lockTitle = "Locked to Backing Tracks";
        lockTip = "Time signature is read-only while backing tracks are active. "
                  "Switch USING to Click Loop to change it freely.";
    }
    timeSigBox_.setTooltip(lockTip);

    if (timeSigLockOverlay_) {
        timeSigLockOverlay_->setVisible(timeSigReadOnly);
        timeSigLockOverlay_->setLockMessage(lockTitle, lockTip);
        if (timeSigReadOnly) {
            timeSigLockOverlay_->setBounds(timeSigBox_.getBounds());
            timeSigLockOverlay_->toFront(false);
        }
    }

    updateTempoControlsUi();
}

void TransportComponent::applyCurrentKeyPitchShift() {
    const bool usingTracks = isUsingTracks();
    if (!usingTracks) {
        audioEngine_.setPitchSemitones(0);
        keyBox_.setTooltip("Song Key (click-only mode)");
        return;
    }

    std::string sourceKey;
    if (!currentArrangements_.empty()) {
        const SongArrangement* activeArr = nullptr;
        if (activeArrangementId_.has_value()) {
            for (const auto& arr : currentArrangements_) {
                if (arr.id.has_value() && *arr.id == *activeArrangementId_) {
                    activeArr = &arr;
                    break;
                }
            }
        }
        if (!activeArr) activeArr = &currentArrangements_.front();
        sourceKey = activeArr->key;
    }
    if (sourceKey.empty() && !currentTracks_.empty()) {
        sourceKey = currentTracks_[0].trackKey;
    }

    int semitones = sourceKey.empty() ? 0 : computeSemitoneShift(sourceKey, currentKey_);
    audioEngine_.setPitchSemitones(semitones);

    if (semitones != 0 && !sourceKey.empty()) {
        juce::String sign = (semitones > 0) ? "+" : "";
        keyBox_.setTooltip("Pitch shifted " + sign + juce::String(semitones) +
                           " semitones from " + juce::String(sourceKey) + " (Drums & FX excluded)");
    } else if (!sourceKey.empty()) {
        keyBox_.setTooltip("Original arrangement key: " + juce::String(sourceKey));
    } else {
        keyBox_.setTooltip("Song Key");
    }
}

void TransportComponent::populateKeyBoxOptions(bool filterByTrackKey, const std::string& trackSourceKey) {
    static const char* kMajorKeys[] = { "C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B" };
    static const char* kMinorKeys[] = { "Am", "Bbm", "Bm", "Cm", "C#m", "Dm", "Ebm", "Em", "Fm", "F#m", "Gm", "Abm" };

    keyBox_.clear(juce::dontSendNotification);
    int kid = 1;

    if (filterByTrackKey && !trackSourceKey.empty()) {
        if (isMinorKey(trackSourceKey)) {
            for (const char* k : kMinorKeys) {
                keyBox_.addItem(k, kid++);
            }
        } else {
            for (const char* k : kMajorKeys) {
                keyBox_.addItem(k, kid++);
            }
        }
    } else {
        for (const char* k : kMajorKeys) {
            keyBox_.addItem(k, kid++);
        }
        for (const char* k : kMinorKeys) {
            keyBox_.addItem(k, kid++);
        }
    }
}

void TransportComponent::applyActiveModeSettings() {
    const bool usingTracks = isUsingTracks();
    updateSongParamEditorsEnabled();

    const SongArrangement* selectedArr = nullptr;
    if (!currentArrangements_.empty()) {
        if (activeArrangementId_.has_value()) {
            for (const auto& arr : currentArrangements_) {
                if (arr.id.has_value() && *arr.id == *activeArrangementId_) {
                    selectedArr = &arr;
                    break;
                }
            }
        }
        if (!selectedArr) selectedArr = &currentArrangements_.front();
    }
    const bool isTracklessOrClickLoop = (selectedArr != nullptr && (selectedPlaybackMode_ != PlaybackMode::Tracks || selectedArr->tracks.empty()));
    const SongArrangement* activeArr = (usingTracks || isTracklessOrClickLoop) ? selectedArr : nullptr;

    std::string trackSourceKey;
    if (usingTracks) {
        if (activeArr && !activeArr->key.empty()) {
            trackSourceKey = activeArr->key;
        } else if (!currentTracks_.empty() && !currentTracks_[0].trackKey.empty()) {
            trackSourceKey = currentTracks_[0].trackKey;
        }
    }

    populateKeyBoxOptions(usingTracks, trackSourceKey);

    int targetTempo = clickOnlyTempo_;
    if (usingTracks) {
        const int origTempo = getActiveOriginalTrackTempo();
        audioEngine_.setOriginalTrackTempo(origTempo);
        targetTempo = (arrangementTargetTempo_ > 0)
                          ? clampTrackTempoForUi(arrangementTargetTempo_, origTempo)
                          : origTempo;
        arrangementTargetTempo_ = targetTempo;
    } else if (isTracklessOrClickLoop) {
        const int origTempo = (activeArr->tempo > 0) ? activeArr->tempo : clickOnlyTempo_;
        audioEngine_.setOriginalTrackTempo(origTempo);
        targetTempo = (arrangementTargetTempo_ > 0)
                          ? std::clamp(arrangementTargetTempo_, 20, 300)
                          : origTempo;
        arrangementTargetTempo_ = targetTempo;
    } else {
        audioEngine_.setOriginalTrackTempo(clickOnlyTempo_);
    }

    std::string targetKey = activeArr
                                ? (!arrangementTargetKey_.empty() ? arrangementTargetKey_
                                                                  : (activeArr->key.empty() ? "C" : activeArr->key))
                                : clickOnlyKey_;
    if (usingTracks && !trackSourceKey.empty() && !targetKey.empty() &&
        isMinorKey(targetKey) != isMinorKey(trackSourceKey)) {
        targetKey = trackSourceKey;
        arrangementTargetKey_ = trackSourceKey;
    }
    std::string targetSig = activeArr ? (activeArr->timeSignature.empty() ? "4/4" : activeArr->timeSignature) : clickOnlyTimeSig_;
    bool targetAccent = activeArr ? activeArr->clickAccent : clickOnlyAccent_;
    bool target8 = activeArr ? activeArr->clickEighths : clickOnlyEighths_;
    bool target16 = activeArr ? activeArr->clickSixteenths : clickOnlySixteenths_;
    float target8Gain = activeArr ? activeArr->clickEighthsGain : clickOnlyEighthsGain_;
    float target16Gain = activeArr ? activeArr->clickSixteenthsGain : clickOnlySixteenthsGain_;

    currentTempo_ = std::clamp(targetTempo > 0 ? targetTempo : 120, 20, 300);
    currentKey_ = targetKey.empty() ? "C" : targetKey;
    currentTimeSig_ = targetSig.empty() ? "4/4" : targetSig;

    tempoEditor_.setText(juce::String(currentTempo_), false);
    auto selectOrAdd = [](juce::ComboBox& box, const std::string& value) {
        juce::String target(value);
        for (int i = 0; i < box.getNumItems(); ++i) {
            if (box.getItemText(i) == target) {
                box.setSelectedItemIndex(i, juce::dontSendNotification);
                return;
            }
        }
        int newId = box.getNumItems() + 1;
        box.addItem(target, newId);
        box.setSelectedId(newId, juce::dontSendNotification);
    };
    selectOrAdd(keyBox_, currentKey_);
    selectOrAdd(timeSigBox_, currentTimeSig_);
    liveChordPanel_.setTargetKey(currentKey_);
    ambientPadPanel_.setSongKey(currentKey_);

    audioEngine_.setTempo(currentTempo_);
    audioEngine_.setTimeSignature(currentTimeSig_);
    applyCurrentKeyPitchShift();
    updateTempoControlsUi();

    accentToggle_.setToggleState(targetAccent, juce::dontSendNotification);
    baseEighthsEnabled_ = target8;
    baseSixteenthsEnabled_ = target16;
    eighthsToggle_.setToggleState(target8, juce::dontSendNotification);
    sixteenthsToggle_.setToggleState(target16, juce::dontSendNotification);
    eighthClickSlider_.setValue(linearToSliderDb(target8Gain), juce::dontSendNotification);
    sixteenthClickSlider_.setValue(linearToSliderDb(target16Gain), juce::dontSendNotification);
    audioEngine_.setClickAccentEnabled(targetAccent);
    audioEngine_.setClickSubdivisions(target8, target16);
    audioEngine_.setEighthClickGain(target8Gain);
    audioEngine_.setSixteenthClickGain(target16Gain);
    updateSubdivisionFaderVisibility();
}

void TransportComponent::syncArrangements(const std::vector<SongArrangement>& arrangements,
                                          std::optional<int64_t> activeArrangementId,
                                          PlaybackMode playbackMode,
                                          int clickOnlyTempo,
                                          const std::string& clickOnlyKey,
                                          const std::string& clickOnlyTimeSig,
                                          bool clickOnlyEighths,
                                          bool clickOnlySixteenths,
                                          float clickOnlyEighthsGain,
                                          float clickOnlySixteenthsGain,
                                          bool clickOnlyAccent) {
    currentArrangements_ = arrangements;
    activeArrangementId_ = activeArrangementId;
    arrangementTargetTempo_ = currentTempo_; // Preserves any setlist-overridden tempo passed via setSongInfo()
    arrangementTargetKey_ = currentKey_;     // Preserves any setlist-overridden transposed key passed via setSongInfo()
    clickOnlyTempo_ = (clickOnlyTempo > 0) ? clickOnlyTempo : 120;
    clickOnlyKey_ = clickOnlyKey.empty() ? "C" : clickOnlyKey;
    clickOnlyTimeSig_ = clickOnlyTimeSig.empty() ? "4/4" : clickOnlyTimeSig;
    clickOnlyAccent_ = clickOnlyAccent;
    clickOnlyEighths_ = clickOnlyEighths;
    clickOnlySixteenths_ = clickOnlySixteenths;
    clickOnlyEighthsGain_ = clickOnlyEighthsGain;
    clickOnlySixteenthsGain_ = clickOnlySixteenthsGain;

    arrangementBox_.clear(juce::dontSendNotification);
    int selectedIdx = 0;
    for (size_t i = 0; i < currentArrangements_.size(); ++i) {
        const auto& arr = currentArrangements_[i];
        arrangementBox_.addItem(arr.name.empty() ? "Main" : arr.name, static_cast<int>(i + 1));
        if (activeArrangementId_.has_value() && arr.id.has_value() && *arr.id == *activeArrangementId_) {
            selectedIdx = static_cast<int>(i);
        }
    }

    if (currentArrangements_.empty()) {
        arrangementBox_.setEnabled(false);
        editArrangementButton_.setEnabled(false);
        arrangementBox_.setSelectedId(0, juce::dontSendNotification);
        activeArrangementId_ = std::nullopt;
        selectedPlaybackMode_ = PlaybackMode::ClickLoop;
        syncPlaybackModeBoxOptions(false, false);
        audioEngine_.setClickLoopMode(true);
        audioEngine_.setUseTracks(false);
    } else {
        arrangementBox_.setEnabled(true);
        editArrangementButton_.setEnabled(true);
        arrangementBox_.setSelectedId(selectedIdx + 1, juce::dontSendNotification);
        const auto& selArr = currentArrangements_[static_cast<size_t>(selectedIdx)];
        activeArrangementId_ = selArr.id;
        const bool arrHasTracks = !selArr.tracks.empty();
        selectedPlaybackMode_ = (playbackMode == PlaybackMode::Tracks && !arrHasTracks)
                                    ? PlaybackMode::JustGuide
                                    : playbackMode;
        syncPlaybackModeBoxOptions(true, arrHasTracks);
        audioEngine_.setClickLoopMode(selectedPlaybackMode_ == PlaybackMode::ClickLoop);
        audioEngine_.setUseTracks(selectedPlaybackMode_ == PlaybackMode::Tracks && arrHasTracks);
    }

    lastSectionLeadingCount_ = audioEngine_.hasLeadingCountSection();
    lastSectionClickLoopMode_ = audioEngine_.isClickLoopMode();
    currentSectionSpans_ = lastSectionClickLoopMode_
                               ? buildClickLoopSectionSpans(currentSections_)
                               : buildSectionSpans(currentSections_, lastSectionLeadingCount_);
    applyActiveModeSettings();
    updateSongParamEditorsEnabled();
    updateTrackStripsEnabled();
    updateLiveChordPanelSection();
    resized();
    repaint();
}


void TransportComponent::syncChordSheet(std::optional<int64_t> /*songId*/,
                                        const std::string& chordSheetPath,
                                        const std::string& chordFlow) {
    if (chordSheetPath.empty()) {
        liveChordPanel_.clearChordSheet();
        if (lyricsToggleTab_) lyricsToggleTab_->setStatusDotActive(false);
        return;
    }

    auto textOpt = ChordProService::readChordSheetText(chordSheetPath);
    if (!textOpt.has_value()) {
        liveChordPanel_.clearChordSheet();
        if (lyricsToggleTab_) lyricsToggleTab_->setStatusDotActive(false);
        return;
    }

    liveChordPanel_.setChordProText(*textOpt, currentKey_, chordFlow);
    liveChordPanel_.setTargetKey(currentKey_);
    if (lyricsToggleTab_) lyricsToggleTab_->setStatusDotActive(liveChordPanel_.hasChordSheet());
    updateLiveChordPanelSection();
}

void TransportComponent::syncChordSheetOptions(const std::vector<SongChordSheet>& chordSheets,
                                               std::optional<int64_t> activeChordSheetId) {
    currentChordSheets_ = chordSheets;
    activeChordSheetId_ = activeChordSheetId;
    chordSheetBox_.clear(juce::dontSendNotification);

    int selectedIdx = 0;
    const std::string fallbackTitle = songTitleLabel_.getText().toStdString();
    for (size_t i = 0; i < currentChordSheets_.size(); ++i) {
        const auto& cs = currentChordSheets_[i];
        const std::string label = cs.toDisplayLabel(
            !fallbackTitle.empty() ? fallbackTitle : ChordProService::deriveChordSheetName(cs.filePath));
        chordSheetBox_.addItem(juce::String::fromUTF8(label.c_str()), static_cast<int>(i + 1));
        if (activeChordSheetId_.has_value() && cs.id.has_value() && *cs.id == *activeChordSheetId_) {
            selectedIdx = static_cast<int>(i);
        }
    }

    if (!currentChordSheets_.empty()) {
        chordSheetBox_.setSelectedId(selectedIdx + 1, juce::dontSendNotification);
        if (!activeChordSheetId_.has_value()) {
            activeChordSheetId_ = currentChordSheets_[static_cast<size_t>(selectedIdx)].id;
        }
    } else {
        chordSheetBox_.setSelectedId(0, juce::dontSendNotification);
        activeChordSheetId_ = std::nullopt;
    }

    resized();
    repaint();
}

void TransportComponent::selectChordSheetOptionByIndex(int index) {
    if (index < 0 || index >= static_cast<int>(currentChordSheets_.size())) return;
    chordSheetBox_.setSelectedId(index + 1, juce::sendNotificationSync);
}

void TransportComponent::setLiveChordDisplayMode(LiveChordDisplayMode mode) {
    liveChordPanel_.setDisplayMode(mode, false);
}

void TransportComponent::setClickScrollDurationSeconds(int seconds) {
    liveChordPanel_.setClickScrollDurationSeconds(seconds);
}

juce::Rectangle<int> TransportComponent::getLiveSongSettingsBounds() const {
    juce::Rectangle<int> combined;
    for (const auto& box : settingGroupBoxes_) {
        combined = combined.isEmpty() ? box.bounds : combined.getUnion(box.bounds);
    }
    return combined;
}

juce::Rectangle<int> TransportComponent::getLyricsPulloutBounds() const {
    juce::Rectangle<int> bounds;
    if (lyricsToggleTab_ && !lyricsToggleTab_->getBounds().isEmpty()) {
        bounds = lyricsToggleTab_->getBounds();
    }
    if (padsToggleTab_ && !padsToggleTab_->getBounds().isEmpty()) {
        bounds = bounds.isEmpty() ? padsToggleTab_->getBounds() : bounds.getUnion(padsToggleTab_->getBounds());
    }
    if (metersToggleTab_ && !metersToggleTab_->getBounds().isEmpty()) {
        bounds = bounds.isEmpty() ? metersToggleTab_->getBounds() : bounds.getUnion(metersToggleTab_->getBounds());
    }
    if (activeRightDrawer_ == RightDrawerTab::Lyrics && !liveChordPanel_.getBounds().isEmpty()) {
        bounds = bounds.isEmpty() ? liveChordPanel_.getBounds() : bounds.getUnion(liveChordPanel_.getBounds());
    } else if (activeRightDrawer_ == RightDrawerTab::Pads && !ambientPadPanel_.getBounds().isEmpty()) {
        bounds = bounds.isEmpty() ? ambientPadPanel_.getBounds() : bounds.getUnion(ambientPadPanel_.getBounds());
    } else if (activeRightDrawer_ == RightDrawerTab::Meters && !outputMeter_.getBounds().isEmpty()) {
        bounds = bounds.isEmpty() ? outputMeter_.getBounds() : bounds.getUnion(outputMeter_.getBounds());
    }
    return bounds;
}

void TransportComponent::setActiveRightDrawer(RightDrawerTab tab, bool notify) {
    if (activeRightDrawer_ == tab) {
        if (lyricsToggleTab_) lyricsToggleTab_->setExpanded(tab == RightDrawerTab::Lyrics);
        if (padsToggleTab_) padsToggleTab_->setExpanded(tab == RightDrawerTab::Pads);
        if (metersToggleTab_) metersToggleTab_->setExpanded(tab == RightDrawerTab::Meters);
        return;
    }
    activeRightDrawer_ = tab;
    if (lyricsToggleTab_) lyricsToggleTab_->setExpanded(tab == RightDrawerTab::Lyrics);
    if (padsToggleTab_) padsToggleTab_->setExpanded(tab == RightDrawerTab::Pads);
    if (metersToggleTab_) metersToggleTab_->setExpanded(tab == RightDrawerTab::Meters);
    resized();
    repaint();
    if (notify) {
        if (onRightDrawerChanged) {
            onRightDrawerChanged(tab);
        }
        if (onLyricsPanelExpandedChanged) {
            onLyricsPanelExpandedChanged(tab == RightDrawerTab::Lyrics);
        }
    }
}

void TransportComponent::setLyricsPanelExpanded(bool expanded, bool notify) {
    if (expanded) {
        setActiveRightDrawer(RightDrawerTab::Lyrics, notify);
    } else if (activeRightDrawer_ == RightDrawerTab::Lyrics) {
        setActiveRightDrawer(RightDrawerTab::None, notify);
    }
}

void TransportComponent::toggleAmbientPad() {
    ambientPadPanel_.togglePadEnabled(true);
}

void TransportComponent::setPadAutoStart(bool autoStart, bool notify) {
    audioEngine_.setAmbientPadAutoStart(autoStart);
    updatePadAutoStartButtonUi();
    if (notify && onAmbientPadSettingsChanged) {
        onAmbientPadSettingsChanged();
    }
}

void TransportComponent::updatePadAutoStartButtonUi() {
    const bool isAuto = audioEngine_.isAmbientPadAutoStart();
    if (isAuto) {
        padAutoStartButton_.setButtonText("Auto");
        padAutoStartButton_.setColour(juce::TextButton::buttonColourId, AmbientPadPanelComponent::kPadAccent.darker(0.18f));
        padAutoStartButton_.setColour(juce::TextButton::textColourOffId, juce::Colours::white);
        padAutoStartButton_.setTooltip("Ambient Pad: Auto - starts automatically on Play and fades out on Stop / Fade Out / Song End (click to switch to Manual)");
    } else {
        padAutoStartButton_.setButtonText("Manual");
        padAutoStartButton_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel);
        padAutoStartButton_.setColour(juce::TextButton::textColourOffId, AppTheme::textLight.withAlpha(0.85f));
        padAutoStartButton_.setTooltip("Ambient Pad: Manual - start/stop manually from the Pads tab or shortcut; stays on while tracks are stopped (click to switch to Auto)");
    }
    padAutoStartButton_.repaint();
}


void TransportComponent::setShortcutHints(
    const std::array<std::string, static_cast<size_t>(ControlAction::Count)>& hints) {
    shortcutHints_ = hints;
    refreshStaticTransportTooltips();
}

juce::String TransportComponent::withShortcutHint(const juce::String& baseTip, ControlAction action) const {
    const size_t idx = static_cast<size_t>(action);
    if (idx < shortcutHints_.size() && !shortcutHints_[idx].empty()) {
        return baseTip + " " + juce::String(shortcutHints_[idx]);
    }
    return baseTip;
}

void TransportComponent::refreshStaticTransportTooltips() {
    if (prevSongButton_) prevSongButton_->setTooltip(withShortcutHint("Previous Song", ControlAction::PreviousSong));
    if (nextSongButton_) nextSongButton_->setTooltip(withShortcutHint("Next Song", ControlAction::NextSong));
    if (stopButton_) stopButton_->setTooltip(withShortcutHint("Stop", ControlAction::Stop));
    tapTempoButton_.setTooltip(withShortcutHint("Tap repeatedly to set tempo", ControlAction::TapTempo));
    if (playPauseButton_) {
        const bool showingPause = (lastPlayingState_ && !lastPausedState_);
        playPauseButton_->setTooltip(withShortcutHint(showingPause ? "Pause" : "Play", ControlAction::PlayPause));
    }
}

void TransportComponent::setPlayingState(bool isPlaying, bool isPaused) {
    if (!playPauseButton_) return;
    if (isPlaying == lastPlayingState_ && isPaused == lastPausedState_) return;
    lastPlayingState_ = isPlaying;
    lastPausedState_ = isPaused;

    if (isPlaying && !isPaused) {
        sleepAssertion_.setActive(true, "MDinabox Live Audio Playback");
        playPauseButton_->setIconType(TransportIconButton::IconType::Pause);
        playPauseButton_->setBaseColour(AppTheme::warningAmber);
        playPauseButton_->setTooltip(withShortcutHint("Pause", ControlAction::PlayPause));
        if (currentTimerHz_ != 30) {
            currentTimerHz_ = 30;
            startTimerHz(30);
        }
    } else {
        if (!audioEngine_.isAmbientPadAudible()) {
            sleepAssertion_.setActive(false);
        }
        playPauseButton_->setIconType(TransportIconButton::IconType::Play);
        playPauseButton_->setBaseColour(AppTheme::primaryBlue);
        playPauseButton_->setTooltip(withShortcutHint("Play", ControlAction::PlayPause));
    }
}

void TransportComponent::setSongNavigationState(bool canGoPrev, bool canGoNext) {
    if (prevSongButton_) prevSongButton_->setEnabled(canGoPrev);
    if (nextSongButton_) nextSongButton_->setEnabled(canGoNext);
}

void TransportComponent::setCurrentSetName(const std::string& setName) {
    juce::String text = "CURRENT LIVE SET";
    if (!setName.empty()) {
        text += " - " + juce::String(setName);
    }
    dockedHeaderLabel_.setText(text, juce::dontSendNotification);
}

void TransportComponent::setSaveToLibraryState(bool enabled, const std::string& tooltip) {
    saveToLibraryButton_.setEnabled(enabled);
    if (enabled) {
        saveToLibraryButton_.setColour(juce::TextButton::buttonColourId, AppTheme::primaryBlue);
        saveToLibraryButton_.setColour(juce::TextButton::textColourOffId, juce::Colours::white);
    } else {
        saveToLibraryButton_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel);
        saveToLibraryButton_.setColour(juce::TextButton::textColourOffId, AppTheme::textMuted);
    }
    saveToLibraryButton_.setTooltip(tooltip.empty()
                                        ? (enabled ? "Save BPM, Key, and Time Signature changes to Library"
                                                   : "No unsaved Live changes for this song")
                                        : juce::String(tooltip));
    saveToLibraryButton_.repaint();
}

void TransportComponent::setResetToDefaultsState(bool enabled, const std::string& tooltip) {
    resetToDefaultsButton_.setEnabled(enabled);
    if (enabled) {
        resetToDefaultsButton_.setColour(juce::TextButton::buttonColourId, AppTheme::warningAmber.darker(0.35f));
        resetToDefaultsButton_.setColour(juce::TextButton::textColourOffId, juce::Colours::white);
    } else {
        resetToDefaultsButton_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel);
        resetToDefaultsButton_.setColour(juce::TextButton::textColourOffId, AppTheme::textMuted);
    }
    resetToDefaultsButton_.setTooltip(tooltip.empty()
                                          ? (enabled ? "Reset live BPM, Key, and Time Signature edits back to Library defaults"
                                                     : "Song is already at its Library defaults")
                                          : juce::String(tooltip));
    resetToDefaultsButton_.repaint();
}

void TransportComponent::setTransitionConfig(SongTransitionMode mode, int crossfadeBars) {
    currentCrossfadeBars_ = clampCrossfadeBars(crossfadeBars);
    transitionBox_.setSelectedId(static_cast<int>(mode) + 1, juce::dontSendNotification);
    if (crossfadeBarsStepper_) {
        crossfadeBarsStepper_->setValue(currentCrossfadeBars_);
    }
    resized();
    repaint();
}


} // namespace tracks
