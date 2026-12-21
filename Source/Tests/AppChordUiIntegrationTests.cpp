#include "AppIntegrationTestHelpers.h"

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

