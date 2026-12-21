#include "SettingsView.h"
#include "../../Common/AppTheme.h"

namespace tracks {

SettingsView::SettingsView(DatabaseService& db,
                           AudioEngine& audioEngine,
                           ControlSurfaceService& controlSurface,
                           StageDisplayServer* stageDisplayServer)
    : db_(db), audioEngine_(audioEngine), controlSurface_(controlSurface), stageDisplayServer_(stageDisplayServer) {
    setOpaque(true);

    titleLabel_.setFont(juce::Font(juce::FontOptions(18.0f, juce::Font::bold)));
    titleLabel_.setColour(juce::Label::textColourId, AppTheme::textLight);
    addAndMakeVisible(titleLabel_);

    auto setupSubTab = [this](juce::TextButton& btn, SettingsTab tab) {
        btn.setWantsKeyboardFocus(false);
        btn.onClick = [this, tab]() { selectTab(tab); };
        addAndMakeVisible(btn);
    };
    setupSubTab(audioTabButton_, SettingsTab::Audio);
    setupSubTab(storageTabButton_, SettingsTab::StorageAndBackup);
    setupSubTab(midiTabButton_, SettingsTab::MidiAndShortcuts);
    setupSubTab(stageTabButton_, SettingsTab::StageDisplay);

    initAudioTab();
    initStorageAndBackupTab();
    initMidiAndShortcutsTab();
    initStageDisplayTab();

    refreshSettings();
    updateTabVisibility();
}

void SettingsView::styleSectionLabel(juce::Label& lbl) {
    lbl.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::bold)));
    lbl.setColour(juce::Label::textColourId, AppTheme::tabSettingsAccent.interpolatedWith(AppTheme::textLight, 0.28f));
    addAndMakeVisible(lbl);
}

void SettingsView::styleFieldLabel(juce::Label& lbl) {
    lbl.setFont(juce::Font(juce::FontOptions(11.0f, juce::Font::bold)));
    lbl.setColour(juce::Label::textColourId, AppTheme::textMuted);
    addAndMakeVisible(lbl);
}

void SettingsView::selectTab(SettingsTab tab) {
    if (activeTab_ == tab) return;
    if (activeTab_ == SettingsTab::MidiAndShortcuts) {
        controlSurface_.cancelMidiLearn();
        controlSurface_.cancelKeyLearn();
        refreshMidiMappingRows();
        updateMidiStatusLabel();
    }
    activeTab_ = tab;
    updateTabVisibility();
    resized();
    repaint();
}

void SettingsView::updateTabVisibility() {
    auto styleTab = [this](juce::TextButton& btn, SettingsTab tab) {
        const bool active = (activeTab_ == tab);
        btn.setColour(juce::TextButton::buttonColourId,
                      active ? AppTheme::tabSettingsAccent.darker(0.22f) : AppTheme::bgPanel);
        btn.setColour(juce::TextButton::textColourOffId,
                      active ? juce::Colours::white : AppTheme::textMuted);
    };
    styleTab(audioTabButton_, SettingsTab::Audio);
    styleTab(storageTabButton_, SettingsTab::StorageAndBackup);
    styleTab(midiTabButton_, SettingsTab::MidiAndShortcuts);
    styleTab(stageTabButton_, SettingsTab::StageDisplay);

    const bool showAudio = (activeTab_ == SettingsTab::Audio);
    deviceSectionLabel_.setVisible(showAudio);
    deviceLabel_.setVisible(showAudio);
    deviceBox_.setVisible(showAudio);
    refreshDevicesButton_.setVisible(showAudio);
    channelCountLabel_.setVisible(showAudio);
    exclusiveOutputToggle_.setVisible(showAudio);
    exclusiveOutputStatusLabel_.setVisible(showAudio);
    assetsSectionLabel_.setVisible(showAudio);
    clickSoundLabel_.setVisible(showAudio);
    clickSoundBox_.setVisible(showAudio);
    voiceLabel_.setVisible(showAudio);
    voiceBox_.setVisible(showAudio);
    preloadGuideVoiceButton_.setVisible(showAudio);
    testGuideVoiceButton_.setVisible(showAudio);
    guideVoiceStatusLabel_.setVisible(showAudio);
    announceSongNameToggle_.setVisible(showAudio);
    announceVoiceLabel_.setVisible(showAudio);
    announceVoiceBox_.setVisible(showAudio);
    testAnnounceVoiceButton_.setVisible(showAudio);
    volumeSectionLabel_.setVisible(showAudio);
    masterVolLabel_.setVisible(showAudio);
    masterVolSlider_.setVisible(showAudio);
    clickVolLabel_.setVisible(showAudio);
    clickVolSlider_.setVisible(showAudio);
    guideVolLabel_.setVisible(showAudio);
    guideVolSlider_.setVisible(showAudio);

    const bool showStorage = (activeTab_ == SettingsTab::StorageAndBackup);
    storageSectionLabel_.setVisible(showStorage);
    storagePathLabel_.setVisible(showStorage);
    storageStatsLabel_.setVisible(showStorage);
    chooseStorageButton_.setVisible(showStorage);
    resetStorageButton_.setVisible(showStorage);
    compressWavsButton_.setVisible(showStorage);
    storageStatusLabel_.setVisible(showStorage);
    chordStorageSectionLabel_.setVisible(showStorage);
    chordStoragePathLabel_.setVisible(showStorage);
    chordStorageStatsLabel_.setVisible(showStorage);
    chooseChordStorageButton_.setVisible(showStorage);
    resetChordStorageButton_.setVisible(showStorage);
    chordStorageStatusLabel_.setVisible(showStorage);
    backupSectionLabel_.setVisible(showStorage);
    backupInfoLabel_.setVisible(showStorage);
    backupLibraryButton_.setVisible(showStorage);
    importBackupButton_.setVisible(showStorage);
    backupStatusLabel_.setVisible(showStorage);

    const bool showMidi = (activeTab_ == SettingsTab::MidiAndShortcuts);
    midiSectionLabel_.setVisible(showMidi);
    keyboardShortcutsToggle_.setVisible(showMidi);
    resetKeysButton_.setVisible(showMidi);
    midiInputLabel_.setVisible(showMidi);
    midiInputBox_.setVisible(showMidi);
    refreshMidiButton_.setVisible(showMidi);
    midiProfileLabel_.setVisible(showMidi);
    midiProfileBox_.setVisible(showMidi);
    midiOutputLabel_.setVisible(showMidi);
    midiOutputBox_.setVisible(showMidi);
    midiClockOutToggle_.setVisible(showMidi);
    midiSectionCuesToggle_.setVisible(showMidi);
    midiOutputTestButton_.setVisible(showMidi);
    midiStatusLabel_.setVisible(showMidi);
    addControlLabel_.setVisible(showMidi);
    addControlBox_.setVisible(showMidi);
    midiRowsViewport_.setVisible(showMidi);

    const bool showStage = (activeTab_ == SettingsTab::StageDisplay);
    stageSectionLabel_.setVisible(showStage);
    stageStatusBadgeLabel_.setVisible(showStage);
    stageEnableToggle_.setVisible(showStage);
    stagePortLabel_.setVisible(showStage);
    stagePortEditor_.setVisible(showStage);
    stageConfigureViewsButton_.setVisible(showStage);
    stagePresetLabel_.setVisible(showStage);
    stagePresetBox_.setVisible(showStage);
    stageCopyUrlButton_.setVisible(showStage);
    stageOpenBrowserButton_.setVisible(showStage);
    stageUrlLabel_.setVisible(showStage);
    stageClickScrollLabel_.setVisible(showStage);
    stageClickScrollEditor_.setVisible(showStage);
    stageClickScrollHintLabel_.setVisible(showStage);
    stageRemoteEnableToggle_.setVisible(showStage);
    stageRemotePinLabel_.setVisible(showStage);
    stageRemotePinEditor_.setVisible(showStage);
    stageRemoteHintLabel_.setVisible(showStage);
    setStageQrCodeVisible(showStage);
}

SettingsView::~SettingsView() {
    stagePresetEditorWindow_.reset();
    controlSurface_.cancelMidiLearn();
    controlSurface_.cancelKeyLearn();
    controlSurface_.onMidiLearned = nullptr;
    controlSurface_.onMidiActivity = nullptr;
    if (backupWorker_.joinable()) {
        backupWorker_.join();
    }
    if (storageWorker_.joinable()) {
        storageWorker_.join();
    }
}

void SettingsView::refreshSettings() {
    refreshAudioSettings();
    keyboardShortcutsToggle_.setToggleState(controlSurface_.isKeyboardShortcutsEnabled(), juce::dontSendNotification);
    refreshMidiDeviceState();
    refreshStageDisplaySettings();
    refreshStorageInfo();
}

void SettingsView::saveSetting(const std::string& key, const std::string& val) {
    db_.setAppSetting(key, val);
}

void SettingsView::paint(juce::Graphics& g) {
    AppTheme::paintTintedPageBackground(g, getLocalBounds(), AppTheme::pageBgSettings, AppTheme::tabSettingsAccent);

    if (tabDividerY_ > 0) {
        g.setColour(AppTheme::borderCol.interpolatedWith(AppTheme::tabSettingsAccent, 0.25f));
        g.drawHorizontalLine(tabDividerY_, 24.0f, static_cast<float>(getWidth() - 24));
    }

    auto drawCard = [&](const juce::Rectangle<int>& bounds) {
        if (bounds.isEmpty()) return;
        auto r = bounds.toFloat().reduced(0.5f);
        g.setColour(AppTheme::bgPanel.interpolatedWith(AppTheme::pageBgSettings, 0.35f));
        g.fillRoundedRectangle(r, 6.0f);
        g.setColour(AppTheme::borderCol.interpolatedWith(AppTheme::tabSettingsAccent, 0.25f));
        g.drawRoundedRectangle(r, 6.0f, 1.0f);
    };

    drawCard(audioDeviceCardBounds_);
    drawCard(audioAssetsCardBounds_);
    drawCard(audioVolumeCardBounds_);
    drawCard(storageCardBounds_);
    drawCard(chordStorageCardBounds_);
    drawCard(stageDisplayCardBounds_);
    drawCard(backupCardBounds_);
    drawCard(midiCardBounds_);
}

void SettingsView::resized() {
    auto fullArea = getLocalBounds().reduced(24);

    titleLabel_.setBounds(fullArea.removeFromTop(28));
    fullArea.removeFromTop(10);

    // 4 sub-tabs: Audio | Storage & Backup | MIDI & Shortcuts | Stage Display
    auto tabRow = fullArea.removeFromTop(30);
    audioTabButton_.setBounds(tabRow.removeFromLeft(110));
    tabRow.removeFromLeft(6);
    storageTabButton_.setBounds(tabRow.removeFromLeft(152));
    tabRow.removeFromLeft(6);
    midiTabButton_.setBounds(tabRow.removeFromLeft(148));
    tabRow.removeFromLeft(6);
    stageTabButton_.setBounds(tabRow.removeFromLeft(132));

    fullArea.removeFromTop(10);
    tabDividerY_ = fullArea.getY();
    fullArea.removeFromTop(16);

    audioDeviceCardBounds_ = {};
    audioAssetsCardBounds_ = {};
    audioVolumeCardBounds_ = {};
    storageCardBounds_ = {};
    chordStorageCardBounds_ = {};
    backupCardBounds_ = {};
    midiCardBounds_ = {};
    stageDisplayCardBounds_ = {};

    if (activeTab_ == SettingsTab::Audio) {
        layoutAudioTab(fullArea);
    } else if (activeTab_ == SettingsTab::StorageAndBackup) {
        layoutStorageAndBackupTab(fullArea);
    } else if (activeTab_ == SettingsTab::MidiAndShortcuts) {
        layoutMidiAndShortcutsTab(fullArea);
    } else if (activeTab_ == SettingsTab::StageDisplay) {
        layoutStageDisplayTab(fullArea);
    }
}

} // namespace tracks
