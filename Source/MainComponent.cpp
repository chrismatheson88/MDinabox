#include "MainComponent.h"
#include "Services/AudioAttachmentService.h"
#include "Services/ChordProService.h"
#include "UI/Widgets/HelpDialogComponent.h"
#include <BinaryData.h>
#include <cstdlib>

namespace tracks {

namespace {

juce::Path makeTopRoundedTabPath(juce::Rectangle<float> r, float cornerRadius, bool closeBottom) {
    juce::Path p;
    const float rad = std::min({ cornerRadius, r.getWidth() * 0.5f, r.getHeight() * 0.5f });
    p.startNewSubPath(r.getX(), r.getBottom());
    p.lineTo(r.getX(), r.getY() + rad);
    p.addCentredArc(r.getX() + rad, r.getY() + rad, rad, rad, 0.0f,
                    -juce::MathConstants<float>::halfPi, 0.0f, false);
    p.lineTo(r.getRight() - rad, r.getY());
    p.addCentredArc(r.getRight() - rad, r.getY() + rad, rad, rad, 0.0f,
                    0.0f, juce::MathConstants<float>::halfPi, false);
    p.lineTo(r.getRight(), r.getBottom());
    if (closeBottom) {
        p.closeSubPath();
    }
    return p;
}

} // namespace

class MainComponent::NavTabButton : public juce::Button {
public:
    NavTabButton(const juce::String& label, juce::Colour accent, juce::Colour pageBg)
        : juce::Button(label), accent_(accent), pageBg_(pageBg) {
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
        setWantsKeyboardFocus(false);
    }

    void setActive(bool active) {
        if (active_ != active) {
            active_ = active;
            repaint();
        }
    }

    bool isActive() const { return active_; }
    juce::Colour getAccentColour() const { return accent_; }
    juce::Colour getPageBackgroundColour() const { return pageBg_; }

    void paintButton(juce::Graphics& g, bool highlighted, bool down) override {
        const float w = static_cast<float>(getWidth());
        const float h = static_cast<float>(getHeight());
        if (w <= 2.0f || h <= 2.0f) return;

        if (active_) {
            juce::Rectangle<float> r(0.5f, 0.5f, w - 1.0f, h - 0.5f);
            auto fillPath = makeTopRoundedTabPath(r, 7.0f, true);
            auto strokePath = makeTopRoundedTabPath(r, 7.0f, false);

            // Base page background so the active tab merges seamlessly into the page below
            g.setColour(pageBg_);
            g.fillPath(fillPath);

            // Subtle top-down accent wash ending at 0.07f to match the page's top glow seamlessly
            juce::ColourGradient tabWash(accent_.withAlpha(0.18f), 0.0f, r.getY(),
                                         accent_.withAlpha(0.07f), 0.0f, r.getBottom(), false);
            g.setGradientFill(tabWash);
            g.fillPath(fillPath);

            // Crisp top accent bar clipped to the tab's rounded top corners
            {
                juce::Graphics::ScopedSaveState state(g);
                g.reduceClipRegion(fillPath);
                g.setColour(accent_);
                g.fillRect(r.getX(), r.getY(), r.getWidth(), 3.0f);
            }

            // Open-bottom border around left, top, and right edges
            g.setColour(AppTheme::borderCol.interpolatedWith(accent_, 0.45f));
            g.strokePath(strokePath, juce::PathStrokeType(1.0f));

            // Label
            g.setFont(juce::Font(13.0f, juce::Font::bold));
            g.setColour(AppTheme::textLight);
            g.drawText(getButtonText(),
                       r.withTrimmedTop(3.0f).toNearestInt(),
                       juce::Justification::centred,
                       false);
        } else {
            juce::Rectangle<float> r(0.5f, 5.5f, w - 1.0f, h - 6.5f);
            auto fillPath = makeTopRoundedTabPath(r, 6.0f, true);
            auto strokePath = makeTopRoundedTabPath(r, 6.0f, false);

            juce::Colour bg = AppTheme::headerBg.brighter(0.06f);
            if (down) {
                bg = pageBg_.darker(0.08f);
            } else if (highlighted) {
                bg = bg.interpolatedWith(pageBg_, 0.65f).interpolatedWith(accent_, 0.08f);
            }
            g.setColour(bg);
            g.fillPath(fillPath);

            // Subtle top accent hairline so each tab's logo hue is gently visible even when inactive
            {
                juce::Graphics::ScopedSaveState state(g);
                g.reduceClipRegion(fillPath);
                g.setColour(accent_.withAlpha(highlighted ? 0.78f : 0.36f));
                g.fillRect(r.getX(), r.getY(), r.getWidth(), 2.0f);
            }

            g.setColour(AppTheme::borderCol.withAlpha(highlighted ? 0.80f : 0.42f));
            g.strokePath(strokePath, juce::PathStrokeType(1.0f));

            g.setFont(juce::Font(12.5f, juce::Font::bold));
            g.setColour(highlighted ? AppTheme::textLight : AppTheme::textMuted);
            g.drawText(getButtonText(),
                       r.withTrimmedTop(2.0f).toNearestInt(),
                       juce::Justification::centred,
                       false);
        }
    }

private:
    juce::Colour accent_;
    juce::Colour pageBg_;
    bool active_ = false;
};

class MainComponent::HardwareStatusPill : public juce::Button {
public:
    explicit HardwareStatusPill(const juce::String& name) : juce::Button(name) {
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
        setWantsKeyboardFocus(false);
    }

    void setStatus(const juce::String& label,
                   juce::Colour dotColour,
                   const juce::String& tooltipText,
                   bool warningHighlight = false) {
        if (label_ == label && dotColour_ == dotColour && warningHighlight_ == warningHighlight &&
            getTooltip() == tooltipText) {
            return;
        }
        label_ = label;
        dotColour_ = dotColour;
        warningHighlight_ = warningHighlight;
        setTooltip(tooltipText);
        repaint();
    }

    int getIdealWidth(int maxWidth) const {
        juce::Font f(11.0f, juce::Font::bold);
        const int textW = f.getStringWidth(label_);
        return std::clamp(textW + 28, 72, maxWidth);
    }

    bool isWarning() const { return warningHighlight_; }

    void paintButton(juce::Graphics& g, bool highlighted, bool down) override {
        auto r = getLocalBounds().toFloat().reduced(0.5f);
        const float radius = r.getHeight() * 0.5f;

        juce::Colour bg = warningHighlight_
                              ? AppTheme::warningAmber.withAlpha(0.18f)
                              : AppTheme::bgPanel.darker(0.12f);
        if (down) bg = bg.darker(0.15f);
        else if (highlighted) bg = bg.brighter(0.15f);

        g.setColour(bg);
        g.fillRoundedRectangle(r, radius);

        g.setColour(warningHighlight_
                        ? AppTheme::warningAmber.withAlpha(0.75f)
                        : AppTheme::borderCol.withAlpha(highlighted ? 0.90f : 0.55f));
        g.drawRoundedRectangle(r, radius, 1.0f);

        // Status indicator dot
        const float dotSize = 7.0f;
        const float dotX = r.getX() + 9.0f;
        const float dotY = r.getCentreY() - dotSize * 0.5f;
        g.setColour(dotColour_);
        g.fillEllipse(dotX, dotY, dotSize, dotSize);

        // Label
        g.setFont(juce::Font(11.0f, juce::Font::bold));
        g.setColour(warningHighlight_ ? AppTheme::warningAmber.brighter(0.35f) : AppTheme::textLight.withAlpha(0.92f));
        g.drawText(label_,
                   juce::Rectangle<int>(static_cast<int>(dotX + dotSize + 6.0f),
                                        0,
                                        std::max(0, getWidth() - static_cast<int>(dotX + dotSize + 14.0f)),
                                        getHeight()),
                   juce::Justification::centredLeft,
                   true);
    }

private:
    juce::String label_;
    juce::Colour dotColour_ = AppTheme::textMuted;
    bool warningHighlight_ = false;
};

MainComponent::MainComponent(const std::string& dbPathOverride, bool headless) {
    juce::LookAndFeel::setDefaultLookAndFeel(&theme_);
    setOpaque(true);
    setWantsKeyboardFocus(true);
    addKeyListener(this);

    // Database path: locate tracks_library.sqlite3 in project root (or override in tests)
    auto dbPath = dbPathOverride.empty()
                      ? (AudioAttachmentService::getProjectRoot() / "tracks_library.sqlite3").string()
                      : dbPathOverride;
    db_ = std::make_unique<DatabaseService>(dbPath);
    db_->ensureSchema();

    // Configure audio storage location before constructing audio engine or views
    const std::string savedAudioRoot = db_->getAppSetting(AudioAttachmentService::kAudioStorageRootSettingKey, "");
    AudioAttachmentService::setAudioStorageRoot(savedAudioRoot.empty()
                                                    ? std::filesystem::path()
                                                    : std::filesystem::path(savedAudioRoot));

    // Audio Engine
    audioEngine_ = std::make_unique<AudioEngine>(!headless);
    audioEngine_->onSongTransitionTriggered = [this](AudioEngine::TransitionTrigger trigger) {
        if (openSetView_) {
            openSetView_->executeSongTransition(trigger);
        }
    };

    // Keyboard & MIDI Controller Service
    controlSurface_ = std::make_unique<ControlSurfaceService>(*db_, !headless);
    controlSurface_->onActionTriggered = [this](ControlAction action) {
        executeControlAction(action);
    };
    controlSurface_->onContinuousControlChanged = [this](ControlAction action, float normalizedValue) {
        executeContinuousControl(action, normalizedValue);
    };
    controlSurface_->onMidiDevicesChanged = [this]() {
        if (settingsView_) settingsView_->refreshMidiDeviceState();
        syncShortcutHints();
        updateHardwareStatusPills();
    };

    // Brand Logo & Label
    brandIcon_ = juce::ImageCache::getFromMemory(BinaryData::TracksLogo_png, BinaryData::TracksLogo_pngSize);
    brandLabel_.setFont(juce::Font(18.0f, juce::Font::bold));
    brandLabel_.setColour(juce::Label::textColourId, AppTheme::primaryBlue);
    addAndMakeVisible(brandLabel_);

    // Navigation tabs (Blue / Purple / Pink from Tracks logo)
    auto setupNavTab = [this](std::unique_ptr<NavTabButton>& btn,
                              const juce::String& label,
                              juce::Colour accent,
                              juce::Colour pageBg,
                              ActiveView view) {
        btn = std::make_unique<NavTabButton>(label, accent, pageBg);
        btn->onClick = [this, view]() { switchView(view); };
        addAndMakeVisible(btn.get());
    };

    setupNavTab(navLibraryButton_, "Song Library", AppTheme::tabLibraryAccent, AppTheme::pageBgLibrary, ActiveView::Library);
    setupNavTab(navOpenSetButton_, "Play Live", AppTheme::tabLiveAccent, AppTheme::pageBgLive, ActiveView::OpenSet);
    setupNavTab(navSettingsButton_, "Settings", AppTheme::tabSettingsAccent, AppTheme::pageBgSettings, ActiveView::Settings);

    auto setupStatusPill = [this](std::unique_ptr<HardwareStatusPill>& pill, const juce::String& name) {
        pill = std::make_unique<HardwareStatusPill>(name);
        pill->onClick = [this]() { switchView(ActiveView::Settings); };
        addAndMakeVisible(pill.get());
    };
    setupStatusPill(audioStatusPill_, "Audio Status");
    setupStatusPill(midiStatusPill_, "MIDI Status");
    setupStatusPill(storageStatusPill_, "Storage Status");
    setupStatusPill(stageStatusPill_, "Stage Display");
    stageStatusPill_->setVisible(false);

    // Initialize Network Stage Display server (LAN read-only views & printable /help manual)
    stageDisplayServer_ = std::make_unique<StageDisplayServer>();
    stageDisplayServer_->setHtmlDocument(std::string(BinaryData::stage_html, BinaryData::stage_htmlSize));
    stageDisplayServer_->setHelpHtmlDocument(std::string(BinaryData::user_guide_html, BinaryData::user_guide_htmlSize));
    stageDisplayServer_->setPresets(
        StageDisplayServer::parsePresetsFromJson(db_->getAppSetting(StageDisplayServer::kPresetsSettingKey, "")));
    if (!headless) {
        const std::string stageEnabled = db_->getAppSetting(StageDisplayServer::kEnabledSettingKey, "0");
        if (stageEnabled == "1" || stageEnabled == "true") {
            int port = StageDisplayServer::kDefaultPort;
            try {
                port = std::stoi(db_->getAppSetting(StageDisplayServer::kPortSettingKey,
                                                    std::to_string(StageDisplayServer::kDefaultPort)));
            } catch (...) {}
            stageDisplayServer_->start(port);
        }
    }

    helpButton_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel);
    helpButton_.setColour(juce::TextButton::textColourOffId, AppTheme::textLight);
    helpButton_.setTooltip("User Guide, Active Shortcuts & Guided Tour (F1)");
    helpButton_.setWantsKeyboardFocus(false);
    helpButton_.onClick = [this]() { openHelpDialog(); };
    addAndMakeVisible(helpButton_);

    relaunchButton_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel);
    relaunchButton_.setWantsKeyboardFocus(false);
    relaunchButton_.onClick = [this]() { relaunchApp(); };
    addAndMakeVisible(relaunchButton_);

    // Initialize views
    libraryView_ = std::make_unique<LibraryView>(*db_, *audioEngine_);
    libraryView_->onSongLoadedForPlayback = [this](const Song& s) {
        playSong(s);
    };
    libraryView_->onSongAddedToSetlist = [this](int64_t) {
        if (openSetView_) {
            const bool prevSuppress = suppressSongAnnouncement_;
            suppressSongAnnouncement_ = true;
            openSetView_->refreshSetlists();
            if (transport_) {
                transport_->setSongNavigationState(openSetView_->canSelectPreviousSong(), openSetView_->canSelectNextSong());
                transport_->setCurrentSetName(openSetView_->getCurrentSetlistName());
            }
            suppressSongAnnouncement_ = prevSuppress;
        }
    };
    addChildComponent(libraryView_.get());

    openSetView_ = std::make_unique<OpenSetView>(*db_, *audioEngine_);
    openSetView_->onSongSelectedForPlayback = [this](const Song& s) {
        playSong(s);
    };
    openSetView_->onSongNavigationStateChanged = [this](bool canPrev, bool canNext) {
        if (transport_) {
            transport_->setSongNavigationState(canPrev, canNext);
        }
    };
    openSetView_->onSaveLibraryStateChanged = [this](bool canSave, const std::string& tip) {
        if (transport_) {
            transport_->setSaveToLibraryState(canSave, tip);
        }
    };
    openSetView_->onResetToDefaultsStateChanged = [this](bool canReset, const std::string& tip) {
        if (transport_) {
            transport_->setResetToDefaultsState(canReset, tip);
        }
    };
    openSetView_->onCurrentSetlistNameChanged = [this](const std::string& name) {
        if (transport_) {
            transport_->setCurrentSetName(name);
        }
    };
    openSetView_->onSongResetToDefaults = [this](const Song& song) {
        const bool prevSuppress = suppressSongAnnouncement_;
        suppressSongAnnouncement_ = true;
        if (audioEngine_->isPlaying()) {
            // Apply reset seamlessly during active playback without restarting or stopping the song
            audioEngine_->setTempo(song.tempo);
            audioEngine_->setTimeSignature(song.timeSignature);
            audioEngine_->setPitchSemitones(0);
            if (transport_) {
                transport_->setSongInfo(song.title, song.artist, song.tempo, song.key, song.timeSignature);
                int clickOnlyTempo = song.tempo;
                std::string clickOnlyKey = song.key;
                std::string clickOnlySig = song.timeSignature;
                bool clickOnlyAccent = song.clickAccent;
                bool clickOnly8 = song.clickEighths;
                bool clickOnly16 = song.clickSixteenths;
                float clickOnly8Gain = song.clickEighthsGain;
                float clickOnly16Gain = song.clickSixteenthsGain;
                if (openSetView_) {
                    if (auto base = openSetView_->getClickOnlyBaselineForCurrentSong(); base.has_value()) {
                        clickOnlyTempo = base->tempo;
                        clickOnlyKey = base->key;
                        clickOnlySig = base->timeSignature;
                        clickOnlyAccent = base->clickAccent;
                        clickOnly8 = base->clickEighths;
                        clickOnly16 = base->clickSixteenths;
                        clickOnly8Gain = base->clickEighthsGain;
                        clickOnly16Gain = base->clickSixteenthsGain;
                    }
                }
                transport_->syncArrangements(song.arrangements,
                                             song.activeArrangementId,
                                             song.justClickMode,
                                             clickOnlyTempo,
                                             clickOnlyKey,
                                             clickOnlySig,
                                             clickOnly8,
                                             clickOnly16,
                                             clickOnly8Gain,
                                             clickOnly16Gain,
                                             clickOnlyAccent);
            }
        } else {
            playSong(song);
        }
        suppressSongAnnouncement_ = prevSuppress;
    };
    addChildComponent(openSetView_.get());

    settingsView_ = std::make_unique<SettingsView>(*db_, *audioEngine_, *controlSurface_, stageDisplayServer_.get());
    settingsView_->onStageDisplayChanged = [this]() {
        if (transport_ && db_) {
            const int secs = StageDisplayServer::parseScrollDurationSeconds(
                db_->getAppSetting(StageDisplayServer::kClickScrollSecondsSettingKey,
                                   std::to_string(StageDisplayServer::kDefaultClickScrollSeconds)));
            transport_->setClickScrollDurationSeconds(secs);
        }
        publishStageSongSnapshot();
        publishStagePlaybackTick();
        updateHardwareStatusPills();
    };
    const std::string announceSetting = db_->getAppSetting("audio.announce_song_name", "1");
    announceSongName_ = (announceSetting != "0" && announceSetting != "false");
    settingsView_->onAnnounceSongNameChanged = [this](bool enabled) {
        announceSongName_ = enabled;
        if (!enabled && audioEngine_) {
            audioEngine_->stopGuideAnnouncement();
        }
    };
    settingsView_->onStorageChanged = [this]() {
        if (libraryView_) libraryView_->reloadAfterImport();
        if (openSetView_) openSetView_->refreshSetlists();
        if (settingsView_) settingsView_->refreshSettings();
        updateHardwareStatusPills();
    };
    settingsView_->onControlBindingsChanged = [this]() {
        syncShortcutHints();
        updateHardwareStatusPills();
    };
    settingsView_->onLibraryImported = [this]() {
        suppressSongAnnouncement_ = true;
        lastAnnouncedSongKey_.clear();
        if (controlSurface_) controlSurface_->reloadFromDatabase();
        syncShortcutHints();
        updateHardwareStatusPills();
        const std::string restoredAnnounce = db_->getAppSetting("audio.announce_song_name", "1");
        announceSongName_ = (restoredAnnounce != "0" && restoredAnnounce != "false");
        if (stageDisplayServer_) {
            stageDisplayServer_->setPresets(
                StageDisplayServer::parsePresetsFromJson(db_->getAppSetting(StageDisplayServer::kPresetsSettingKey, "")));
        }
        if (libraryView_) libraryView_->reloadAfterImport();
        if (openSetView_) openSetView_->refreshSetlists();
        if (settingsView_) settingsView_->refreshSettings();
        if (transport_) {
            const int restoredScrollSecs = StageDisplayServer::parseScrollDurationSeconds(
                db_->getAppSetting(StageDisplayServer::kClickScrollSecondsSettingKey,
                                   std::to_string(StageDisplayServer::kDefaultClickScrollSeconds)));
            transport_->setClickScrollDurationSeconds(restoredScrollSecs);
            transport_->setSongInfo("", "", 120, "C", "4/4");
            transport_->syncTracksAvailability(std::nullopt, {}, false, {});
            transport_->syncChordSheet(std::nullopt, "");
            transport_->syncArrangements({}, std::nullopt, true, 120, "C", "4/4", false, false, 1.0f, 1.0f);
            transport_->syncClickAndGuideChannels(audioEngine_->getClickChannel(), audioEngine_->getGuideChannel());
            if (openSetView_) {
                transport_->setSongNavigationState(openSetView_->canSelectPreviousSong(), openSetView_->canSelectNextSong());
            }
        }
        suppressSongAnnouncement_ = false;
    };
    addChildComponent(settingsView_.get());

    // Initialize transport bar
    transport_ = std::make_unique<TransportComponent>(*audioEngine_);
    {
        const int initScrollSecs = StageDisplayServer::parseScrollDurationSeconds(
            db_->getAppSetting(StageDisplayServer::kClickScrollSecondsSettingKey,
                               std::to_string(StageDisplayServer::kDefaultClickScrollSeconds)));
        transport_->setClickScrollDurationSeconds(initScrollSecs);
    }
    transport_->onPlayClicked = [this]() {
        if (!audioEngine_->isPlaying()) {
            audioEngine_->play();
        } else {
            audioEngine_->resume();
        }
    };
    transport_->onPauseClicked = [this]() {
        audioEngine_->pause();
    };
    transport_->onStopClicked = [this]() {
        audioEngine_->stop();
    };
    transport_->onPreviousSongClicked = [this]() {
        if (openSetView_) openSetView_->selectPreviousSong();
    };
    transport_->onNextSongClicked = [this]() {
        if (openSetView_) openSetView_->selectNextSong();
    };
    transport_->onSaveChangesToLibraryClicked = [this]() {
        if (openSetView_) {
            if (openSetView_->saveCurrentSongChangesToLibrary() && libraryView_) {
                libraryView_->refreshSongList();
            }
        }
    };
    transport_->onResetToDefaultsClicked = [this]() {
        if (openSetView_) {
            openSetView_->resetCurrentSongToDefaults();
        }
    };
    transport_->onTransitionChanged = [this](SongTransitionMode mode, int crossfadeBars) {
        if (openSetView_) {
            openSetView_->setCurrentSongTransition(mode, crossfadeBars);
        }
    };
    transport_->onMasterGainChanged = [this](float g) {
        audioEngine_->setMasterGain(g);
    };
    transport_->onClickGainChanged = [this](float g) {
        audioEngine_->setClickGain(g);
    };
    transport_->onGuideGainChanged = [this](float g) {
        audioEngine_->setGuideGain(g);
    };
    transport_->onClickChannelChanged = [this](int ch) {
        db_->setAppSetting("volume.channel.click_db", std::to_string(ch));
    };
    transport_->onGuideChannelChanged = [this](int ch) {
        db_->setAppSetting("volume.channel.guide_db", std::to_string(ch));
    };
    transport_->onTrackMixChanged = [this](int64_t trackId, float gain, int outputChannel, bool stereoOutput) {
        db_->updateTrackMix(trackId, gain, outputChannel, stereoOutput);
    };
    transport_->onTrackMutedChanged = [this](int64_t trackId, bool muted) {
        db_->updateTrackMuted(trackId, muted);
        if (openSetView_) {
            openSetView_->syncTrackMuted(trackId, muted);
        }
    };
    transport_->onSongClickSubdivisionsChanged = [this](int64_t songId,
                                                        std::optional<int64_t> arrangementId,
                                                        bool eighths,
                                                        bool sixteenths,
                                                        float eighthsGain,
                                                        float sixteenthsGain,
                                                        bool accent) {
        if (arrangementId.has_value()) {
            db_->updateArrangementClickSubdivisions(*arrangementId, eighths, sixteenths, eighthsGain, sixteenthsGain, accent);
        } else {
            db_->updateSongClickSubdivisions(songId, eighths, sixteenths, eighthsGain, sixteenthsGain, accent);
        }
        if (openSetView_) {
            openSetView_->syncSongClickSubdivisions(songId, arrangementId, eighths, sixteenths, eighthsGain, sixteenthsGain, accent);
        }
    };
    transport_->onArrangementChanged = [this](std::optional<int64_t> arrangementId) {
        if (openSetView_) {
            openSetView_->selectArrangementForCurrentSong(arrangementId);
        }
    };
    transport_->onSongParamsChanged = [this](std::optional<int64_t>, int tempo, const std::string& key, const std::string& timeSignature) {
        audioEngine_->setTempo(tempo);
        audioEngine_->setTimeSignature(timeSignature);
        if (openSetView_) {
            openSetView_->applySongParameters(tempo, key, timeSignature);
        }
    };
    transport_->syncClickAndGuideChannels(audioEngine_->getClickChannel(), audioEngine_->getGuideChannel());
    {
        const std::string modeStr = db_->getAppSetting("ui.live_chord_display_mode", "both");
        LiveChordDisplayMode initialMode = LiveChordDisplayMode::Both;
        if (modeStr == "lyrics") initialMode = LiveChordDisplayMode::LyricsOnly;
        else if (modeStr == "chords") initialMode = LiveChordDisplayMode::ChordsOnly;
        transport_->setLiveChordDisplayMode(initialMode);
    }
    transport_->onLiveChordDisplayModeChanged = [this](LiveChordDisplayMode mode) {
        const char* val = "both";
        if (mode == LiveChordDisplayMode::LyricsOnly) val = "lyrics";
        else if (mode == LiveChordDisplayMode::ChordsOnly) val = "chords";
        db_->setAppSetting("ui.live_chord_display_mode", val);
    };
    {
        const bool expanded = db_->getAppSetting("ui.live_lyrics_panel_expanded", "1") != "0";
        transport_->setLyricsPanelExpanded(expanded, false);
    }
    transport_->onLyricsPanelExpandedChanged = [this](bool expanded) {
        db_->setAppSetting("ui.live_lyrics_panel_expanded", expanded ? "1" : "0");
    };
    syncShortcutHints();
    updateHardwareStatusPills();
    addAndMakeVisible(transport_.get());

    // Interactive Spotlight Onboarding Tour Overlay (always sits on top when active)
    tourOverlay_ = std::make_unique<OnboardingTourOverlay>();
    tourOverlay_->onFinished = [this](bool) {
        if (db_) {
            db_->setAppSetting("ui.onboarding_tour_completed", "1");
        }
        grabKeyboardFocus();
    };
    addChildComponent(tourOverlay_.get());

    // Preload the active Live Set into the docked "Current Live Set" transport bar silently on startup
    if (openSetView_) {
        openSetView_->refreshSetlists();
        transport_->setCurrentSetName(openSetView_->getCurrentSetlistName());
    }
    switchView(ActiveView::Library);
    suppressSongAnnouncement_ = false;
    setSize(1080, 720);
    if (!headless) {
        startTimer(100); // 10 Hz for smooth Stage Display broadcast ticks; 1 Hz hardware checks every 10th tick
        if (db_ && db_->getAppSetting("ui.onboarding_tour_completed", "") != "1") {
            juce::Component::SafePointer<MainComponent> safeThis(this);
            juce::MessageManager::callAsync([safeThis]() {
                if (safeThis != nullptr) {
                    safeThis->startGuidedTour();
                }
            });
        }
    }
}

void MainComponent::playSong(const Song& song) {
    lastStageSong_ = song;
    audioEngine_->loadSong(song);
    const std::string songKey = song.id.has_value() ? std::to_string(*song.id) : song.title;
    if (!suppressSongAnnouncement_ && announceSongName_ && !song.title.empty() && songKey != lastAnnouncedSongKey_) {
        ++songAnnouncementCount_;
        audioEngine_->speakGuideText(song.title);
    }
    lastAnnouncedSongKey_ = songKey;
    transport_->setSongInfo(song.title, song.artist, song.tempo, song.key, song.timeSignature);
    transport_->syncTracksAvailability(song.id, song.tracks, audioEngine_->hasLoadedTracks(), song.sections);
    transport_->syncChordSheet(song.id, song.chordSheetPath);
    transport_->syncClickSubdivisions(song.id, song.clickEighths, song.clickSixteenths, song.clickEighthsGain, song.clickSixteenthsGain, song.clickAccent);

    int clickOnlyTempo = song.tempo;
    std::string clickOnlyKey = song.key;
    std::string clickOnlySig = song.timeSignature;
    bool clickOnlyAccent = song.clickAccent;
    bool clickOnly8 = song.clickEighths;
    bool clickOnly16 = song.clickSixteenths;
    float clickOnly8Gain = song.clickEighthsGain;
    float clickOnly16Gain = song.clickSixteenthsGain;
    if (openSetView_) {
        if (auto base = openSetView_->getClickOnlyBaselineForCurrentSong(); base.has_value()) {
            clickOnlyTempo = base->tempo;
            clickOnlyKey = base->key;
            clickOnlySig = base->timeSignature;
            clickOnlyAccent = base->clickAccent;
            clickOnly8 = base->clickEighths;
            clickOnly16 = base->clickSixteenths;
            clickOnly8Gain = base->clickEighthsGain;
            clickOnly16Gain = base->clickSixteenthsGain;
        }
    }
    transport_->syncArrangements(song.arrangements,
                                 song.activeArrangementId,
                                 song.justClickMode,
                                 clickOnlyTempo,
                                 clickOnlyKey,
                                 clickOnlySig,
                                 clickOnly8,
                                 clickOnly16,
                                 clickOnly8Gain,
                                 clickOnly16Gain,
                                 clickOnlyAccent);

    if (openSetView_) {
        const auto mode = openSetView_->getCurrentSongTransitionMode();
        const int xfBars = openSetView_->getCurrentSongCrossfadeBars();
        transport_->setTransitionConfig(mode, xfBars);
        audioEngine_->setTransitionConfig(mode, xfBars, openSetView_->canSelectNextSong());
        transport_->setCurrentSetName(openSetView_->getCurrentSetlistName());
    } else {
        transport_->setTransitionConfig(SongTransitionMode::StayInCurrentSong, 1);
        audioEngine_->setTransitionConfig(SongTransitionMode::StayInCurrentSong, 1, false);
    }
    publishStageSongSnapshot();
    publishStagePlaybackTick();
}

void MainComponent::switchView(ActiveView view) {
    if (activeView_ == ActiveView::Library && view != ActiveView::Library && libraryView_) {
        libraryView_->flushPendingAutoSave();
    }
    activeView_ = view;

    libraryView_->setVisible(activeView_ == ActiveView::Library);
    openSetView_->setVisible(activeView_ == ActiveView::OpenSet);
    settingsView_->setVisible(activeView_ == ActiveView::Settings);

    const bool prevSuppress = suppressSongAnnouncement_;
    suppressSongAnnouncement_ = true;
    if (activeView_ == ActiveView::Library) {
        libraryView_->refreshSongList();
    } else if (activeView_ == ActiveView::OpenSet) {
        transport_->syncClickAndGuideChannels(audioEngine_->getClickChannel(), audioEngine_->getGuideChannel());
        openSetView_->refreshSetlists();
        if (auto base = openSetView_->getClickOnlyBaselineForCurrentSong(); base.has_value() && base->id.has_value()) {
            if (auto freshSong = db_->loadSong(*base->id); freshSong.has_value()) {
                transport_->syncChordSheet(freshSong->id, freshSong->chordSheetPath);
                if (lastStageSong_.has_value() && lastStageSong_->id == freshSong->id) {
                    lastStageSong_->chordSheetPath = freshSong->chordSheetPath;
                }
            }
        }
        publishStageSongSnapshot();
        transport_->setSongNavigationState(openSetView_->canSelectPreviousSong(), openSetView_->canSelectNextSong());
        const auto mode = openSetView_->getCurrentSongTransitionMode();
        const int xfBars = openSetView_->getCurrentSongCrossfadeBars();
        transport_->setTransitionConfig(mode, xfBars);
        audioEngine_->setTransitionConfig(mode, xfBars, openSetView_->canSelectNextSong());
    } else if (activeView_ == ActiveView::Settings) {
        settingsView_->refreshSettings();
    }
    suppressSongAnnouncement_ = prevSuppress;

    if (activeView_ != ActiveView::Settings && controlSurface_) {
        controlSurface_->cancelMidiLearn();
        controlSurface_->cancelKeyLearn();
    }

    updateNavButtonStyles();
    resized();
}

MainComponent::~MainComponent() {
    stopTimer();
    if (stageDisplayServer_) {
        stageDisplayServer_->stop();
    }
    removeKeyListener(this);
    if (&juce::LookAndFeel::getDefaultLookAndFeel() == &theme_) {
        juce::LookAndFeel::setDefaultLookAndFeel(nullptr);
    }
}

void MainComponent::syncShortcutHints() {
    if (transport_ && controlSurface_) {
        transport_->setShortcutHints(controlSurface_->getAllShortcutHints());
    }
}

void MainComponent::publishStageSongSnapshot() {
    if (!stageDisplayServer_ || !audioEngine_ || !transport_) return;

    StageSongSnapshot snap;
    if (lastStageSong_.has_value()) {
        snap.title = lastStageSong_->title;
        snap.artist = lastStageSong_->artist;
        snap.tempo = transport_->getCurrentTempo();
        snap.key = transport_->getCurrentKey();
        snap.timeSignature = transport_->getCurrentTimeSignature();
        if (!lastStageSong_->chordSheetPath.empty()) {
            if (auto textOpt = ChordProService::readChordSheetText(lastStageSong_->chordSheetPath); textOpt.has_value()) {
                snap.rawChordProText = *textOpt;
            }
        }
    }
    if (openSetView_) {
        snap.setlistName = openSetView_->getCurrentSetlistName();
        snap.activeSetlistIndex = openSetView_->getSelectedEntryIndex();
        snap.setlist = openSetView_->getCurrentSetlistItemsSnapshot();
    }

    snap.sectionSpans = transport_->getCurrentSectionSpans();
    snap.hasStructuredTimeline = audioEngine_->isStructuredTimelineMode() && !snap.sectionSpans.empty();
    snap.totalTimelineBars = static_cast<double>(audioEngine_->getTrackBarCount());
    if (snap.totalTimelineBars <= 0.0 && !snap.sectionSpans.empty()) {
        snap.totalTimelineBars = static_cast<double>(snap.sectionSpans.back().endBar);
    }

    lastStageWaveformVersion_ = audioEngine_->getWaveformVersion();
    snap.waveformPeaks = audioEngine_->getWaveformPeaks();
    const auto layout = audioEngine_->getTimelineLayout();
    snap.waveformStartFraction = layout.waveformStartFraction;
    snap.waveformDurationFraction = layout.waveformDurationFraction;
    if (db_) {
        snap.clickScrollSeconds = StageDisplayServer::parseScrollDurationSeconds(
            db_->getAppSetting(StageDisplayServer::kClickScrollSecondsSettingKey,
                               std::to_string(StageDisplayServer::kDefaultClickScrollSeconds)));
    }

    stageDisplayServer_->publishSongSnapshot(snap);
}

void MainComponent::publishStagePlaybackTick() {
    if (!stageDisplayServer_ || !audioEngine_ || !transport_) return;
    if (!stageDisplayServer_->isRunning()) return;

    const uint64_t wfVer = audioEngine_->getWaveformVersion();
    if (wfVer != lastStageWaveformVersion_) {
        publishStageSongSnapshot();
    }

    StagePlaybackTick tick;
    tick.playing = audioEngine_->isPlaying();
    tick.paused = audioEngine_->isPaused();
    tick.totalBarsElapsed = audioEngine_->getTotalBarsElapsed();
    tick.currentBar = audioEngine_->getCurrentBar();
    tick.currentBeat = audioEngine_->getCurrentBeatInBar();
    tick.beatsPerBar = audioEngine_->getBeatsPerBar();
    tick.compoundMeter = audioEngine_->isCompoundMeter();
    tick.tempo = transport_->getCurrentTempo();
    tick.key = transport_->getCurrentKey();
    tick.timeSignature = transport_->getCurrentTimeSignature();
    tick.selectedStartSection = audioEngine_->getSelectedStartSectionIndex();
    tick.queuedSection = audioEngine_->getQueuedSectionIndex();
    tick.inSectionStartCountIn = audioEngine_->isInSectionStartCountIn();

    const bool showWaveform = audioEngine_->isStructuredTimelineMode();
    tick.banner = computeNowNextBanner(transport_->getCurrentSectionSpans(),
                                       showWaveform,
                                       tick.playing,
                                       tick.paused,
                                       tick.currentBar,
                                       audioEngine_->getTrackBarCount(),
                                       tick.queuedSection,
                                       tick.selectedStartSection,
                                       tick.inSectionStartCountIn,
                                       audioEngine_->isFadingOut(),
                                       audioEngine_->isClickLoopEnabled(),
                                       audioEngine_->isClickRestartQueued(),
                                       audioEngine_->getTransitionMode(),
                                       audioEngine_->hasNextSong());
    tick.isCountIn = tick.banner.isCountIn;

    stageDisplayServer_->publishPlaybackTick(tick);
}

void MainComponent::timerCallback() {
    publishStagePlaybackTick();

    ++timerTickCounter_;
    if (timerTickCounter_ >= 10) {
        timerTickCounter_ = 0;
        if (controlSurface_) {
            controlSurface_->checkForMidiDeviceChanges();
        }
        updateHardwareStatusPills();
        if (settingsView_ && activeView_ == ActiveView::Settings) {
            settingsView_->refreshStageDisplayStatus();
        }
    }
}

void MainComponent::updateHardwareStatusPills() {
    bool layoutNeeded = false;

    if (audioStatusPill_ && audioEngine_) {
        auto* dev = audioEngine_->getDeviceManager().getCurrentAudioDevice();
        const int ch = std::max(0, audioEngine_->getCurrentOutputChannels());
        const double sr = audioEngine_->getCurrentSampleRate();
        if (dev != nullptr) {
            juce::String devName = dev->getName();
            juce::String srLabel = (sr >= 1000.0)
                                       ? (juce::String(sr / 1000.0, (std::fmod(sr, 1000.0) < 1.0) ? 0 : 1) + "k")
                                       : juce::String(static_cast<int>(sr));
            juce::String shortName = (devName.length() > 20) ? (devName.substring(0, 18) + "..") : devName;
            juce::String pillText = shortName + " - " + srLabel;
            juce::String tip = "Audio Output: " + devName + " (" + juce::String(ch) + " ch, " +
                               juce::String(static_cast<int>(std::llround(sr))) + " Hz) - Click to open Settings";
            audioStatusPill_->setStatus(pillText, AppTheme::accentGreen, tip, false);
        } else {
            audioStatusPill_->setStatus("No Audio Device", AppTheme::warningAmber,
                                        "No active audio output device - Click to configure in Settings", true);
        }
    }

    if (midiStatusPill_ && controlSurface_) {
        const std::string sel = controlSurface_->getSelectedMidiInputIdentifier();
        if (sel.empty()) {
            midiStatusPill_->setStatus("MIDI Off", AppTheme::textMuted,
                                       "MIDI input is disabled - Click to configure in Settings", false);
        } else {
            const int activeCount = controlSurface_->getActiveMidiInputCount();
            if (activeCount > 0) {
                juce::String txt = (activeCount == 1) ? "MIDI Ready" : ("MIDI (" + juce::String(activeCount) + ")");
                midiStatusPill_->setStatus(txt, AppTheme::accentGreen,
                                           juce::String(activeCount) + (activeCount == 1 ? " MIDI controller connected" : " MIDI controllers connected") +
                                               " - Click to open Settings",
                                           false);
            } else {
                midiStatusPill_->setStatus("No MIDI", AppTheme::textMuted,
                                           "No MIDI controllers detected - Click to configure in Settings", false);
            }
        }
    }

    if (storageStatusPill_) {
        const bool isCustom = AudioAttachmentService::isUsingCustomAudioStorageRoot();
        const bool avail = AudioAttachmentService::isAudioStorageAvailable();
        const juce::String rootPath(AudioAttachmentService::getAudioStorageRoot().string());
        const bool prevWarn = storageStatusPill_->isWarning();
        if (!avail) {
            storageStatusPill_->setStatus("Drive Missing", AppTheme::warningAmber,
                                          "Audio storage drive is disconnected: " + rootPath + " - Click to open Settings", true);
        } else if (isCustom) {
            storageStatusPill_->setStatus("External Audio", AppTheme::accentGreen,
                                          "External audio storage ready: " + rootPath + " - Click to open Settings", false);
        } else {
            storageStatusPill_->setStatus("Local Audio", AppTheme::primaryBlue.brighter(0.25f),
                                          "Default local audio storage: " + rootPath + " - Click to open Settings", false);
        }
        if (prevWarn != storageStatusPill_->isWarning()) {
            layoutNeeded = true;
        }
    }

    if (stageStatusPill_) {
        const bool stageOn = stageDisplayServer_ && stageDisplayServer_->isRunning();
        const bool prevVis = stageStatusPill_->isVisible();
        if (stageOn) {
            const int clients = stageDisplayServer_->getConnectedClientCount();
            const juce::String lbl = (clients > 0)
                ? ("Stage: " + juce::String(clients))
                : "Stage On";
            const juce::String tip = "Network Stage Display running at " +
                juce::String(stageDisplayServer_->getBaseUrl()) + " (" +
                juce::String(clients) + (clients == 1 ? " viewer connected" : " viewers connected") +
                ") - Click to configure in Settings";
            stageStatusPill_->setStatus(lbl, AppTheme::tabLiveAccent.brighter(0.25f), tip, false);
        }
        if (prevVis != stageOn) {
            stageStatusPill_->setVisible(stageOn);
            layoutNeeded = true;
        }
    }

    if (layoutNeeded && getWidth() > 0 && getHeight() > 0) {
        resized();
    }
}

void MainComponent::executeControlAction(ControlAction action) {
    if (!audioEngine_) return;
    switch (action) {
        case ControlAction::PlayPause:
            if (!audioEngine_->isPlaying()) {
                audioEngine_->play();
            } else if (audioEngine_->isPaused()) {
                audioEngine_->resume();
            } else {
                audioEngine_->pause();
            }
            break;
        case ControlAction::Stop:
            audioEngine_->stop();
            break;
        case ControlAction::FadeOutStop:
            audioEngine_->fadeOutAndStop(4.0);
            break;
        case ControlAction::RepeatSection:
            if (audioEngine_->isStructuredTimelineMode()) {
                audioEngine_->toggleRepeatCurrentSection();
            } else {
                audioEngine_->toggleClickLoop();
            }
            break;
        case ControlAction::SkipBackSection:
            audioEngine_->skipSection(-1);
            break;
        case ControlAction::SkipForwardSection:
            audioEngine_->skipSection(1);
            break;
        case ControlAction::PreviousSong:
            if (activeView_ == ActiveView::OpenSet && openSetView_) {
                openSetView_->selectPreviousSong();
            }
            break;
        case ControlAction::NextSong:
            if (activeView_ == ActiveView::OpenSet && openSetView_) {
                openSetView_->selectNextSong();
            }
            break;
        case ControlAction::TapTempo:
            if (transport_) {
                transport_->triggerTapTempo();
            }
            break;
        case ControlAction::BackToStart:
            audioEngine_->toggleClickRestart();
            break;
        case ControlAction::TempoUp:
            if (transport_) transport_->nudgeTempo(1);
            break;
        case ControlAction::TempoDown:
            if (transport_) transport_->nudgeTempo(-1);
            break;
        case ControlAction::KeyUp:
            if (transport_) transport_->nudgeKey(1);
            break;
        case ControlAction::KeyDown:
            if (transport_) transport_->nudgeKey(-1);
            break;
        case ControlAction::ToggleJustClick:
            if (transport_) transport_->toggleJustClickMode();
            break;
        case ControlAction::ToggleEighths:
            if (transport_) transport_->toggleEighthsClick();
            break;
        case ControlAction::ToggleSixteenths:
            if (transport_) transport_->toggleSixteenthsClick();
            break;
        case ControlAction::CancelQueuedJump:
            audioEngine_->clearQueuedSection();
            break;
        case ControlAction::CycleTransitionMode:
            if (transport_) transport_->cycleTransitionMode();
            break;
        case ControlAction::ResetToDefaults:
            if (openSetView_) openSetView_->resetCurrentSongToDefaults();
            break;
        case ControlAction::JumpSection1:
        case ControlAction::JumpSection2:
        case ControlAction::JumpSection3:
        case ControlAction::JumpSection4:
        case ControlAction::JumpSection5:
        case ControlAction::JumpSection6:
        case ControlAction::JumpSection7:
        case ControlAction::JumpSection8: {
            const int secIdx = static_cast<int>(action) - static_cast<int>(ControlAction::JumpSection1);
            audioEngine_->selectOrQueueSection(secIdx);
            break;
        }
        case ControlAction::MuteClick:
            if (transport_) transport_->toggleClickMute();
            break;
        case ControlAction::SoloClick:
            if (transport_) transport_->toggleClickSolo();
            break;
        case ControlAction::MuteGuide:
            if (transport_) transport_->toggleGuideMute();
            break;
        case ControlAction::SoloGuide:
            if (transport_) transport_->toggleGuideSolo();
            break;
        case ControlAction::ClearAllSolos:
            if (transport_) transport_->clearAllSolos();
            break;
        case ControlAction::MuteTrack1:
        case ControlAction::MuteTrack2:
        case ControlAction::MuteTrack3:
        case ControlAction::MuteTrack4:
        case ControlAction::MuteTrack5:
        case ControlAction::MuteTrack6: {
            const int trackIdx = static_cast<int>(action) - static_cast<int>(ControlAction::MuteTrack1);
            if (transport_) transport_->toggleTrackMute(trackIdx);
            break;
        }
        case ControlAction::SoloTrack1:
        case ControlAction::SoloTrack2:
        case ControlAction::SoloTrack3:
        case ControlAction::SoloTrack4:
        case ControlAction::SoloTrack5:
        case ControlAction::SoloTrack6: {
            const int trackIdx = static_cast<int>(action) - static_cast<int>(ControlAction::SoloTrack1);
            if (transport_) transport_->toggleTrackSolo(trackIdx);
            break;
        }
        case ControlAction::VolumeMaster:
        case ControlAction::VolumeClick:
        case ControlAction::VolumeGuide:
        case ControlAction::VolumeTrack1:
        case ControlAction::VolumeTrack2:
        case ControlAction::VolumeTrack3:
        case ControlAction::VolumeTrack4:
        case ControlAction::VolumeTrack5:
        case ControlAction::VolumeTrack6:
        case ControlAction::Count:
        default:
            break;
    }
}

void MainComponent::executeContinuousControl(ControlAction action, float normalizedValue) {
    if (!transport_) return;
    switch (action) {
        case ControlAction::VolumeMaster:
            transport_->setMasterVolumeNormalized(normalizedValue);
            break;
        case ControlAction::VolumeClick:
            transport_->setClickVolumeNormalized(normalizedValue);
            break;
        case ControlAction::VolumeGuide:
            transport_->setGuideVolumeNormalized(normalizedValue);
            break;
        case ControlAction::VolumeTrack1:
        case ControlAction::VolumeTrack2:
        case ControlAction::VolumeTrack3:
        case ControlAction::VolumeTrack4:
        case ControlAction::VolumeTrack5:
        case ControlAction::VolumeTrack6: {
            const int trackIdx = static_cast<int>(action) - static_cast<int>(ControlAction::VolumeTrack1);
            transport_->setTrackVolumeNormalized(trackIdx, normalizedValue);
            break;
        }
        default:
            break;
    }
}

bool MainComponent::keyPressed(const juce::KeyPress& key, juce::Component*) {
    if (tourOverlay_ && tourOverlay_->isActive()) {
        return tourOverlay_->keyPressed(key);
    }

    if (key == juce::KeyPress::F1Key ||
        key == juce::KeyPress('/', juce::ModifierKeys::commandModifier, 0)) {
        openHelpDialog();
        return true;
    }

    if (!controlSurface_) {
        return false;
    }

    // Key Learn mode: capture ANY key (including Esc) to assign; user clicks Cancel button to abort
    if (auto learningKey = controlSurface_->getLearningKeyAction(); learningKey.has_value()) {
        if (auto kb = KeyBinding::fromKeyPress(key); kb.has_value()) {
            controlSurface_->setKeyBinding(*learningKey, *kb);
            if (settingsView_) settingsView_->refreshSettings();
            syncShortcutHints();
            return true;
        }
        return false;
    }

    if (controlSurface_->getLearningAction().has_value()) {
        return false;
    }

    if (!controlSurface_->isKeyboardShortcutsEnabled()) {
        return false;
    }
    if (juce::ModalComponentManager::getInstance()->getNumModalComponents() > 0) {
        return false;
    }
    if (auto* focused = juce::Component::getCurrentlyFocusedComponent()) {
        if (dynamic_cast<juce::TextEditor*>(focused) != nullptr) {
            return false;
        }
    }

    const bool allowSongNav = (activeView_ == ActiveView::OpenSet);
    if (auto matched = controlSurface_->matchKeyPress(key, allowSongNav); matched.has_value()) {
        executeControlAction(*matched);
        return true;
    }
    return false;
}

void MainComponent::updateNavButtonStyles() {
    if (navLibraryButton_) navLibraryButton_->setActive(activeView_ == ActiveView::Library);
    if (navOpenSetButton_) navOpenSetButton_->setActive(activeView_ == ActiveView::OpenSet);
    if (navSettingsButton_) navSettingsButton_->setActive(activeView_ == ActiveView::Settings);
    repaint();
}

void MainComponent::paint(juce::Graphics& g) {
    const NavTabButton* activeTab = navLibraryButton_.get();
    if (activeView_ == ActiveView::OpenSet) activeTab = navOpenSetButton_.get();
    else if (activeView_ == ActiveView::Settings) activeTab = navSettingsButton_.get();

    const juce::Colour activePageBg = activeTab ? activeTab->getPageBackgroundColour() : AppTheme::bgDark;
    const juce::Colour activeAccent = activeTab ? activeTab->getAccentColour() : AppTheme::primaryBlue;

    // Fill page region with active page color and top header strip with recessed dark tone
    g.fillAll(activePageBg);
    g.setColour(AppTheme::headerBg);
    g.fillRect(0, 0, getWidth(), 60);

    if (brandIcon_.isValid() && !brandIconBounds_.isEmpty()) {
        g.setImageResamplingQuality(juce::Graphics::highResamplingQuality);
        g.drawImage(brandIcon_, brandIconBounds_.toFloat(), juce::RectanglePlacement::centred);
    }

    // Horizontal seam below header bar, broken under the active tab so the tab attaches seamlessly to the page
    g.setColour(AppTheme::borderCol.interpolatedWith(activeAccent, 0.45f));
    const float seamY = 59.5f;
    if (activeTab && !activeTab->getBounds().isEmpty()) {
        const float tabLeft = static_cast<float>(activeTab->getX()) + 0.5f;
        const float tabRight = static_cast<float>(activeTab->getRight()) - 0.5f;
        if (tabLeft > 0.0f) {
            g.drawLine(0.0f, seamY, tabLeft, seamY, 1.0f);
        }
        if (tabRight < static_cast<float>(getWidth())) {
            g.drawLine(tabRight, seamY, static_cast<float>(getWidth()), seamY, 1.0f);
        }
    } else {
        g.drawLine(0.0f, seamY, static_cast<float>(getWidth()), seamY, 1.0f);
    }
}

void MainComponent::resized() {
    auto area = getLocalBounds();

    // Top Navigation Bar (height 60 to accommodate large borderless brand logo & attached tabs cleanly)
    auto headerArea = area.removeFromTop(60);
    auto topBar = headerArea.reduced(12, 4);
    auto navHeight = [](juce::Rectangle<int> slot) {
        return slot.withSizeKeepingCentre(slot.getWidth(), 32);
    };

    relaunchButton_.setBounds(navHeight(topBar.removeFromRight(85)));
    topBar.removeFromRight(8);
    helpButton_.setBounds(navHeight(topBar.removeFromRight(34)));
    topBar.removeFromRight(10);

    brandIconBounds_ = topBar.removeFromLeft(52);
    topBar.removeFromLeft(8);
    brandLabel_.setBounds(navHeight(topBar.removeFromLeft(90)));
    topBar.removeFromLeft(16);

    // Attached tabs sit flush against the bottom of the 60px header bar
    const int tabH = 42;
    const int tabY = headerArea.getBottom() - tabH;
    const int tabW = 122;
    const int tabGap = 4;
    int tabX = topBar.getX();

    if (navLibraryButton_) {
        navLibraryButton_->setBounds(tabX, tabY, tabW, tabH);
        tabX += tabW + tabGap;
    }
    if (navOpenSetButton_) {
        navOpenSetButton_->setBounds(tabX, tabY, tabW, tabH);
        tabX += tabW + tabGap;
    }
    if (navSettingsButton_) {
        navSettingsButton_->setBounds(tabX, tabY, tabW, tabH);
        tabX += tabW;
    }

    // Live Hardware Status Pills right-aligned between Settings tab and Help button
    const int pillsMinX = tabX + 14;
    const int pillsMaxX = helpButton_.getX() - 10;
    const int pillH = 24;
    const int pillY = (headerArea.getHeight() - pillH) / 2;
    const int pillGap = 6;
    int pillRightX = pillsMaxX;

    // Layout pills from right to left, prioritizing warning pills & keeping zero overlap on narrow windows
    auto tryPlacePill = [&](HardwareStatusPill* pill, int maxW) {
        if (!pill) return;
        const int w = pill->getIdealWidth(maxW);
        if (pillRightX - w >= pillsMinX) {
            pill->setVisible(true);
            pill->setBounds(pillRightX - w, pillY, w, pillH);
            pillRightX -= (w + pillGap);
        } else {
            pill->setVisible(false);
        }
    };

    if (stageStatusPill_ && stageDisplayServer_ && stageDisplayServer_->isRunning()) {
        tryPlacePill(stageStatusPill_.get(), 92);
    } else if (stageStatusPill_) {
        stageStatusPill_->setVisible(false);
    }

    if (storageStatusPill_ && storageStatusPill_->isWarning()) {
        tryPlacePill(storageStatusPill_.get(), 132);
        tryPlacePill(audioStatusPill_.get(), 200);
        tryPlacePill(midiStatusPill_.get(), 110);
    } else {
        tryPlacePill(storageStatusPill_.get(), 126);
        tryPlacePill(midiStatusPill_.get(), 108);
        tryPlacePill(audioStatusPill_.get(), 204);
    }

    if (activeView_ == ActiveView::OpenSet) {
        openSetView_->setBounds(area);
        transport_->setLayoutMode(TransportComponent::LayoutMode::ExpandedPanel);
        auto transportBounds = openSetView_->getTransportArea().translated(openSetView_->getX(), openSetView_->getY());
        transport_->setBounds(transportBounds);
        transport_->toFront(false);
    } else {
        // Bottom Transport Bar (height 96 for "CURRENT LIVE SET" header + transport controls)
        auto transportArea = area.removeFromBottom(96);
        transport_->setLayoutMode(TransportComponent::LayoutMode::DockedBar);
        transport_->setBounds(transportArea);

        // Main view content area
        if (libraryView_->isVisible()) libraryView_->setBounds(area);
        if (settingsView_->isVisible()) settingsView_->setBounds(area);
    }

    if (tourOverlay_) {
        tourOverlay_->setBounds(getLocalBounds());
        if (tourOverlay_->isActive()) {
            tourOverlay_->toFront(false);
        }
    }
}

void MainComponent::openHelpDialog() {
    if (tourOverlay_ && tourOverlay_->isActive()) {
        tourOverlay_->stop(false);
    }
    juce::Component::SafePointer<MainComponent> safeThis(this);
    auto* content = new HelpDialogComponent(
        controlSurface_.get(),
        stageDisplayServer_.get(),
        [safeThis]() {
            if (safeThis != nullptr) {
                safeThis->startGuidedTour();
            }
        },
        [safeThis]() {
            if (safeThis != nullptr) {
                safeThis->openPrintableGuide();
            }
        });

    juce::DialogWindow::LaunchOptions opts;
    opts.content.setOwned(content);
    opts.dialogTitle = "Tracks User Guide & Shortcuts";
    opts.dialogBackgroundColour = AppTheme::bgDark;
    opts.escapeKeyTriggersCloseButton = true;
    opts.useNativeTitleBar = true;
    opts.resizable = true;
    opts.componentToCentreAround = this;
    opts.launchAsync();
}

void MainComponent::openPrintableGuide() {
    if (stageDisplayServer_ && stageDisplayServer_->isRunning()) {
        juce::URL(juce::String(stageDisplayServer_->getHelpUrl())).launchInDefaultBrowser();
        return;
    }
    auto outFile = juce::File::getSpecialLocation(juce::File::tempDirectory)
                       .getChildFile("tracks_user_guide.html");
    if (outFile.replaceWithData(BinaryData::user_guide_html, BinaryData::user_guide_htmlSize)) {
        juce::URL(outFile).launchInDefaultBrowser();
    }
}

void MainComponent::startGuidedTour() {
    if (!tourOverlay_) return;

    std::vector<OnboardingTourOverlay::TourStep> steps;

    steps.push_back({
        "Welcome to Tracks",
        "Tracks is organized around three main tabs at the top: Song Library for preparing songs & charts, "
        "Play Live for running sets on stage, and Settings for audio devices, Stage Display, MIDI, and backups.",
        "Use Next / Back (or your arrow keys) to walk through each area, or press Esc to skip anytime.",
        AppTheme::primaryBlue,
        [this]() { switchView(ActiveView::Library); },
        [this]() {
            if (navLibraryButton_ && navSettingsButton_) {
                return navLibraryButton_->getBounds().getUnion(navSettingsButton_->getBounds());
            }
            return juce::Rectangle<int>(160, 12, 380, 46);
        }
    });

    steps.push_back({
        "Your Song Library",
        "Every song you create lives here. Use the search bar to filter by multiple words (title, artist, or key), "
        "or click + New Song to start a new track. Everything auto-saves automatically - no manual Save button needed.",
        "You can also click Add to Set directly from a song in your library.",
        AppTheme::tabLibraryAccent,
        [this]() { switchView(ActiveView::Library); },
        [this]() {
            auto b = libraryView_ ? libraryView_->getBounds() : getLocalBounds().withTrimmedTop(60).withTrimmedBottom(96);
            return b.withWidth(std::max(220, static_cast<int>(b.getWidth() * 0.28f)));
        }
    });

    steps.push_back({
        "Arrangements, Sections, Beat Grid & ChordPro",
        "Configure Tempo, Key, Time Signature, ChordPro charts, and one or more Arrangements here. "
        "Each arrangement can hold WAV/FLAC/MP3/M4A stems, YouTube/local AI stems, or click-only Track Sections (including auto-looping Pre Song), Tempo Maps, and a visual Beat Grid anchor.",
        "Click From ChordPro inside the Arrangement editor to suggest Track Sections automatically from your chart.",
        AppTheme::tabLibraryAccent,
        [this]() { switchView(ActiveView::Library); },
        [this]() {
            auto b = libraryView_ ? libraryView_->getBounds() : getLocalBounds().withTrimmedTop(60).withTrimmedBottom(96);
            const int leftW = std::max(220, static_cast<int>(b.getWidth() * 0.28f));
            return b.withTrimmedLeft(leftW);
        }
    });

    steps.push_back({
        "Play Live - Your Setlist Sidebar",
        "Create, duplicate, and schedule sets here. Use the searchable Add song to set... bar at the bottom to add songs "
        "without interrupting playback, and drag songs up or down to reorder your set.",
        "Live BPM, Key, or Time Signature overrides show an amber * in the setlist without altering your Library defaults.",
        AppTheme::tabLiveAccent,
        [this]() { switchView(ActiveView::OpenSet); },
        [this]() {
            auto b = openSetView_ ? openSetView_->getBounds() : getLocalBounds().withTrimmedTop(60);
            return b.withWidth(std::max(230, static_cast<int>(b.getWidth() * 0.25f)));
        }
    });

    steps.push_back({
        "Interactive Timeline, Transport & Pre Song",
        "Click any section on the waveform while stopped to start there with a 1-bar count-in, or click during playback to queue a seamless jump or repeat. "
        "Songs starting with Pre Song loop automatically until you toggle Repeat/Loop off (R).",
        "Use At end to set Stay, Cue next, Autoplay, or 1-4 bar Crossfade transitions between songs.",
        AppTheme::tabLiveAccent,
        [this]() { switchView(ActiveView::OpenSet); },
        [this]() {
            auto b = transport_ ? transport_->getBounds() : getLocalBounds().withTrimmedTop(60);
            return b.withHeight(std::min(220, std::max(140, static_cast<int>(b.getHeight() * 0.36f))));
        }
    });

    steps.push_back({
        "Live Mixer, Click Accent & Lyrics Panel",
        "Mix Master, Click (with Accent, 8ths, and 16ths toggles), Guide, and individual stems, and click the channel button under any fader to route outputs. "
        "Click the vertical LYRICS tab on the right edge to expand or collapse scrolling live lyrics and chords.",
        "Scroll-wheel is disabled on live faders so you never bump a level by accident on stage.",
        AppTheme::tabLiveAccent,
        [this]() { switchView(ActiveView::OpenSet); },
        [this]() {
            auto b = transport_ ? transport_->getBounds() : getLocalBounds().withTrimmedTop(60);
            const int topH = std::min(220, std::max(140, static_cast<int>(b.getHeight() * 0.36f)));
            return b.withTrimmedTop(topH);
        }
    });

    steps.push_back({
        "Audio, Stage Display QR, MIDI & Backups",
        "Pick your Audio Device, Click & Guide voice packs, offline neural song announcements, external FLAC stem storage, and .zip backups here. "
        "Turn on Stage Display to show a scannable QR code (/views) so band members can view lyrics & chords on any tablet or phone.",
        "Use MIDI Learn & Keyboard Shortcuts in Settings for hands-free footswitch or controller operation.",
        AppTheme::tabSettingsAccent,
        [this]() { switchView(ActiveView::Settings); },
        [this]() {
            return settingsView_ ? settingsView_->getBounds().reduced(12)
                                 : getLocalBounds().withTrimmedTop(60).withTrimmedBottom(96).reduced(12);
        }
    });

    steps.push_back({
        "Help & Shortcuts Anytime",
        "Click this ? button (or press F1 / Cmd+/) anytime to open the searchable User Guide, view your active Keyboard & MIDI bindings, "
        "open the printable manual (also hosted at /help on Stage Display), or replay this tour.",
        "You're all set - enjoy running live with Tracks!",
        AppTheme::accentGreen,
        [this]() { switchView(ActiveView::Library); },
        [this]() { return helpButton_.getBounds().expanded(3); }
    });

    tourOverlay_->setSteps(std::move(steps));
    tourOverlay_->setBounds(getLocalBounds());
    tourOverlay_->start();
}

void MainComponent::relaunchApp() {
    auto appFile = juce::File::getSpecialLocation(juce::File::currentExecutableFile);
    auto bundle = appFile.getParentDirectory().getParentDirectory().getParentDirectory();
    juce::String targetPath = (bundle.hasFileExtension(".app") && bundle.isDirectory())
                                  ? bundle.getFullPathName()
                                  : appFile.getFullPathName();

    juce::String cmd = "/bin/sh -c 'sleep 0.2; open -n \"" + targetPath + "\"' &";
    std::system(cmd.toRawUTF8());

    juce::JUCEApplication::getInstance()->systemRequestedQuit();
}

} // namespace tracks
