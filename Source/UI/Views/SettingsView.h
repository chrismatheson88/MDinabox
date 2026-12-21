#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include "../../Database/DatabaseService.h"
#include "../../Audio/AudioEngine.h"
#include "../../Services/AudioAttachmentService.h"
#include "../../Services/ControlSurfaceService.h"
#include "../../Services/MidiOutputService.h"
#include "../../Services/StageDisplayServer.h"
#include <atomic>
#include <functional>
#include <memory>
#include <set>
#include <thread>
#include <vector>

namespace tracks {

class SettingsView : public juce::Component {
public:
    enum class SettingsTab {
        Audio = 0,
        StorageAndBackup = 1,
        MidiAndShortcuts = 2,
        StageDisplay = 3
    };

    SettingsView(DatabaseService& db,
                 AudioEngine& audioEngine,
                 ControlSurfaceService& controlSurface,
                 StageDisplayServer* stageDisplayServer = nullptr);
    ~SettingsView() override;

    void selectTab(SettingsTab tab);
    SettingsTab getActiveTab() const { return activeTab_; }
    void refreshSettings();
    void refreshAudioDeviceState();
    void refreshMidiDeviceState();
    void refreshStageDisplayStatus();
    void addOptionalControlRow(ControlAction action);
    int getVisibleControlRowCount() const { return static_cast<int>(midiRows_.size()); }
    bool isExclusiveOutputToggleOn() const { return exclusiveOutputToggle_.getToggleState(); }
    void setExclusiveOutputToggleForTesting(bool enabled) {
        exclusiveOutputToggle_.setToggleState(enabled, juce::sendNotificationSync);
    }
    std::function<void()> onLibraryImported;
    std::function<void()> onStorageChanged;
    std::function<void()> onControlBindingsChanged;
    std::function<void(bool)> onAnnounceSongNameChanged;
    std::function<void()> onStageDisplayChanged;

    void resized() override;
    void paint(juce::Graphics& g) override;

    // Tour spotlight bounds (in SettingsView local coordinates)
    juce::Rectangle<int> getSettingsTabsBounds() const {
        return audioTabButton_.getBounds().getUnion(stageTabButton_.getBounds());
    }
    juce::Rectangle<int> getStageDisplayCardBounds() const { return stageDisplayCardBounds_; }

private:
    class MidiMappingRowComponent;
    struct MidiRowDeleter { void operator()(MidiMappingRowComponent* p) const; };
    class StageQrCodeComponent;
    struct StageQrCodeDeleter { void operator()(StageQrCodeComponent* p) const; };

    DatabaseService& db_;
    AudioEngine& audioEngine_;
    ControlSurfaceService& controlSurface_;
    StageDisplayServer* stageDisplayServer_ = nullptr;

    juce::Label titleLabel_{{}, "Settings"};
    SettingsTab activeTab_ = SettingsTab::Audio;
    juce::TextButton audioTabButton_{"Audio"};
    juce::TextButton storageTabButton_{"Storage & Backup"};
    juce::TextButton midiTabButton_{"MIDI & Shortcuts"};
    juce::TextButton stageTabButton_{"Stage Display"};
    int tabDividerY_ = 0;

    // Device
    juce::Rectangle<int> audioDeviceCardBounds_;
    juce::Label deviceSectionLabel_{{}, "AUDIO OUTPUT DEVICE"};
    juce::Label deviceLabel_{{}, "Output Device:"};
    juce::ComboBox deviceBox_;
    std::vector<std::string> cachedOutputDeviceNames_;
    juce::TextButton refreshDevicesButton_{"Refresh"};
    juce::Label channelCountLabel_;
    juce::ToggleButton exclusiveOutputToggle_{"Exclusive Output (Block System Sounds & Notifications)"};
    juce::Label exclusiveOutputStatusLabel_;

    // Assets
    juce::Rectangle<int> audioAssetsCardBounds_;
    juce::Label assetsSectionLabel_{{}, "METRONOME & GUIDE"};

    juce::Label clickSoundLabel_{{}, "Click Sound:"};
    juce::ComboBox clickSoundBox_;

    juce::Label voiceLabel_{{}, "Guide Voice:"};
    juce::ComboBox voiceBox_;
    juce::TextButton preloadGuideVoiceButton_{"Preload"};
    juce::TextButton testGuideVoiceButton_{"Test"};
    juce::Label guideVoiceStatusLabel_;
    std::vector<AudioEngine::GuideVoiceOption> guideVoiceOptions_;
    juce::ToggleButton announceSongNameToggle_{"Announce song name on Guide channel"};
    juce::Label announceVoiceLabel_{{}, "Song Voice:"};
    juce::ComboBox announceVoiceBox_;
    juce::TextButton testAnnounceVoiceButton_{"Test"};
    std::vector<AudioEngine::AnnouncementVoiceOption> announcementVoiceOptions_;

    // Volumes
    juce::Rectangle<int> audioVolumeCardBounds_;
    juce::Label volumeSectionLabel_{{}, "DEFAULT VOLUMES"};

    juce::Label masterVolLabel_{{}, "Master Volume:"};
    juce::Slider masterVolSlider_;

    juce::Label clickVolLabel_{{}, "Click Volume:"};
    juce::Slider clickVolSlider_;

    juce::Label guideVolLabel_{{}, "Guide Volume:"};
    juce::Slider guideVolSlider_;

    // Audio Storage & Lossless FLAC
    juce::Rectangle<int> storageCardBounds_;
    juce::Label storageSectionLabel_{{}, "AUDIO STORAGE & FLAC"};
    juce::Label storagePathLabel_;
    juce::Label storageStatsLabel_;
    juce::TextButton chooseStorageButton_{"Choose Folder..."};
    juce::TextButton resetStorageButton_{"Reset Default"};
    juce::TextButton compressWavsButton_{"Compress WAVs to FLAC"};
    juce::Label storageStatusLabel_;

    // Chord Sheets Storage
    juce::Rectangle<int> chordStorageCardBounds_;
    juce::Label chordStorageSectionLabel_{{}, "CHORD SHEETS STORAGE"};
    juce::Label chordStoragePathLabel_;
    juce::Label chordStorageStatsLabel_;
    juce::TextButton chooseChordStorageButton_{"Choose Folder..."};
    juce::TextButton resetChordStorageButton_{"Reset Default"};
    juce::Label chordStorageStatusLabel_;

    // Network Stage Display
    juce::Rectangle<int> stageDisplayCardBounds_;
    juce::Label stageSectionLabel_{{}, "NETWORK STAGE DISPLAY"};
    juce::Label stageStatusBadgeLabel_;
    juce::ToggleButton stageEnableToggle_{"Enable Stage Server"};
    juce::Label stagePortLabel_{{}, "Port:"};
    juce::TextEditor stagePortEditor_;
    juce::TextButton stageConfigureViewsButton_{"Configure Views..."};
    juce::Label stagePresetLabel_{{}, "View:"};
    juce::ComboBox stagePresetBox_;
    juce::TextButton stageCopyUrlButton_{"Copy URL"};
    juce::TextButton stageOpenBrowserButton_{"Open"};
    juce::Label stageUrlLabel_;
    juce::Label stageClickScrollLabel_{{}, "Click Scroll:"};
    juce::TextEditor stageClickScrollEditor_;
    juce::Label stageClickScrollHintLabel_{{}, "(m:ss for click-only songs)"};
    juce::ToggleButton stageRemoteEnableToggle_{"Enable MD Remote Control"};
    juce::Label stageRemotePinLabel_{{}, "PIN:"};
    juce::TextEditor stageRemotePinEditor_;
    juce::Label stageRemoteHintLabel_{{}, "(optional 4-digit PIN)"};
    std::unique_ptr<StageQrCodeComponent, StageQrCodeDeleter> stageQrCode_;
    std::vector<StageViewPreset> stagePresets_;
    std::unique_ptr<juce::DialogWindow> stagePresetEditorWindow_;

    // Library Backup & Restore
    juce::Rectangle<int> backupCardBounds_;
    juce::Label backupSectionLabel_{{}, "LIBRARY BACKUP & RESTORE"};
    juce::Label backupInfoLabel_;
    juce::TextButton backupLibraryButton_{"Backup Library..."};
    juce::TextButton importBackupButton_{"Import Backup..."};
    juce::Label backupStatusLabel_;

    // MIDI & Keyboard Controls
    juce::Rectangle<int> midiCardBounds_;
    juce::Label midiSectionLabel_{{}, "MIDI & KEYBOARD CONTROLS"};
    juce::ToggleButton keyboardShortcutsToggle_{"Keyboard Shortcuts"};
    juce::TextButton resetKeysButton_{"Reset Keys"};
    juce::Label midiInputLabel_{{}, "MIDI Input:"};
    juce::ComboBox midiInputBox_;
    juce::TextButton refreshMidiButton_{"Refresh"};
    juce::Label midiProfileLabel_{{}, "MIDI Profile:"};
    juce::ComboBox midiProfileBox_;
    juce::Label midiOutputLabel_{{}, "MIDI Output:"};
    juce::ComboBox midiOutputBox_;
    juce::ToggleButton midiClockOutToggle_{"MIDI Clock"};
    juce::ToggleButton midiSectionCuesToggle_{"Section Cues"};
    juce::TextButton midiOutputTestButton_{"Test"};
    juce::Label midiStatusLabel_;
    juce::Label addControlLabel_{{}, "Add Control:"};
    juce::ComboBox addControlBox_;
    juce::Viewport midiRowsViewport_;
    std::unique_ptr<juce::Component> midiRowsContainer_;
    std::vector<std::unique_ptr<MidiMappingRowComponent, MidiRowDeleter>> midiRows_;
    std::set<ControlAction> addedOptionalActions_;
    std::vector<MidiInputDeviceInfo> cachedMidiDevices_;
    std::vector<MidiOutputDeviceInfo> cachedMidiOutputs_;
    std::vector<MidiDeviceProfileInfo> cachedMidiProfiles_;

    std::unique_ptr<juce::FileChooser> activeFileChooser_;
    std::thread backupWorker_;
    std::thread storageWorker_;
    std::atomic<bool> backupBusy_{false};
    std::atomic<bool> storageBusy_{false};

    void styleSectionLabel(juce::Label& lbl);
    void styleFieldLabel(juce::Label& lbl);
    void initAudioTab();
    void initStorageAndBackupTab();
    void initMidiAndShortcutsTab();
    void initStageDisplayTab();
    void refreshAudioSettings();
    void refreshStageDisplaySettings();
    void setStageQrCodeVisible(bool visible);
    void layoutAudioTab(juce::Rectangle<int> fullArea);
    void layoutStorageAndBackupTab(juce::Rectangle<int> fullArea);
    void layoutMidiAndShortcutsTab(juce::Rectangle<int> fullArea);
    void layoutStageDisplayTab(juce::Rectangle<int> fullArea);

    void updateTabVisibility();
    void populateGuideVoiceBox(const std::string& preferredVoiceId = "");
    void updateGuideVoiceStatusUi();
    void handlePreloadSelectedGuideVoice();
    void populateDevices();
    void updateExclusiveOutputUi();
    void populateMidiInputs();
    void populateMidiOutputs();
    void populateMidiProfiles();
    void populateAddControlDropdown();
    void rebuildVisibleMidiRows(std::optional<ControlAction> scrollToAction = std::nullopt);
    void layoutMidiRows();
    void refreshMidiMappingRows();
    void updateMidiStatusLabel(const std::string& activityOverride = "");
    void applySavedChannelRouting();
    void saveSetting(const std::string& key, const std::string& val);
    void refreshStorageInfo();
    void refreshChordStorageInfo();
    void setFileOperationsBusy(bool busy);
    void handleChooseStorageFolder();
    void handleResetStorageFolder();
    void confirmAndRunStorageMigration(const std::filesystem::path& targetRoot, bool isReset);
    void runStorageMigration(const std::filesystem::path& targetRoot, StorageMigrationMode mode);
    void handleChooseChordStorageFolder();
    void handleResetChordStorageFolder();
    void confirmAndRunChordStorageMigration(const std::filesystem::path& targetRoot, bool isReset);
    void runChordStorageMigration(const std::filesystem::path& targetRoot, StorageMigrationMode mode);
    void handleCompressWavsToFlac();
    void runCompressWavsToFlac();
    void handleBackupLibrary();
    void handleImportBackup();
    void runExportBackup(const std::string& destZipPath);
    void runImportBackup(const std::string& srcZipPath);
    void populateStagePresetBox();
    void applyStageServerToggle();
    void applyStageClickScrollSetting();
    void applyStageRemoteSettings();
    void openStagePresetEditorDialog();
    void persistStagePresets(const std::vector<StageViewPreset>& presets);
    std::string getStageViewsLandingUrl() const;
    std::string getSelectedStageUrl() const;
};

} // namespace tracks
