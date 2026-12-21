#pragma once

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


namespace tracks_test {


inline void require(bool condition, const std::string& message) {
    if (!condition) {
        throw std::runtime_error("AppIntegrationTest failed: " + message);
    }
}

inline void pumpMessageLoop(int ms = 30) {
    auto* mm = juce::MessageManager::getInstance();
    if (mm != nullptr) {
        mm->runDispatchLoopUntil(ms);
    }
}

inline void renderAudioBlocks(tracks::AudioEngine& engine,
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


} // namespace tracks_test

using tracks_test::require;
using tracks_test::pumpMessageLoop;
using tracks_test::renderAudioBlocks;
using tracks_test::TempDbGuard;

void testControlSurfaceServicePersistenceAndMidiLearn();
void testSettingsViewRefreshPreservesPlayback();
void testOpenSetViewOverridesSaveToLibraryAndAppend();
void testHeadlessAudioEngineBackToStartAndFadeOut();
void testAudioEngineMultiTrackRoutingPitchAndTempoStretch();
void testAudioEngineSectionsAndCrossfadeTrigger();
void testAudioEngineClickLoopEndAndTransitions();
void testTransportAndBeatPlayheadHeadlessUi();
void testLibraryViewSearchAutoSaveAndPaint();
void testMainComponentTabsShortcutsAndAnnouncements();
void testBeatGridAnchorAudioAlignmentAndWaveformWidget();
void testDuplicateSetReorderAndSleepAssertion();
void testSoloSafetyLibraryAddToSetAndShortcutHints();
void testChordSheetViewerAndLibraryImport();
void testPreSongLoopAudioGateAndCutoff();
void testHelpDialogAndGuidedOnboardingTour();
void testVisualChordEditorAndSourceModeToggle();
void testKokoroGuideVoicesAndMigration();
void testConsoleFaderSliderCapHoverAndDrag();
void testSongAnnouncementKeyFormatting();
void testAudioOutputDeviceHotPlugPolicy();
void testPlayLiveTimeSignatureReadOnlyWithMeterChanges();
void testGoToClickSeamlessFadeAndBarEndSwitch();
void testDefaultSplitRoutingClickGuideLeftTracksRight();
void testExclusiveOutputHogModeStateAndPersistence();
void testSectionBarToggleAndBarLevelScrubbing();
void testLiveMdNotesSetSpecificLifecycleAndUi();
void testAmbientPadDualRightDrawerAndStoppedAudio();
void testPerSongChannelCountRoutingProfilesAndDeviceSwitching();
