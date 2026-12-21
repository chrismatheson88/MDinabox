#include "AppIntegrationTestHelpers.h"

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
