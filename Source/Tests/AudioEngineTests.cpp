#include <algorithm>
#include <cctype>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

void testMetronomeCalculations();
void testStereoRoutingLogic();
void testSongStorageDirNaming();
void testPitchShiftLogic();
void testQueuedSectionSkipLogic();
void testLibraryBackupAndImportRoundTrip();
void testTempoMapAndMidiImport();
void testStreamingAudioTrack();
void testDirectSectionJumpLogic();
void testMidiBindingSerializationAndMatching();
void testClickLoopBackToStart();
void testYouTubeStemServiceAndPitchExclusion();
void testExternalAudioStorageAndFlacCompression();
void testTapTempoAndNowNextBanner();
void testAutoBpmDetector();
void testChordProParserStorageAndBackup();
void testStageDisplayServerPresetsAndState();
void testPreSongSectionLoopAndAudioGate();
void testChordFlowArrangementsAndStageExpansion();
void testTimeSignatureChangesTempoMapMetronomeAndMidi();
void testPerSectionClickSubdivisions();
void testSectionDirectionAnnouncementAndCountFit();
void testMidiClockOutAndSectionMidiCues();
void testSoftLimiterTransparencyCeilingAndIsolation();
void testAmbientPadSynthKeyCrossfadeAndEnvelopes();

int main(int argc, char** argv) {
    struct TestCase {
        const char* name;
        void (*fn)();
    };
    const std::vector<TestCase> tests = {
        { "testMetronomeCalculations", testMetronomeCalculations },
        { "testStereoRoutingLogic", testStereoRoutingLogic },
        { "testSongStorageDirNaming", testSongStorageDirNaming },
        { "testPitchShiftLogic", testPitchShiftLogic },
        { "testQueuedSectionSkipLogic", testQueuedSectionSkipLogic },
        { "testLibraryBackupAndImportRoundTrip", testLibraryBackupAndImportRoundTrip },
        { "testTempoMapAndMidiImport", testTempoMapAndMidiImport },
        { "testStreamingAudioTrack", testStreamingAudioTrack },
        { "testDirectSectionJumpLogic", testDirectSectionJumpLogic },
        { "testMidiBindingSerializationAndMatching", testMidiBindingSerializationAndMatching },
        { "testClickLoopBackToStart", testClickLoopBackToStart },
        { "testYouTubeStemServiceAndPitchExclusion", testYouTubeStemServiceAndPitchExclusion },
        { "testExternalAudioStorageAndFlacCompression", testExternalAudioStorageAndFlacCompression },
        { "testTapTempoAndNowNextBanner", testTapTempoAndNowNextBanner },
        { "testAutoBpmDetector", testAutoBpmDetector },
        { "testChordProParserStorageAndBackup", testChordProParserStorageAndBackup },
        { "testStageDisplayServerPresetsAndState", testStageDisplayServerPresetsAndState },
        { "testPreSongSectionLoopAndAudioGate", testPreSongSectionLoopAndAudioGate },
        { "testChordFlowArrangementsAndStageExpansion", testChordFlowArrangementsAndStageExpansion },
        { "testTimeSignatureChangesTempoMapMetronomeAndMidi", testTimeSignatureChangesTempoMapMetronomeAndMidi },
        { "testPerSectionClickSubdivisions", testPerSectionClickSubdivisions },
        { "testSectionDirectionAnnouncementAndCountFit", testSectionDirectionAnnouncementAndCountFit },
        { "testMidiClockOutAndSectionMidiCues", testMidiClockOutAndSectionMidiCues },
        { "testSoftLimiterTransparencyCeilingAndIsolation", testSoftLimiterTransparencyCeilingAndIsolation },
        { "testAmbientPadSynthKeyCrossfadeAndEnvelopes", testAmbientPadSynthKeyCrossfadeAndEnvelopes },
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
            std::cerr << "No AudioEngineTests matched filter: " << filter << std::endl;
            return 1;
        }
        std::cout << "[Test] All AudioEngine tests passed!" << std::endl;
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Audio test failed: " << e.what() << std::endl;
        return 1;
    }
}
