#include "AppIntegrationTestHelpers.h"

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

