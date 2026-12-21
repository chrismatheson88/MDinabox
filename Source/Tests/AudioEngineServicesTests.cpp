#include <juce_core/juce_core.h>
#include <juce_audio_basics/juce_audio_basics.h>
#include "../Audio/Metronome.h"
#include "../Audio/StreamingAudioTrack.h"
#include "../Audio/MidiTempoImporter.h"
#include "../Audio/PitchShiftUtils.h"
#include "../Audio/SectionJumpUtils.h"
#include "../Audio/SoftLimiter.h"
#include "../Audio/AmbientPadSynth.h"
#include "../Services/PadPackService.h"
#include "../Audio/TapTempoUtils.h"
#include "../Audio/BpmDetector.h"
#include "../Common/QrCodeGenerator.h"
#include "../Models/AvailableSections.h"
#include "../Models/ChordProParser.h"
#include "../Models/MidiBinding.h"
#include "../Database/DatabaseService.h"
#include "../Services/AudioAttachmentService.h"
#include "../Services/ChordProService.h"
#include "../Services/LibraryBackupService.h"
#include "../Services/MidiOutputService.h"
#include "../Services/StageDisplayServer.h"
#include "../Services/YouTubeStemService.h"
#include <signalsmith-stretch.h>
#include <cassert>
#include <condition_variable>
#include <fstream>
#include <iostream>
#include <cmath>
#include <mutex>

void testSongStorageDirNaming() {
    std::cout << "[Test] Song storage directory naming..." << std::endl;
    auto dir1 = tracks::AudioAttachmentService::getSongStorageDir(4, "House of the Lord");
    assert(dir1.filename().string() == "4_House_of_the_Lord");

    auto dir2 = tracks::AudioAttachmentService::getSongStorageDir(12, "  10,000 Reasons / (Bless the Lord)! ");
    assert(dir2.filename().string() == "12_10_000_Reasons_Bless_the_Lord");

    auto dir3 = tracks::AudioAttachmentService::getSongStorageDir(7, "");
    assert(dir3.filename().string() == "7");

    auto arrDir = tracks::AudioAttachmentService::getArrangementStorageDir(4, "House of the Lord", 2, "Quiet Final Chorus");
    assert(arrDir.parent_path().filename().string() == "4_House_of_the_Lord");
    assert(arrDir.filename().string() == "2_Quiet_Final_Chorus");

    // Verify FLAC and M4A support in AudioAttachmentService (including reading real M4A asset if present)
    assert(tracks::AudioAttachmentService::isSupportedAudioExtension(".wav"));
    assert(tracks::AudioAttachmentService::isSupportedAudioExtension(".flac"));
    assert(tracks::AudioAttachmentService::isSupportedAudioExtension(".FLAC"));
    assert(tracks::AudioAttachmentService::isSupportedAudioExtension(".mp3"));
    assert(tracks::AudioAttachmentService::isSupportedAudioExtension(".m4a"));
    assert(tracks::AudioAttachmentService::isSupportedAudioExtension(".M4A"));
    assert(!tracks::AudioAttachmentService::isSupportedAudioExtension(".txt"));

    auto guideDir = tracks::AudioAttachmentService::getProjectRoot() / "assets" / "guide" / "af_heart";
    if (!std::filesystem::exists(guideDir)) {
        throw std::runtime_error("Preloaded Kokoro guide pack assets/guide/af_heart is missing");
    }
    {
        std::cout << "[Test] Inspecting preloaded Kokoro guide WAV files in assets/guide/af_heart..." << std::endl;
        auto insp = tracks::AudioAttachmentService::inspectAudioDirectory(guideDir.string());
        if (insp.error.has_value()) {
            throw std::runtime_error("Failed to inspect assets/guide/af_heart: " + *insp.error);
        }
        if (insp.tracks.empty() || insp.tracks[0].numChannels != 1) {
            throw std::runtime_error("Expected mono WAV cues in assets/guide/af_heart");
        }

        // Verify AvailableSections covers "Pre Song", "Count", and every preloaded section cue file
        if (!tracks::isAvailableSectionName("Pre Song") || !tracks::isAvailableSectionName("pre song")
            || !tracks::isAvailableSectionName("Count") || !tracks::isAvailableSectionName("count")
            || tracks::isAvailableSectionName("Nonexistent Custom Section")) {
            throw std::runtime_error("AvailableSections core names check failed");
        }
        int sectionCueFiles = 0;
        int countCueFiles = 0;
        for (const auto& entry : std::filesystem::directory_iterator(guideDir)) {
            if (!entry.is_regular_file()) continue;
            std::string stem = entry.path().stem().string();
            if (stem.find("count-") == 0) {
                ++countCueFiles;
            } else if (stem.find("section-") != std::string::npos) {
                auto dash = stem.rfind('-');
                std::string secName = (dash != std::string::npos) ? stem.substr(dash + 1) : stem;
                if (!tracks::isAvailableSectionName(secName)) {
                    throw std::runtime_error("Unexpected section cue file in assets/guide/af_heart: " + stem);
                }
                ++sectionCueFiles;
            }
        }
        if (countCueFiles != 12) {
            throw std::runtime_error("Expected 12 count-in cues in assets/guide/af_heart, found " + std::to_string(countCueFiles));
        }
        if (static_cast<int>(tracks::getAvailableSections().size()) != sectionCueFiles + 2) {
            throw std::runtime_error("Preloaded section cue count mismatch with AvailableSections");
        }

        // Verify filterAvailableSections prefix ranking & multi-token filtering
        if (tracks::findCanonicalSectionName("pre song") != "Pre Song"
            || tracks::findCanonicalSectionName("pre-chorus 2") != "Pre Chorus 2"
            || tracks::findCanonicalSectionName("count") != "Count") {
            throw std::runtime_error("findCanonicalSectionName check failed");
        }
        auto chFiltered = tracks::filterAvailableSections("ch");
        if (chFiltered.empty() || chFiltered[0] != "Chorus") {
            throw std::runtime_error("filterAvailableSections('ch') check failed");
        }
        auto vamp1Filtered = tracks::filterAvailableSections("vamp 1");
        if (vamp1Filtered.empty() || !tracks::filterAvailableSections("zzzzzz").empty()) {
            throw std::runtime_error("filterAvailableSections('vamp 1') check failed");
        }
    }

    // Verify restructured click packs have accent, quarter, eighth, and sixteenth audio files
    auto clicksRoot = tracks::AudioAttachmentService::getProjectRoot() / "assets" / "clicks";
    for (const auto& packName : { "tone", "Blip", "Classic" }) {
        auto packDir = clicksRoot / packName;
        if (std::filesystem::exists(packDir)) {
            auto insp = tracks::AudioAttachmentService::inspectAudioDirectory(packDir.string());
            assert(!insp.error.has_value());
            assert(insp.tracks.size() == 4);
        }
    }
}


void testLibraryBackupAndImportRoundTrip() {
    std::cout << "[Test] Library Backup Export & Import Round-Trip..." << std::endl;
    namespace fs = std::filesystem;
    auto require = [](bool cond, const char* msg) {
        if (!cond) throw std::runtime_error(msg);
    };

    auto baseTmp = fs::temp_directory_path() / "tracks_backup_unit_test";
    std::error_code ec;
    fs::remove_all(baseTmp, ec);
    fs::create_directories(baseTmp);

    auto rootA = baseTmp / "machineA";
    auto rootB = baseTmp / "machineB";
    auto tracksA = rootA / "audio_tracks";
    auto tracksB = rootB / "audio_tracks";
    fs::create_directories(tracksA / "1_Test_Song" / "1_Main" / "tracks");
    fs::create_directories(rootB);

    // Create a mock audio file under machineA/audio_tracks/...
    auto stemPathA = tracksA / "1_Test_Song" / "1_Main" / "tracks" / "Keys.wav";
    const std::string stemBytes = "RIFF_MOCK_AUDIO_PAYLOAD_1234567890";
    {
        std::ofstream ofs(stemPathA, std::ios::binary);
        ofs << stemBytes;
    }

    auto zipFile = baseTmp / "test_library_backup.zip";
    {
        tracks::DatabaseService dbA((rootA / "song_library.sqlite3").string());
        tracks::Song song;
        song.title = "Test Song";
        song.artist = "Test Band";
        song.tempo = 124;
        song.key = "G";
        song.timeSignature = "4/4";

        tracks::SongArrangement arr;
        arr.name = "Main";
        arr.tempo = 124;
        arr.key = "G";
        arr.timeSignature = "4/4";
        arr.clickEighths = true;
        tracks::SongTrack trk;
        trk.name = "Keys";
        trk.filePath = fs::absolute(stemPathA).string();
        trk.outputChannel = 2;
        trk.stereoOutput = true;
        trk.gain = 0.75f;
        arr.tracks.push_back(trk);
        arr.sections.push_back({ std::nullopt, "Intro", 4, 0 });
        arr.sections.push_back({ std::nullopt, "Chorus 1", 8, 1 });
        song.arrangements.push_back(arr);

        auto savedSong = dbA.saveSong(song);
        assert(savedSong.id.has_value());

        tracks::Setlist sl;
        sl.name = "Sunday Morning";
        sl.setDate = "2026-12-01";
        tracks::SetlistEntry entry;
        entry.songId = *savedSong.id;
        entry.orderIndex = 0;
        entry.overrideTempo = 128;
        entry.overrideKey = "A";
        sl.entries.push_back(entry);
        dbA.saveSetlist(sl);
        dbA.setAppSetting("audio.click_pack", "Classic");

        auto expRes = tracks::LibraryBackupService::exportBackup(dbA, zipFile.string(), tracksA);
        assert(expRes.success);
        assert(expRes.songCount == 1);
        assert(expRes.setlistCount == 1);
        assert(expRes.audioFileCount == 1);
        assert(fs::exists(zipFile));
    }

    // Import into a completely separate directory (machineB) and verify full restore + path remapping
    {
        tracks::DatabaseService dbB((rootB / "song_library.sqlite3").string());
        bool beforeReplaceCalled = false;
        auto impRes = tracks::LibraryBackupService::importBackup(
            dbB,
            zipFile.string(),
            tracksB,
            [&]() { beforeReplaceCalled = true; });
        require(impRes.success, "import of MDinabox backup zip succeeded");
        require(beforeReplaceCalled, "onBeforeReplace callback fired");
        require(impRes.songCount == 1, "imported songCount == 1");
        require(impRes.setlistCount == 1, "imported setlistCount == 1");
        require(impRes.audioFileCount == 1, "imported audioFileCount == 1");

        auto songs = dbB.listSongs();
        require(songs.size() == 1, "restored 1 song");
        require(songs[0].title == "Test Song", "restored song title");
        require(songs[0].arrangements.size() == 1, "restored 1 arrangement");
        require(songs[0].arrangements[0].clickEighths == true, "restored clickEighths");
        require(songs[0].arrangements[0].sections.size() == 2, "restored 2 sections");
        require(songs[0].arrangements[0].tracks.size() == 1, "restored 1 track");

        const std::string restoredPath = songs[0].arrangements[0].tracks[0].filePath;
        require(restoredPath == "1_Test_Song/1_Main/tracks/Keys.wav", "restored relative track path");
        const fs::path resolvedRestored = tracksB / restoredPath;
        require(fs::exists(resolvedRestored), "restored audio file exists under audio_tracks");
        std::ifstream ifs(resolvedRestored, std::ios::binary);
        std::string restoredBytes((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
        require(restoredBytes == stemBytes, "restored audio bytes match");

        auto setlists = dbB.listSetlists();
        require(setlists.size() == 1, "restored 1 setlist");
        require(setlists[0].name == "Sunday Morning", "restored setlist name");
        auto loadedSet = dbB.loadSetlist(*setlists[0].id);
        require(loadedSet.has_value() && loadedSet->entries.size() == 1, "restored setlist entry");
        require(loadedSet->entries[0].overrideTempo.value_or(0) == 128, "restored override tempo");
        require(loadedSet->entries[0].overrideKey.value_or("") == "A", "restored override key");
        require(dbB.getAppSetting("audio.click_pack") == "Classic", "restored click pack setting");

        // Verify importing an invalid file fails cleanly without wiping existing library
        auto badZip = baseTmp / "not_a_backup.zip";
        {
            std::ofstream ofs(badZip);
            ofs << "invalid zip bytes";
        }
        auto badRes = tracks::LibraryBackupService::importBackup(dbB, badZip.string(), tracksB);
        require(!badRes.success, "invalid zip fails cleanly");
        require(dbB.listSongs().size() == 1, "existing library intact after failed import");

        // Verify legacy Tracks backup archive (tracks_library.sqlite3 + uploaded_tracks/) imports cleanly
        auto legacyZip = baseTmp / "legacy_tracks_backup.zip";
        auto legacySnap = baseTmp / "legacy_snap.sqlite3";
        dbB.exportSnapshotToFile(legacySnap.string());
        {
            juce::ZipFile::Builder legacyBuilder;
            legacyBuilder.addFile(juce::File(legacySnap.string()), 6, "tracks_library.sqlite3");
            legacyBuilder.addFile(juce::File(stemPathA.string()), 0, "uploaded_tracks/1_Test_Song/1_Main/tracks/Keys.wav");
            juce::FileOutputStream out(juce::File(legacyZip.string()));
            require(out.openedOk() && legacyBuilder.writeToStream(out, nullptr), "built synthetic legacy backup zip");
        }
        auto rootC = baseTmp / "machineC";
        auto tracksC = rootC / "audio_tracks";
        fs::create_directories(rootC);
        tracks::DatabaseService dbC((rootC / "song_library.sqlite3").string());
        auto legImp = tracks::LibraryBackupService::importBackup(dbC, legacyZip.string(), tracksC);
        require(legImp.success && legImp.songCount == 1 && legImp.audioFileCount == 1,
                "legacy Tracks backup zip imports cleanly into MDinabox");
        require(fs::exists(tracksC / "1_Test_Song" / "1_Main" / "tracks" / "Keys.wav"),
                "legacy uploaded_tracks audio extracted into audio_tracks");

        // Verify DatabaseService::migrateLegacyDatabaseFile checkpoints WAL and renames cleanly
        auto migDir = baseTmp / "mig_test";
        fs::create_directories(migDir);
        const fs::path oldDb = migDir / "tracks_library.sqlite3";
        const fs::path newDb = migDir / "song_library.sqlite3";
        {
            tracks::DatabaseService legacyDb(oldDb.string());
            tracks::Song s;
            s.title = "Legacy Migrated Song";
            legacyDb.saveSong(s);
        }
        const bool migrated = tracks::DatabaseService::migrateLegacyDatabaseFile(oldDb.string(), newDb.string());
        require(migrated && fs::exists(newDb) && !fs::exists(oldDb),
                "migrateLegacyDatabaseFile renames tracks_library.sqlite3 to song_library.sqlite3");
        {
            tracks::DatabaseService migratedDb(newDb.string());
            auto migSongs = migratedDb.listSongs();
            require(migSongs.size() == 1 && migSongs[0].title == "Legacy Migrated Song",
                    "migrated database retains all WAL-committed songs");
        }
    }

    fs::remove_all(baseTmp, ec);
}


void testTempoMapAndMidiImport() {
    std::cout << "[Test] TempoMap Automation, Ritardando Click Timing & MIDI Import..." << std::endl;

    // 1. Exact closed-form ramp math and round-trip invertibility
    tracks::TempoPoint slowDown;
    slowDown.bar = 3;      // Audio Bar 3 (timeline Bar 5 when prependedCountBars = 2)
    slowDown.beat = 1.0;
    slowDown.bpm = 60.0;
    slowDown.rampBars = 2.0; // Ramp 120 -> 60 BPM over 2 bars (8 beats)

    tracks::TempoMap map;
    map.rebuild(44100.0, 120.0, 1.0, "4/4", 2, { slowDown });
    assert(map.hasTempoAutomation());

    // Timeline bars 0..4 (16 beats) at constant 120 BPM => 8.0 seconds exactly
    assert(std::abs(map.pulseToSeconds(16.0) - 8.0) < 1e-9);

    // Ramp from pulse 16 to pulse 24 (8 beats, 120 -> 60 BPM):
    // Exact duration = 60 * 8 / (60 - 120) * ln(60 / 120) = 8 * ln(2) seconds
    const double expectedRampSec = 8.0 * std::log(2.0);
    assert(std::abs((map.pulseToSeconds(24.0) - 8.0) - expectedRampSec) < 1e-9);

    // Post-ramp bar (pulse 24 -> 28, 4 beats at 60 BPM => 4.0 seconds)
    assert(std::abs((map.pulseToSeconds(28.0) - map.pulseToSeconds(24.0)) - 4.0) < 1e-9);

    // Round-trip frame -> pulse -> frame across constant, ramp, and post-ramp regions
    for (double p : { 0.0, 4.0, 16.0, 18.5, 21.25, 24.0, 27.5 }) {
        int64_t f = map.pulseToFrame(p);
        double backP = map.frameToPulse(f);
        assert(std::abs(backP - p) < 1e-4);
    }

    // 2. Global tempoScale (e.g. -6 BPM playback override on 120 BPM = 0.95x):
    // Every frame position must scale by exactly 1 / 0.95 everywhere on the timeline!
    tracks::TempoMap scaledMap;
    scaledMap.rebuild(44100.0, 120.0, 114.0 / 120.0, "4/4", 2, { slowDown });
    for (double p : { 8.0, 16.0, 20.0, 24.0, 32.0 }) {
        double origF = map.pulseToFrameDouble(p);
        double scaledF = scaledMap.pulseToFrameDouble(p);
        assert(std::abs(scaledF * (114.0 / 120.0) - origF) < 1e-6);
    }

    // 3. Compound 6/8 tempo map (60 BPM dotted-quarter = 3 eighth pulses per second)
    tracks::TempoMap map68;
    map68.rebuild(44100.0, 60.0, 1.0, "6/8", 0, {});
    assert(map68.isCompound());
    assert(map68.getPulseCountPerBar() == 6);
    assert(std::abs(map68.pulseToSeconds(6.0) - 2.0) < 1e-9);

    // 4. Metronome click impulse rendering across a ritardando (120 -> 60 BPM over 2 bars starting Audio Bar 2)
    tracks::Metronome met;
    met.prepare(44100.0);
    met.setTimeSignature("4/4");
    met.setTempo(120);
    met.setClickChannel(0);
    met.setClickGain(1.0f);
    met.setGuideGain(0.0f);
    met.setUseSectionCountIn(true);
    met.setSections({ { std::nullopt, "Count", 1, 0 }, { std::nullopt, "Outro", 4, 1 } });

    juce::AudioBuffer<float> clickImpulse(1, 4);
    clickImpulse.clear();
    clickImpulse.setSample(0, 0, 1.0f);
    met.loadClickSamples(clickImpulse, clickImpulse);

    tracks::TempoPoint rit;
    rit.bar = 2; // Start slowing on Audio Bar 2 (timeline bar 2 since 1-bar Count prepends 1 bar for 2-bar count-in)
    rit.beat = 1.0;
    rit.bpm = 60.0;
    rit.rampBars = 2.0;
    met.setTempoMap(120, { rit });
    met.reset();

    // Render 6 bars (timeline bars 0..6) and collect every click frame
    const int64_t totalFrames = met.getFrameForBar(6.0) + 1024;
    std::vector<int64_t> clickFrames;
    juce::AudioBuffer<float> block(1, 512);
    int64_t rendered = 0;
    while (rendered < totalFrames) {
        int n = static_cast<int>(std::min<int64_t>(512, totalFrames - rendered));
        block.clear();
        met.renderBlock(block, 0, n);
        for (int i = 0; i < n; ++i) {
            if (block.getSample(0, i) > 0.5f) {
                clickFrames.push_back(rendered + i);
            }
        }
        rendered += n;
    }

    assert(clickFrames.size() >= 24);
    // Bars 0..1 (beats 0..7): constant 120 BPM = 22050 samples per beat (2-bar count-in)
    for (int i = 0; i < 8; ++i) {
        int64_t dt = clickFrames[static_cast<size_t>(i + 1)] - clickFrames[static_cast<size_t>(i)];
        assert(std::abs(dt - 22050) <= 1);
    }
    // Bars 2..3 (beats 8..15): ritardando -> intervals strictly increase each beat
    int64_t prevDt = 22050;
    for (int i = 8; i < 16; ++i) {
        int64_t dt = clickFrames[static_cast<size_t>(i + 1)] - clickFrames[static_cast<size_t>(i)];
        assert(dt > prevDt);
        prevDt = dt;
    }
    // Bars 4..5 (beats 16..19): settled at 60 BPM = 44100 samples per beat
    for (int i = 16; i < 20; ++i) {
        int64_t dt = clickFrames[static_cast<size_t>(i + 1)] - clickFrames[static_cast<size_t>(i)];
        assert(std::abs(dt - 44100) <= 1);
    }

    // 5. MIDI Tempo Map parser test using synthetic Standard MIDI File (480 TPQ)
    juce::MidiFile midi;
    midi.setTicksPerQuarterNote(480);
    juce::MidiMessageSequence tempoTrack;
    tempoTrack.addEvent(juce::MidiMessage::tempoMetaEvent(500000), 0.0);               // Bar 1 Beat 1: 120 BPM
    tempoTrack.addEvent(juce::MidiMessage::tempoMetaEvent(600000), 480.0 * 4.0 * 4.0); // Bar 5 Beat 1: 100 BPM
    tempoTrack.addEvent(juce::MidiMessage::tempoMetaEvent(750000), 480.0 * (4.0 * 8.0 + 2.0)); // Bar 9 Beat 3: 80 BPM
    midi.addTrack(tempoTrack);

    auto midiRes = tracks::parseMidiTempoMap(midi, "4/4", 120);
    assert(midiRes.success);
    assert(midiRes.detectedBaseTempo.has_value() && *midiRes.detectedBaseTempo == 120);
    assert(midiRes.points.size() == 2);
    assert(midiRes.points[0].bar == 5 && std::abs(midiRes.points[0].beat - 1.0) < 1e-3 &&
           std::abs(midiRes.points[0].bpm - 100.0) < 1e-2);
    assert(midiRes.points[1].bar == 9 && std::abs(midiRes.points[1].beat - 3.0) < 1e-3 &&
           std::abs(midiRes.points[1].bpm - 80.0) < 1e-2);
}


void testMidiBindingSerializationAndMatching() {
    std::cout << "[Test] MIDI Binding Parsing, Serialization & Trigger Matching..." << std::endl;
    auto require = [](bool cond, const char* msg) {
        if (!cond) {
            throw std::runtime_error(std::string("MidiBinding test failed: ") + msg);
        }
    };

    // Control Change round-trip & momentary press/release handling (val >= 64 triggers, val < 64 ignored)
    tracks::MidiBinding ccBind{ tracks::MidiBindingType::ControlChange, 1, 64 };
    require(ccBind.serialize() == "cc:1:64", "cc serialize");
    auto ccParsed = tracks::MidiBinding::deserialize("cc:1:64");
    require(ccParsed.has_value() && *ccParsed == ccBind, "cc deserialize");
    require(ccBind.toDisplayString() == "Ch 1 CC 64", "cc display");
    require(ccBind.matches(juce::MidiMessage::controllerEvent(1, 64, 127)), "CC 127 matches");
    require(ccBind.matches(juce::MidiMessage::controllerEvent(1, 64, 64)), "CC 64 matches");
    require(!ccBind.matches(juce::MidiMessage::controllerEvent(1, 64, 0)), "CC release 0 ignored");
    require(!ccBind.matches(juce::MidiMessage::controllerEvent(2, 64, 127)), "wrong channel ignored");

    // Note On round-trip & velocity-0 / Note Off ignore
    tracks::MidiBinding noteBind{ tracks::MidiBindingType::NoteOn, 0, 60 }; // Any channel, C4
    require(noteBind.serialize() == "note:0:60", "note serialize");
    auto noteParsed = tracks::MidiBinding::deserialize("note:0:60");
    require(noteParsed.has_value() && *noteParsed == noteBind, "note deserialize");
    require(noteBind.toDisplayString() == "Any Note C4 (60)", "note display");
    require(noteBind.matches(juce::MidiMessage::noteOn(3, 60, static_cast<juce::uint8>(100))), "note on matches any ch");
    require(!noteBind.matches(juce::MidiMessage::noteOn(3, 60, static_cast<juce::uint8>(0))), "note on vel 0 ignored");
    require(!noteBind.matches(juce::MidiMessage::noteOff(3, 60)), "note off ignored");

    // Program Change round-trip
    tracks::MidiBinding pcBind{ tracks::MidiBindingType::ProgramChange, 16, 12 };
    require(pcBind.serialize() == "pc:16:12", "pc serialize");
    auto pcParsed = tracks::MidiBinding::deserialize("pc:16:12");
    require(pcParsed.has_value() && *pcParsed == pcBind, "pc deserialize");
    require(pcBind.matches(juce::MidiMessage::programChange(16, 12)), "pc matches");
    require(!pcBind.matches(juce::MidiMessage::programChange(16, 13)), "pc mismatch");

    // Invalid inputs deserialize cleanly to nullopt
    require(!tracks::MidiBinding::deserialize("").has_value(), "empty invalid");
    require(!tracks::MidiBinding::deserialize("bad:1:2").has_value(), "unknown type invalid");
    require(!tracks::MidiBinding::deserialize("cc:99:1").has_value(), "out-of-range channel invalid");

    // Keyboard shortcut serialization, Esc binding, case-insensitive letters & modifier matching
    auto escBind = tracks::KeyBinding::defaultForAction(tracks::ControlAction::Stop);
    require(escBind.toDisplayString() == "Esc", "default Stop is Esc");
    auto escRoundTrip = tracks::KeyBinding::deserialize(escBind.serialize());
    require(escRoundTrip.has_value() && *escRoundTrip == escBind, "Esc round-trip");
    require(escBind.matches(juce::KeyPress(juce::KeyPress::escapeKey)), "Esc matches");

    auto fadeBind = tracks::KeyBinding::defaultForAction(tracks::ControlAction::FadeOutStop);
    require(fadeBind.toDisplayString() == "F", "default FadeOut is F");
    require(fadeBind.matches(juce::KeyPress('f')), "lowercase f matches F");
    require(!fadeBind.matches(juce::KeyPress('f', juce::ModifierKeys::commandModifier, 0)), "Cmd+F does not match plain F");

    tracks::KeyBinding shiftUp{ juce::KeyPress::upKey, tracks::KeyBinding::kModShift };
    require(shiftUp.toDisplayString() == "Shift+Up", "Shift+Up display");
    auto shiftUpRt = tracks::KeyBinding::deserialize(shiftUp.serialize());
    require(shiftUpRt.has_value() && *shiftUpRt == shiftUp, "Shift+Up round-trip");
    require(shiftUp.matches(juce::KeyPress(juce::KeyPress::upKey, juce::ModifierKeys::shiftModifier, 0)), "Shift+Up matches");
    require(!shiftUp.matches(juce::KeyPress(juce::KeyPress::upKey)), "plain Up does not match Shift+Up");
    require(!tracks::KeyBinding::deserialize("none").has_value(), "cleared shortcut deserializes to nullopt");
}


void testYouTubeStemServiceAndPitchExclusion() {
    std::cout << "[Test] YouTubeStemService URL/Protocol Parsing, Pitch Exclusion & End-to-End Local Extraction..." << std::endl;
    auto require = [](bool cond, const char* msg) {
        if (!cond) {
            throw std::runtime_error(std::string("YouTubeStemService test failed: ") + msg);
        }
    };

    // 1. URL validation
    require(tracks::YouTubeStemService::isValidYouTubeUrl("https://www.youtube.com/watch?v=dQw4w9WgXcQ"), "standard watch URL");
    require(tracks::YouTubeStemService::isValidYouTubeUrl("https://youtu.be/dQw4w9WgXcQ?t=10"), "short youtu.be URL");
    require(tracks::YouTubeStemService::isValidYouTubeUrl("https://music.youtube.com/watch?v=abc123&list=PL1"), "YouTube Music URL");
    require(tracks::YouTubeStemService::isValidYouTubeUrl("https://youtube.com/shorts/abc123"), "YouTube Shorts URL");
    require(!tracks::YouTubeStemService::isValidYouTubeUrl(""), "empty URL rejected");
    require(!tracks::YouTubeStemService::isValidYouTubeUrl("https://vimeo.com/123456"), "non-YouTube host rejected");
    require(!tracks::YouTubeStemService::isValidYouTubeUrl("https://youtube.com/watch"), "missing video id rejected");
    require(!tracks::YouTubeStemService::isValidYouTubeUrl("https://evil-youtube.com/watch?v=abc"), "spoofed domain rejected");

    // 2. Protocol line parser
    {
        auto ev = tracks::YouTubeStemService::parseProtocolLine("TITLE My Song - Live\n");
        require(ev.type == tracks::StemProtocolEvent::Type::Title && ev.text == "My Song - Live", "parse TITLE");
    }
    {
        auto ev = tracks::YouTubeStemService::parseProtocolLine("PROGRESS 67 Separating Drums & Instruments (50%)...");
        require(ev.type == tracks::StemProtocolEvent::Type::Progress && ev.percent == 67 &&
                ev.text == "Separating Drums & Instruments (50%)...", "parse PROGRESS");
    }
    {
        auto ev = tracks::YouTubeStemService::parseProtocolLine("DONE /tmp/stems_out");
        require(ev.type == tracks::StemProtocolEvent::Type::Done && ev.text == "/tmp/stems_out", "parse DONE");
    }
    {
        auto ev = tracks::YouTubeStemService::parseProtocolLine("ERR Download failed");
        require(ev.type == tracks::StemProtocolEvent::Type::Error && ev.text == "Download failed", "parse ERR");
    }

    // 3. Pitch-shift routing contract & expected stem lists for 4-stem and 6-stem modes
    require(tracks::shouldExcludeFromPitchShift("Drums"), "Drums.flac excluded from pitch shifting");
    require(!tracks::shouldExcludeFromPitchShift("Bass"), "Bass.flac included in pitch shifting");
    require(!tracks::shouldExcludeFromPitchShift("Guitar"), "Guitar.flac included in pitch shifting");
    require(!tracks::shouldExcludeFromPitchShift("Piano"), "Piano.flac included in pitch shifting");
    require(!tracks::shouldExcludeFromPitchShift("Other"), "Other.flac included in pitch shifting");
    require(!tracks::shouldExcludeFromPitchShift("Vocals"), "Vocals.flac included in pitch shifting");
    const auto fourStems = tracks::YouTubeStemService::getExpectedStemFilenames(tracks::StemSplitMode::FourStems);
    const auto sixStems = tracks::YouTubeStemService::getExpectedStemFilenames(tracks::StemSplitMode::SixStems);
    require(fourStems.size() == 4 && fourStems[0] == "Drums.flac" && fourStems[3] == "Vocals.flac",
            "4-stem mode expects 4 FLACs");
    require(sixStems.size() == 6 && sixStems[2] == "Guitar.flac" && sixStems[5] == "Vocals.flac",
            "6-stem mode expects 6 FLACs");

    // 4. Staging directory creation + cleanup
    namespace fs = std::filesystem;
    std::string stageDir = tracks::YouTubeStemService::createStagingDirectory();
    require(!stageDir.empty() && fs::exists(stageDir), "staging dir created");
    tracks::YouTubeStemService::cleanupStagingDirectory(stageDir);
    require(!fs::exists(stageDir), "staging dir cleaned up");

    // 5. End-to-end local audio file extraction through YouTubeStemService (if .venv + script present)
    if (tracks::YouTubeStemService::isExtractorAvailable()) {
        std::string runStage = tracks::YouTubeStemService::createStagingDirectory();
        fs::path srcWav = fs::temp_directory_path() / "tracks_yt_service_test_src.wav";
        {
            juce::WavAudioFormat wavFmt;
            juce::File f(srcWav.string());
            f.deleteFile();
            std::unique_ptr<juce::FileOutputStream> fos(f.createOutputStream());
            require(fos != nullptr && fos->openedOk(), "open test source wav");
            std::unique_ptr<juce::AudioFormatWriter> writer(
                wavFmt.createWriterFor(fos.get(), 44100.0, 2, 16, {}, 0));
            require(writer != nullptr, "create wav writer");
            fos.release();

            const int numSamples = 44100; // 1.0s stereo test clip
            juce::AudioBuffer<float> buf(2, numSamples);
            for (int i = 0; i < numSamples; ++i) {
                float t = static_cast<float>(i) / 44100.0f;
                float v = 0.25f * std::sin(2.0f * juce::MathConstants<float>::pi * 220.0f * t) +
                          0.20f * std::sin(2.0f * juce::MathConstants<float>::pi * 65.0f * t);
                buf.setSample(0, i, v);
                buf.setSample(1, i, v);
            }
            writer->writeFromAudioSampleBuffer(buf, 0, numSamples);
        }

        std::mutex mtx;
        std::condition_variable cv;
        bool done = false;
        int progressCount = 0;
        std::string gotTitle;
        tracks::StemExtractionResult gotResult;
        tracks::YouTubeStemService svc;

        bool started = svc.startFileExtraction(
            srcWav.string(),
            runStage,
            [&](const tracks::StemExtractionProgress& p) {
                std::lock_guard<std::mutex> lk(mtx);
                if (p.percent >= 0 && p.percent <= 100) ++progressCount;
            },
            [&](const std::string& title) {
                std::lock_guard<std::mutex> lk(mtx);
                gotTitle = title;
            },
            [&](const tracks::StemExtractionResult& r) {
                {
                    std::lock_guard<std::mutex> lk(mtx);
                    gotResult = r;
                    done = true;
                }
                cv.notify_one();
            });

        require(started, "startFileExtraction started");
        {
            std::unique_lock<std::mutex> lk(mtx);
            require(cv.wait_for(lk, std::chrono::seconds(180), [&]() { return done; }),
                    "file extraction finished within timeout");
        }

        std::error_code ec;
        fs::remove(srcWav, ec);

        require(gotResult.success, ("extraction succeeded: " + gotResult.error).c_str());
        require(!gotResult.cancelled, "not cancelled");
        require(progressCount > 0, "received progress updates");
        require(!gotTitle.empty(), "received title");

        auto insp = tracks::AudioAttachmentService::inspectAudioDirectory(gotResult.outputDir);
        require(!insp.error.has_value(), "inspectAudioDirectory succeeded on extracted stems");
        require(insp.mismatches.empty(), "All 4 extracted stems have exact matching duration");
        require(insp.tracks.size() == 4, "exactly 4 extracted stereo stems (Drums, Bass, Other, Vocals)");
        bool sawDrums = false, sawBass = false, sawOther = false, sawVocals = false;
        for (const auto& t : insp.tracks) {
            require(t.numChannels == 2, "each extracted stem is stereo");
            if (t.name == "Drums") {
                sawDrums = true;
                require(tracks::shouldExcludeFromPitchShift(t.name), "Drums excluded from pitch shift");
            } else if (t.name == "Bass") {
                sawBass = true;
                require(!tracks::shouldExcludeFromPitchShift(t.name), "Bass pitch shifted");
            } else if (t.name == "Other") {
                sawOther = true;
                require(!tracks::shouldExcludeFromPitchShift(t.name), "Other pitch shifted");
            } else if (t.name == "Vocals") {
                sawVocals = true;
                require(!tracks::shouldExcludeFromPitchShift(t.name), "Vocals pitch shifted");
            }
        }
        require(sawDrums && sawBass && sawOther && sawVocals, "found Drums, Bass, Other, and Vocals tracks");

        tracks::YouTubeStemService::cleanupStagingDirectory(runStage);
    }
}


void testExternalAudioStorageAndFlacCompression() {
    std::cout << "[Test] External audio storage, relative paths, and lossless FLAC compression..." << std::endl;
    namespace fs = std::filesystem;

    auto require = [](bool cond, const char* msg) {
        if (!cond) throw std::runtime_error(std::string("ExternalStorage/FLAC test failed: ") + msg);
    };

    const fs::path prevRoot = tracks::AudioAttachmentService::isUsingCustomAudioStorageRoot()
                                  ? tracks::AudioAttachmentService::getAudioStorageRoot()
                                  : fs::path();
    const fs::path tmpBase = fs::temp_directory_path() / "tracks_ext_storage_flac_test";
    std::error_code ec;
    fs::remove_all(tmpBase, ec);
    fs::create_directories(tmpBase, ec);

    struct ScopedRestore {
        fs::path prev;
        fs::path tmp;
        ~ScopedRestore() {
            tracks::AudioAttachmentService::setAudioStorageRoot(prev);
            std::error_code e;
            fs::remove_all(tmp, e);
        }
    } guard{ prevRoot, tmpBase };

    const fs::path storageA = tmpBase / "storage_a";
    const fs::path storageB = tmpBase / "external_ssd_storage";
    const fs::path srcDropDir = tmpBase / "incoming_wavs";
    fs::create_directories(storageA, ec);
    fs::create_directories(srcDropDir, ec);

    // 1. Disconnected macOS /Volumes path detection
    require(!tracks::AudioAttachmentService::isPathAvailable("/Volumes/TracksNonExistentDrive_98765/audio"),
            "missing external volume reported unavailable");
    require(tracks::AudioAttachmentService::isPathAvailable(storageA),
            "existing local storage reported available");

    // 2. Create a deterministic 16-bit stereo WAV file
    const fs::path srcWav = srcDropDir / "Keys.wav";
    constexpr int kSamples = 44100; // 1.0s
    juce::AudioBuffer<float> origBuf(2, kSamples);
    for (int i = 0; i < kSamples; ++i) {
        float t = static_cast<float>(i) / 44100.0f;
        origBuf.setSample(0, i, 0.45f * std::sin(2.0f * juce::MathConstants<float>::pi * 261.63f * t));
        origBuf.setSample(1, i, 0.35f * std::sin(2.0f * juce::MathConstants<float>::pi * 329.63f * t));
    }
    {
        juce::WavAudioFormat wavFmt;
        juce::File f(srcWav.string());
        std::unique_ptr<juce::FileOutputStream> fos(f.createOutputStream());
        require(fos != nullptr && fos->openedOk(), "open test wav");
        std::unique_ptr<juce::AudioFormatWriter> writer(wavFmt.createWriterFor(fos.get(), 44100.0, 2, 16, {}, 0));
        require(writer != nullptr, "create wav writer");
        fos.release();
        writer->writeFromAudioSampleBuffer(origBuf, 0, kSamples);
    }

    // 3. Direct lossless WAV -> FLAC transcoding & StreamingAudioTrack playback verification
    const fs::path directFlac = tmpBase / "direct_keys.flac";
    std::string transErr;
    require(tracks::AudioAttachmentService::transcodeWavToFlac(srcWav, directFlac, &transErr),
            ("transcodeWavToFlac succeeded: " + transErr).c_str());
    require(fs::exists(directFlac), "FLAC file created");
    require(fs::file_size(directFlac) < fs::file_size(srcWav), "FLAC file is smaller than uncompressed WAV");

    auto streamTrack = tracks::StreamingAudioTrack::createFromFile(directFlac.string(), 44100.0);
    require(streamTrack != nullptr, "StreamingAudioTrack loads FLAC directly");
    require(streamTrack->getTotalSamples() == kSamples, "FLAC preserves exact sample count");
    require(streamTrack->getNumChannels() == 2, "FLAC preserves stereo channels");
    float maxDiff = 0.0f;
    int decodedSamples = 0;
    streamTrack->forEachSlice(0, 1024, [&](const int16_t* srcL, const int16_t* srcR, int dstOff, int len) {
        for (int i = 0; i < len; ++i) {
            const float l = static_cast<float>(srcL[i]) / 32767.0f;
            const float r = static_cast<float>(srcR[i]) / 32767.0f;
            maxDiff = std::max(maxDiff, std::abs(l - origBuf.getSample(0, dstOff + i)));
            maxDiff = std::max(maxDiff, std::abs(r - origBuf.getSample(1, dstOff + i)));
        }
        decodedSamples += len;
    });
    require(decodedSamples == 1024, "FLAC intro chunk decoded 1024 samples");
    require(maxDiff < 1.5e-4f, "FLAC samples match original 16-bit PCM losslessly");

    // 4. Custom audio storage root + auto-FLAC + portable relative path on copyTracksToArrangementDirectory
    tracks::AudioAttachmentService::setAudioStorageRoot(storageA);
    require(tracks::AudioAttachmentService::isUsingCustomAudioStorageRoot(), "custom storage active");

    tracks::SongTrack attachTrk;
    attachTrk.name = "Keys";
    attachTrk.filePath = srcWav.string();
    attachTrk.numChannels = 2;
    auto copiedTracks = tracks::AudioAttachmentService::copyTracksToArrangementDirectory(
        10, "Amazing Grace", 3, "Acoustic", { attachTrk });
    require(copiedTracks.size() == 1, "copied 1 track");
    require(copiedTracks[0].filePath == "10_Amazing_Grace/3_Acoustic/tracks/Keys.flac",
            "attached WAV auto-converted to FLAC with relative path");
    require(fs::exists(tracks::AudioAttachmentService::resolveTrackPath(copiedTracks[0].filePath)),
            "resolved relative FLAC path exists in storageA");

    // 5. Batch compressLibraryWavsToFlac on legacy WAV track in SQLite
    tracks::DatabaseService db((tmpBase / "lib.sqlite3").string());
    db.ensureSchema();

    const fs::path legacyWavDir = storageA / "20_Legacy_Song" / "1_Main" / "tracks";
    fs::create_directories(legacyWavDir, ec);
    const fs::path legacyWav = legacyWavDir / "Drums.wav";
    fs::copy_file(srcWav, legacyWav, fs::copy_options::overwrite_existing, ec);
    require(fs::exists(legacyWav), "legacy WAV seeded");

    tracks::Song song;
    song.title = "Legacy Song";
    song.tempo = 120;
    song.key = "G";
    song.timeSignature = "4/4";
    tracks::SongArrangement arr;
    arr.name = "Main";
    arr.tempo = 120;
    arr.key = "G";
    arr.timeSignature = "4/4";
    tracks::SongTrack legTrk;
    legTrk.name = "Drums";
    legTrk.filePath = fs::absolute(legacyWav).string(); // Legacy absolute WAV path
    legTrk.numChannels = 2;
    arr.tracks.push_back(legTrk);
    song.arrangements.push_back(arr);
    db.saveSong(song);

    auto statsBefore = tracks::AudioAttachmentService::computeStorageStats();
    require(statsBefore.available && statsBefore.wavFiles == 1 && statsBefore.flacFiles == 1,
            "stats detect 1 WAV and 1 FLAC before compression");

    auto compRes = tracks::AudioAttachmentService::compressLibraryWavsToFlac(db);
    require(compRes.success && compRes.convertedFiles == 1 && compRes.failedFiles == 0,
            ("compressLibraryWavsToFlac succeeded: " + compRes.message).c_str());
    require(compRes.bytesAfter < compRes.bytesBefore, "batch compression reduced bytes");
    require(!fs::exists(legacyWav), "source WAV removed after verified FLAC conversion");
    const fs::path convertedFlac = legacyWavDir / "Drums.flac";
    require(fs::exists(convertedFlac), "converted FLAC exists on disk");

    auto songsAfterComp = db.listSongs();
    require(songsAfterComp.size() == 1 && songsAfterComp[0].arrangements[0].tracks.size() == 1,
            "song still intact after compression");
    require(songsAfterComp[0].arrangements[0].tracks[0].filePath == "20_Legacy_Song/1_Main/tracks/Drums.flac",
            "DB track path updated to relative FLAC path");

    // 5b. Orphaned unreferenced WAV on disk must NOT inflate DB-backed computeStorageStats(db)
    const fs::path orphanWav = storageA / "20_Legacy_Song" / "tracks" / "OldUnused.wav";
    fs::create_directories(orphanWav.parent_path(), ec);
    fs::copy_file(srcWav, orphanWav, fs::copy_options::overwrite_existing, ec);
    auto dbStatsWithOrphan = tracks::AudioAttachmentService::computeStorageStats(db);
    require(dbStatsWithOrphan.available && dbStatsWithOrphan.wavFiles == 0 && dbStatsWithOrphan.flacFiles == 1,
            "DB-backed computeStorageStats(db) ignores orphaned unreferenced WAV files on disk");
    fs::remove_all(orphanWav.parent_path(), ec);

    // 6. Migrate audio storage to storageB (MoveFiles)
    auto migRes = tracks::AudioAttachmentService::migrateAudioStorage(
        db, storageB, tracks::StorageMigrationMode::MoveFiles);
    require(migRes.success && migRes.filesTransferred == 2,
            ("migrateAudioStorage moved both FLAC files: " + migRes.message).c_str());
    require(!fs::exists(convertedFlac), "old FLAC removed from storageA after move");
    require(tracks::AudioAttachmentService::getAudioStorageRoot() == storageB.lexically_normal(),
            "active audio storage root updated to storageB");
    require(db.getAppSetting(tracks::AudioAttachmentService::kAudioStorageRootSettingKey) == storageB.lexically_normal().string(),
            "storage.audio_root persisted in SQLite");

    const std::string resolvedAfterMove =
        tracks::AudioAttachmentService::resolveTrackPath(songsAfterComp[0].arrangements[0].tracks[0].filePath);
    require(resolvedAfterMove.find("external_ssd_storage") != std::string::npos && fs::exists(resolvedAfterMove),
            "relative DB track path resolves directly inside new external storage folder");

    std::cout << "[Test] External audio storage, relative paths, and FLAC compression verified!" << std::endl;
}


void testTapTempoAndNowNextBanner() {
    std::cout << "[Test] TapTempoTracker & Now & Next Stage Banner..." << std::endl;
    auto require = [](bool cond, const char* msg) {
        if (!cond) throw std::runtime_error(std::string("TapTempo/Banner test failed: ") + msg);
    };

    // 1. TapTempoTracker averaging, clamping, debounce, and idle reset
    tracks::TapTempoTracker tap;
    require(!tap.tapAtSeconds(10.0).has_value(), "first tap returns nullopt");
    auto b1 = tap.tapAtSeconds(10.5); // 0.5s -> 120 BPM
    require(b1.has_value() && *b1 == 120, "0.5s tap interval computes 120 BPM");
    auto b2 = tap.tapAtSeconds(11.0); // 120 BPM
    require(b2.has_value() && *b2 == 120, "steady 0.5s taps stay 120 BPM");

    // Track-bearing +/-10 BPM clamp
    auto clamped = tap.tapAtSeconds(11.3, 100, 110); // avg ~0.433s -> ~138 BPM, clamped to 110
    require(clamped.has_value() && *clamped == 110, "clamps to maxBpm");

    // Idle reset after > 2.5s
    require(!tap.tapAtSeconds(15.0).has_value(), "idle >2.5s resets tap sequence");
    auto bSlow = tap.tapAtSeconds(15.75); // 0.75s -> 80 BPM
    require(bSlow.has_value() && *bSlow == 80, "0.75s interval after reset computes 80 BPM");

    // 2. computeNowNextBanner across Count-In, Verse, Urgent last bar, Repeat, Jump, Ending, and Click-Only
    std::vector<tracks::SongSection> secs = {
        { std::nullopt, "Intro", 4, 0 },
        { std::nullopt, "Verse 1", 8, 1 },
        { std::nullopt, "Chorus 1", 4, 2 }
    };
    auto spans = tracks::buildSectionSpans(secs, false); // 2-bar prepended count-in -> Intro [2..6), Verse 1 [6..14), Chorus 1 [14..18)

    // Pre-play ready state
    auto idle = tracks::computeNowNextBanner(spans, true, false, false, 0, 16, -1, -1, false, false, true, false,
                                             tracks::SongTransitionMode::StayInCurrentSong, true);
    require(idle.nowLabel == "Intro" && idle.nextLabel == "NEXT: Verse 1" && idle.nextSectionBars == 8,
            "pre-play ready banner with next section bars");

    // Count-in bar 1 of 2 (bar 0 -> 2 bars to Intro, bar 1 -> 1 bar urgent)
    auto c1 = tracks::computeNowNextBanner(spans, true, true, false, 1, 16, -1, -1, false, false, true, false,
                                           tracks::SongTransitionMode::StayInCurrentSong, true);
    require(c1.isCountIn && c1.nowLabel == "Count In" && c1.nextLabel == "NEXT: Intro" &&
                c1.nextSectionBars == 4 && c1.nextCountdown == "in 1 bar" && c1.isUrgent,
            "count-in last bar urgent cue");

    // Mid-Verse 1 (bar 10 -> Bar 5 / 8, 4 bars remaining -> NEXT: Chorus 1)
    auto mid = tracks::computeNowNextBanner(spans, true, true, false, 10, 16, -1, -1, false, false, true, false,
                                            tracks::SongTransitionMode::StayInCurrentSong, true);
    require(mid.nowLabel == "Verse 1" && mid.nowSubtext == "Bar 5 / 8" &&
                mid.nextLabel == "NEXT: Chorus 1" && mid.nextSectionBars == 4 &&
                mid.nextCountdown == "in 4 bars" && !mid.isUrgent,
            "mid-section banner countdown");

    // Repeat queued on Verse 1 (idx 1)
    auto rep = tracks::computeNowNextBanner(spans, true, true, false, 13, 16, 1, -1, false, false, true, false,
                                            tracks::SongTransitionMode::StayInCurrentSong, true);
    require(rep.nextKind == tracks::NowNextBannerInfo::NextKind::Repeat &&
                rep.nextLabel == "REPEAT: Verse 1" && rep.nextSectionBars == 8 &&
                rep.nextCountdown == "in 1 bar" && rep.isUrgent,
            "repeat banner state");

    // Direct jump queued to Intro (idx 0) from Verse 1
    auto jmp = tracks::computeNowNextBanner(spans, true, true, false, 12, 16, 0, -1, false, false, true, false,
                                            tracks::SongTransitionMode::StayInCurrentSong, true);
    require(jmp.nextKind == tracks::NowNextBannerInfo::NextKind::Jump &&
                jmp.nextLabel == "JUMP -> Intro" && jmp.nextCountdown == "in 2 bars",
            "queued jump banner state");

    // Final section with Crossfade to next song
    auto endXf = tracks::computeNowNextBanner(spans, true, true, false, 17, 16, -1, -1, false, false, true, false,
                                              tracks::SongTransitionMode::Crossfade, true);
    require(endXf.nowLabel == "Chorus 1" && endXf.nextKind == tracks::NowNextBannerInfo::NextKind::Ending &&
                endXf.nextLabel == "CROSSFADE NEXT" && endXf.nextCountdown == "in 1 bar" && endXf.isUrgent,
            "final section crossfade cue");

    // Click-only with Back-to-Start queued
    auto clk = tracks::computeNowNextBanner({}, false, true, false, 4, 0, -1, -1, false, false, false, true,
                                            tracks::SongTransitionMode::StayInCurrentSong, false);
    require(clk.nowLabel == "Click Loop" && clk.nextLabel == "RESTART COUNT" && clk.isUrgent,
            "click-only restart cue");

    std::cout << "[Test] TapTempoTracker & Now & Next Banner verified!" << std::endl;
}


void testAutoBpmDetector() {
    std::cout << "[Test] Auto-BPM Detector (76, 120, 142 BPM & Drums stem preference)..." << std::endl;
    namespace fs = std::filesystem;
    auto require = [](bool cond, const char* msg) {
        if (!cond) throw std::runtime_error(std::string("BpmDetector test failed: ") + msg);
    };

    const double sr = 44100.0;
    auto makeDrumGroove = [&](double bpm, double seconds) {
        const size_t total = static_cast<size_t>(std::llround(sr * seconds));
        std::vector<float> buf(total, 0.0f);
        const double secPerBeat = 60.0 / bpm;
        const int totalBeats = static_cast<int>(std::floor(seconds / secPerBeat));
        for (int b = 0; b < totalBeats; ++b) {
            const size_t start = static_cast<size_t>(std::llround(static_cast<double>(b) * secPerBeat * sr));
            const bool isKick = (b % 2 == 0);
            const size_t hitLen = static_cast<size_t>(sr * 0.08);
            for (size_t i = 0; i < hitLen && start + i < total; ++i) {
                const double t = static_cast<double>(i) / sr;
                const double env = std::exp(-t * (isKick ? 35.0 : 48.0));
                const double freq = isKick ? (65.0 + 50.0 * std::exp(-t * 40.0)) : 240.0;
                const double sig = isKick
                                       ? std::sin(2.0 * 3.14159265358979323846 * freq * t)
                                       : (0.6 * std::sin(2.0 * 3.14159265358979323846 * freq * t) +
                                          0.4 * std::sin(2.0 * 3.14159265358979323846 * 1350.0 * t));
                buf[start + i] += static_cast<float>(0.8 * env * sig);
            }
        }
        return buf;
    };

    for (int targetBpm : { 76, 120, 142 }) {
        auto samples = makeDrumGroove(static_cast<double>(targetBpm), 12.0);
        auto res = tracks::BpmDetector::detectFromMonoSamples(samples.data(), samples.size(), sr);
        require(res.bpm > 0 && std::abs(res.bpm - targetBpm) <= 1,
                ("detected BPM " + std::to_string(res.bpm) + " matches target " + std::to_string(targetBpm)).c_str());
        require(res.confidence > 0.25, "high confidence on clean drum groove");
    }

    // Verify file-based detection prefers Drums.wav over silent/pad stem
    const fs::path tmpDir = fs::temp_directory_path() / "tracks_bpm_detect_test";
    std::error_code ec;
    fs::remove_all(tmpDir, ec);
    fs::create_directories(tmpDir, ec);
    const fs::path drumsWav = tmpDir / "Drums.wav";
    const fs::path padWav = tmpDir / "Pad.wav";

    auto writeMonoAsStereoWav = [&](const fs::path& p, const std::vector<float>& mono) {
        juce::WavAudioFormat wf;
        juce::File f(p.string());
        std::unique_ptr<juce::FileOutputStream> fos(f.createOutputStream());
        require(fos != nullptr && fos->openedOk(), "open bpm test wav");
        std::unique_ptr<juce::AudioFormatWriter> w(wf.createWriterFor(fos.get(), sr, 2, 16, {}, 0));
        require(w != nullptr, "create bpm test wav writer");
        fos.release();
        juce::AudioBuffer<float> ab(2, static_cast<int>(mono.size()));
        for (int i = 0; i < static_cast<int>(mono.size()); ++i) {
            ab.setSample(0, i, mono[static_cast<size_t>(i)]);
            ab.setSample(1, i, mono[static_cast<size_t>(i)]);
        }
        w->writeFromAudioSampleBuffer(ab, 0, static_cast<int>(mono.size()));
    };

    writeMonoAsStereoWav(drumsWav, makeDrumGroove(128.0, 10.0));
    writeMonoAsStereoWav(padWav, std::vector<float>(static_cast<size_t>(sr * 10.0), 0.05f));

    auto fileRes = tracks::BpmDetector::detectFromAudioFiles({ padWav.string(), drumsWav.string() });
    require(std::abs(fileRes.bpm - 128) <= 1, "file detector found ~128 BPM from Drums.wav");
    require(fileRes.sourceStemName == "Drums", "file detector prioritized Drums stem");

    fs::remove_all(tmpDir, ec);
    std::cout << "[Test] Auto-BPM Detector verified!" << std::endl;
}


void testMidiClockOutAndSectionMidiCues() {
    std::cout << "[Test] MIDI Clock Out (24 PPQN, 6/8, Ramps) & Per-Section MIDI Cues..." << std::endl;
    using namespace tracks;
    namespace fs = std::filesystem;
    auto require = [](bool cond, const std::string& msg) {
        if (!cond) throw std::runtime_error("MIDI Out test failed: " + msg);
    };

    // 1. SectionMidiCue serialization / parsing / formatting
    {
        auto pc = SectionMidiCue::parse("PC:3:42");
        require(pc.type == MidiCueType::ProgramChange && pc.channel == 3 && pc.data1 == 42, "PC parsed");
        require(pc.serialize() == "PC:3:42" && pc.shortBadge() == "PC 42", "PC serialize/badge");

        auto cc = SectionMidiCue::parse("CC:2:64:127");
        require(cc.type == MidiCueType::ControlChange && cc.channel == 2 && cc.data1 == 64 && cc.data2 == 127, "CC parsed");
        require(cc.serialize() == "CC:2:64:127" && cc.shortBadge() == "CC 64", "CC serialize/badge");

        auto nt = SectionMidiCue::parse("NOTE:10:36:110");
        require(nt.type == MidiCueType::NoteOn && nt.channel == 10 && nt.data1 == 36 && nt.data2 == 110, "Note parsed");
        require(nt.serialize() == "NOTE:10:36:110" && nt.shortBadge() == "N36", "Note serialize/badge");

        auto none = SectionMidiCue::parse("");
        require(!none.isValid() && none.serialize().empty(), "Empty cue is invalid");
    }

    const fs::path tmpDir = fs::temp_directory_path() / "mdinabox_midi_out_test";
    std::error_code ec;
    fs::remove_all(tmpDir, ec);
    fs::create_directories(tmpDir, ec);
    const std::string dbPath = (tmpDir / "test.sqlite3").string();

    {
        DatabaseService db(dbPath);
        MidiOutputService midiOut(db, /*openMidiDevices=*/false);
        midiOut.selectMidiOutput(MidiOutputService::kAllMidiOutputsId);
        midiOut.setMidiClockEnabled(true);
        midiOut.setSectionCuesEnabled(true);

        std::vector<std::pair<juce::MidiMessage, double>> sent;
        midiOut.onMidiMessageSentForTesting = [&](const juce::MidiMessage& msg, double tsMs) {
            sent.push_back({ msg, tsMs });
        };

        // 2. 4/4 at 120 BPM: 1 full bar = 4 quarter notes = exactly 96 MIDI clock pulses (0xF8)
        {
            Metronome met;
            met.prepare(44100.0);
            met.setTempo(120);
            met.setTimeSignature("4/4");
            met.setMidiOutputService(&midiOut);
            met.reset();

            const int barFrames = static_cast<int>(met.getFrameForBar(1.0));
            juce::AudioBuffer<float> buf(2, 256);
            for (int off = 0; off < barFrames; off += 256) {
                buf.clear();
                met.renderBlock(buf, 0, std::min(256, barFrames - off));
            }
            midiOut.flushForTesting(true);
            int clocks = 0;
            for (const auto& [m, ts] : sent) {
                if (m.isMidiClock()) ++clocks;
            }
            require(clocks == 96, "4/4 1 bar emits exactly 96 MIDI clock ticks (got " + std::to_string(clocks) + ")");
        }

        // 3. Compound 6/8 at 60 dotted-quarter BPM: 1 full bar = 2 dotted-quarters = 48 MIDI clock ticks
        {
            sent.clear();
            Metronome met;
            met.prepare(44100.0);
            met.setTempo(60);
            met.setTimeSignature("6/8");
            met.setMidiOutputService(&midiOut);
            met.reset();

            const int barFrames = static_cast<int>(met.getFrameForBar(1.0));
            juce::AudioBuffer<float> buf(2, 256);
            for (int off = 0; off < barFrames; off += 256) {
                buf.clear();
                met.renderBlock(buf, 0, std::min(256, barFrames - off));
            }
            midiOut.flushForTesting(true);
            int clocks = 0;
            for (const auto& [m, ts] : sent) {
                if (m.isMidiClock()) ++clocks;
            }
            require(clocks == 48, "6/8 1 bar emits exactly 48 MIDI clock ticks (24 per dotted quarter; got " + std::to_string(clocks) + ")");
        }

        // 4. Per-section MIDI Cues (PC, CC, NoteOn + automatic NoteOff) on Beat 1 downbeats
        {
            sent.clear();
            Metronome met;
            met.prepare(44100.0);
            met.setTempo(120);
            met.setTimeSignature("4/4");
            met.setMidiOutputService(&midiOut);

            SongSection sIntro{ std::nullopt, "Intro", 1, 0, -1, -1, "", "PC:1:5" };
            SongSection sChorus{ std::nullopt, "Chorus", 1, 1, -1, -1, "", "CC:2:64:127" };
            SongSection sBridge{ std::nullopt, "Bridge", 1, 2, -1, -1, "", "NOTE:3:60:110" };
            met.setSections({ sIntro, sChorus, sBridge });
            met.setUseSectionCountIn(true);
            met.reset();

            // Render Bars 0..5 (bars 0..1 count-in, bar 2 Intro, bar 3 Chorus, bar 4 Bridge)
            const int totalFrames = static_cast<int>(met.getFrameForBar(5.0));
            juce::AudioBuffer<float> buf(2, 256);
            for (int off = 0; off < totalFrames; off += 256) {
                buf.clear();
                met.renderBlock(buf, 0, std::min(256, totalFrames - off));
            }
            midiOut.flushForTesting(true);

            bool sawPc = false, sawCc = false, sawNoteOn = false, sawNoteOff = false;
            int clocks = 0;
            for (const auto& [m, ts] : sent) {
                if (m.isMidiClock()) ++clocks;
                if (m.isProgramChange() && m.getChannel() == 1 && m.getProgramChangeNumber() == 5) sawPc = true;
                if (m.isController() && m.getChannel() == 2 && m.getControllerNumber() == 64 && m.getControllerValue() == 127) sawCc = true;
                if (m.isNoteOn() && m.getChannel() == 3 && m.getNoteNumber() == 60 && m.getVelocity() == 110) sawNoteOn = true;
                if (m.isNoteOff() && m.getChannel() == 3 && m.getNoteNumber() == 60) sawNoteOff = true;
            }
            require(clocks == 96 * 5, "5 bars emitted 480 MIDI clock ticks (got " + std::to_string(clocks) + ")");
            require(sawPc, "Intro downbeat fired PC 5 on Ch 1");
            require(sawCc, "Chorus downbeat fired CC 64=127 on Ch 2");
            require(sawNoteOn && sawNoteOff, "Bridge downbeat fired NoteOn 60 v110 and automatic NoteOff on Ch 3");
        }

        // 5. Persistence reload check
        DatabaseService db2(dbPath);
        MidiOutputService midiOut2(db2, false);
        require(midiOut2.getSelectedMidiOutputIdentifier() == MidiOutputService::kAllMidiOutputsId,
                "Persisted selected MIDI output device");
        require(midiOut2.isMidiClockEnabled() && midiOut2.isSectionCuesEnabled(),
                "Persisted MIDI clock & section cue toggles");
    }

    fs::remove_all(tmpDir, ec);
    std::cout << "[Test] MIDI Clock Out & Per-Section MIDI Cues verified!" << std::endl;
}

