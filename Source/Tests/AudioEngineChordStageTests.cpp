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

void testChordProParserStorageAndBackup() {
    std::cout << "[Test] ChordPro Parser, Managed Storage & Backup..." << std::endl;
    auto require = [](bool cond, const char* msg) {
        if (!cond) throw std::runtime_error(std::string("ChordPro test failed: ") + msg);
    };

    const std::string sampleChart =
        "# Sample original chart\n"
        "{title: Morning Light}\n"
        "{artist: Studio Band}\n"
        "{key: B}\n"
        "{tempo: 102}\n"
        "{time: 4/4}\n"
        "{capo: 2}\n"
        "\n"
        "{comment: Verse 1}\n"
        "[B]Sunlight rises [E2]over the hills\n"
        "[G#m7]Every shadow [F#]starts to fade\n"
        "\n"
        "{soc: Chorus}\n"
        "[B/D#]Sing out [E2]loud together\n"
        "[G#m7]Hold the [F#]rhythm [B]strong\n"
        "{eoc}\n"
        "\n"
        "{comment_italic: Quietly on keys}\n"
        "[B]   [E2]   [F#]   [N.C.]\n";

    auto doc = tracks::ChordProParser::parse(sampleChart);
    require(doc.title == "Morning Light", "parsed title");
    require(doc.artist == "Studio Band", "parsed artist");
    require(doc.key == "B", "parsed key");
    require(doc.tempo == "102", "parsed tempo");
    require(doc.timeSignature == "4/4", "parsed time sig");
    require(doc.capo == "2", "parsed capo");

    int headerCount = 0, chorusLines = 0, commentCount = 0;
    for (const auto& line : doc.lines) {
        if (line.kind == tracks::ChordProLineKind::SectionHeader) ++headerCount;
        if (line.kind == tracks::ChordProLineKind::Comment) ++commentCount;
        if (line.kind == tracks::ChordProLineKind::LyricWithChords &&
            line.blockType == tracks::ChordProBlockType::Chorus) {
            ++chorusLines;
        }
    }
    require(headerCount == 2, "parsed Verse 1 and Chorus headers");
    require(chorusLines == 2, "parsed 2 Chorus lyric lines");
    require(commentCount == 1, "parsed italic performance comment");

    // Transposition (B -> G is -4 semitones)
    const int bToG = tracks::ChordProParser::semitonesBetweenKeys("B", "G");
    require(bToG == -4, "B to G is -4 semitones");
    require(tracks::ChordProParser::transposeChord("B", bToG, false) == "G", "B -> G");
    require(tracks::ChordProParser::transposeChord("B/D#", bToG, false) == "G/B", "B/D# -> G/B");
    require(tracks::ChordProParser::transposeChord("G#m7", bToG, false) == "Em7", "G#m7 -> Em7");
    require(tracks::ChordProParser::transposeChord("F#", bToG, false) == "D", "F# -> D");
    require(tracks::ChordProParser::transposeChord("N.C.", bToG, false) == "N.C.", "N.C. unchanged");
    require(tracks::ChordProParser::transposeChord("C", -2, true) == "Bb", "flat spelling for Bb");

    // Shorthand section headers (V1:, Ch:, PC:, Br:, Outro:, Note:) & smart section matching
    const std::string shorthandChart =
        "{t: Shorthand Test}\n"
        "{key: Ab}\n"
        "Note: skip verse 3 live\n"
        "V1:\n"
        "[Ab]First verse line\n"
        "PC:\n"
        "[Db]Pre chorus lift\n"
        "Ch:\n"
        "[Ab]Big chorus line\n"
        "V2:\n"
        "[Ab]Second verse line\n"
        "Br:\n"
        "[Fm]Bridge line\n"
        "Outro:\n"
        "[Ab]Soft outro\n";
    auto shortDoc = tracks::ChordProParser::parse(shorthandChart);
    auto sections = tracks::ChordProParser::extractSections(shortDoc);
    require(sections.size() == 6, "extracted 6 shorthand sections");
    require(sections[0].header == "Verse 1", "V1: parsed as Verse 1");
    require(sections[1].header == "Pre-Chorus", "PC: parsed as Pre-Chorus");
    require(sections[2].header == "Chorus", "Ch: parsed as Chorus");
    require(sections[3].header == "Verse 2", "V2: parsed as Verse 2");
    require(sections[4].header == "Bridge", "Br: parsed as Bridge");
    require(sections[5].header == "Outro", "Outro: parsed as Outro");

    require(tracks::ChordProParser::matchSectionIndex(sections, "Verse 1") == 0, "Verse 1 matches V1:");
    require(tracks::ChordProParser::matchSectionIndex(sections, "Pre Chorus") == 1, "Pre Chorus matches PC:");
    require(tracks::ChordProParser::matchSectionIndex(sections, "Chorus 2") == 2, "Chorus 2 matches Ch:");
    require(tracks::ChordProParser::matchSectionIndex(sections, "Verse 2") == 3, "Verse 2 matches V2:");
    require(tracks::ChordProParser::matchSectionIndex(sections, "Verse 3") == -1, "Missing Verse 3 does not match Verse 1");
    require(tracks::ChordProParser::matchSectionIndex(sections, "Bridge 2") == 4, "Bridge 2 matches Br:");
    require(tracks::ChordProParser::matchSectionIndex(sections, "Ending") == 5, "Ending matches Outro:");
    require(tracks::ChordProParser::matchSectionIndex(sections, "Vamp Chorus") == 2, "Vamp Chorus matches Ch:");
    require(tracks::ChordProParser::matchSectionIndex(sections, "Count") == -1, "Count returns unmatched");

    // Empty / title-only repeated sections automatically inherit lyrics/chords from another section with the same name
    const std::string repeatChart =
        "{title: Living Hope}\n"
        "{key: G}\n"
        "{comment: Verse 1}\n"
        "[G]First verse line\n"
        "\n"
        "{soc: Chorus}\n"
        "[C]Hallelujah [G]praise\n"
        "{eoc}\n"
        "\n"
        "{comment: Chorus}\n"
        "\n"
        "{comment: Verse 2}\n"
        "\n"
        "{comment: Verse 3}\n"
        "[G]Third verse line\n"
        "\n"
        "{comment: Verse 3}\n"
        "\n"
        "{comment: Bridge}\n"
        "\n"
        "{comment: Bridge}\n"
        "[Em]Bridge lyric line\n"
        "\n"
        "{chorus}\n"
        "{ci: Softly}\n";
    auto repDoc = tracks::ChordProParser::parse(repeatChart);
    auto repSecs = tracks::ChordProParser::extractSections(repDoc);
    require(repSecs.size() == 9, "extracted 9 sections including title-only repeats");
    require(tracks::ChordProParser::sectionHasContent(repSecs[2]), "empty second Chorus inherited lyrics/chords");
    require(repSecs[2].lines.size() == 1 && repSecs[2].lines[0].segments[0].chord == "C",
            "empty second Chorus copied exact chords/lyrics from first Chorus");
    require(!tracks::ChordProParser::sectionHasContent(repSecs[3]),
            "empty Verse 2 does NOT copy Verse 1");
    require(tracks::ChordProParser::sectionHasContent(repSecs[5]) &&
                repSecs[5].lines[0].segments[0].lyric == "Third verse line",
            "empty second Verse 3 copied exact lyrics from first Verse 3");
    require(tracks::ChordProParser::sectionHasContent(repSecs[6]) &&
                repSecs[6].lines[0].segments[0].chord == "Em",
            "forward-reference empty Bridge inherited from later populated Bridge");
    require(tracks::ChordProParser::sectionHasContent(repSecs[8]) &&
                repSecs[8].lines.size() == 2 &&
                repSecs[8].lines[0].kind == tracks::ChordProLineKind::Comment &&
                repSecs[8].lines[1].segments[0].chord == "C",
            "{chorus} kept its italic note and appended Chorus lyrics/chords");

    // Track section suggestions from ChordPro: {flow: ...} priority + ordered section headers fallback
    {
        const std::string flowChart =
            "{t: I Stand Amazed}\n"
            "{flow: V1 Ch V2 Ch Pre Chorus Bridge Outro}\n"
            "V1:\n[Ab]I stand amazed\n"
            "Ch:\n[Ab]How marvelous\n";
        auto flowDoc = tracks::ChordProParser::parse(flowChart);
        auto suggested = tracks::ChordProParser::suggestTrackSections(flowDoc);
        require(suggested.size() == 7, "suggested 7 sections from {flow: ...}");
        require(suggested[0].name == "Verse 1" && suggested[0].lengthBars == 8, "flow V1 -> Verse 1 (8 bars)");
        require(suggested[1].name == "Chorus" && suggested[1].lengthBars == 8, "flow Ch -> Chorus (8 bars)");
        require(suggested[2].name == "Verse 2", "flow V2 -> Verse 2");
        require(suggested[3].name == "Chorus", "flow Ch -> Chorus repeat");
        require(suggested[4].name == "Pre Chorus" && suggested[4].lengthBars == 4, "flow Pre Chorus -> Pre Chorus (4 bars)");
        require(suggested[5].name == "Bridge" && suggested[5].lengthBars == 8, "flow Bridge -> Bridge (8 bars)");
        require(suggested[6].name == "Outro" && suggested[6].lengthBars == 4, "flow Outro -> Outro (4 bars)");

        // Fallback to ordered headers when no {flow:} directive exists (skips non-section comments)
        const std::string bodyChart =
            "{title: Living Hope}\n"
            "{comment: Play softly}\n"
            "{comment: Intro}\n"
            "{comment: Verse 1}\n[G]Line\n"
            "{soc: Chorus (Big)}\n[C]Hallelujah\n{eoc}\n"
            "{chorus}\n"
            "{comment: Tag 1}\n[G]Tag\n";
        auto bodyDoc = tracks::ChordProParser::parse(bodyChart);
        auto bodySuggested = tracks::ChordProParser::suggestTrackSections(bodyDoc);
        require(bodySuggested.size() == 5, "suggested 5 canonical sections from chart headers (skipping non-section comment)");
        require(bodySuggested[0].name == "Intro" && bodySuggested[1].name == "Verse 1" &&
                    bodySuggested[2].name == "Chorus" && bodySuggested[3].name == "Chorus" &&
                    bodySuggested[4].name == "Tag 1",
                "suggested canonical section order matches chart headers");
    }

    // Managed storage tests inside isolated temp root
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path tmpRoot = fs::temp_directory_path() / "tracks_chordpro_service_test";
    fs::remove_all(tmpRoot, ec);
    const fs::path srcDir = tmpRoot / "src";
    const fs::path storageRoot = tmpRoot / "chord_sheets";
    fs::create_directories(srcDir, ec);
    tracks::ChordProService::setChordSheetsRootOverride(storageRoot);

    auto cleanup = [&]() {
        tracks::ChordProService::setChordSheetsRootOverride({});
        fs::remove_all(tmpRoot, ec);
    };

    try {
        const fs::path choFile = srcDir / "Morning Light.cho";
        {
            std::ofstream out(choFile, std::ios::binary);
            out << sampleChart;
        }
        const fs::path txtFile = srcDir / "Morning_Light_v2.txt";
        {
            std::ofstream out(txtFile, std::ios::binary);
            out << "{title: Morning Light v2}\n[G]Updated chart\n";
        }
        const fs::path badExtFile = srcDir / "bad.pdf";
        {
            std::ofstream out(badExtFile, std::ios::binary);
            out << "%PDF-1.4";
        }
        const fs::path binaryTxtFile = srcDir / "binary.txt";
        {
            std::ofstream out(binaryTxtFile, std::ios::binary);
            out.write("abc\0def", 7);
        }

        std::string err;
        require(!tracks::ChordProService::importChordSheetForSong(7, "Morning Light", badExtFile, &err).has_value(),
                "reject unsupported extension");
        require(!tracks::ChordProService::importChordSheetForSong(7, "Morning Light", binaryTxtFile, &err).has_value(),
                "reject binary file with .txt extension");

        auto rel1 = tracks::ChordProService::importChordSheetForSong(7, "Morning Light", choFile, &err, "v1");
        require(rel1.has_value(), "import .cho succeeded");
        require(*rel1 == "Morning_Light_v1.txt", "imported .cho stored flat as Morning_Light_v1.txt");
        const std::string resolved1 = tracks::ChordProService::resolveChordSheetPath(*rel1);
        require(fs::exists(resolved1, ec), "resolved chord sheet exists on disk");
        auto text1 = tracks::ChordProService::readChordSheetText(*rel1);
        require(text1.has_value() && text1->find("{title: Morning Light}") != std::string::npos,
                "readChordSheetText returns stored chart");

        // Importing a second version stores flat as Morning_Light_v2.txt without deleting v1
        auto rel2 = tracks::ChordProService::importChordSheetForSong(7, "Morning Light", txtFile, &err, "v2");
        require(rel2.has_value(), "import v2 .txt succeeded");
        require(*rel2 == "Morning_Light_v2.txt", "second sheet stored flat as Morning_Light_v2.txt");
        require(fs::exists(resolved1, ec), "v1 file preserved when importing v2");
        require(fs::exists(tracks::ChordProService::resolveChordSheetPath(*rel2), ec), "v2 .txt file exists");

        // Renaming chart title & version renames the .txt file on disk
        auto renamedRel2 = tracks::ChordProService::renameChordSheetFile(*rel2, "Morning Light Acoustic", "Capo 2", &err);
        require(renamedRel2.has_value() && *renamedRel2 == "Morning_Light_Acoustic_Capo_2.txt",
                "renameChordSheetFile renames file to <Title>_<Version>.txt");
        require(!fs::exists(tracks::ChordProService::resolveChordSheetPath(*rel2), ec),
                "old filename removed after rename");
        require(fs::exists(tracks::ChordProService::resolveChordSheetPath(*renamedRel2), ec),
                "renamed .txt file exists on disk");
        rel2 = renamedRel2;

        // Manual edit preserves existing flat .txt filename and updates content atomically
        require(!tracks::ChordProService::saveChordSheetTextForSong(7, "Morning Light Acoustic", "   \n\t ", *rel2, &err, "Capo 2").has_value(),
                "reject empty manual chord sheet text");
        const std::string editedTxt = "{title: Morning Light Edited}\n{key: G}\n[G]Edited live chart\n";
        auto relEdited = tracks::ChordProService::saveChordSheetTextForSong(7, "Morning Light Acoustic", editedTxt, *rel2, &err, "Capo 2");
        require(relEdited.has_value(), "saveChordSheetTextForSong succeeded on existing chart");
        require(*relEdited == *rel2, "editing preserves existing flat .txt filename");
        auto editedRead = tracks::ChordProService::readChordSheetText(*relEdited);
        require(editedRead.has_value() && editedRead->find("Edited live chart") != std::string::npos,
                "edited text persisted on disk");

        // Creating a brand-new manual chart generates flat <Song_Title>_v1.txt and builds template
        const std::string tmpl = tracks::ChordProService::buildChordProTemplate("New Anthem", "House Band", "E", 118, "4/4");
        require(tmpl.find("{title: New Anthem}") != std::string::npos && tmpl.find("{key: E}") != std::string::npos,
                "buildChordProTemplate populates song metadata");
        auto relManual = tracks::ChordProService::saveChordSheetTextForSong(8, "New Anthem", tmpl, "", &err, "v1");
        require(relManual.has_value() && *relManual == "New_Anthem_v1.txt",
                "new manual chart saved flat as New_Anthem_v1.txt");
        tracks::ChordProService::removeChordSheetFile(*relManual);

        // Backup & restore includes flat chord_sheets/
        const fs::path dbPath = tmpRoot / "test_lib.sqlite3";
        const fs::path tracksRoot = tmpRoot / "audio_tracks";
        const fs::path zipPath = tmpRoot / "backup.zip";
        fs::create_directories(tracksRoot, ec);
        tracks::DatabaseService db(dbPath.string());
        tracks::Song song;
        song.title = "Morning Light";
        song.chordSheetPath = *relEdited;
        song = db.saveSong(song);

        auto exp = tracks::LibraryBackupService::exportBackup(db, zipPath.string(), tracksRoot);
        require(exp.success, "backup export with chord sheets succeeded");

        // Wipe chord_sheets/ and restore from zip
        tracks::ChordProService::removeChordSheetFile(*relEdited);
        require(!fs::exists(tracks::ChordProService::resolveChordSheetPath(*relEdited), ec),
                "chord sheet deleted before restore");

        auto imp = tracks::LibraryBackupService::importBackup(db, zipPath.string(), tracksRoot);
        require(imp.success, "backup import restored chord sheets");
        auto restoredText = tracks::ChordProService::readChordSheetText(*relEdited);
        require(restoredText.has_value() && restoredText->find("Edited live chart") != std::string::npos,
                "restored chord sheet content intact");

        // Tempo directive upsert & on-disk sync via ChordProService::updateChordSheetTempo
        {
            const std::string withTempo = "{title: Test}\n{key: G}\n{tempo: 72}\n\n[G]Hello world\n";
            const std::string updatedExisting = tracks::ChordProParser::upsertTempoDirective(withTempo, 84);
            require(updatedExisting == "{title: Test}\n{key: G}\n{tempo: 84}\n\n[G]Hello world\n",
                    "upsertTempoDirective updates existing {tempo:} in place");

            const std::string withBpm = "{title: Test}\r\n{bpm: 118}\r\n[D]Line\r\n";
            const std::string updatedBpm = tracks::ChordProParser::upsertTempoDirective(withBpm, 126);
            require(updatedBpm == "{title: Test}\r\n{tempo: 126}\r\n[D]Line\r\n",
                    "upsertTempoDirective replaces {bpm:} and preserves CRLF");

            const std::string withoutTempo = "{title: Test}\n{artist: Band}\n{key: C}\n\n{comment: Verse}\n[C]Hello\n";
            const std::string insertedTempo = tracks::ChordProParser::upsertTempoDirective(withoutTempo, 95);
            require(insertedTempo == "{title: Test}\n{artist: Band}\n{key: C}\n{tempo: 95}\n\n{comment: Verse}\n[C]Hello\n",
                    "upsertTempoDirective inserts {tempo:} after header metadata when absent");

            require(tracks::ChordProService::updateChordSheetTempo(*relEdited, 134),
                    "updateChordSheetTempo updates stored chord sheet on disk");
            auto afterTempoSync = tracks::ChordProService::readChordSheetText(*relEdited);
            require(afterTempoSync.has_value(), "updated chord sheet readable");
            const auto parsedAfterTempo = tracks::ChordProParser::parse(*afterTempoSync);
            require(parsedAfterTempo.tempo == "134",
                    "parsed chord sheet tempo reflects updated Library tempo");
        }

        // Separate custom chord sheets storage folder migration (MoveFiles & PointOnly, independent from Audio Storage)
        {
            const fs::path prevAudioRoot = tracks::AudioAttachmentService::getAudioStorageRoot();
            const fs::path origChordRoot = tracks::ChordProService::getChordSheetsRoot();
            const fs::path altChordRoot = tmpRoot / "custom_chord_sheets_folder";
            const fs::path altChordRoot2 = tmpRoot / "another_chord_sheets_folder";

            const auto beforeStats = tracks::ChordProService::computeStorageStats();
            require(beforeStats.available && beforeStats.totalFiles >= 2 && beforeStats.totalBytes > 0,
                    "computeStorageStats reports stored chord sheets before migration");

            auto moveRes = tracks::ChordProService::migrateChordSheetsStorage(
                db, altChordRoot, tracks::StorageMigrationMode::MoveFiles);
            require(moveRes.success && moveRes.filesTransferred >= 2,
                    "migrateChordSheetsStorage(MoveFiles) moved chord sheets to separate folder");
            require(tracks::ChordProService::isUsingCustomChordSheetsRoot(),
                    "isUsingCustomChordSheetsRoot() is true after migrating to custom folder");
            require(tracks::ChordProService::getChordSheetsRoot().lexically_normal() == altChordRoot.lexically_normal(),
                    "getChordSheetsRoot() points to custom folder");
            require(tracks::AudioAttachmentService::getAudioStorageRoot().lexically_normal() == prevAudioRoot.lexically_normal(),
                    "Audio storage root remains completely independent when changing chord sheets folder");
            require(db.getAppSetting(tracks::ChordProService::kChordSheetsStorageRootSettingKey, "") ==
                        tracks::ChordProService::getChordSheetsRoot().string(),
                    "storage.chord_sheets_root persisted in SQLite app_settings");
            auto movedRead = tracks::ChordProService::readChordSheetText(*relEdited);
            require(movedRead.has_value() && movedRead->find("Edited live chart") != std::string::npos,
                    "chord sheet remains readable after MoveFiles migration");
            require(!fs::exists(origChordRoot / *relEdited, ec),
                    "source chord sheet removed from old folder after MoveFiles");

            // PointOnly switches folder without moving files
            auto pointRes = tracks::ChordProService::migrateChordSheetsStorage(
                db, altChordRoot2, tracks::StorageMigrationMode::PointOnly);
            require(pointRes.success && pointRes.filesTransferred == 0,
                    "migrateChordSheetsStorage(PointOnly) switches pointer without moving files");
            require(fs::exists(altChordRoot / *relEdited, ec),
                    "files left in previous folder after PointOnly");

            // Move back to origChordRoot for cleanup
            tracks::ChordProService::setChordSheetsRootOverride(altChordRoot);
            auto backRes = tracks::ChordProService::migrateChordSheetsStorage(
                db, origChordRoot, tracks::StorageMigrationMode::MoveFiles);
            require(backRes.success, "migrateChordSheetsStorage moves files back cleanly");
        }

        tracks::ChordProService::removeChordSheetFile(*relEdited);
        tracks::ChordProService::removeChordSheetFile(*rel1);
        require(!fs::exists(tracks::ChordProService::resolveChordSheetPath(*relEdited), ec),
                "removeChordSheetFile deletes flat chord sheet");
    } catch (...) {
        cleanup();
        throw;
    }

    cleanup();
    std::cout << "[Test] ChordPro Parser, Managed Storage & Backup verified!" << std::endl;
}


void testStageDisplayServerPresetsAndState() {
    std::cout << "[Test] Stage Display Server Presets, JSON State & Loopback HTTP..." << std::endl;
    auto require = [](bool cond, const char* msg) {
        if (!cond) throw std::runtime_error(std::string("StageDisplay test failed: ") + msg);
    };

    // 1. Default presets & slug sanitization
    auto defaults = tracks::getDefaultStageViewPresets();
    require(defaults.size() == 6, "6 default stage display presets exist (including Chord Sheets and MD Remote)");
    require(defaults[2].id == "sheets" && defaults[2].name == "Chord Sheets" &&
                defaults[2].sheetMode && !defaults[2].showNowNextBanner && !defaults[2].showBeatPulse,
            "Chord Sheets one-screen manual-scroll preset configured in defaults");
    require(defaults[5].id == "remote" && defaults[5].name == "MD Remote" && defaults[5].allowRemoteControl,
            "MD Remote opt-in controllable preset configured in defaults");
    require(tracks::StageViewPreset::sanitizeSlug("Back Wall TV #1!") == "back-wall-tv-1",
            "slug sanitizer strips symbols cleanly");

    // 2. Custom preset JSON round-trip
    tracks::StageViewPreset custom;
    custom.id = "back-wall-tv";
    custom.name = "Back Wall TV";
    custom.showSongHeader = true;
    custom.showNowNextBanner = true;
    custom.showBeatPulse = false;
    custom.showWaveformTimeline = false;
    custom.showLyricsChords = true;
    custom.chordMode = "lyrics";
    custom.showSetlistSidebar = false;
    custom.theme = "black";
    custom.fontSize = "xl";
    custom.lockViewerControls = true;
    defaults.push_back(custom);

    const std::string json = tracks::serializeStageViewPresetsToJson(defaults);
    auto parsed = tracks::StageDisplayServer::parsePresetsFromJson(json);
    require(parsed.size() == 7, "parsed 7 presets after JSON round-trip");
    require(parsed[2].id == "sheets" && parsed[2].sheetMode,
            "Chord Sheets preset sheetMode preserved across JSON round-trip");
    require(parsed[5].id == "remote" && parsed[5].allowRemoteControl,
            "MD Remote preset allowRemoteControl preserved across JSON round-trip");
    require(parsed[6].id == "back-wall-tv" && parsed[6].chordMode == "lyrics" &&
                parsed[6].theme == "black" && parsed[6].fontSize == "xl" &&
                parsed[6].lockViewerControls && !parsed[6].sheetMode && !parsed[6].allowRemoteControl,
            "custom preset fields preserved across JSON round-trip");

    // 3. StageDisplayServer song snapshot + ChordPro timeline matching + playback tick JSON
    tracks::StageDisplayServer server;
    server.setHtmlDocument("<!doctype html><html><body>Stage OK</body></html>");
    server.setHelpHtmlDocument("<!doctype html><html><body>Help Guide OK</body></html>");
    server.setPresets(parsed);

    tracks::StageSongSnapshot snap;
    snap.title = "Morning Light";
    snap.artist = "Studio Band";
    snap.key = "G";
    snap.tempo = 104;
    snap.timeSignature = "4/4";
    snap.setlistName = "Sunday Morning";
    snap.activeSetlistIndex = 0;
    snap.rawChordProText =
        "{title: Morning Light}\n{key: G}\n"
        "V1:\n[G]Sunlight rises [C2]over hills\n"
        "Ch:\n[G]Sing out [D]loud\n";
    tracks::StageSetlistItemSnapshot slItem;
    slItem.title = "Morning Light";
    slItem.artist = "Studio Band";
    slItem.tempo = 104;
    slItem.key = "G";
    slItem.timeSignature = "4/4";
    slItem.rawChordProText = snap.rawChordProText;
    slItem.chordFlow = "Verse 1, Chorus, Verse 1, Chorus";
    snap.setlist = { slItem };
    snap.hasStructuredTimeline = true;
    snap.totalTimelineBars = 18.0;
    snap.sectionSpans = {
        { "Intro", "intro", false, 2, 6 },
        { "Verse 1", "verse 1", false, 6, 14 },
        { "Chorus 1", "chorus 1", false, 14, 18 }
    };
    snap.waveformPeaks.assign(600, 0.5f);
    server.publishSongSnapshot(snap);

    tracks::StagePlaybackTick tick;
    tick.playing = true;
    tick.totalBarsElapsed = 10.5;
    tick.currentBar = 10;
    tick.currentBeat = 2;
    tick.beatsPerBar = 4;
    tick.tempo = 104;
    tick.key = "G";
    tick.banner.nowLabel = "Verse 1";
    tick.banner.nextLabel = "Chorus 1";
    tick.banner.nextSectionBars = 4;
    server.publishPlaybackTick(tick);

    const std::string fullJson = server.buildFullStateJson();
    juce::var root = juce::JSON::parse(juce::String::fromUTF8(fullJson.c_str()));
    require(root.isObject(), "full stage state is valid JSON");
    auto* songObj = root.getProperty("song", {}).getDynamicObject();
    auto* tickObj = root.getProperty("tick", {}).getDynamicObject();
    require(songObj != nullptr && tickObj != nullptr, "song and tick objects present");
    require(songObj->getProperty("title").toString() == "Morning Light", "song title serialized");
    auto* wfArr = songObj->getProperty("waveformPeaks").getArray();
    require(wfArr != nullptr && wfArr->size() == 300, "waveform peaks downsampled to <= 300 points");
    auto* blocksArr = songObj->getProperty("chordBlocks").getArray();
    require(blocksArr != nullptr && blocksArr->size() == 3, "3 timeline chord blocks serialized");
    require(!static_cast<bool>((*blocksArr)[0].getProperty("matched", true)), "Intro unmatched compact block");
    require(static_cast<bool>((*blocksArr)[1].getProperty("matched", false)), "Verse 1 matched V1:");
    require(static_cast<bool>((*blocksArr)[2].getProperty("matched", false)), "Chorus 1 matched Ch:");
    auto* setlistArr = songObj->getProperty("setlist").getArray();
    require(setlistArr != nullptr && setlistArr->size() == 1, "setlist array serialized");
    auto* sl0Obj = (*setlistArr)[0].getDynamicObject();
    require(sl0Obj != nullptr, "setlist[0] is JSON object");
    auto* sl0Secs = sl0Obj->getProperty("sheetSections").getArray();
    auto* sl0Flow = sl0Obj->getProperty("flowSteps").getArray();
    require(sl0Secs != nullptr && sl0Secs->size() == 2,
            "Chord Sheets setlist[0] serializes each unique section once (V1, Ch)");
    require(sl0Flow != nullptr && sl0Flow->size() == 4,
            "Chord Sheets setlist[0] preserves full 4-step flow roadmap");
    require(static_cast<bool>(tickObj->getProperty("playing")), "tick playing flag serialized");
    require(std::abs(static_cast<double>(tickObj->getProperty("totalBarsElapsed")) - 10.5) < 0.01,
            "tick totalBarsElapsed serialized accurately");

    // 4. Optional loopback HTTP smoke test (passes cleanly if sandbox permits localhost bind)
    std::string startErr;
    if (server.start(18095, &startErr)) {
        require(server.isRunning() && server.getPort() == 18095, "server running on port 18095");
        const std::string viewsUrl = server.getViewsLandingUrl();
        require(viewsUrl.find(":18095/views") != std::string::npos, "getViewsLandingUrl ends with :18095/views");
        const std::string helpUrl = server.getHelpUrl();
        require(helpUrl.find(":18095/help") != std::string::npos, "getHelpUrl ends with :18095/help");

        auto httpGet = [](const std::string& path) -> std::string {
            juce::StreamingSocket client;
            if (!client.connect("127.0.0.1", 18095, 1000)) return {};
            const std::string req = "GET " + path + " HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n";
            client.write(req.data(), static_cast<int>(req.size()));
            std::string resp;
            char buf[2048];
            while (client.waitUntilReady(true, 1000) > 0) {
                int n = client.read(buf, sizeof(buf), false);
                if (n <= 0) break;
                resp.append(buf, static_cast<size_t>(n));
            }
            client.close();
            return resp;
        };

        const std::string stateResp = httpGet("/api/state");
        if (!stateResp.empty()) {
            require(stateResp.find("HTTP/1.1 200 OK") == 0 &&
                        stateResp.find("\"Morning Light\"") != std::string::npos,
                    "GET /api/state returned live JSON over HTTP");
        }
        const std::string viewsResp = httpGet("/views");
        if (!viewsResp.empty()) {
            require(viewsResp.find("HTTP/1.1 200 OK") == 0 &&
                        viewsResp.find("Stage OK") != std::string::npos,
                    "GET /views returned Stage Display HTML over HTTP");
        }
        const std::string helpResp = httpGet("/help");
        if (!helpResp.empty()) {
            require(helpResp.find("HTTP/1.1 200 OK") == 0 &&
                        helpResp.find("Help Guide OK") != std::string::npos,
                    "GET /help returned User Guide HTML over HTTP");
        }
        server.stop();
        require(!server.isRunning(), "server stopped cleanly");
    }

    // 5. StageViewPreset showMdNotes default & JSON serialization + StageSongSnapshot notes publishing
    {
        const auto defaults = tracks::getDefaultStageViewPresets();
        bool foundLyrics = false, foundChords = false;
        for (const auto& p : defaults) {
            if (p.id == "lyrics") {
                foundLyrics = true;
                require(p.showMdNotes, "Confidence Lyrics defaults showMdNotes to true");
            } else if (p.id == "chords") {
                foundChords = true;
                require(p.showMdNotes, "Band Chords defaults showMdNotes to true");
            }
        }
        require(foundLyrics && foundChords, "default presets include lyrics and chords");

        const auto roundTripped = tracks::StageDisplayServer::parsePresetsFromJson(
            tracks::serializeStageViewPresetsToJson(defaults));
        require(roundTripped.size() == defaults.size(), "showMdNotes preset JSON round-trip preserves count");
        for (size_t i = 0; i < defaults.size(); ++i) {
            require(roundTripped[i].showMdNotes == defaults[i].showMdNotes,
                    "showMdNotes survives JSON round-trip");
        }

        tracks::StageSongSnapshot noteSnap;
        noteSnap.title = "Living Hope";
        noteSnap.notes = "Acoustic solo intro\nBig build at Bridge";
        tracks::StageSetlistItemSnapshot item;
        item.title = "Living Hope";
        item.notes = "Acoustic solo intro\nBig build at Bridge";
        noteSnap.setlist.push_back(item);
        server.publishSongSnapshot(noteSnap);
        const std::string json = server.buildFullStateJson();
        require(json.find("\"notes\":\"Acoustic solo intro\\nBig build at Bridge\"") != std::string::npos,
                "StageDisplayServer serializes song and setlist MD notes into state JSON");

        // 5b. MD Remote opt-in preset, PIN enforcement, read-only band view isolation, and command dispatch
        bool foundRemote = false;
        for (const auto& p : defaults) {
            if (p.id == "remote") {
                foundRemote = true;
                require(p.allowRemoteControl, "MD Remote preset has allowRemoteControl=true");
            } else {
                require(!p.allowRemoteControl, "All band views remain strictly read-only by default");
            }
        }
        require(foundRemote, "default presets include MD Remote");

        std::vector<tracks::StageRemoteCommand> received;
        server.onRemoteCommand = [&](const tracks::StageRemoteCommand& cmd) {
            received.push_back(cmd);
        };

        // Disabled by default -> 403
        auto rDisabled = server.processRemoteControlJson(
            "/api/control", "{\"presetId\":\"remote\",\"pin\":\"\",\"action\":\"play_pause\"}");
        require(rDisabled.first == 403 && received.empty(),
                "Remote commands rejected with 403 when remote control is disabled");

        // Enable with 4-digit PIN "2468"
        server.setRemoteControlConfig(true, "2468");
        const std::string stateWithPin = server.buildFullStateJson();
        require(stateWithPin.find("\"remoteEnabled\":true") != std::string::npos &&
                    stateWithPin.find("\"remotePinRequired\":true") != std::string::npos &&
                    stateWithPin.find("2468") == std::string::npos,
                "Stage JSON advertises remoteEnabled/remotePinRequired without leaking PIN value");

        // Read-only band preset ("chords") MUST be rejected even with valid PIN
        auto rBandView = server.processRemoteControlJson(
            "/api/control", "{\"presetId\":\"chords\",\"pin\":\"2468\",\"action\":\"play_pause\"}");
        require(rBandView.first == 403 && received.empty(),
                "Read-only band preset cannot execute remote commands even with valid PIN");

        // Wrong PIN rejected with 401
        auto rBadPin = server.processRemoteControlJson(
            "/api/control", "{\"presetId\":\"remote\",\"pin\":\"0000\",\"action\":\"play_pause\"}");
        require(rBadPin.first == 401 && received.empty(),
                "Incorrect PIN rejected with 401");

        // Verify endpoint succeeds with valid PIN
        auto rVerify = server.processRemoteControlJson(
            "/api/remote/verify", "{\"presetId\":\"remote\",\"pin\":\"2468\"}");
        require(rVerify.first == 200 && received.empty(),
                "POST /api/remote/verify succeeds with valid PIN without dispatching action");

        // Unknown action rejected with 400
        auto rBadAct = server.processRemoteControlJson(
            "/api/control", "{\"presetId\":\"remote\",\"pin\":\"2468\",\"action\":\"format_disk\"}");
        require(rBadAct.first == 400 && received.empty(),
                "Unknown remote action rejected with 400");

        // Valid remote command dispatches cleanly with parameters
        auto rOk1 = server.processRemoteControlJson(
            "/api/control", "{\"presetId\":\"remote\",\"pin\":\"2468\",\"action\":\"select_section\",\"index\":3}");
        auto rOk2 = server.processRemoteControlJson(
            "/api/control", "{\"presetId\":\"remote\",\"pin\":\"2468\",\"action\":\"set_master_vol\",\"value\":0.65}");
        require(rOk1.first == 200 && rOk2.first == 200 && received.size() == 2,
                "Valid MD Remote commands execute and dispatch to callback");
        require(received[0].action == "select_section" && received[0].index == 3,
                "select_section preserves section index");
        require(received[1].action == "set_master_vol" && std::abs(received[1].value - 0.65f) < 1e-4f,
                "set_master_vol preserves normalized slider value");
        server.onRemoteCommand = nullptr;
    }

    // 6. Offline ISO/IEC 18004 QR code generator verification (Versions 1-5)
    auto verifyQr = [&](const std::string& payload, int expectedVersion, int expectedSize) {
        const auto qr = tracks::QrCodeGenerator::encodeText(payload);
        require(!qr.empty(), "QR matrix non-empty");
        require(qr.version == expectedVersion && qr.size == expectedSize, "QR version & dimension match");

        // Verify all 3 finder patterns (7x7)
        const std::array<std::pair<int, int>, 3> finderOrigins = {{
            { 0, 0 }, { qr.size - 7, 0 }, { 0, qr.size - 7 }
        }};
        for (const auto& [fx, fy] : finderOrigins) {
            for (int dy = 0; dy < 7; ++dy) {
                for (int dx = 0; dx < 7; ++dx) {
                    const int dist = std::max(std::abs(dx - 3), std::abs(dy - 3));
                    const bool expectDark = (dist != 2);
                    require(qr.getModule(fx + dx, fy + dy) == expectDark, "finder pattern module valid");
                }
            }
        }

        // Verify timing patterns (row 6 and col 6 between finders)
        for (int i = 8; i < qr.size - 8; ++i) {
            require(qr.getModule(i, 6) == ((i % 2) == 0), "horizontal timing pattern valid");
            require(qr.getModule(6, i) == ((i % 2) == 0), "vertical timing pattern valid");
        }

        // Verify always-dark module
        require(qr.getModule(8, qr.size - 8), "always-dark module set");

        // Verify alignment pattern for version >= 2
        if (qr.version >= 2) {
            const int ac = qr.size - 7;
            for (int dy = -2; dy <= 2; ++dy) {
                for (int dx = -2; dx <= 2; ++dx) {
                    const int dist = std::max(std::abs(dx), std::abs(dy));
                    require(qr.getModule(ac + dx, ac + dy) == (dist != 1), "alignment pattern valid");
                }
            }
        }

        // Verify both copies of the 15-bit format info match identically and decode to EC Level L (0b01)
        uint32_t fmtA = 0;
        for (int i = 0; i <= 5; ++i) fmtA |= (static_cast<uint32_t>(qr.getModule(8, i)) << i);
        fmtA |= (static_cast<uint32_t>(qr.getModule(8, 7)) << 6);
        fmtA |= (static_cast<uint32_t>(qr.getModule(8, 8)) << 7);
        fmtA |= (static_cast<uint32_t>(qr.getModule(7, 8)) << 8);
        for (int i = 9; i < 15; ++i) fmtA |= (static_cast<uint32_t>(qr.getModule(14 - i, 8)) << i);

        uint32_t fmtB = 0;
        for (int i = 0; i < 8; ++i) fmtB |= (static_cast<uint32_t>(qr.getModule(qr.size - 1 - i, 8)) << i);
        for (int i = 8; i < 15; ++i) fmtB |= (static_cast<uint32_t>(qr.getModule(8, qr.size - 15 + i)) << i);

        require(fmtA == fmtB, "both QR format bit copies match");
        const uint32_t unmaskedFmt = fmtA ^ 0x5412u;
        const uint32_t ecIndicator = (unmaskedFmt >> 13) & 0x3u;
        require(ecIndicator == 0b01u, "QR format encodes EC Level L");
    };

    verifyQr("http://1.2.3.4/v", 1, 21);
    verifyQr("http://192.168.1.42:8090/views", 2, 25);
    verifyQr("http://192.168.100.255:8090/views", 3, 29);
    verifyQr(std::string(100, 'a'), 5, 37);
    require(tracks::QrCodeGenerator::encodeText(std::string(120, 'x')).empty(),
            "oversized payload rejected cleanly");

    std::cout << "[Test] Stage Display Server & QR Code verified!" << std::endl;
}


void testChordFlowArrangementsAndStageExpansion() {
    std::cout << "[Test] Chord Flow Parsing, Expand/Unique Modes & Stage Display Expansion..." << std::endl;
    auto require = [](bool cond, const std::string& msg) {
        if (!cond) {
            throw std::runtime_error("ChordFlow test failed: " + msg);
        }
    };

    using P = tracks::ChordProParser;

    // 1. Token parsing and joining
    const auto tokens = P::parseFlowTokens("Verse 1, Chorus -> Verse 2 | Chorus; Ending");
    require(tokens.size() == 5 &&
                tokens[0] == "Verse 1" && tokens[1] == "Chorus" &&
                tokens[2] == "Verse 2" && tokens[3] == "Chorus" && tokens[4] == "Ending",
            "parseFlowTokens handles commas, arrows, pipes, and semicolons");
    require(P::joinFlowTokens(tokens) == "Verse 1, Chorus, Verse 2, Chorus, Ending",
            "joinFlowTokens formats canonical comma-separated string");

    // 2. Default flow extraction: explicit {flow:} vs written section order
    const std::string chartWithFlow =
        "{title: Amazing Grace}\n"
        "{key: G}\n"
        "{flow: Verse 1, Chorus, Verse 2, Chorus}\n\n"
        "Verse 1:\n[G]Amazing [C]grace\n\n"
        "Chorus:\n[G]My chains are [D]gone\n\n"
        "Verse 2:\n[G]Twas grace that [C]taught\n\n"
        "Bridge:\n[Em]Unused bridge\n";
    const auto docWithFlow = P::parse(chartWithFlow);
    require(P::extractDefaultFlowFromDocument(docWithFlow) == "Verse 1, Chorus, Verse 2, Chorus",
            "extractDefaultFlowFromDocument uses {flow:} when present");

    const std::string chartNoFlow =
        "{title: Amazing Grace}\n"
        "{key: G}\n\n"
        "Intro:\n| [G] [C] |\n\n"
        "Verse 1:\n[G]Amazing [C]grace\n\n"
        "Chorus:\n[G]My chains are [D]gone\n";
    const auto docNoFlow = P::parse(chartNoFlow);
    require(P::extractDefaultFlowFromDocument(docNoFlow) == "Intro, Verse 1, Chorus",
            "extractDefaultFlowFromDocument falls back to written section order when {flow:} absent");

    const auto uniqueNames = P::listUniqueSectionNames(docWithFlow);
    require(uniqueNames.size() == 4 && uniqueNames[0] == "Verse 1" && uniqueNames[3] == "Bridge",
            "listUniqueSectionNames extracts all 4 unique chart sections");

    // 3. applyFlow(..., expandRepeats = true) for Stage Display & Live Lyrics
    const auto expanded = P::applyFlow(docWithFlow, "Verse 1, Chorus, Verse 2, Chorus", true);
    const auto expandedSecs = P::extractSections(expanded);
    require(expandedSecs.size() == 4, "expanded flow contains all 4 steps including repeated Chorus");
    require(expandedSecs[0].header == "Verse 1" &&
                expandedSecs[1].header == "Chorus" &&
                expandedSecs[2].header == "Verse 2" &&
                expandedSecs[3].header == "Chorus",
            "expanded flow preserves exact step order and omits unused Bridge");
    require(P::sectionHasContent(expandedSecs[1]) && P::sectionHasContent(expandedSecs[3]),
            "repeated Chorus is expanded in full with its chords and lyrics");

    // 4. applyFlow(..., expandRepeats = false) for Printed Sheets
    const auto uniquePrint = P::applyFlow(docWithFlow, "Verse 1, Chorus, Verse 2, Chorus", false);
    const auto uniquePrintSecs = P::extractSections(uniquePrint);
    require(uniquePrintSecs.size() == 3, "printable flow shows each unique section only once");
    require(uniquePrintSecs[0].header == "Verse 1" &&
                uniquePrintSecs[1].header == "Chorus" &&
                uniquePrintSecs[2].header == "Verse 2",
            "printable flow orders unique sections by first appearance and omits Bridge");
    require(uniquePrint.flow == "Verse 1, Chorus, Verse 2, Chorus",
            "printable flow preserves full roadmap metadata");

    // 5. StageDisplayServer expands click-loop chordFlow in JSON output
    tracks::StageDisplayServer server;
    tracks::StageSongSnapshot snap;
    snap.title = "Amazing Grace";
    snap.key = "G";
    snap.rawChordProText = chartWithFlow;
    snap.chordFlow = "Verse 1, Chorus, Verse 2, Chorus, Chorus";
    snap.clickLoopMode = true;
    server.publishSongSnapshot(snap);
    const std::string json = server.buildFullStateJson();
    juce::var rootVar = juce::JSON::parse(juce::String::fromUTF8(json.c_str()));
    auto* songObj = rootVar.getProperty("song", {}).getDynamicObject();
    require(songObj != nullptr, "StageDisplayServer state JSON contains song object");
    require(static_cast<bool>(songObj->getProperty("clickLoopMode")) == true,
            "StageDisplayServer serializes clickLoopMode=true for Stage View autoscroll behavior");
    auto* blocksArr = songObj->getProperty("chordBlocks").getArray();
    auto* sheetSecsArr = songObj->getProperty("sheetSections").getArray();
    require(blocksArr != nullptr && sheetSecsArr != nullptr, "both chordBlocks and sheetSections serialized");

    int expandedChorusCount = 0;
    bool expandedHasBridge = false;
    for (const auto& blk : *blocksArr) {
        const auto h = blk.getProperty("header", "").toString();
        if (h == "Chorus") ++expandedChorusCount;
        if (h == "Bridge") expandedHasBridge = true;
    }
    require(expandedChorusCount == 3, "StageDisplayServer click-loop flow expands Chorus 3 times in chordBlocks JSON");
    require(!expandedHasBridge, "StageDisplayServer click-loop flow omits sections excluded from arrangement flow");

    int uniqueChorusCount = 0;
    for (const auto& sec : *sheetSecsArr) {
        if (sec.getProperty("header", "").toString() == "Chorus") ++uniqueChorusCount;
    }
    require(uniqueChorusCount == 1 && sheetSecsArr->size() == 3,
            "StageDisplayServer sheetSections emits each unique section once for one-screen Chord Sheets view");

    // 6. Bidirectional copying between Just Click (no bar numbers) and Guided Cues (8-bar default)
    const auto copiedToGuided = P::buildGuidedSectionsFromFlow("Intro, Verse 1, Pre-Chorus, Chorus, Verse 2, Chorus", 8);
    require(copiedToGuided.size() == 6, "Just Click -> Guided copies all 6 sections");
    require(copiedToGuided[0].name == "Intro" && copiedToGuided[0].lengthBars == 8 &&
                copiedToGuided[1].name == "Verse 1" && copiedToGuided[1].lengthBars == 8 &&
                copiedToGuided[2].name == "Pre Chorus" && copiedToGuided[2].lengthBars == 8 &&
                copiedToGuided[3].name == "Chorus" && copiedToGuided[3].lengthBars == 8 &&
                copiedToGuided[4].name == "Verse 2" && copiedToGuided[4].lengthBars == 8 &&
                copiedToGuided[5].name == "Chorus" && copiedToGuided[5].lengthBars == 8,
            "Just Click -> Guided assigns assumed 8 bars to every section and normalizes Pre-Chorus");

    std::vector<tracks::SongSection> guidedWithPre = {
        { std::nullopt, "Pre Song", 2, 0 },
        { std::nullopt, "Count", 2, 1 },
        { std::nullopt, "Intro", 4, 2 },
        { std::nullopt, "Verse 1", 16, 3 },
        { std::nullopt, "Chorus", 8, 4 }
    };
    const auto copiedToClick = P::extractFlowNamesFromGuidedSections(guidedWithPre);
    require(copiedToClick.size() == 3 &&
                copiedToClick[0] == "Intro" &&
                copiedToClick[1] == "Verse 1" &&
                copiedToClick[2] == "Chorus",
            "extractFlowNamesFromGuidedSections excludes Pre Song & Count");

    // 7. Click Loop section spans & section-aware Now/Next banner (aligned to fixed 2-bar count-in)
    const auto clickSpans = tracks::buildClickLoopSectionSpans(guidedWithPre);
    require(clickSpans.size() == 3, "buildClickLoopSectionSpans skips leading Pre Song & Count");
    require(clickSpans[0].name == "Intro" && clickSpans[0].startBar == 2 && clickSpans[0].endBar == 6 &&
                clickSpans[1].name == "Verse 1" && clickSpans[1].startBar == 6 && clickSpans[1].endBar == 22 &&
                clickSpans[2].name == "Chorus" && clickSpans[2].startBar == 22 && clickSpans[2].endBar == 30,
            "buildClickLoopSectionSpans aligns musical Bar 1 with bar 2 (after 2-bar count-in)");

    const auto stoppedBanner = tracks::computeNowNextBanner(
        clickSpans, false, false, false, 0, 0, -1, -1, false, false, true, false,
        tracks::SongTransitionMode::StayInCurrentSong, false);
    require(stoppedBanner.nowLabel == "Click Loop" &&
                stoppedBanner.nowSubtext.find("Intro") != std::string::npos,
            "stopped Click Loop banner previews first musical section");

    const auto countInBanner = tracks::computeNowNextBanner(
        clickSpans, false, true, false, 1, 0, -1, -1, false, false, true, false,
        tracks::SongTransitionMode::StayInCurrentSong, false);
    require(countInBanner.nowLabel == "Count In" && countInBanner.nextLabel == "NEXT: Intro" && countInBanner.isUrgent,
            "Click Loop count-in banner counts down to first section");

    const auto midSecBanner = tracks::computeNowNextBanner(
        clickSpans, false, true, false, 7, 0, -1, -1, false, false, true, false,
        tracks::SongTransitionMode::StayInCurrentSong, false);
    require(midSecBanner.nowLabel == "Verse 1" && midSecBanner.nowSubtext == "Bar 2 / 16" &&
                midSecBanner.nextLabel == "NEXT: Chorus",
            "Click Loop banner tracks current arrangement section bar-by-bar");

    const auto pastEndBanner = tracks::computeNowNextBanner(
        clickSpans, false, true, false, 31, 0, -1, -1, false, false, true, false,
        tracks::SongTransitionMode::StayInCurrentSong, false);
    require(pastEndBanner.nowLabel == "Click Loop" && pastEndBanner.nextLabel == "LOOPING",
            "Click Loop banner falls back smoothly to LOOPING past final section");

    std::cout << "[Test] Chord Flow & Stage Expansion verified!" << std::endl;
}

