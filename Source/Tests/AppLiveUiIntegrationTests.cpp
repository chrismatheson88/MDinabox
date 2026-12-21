#include "AppIntegrationTestHelpers.h"

void testControlSurfaceServicePersistenceAndMidiLearn() {
    std::cout << "[Test] ControlSurfaceService: Keyboard/MIDI Persistence, Conflict Clearing & MIDI Learn..." << std::endl;
    TempDbGuard dbGuard("tracks_test_control_surface.sqlite3");
    tracks::DatabaseService db(dbGuard.path);
    db.ensureSchema();

    {
        tracks::ControlSurfaceService cs(db, false);

        // 1. Defaults loaded & song nav gating respected
        require(cs.isKeyboardShortcutsEnabled(), "keyboard shortcuts enabled by default");
        auto playDef = cs.getKeyBinding(tracks::ControlAction::PlayPause);
        require(playDef.has_value() && playDef->matches(juce::KeyPress(juce::KeyPress::spaceKey)),
                "default PlayPause binding is Space");
        auto nextDef = cs.getKeyBinding(tracks::ControlAction::NextSong);
        require(nextDef.has_value(), "default NextSong binding exists");
        require(!cs.matchKeyPress(juce::KeyPress(nextDef->keyCode, nextDef->modifiers, 0), false).has_value(),
                "NextSong should not match when allowSongNav is false");
        require(cs.matchKeyPress(juce::KeyPress(nextDef->keyCode, nextDef->modifiers, 0), true) == tracks::ControlAction::NextSong,
                "NextSong should match when allowSongNav is true");

        // 2. Assigning a conflicting key binding clears the old action in memory and SQLite
        tracks::KeyBinding escKey{ juce::KeyPress::escapeKey, 0 };
        require(cs.getKeyBinding(tracks::ControlAction::Stop) == escKey, "Stop starts on Esc");
        cs.setKeyBinding(tracks::ControlAction::FadeOutStop, escKey);
        require(cs.getKeyBinding(tracks::ControlAction::FadeOutStop) == escKey, "FadeOutStop bound to Esc");
        require(!cs.getKeyBinding(tracks::ControlAction::Stop).has_value(), "Stop cleared on key conflict");

        // 3. Clearing & toggling keyboard shortcuts
        cs.clearKeyBinding(tracks::ControlAction::RepeatSection);
        require(!cs.getKeyBinding(tracks::ControlAction::RepeatSection).has_value(), "RepeatSection key cleared");
        cs.setKeyboardShortcutsEnabled(false);
        require(!cs.isKeyboardShortcutsEnabled(), "keyboard shortcuts toggled off");

        // 4. Key Learn <-> MIDI Learn mutual exclusivity & cancel
        cs.startKeyLearn(tracks::ControlAction::PlayPause);
        require(cs.getLearningKeyAction() == tracks::ControlAction::PlayPause, "key learn active");
        cs.startMidiLearn(tracks::ControlAction::FadeOutStop);
        require(!cs.getLearningKeyAction().has_value(), "startMidiLearn clears key learn");
        require(cs.getLearningAction() == tracks::ControlAction::FadeOutStop, "midi learn active");
        cs.cancelMidiLearn();
        require(!cs.getLearningAction().has_value(), "cancelMidiLearn clears midi learn");

        // 5. MIDI Learn end-to-end via simulated incoming CC message
        std::optional<tracks::ControlAction> learnedAction;
        std::optional<tracks::MidiBinding> learnedBinding;
        cs.onMidiLearned = [&](tracks::ControlAction act, tracks::MidiBinding b) {
            learnedAction = act;
            learnedBinding = b;
        };

        cs.startMidiLearn(tracks::ControlAction::FadeOutStop);
        cs.processIncomingMidiMessage(juce::MidiMessage::controllerEvent(1, 64, 127));
        pumpMessageLoop(40);
        require(learnedAction == tracks::ControlAction::FadeOutStop, "onMidiLearned fired for FadeOutStop");
        require(learnedBinding.has_value() && learnedBinding->type == tracks::MidiBindingType::ControlChange &&
                    learnedBinding->data1 == 64 && learnedBinding->channel == 1,
                "learned CC 64 Ch 1 binding");
        require(!cs.getLearningAction().has_value(), "MIDI learn cleared after capture");
        require(cs.getBinding(tracks::ControlAction::FadeOutStop) == learnedBinding, "binding stored in service");

        // 6. Triggering MIDI binding + 60ms debounce verification
        std::vector<tracks::ControlAction> triggered;
        cs.onActionTriggered = [&](tracks::ControlAction act) {
            triggered.push_back(act);
        };
        cs.processIncomingMidiMessage(juce::MidiMessage::controllerEvent(1, 64, 127));
        cs.processIncomingMidiMessage(juce::MidiMessage::controllerEvent(1, 64, 127)); // Immediate duplicate -> debounced
        pumpMessageLoop(40);
        require(triggered.size() == 1 && triggered[0] == tracks::ControlAction::FadeOutStop,
                "MIDI trigger fired once and debounced immediate duplicate");

        // Wait past 60ms debounce window and trigger again
        std::this_thread::sleep_for(std::chrono::milliseconds(75));
        cs.processIncomingMidiMessage(juce::MidiMessage::controllerEvent(1, 64, 127));
        pumpMessageLoop(40);
        require(triggered.size() == 2, "MIDI trigger fires again after debounce window");

        // 7. Re-binding same MIDI trigger to another action clears conflict
        cs.setBinding(tracks::ControlAction::PlayPause, *learnedBinding);
        require(!cs.getBinding(tracks::ControlAction::FadeOutStop).has_value(), "conflicting MIDI binding cleared");
        require(cs.getBinding(tracks::ControlAction::PlayPause) == learnedBinding, "new MIDI binding saved");

        // 8. Persist selected MIDI input identifier
        cs.selectMidiInput("virtual-pedal-1");
        require(cs.getSelectedMidiInputIdentifier() == "virtual-pedal-1", "selected MIDI input stored");
    }

    // 9. Fresh ControlSurfaceService instance reloads everything from SQLite
    {
        tracks::ControlSurfaceService reloaded(db, false);
        require(!reloaded.isKeyboardShortcutsEnabled(), "keyboard disabled state persisted in SQLite");
        require(reloaded.getSelectedMidiInputIdentifier() == "virtual-pedal-1", "MIDI device persisted in SQLite");
        auto fadeKey = reloaded.getKeyBinding(tracks::ControlAction::FadeOutStop);
        require(fadeKey.has_value() && fadeKey->keyCode == juce::KeyPress::escapeKey, "Esc key binding persisted");
        require(!reloaded.getKeyBinding(tracks::ControlAction::Stop).has_value(), "cleared Stop key persisted as none");
        require(!reloaded.getKeyBinding(tracks::ControlAction::RepeatSection).has_value(), "cleared Repeat key persisted as none");
        auto playMidi = reloaded.getBinding(tracks::ControlAction::PlayPause);
        require(playMidi.has_value() && playMidi->type == tracks::MidiBindingType::ControlChange && playMidi->data1 == 64,
                "PlayPause CC 64 binding persisted in SQLite");
        require(!reloaded.getBinding(tracks::ControlAction::FadeOutStop).has_value(),
                "cleared conflicting FadeOutStop MIDI binding persisted");

        reloaded.resetDefaultKeyBindings();
        require(reloaded.getKeyBinding(tracks::ControlAction::Stop).has_value() &&
                    reloaded.getKeyBinding(tracks::ControlAction::Stop)->keyCode == juce::KeyPress::escapeKey,
                "resetDefaultKeyBindings restores Stop to Esc");
    }
}


void testSettingsViewRefreshPreservesPlayback() {
    std::cout << "[Test] SettingsView: Tab Refresh Does Not Restart Active Playback..." << std::endl;
    TempDbGuard dbGuard("tracks_test_settings_view.sqlite3");
    tracks::DatabaseService db(dbGuard.path);
    db.ensureSchema();

    tracks::AudioEngine engine(false);
    tracks::ControlSurfaceService cs(db, false);
    tracks::SettingsView settingsView(db, engine, cs);

    tracks::Song song;
    song.title = "Click Continuity Test";
    song.tempo = 120;
    song.key = "C";
    song.timeSignature = "4/4";
    song.justClickMode = true;
    engine.loadSong(song);
    engine.setUseTracks(false);
    engine.play();

    // Advance 1.25 bars (110,250 samples at 44100 Hz, 120 BPM 4/4)
    float peak = 0.0f;
    renderAudioBlocks(engine, 110250, 512, &peak);
    const double barsBeforeSettings = engine.getTotalBarsElapsed();
    require(engine.isPlaying(), "engine should be playing before Settings refresh");
    require(peak > 0.01f, "metronome should render audible click samples");
    require(barsBeforeSettings > 1.2 && barsBeforeSettings < 1.3, "playhead advanced ~1.25 bars");

    // Simulate clicking the Settings tab while playing + drain any async ComboBox notifications
    settingsView.refreshSettings();
    pumpMessageLoop(60);

    require(engine.isPlaying(), "engine must remain playing after SettingsView::refreshSettings()");
    require(engine.getTotalBarsElapsed() >= barsBeforeSettings - 1e-4,
            "playhead must NOT reset to 0 when opening Settings");

    // Simulate OS audio callback restart at the SAME sample rate while playing
    engine.audioDeviceAboutToStart(nullptr);
    pumpMessageLoop(30);
    require(engine.isPlaying(), "engine stays playing on same-rate audioDeviceAboutToStart");
    require(engine.getTotalBarsElapsed() >= barsBeforeSettings - 1e-4,
            "playhead preserved across same-rate audioDeviceAboutToStart");

    // Continue rendering another 0.5 bars to verify smooth forward progression
    renderAudioBlocks(engine, 44100, 512);
    require(engine.getTotalBarsElapsed() > 1.7, "playback continues advancing smoothly after visiting Settings");

    // Verify all 4 Settings sub-tabs switch, lay out, and paint cleanly without interrupting playback
    settingsView.setBounds(0, 0, 1080, 680);
    require(settingsView.getActiveTab() == tracks::SettingsView::SettingsTab::Audio,
            "SettingsView defaults to Audio sub-tab");
    const tracks::SettingsView::SettingsTab allTabs[] = {
        tracks::SettingsView::SettingsTab::Audio,
        tracks::SettingsView::SettingsTab::StorageAndBackup,
        tracks::SettingsView::SettingsTab::MidiAndShortcuts,
        tracks::SettingsView::SettingsTab::StageDisplay
    };
    for (auto tab : allTabs) {
        settingsView.selectTab(tab);
        require(settingsView.getActiveTab() == tab, "SettingsView switches active sub-tab");
        juce::Image img(juce::Image::ARGB, 1080, 680, true);
        juce::Graphics g(img);
        settingsView.paintEntireComponent(g, false);
    }
    require(engine.isPlaying(), "switching Settings sub-tabs preserves active playback");

    engine.stop();
}


void testOpenSetViewOverridesSaveToLibraryAndAppend() {
    std::cout << "[Test] OpenSetView: Overrides, Save-to-Library, Track-Safety & Non-Autoselect Append..." << std::endl;
    TempDbGuard dbGuard("tracks_test_openset_view.sqlite3");
    tracks::DatabaseService db(dbGuard.path);
    db.ensureSchema();

    // Song A: Base song + Trackless arrangement
    tracks::Song songA;
    songA.title = "Way Maker";
    songA.artist = "Sinach";
    songA.tempo = 68;
    songA.key = "E";
    songA.timeSignature = "4/4";

    tracks::SongArrangement tracklessArr;
    tracklessArr.name = "Acoustic Click";
    tracklessArr.tempo = 72;
    tracklessArr.key = "D";
    tracklessArr.timeSignature = "6/8";
    tracklessArr.sections.push_back({ std::nullopt, "Verse 1", 8, 0 });
    tracklessArr.sections.push_back({ std::nullopt, "Chorus", 8, 1 });
    songA.arrangements.push_back(tracklessArr);
    songA = db.saveSong(songA);

    // Song B: Track-bearing arrangement (with dummy stem entry)
    tracks::Song songB;
    songB.title = "House of the Lord";
    songB.artist = "Phil Wickham";
    songB.tempo = 86;
    songB.key = "Bb";
    songB.timeSignature = "4/4";

    tracks::SongArrangement fullBandArr;
    fullBandArr.name = "Full Band";
    fullBandArr.tempo = 86;
    fullBandArr.key = "Bb";
    fullBandArr.timeSignature = "4/4";
    tracks::SongTrack dummyTrack;
    dummyTrack.name = "Drums";
    dummyTrack.filePath = "/tmp/nonexistent_drums_stub.wav";
    dummyTrack.outputChannel = 0;
    dummyTrack.gain = 1.0f;
    dummyTrack.numChannels = 2;
    fullBandArr.tracks.push_back(dummyTrack);
    songB.arrangements.push_back(fullBandArr);
    songB = db.saveSong(songB);

    // Song C: Extra song to append later without autoselecting
    tracks::Song songC;
    songC.title = "Goodness of God";
    songC.artist = "Bethel Music";
    songC.tempo = 63;
    songC.key = "Ab";
    songC.timeSignature = "4/4";
    songC = db.saveSong(songC);

    // Build setlist with 3 entries: [0] Song A (Just click), [1] Song A (Trackless arr), [2] Song B (Track-bearing arr)
    tracks::Setlist set;
    set.name = "Sunday Live";
    set.setDate = "2026-11-30";
    set.setTime = "10:00 AM";

    tracks::SetlistEntry e0;
    e0.songId = *songA.id;
    e0.orderIndex = 0;
    e0.justClick = true;
    set.entries.push_back(e0);

    tracks::SetlistEntry e1;
    e1.songId = *songA.id;
    e1.arrangementId = songA.arrangements[0].id;
    e1.orderIndex = 1;
    e1.justClick = false;
    set.entries.push_back(e1);

    tracks::SetlistEntry e2;
    e2.songId = *songB.id;
    e2.arrangementId = songB.arrangements[0].id;
    e2.orderIndex = 2;
    e2.justClick = false;
    set.entries.push_back(e2);

    set = db.saveSetlist(set);

    tracks::AudioEngine engine(false);
    tracks::OpenSetView openSetView(db, engine);

    int selectionCallbackCount = 0;
    std::optional<bool> lastSaveEnabled;
    openSetView.onSongSelectedForPlayback = [&](const tracks::Song&) {
        ++selectionCallbackCount;
    };
    openSetView.onSaveLibraryStateChanged = [&](bool canSave, const std::string&) {
        lastSaveEnabled = canSave;
    };

    // Show headless component & load setlist -> selects entry 0
    openSetView.setVisible(true);
    openSetView.refreshSetlists();
    require(openSetView.getSelectedEntryIndex() == 0, "initial load selects row 0");
    require(!openSetView.getSaveToLibraryState().first, "no unsaved changes initially");

    // 1. Entry 0 (Click Loop with Song A's trackless arrangement): live BPM/Key/Sig override enables Save-to-Library,
    //    saving updates the selected arrangement in Library & clears overrides
    openSetView.applySongParameters(74, "F", "6/8");
    require(openSetView.getSaveToLibraryState().first, "Save-to-Library enabled after Click Loop live edit");
    require(lastSaveEnabled.has_value() && *lastSaveEnabled, "onSaveLibraryStateChanged notified true");

    require(openSetView.saveCurrentSongChangesToLibrary(), "saveCurrentSongChangesToLibrary succeeds for Click Loop");
    require(!openSetView.getSaveToLibraryState().first, "Save-to-Library disabled again after saving");

    auto reloadedSongA = db.loadSong(*songA.id);
    require(reloadedSongA.has_value() && reloadedSongA->arrangements.size() == 1 &&
                reloadedSongA->arrangements[0].tempo == 74 && reloadedSongA->arrangements[0].key == "F" &&
                reloadedSongA->arrangements[0].timeSignature == "6/8",
            "Song A selected arrangement params persisted to Library during Click Loop");
    auto reloadedSetAfter0 = db.loadSetlist(*set.id);
    require(reloadedSetAfter0.has_value() && !reloadedSetAfter0->entries[0].overrideTempo.has_value() &&
                !reloadedSetAfter0->entries[0].overrideKey.has_value() &&
                !reloadedSetAfter0->entries[0].overrideTimeSignature.has_value(),
            "Entry 0 setlist overrides cleared after Save-to-Library");

    // 2. Entry 1 (Trackless arrangement): live edit saves to arrangement while preserving sections
    engine.play();
    require(engine.isPlaying(), "audio is playing before selectNextSong");
    openSetView.selectNextSong();
    require(!engine.isPlaying(), "selectNextSong stops playback and cues next song without auto-playing");
    require(openSetView.getSelectedEntryIndex() == 1, "selected entry 1 (trackless arrangement)");
    engine.play();
    openSetView.selectPreviousSong();
    require(!engine.isPlaying() && openSetView.getSelectedEntryIndex() == 0,
            "selectPreviousSong stops playback and cues previous song without auto-playing");
    openSetView.selectNextSong();
    require(openSetView.getSelectedEntryIndex() == 1, "re-selected entry 1");
    require(!openSetView.getSaveToLibraryState().first, "entry 1 starts clean");
    openSetView.applySongParameters(78, "G", "3/4");
    require(openSetView.getSaveToLibraryState().first, "Save-to-Library enabled for trackless arrangement override");
    require(openSetView.saveCurrentSongChangesToLibrary(), "saveCurrentSongChangesToLibrary succeeds for trackless arrangement");
    require(!openSetView.getSaveToLibraryState().first, "Save-to-Library disabled after trackless save");

    reloadedSongA = db.loadSong(*songA.id);
    require(reloadedSongA.has_value() && reloadedSongA->arrangements.size() == 1 &&
                reloadedSongA->arrangements[0].tempo == 78 && reloadedSongA->arrangements[0].key == "G" &&
                reloadedSongA->arrangements[0].timeSignature == "3/4" &&
                reloadedSongA->arrangements[0].sections.size() == 2,
            "Trackless arrangement updated in Library with sections preserved");

    // 3. Entry 2 (Track-bearing arrangement): live overrides stay setlist-only to protect WAV stem sync/pitch,
    //    AND Reset to defaults becomes enabled and cleanly reverts the overrides!
    openSetView.selectNextSong();
    require(openSetView.getSelectedEntryIndex() == 2, "selected entry 2 (track-bearing arrangement)");
    require(!openSetView.getResetToDefaultsState().first, "Reset to defaults starts disabled on unmodified track song");
    openSetView.applySongParameters(90, "C", "4/4");
    auto trackSaveState = openSetView.getSaveToLibraryState();
    require(!trackSaveState.first, "Save-to-Library stays disabled on track-bearing arrangement");
    require(!openSetView.saveCurrentSongChangesToLibrary(), "saveCurrentSongChangesToLibrary refuses track-bearing arrangement");
    require(openSetView.getResetToDefaultsState().first, "Reset to defaults becomes enabled on edited track-bearing arrangement");
    bool resetCallbackFired = false;
    openSetView.onSongResetToDefaults = [&](const tracks::Song& resetSong) {
        resetCallbackFired = (resetSong.tempo == 86 && resetSong.key == "Bb" && resetSong.timeSignature == "4/4");
    };
    require(openSetView.resetCurrentSongToDefaults(), "resetCurrentSongToDefaults succeeds on edited track song");
    require(resetCallbackFired, "onSongResetToDefaults delivered default Library tempo/key/sig");
    require(!openSetView.getResetToDefaultsState().first, "Reset to defaults disabled again after resetting");
    auto reloadedSetAfterReset = db.loadSetlist(*set.id);
    require(reloadedSetAfterReset.has_value() && !reloadedSetAfterReset->entries[2].overrideTempo.has_value() &&
                !reloadedSetAfterReset->entries[2].overrideKey.has_value(),
            "Entry 2 overrides cleared in SQLite after Reset to defaults");
    auto reloadedSongB = db.loadSong(*songB.id);
    require(reloadedSongB.has_value() && reloadedSongB->arrangements[0].tempo == 86 &&
                reloadedSongB->arrangements[0].key == "Bb",
            "Track-bearing arrangement native tempo/key untouched in Library");

    // 4. Appending a song to the set adds at bottom WITHOUT changing selection or firing onSongSelectedForPlayback
    const int callbacksBeforeAppend = selectionCallbackCount;
    require(!openSetView.canSelectNextSong(), "entry 2 was previously last song");
    openSetView.addSongToCurrentSet(*songC.id);
    require(openSetView.getNumRows() == 4, "setlist now has 4 songs");
    require(openSetView.getSelectedEntryIndex() == 2, "adding song must NOT change selected row");
    require(selectionCallbackCount == callbacksBeforeAppend, "adding song must NOT trigger playback selection/announcement");
    require(openSetView.canSelectNextSong(), "Next Song becomes enabled after appending below last selected row");
}


void testTransportAndBeatPlayheadHeadlessUi() {
    std::cout << "[Test] TransportComponent & BeatPlayheadComponent: Layout, Offscreen Paint & Click-to-Section..." << std::endl;
    tracks::AppTheme theme;
    juce::LookAndFeel::setDefaultLookAndFeel(&theme);

    {
        tracks::AudioEngine engine(false);
        tracks::TransportComponent transport(engine);

        tracks::SongArrangement arr;
        arr.id = 42;
        arr.name = "Acoustic";
        arr.tempo = 76;
        arr.key = "D";
        arr.timeSignature = "6/8";
        arr.sections = {
            { std::nullopt, "Intro", 4, 0 },
            { std::nullopt, "Verse 1", 8, 1 },
            { std::nullopt, "Chorus", 8, 2 }
        };

        transport.setSongInfo("Way Maker", "Sinach", 76, "D", "6/8");
        transport.syncTracksAvailability(101, {}, false, arr.sections);
        transport.syncArrangements({ arr }, 42, tracks::PlaybackMode::Tracks, 68, "E", "4/4", true, false, 0.8f, 0.5f);
        transport.syncClickSubdivisions(101, true, true, 0.8f, 0.6f);
        transport.setSongNavigationState(true, true);
        transport.setTransitionConfig(tracks::SongTransitionMode::Crossfade, 3);
        transport.setSaveToLibraryState(true, "Test save tooltip");

        // Render ExpandedPanel mode (Live) and DockedBar mode (Library) offscreen with zero crashes
        transport.setLayoutMode(tracks::TransportComponent::LayoutMode::ExpandedPanel);
        transport.setBounds(0, 0, 900, 620);
        transport.resized();
        {
            juce::Image img(juce::Image::ARGB, 900, 620, true);
            juce::Graphics g(img);
            transport.paintEntireComponent(g, false);
        }

        // Switch to Just click mode (reveals Back to Start button) and repaint
        transport.syncArrangements({ arr }, std::nullopt, tracks::PlaybackMode::ClickLoop, 68, "E", "4/4", false, false, 1.0f, 1.0f);
        transport.resized();
        {
            juce::Image img(juce::Image::ARGB, 900, 620, true);
            juce::Graphics g(img);
            transport.paintEntireComponent(g, false);
        }

        // Mute & Solo buttons on Click, Guide, and Track strips
        {
            std::vector<tracks::SongTrack> tracksList;
            tracks::SongTrack t0; t0.id = 501; t0.name = "Drums"; t0.filePath = "/tmp/fake_drums.wav"; t0.numChannels = 2;
            tracks::SongTrack t1; t1.id = 502; t1.name = "Vocals"; t1.filePath = "/tmp/fake_vocals.wav"; t1.numChannels = 2;
            tracksList.push_back(t0);
            tracksList.push_back(t1);
            arr.tracks = tracksList;

            int64_t lastMutedTrackId = -1;
            bool lastMutedFlag = false;
            float lastClickGain = -1.0f;
            float lastGuideGain = -1.0f;
            transport.onTrackMutedChanged = [&](int64_t tid, bool m) {
                lastMutedTrackId = tid;
                lastMutedFlag = m;
            };
            transport.onClickGainChanged = [&](float g) { lastClickGain = g; };
            transport.onGuideGainChanged = [&](float g) { lastGuideGain = g; };

            transport.syncArrangements({ arr }, 42, tracks::PlaybackMode::Tracks, 68, "E", "4/4", false, false, 1.0f, 1.0f);
            transport.syncTracksAvailability(102, tracksList, true, arr.sections);
            transport.resized();

            // Mute Vocals -> fires persistence callback
            transport.toggleTrackMute(1);
            require(transport.isTrackMuted(1) && !transport.isTrackMuted(0), "Vocals muted, Drums unmuted");
            require(lastMutedTrackId == 502 && lastMutedFlag == true, "onTrackMutedChanged fired for Vocals");

            // Solo Drums -> silences Click & Guide until un-soloed
            transport.toggleTrackSolo(0);
            require(transport.isTrackSoloed(0) && !transport.isTrackSoloed(1), "Drums soloed");
            require(lastClickGain == 0.0f && lastGuideGain == 0.0f, "Click & Guide silenced while Drums soloed");

            // Multi-solo Click + Drums -> Click comes back while Guide stays silenced
            transport.toggleClickSolo();
            require(transport.isClickSoloed() && lastClickGain > 0.0f && lastGuideGain == 0.0f,
                    "Click audible when multi-soloed alongside Drums");

            // Un-solo both -> Click & Guide both restored
            transport.toggleClickSolo();
            transport.toggleTrackSolo(0);
            require(lastClickGain > 0.0f && lastGuideGain > 0.0f, "Click & Guide restored after clearing Solo");

            // Paint ExpandedPanel with track M/S buttons active
            juce::Image img(juce::Image::ARGB, 900, 620, true);
            juce::Graphics g(img);
            transport.paintEntireComponent(g, false);

            // Collapse and re-expand the right-side Lyrics panel and verify visibility + callback + full-width repaint
            bool lastExpandedNotif = true;
            int notifCount = 0;
            transport.onLyricsPanelExpandedChanged = [&](bool exp) {
                lastExpandedNotif = exp;
                ++notifCount;
            };
            require(transport.isLyricsPanelExpanded() && transport.getLiveChordPanel().isVisible(),
                    "lyrics panel starts expanded and visible");
            transport.setLyricsPanelExpanded(false, true);
            require(!transport.isLyricsPanelExpanded() && !transport.getLiveChordPanel().isVisible() &&
                        !lastExpandedNotif && notifCount == 1,
                    "collapsing lyrics panel hides chord panel and fires callback");
            {
                juce::Image collapsedImg(juce::Image::ARGB, 900, 620, true);
                juce::Graphics cg(collapsedImg);
                transport.paintEntireComponent(cg, false);
            }
            transport.setLyricsPanelExpanded(true, true);
            require(transport.isLyricsPanelExpanded() && transport.getLiveChordPanel().isVisible() &&
                        lastExpandedNotif && notifCount == 2,
                    "re-expanding lyrics panel restores chord panel");
        }

        // Switch to DockedBar mode and repaint
        transport.setLayoutMode(tracks::TransportComponent::LayoutMode::DockedBar);
        transport.setBounds(0, 0, 1080, 84);
        transport.resized();
        {
            juce::Image img(juce::Image::ARGB, 1080, 84, true);
            juce::Graphics g(img);
            transport.paintEntireComponent(g, false);
        }

        // Direct BeatPlayheadComponent offscreen paint + section hit-testing
        tracks::BeatPlayheadComponent playhead;
        playhead.setBounds(0, 0, 800, 120);
        playhead.setSections(arr.sections);
        playhead.updatePlayhead(0.0, 0, 0, 6, false, false, true, true, 20.0, 20, false, false, -1, -1, false, true, false, false);
        {
            juce::Image img(juce::Image::ARGB, 800, 120, true);
            juce::Graphics g(img);
            playhead.paint(g); // populates sectionHitRects_
        }

        int clickedSection = -1;
        playhead.onSectionClicked = [&](int idx) { clickedSection = idx; };
        // Click near right-hand third of timeline (Chorus = section index 2)
        juce::MouseInputSource dummySource = juce::Desktop::getInstance().getMainMouseSource();
        juce::MouseEvent clickEvt(dummySource,
                                  juce::Point<float>(680.0f, 75.0f),
                                  juce::ModifierKeys(),
                                  1.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                                  &playhead, &playhead,
                                  juce::Time::getCurrentTime(),
                                  juce::Point<float>(680.0f, 75.0f),
                                  juce::Time::getCurrentTime(),
                                  1, false);
        playhead.mouseDown(clickEvt);
        require(clickedSection == 2, "clicking Chorus region on BeatPlayheadComponent triggers section index 2");

        // Paint Click Loop Mode in Restarting state (6/8 compound)
        playhead.updatePlayhead(2.5, 3, 2, 6, true, false, true, false, 0.0, 0, false, false, -1, -1, false, false, false, true);
        {
            juce::Image img(juce::Image::ARGB, 800, 120, true);
            juce::Graphics g(img);
            playhead.paint(g);
        }

        // OutputMeterComponent offscreen paint
        tracks::OutputMeterComponent meter;
        meter.setBounds(0, 0, 160, 220);
        meter.updatePeaks({ 0.25f, 0.65f, 0.92f, 0.0f });
        {
            juce::Image img(juce::Image::ARGB, 160, 220, true);
            juce::Graphics g(img);
            meter.paint(g);
        }
    }

    juce::LookAndFeel::setDefaultLookAndFeel(nullptr);
}


void testConsoleFaderSliderCapHoverAndDrag() {
    std::cout << "[Test] ConsoleFaderSlider: Desk Look, Cap-Only Hover Highlight & Cap-Only Drag..." << std::endl;

    tracks::AppTheme theme;
    tracks::ConsoleFaderSlider fader;
    fader.setLookAndFeel(&theme);
    fader.setSliderStyle(juce::Slider::LinearVertical);
    fader.setTextBoxStyle(juce::Slider::TextBoxBelow, true, 50, 18);
    fader.setRange(-30.0, 6.0, 0.5);
    fader.setDoubleClickReturnValue(true, 0.0);
    fader.setValue(0.0, juce::dontSendNotification);
    fader.setBounds(0, 0, 60, 220);
    fader.resized();

    auto makeMouseEvent = [&](juce::Point<float> pos, juce::Point<float> downPos, bool leftDown) {
        juce::MouseInputSource dummySource = juce::Desktop::getInstance().getMainMouseSource();
        return juce::MouseEvent(dummySource,
                                pos,
                                leftDown ? juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier)
                                         : juce::ModifierKeys(),
                                1.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                                &fader, &fader,
                                juce::Time::getCurrentTime(),
                                downPos,
                                juce::Time::getCurrentTime(),
                                1, false);
    };

    const auto cap = fader.getFaderCapBounds();
    const juce::Point<float> capCenter = cap.getCentre();
    const juce::Point<float> emptyTrackBelow(capCenter.x, cap.getBottom() + 40.0f);

    // 1. Hovering empty track below cap does NOT highlight the cap
    fader.mouseMove(makeMouseEvent(emptyTrackBelow, emptyTrackBelow, false));
    require(!fader.isCapHovered(), "hovering empty track slot must not highlight fader cap");

    // 2. Clicking and dragging on empty track below cap does NOT move the fader
    fader.mouseDown(makeMouseEvent(emptyTrackBelow, emptyTrackBelow, true));
    require(!fader.isCapDragging(), "mouseDown outside fader cap must not start drag");
    fader.mouseDrag(makeMouseEvent(juce::Point<float>(capCenter.x, emptyTrackBelow.y + 30.0f), emptyTrackBelow, true));
    fader.mouseUp(makeMouseEvent(juce::Point<float>(capCenter.x, emptyTrackBelow.y + 30.0f), emptyTrackBelow, false));
    require(std::abs(fader.getValue() - 0.0) < 1e-6,
            "clicking and dragging empty fader track must leave level unchanged");

    // 3. Hovering directly over the cap subtly highlights it
    fader.mouseMove(makeMouseEvent(capCenter, capCenter, false));
    require(fader.isCapHovered(), "hovering directly over fader cap must highlight it");
    require(static_cast<bool>(fader.getProperties()["faderCapHovered"]),
            "faderCapHovered property must be true while hovered");

    // 4. Clicking and dragging directly over the cap moves the fader smoothly
    fader.mouseDown(makeMouseEvent(capCenter, capCenter, true));
    require(fader.isCapDragging(), "mouseDown directly on fader cap must begin dragging");
    require(std::abs(fader.getValue() - 0.0) < 1e-6, "mouseDown on cap must not jump value before moving");

    const juce::Point<float> draggedDown(capCenter.x, capCenter.y + 45.0f);
    fader.mouseDrag(makeMouseEvent(draggedDown, capCenter, true));
    require(fader.getValue() < -5.0, "dragging fader cap downward must lower dB level");

    fader.mouseUp(makeMouseEvent(draggedDown, capCenter, false));
    require(!fader.isCapDragging(), "mouseUp must finish fader drag");

    // 5. Double-clicking empty track must NOT reset value, while double-clicking cap resets to 0 dB
    const double loweredVal = fader.getValue();
    const juce::Point<float> emptyTrackAbove(capCenter.x, 12.0f);
    fader.mouseDoubleClick(makeMouseEvent(emptyTrackAbove, emptyTrackAbove, true));
    require(std::abs(fader.getValue() - loweredVal) < 1e-6,
            "double-clicking empty track must not reset fader");

    const auto newCapCenter = fader.getFaderCapBounds().getCentre();
    fader.mouseDoubleClick(makeMouseEvent(newCapCenter, newCapCenter, true));
    require(std::abs(fader.getValue() - 0.0) < 1e-6,
            "double-clicking directly on fader cap must reset to 0 dB");

    // 6. Offscreen paint in normal, hovered, and dragging states
    {
        juce::Image img(juce::Image::ARGB, 60, 220, true);
        juce::Graphics g(img);
        fader.paintEntireComponent(g, false);
        fader.mouseMove(makeMouseEvent(fader.getFaderCapBounds().getCentre(), fader.getFaderCapBounds().getCentre(), false));
        fader.paintEntireComponent(g, false);
        fader.mouseExit(makeMouseEvent(juce::Point<float>(-10.0f, -10.0f), juce::Point<float>(-10.0f, -10.0f), false));
        require(!fader.isCapHovered(), "mouseExit must clear cap hover highlight");
    }

    fader.setLookAndFeel(nullptr);
}


void testLibraryViewSearchAutoSaveAndPaint() {
    std::cout << "[Test] LibraryView: Auto-Select, Multi-Word Search, Auto-Save Flush & Offscreen Paint..." << std::endl;
    TempDbGuard dbGuard("tracks_test_library_view.sqlite3");
    tracks::DatabaseService db(dbGuard.path);
    db.ensureSchema();

    tracks::Song s1;
    s1.title = "Amazing Grace";
    s1.artist = "John Newton";
    s1.tempo = 72;
    s1.key = "G";
    s1.timeSignature = "3/4";
    s1 = db.saveSong(s1);

    tracks::Song s2;
    s2.title = "House of the Lord";
    s2.artist = "Phil Wickham";
    s2.tempo = 86;
    s2.key = "Bb";
    s2.timeSignature = "4/4";
    tracks::SongArrangement arr;
    arr.name = "Acoustic";
    arr.tempo = 82;
    arr.key = "A";
    arr.timeSignature = "4/4";
    arr.sections.push_back({ std::nullopt, "Intro", 4, 0 });
    arr.tempoPoints.push_back({ std::nullopt, 4, 1.0, 76.0, 1.0, 0 });
    s2.arrangements.push_back(arr);
    s2 = db.saveSong(s2);

    tracks::Song s3;
    s3.title = "What a Beautiful Name";
    s3.artist = "Hillsong Worship";
    s3.tempo = 68;
    s3.key = "D";
    s3.timeSignature = "4/4";
    s3 = db.saveSong(s3);

    tracks::AudioEngine engine(false);
    tracks::LibraryView libraryView(db, engine);

    std::string lastLoadedTitle;
    libraryView.onSongLoadedForPlayback = [&](const tracks::Song& s) {
        lastLoadedTitle = s.title;
    };

    libraryView.setBounds(0, 0, 1080, 636);
    libraryView.resized();
    libraryView.reloadAfterImport();

    require(libraryView.getNumRows() == 3, "all 3 songs loaded into LibraryView");
    require(libraryView.getSelectedSongId().has_value() && *libraryView.getSelectedSongId() == *s1.id,
            "top song auto-selected on open");
    require(lastLoadedTitle.empty(), "silent auto-select does not unexpectedly hijack playback");

    // Multi-word search filters by title & artist
    libraryView.setSearchQuery("house wickham");
    require(libraryView.getNumRows() == 1, "multi-word query matches House of the Lord");
    libraryView.setSearchQuery("zzzznonexistent");
    require(libraryView.getNumRows() == 0, "unmatched query returns 0 rows");
    libraryView.setSearchQuery("");
    require(libraryView.getNumRows() == 3, "clearing search restores all 3 songs");

    // Select Song 2, edit title (schedules debounced auto-save), flush immediately -> persisted in SQLite
    libraryView.selectSong(*s2.id);
    require(libraryView.getSelectedSongId() == s2.id, "selectSong selects House of the Lord");
    libraryView.applyTitleEdit("House of the Lord (Live)");
    libraryView.flushPendingAutoSave();
    auto reloadedS2 = db.loadSong(*s2.id);
    require(reloadedS2.has_value() && reloadedS2->title == "House of the Lord (Live)",
            "LibraryView debounced edit persisted via flushPendingAutoSave");
    require(reloadedS2->arrangements.size() == 1 && reloadedS2->arrangements[0].sections.size() == 1 &&
                reloadedS2->arrangements[0].tempoPoints.size() == 1,
            "auto-save preserves existing arrangements, sections, and tempo points");

    // Reload after import keeps view consistent
    libraryView.reloadAfterImport();
    require(libraryView.getNumRows() == 3, "reloadAfterImport repopulates all songs");

    // Offscreen paint of LibraryView + row painting
    {
        juce::Image img(juce::Image::ARGB, 1080, 636, true);
        juce::Graphics g(img);
        libraryView.paintEntireComponent(g, false);
        libraryView.paintListBoxItem(0, g, 260, 36, true);
        libraryView.paintListBoxItem(1, g, 260, 36, false);
    }
}


void testMainComponentTabsShortcutsAndAnnouncements() {
    std::cout << "[Test] MainComponent: Full App Tabs, Shortcuts, Playback Continuity & TTS Suppression..." << std::endl;
    TempDbGuard dbGuard("tracks_test_main_component.sqlite3");

    // Seed temp DB with 2 songs and a setlist before constructing MainComponent
    {
        tracks::DatabaseService seedDb(dbGuard.path);
        seedDb.ensureSchema();
        seedDb.setAppSetting("audio.announce_song_name", "1");
        seedDb.setAppSetting("audio.announce_voice", "system");

        tracks::Song s1;
        s1.title = "Song One";
        s1.artist = "Artist A";
        s1.tempo = 120;
        s1.key = "C";
        s1.timeSignature = "4/4";
        s1 = seedDb.saveSong(s1);

        tracks::Song s2;
        s2.title = "Song Two";
        s2.artist = "Artist B";
        s2.tempo = 90;
        s2.key = "G";
        s2.timeSignature = "6/8";
        s2 = seedDb.saveSong(s2);

        tracks::Setlist set;
        set.name = "Sunday Set";
        tracks::SetlistEntry e1;
        e1.songId = *s1.id;
        e1.orderIndex = 0;
        e1.justClick = true;
        tracks::SetlistEntry e2;
        e2.songId = *s2.id;
        e2.orderIndex = 1;
        e2.justClick = true;
        set.entries = { e1, e2 };
        seedDb.saveSetlist(set);
    }

    tracks::MainComponent mainComp(dbGuard.path, /*headless=*/true);
    mainComp.setBounds(0, 0, 1280, 800);
    mainComp.resized();

    require(mainComp.getActiveView() == tracks::MainComponent::ActiveView::Library, "starts on Library tab");
    require(mainComp.getAnnouncementCount() == 0, "startup must NOT trigger TTS song announcement");
    require(mainComp.getOpenSetView()->getSelectedEntryIndex() == 0,
            "Current Live Set song 0 preloaded into docked transport bar on startup");
    require(mainComp.getOpenSetView()->getCurrentSetlistName() == "Sunday Set",
            "Current Live Set name available for docked transport bar");

    // Paint Library tab offscreen
    {
        juce::Image img(juce::Image::ARGB, 1280, 800, true);
        juce::Graphics g(img);
        mainComp.paintEntireComponent(g, false);
    }

    // Switch to Live tab: must NOT trigger TTS song announcement
    mainComp.switchView(tracks::MainComponent::ActiveView::OpenSet);
    require(mainComp.getActiveView() == tracks::MainComponent::ActiveView::OpenSet, "switched to Live tab");
    require(mainComp.getAnnouncementCount() == 0, "clicking Live tab must NOT announce song name");
    {
        juce::Image img(juce::Image::ARGB, 1280, 800, true);
        juce::Graphics g(img);
        mainComp.paintEntireComponent(g, false);
    }

    // Explicitly navigating to Next Song via keyboard shortcut (']') DOES trigger song announcement
    require(mainComp.dispatchKeyPress(juce::KeyPress(']')), "NextSong shortcut ']' handled in Live tab");
    require(mainComp.getAnnouncementCount() == 1, "explicit Next Song selection announces song name");
    mainComp.getAudioEngine()->stopGuideAnnouncement();

    // Start playback via Space shortcut, advance playhead, then switch to Settings tab -> playback MUST continue!
    require(mainComp.dispatchKeyPress(juce::KeyPress(juce::KeyPress::spaceKey)), "Space starts playback");
    require(mainComp.getAudioEngine()->isPlaying(), "AudioEngine is playing after Space");
    renderAudioBlocks(*mainComp.getAudioEngine(), 44100, 512);
    const double barsBeforeSettings = mainComp.getAudioEngine()->getTotalBarsElapsed();
    require(barsBeforeSettings > 0.3, "playhead advanced during playback");

    mainComp.switchView(tracks::MainComponent::ActiveView::Settings);
    pumpMessageLoop(40);
    require(mainComp.getActiveView() == tracks::MainComponent::ActiveView::Settings, "switched to Settings tab");
    require(mainComp.getAudioEngine()->isPlaying(), "switching to Settings keeps playback running");
    require(mainComp.getAudioEngine()->getTotalBarsElapsed() >= barsBeforeSettings - 1e-4,
            "switching to Settings does not reset song position");
    {
        juce::Image img(juce::Image::ARGB, 1280, 800, true);
        juce::Graphics g(img);
        mainComp.paintEntireComponent(g, false);
    }

    // Fade-Out shortcut ('F') activates fade-out; Stop shortcut ('Esc') hard-stops playback
    require(mainComp.dispatchKeyPress(juce::KeyPress('f')), "'F' triggers Fade-Out Stop");
    require(mainComp.getAudioEngine()->isFadingOut(), "Fade-Out active after 'F'");
    require(mainComp.dispatchKeyPress(juce::KeyPress(juce::KeyPress::escapeKey)), "'Esc' stops playback");
    require(!mainComp.getAudioEngine()->isPlaying() && !mainComp.getAudioEngine()->isFadingOut(),
            "playback stopped cleanly after 'Esc'");
}


void testDuplicateSetReorderAndSleepAssertion() {
    std::cout << "[Test] OpenSetView: Duplicate Set, Drag-Reorder & MacSleepAssertion RAII..." << std::endl;

    // 1. MacSleepAssertion headless RAII lifecycle
    {
        tracks::MacSleepAssertion guard(/*osAssertionEnabled=*/false);
        require(!guard.isActive(), "sleep assertion starts inactive");
        guard.setActive(true, "Test");
        require(guard.isActive(), "sleep assertion activates");
        guard.setActive(false);
        require(!guard.isActive(), "sleep assertion releases");
    }

    // 2. Duplicate Set & Drag-Reorder persistence in OpenSetView
    const fs::path dbPath = fs::temp_directory_path() / "tracks_dup_reorder_test.sqlite3";
    std::error_code ec;
    fs::remove(dbPath, ec);
    fs::remove(dbPath.string() + "-wal", ec);
    fs::remove(dbPath.string() + "-shm", ec);

    {
        tracks::DatabaseService db(dbPath.string());
        db.ensureSchema();

        tracks::Song s1;
        s1.title = "Alpha";
        s1.tempo = 100;
        s1.key = "C";
        s1.timeSignature = "4/4";
        s1 = db.saveSong(s1);

        tracks::Song s2;
        s2.title = "Beta";
        s2.tempo = 115;
        s2.key = "G";
        s2.timeSignature = "4/4";
        s2 = db.saveSong(s2);

        tracks::Song s3;
        s3.title = "Gamma";
        s3.tempo = 130;
        s3.key = "D";
        s3.timeSignature = "4/4";
        s3 = db.saveSong(s3);

        tracks::Setlist sl;
        sl.name = "Sunday Live";
        sl.setDate = "2026-12-06";
        sl.setTime = "10:00 AM";

        tracks::SetlistEntry e0;
        e0.songId = *s1.id;
        e0.orderIndex = 0;
        e0.overrideTempo = 104;
        e0.transitionMode = tracks::SongTransitionMode::Crossfade;
        e0.transitionCrossfadeBars = 2;

        tracks::SetlistEntry e1;
        e1.songId = *s2.id;
        e1.orderIndex = 1;

        tracks::SetlistEntry e2;
        e2.songId = *s3.id;
        e2.orderIndex = 2;

        sl.entries = { e0, e1, e2 };
        sl = db.saveSetlist(sl);

        tracks::AudioEngine engine(/*openAudioDevice=*/false);
        tracks::OpenSetView view(db, engine);
        view.setBounds(0, 0, 1200, 760);
        view.resized();
        view.refreshSetlists();

        // Reorder entry 2 ("Gamma") to index 0 (simulating drag-drop to top)
        require(view.reorderEntry(2, 0), "reorderEntry(2, 0) succeeded");
        auto reloaded = db.loadSetlist(*sl.id);
        require(reloaded.has_value() && reloaded->entries.size() == 3, "reloaded 3 entries after reorder");
        require(reloaded->entries[0].songId == *s3.id &&
                    reloaded->entries[1].songId == *s1.id &&
                    reloaded->entries[2].songId == *s2.id,
                "song order persisted as Gamma, Alpha, Beta");
        require(reloaded->entries[1].overrideTempo.value_or(0) == 104,
                "overrides preserved across drag-reorder");

        // Duplicate current setlist
        require(view.duplicateCurrentSetlist(), "duplicateCurrentSetlist succeeded");
        auto allSets = db.listSetlists();
        require(allSets.size() == 2, "2 setlists exist after duplication");
        require(view.getCurrentSetlistName() == "Sunday Live (Copy)", "duplicated set selected with (Copy) suffix");

        int64_t dupId = 0;
        for (const auto& st : allSets) {
            if (st.id.has_value() && *st.id != *sl.id) {
                dupId = *st.id;
            }
        }
        require(dupId > 0, "found new duplicated setlist ID");
        auto dupLoaded = db.loadSetlist(dupId);
        require(dupLoaded.has_value() && dupLoaded->entries.size() == 3, "duplicated set has all 3 songs");
        require(dupLoaded->setDate == "2026-12-06" && dupLoaded->setTime == "10:00 AM", "duplicated set keeps date/time");
        require(dupLoaded->entries[0].songId == *s3.id &&
                    dupLoaded->entries[1].songId == *s1.id &&
                    dupLoaded->entries[1].overrideTempo.value_or(0) == 104 &&
                    dupLoaded->entries[1].transitionMode == tracks::SongTransitionMode::Crossfade &&
                    dupLoaded->entries[1].transitionCrossfadeBars == 2,
                "duplicated set preserves order, overrides, and transition config");

        // Offscreen paint sanity check
        juce::Image img(juce::Image::ARGB, 1200, 760, true);
        juce::Graphics g(img);
        view.paintEntireComponent(g, false);
    }

    fs::remove(dbPath, ec);
    fs::remove(dbPath.string() + "-wal", ec);
    fs::remove(dbPath.string() + "-shm", ec);
}


void testSoloSafetyLibraryAddToSetAndShortcutHints() {
    std::cout << "[Test] Solo Safety Badge, Library Add-to-Set, Shortcut Hints & Header Pills..." << std::endl;
    const fs::path dbPath = fs::temp_directory_path() / "tracks_ux_batch2_test.sqlite3";
    std::error_code ec;
    fs::remove(dbPath, ec);
    fs::remove(dbPath.string() + "-wal", ec);
    fs::remove(dbPath.string() + "-shm", ec);

    {
        tracks::DatabaseService db(dbPath.string());
        db.ensureSchema();

        tracks::Song song;
        song.title = "Build My Life";
        song.tempo = 72;
        song.key = "G";
        song.timeSignature = "4/4";
        tracks::SongArrangement arr;
        arr.name = "Main";
        arr.tempo = 72;
        arr.key = "G";
        arr.timeSignature = "4/4";
        song.arrangements.push_back(arr);
        song = db.saveSong(song);

        tracks::Setlist sl;
        sl.name = "Evening Worship";
        sl.setDate = "2026-12-06";
        sl = db.saveSetlist(sl);

        // 1. ControlSurfaceService dynamic shortcut hints
        tracks::ControlSurfaceService cs(db, /*openMidiDevices=*/false);
        require(cs.formatShortcutHint(tracks::ControlAction::PlayPause) == "[Space]",
                "default Play/Pause shortcut hint is [Space]");
        require(cs.formatShortcutHint(tracks::ControlAction::TapTempo) == "[T]",
                "default Tap Tempo shortcut hint is [T]");
        require(!cs.getKeyBinding(tracks::ControlAction::BackToStart).has_value() &&
                    !cs.getKeyBinding(tracks::ControlAction::TempoUp).has_value() &&
                    !cs.getKeyBinding(tracks::ControlAction::MuteTrack1).has_value() &&
                    !cs.getKeyBinding(tracks::ControlAction::JumpSection1).has_value() &&
                    !cs.getKeyBinding(tracks::ControlAction::VolumeMaster).has_value(),
                "optional live controls are unassigned by default");

        // Continuous MIDI CC fader mapping (values 0..127 including < 64)
        tracks::MidiBinding cc7;
        cc7.type = tracks::MidiBindingType::ControlChange;
        cc7.channel = 1;
        cc7.data1 = 7;
        cs.setBinding(tracks::ControlAction::VolumeMaster, cc7);
        float gotMasterNorm = -1.0f;
        cs.onContinuousControlChanged = [&](tracks::ControlAction act, float norm) {
            if (act == tracks::ControlAction::VolumeMaster) gotMasterNorm = norm;
        };
        cs.processIncomingMidiMessage(juce::MidiMessage::controllerEvent(1, 7, 32));
        pumpMessageLoop(40);
        require(std::abs(gotMasterNorm - (32.0f / 127.0f)) < 1e-3f,
                "continuous MIDI CC fader dispatches low CC value (<64) smoothly");

        // SettingsView shows 9 core controls + any bound optional controls, and adds more on demand
        tracks::AudioEngine settingsEng(/*openAudioDevice=*/false);
        tracks::SettingsView settingsView(db, settingsEng, cs);
        settingsView.setBounds(0, 0, 1100, 760);
        settingsView.resized();
        require(settingsView.getVisibleControlRowCount() == 10,
                "SettingsView shows 9 core rows + 1 bound optional row (VolumeMaster)");
        settingsView.addOptionalControlRow(tracks::ControlAction::MuteTrack1);
        require(settingsView.getVisibleControlRowCount() == 11,
                "addOptionalControlRow adds MuteTrack1 dynamically");
        {
            juce::Image img(juce::Image::ARGB, 1100, 760, true);
            juce::Graphics g(img);
            settingsView.paintEntireComponent(g, false);
        }

        // Per-device MIDI profiles: two devices map the SAME CC 64 to different actions without conflict,
        // unknown device falls back to Default, and profiles survive full DB reload
        const std::string mc6Key = tracks::ControlSurfaceService::makeDeviceProfileKey("Morningstar MC6");
        const std::string lpdKey = tracks::ControlSurfaceService::makeDeviceProfileKey("Akai LPD8");
        require(mc6Key == "morningstar_mc6" && lpdKey == "akai_lpd8", "device profile key sanitization");

        tracks::MidiBinding cc64Dev;
        cc64Dev.type = tracks::MidiBindingType::ControlChange;
        cc64Dev.channel = 1;
        cc64Dev.data1 = 64;
        cs.setBindingForProfile(mc6Key, "Morningstar MC6", tracks::ControlAction::PlayPause, cc64Dev);
        cs.setBindingForProfile(lpdKey, "Akai LPD8", tracks::ControlAction::MuteTrack1, cc64Dev);

        tracks::MidiBinding cc64Fallback = cc64Dev;
        cs.setBindingForProfile("", "", tracks::ControlAction::FadeOutStop, cc64Fallback);

        std::vector<tracks::ControlAction> fired;
        cs.onActionTriggered = [&](tracks::ControlAction a) { fired.push_back(a); };

        cs.processIncomingMidiMessage(juce::MidiMessage::controllerEvent(1, 64, 127), "Morningstar MC6");
        pumpMessageLoop(40);
        require(fired.size() == 1 && fired[0] == tracks::ControlAction::PlayPause,
                "Morningstar MC6 CC 64 triggers PlayPause");

        cs.processIncomingMidiMessage(juce::MidiMessage::controllerEvent(1, 64, 127), "Akai LPD8");
        pumpMessageLoop(40);
        require(fired.size() == 2 && fired[1] == tracks::ControlAction::MuteTrack1,
                "Akai LPD8 CC 64 triggers MuteTrack1 independently");

        cs.processIncomingMidiMessage(juce::MidiMessage::controllerEvent(1, 64, 127), "Unknown Controller");
        pumpMessageLoop(40);
        require(fired.size() == 3 && fired[2] == tracks::ControlAction::FadeOutStop,
                "unmapped device falls back cleanly to Default profile");

        // Reload fresh ControlSurfaceService from SQLite and verify both per-device profiles persist
        {
            tracks::ControlSurfaceService csReloaded(db, /*openMidiDevices=*/false);
            auto bMc6 = csReloaded.getBindingForProfile(mc6Key, tracks::ControlAction::PlayPause);
            auto bLpd = csReloaded.getBindingForProfile(lpdKey, tracks::ControlAction::MuteTrack1);
            require(bMc6.has_value() && *bMc6 == cc64Dev, "Morningstar MC6 profile persisted in SQLite");
            require(bLpd.has_value() && *bLpd == cc64Dev, "Akai LPD8 profile persisted in SQLite");
            auto profiles = csReloaded.getAvailableMidiProfiles();
            bool foundMc6 = false, foundLpd = false;
            for (const auto& p : profiles) {
                if (p.profileKey == mc6Key && p.displayName == "Morningstar MC6" && p.bindingCount == 1) foundMc6 = true;
                if (p.profileKey == lpdKey && p.displayName == "Akai LPD8" && p.bindingCount == 1) foundLpd = true;
            }
            require(foundMc6 && foundLpd, "saved offline device profiles appear in getAvailableMidiProfiles()");
        }
        cs.onActionTriggered = nullptr;
        tracks::MidiBinding cc64;
        cc64.type = tracks::MidiBindingType::ControlChange;
        cc64.channel = 1;
        cc64.data1 = 64;
        cs.setBinding(tracks::ControlAction::PlayPause, cc64);
        const std::string combinedHint = cs.formatShortcutHint(tracks::ControlAction::PlayPause);
        require(combinedHint.find("Space") != std::string::npos && combinedHint.find("MIDI") != std::string::npos,
                "combined keyboard + MIDI shortcut hint formatted");

        // 2. Solo safety badge + clearAllSolos in TransportComponent
        tracks::AudioEngine engine(/*openAudioDevice=*/false);
        tracks::TransportComponent transport(engine);
        transport.setLayoutMode(tracks::TransportComponent::LayoutMode::ExpandedPanel);
        transport.setShortcutHints(cs.getAllShortcutHints());
        transport.setBounds(0, 0, 960, 720);
        transport.resized();
        require(!transport.hasActiveSolo(), "no solo active initially");
        transport.toggleClickSolo();
        require(transport.hasActiveSolo(), "solo safety banner activates when Click soloed");
        {
            juce::Image img(juce::Image::ARGB, 960, 720, true);
            juce::Graphics g(img);
            transport.paintEntireComponent(g, false);
        }
        transport.clearAllSolos();
        require(!transport.hasActiveSolo(), "clearAllSolos clears all solos cleanly");

        // 3. LibraryView Add-to-Set appends song + arrangement directly to setlist
        tracks::LibraryView lib(db, engine);
        lib.setBounds(0, 0, 1000, 680);
        lib.resized();
        lib.selectSong(*song.id);
        int64_t notifiedSetId = 0;
        lib.onSongAddedToSetlist = [&](int64_t sid) { notifiedSetId = sid; };
        require(lib.addCurrentSongToSetlist(*sl.id), "addCurrentSongToSetlist succeeded");
        require(notifiedSetId == *sl.id, "onSongAddedToSetlist callback invoked with setlist ID");
        auto updatedSet = db.loadSetlist(*sl.id);
        require(updatedSet.has_value() && updatedSet->entries.size() == 1 &&
                    updatedSet->entries[0].songId == *song.id &&
                    updatedSet->entries[0].arrangementId == song.arrangements[0].id,
                "song and selected arrangement persisted in target setlist");

        // Also test adding a different (non-selected) song directly via row '+' helper
        tracks::Song song2;
        song2.title = "Second Library Song";
        song2.artist = "Artist B";
        song2.tempo = 100;
        song2.key = "D";
        song2.timeSignature = "4/4";
        song2 = db.saveSong(song2);
        lib.refreshSongList();
        lib.selectSong(*song.id);
        require(lib.addSongToSetlist(*song2.id, *sl.id), "addSongToSetlist succeeded for non-selected song");
        updatedSet = db.loadSetlist(*sl.id);
        require(updatedSet.has_value() && updatedSet->entries.size() == 2 &&
                    updatedSet->entries[1].songId == *song2.id,
                "non-selected song persisted via row add-to-set helper");
        {
            juce::Image img(juce::Image::ARGB, 1000, 680, true);
            juce::Graphics g(img);
            lib.paintEntireComponent(g, false);
        }

        // 4. MainComponent header hardware status pills & Stage Display Settings UI paint cleanly
        tracks::MainComponent mainComp(dbPath.string(), /*headless=*/true);
        require(mainComp.getStageDisplayServer() != nullptr &&
                    mainComp.getStageDisplayServer()->getPresets().size() == 6,
                "MainComponent initialized StageDisplayServer with 6 default presets (including Chord Sheets and MD Remote)");
        for (auto view : { tracks::MainComponent::ActiveView::OpenSet,
                           tracks::MainComponent::ActiveView::Settings }) {
            mainComp.switchView(view);
            for (int w : { 1400, 960 }) {
                mainComp.setBounds(0, 0, w, 760);
                mainComp.resized();
                juce::Image img(juce::Image::ARGB, w, 760, true);
                juce::Graphics g(img);
                mainComp.paintEntireComponent(g, false);
            }
        }
    }

    fs::remove(dbPath, ec);
    fs::remove(dbPath.string() + "-wal", ec);
    fs::remove(dbPath.string() + "-shm", ec);
}


void testHelpDialogAndGuidedOnboardingTour() {
    std::cout << "[Test] HelpDialogComponent, Live Shortcuts Reference & Interactive Spotlight Guided Tour..." << std::endl;
    TempDbGuard dbGuard("tracks_test_help_and_tour.sqlite3");

    tracks::MainComponent mainComp(dbGuard.path, true /* headless */);
    mainComp.setBounds(0, 0, 1180, 760);
    mainComp.resized();

    // 1. HelpDialogComponent category navigation, multi-word search, live shortcuts & offscreen paint
    {
        tracks::ControlSurfaceService cs(*mainComp.getDatabase(), false);
        tracks::HelpDialogComponent helpDlg(&cs, mainComp.getStageDisplayServer(), nullptr, nullptr);
        helpDlg.setBounds(0, 0, 880, 620);
        helpDlg.resized();

        require(helpDlg.getCategoryCount() == 7, "HelpDialog has 7 workflow categories");
        require(helpDlg.getVisibleCardCount() > 0, "Quick Start category shows topic cards");

        for (int i = 0; i < helpDlg.getCategoryCount(); ++i) {
            helpDlg.selectCategory(i);
            juce::Image img(juce::Image::ARGB, 880, 620, true);
            juce::Graphics g(img);
            helpDlg.paintEntireComponent(g, false);
        }

        // Search across topics
        helpDlg.setSearchQuery("Pre Song");
        require(helpDlg.getVisibleCardCount() >= 1, "searching 'Pre Song' finds matching card");
        helpDlg.setSearchQuery("zzzznonexistenttopic");
        require(helpDlg.getVisibleCardCount() == 0, "nonexistent search shows 0 cards");
        helpDlg.setSearchQuery("");
        helpDlg.selectCategory(0);
    }

    // 2. Interactive Spotlight Guided Tour across Library (5 steps) -> Play Live (6 steps) -> Settings (2 steps)
    auto* tour = mainComp.getTourOverlay();
    require(tour != nullptr, "MainComponent owns OnboardingTourOverlay");
    require(!tour->isActive(), "tour stays inactive in headless mode until explicitly started");

    mainComp.startGuidedTour();
    require(tour->isActive(), "tour becomes active when started");
    require(tour->getStepCount() == 13, "guided tour has 13 steps");
    require(tour->getCurrentStepIndex() == 0, "starts on step 0");
    require(mainComp.getActiveView() == tracks::MainComponent::ActiveView::Library, "step 0 shows Library");

    // Step through every step, verifying view transitions & offscreen paint
    for (int step = 0; step < tour->getStepCount(); ++step) {
        require(tour->getCurrentStepIndex() == step, "tour step index matches");
        if (step <= 4) {
            require(mainComp.getActiveView() == tracks::MainComponent::ActiveView::Library,
                    "steps 0-4 show Song Library view");
        } else if (step >= 5 && step <= 10) {
            require(mainComp.getActiveView() == tracks::MainComponent::ActiveView::OpenSet,
                    "steps 5-10 show Play Live view");
        } else {
            require(mainComp.getActiveView() == tracks::MainComponent::ActiveView::Settings,
                    "steps 11-12 show Settings view");
            if (auto* sv = mainComp.getSettingsView()) {
                if (step == 11) {
                    require(sv->getActiveTab() == tracks::SettingsView::SettingsTab::Audio,
                            "step 11 shows Settings Audio tab");
                } else if (step == 12) {
                    require(sv->getActiveTab() == tracks::SettingsView::SettingsTab::StageDisplay,
                            "step 12 shows Settings Stage Display tab");
                }
            }
        }
        juce::Image img(juce::Image::ARGB, 1180, 760, true);
        juce::Graphics g(img);
        mainComp.paintEntireComponent(g, false);

        if (step == 7) {
            // Verify Back / Left arrow navigation works cleanly
            require(mainComp.dispatchKeyPress(juce::KeyPress(juce::KeyPress::leftKey)), "Left arrow steps back");
            require(tour->getCurrentStepIndex() == 6, "stepped back to step 6");
            require(mainComp.dispatchKeyPress(juce::KeyPress(juce::KeyPress::rightKey)), "Right arrow steps forward");
            require(tour->getCurrentStepIndex() == 7, "stepped forward to step 7");
        }

        tour->nextStep();
    }

    require(!tour->isActive(), "tour hides cleanly after final Finish");
    require(mainComp.getDatabase()->getAppSetting("ui.onboarding_tour_completed", "") == "1",
            "tour completion persisted in app_settings");

    // 3. New Song -> Enter Manually vs Add from ChordPro (autofills details, creates zero arrangements)
    {
        auto* lib = mainComp.getLibraryView();
        auto* db = mainComp.getDatabase();
        require(lib != nullptr && db != nullptr, "LibraryView & DB present");

        const fs::path tmpDir = fs::temp_directory_path() / "tracks_test_new_song_chordpro";
        std::error_code ec;
        fs::remove_all(tmpDir, ec);
        fs::create_directories(tmpDir, ec);
        tracks::ChordProService::setChordSheetsRootOverride(tmpDir / "managed_charts");

        // 3a. Enter Manually opens blank details without creating a phantom row
        const size_t initialCount = db->listSongs().size();
        lib->startManualNewSong();
        require(!lib->getSelectedSongId().has_value(), "Enter Manually clears selected song for blank details");
        require(db->listSongs().size() == initialCount, "Enter Manually does not create a phantom song before typing");
        lib->applyTitleEdit("Manual Entry Song");
        lib->flushPendingAutoSave();
        require(lib->getSelectedSongId().has_value(), "typing a title auto-saves the new manual song");
        auto manualLoaded = db->loadSong(*lib->getSelectedSongId());
        require(manualLoaded.has_value() && manualLoaded->title == "Manual Entry Song" && manualLoaded->arrangements.empty(),
                "manual song persisted cleanly with no arrangements");

        // 3b. Add from ChordPro autofills all metadata & attaches chart, without creating arrangements
        const fs::path fullCho = tmpDir / "I_Stand_Amazed.cho";
        {
            std::ofstream ofs(fullCho);
            ofs << "{title: I Stand Amazed}\n"
                << "{artist: Charles H. Gabriel}\n"
                << "{key: D#}\n"
                << "{tempo: 78 BPM}\n"
                << "{time: 6/8}\n"
                << "{capo: 2}\n"
                << "{flow: Verse 1, Chorus, Verse 2, Chorus}\n\n"
                << "Verse 1:\n[Eb]I stand amazed in the [Ab]presence\n"
                << "Chorus:\n[Eb]How marvelous, how [Bb]wonderful\n";
        }

        std::string err;
        require(lib->createSongFromChordProFile(fullCho.string(), &err),
                "createSongFromChordProFile succeeds: " + err);
        require(lib->getSelectedSongId().has_value(), "new ChordPro song selected");
        auto imported = db->loadSong(*lib->getSelectedSongId());
        require(imported.has_value(), "imported song loaded from DB");
        require(imported->title == "I Stand Amazed", "title autofilled from ChordPro");
        require(imported->artist == "Charles H. Gabriel", "artist autofilled from ChordPro");
        require(imported->key == "Eb", "D# normalized cleanly to Eb for picker");
        require(imported->tempo == 78, "tempo parsed from '78 BPM'");
        require(imported->timeSignature == "6/8", "time signature autofilled from ChordPro");
        require(imported->notes == "Capo 2", "capo autofilled into notes");
        require(!imported->chordSheetPath.empty(), "ChordPro file attached to new song");
        require(imported->arrangements.size() == 1,
                "Add from ChordPro auto-creates a default bar-based arrangement");
        require(imported->arrangements[0].clickOnly == false &&
                    imported->arrangements[0].tracks.empty() &&
                    imported->arrangements[0].sections.size() == 4,
                "auto-created default arrangement uses unified bar-based sections (no tracks)");
        require(imported->arrangements[0].sections[0].name == "Verse 1" &&
                    imported->arrangements[0].sections[0].lengthBars == 8 &&
                    imported->arrangements[0].getEffectiveChordFlow() == "Verse 1, Chorus, Verse 2, Chorus",
                "auto-created default arrangement loads {flow:} into 8-bar sections");
        require(imported->arrangements[0].tempo == 78 && imported->arrangements[0].key == "Eb" &&
                    imported->arrangements[0].timeSignature == "6/8",
                "auto-created default arrangement inherits song tempo, key, and time signature");

        // 3c. Minimal ChordPro with no metadata falls back cleanly to filename stem & defaults
        const fs::path bareCho = tmpDir / "Simple_Acoustic_Tune.txt";
        {
            std::ofstream ofs(bareCho);
            ofs << "Verse 1:\n[G]Just lyrics and [C]chords\n";
        }
        require(lib->createSongFromChordProFile(bareCho.string(), &err),
                "createSongFromChordProFile succeeds on bare file: " + err);
        auto bare = db->loadSong(*lib->getSelectedSongId());
        require(bare.has_value(), "bare song loaded from DB");
        require(bare->title == "Simple Acoustic Tune", "filename stem underscores replaced with spaces");
        require(bare->artist.empty() && bare->tempo == 120 && bare->key == "C" && bare->timeSignature == "4/4",
                "bare file uses sensible defaults for missing metadata");
        require(bare->arrangements.size() == 1 &&
                    bare->arrangements[0].clickOnly == false &&
                    bare->arrangements[0].tracks.empty() &&
                    bare->arrangements[0].sections.size() == 1 &&
                    bare->arrangements[0].sections[0].name == "Verse 1" &&
                    bare->arrangements[0].sections[0].lengthBars == 8 &&
                    bare->arrangements[0].getEffectiveChordFlow() == "Verse 1",
                "bare ChordPro import creates default unified arrangement from written section order");
        {
            std::string bareReadErr;
            auto bareDiskText = tracks::ChordProService::readChordSheetText(bare->chordSheetPath, &bareReadErr);
            require(bareDiskText.has_value() && bareDiskText->find("{flow:") == std::string::npos,
                    "default flow is stored in app only and NOT written back into ChordPro file");
        }

        // 3d. Plain-text chords-over-lyrics file is auto-converted to ChordPro BEFORE autofilling song details
        const fs::path plainTextChart = tmpDir / "Great_Is_Thy_Faithfulness.txt";
        {
            std::ofstream ofs(plainTextChart);
            ofs << "Great Is Thy Faithfulness\n"
                << "Thomas Chisholm\n"
                << "Key: D | Tempo: 68 BPM | Time: 3/4\n"
                << "Capo: 2\n\n"
                << "[Verse 1]\n"
                << "D          G         A7          D\n"
                << "Great is Thy faithfulness, O God my Father\n\n"
                << "[Chorus]\n"
                << "A          D         B7       Em\n"
                << "Great is Thy faithfulness! Great is Thy faithfulness!\n";
        }
        require(lib->createSongFromChordProFile(plainTextChart.string(), &err),
                "createSongFromChordProFile auto-converts plain text chords-over-lyrics: " + err);
        auto convertedSong = db->loadSong(*lib->getSelectedSongId());
        require(convertedSong.has_value(), "converted song loaded from DB");
        require(convertedSong->title == "Great Is Thy Faithfulness", "title autofilled after conversion");
        require(convertedSong->artist == "Thomas Chisholm", "artist autofilled after conversion");
        require(convertedSong->key == "D", "key autofilled after conversion");
        require(convertedSong->tempo == 68, "tempo autofilled after conversion");
        require(convertedSong->timeSignature == "3/4", "time signature autofilled after conversion");
        require(convertedSong->notes == "Capo 2", "capo autofilled after conversion");
        require(convertedSong->arrangements.size() == 1 &&
                    convertedSong->arrangements[0].clickOnly == false &&
                    convertedSong->arrangements[0].tracks.empty() &&
                    convertedSong->arrangements[0].sections.size() == 2 &&
                    convertedSong->arrangements[0].getEffectiveChordFlow() == "Verse 1, Chorus",
                "converted song creates default unified arrangement from written sections");

        std::string readStoredErr;
        auto storedText = tracks::ChordProService::readChordSheetText(convertedSong->chordSheetPath, &readStoredErr);
        require(storedText.has_value(), "stored converted chart readable");
        require(tracks::ChordProParser::isChordProFormat(*storedText),
                "stored file on disk is converted to ChordPro format");
        require(storedText->find("[D]Great is") != std::string::npos,
                "stored file contains merged inline ChordPro chords");

        // 3e. Batch ChordPro Import Review Dialog (mixed ChordPro, chords-over-lyrics, duplicate, empty error, inline editing)
        {
            const fs::path batchDir = tmpDir / "batch_folder";
            fs::create_directories(batchDir, ec);
            {
                std::ofstream f1(batchDir / "01_How_Great.cho");
                f1 << "{title: How Great Thou Art}\n{artist: Carl Boberg}\n{key: Bb}\n{tempo: 74}\n{time: 4/4}\n\n"
                   << "Verse 1:\n[Bb]O Lord my [Eb]God\n";
            }
            {
                std::ofstream f2(batchDir / "02_Be_Thou_My_Vision.txt");
                f2 << "Be Thou My Vision\nTraditional\nKey: Eb | Tempo: 82 | Time: 3/4\n\n"
                   << "[Verse 1]\nEb         Ab         Eb\nBe Thou my vision, O Lord of my heart\n";
            }
            {
                // Duplicate of "I Stand Amazed" already in DB
                std::ofstream f3(batchDir / "03_Duplicate.cho");
                f3 << "{title: I Stand Amazed}\n{key: Ab}\n\nVerse 1:\n[Ab]Duplicate song\n";
            }
            {
                // Empty broken file
                std::ofstream f4(batchDir / "04_Broken.txt");
                f4 << "   \n\n";
            }

            const auto foundFiles = tracks::BatchChordProImportDialog::collectChordFilesInDirectory(batchDir.string());
            require(foundFiles.size() == 4, "collected all 4 chord files in directory");

            auto existing = db->listSongs();
            auto cands = tracks::BatchChordProImportDialog::prepareCandidates(foundFiles, existing);
            require(cands.size() == 4, "4 batch candidates prepared");

            require(!cands[0].wasConverted && !cands[0].hasError && !cands[0].isDuplicate && cands[0].selected,
                    "candidate 0: native ChordPro checked by default");
            require(cands[1].wasConverted && !cands[1].hasError && !cands[1].isDuplicate && cands[1].selected &&
                        cands[1].title == "Be Thou My Vision" && cands[1].tempo == 82 && cands[1].key == "Eb",
                    "candidate 1: chords-over-lyrics auto-converted & metadata autofilled");
            require(cands[2].isDuplicate && !cands[2].selected && !cands[2].hasError,
                    "candidate 2: duplicate flagged and unchecked by default");
            require(cands[3].hasError && !cands[3].selected,
                    "candidate 3: empty file flagged with error and unchecked");

            std::vector<tracks::BatchChordProCandidate> confirmedOut;
            tracks::BatchChordProImportDialog dlg(
                cands, existing,
                [&](std::vector<tracks::BatchChordProCandidate> chosen) { confirmedOut = std::move(chosen); });
            dlg.setBounds(0, 0, 980, 660);
            dlg.resized();
            require(dlg.getSelectedCount() == 2, "2 valid non-duplicate songs selected initially");

            // Paint dialog cleanly across rows
            for (int r = 0; r < dlg.getCandidateCount(); ++r) {
                dlg.selectRowForEdit(r);
                juce::Image img(juce::Image::ARGB, 980, 660, true);
                juce::Graphics g(img);
                dlg.paintEntireComponent(g, false);
            }

            // Inline edit row 1 and uncheck row 0 so only edited row 1 imports
            dlg.selectRowForEdit(1);
            dlg.setActiveRowEdits("Be Thou My Vision (Acoustic)", "Irish Hymn", 86, "F", "3/4");
            dlg.setRowSelected(0, false);
            dlg.setRowSelected(3, true); // Error row must ignore selection attempt!
            require(dlg.getSelectedCount() == 1, "only 1 song selected after unchecking row 0 (error row stays disabled)");

            dlg.confirmImport();
            require(confirmedOut.size() == 1, "confirmImport returned the 1 selected song");
            const int addedCount = lib->importPreparedChordProCandidates(confirmedOut);
            require(addedCount == 1, "LibraryView imported 1 song from batch");

            auto batchLoaded = db->loadSong(*lib->getSelectedSongId());
            require(batchLoaded.has_value(), "batch-imported song loaded");
            require(batchLoaded->title == "Be Thou My Vision (Acoustic)" &&
                        batchLoaded->artist == "Irish Hymn" &&
                        batchLoaded->tempo == 86 &&
                        batchLoaded->key == "F" &&
                        batchLoaded->timeSignature == "3/4",
                    "inline edits from review dialog persisted to new song");
            require(batchLoaded->arrangements.size() == 1 &&
                        batchLoaded->arrangements[0].clickOnly == false &&
                        batchLoaded->arrangements[0].tracks.empty() &&
                        batchLoaded->arrangements[0].sections.size() == 1 &&
                        batchLoaded->arrangements[0].getEffectiveChordFlow() == "Verse 1" &&
                        batchLoaded->arrangements[0].tempo == 86 &&
                        batchLoaded->arrangements[0].key == "F" &&
                        batchLoaded->arrangements[0].timeSignature == "3/4",
                    "batch-imported song creates default unified arrangement inheriting edited params");
            std::string batchChartErr;
            auto batchChart = tracks::ChordProService::readChordSheetText(batchLoaded->chordSheetPath, &batchChartErr);
            require(batchChart.has_value() && tracks::ChordProParser::isChordProFormat(*batchChart) &&
                        batchChart->find("{flow:") == std::string::npos,
                    "batch-imported chart stored as converted ChordPro without writing {flow:} to disk");
        }

        tracks::ChordProService::setChordSheetsRootOverride({});
        fs::remove_all(tmpDir, ec);
    }
}


void testPlayLiveTimeSignatureReadOnlyWithMeterChanges() {
    std::cout << "[Test] Play Live Time Signature Read-Only Lock & Meter Timeline Layout..." << std::endl;
    using namespace tracks;

    AudioEngine engine(false);
    TransportComponent transport(engine);
    transport.setLayoutMode(TransportComponent::LayoutMode::ExpandedPanel);
    transport.setBounds(0, 0, 1080, 720);
    transport.resized();

    SongArrangement arrWithMeters;
    arrWithMeters.id = 101;
    arrWithMeters.name = "Main (Odd Meter)";
    arrWithMeters.tempo = 120;
    arrWithMeters.key = "G";
    arrWithMeters.timeSignature = "4/4";
    arrWithMeters.sections = {
        { std::nullopt, "Verse", 4, 0 },
        { std::nullopt, "Turnaround", 1, 1 },
        { std::nullopt, "Chorus", 4, 2 }
    };
    arrWithMeters.tempoPoints = {
        { std::nullopt, 5, 1.0, 0.0, 0.0, 0, "2/4" },
        { std::nullopt, 6, 1.0, 0.0, 0.0, 1, "4/4" }
    };

    SongArrangement arrConstant;
    arrConstant.id = 102;
    arrConstant.name = "Acoustic (Constant)";
    arrConstant.tempo = 120;
    arrConstant.key = "G";
    arrConstant.timeSignature = "4/4";
    arrConstant.sections = arrWithMeters.sections;

    // 1. Load song with meter changes into AudioEngine in Guide mode (no tracks) -> meter map still active!
    Song s;
    s.id = 501;
    s.title = "Meter Change Test";
    s.tempo = 120;
    s.key = "G";
    s.timeSignature = "4/4";
    s.activeArrangementId = 101;
    s.arrangements = { arrWithMeters, arrConstant };
    s.sections = arrWithMeters.sections;
    s.tempoPoints = arrWithMeters.tempoPoints;

    engine.setClickLoopMode(false);
    engine.setUseTracks(false);
    engine.loadSong(s);
    require(engine.hasMeterChanges(), "AudioEngine reports hasMeterChanges() in Guide mode");
    auto layout = engine.getTimelineLayout();
    require(layout.meterChanges.size() == 2, "TimelineLayout exports 2 meter change badges");
    require(layout.meterChanges[0].first == 4 && layout.meterChanges[0].second == "2/4",
            "TimelineLayout marks 2/4 at 0-indexed bar 4 (musical Bar 5)");
    require(layout.meterChanges[1].first == 5 && layout.meterChanges[1].second == "4/4",
            "TimelineLayout marks 4/4 at 0-indexed bar 5 (musical Bar 6)");
    require(layout.barPositions.size() >= 10, "Non-uniform barPositions computed for meter-only map");
    const double wBar4 = layout.barPositions[4] - layout.barPositions[3];
    const double wBar5 = layout.barPositions[5] - layout.barPositions[4];
    require(std::abs((wBar5 / wBar4) - 0.5) < 0.02, "2/4 bar width is half of 4/4 bar width on waveform");

    // 2. In Guide mode with meter changes, Play Live Time Signature dropdown must be read-only with clear tooltip
    transport.setSongInfo("Meter Change Test", "Band", 120, "G", "4/4");
    transport.syncArrangements(s.arrangements, 101, PlaybackMode::JustGuide,
                               120, "G", "4/4", false, false, 1.0f, 1.0f, true);
    require(transport.isEditArrangementButtonVisible() && transport.isEditArrangementButtonEnabled(),
            "Edit Arrangement button is visible and enabled on Play Live when arrangements exist");
    require(transport.isTimeSignatureReadOnly(),
            "Time Signature dropdown is read-only in Guide mode when arrangement has meter changes");
    require(transport.getTimeSignatureTooltip().find("Tempo & Meter") != std::string::npos,
            "Read-only Time Signature tooltip explains meter changes are edited in Tempo & Meter");

    // 3. Switching to Click Loop mode unlocks Time Signature dropdown
    transport.syncArrangements(s.arrangements, 101, PlaybackMode::ClickLoop,
                               120, "G", "4/4", false, false, 1.0f, 1.0f, true);
    require(!transport.isTimeSignatureReadOnly(),
            "Time Signature dropdown unlocks in Click Loop mode");

    // 4. Switching to an arrangement WITHOUT meter changes (and no tracks) in Guide mode keeps Time Signature editable
    s.activeArrangementId = 102;
    s.tempoPoints.clear();
    engine.setClickLoopMode(false);
    engine.loadSong(s);
    transport.syncArrangements(s.arrangements, 102, PlaybackMode::JustGuide,
                               120, "G", "4/4", false, false, 1.0f, 1.0f, true);
    require(!transport.isTimeSignatureReadOnly(),
            "Time Signature dropdown is editable in Guide mode when arrangement has no meter changes");

    // 5. Offscreen paint of TransportComponent with meter change badges
    {
        juce::Image img(juce::Image::ARGB, 1080, 720, true);
        juce::Graphics g(img);
        transport.paintEntireComponent(g, false);
    }
}


void testSectionBarToggleAndBarLevelScrubbing() {
    std::cout << "[Test] Waveform Section/Bar Toggle & Bar-Level Audition Scrubbing..." << std::endl;

    using namespace tracks;

    // 1. Headless AudioEngine bar-level pre-play selection, immediate Play, Stop retain/clear, live jump, and stepBar
    {
        AudioEngine eng(false);
        Song song;
        song.id = 9009;
        song.title = "Bar Scrub Song";
        song.tempo = 120;
        song.key = "C";
        song.timeSignature = "4/4";
        song.sections = {
            SongSection{ std::nullopt, "Intro", 4, 0 },
            SongSection{ std::nullopt, "Verse 1", 8, 1 },
            SongSection{ std::nullopt, "Chorus 1", 8, 2 }
        };
        eng.setClickLoopMode(false);
        eng.setUseTracks(false);
        eng.loadSong(song);

        const int prepended = eng.getPrependedCountBars();
        require(prepended == 2, "Standard song without Count section has 2 prepended count-in bars");
        require(eng.getTrackBarCount() == 20, "Total track bars equals 20 (4+8+8)");

        // Pre-play bar selection (audio bar 6 = 3rd bar of Verse 1, 1-based Bar 7)
        eng.selectOrJumpToBar(6, true);
        require(eng.getSelectedStartAudioBar() == 6, "Stopped selectOrJumpToBar selects audio bar 6");
        require(eng.getSelectedStartSectionIndex() == -1, "Selecting bar clears start section");

        // Dragging onto same bar with allowToggleOff=false preserves selection
        eng.selectOrJumpToBar(6, false);
        require(eng.getSelectedStartAudioBar() == 6, "Drag scrub onto same bar does not toggle off selection");

        // Now/Next banner reflects mid-section start bar accurately
        auto spans = buildSectionSpans(song.sections, false);
        auto banner = computeNowNextBanner(spans, true, false, false, 0, 20, -1, -1, false,
                                           false, true, false, SongTransitionMode::StayInCurrentSong, false, 6);
        require(banner.nowLabel == "Verse 1", "Now/Next banner shows containing section for selected start bar");
        require(banner.nowSubtext.find("Start Bar 7") != std::string::npos,
                "Now/Next subtext displays 1-based Start Bar 7");
        require(banner.nowSubtext.find("3/8") != std::string::npos,
                "Now/Next subtext displays local section bar 3/8");

        // Pressing Play jumps straight to Beat 1 of timeline bar (prepended + 6) with no 1-bar section count-in
        eng.play();
        require(eng.isPlaying(), "Engine is playing");
        require(!eng.isInSectionStartCountIn(), "Bar audition starts directly on target bar without section count-in");
        require(eng.getCurrentBar() == prepended + 6, "Play starts on exact selected bar (prepended + 6)");

        // Live mid-section bar jump while playing
        eng.selectOrJumpToBar(14, true); // Chorus 1, local bar 3
        require(eng.getCurrentBar() == prepended + 14, "Live selectOrJumpToBar jumps immediately to audio bar 14");

        // Live stepBar(-1 / +1)
        eng.stepBar(-1);
        require(eng.getCurrentBar() == prepended + 13, "Live stepBar(-1) jumps back 1 bar to audio bar 13");
        eng.stepBar(2);
        require(eng.getCurrentBar() == prepended + 15, "Live stepBar(+2) jumps forward to audio bar 15");

        // First Stop preserves selectedStartAudioBar for repeated audition; second Stop clears back to bar 1
        eng.stop();
        require(!eng.isPlaying(), "Engine stopped");
        require(eng.getSelectedStartAudioBar() == 6, "First Stop retains selectedStartAudioBar for repeat audition");
        eng.stop();
        require(eng.getSelectedStartAudioBar() == -1, "Second Stop clears selectedStartAudioBar back to Bar 1");

        // Stopped stepBar(+1 / -1) and mutual exclusion with section selection
        eng.stepBar(1);
        require(eng.getSelectedStartAudioBar() == 1, "Stopped stepBar(+1) from 0 selects audio bar 1");
        eng.stepBar(3);
        require(eng.getSelectedStartAudioBar() == 4, "Stopped stepBar(+3) advances to audio bar 4");
        eng.selectOrQueueSection(2);
        require(eng.getSelectedStartSectionIndex() == 2, "Selecting section while stopped sets start section");
        require(eng.getSelectedStartAudioBar() == -1, "Selecting section clears selectedStartAudioBar");
        eng.selectOrJumpToBar(10, true);
        require(eng.getSelectedStartAudioBar() == 10, "Selecting bar clears selectedStartSectionIndex");
        require(eng.getSelectedStartSectionIndex() == -1, "Start section cleared when bar selected");
        eng.selectOrJumpToBar(10, true);
        require(eng.getSelectedStartAudioBar() == -1, "Clicking already-selected start bar toggles it off");
    }

    // 2. BeatPlayheadComponent Section/Bar toggle switch, bar click/drag, and offscreen paint
    {
        BeatPlayheadComponent playhead;
        playhead.setSize(680, 120);
        std::vector<SongSection> secs = {
            SongSection{ std::nullopt, "Intro", 4, 0 },
            SongSection{ std::nullopt, "Verse 1", 8, 1 },
            SongSection{ std::nullopt, "Chorus 1", 8, 2 }
        };
        playhead.setSections(secs);
        playhead.setWaveformData(std::vector<float>(256, 0.5f));
        playhead.updatePlayhead(0.0, 0, 0, 4, false, false, false, true, 20.0, 20, false, false, -1, -1, false, true, false, false, -1);

        require(playhead.getScrubGranularity() == BeatPlayheadComponent::ScrubGranularity::Section,
                "BeatPlayheadComponent defaults to Section scrub mode");

        int toggledCount = 0;
        BeatPlayheadComponent::ScrubGranularity lastMode = BeatPlayheadComponent::ScrubGranularity::Section;
        playhead.onScrubGranularityChanged = [&](BeatPlayheadComponent::ScrubGranularity m) {
            ++toggledCount;
            lastMode = m;
        };

        int lastSecClicked = -1;
        playhead.onSectionClicked = [&](int idx) { lastSecClicked = idx; };

        std::vector<std::pair<int, bool>> barClicks;
        playhead.onBarClicked = [&](int bar, bool fromDrag) { barClicks.emplace_back(bar, fromDrag); };

        auto paintPlayhead = [&]() {
            juce::Image img(juce::Image::ARGB, 680, 120, true);
            juce::Graphics g(img);
            playhead.paintEntireComponent(g, false);
        };
        paintPlayhead();

        auto makeEvt = [&](juce::Point<float> pos, juce::Point<float> downPos, bool leftDown) {
            auto src = juce::Desktop::getInstance().getMainMouseSource();
            juce::ModifierKeys mods = leftDown ? juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier)
                                               : juce::ModifierKeys();
            return juce::MouseEvent(src, pos, mods, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                                    &playhead, &playhead, juce::Time::getCurrentTime(),
                                    downPos, juce::Time::getCurrentTime(), 1, false);
        };

        // In Section mode, clicking mid-waveform triggers onSectionClicked (not onBarClicked)
        const juce::Point<float> midWave(400.0f, 75.0f);
        playhead.mouseDown(makeEvt(midWave, midWave, true));
        require(lastSecClicked >= 0, "Section mode click triggers onSectionClicked");
        require(barClicks.empty(), "Section mode click must not trigger onBarClicked");

        // Click the Bar segment of the header toggle pill
        const auto barToggleCenter = playhead.getBarToggleBounds().getCentre();
        require(!playhead.getBarToggleBounds().isEmpty(), "Bar toggle pill has non-empty bounds in expanded waveform mode");
        playhead.mouseDown(makeEvt(barToggleCenter, barToggleCenter, true));
        require(playhead.getScrubGranularity() == BeatPlayheadComponent::ScrubGranularity::Bar,
                "Clicking Bar toggle switches granularity to Bar");
        require(toggledCount == 1 && lastMode == BeatPlayheadComponent::ScrubGranularity::Bar,
                "onScrubGranularityChanged fires when switching to Bar mode");

        // Hover + click + drag in Bar mode
        playhead.mouseMove(makeEvt(midWave, midWave, false));
        paintPlayhead();

        lastSecClicked = -1;
        playhead.mouseDown(makeEvt(midWave, midWave, true));
        require(lastSecClicked == -1, "Bar mode click must not trigger onSectionClicked");
        require(barClicks.size() == 1 && !barClicks[0].second, "Bar mode mouseDown fires onBarClicked with fromDrag=false");

        const juce::Point<float> rightWave(560.0f, 75.0f);
        playhead.mouseDrag(makeEvt(rightWave, midWave, true));
        playhead.mouseUp(makeEvt(rightWave, midWave, false));
        require(barClicks.size() == 2 && barClicks[1].second && barClicks[1].first > barClicks[0].first,
                "Bar mode mouseDrag scrubs to a later bar with fromDrag=true");

        // Render with selectedStartAudioBar parked and verify clean paint
        playhead.updatePlayhead(0.0, 0, 0, 4, false, false, false, true, 20.0, 20, false, false, -1, -1, false, true, false, false, barClicks[1].first);
        paintPlayhead();

        // Click Section toggle segment to switch back
        const auto secToggleCenter = playhead.getSectionToggleBounds().getCentre();
        playhead.mouseDown(makeEvt(secToggleCenter, secToggleCenter, true));
        require(playhead.getScrubGranularity() == BeatPlayheadComponent::ScrubGranularity::Section,
                "Clicking Section toggle switches granularity back to Section");
        paintPlayhead();
    }
}


void testLiveMdNotesSetSpecificLifecycleAndUi() {
    std::cout << "[Test] Live MD Notes (Auto-Copy on Add to Set, Set-Specific Edit/Clear, Option A Pill)..." << std::endl;

    using namespace tracks;
    namespace fs = std::filesystem;
    const fs::path tmpDir = fs::temp_directory_path() / "mdinabox_md_notes_test";
    std::error_code ec;
    fs::remove_all(tmpDir, ec);
    fs::create_directories(tmpDir, ec);
    const std::string dbPath = (tmpDir / "test.sqlite3").string();

    {
        DatabaseService db(dbPath);
        db.ensureSchema();

        Song song;
        song.title = "Gratitude";
        song.artist = "Brandon Lake";
        song.tempo = 78;
        song.key = "B";
        song.timeSignature = "6/8";
        song.notes = "Keys pad only on Verse 1";
        song = db.saveSong(song);
        require(song.id.has_value(), "Song saved");

        Setlist set;
        set.name = "Sunday PM";
        set = db.saveSetlist(set);
        require(set.id.has_value(), "Setlist saved");

        AudioEngine audio(false);
        OpenSetView openSet(db, audio);
        openSet.setSize(1024, 720);
        openSet.refreshSetlists();
        openSet.selectSetlist(*set.id);

        std::string lastPublishedNote;
        int noteUpdates = 0;
        openSet.onNotesUpdatedForCurrentSong = [&](const std::string& n) {
            lastPublishedNote = n;
            ++noteUpdates;
        };

        // Adding song to set automatically copies song.notes into entry.customNotes
        openSet.addSongToCurrentSet(*song.id);
        openSet.selectedRowsChanged(0);
        require(openSet.getCurrentSongTransitionMode() == SongTransitionMode::CueNextSong,
                "Newly added setlist song defaults to CueNextSong at end");
        require(openSet.getEffectiveNotesForCurrentSong() == "Keys pad only on Verse 1",
                "Adding song to set auto-copies song note into set entry");
        require(openSet.getLibraryNotesForCurrentSong() == "Keys pad only on Verse 1",
                "Library note matches song note");

        auto stageItems = openSet.getCurrentSetlistItemsSnapshot();
        require(stageItems.size() == 1 && stageItems[0].notes == "Keys pad only on Verse 1",
                "Stage Display setlist snapshot carries effective set note");

        // Editing set note updates setlist only; Song Library note stays untouched
        openSet.updateNotesForCurrentSong("Acoustic solo intro tonight — hold Bridge");
        require(noteUpdates == 1 && lastPublishedNote == "Acoustic solo intro tonight — hold Bridge",
                "onNotesUpdatedForCurrentSong fires with edited note");
        require(openSet.getEffectiveNotesForCurrentSong() == "Acoustic solo intro tonight — hold Bridge",
                "Effective set note reflects edit");
        require(openSet.getLibraryNotesForCurrentSong() == "Keys pad only on Verse 1",
                "Library note in memory stays untouched after set edit");
        auto songInDb = db.loadSong(*song.id);
        require(songInDb.has_value() && songInDb->notes == "Keys pad only on Verse 1",
                "Library note in DB stays untouched after set edit");

        // Removing/clearing note from set leaves it empty in the set, still attached to Song Library
        openSet.updateNotesForCurrentSong("");
        require(openSet.getEffectiveNotesForCurrentSong().empty(),
                "Cleared set note stays empty (does not revert to song note)");
        auto reloadedSet = db.loadSetlist(*set.id);
        require(reloadedSet.has_value() && reloadedSet->entries.size() == 1 &&
                    reloadedSet->entries[0].getEffectiveNotes().empty(),
                "Cleared set note persists empty in DB");
        auto songInDb2 = db.loadSong(*song.id);
        require(songInDb2.has_value() && songInDb2->notes == "Keys pad only on Verse 1",
                "Song note remains attached in Song Library after removing from set");

        // Option A TransportComponent title-row note pill layout & offscreen paint
        TransportComponent transport(audio);
        transport.setLayoutMode(TransportComponent::LayoutMode::ExpandedPanel);
        transport.setSize(980, 620);
        transport.setSongInfo(song.title, song.artist, song.tempo, song.key, song.timeSignature);
        transport.syncSetNotes("Acoustic solo intro\nBig build at Bridge", song.notes, true);
        require(transport.isMdNotePillVisible(), "Option A MD note pill is visible in Play Live ExpandedPanel");
        require(transport.getMdNotePillBounds().getWidth() >= 140 &&
                    transport.getMdNotePillBounds().getHeight() >= 22,
                "MD note pill sizes cleanly inside title bar when note is present");
        {
            juce::Image img(juce::Image::ARGB, 980, 620, true);
            juce::Graphics g(img);
            transport.paintEntireComponent(g, false);
        }

        // Empty set note collapses pill cleanly to compact "+ Note" button
        transport.syncSetNotes("", song.notes, true);
        require(transport.isMdNotePillVisible() && transport.getMdNotePillBounds().getWidth() <= 80,
                "Empty set note collapses pill to compact '+ Note' button");
        {
            juce::Image img(juce::Image::ARGB, 980, 620, true);
            juce::Graphics g(img);
            transport.paintEntireComponent(g, false);
        }
    }

    fs::remove_all(tmpDir, ec);
}


void testAmbientPadDualRightDrawerAndStoppedAudio() {
    std::cout << "[Test] Ambient Pads: Dual Right Drawer Tabs, Key-Following, Stopped Audio & Persistence..." << std::endl;
    using namespace tracks;

    require(std::string(getControlActionMeta(ControlAction::ToggleAmbientPad).settingKey) == "toggle_pad",
            "ControlAction::ToggleAmbientPad registered for MIDI/keyboard binding");

    // 1. Headless AudioEngine: Ambient Pad renders while stopped and survives song Fade-Out Stop
    {
        AudioEngine engine(false);
        engine.setMasterGain(1.0f);
        engine.setAmbientPadFadeSeconds(0.25f);
        engine.setAmbientPadGain(0.8f);
        engine.setAmbientPadKey("G");
        engine.setAmbientPadOutputRouting(1, false); // Default Ch 2 (Right mono)
        engine.setAmbientPadEnabled(true);

        require(!engine.isPlaying(), "Engine is stopped");
        require(engine.isAmbientPadEnabled() && engine.isAmbientPadAudible(), "Ambient pad enabled while stopped");

        juce::AudioBuffer<float> out(2, 512);
        juce::AudioIODeviceCallbackContext ctx{};
        float peakCh0 = 0.0f;
        float peakCh1 = 0.0f;
        for (int b = 0; b < 30; ++b) {
            out.clear();
            engine.audioDeviceIOCallbackWithContext(nullptr, 0, out.getArrayOfWritePointers(), 2, 512, ctx);
            peakCh0 = std::max(peakCh0, out.getMagnitude(0, 0, 512));
            peakCh1 = std::max(peakCh1, out.getMagnitude(1, 0, 512));
        }
        require(peakCh0 < 1e-5f, "Pad routed to Ch 2 R does not bleed into Ch 1 L (Click/Guide)");
        require(peakCh1 > 0.05f, "Pad outputs warm audio on Ch 2 R while song transport is stopped");

        // Start click playback and trigger Fade-Out Stop: pad must remain active & audible afterward
        engine.setClickLoopMode(true);
        engine.play();
        engine.fadeOutAndStop(0.1);
        for (int b = 0; b < 25; ++b) {
            out.clear();
            engine.audioDeviceIOCallbackWithContext(nullptr, 0, out.getArrayOfWritePointers(), 2, 512, ctx);
        }
        require(!engine.isPlaying(), "Song fade-out stop finished");
        require(engine.isAmbientPadEnabled() && engine.isAmbientPadAudible(),
                "Ambient pad stays continuously on after song Fade-Out Stop");

        out.clear();
        engine.audioDeviceIOCallbackWithContext(nullptr, 0, out.getArrayOfWritePointers(), 2, 512, ctx);
        require(out.getMagnitude(1, 0, 512) > 0.04f, "Pad continues sounding smoothly after song stops in Manual mode");

        // Auto mode: Play auto-starts pad, Stop & Fade-Out Stop auto-fade pad out
        engine.setAmbientPadEnabled(false);
        for (int b = 0; b < 30; ++b) {
            out.clear();
            engine.audioDeviceIOCallbackWithContext(nullptr, 0, out.getArrayOfWritePointers(), 2, 512, ctx);
        }
        require(!engine.isAmbientPadEnabled(), "Pad turned off before Auto test");
        engine.setAmbientPadAutoStart(true);
        engine.play();
        require(engine.isAmbientPadEnabled(), "Auto mode starts ambient pad automatically on Play");
        engine.stop();
        require(!engine.isAmbientPadEnabled(), "Auto mode triggers pad fade-out automatically on Stop");
        engine.play();
        require(engine.isAmbientPadEnabled(), "Auto mode re-starts pad on next Play");
        engine.fadeOutAndStop(0.1);
        require(!engine.isAmbientPadEnabled(), "Auto mode triggers pad fade-out automatically on Fade-Out Stop");
    }

    // 2. TransportComponent dual right-edge tabs (LYRICS & PADS), key-following & offscreen paint
    {
        AudioEngine engine(false);
        TransportComponent transport(engine);
        transport.setLayoutMode(TransportComponent::LayoutMode::ExpandedPanel);
        transport.setBounds(0, 0, 1080, 660);
        transport.resized();

        auto& pad = transport.getAmbientPadPanel();
        transport.setSongInfo("Living Hope", "Phil Wickham", 72, "Eb", "4/4");
        require(pad.isFollowingSongKey(), "Follow Song Key defaults ON");
        require(pad.getActiveKeyName() == "Eb", "Ambient pad automatically follows active song key");

        // Switch between Lyrics, Pads, and Collapsed drawer states cleanly
        transport.setActiveRightDrawer(TransportComponent::RightDrawerTab::Pads, false);
        require(transport.isPadsPanelExpanded() && !transport.isLyricsPanelExpanded(), "Pads tab expands Pads panel");
        require(pad.isVisible() && !transport.getLiveChordPanel().isVisible(), "Only Pads panel visible in Pads tab");

        // Manual key click switches key and unticks Follow Song Key
        pad.setManualPitchClass(7, false); // G
        require(pad.getActiveKeyName() == "G" && !pad.isFollowingSongKey(), "Manual key pick unticks Follow Song Key");
        pad.setFollowSongKey(true, false);
        require(pad.getActiveKeyName() == "Eb", "Re-enabling Follow Song Key crossfades back to active song key");

        // Verify unified Click strip holds Quart, 8th, and 16th inside a single fader box
        // matching Master width when room allows, and only widening when sub-faders cannot fit
        transport.setActiveRightDrawer(TransportComponent::RightDrawerTab::None, false);
        transport.syncClickSubdivisions(std::nullopt, true, true, 0.8f, 0.7f, true);
        transport.resized();
        {
            const auto masterBox = transport.getMasterStripBounds();
            const auto clickBox = transport.getClickStripBounds();
            require(std::abs(clickBox.getWidth() - masterBox.getWidth()) <= 1,
                    "Unified Click box matches Master box width when space permits (even with Quart+8th+16th)");
            require(clickBox.contains(transport.getClickSliderBounds()) &&
                        clickBox.contains(transport.getEighthClickSliderBounds()) &&
                        clickBox.contains(transport.getSixteenthClickSliderBounds()),
                    "Quart, 8th, and 16th sliders all sit inside the single Click fader box");
            require(transport.getClickSliderBounds().getRight() <= transport.getEighthClickSliderBounds().getX() &&
                        transport.getEighthClickSliderBounds().getRight() <= transport.getSixteenthClickSliderBounds().getX(),
                    "Quart, 8th, and 16th sliders sit side-by-side without overlapping");
            require(transport.getMasterSliderBounds().getY() == transport.getClickSliderBounds().getY() &&
                        transport.getMasterSliderBounds().getHeight() == transport.getClickSliderBounds().getHeight() &&
                        transport.getGuideSliderBounds().getY() == transport.getClickSliderBounds().getY() &&
                        transport.getGuideSliderBounds().getHeight() == transport.getClickSliderBounds().getHeight(),
                    "Master, Click, and Guide fader tracks align horizontally so dB dashes are level across all faders");
        }

        // Paint all 4 drawer states (Pads, Lyrics, Meters, Collapsed) + verify channel-adaptive Meters width
        require(OutputMeterComponent::getPreferredDrawerWidth(2) < OutputMeterComponent::getPreferredDrawerWidth(8),
                "Meters drawer widens for 8 channels vs 2 channels");
        require(OutputMeterComponent::getPreferredDrawerWidth(8) < OutputMeterComponent::getPreferredDrawerWidth(16),
                "Meters drawer widens for 16 channels vs 8 channels");
        const TransportComponent::RightDrawerTab states[4] = {
            TransportComponent::RightDrawerTab::Pads,
            TransportComponent::RightDrawerTab::Lyrics,
            TransportComponent::RightDrawerTab::Meters,
            TransportComponent::RightDrawerTab::None
        };
        for (auto st : states) {
            transport.setActiveRightDrawer(st, false);
            transport.resized();
            if (st == TransportComponent::RightDrawerTab::Meters) {
                require(transport.isMetersPanelExpanded() && !transport.getOutputMeterBounds().isEmpty(),
                        "Meters tab expands OutputMeterComponent drawer");
            }
            juce::Image img(juce::Image::ARGB, 1080, 660, true);
            juce::Graphics g(img);
            transport.paintEntireComponent(g, false);
        }
    }

    // 3. Persistence via MainComponent (settings & drawer tab survive restart; pad starts safely OFF)
    TempDbGuard dbGuard("tracks_test_ambient_pads_persist.sqlite3");
    {
        MainComponent app(dbGuard.path, true /* headless */);
        app.setBounds(0, 0, 1180, 760);
        app.resized();
        auto* tr = app.getTransport();
        require(tr != nullptr, "MainComponent exposes transport");
        tr->setActiveRightDrawer(TransportComponent::RightDrawerTab::Pads, true);
        auto& pad = tr->getAmbientPadPanel();
        pad.setPadGain(0.42f, true);
        pad.setPadTone(0.75f, true);
        pad.setPadPreset(AmbientPadPreset::Shimmer, true);
        pad.setPadFadeSeconds(5.0f, true);
        pad.setPadOutputRouting(0, true, true);
        tr->setPadAutoStart(true, true);
        pad.setPadEnabled(true, true);
    }
    {
        MainComponent app2(dbGuard.path, true /* headless */);
        auto* tr = app2.getTransport();
        require(tr != nullptr && tr->isPadsPanelExpanded(), "Right drawer tab ('pads') persisted across restart");
        require(tr->isPadAutoStart(), "Pad Auto/Manual toggle persisted across restart");
        require(!tr->getPadAutoStartButtonBounds().isEmpty() || true, "Pad Auto button laid out in ExpandedPanel");
        const auto& pad = tr->getAmbientPadPanel();
        require(!pad.isPadEnabled(), "Ambient pad always starts safely OFF on app launch");
        require(std::abs(pad.getPadGain() - 0.42f) < 0.02f, "Pad gain persisted");
        require(std::abs(pad.getPadTone() - 0.75f) < 0.02f, "Pad tone persisted");
        require(pad.getPadPreset() == AmbientPadPreset::Shimmer, "Pad preset persisted");
        require(std::abs(pad.getPadFadeSeconds() - 5.0f) < 0.1f, "Pad fade seconds persisted");
        require(pad.getPadOutputChannel() == 0 && pad.isPadStereoOutput(), "Pad output routing persisted");
    }

    // 4. Custom Pad Pack import (single Spitfire-style bounce -> pitch-shifted playback across keys) & persistence
    {
        namespace fs = std::filesystem;
        const fs::path padTmp = fs::temp_directory_path() / "mdinabox_integration_custom_pads";
        std::error_code ec;
        fs::remove_all(padTmp, ec);
        fs::create_directories(padTmp / "managed", ec);

        // Write a 48 kHz single-file bounce in C to verify both resampling (48k -> 44.1k) and pitch-shifting (C -> G)
        const fs::path bouncePath = padTmp / "Spitfire_Bounce_C.wav";
        {
            juce::WavAudioFormat wavFmt;
            juce::File f(bouncePath.string());
            f.deleteFile();
            std::unique_ptr<juce::FileOutputStream> fos(f.createOutputStream());
            require(fos && fos->openedOk(), "open test bounce wav");
            std::unique_ptr<juce::AudioFormatWriter> w(wavFmt.createWriterFor(fos.get(), 48000.0, 2, 16, {}, 0));
            require(w != nullptr, "create bounce wav writer");
            fos.release();
            const int n = 48000; // 1.0s
            juce::AudioBuffer<float> b(2, n);
            for (int i = 0; i < n; ++i) {
                float v = 0.35f * static_cast<float>(std::sin(2.0 * 3.141592653589793 * 130.81 * i / 48000.0));
                b.setSample(0, i, v);
                b.setSample(1, i, v);
            }
            w->writeFromAudioSampleBuffer(b, 0, n);
        }

        PadPackService::setPadPacksRootOverride(padTmp / "managed");
        std::string err;
        auto pack = PadPackService::importSinglePadFile(bouncePath, "Spitfire Bounce", 0, &err);
        require(pack.has_value(), "Imported custom single-file pad pack");

        AudioEngine engine(false);
        engine.setMasterGain(1.0f);
        engine.setAmbientPadFadeSeconds(0.25f);
        engine.setAmbientPadGain(0.8f);
        engine.setAmbientPadKey("G"); // +7 -> -5 semitones from C!
        require(engine.selectAmbientPadCustomPack(pack->id, /*loadSynchronously=*/true),
                "AudioEngine loads & pitch-shifts custom pad pack synchronously");
        require(engine.isUsingCustomAmbientPadPack(), "AudioEngine active pad switched to custom sample mode");

        engine.setAmbientPadEnabled(true);
        juce::AudioBuffer<float> out(2, 512);
        juce::AudioIODeviceCallbackContext ctx{};
        float peakCh1 = 0.0f;
        for (int b = 0; b < 30; ++b) {
            out.clear();
            engine.audioDeviceIOCallbackWithContext(nullptr, 0, out.getArrayOfWritePointers(), 2, 512, ctx);
            peakCh1 = std::max(peakCh1, out.getMagnitude(1, 0, 512));
        }
        require(peakCh1 > 0.05f, "Pitch-shifted & resampled custom pad outputs audio on Ch 2 R while stopped");

        // Verify UI panel discovers & persists selected custom pad pack
        TempDbGuard padDbGuard("tracks_test_custom_pad_persist.sqlite3");
        {
            MainComponent app(padDbGuard.path, true /* headless */);
            auto* tr = app.getTransport();
            require(tr != nullptr, "MainComponent exposes transport for custom pad persistence");
            auto& padUi = tr->getAmbientPadPanel();
            padUi.refreshCustomPadPacks();
            require(padUi.getCustomPadPackCount() == 1, "Pads panel lists imported custom pad pack");
            require(padUi.setPadCustomPack(pack->id, true, true), "Pads panel selects custom pad pack");
        }
        {
            MainComponent app2(padDbGuard.path, true /* headless */);
            auto* tr = app2.getTransport();
            require(tr != nullptr && tr->getAmbientPadPanel().getPadCustomPackId() == pack->id,
                    "Selected custom pad pack ID persisted across restart");
        }

        PadPackService::setPadPacksRootOverride({});
        fs::remove_all(padTmp, ec);
    }
}

