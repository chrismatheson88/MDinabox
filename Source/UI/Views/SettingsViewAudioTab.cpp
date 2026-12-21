#include "SettingsView.h"
#include "../../Common/AppTheme.h"
#include <cmath>

namespace tracks {

void SettingsView::initAudioTab() {
    // Device section
    styleSectionLabel(deviceSectionLabel_);
    styleFieldLabel(deviceLabel_);
    addAndMakeVisible(deviceBox_);
    deviceBox_.onChange = [this]() {
        const int selId = deviceBox_.getSelectedId();
        if (selId == 1) {
            audioEngine_.setFollowSystemDefaultOutput(true);
            saveSetting("audio.output_mode", "system_default");
            saveSetting("audio.device", "");
            applySavedChannelRouting();
            populateDevices();
        } else if (selId >= 100) {
            const size_t idx = static_cast<size_t>(selId - 100);
            if (idx < cachedOutputDeviceNames_.size()) {
                const std::string& name = cachedOutputDeviceNames_[idx];
                audioEngine_.selectOutputDevice(name);
                saveSetting("audio.output_mode", "manual");
                saveSetting("audio.device", name);
                applySavedChannelRouting();
                populateDevices();
            }
        }
    };

    refreshDevicesButton_.onClick = [this]() {
        audioEngine_.checkForAudioDeviceChanges(true);
        refreshAudioDeviceState();
    };
    addAndMakeVisible(refreshDevicesButton_);

    channelCountLabel_.setFont(juce::Font(juce::FontOptions(11.0f, juce::Font::plain)));
    channelCountLabel_.setColour(juce::Label::textColourId, AppTheme::accentGreen);
    addAndMakeVisible(channelCountLabel_);

    exclusiveOutputToggle_.setWantsKeyboardFocus(false);
    exclusiveOutputToggle_.setTooltip("Uses macOS CoreAudio Hog Mode to take exclusive control of the active output device, blocking Messages, system alerts, and other apps from playing through your live outputs.");
    exclusiveOutputToggle_.onClick = [this]() {
        const bool enabled = exclusiveOutputToggle_.getToggleState();
        saveSetting("audio.exclusive_output", enabled ? "1" : "0");
        audioEngine_.setExclusiveOutputEnabled(enabled);
        updateExclusiveOutputUi();
    };
    addAndMakeVisible(exclusiveOutputToggle_);

    exclusiveOutputStatusLabel_.setFont(juce::FontOptions(10.5f));
    exclusiveOutputStatusLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
    exclusiveOutputStatusLabel_.setJustificationType(juce::Justification::centredLeft);
    addAndMakeVisible(exclusiveOutputStatusLabel_);

    // Assets section
    styleSectionLabel(assetsSectionLabel_);

    styleFieldLabel(clickSoundLabel_);
    clickSoundBox_.onChange = [this]() {
        auto pack = clickSoundBox_.getText().toStdString();
        if (!pack.empty()) {
            audioEngine_.selectClickPack(pack);
            saveSetting("audio.click_pack", pack);
        }
    };
    addAndMakeVisible(clickSoundBox_);

    styleFieldLabel(voiceLabel_);
    voiceBox_.setTooltip("Kokoro neural voice for count-ins and section cues. Preloaded voices work instantly; other voices cache cues on demand when selected.");
    voiceBox_.onChange = [this]() {
        const int idx = voiceBox_.getSelectedId() - 1;
        if (idx >= 0 && idx < static_cast<int>(guideVoiceOptions_.size())) {
            const auto& voiceId = guideVoiceOptions_[static_cast<size_t>(idx)].id;
            audioEngine_.selectVoicePack(voiceId);
            saveSetting("audio.voice_pack", voiceId);
            updateGuideVoiceStatusUi();
        }
    };
    addAndMakeVisible(voiceBox_);

    preloadGuideVoiceButton_.setWantsKeyboardFocus(false);
    preloadGuideVoiceButton_.setTooltip("Permanently pre-generate all count-ins and section cues for the selected Guide Voice");
    preloadGuideVoiceButton_.onClick = [this]() { handlePreloadSelectedGuideVoice(); };
    addAndMakeVisible(preloadGuideVoiceButton_);

    testGuideVoiceButton_.setWantsKeyboardFocus(false);
    testGuideVoiceButton_.setTooltip("Preview the selected Guide Voice on the Guide channel");
    testGuideVoiceButton_.onClick = [this]() {
        const int idx = voiceBox_.getSelectedId() - 1;
        if (idx >= 0 && idx < static_cast<int>(guideVoiceOptions_.size())) {
            audioEngine_.testGuideVoice(guideVoiceOptions_[static_cast<size_t>(idx)].id);
        }
    };
    addAndMakeVisible(testGuideVoiceButton_);

    guideVoiceStatusLabel_.setFont(juce::FontOptions(10.5f));
    guideVoiceStatusLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
    guideVoiceStatusLabel_.setJustificationType(juce::Justification::centredLeft);
    addAndMakeVisible(guideVoiceStatusLabel_);

    announceSongNameToggle_.setWantsKeyboardFocus(false);
    announceSongNameToggle_.setTooltip("Read out the song title and key via local neural text-to-speech on the Guide channel when a song is selected");
    announceSongNameToggle_.onClick = [this]() {
        const bool enabled = announceSongNameToggle_.getToggleState();
        announceVoiceBox_.setEnabled(enabled);
        testAnnounceVoiceButton_.setEnabled(enabled);
        saveSetting("audio.announce_song_name", enabled ? "1" : "0");
        if (onAnnounceSongNameChanged) {
            onAnnounceSongNameChanged(enabled);
        }
    };
    addAndMakeVisible(announceSongNameToggle_);

    styleFieldLabel(announceVoiceLabel_);
    announcementVoiceOptions_ = AudioEngine::getAvailableAnnouncementVoices();
    for (size_t i = 0; i < announcementVoiceOptions_.size(); ++i) {
        announceVoiceBox_.addItem(announcementVoiceOptions_[i].displayName, static_cast<int>(i + 1));
    }
    announceVoiceBox_.onChange = [this]() {
        const int idx = announceVoiceBox_.getSelectedId() - 1;
        if (idx >= 0 && idx < static_cast<int>(announcementVoiceOptions_.size())) {
            const auto& voiceId = announcementVoiceOptions_[static_cast<size_t>(idx)].id;
            audioEngine_.setAnnouncementVoice(voiceId);
            saveSetting("audio.announce_voice", voiceId);
        }
    };
    addAndMakeVisible(announceVoiceBox_);

    testAnnounceVoiceButton_.setWantsKeyboardFocus(false);
    testAnnounceVoiceButton_.setTooltip("Preview the selected song announcement voice on the Guide channel");
    testAnnounceVoiceButton_.onClick = [this]() {
        audioEngine_.speakGuideText(AudioEngine::formatSongAnnouncement("House of the Lord", "Bb"));
    };
    addAndMakeVisible(testAnnounceVoiceButton_);

    // Volumes section
    styleSectionLabel(volumeSectionLabel_);

    auto setupVolSlider = [this](juce::Slider& s, const std::string& key) {
        s.setSliderStyle(juce::Slider::LinearHorizontal);
        s.setTextBoxStyle(juce::Slider::TextBoxRight, false, 50, 20);
        s.setRange(-30.0, 6.0, 0.5);
        s.setTextValueSuffix(" dB");
        s.setScrollWheelEnabled(false);
        addAndMakeVisible(s);
    };

    styleFieldLabel(masterVolLabel_);
    setupVolSlider(masterVolSlider_, "volume.master_db");
    masterVolSlider_.onValueChange = [this]() {
        float dbVal = static_cast<float>(masterVolSlider_.getValue());
        float lin = (dbVal <= -30.0f) ? 0.0f : std::pow(10.0f, dbVal / 20.0f);
        audioEngine_.setMasterGain(lin);
        saveSetting("volume.master_db", std::to_string(dbVal));
    };

    styleFieldLabel(clickVolLabel_);
    setupVolSlider(clickVolSlider_, "volume.click_db");
    clickVolSlider_.onValueChange = [this]() {
        float dbVal = static_cast<float>(clickVolSlider_.getValue());
        float lin = (dbVal <= -30.0f) ? 0.0f : std::pow(10.0f, dbVal / 20.0f);
        audioEngine_.setClickGain(lin);
        saveSetting("volume.click_db", std::to_string(dbVal));
    };

    styleFieldLabel(guideVolLabel_);
    setupVolSlider(guideVolSlider_, "volume.guide_db");
    guideVolSlider_.onValueChange = [this]() {
        float dbVal = static_cast<float>(guideVolSlider_.getValue());
        float lin = (dbVal <= -30.0f) ? 0.0f : std::pow(10.0f, dbVal / 20.0f);
        audioEngine_.setGuideGain(lin);
        saveSetting("volume.guide_db", std::to_string(dbVal));
    };

}

void SettingsView::refreshAudioSettings() {
    {
        const std::string exclVal = db_.getAppSetting("audio.exclusive_output", "0");
        const bool wantExcl = (exclVal == "1" || exclVal == "true");
        if (wantExcl != audioEngine_.isExclusiveOutputEnabled()) {
            audioEngine_.setExclusiveOutputEnabled(wantExcl);
        }
    }
    populateDevices();
    applySavedChannelRouting();

    // Populate Click Sound packs (supports WAV, MP3, M4A)
    auto clickPacks = audioEngine_.getAvailableClickPacks();
    clickSoundBox_.clear(juce::dontSendNotification);
    std::string savedClickPack = db_.getAppSetting("audio.click_pack", "");
    int selectedClickId = 1;
    for (size_t i = 0; i < clickPacks.size(); ++i) {
        clickSoundBox_.addItem(clickPacks[i], static_cast<int>(i + 1));
        if (!savedClickPack.empty() && clickPacks[i] == savedClickPack) {
            selectedClickId = static_cast<int>(i + 1);
        }
    }
    if (!clickPacks.empty()) {
        clickSoundBox_.setSelectedId(selectedClickId, juce::dontSendNotification);
        const auto& targetClick = clickPacks[static_cast<size_t>(selectedClickId - 1)];
        if (audioEngine_.getActiveClickPack() != targetClick) {
            audioEngine_.selectClickPack(targetClick);
        }
    }

    // Populate Guide Voice options (preloaded + on-demand cached Kokoro voices)
    std::string savedVoicePack = db_.getAppSetting("audio.voice_pack", "");
    const bool migratedLegacyVoice = (savedVoicePack == "playback_female" || savedVoicePack == "female");
    populateGuideVoiceBox(savedVoicePack);
    if (!guideVoiceOptions_.empty()) {
        const int idx = std::clamp(voiceBox_.getSelectedId() - 1, 0, static_cast<int>(guideVoiceOptions_.size()) - 1);
        const auto& targetVoice = guideVoiceOptions_[static_cast<size_t>(idx)].id;
        if (migratedLegacyVoice) {
            saveSetting("audio.voice_pack", targetVoice);
        }
        if (audioEngine_.getActiveVoicePack() != targetVoice) {
            audioEngine_.selectVoicePack(targetVoice);
        }
    }

    const std::string announceVal = db_.getAppSetting("audio.announce_song_name", "1");
    const bool announceOn = (announceVal != "0" && announceVal != "false");
    announceSongNameToggle_.setToggleState(announceOn, juce::dontSendNotification);
    announceVoiceBox_.setEnabled(announceOn);
    testAnnounceVoiceButton_.setEnabled(announceOn);

    const std::string savedAnnounceVoice = db_.getAppSetting("audio.announce_voice", "af_heart");
    int selectedAnnounceVoiceId = 1;
    for (size_t i = 0; i < announcementVoiceOptions_.size(); ++i) {
        if (announcementVoiceOptions_[i].id == savedAnnounceVoice) {
            selectedAnnounceVoiceId = static_cast<int>(i + 1);
            break;
        }
    }
    if (!announcementVoiceOptions_.empty()) {
        announceVoiceBox_.setSelectedId(selectedAnnounceVoiceId, juce::dontSendNotification);
        audioEngine_.setAnnouncementVoice(announcementVoiceOptions_[static_cast<size_t>(selectedAnnounceVoiceId - 1)].id);
    }

    float masterDb = 0.0f;
    try { masterDb = std::stof(db_.getAppSetting("volume.master_db", "0.0")); } catch (...) {}
    masterVolSlider_.setValue(masterDb, juce::dontSendNotification);

    float clickDb = 0.0f;
    try { clickDb = std::stof(db_.getAppSetting("volume.click_db", "0.0")); } catch (...) {}
    clickVolSlider_.setValue(clickDb, juce::dontSendNotification);

    float guideDb = 0.0f;
    try { guideDb = std::stof(db_.getAppSetting("volume.guide_db", "0.0")); } catch (...) {}
    guideVolSlider_.setValue(guideDb, juce::dontSendNotification);

}

void SettingsView::populateGuideVoiceBox(const std::string& preferredVoiceId) {
    guideVoiceOptions_ = audioEngine_.getAvailableGuideVoices();
    voiceBox_.clear(juce::dontSendNotification);

    std::string targetId = preferredVoiceId;
    if (targetId.empty() || targetId == "playback_female" || targetId == "female") {
        targetId = audioEngine_.getDefaultPreloadedGuideVoice();
    }

    int selectedId = 1;
    bool foundExact = false;
    for (size_t i = 0; i < guideVoiceOptions_.size(); ++i) {
        const auto& opt = guideVoiceOptions_[i];
        juce::String label(opt.displayName);
        if (opt.isPreloaded) {
            label += " - Preloaded";
        } else if (opt.isCached) {
            label += " - Cached";
        }
        voiceBox_.addItem(label, static_cast<int>(i + 1));
        if (opt.id == targetId) {
            selectedId = static_cast<int>(i + 1);
            foundExact = true;
        }
    }

    if (!foundExact && !guideVoiceOptions_.empty()) {
        const std::string defId = audioEngine_.getDefaultPreloadedGuideVoice();
        for (size_t i = 0; i < guideVoiceOptions_.size(); ++i) {
            if (guideVoiceOptions_[i].id == defId) {
                selectedId = static_cast<int>(i + 1);
                break;
            }
        }
    }

    if (!guideVoiceOptions_.empty()) {
        voiceBox_.setSelectedId(selectedId, juce::dontSendNotification);
    }
    updateGuideVoiceStatusUi();
}

void SettingsView::updateGuideVoiceStatusUi() {
    const bool preloading = audioEngine_.isPreloadingGuideVoice();
    const bool ttsReady = AudioEngine::isNeuralTtsAvailable();
    const int idx = voiceBox_.getSelectedId() - 1;
    if (idx < 0 || idx >= static_cast<int>(guideVoiceOptions_.size())) {
        preloadGuideVoiceButton_.setEnabled(false);
        testGuideVoiceButton_.setEnabled(false);
        guideVoiceStatusLabel_.setText("", juce::dontSendNotification);
        return;
    }

    const auto& opt = guideVoiceOptions_[static_cast<size_t>(idx)];
    testGuideVoiceButton_.setEnabled(opt.isPreloaded || opt.isCached || ttsReady);

    if (preloading) {
        preloadGuideVoiceButton_.setButtonText("Preloading...");
        preloadGuideVoiceButton_.setEnabled(false);
        return;
    }

    if (opt.isPreloaded) {
        preloadGuideVoiceButton_.setButtonText("Preloaded");
        preloadGuideVoiceButton_.setEnabled(false);
        guideVoiceStatusLabel_.setColour(juce::Label::textColourId, AppTheme::accentGreen);
        guideVoiceStatusLabel_.setText("Preloaded - all count-in and section cues ready offline.",
                                       juce::dontSendNotification);
    } else if (!ttsReady) {
        preloadGuideVoiceButton_.setButtonText("Preload");
        preloadGuideVoiceButton_.setEnabled(false);
        guideVoiceStatusLabel_.setColour(juce::Label::textColourId, AppTheme::warningAmber);
        guideVoiceStatusLabel_.setText("Kokoro TTS weights not found in assets/tts/.",
                                       juce::dontSendNotification);
    } else if (opt.isCached) {
        preloadGuideVoiceButton_.setButtonText("Preload");
        preloadGuideVoiceButton_.setEnabled(true);
        guideVoiceStatusLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
        guideVoiceStatusLabel_.setText("Cached on demand - missing cues generate automatically, or click Preload for full pack.",
                                       juce::dontSendNotification);
    } else {
        preloadGuideVoiceButton_.setButtonText("Preload");
        preloadGuideVoiceButton_.setEnabled(true);
        guideVoiceStatusLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
        guideVoiceStatusLabel_.setText("On demand - cues cache automatically when selected, or click Preload for full pack.",
                                       juce::dontSendNotification);
    }
}

void SettingsView::handlePreloadSelectedGuideVoice() {
    if (audioEngine_.isPreloadingGuideVoice()) return;
    const int idx = voiceBox_.getSelectedId() - 1;
    if (idx < 0 || idx >= static_cast<int>(guideVoiceOptions_.size())) return;
    const std::string voiceId = guideVoiceOptions_[static_cast<size_t>(idx)].id;
    if (audioEngine_.isGuideVoicePreloaded(voiceId)) {
        populateGuideVoiceBox(voiceId);
        return;
    }

    preloadGuideVoiceButton_.setButtonText("Preloading...");
    preloadGuideVoiceButton_.setEnabled(false);
    guideVoiceStatusLabel_.setColour(juce::Label::textColourId, AppTheme::warningAmber);
    guideVoiceStatusLabel_.setText("Starting Kokoro voice preload...", juce::dontSendNotification);

    juce::Component::SafePointer<SettingsView> safeThis(this);
    audioEngine_.preloadGuideVoice(
        voiceId,
        [safeThis](int /*done*/, int /*total*/, const std::string& status) {
            juce::MessageManager::callAsync([safeThis, status]() {
                if (safeThis == nullptr) return;
                safeThis->guideVoiceStatusLabel_.setColour(juce::Label::textColourId, AppTheme::warningAmber);
                safeThis->guideVoiceStatusLabel_.setText(juce::String::fromUTF8(status.c_str()),
                                                         juce::dontSendNotification);
            });
        },
        [safeThis, voiceId](bool success, const std::string& msg) {
            juce::MessageManager::callAsync([safeThis, voiceId, success, msg]() {
                if (safeThis == nullptr) return;
                safeThis->populateGuideVoiceBox(voiceId);
                safeThis->guideVoiceStatusLabel_.setColour(juce::Label::textColourId,
                                                           success ? AppTheme::accentGreen : AppTheme::dangerRed);
                safeThis->guideVoiceStatusLabel_.setText(juce::String::fromUTF8(msg.c_str()),
                                                         juce::dontSendNotification);
            });
        });
}

void SettingsView::refreshAudioDeviceState() {
    populateDevices();
    applySavedChannelRouting();
}

void SettingsView::populateDevices() {
    deviceBox_.clear(juce::dontSendNotification);
    cachedOutputDeviceNames_.clear();

    auto devices = audioEngine_.getAvailableOutputDevices();
    const std::string sysDefault = audioEngine_.getSystemDefaultOutputDeviceName();
    const std::string activeName = audioEngine_.getCurrentOutputDeviceName();
    const bool followSystem = audioEngine_.isFollowingSystemDefaultOutput();
    const std::string preferredName = audioEngine_.getPreferredOutputDeviceName();

    juce::String sysLabel = "System Default";
    if (!sysDefault.empty()) {
        sysLabel += " (" + juce::String::fromUTF8(sysDefault.c_str()) + ")";
    }
    deviceBox_.addItem(sysLabel, 1);
    if (!devices.empty()) {
        deviceBox_.addSeparator();
    }

    int selId = 1;
    bool preferredFound = false;
    for (size_t i = 0; i < devices.size(); ++i) {
        const int itemId = 100 + static_cast<int>(i);
        cachedOutputDeviceNames_.push_back(devices[i].name);
        deviceBox_.addItem(juce::String::fromUTF8(devices[i].name.c_str()), itemId);
        if (!followSystem && !preferredName.empty() && devices[i].name == preferredName) {
            selId = itemId;
            preferredFound = true;
        }
    }

    if (!followSystem && !preferredName.empty() && !preferredFound) {
        const int missingId = 9999;
        deviceBox_.addSeparator();
        deviceBox_.addItem(juce::String::fromUTF8(preferredName.c_str()) + " (Disconnected)", missingId);
        selId = missingId;
    }

    deviceBox_.setSelectedId(selId, juce::dontSendNotification);

    const int chCount = audioEngine_.getCurrentOutputChannels();
    if (activeName.empty()) {
        channelCountLabel_.setColour(juce::Label::textColourId, AppTheme::warningAmber);
        channelCountLabel_.setText("No audio output device available (will auto-connect when plugged in)",
                                   juce::dontSendNotification);
    } else if (followSystem) {
        channelCountLabel_.setColour(juce::Label::textColourId, AppTheme::accentGreen);
        channelCountLabel_.setText("Active: " + juce::String::fromUTF8(activeName.c_str()) +
                                       " (" + juce::String(chCount) + " ch) - Following macOS System Audio",
                                   juce::dontSendNotification);
    } else if (!preferredFound && !preferredName.empty()) {
        channelCountLabel_.setColour(juce::Label::textColourId, AppTheme::warningAmber);
        channelCountLabel_.setText("Using fallback: " + juce::String::fromUTF8(activeName.c_str()) +
                                       " (" + juce::String(chCount) + " ch) - Waiting for " +
                                       juce::String::fromUTF8(preferredName.c_str()),
                                   juce::dontSendNotification);
    } else {
        channelCountLabel_.setColour(juce::Label::textColourId, AppTheme::accentGreen);
        channelCountLabel_.setText("Available Channels: " + juce::String(chCount),
                                   juce::dontSendNotification);
    }

    updateExclusiveOutputUi();
}

void SettingsView::updateExclusiveOutputUi() {
    const bool enabled = audioEngine_.isExclusiveOutputEnabled();
    exclusiveOutputToggle_.setToggleState(enabled, juce::dontSendNotification);

    const auto status = audioEngine_.getExclusiveOutputStatus();
    juce::Colour col = AppTheme::textMuted;
    if (enabled) {
        if (status == AudioEngine::ExclusiveOutputStatus::Active) {
            col = AppTheme::accentGreen;
        } else {
            col = AppTheme::warningAmber;
        }
    }
    exclusiveOutputStatusLabel_.setColour(juce::Label::textColourId, col);
    exclusiveOutputStatusLabel_.setText(
        juce::String::fromUTF8(audioEngine_.getExclusiveOutputStatusText().c_str()),
        juce::dontSendNotification);
}

void SettingsView::applySavedChannelRouting() {
    const int numChannels = std::max(1, audioEngine_.getCurrentOutputChannels());

    int clickCh = 0;
    try { clickCh = std::stoi(db_.getAppSetting("volume.channel.click_db", "0")); } catch (...) {}
    clickCh = std::clamp(clickCh, 0, numChannels - 1);
    audioEngine_.setClickChannel(clickCh);

    int guideCh = 0;
    try { guideCh = std::stoi(db_.getAppSetting("volume.channel.guide_db", "0")); } catch (...) {}
    guideCh = std::clamp(guideCh, 0, numChannels - 1);
    audioEngine_.setGuideChannel(guideCh);
}


void SettingsView::layoutAudioTab(juce::Rectangle<int> fullArea) {
    const int rowH = 26;
    const int gap = 8;
    auto col = fullArea.withWidth(std::min(760, fullArea.getWidth()));

    // Card 1: Audio Output Device
    audioDeviceCardBounds_ = col.removeFromTop(std::min(156, col.getHeight()));
    {
        auto card = audioDeviceCardBounds_.reduced(16, 12);
        deviceSectionLabel_.setBounds(card.removeFromTop(20));
        card.removeFromTop(gap);
        auto dRow = card.removeFromTop(rowH);
        deviceLabel_.setBounds(dRow.removeFromLeft(120));
        refreshDevicesButton_.setBounds(dRow.removeFromRight(84));
        dRow.removeFromRight(8);
        deviceBox_.setBounds(dRow);
        card.removeFromTop(6);
        channelCountLabel_.setBounds(card.removeFromTop(18));
        card.removeFromTop(6);
        exclusiveOutputToggle_.setBounds(card.removeFromTop(24));
        card.removeFromTop(2);
        exclusiveOutputStatusLabel_.setBounds(card.removeFromTop(18));
    }

    col.removeFromTop(14);

    // Card 2: Metronome & Guide
    audioAssetsCardBounds_ = col.removeFromTop(std::min(222, col.getHeight()));
    {
        auto card = audioAssetsCardBounds_.reduced(16, 12);
        assetsSectionLabel_.setBounds(card.removeFromTop(20));
        card.removeFromTop(gap);
        auto asRow1 = card.removeFromTop(rowH);
        clickSoundLabel_.setBounds(asRow1.removeFromLeft(120));
        clickSoundBox_.setBounds(asRow1.removeFromLeft(std::min(300, asRow1.getWidth())));

        card.removeFromTop(gap);
        auto asRow2 = card.removeFromTop(rowH);
        voiceLabel_.setBounds(asRow2.removeFromLeft(120));
        testGuideVoiceButton_.setBounds(asRow2.removeFromRight(68));
        asRow2.removeFromRight(6);
        preloadGuideVoiceButton_.setBounds(asRow2.removeFromRight(88));
        asRow2.removeFromRight(8);
        voiceBox_.setBounds(asRow2);

        card.removeFromTop(3);
        auto guideStatusRow = card.removeFromTop(16);
        guideStatusRow.removeFromLeft(120);
        guideVoiceStatusLabel_.setBounds(guideStatusRow);

        card.removeFromTop(gap);
        announceSongNameToggle_.setBounds(card.removeFromTop(24));

        card.removeFromTop(6);
        auto asRow3 = card.removeFromTop(rowH);
        announceVoiceLabel_.setBounds(asRow3.removeFromLeft(120));
        testAnnounceVoiceButton_.setBounds(asRow3.removeFromRight(68));
        asRow3.removeFromRight(8);
        announceVoiceBox_.setBounds(asRow3);
    }

    col.removeFromTop(14);

    // Card 3: Default Volumes
    audioVolumeCardBounds_ = col.removeFromTop(std::min(156, col.getHeight()));
    {
        auto card = audioVolumeCardBounds_.reduced(16, 12);
        volumeSectionLabel_.setBounds(card.removeFromTop(20));
        card.removeFromTop(gap);
        auto vRow1 = card.removeFromTop(rowH);
        masterVolLabel_.setBounds(vRow1.removeFromLeft(120));
        masterVolSlider_.setBounds(vRow1);

        card.removeFromTop(gap);
        auto vRow2 = card.removeFromTop(rowH);
        clickVolLabel_.setBounds(vRow2.removeFromLeft(120));
        clickVolSlider_.setBounds(vRow2);

        card.removeFromTop(gap);
        auto vRow3 = card.removeFromTop(rowH);
        guideVolLabel_.setBounds(vRow3.removeFromLeft(120));
        guideVolSlider_.setBounds(vRow3);
    }
}

} // namespace tracks
