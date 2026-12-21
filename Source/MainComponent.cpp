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
            g.setFont(juce::Font(juce::FontOptions(13.0f, juce::Font::bold)));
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

            g.setFont(juce::Font(juce::FontOptions(12.5f, juce::Font::bold)));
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
        const juce::Font f(juce::FontOptions(11.0f, juce::Font::bold));
        const int textW = juce::GlyphArrangement::getStringWidthInt(f, label_);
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
        g.setFont(juce::Font(juce::FontOptions(11.0f, juce::Font::bold)));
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

    // Database path: locate song_library.sqlite3 in project root (or override in tests).
    // Automatically migrate legacy tracks_library.sqlite3 & uploaded_tracks/ on first launch.
    const auto projectRoot = AudioAttachmentService::getProjectRoot();
    std::string dbPath = dbPathOverride;
    if (dbPath.empty()) {
        const auto newDbPath = projectRoot / "song_library.sqlite3";
        const auto legacyDbPath = projectRoot / "tracks_library.sqlite3";
        DatabaseService::migrateLegacyDatabaseFile(legacyDbPath.string(), newDbPath.string());

        std::error_code ec;
        const auto newAudioDir = projectRoot / "audio_tracks";
        const auto legacyAudioDir = projectRoot / "uploaded_tracks";
        if (!std::filesystem::exists(newAudioDir, ec) && std::filesystem::exists(legacyAudioDir, ec)) {
            std::filesystem::rename(legacyAudioDir, newAudioDir, ec);
        }

        dbPath = newDbPath.string();
    }
    db_ = std::make_unique<DatabaseService>(dbPath);
    db_->ensureSchema();

    // Configure chord sheets storage location before any chord sheet migration or view load
    {
        const std::string savedChordSheetsRoot = db_->getAppSetting(ChordProService::kChordSheetsStorageRootSettingKey, "");
        ChordProService::setChordSheetsRootOverride(savedChordSheetsRoot.empty()
                                                        ? std::filesystem::path()
                                                        : std::filesystem::path(savedChordSheetsRoot));
    }

    // One-time safe migration: flatten any legacy subfolder/non-.txt chord sheets into
    // chord_sheets/<Sanitized_Title>_<Version>.txt directly under chord_sheets/.
    if (dbPathOverride.empty()) {
        for (const auto& song : db_->listSongs()) {
            if (!song.id.has_value()) continue;
            for (const auto& cs : song.chordSheets) {
                if (!cs.id.has_value() || cs.filePath.empty()) continue;
                const std::string generic = std::filesystem::path(cs.filePath).generic_string();
                const std::string ext = std::filesystem::path(generic).extension().string();
                const bool needsFlatOrTxt = (generic.find('/') != std::string::npos) ||
                                            (ext != ".txt" && ext != ".TXT");
                if (!needsFlatOrTxt) continue;
                const std::string effTitle = !cs.name.empty() ? cs.name : song.title;
                const std::string effVer = !cs.version.empty() ? cs.version : "v1";
                if (auto migrated = ChordProService::renameChordSheetFile(cs.filePath, effTitle, effVer);
                    migrated.has_value() && *migrated != cs.filePath) {
                    db_->updateSongChordSheet(*song.id, *cs.id, effTitle, *migrated, effVer);
                }
            }
        }
    }

    // Configure audio storage location before constructing audio engine or views
    std::string savedAudioRoot = db_->getAppSetting(AudioAttachmentService::kAudioStorageRootSettingKey, "");
    if (!savedAudioRoot.empty() && dbPathOverride.empty()) {
        std::error_code ec;
        const auto savedPath = std::filesystem::path(savedAudioRoot).lexically_normal();
        const auto legacyAudioDir = (projectRoot / "uploaded_tracks").lexically_normal();
        const auto newAudioDir = (projectRoot / "audio_tracks").lexically_normal();
        if (savedPath == legacyAudioDir && !std::filesystem::exists(savedPath, ec) &&
            std::filesystem::exists(newAudioDir, ec)) {
            savedAudioRoot.clear();
            db_->setAppSetting(AudioAttachmentService::kAudioStorageRootSettingKey, "");
        }
    }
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
    audioEngine_->onRevertedToClickLoop = [this](int lockedBpm, const std::string& lockedTimeSig) {
        if (transport_) {
            transport_->applyLiveRevertToClickLoop(lockedBpm, lockedTimeSig);
        }
        publishStageSongSnapshot();
        publishStagePlaybackTick();
    };
    audioEngine_->onAudioDeviceChanged = [this]() {
        if (settingsView_) {
            settingsView_->refreshAudioDeviceState();
        }
        reapplyActiveSongRoutingForChannelCount(audioEngine_->getCurrentOutputChannels());
        updateHardwareStatusPills();
    };
    if (!headless) {
        const std::string outputMode = db_->getAppSetting("audio.output_mode", "system_default");
        const std::string savedDev = db_->getAppSetting("audio.device", "");
        if (outputMode == "manual" && !savedDev.empty() && savedDev != AudioEngine::kSystemDefaultDeviceId) {
            audioEngine_->selectOutputDevice(savedDev);
        } else {
            audioEngine_->setFollowSystemDefaultOutput(true);
        }
    }
    {
        const std::string exclVal = db_->getAppSetting("audio.exclusive_output", "0");
        const bool exclOn = (exclVal == "1" || exclVal == "true");
        if (exclOn) {
            audioEngine_->setExclusiveOutputEnabled(true);
        }
    }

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

    // Outgoing MIDI Clock & Per-Section MIDI Cues service
    midiOutput_ = std::make_unique<MidiOutputService>(*db_, !headless);
    midiOutput_->onMidiOutputsChanged = [this]() {
        if (settingsView_) settingsView_->refreshMidiDeviceState();
        updateHardwareStatusPills();
    };
    audioEngine_->setMidiOutputService(midiOutput_.get());

    // Brand Wordmark
    brandWordmark_ = juce::ImageCache::getFromMemory(BinaryData::MDinaboxWordmark_png, BinaryData::MDinaboxWordmark_pngSize);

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

    auto setupStatusPill = [this](std::unique_ptr<HardwareStatusPill>& pill,
                                  const juce::String& name,
                                  SettingsView::SettingsTab targetTab) {
        pill = std::make_unique<HardwareStatusPill>(name);
        pill->onClick = [this, targetTab]() {
            switchView(ActiveView::Settings);
            if (settingsView_) {
                settingsView_->selectTab(targetTab);
            }
        };
        addAndMakeVisible(pill.get());
    };
    setupStatusPill(audioStatusPill_, "Audio Status", SettingsView::SettingsTab::Audio);
    setupStatusPill(midiStatusPill_, "MIDI Status", SettingsView::SettingsTab::MidiAndShortcuts);
    setupStatusPill(storageStatusPill_, "Storage Status", SettingsView::SettingsTab::StorageAndBackup);
    setupStatusPill(stageStatusPill_, "Stage Display", SettingsView::SettingsTab::StageDisplay);
    stageStatusPill_->setVisible(false);

    // Initialize Network Stage Display server (LAN read-only views & printable /help manual)
    stageDisplayServer_ = std::make_unique<StageDisplayServer>();
    stageDisplayServer_->setHtmlDocument(std::string(BinaryData::stage_html, BinaryData::stage_htmlSize));
    stageDisplayServer_->setHelpHtmlDocument(std::string(BinaryData::user_guide_html, BinaryData::user_guide_htmlSize));
    {
        const std::string savedPresetsJson = db_->getAppSetting(StageDisplayServer::kPresetsSettingKey, "");
        auto loadedPresets = StageDisplayServer::parsePresetsFromJson(savedPresetsJson);
        const std::string migratedSheets = db_->getAppSetting("stage_display.migrated_sheets_preset", "0");
        if (!savedPresetsJson.empty() && migratedSheets != "1") {
            const bool hasSheetPreset = std::any_of(
                loadedPresets.begin(), loadedPresets.end(),
                [](const StageViewPreset& p) { return p.sheetMode || p.id == "sheets"; });
            if (!hasSheetPreset) {
                auto insertPos = loadedPresets.end();
                for (auto it = loadedPresets.begin(); it != loadedPresets.end(); ++it) {
                    if (it->id == "chords") {
                        insertPos = std::next(it);
                        break;
                    }
                }
                loadedPresets.insert(insertPos, makeDefaultChordSheetsPreset());
                db_->setAppSetting(StageDisplayServer::kPresetsSettingKey,
                                   serializeStageViewPresetsToJson(loadedPresets));
            }
            db_->setAppSetting("stage_display.migrated_sheets_preset", "1");
        }
        const std::string migratedRemote = db_->getAppSetting("stage_display.migrated_remote_preset", "0");
        if (!savedPresetsJson.empty() && migratedRemote != "1") {
            const bool hasRemotePreset = std::any_of(
                loadedPresets.begin(), loadedPresets.end(),
                [](const StageViewPreset& p) { return p.allowRemoteControl || p.id == "remote"; });
            if (!hasRemotePreset) {
                loadedPresets.push_back(makeDefaultMdRemotePreset());
                db_->setAppSetting(StageDisplayServer::kPresetsSettingKey,
                                   serializeStageViewPresetsToJson(loadedPresets));
            }
            db_->setAppSetting("stage_display.migrated_remote_preset", "1");
        }
        stageDisplayServer_->setPresets(loadedPresets);
        const bool remoteEnabled = (db_->getAppSetting(StageDisplayServer::kRemoteEnabledSettingKey, "0") == "1");
        const std::string remotePin = db_->getAppSetting(StageDisplayServer::kRemotePinSettingKey, "");
        stageDisplayServer_->setRemoteControlConfig(remoteEnabled, remotePin);
    }
    {
        juce::Component::SafePointer<MainComponent> safeThis(this);
        stageDisplayServer_->onRemoteCommand = [safeThis](const StageRemoteCommand& cmd) {
            juce::MessageManager::callAsync([safeThis, cmd]() {
                if (safeThis == nullptr || !safeThis->audioEngine_ || !safeThis->transport_) return;
                const auto& a = cmd.action;
                bool refreshSong = false;
                if (a == "play_pause") {
                    safeThis->executeControlAction(ControlAction::PlayPause);
                } else if (a == "stop") {
                    safeThis->executeControlAction(ControlAction::Stop);
                } else if (a == "fade_out") {
                    safeThis->executeControlAction(ControlAction::FadeOutStop);
                } else if (a == "repeat") {
                    safeThis->executeControlAction(ControlAction::RepeatSection);
                } else if (a == "go_to_click") {
                    safeThis->executeControlAction(ControlAction::GoToClick);
                } else if (a == "back_to_start") {
                    safeThis->audioEngine_->toggleClickRestart();
                } else if (a == "prev_song") {
                    if (safeThis->openSetView_) safeThis->openSetView_->selectPreviousSong();
                    refreshSong = true;
                } else if (a == "next_song") {
                    if (safeThis->openSetView_) safeThis->openSetView_->selectNextSong();
                    refreshSong = true;
                } else if (a == "select_song") {
                    if (safeThis->openSetView_) safeThis->openSetView_->selectEntryAt(cmd.index);
                    refreshSong = true;
                } else if (a == "skip_section") {
                    safeThis->audioEngine_->skipSection(cmd.delta);
                } else if (a == "select_section") {
                    safeThis->audioEngine_->selectOrQueueSection(cmd.index);
                } else if (a == "nudge_tempo") {
                    safeThis->transport_->nudgeTempo(cmd.delta);
                    refreshSong = true;
                } else if (a == "nudge_key") {
                    safeThis->transport_->nudgeKey(cmd.delta);
                    refreshSong = true;
                } else if (a == "set_master_vol") {
                    safeThis->transport_->setMasterVolumeNormalized(cmd.value);
                } else if (a == "set_click_vol") {
                    safeThis->transport_->setClickVolumeNormalized(cmd.value);
                } else if (a == "set_guide_vol") {
                    safeThis->transport_->setGuideVolumeNormalized(cmd.value);
                } else if (a == "toggle_click_mute") {
                    safeThis->transport_->toggleClickMute();
                } else if (a == "toggle_guide_mute") {
                    safeThis->transport_->toggleGuideMute();
                }
                if (refreshSong) {
                    safeThis->publishStageSongSnapshot();
                }
                safeThis->publishStagePlaybackTick();
            });
        };
    }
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
    openSetView_->onChordSheetSelectedForCurrentSong = [this](const Song& song) {
        if (lastStageSong_.has_value() && lastStageSong_->id == song.id) {
            lastStageSong_->activeChordSheetId = song.activeChordSheetId;
            lastStageSong_->chordSheetPath = song.chordSheetPath;
            lastStageSong_->chordSheets = song.chordSheets;
        }
        if (transport_) {
            transport_->syncChordSheet(song.id, song.chordSheetPath, song.activeChordFlow);
            transport_->syncChordSheetOptions(song.chordSheets, song.activeChordSheetId);
        }
        publishStageSongSnapshot();
    };
    openSetView_->onNotesUpdatedForCurrentSong = [this](const std::string& newNotes) {
        if (lastStageSong_.has_value()) {
            lastStageSong_->notes = newNotes;
        }
        publishStageSongSnapshot();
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
                                             song.getEffectivePlaybackMode(),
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
        if (transport_ && lastStageSong_.has_value()) {
            transport_->syncChordSheet(lastStageSong_->id, lastStageSong_->chordSheetPath, lastStageSong_->activeChordFlow);
        }
        publishStageSongSnapshot();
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
        if (midiOutput_) midiOutput_->reloadFromDatabase();
        syncShortcutHints();
        updateHardwareStatusPills();
        const std::string restoredAnnounce = db_->getAppSetting("audio.announce_song_name", "1");
        announceSongName_ = (restoredAnnounce != "0" && restoredAnnounce != "false");
        if (stageDisplayServer_) {
            stageDisplayServer_->setPresets(
                StageDisplayServer::parsePresetsFromJson(db_->getAppSetting(StageDisplayServer::kPresetsSettingKey, "")));
            stageDisplayServer_->setRemoteControlConfig(
                db_->getAppSetting(StageDisplayServer::kRemoteEnabledSettingKey, "0") == "1",
                db_->getAppSetting(StageDisplayServer::kRemotePinSettingKey, ""));
        }
        if (libraryView_) libraryView_->reloadAfterImport();
        if (openSetView_) openSetView_->refreshSetlists();
        if (settingsView_) settingsView_->refreshSettings();
        if (transport_) {
            const int restoredScrollSecs = StageDisplayServer::parseScrollDurationSeconds(
                db_->getAppSetting(StageDisplayServer::kClickScrollSecondsSettingKey,
                                   std::to_string(StageDisplayServer::kDefaultClickScrollSeconds)));
            transport_->setClickScrollDurationSeconds(restoredScrollSecs);
            if (audioEngine_) audioEngine_->invalidateCustomPadCache();
            auto& pad = transport_->getAmbientPadPanel();
            pad.refreshCustomPadPacks();
            const std::string restoredCustomPad = db_->getAppSetting("audio.pad_custom_pack_id", "");
            if (!restoredCustomPad.empty()) {
                pad.setPadCustomPack(restoredCustomPad, false, false);
            }
            transport_->setSongInfo("", "", 120, "C", "4/4");
            transport_->syncTracksAvailability(std::nullopt, {}, false, {});
            transport_->syncChordSheet(std::nullopt, "");
            transport_->syncChordSheetOptions({}, std::nullopt);
            transport_->syncSetNotes("", "", false);
            transport_->syncArrangements({}, std::nullopt, PlaybackMode::ClickLoop, 120, "C", "4/4", false, false, 1.0f, 1.0f);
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
        const int chCount = std::max(1, audioEngine_->getCurrentOutputChannels());
        if (lastStageSong_.has_value() && lastStageSong_->id.has_value()) {
            db_->saveSongClickGuideRouting(*lastStageSong_->id, chCount, ch, audioEngine_->getGuideChannel());
        }
        db_->setAppSetting("volume.channel.click_db", std::to_string(ch));
    };
    transport_->onGuideChannelChanged = [this](int ch) {
        const int chCount = std::max(1, audioEngine_->getCurrentOutputChannels());
        if (lastStageSong_.has_value() && lastStageSong_->id.has_value()) {
            db_->saveSongClickGuideRouting(*lastStageSong_->id, chCount, audioEngine_->getClickChannel(), ch);
        }
        db_->setAppSetting("volume.channel.guide_db", std::to_string(ch));
    };
    transport_->onTrackGainChanged = [this](int64_t trackId, float gain) {
        if (trackId > 0) {
            db_->updateTrackGain(trackId, gain);
            if (openSetView_) {
                openSetView_->syncTrackGain(trackId, gain);
            }
        }
        if (lastStageSong_.has_value()) {
            for (auto& t : lastStageSong_->tracks) {
                if (trackId > 0 && t.id.has_value() && *t.id == trackId) {
                    t.gain = gain;
                }
            }
        }
    };
    transport_->onTrackChannelChanged = [this](int64_t trackId, const SongTrack& track, int outputChannel, bool stereoOutput) {
        const int chCount = std::max(1, audioEngine_->getCurrentOutputChannels());
        if (lastStageSong_.has_value() && lastStageSong_->id.has_value()) {
            const int64_t arrId = lastStageSong_->activeArrangementId.value_or(0);
            const std::string key = DatabaseService::makeTrackRoutingKey(track);
            db_->saveTrackChannelRouting(*lastStageSong_->id, arrId, key, chCount, outputChannel, stereoOutput);
            for (auto& t : lastStageSong_->tracks) {
                if ((trackId > 0 && t.id.has_value() && *t.id == trackId) ||
                    (!key.empty() && DatabaseService::makeTrackRoutingKey(t) == key)) {
                    t.outputChannel = outputChannel;
                    t.stereoOutput = stereoOutput;
                }
            }
        }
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
    transport_->onEditArrangementClicked = [this](std::optional<int64_t> songId, std::optional<int64_t> arrangementId) {
        if (!libraryView_ || !songId.has_value()) return;
        libraryView_->openEditArrangementDialogForSong(*songId, arrangementId, [this]() {
            if (openSetView_) {
                const bool prevSuppress = suppressSongAnnouncement_;
                suppressSongAnnouncement_ = true;
                openSetView_->refreshSetlists();
                suppressSongAnnouncement_ = prevSuppress;
            }
            publishStageSongSnapshot();
            publishStagePlaybackTick();
        });
    };
    transport_->onPlaybackModeChanged = [this](PlaybackMode mode) {
        if (openSetView_) {
            openSetView_->setPlaybackModeForCurrentSong(mode);
        }
    };
    transport_->onChordSheetChanged = [this](std::optional<int64_t> chordSheetId) {
        if (openSetView_) {
            openSetView_->selectChordSheetForCurrentSong(chordSheetId);
        }
    };
    transport_->onSetNoteChanged = [this](const std::string& newNote) {
        if (openSetView_) {
            openSetView_->updateNotesForCurrentSong(newNote);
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
        const std::string savedTab = db_->getAppSetting("ui.live_right_drawer_tab", "");
        if (savedTab == "pads") {
            transport_->setActiveRightDrawer(TransportComponent::RightDrawerTab::Pads, false);
        } else if (savedTab == "meters") {
            transport_->setActiveRightDrawer(TransportComponent::RightDrawerTab::Meters, false);
        } else if (savedTab == "none") {
            transport_->setActiveRightDrawer(TransportComponent::RightDrawerTab::None, false);
        } else if (savedTab == "lyrics") {
            transport_->setActiveRightDrawer(TransportComponent::RightDrawerTab::Lyrics, false);
        } else {
            const bool expanded = db_->getAppSetting("ui.live_lyrics_panel_expanded", "1") != "0";
            transport_->setLyricsPanelExpanded(expanded, false);
        }
    }
    transport_->onRightDrawerChanged = [this](TransportComponent::RightDrawerTab tab) {
        const char* val = "none";
        if (tab == TransportComponent::RightDrawerTab::Lyrics) val = "lyrics";
        else if (tab == TransportComponent::RightDrawerTab::Pads) val = "pads";
        else if (tab == TransportComponent::RightDrawerTab::Meters) val = "meters";
        db_->setAppSetting("ui.live_right_drawer_tab", val);
        db_->setAppSetting("ui.live_lyrics_panel_expanded",
                           tab == TransportComponent::RightDrawerTab::Lyrics ? "1" : "0");
    };
    {
        auto& pad = transport_->getAmbientPadPanel();
        auto parseFloatSetting = [&](const char* key, float defVal) {
            try {
                const std::string s = db_->getAppSetting(key, "");
                return s.empty() ? defVal : std::stof(s);
            } catch (...) {
                return defVal;
            }
        };
        auto parseIntSetting = [&](const char* key, int defVal) {
            try {
                const std::string s = db_->getAppSetting(key, "");
                return s.empty() ? defVal : std::stoi(s);
            } catch (...) {
                return defVal;
            }
        };
        pad.setPadGain(parseFloatSetting("audio.pad_gain", 0.65f), false);
        pad.setPadTone(parseFloatSetting("audio.pad_tone", 0.45f), false);
        pad.setPadPreset(clampAmbientPadPreset(parseIntSetting("audio.pad_preset", 0)), false);
        const std::string savedCustomPack = db_->getAppSetting("audio.pad_custom_pack_id", "");
        if (!savedCustomPack.empty()) {
            pad.setPadCustomPack(savedCustomPack, false, false);
        }
        pad.setPadFadeSeconds(parseFloatSetting("audio.pad_fade_seconds", 3.0f), false);
        pad.setFollowSongKey(db_->getAppSetting("audio.pad_follow_song_key", "1") != "0", false);
        applyPadRoutingForChannelCount(audioEngine_->getCurrentOutputChannels());
        transport_->setPadAutoStart(db_->getAppSetting("audio.pad_auto_start", "0") == "1", false);
    }
    transport_->onAmbientPadSettingsChanged = [this]() {
        if (!db_ || !transport_) return;
        const auto& pad = transport_->getAmbientPadPanel();
        db_->setAppSetting("audio.pad_gain", std::to_string(pad.getPadGain()));
        db_->setAppSetting("audio.pad_tone", std::to_string(pad.getPadTone()));
        db_->setAppSetting("audio.pad_preset", std::to_string(static_cast<int>(pad.getPadPreset())));
        db_->setAppSetting("audio.pad_custom_pack_id", pad.getPadCustomPackId());
        db_->setAppSetting("audio.pad_fade_seconds", std::to_string(pad.getPadFadeSeconds()));
        db_->setAppSetting("audio.pad_follow_song_key", pad.isFollowingSongKey() ? "1" : "0");
        savePadRoutingForChannelCount(audioEngine_->getCurrentOutputChannels(),
                                      pad.getPadOutputChannel(),
                                      pad.isPadStereoOutput());
        db_->setAppSetting("audio.pad_auto_start", transport_->isPadAutoStart() ? "1" : "0");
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

void MainComponent::resolveSongChannelRouting(Song& song,
                                              int channelCount,
                                              int& outClickCh,
                                              int& outGuideCh) {
    const int chCount = std::max(1, channelCount);
    outClickCh = 0;
    outGuideCh = 0;

    if (db_ && song.id.has_value()) {
        if (auto cg = db_->loadSongClickGuideRouting(*song.id, chCount); cg.has_value()) {
            outClickCh = std::clamp(cg->clickChannel, 0, chCount - 1);
            outGuideCh = std::clamp(cg->guideChannel, 0, chCount - 1);
        }

        const int64_t arrId = song.activeArrangementId.value_or(0);
        const auto trackRoutes = db_->loadTrackChannelRoutings(*song.id, arrId, chCount);
        for (auto& tr : song.tracks) {
            if (tr.filePath.empty()) continue;
            const std::string key = DatabaseService::makeTrackRoutingKey(tr);
            const bool isStereoTrack = (tr.numChannels != 1);
            if (auto it = trackRoutes.find(key); it != trackRoutes.end()) {
                tr.stereoOutput = it->second.stereoOutput && isStereoTrack && (chCount >= 2);
                tr.outputChannel = tr.stereoOutput
                                       ? std::clamp(it->second.outputChannel, 0, chCount - 2)
                                       : std::clamp(it->second.outputChannel, 0, chCount - 1);
            } else {
                tr.stereoOutput = tr.stereoOutput && isStereoTrack && (chCount >= 2);
                tr.outputChannel = tr.stereoOutput
                                       ? std::clamp(tr.outputChannel, 0, chCount - 2)
                                       : std::clamp(tr.outputChannel, 0, chCount - 1);
            }
        }
    } else {
        for (auto& tr : song.tracks) {
            if (tr.filePath.empty()) continue;
            const bool isStereoTrack = (tr.numChannels != 1);
            tr.stereoOutput = tr.stereoOutput && isStereoTrack && (chCount >= 2);
            tr.outputChannel = tr.stereoOutput
                                   ? std::clamp(tr.outputChannel, 0, chCount - 2)
                                   : std::clamp(tr.outputChannel, 0, chCount - 1);
        }
    }
}

void MainComponent::applyPadRoutingForChannelCount(int channelCount) {
    if (!db_ || !transport_) return;
    const int chCount = std::max(1, channelCount);
    const std::string prefix = "audio.pad_routing." + std::to_string(chCount);
    auto parseInt = [&](const std::string& key, int fallback) {
        const std::string s = db_->getAppSetting(key, "");
        if (s.empty()) return fallback;
        try { return std::stoi(s); } catch (...) { return fallback; }
    };

    int padCh = 1;
    bool padStereo = false;
    const std::string savedCh = db_->getAppSetting(prefix + ".channel", "");
    if (!savedCh.empty()) {
        padCh = parseInt(prefix + ".channel", 1);
        padStereo = (db_->getAppSetting(prefix + ".stereo", "0") == "1");
    } else {
        padCh = parseInt("audio.pad_channel", 1);
        padStereo = (db_->getAppSetting("audio.pad_stereo", "0") == "1");
    }
    const bool safeStereo = padStereo && (chCount >= 2);
    const int safeCh = safeStereo ? std::clamp(padCh, 0, chCount - 2)
                                  : std::clamp(padCh, 0, chCount - 1);
    auto& pad = transport_->getAmbientPadPanel();
    pad.updateAvailableChannels(chCount);
    pad.setPadOutputRouting(safeCh, safeStereo, false);
}

void MainComponent::savePadRoutingForChannelCount(int channelCount, int padCh, bool padStereo) {
    if (!db_) return;
    const int chCount = std::max(1, channelCount);
    const bool safeStereo = padStereo && (chCount >= 2);
    const int safeCh = safeStereo ? std::clamp(padCh, 0, chCount - 2)
                                  : std::clamp(padCh, 0, chCount - 1);
    const std::string prefix = "audio.pad_routing." + std::to_string(chCount);
    db_->setAppSetting(prefix + ".channel", std::to_string(safeCh));
    db_->setAppSetting(prefix + ".stereo", safeStereo ? "1" : "0");
}

void MainComponent::reapplyActiveSongRoutingForChannelCount(int channelCount) {
    if (!audioEngine_) return;
    const int chCount = std::max(1, channelCount);
    int clickCh = 0;
    int guideCh = 0;
    std::vector<std::pair<int, bool>> trackRoutings;

    if (lastStageSong_.has_value()) {
        // Restore each track's base default routing from the database before overlaying the
        // saved profile for chCount, so switching from e.g. 4-ch back to 2-ch never leaks
        // 4-ch track channels when 2-ch uses defaults.
        if (db_ && lastStageSong_->id.has_value()) {
            if (auto freshSong = db_->loadSong(*lastStageSong_->id); freshSong.has_value()) {
                const auto* baseTracks = &freshSong->tracks;
                if (const auto* arr = freshSong->findArrangement(lastStageSong_->activeArrangementId)) {
                    baseTracks = &arr->tracks;
                }
                std::unordered_map<std::string, std::pair<int, bool>> baseByKey;
                for (const auto& bt : *baseTracks) {
                    if (bt.filePath.empty()) continue;
                    baseByKey[DatabaseService::makeTrackRoutingKey(bt)] = { bt.outputChannel, bt.stereoOutput };
                }
                for (auto& tr : lastStageSong_->tracks) {
                    if (tr.filePath.empty()) continue;
                    const std::string key = DatabaseService::makeTrackRoutingKey(tr);
                    if (auto it = baseByKey.find(key); it != baseByKey.end()) {
                        tr.outputChannel = it->second.first;
                        tr.stereoOutput = it->second.second;
                    } else {
                        tr.outputChannel = 1;
                        tr.stereoOutput = false;
                    }
                }
            }
        }

        resolveSongChannelRouting(*lastStageSong_, chCount, clickCh, guideCh);
        audioEngine_->setClickChannel(clickCh);
        audioEngine_->setGuideChannel(guideCh);

        int fileIdx = 0;
        for (const auto& tr : lastStageSong_->tracks) {
            if (tr.filePath.empty()) continue;
            audioEngine_->setTrackOutputChannel(fileIdx, tr.outputChannel, tr.stereoOutput);
            trackRoutings.emplace_back(tr.outputChannel, tr.stereoOutput);
            ++fileIdx;
        }
    } else {
        clickCh = std::clamp(audioEngine_->getClickChannel(), 0, chCount - 1);
        guideCh = std::clamp(audioEngine_->getGuideChannel(), 0, chCount - 1);
        audioEngine_->setClickChannel(clickCh);
        audioEngine_->setGuideChannel(guideCh);
    }

    if (transport_) {
        transport_->applyResolvedChannelRoutings(chCount, clickCh, guideCh, trackRoutings);
        applyPadRoutingForChannelCount(chCount);
    }
}

void MainComponent::playSong(const Song& rawSong) {
    Song song = rawSong;
    const int chCount = std::max(1, audioEngine_->getCurrentOutputChannels());
    int clickCh = 0;
    int guideCh = 0;
    resolveSongChannelRouting(song, chCount, clickCh, guideCh);

    lastStageSong_ = song;
    audioEngine_->setClickChannel(clickCh);
    audioEngine_->setGuideChannel(guideCh);
    audioEngine_->loadSong(song);
    const std::string songKey = song.id.has_value() ? std::to_string(*song.id) : song.title;
    if (!suppressSongAnnouncement_ && announceSongName_ && !song.title.empty() && songKey != lastAnnouncedSongKey_) {
        ++songAnnouncementCount_;
        audioEngine_->speakGuideText(AudioEngine::formatSongAnnouncement(song.title, song.key));
    }
    lastAnnouncedSongKey_ = songKey;
    transport_->setSongInfo(song.title, song.artist, song.tempo, song.key, song.timeSignature);
    transport_->syncSetNotes(song.notes,
                             openSetView_ ? openSetView_->getLibraryNotesForCurrentSong() : song.notes,
                             song.id.has_value() || !song.title.empty());
    transport_->syncTracksAvailability(song.id, song.tracks, audioEngine_->hasLoadedTracks(), song.sections);
    transport_->syncClickAndGuideChannels(clickCh, guideCh);
    transport_->syncChordSheet(song.id, song.chordSheetPath, song.activeChordFlow);
    transport_->syncChordSheetOptions(song.chordSheets, song.activeChordSheetId);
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
                                 song.getEffectivePlaybackMode(),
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
        transport_->setTransitionConfig(SongTransitionMode::CueNextSong, 1);
        audioEngine_->setTransitionConfig(SongTransitionMode::CueNextSong, 1, false);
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
                const auto selectedSheetId = openSetView_->getSelectedChordSheetIdForCurrentSong();
                const std::string effSheetPath = freshSong->getEffectiveChordSheetPath(selectedSheetId);
                std::string activeFlow;
                if (lastStageSong_.has_value() && lastStageSong_->id == freshSong->id) {
                    if (lastStageSong_->activeArrangementId.has_value()) {
                        if (const auto* arr = freshSong->findArrangement(lastStageSong_->activeArrangementId); arr != nullptr) {
                            activeFlow = arr->getEffectiveChordFlow();
                        }
                    } else {
                        for (const auto& arr : freshSong->arrangements) {
                            const std::string f = arr.getEffectiveChordFlow();
                            if (!f.empty()) {
                                activeFlow = f;
                                break;
                            }
                        }
                    }
                    lastStageSong_->chordSheets = freshSong->chordSheets;
                    lastStageSong_->activeChordSheetId = selectedSheetId;
                    lastStageSong_->chordSheetPath = effSheetPath;
                    lastStageSong_->activeChordFlow = activeFlow;
                }
                transport_->syncChordSheet(freshSong->id, effSheetPath, activeFlow);
                transport_->syncChordSheetOptions(freshSong->chordSheets, selectedSheetId);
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
    if (audioEngine_) {
        audioEngine_->setMidiOutputService(nullptr);
    }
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
        snap.notes = lastStageSong_->notes;
        if (!lastStageSong_->chordSheetPath.empty()) {
            if (auto textOpt = ChordProService::readChordSheetText(lastStageSong_->chordSheetPath); textOpt.has_value()) {
                snap.rawChordProText = *textOpt;
            }
        }
        snap.chordFlow = lastStageSong_->activeChordFlow;
    }
    if (openSetView_) {
        snap.setlistName = openSetView_->getCurrentSetlistName();
        snap.activeSetlistIndex = openSetView_->getSelectedEntryIndex();
        snap.setlist = openSetView_->getCurrentSetlistItemsSnapshot();
    }

    snap.sectionSpans = transport_->getCurrentSectionSpans();
    snap.hasStructuredTimeline = !snap.sectionSpans.empty();
    snap.clickLoopMode = audioEngine_->isClickLoopMode();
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
    tick.timeSignature = (tick.playing && audioEngine_->hasMeterChanges())
                             ? audioEngine_->getCurrentTimeSignature()
                             : transport_->getCurrentTimeSignature();
    tick.selectedStartSection = audioEngine_->getSelectedStartSectionIndex();
    tick.queuedSection = audioEngine_->getQueuedSectionIndex();
    tick.inSectionStartCountIn = audioEngine_->isInSectionStartCountIn();
    tick.isFadingOut = audioEngine_->isFadingOut();
    tick.goToClickPending = audioEngine_->isGoToClickPending();
    tick.clickLoopEnabled = audioEngine_->isClickLoopEnabled();
    tick.clickRestartQueued = audioEngine_->isClickRestartQueued();
    tick.preSongLoopActive = audioEngine_->isPreSongLoopActive();
    tick.clickMuted = transport_->isClickMuted();
    tick.guideMuted = transport_->isGuideMuted();
    tick.masterVol = transport_->getMasterVolumeNormalized();
    tick.clickVol = transport_->getClickVolumeNormalized();
    tick.guideVol = transport_->getGuideVolumeNormalized();
    tick.canPrevSong = openSetView_ ? openSetView_->canSelectPreviousSong() : false;
    tick.canNextSong = openSetView_ ? openSetView_->canSelectNextSong() : false;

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
    if (tick.playing && !audioEngine_->isFadingOut() && audioEngine_->isGoToClickPending()) {
        const int targetBar = audioEngine_->getGoToClickTargetBar();
        const int barsLeft = std::max(1, targetBar - tick.currentBar);
        tick.banner.nextLabel = "GO TO CLICK";
        tick.banner.nextSectionBars = 0;
        tick.banner.nextCountdown = (barsLeft == 1) ? "in 1 bar" : ("in " + std::to_string(barsLeft) + " bars");
        tick.banner.nextKind = NowNextBannerInfo::NextKind::Repeat;
        tick.banner.isUrgent = (barsLeft <= 1);
    }
    tick.isCountIn = tick.banner.isCountIn;

    stageDisplayServer_->publishPlaybackTick(tick);
}

void MainComponent::timerCallback() {
    publishStagePlaybackTick();

    ++timerTickCounter_;
    if (timerTickCounter_ >= 10) {
        timerTickCounter_ = 0;
        if (audioEngine_) {
            audioEngine_->checkForAudioDeviceChanges();
        }
        if (controlSurface_) {
            controlSurface_->checkForMidiDeviceChanges();
        }
        if (midiOutput_) {
            midiOutput_->checkForMidiOutputDeviceChanges();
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
        if (dev != nullptr && dev->isOpen()) {
            juce::String devName = dev->getName();
            juce::String srLabel = (sr >= 1000.0)
                                       ? (juce::String(sr / 1000.0, (std::fmod(sr, 1000.0) < 1.0) ? 0 : 1) + "k")
                                       : juce::String(static_cast<int>(sr));
            juce::String shortName = (devName.length() > 20) ? (devName.substring(0, 18) + "..") : devName;
            const bool exclActive = audioEngine_->isExclusiveOutputActive();
            juce::String pillText = shortName + " - " + srLabel + (exclActive ? " [Excl]" : "");
            juce::String tip = "Audio Output: " + devName + " (" + juce::String(ch) + " ch, " +
                               juce::String(static_cast<int>(std::llround(sr))) + " Hz)";
            if (audioEngine_->isExclusiveOutputEnabled()) {
                tip += "\nExclusive Output: " + juce::String::fromUTF8(audioEngine_->getExclusiveOutputStatusText().c_str());
            }
            tip += "\nClick to open Audio Settings";
            audioStatusPill_->setStatus(pillText, AppTheme::accentGreen, tip, false);
        } else {
            audioStatusPill_->setStatus("No Audio Device", AppTheme::warningAmber,
                                        "No active audio output device - Click to open Audio Settings", true);
        }
    }

    if (midiStatusPill_ && controlSurface_) {
        const std::string sel = controlSurface_->getSelectedMidiInputIdentifier();
        if (sel.empty()) {
            midiStatusPill_->setStatus("MIDI Off", AppTheme::textMuted,
                                       "MIDI input is disabled - Click to open MIDI & Shortcuts Settings", false);
        } else {
            const int activeCount = controlSurface_->getActiveMidiInputCount();
            if (activeCount > 0) {
                juce::String txt = (activeCount == 1) ? "MIDI Ready" : ("MIDI (" + juce::String(activeCount) + ")");
                midiStatusPill_->setStatus(txt, AppTheme::accentGreen,
                                           juce::String(activeCount) + (activeCount == 1 ? " MIDI controller connected" : " MIDI controllers connected") +
                                               " - Click to open MIDI & Shortcuts Settings",
                                           false);
            } else {
                midiStatusPill_->setStatus("No MIDI", AppTheme::textMuted,
                                           "No MIDI controllers detected - Click to open MIDI & Shortcuts Settings", false);
            }
        }
    }

    if (storageStatusPill_) {
        const bool isCustom = AudioAttachmentService::isUsingCustomAudioStorageRoot();
        const bool avail = AudioAttachmentService::isAudioStorageAvailable();
        const bool chordAvail = ChordProService::isChordSheetsStorageAvailable();
        const juce::String rootPath(AudioAttachmentService::getAudioStorageRoot().string());
        const juce::String chordRootPath(ChordProService::getChordSheetsRoot().string());
        const bool prevWarn = storageStatusPill_->isWarning();
        if (!avail) {
            storageStatusPill_->setStatus("Drive Missing", AppTheme::warningAmber,
                                          "Audio storage drive is disconnected: " + rootPath + " - Click to open Storage & Backup Settings", true);
        } else if (!chordAvail) {
            storageStatusPill_->setStatus("Charts Missing", AppTheme::warningAmber,
                                          "Chord sheets folder is disconnected: " + chordRootPath + " - Click to open Storage & Backup Settings", true);
        } else if (isCustom) {
            storageStatusPill_->setStatus("External Audio", AppTheme::accentGreen,
                                          "External audio storage ready: " + rootPath + " | Chord sheets: " + chordRootPath + " - Click to open Storage & Backup Settings", false);
        } else {
            storageStatusPill_->setStatus("Local Audio", AppTheme::primaryBlue.brighter(0.25f),
                                          "Audio storage: " + rootPath + " | Chord sheets: " + chordRootPath + " - Click to open Storage & Backup Settings", false);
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
                ") - Click to open Stage Display Settings";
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
            if (transport_ && transport_->isBarScrubMode()) {
                audioEngine_->stepBar(-1);
            } else {
                audioEngine_->skipSection(-1);
            }
            break;
        case ControlAction::SkipForwardSection:
            if (transport_ && transport_->isBarScrubMode()) {
                audioEngine_->stepBar(1);
            } else {
                audioEngine_->skipSection(1);
            }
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
        case ControlAction::GoToClick:
            audioEngine_->toggleGoToClick();
            break;
        case ControlAction::ToggleAmbientPad:
            if (transport_) transport_->toggleAmbientPad();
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

    if (brandWordmark_.isValid() && !brandWordmarkBounds_.isEmpty()) {
        g.setImageResamplingQuality(juce::Graphics::highResamplingQuality);
        g.drawImage(brandWordmark_, brandWordmarkBounds_.toFloat(),
                    juce::RectanglePlacement::xLeft | juce::RectanglePlacement::yMid | juce::RectanglePlacement::onlyReduceInSize);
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

    topBar.removeFromLeft(4);
    brandWordmarkBounds_ = topBar.removeFromLeft(160).withSizeKeepingCentre(160, 46);
    topBar.removeFromLeft(18);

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
    opts.dialogTitle = "MDinabox User Guide & Shortcuts";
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
                       .getChildFile("mdinabox_user_guide.html");
    if (outFile.replaceWithData(BinaryData::user_guide_html, BinaryData::user_guide_htmlSize)) {
        juce::URL(outFile).launchInDefaultBrowser();
    }
}

void MainComponent::startGuidedTour() {
    if (!tourOverlay_) return;

    auto toLocal = [this](juce::Component* child, juce::Rectangle<int> localRect) -> juce::Rectangle<int> {
        if (child == nullptr || localRect.isEmpty()) return {};
        return getLocalArea(child, localRect);
    };

    std::vector<OnboardingTourOverlay::TourStep> steps;

    // 1. The Three Tabs
    steps.push_back({
        "The Three Tabs",
        "MDinabox is organized around three main tabs at the top:\n"
        "- Song Library: manage your songs, arrangements, stems, and ChordPro charts.\n"
        "- Play Live: build setlists and run backing tracks, click, guide, and live lyrics on stage.\n"
        "- Settings: configure audio outputs, storage, MIDI Clock/shortcuts, and LAN Stage Display.",
        "Click the Audio, MIDI, or Stage Display status pills on the right of the header anytime to jump straight to that Settings tab. Use Next / Back (or Left / Right) to step through this tour.",
        AppTheme::primaryBlue,
        [this]() { switchView(ActiveView::Library); },
        [this]() {
            if (navLibraryButton_ && navSettingsButton_) {
                return navLibraryButton_->getBounds().getUnion(navSettingsButton_->getBounds());
            }
            return juce::Rectangle<int>(160, 12, 380, 46);
        }
    });

    // 2. Songs (Library)
    steps.push_back({
        "Songs",
        "Every song in your library lives here. Click Add new song at the top to enter a song manually or import single/multiple ChordPro files or a whole folder, "
        "and use the search bar to filter by multiple words (title, artist, key, or notes).",
        "Click the + button at the right end of any song row to add that song straight into any setlist.",
        AppTheme::tabLibraryAccent,
        [this]() { switchView(ActiveView::Library); },
        [this, toLocal]() {
            return toLocal(libraryView_.get(), libraryView_ ? libraryView_->getSongsCardBounds() : juce::Rectangle<int>{});
        }
    });

    // 3. Song Details (Library)
    steps.push_back({
        "Song Details",
        "Edit the song's Title, Artist, default Tempo (with Tap tempo), Key, Time Signature, and Notes here. "
        "Every edit auto-saves automatically - there is no manual Save button to forget - and Delete Song sits at the bottom right.",
        "These values act as defaults for new arrangements and Click Loop mode, and your song Note is automatically copied as the starting set note whenever you add the song to a setlist.",
        AppTheme::tabLibraryAccent,
        [this]() { switchView(ActiveView::Library); },
        [this, toLocal]() {
            return toLocal(libraryView_.get(), libraryView_ ? libraryView_->getSongDetailsCardBounds() : juce::Rectangle<int>{});
        }
    });

    // 4. Arrangements (Library)
    steps.push_back({
        "Arrangements",
        "One song can hold multiple arrangements (e.g. Full Band, Acoustic, or click/guide-only), with Add, Duplicate, Edit, and Delete buttons. "
        "Import WAV/FLAC/MP3/M4A stems or extract 4/6 stems from YouTube, build Track Sections (with spoken Direction cues, sticky 8ths/16ths clicks, MIDI cues, and Pre Song + Count), program Tempo & Meter changes, and align Beat 1 in Beat Grid.",
        "Inside Edit Arrangement, section edits apply live immediately, and you can also open the Arrangement Editor straight from Play Live via the Edit button next to Arrangement.",
        AppTheme::tabLibraryAccent,
        [this]() { switchView(ActiveView::Library); },
        [this, toLocal]() {
            return toLocal(libraryView_.get(), libraryView_ ? libraryView_->getArrangementsCardBounds() : juce::Rectangle<int>{});
        }
    });

    // 5. Chords (Library)
    steps.push_back({
        "Chords",
        "View and manage your song's ChordPro charts live right here. Use the top bar to switch sheets or click + Add, Edit, or Remove. "
        "Transpose (-5 to +6 relative to the song's key, with Reset), resize text or toggle 2 Columns, set a Capo (0-11), toggle Use Arrangement flow, "
        "or switch to Printable Version for Fit to 1 Page and Print / PDF.",
        "Click Edit to open the full ChordPro editor with both visual drag-and-drop chords and raw ChordPro source modes.",
        AppTheme::tabLibraryAccent,
        [this]() { switchView(ActiveView::Library); },
        [this, toLocal]() {
            return toLocal(libraryView_.get(), libraryView_ ? libraryView_->getChordPreviewCardBounds() : juce::Rectangle<int>{});
        }
    });

    // 6. Set / Songs (Play Live)
    steps.push_back({
        "Set & Songs",
        "The Play Live sidebar is split into SET (switch sets, pick a combined date & time via the calendar icon, New Set, Copy Set, Delete Set, or Print Chord Sheets) "
        "and SONGS (drag rows to reorder, click x on the right of a row to remove, or add songs from the searchable bar at the bottom without interrupting playback).",
        "Click the amber NOTE pill beside the song title to edit set-specific MD notes (pushed live to Stage Display) without changing your Library note. Set-local Tempo/Key/Time edits show an amber *.",
        AppTheme::tabLiveAccent,
        [this]() { switchView(ActiveView::OpenSet); },
        [this, toLocal]() {
            return toLocal(openSetView_.get(), openSetView_ ? openSetView_->getSetAndSongsBounds() : juce::Rectangle<int>{});
        }
    });

    // 7. Play Live Song Settings
    steps.push_back({
        "Play Live Song Settings",
        "Control everything for the active song in one glance: Tempo (with Tap), Key (live pitch-shifting melodic stems while keeping drums/FX unpitched), "
        "Time Signature (auto-locked read-only when meter changes are programmed), Arrangement (with an inline Edit button), Using (Click Loop, Guide, or Tracks), Click Sounds (Accent, 8ths, 16ths), Chord Sheet, Ambient Pad (Manual / Auto), and Live Edits (Reset or Save to Library).",
        "Choose Guide under Using to run an arrangement's full sections, tempo/meter map, and spoken cues without loading any audio stems.",
        AppTheme::tabLiveAccent,
        [this]() { switchView(ActiveView::OpenSet); },
        [this, toLocal]() {
            return toLocal(transport_.get(), transport_ ? transport_->getLiveSongSettingsBounds() : juce::Rectangle<int>{});
        }
    });

    // 8. Playback Buttons
    steps.push_back({
        "Playback Buttons",
        "Run the show from the two-tier transport deck: Previous/Next Song (always cue without auto-playing), Previous/Next Section, Play/Pause, Stop (and Back to Start in Click Loop mode) along the top, "
        "plus Fade Out (4s smooth fade), Loop, Go to Click (fades tracks out cleanly into Click Loop at bar end with no count-in), and AT END / BARS transitions (Cue next song default, Stay, Autoplay, or 1-4 bar Crossfade) below.",
        "Click Fade Out a second time while fading to stop immediately. Every button can also be mapped to keyboard shortcuts or MIDI.",
        AppTheme::tabLiveAccent,
        [this]() { switchView(ActiveView::OpenSet); },
        [this, toLocal]() {
            return toLocal(transport_.get(), transport_ ? transport_->getTransportDeckBounds() : juce::Rectangle<int>{});
        }
    });

    // 9. Current / Next & Waveform
    steps.push_back({
        "Current / Next & Waveform",
        "The Current / Next banner shows where you are and what section is queued next above the summed waveform (with stacked bottom-left pills wherever meter or 8th/16th clicks change). "
        "In Section mode (default for live safety), click any section to start with a 1-bar count-in or queue a seamless jump/repeat.",
        "Flip the Section / Bar toggle on the waveform header to Bar during rehearsal to click, drag, or step bar-by-bar to audition any bar in the song.",
        AppTheme::tabLiveAccent,
        [this]() { switchView(ActiveView::OpenSet); },
        [this, toLocal]() {
            return toLocal(transport_.get(), transport_ ? transport_->getNowNextAndWaveformBounds() : juce::Rectangle<int>{});
        }
    });

    // 10. Faders
    steps.push_back({
        "Faders & Meters",
        "Mix Master, Click (plus 8th/16th subdivision faders when active), Guide, and every backing stem alongside live output peak meters. "
        "Use M / S to mute or solo, and click the channel dropdown under any fader to route outputs (Click & Guide default to Ch 1 Left and newly attached Tracks to Ch 2 Right until changed).",
        "Faders only move when dragged directly on the cap (scroll-wheel disabled), and a transparent per-channel soft limiter prevents clipping without ducking your click.",
        AppTheme::tabLiveAccent,
        [this]() { switchView(ActiveView::OpenSet); },
        [this, toLocal]() {
            return toLocal(transport_.get(), transport_ ? transport_->getFadersAndMetersBounds() : juce::Rectangle<int>{});
        }
    });

    // 11. Lyrics, Pads & Meters Pull-Out
    steps.push_back({
        "Lyrics, Pads & Meters Tabs",
        "Three vertical tabs on the right edge give instant access to LYRICS (scrolling teleprompter in Both, Lyrics Only, or Chords Only), "
        "PADS (built-in synth & custom imported WAV/FLAC/MP3/M4A ambient pads), and METERS (live per-channel output meters that auto-size to your interface channel count).",
        "Tuck all three tabs closed whenever you want maximum horizontal room for your mixer faders.",
        AppTheme::tabLiveAccent,
        [this]() {
            switchView(ActiveView::OpenSet);
            if (transport_ && !transport_->isLyricsPanelExpanded()) {
                transport_->setLyricsPanelExpanded(true, false);
            }
        },
        [this, toLocal]() {
            return toLocal(transport_.get(), transport_ ? transport_->getLyricsPulloutBounds() : juce::Rectangle<int>{});
        }
    });

    // 12. The Four Settings Sections
    steps.push_back({
        "The Four Settings Sections",
        "Settings is divided into four focused sub-tabs:\n"
        "- Audio: output device (with hot-plug auto-failover), macOS Exclusive Output (Hog Mode), Click packs, Guide voices, song announcements, and default volumes.\n"
        "- Storage & Backup: separate folders for Audio Stems (with FLAC compression) & Chord Sheets, plus .zip library backups.\n"
        "- MIDI & Shortcuts: keyboard shortcuts, MIDI Learn across all 56 actions, and MIDI Clock Out (24 PPQN) to sync pedals.\n"
        "- Stage Display: wireless LAN screens & opt-in MD Remote.",
        "Switching tabs or checking Settings never interrupts active playback.",
        AppTheme::tabSettingsAccent,
        [this]() {
            switchView(ActiveView::Settings);
            if (settingsView_) settingsView_->selectTab(SettingsView::SettingsTab::Audio);
        },
        [this, toLocal]() {
            return toLocal(settingsView_.get(), settingsView_ ? settingsView_->getSettingsTabsBounds() : juce::Rectangle<int>{});
        }
    });

    // 13. Stage Display
    steps.push_back({
        "Stage Display",
        "Enable Stage Server to share live lyrics, transposed chords, set-specific MD Notes, cues, and beat pulse to any phone, tablet, or TV on your Wi-Fi - no app install required. "
        "Band members scan the QR Code for read-only views with personal per-song Capo and Transpose, and you can opt in to MD Remote (/view/remote) with an optional 4-digit PIN to control playback from stage.",
        "Click the ? button at the top-right (or press F1 / Cmd+/) anytime to open the searchable User Guide, view live shortcuts, or replay this tour.",
        juce::Colour(0xFF0EA5E9),
        [this]() {
            switchView(ActiveView::Settings);
            if (settingsView_) settingsView_->selectTab(SettingsView::SettingsTab::StageDisplay);
        },
        [this, toLocal]() {
            return toLocal(settingsView_.get(), settingsView_ ? settingsView_->getStageDisplayCardBounds() : juce::Rectangle<int>{});
        }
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
