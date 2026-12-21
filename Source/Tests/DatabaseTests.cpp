#include "../Database/DatabaseService.h"
#include <cassert>
#include <iostream>
#include <filesystem>

namespace fs = std::filesystem;

void runDatabaseTests() {
    std::string testDbPath = "/tmp/test_tracks_db.sqlite3";
    if (fs::exists(testDbPath)) {
        fs::remove(testDbPath);
    }

    std::cout << "[Test] Initializing DatabaseService..." << std::endl;
    tracks::DatabaseService db(testDbPath);

    // Test 1: Save and load Song
    std::cout << "[Test] Saving Song..." << std::endl;
    tracks::Song s1;
    s1.title = "Amazing Grace";
    s1.artist = "Traditional";
    s1.tempo = 72;
    s1.key = "G";
    s1.timeSignature = "3/4";
    s1.notes = "Solo acoustic intro";

    tracks::SongTrack t1;
    t1.name = "Click";
    t1.filePath = "/path/to/click.wav";
    t1.outputChannel = 0;
    t1.stereoOutput = false;
    t1.gain = 0.8f;
    t1.trackKey = "G";
    t1.numChannels = 1;
    s1.addTrack(t1);

    tracks::SongTrack t2;
    t2.name = "Backing Track";
    t2.filePath = "/path/to/backing.wav";
    t2.outputChannel = 1;
    t2.stereoOutput = true;
    t2.gain = 1.0f;
    t2.trackKey = "G";
    t2.numChannels = 2;
    s1.addTrack(t2);

    tracks::SongSection sec1;
    sec1.name = "Intro";
    sec1.lengthBars = 4;
    sec1.orderIndex = 0;
    s1.sections.push_back(sec1);

    tracks::SongSection sec2;
    sec2.name = "Verse 1";
    sec2.lengthBars = 8;
    sec2.orderIndex = 1;
    s1.sections.push_back(sec2);
    s1.clickEighths = true;
    s1.clickSixteenths = false;
    s1.clickEighthsGain = 0.65f;
    s1.clickSixteenthsGain = 0.5f;

    tracks::Song savedS1 = db.saveSong(s1);
    assert(savedS1.id.has_value());
    int64_t s1Id = *savedS1.id;

    auto loadedS1 = db.loadSong(s1Id);
    assert(loadedS1.has_value());
    assert(loadedS1->title == "Amazing Grace");
    assert(loadedS1->tempo == 72);
    assert(loadedS1->timeSignature == "3/4");
    assert(loadedS1->clickEighths == true);
    assert(loadedS1->clickSixteenths == false);
    assert(std::abs(loadedS1->clickEighthsGain - 0.65f) < 1e-4f);
    assert(std::abs(loadedS1->clickSixteenthsGain - 0.5f) < 1e-4f);

    db.updateSongClickSubdivisions(s1Id, true, true, 0.8f, 0.4f, false);
    auto updatedClickS1 = db.loadSong(s1Id);
    assert(updatedClickS1.has_value());
    if (!updatedClickS1 || updatedClickS1->clickAccent != false) {
        throw std::runtime_error("Expected song clickAccent=false after updateSongClickSubdivisions");
    }
    assert(updatedClickS1->clickEighths == true);
    assert(updatedClickS1->clickSixteenths == true);
    assert(std::abs(updatedClickS1->clickEighthsGain - 0.8f) < 1e-4f);
    assert(std::abs(updatedClickS1->clickSixteenthsGain - 0.4f) < 1e-4f);
    // Re-enable accent and verify persistence
    db.updateSongClickSubdivisions(s1Id, true, true, 0.8f, 0.4f, true);
    updatedClickS1 = db.loadSong(s1Id);
    if (!updatedClickS1 || updatedClickS1->clickAccent != true) {
        throw std::runtime_error("Expected song clickAccent=true after re-enabling");
    }
    loadedS1 = updatedClickS1;
    assert(loadedS1->tracks.size() == 2);
    assert(loadedS1->tracks[0].name == "Click");
    assert(loadedS1->tracks[0].trackKey == "G");
    assert(loadedS1->tracks[0].numChannels == 1);
    assert(loadedS1->tracks[0].stereoOutput == false);
    assert(loadedS1->tracks[1].name == "Backing Track");
    assert(loadedS1->tracks[1].trackKey == "G");
    assert(loadedS1->tracks[1].numChannels == 2);
    assert(loadedS1->tracks[1].stereoOutput == true);
    assert(loadedS1->sections.size() == 2);
    assert(loadedS1->sections[0].name == "Intro");
    assert(loadedS1->sections[0].lengthBars == 4);
    assert(loadedS1->sections[1].name == "Verse 1");
    assert(loadedS1->sections[1].lengthBars == 8);

    // Test 2: Update Song (and verify track replacement)
    std::cout << "[Test] Updating Song..." << std::endl;
    loadedS1->tempo = 75;
    assert(loadedS1->arrangements.size() == 1);
    loadedS1->arrangements[0].tracks.pop_back(); // Remove backing track, keep only click
    tracks::Song updatedS1 = db.saveSong(*loadedS1);
    assert(*updatedS1.id == s1Id);

    auto reloadedS1 = db.loadSong(s1Id);
    assert(reloadedS1.has_value());
    assert(reloadedS1->tempo == 75);
    assert(reloadedS1->tracks.size() == 1);
    assert(reloadedS1->tracks[0].name == "Click");

    // Test 2b: Multiple Arrangements per Song (independent tempo, key, time sig, tracks, sections, click subdivisions)
    std::cout << "[Test] Multiple Arrangements per Song..." << std::endl;
    tracks::Song multiSong;
    multiSong.title = "House of the Lord";
    multiSong.artist = "Phil Wickham";
    multiSong.tempo = 86;
    multiSong.key = "Bb";
    multiSong.timeSignature = "4/4";

    tracks::SongArrangement loudArr;
    loudArr.name = "Loud Final Chorus";
    loudArr.tempo = 86;
    loudArr.key = "Bb";
    loudArr.timeSignature = "4/4";
    tracks::SongTrack loudDrums;
    loudDrums.name = "Drums";
    loudDrums.filePath = "/tmp/loud_drums.wav";
    loudDrums.outputChannel = 0;
    loudDrums.gain = 1.0f;
    loudDrums.trackKey = "Bb";
    loudDrums.numChannels = 2;
    loudDrums.stereoOutput = true;
    loudArr.tracks.push_back(loudDrums);
    loudArr.sections.push_back({ std::nullopt, "Intro", 4, 0 });
    loudArr.sections.push_back({ std::nullopt, "Big Chorus", 8, 1 });

    tracks::SongArrangement quietArr;
    quietArr.name = "Quiet Final Chorus";
    quietArr.tempo = 82;
    quietArr.key = "G";
    quietArr.timeSignature = "6/8";
    tracks::SongTrack quietKeys;
    quietKeys.name = "Keys";
    quietKeys.filePath = "/tmp/quiet_keys.wav";
    quietKeys.outputChannel = 0;
    quietKeys.gain = 0.9f;
    quietKeys.trackKey = "G";
    quietKeys.numChannels = 2;
    quietKeys.stereoOutput = true;
    quietArr.tracks.push_back(quietKeys);
    quietArr.sections.push_back({ std::nullopt, "Soft Intro", 2, 0 });
    quietArr.tempoPoints.push_back({ std::nullopt, 5, 1.0, 64.0, 2.0, 0 }); // Ritardando from Bar 5 over 2 bars
    quietArr.tempoPoints.push_back({ std::nullopt, 9, 1.0, 72.0, 0.0, 1 }); // Instant step at Bar 9
    quietArr.audioAnchorSeconds = 2.45;
    quietArr.audioAnchorBar = 3;

    multiSong.arrangements.push_back(loudArr);
    multiSong.arrangements.push_back(quietArr);

    auto savedMulti = db.saveSong(multiSong);
    assert(savedMulti.id.has_value());
    assert(savedMulti.arrangements.size() == 2);
    assert(savedMulti.arrangements[0].id.has_value());
    assert(savedMulti.arrangements[1].id.has_value());
    int64_t loudId = *savedMulti.arrangements[0].id;
    int64_t quietId = *savedMulti.arrangements[1].id;

    // Default click subdivisions per arrangement are quarter notes only
    assert(!savedMulti.arrangements[0].clickEighths && !savedMulti.arrangements[0].clickSixteenths);
    assert(!savedMulti.arrangements[1].clickEighths && !savedMulti.arrangements[1].clickSixteenths);

    // Update click subdivisions on Quiet Final Chorus only (as remembered from a set)
    db.updateArrangementClickSubdivisions(quietId, true, false, 0.7f, 1.0f);

    // Save a setlist selecting Quiet Final Chorus and verify arrangementId & metadata persist
    tracks::Setlist arrSet;
    arrSet.name = "Evening Acoustic";
    tracks::SetlistEntry arrEntry;
    arrEntry.songId = *savedMulti.id;
    arrEntry.orderIndex = 0;
    arrEntry.arrangementId = quietId;
    arrSet.entries.push_back(arrEntry);
    auto savedArrSet = db.saveSetlist(arrSet);
    auto loadedArrSet = db.loadSetlist(*savedArrSet.id);
    assert(loadedArrSet.has_value());
    assert(loadedArrSet->entries.size() == 1);
    assert(loadedArrSet->entries[0].arrangementId.value_or(0) == quietId);
    assert(loadedArrSet->entries[0].getEffectiveTempo() == 82);
    assert(loadedArrSet->entries[0].getEffectiveKey() == "G");
    assert(loadedArrSet->entries[0].getEffectiveTimeSignature() == "6/8");
    const auto* pickedArr = loadedArrSet->entries[0].getSelectedArrangement();
    assert(pickedArr != nullptr && pickedArr->name == "Quiet Final Chorus");
    assert(pickedArr->clickEighths == true && pickedArr->clickSixteenths == false);
    assert(std::abs(pickedArr->clickEighthsGain - 0.7f) < 1e-4f);
    assert(pickedArr->tracks.size() == 1 && pickedArr->tracks[0].name == "Keys");
    assert(pickedArr->sections.size() == 1 && pickedArr->sections[0].name == "Soft Intro");
    assert(pickedArr->tempoPoints.size() == 2);
    assert(pickedArr->tempoPoints[0].bar == 5 && std::abs(pickedArr->tempoPoints[0].bpm - 64.0) < 1e-4 &&
           std::abs(pickedArr->tempoPoints[0].rampBars - 2.0) < 1e-4);
    assert(pickedArr->tempoPoints[1].bar == 9 && std::abs(pickedArr->tempoPoints[1].bpm - 72.0) < 1e-4 &&
           std::abs(pickedArr->tempoPoints[1].rampBars - 0.0) < 1e-4);
    assert(std::abs(pickedArr->audioAnchorSeconds - 2.45) < 1e-6);
    assert(pickedArr->audioAnchorBar == 3);

    // Re-saving the song preserves existing arrangement IDs so setlist_items.arrangement_id stays linked
    auto loadedMulti = db.loadSong(*savedMulti.id);
    assert(loadedMulti.has_value());
    assert(std::abs(loadedMulti->arrangements[1].audioAnchorSeconds - 2.45) < 1e-6);
    assert(loadedMulti->arrangements[1].audioAnchorBar == 3);
    loadedMulti->notes = "Updated notes";
    auto resavedMulti = db.saveSong(*loadedMulti);
    assert(*resavedMulti.arrangements[0].id == loudId);
    assert(*resavedMulti.arrangements[1].id == quietId);
    auto reloadedArrSet = db.loadSetlist(*savedArrSet.id);
    assert(reloadedArrSet->entries[0].arrangementId.value_or(0) == quietId);

    // Trackless arrangement (click/guide-only with sections and tempo map)
    tracks::SongArrangement tracklessArr;
    tracklessArr.name = "Acoustic Click Only";
    tracklessArr.tempo = 76;
    tracklessArr.key = "D";
    tracklessArr.timeSignature = "3/4";
    tracklessArr.sections.push_back({std::nullopt, "Verse 1", 8, 0});
    tracklessArr.sections.push_back({std::nullopt, "Chorus", 8, 1});
    tracklessArr.tempoPoints.push_back({std::nullopt, 15, 1.0, 62.0, 2.0, 0});
    resavedMulti.arrangements.push_back(tracklessArr);
    auto savedWithTrackless = db.saveSong(resavedMulti);
    assert(savedWithTrackless.arrangements.size() == 3);
    assert(savedWithTrackless.arrangements[2].id.has_value());
    assert(savedWithTrackless.arrangements[2].tracks.empty());
    assert(savedWithTrackless.arrangements[2].sections.size() == 2);
    assert(savedWithTrackless.arrangements[2].tempoPoints.size() == 1);

    tracks::SetlistEntry tracklessEntry;
    tracklessEntry.songId = *savedWithTrackless.id;
    tracklessEntry.arrangementId = savedWithTrackless.arrangements[2].id;
    tracklessEntry.song = savedWithTrackless;
    assert(tracklessEntry.getEffectiveTempo() == 76);
    assert(tracklessEntry.getEffectiveKey() == "D");
    assert(tracklessEntry.getEffectiveTimeSignature() == "3/4");

    // Click Loop and Just Guide modes persisted on setlist entries preserve the selected arrangement
    tracks::Setlist justClickSet;
    justClickSet.name = "Click Only Set";
    tracks::SetlistEntry jcEntry;
    jcEntry.songId = *savedWithTrackless.id;
    jcEntry.orderIndex = 0;
    jcEntry.arrangementId = quietId;
    jcEntry.justClick = true;
    justClickSet.entries.push_back(jcEntry);
    tracks::SetlistEntry jgEntry;
    jgEntry.songId = *savedWithTrackless.id;
    jgEntry.orderIndex = 1;
    jgEntry.arrangementId = quietId;
    jgEntry.setPlaybackMode(tracks::PlaybackMode::JustGuide);
    justClickSet.entries.push_back(jgEntry);
    auto savedJcSet = db.saveSetlist(justClickSet);
    auto loadedJcSet = db.loadSetlist(*savedJcSet.id);
    if (!loadedJcSet.has_value() || loadedJcSet->entries.size() != 2) {
        throw std::runtime_error("Expected 2 entries in playback mode persistence test");
    }
    if (!loadedJcSet->entries[0].justClick ||
        loadedJcSet->entries[0].getEffectivePlaybackMode() != tracks::PlaybackMode::ClickLoop ||
        loadedJcSet->entries[0].getSelectedArrangement() == nullptr ||
        loadedJcSet->entries[0].getSelectedArrangement()->id != quietId) {
        throw std::runtime_error("ClickLoop persistence mismatch");
    }
    if (loadedJcSet->entries[1].justClick ||
        loadedJcSet->entries[1].playbackMode != tracks::PlaybackMode::JustGuide ||
        loadedJcSet->entries[1].getEffectivePlaybackMode() != tracks::PlaybackMode::JustGuide ||
        loadedJcSet->entries[1].getSelectedArrangement() == nullptr ||
        loadedJcSet->entries[1].getSelectedArrangement()->id != quietId) {
        throw std::runtime_error("JustGuide persistence mismatch");
    }
    assert(loadedJcSet->entries[0].getEffectiveTempo() == 82);
    assert(loadedJcSet->entries[0].getEffectiveKey() == "G");

    // Test 3: Save and load Setlist with overrides
    std::cout << "[Test] Saving Setlist with overrides..." << std::endl;
    tracks::Setlist set;
    set.name = "Sunday Morning";
    set.setDate = "2026-11-29";
    set.setTime = "10:00 AM";
    set.notes = "Full band";

    tracks::SetlistEntry entry;
    entry.songId = s1Id;
    entry.orderIndex = 0;
    entry.overrideTempo = 80; // Overridden tempo
    entry.overrideKey = "A";   // Overridden key
    entry.overrideTimeSignature = "6/8";
    entry.transitionMode = tracks::SongTransitionMode::Crossfade;
    entry.transitionCrossfadeBars = 3;
    set.entries.push_back(entry);

    tracks::Setlist savedSet = db.saveSetlist(set);
    assert(savedSet.id.has_value());
    int64_t setId = *savedSet.id;

    auto loadedSet = db.loadSetlist(setId);
    assert(loadedSet.has_value());
    assert(loadedSet->name == "Sunday Morning");
    assert(loadedSet->entries.size() == 1);
    assert(loadedSet->entries[0].songId == s1Id);
    assert(loadedSet->entries[0].overrideTempo.value_or(0) == 80);
    assert(loadedSet->entries[0].overrideKey.value_or("") == "A");
    assert(loadedSet->entries[0].overrideTimeSignature.value_or("") == "6/8");
    assert(loadedSet->entries[0].transitionMode == tracks::SongTransitionMode::Crossfade);
    assert(loadedSet->entries[0].transitionCrossfadeBars == 3);
    assert(loadedSet->entries[0].song.has_value());
    assert(loadedSet->entries[0].song->title == "Amazing Grace");
    assert(loadedSet->entries[0].getEffectiveTempo() == 80);
    assert(loadedSet->entries[0].getEffectiveKey() == "A");
    assert(loadedSet->entries[0].getEffectiveTimeSignature() == "6/8");

    // Test 3b: Targeted Library base parameter updates (Save changes to library)
    {
        auto requireDb = [](bool cond, const char* msg) {
            if (!cond) {
                throw std::runtime_error(std::string("DatabaseTest failed: ") + msg);
            }
        };
        db.updateSongBaseParams(s1Id, 82, "Bb", "6/8");
        auto s1AfterParams = db.loadSong(s1Id);
        requireDb(s1AfterParams.has_value(), "updated song loaded");
        requireDb(s1AfterParams->tempo == 82, "song tempo updated");
        requireDb(s1AfterParams->key == "Bb", "song key updated");
        requireDb(s1AfterParams->timeSignature == "6/8", "song time signature updated");
        requireDb(s1AfterParams->tracks.size() == 1, "song tracks preserved intact");

        db.updateArrangementBaseParams(*savedWithTrackless.arrangements[2].id, 66, "Eb", "6/8");
        auto arrSongAfterParams = db.loadSong(*savedWithTrackless.id);
        requireDb(arrSongAfterParams.has_value(), "updated arrangement song loaded");
        requireDb(arrSongAfterParams->arrangements[2].tempo == 66, "arrangement tempo updated");
        requireDb(arrSongAfterParams->arrangements[2].key == "Eb", "arrangement key updated");
        requireDb(arrSongAfterParams->arrangements[2].timeSignature == "6/8", "arrangement time signature updated");
        requireDb(arrSongAfterParams->arrangements[2].sections.size() == 2, "arrangement sections preserved intact");
        requireDb(arrSongAfterParams->arrangements[2].tempoPoints.size() == 1, "arrangement tempo points preserved intact");

        // Targeted chord_sheet_path persistence & listSongs/loadSong round-trip
        db.updateSongChordSheetPath(s1Id, "1_Amazing_Grace/amazing_grace.cho");
        auto s1WithChart = db.loadSong(s1Id);
        requireDb(s1WithChart.has_value(), "song with chord sheet loaded");
        requireDb(s1WithChart->chordSheetPath == "1_Amazing_Grace/amazing_grace.cho",
                  "chordSheetPath persisted via updateSongChordSheetPath");
        bool foundInList = false;
        for (const auto& listed : db.listSongs()) {
            if (listed.id.has_value() && *listed.id == s1Id) {
                requireDb(listed.chordSheetPath == "1_Amazing_Grace/amazing_grace.cho",
                          "chordSheetPath included in listSongs");
                foundInList = true;
            }
        }
        requireDb(foundInList, "song with chord sheet found in listSongs");
        db.updateSongChordSheetPath(s1Id, "");
        requireDb(db.loadSong(s1Id)->chordSheetPath.empty(), "chordSheetPath cleared cleanly");
        requireDb(db.loadSong(s1Id)->chordSheets.empty(), "chordSheets cleared cleanly");

        // Multiple independent chord sheets per song + default v1/v2 versions + setlist_items.chord_sheet_id persistence
        auto cs1 = db.addSongChordSheet(s1Id, "Amazing Grace", "1_Amazing_Grace/standard.cho");
        auto cs2 = db.addSongChordSheet(s1Id, "Amazing Grace", "1_Amazing_Grace/acoustic.cho");
        requireDb(cs1.id.has_value() && cs2.id.has_value() && *cs1.id != *cs2.id,
                  "multiple chord sheets assigned distinct IDs");
        requireDb(cs1.version == "v1" && cs2.version == "v2",
                  "chord sheets default to v1, v2 versions automatically");
        requireDb(cs1.toDisplayLabel() == "Amazing Grace - v1" && cs2.toDisplayLabel() == "Amazing Grace - v2",
                  "chord sheet display label formatted as '{Title} - {Version}'");
        auto s1Multi = db.loadSong(s1Id);
        requireDb(s1Multi.has_value() && s1Multi->chordSheets.size() == 2, "loadSong returns both chord sheets");
        requireDb(s1Multi->chordSheets[0].toDisplayLabel() == "Amazing Grace - v1" &&
                      s1Multi->chordSheets[1].toDisplayLabel() == "Amazing Grace - v2",
                  "chord sheet order, titles, and versions preserved");
        requireDb(s1Multi->chordSheetPath == "1_Amazing_Grace/standard.cho",
                  "primary chordSheetPath mirrors first chord sheet");

        // saveSong preserves chord sheet IDs and versions in place
        s1Multi->notes = "Resave keeps multi-sheet IDs";
        db.saveSong(*s1Multi);
        auto s1MultiAfterSave = db.loadSong(s1Id);
        requireDb(s1MultiAfterSave.has_value() && s1MultiAfterSave->chordSheets.size() == 2 &&
                      s1MultiAfterSave->chordSheets[1].id == cs2.id &&
                      s1MultiAfterSave->chordSheets[1].version == "v2",
                  "saveSong preserves song_chord_sheets IDs and versions");

        // Reject duplicate version name on the same song (case-insensitive)
        requireDb(db.hasDuplicateChordSheetVersion(s1Id, "V1", *cs2.id),
                  "hasDuplicateChordSheetVersion detects case-insensitive duplicate");
        requireDb(!db.updateSongChordSheet(s1Id, *cs2.id, "Amazing Grace", "Amazing_Grace_v1.txt", "V1"),
                  "updateSongChordSheet rejects duplicate version name on same song");

        // Edit title and version on second sheet & select it on a setlist item independently of arrangement
        requireDb(db.updateSongChordSheet(s1Id, *cs2.id, "Amazing Grace Acoustic", "Amazing_Grace_Acoustic_Capo_2.txt", "Capo 2"),
                  "updateSongChordSheet succeeds for unique version");
        auto setForSheet = db.loadSetlist(setId);
        requireDb(setForSheet.has_value() && !setForSheet->entries.empty(), "setlist loaded for chord_sheet_id test");
        setForSheet->entries[0].chordSheetId = cs2.id;
        db.saveSetlist(*setForSheet);
        auto setAfterSheet = db.loadSetlist(setId);
        requireDb(setAfterSheet.has_value() &&
                      setAfterSheet->entries[0].chordSheetId == cs2.id &&
                      setAfterSheet->entries[0].getEffectiveChordSheetPath() == "Amazing_Grace_Acoustic_Capo_2.txt" &&
                      setAfterSheet->entries[0].getSelectedChordSheet() != nullptr &&
                      setAfterSheet->entries[0].getSelectedChordSheet()->toDisplayLabel() == "Amazing Grace Acoustic - Capo 2",
                  "setlist_items.chord_sheet_id persists and resolves edited title & version independently");

        // Deleting second sheet removes only that row and keeps first sheet intact
        db.deleteSongChordSheet(s1Id, *cs2.id);
        auto s1AfterDelCs2 = db.loadSong(s1Id);
        requireDb(s1AfterDelCs2.has_value() && s1AfterDelCs2->chordSheets.size() == 1 &&
                      s1AfterDelCs2->chordSheets[0].id == cs1.id,
                  "deleteSongChordSheet deletes only target sheet");
        db.deleteSongChordSheet(s1Id, *cs1.id);
        requireDb(db.loadSong(s1Id)->chordSheets.empty() && db.loadSong(s1Id)->chordSheetPath.empty(),
                  "deleting last chord sheet clears chordSheetPath");

        // Targeted per-song Printable View settings persistence & saveSong/listSongs/loadSong round-trip
        auto s1DefaultPrint = db.loadSong(s1Id);
        requireDb(s1DefaultPrint->printSettings.columns == -1, "default print columns is auto (-1)");
        requireDb(s1DefaultPrint->printSettings.fontSizePt == 0.0f, "default print font size is auto (0)");
        requireDb(s1DefaultPrint->printSettings.capoFret == 0, "default print capo is off (0)");
        requireDb(s1DefaultPrint->printSettings.key.empty(), "default print key is empty");

        tracks::SongPrintSettings ps;
        ps.columns = 2;
        ps.fontSizePt = 9.4f;
        ps.capoFret = 3;
        ps.key = "Bb";
        db.updateSongPrintSettings(s1Id, ps);

        auto s1WithPrint = db.loadSong(s1Id);
        requireDb(s1WithPrint.has_value(), "song with print settings loaded");
        requireDb(s1WithPrint->printSettings == ps, "print settings persisted via updateSongPrintSettings");

        bool printMatchedInList = false;
        for (const auto& listed : db.listSongs()) {
            if (listed.id.has_value() && *listed.id == s1Id) {
                requireDb(listed.printSettings == ps, "print settings included in listSongs");
                printMatchedInList = true;
            }
        }
        requireDb(printMatchedInList, "song with print settings found in listSongs");

        // saveSong preserves updated print settings
        s1WithPrint->notes = "Edited notes after print setup";
        db.saveSong(*s1WithPrint);
        auto s1AfterResave = db.loadSong(s1Id);
        requireDb(s1AfterResave.has_value() && s1AfterResave->printSettings == ps,
                  "saveSong preserves per-song print settings");

        // Per-set print overrides on setlist_items + updateSetlistItemPrintSettings
        auto setBefore = db.loadSetlist(setId);
        requireDb(setBefore.has_value() && setBefore->entries.size() == 1, "setlist loaded for print override test");
        auto& item = setBefore->entries[0];
        requireDb(!item.hasAnyPrintOverride() && item.printIncluded, "setlist entry defaults to no print override & included");
        item.printColumnsOverride = 1;
        item.printFontSizeOverride = 8.6f;
        item.printCapoOverride = 2;
        item.printKeyOverride = "G";
        item.printIncluded = false;
        db.updateSetlistItemPrintSettings(*item.id, item);

        auto setAfter = db.loadSetlist(setId);
        requireDb(setAfter.has_value() && setAfter->entries.size() == 1, "setlist reloaded after print override update");
        const auto& reloadedItem = setAfter->entries[0];
        requireDb(reloadedItem.hasAnyPrintOverride(), "setlist entry reports active print override");
        requireDb(reloadedItem.printColumnsOverride.value_or(-1) == 1, "printColumnsOverride persisted");
        requireDb(std::abs(reloadedItem.printFontSizeOverride.value_or(0.0f) - 8.6f) < 0.05f, "printFontSizeOverride persisted");
        requireDb(reloadedItem.printCapoOverride.value_or(-1) == 2, "printCapoOverride persisted");
        requireDb(reloadedItem.printKeyOverride.value_or("") == "G", "printKeyOverride persisted");
        requireDb(!reloadedItem.printIncluded, "printIncluded=false persisted");
        const auto effPrint = reloadedItem.getEffectivePrintSettings();
        requireDb(effPrint.columns == 1 && effPrint.capoFret == 2 && effPrint.key == "G",
                  "getEffectivePrintSettings merges setlist overrides over song defaults");
    }

    // Test 4: App settings
    std::cout << "[Test] App settings get/set..." << std::endl;
    db.setAppSetting("volume.master_db", "-3.5");
    assert(db.getAppSetting("volume.master_db") == "-3.5");
    db.setAppSetting("volume.master_db", "0.0");
    assert(db.getAppSetting("volume.master_db") == "0.0");
    assert(db.getAppSetting("non_existent", "default_val") == "default_val");

    // Test 4b: Unified arrangement sections + legacy click_only/chord_flow auto-migration
    std::cout << "[Test] Arrangement sections & legacy click_only auto-migration..." << std::endl;
    {
        auto require = [](bool cond, const std::string& msg) {
            if (!cond) throw std::runtime_error("DatabaseTests arrangement sections failed: " + msg);
        };
        tracks::Song flowSong;
        flowSong.title = "Flow Test Song";
        flowSong.tempo = 74;
        flowSong.key = "G";
        flowSong.timeSignature = "4/4";

        tracks::SongArrangement legacyClickArr;
        legacyClickArr.name = "Legacy Click";
        legacyClickArr.clickOnly = true;
        legacyClickArr.tempo = 74;
        legacyClickArr.key = "G";
        legacyClickArr.timeSignature = "4/4";
        legacyClickArr.chordFlow = "Verse 1, Chorus, Verse 2, Chorus";
        flowSong.arrangements.push_back(legacyClickArr);

        tracks::SongArrangement guidedArr;
        guidedArr.name = "Full Band";
        guidedArr.clickOnly = false;
        guidedArr.tempo = 74;
        guidedArr.key = "G";
        guidedArr.timeSignature = "4/4";
        guidedArr.sections = {
            { std::nullopt, "Pre Song", 2, 0 },
            { std::nullopt, "Count", 2, 1 },
            { std::nullopt, "Intro", 4, 2 },
            { std::nullopt, "Verse 1", 8, 3 },
            { std::nullopt, "Chorus", 8, 4 }
        };
        flowSong.arrangements.push_back(guidedArr);

        auto savedFlow = db.saveSong(flowSong);
        require(savedFlow.id.has_value(), "flowSong saved with ID");

        // Re-opening DatabaseService on the same file runs ensureSchema() legacy migration,
        // converting click_only=1 / chord_flow rows into 8-bar unified song_sections.
        {
            tracks::DatabaseService migratedDb(testDbPath);
            auto loadedFlow = migratedDb.loadSong(*savedFlow.id);
            require(loadedFlow.has_value(), "flowSong loaded after migration");
            require(loadedFlow->arrangements.size() == 2, "both arrangements preserved across migration");
            require(loadedFlow->arrangements[0].clickOnly == false,
                    "legacy click_only arrangement migrated to clickOnly=false");
            require(loadedFlow->arrangements[0].sections.size() == 4,
                    "legacy chord_flow migrated into 4 bar-based sections");
            require(loadedFlow->arrangements[0].sections[0].name == "Verse 1" &&
                        loadedFlow->arrangements[0].sections[0].lengthBars == 8 &&
                        loadedFlow->arrangements[0].sections[1].name == "Chorus" &&
                        loadedFlow->arrangements[0].sections[2].name == "Verse 2" &&
                        loadedFlow->arrangements[0].sections[3].name == "Chorus",
                    "migrated sections preserve order with 8-bar defaults");
            require(loadedFlow->arrangements[0].getEffectiveChordFlow() == "Verse 1, Chorus, Verse 2, Chorus",
                    "migrated arrangement getEffectiveChordFlow matches original flow");
            require(loadedFlow->arrangements[1].clickOnly == false &&
                        loadedFlow->arrangements[1].getEffectiveChordFlow() == "Intro, Verse 1, Chorus",
                    "second arrangement preserves bar sections and excludes Pre Song & Count from flow");

            bool foundInList = false;
            for (const auto& s : migratedDb.listSongs()) {
                if (s.id.has_value() && *s.id == *savedFlow.id) {
                    foundInList = true;
                    require(s.arrangements.size() == 2 &&
                            s.arrangements[0].clickOnly == false &&
                            s.arrangements[0].sections.size() == 4 &&
                            s.arrangements[0].getEffectiveChordFlow() == "Verse 1, Chorus, Verse 2, Chorus" &&
                            s.arrangements[1].getEffectiveChordFlow() == "Intro, Verse 1, Chorus",
                            "listSongs bulk load returns migrated unified arrangements");
                }
            }
            require(foundInList, "flowSong present in listSongs");
        }
        db.deleteSong(*savedFlow.id);
    }

    // Test 5: Cascade delete test
    std::cout << "[Test] Cascade delete test..." << std::endl;
    db.deleteSong(s1Id);
    assert(!db.loadSong(s1Id).has_value());
    assert(db.listTracksForSong(s1Id).empty());
    // The setlist entry for song s1Id should be cascade-deleted by foreign key
    auto entriesAfterSongDelete = db.listSetlistEntries(setId);
    assert(entriesAfterSongDelete.empty());

    // Tempo & Meter points persistence (meter-only, tempo-only, and combined tempo+meter)
    {
        auto require = [](bool cond, const char* msg) {
            if (!cond) throw std::runtime_error(std::string("DB Tempo/Meter test failed: ") + msg);
        };
        tracks::Song meterSong;
        meterSong.title = "Variable Meter Anthem";
        meterSong.tempo = 120;
        meterSong.key = "G";
        meterSong.timeSignature = "4/4";

        tracks::SongArrangement arr;
        arr.name = "Live";
        arr.tempo = 120;
        arr.key = "G";
        arr.timeSignature = "4/4";
        arr.tempoPoints = {
            tracks::TempoPoint{ std::nullopt, 5, 1.0, 0.0, 0.0, 0, "2/4" },    // Meter-only change
            tracks::TempoPoint{ std::nullopt, 6, 1.0, 0.0, 0.0, 1, "4/4" },    // Return to 4/4
            tracks::TempoPoint{ std::nullopt, 9, 1.0, 96.0, 2.0, 2, "6/8" },   // Combined tempo ramp + meter change
            tracks::TempoPoint{ std::nullopt, 13, 3.0, 110.0, 0.0, 3, "" }     // Tempo-only step
        };
        arr.sections = {
            tracks::SongSection{ std::nullopt, "Intro", 4, 0, 1, 0, "", "PC:1:12" },                  // +8ths + PC
            tracks::SongSection{ std::nullopt, "Chorus", 8, 1, -1, -1, "drop down", "CC:2:64:127" },  // Direction + CC
            tracks::SongSection{ std::nullopt, "Bridge", 4, 2, 0, 1, "drums in", "NOTE:10:36:110" },  // +16ths + Note
            tracks::SongSection{ std::nullopt, "Outro", 4, 3, 0, 0, "", "" }                          // Forced Quarter
        };
        meterSong.arrangements.push_back(arr);

        meterSong = db.saveSong(meterSong);
        require(meterSong.id.has_value(), "meterSong saved");
        require(meterSong.arrangements.size() == 1 && meterSong.arrangements[0].hasMeterChanges(),
                "saved arrangement reports hasMeterChanges()");
        require(meterSong.arrangements[0].hasSectionSubdivisionAutomation() &&
                    meterSong.arrangements[0].anySectionEnablesEighths() &&
                    meterSong.arrangements[0].anySectionEnablesSixteenths(),
                "saved arrangement reports per-section subdivision automation helpers");

        auto reloaded = db.loadSong(*meterSong.id);
        require(reloaded.has_value() && reloaded->arrangements.size() == 1, "reloaded meterSong");
        const auto& secs = reloaded->arrangements[0].sections;
        require(secs.size() == 4 &&
                    secs[0].clickEighths == 1 && secs[0].clickSixteenths == 0 && secs[0].direction.empty() && secs[0].midiCue == "PC:1:12" &&
                    secs[1].clickEighths == -1 && secs[1].clickSixteenths == -1 && secs[1].direction == "drop down" && secs[1].midiCue == "CC:2:64:127" &&
                    secs[2].clickEighths == 0 && secs[2].clickSixteenths == 1 && secs[2].direction == "drums in" && secs[2].midiCue == "NOTE:10:36:110" &&
                    secs[3].clickEighths == 0 && secs[3].clickSixteenths == 0 && secs[3].direction.empty() && secs[3].midiCue.empty(),
                "per-section clickEighths/clickSixteenths, direction, and midiCue persisted and reloaded cleanly");
        const auto& pts = reloaded->arrangements[0].tempoPoints;
        require(pts.size() == 4, "all 4 tempo/meter points persisted including meter-only rows");
        require(pts[0].bar == 5 && !pts[0].hasTempoChange() && pts[0].hasTimeSignatureChange() && pts[0].timeSignature == "2/4",
                "point 0 meter-only 2/4 round-tripped");
        require(pts[1].bar == 6 && !pts[1].hasTempoChange() && pts[1].timeSignature == "4/4",
                "point 1 meter-only 4/4 round-tripped");
        require(pts[2].bar == 9 && pts[2].hasTempoChange() && std::abs(pts[2].bpm - 96.0) < 1e-4 &&
                    std::abs(pts[2].rampBars - 2.0) < 1e-4 && pts[2].timeSignature == "6/8",
                "point 2 combined tempo ramp + 6/8 round-tripped");
        require(pts[3].bar == 13 && std::abs(pts[3].beat - 3.0) < 1e-4 &&
                    std::abs(pts[3].bpm - 110.0) < 1e-4 && !pts[3].hasTimeSignatureChange(),
                "point 3 tempo-only step round-tripped");

        // Verify listSongs() bulk-loader also populates meter-only rows and timeSignature
        auto allSongs = db.listSongs();
        bool foundInList = false;
        for (const auto& s : allSongs) {
            if (s.id == meterSong.id) {
                foundInList = true;
                require(s.arrangements.size() == 1 && s.arrangements[0].tempoPoints.size() == 4 &&
                            s.arrangements[0].tempoPoints[0].timeSignature == "2/4" &&
                            s.arrangements[0].tempoPoints[2].timeSignature == "6/8" &&
                            s.arrangements[0].sections.size() == 4 &&
                            s.arrangements[0].sections[0].midiCue == "PC:1:12" &&
                            s.arrangements[0].sections[1].direction == "drop down" &&
                            s.arrangements[0].sections[1].midiCue == "CC:2:64:127" &&
                            s.arrangements[0].sections[2].direction == "drums in" &&
                            s.arrangements[0].sections[2].midiCue == "NOTE:10:36:110",
                        "listSongs() preserves meter-only, combined tempo/meter, section direction, and midiCue rows");
            }
        }
        require(foundInList, "meterSong found in listSongs()");
        db.deleteSong(*meterSong.id);
    }

    // Set-specific MD Notes persistence (copied on add, independent edit/clear, legacy NULL fallback)
    {
        auto require = [](bool cond, const char* msg) {
            if (!cond) throw std::runtime_error(std::string("Set-specific MD Notes DB test failed: ") + msg);
        };

        tracks::Song noteSong;
        noteSong.title = "Note Independence Song";
        noteSong.artist = "Worship Band";
        noteSong.tempo = 74;
        noteSong.key = "G";
        noteSong.timeSignature = "4/4";
        noteSong.notes = "Acoustic starts solo, drums in at Verse 2";
        noteSong = db.saveSong(noteSong);
        require(noteSong.id.has_value(), "noteSong saved");

        tracks::Setlist noteSet;
        noteSet.name = "MD Notes Set";
        tracks::SetlistEntry eLegacy;
        eLegacy.songId = *noteSong.id;
        eLegacy.orderIndex = 0;
        // customNotes left nullopt to simulate pre-migration row
        tracks::SetlistEntry eCopied;
        eCopied.songId = *noteSong.id;
        eCopied.orderIndex = 1;
        eCopied.customNotes = noteSong.notes;
        noteSet.entries = { eLegacy, eCopied };

        tracks::Setlist savedNoteSet = db.saveSetlist(noteSet);
        auto loadedNoteSet = db.loadSetlist(*savedNoteSet.id);
        require(loadedNoteSet.has_value() && loadedNoteSet->entries.size() == 2, "noteSet loaded with 2 entries");
        require(!loadedNoteSet->entries[0].customNotes.has_value(), "legacy row preserves NULL custom_notes");
        require(loadedNoteSet->entries[0].getEffectiveNotes() == noteSong.notes, "legacy NULL falls back to song.notes");
        require(loadedNoteSet->entries[1].customNotes.has_value() &&
                    *loadedNoteSet->entries[1].customNotes == noteSong.notes,
                "copied entry persists song.notes into custom_notes");

        // Targeted in-place edit on entry 1: leaves song.notes untouched!
        db.updateSetlistItemNotes(*loadedNoteSet->entries[1].id, "Keys pad intro tonight — skip Verse 1");
        auto afterEdit = db.loadSetlist(*savedNoteSet.id);
        auto reloadedSong = db.loadSong(*noteSong.id);
        require(afterEdit.has_value() && afterEdit->entries[1].getEffectiveNotes() == "Keys pad intro tonight — skip Verse 1",
                "in-place updateSetlistItemNotes persists custom set note");
        require(reloadedSong.has_value() && reloadedSong->notes == "Acoustic starts solo, drums in at Verse 2",
                "editing set note leaves Library song.notes untouched");

        // Explicitly clearing set note stores non-NULL empty string (must NOT fall back to song.notes)
        db.updateSetlistItemNotes(*loadedNoteSet->entries[1].id, "");
        auto afterClear = db.loadSetlist(*savedNoteSet.id);
        require(afterClear.has_value() && afterClear->entries[1].customNotes.has_value() &&
                    afterClear->entries[1].customNotes->empty() &&
                    afterClear->entries[1].getEffectiveNotes().empty(),
                "clearing set note persists empty string without falling back to song.notes");
        auto reloadedSong2 = db.loadSong(*noteSong.id);
        require(reloadedSong2.has_value() && reloadedSong2->notes == "Acoustic starts solo, drums in at Verse 2",
                "clearing set note still leaves Library song.notes attached");

        db.deleteSetlist(*savedNoteSet.id);
        db.deleteSong(*noteSong.id);
    }

    // Per-song, per-output-channel-count routing profiles (Click, Guide, and Tracks)
    {
        auto require = [](bool cond, const char* msg) {
            if (!cond) throw std::runtime_error(std::string("Per-song channel routing DB test failed: ") + msg);
        };

        tracks::Song songA;
        songA.title = "Routing Song A";
        songA.artist = "Band";
        songA.tempo = 120;
        songA.key = "C";
        tracks::SongArrangement arrA1;
        arrA1.name = "Main";
        arrA1.tempo = 120;
        arrA1.key = "C";
        tracks::SongTrack tDrums;
        tDrums.name = "Drums";
        tDrums.filePath = "audio_tracks/1_routing/1_main/tracks/Drums.flac";
        tDrums.outputChannel = 1;
        tDrums.stereoOutput = false;
        tDrums.numChannels = 2;
        tracks::SongTrack tKeys;
        tKeys.name = "Keys";
        tKeys.filePath = "audio_tracks/1_routing/1_main/tracks/Keys.flac";
        tKeys.outputChannel = 1;
        tKeys.stereoOutput = false;
        tKeys.numChannels = 2;
        arrA1.tracks = { tDrums, tKeys };

        tracks::SongArrangement arrA2;
        arrA2.name = "Acoustic";
        arrA2.tempo = 110;
        arrA2.key = "G";
        tracks::SongTrack tAcoustic;
        tAcoustic.name = "Acoustic";
        tAcoustic.filePath = "audio_tracks/1_routing/2_acoustic/tracks/Acoustic.flac";
        tAcoustic.outputChannel = 1;
        tAcoustic.stereoOutput = false;
        tAcoustic.numChannels = 2;
        arrA2.tracks = { tAcoustic };

        songA.arrangements = { arrA1, arrA2 };
        songA = db.saveSong(songA);
        require(songA.id.has_value() && songA.arrangements.size() == 2, "songA saved with 2 arrangements");

        tracks::Song songB;
        songB.title = "Routing Song B";
        songB.artist = "Band";
        songB.tempo = 128;
        songB.key = "D";
        songB = db.saveSong(songB);
        require(songB.id.has_value(), "songB saved");

        const int64_t aId = *songA.id;
        const int64_t bId = *songB.id;
        const int64_t arr1Id = *songA.arrangements[0].id;
        const int64_t arr2Id = *songA.arrangements[1].id;
        const std::string drumsKey = tracks::DatabaseService::makeTrackRoutingKey(songA.arrangements[0].tracks[0]);
        const std::string keysKey = tracks::DatabaseService::makeTrackRoutingKey(songA.arrangements[0].tracks[1]);
        const std::string acousticKey = tracks::DatabaseService::makeTrackRoutingKey(songA.arrangements[1].tracks[0]);

        // Save 2-ch and 4-ch profiles for Song A and distinct 2-ch profile for Song B
        db.saveSongClickGuideRouting(aId, 2, 0, 0);
        db.saveSongClickGuideRouting(aId, 4, 0, 1);
        db.saveSongClickGuideRouting(bId, 2, 1, 0);

        db.saveTrackChannelRouting(aId, arr1Id, drumsKey, 2, 1, false);
        db.saveTrackChannelRouting(aId, arr1Id, keysKey, 2, 1, false);
        db.saveTrackChannelRouting(aId, arr1Id, drumsKey, 4, 2, true);
        db.saveTrackChannelRouting(aId, arr1Id, keysKey, 4, 2, true);
        db.saveTrackChannelRouting(aId, arr2Id, acousticKey, 4, 2, false);

        auto cgA2 = db.loadSongClickGuideRouting(aId, 2);
        auto cgA4 = db.loadSongClickGuideRouting(aId, 4);
        auto cgA8 = db.loadSongClickGuideRouting(aId, 8);
        auto cgB2 = db.loadSongClickGuideRouting(bId, 2);
        require(cgA2.has_value() && cgA2->clickChannel == 0 && cgA2->guideChannel == 0, "Song A 2-ch click/guide");
        require(cgA4.has_value() && cgA4->clickChannel == 0 && cgA4->guideChannel == 1, "Song A 4-ch click/guide");
        require(!cgA8.has_value(), "Song A 8-ch returns nullopt when unset");
        require(cgB2.has_value() && cgB2->clickChannel == 1 && cgB2->guideChannel == 0, "Song B 2-ch independent");

        auto trA2 = db.loadTrackChannelRoutings(aId, arr1Id, 2);
        auto trA4 = db.loadTrackChannelRoutings(aId, arr1Id, 4);
        require(trA2.at(drumsKey).outputChannel == 1 && !trA2.at(drumsKey).stereoOutput, "Song A 2-ch drums");
        require(trA4.at(drumsKey).outputChannel == 2 && trA4.at(drumsKey).stereoOutput, "Song A 4-ch drums stereo 3-4");
        require(trA4.at(keysKey).outputChannel == 2 && trA4.at(keysKey).stereoOutput, "Song A 4-ch keys stereo 3-4");

        // Re-saving songA (which recreates track rows with new IDs) must preserve routing profiles for surviving arrangement
        // and clean up profiles for removed arrangement arrA2
        songA.title = "Routing Song A Edited";
        songA.arrangements.pop_back(); // remove arrA2
        songA = db.saveSong(songA);

        auto trA4AfterSave = db.loadTrackChannelRoutings(aId, arr1Id, 4);
        auto trArr2AfterRemove = db.loadTrackChannelRoutings(aId, arr2Id, 4);
        require(trA4AfterSave.size() == 2 && trA4AfterSave.at(drumsKey).outputChannel == 2 &&
                    trA4AfterSave.at(drumsKey).stereoOutput,
                "4-ch track routing survives saveSong() re-save");
        require(trArr2AfterRemove.empty(), "Removing arrangement cleans up its track_channel_routings");

        // Deleting songA cascades to delete its channel routings
        db.deleteSong(aId);
        require(!db.loadSongClickGuideRouting(aId, 4).has_value(), "deleteSong cascades song_channel_routings");
        require(db.loadTrackChannelRoutings(aId, arr1Id, 4).empty(), "deleteSong cascades track_channel_routings");

        // Song B routing remains intact
        auto cgB2After = db.loadSongClickGuideRouting(bId, 2);
        require(cgB2After.has_value() && cgB2After->clickChannel == 1, "Song B routing unaffected by Song A delete");
        db.deleteSong(bId);
    }

    // Clean up
    if (fs::exists(testDbPath)) {
        fs::remove(testDbPath);
    }

    std::cout << "[Test] All DatabaseService tests passed successfully!" << std::endl;
}

int main() {
    try {
        runDatabaseTests();
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Database test failed with error: " << e.what() << std::endl;
        return 1;
    }
}
