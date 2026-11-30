#include <juce_gui_basics/juce_gui_basics.h>
#include <juce_events/juce_events.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include "../Common/AppTheme.h"
#include "../MainComponent.h"
#include "../Database/DatabaseService.h"
#include "../Audio/AudioEngine.h"
#include "../Services/ControlSurfaceService.h"
#include "../UI/Views/LibraryView.h"
#include "../UI/Views/OpenSetView.h"
#include "../UI/Views/SettingsView.h"
#include "../UI/Widgets/AnchorWaveformComponent.h"
#include "../UI/Widgets/BeatPlayheadComponent.h"
#include "../UI/Widgets/OutputMeterComponent.h"
#include "../UI/Widgets/TransportComponent.h"
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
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

    // 1. Entry 0 ("Just click"): live BPM/Key/Sig override enables Save-to-Library, saving updates Library & clears overrides
    openSetView.applySongParameters(74, "F", "6/8");
    require(openSetView.getSaveToLibraryState().first, "Save-to-Library enabled after Just-click live edit");
    require(lastSaveEnabled.has_value() && *lastSaveEnabled, "onSaveLibraryStateChanged notified true");

    require(openSetView.saveCurrentSongChangesToLibrary(), "saveCurrentSongChangesToLibrary succeeds for Just click");
    require(!openSetView.getSaveToLibraryState().first, "Save-to-Library disabled again after saving");

    auto reloadedSongA = db.loadSong(*songA.id);
    require(reloadedSongA.has_value() && reloadedSongA->tempo == 74 && reloadedSongA->key == "F" &&
                reloadedSongA->timeSignature == "6/8",
            "Song A base params persisted to Library");
    auto reloadedSetAfter0 = db.loadSetlist(*set.id);
    require(reloadedSetAfter0.has_value() && !reloadedSetAfter0->entries[0].overrideTempo.has_value() &&
                !reloadedSetAfter0->entries[0].overrideKey.has_value() &&
                !reloadedSetAfter0->entries[0].overrideTimeSignature.has_value(),
            "Entry 0 setlist overrides cleared after Save-to-Library");

    // 2. Entry 1 (Trackless arrangement): live edit saves to arrangement while preserving sections
    openSetView.selectNextSong();
    require(openSetView.getSelectedEntryIndex() == 1, "selected entry 1 (trackless arrangement)");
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

    // 1. Pre-play select Chorus (index 2, starts at bar 6) -> plays 1-bar muted count-in at bar 5, then enters Chorus at bar 6
    engine.selectOrQueueSection(2);
    require(engine.getSelectedStartSectionIndex() == 2, "pre-play start section set to Chorus");
    engine.play();
    require(engine.isInSectionStartCountIn(), "starts in 1-bar section start count-in");

    std::vector<float> peaks;
    // First 0.9 bar (79,380 samples) inside bar 5 count-in: tracks must be muted
    renderMultiChannelBlocks(engine, 2, 79380, peaks);
    require(peaks[0] < 1e-4f, "tracks muted during 1-bar section start count-in");
    require(engine.isInSectionStartCountIn(), "still inside section start count-in");

    // Advance 0.3 bar across bar 6 boundary -> count-in ends and Chorus audio enters
    renderMultiChannelBlocks(engine, 2, 26460, peaks);
    require(!engine.isInSectionStartCountIn(), "section start count-in cleared at bar 6");
    require(peaks[0] > 0.1f, "Chorus track audio enters cleanly at bar 6");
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
        transport.syncArrangements({ arr }, 42, false, 68, "E", "4/4", true, false, 0.8f, 0.5f);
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
        transport.syncArrangements({ arr }, std::nullopt, true, 68, "E", "4/4", false, false, 1.0f, 1.0f);
        transport.resized();
        {
            juce::Image img(juce::Image::ARGB, 900, 620, true);
            juce::Graphics g(img);
            transport.paintEntireComponent(g, false);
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

} // namespace

int main() {
    juce::ScopedJuceInitialiser_GUI juceInit;
    try {
        testControlSurfaceServicePersistenceAndMidiLearn();
        testSettingsViewRefreshPreservesPlayback();
        testOpenSetViewOverridesSaveToLibraryAndAppend();
        testHeadlessAudioEngineBackToStartAndFadeOut();
        testAudioEngineMultiTrackRoutingPitchAndTempoStretch();
        testAudioEngineSectionsAndCrossfadeTrigger();
        testAudioEngineClickLoopEndAndTransitions();
        testTransportAndBeatPlayheadHeadlessUi();
        testLibraryViewSearchAutoSaveAndPaint();
        testMainComponentTabsShortcutsAndAnnouncements();
        testBeatGridAnchorAudioAlignmentAndWaveformWidget();
        std::cout << "[Test] All AppIntegrationTests passed!" << std::endl;
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "AppIntegrationTests failed: " << e.what() << std::endl;
        return 1;
    }
}
