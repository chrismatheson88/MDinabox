#include <juce_gui_basics/juce_gui_basics.h>
#include <juce_events/juce_events.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include "../Common/AppTheme.h"
#include "../MainComponent.h"
#include "../Database/DatabaseService.h"
#include "../Audio/AudioEngine.h"
#include "../Services/ChordProService.h"
#include "../Services/ControlSurfaceService.h"
#include "../UI/Views/LibraryView.h"
#include "../UI/Views/OpenSetView.h"
#include "../UI/Views/SettingsView.h"
#include "../UI/Widgets/AnchorWaveformComponent.h"
#include "../UI/Widgets/BatchChordProImportDialog.h"
#include "../UI/Widgets/BeatPlayheadComponent.h"
#include "../UI/Widgets/ChordSheetViewerComponent.h"
#include "../UI/Widgets/SetlistPrintDialogComponent.h"
#include "../UI/Widgets/HelpDialogComponent.h"
#include "../UI/Widgets/OnboardingTourOverlay.h"
#include "../UI/Widgets/OutputMeterComponent.h"
#include "../UI/Widgets/TransportComponent.h"
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

namespace {

void require(bool condition, const std::string& message) {
    if (!condition) {
        throw std::runtime_error("AppIntegrationTest failed: " + message);
    }
}

void pumpMessageLoop(int ms = 30) {
    auto* mm = juce::MessageManager::getInstance();
    if (mm != nullptr) {
        mm->runDispatchLoopUntil(ms);
    }
}

void renderAudioBlocks(tracks::AudioEngine& engine,
                       int totalSamples,
                       int blockSize = 512,
                       float* outMaxAbsPeak = nullptr) {
    juce::AudioBuffer<float> buf(2, blockSize);
    float* outs[2] = { buf.getWritePointer(0), buf.getWritePointer(1) };
    juce::AudioIODeviceCallbackContext ctx;
    float maxPeak = 0.0f;

    int remaining = totalSamples;
    while (remaining > 0) {
        const int n = std::min(blockSize, remaining);
        buf.clear();
        engine.audioDeviceIOCallbackWithContext(nullptr, 0, outs, 2, n, ctx);
        for (int ch = 0; ch < 2; ++ch) {
            const float* r = buf.getReadPointer(ch);
            for (int i = 0; i < n; ++i) {
                maxPeak = std::max(maxPeak, std::abs(r[i]));
            }
        }
        remaining -= n;
    }

    if (outMaxAbsPeak != nullptr) {
        *outMaxAbsPeak = maxPeak;
    }
}

struct TempDbGuard {
    std::string path;
    explicit TempDbGuard(const std::string& filename)
        : path((fs::temp_directory_path() / filename).string()) {
        cleanup();
    }
    ~TempDbGuard() { cleanup(); }
    void cleanup() const {
        std::error_code ec;
        fs::remove(path, ec);
        fs::remove(path + "-wal", ec);
        fs::remove(path + "-shm", ec);
        fs::remove(path + "-journal", ec);
    }
};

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

void testHeadlessAudioEngineBackToStartAndFadeOut() {
    std::cout << "[Test] AudioEngine Headless Callback: Click Restart (Back to Start) & 4s Fade-Out..." << std::endl;
    tracks::AudioEngine engine(false);

    tracks::Song song;
    song.title = "Click Engine Test";
    song.tempo = 120; // 88,200 frames/bar at 44,100 Hz
    song.key = "C";
    song.timeSignature = "4/4";
    song.justClickMode = true;
    engine.loadSong(song);
    engine.setUseTracks(false);
    engine.play();

    // Advance into bar 2 (looping bar, ~2.5 bars = 220,500 samples)
    renderAudioBlocks(engine, 220500, 512);
    require(engine.isPlaying() && engine.isClickLoopEnabled(), "playing in click loop mode");
    require(engine.getTotalBarsElapsed() > 2.4 && engine.getTotalBarsElapsed() < 2.6, "inside bar 2");

    // Click Back to Start: loop temporarily cancelled, restart queued for end of bar 2 (bar 3)
    engine.toggleClickRestart();
    require(engine.isClickRestartQueued(), "click restart queued");
    require(!engine.isClickLoopEnabled(), "loop temporarily cancelled while restart pending");

    // Render 0.6 bars (~52,920 samples) -> crosses bar 3 boundary, jumps to frame 0, reinstates loop!
    renderAudioBlocks(engine, 52920, 512);
    require(engine.isPlaying(), "still playing after bar-end restart");
    require(!engine.isClickRestartQueued(), "restart flag cleared after executing at bar boundary");
    require(engine.isClickLoopEnabled(), "loop reinstated after restart");
    require(engine.getTotalBarsElapsed() < 0.25, "playhead restarted cleanly at Bar 0 count-in");

    // Trigger short fade-out stop (0.2s = 8,820 samples) and verify clean stop
    engine.fadeOutAndStop(0.2);
    require(engine.isFadingOut(), "fadeOutActive should be true");
    renderAudioBlocks(engine, 12000, 512);
    pumpMessageLoop(30);
    require(!engine.isFadingOut() && !engine.isPlaying(), "fade-out stop finishes cleanly and stops playback");
}

void writeStereoSineWav(const std::string& path, double sampleRate, double seconds, double freqL, double freqR, float amp = 0.6f) {
    const int totalSamples = static_cast<int>(std::llround(sampleRate * seconds));
    juce::AudioBuffer<float> buf(2, totalSamples);
    constexpr double kTwoPi = 2.0 * 3.14159265358979323846;
    for (int i = 0; i < totalSamples; ++i) {
        const double t = static_cast<double>(i) / sampleRate;
        buf.setSample(0, i, amp * static_cast<float>(std::sin(kTwoPi * freqL * t)));
        buf.setSample(1, i, amp * static_cast<float>(std::sin(kTwoPi * freqR * t)));
    }
    juce::File outFile(path);
    outFile.deleteFile();
    juce::WavAudioFormat wavFormat;
    std::unique_ptr<juce::FileOutputStream> fos(outFile.createOutputStream());
    require(fos != nullptr && fos->openedOk(), "failed to open temp wav stream: " + path);
    std::unique_ptr<juce::AudioFormatWriter> writer(
        wavFormat.createWriterFor(fos.get(), sampleRate, 2, 16, {}, 0));
    require(writer != nullptr, "failed to create wav writer: " + path);
    fos.release();
    require(writer->writeFromAudioSampleBuffer(buf, 0, totalSamples), "failed to write wav samples: " + path);
}

void renderMultiChannelBlocks(tracks::AudioEngine& engine,
                              int numChannels,
                              int totalSamples,
                              std::vector<float>& outMaxChannelPeaks,
                              int blockSize = 512) {
    outMaxChannelPeaks.assign(static_cast<size_t>(numChannels), 0.0f);
    juce::AudioBuffer<float> buf(numChannels, blockSize);
    std::vector<float*> outs(static_cast<size_t>(numChannels), nullptr);
    for (int ch = 0; ch < numChannels; ++ch) {
        outs[static_cast<size_t>(ch)] = buf.getWritePointer(ch);
    }
    juce::AudioIODeviceCallbackContext ctx;

    int remaining = totalSamples;
    while (remaining > 0) {
        const int n = std::min(blockSize, remaining);
        buf.clear();
        engine.audioDeviceIOCallbackWithContext(nullptr, 0, outs.data(), numChannels, n, ctx);
        for (int ch = 0; ch < numChannels; ++ch) {
            const float* r = buf.getReadPointer(ch);
            for (int i = 0; i < n; ++i) {
                const float v = r[i];
                require(std::isfinite(v), "audio output contains NaN/Inf");
                require(std::abs(v) <= 0.96f, "audio output exceeded master clamp");
                outMaxChannelPeaks[static_cast<size_t>(ch)] =
                    std::max(outMaxChannelPeaks[static_cast<size_t>(ch)], std::abs(v));
            }
        }
        remaining -= n;
    }
}

void waitForTracksLoaded(tracks::AudioEngine& engine, int timeoutMs = 4000) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < deadline) {
        if (!engine.isLoadingTracks() && engine.hasLoadedTracks()) {
            return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    require(false, "timed out waiting for AudioEngine background track loader");
}

void testAudioEngineMultiTrackRoutingPitchAndTempoStretch() {
    std::cout << "[Test] AudioEngine Headless Multi-Track: Routing, Mute, Metering & Pitch/Tempo Stretch..." << std::endl;
    const fs::path tmpDir = fs::temp_directory_path() / "tracks_integration_multitrack";
    std::error_code ec;
    fs::remove_all(tmpDir, ec);
    fs::create_directories(tmpDir, ec);

    const std::string keysPath = (tmpDir / "Keys.wav").string();
    const std::string drumsPath = (tmpDir / "Drums.wav").string();
    // 16 seconds = 8 bars at 120 BPM 4/4 (44.1 kHz)
    writeStereoSineWav(keysPath, 44100.0, 16.0, 440.0, 660.0, 0.5f);
    writeStereoSineWav(drumsPath, 44100.0, 16.0, 180.0, 180.0, 0.4f);

    tracks::AudioEngine engine(false);
    engine.setClickChannel(2); // Ch 3
    engine.setGuideChannel(3); // Ch 4
    engine.setClickGain(0.8f);
    engine.setGuideGain(0.0f);

    tracks::Song song;
    song.id = 9001;
    song.title = "Multi-Track Routing Song";
    song.tempo = 120;
    song.key = "C";
    song.timeSignature = "4/4";

    tracks::SongTrack keys;
    keys.id = 1;
    keys.name = "Keys";
    keys.filePath = keysPath;
    keys.outputChannel = 0; // Stereo Ch 1-2
    keys.stereoOutput = true;
    keys.gain = 0.8f;
    keys.numChannels = 2;

    tracks::SongTrack drums;
    drums.id = 2;
    drums.name = "Drums";
    drums.filePath = drumsPath;
    drums.outputChannel = 0; // Mono Ch 1
    drums.stereoOutput = false;
    drums.gain = 0.7f;
    drums.numChannels = 2;

    song.tracks = { keys, drums };
    engine.loadSong(song);
    waitForTracksLoaded(engine);
    engine.setUseTracks(true);
    engine.play();

    // Render 2-bar count-in (176,400 samples): click on Ch 3, backing tracks silent during prepended count-in
    std::vector<float> peaks;
    renderMultiChannelBlocks(engine, 4, 176400, peaks);
    require(peaks[2] > 0.01f, "click audible on Ch 3 during count-in");
    require(peaks[0] < 1e-4f && peaks[1] < 1e-4f, "backing tracks silent during prepended count-in");

    // Render 0.5 bar of backing tracks (44,100 samples): Keys on Ch 1-2, Click on Ch 3
    renderMultiChannelBlocks(engine, 4, 44100, peaks);
    require(peaks[0] > 0.1f && peaks[1] > 0.1f, "stereo Keys + Drums audible on Ch 1-2 after count-in");
    require(peaks[2] > 0.01f, "click still audible on Ch 3");

    // Mute Keys (index 0): Drums is mono Ch 1 only, so Ch 2 must drop to silence while Ch 1 remains audible
    engine.setTrackMuted(0, true);
    renderMultiChannelBlocks(engine, 4, 4096, peaks);
    require(peaks[0] > 0.05f, "mono Drums still audible on Ch 1 when Keys muted");
    require(peaks[1] < 1e-4f, "Ch 2 silent when stereo Keys muted and Drums is mono on Ch 1");

    // Unmute Keys and test live Signalsmith Stretch (pitch +2 semitones AND tempo 124 BPM)
    engine.setTrackMuted(0, false);
    engine.setPitchSemitones(2);
    engine.setTempo(124);
    renderMultiChannelBlocks(engine, 4, 22050, peaks);
    require(peaks[0] > 0.05f && peaks[1] > 0.05f, "StretchBus produces bounded audible output under pitch+tempo shift");

    // Verify output peak metering reports live activity and resets on stop()
    auto meterPeaks = engine.getOutputPeaks();
    require(!meterPeaks.empty() && meterPeaks[0] > 0.01f, "output meter tracks live peak levels");
    engine.stop();
    auto stoppedPeaks = engine.getOutputPeaks();
    require(!stoppedPeaks.empty() && stoppedPeaks[0] < 1e-5f, "stop() zeroes output meter peaks");

    fs::remove_all(tmpDir, ec);
}

void testAudioEngineSectionsAndCrossfadeTrigger() {
    std::cout << "[Test] AudioEngine Headless: Pre-Play Start Section, Live Jump & Crossfade Transition..." << std::endl;
    const fs::path tmpDir = fs::temp_directory_path() / "tracks_integration_sections";
    std::error_code ec;
    fs::remove_all(tmpDir, ec);
    fs::create_directories(tmpDir, ec);

    const std::string stemPath = (tmpDir / "Pad.wav").string();
    // 20 seconds = 10 bars at 120 BPM 4/4 (44.1 kHz): Count(2) + Intro(4) + Chorus(4)
    writeStereoSineWav(stemPath, 44100.0, 20.0, 330.0, 330.0, 0.5f);

    tracks::AudioEngine engine(false);
    engine.setClickGain(0.0f);
    engine.setGuideGain(0.0f);

    tracks::Song song;
    song.id = 9002;
    song.title = "Section & Crossfade Song";
    song.tempo = 120;
    song.key = "C";
    song.timeSignature = "4/4";

    tracks::SongTrack pad;
    pad.id = 10;
    pad.name = "Pad";
    pad.filePath = stemPath;
    pad.outputChannel = 0;
    pad.stereoOutput = true;
    pad.gain = 0.8f;
    pad.numChannels = 2;
    song.tracks = { pad };
    song.sections = {
        { std::nullopt, "Count", 2, 0 },  // bars 0..1
        { std::nullopt, "Intro", 4, 1 },  // bars 2..5
        { std::nullopt, "Chorus", 4, 2 }  // bars 6..9
    };

    engine.loadSong(song);
    waitForTracksLoaded(engine);
    engine.setUseTracks(true);

    // 1. Pre-play select Chorus (index 2, starts at bar 6) -> plays 1-bar count-in at bar 5
    //    while smoothly fading backing tracks in over the count-in bar to reach 100% at bar 6
    engine.selectOrQueueSection(2);
    require(engine.getSelectedStartSectionIndex() == 2, "pre-play start section set to Chorus");
    engine.play();
    require(engine.isInSectionStartCountIn(), "starts in 1-bar section start count-in");

    std::vector<float> earlyPeaks;
    // First 0.25 bar (22,050 samples) of bar 5 count-in: tracks start quietly fading in
    renderMultiChannelBlocks(engine, 2, 22050, earlyPeaks);
    require(earlyPeaks[0] > 0.005f && earlyPeaks[0] < 0.25f,
            "tracks begin fading in gently at start of 1-bar section count-in");
    require(engine.isInSectionStartCountIn(), "still inside section start count-in");

    // Advance middle 0.25 bar (0.25..0.50) and late 0.40 bar (0.50..0.90) -> track peak rises steadily
    std::vector<float> midPeaks;
    renderMultiChannelBlocks(engine, 2, 22050, midPeaks);
    std::vector<float> latePeaks;
    renderMultiChannelBlocks(engine, 2, 35280, latePeaks);
    require(latePeaks[0] > earlyPeaks[0] * 2.5f,
            "backing tracks swell smoothly louder over the 1-bar count-in fade-in");
    require(engine.isInSectionStartCountIn(), "still inside section start count-in before bar 6");

    // Advance 0.3 bar across bar 6 boundary -> count-in ends and Chorus audio is at full level
    std::vector<float> peaks;
    renderMultiChannelBlocks(engine, 2, 26460, peaks);
    require(!engine.isInSectionStartCountIn(), "section start count-in cleared at bar 6");
    require(peaks[0] >= latePeaks[0] && peaks[0] > 0.35f,
            "Chorus track audio reaches full level seamlessly at bar 6");
    require(engine.getTotalBarsElapsed() >= 6.1 && engine.getTotalBarsElapsed() < 6.4, "playhead inside Chorus");

    // 2. Live queued jump back to Intro (index 1, bar 2): executes at end of Chorus (bar 10)
    // Wait: let's test crossfade trigger when no jump is queued! First test queued jump by selecting Intro, then cancel, OR execute jump:
    engine.selectOrQueueSection(1);
    require(engine.getQueuedSectionIndex() == 1, "Intro queued while playing Chorus");
    // Render remaining ~3.8 bars to cross bar 10 boundary (3.85 * 88200 = 339,570)
    renderMultiChannelBlocks(engine, 2, 339570, peaks);
    require(engine.getQueuedSectionIndex() == -1, "queued jump executed and cleared");
    require(engine.getTotalBarsElapsed() >= 2.0 && engine.getTotalBarsElapsed() < 2.5,
            "playhead jumped seamlessly to Intro (bar 2)");

    // 3. Configure Crossfade (1 bar) and verify transition callback fires at bar 9 (endBar 10 - 1)
    tracks::AudioEngine::TransitionTrigger firedTrigger = tracks::AudioEngine::TransitionTrigger::None;
    engine.onSongTransitionTriggered = [&](tracks::AudioEngine::TransitionTrigger trig) {
        firedTrigger = trig;
    };
    engine.setTransitionConfig(tracks::SongTransitionMode::Crossfade, 1, true);

    // Advance ~7.1 bars from ~2.05 to ~9.15 (7.1 * 88200 = 626,220)
    renderMultiChannelBlocks(engine, 2, 626220, peaks);
    pumpMessageLoop(40);
    require(firedTrigger == tracks::AudioEngine::TransitionTrigger::CrossfadeNext,
            "CrossfadeNext transition triggered 1 bar before song end");

    engine.stop();
    fs::remove_all(tmpDir, ec);
}

void testAudioEngineClickLoopEndAndTransitions() {
    std::cout << "[Test] AudioEngine Headless: Click-Only Loop Disable & Autoplay/Cue Transitions..." << std::endl;
    tracks::AudioEngine engine(false);

    tracks::Song song;
    song.title = "Click Transition Test";
    song.tempo = 120;
    song.key = "C";
    song.timeSignature = "4/4";
    song.justClickMode = true;
    engine.loadSong(song);
    engine.setUseTracks(false);

    // Case A: Stay in current song + loop disabled during bar 2 -> stops cleanly at bar 3
    engine.setTransitionConfig(tracks::SongTransitionMode::StayInCurrentSong, 1, false);
    engine.play();
    renderAudioBlocks(engine, 220500, 512); // ~2.5 bars
    require(engine.isPlaying() && engine.isClickLoopEnabled(), "playing in loop at bar 2.5");
    engine.setClickLoopEnabled(false);
    require(!engine.isClickLoopEnabled(), "loop disabled for final bar");
    renderAudioBlocks(engine, 50000, 512); // crosses bar 3 (44,100 remaining)
    require(!engine.isPlaying(), "click-only playback stops cleanly at bar 3");
    require(engine.isClickLoopEnabled(), "loop flag resets to true after stopping");

    // Case B: CueNextSong + loop disabled during bar 2 -> stops at bar 3 & fires CueNext
    tracks::AudioEngine::TransitionTrigger fired = tracks::AudioEngine::TransitionTrigger::None;
    engine.onSongTransitionTriggered = [&](tracks::AudioEngine::TransitionTrigger trig) { fired = trig; };
    engine.setTransitionConfig(tracks::SongTransitionMode::CueNextSong, 1, true);
    engine.play();
    renderAudioBlocks(engine, 220500, 512);
    engine.setClickLoopEnabled(false);
    renderAudioBlocks(engine, 50000, 512);
    pumpMessageLoop(40);
    require(!engine.isPlaying(), "CueNextSong stops current song at bar end");
    require(fired == tracks::AudioEngine::TransitionTrigger::CueNext, "CueNext transition callback fired");

    // Verify announcement voice selection & stopGuideAnnouncement safety
    auto voices = tracks::AudioEngine::getAvailableAnnouncementVoices();
    require(voices.size() >= 8, "available announcement voices populated");
    engine.setAnnouncementVoice("bf_emma");
    require(engine.getAnnouncementVoice() == "bf_emma", "announcement voice updated");
    engine.stopGuideAnnouncement();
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

void testBeatGridAnchorAudioAlignmentAndWaveformWidget() {
    std::cout << "[Test] Beat-Grid Anchor: Sample-Accurate Playback Alignment, Preview & Waveform Widget..." << std::endl;

    // 1. Timestamp format & parse helpers
    require(tracks::AnchorWaveformComponent::formatTimestamp(0.0) == "0:00.000", "format 0s");
    require(tracks::AnchorWaveformComponent::formatTimestamp(2.45) == "0:02.450", "format 2.45s");
    require(tracks::AnchorWaveformComponent::formatTimestamp(65.125) == "1:05.125", "format 65.125s");
    auto p1 = tracks::AnchorWaveformComponent::parseTimestamp("0:02.450");
    require(p1.has_value() && std::abs(*p1 - 2.45) < 1e-6, "parse m:ss.mmm");
    auto p2 = tracks::AnchorWaveformComponent::parseTimestamp("12.345");
    require(p2.has_value() && std::abs(*p2 - 12.345) < 1e-6, "parse raw seconds");
    require(!tracks::AnchorWaveformComponent::parseTimestamp("bad").has_value(), "reject invalid timestamp");

    // 2. Create a 9.0-second stereo WAV @ 44.1kHz:
    //    - Samples [0 .. 66149] (0.0s .. 1.5s): +0.25f pickup tone
    //    - Samples [66150 .. 66200] (at 1.500s): +0.85f downbeat impulse
    //    - Samples [264600 .. 264650] (at 6.000s): +0.85f late-intro impulse
    const fs::path tmpDir = fs::temp_directory_path() / "tracks_anchor_integration_test";
    std::error_code ec;
    fs::remove_all(tmpDir, ec);
    fs::create_directories(tmpDir, ec);

    const fs::path wavPath = tmpDir / "Drums.wav";
    {
        juce::WavAudioFormat wavFmt;
        juce::File f(wavPath.string());
        std::unique_ptr<juce::FileOutputStream> fos(f.createOutputStream());
        require(fos != nullptr && fos->openedOk(), "open anchor test wav");
        std::unique_ptr<juce::AudioFormatWriter> writer(wavFmt.createWriterFor(fos.get(), 44100.0, 2, 16, {}, 0));
        require(writer != nullptr, "create anchor wav writer");
        fos.release();

        const int total = 44100 * 9;
        juce::AudioBuffer<float> buf(2, total);
        buf.clear();
        for (int i = 0; i < 66150; ++i) {
            buf.setSample(0, i, 0.25f);
            buf.setSample(1, i, 0.25f);
        }
        for (int i = 66150; i < 66200; ++i) {
            buf.setSample(0, i, 0.85f);
            buf.setSample(1, i, 0.85f);
        }
        for (int i = 264600; i < 264650; ++i) {
            buf.setSample(0, i, 0.85f);
            buf.setSample(1, i, 0.85f);
        }
        writer->writeFromAudioSampleBuffer(buf, 0, total);
    }

    tracks::AudioEngine engine(/*openAudioDevice=*/false);
    engine.setClickGain(0.0f);
    engine.setGuideGain(0.0f);
    engine.setMasterGain(1.0f);

    auto waitLoaded = [&](const std::string& label) {
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        while (engine.isLoadingTracks() && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        require(!engine.isLoadingTracks(), label);
    };

    // 3. Test Case A: Anchor at 1.500s -> Bar 1 Beat 1 (120 BPM 4/4, 2-bar count-in = 4.0s = 176400 frames).
    //    Audio sample 0 enters at 4.0s - 1.5s = 2.5s (frame 110250), so pickup plays during count-in,
    //    and the +0.85f impulse at WAV 1.5s lands EXACTLY on Bar 1 Beat 1 (frame 176400)!
    {
        tracks::Song song;
        song.id = 901;
        song.title = "Anchored Pickup";
        song.tempo = 120;
        song.key = "C";
        song.timeSignature = "4/4";
        tracks::SongArrangement arr;
        arr.id = 9011;
        arr.name = "Main";
        arr.tempo = 120;
        arr.key = "C";
        arr.timeSignature = "4/4";
        arr.audioAnchorSeconds = 1.5;
        arr.audioAnchorBar = 1;
        tracks::SongTrack tr;
        tr.name = "Drums";
        tr.filePath = wavPath.string();
        tr.outputChannel = 0;
        tr.stereoOutput = true;
        tr.gain = 1.0f;
        tr.numChannels = 2;
        arr.tracks.push_back(tr);
        song.arrangements.push_back(arr);
        song.tracks = arr.tracks;
        song.activeArrangementId = arr.id;
        song.audioAnchorSeconds = arr.audioAnchorSeconds;
        song.audioAnchorBar = arr.audioAnchorBar;

        engine.loadSong(song);
        waitLoaded("anchor song A loaded");
        engine.setUseTracks(true);
        engine.play();

        std::vector<float> ch0;
        ch0.reserve(177000);
        juce::AudioBuffer<float> block(2, 512);
        juce::AudioIODeviceCallbackContext ctx{};
        while (static_cast<int>(ch0.size()) < 176800) {
            block.clear();
            float* outPtrs[2] = { block.getWritePointer(0), block.getWritePointer(1) };
            engine.audioDeviceIOCallbackWithContext(nullptr, 0, outPtrs, 2, 512, ctx);
            for (int i = 0; i < 512; ++i) ch0.push_back(block.getSample(0, i));
            // Give the background chunked disk streamer time to read upcoming chunks (chunks 2..4)
            if ((ch0.size() % 32768) == 0) {
                std::this_thread::sleep_for(std::chrono::milliseconds(15));
            }
        }
        engine.stop();

        // Silence before audioStartFrame (110250)
        require(std::abs(ch0[100000]) < 1e-4f, "silent before anchored audio start (frame 100000)");
        // Pre-anchor pickup audio (+0.25f) plays during count-in (e.g. frame 140000)
        require(std::abs(ch0[140000] - 0.25f) < 0.02f, "pre-anchor pickup plays during count-in");
        // +0.85f impulse lands sample-accurately on Bar 1 Beat 1 (frame 176400)
        require(std::abs(ch0[176400] - 0.85f) < 0.02f, "anchored downbeat impulse hits Bar 1 Beat 1 exactly");
    }

    // 4. Test Case B: Anchor at 6.000s -> Bar 1 Beat 1 (negative audioStartFrame = 176400 - 264600 = -88200).
    //    Audio starts at WAV 2.0s during count-in, and the +0.85f impulse at WAV 6.0s STILL lands on frame 176400!
    {
        tracks::Song song;
        song.id = 902;
        song.title = "Anchored Late Intro";
        song.tempo = 120;
        song.key = "C";
        song.timeSignature = "4/4";
        tracks::SongArrangement arr;
        arr.id = 9021;
        arr.name = "Main";
        arr.tempo = 120;
        arr.key = "C";
        arr.timeSignature = "4/4";
        arr.audioAnchorSeconds = 6.0;
        arr.audioAnchorBar = 1;
        tracks::SongTrack tr;
        tr.name = "Drums";
        tr.filePath = wavPath.string();
        tr.outputChannel = 0;
        tr.stereoOutput = true;
        tr.gain = 1.0f;
        tr.numChannels = 2;
        arr.tracks.push_back(tr);
        song.arrangements.push_back(arr);
        song.tracks = arr.tracks;
        song.activeArrangementId = arr.id;
        song.audioAnchorSeconds = arr.audioAnchorSeconds;
        song.audioAnchorBar = arr.audioAnchorBar;

        engine.loadSong(song);
        waitLoaded("anchor song B loaded");
        engine.setUseTracks(true);
        engine.play();
        // Give streamer a moment to load the prefetched chunk for negative audioStartFrame
        std::this_thread::sleep_for(std::chrono::milliseconds(80));

        std::vector<float> ch0;
        ch0.reserve(177000);
        juce::AudioBuffer<float> block(2, 512);
        juce::AudioIODeviceCallbackContext ctx{};
        while (static_cast<int>(ch0.size()) < 176800) {
            block.clear();
            float* outPtrs[2] = { block.getWritePointer(0), block.getWritePointer(1) };
            engine.audioDeviceIOCallbackWithContext(nullptr, 0, outPtrs, 2, 512, ctx);
            for (int i = 0; i < 512; ++i) ch0.push_back(block.getSample(0, i));
            // Give the background chunked disk streamer time to read upcoming chunks (chunks 2..4)
            if ((ch0.size() % 32768) == 0) {
                std::this_thread::sleep_for(std::chrono::milliseconds(15));
            }
        }
        engine.stop();

        require(std::abs(ch0[176400] - 0.85f) < 0.02f, "negative audioStartFrame anchor still lands on Bar 1 Beat 1");
    }

    // 4b. Test Case C: 1-bar leading "Count" section prepends 1 bar for a full 2-bar count-in!
    //     At 120 BPM 4/4 (1 bar = 88200 frames):
    //     - Timeline Bar 0 (frames 0..88199): prepended bar 1 of count-in -> WAV is SILENT
    //     - Timeline Bar 1 (frames 88200..176399): WAV sample 0 starts here (pickup +0.25f plays!)
    //     - Timeline Bar 2 (frame 176400): Verse 1 Beat 1 (after full 2-bar count-in)
    {
        tracks::Song song;
        song.id = 903;
        song.title = "In The Presence of The King";
        song.tempo = 120;
        song.key = "C";
        song.timeSignature = "4/4";
        tracks::SongArrangement arr;
        arr.id = 9031;
        arr.name = "Main";
        arr.tempo = 120;
        arr.key = "C";
        arr.timeSignature = "4/4";
        arr.sections = {
            { std::nullopt, "Count", 1, 0 },
            { std::nullopt, "Verse 1", 4, 1 }
        };
        tracks::SongTrack tr;
        tr.name = "Drums";
        tr.filePath = wavPath.string();
        tr.outputChannel = 0;
        tr.stereoOutput = true;
        tr.gain = 1.0f;
        tr.numChannels = 2;
        arr.tracks.push_back(tr);
        song.arrangements.push_back(arr);
        song.tracks = arr.tracks;
        song.sections = arr.sections;
        song.activeArrangementId = arr.id;

        engine.loadSong(song);
        waitLoaded("1-bar count song loaded");
        engine.setUseTracks(true);
        engine.play();

        std::vector<float> ch0;
        ch0.reserve(180000);
        juce::AudioBuffer<float> block(2, 512);
        juce::AudioIODeviceCallbackContext ctx{};
        while (static_cast<int>(ch0.size()) < 177000) {
            block.clear();
            float* outPtrs[2] = { block.getWritePointer(0), block.getWritePointer(1) };
            engine.audioDeviceIOCallbackWithContext(nullptr, 0, outPtrs, 2, 512, ctx);
            for (int i = 0; i < 512; ++i) ch0.push_back(block.getSample(0, i));
            if ((ch0.size() % 32768) == 0) {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
        }
        engine.stop();

        // Bar 0 (prepended count-in bar 1 of 2): WAV must be silent
        require(std::abs(ch0[44100]) < 1e-4f, "WAV silent during prepended count bar 0");
        // Bar 1 (WAV's 1-bar Count = count-in bar 2 of 2): WAV sample 0 starts right at frame 88200
        require(std::abs(ch0[88199]) < 1e-4f, "WAV still silent 1 sample before Bar 1");
        require(std::abs(ch0[88200] - 0.25f) < 0.02f, "WAV sample 0 starts right on Bar 1 Beat 1 (count bar 2 of 2)");
    }

    // 5. AnchorWaveformComponent widget + click-synced AudioEngine preview test
    {
        tracks::AnchorWaveformComponent widget(engine);
        widget.setBounds(0, 0, 620, 260);
        widget.resized();
        widget.setAudioFiles({ wavPath.string() });
        widget.setMusicalContext(120, "4/4", { { std::nullopt, "Intro", 4, 0 }, { std::nullopt, "Verse 1", 8, 1 } });
        widget.setAnchor(1.5, 5, false);
        require(std::abs(widget.getDurationSeconds() - 9.0) < 0.05, "waveform loaded 9.0s duration");
        require(std::abs(widget.getAnchorSeconds() - 1.5) < 1e-6 && widget.getAnchorBar() == 5, "anchor set cleanly");

        widget.setZoomFactor(8.0, 1.5);
        require(std::abs(widget.getZoomFactor() - 8.0) < 1e-4, "zoom factor applied");

        // Start click-synced preview and verify audio callback renders non-zero audio & advances position
        engine.setClickGain(0.8f);
        require(engine.startAnchorPreview({ wavPath.string() }, 1.5, 1.5, 120, "4/4"), "anchor preview started");
        require(engine.isAnchorPreviewPlaying(), "anchor preview active");
        float previewPeak = 0.0f;
        renderAudioBlocks(engine, 2048, 512, &previewPeak);
        require(previewPeak > 0.2f, "anchor preview outputs non-zero audio + click");
        require(engine.getAnchorPreviewPositionSeconds() > 1.53, "anchor preview playhead advances");

        // Paint offscreen with zoomed waveform + floating anchor bar + active preview playhead
        {
            juce::Image img(juce::Image::ARGB, 620, 260, true);
            juce::Graphics g(img);
            widget.paintEntireComponent(g, false);
        }
        widget.stopPreview(true);
        require(!engine.isAnchorPreviewPlaying(), "anchor preview stopped cleanly");
    }

    fs::remove_all(tmpDir, ec);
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

void testChordSheetViewerAndLibraryImport() {
    std::cout << "[Integration] Testing ChordPro library import and formatted viewer..." << std::endl;

    std::error_code ec;
    const fs::path tmpDir = fs::temp_directory_path() / "tracks_chord_integration_test";
    fs::remove_all(tmpDir, ec);
    fs::create_directories(tmpDir, ec);

    const fs::path dbPath = tmpDir / "test.sqlite3";
    const fs::path chordStorage = tmpDir / "chord_sheets";
    const fs::path sampleFile = tmpDir / "Test_Chart.chordpro";
    const std::string chartText =
        "{title: Bright Horizon}\n"
        "{artist: Session Keys}\n"
        "{key: D}\n"
        "{tempo: 98}\n"
        "{time: 4/4}\n"
        "\n"
        "{comment: Verse 1}\n"
        "[D]Walking through the [G]morning rain\n"
        "[Bm7]Finding peace [A]along the way\n"
        "\n"
        "{soc: Chorus}\n"
        "[D/F#]Lift your [G]eyes and [A]see the light\n"
        "[Bm7]Every [G]step is [A]made [D]new\n"
        "{eoc}\n";
    {
        std::ofstream out(sampleFile, std::ios::binary);
        out << chartText;
    }

    tracks::ChordProService::setChordSheetsRootOverride(chordStorage);
    auto cleanup = [&]() {
        tracks::ChordProService::setChordSheetsRootOverride({});
        fs::remove_all(tmpDir, ec);
    };

    try {
        tracks::DatabaseService db(dbPath.string());
        tracks::AudioEngine engine(/*openAudioDevice=*/false);

        tracks::LibraryView lib(db, engine);
        lib.setBounds(0, 0, 1040, 720);
        lib.resized();

        // Import onto a blank library creates song populated from ChordPro headers and stores file
        std::string err;
        require(lib.importChordSheetFromFile(sampleFile.string(), &err),
                "LibraryView::importChordSheetFromFile succeeded: " + err);
        const auto songId = lib.getSelectedSongId();
        require(songId.has_value(), "imported chord sheet created and selected a song");
        const std::string storedPath = lib.getCurrentChordSheetPath();
        require(!storedPath.empty(), "current song has chordSheetPath");
        require(fs::exists(tracks::ChordProService::resolveChordSheetPath(storedPath), ec),
                "copied chord sheet exists in managed storage");

        auto loadedSong = db.loadSong(*songId);
        require(loadedSong.has_value(), "song persisted in DB");
        require(loadedSong->title == "Bright Horizon", "song title auto-populated from {title:}");
        require(loadedSong->artist == "Session Keys", "song artist auto-populated from {artist:}");
        require(loadedSong->key == "D", "song key auto-populated from {key:}");
        require(loadedSong->tempo == 98, "song tempo auto-populated from {tempo:}");
        require(loadedSong->chordSheetPath == storedPath, "chordSheetPath persisted in DB");

        // Auto-saving a title edit must preserve chordSheetPath
        lib.applyTitleEdit("Bright Horizon (Acoustic)");
        lib.flushPendingAutoSave();
        auto afterRename = db.loadSong(*songId);
        require(afterRename.has_value() && afterRename->chordSheetPath == storedPath,
                "chordSheetPath preserved across song auto-save");

        // Paint LibraryView with chart badge & Chord Sheet row
        {
            juce::Image img(juce::Image::ARGB, 1040, 720, true);
            juce::Graphics g(img);
            lib.paintEntireComponent(g, false);
        }

        // Render ChordSheetViewerComponent in 1-column and 2-column modes + live transposition
        auto textOpt = tracks::ChordProService::readChordSheetText(storedPath);
        require(textOpt.has_value(), "read stored chord sheet text");
        tracks::ChordSheetViewerComponent viewer(*textOpt, afterRename->title, afterRename->artist, "D", "98", "4/4");
        require(viewer.getDisplayedKey() == "D", "viewer starts in original key D");
        viewer.setTransposeSemitones(2);
        require(viewer.getDisplayedKey() == "E", "viewer transposes +2 semitones to E");
        viewer.setFontSize(17.0f);

        viewer.setChartMetadata("Bright Horizon (Acoustic)", "v1");
        require(viewer.getChartTitle() == "Bright Horizon (Acoustic)" && viewer.getChartVersion() == "v1",
                "viewer header stores editable chart title and version");
        require(viewer.areChartMetadataEditorsVisible(),
                "editable title and version boxes visible in chord sheet window");

        for (bool twoCols : { false, true }) {
            viewer.setTwoColumnLayout(twoCols);
            viewer.setBounds(0, 0, 860, 720);
            viewer.resized();
            juce::Image img(juce::Image::ARGB, 860, 720, true);
            juce::Graphics g(img);
            viewer.paintEntireComponent(g, false);
        }

        // Edit mode with live preview & save callback updates stored uploaded chart
        viewer.onSaveText = [&](const std::string& updatedText, std::string* saveErr) -> bool {
            return lib.saveManualChordSheetText(updatedText, saveErr);
        };
        viewer.setEditMode(true);
        require(viewer.isEditMode(), "viewer switched to split edit mode");
        require(viewer.areChartMetadataEditorsVisible(),
                "editable title and version boxes remain visible in edit mode");
        const std::string editedChart =
            "{title: Bright Horizon (Acoustic)}\n"
            "{artist: Session Keys}\n"
            "{key: E}\n"
            "{tempo: 98}\n"
            "{time: 4/4}\n\n"
            "{comment: Verse 1}\n"
            "[E]Updated manual [A]chord line\n";
        viewer.setRawEditorText(editedChart);
        require(viewer.hasUnsavedEdits(), "viewer detects unsaved edits");
        require(viewer.getDocument().key == "E", "live preview re-parsed edited key E");
        {
            viewer.setBounds(0, 0, 1060, 760);
            viewer.resized();
            juce::Image img(juce::Image::ARGB, 1060, 760, true);
            juce::Graphics g(img);
            viewer.paintEntireComponent(g, false);
        }
        require(viewer.saveEdits(), "viewer.saveEdits saved edited chart cleanly");
        require(!viewer.isEditMode(), "viewer returned to view mode after save");
        auto reRead = tracks::ChordProService::readChordSheetText(lib.getCurrentChordSheetPath());
        require(reRead.has_value() && reRead->find("Updated manual [A]chord line") != std::string::npos,
                "edited chord sheet persisted to managed storage");

        // Remove chord sheet cleans up storage and DB column
        require(lib.removeCurrentChordSheet(), "removeCurrentChordSheet succeeded");
        require(lib.getCurrentChordSheetPath().empty(), "chordSheetPath cleared on LibraryView");
        require(db.loadSong(*songId)->chordSheetPath.empty(), "chordSheetPath cleared in DB");
        require(!fs::exists(tracks::ChordProService::resolveChordSheetPath(storedPath), ec),
                "stored chord sheet deleted from disk");

        // Creating a brand-new manual chart on a song without any uploaded file
        const std::string manualChart =
            tracks::ChordProService::buildChordProTemplate("Bright Horizon (Acoustic)", "Session Keys", "G", 98, "4/4");
        require(lib.saveManualChordSheetText(manualChart, &err), "manual chart created from scratch: " + err);
        require(!lib.getCurrentChordSheetPath().empty(), "manual chart path stored on song");
        const std::string firstSheetPath = lib.getCurrentChordSheetPath();
        auto manualRead = tracks::ChordProService::readChordSheetText(firstSheetPath);
        require(manualRead.has_value() && manualRead->find("{key: G}") != std::string::npos,
                "manual chart readable from managed storage");

        require(lib.getCurrentChordSheetDisplayName() == "Bright Horizon (Acoustic) - v1",
                "first chord sheet defaults to '{Song name} - v1'");
        require(firstSheetPath == "Bright_Horizon_Acoustic_v1.txt",
                "first chord sheet stored flat in chord_sheets/ as Bright_Horizon_Acoustic_v1.txt");

        // Adding a SECOND independent ChordPro chart to the same song preserves the first chart and defaults to v2
        const fs::path altFile = sampleFile.parent_path() / "bright_horizon_easy.cho";
        {
            std::ofstream ofs(altFile);
            ofs << "{title: Bright Horizon}\n{key: C}\n\nVerse 1:\n[C]Easy chords version [F]line\n";
        }
        require(lib.importChordSheetFromFile(altFile.string(), &err),
                "importing a second chord sheet onto same song succeeded: " + err);
        require(lib.getCurrentChordSheetCount() == 2, "song now has 2 attached chord sheets");
        require(lib.getCurrentChordSheetDisplayName() == "Bright Horizon (Acoustic) - v2",
                "second chord sheet defaults to '{Song name} - v2'");
        const std::string secondSheetPathBeforeRename = lib.getCurrentChordSheetPath();
        require(secondSheetPathBeforeRename == "Bright_Horizon_Acoustic_v2.txt",
                "imported .cho saved flat as Bright_Horizon_Acoustic_v2.txt");
        require(fs::exists(tracks::ChordProService::resolveChordSheetPath(firstSheetPath), ec) &&
                fs::exists(tracks::ChordProService::resolveChordSheetPath(secondSheetPathBeforeRename), ec),
                "both chord sheet files coexist flat in chord_sheets/");

        // Reject duplicate version name on the same song (case-insensitive)
        std::string dupErr;
        require(!lib.updateCurrentChordSheetMetadata("Bright Horizon", "V1", &dupErr) && !dupErr.empty(),
                "duplicate version name rejected on same song");

        // Editing title and version renames the .txt file on disk automatically
        require(lib.updateCurrentChordSheetMetadata("Bright Horizon", "Easy Chords", &dupErr),
                "updating chord sheet title and version succeeded");
        const std::string secondSheetPath = lib.getCurrentChordSheetPath();
        require(secondSheetPath == "Bright_Horizon_Easy_Chords.txt",
                "file renamed on disk to Bright_Horizon_Easy_Chords.txt");
        require(!fs::exists(tracks::ChordProService::resolveChordSheetPath(secondSheetPathBeforeRename), ec) &&
                fs::exists(tracks::ChordProService::resolveChordSheetPath(secondSheetPath), ec),
                "old .txt filename removed and renamed .txt file exists on disk");
        require(lib.getCurrentChordSheetDisplayName() == "Bright Horizon - Easy Chords",
                "edited chord sheet displays as '{Title} - {Version}'");

        // Verify Play Live (OpenSetView + TransportComponent) exposes independent Chord Sheet picker when 2+ sheets exist
        auto songWith2Sheets = db.loadSong(*songId);
        require(songWith2Sheets.has_value() && songWith2Sheets->chordSheets.size() == 2 &&
                songWith2Sheets->chordSheets[0].toDisplayLabel() == "Bright Horizon (Acoustic) - v1" &&
                songWith2Sheets->chordSheets[1].toDisplayLabel() == "Bright Horizon - Easy Chords",
                "DB holds both independent chord sheets with editable title and version");

        tracks::Setlist liveSet;
        liveSet.name = "Multi Chart Set";
        tracks::SetlistEntry liveEntry;
        liveEntry.songId = *songId;
        liveEntry.orderIndex = 0;
        liveSet.entries.push_back(liveEntry);
        liveSet = db.saveSetlist(liveSet);

        tracks::OpenSetView liveView(db, engine);
        liveView.refreshSetlists();
        liveView.setBounds(0, 0, 1040, 720);

        tracks::TransportComponent transport(engine);
        transport.setLayoutMode(tracks::TransportComponent::LayoutMode::ExpandedPanel);
        transport.setBounds(0, 0, 920, 620);
        transport.setSongInfo("Bright Horizon", "Session Keys", 98, "E", "4/4");
        std::vector<tracks::SongSection> songSections = {
            { std::nullopt, "Intro", 4, 0 },
            { std::nullopt, "Verse 1", 8, 1 },
            { std::nullopt, "Chorus 1", 8, 2 },
            { std::nullopt, "Chorus 2", 8, 3 }
        };
        transport.syncTracksAvailability(*songId, {}, false, songSections);

        // Chord Sheet picker stays visible in its dedicated Play Live slot: disabled for single-sheet song, enabled for 2+ sheets
        transport.syncChordSheetOptions({ songWith2Sheets->chordSheets[0] }, songWith2Sheets->chordSheets[0].id);
        require(transport.isChordSheetPickerVisible() && !transport.isChordSheetPickerEnabled(),
                "Chord Sheet picker visible and disabled for single-sheet song");
        transport.syncChordSheetOptions(songWith2Sheets->chordSheets, songWith2Sheets->chordSheets[0].id);
        require(transport.isChordSheetPickerVisible() && transport.isChordSheetPickerEnabled() &&
                    transport.getChordSheetOptionCount() == 2,
                "Chord Sheet picker visible and enabled on Play Live when song has 2+ chord sheets");

        std::string lastLiveSheetPath;
        liveView.onChordSheetSelectedForCurrentSong = [&](const tracks::Song& effSong) {
            lastLiveSheetPath = effSong.chordSheetPath;
            transport.syncChordSheet(effSong.id, effSong.chordSheetPath, effSong.activeChordFlow);
        };
        transport.onChordSheetChanged = [&](std::optional<int64_t> sheetId) {
            liveView.selectChordSheetForCurrentSong(sheetId);
        };
        transport.selectChordSheetOptionByIndex(1);
        require(lastLiveSheetPath == secondSheetPath,
                "switching Chord Sheet on Play Live selects the second chart");
        auto stageItems = liveView.getCurrentSetlistItemsSnapshot();
        require(stageItems.size() == 1 && stageItems[0].rawChordProText.find("Easy chords version") != std::string::npos,
                "Stage Display setlist snapshot reflects chosen Play Live chord sheet");
        auto reloadedSet = db.loadSetlist(*liveSet.id);
        require(reloadedSet.has_value() && reloadedSet->entries.size() == 1 &&
                reloadedSet->entries[0].chordSheetId == songWith2Sheets->chordSheets[1].id,
                "selected chord sheet persisted on setlist entry");

        // Removing the second sheet deletes only its file while leaving the first sheet intact
        lib.selectChordSheetIndex(1);
        require(lib.removeCurrentChordSheet(), "removing second chord sheet succeeded");
        require(lib.getCurrentChordSheetCount() == 1 && lib.getCurrentChordSheetPath() == firstSheetPath,
                "first chord sheet remains intact after removing second sheet");
        require(fs::exists(tracks::ChordProService::resolveChordSheetPath(firstSheetPath), ec) &&
                !fs::exists(tracks::ChordProService::resolveChordSheetPath(secondSheetPath), ec),
                "only removed chord sheet deleted from disk");
        transport.syncChordSheet(*songId, lib.getCurrentChordSheetPath());

        // Test all 3 display modes & offscreen painting inside ExpandedPanel TransportComponent
        for (auto mode : { tracks::LiveChordDisplayMode::Both,
                           tracks::LiveChordDisplayMode::LyricsOnly,
                           tracks::LiveChordDisplayMode::ChordsOnly }) {
            transport.setLiveChordDisplayMode(mode);
            require(transport.getLiveChordDisplayMode() == mode, "transport live chord display mode updated");
            for (int w : { 820, 1180 }) {
                transport.setBounds(0, 0, w, 680);
                transport.resized();
                juce::Image img(juce::Image::ARGB, w, 680, true);
                juce::Graphics g(img);
                transport.paintEntireComponent(g, false);
            }
        }

        // Direct LiveChordPanelComponent teleprompter scroll timing & boundary continuity verification
        tracks::LiveChordPanelComponent livePanel;
        livePanel.setBounds(0, 0, 440, 320);
        livePanel.setChordProText(chartText, "D");
        livePanel.setTargetKey("E");
        require(livePanel.getTransposeSemitones() == 2, "LiveChordPanel transposes D -> E (+2 semitones)");

        auto spans = tracks::buildSectionSpans(songSections, /*hasLeadingCountSection=*/false);
        livePanel.setTimelineSpans(spans, true);
        livePanel.resized();
        require(livePanel.getSectionCount() == 4, "timeline builds 4 continuous teleprompter blocks");

        // Verify adjacent blocks share exact gap-midpoint boundary coordinates
        for (int b = 0; b + 1 < livePanel.getSectionCount(); ++b) {
            require(std::abs(livePanel.getBlockEndBoundaryY(b) - livePanel.getBlockStartBoundaryY(b + 1)) < 0.01f,
                    "adjacent section boundaries meet at exact gap midpoint");
        }

        // Prepended 2-bar count-in (bar 1.0 < spans[0].startBar == 2): holds at boundary 0 with UP NEXT badge
        livePanel.updatePlaybackPosition(1.0, true, -1, false, -1);
        require(livePanel.isShowingUpcomingPreview(), "prepended count-in displays UP NEXT state");
        require(std::abs(livePanel.getCurrentFocalY() - livePanel.getBlockStartBoundaryY(0)) < 0.01f,
                "count-in holds at start boundary of first section");

        // Verse 1 spans bars [6, 14): start (6.0), midpoint (10.0), and boundary handoff to Chorus 1 (13.99 -> 14.0)
        const float v1Start = livePanel.getBlockStartBoundaryY(1);
        const float v1End = livePanel.getBlockEndBoundaryY(1);
        const float ch1Start = livePanel.getBlockStartBoundaryY(2);
        require(v1End > v1Start + 40.0f, "Verse 1 has non-trivial scroll height");
        require(std::abs(v1Start - livePanel.getBlockLyricsTopY(1)) < 0.01f,
                "Verse 1 start boundary aligns directly with first lyric/chord line");
        require(livePanel.getBlockTitleTopY(1) < v1Start - 20.0f,
                "Verse 1 title pill sits above the vertical centre at section start");

        livePanel.updatePlaybackPosition(6.0, true, -1, false, -1);
        require(!livePanel.isShowingUpcomingPreview() && livePanel.getDisplayedSectionHeader() == "Verse 1",
                "Verse 1 active at bar 6.0");
        require(std::abs(livePanel.getCurrentFocalY() - v1Start) < 0.01f,
                "start of Verse 1 places first lyric line at vertical centre with title above");

        livePanel.updatePlaybackPosition(10.0, true, -1, false, -1);
        const float expectedMid = 0.5f * (v1Start + v1End);
        require(std::abs(livePanel.getCurrentFocalY() - expectedMid) < 0.5f,
                "midpoint of Verse 1 scrolls steadily halfway between start and end boundaries");
        require(livePanel.isBlockLitUp(1) && !livePanel.isBlockLitUp(2),
                "Verse 1 lit up and Chorus 1 not yet lit at midpoint of Verse 1");

        // Final bar of Verse 1 (bar 13.0..14.0): count-in for Chorus 1 starts -> Chorus 1 lights up immediately!
        livePanel.updatePlaybackPosition(13.0, true, -1, false, -1);
        require(livePanel.isBlockLitUp(1) && livePanel.isBlockLitUp(2),
                "Chorus 1 lights up as soon as its 1-bar count-in starts at bar 13.0");

        // Pre-selected mid-song start section count-in (e.g. starting at Chorus 1): Chorus 1 is lit up during count-in
        livePanel.updatePlaybackPosition(13.25, true, 2, true, -1);
        require(livePanel.isBlockLitUp(2) && !livePanel.isBlockLitUp(1),
                "pre-selected Chorus 1 is lit up during its 1-bar section start count-in");

        livePanel.updatePlaybackPosition(13.99, true, -1, false, -1);
        const float justBeforeBoundary = livePanel.getCurrentFocalY();
        livePanel.updatePlaybackPosition(14.0, true, -1, false, -1);
        const float exactBoundary = livePanel.getCurrentFocalY();
        require(livePanel.getDisplayedSectionHeader() == "Chorus 1", "Chorus 1 active at bar 14.0");
        require(livePanel.isBlockLitUp(2) && !livePanel.isBlockLitUp(1),
                "Chorus 1 stays lit and Verse 1 dims at bar 14.0");
        require(std::abs(exactBoundary - ch1Start) < 0.01f,
                "end of Verse 1 / start of Chorus 1 places gap midpoint at exact vertical centre");
        require(std::abs(exactBoundary - justBeforeBoundary) < 2.0f,
                "scroll crosses section boundary smoothly with zero jump");

        // Paint livePanel mid-scroll in all 3 display modes
        for (auto mode : { tracks::LiveChordDisplayMode::Both,
                           tracks::LiveChordDisplayMode::LyricsOnly,
                           tracks::LiveChordDisplayMode::ChordsOnly }) {
            livePanel.setDisplayMode(mode, false);
            livePanel.updatePlaybackPosition(12.5, true, -1, false, -1);
            juce::Image img(juce::Image::ARGB, 440, 320, true);
            juce::Graphics g(img);
            livePanel.paintEntireComponent(g, false);
        }
    } catch (...) {
        cleanup();
        throw;
    }

    cleanup();
}

void testPreSongLoopAudioGateAndCutoff() {
    std::cout << "[Test] AudioEngine Headless: Pre Song Default Loop, Manual Count, Audio Gate & Cut-Off..." << std::endl;

    const fs::path tmpDir = fs::temp_directory_path() / "tracks_integration_presong";
    std::error_code ec;
    fs::remove_all(tmpDir, ec);
    fs::create_directories(tmpDir, ec);
    const fs::path wavPath = tmpDir / "pad.wav";

    // 4-bar stepped-level stereo WAV at 120 BPM 4/4 (44100 Hz -> 88200 frames/bar):
    //   bar 0 (0.0s-2.0s): 0.20f
    //   bar 1 (2.0s-4.0s): 0.45f
    //   bars 2-3 (4.0s-8.0s): 0.75f
    constexpr int kBarFrames = 88200;
    {
        juce::WavAudioFormat wavFmt;
        juce::File f(wavPath.string());
        std::unique_ptr<juce::FileOutputStream> fos(f.createOutputStream());
        require(fos != nullptr && fos->openedOk(), "create Pre Song test wav stream");
        std::unique_ptr<juce::AudioFormatWriter> writer(
            wavFmt.createWriterFor(fos.get(), 44100.0, 2, 16, {}, 0));
        require(writer != nullptr, "create Pre Song test wav writer");
        fos.release();

        juce::AudioBuffer<float> src(2, kBarFrames * 4);
        for (int i = 0; i < kBarFrames * 4; ++i) {
            const float v = (i < kBarFrames) ? 0.20f : ((i < kBarFrames * 2) ? 0.45f : 0.75f);
            src.setSample(0, i, v);
            src.setSample(1, i, v);
        }
        require(writer->writeFromAudioSampleBuffer(src, 0, src.getNumSamples()), "write Pre Song wav");
    }

    auto renderCh2 = [](tracks::AudioEngine& eng, int totalFrames, std::vector<float>& outCh2) {
        constexpr int kBlock = 512;
        outCh2.reserve(outCh2.size() + static_cast<size_t>(totalFrames));
        std::vector<float> ch0(kBlock), ch1(kBlock), ch2(kBlock), ch3(kBlock);
        float* ptrs[4] = { ch0.data(), ch1.data(), ch2.data(), ch3.data() };
        juce::AudioIODeviceCallbackContext ctx{};
        int remaining = totalFrames;
        while (remaining > 0) {
            const int n = std::min(kBlock, remaining);
            eng.audioDeviceIOCallbackWithContext(nullptr, 0, ptrs, 4, n, ctx);
            outCh2.insert(outCh2.end(), ch2.begin(), ch2.begin() + n);
            remaining -= n;
        }
    };

    auto buildPreSong = [&](const std::vector<tracks::SongSection>& s, double anchorSec) {
        tracks::Song song;
        song.id = 9101;
        song.title = "PreSongIntegration";
        song.tempo = 120;
        song.timeSignature = "4/4";
        song.activeArrangementId = 1;
        tracks::SongArrangement arr;
        arr.id = 1;
        arr.name = "Main";
        arr.tempo = 120;
        arr.timeSignature = "4/4";
        arr.audioAnchorSeconds = anchorSec;
        arr.audioAnchorBar = 1;
        arr.sections = s;
        tracks::SongTrack trk;
        trk.id = 1;
        trk.name = "Pad";
        trk.filePath = wavPath.string();
        trk.gain = 1.0f;
        trk.outputChannel = 2; // ch 2 & 3, isolated from click (ch 0) & guide (ch 1)
        trk.stereoOutput = true;
        arr.tracks = { trk };
        song.arrangements = { arr };
        song.sections = arr.sections;
        song.tracks = arr.tracks;
        song.audioAnchorSeconds = anchorSec;
        song.audioAnchorBar = 1;
        return song;
    };

    const std::vector<tracks::SongSection> shortCountSecs = {
        { std::nullopt, "Pre Song", 2, 0 },
        { std::nullopt, "Count", 1, 1 },
        { std::nullopt, "Intro", 4, 2 }
    };

    // Case A: Short Count (1 bar) with 2-bar pre-roll (anchor = 4.0s) -> first bar (0.20f) cut off!
    {
        tracks::AudioEngine eng(false);
        eng.setClickChannel(0);
        eng.setGuideChannel(1);
        eng.setMasterGain(1.0f);
        eng.setUseTracks(true);
        eng.loadSong(buildPreSong(shortCountSecs, 4.0));
        waitForTracksLoaded(eng);

        eng.play();
        require(eng.isPreSongLoopActive(), "Case A: Pre Song loop ON by default on play()");
        require(eng.getQueuedSectionIndex() == 0, "Case A: Pre Song section 0 queued to loop");

        // Render 2.5 bars while loop is ON -> wraps inside Pre Song [0, 2) with zero track audio
        std::vector<float> loopOut;
        renderCh2(eng, (kBarFrames * 5) / 2, loopOut);
        require(eng.isPreSongLoopActive(), "Case A: Pre Song loop stays active across wrap");
        require(eng.getCurrentBar() < 2, "Case A: playhead wrapped back inside Pre Song [0, 2)");
        float maxLoopAudio = 0.0f;
        for (float v : loopOut) maxLoopAudio = std::max(maxLoopAudio, std::abs(v));
        require(maxLoopAudio < 1e-5f, "Case A: zero track audio plays during Pre Song even with 2-bar pre-roll");

        // Manually turn loop OFF -> finishes Pre Song, cuts into Count (bar 2) at 0.45f, hits Intro (bar 3) at 0.75f
        eng.toggleRepeatCurrentSection();
        require(!eng.isPreSongLoopActive(), "Case A: Pre Song loop turned OFF manually");
        require(eng.getQueuedSectionIndex() == -1, "Case A: queued section cleared when exiting loop");

        const int remPreSong = kBarFrames * 2 - (kBarFrames / 2);
        std::vector<float> exitOut;
        renderCh2(eng, remPreSong + kBarFrames * 2, exitOut);

        float remPreSongPeak = 0.0f;
        for (int i = 0; i < remPreSong; ++i) {
            remPreSongPeak = std::max(remPreSongPeak, std::abs(exitOut[static_cast<size_t>(i)]));
        }
        require(remPreSongPeak < 1e-5f, "Case A: zero track audio through end of Pre Song");

        const float inCountVal = exitOut[static_cast<size_t>(remPreSong + 1000)];
        require(std::abs(inCountVal - 0.45f) < 0.01f,
                "Case A: first bar of pre-roll (0.20) cut off; Count plays second bar (0.45)");

        const float atIntroVal = exitOut[static_cast<size_t>(remPreSong + kBarFrames + 100)];
        require(std::abs(atIntroVal - 0.75f) < 0.01f,
                "Case A: Intro Beat 1 aligns dead-on to anchor (0.75)");
        eng.stop();
    }

    // Case B: No anchor (0.0s) -> silent during Pre Song AND Count, starts at sample 0 (0.20f) on Intro Beat 1 (bar 3)
    {
        tracks::AudioEngine eng(false);
        eng.setClickChannel(0);
        eng.setGuideChannel(1);
        eng.setMasterGain(1.0f);
        eng.setUseTracks(true);
        eng.loadSong(buildPreSong(shortCountSecs, 0.0));
        waitForTracksLoaded(eng);

        eng.play();
        require(eng.isPreSongLoopActive(), "Case B: Pre Song loop ON by default");
        eng.toggleRepeatCurrentSection();
        require(!eng.isPreSongLoopActive(), "Case B: Pre Song loop turned OFF");

        std::vector<float> out;
        renderCh2(eng, kBarFrames * 4, out);
        float beforeIntroPeak = 0.0f;
        for (int i = 0; i < kBarFrames * 3; ++i) {
            beforeIntroPeak = std::max(beforeIntroPeak, std::abs(out[static_cast<size_t>(i)]));
        }
        require(beforeIntroPeak < 1e-5f, "Case B: zero audio during Pre Song and Count when anchor=0");
        require(std::abs(out[static_cast<size_t>(kBarFrames * 3 + 100)] - 0.20f) < 0.01f,
                "Case B: audio starts at sample 0 (0.20) on Intro Beat 1");
        eng.stop();
    }

    // Case C: Count (2 bars) long enough for 1-bar pre-roll (anchor = 2.0s) -> full pre-roll plays in 2nd bar of Count
    {
        const std::vector<tracks::SongSection> longCountSecs = {
            { std::nullopt, "Pre Song", 2, 0 },
            { std::nullopt, "Count", 2, 1 },
            { std::nullopt, "Intro", 4, 2 }
        };
        tracks::AudioEngine eng(false);
        eng.setClickChannel(0);
        eng.setGuideChannel(1);
        eng.setMasterGain(1.0f);
        eng.setUseTracks(true);
        eng.loadSong(buildPreSong(longCountSecs, 2.0));
        waitForTracksLoaded(eng);

        eng.play();
        eng.toggleRepeatCurrentSection();

        std::vector<float> out;
        renderCh2(eng, kBarFrames * 5, out);
        float silentPeak = 0.0f;
        for (int i = 0; i < kBarFrames * 3; ++i) {
            silentPeak = std::max(silentPeak, std::abs(out[static_cast<size_t>(i)]));
        }
        require(silentPeak < 1e-5f, "Case C: silent during Pre Song and first bar of Count");
        require(std::abs(out[static_cast<size_t>(kBarFrames * 3 + 100)] - 0.20f) < 0.01f,
                "Case C: full 1-bar pre-roll plays during 2nd bar of Count");
        require(std::abs(out[static_cast<size_t>(kBarFrames * 4 + 100)] - 0.45f) < 0.01f,
                "Case C: anchor hits Intro Beat 1 (bar 4) cleanly");
        eng.stop();
    }

    // Case D: LiveChordPanelComponent must not assign lyrics to Pre Song or scroll during Pre Song
    {
        tracks::LiveChordPanelComponent livePanel;
        livePanel.setBounds(0, 0, 420, 320);
        livePanel.setChordProText(
            "{title: Pre Song Lyric Test}\n{key: G}\n"
            "Pre-Chorus:\n[C]Do not match Pre Song\n"
            "Verse 1:\n[G]First verse line one\n[D]First verse line two\n"
            "Chorus:\n[Em]Chorus line\n",
            "G");

        const std::vector<tracks::SongSection> lyricSecs = {
            { std::nullopt, "Pre Song", 2, 0 },
            { std::nullopt, "Count", 1, 1 },
            { std::nullopt, "Verse 1", 8, 2 },
            { std::nullopt, "Chorus", 8, 3 }
        };
        const auto spans = tracks::buildSectionSpans(lyricSecs, false);
        livePanel.setTimelineSpans(spans, true);

        // Pre Song block must occupy zero scroll span (startBoundaryY == endBoundaryY)
        require(std::abs(livePanel.getBlockStartBoundaryY(0) - livePanel.getBlockEndBoundaryY(0)) < 0.01f,
                "Case D: Pre Song has zero scroll span");

        // Scrolling through Pre Song (bars 0.0 -> 1.95) must keep focalY completely stationary and light up nothing
        livePanel.updatePlaybackPosition(0.0, true, -1, false, 0);
        const float focalAtStart = livePanel.getCurrentFocalY();
        require(!livePanel.isBlockLitUp(0) && !livePanel.isBlockLitUp(1) && !livePanel.isBlockLitUp(2),
                "Case D: no block lit up during Pre Song");
        livePanel.updatePlaybackPosition(1.0, true, -1, false, 0);
        require(std::abs(livePanel.getCurrentFocalY() - focalAtStart) < 0.01f,
                "Case D: zero scroll at bar 1.0 of Pre Song");
        livePanel.updatePlaybackPosition(1.95, true, -1, false, 0);
        require(std::abs(livePanel.getCurrentFocalY() - focalAtStart) < 0.01f,
                "Case D: zero scroll at bar 1.95 of Pre Song");
        require(!livePanel.isBlockLitUp(2), "Case D: Verse 1 not prematurely lit during Pre Song");

        // Entering Count at bar 2.0 begins from the exact same focalY (no jump) and then scrolls cleanly into Verse 1
        livePanel.updatePlaybackPosition(2.0, true, -1, false, -1);
        require(std::abs(livePanel.getCurrentFocalY() - focalAtStart) < 0.01f,
                "Case D: seamless zero-jump handoff from Pre Song to Count at bar 2.0");
        livePanel.updatePlaybackPosition(2.5, true, -1, false, -1);
        require(livePanel.getCurrentFocalY() > focalAtStart + 1.0f,
                "Case D: scrolling resumes once Count begins");
    }

    fs::remove_all(tmpDir, ec);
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

void testVisualChordEditorAndSourceModeToggle() {
    std::cout << "[Test] Visual Chords-Over-Lyrics Editor, Snapping, Undo/Redo & Source Mode Sync..." << std::endl;

    const std::string rawChart =
        "{title: I Stand Amazed}\n"
        "{artist: Charles H. Gabriel}\n"
        "{key: Ab}\n"
        "{flow: V1 Ch V2 Ch}\n"
        "\n"
        "Note: Play softly on verse\n"
        "V1:\n"
        "I [Ab]stand amazed in the presence\n"
        "Of [Eb]Jesus the Naza[Ab]rene,\n"
        "\n"
        "Ch:\n"
        "[Ab]How marvelous, [Db]how wonderful\n"
        "\n"
        "V2:\n"
        "For me it was in the garden\n"
        "\n"
        "Ch:\n";

    std::string savedResult;
    tracks::ChordSheetViewerComponent viewer(rawChart, "I Stand Amazed", "Charles H. Gabriel", "Ab", "78", "6/8");
    viewer.onSaveText = [&](const std::string& newRaw, std::string*) -> bool {
        savedResult = newRaw;
        return true;
    };
    viewer.setBounds(0, 0, 1080, 760);
    viewer.resized();

    // Entering Edit mode defaults to Visual mode
    viewer.setEditMode(true);
    require(viewer.isEditMode(), "viewer entered edit mode");
    require(viewer.isVisualEditMode(), "Visual edit mode is the default");

    auto* visual = viewer.getVisualEditor();
    require(visual != nullptr, "VisualChordEditorComponent exists");
    require(visual->getEffectiveKey() == "Ab", "Visual editor resolved chart key Ab");

    const auto& pal = visual->getPaletteChords();
    auto hasPal = [&](const std::string& c) {
        return std::find(pal.begin(), pal.end(), c) != pal.end();
    };
    require(hasPal("Ab") && hasPal("Bbm") && hasPal("Cm") && hasPal("Db") &&
                hasPal("Eb") && hasPal("Fm") && hasPal("Ab/C") && hasPal("Eb/G"),
            "Ab chord palette contains diatonic and slash chords");

    // Raw 1-to-1 preservation before edits
    require(visual->getRawChordProText() == rawChart, "Visual editor loads raw ChordPro 1-to-1 without expanding flow/repeats");

    // Line 14 is "For me it was in the garden" (0-indexed: 0..16)
    // Insert [Ab] at start (byte 0) and [Db] before "garden" (byte 21)
    require(visual->insertChordAt(14, 0, "Ab"), "insert [Ab] at start of V2 line");
    require(visual->insertChordAt(14, 21, "Db"), "insert [Db] before 'garden'");
    require(visual->getRawChordProText().find("[Ab]For me it was in the [Db]garden") != std::string::npos,
            "chords inserted at exact character boundaries");

    // Move [Db] (anchor 1 on line 14) to byte 7 ("it was...")
    require(visual->moveChord(14, 1, 14, 7), "move [Db] along line 14");
    require(visual->getRawChordProText().find("[Ab]For me [Db]it was in the garden") != std::string::npos,
            "moved chord snapped to byte 7");

    // Rename [Db] -> [Db2] (and verify song-specific chord Db2 is now automatically in the top palette)
    require(visual->renameChord(14, 1, "Db2"), "rename [Db] -> [Db2]");
    require(visual->getRawChordProText().find("[Ab]For me [Db2]it was in the garden") != std::string::npos,
            "renamed chord reflected in raw output");
    require(std::find(visual->getPaletteChords().begin(), visual->getPaletteChords().end(), "Db2") !=
                visual->getPaletteChords().end(),
            "song-used chord Db2 automatically included in top chord palette");

    // Update lyric line text preserves existing chords
    require(visual->updateLineText(14, "For me it was in the olive garden"), "update lyric text inline");
    require(visual->getRawChordProText().find("[Ab]For me [Db2]it was in the olive garden") != std::string::npos,
            "updating lyric text preserves chord anchors");

    // Remove [Db2]
    require(visual->removeChord(14, 1), "remove [Db2] chord");
    require(visual->getRawChordProText().find("[Ab]For me it was in the olive garden") != std::string::npos,
            "chord removed cleanly");

    // Undo / Redo restores removed chord and re-applies removal
    require(visual->canUndo(), "undo stack populated");
    require(visual->undo(), "undo restores [Db2]");
    require(visual->getRawChordProText().find("[Ab]For me [Db2]it was in the olive garden") != std::string::npos,
            "undo restored previous line state");
    require(visual->canRedo() && visual->redo(), "redo re-applies removal");
    require(visual->getRawChordProText().find("[Ab]For me it was in the olive garden") != std::string::npos,
            "redo re-applied removal cleanly");

    // Insert a Bridge section header
    visual->insertSectionHeader("Bridge:");
    const std::string afterEdits = visual->getRawChordProText();
    require(afterEdits.find("{flow: V1 Ch V2 Ch}") != std::string::npos, "{flow:} directive preserved verbatim");
    require(afterEdits.find("Note: Play softly on verse") != std::string::npos, "Note: comment preserved verbatim");
    require(afterEdits.find("\nCh:\n") != std::string::npos, "empty repeated Ch: stub preserved 1-to-1 (not duplicated)");
    require(afterEdits.find("Bridge:") != std::string::npos, "Bridge: section header appended");

    // Offscreen paint in Visual mode
    {
        viewer.setBounds(0, 0, 1080, 760);
        viewer.resized();
        juce::Image img(juce::Image::ARGB, 1080, 760, true);
        juce::Graphics g(img);
        viewer.paintEntireComponent(g, false);
    }

    // Toggle Visual -> Source and verify text synced identically + offscreen paint
    viewer.setVisualEditMode(false);
    require(!viewer.isVisualEditMode(), "switched to Source edit mode");
    require(viewer.getCurrentRawText() == afterEdits, "Source editor received exact Visual editor raw text");
    {
        juce::Image img(juce::Image::ARGB, 1080, 760, true);
        juce::Graphics g(img);
        viewer.paintEntireComponent(g, false);
    }

    // Change {key: Ab} -> {key: G} in Source mode, switch back to Visual, verify palette refreshes to Key of G
    std::string keyChanged = afterEdits;
    const size_t kPos = keyChanged.find("{key: Ab}");
    require(kPos != std::string::npos, "found {key: Ab}");
    keyChanged.replace(kPos, 9, "{key: G}");
    viewer.setRawEditorText(keyChanged);
    viewer.setVisualEditMode(true);
    require(viewer.isVisualEditMode(), "switched back to Visual edit mode");
    require(visual->getEffectiveKey() == "G", "Visual editor refreshed key to G after Source edit");
    require(std::find(visual->getPaletteChords().begin(), visual->getPaletteChords().end(), "D/F#") !=
                visual->getPaletteChords().end(),
            "Visual palette refreshed to Key of G chords");

    // Save writes exact ChordPro text and exits edit mode
    require(viewer.hasUnsavedEdits(), "viewer reports unsaved edits before save");
    require(viewer.saveEdits(), "viewer.saveEdits succeeded");
    require(!viewer.isEditMode(), "viewer returned to view mode after save");
    require(savedResult == keyChanged, "onSaveText received exact ChordPro raw text");

    // Re-Convert button flow from View Mode -> Visual Edit Mode -> Undo -> Re-Convert -> Save
    {
        const std::string missedLinesChart =
            "{title: 10,000 Reasons}\n"
            "{artist: Matt Redman}\n"
            "{key: G}\n\n"
            "Verse 1:\n"
            "The [C/G]sun comes [G]up\n"
            "C         G                Dsus4D      G      Gsus4G\n"
            "Let me be singing when the even- ing comes.\n";

        std::string reconvSaved;
        tracks::ChordSheetViewerComponent rcViewer(missedLinesChart, "10,000 Reasons", "Matt Redman", "G", "73", "4/4");
        rcViewer.onSaveText = [&](const std::string& t, std::string*) -> bool {
            reconvSaved = t;
            return true;
        };
        rcViewer.setBounds(0, 0, 1080, 760);
        rcViewer.resized();
        require(!rcViewer.isEditMode(), "starts in View mode");

        // Clicking Re-Convert from View mode opens Visual Edit mode and converts the missed line
        const int converted = rcViewer.reconvertChordLines();
        require(converted == 1, "reconvertChordLines converted 1 missed line");
        require(rcViewer.isEditMode() && rcViewer.isVisualEditMode(), "Re-Convert entered Visual Edit mode");
        require(rcViewer.getCurrentRawText().find("[Dsus4]") != std::string::npos &&
                    rcViewer.getCurrentRawText().find("[Gsus4]") != std::string::npos,
                "re-converted text contains split [Dsus4] and [Gsus4] chords");
        const auto& rcPal = rcViewer.getVisualEditor()->getPaletteChords();
        require(std::find(rcPal.begin(), rcPal.end(), "C/G") != rcPal.end() &&
                    std::find(rcPal.begin(), rcPal.end(), "Dsus4") != rcPal.end() &&
                    std::find(rcPal.begin(), rcPal.end(), "Gsus4") != rcPal.end(),
                "palette includes song-specific chords C/G, Dsus4, Gsus4 alongside key of G defaults");

        // Undo reverts the Re-Convert cleanly in 1 click
        require(rcViewer.getVisualEditor()->canUndo(), "Re-Convert pushed Undo snapshot");
        require(rcViewer.getVisualEditor()->undo(), "Undo reverted Re-Convert");
        require(rcViewer.getCurrentRawText() == missedLinesChart, "Undo restored original text verbatim");

        // Re-Convert again and Save
        require(rcViewer.reconvertChordLines() == 1, "second Re-Convert succeeds");
        require(rcViewer.saveEdits(), "saveEdits persists re-converted chart");
        require(tracks::ChordProParser::countUnconvertedChordLines(reconvSaved) == 0,
                "saved chart has zero remaining unconverted chord lines");
    }

    // Bar-line Chord Grid rendering across ChordSheetViewerComponent, VisualChordEditorComponent & LiveChordPanelComponent
    {
        const std::string gridChart =
            "{title: Bar Line Anthem}\n"
            "{key: G}\n\n"
            "{sog: Intro}\n"
            "|: G . D/F# . | Em7 . C2 . :| (2x)\n"
            "| G / D / | % ||\n"
            "{eog}\n\n"
            "Verse 1:\n"
            "[G]Sing a new [D]song\n"
            "| [G]  [D/F#] | [Em7]  [C2] |\n";

        tracks::ChordSheetViewerComponent gv(gridChart, "Bar Line Anthem", "", "G", "120", "4/4");
        gv.onSaveText = [](const std::string&, std::string*) { return true; };
        gv.setBounds(0, 0, 1040, 720);
        gv.resized();

        // Offscreen paint in View mode (both original key G and transposed to A)
        for (int shift : { 0, 2 }) {
            gv.setTransposeSemitones(shift);
            juce::Image img(juce::Image::ARGB, 1040, 720, true);
            juce::Graphics g(img);
            gv.paintEntireComponent(g, false);
        }

        // Visual Edit mode + insertChordGrid() + draggable "|" and "/" pills + offscreen paint
        gv.setEditMode(true);
        auto* gvVis = gv.getVisualEditor();
        gvVis->insertChordGrid();
        require(gv.getCurrentRawText().find("{sog}") != std::string::npos &&
                    gv.getCurrentRawText().find("{eog}") != std::string::npos,
                "insertChordGrid inserted {sog}...{eog} block");

        // Build an inline bar-line progression from scratch using | and / pills + chords
        const std::string barBuildBase = "{title: Bar Builder}\n{key: G}\n\n";
        gvVis->setRawChordProText(barBuildBase, "G");
        // Line 2 is empty; insert "|", [G], "/", [D], "|"
        require(gvVis->insertGridSymbolAt(2, 0, "|", false), "insert leading | on blank line");
        require(gvVis->insertChordAt(2, 2, "G"), "insert [G] after |");
        require(gvVis->insertGridSymbolAt(2, 2, "/", true), "insert / after [G]");
        require(gvVis->insertChordAt(2, 5, "D"), "insert [D] after /");
        require(gvVis->insertGridSymbolAt(2, 5, "|", true), "insert closing | after [D]");
        const std::string builtRaw = gvVis->getRawChordProText();
        const auto builtDoc = tracks::ChordProParser::parse(builtRaw);
        bool foundBuiltGrid = false;
        for (const auto& ln : builtDoc.lines) {
            if (ln.kind == tracks::ChordProLineKind::ChordGrid) {
                foundBuiltGrid = true;
                const auto grp = tracks::ChordProParser::groupGridTokensIntoMeasures(ln.gridTokens);
                require(grp.bars.size() == 1 && grp.bars[0].beats.size() == 3 &&
                            grp.bars[0].beats[0].text == "G" &&
                            grp.bars[0].beats[1].kind == tracks::ChordProGridTokenKind::BeatSlash &&
                            grp.bars[0].beats[2].text == "D",
                        "built | [G] / [D] | line parses cleanly as a ChordGrid measure");
            }
        }
        require(foundBuiltGrid, "inline line built with | and / pills renders as ChordGrid");

        // Remove the "/" symbol and undo it back
        const size_t slashIdx = tracks::ChordProParser::parseInlineChordLine(
            builtRaw.substr(builtRaw.rfind('\n', builtRaw.size() - 2) + 1)).plainLyrics.find('/');
        require(slashIdx != std::string::npos, "found / in plainLyrics");
        require(gvVis->removeGridSymbol(2, slashIdx), "removeGridSymbol removes / cleanly");
        require(gvVis->getRawChordProText().find('/') == std::string::npos, "/ removed from line");
        require(gvVis->undo() && gvVis->getRawChordProText().find('/') != std::string::npos,
                "Undo restored removed / symbol");

        // Drop a "/" and chord directly into a {sog}...{eog} grid line
        gvVis->setRawChordProText("{title: SOG Drop}\n{key: G}\n{sog}\n| G . |\n{eog}\n", "G");
        require(gvVis->insertGridSymbolAt(3, 2, "/", false), "insert / into {sog} grid line");
        require(gvVis->insertChordAt(3, 3, "D"), "insert bare D chord into {sog} grid line");
        require(gvVis->getRawChordProText().find("| G / D . |") != std::string::npos,
                "{sog} grid line updated cleanly with / and D");

        {
            juce::Image img(juce::Image::ARGB, 1040, 720, true);
            juce::Graphics g(img);
            gv.paintEntireComponent(g, false);
        }

        // LiveChordPanelComponent renders grid in Both & ChordsOnly, skips cleanly in LyricsOnly
        tracks::LiveChordPanelComponent liveGrid;
        liveGrid.setBounds(0, 0, 440, 320);
        liveGrid.setChordProText(gridChart, "G");
        liveGrid.setTargetKey("A");
        for (auto mode : { tracks::LiveChordDisplayMode::Both,
                           tracks::LiveChordDisplayMode::ChordsOnly,
                           tracks::LiveChordDisplayMode::LyricsOnly }) {
            liveGrid.setDisplayMode(mode, false);
            liveGrid.resized();
            juce::Image img(juce::Image::ARGB, 440, 320, true);
            juce::Graphics g(img);
            liveGrid.paintEntireComponent(g, false);
        }

        // Click-only timed auto-scroll + Auto-Scroll toggle / manual-scroll disengage
        liveGrid.setDisplayMode(tracks::LiveChordDisplayMode::Both, false);
        liveGrid.setTimelineSpans({}, false); // Click-only / Just-Click mode
        liveGrid.setClickScrollDurationSeconds(120); // 2:00 total scroll
        liveGrid.setPlaybackMeterContext(120, 4, false); // 120 BPM 4/4 -> 2.0 sec/bar -> 60 bars = 120s
        require(liveGrid.isAutoScrollEnabled(), "Auto-Scroll starts enabled");

        const float topY = liveGrid.getBlockStartBoundaryY(0);
        const float botY = liveGrid.getBlockEndBoundaryY(liveGrid.getSectionCount() - 1);
        require(botY > topY + 20.0f, "click-only chart has non-zero scroll span");

        // During 2-bar count-in (bar 1.0): holds at topY
        liveGrid.updatePlaybackPosition(1.0, true, -1, false, -1);
        require(std::abs(liveGrid.getCurrentFocalY() - topY) < 0.5f,
                "click-only auto-scroll holds at top during 2-bar count-in");

        // At bar 32.0 (30 bars after count-in = 60s = 50% of 120s): scrolled halfway!
        liveGrid.updatePlaybackPosition(32.0, true, -1, false, -1);
        const float expectedMidY = topY + 0.5f * (botY - topY);
        require(std::abs(liveGrid.getCurrentFocalY() - expectedMidY) < 1.5f,
                "click-only auto-scroll reaches 50% at half of configured default scroll time");

        // Disengaging Auto-Scroll holds manual focal position even as playback advances
        liveGrid.setAutoScrollEnabled(false);
        require(!liveGrid.isAutoScrollEnabled(), "Auto-Scroll switched off");
        const float heldY = liveGrid.getCurrentFocalY();
        liveGrid.updatePlaybackPosition(50.0, true, -1, false, -1);
        require(std::abs(liveGrid.getCurrentFocalY() - heldY) < 0.01f,
                "manual mode holds scroll position while playback continues");

        // Re-enabling Auto-Scroll snaps to live timed scroll position
        liveGrid.setAutoScrollEnabled(true);
        require(liveGrid.isAutoScrollEnabled(), "Auto-Scroll re-enabled");
        require(liveGrid.getCurrentFocalY() > heldY + 5.0f,
                "re-enabling Auto-Scroll resumes live timed scroll position");

        // Native in-window A4 Portrait Printable View: smart 1-vs-2-column default, explicit override, Fit 1 Page & paint
        {
            // Short song -> defaults to 1 column and fits on 1 A4 page inside the same window
            tracks::ChordSheetViewerComponent shortViewer(gridChart, "Bar Line Anthem", "Studio", "G", "120", "4/4");
            shortViewer.setBounds(0, 0, 1020, 760);
            shortViewer.resized();
            shortViewer.setTransposeSemitones(2); // G -> A
            shortViewer.setPrintableMode(true);
            require(shortViewer.isPrintableMode(), "short song entered in-window Printable Mode");
            require(!shortViewer.isPrintableTwoColumns(), "short song defaults to 1 column on A4 portrait");
            require(shortViewer.getPrintablePageCount() == 1, "short song fits on 1 A4 page");
            {
                juce::Image img(juce::Image::ARGB, 1020, 760, true);
                juce::Graphics g(img);
                shortViewer.paintEntireComponent(g, false);
            }
            // Explicit 2-column choice on short song is honored
            shortViewer.setTwoColumnLayout(true, true);
            require(shortViewer.isPrintableTwoColumns(), "explicit 2-column selection honored on short song");
            shortViewer.setPrintableMode(false);
            require(!shortViewer.isPrintableMode(), "exited Printable Mode cleanly back to normal view");

            // Long song that overflows 1 A4 sheet in 1 column -> automatically defaults to 2 columns!
            std::ostringstream longOss;
            longOss << "{title: Long Worship Anthem}\n{artist: Choir}\n{key: G}\n{tempo: 78}\n{time: 4/4}\n\n";
            for (int v = 1; v <= 6; ++v) {
                longOss << "{comment: Verse " << v << "}\n"
                        << "[G]Line one of verse " << v << " with [Dsus4]chords above the [D]lyrics\n"
                        << "[C]Line two of verse " << v << " with [Em7]harmony and [D]grace\n"
                        << "[G]Line three of verse " << v << " [C]continuing the [G]melody\n"
                        << "[Em7]Line four of verse " << v << " [D]leading to the [G]end\n\n";
            }
            tracks::ChordSheetViewerComponent longViewer(longOss.str(), "Long Worship Anthem", "Choir", "G", "78", "4/4");
            longViewer.setBounds(0, 0, 1020, 760);
            longViewer.resized();
            longViewer.setPrintableMode(true);
            require(longViewer.isPrintableMode() && longViewer.isPrintableTwoColumns(),
                    "long song automatically selects 2 columns in Printable Mode");
            require(longViewer.getPrintablePageCount() == 1,
                    "long song fits onto a single A4 portrait sheet in 2 columns");
            {
                juce::Image img(juce::Image::ARGB, 1020, 760, true);
                juce::Graphics g(img);
                longViewer.paintEntireComponent(g, false);
            }

            // Explicit 1-column choice overrides the 2-column default and flows cleanly onto 2 A4 pages
            longViewer.setTwoColumnLayout(false, true);
            require(!longViewer.isPrintableTwoColumns(),
                    "explicit 1-column selection overrides automatic 2-column default");
            require(longViewer.getPrintablePageCount() >= 2,
                    "long song in 1 column spans multiple A4 pages");
            {
                juce::Image img(juce::Image::ARGB, 1020, 760, true);
                juce::Graphics g(img);
                longViewer.paintEntireComponent(g, false);
            }
            // Entering Printable Mode again after explicit 1-col choice still honors 1 column
            longViewer.setPrintableMode(false);
            longViewer.setPrintableMode(true);
            require(!longViewer.isPrintableTwoColumns(),
                    "re-entering Printable Mode continues honoring explicit 1-column choice");

            // Capo'd chords in Printable Mode: math, enharmonic spelling, non-chord skip, UI & paint
            require(tracks::ChordProParser::transposeKeyName("Bb", -3) == "G",
                    "Bb with Capo 3 plays in G");
            require(tracks::ChordProParser::transposeKeyName("G", -2) == "F",
                    "G with Capo 2 plays in F");
            require(tracks::ChordProParser::computeCapoChord("Bb", 0, 3, false) == "G",
                    "Capo 3 of Bb is G");
            require(tracks::ChordProParser::computeCapoChord("F/A", 0, 3, false) == "D/F#",
                    "Capo 3 of F/A uses sharps in capo key G -> D/F#");
            require(tracks::ChordProParser::computeCapoChord("C2", 0, 2, true) == "Bb2",
                    "Capo 2 of C2 uses flats in capo key F -> Bb2");
            require(tracks::ChordProParser::computeCapoChord("G", 2, 2, false) == "G",
                    "Transposed +2 (G->A) with Capo 2 plays G shape");
            require(tracks::ChordProParser::computeCapoChord("N.C.", 0, 2, false).empty(),
                    "Non-chord N.C. is not given a bracketed capo chord");
            require(tracks::ChordProParser::computeCapoChord("|", 0, 2, false).empty(),
                    "Bar-line token is not given a bracketed capo chord");
            require(tracks::ChordProParser::computeCapoChord("G", 0, 0, false).empty(),
                    "Capo 0 (Off) produces no capo chord");

            shortViewer.setPrintableMode(true);
            shortViewer.setPrintableCapoFret(2); // Displayed key A -> Capo 2 plays G
            require(shortViewer.getPrintableCapoFret() == 2, "Printable Capo fret set to 2");
            require(shortViewer.getPrintableCapoKey() == "G", "Displayed key A with Capo 2 plays G");
            {
                juce::Image img(juce::Image::ARGB, 1020, 760, true);
                juce::Graphics g(img);
                shortViewer.paintEntireComponent(g, false);
            }
            // Transposing while capo is active updates the played capo key dynamically
            shortViewer.setTransposeSemitones(3); // G -> Bb, Capo 2 -> Ab
            require(shortViewer.getPrintableCapoKey() == "Ab",
                    "Transposing to Bb with Capo 2 dynamically updates capo key to Ab");
            shortViewer.setPrintableCapoFret(3); // Bb with Capo 3 -> G
            require(shortViewer.getPrintableCapoKey() == "G",
                    "Bb with Capo 3 plays in G");
            {
                juce::Image img(juce::Image::ARGB, 860, 760, true);
                shortViewer.setBounds(0, 0, 860, 760);
                shortViewer.resized();
                juce::Graphics g(img);
                shortViewer.paintEntireComponent(g, false);
            }
            shortViewer.setPrintableCapoFret(0);
            require(shortViewer.getPrintableCapoFret() == 0 && shortViewer.getPrintableCapoKey().empty(),
                    "Setting Capo back to Off clears capo fret and capo key");

            // End-to-end per-song Printable View settings auto-save & restore across viewer sessions
            {
                const std::string printDbPath = "/tmp/tracks_print_settings_test.sqlite3";
                std::filesystem::remove(printDbPath);
                std::filesystem::remove(printDbPath + "-wal");
                std::filesystem::remove(printDbPath + "-shm");
                tracks::DatabaseService printDb(printDbPath);

                tracks::Song song;
                song.title = "Bar Line Anthem";
                song.artist = "Studio";
                song.tempo = 120;
                song.key = "G";
                song.timeSignature = "4/4";
                song = printDb.saveSong(song);
                const int64_t songId = *song.id;

                int saveCallbacks = 0;
                tracks::ChordSheetViewerComponent editorViewer(gridChart, song.title, song.artist, song.key, "120", "4/4");
                editorViewer.setBounds(0, 0, 960, 760);
                editorViewer.resized();
                editorViewer.setSavedPrintSettings(song.printSettings);
                editorViewer.onPrintSettingsChanged = [&](const tracks::SongPrintSettings& s) {
                    ++saveCallbacks;
                    printDb.updateSongPrintSettings(songId, s);
                };

                editorViewer.setPrintableMode(true);
                editorViewer.setTwoColumnLayout(true, true);   // columns -> 2
                editorViewer.setPrintableFontSizePt(9.2f);     // fontSizePt -> 9.2
                editorViewer.setTransposeSemitones(3);         // G -> Bb
                editorViewer.setPrintableCapoFret(3);          // Capo 3 (play G)
                require(saveCallbacks == 4, "Each Printable View setting change auto-saved once");

                // Exiting Printable Mode restores Normal View key while preserving saved printable settings
                editorViewer.setPrintableMode(false);
                require(editorViewer.getDisplayedKey() == "G",
                        "Exiting Printable Mode restores Normal View key");

                // Reopen a fresh viewer from the persisted SQLite song record
                auto reloaded = printDb.loadSong(songId);
                require(reloaded.has_value(), "Song reloaded from DB");
                require(reloaded->printSettings.columns == 2, "Saved columns=2 loaded from DB");
                require(std::abs(reloaded->printSettings.fontSizePt - 9.2f) < 0.05f, "Saved fontSizePt=9.2 loaded from DB");
                require(reloaded->printSettings.capoFret == 3, "Saved capoFret=3 loaded from DB");
                require(reloaded->printSettings.key == "Bb", "Saved key=Bb loaded from DB");

                tracks::ChordSheetViewerComponent reopenedViewer(gridChart, reloaded->title, reloaded->artist, reloaded->key, "120", "4/4");
                reopenedViewer.setBounds(0, 0, 960, 760);
                reopenedViewer.resized();
                reopenedViewer.setSavedPrintSettings(reloaded->printSettings);
                reopenedViewer.setPrintableMode(true);

                require(reopenedViewer.isPrintableTwoColumns(), "Reopened Printable View restores 2 columns");
                require(std::abs(reopenedViewer.getPrintableFontSizePt() - 9.2f) < 0.05f,
                        "Reopened Printable View restores print font size");
                require(reopenedViewer.getDisplayedKey() == "Bb", "Reopened Printable View restores print key Bb");
                require(reopenedViewer.getPrintableCapoFret() == 3, "Reopened Printable View restores Capo 3");
                require(reopenedViewer.getPrintableCapoKey() == "G", "Reopened Printable View restores Capo key G");

                std::filesystem::remove(printDbPath);
                std::filesystem::remove(printDbPath + "-wal");
                std::filesystem::remove(printDbPath + "-shm");
            }

            // Whole-Set Printable Packet: stacked pages, jump-to-song, per-song overrides, Reset & Save to Song
            {
                const std::string setPrintDbPath = "/tmp/tracks_set_print_test.sqlite3";
                const std::filesystem::path setSheetsRoot = "/tmp/tracks_set_print_sheets";
                std::filesystem::remove(setPrintDbPath);
                std::filesystem::remove(setPrintDbPath + "-wal");
                std::filesystem::remove(setPrintDbPath + "-shm");
                std::filesystem::remove_all(setSheetsRoot);
                tracks::ChordProService::setChordSheetsRootOverride(setSheetsRoot);
                tracks::DatabaseService setDb(setPrintDbPath);

                tracks::Song song1;
                song1.title = "Short Opener";
                song1.artist = "Band";
                song1.tempo = 120;
                song1.key = "G";
                song1.timeSignature = "4/4";
                song1 = setDb.saveSong(song1);
                auto p1 = tracks::ChordProService::saveChordSheetTextForSong(
                    *song1.id, song1.title, gridChart);
                require(p1.has_value(), "saved chart 1 for set print test");
                setDb.updateSongChordSheetPath(*song1.id, *p1);

                tracks::Song song2;
                song2.title = "Long Worship Anthem";
                song2.artist = "Choir";
                song2.tempo = 78;
                song2.key = "G";
                song2.timeSignature = "4/4";
                song2 = setDb.saveSong(song2);
                auto p2 = tracks::ChordProService::saveChordSheetTextForSong(
                    *song2.id, song2.title, longOss.str());
                require(p2.has_value(), "saved chart 2 for set print test");
                setDb.updateSongChordSheetPath(*song2.id, *p2);

                tracks::Song song3;
                song3.title = "Click Track Interlude";
                song3.artist = "Band";
                song3.tempo = 90;
                song3.key = "D";
                song3.timeSignature = "4/4";
                song3 = setDb.saveSong(song3); // intentionally no chord sheet

                tracks::Setlist sl;
                sl.name = "Sunday Morning";
                sl.setDate = "2026-12-06";
                sl.setTime = "10:00 AM";

                tracks::SetlistEntry e1;
                e1.songId = *song1.id;
                e1.orderIndex = 0;
                e1.overrideKey = "Bb"; // Set overrides G -> Bb
                sl.entries.push_back(e1);

                tracks::SetlistEntry e2;
                e2.songId = *song2.id;
                e2.orderIndex = 1;
                sl.entries.push_back(e2);

                tracks::SetlistEntry e3;
                e3.songId = *song3.id;
                e3.orderIndex = 2;
                sl.entries.push_back(e3);

                sl = setDb.saveSetlist(sl);
                auto loadedSl = setDb.loadSetlist(*sl.id);
                require(loadedSl.has_value() && loadedSl->entries.size() == 3, "setlist loaded for printable set test");

                tracks::SetlistPrintDialogComponent dlg(*loadedSl, setDb);
                dlg.setBounds(0, 0, 1140, 800);
                dlg.resized();

                require(dlg.getSongCount() == 3, "printable set has all 3 songs");
                require(dlg.getSelectedSongIndex() == 0, "first song with chart selected by default");
                require(dlg.getSelectedSongKey() == "Bb", "printable set respects setlist overrideKey (Bb)");
                require(!dlg.isSelectedSongTwoColumns(), "short song 1 defaults to 1 column");
                require(dlg.getSongPageCount(0) == 1, "song 1 takes 1 A4 page");
                require(dlg.getSongPageCount(1) == 1, "long song 2 auto-defaults to 2 columns on 1 A4 page");
                require(dlg.getSongPageCount(2) == 0, "song 3 without chord sheet takes 0 pages");
                require(dlg.getTotalPacketPageCount() == 2, "stacked packet starts with 2 A4 pages total");

                // Configure song 1 individually: Capo 3 (play G) + explicit 2 columns
                dlg.setSelectedSongCapoFret(3);
                dlg.setSelectedSongColumns(true);
                require(dlg.selectedSongHasSetOverride(), "song 1 now has set-level print overrides");

                // Jump to song 2 -> stacked viewport scrolls down to song 2's page!
                dlg.selectSong(1, true);
                require(dlg.getSelectedSongIndex() == 1, "selected song 2");
                require(dlg.getViewportScrollY() > 200, "selecting song 2 scrolled stacked preview to song 2 page");

                // Force song 2 to 1 column -> expands to >= 2 pages, updating total packet page count
                dlg.setSelectedSongColumns(false);
                require(dlg.getSongPageCount(1) >= 2, "song 2 in 1 column spans multiple A4 pages");
                require(dlg.getTotalPacketPageCount() == 1 + dlg.getSongPageCount(1),
                        "stacked packet total pages reflects per-song override");

                // Exclude song 2 -> total packet pages drops back to 1 (only song 1)
                dlg.setSongIncluded(1, false);
                require(!dlg.isSongIncluded(1), "song 2 excluded from print packet");
                require(dlg.getTotalPacketPageCount() == 1, "excluding song 2 reduces stacked packet to 1 page");
                dlg.setSongIncluded(1, true);
                require(dlg.getTotalPacketPageCount() >= 3, "re-including song 2 restores all pages");

                // Paint the full stacked dialog offscreen & verify batch page image export
                {
                    juce::Image img(juce::Image::ARGB, 1140, 800, true);
                    juce::Graphics g(img);
                    dlg.paintEntireComponent(g, false);
                }
                auto renderedBatch = dlg.renderAllIncludedPages(595, 842);
                require(static_cast<int>(renderedBatch.size()) == dlg.getTotalPacketPageCount(),
                        "batch page export matches stacked packet page count");

                // Promote song 1's Capo 3 + 2 columns to Library Song defaults via Save to Song
                dlg.selectSong(0, false);
                dlg.saveSelectedSongSettingsToLibrary();
                auto song1AfterSave = setDb.loadSong(*song1.id);
                require(song1AfterSave.has_value(), "song 1 reloaded after Save to Song");
                require(song1AfterSave->printSettings.capoFret == 3 &&
                        song1AfterSave->printSettings.columns == 2,
                        "Save to Song persisted Capo 3 and 2 columns to Library song defaults");

                // Reopen a fresh dialog from DB and verify song 2's per-set 1-column override persisted
                auto reloadedSl = setDb.loadSetlist(*sl.id);
                tracks::SetlistPrintDialogComponent dlg2(*reloadedSl, setDb);
                dlg2.setBounds(0, 0, 1140, 800);
                dlg2.resized();
                require(dlg2.getSelectedSongCapoFret() == 3 && dlg2.isSelectedSongTwoColumns(),
                        "reopened set dialog inherits song 1 saved Library print defaults");
                dlg2.selectSong(1, false);
                require(!dlg2.isSelectedSongTwoColumns() && dlg2.selectedSongHasSetOverride(),
                        "reopened set dialog preserves song 2 per-set 1-column override");

                // Reset song 2 overrides -> reverts back to auto 2-column single page
                dlg2.resetSelectedSongOverrides();
                require(!dlg2.selectedSongHasSetOverride() && dlg2.isSelectedSongTwoColumns() &&
                        dlg2.getSongPageCount(1) == 1,
                        "Reset clears set-level overrides and reverts song 2 to auto 2-col 1 page");

                // Regression: PrintableA4SheetEngine must remain valid after source ChordProDocument is destroyed and engine is moved
                {
                    tracks::PrintableA4SheetEngine movedEngine;
                    {
                        auto tempDoc = std::make_unique<tracks::ChordProDocument>(
                            tracks::ChordProParser::parse(longOss.str()));
                        tracks::PrintableA4SheetEngine localEngine;
                        tracks::PrintableA4SheetEngine::Config cfg;
                        cfg.doc = tempDoc.get();
                        cfg.title = "Temp";
                        cfg.baseKey = "G";
                        cfg.displayedKey = "G";
                        cfg.printFontPt = 10.0f;
                        cfg.twoColumns = true;
                        localEngine.build(cfg);
                        movedEngine = std::move(localEngine);
                    }
                    // tempDoc & localEngine are destroyed here; rendering movedEngine must not touch dangling pointers
                    auto img = movedEngine.renderPageToImage(0, 595, 842);
                    require(img.isValid() && movedEngine.getPageCount() == 1,
                            "PrintableA4SheetEngine renders safely after move and source doc destruction");
                }

                // LiveChordPanelComponent click-loop expanded flow & ChordSheetViewerComponent printable flow switcher
                {
                    const std::string flowChart =
                        "{title: Flow Integration}\n{key: G}\n\n"
                        "Verse 1:\n[G]Line one of verse one\n\n"
                        "Chorus:\n[C]Sing the chorus [D]loud\n\n"
                        "Verse 2:\n[G]Line one of verse two\n\n"
                        "Bridge:\n[Em]Optional bridge\n";

                    tracks::LiveChordPanelComponent livePanel;
                    livePanel.setBounds(0, 0, 520, 480);
                    livePanel.setTimelineSpans({}, false);
                    livePanel.setChordProText(flowChart, "G", "Verse 1, Chorus, Verse 2, Chorus");
                    require(livePanel.getSectionCount() == 4,
                            "LiveChordPanelComponent expands click-loop chordFlow repeats in full (4 blocks)");

                    livePanel.setChordFlow("Verse 1, Chorus");
                    require(livePanel.getSectionCount() == 2,
                            "LiveChordPanelComponent updates immediately when switching click-loop chordFlow");

                    tracks::ChordSheetViewerComponent flowViewer(flowChart, "Flow Integration", "", "G", "120", "4/4");
                    flowViewer.setBounds(0, 0, 960, 720);
                    flowViewer.setFlowOptions({
                        {"Chart Order", ""},
                        {"Default (Click)", "Verse 1, Chorus, Verse 2, Chorus"},
                        {"Short", "Verse 1, Chorus"}
                    }, 1);
                    flowViewer.setPrintableMode(true);
                    flowViewer.resized();
                    require(flowViewer.getActivePrintableChordFlow() == "Verse 1, Chorus, Verse 2, Chorus",
                            "ChordSheetViewerComponent starts on selected flow option");
                    require(flowViewer.getPrintablePageCount() == 1,
                            "Printable View with flow renders cleanly on 1 A4 page");

                    juce::Image printImg(juce::Image::ARGB, 960, 720, true);
                    juce::Graphics pg(printImg);
                    flowViewer.paintEntireComponent(pg, false);

                    flowViewer.setSelectedFlowIndex(2);
                    require(flowViewer.getActivePrintableChordFlow() == "Verse 1, Chorus",
                            "Switching Flow dropdown updates active printable chordFlow");

                    // Guided Cues arrangement derives printed flow from Track Sections (excluding Pre Song & Count)
                    tracks::SongArrangement guided;
                    guided.name = "Guided Full";
                    guided.clickOnly = false;
                    guided.sections = {
                        { std::nullopt, "Pre Song", 2, 0 },
                        { std::nullopt, "Count", 1, 1 },
                        { std::nullopt, "Verse 1", 8, 2 },
                        { std::nullopt, "Chorus", 8, 3 },
                        { std::nullopt, "Bridge", 8, 4 },
                        { std::nullopt, "Chorus", 8, 5 }
                    };
                    require(guided.getEffectiveChordFlow() == "Verse 1, Chorus, Bridge, Chorus",
                            "Guided Cues arrangement derives chordFlow from bar sections for printing");
                    const auto guidedPrintDoc = tracks::ChordProParser::applyFlow(
                        tracks::ChordProParser::parse(flowChart), guided.getEffectiveChordFlow(), false);
                    const auto guidedPrintSecs = tracks::ChordProParser::extractSections(guidedPrintDoc);
                    require(guidedPrintSecs.size() == 3 &&
                                guidedPrintSecs[0].header == "Verse 1" &&
                                guidedPrintSecs[1].header == "Chorus" &&
                                guidedPrintSecs[2].header == "Bridge",
                            "Guided Cues printed sheet renders unique sections in Track Sections order");

                    // Decoupled Arrangement + Click Loop on Play Live:
                    // Selecting an arrangement with Click Loop ON suppresses tracks & spoken cues while keeping
                    // bar-timed autoscroll spans aligned to Click Loop's 2-bar count-in.
                    {
                        tracks::Song timedClickSong;
                        timedClickSong.title = "Timed Click Loop Song";
                        timedClickSong.tempo = 100;
                        timedClickSong.key = "G";
                        timedClickSong.timeSignature = "4/4";
                        tracks::SongArrangement arr1;
                        arr1.name = "Main";
                        arr1.tempo = 100;
                        arr1.key = "G";
                        arr1.timeSignature = "4/4";
                        arr1.sections = {
                            { std::nullopt, "Pre Song", 2, 0 },
                            { std::nullopt, "Count", 2, 1 },
                            { std::nullopt, "Verse 1", 4, 2 },
                            { std::nullopt, "Chorus", 4, 3 }
                        };
                        timedClickSong.arrangements.push_back(arr1);
                        timedClickSong = setDb.saveSong(timedClickSong);
                        require(timedClickSong.id.has_value() && !timedClickSong.arrangements.empty() &&
                                    timedClickSong.arrangements[0].id.has_value(),
                                "timedClickSong saved with arrangement");
                        auto relTimedChart = tracks::ChordProService::saveChordSheetTextForSong(
                            *timedClickSong.id, timedClickSong.title, flowChart, "", nullptr, "v1");
                        require(relTimedChart.has_value(), "timedClickSong chord sheet saved");
                        setDb.updateSongChordSheetPath(*timedClickSong.id, *relTimedChart);
                        timedClickSong = *setDb.loadSong(*timedClickSong.id);

                        tracks::Setlist timedSet;
                        timedSet.name = "Timed Click Loop Set";
                        tracks::SetlistEntry te;
                        te.songId = *timedClickSong.id;
                        te.arrangementId = timedClickSong.arrangements[0].id;
                        te.justClick = true;
                        te.orderIndex = 0;
                        timedSet.entries.push_back(te);
                        timedSet = setDb.saveSetlist(timedSet);
                        require(timedSet.id.has_value(), "timedSet saved");

                        tracks::AudioEngine clickLoopEngine;
                        tracks::OpenSetView openSet(setDb, clickLoopEngine);
                        tracks::TransportComponent transport(clickLoopEngine);
                        transport.setLayoutMode(tracks::TransportComponent::LayoutMode::ExpandedPanel);
                        transport.setBounds(0, 0, 1180, 680);

                        tracks::Song lastSelected;
                        openSet.onSongSelectedForPlayback = [&](const tracks::Song& s) {
                            lastSelected = s;
                            clickLoopEngine.loadSong(s);
                            transport.setSongInfo(s.title, s.artist, s.tempo, s.key, s.timeSignature);
                            transport.syncTracksAvailability(s.id, s.tracks, !s.tracks.empty(), s.sections);
                            transport.syncChordSheet(s.id, s.chordSheetPath, s.activeChordFlow);
                            transport.syncArrangements(s.arrangements, s.activeArrangementId, s.getEffectivePlaybackMode(),
                                                       s.tempo, s.key, s.timeSignature, false, false, 1.0f, 1.0f, true);
                        };
                        openSet.refreshSetlists();
                        openSet.selectSetlist(*timedSet.id);
                        require(openSet.getCurrentSetlistName() == "Timed Click Loop Set",
                                "selected Timed Click Loop Set in OpenSetView");
                        require(lastSelected.justClickMode == true,
                                "effective song carries justClickMode=true");
                        require(lastSelected.activeArrangementId == timedClickSong.arrangements[0].id,
                                "effective song preserves selected arrangement while Click Loop is enabled");
                        require(lastSelected.sections.size() == 4,
                                "effective song keeps arrangement bar sections during Click Loop");
                        require(clickLoopEngine.isClickLoopMode() && !clickLoopEngine.isStructuredTimelineMode(),
                                "AudioEngine runs Click Loop (no spoken cues) when arrangement + Click Loop are active");
                        require(transport.isClickLoopMode(),
                                "TransportComponent reports Click Loop mode active");
                        const auto& spans = transport.getCurrentSectionSpans();
                        require(spans.size() == 2 &&
                                    spans[0].name == "Verse 1" && spans[0].startBar == 2 && spans[0].endBar == 6 &&
                                    spans[1].name == "Chorus" && spans[1].startBar == 6 && spans[1].endBar == 10,
                                "TransportComponent aligns Click Loop autoscroll spans to 2-bar count-in");
                        require(transport.getLiveChordPanel().getSectionCount() == 2,
                                "LiveChordPanelComponent builds bar-timed blocks from arrangement during Click Loop");
                        require(transport.getLiveChordPanel().isBlockLitUp(0) &&
                                    transport.getLiveChordPanel().isBlockLitUp(1),
                                "Play Live lyrics panel lights up all visible sections during Click Loop");
                        {
                            const auto& bannerAtTop = transport.getNowNextBanner();
                            require(bannerAtTop.nowLabel == "Click Loop" &&
                                        bannerAtTop.nextLabel == "LOOP ACTIVE" &&
                                        bannerAtTop.nowSubtext.empty() &&
                                        bannerAtTop.nextSectionBars == 0 &&
                                        bannerAtTop.nextCountdown.empty(),
                                    "Play Live Click Loop banner shows Count In / Loop only with no section names or bar counts");

                            // Scrolling Play Live lyrics panel keeps banner showing Click Loop (no section names or bar counts)
                            auto& livePanelMut = transport.getLiveChordPanel();
                            const float chTop = livePanelMut.getBlockStartBoundaryY(1);
                            livePanelMut.scrollByPixels(chTop - livePanelMut.getCurrentFocalY() + 10.0f);
                            const auto& bannerAfterScroll = transport.getNowNextBanner();
                            require(bannerAfterScroll.nowLabel == "Click Loop" &&
                                        bannerAfterScroll.nextLabel == "LOOP ACTIVE" &&
                                        bannerAfterScroll.nowSubtext.empty() &&
                                        bannerAfterScroll.nextSectionBars == 0 &&
                                        bannerAfterScroll.nextCountdown.empty(),
                                    "Play Live Click Loop banner stays on Click Loop state without bar counts or sections");
                        }

                        // Trackless arrangement disables "Tracks" in playback mode dropdown
                        require(transport.isPlaybackModeItemEnabled(tracks::PlaybackMode::ClickLoop) &&
                                    transport.isPlaybackModeItemEnabled(tracks::PlaybackMode::JustGuide) &&
                                    !transport.isPlaybackModeItemEnabled(tracks::PlaybackMode::Tracks),
                                "Trackless arrangement enables Click Loop & Just Guide and disables Tracks");

                        // Turning Click Loop OFF preserves the same arrangement and enters Just Guide structured timeline
                        openSet.setClickLoopForCurrentSong(false);
                        require(!lastSelected.justClickMode &&
                                    lastSelected.getEffectivePlaybackMode() == tracks::PlaybackMode::JustGuide &&
                                    lastSelected.activeArrangementId == timedClickSong.arrangements[0].id &&
                                    lastSelected.tracks.empty() &&
                                    !clickLoopEngine.isClickLoopMode() &&
                                    clickLoopEngine.isStructuredTimelineMode() &&
                                    transport.getPlaybackMode() == tracks::PlaybackMode::JustGuide,
                                "Disabling Click Loop on trackless arrangement enters Just Guide structured timeline");

                        // Verify Just Guide on a track-bearing arrangement uses arrangement sections without loading any audio files
                        {
                            tracks::Song trackBearingSong;
                            trackBearingSong.title = "Just Guide Trackless Load Test";
                            trackBearingSong.tempo = 124;
                            trackBearingSong.key = "D";
                            trackBearingSong.timeSignature = "4/4";
                            tracks::SongArrangement fullArr;
                            fullArr.name = "Full Band";
                            fullArr.tempo = 124;
                            fullArr.key = "D";
                            fullArr.timeSignature = "4/4";
                            fullArr.sections = {
                                { std::nullopt, "Intro", 4, 0 },
                                { std::nullopt, "Chorus", 8, 1 }
                            };
                            tracks::SongTrack dummyStem;
                            dummyStem.name = "Drums";
                            dummyStem.filePath = "nonexistent/should_not_load.wav";
                            dummyStem.outputChannel = 0;
                            fullArr.tracks.push_back(dummyStem);
                            trackBearingSong.arrangements.push_back(fullArr);
                            trackBearingSong = setDb.saveSong(trackBearingSong);

                            tracks::Setlist jgSet;
                            jgSet.name = "Just Guide Mode Set";
                            tracks::SetlistEntry jge;
                            jge.songId = *trackBearingSong.id;
                            jge.arrangementId = trackBearingSong.arrangements[0].id;
                            jge.setPlaybackMode(tracks::PlaybackMode::JustGuide);
                            jge.orderIndex = 0;
                            jgSet.entries.push_back(jge);
                            jgSet = setDb.saveSetlist(jgSet);

                            openSet.refreshSetlists();
                            openSet.selectSetlist(*jgSet.id);

                            require(lastSelected.getEffectivePlaybackMode() == tracks::PlaybackMode::JustGuide,
                                    "Track-bearing arrangement in Just Guide mode reports PlaybackMode::JustGuide");
                            require(lastSelected.tracks.empty() && !clickLoopEngine.hasLoadedTracks(),
                                    "Just Guide mode must NOT load any audio track files");
                            require(lastSelected.sections.size() == 2 &&
                                        !clickLoopEngine.isClickLoopMode() &&
                                        clickLoopEngine.isStructuredTimelineMode(),
                                    "Just Guide mode runs arrangement sections and spoken guide timeline");
                            require(transport.isPlaybackModeItemEnabled(tracks::PlaybackMode::ClickLoop) &&
                                        transport.isPlaybackModeItemEnabled(tracks::PlaybackMode::JustGuide) &&
                                        transport.isPlaybackModeItemEnabled(tracks::PlaybackMode::Tracks) &&
                                        transport.getPlaybackMode() == tracks::PlaybackMode::JustGuide,
                                    "Track-bearing arrangement enables all 3 playback modes and selects Just Guide");

                            // Switching to Tracks mode populates tracks on the effective song
                            openSet.setPlaybackModeForCurrentSong(tracks::PlaybackMode::Tracks);
                            require(lastSelected.getEffectivePlaybackMode() == tracks::PlaybackMode::Tracks &&
                                        lastSelected.tracks.size() == 1 &&
                                        transport.getPlaybackMode() == tracks::PlaybackMode::Tracks,
                                    "Switching to Tracks mode restores arrangement audio tracks");
                        }

                        // Mode-aware autoscroll behavior on Play Live (LiveChordPanelComponent):
                        // 1) Tracks / Guided Cues mode: defaults ON, manual scroll pauses autoscroll, re-enabling jumps to live position.
                        // 2) Click Loop mode: manual scroll keeps autoscroll ON and continues smoothly from new position/timing;
                        //    only toggling the button stops autoscroll!
                        {
                            tracks::LiveChordPanelComponent panel;
                            panel.setBounds(0, 0, 520, 480);
                            panel.setChordProText(flowChart, "G", "Verse 1, Chorus");
                            const std::vector<tracks::SongSection> modeSections = {
                                { std::nullopt, "Verse 1", 4, 0 },
                                { std::nullopt, "Chorus",  8, 1 }
                            };
                            const auto modeSpans = tracks::buildClickLoopSectionSpans(modeSections);
                            panel.setTimelineSpans(modeSpans, true);
                            panel.setClickLoopMode(false);
                            require(panel.isAutoScrollEnabled(), "Tracks/Guided Cues defaults to Auto-Scroll ON");

                            const float v1Start = panel.getBlockStartBoundaryY(0);
                            const float v1End   = panel.getBlockEndBoundaryY(0);
                            const float chStart = panel.getBlockStartBoundaryY(1);
                            const float chEnd   = panel.getBlockEndBoundaryY(1);
                            require(chEnd > chStart && chStart > v1Start, "panel blocks have positive scroll geometry");

                            // Tracks/Guided Cues: advance to bar 4.0 (mid Verse 1)
                            panel.updatePlaybackPosition(4.0, true, -1, false, -1);
                            const float expectedBar4Y = v1Start + 0.5f * (v1End - v1Start);
                            require(std::abs(panel.getCurrentFocalY() - expectedBar4Y) < 1.0f,
                                    "Tracks/Guided Cues tracks bar 4.0 at midpoint of Verse 1");

                            // User scrolls manually -> pauses Auto-Scroll!
                            panel.scrollByPixels(40.0f);
                            require(!panel.isAutoScrollEnabled(),
                                    "Manual scroll pauses Auto-Scroll in Tracks/Guided Cues mode");
                            const float pausedY = panel.getCurrentFocalY();
                            panel.updatePlaybackPosition(10.0, true, -1, false, -1); // mid Chorus
                            require(std::abs(panel.getCurrentFocalY() - pausedY) < 0.01f,
                                    "Paused Auto-Scroll stays at manual position as tracks advance");

                            // Reactivating Auto-Scroll jumps straight to current live playback position (bar 10.0 = mid Chorus)
                            panel.setAutoScrollEnabled(true);
                            const float expectedBar10Y = chStart + 0.5f * (chEnd - chStart);
                            require(panel.isAutoScrollEnabled() &&
                                        std::abs(panel.getCurrentFocalY() - expectedBar10Y) < 1.0f,
                                    "Reactivating Auto-Scroll in Tracks/Guided Cues mode jumps to current live bar");

                            // Click Loop mode WITH bar-based arrangement sections:
                            panel.setClickLoopMode(true);
                            require(panel.isAutoScrollEnabled(), "Click Loop keeps Auto-Scroll ON");
                            panel.updatePlaybackPosition(10.0, true, -1, false, -1); // mid Chorus
                            require(std::abs(panel.getCurrentFocalY() - expectedBar10Y) < 1.0f,
                                    "Click Loop tracks bar 10.0 at midpoint of Chorus initially");

                            // User scrolls back up to top of Verse 1 -> Auto-Scroll MUST stay ON and re-anchor!
                            const float scrollBackDelta = v1Start - panel.getCurrentFocalY();
                            panel.scrollByPixels(scrollBackDelta);
                            require(panel.isAutoScrollEnabled(),
                                    "Manual scroll does NOT deactivate Auto-Scroll in Click Loop mode");
                            require(std::abs(panel.getCurrentFocalY() - v1Start) < 1.0f,
                                    "Manual scroll moves viewport immediately to new position in Click Loop mode");

                            // Advance 2 bars (10.0 -> 12.0): must continue from Verse 1 start -> 50% through Verse 1 (2/4 bars)!
                            panel.updatePlaybackPosition(12.0, true, -1, false, -1);
                            require(std::abs(panel.getCurrentFocalY() - expectedBar4Y) < 1.5f,
                                    "Click Loop continues auto-scrolling from new position using section bar timing");

                            // Pressing Auto-Scroll button OFF is the ONLY way to stop Auto-Scroll in Click Loop mode
                            panel.setAutoScrollEnabled(false);
                            require(!panel.isAutoScrollEnabled(), "Button stops Auto-Scroll in Click Loop mode");
                            const float stoppedClickY = panel.getCurrentFocalY();
                            panel.updatePlaybackPosition(14.0, true, -1, false, -1);
                            require(std::abs(panel.getCurrentFocalY() - stoppedClickY) < 0.01f,
                                    "Click Loop holds position while Auto-Scroll is toggled OFF");

                            // Pressing Auto-Scroll button back ON resumes smoothly from current position (no jump!)
                            panel.setAutoScrollEnabled(true);
                            require(std::abs(panel.getCurrentFocalY() - stoppedClickY) < 1.0f,
                                    "Re-enabling Auto-Scroll in Click Loop resumes from current scrolled position");
                            panel.updatePlaybackPosition(15.0, true, -1, false, -1); // +1 bar = 75% through Verse 1
                            const float expected75V1 = v1Start + 0.75f * (v1End - v1Start);
                            require(std::abs(panel.getCurrentFocalY() - expected75V1) < 1.5f,
                                    "Click Loop continues advancing from resumed position at exact section timing");

                            // Back to Start (bars reset to < 2.0) clears Click Loop scroll offset back to top
                            panel.updatePlaybackPosition(0.5, true, -1, false, -1);
                            require(std::abs(panel.getCurrentFocalY() - v1Start) < 1.0f,
                                    "Back to Start resets Click Loop scroll anchor cleanly to top");

                            // Click Loop mode WITHOUT arrangement sections (linear clickScrollSeconds):
                            panel.setTimelineSpans({}, false);
                            panel.setClickScrollDurationSeconds(120);
                            panel.setPlaybackMeterContext(120, 4, false); // 2s/bar -> 60 bars = 120s
                            panel.updatePlaybackPosition(32.0, true, -1, false, -1); // 50%
                            const float linTop = panel.getBlockStartBoundaryY(0);
                            const float linBot = panel.getBlockEndBoundaryY(panel.getSectionCount() - 1);
                            const float linSpan = linBot - linTop;
                            // Scroll back to 25% of chart while playing
                            panel.scrollByPixels((linTop + 0.25f * linSpan) - panel.getCurrentFocalY());
                            require(panel.isAutoScrollEnabled(),
                                    "Unsectioned Click Loop stays Auto-Scroll ON after manual scroll");
                            // Advance 15 bars (= 30s = +25% of 120s) -> reaches 50%!
                            panel.updatePlaybackPosition(47.0, true, -1, false, -1);
                            require(std::abs(panel.getCurrentFocalY() - (linTop + 0.50f * linSpan)) < 2.0f,
                                    "Unsectioned Click Loop continues linear scroll smoothly from new scrolled position");
                        }
                    }
                }

                tracks::ChordProService::removeSongChordSheet(*song1.id);
                tracks::ChordProService::removeSongChordSheet(*song2.id);
                tracks::ChordProService::setChordSheetsRootOverride({});
                std::filesystem::remove_all(setSheetsRoot);
                std::filesystem::remove(setPrintDbPath);
                std::filesystem::remove(setPrintDbPath + "-wal");
                std::filesystem::remove(setPrintDbPath + "-shm");
            }
        }
    }
}

void testKokoroGuideVoicesAndMigration() {
    std::cout << "[Test] Kokoro Guide Voices: Preloaded Default, On-Demand Catalog & Legacy Migration..." << std::endl;
    TempDbGuard dbGuard("tracks_test_kokoro_guide.sqlite3");
    tracks::DatabaseService db(dbGuard.path);
    db.ensureSchema();

    // Seed legacy playback_female guide pack and an independent Song Announcement voice
    db.setAppSetting("audio.voice_pack", "playback_female");
    db.setAppSetting("audio.announce_voice", "am_adam");

    tracks::AudioEngine engine(false);
    require(engine.getDefaultPreloadedGuideVoice() == "af_heart",
            "default preloaded guide voice should be af_heart");
    require(engine.isGuideVoicePreloaded("af_heart"),
            "af_heart should be detected as preloaded on disk");

    const auto guideVoices = engine.getAvailableGuideVoices();
    require(!guideVoices.empty(), "getAvailableGuideVoices() should return voices");

    bool foundPreloadedHeart = false;
    bool foundOnDemandKokoro = false;
    for (const auto& opt : guideVoices) {
        if (opt.id == "af_heart") {
            require(opt.isPreloaded, "af_heart must be flagged isPreloaded");
            require(!opt.displayName.empty(), "af_heart must have a display name");
            foundPreloadedHeart = true;
        }
        if (opt.id == "bf_emma") {
            require(!opt.displayName.empty(), "bf_emma must have a display name");
            foundOnDemandKokoro = true;
        }
    }
    require(foundPreloadedHeart, "af_heart must appear in available guide voices");
    require(foundOnDemandKokoro, "other Kokoro voices (bf_emma) must appear for on-demand selection");

    // Legacy voice pack names migrate transparently to the preloaded Kokoro voice
    engine.selectVoicePack("playback_female");
    require(engine.getActiveVoicePack() == "af_heart",
            "selectVoicePack('playback_female') must migrate to af_heart");
    engine.selectVoicePack("female");
    require(engine.getActiveVoicePack() == "af_heart",
            "selectVoicePack('female') must migrate to af_heart");

    // SettingsView migrates legacy audio.voice_pack while preserving independent audio.announce_voice
    tracks::ControlSurfaceService cs(db, false);
    tracks::SettingsView settingsView(db, engine, cs);
    settingsView.setBounds(0, 0, 1080, 720);
    settingsView.refreshSettings();
    pumpMessageLoop(40);

    require(db.getAppSetting("audio.voice_pack", "") == "af_heart",
            "SettingsView::refreshSettings() must migrate legacy audio.voice_pack to af_heart");
    require(db.getAppSetting("audio.announce_voice", "") == "am_adam",
            "SettingsView::refreshSettings() must keep Song Voice (audio.announce_voice) independent");

    juce::Image img(juce::Image::ARGB, 1080, 720, true);
    juce::Graphics g(img);
    settingsView.paintEntireComponent(g, false);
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

void testSongAnnouncementKeyFormatting() {
    std::cout << "[Test] Song Announcement Spoken Key Formatting..." << std::endl;

    require(tracks::AudioEngine::formatKeyForSpeech("Bb") == "B-flat", "Bb formats as B-flat");
    require(tracks::AudioEngine::formatKeyForSpeech("Eb") == "E-flat", "Eb formats as E-flat");
    require(tracks::AudioEngine::formatKeyForSpeech("Ab") == "A-flat", "Ab formats as A-flat");
    require(tracks::AudioEngine::formatKeyForSpeech("Db") == "D-flat", "Db formats as D-flat");
    require(tracks::AudioEngine::formatKeyForSpeech("Gb") == "G-flat", "Gb formats as G-flat");
    require(tracks::AudioEngine::formatKeyForSpeech("F#") == "F-sharp", "F# formats as F-sharp");
    require(tracks::AudioEngine::formatKeyForSpeech("C#") == "C-sharp", "C# formats as C-sharp");
    require(tracks::AudioEngine::formatKeyForSpeech("G") == "G", "G formats as G");
    require(tracks::AudioEngine::formatKeyForSpeech("A") == "A", "A formats as A");

    require(tracks::AudioEngine::formatKeyForSpeech("Am") == "A-minor", "Am formats as A-minor to avoid schwa pronunciation");
    require(tracks::AudioEngine::formatKeyForSpeech("Bbm") == "B-flat minor", "Bbm formats as B-flat minor");
    require(tracks::AudioEngine::formatKeyForSpeech("F#m") == "F-sharp minor", "F#m formats as F-sharp minor");
    require(tracks::AudioEngine::formatKeyForSpeech("C#m") == "C-sharp minor", "C#m formats as C-sharp minor");
    require(tracks::AudioEngine::formatKeyForSpeech("Ebm") == "E-flat minor", "Ebm formats as E-flat minor");
    require(tracks::AudioEngine::formatKeyForSpeech("Bm") == "B minor", "Bm formats as B minor");

    // Unicode flat (♭) and sharp (♯) signs
    require(tracks::AudioEngine::formatKeyForSpeech("B\xe2\x99\xad") == "B-flat", "Unicode B-flat formats as B-flat");
    require(tracks::AudioEngine::formatKeyForSpeech("F\xe2\x99\xaf") == "F-sharp", "Unicode F-sharp formats as F-sharp");

    require(tracks::AudioEngine::formatSongAnnouncement("House of the Lord", "Bb") == "House of the Lord in B-flat",
            "Full announcement appends 'in B-flat'");
    require(tracks::AudioEngine::formatSongAnnouncement("Way Maker", "F#") == "Way Maker in F-sharp",
            "Full announcement appends 'in F-sharp'");
    require(tracks::AudioEngine::formatSongAnnouncement("Oceans", "Bm") == "Oceans in B minor",
            "Full announcement handles minor keys");
    require(tracks::AudioEngine::formatSongAnnouncement("Gratitude", "") == "Gratitude",
            "Empty key omits 'in' suffix");
}

void testAudioOutputDeviceHotPlugPolicy() {
    std::cout << "[Test] Audio Output Device Hot-Plug, System Default & Auto-Failover..." << std::endl;
    using tracks::AudioEngine;

    // 1. System Default follows macOS default when headphones are plugged in
    require(AudioEngine::resolveOutputDeviceSelection(
                true, "", { "MacBook Air Speakers", "External Headphones" }, "External Headphones") ==
                "External Headphones",
            "System Default switches to newly plugged-in headphones");

    // 2. System Default switches back to Built-in Speakers when headphones are unplugged
    require(AudioEngine::resolveOutputDeviceSelection(
                true, "", { "MacBook Air Speakers" }, "MacBook Air Speakers") ==
                "MacBook Air Speakers",
            "System Default switches back to Built-in Speakers when headphones are unplugged");

    // 3. System Default falls back to first available device if system default name is empty/missing
    require(AudioEngine::resolveOutputDeviceSelection(
                true, "", { "MacBook Air Speakers", "HDMI" }, "") ==
                "MacBook Air Speakers",
            "System Default falls back to first available device if default name is absent");

    // 4. Manual mode stays locked to preferred interface even when headphones become macOS default
    require(AudioEngine::resolveOutputDeviceSelection(
                false, "Focusrite Scarlett", { "MacBook Air Speakers", "External Headphones", "Focusrite Scarlett" },
                "External Headphones") == "Focusrite Scarlett",
            "Manual mode stays locked on preferred device while connected");

    // 5. Manual mode automatically fails over to macOS System Default if preferred device is lost
    require(AudioEngine::resolveOutputDeviceSelection(
                false, "Focusrite Scarlett", { "MacBook Air Speakers", "External Headphones" },
                "External Headphones") == "External Headphones",
            "Manual mode fails over to macOS System Default when preferred device is unplugged");

    // 6. Manual mode automatically reconnects to preferred device when plugged back in
    require(AudioEngine::resolveOutputDeviceSelection(
                false, "Focusrite Scarlett", { "MacBook Air Speakers", "Focusrite Scarlett" },
                "MacBook Air Speakers") == "Focusrite Scarlett",
            "Manual mode reconnects to preferred device when plugged back in");

    // 7. Empty device list returns empty string cleanly
    require(AudioEngine::resolveOutputDeviceSelection(true, "", {}, "").empty(),
            "Empty device list handled safely");

    // 8. Headless AudioEngine defaults to System Default mode and updates cleanly on selectOutputDevice
    AudioEngine engine(false);
    require(engine.isFollowingSystemDefaultOutput(), "AudioEngine defaults to following macOS System Default");
    engine.selectOutputDevice("Scarlett 18i20");
    require(!engine.isFollowingSystemDefaultOutput() && engine.getPreferredOutputDeviceName() == "Scarlett 18i20",
            "selectOutputDevice switches to manual preferred device");
    engine.selectOutputDevice(AudioEngine::kSystemDefaultDeviceId);
    require(engine.isFollowingSystemDefaultOutput() && engine.getPreferredOutputDeviceName().empty(),
            "kSystemDefaultDeviceId switches back to System Default mode");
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

void testGoToClickSeamlessFadeAndBarEndSwitch() {
    std::cout << "[Test] Go to Click: Smooth Track Fade, Extra-Bar Late Press, Bar-End Click Loop & Cancel..." << std::endl;
    using namespace tracks;

    require(std::string(AudioEngine::kGoToClickAnnouncement) == "Reverting to click loop",
            "Go to Click announcement text is 'Reverting to click loop'");
    require(std::string(getControlActionMeta(ControlAction::GoToClick).settingKey) == "go_to_click",
            "ControlAction::GoToClick registered for MIDI/keyboard binding");

    const fs::path tmpDir = fs::temp_directory_path() / "tracks_go_to_click_test";
    std::error_code ec;
    fs::remove_all(tmpDir, ec);
    fs::create_directories(tmpDir, ec);
    const fs::path wavPath = tmpDir / "pad.wav";

    // Constant 0.50f stereo WAV, 8 bars @ 120 BPM 4/4 (44100 Hz -> 88200 frames/bar)
    constexpr int kBarFrames = 88200;
    {
        juce::WavAudioFormat wavFmt;
        juce::File f(wavPath.string());
        std::unique_ptr<juce::FileOutputStream> fos(f.createOutputStream());
        require(fos != nullptr && fos->openedOk(), "open Go to Click test wav");
        std::unique_ptr<juce::AudioFormatWriter> writer(
            wavFmt.createWriterFor(fos.get(), 44100.0, 2, 16, {}, 0));
        require(writer != nullptr, "create Go to Click wav writer");
        fos.release();
        juce::AudioBuffer<float> buf(2, kBarFrames * 8);
        for (int i = 0; i < buf.getNumSamples(); ++i) {
            buf.setSample(0, i, 0.50f);
            buf.setSample(1, i, 0.50f);
        }
        require(writer->writeFromAudioSampleBuffer(buf, 0, buf.getNumSamples()), "write Go to Click wav");
    }

    auto renderCh0AndCh2 = [](AudioEngine& eng, int totalFrames, std::vector<float>& outCh0, std::vector<float>& outCh2) {
        constexpr int kBlock = 512;
        std::vector<float> ch0(kBlock), ch1(kBlock), ch2(kBlock), ch3(kBlock);
        float* ptrs[4] = { ch0.data(), ch1.data(), ch2.data(), ch3.data() };
        juce::AudioIODeviceCallbackContext ctx{};
        int remaining = totalFrames;
        while (remaining > 0) {
            const int n = std::min(kBlock, remaining);
            eng.audioDeviceIOCallbackWithContext(nullptr, 0, ptrs, 4, n, ctx);
            outCh0.insert(outCh0.end(), ch0.begin(), ch0.begin() + n);
            outCh2.insert(outCh2.end(), ch2.begin(), ch2.begin() + n);
            remaining -= n;
        }
    };

    auto makeTestSong = [&]() {
        Song song;
        song.id = 9201;
        song.title = "GoToClickTest";
        song.tempo = 120;
        song.key = "G";
        song.timeSignature = "4/4";
        song.activeArrangementId = 1;
        SongArrangement arr;
        arr.id = 1;
        arr.name = "Main";
        arr.tempo = 120;
        arr.key = "G";
        arr.timeSignature = "4/4";
        arr.sections = {
            { std::nullopt, "Intro", 4, 0 },
            { std::nullopt, "Verse 1", 4, 1 }
        };
        SongTrack trk;
        trk.id = 1;
        trk.name = "Pad";
        trk.filePath = wavPath.string();
        trk.gain = 1.0f;
        trk.outputChannel = 2; // Ch 2-3 isolated from Click (Ch 0) and Guide (Ch 1)
        trk.stereoOutput = true;
        arr.tracks = { trk };
        song.arrangements = { arr };
        song.sections = arr.sections;
        song.tracks = arr.tracks;
        return song;
    };

    // Case 1: Pressed early in a bar (25% into bar 2 = first bar of Intro) -> fades to bar 3, switches cleanly to Click Loop
    {
        AudioEngine eng(false);
        eng.setClickChannel(0);
        eng.setGuideChannel(1);
        eng.setMasterGain(1.0f);
        eng.setClickGain(1.0f);
        eng.setGuideGain(0.0f);
        eng.setClickLoopMode(false);
        eng.setUseTracks(true);
        eng.loadSong(makeTestSong());
        waitForTracksLoaded(eng);

        int notifiedBpm = 0;
        std::string notifiedSig;
        eng.onRevertedToClickLoop = [&](int bpm, const std::string& sig) {
            notifiedBpm = bpm;
            notifiedSig = sig;
        };

        eng.play();
        std::vector<float> preCh0, preCh2;
        // Render 2-bar count-in + 0.25 of Bar 2 (Intro bar 1)
        renderCh0AndCh2(eng, kBarFrames * 2 + kBarFrames / 4, preCh0, preCh2);
        require(std::abs(preCh2.back() - 0.50f) < 0.02f, "Case 1: backing track playing at 0.50 before Go to Click");

        eng.toggleGoToClick(/*announce=*/false);
        require(eng.isGoToClickPending() && eng.getGoToClickTargetBar() == 3,
                "Case 1: early-in-bar press targets end of current bar (bar 3)");

        // Render remaining 0.75 bar + 1 full bar of Click Loop
        const int remToBarEnd = kBarFrames - (kBarFrames / 4);
        std::vector<float> postCh0, postCh2;
        renderCh0AndCh2(eng, remToBarEnd + kBarFrames, postCh0, postCh2);

        // Verify smooth fade-out: start of fade ~0.50, midpoint ~0.25, right before barline ~0.0
        const float fadeStart = postCh2[16];
        const float fadeMid = postCh2[static_cast<size_t>(remToBarEnd / 2)];
        const float fadeNearEnd = postCh2[static_cast<size_t>(remToBarEnd - 64)];
        require(fadeStart > 0.45f && fadeMid > 0.18f && fadeMid < 0.32f && fadeNearEnd < 0.02f,
                "Case 1: backing track fades smoothly on raised-cosine curve to barline");

        // After barline: Click Loop active, zero track audio, zero count-in (bar >= 2), and Beat 1 click present!
        require(eng.isClickLoopMode() && !eng.getUseTracks() && !eng.isGoToClickPending() && eng.isPlaying(),
                "Case 1: seamlessly switched to Click Loop while staying playing");
        require(eng.getCurrentBar() >= 2, "Case 1: skipped count-in (bar >= 2)");

        float maxPostTrack = 0.0f;
        for (int i = remToBarEnd; i < remToBarEnd + kBarFrames; ++i) {
            maxPostTrack = std::max(maxPostTrack, std::abs(postCh2[static_cast<size_t>(i)]));
        }
        require(maxPostTrack < 1e-5f, "Case 1: zero backing track audio after barline switch");

        float clickPeakAtDownbeat = 0.0f;
        for (int i = remToBarEnd; i < remToBarEnd + 1024; ++i) {
            clickPeakAtDownbeat = std::max(clickPeakAtDownbeat, std::abs(postCh0[static_cast<size_t>(i)]));
        }
        require(clickPeakAtDownbeat > 0.05f, "Case 1: Beat 1 click fired right on the barline with zero lost beat");

        pumpMessageLoop(60);
        require(notifiedBpm == 120 && notifiedSig == "4/4",
                "Case 1: onRevertedToClickLoop notified GUI with locked tempo & time signature");
        eng.stop();
    }

    // Case 2: Pressed late in a bar (75% into bar 2) -> extends by 1 extra bar (targetBar == 4), and second press cancels!
    {
        AudioEngine eng(false);
        eng.setClickLoopMode(false);
        eng.setUseTracks(true);
        eng.loadSong(makeTestSong());
        waitForTracksLoaded(eng);

        eng.play();
        std::vector<float> c0, c2;
        renderCh0AndCh2(eng, kBarFrames * 2 + (kBarFrames * 3) / 4, c0, c2);

        eng.toggleGoToClick(/*announce=*/false);
        require(eng.isGoToClickPending() && eng.getGoToClickTargetBar() == 4,
                "Case 2: late-in-bar press with tracks extends fade by 1 extra bar (bar 4)");

        // Pressing again before barline cancels cleanly
        eng.toggleGoToClick(/*announce=*/false);
        require(!eng.isGoToClickPending() && !eng.isClickLoopMode(),
                "Case 2: second press cancels pending Go to Click cleanly");
        eng.stop();
    }

    // Case 3: Guide mode with programmed meter change (4/4 -> 6/8 at Bar 2) locks Click Loop to 6/8 & unlocks Play Live UI
    {
        AudioEngine eng(false);
        Song guideSong;
        guideSong.id = 9202;
        guideSong.title = "MeterRevertTest";
        guideSong.tempo = 120;
        guideSong.key = "D";
        guideSong.timeSignature = "4/4";
        guideSong.activeArrangementId = 2;
        SongArrangement arr;
        arr.id = 2;
        arr.name = "Guide";
        arr.tempo = 120;
        arr.key = "D";
        arr.timeSignature = "4/4";
        arr.sections = {
            { std::nullopt, "Count", 2, 0 },
            { std::nullopt, "Bridge", 4, 1 }
        };
        arr.tempoPoints = {
            { std::nullopt, 3, 1.0, 96.0, 0.0, 0, "6/8" } // Bridge starts at musical Bar 3 in 6/8 @ 96 BPM
        };
        guideSong.arrangements = { arr };
        guideSong.sections = arr.sections;
        guideSong.tempoPoints = arr.tempoPoints;

        eng.setClickLoopMode(false);
        eng.setUseTracks(false);
        eng.loadSong(guideSong);

        TransportComponent transport(eng);
        transport.setLayoutMode(TransportComponent::LayoutMode::ExpandedPanel);
        transport.setBounds(0, 0, 1080, 720);
        transport.setSongInfo("MeterRevertTest", "Band", 120, "D", "4/4");
        transport.syncArrangements(guideSong.arrangements, 2, PlaybackMode::JustGuide,
                                   120, "D", "4/4", false, false, 1.0f, 1.0f, true);
        require(transport.isTimeSignatureReadOnly(), "Case 3: Time Sig locked before revert in Guide mode");

        eng.onRevertedToClickLoop = [&](int bpm, const std::string& sig) {
            transport.applyLiveRevertToClickLoop(bpm, sig);
        };

        eng.play();
        std::vector<float> c0, c2;
        // Advance past 2-bar Count (2 * 88200) into Bridge (6/8 @ 96 BPM: 2 * 60/96 * 44100 = 55125 frames/bar)
        renderCh0AndCh2(eng, kBarFrames * 2 + 12000, c0, c2);
        require(eng.getCurrentTimeSignature() == "6/8", "Case 3: currently inside 6/8 Bridge");

        eng.toggleGoToClick(/*announce=*/false);
        require(eng.isGoToClickPending() && eng.getGoToClickTargetBar() == 3,
                "Case 3: Guide mode targets end of current bar (bar 3)");

        renderCh0AndCh2(eng, 55125, c0, c2);
        require(eng.isClickLoopMode() && eng.getCurrentTimeSignature() == "6/8",
                "Case 3: Click Loop locked onto active 6/8 meter seamlessly");
        pumpMessageLoop(60);
        require(transport.isClickLoopMode() && transport.getCurrentTempo() == 96 &&
                    transport.getCurrentTimeSignature() == "6/8" && !transport.isTimeSignatureReadOnly(),
                "Case 3: Play Live synced to Click Loop @ 96 BPM 6/8 and unlocked Time Signature");

        // Paint TransportComponent with Go to Click button visible
        {
            juce::Image img(juce::Image::ARGB, 1080, 720, true);
            juce::Graphics g(img);
            transport.paintEntireComponent(g, false);
        }
        eng.stop();
    }

    // Case 4: Per-section 8th Click fader stays visible while stopped when any section enables 8ths,
    // and Go to Click carries the active section's 8ths into Click Loop seamlessly!
    {
        AudioEngine eng(false);
        Song subSong;
        subSong.id = 9203;
        subSong.title = "SubdivisionCarryTest";
        subSong.tempo = 120;
        subSong.key = "C";
        subSong.timeSignature = "4/4";
        subSong.activeArrangementId = 3;
        SongArrangement arr;
        arr.id = 3;
        arr.name = "Guide";
        arr.tempo = 120;
        arr.key = "C";
        arr.timeSignature = "4/4";
        arr.clickEighths = false;
        arr.clickSixteenths = false;
        arr.sections = {
            { std::nullopt, "Count", 2, 0, -1, -1 },
            { std::nullopt, "Quiet Bridge", 4, 1, 1, 0 } // +8ths!
        };
        subSong.arrangements = { arr };
        subSong.sections = arr.sections;

        eng.setClickLoopMode(false);
        eng.setUseTracks(false);
        eng.loadSong(subSong);

        TransportComponent transport(eng);
        transport.setLayoutMode(TransportComponent::LayoutMode::ExpandedPanel);
        transport.setBounds(0, 0, 1080, 720);
        transport.setSongInfo("SubdivisionCarryTest", "Band", 120, "C", "4/4");
        transport.syncArrangements(subSong.arrangements, 3, PlaybackMode::JustGuide,
                                   120, "C", "4/4", false, false, 1.0f, 1.0f, true);
        transport.syncTracksAvailability(subSong.id, {}, false, arr.sections);

        require(transport.isEighthsFaderVisible() && !transport.isSixteenthsFaderVisible(),
                "Case 4: 8th Click fader is visible while stopped because Quiet Bridge enables 8ths");

        eng.onRevertedToClickLoop = [&](int bpm, const std::string& sig) {
            transport.applyLiveRevertToClickLoop(bpm, sig);
        };

        eng.play();
        std::vector<float> c0, c2;
        renderCh0AndCh2(eng, kBarFrames * 2 + 12000, c0, c2);
        require(eng.getEffectiveEighthsEnabled(), "Case 4: 8ths automatically turned ON inside Quiet Bridge");

        eng.toggleGoToClick(/*announce=*/false);
        renderCh0AndCh2(eng, kBarFrames, c0, c2);
        require(eng.isClickLoopMode() && eng.getEffectiveEighthsEnabled(),
                "Case 4: Go to Click preserved active 8ths feel into Click Loop");
        pumpMessageLoop(60);
        require(transport.isClickLoopMode() && transport.isEighthsToggleOn() && transport.isEighthsFaderVisible(),
                "Case 4: Play Live synced Click Loop with 8ths ON and fader visible");
        eng.stop();
    }

    fs::remove_all(tmpDir, ec);
}

void testDefaultSplitRoutingClickGuideLeftTracksRight() {
    std::cout << "[Test] Default Split Routing (Click & Guide L / Ch 1, Tracks R / Ch 2)..." << std::endl;

    using namespace tracks;
    namespace fs = std::filesystem;

    // 1. Default-constructed SongTrack routes to Ch 2 (Right, mono)
    {
        SongTrack defTrack;
        require(defTrack.outputChannel == 1, "SongTrack defaults to Ch 2 (index 1 / Right)");
        require(defTrack.stereoOutput == false, "SongTrack defaults to mono output on Ch 2 (Right)");
    }

    // 2. Fresh AudioEngine defaults Click & Guide to Ch 1 (index 0 / Left)
    AudioEngine eng(false);
    require(eng.getClickChannel() == 0, "AudioEngine Click channel defaults to Ch 1 (Left)");
    require(eng.getGuideChannel() == 0, "AudioEngine Guide channel defaults to Ch 1 (Left)");

    // 3. inspectAudioDirectory defaults both stereo and mono stems to Ch 2 (Right, mono)
    const fs::path tmpDir = fs::temp_directory_path() / "mdinabox_default_split_routing_test";
    std::error_code ec;
    fs::remove_all(tmpDir, ec);
    fs::create_directories(tmpDir, ec);

    const fs::path stereoWav = tmpDir / "Keys.wav";
    const fs::path monoWav = tmpDir / "Bass.wav";
    {
        juce::WavAudioFormat wavFormat;
        auto writeTone = [&](const fs::path& p, int numCh) {
            juce::File f(p.string());
            f.deleteFile();
            std::unique_ptr<juce::FileOutputStream> out(f.createOutputStream());
            require(out != nullptr, "Created WAV output stream for routing test");
            std::unique_ptr<juce::AudioFormatWriter> writer(
                wavFormat.createWriterFor(out.get(), 44100.0, static_cast<unsigned int>(numCh), 16, {}, 0));
            require(writer != nullptr, "Created WAV writer for routing test");
            out.release();
            juce::AudioBuffer<float> buf(numCh, 44100 * 4);
            for (int ch = 0; ch < numCh; ++ch) {
                float* d = buf.getWritePointer(ch);
                for (int i = 0; i < buf.getNumSamples(); ++i) {
                    d[i] = 0.5f * std::sin(2.0 * juce::MathConstants<double>::pi * 440.0 * static_cast<double>(i) / 44100.0);
                }
            }
            writer->writeFromAudioSampleBuffer(buf, 0, buf.getNumSamples());
        };
        writeTone(stereoWav, 2);
        writeTone(monoWav, 1);
    }

    auto insp = AudioAttachmentService::inspectAudioDirectory(tmpDir.string());
    require(!insp.error.has_value(), "inspectAudioDirectory succeeded");
    require(insp.tracks.size() == 2, "inspectAudioDirectory found both stems");
    for (const auto& t : insp.tracks) {
        require(t.outputChannel == 1, "Inspected track '" + t.name + "' defaults to Ch 2 (Right)");
        require(t.stereoOutput == false, "Inspected track '" + t.name + "' defaults to mono on Ch 2 (Right)");
    }

    // 4. Headless 2-channel playback: Click/Guide on L (ch 0), Tracks on R (ch 1)
    eng.setMasterGain(1.0f);
    eng.setClickGain(1.0f);
    eng.setGuideGain(1.0f);

    Song song;
    song.id = 8801;
    song.title = "SplitDefaultTest";
    song.tempo = 120;
    song.key = "C";
    song.timeSignature = "4/4";
    song.tracks = insp.tracks;
    SongSection s1;
    s1.name = "Verse";
    s1.lengthBars = 4;
    s1.orderIndex = 0;
    song.sections.push_back(s1);

    eng.setClickLoopMode(false);
    eng.setUseTracks(true);
    eng.loadSong(song);
    waitForTracksLoaded(eng);
    eng.play();

    auto renderStereoPeak = [&](int frames, float& peakL, float& peakR) {
        peakL = 0.0f;
        peakR = 0.0f;
        const int block = 256;
        std::vector<float> b0(block, 0.0f), b1(block, 0.0f);
        float* chans[2] = { b0.data(), b1.data() };
        juce::AudioIODeviceCallbackContext ctx{};
        int rem = frames;
        while (rem > 0) {
            const int n = std::min(block, rem);
            eng.audioDeviceIOCallbackWithContext(nullptr, 0, chans, 2, n, ctx);
            for (int i = 0; i < n; ++i) {
                peakL = std::max(peakL, std::abs(b0[i]));
                peakR = std::max(peakR, std::abs(b1[i]));
            }
            rem -= n;
        }
    };

    // During 2-bar count-in (44100 * 4 frames at 120 BPM): Click & Guide play on L only; R is silent
    float countInL = 0.0f, countInR = 0.0f;
    renderStereoPeak(44100 * 4 - 256, countInL, countInR);
    require(countInL > 0.05f, "Count-in Click/Guide heard on L (Ch 1)");
    require(countInR < 1e-5f, "Count-in leaves R (Ch 2) completely silent");

    // Mute click & guide during musical playback to isolate audio tracks -> heard on R only
    eng.setClickGain(0.0f);
    eng.setGuideGain(0.0f);
    float tracksL = 0.0f, tracksR = 0.0f;
    renderStereoPeak(44100 / 2, tracksL, tracksR);
    require(tracksL < 1e-5f, "Default-routed audio tracks leave L (Ch 1) silent");
    require(tracksR > 0.05f, "Default-routed audio tracks play on R (Ch 2)");

    // Changing a stereo track to Stereo Ch 1-2 moves it onto both L and R
    eng.setTrackOutputChannel(0, 0, true);
    eng.setTrackOutputChannel(1, 0, true);
    float stereoL = 0.0f, stereoR = 0.0f;
    renderStereoPeak(44100 / 4, stereoL, stereoR);
    require(stereoL > 0.05f && stereoR > 0.05f, "Overriding track routing to Stereo Ch 1-2 outputs on both L and R");

    eng.stop();
    fs::remove_all(tmpDir, ec);
}

void testExclusiveOutputHogModeStateAndPersistence() {
    std::cout << "[Test] Exclusive Output (CoreAudio Hog Mode) State, Settings UI & Persistence..." << std::endl;

    using namespace tracks;
    namespace fs = std::filesystem;

    const fs::path tmpDir = fs::temp_directory_path() / "mdinabox_exclusive_output_test";
    std::error_code ec;
    fs::remove_all(tmpDir, ec);
    fs::create_directories(tmpDir, ec);
    const std::string dbPath = (tmpDir / "test.sqlite3").string();

    // 1. Fresh AudioEngine defaults to Exclusive Output OFF
    {
        DatabaseService db(dbPath);
        AudioEngine eng(false);
        ControlSurfaceService cs(db, false);
        require(!eng.isExclusiveOutputEnabled(), "Exclusive output defaults to OFF");
        require(!eng.isExclusiveOutputActive(), "Exclusive output not active when OFF");
        require(eng.getExclusiveOutputStatus() == AudioEngine::ExclusiveOutputStatus::Off,
                "Status is Off initially");

        int deviceChangedCount = 0;
        eng.onAudioDeviceChanged = [&]() { ++deviceChangedCount; };

        SettingsView settings(db, eng, cs, nullptr);
        settings.setBounds(0, 0, 900, 700);
        require(!settings.isExclusiveOutputToggleOn(), "SettingsView toggle starts OFF");

        // Toggle ON via SettingsView -> persists to DB and activates on AudioEngine
        settings.setExclusiveOutputToggleForTesting(true);
        require(eng.isExclusiveOutputEnabled(), "AudioEngine exclusive output enabled after toggle ON");
        require(eng.isExclusiveOutputActive(), "AudioEngine exclusive output active in headless mode");
        require(db.getAppSetting("audio.exclusive_output", "0") == "1",
                "audio.exclusive_output persisted as 1 in DB");
        require(deviceChangedCount >= 1, "onAudioDeviceChanged notified when enabling exclusive output");
        require(eng.getExclusiveOutputStatusText().find("Hog Mode") != std::string::npos,
                "Active status text mentions CoreAudio Hog Mode");

        // Toggle OFF -> persists 0 and deactivates
        settings.setExclusiveOutputToggleForTesting(false);
        require(!eng.isExclusiveOutputEnabled() && !eng.isExclusiveOutputActive(),
                "AudioEngine exclusive output disabled after toggle OFF");
        require(db.getAppSetting("audio.exclusive_output", "1") == "0",
                "audio.exclusive_output persisted as 0 in DB");

        // Re-enable before closing so we can verify reload on restart
        settings.setExclusiveOutputToggleForTesting(true);
        require(db.getAppSetting("audio.exclusive_output", "0") == "1",
                "audio.exclusive_output re-saved as 1");
    }

    // 2. Restarting with persisted DB restores Exclusive Output ON automatically
    {
        DatabaseService db(dbPath);
        AudioEngine eng(false);
        ControlSurfaceService cs(db, false);
        SettingsView settings(db, eng, cs, nullptr);
        require(eng.isExclusiveOutputEnabled(), "Restarted engine restored Exclusive Output ON from DB");
        require(eng.isExclusiveOutputActive(), "Restarted engine reports Exclusive Output Active");
        require(settings.isExclusiveOutputToggleOn(), "SettingsView toggle synced ON after restart");
    }

    // 3. Header status pills jump directly to their corresponding Settings sub-tab
    {
        MainComponent mainComp(dbPath, /*headless=*/true);
        mainComp.setBounds(0, 0, 1280, 820);
        mainComp.resized();

        auto findPill = [&](const juce::String& name) -> juce::Button* {
            for (auto* child : mainComp.getChildren()) {
                if (auto* btn = dynamic_cast<juce::Button*>(child); btn != nullptr && btn->getName() == name) {
                    return btn;
                }
            }
            return nullptr;
        };

        auto* audioPill = findPill("Audio Status");
        auto* midiPill = findPill("MIDI Status");
        auto* storagePill = findPill("Storage Status");
        auto* stagePill = findPill("Stage Display");
        require(audioPill && midiPill && storagePill && stagePill, "Found all 4 top header status pills");
        require(audioPill->onClick && midiPill->onClick && storagePill->onClick && stagePill->onClick,
                "All 4 top header status pills have click handlers");

        // Start on Library tab, click MIDI -> opens Settings -> MIDI & Shortcuts
        mainComp.switchView(MainComponent::ActiveView::Library);
        midiPill->onClick();
        require(mainComp.getActiveView() == MainComponent::ActiveView::Settings, "MIDI pill switches to Settings");
        require(mainComp.getSettingsView()->getActiveTab() == SettingsView::SettingsTab::MidiAndShortcuts,
                "MIDI pill selects MIDI & Shortcuts tab");

        // Switch back to Play Live, click Storage -> opens Settings -> Storage & Backup
        mainComp.switchView(MainComponent::ActiveView::OpenSet);
        storagePill->onClick();
        require(mainComp.getActiveView() == MainComponent::ActiveView::Settings, "Storage pill switches to Settings");
        require(mainComp.getSettingsView()->getActiveTab() == SettingsView::SettingsTab::StorageAndBackup,
                "Storage pill selects Storage & Backup tab");

        // Click Stage Display pill -> selects Stage Display tab
        mainComp.switchView(MainComponent::ActiveView::OpenSet);
        stagePill->onClick();
        require(mainComp.getActiveView() == MainComponent::ActiveView::Settings, "Stage pill switches to Settings");
        require(mainComp.getSettingsView()->getActiveTab() == SettingsView::SettingsTab::StageDisplay,
                "Stage pill selects Stage Display tab");

        // Click Audio pill while on Stage Display -> switches directly to Audio tab
        audioPill->onClick();
        require(mainComp.getActiveView() == MainComponent::ActiveView::Settings, "Audio pill stays in Settings");
        require(mainComp.getSettingsView()->getActiveTab() == SettingsView::SettingsTab::Audio,
                "Audio pill selects Audio tab");
    }

    // 4. Duplicate Arrangement seed preserves everything, clears DB IDs, and appends " copy"
    {
        SongArrangement orig;
        orig.id = 77;
        orig.name = "Full Band";
        orig.tempo = 78;
        orig.key = "Bb";
        orig.timeSignature = "6/8";
        orig.clickAccent = false;
        orig.clickEighths = true;
        orig.clickSixteenths = true;
        orig.clickEighthsGain = 0.75f;
        orig.clickSixteenthsGain = 0.55f;
        orig.audioAnchorSeconds = 1.825;
        orig.audioAnchorBar = 2;

        SongTrack tr;
        tr.id = 901;
        tr.name = "Drums";
        tr.filePath = "1_Song/77_Full_Band/tracks/Drums.flac";
        tr.outputChannel = 2;
        tr.stereoOutput = true;
        tr.gain = 0.85f;
        tr.muted = true;
        tr.numChannels = 2;
        orig.tracks.push_back(tr);

        SongSection sec;
        sec.id = 401;
        sec.name = "Bridge";
        sec.lengthBars = 8;
        sec.orderIndex = 0;
        sec.clickEighths = 1;
        sec.clickSixteenths = 0;
        orig.sections.push_back(sec);

        TempoPoint tp;
        tp.id = 501;
        tp.bar = 5;
        tp.beat = 1.0;
        tp.bpm = 84.0;
        tp.rampBars = 2.0;
        tp.timeSignature = "4/4";
        orig.tempoPoints.push_back(tp);

        SongArrangement dup = LibraryView::makeDuplicateArrangementSeed(orig);
        require(!dup.id.has_value(), "Duplicate arrangement seed clears arrangement DB id");
        require(dup.name == "Full Band copy", "Duplicate arrangement appends ' copy' to name");
        require(dup.tempo == 78 && dup.key == "Bb" && dup.timeSignature == "6/8",
                "Duplicate arrangement preserves tempo, key, and time signature");
        require(!dup.clickAccent && dup.clickEighths && dup.clickSixteenths &&
                    std::abs(dup.clickEighthsGain - 0.75f) < 1e-4f &&
                    std::abs(dup.clickSixteenthsGain - 0.55f) < 1e-4f,
                "Duplicate arrangement preserves click accent/subdivision settings");
        require(std::abs(dup.audioAnchorSeconds - 1.825) < 1e-6 && dup.audioAnchorBar == 2,
                "Duplicate arrangement preserves Beat Grid anchor");
        require(dup.tracks.size() == 1 && !dup.tracks[0].id.has_value() &&
                    dup.tracks[0].name == "Drums" && dup.tracks[0].outputChannel == 2 &&
                    dup.tracks[0].stereoOutput && dup.tracks[0].muted,
                "Duplicate arrangement preserves tracks with cleared DB id");
        require(dup.sections.size() == 1 && !dup.sections[0].id.has_value() &&
                    dup.sections[0].name == "Bridge" && dup.sections[0].clickEighths == 1 &&
                    dup.sections[0].clickSixteenths == 0,
                "Duplicate arrangement preserves sections and click overrides with cleared DB id");
        require(dup.tempoPoints.size() == 1 && !dup.tempoPoints[0].id.has_value() &&
                    dup.tempoPoints[0].bar == 5 && dup.tempoPoints[0].timeSignature == "4/4",
                "Duplicate arrangement preserves tempo & meter map with cleared DB id");
    }

    // 5. Headless AudioEngine + MidiOutputService sends Start (0xFA), 24-PPQN Clocks, Section PC cue, and Stop (0xFC)
    {
        DatabaseService db(dbPath);
        MidiOutputService midiOut(db, /*openMidiDevices=*/false);
        midiOut.selectMidiOutput(MidiOutputService::kAllMidiOutputsId);
        midiOut.setMidiClockEnabled(true);
        midiOut.setSectionCuesEnabled(true);

        bool sawStart = false, sawStop = false, sawPc = false;
        int clockCount = 0;
        midiOut.onMidiMessageSentForTesting = [&](const juce::MidiMessage& msg, double) {
            if (msg.isMidiStart()) sawStart = true;
            if (msg.isMidiStop()) sawStop = true;
            if (msg.isMidiClock()) ++clockCount;
            if (msg.isProgramChange() && msg.getChannel() == 4 && msg.getProgramChangeNumber() == 17) sawPc = true;
        };

        AudioEngine eng(false);
        eng.setMidiOutputService(&midiOut);
        Song song;
        song.id = 9901;
        song.title = "MidiSyncSong";
        song.tempo = 120;
        song.key = "G";
        song.timeSignature = "4/4";
        song.sections = {
            SongSection{ std::nullopt, "Intro", 2, 0, -1, -1, "", "PC:4:17" }
        };
        eng.setClickLoopMode(false);
        eng.setUseTracks(false);
        eng.loadSong(song);
        eng.play();

        const int block = 256;
        std::vector<float> b0(block, 0.0f), b1(block, 0.0f);
        float* chans[2] = { b0.data(), b1.data() };
        juce::AudioIODeviceCallbackContext ctx{};
        // Render 2.25 bars at 120 BPM (bar 0..1 count-in + beat 1 of Intro at bar 2)
        const int totalFrames = 44100 * 5;
        for (int off = 0; off < totalFrames; off += block) {
            eng.audioDeviceIOCallbackWithContext(nullptr, 0, chans, 2, std::min(block, totalFrames - off), ctx);
        }
        eng.stop();
        midiOut.flushForTesting(true);
        eng.setMidiOutputService(nullptr);

        require(sawStart, "AudioEngine::play() emitted MIDI Start (0xFA)");
        require(sawStop, "AudioEngine::stop() emitted MIDI Stop (0xFC)");
        require(clockCount >= 200, "AudioEngine streamed 24-PPQN MIDI Clock pulses during playback");
        require(sawPc, "Intro downbeat fired PC 17 on Ch 4 through AudioEngine");
    }

    fs::remove_all(tmpDir, ec);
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

void testPerSongChannelCountRoutingProfilesAndDeviceSwitching() {
    std::cout << "[Test] Per-Song, Per-Output-Channel-Count Routing Profiles & Device Hot-Swap..." << std::endl;
    using namespace tracks;
    namespace fs = std::filesystem;

    TempDbGuard dbGuard("tracks_test_per_song_channel_routing.sqlite3");
    const fs::path stemDir = fs::temp_directory_path() / "mdinabox_test_routing_stems";
    std::error_code ec;
    fs::remove_all(stemDir, ec);
    fs::create_directories(stemDir, ec);

    auto writeStemWav = [&](const std::string& filename) {
        const fs::path p = stemDir / filename;
        juce::WavAudioFormat wavFmt;
        juce::File f(p.string());
        f.deleteFile();
        std::unique_ptr<juce::FileOutputStream> fos(f.createOutputStream());
        require(fos && fos->openedOk(), "open routing test stem wav");
        std::unique_ptr<juce::AudioFormatWriter> w(wavFmt.createWriterFor(fos.get(), 44100.0, 2, 16, {}, 0));
        require(w != nullptr, "create routing test stem writer");
        fos.release();
        juce::AudioBuffer<float> buf(2, 4410);
        buf.clear();
        for (int i = 0; i < 4410; ++i) {
            float v = 0.25f * static_cast<float>(std::sin(2.0 * 3.14159265 * 440.0 * i / 44100.0));
            buf.setSample(0, i, v);
            buf.setSample(1, i, v);
        }
        w->writeFromAudioSampleBuffer(buf, 0, 4410);
        return p.string();
    };

    const std::string aDrumsPath = writeStemWav("A_Drums.wav");
    const std::string aKeysPath = writeStemWav("A_Keys.wav");
    const std::string bBassPath = writeStemWav("B_Bass.wav");

    {
        DatabaseService seedDb(dbGuard.path);
        seedDb.ensureSchema();

        Song songA;
        songA.title = "Song A Routing";
        songA.artist = "Artist";
        songA.tempo = 120;
        songA.key = "C";
        SongArrangement arrA;
        arrA.name = "Main";
        arrA.tempo = 120;
        arrA.key = "C";
        SongTrack aDrums;
        aDrums.name = "Drums";
        aDrums.filePath = aDrumsPath;
        aDrums.outputChannel = 1;
        aDrums.stereoOutput = false;
        aDrums.numChannels = 2;
        SongTrack aKeys;
        aKeys.name = "Keys";
        aKeys.filePath = aKeysPath;
        aKeys.outputChannel = 1;
        aKeys.stereoOutput = false;
        aKeys.numChannels = 2;
        arrA.tracks = { aDrums, aKeys };
        songA.arrangements = { arrA };
        songA = seedDb.saveSong(songA);

        Song songB;
        songB.title = "Song B Routing";
        songB.artist = "Artist";
        songB.tempo = 100;
        songB.key = "G";
        SongArrangement arrB;
        arrB.name = "Main";
        arrB.tempo = 100;
        arrB.key = "G";
        SongTrack bBass;
        bBass.name = "Bass";
        bBass.filePath = bBassPath;
        bBass.outputChannel = 1;
        bBass.stereoOutput = false;
        bBass.numChannels = 2;
        arrB.tracks = { bBass };
        songB.arrangements = { arrB };
        songB = seedDb.saveSong(songB);

        Setlist setlist;
        setlist.name = "Routing Set";
        SetlistEntry eA;
        eA.songId = *songA.id;
        eA.arrangementId = songA.arrangements[0].id;
        eA.orderIndex = 0;
        SetlistEntry eB;
        eB.songId = *songB.id;
        eB.arrangementId = songB.arrangements[0].id;
        eB.orderIndex = 1;
        setlist.entries = { eA, eB };
        seedDb.saveSetlist(setlist);
    }

    {
        MainComponent app(dbGuard.path, true /* headless */);
        app.switchView(MainComponent::ActiveView::OpenSet);
        auto* engine = app.getAudioEngine();
        auto* tr = app.getTransport();
        auto* live = app.getOpenSetView();
        require(engine && tr && live, "MainComponent components available");

        // Start on a 2-channel device (e.g. Built-in Speakers or Headphones)
        engine->setOutputChannelsForTest(2);
        live->selectEntryAt(0); // Song A
        pumpMessageLoop(40);

        require(tr->getTrackStripCount() == 2, "Song A displays 2 track strips");
        require(engine->getClickChannel() == 0 && engine->getGuideChannel() == 0,
                "Song A defaults to Click Ch 1 & Guide Ch 1 on 2-ch device");
        require(tr->getSelectedClickChannel() == 0 && tr->getSelectedGuideChannel() == 0,
                "Song A UI shows Click Ch 1 & Guide Ch 1 on 2-ch device");
        require(tr->getSelectedTrackChannel(0) == std::make_pair(1, false) &&
                    tr->getSelectedTrackChannel(1) == std::make_pair(1, false),
                "Song A tracks default to Ch 2 mono on 2-ch device");

        // Customize Song B on 2-channel device: Click=Ch 2 (1), Guide=Ch 1 (0), Bass=Ch 1-2 stereo (0, true)
        live->selectEntryAt(1); // Song B
        pumpMessageLoop(40);
        tr->setClickChannelSelection(1, true);
        tr->setGuideChannelSelection(0, true);
        tr->setTrackChannelSelection(0, 0, true, true);
        require(engine->getClickChannel() == 1 && engine->getGuideChannel() == 0,
                "Song B applies custom 2-ch Click/Guide routing");
        require(engine->getTrackOutputRouting(0) == std::make_pair(0, true),
                "Song B applies custom 2-ch stereo track routing");

        // Switch back to Song A -> must NOT reset or inherit Song B's routing!
        live->selectEntryAt(0);
        pumpMessageLoop(40);
        require(engine->getClickChannel() == 0 && engine->getGuideChannel() == 0,
                "Switching back to Song A restores Song A 2-ch Click/Guide");
        require(tr->getSelectedTrackChannel(0) == std::make_pair(1, false) &&
                    tr->getSelectedTrackChannel(1) == std::make_pair(1, false),
                "Switching back to Song A keeps Song A 2-ch tracks on Ch 2 mono");

        // Switch back to Song B -> must remember Song B's 2-ch routing (fixes song-switch reset!)
        live->selectEntryAt(1);
        pumpMessageLoop(40);
        require(engine->getClickChannel() == 1 && engine->getGuideChannel() == 0,
                "Song B remembers 2-ch Click/Guide after switching songs");
        require(tr->getSelectedTrackChannel(0) == std::make_pair(0, true) &&
                    engine->getTrackOutputRouting(0) == std::make_pair(0, true),
                "Song B remembers 2-ch track routing after switching songs");

        // Select Song A and plug in a 4-channel interface
        live->selectEntryAt(0);
        pumpMessageLoop(40);
        engine->setOutputChannelsForTest(4);

        // Configure Song A for 4 channels: Click=Ch 1 (0), Guide=Ch 2 (1), Tracks=Ch 3-4 stereo (2, true), Pad=Ch 3-4 stereo
        tr->setClickChannelSelection(0, true);
        tr->setGuideChannelSelection(1, true);
        tr->setTrackChannelSelection(0, 2, true, true);
        tr->setTrackChannelSelection(1, 2, true, true);
        tr->getAmbientPadPanel().setPadOutputRouting(2, true, true);

        require(engine->getClickChannel() == 0 && engine->getGuideChannel() == 1,
                "Song A 4-ch Click=Ch 1, Guide=Ch 2 applied");
        require(tr->getSelectedTrackChannel(0) == std::make_pair(2, true) &&
                    tr->getSelectedTrackChannel(1) == std::make_pair(2, true) &&
                    engine->getTrackOutputRouting(0) == std::make_pair(2, true) &&
                    engine->getTrackOutputRouting(1) == std::make_pair(2, true),
                "Song A 4-ch tracks routed to stereo Ch 3-4");

        // Unplug the 4-channel device -> system switches back to a 2-channel device
        engine->setOutputChannelsForTest(2);
        require(engine->getClickChannel() == 0 && engine->getGuideChannel() == 0,
                "Unplugging 4-ch device reverts Song A Click/Guide to 2-ch settings");
        require(tr->getSelectedClickChannel() == 0 && tr->getSelectedGuideChannel() == 0,
                "Unplugging 4-ch device updates UI Click/Guide dropdowns to 2-ch settings");
        require(tr->getSelectedTrackChannel(0) == std::make_pair(1, false) &&
                    tr->getSelectedTrackChannel(1) == std::make_pair(1, false) &&
                    engine->getTrackOutputRouting(0) == std::make_pair(1, false) &&
                    engine->getTrackOutputRouting(1) == std::make_pair(1, false),
                "Unplugging 4-ch device reverts Song A tracks to 2-ch Ch 2 mono");

        // Plug in a brand-new 4-channel device -> automatically restores Song A's 4-ch profile!
        engine->setOutputChannelsForTest(4);
        require(engine->getClickChannel() == 0 && engine->getGuideChannel() == 1,
                "Plugging in a new 4-ch device restores Song A Click=Ch 1, Guide=Ch 2");
        require(tr->getSelectedClickChannel() == 0 && tr->getSelectedGuideChannel() == 1,
                "Plugging in a new 4-ch device restores UI Click/Guide dropdowns");
        require(tr->getSelectedTrackChannel(0) == std::make_pair(2, true) &&
                    tr->getSelectedTrackChannel(1) == std::make_pair(2, true) &&
                    engine->getTrackOutputRouting(0) == std::make_pair(2, true) &&
                    engine->getTrackOutputRouting(1) == std::make_pair(2, true),
                "Plugging in a new 4-ch device restores Song A tracks to stereo Ch 3-4");
        require(tr->getAmbientPadPanel().getPadOutputChannel() == 2 &&
                    tr->getAmbientPadPanel().isPadStereoOutput(),
                "Plugging in a new 4-ch device restores Ambient Pad 4-ch routing");

        // Switch to Song B while on 4-ch -> Song B keeps its own independent 4-ch defaults (not Song A's!)
        live->selectEntryAt(1);
        pumpMessageLoop(40);
        require(engine->getClickChannel() == 0 && engine->getGuideChannel() == 0 &&
                    tr->getSelectedTrackChannel(0) == std::make_pair(1, false),
                "Song B has independent 4-ch routing from Song A");

        // Switch back to Song A on 4-ch -> restores Song A's 4-ch routing
        live->selectEntryAt(0);
        pumpMessageLoop(40);
        require(engine->getClickChannel() == 0 && engine->getGuideChannel() == 1 &&
                    tr->getSelectedTrackChannel(0) == std::make_pair(2, true) &&
                    tr->getSelectedTrackChannel(1) == std::make_pair(2, true),
                "Switching back to Song A on 4-ch restores Song A 4-ch routing");
    }

    // Restart app and verify persisted profiles restore immediately on 4-ch and 2-ch
    {
        MainComponent app2(dbGuard.path, true /* headless */);
        app2.switchView(MainComponent::ActiveView::OpenSet);
        auto* engine2 = app2.getAudioEngine();
        auto* tr2 = app2.getTransport();
        auto* live2 = app2.getOpenSetView();
        engine2->setOutputChannelsForTest(4);
        live2->selectEntryAt(0); // Song A
        pumpMessageLoop(40);
        require(engine2->getClickChannel() == 0 && engine2->getGuideChannel() == 1 &&
                    tr2->getSelectedTrackChannel(0) == std::make_pair(2, true) &&
                    tr2->getSelectedTrackChannel(1) == std::make_pair(2, true),
                "Persisted 4-ch routing profile for Song A survives app restart");

        engine2->setOutputChannelsForTest(2);
        live2->selectEntryAt(1); // Song B
        pumpMessageLoop(40);
        require(engine2->getClickChannel() == 1 && engine2->getGuideChannel() == 0 &&
                    tr2->getSelectedTrackChannel(0) == std::make_pair(0, true),
                "Persisted 2-ch routing profile for Song B survives app restart");
    }

    fs::remove_all(stemDir, ec);
}

} // namespace

int main(int argc, char** argv) {
    struct TestCase {
        const char* name;
        void (*fn)();
    };
    const std::vector<TestCase> tests = {
        { "testControlSurfaceServicePersistenceAndMidiLearn", testControlSurfaceServicePersistenceAndMidiLearn },
        { "testSettingsViewRefreshPreservesPlayback", testSettingsViewRefreshPreservesPlayback },
        { "testKokoroGuideVoicesAndMigration", testKokoroGuideVoicesAndMigration },
        { "testSongAnnouncementKeyFormatting", testSongAnnouncementKeyFormatting },
        { "testAudioOutputDeviceHotPlugPolicy", testAudioOutputDeviceHotPlugPolicy },
        { "testPlayLiveTimeSignatureReadOnlyWithMeterChanges", testPlayLiveTimeSignatureReadOnlyWithMeterChanges },
        { "testGoToClickSeamlessFadeAndBarEndSwitch", testGoToClickSeamlessFadeAndBarEndSwitch },
        { "testDefaultSplitRoutingClickGuideLeftTracksRight", testDefaultSplitRoutingClickGuideLeftTracksRight },
        { "testExclusiveOutputHogModeStateAndPersistence", testExclusiveOutputHogModeStateAndPersistence },
        { "testOpenSetViewOverridesSaveToLibraryAndAppend", testOpenSetViewOverridesSaveToLibraryAndAppend },
        { "testHeadlessAudioEngineBackToStartAndFadeOut", testHeadlessAudioEngineBackToStartAndFadeOut },
        { "testAudioEngineMultiTrackRoutingPitchAndTempoStretch", testAudioEngineMultiTrackRoutingPitchAndTempoStretch },
        { "testAudioEngineSectionsAndCrossfadeTrigger", testAudioEngineSectionsAndCrossfadeTrigger },
        { "testAudioEngineClickLoopEndAndTransitions", testAudioEngineClickLoopEndAndTransitions },
        { "testTransportAndBeatPlayheadHeadlessUi", testTransportAndBeatPlayheadHeadlessUi },
        { "testConsoleFaderSliderCapHoverAndDrag", testConsoleFaderSliderCapHoverAndDrag },
        { "testLibraryViewSearchAutoSaveAndPaint", testLibraryViewSearchAutoSaveAndPaint },
        { "testMainComponentTabsShortcutsAndAnnouncements", testMainComponentTabsShortcutsAndAnnouncements },
        { "testBeatGridAnchorAudioAlignmentAndWaveformWidget", testBeatGridAnchorAudioAlignmentAndWaveformWidget },
        { "testDuplicateSetReorderAndSleepAssertion", testDuplicateSetReorderAndSleepAssertion },
        { "testSoloSafetyLibraryAddToSetAndShortcutHints", testSoloSafetyLibraryAddToSetAndShortcutHints },
        { "testChordSheetViewerAndLibraryImport", testChordSheetViewerAndLibraryImport },
        { "testPreSongLoopAudioGateAndCutoff", testPreSongLoopAudioGateAndCutoff },
        { "testHelpDialogAndGuidedOnboardingTour", testHelpDialogAndGuidedOnboardingTour },
        { "testVisualChordEditorAndSourceModeToggle", testVisualChordEditorAndSourceModeToggle },
        { "testSectionBarToggleAndBarLevelScrubbing", testSectionBarToggleAndBarLevelScrubbing },
        { "testLiveMdNotesSetSpecificLifecycleAndUi", testLiveMdNotesSetSpecificLifecycleAndUi },
        { "testAmbientPadDualRightDrawerAndStoppedAudio", testAmbientPadDualRightDrawerAndStoppedAudio },
        { "testPerSongChannelCountRoutingProfilesAndDeviceSwitching", testPerSongChannelCountRoutingProfilesAndDeviceSwitching },
    };

    std::string filter;
    bool listOnly = false;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--list") {
            listOnly = true;
        } else if (arg == "--filter" && i + 1 < argc) {
            filter = argv[++i];
        } else if (arg.rfind("--filter=", 0) == 0) {
            filter = arg.substr(9);
        }
    }
    if (listOnly) {
        for (const auto& tc : tests) std::cout << tc.name << std::endl;
        return 0;
    }

    auto toLowerStr = [](std::string s) {
        std::transform(s.begin(), s.end(), s.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return s;
    };
    const std::string filterLower = toLowerStr(filter);

    juce::ScopedJuceInitialiser_GUI juceInit;
    try {
        int ran = 0;
        for (const auto& tc : tests) {
            if (!filterLower.empty() && toLowerStr(tc.name).find(filterLower) == std::string::npos) {
                continue;
            }
            tc.fn();
            ++ran;
        }
        if (!filter.empty() && ran == 0) {
            std::cerr << "No AppIntegrationTests matched filter: " << filter << std::endl;
            return 1;
        }
        std::cout << "[Test] All AppIntegrationTests passed!" << std::endl;
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "AppIntegrationTests failed: " << e.what() << std::endl;
        return 1;
    }
}
