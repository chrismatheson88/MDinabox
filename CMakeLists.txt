cmake_minimum_required(VERSION 3.22)
project(MDinabox VERSION 1.0.0 LANGUAGES C CXX OBJCXX)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/ThirdParty/JUCE/CMakeLists.txt")
    add_subdirectory(ThirdParty/JUCE)
else()
    include(FetchContent)
    FetchContent_Declare(
        JUCE
        GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
        GIT_TAG 8.0.4
        GIT_SHALLOW TRUE
    )
    FetchContent_MakeAvailable(JUCE)
endif()

find_package(SQLite3 REQUIRED)

# Embedded audio binary data (clicks and preloaded Kokoro guide count-in)
juce_add_binary_data(AudioBinaryData
    SOURCES
        assets/clicks/tone/quarter.wav
        assets/clicks/tone/accent.wav
        assets/clicks/tone/eighth.wav
        assets/clicks/tone/sixteenth.wav
        assets/guide/af_heart/count-1.wav
        assets/guide/af_heart/count-2.wav
        assets/guide/af_heart/count-3.wav
        assets/guide/af_heart/count-4.wav
        assets/guide/af_heart/count-5.wav
        assets/guide/af_heart/count-6.wav
        assets/guide/af_heart/count-7.wav
        assets/guide/af_heart/count-8.wav
        assets/icon/MDinaboxIcon.png
        assets/icon/MDinaboxWordmark.png
        assets/stage_display/stage.html
        assets/help/user_guide.html
)

# Pure C++17 data & persistence layer (no JUCE dependency; shared by app & all test targets)
add_library(MDinaboxData STATIC
    Source/Models/AvailableSections.h
    Source/Models/ChordProParser.h
    Source/Models/ChordProParser.cpp
    Source/Models/Song.h
    Source/Models/SongTrack.h
    Source/Models/Setlist.h
    Source/Models/SetlistEntry.h
    Source/Models/MidiBinding.h
    Source/Models/StageViewPreset.h
    Source/Database/DatabaseService.h
    Source/Database/SqliteStatementGuard.h
    Source/Database/DatabaseService.cpp
    Source/Database/DatabaseSchema.cpp
    Source/Database/DatabaseSongs.cpp
    Source/Database/DatabaseRouting.cpp
    Source/Database/DatabaseSetlists.cpp
)
target_link_libraries(MDinaboxData PUBLIC SQLite3::SQLite3)

# Shared engine, services, and UI core (compiled once and linked by MDinabox & test targets)
add_library(MDinaboxAppCore STATIC
    Source/MainComponent.h
    Source/MainComponent.cpp
    Source/Common/AppTheme.h
    Source/Common/AppTheme.cpp
    Source/Common/QrCodeGenerator.h
    Source/Common/MacPrintHelper.h
    Source/Common/MacPrintHelper.mm
    Source/Common/MacSleepAssertion.h
    Source/Common/MacSleepAssertion.mm
    Source/Audio/AudioEngine.h
    Source/Audio/AudioEngine.cpp
    Source/Audio/AudioEngineDevice.cpp
    Source/Audio/AudioEngineGuideAndTts.cpp
    Source/Audio/AudioEngineLoader.cpp
    Source/Audio/AudioEngineNavigation.cpp
    Source/Audio/AudioEngineAmbientPad.cpp
    Source/Audio/StreamingAudioTrack.h
    Source/Audio/StreamingAudioTrack.cpp
    Source/Audio/Metronome.h
    Source/Audio/Metronome.cpp
    Source/Audio/PitchShiftUtils.h
    Source/Audio/SectionJumpUtils.h
    Source/Audio/SoftLimiter.h
    Source/Audio/AmbientPadSynth.h
    Source/Audio/TapTempoUtils.h
    Source/Audio/BpmDetector.h
    Source/Audio/TempoMap.h
    Source/Audio/MidiTempoImporter.h
    Source/Services/AudioAttachmentService.h
    Source/Services/AudioAttachmentService.cpp
    Source/Services/ChordProService.h
    Source/Services/ChordProService.cpp
    Source/Services/ChordProPrintExporter.h
    Source/Services/LibraryBackupService.h
    Source/Services/LibraryBackupService.cpp
    Source/Services/ControlSurfaceService.h
    Source/Services/ControlSurfaceService.cpp
    Source/Services/MidiOutputService.h
    Source/Services/MidiOutputService.cpp
    Source/Services/PadPackService.h
    Source/Services/PadPackService.cpp
    Source/Services/StageDisplayServer.h
    Source/Services/StageDisplayServer.cpp
    Source/Services/YouTubeStemService.h
    Source/Services/YouTubeStemService.cpp
    Source/UI/Widgets/AmbientPadPanelComponent.h
    Source/UI/Widgets/AmbientPadPanelComponent.cpp
    Source/UI/Widgets/AnchorWaveformComponent.h
    Source/UI/Widgets/AnchorWaveformComponent.cpp
    Source/UI/Widgets/ArrangementEditorDialog.h
    Source/UI/Widgets/ArrangementEditorDialog.cpp
    Source/UI/Widgets/BatchChordProImportDialog.h
    Source/UI/Widgets/BatchChordProImportDialog.cpp
    Source/UI/Widgets/BeatPlayheadComponent.h
    Source/UI/Widgets/BeatPlayheadComponent.cpp
    Source/UI/Widgets/CalendarPopupComponent.h
    Source/UI/Widgets/CalendarPopupComponent.cpp
    Source/UI/Widgets/ChordGridRenderer.h
    Source/UI/Widgets/ChordSheetPrintRenderer.h
    Source/UI/Widgets/ChordSheetViewerComponent.h
    Source/UI/Widgets/ChordSheetViewerComponent.cpp
    Source/UI/Widgets/SetlistPrintDialogComponent.h
    Source/UI/Widgets/SetlistPrintDialogComponent.cpp
    Source/UI/Widgets/HelpDialogComponent.h
    Source/UI/Widgets/HelpDialogComponent.cpp
    Source/UI/Widgets/LiveChordPanelComponent.h
    Source/UI/Widgets/LiveChordPanelComponent.cpp
    Source/UI/Widgets/OnboardingTourOverlay.h
    Source/UI/Widgets/OnboardingTourOverlay.cpp
    Source/UI/Widgets/TimePopupComponent.h
    Source/UI/Widgets/TimePopupComponent.cpp
    Source/UI/Widgets/OutputMeterComponent.h
    Source/UI/Widgets/OutputMeterComponent.cpp
    Source/UI/Widgets/TransportComponent.h
    Source/UI/Widgets/TransportSubWidgets.h
    Source/UI/Widgets/TransportComponent.cpp
    Source/UI/Widgets/TransportComponentMixer.cpp
    Source/UI/Widgets/TransportComponentLayout.cpp
    Source/UI/Widgets/VisualChordEditorComponent.h
    Source/UI/Widgets/VisualChordEditorComponent.cpp
    Source/UI/Views/LibraryView.h
    Source/UI/Views/LibraryView.cpp
    Source/UI/Views/OpenSetView.h
    Source/UI/Views/OpenSetView.cpp
    Source/UI/Views/SettingsView.h
    Source/UI/Views/SettingsView.cpp
    Source/UI/Views/SettingsViewAudioTab.cpp
    Source/UI/Views/SettingsViewStorageTab.cpp
    Source/UI/Views/SettingsViewMidiTab.cpp
    Source/UI/Views/SettingsViewStageTab.cpp
)
target_include_directories(MDinaboxAppCore PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/ThirdParty"
    "${CMAKE_CURRENT_SOURCE_DIR}/ThirdParty/signalsmith-stretch"
)
if(NOT MSVC)
    set_source_files_properties(
        Source/Audio/AudioEngine.cpp
        Source/Audio/AudioEngineAmbientPad.cpp
        Source/Audio/StreamingAudioTrack.cpp
        Source/Audio/Metronome.cpp
        PROPERTIES COMPILE_OPTIONS "-O3"
    )
endif()
target_link_libraries(MDinaboxAppCore
    PUBLIC
        MDinaboxData
        AudioBinaryData
        juce::juce_core
        juce::juce_data_structures
        juce::juce_events
        juce::juce_graphics
        juce::juce_gui_basics
        juce::juce_gui_extra
        juce::juce_audio_basics
        juce::juce_audio_devices
        juce::juce_audio_formats
        juce::juce_audio_processors
        juce::juce_audio_utils
)
if(APPLE)
    target_link_libraries(MDinaboxAppCore PUBLIC "-framework IOKit")
endif()

# Main Desktop Application
juce_add_gui_app(MDinabox
    PRODUCT_NAME "MDinabox"
    COMPANY_NAME "MDinabox"
    BUNDLE_ID "com.mdinabox.desktop"
    ICON_BIG assets/icon/MDinaboxIcon.png
)
target_sources(MDinabox PRIVATE
    Source/Main.cpp
    Source/Common/MacDockIcon.h
    Source/Common/MacDockIcon.mm
)
target_link_libraries(MDinabox PRIVATE MDinaboxAppCore)
juce_generate_juce_header(MDinabox)

# Unit / Integration Tests
add_executable(DatabaseTests
    Source/Tests/DatabaseTests.cpp
)
target_link_libraries(DatabaseTests PRIVATE MDinaboxData)
if(NOT MSVC)
    target_compile_options(DatabaseTests PRIVATE -UNDEBUG)
endif()

add_executable(AudioEngineTests
    Source/Tests/AudioEngineTests.cpp
    Source/Tests/AudioEngineCoreTests.cpp
    Source/Tests/AudioEngineServicesTests.cpp
    Source/Tests/AudioEngineChordStageTests.cpp
)
if(NOT MSVC)
    set_source_files_properties(
        Source/Tests/AudioEngineTests.cpp
        Source/Tests/AudioEngineCoreTests.cpp
        Source/Tests/AudioEngineServicesTests.cpp
        Source/Tests/AudioEngineChordStageTests.cpp
        PROPERTIES COMPILE_OPTIONS "-O3"
    )
    target_compile_options(AudioEngineTests PRIVATE -UNDEBUG)
endif()
target_link_libraries(AudioEngineTests PRIVATE MDinaboxAppCore)

add_executable(AppIntegrationTests
    Source/Tests/AppIntegrationTestHelpers.h
    Source/Tests/AppIntegrationTests.cpp
    Source/Tests/AppAudioIntegrationTests.cpp
    Source/Tests/AppChordUiIntegrationTests.cpp
    Source/Tests/AppLiveUiIntegrationTests.cpp
)
target_compile_definitions(AppIntegrationTests PRIVATE
    JUCE_MODAL_LOOPS_PERMITTED=1
)
if(NOT MSVC)
    target_compile_options(AppIntegrationTests PRIVATE -UNDEBUG)
endif()
target_link_libraries(AppIntegrationTests PRIVATE MDinaboxAppCore)
