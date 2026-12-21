#include "SettingsView.h"
#include "../../Common/AppTheme.h"
#include "../../Common/QrCodeGenerator.h"
#include "../../Services/AudioAttachmentService.h"
#include "../../Services/ChordProService.h"
#include "../../Services/LibraryBackupService.h"
#include <cmath>

namespace tracks {

class SettingsView::StageQrCodeComponent : public juce::Component,
                                           public juce::SettableTooltipClient {
public:
    explicit StageQrCodeComponent(bool allowEnlarge = true)
        : allowEnlarge_(allowEnlarge) {
        setWantsKeyboardFocus(false);
        if (allowEnlarge_) {
            setMouseCursor(juce::MouseCursor::PointingHandCursor);
        }
    }

    void setUrl(const std::string& url, bool serverRunning) {
        const bool urlChanged = (url != url_);
        const bool stateChanged = (serverRunning != serverRunning_);
        if (!urlChanged && !stateChanged) return;

        url_ = url;
        serverRunning_ = serverRunning;
        if (urlChanged) {
            matrix_ = url_.empty() ? QrCodeMatrix{} : QrCodeGenerator::encodeText(url_);
        }

        if (allowEnlarge_) {
            juce::String tip = "Scan to open " + juce::String(url_) + " (click to enlarge)";
            if (!serverRunning_) {
                tip += " - enable Stage Server to connect";
            }
            setTooltip(tip);
        }
        repaint();
    }

    void paint(juce::Graphics& g) override {
        auto bounds = getLocalBounds();
        const int captionH = allowEnlarge_ ? 14 : 0;
        auto qrArea = bounds.withTrimmedBottom(captionH);
        const int side = std::min(qrArea.getWidth(), qrArea.getHeight());
        auto qrBox = qrArea.withSizeKeepingCentre(side, side);

        // Crisp pure-white rounded card for maximum scanner contrast
        g.setColour(juce::Colours::white);
        g.fillRoundedRectangle(qrBox.toFloat(), 5.0f);

        const juce::Colour borderCol = serverRunning_
            ? AppTheme::accentGreen.withAlpha(0.75f)
            : (isHovered_ ? AppTheme::primaryBlue.withAlpha(0.7f) : AppTheme::borderCol);
        g.setColour(borderCol);
        g.drawRoundedRectangle(qrBox.toFloat().reduced(0.5f), 5.0f, 1.25f);

        if (!matrix_.empty() && side >= 24) {
            // Guarantee >= 3 modules of white quiet zone around the QR matrix
            const int modulePx = std::max(1, side / (matrix_.size + 6));
            const int gridPx = matrix_.size * modulePx;
            const int originX = qrBox.getX() + (qrBox.getWidth() - gridPx) / 2;
            const int originY = qrBox.getY() + (qrBox.getHeight() - gridPx) / 2;

            g.setColour(juce::Colours::black);
            for (int y = 0; y < matrix_.size; ++y) {
                for (int x = 0; x < matrix_.size; ++x) {
                    if (matrix_.getModule(x, y)) {
                        g.fillRect(originX + x * modulePx,
                                   originY + y * modulePx,
                                   modulePx,
                                   modulePx);
                    }
                }
            }
        } else {
            g.setColour(juce::Colour(0xFF475569));
            g.setFont(juce::FontOptions(10.5f, juce::Font::plain));
            g.drawText("No QR", qrBox, juce::Justification::centred);
        }

        if (allowEnlarge_) {
            auto capArea = bounds.removeFromBottom(captionH);
            g.setColour(serverRunning_ ? AppTheme::textLight : AppTheme::textMuted);
            g.setFont(juce::FontOptions(10.0f, juce::Font::bold));
            g.drawText("Scan /views", capArea, juce::Justification::centred, false);
        }
    }

    void mouseEnter(const juce::MouseEvent&) override {
        if (!allowEnlarge_) return;
        isHovered_ = true;
        repaint();
    }

    void mouseExit(const juce::MouseEvent&) override {
        if (!allowEnlarge_) return;
        isHovered_ = false;
        repaint();
    }

    void mouseUp(const juce::MouseEvent& e) override {
        if (!allowEnlarge_ || matrix_.empty()) return;
        if (!getLocalBounds().contains(e.getPosition())) return;

        class LargeQrPopup : public juce::Component {
        public:
            LargeQrPopup(const std::string& url, bool running) {
                titleLabel_.setText("Stage Display - All Views", juce::dontSendNotification);
                titleLabel_.setFont(juce::FontOptions(13.5f, juce::Font::bold));
                titleLabel_.setColour(juce::Label::textColourId, AppTheme::textLight);
                titleLabel_.setJustificationType(juce::Justification::centred);
                addAndMakeVisible(titleLabel_);

                qr_.setUrl(url, running);
                addAndMakeVisible(qr_);

                urlLabel_.setText(juce::String(url), juce::dontSendNotification);
                urlLabel_.setFont(juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), 11.5f, juce::Font::plain));
                urlLabel_.setColour(juce::Label::textColourId,
                                    running ? juce::Colour(0xFF7DD3FC) : AppTheme::textMuted);
                urlLabel_.setJustificationType(juce::Justification::centred);
                addAndMakeVisible(urlLabel_);

                hintLabel_.setText(running
                                       ? "Point your phone or tablet camera to open /views"
                                       : "Enable Stage Server in Settings before scanning",
                                   juce::dontSendNotification);
                hintLabel_.setFont(juce::FontOptions(11.0f, juce::Font::plain));
                hintLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
                hintLabel_.setJustificationType(juce::Justification::centred);
                addAndMakeVisible(hintLabel_);

                setSize(288, 332);
            }

            void paint(juce::Graphics& g) override {
                g.fillAll(AppTheme::bgPanel);
            }

            void resized() override {
                auto r = getLocalBounds().reduced(12, 10);
                titleLabel_.setBounds(r.removeFromTop(20));
                r.removeFromTop(6);
                hintLabel_.setBounds(r.removeFromBottom(18));
                urlLabel_.setBounds(r.removeFromBottom(20));
                r.removeFromBottom(6);
                const int qrSide = std::min(r.getWidth(), r.getHeight());
                qr_.setBounds(r.withSizeKeepingCentre(qrSide, qrSide));
            }

        private:
            juce::Label titleLabel_;
            StageQrCodeComponent qr_{false};
            juce::Label urlLabel_;
            juce::Label hintLabel_;
        };

        auto popup = std::make_unique<LargeQrPopup>(url_, serverRunning_);
        juce::CallOutBox::launchAsynchronously(std::move(popup), getScreenBounds(), nullptr);
    }

private:
    bool allowEnlarge_ = true;
    bool serverRunning_ = false;
    bool isHovered_ = false;
    std::string url_;
    QrCodeMatrix matrix_;
};

class SettingsView::MidiMappingRowComponent : public juce::Component {
public:
    MidiMappingRowComponent(const ControlActionMeta& meta,
                            std::function<void(ControlAction)> onKeyLearnClicked,
                            std::function<void(ControlAction)> onKeyClearClicked,
                            std::function<void(ControlAction)> onLearnClicked,
                            std::function<void(ControlAction)> onClearClicked)
        : action_(meta.action),
          isDefaultVisible_(meta.isDefaultVisible),
          isContinuousCc_(meta.isContinuousCc),
          onKeyLearnClicked_(std::move(onKeyLearnClicked)),
          onKeyClearClicked_(std::move(onKeyClearClicked)),
          onLearnClicked_(std::move(onLearnClicked)),
          onClearClicked_(std::move(onClearClicked)) {
        nameLabel_.setText(meta.displayName, juce::dontSendNotification);
        nameLabel_.setFont(juce::Font(juce::FontOptions(11.5f, juce::Font::bold)));
        nameLabel_.setColour(juce::Label::textColourId, AppTheme::textLight);
        nameLabel_.setJustificationType(juce::Justification::centredLeft);
        nameLabel_.setMinimumHorizontalScale(0.75f);
        addAndMakeVisible(nameLabel_);

        keyButton_.setWantsKeyboardFocus(false);
        if (isContinuousCc_) {
            keyButton_.setButtonText("MIDI CC Only");
            keyButton_.setEnabled(false);
            keyButton_.setTooltip("Continuous volume faders can only be mapped to a MIDI CC (0-127)");
        } else {
            keyButton_.setTooltip("Click to assign keyboard shortcut (right-click to clear)");
            keyButton_.onClick = [this]() {
                if (onKeyLearnClicked_) onKeyLearnClicked_(action_);
            };
            keyButton_.addMouseListener(this, false);
        }
        addAndMakeVisible(keyButton_);

        midiButton_.setWantsKeyboardFocus(false);
        midiButton_.setTooltip(isContinuousCc_
                                   ? "Click to learn MIDI CC fader/knob (0-127) (right-click to clear)"
                                   : "Click to learn MIDI trigger (right-click to clear)");
        midiButton_.onClick = [this]() {
            if (onLearnClicked_) onLearnClicked_(action_);
        };
        midiButton_.addMouseListener(this, false);
        addAndMakeVisible(midiButton_);

        clearButton_.setWantsKeyboardFocus(false);
        clearButton_.setTooltip(isDefaultVisible_ ? "Clear MIDI mapping" : "Clear mapping / remove optional control");
        clearButton_.onClick = [this]() {
            if (onClearClicked_) onClearClicked_(action_);
        };
        addAndMakeVisible(clearButton_);
    }

    ~MidiMappingRowComponent() override {
        keyButton_.removeMouseListener(this);
        midiButton_.removeMouseListener(this);
    }

    ControlAction getAction() const { return action_; }

    void mouseUp(const juce::MouseEvent& e) override {
        if (!e.mods.isPopupMenu()) return;
        if (e.eventComponent == &keyButton_ && !isKeyLearning_ && !isContinuousCc_) {
            if (onKeyClearClicked_) onKeyClearClicked_(action_);
        } else if (e.eventComponent == &midiButton_ && !isMidiLearning_) {
            if (onClearClicked_) onClearClicked_(action_);
        }
    }

    void updateState(const std::optional<KeyBinding>& keyBinding,
                     bool isKeyLearning,
                     const std::optional<MidiBinding>& binding,
                     bool isMidiLearning) {
        isKeyLearning_ = isKeyLearning;
        isMidiLearning_ = isMidiLearning;
        const bool hasKey = !isContinuousCc_ && keyBinding.has_value() && keyBinding->isValid();
        const bool hasBind = binding.has_value() && binding->isValid();

        if (isContinuousCc_) {
            keyButton_.setButtonText("MIDI CC Only");
            keyButton_.setEnabled(false);
            keyButton_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel);
            keyButton_.setColour(juce::TextButton::textColourOffId, AppTheme::textMuted.withAlpha(0.65f));
        } else if (isKeyLearning) {
            keyButton_.setEnabled(true);
            keyButton_.setButtonText("Cancel");
            keyButton_.setColour(juce::TextButton::buttonColourId, AppTheme::warningAmber.darker(0.25f));
            keyButton_.setColour(juce::TextButton::textColourOffId, juce::Colours::white);
            keyButton_.setTooltip("Click to cancel key assignment");
        } else {
            keyButton_.setEnabled(true);
            keyButton_.setButtonText(hasKey ? keyBinding->toDisplayString() : "No Key Set");
            keyButton_.setColour(juce::TextButton::buttonColourId, AppTheme::bgInput);
            keyButton_.setColour(juce::TextButton::textColourOffId, hasKey ? AppTheme::textLight : AppTheme::textMuted);
            keyButton_.setTooltip("Click to assign keyboard shortcut (right-click to clear)");
        }

        if (isMidiLearning) {
            midiButton_.setButtonText("Cancel");
            midiButton_.setColour(juce::TextButton::buttonColourId, AppTheme::warningAmber.darker(0.25f));
            midiButton_.setColour(juce::TextButton::textColourOffId, juce::Colours::white);
            midiButton_.setTooltip(isContinuousCc_
                                       ? "Move a MIDI fader/knob (CC) to assign - click to cancel"
                                       : "Waiting for MIDI input - click to cancel");
        } else {
            midiButton_.setButtonText(hasBind ? binding->toDisplayString() : "No MIDI Set");
            midiButton_.setColour(juce::TextButton::buttonColourId, AppTheme::bgInput);
            midiButton_.setColour(juce::TextButton::textColourOffId, hasBind ? AppTheme::accentGreen : AppTheme::textMuted);
            midiButton_.setTooltip(isContinuousCc_
                                       ? "Click to learn MIDI CC fader/knob (0-127) (right-click to clear)"
                                       : "Click to learn MIDI trigger (right-click to clear)");
        }

        if (isDefaultVisible_) {
            clearButton_.setEnabled(!isMidiLearning && hasBind);
            clearButton_.setTooltip("Clear MIDI mapping");
        } else {
            clearButton_.setEnabled(!isMidiLearning && !isKeyLearning);
            clearButton_.setTooltip((hasBind || hasKey) ? "Clear assigned shortcut" : "Remove optional control from list");
        }
        repaint();
    }

    void paint(juce::Graphics& g) override {
        g.setColour(AppTheme::borderCol.withAlpha(0.32f));
        g.drawHorizontalLine(getHeight() - 1, 0.0f, static_cast<float>(getWidth()));
    }

    void resized() override {
        auto area = getLocalBounds().reduced(2, 2);
        clearButton_.setBounds(area.removeFromRight(24));
        area.removeFromRight(6);

        nameLabel_.setBounds(area.removeFromLeft(144));
        area.removeFromLeft(8);
        const int keyW = std::clamp(area.getWidth() * 40 / 100, 76, 108);
        keyButton_.setBounds(area.removeFromLeft(keyW));
        area.removeFromLeft(8);
        midiButton_.setBounds(area);
    }

private:
    ControlAction action_;
    bool isDefaultVisible_ = true;
    bool isContinuousCc_ = false;
    bool isKeyLearning_ = false;
    bool isMidiLearning_ = false;
    juce::Label nameLabel_;
    juce::TextButton keyButton_{"No Key Set"};
    juce::TextButton midiButton_{"No MIDI Set"};
    juce::TextButton clearButton_{"x"};
    std::function<void(ControlAction)> onKeyLearnClicked_;
    std::function<void(ControlAction)> onKeyClearClicked_;
    std::function<void(ControlAction)> onLearnClicked_;
    std::function<void(ControlAction)> onClearClicked_;
};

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

    auto setupSection = [this](juce::Label& lbl) {
        lbl.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::bold)));
        lbl.setColour(juce::Label::textColourId, AppTheme::tabSettingsAccent.interpolatedWith(AppTheme::textLight, 0.28f));
        addAndMakeVisible(lbl);
    };

    auto setupField = [this](juce::Label& lbl) {
        lbl.setFont(juce::Font(juce::FontOptions(11.0f, juce::Font::bold)));
        lbl.setColour(juce::Label::textColourId, AppTheme::textMuted);
        addAndMakeVisible(lbl);
    };

    // Device section
    setupSection(deviceSectionLabel_);
    setupField(deviceLabel_);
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
    setupSection(assetsSectionLabel_);

    setupField(clickSoundLabel_);
    clickSoundBox_.onChange = [this]() {
        auto pack = clickSoundBox_.getText().toStdString();
        if (!pack.empty()) {
            audioEngine_.selectClickPack(pack);
            saveSetting("audio.click_pack", pack);
        }
    };
    addAndMakeVisible(clickSoundBox_);

    setupField(voiceLabel_);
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

    setupField(announceVoiceLabel_);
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
    setupSection(volumeSectionLabel_);

    auto setupVolSlider = [this](juce::Slider& s, const std::string& key) {
        s.setSliderStyle(juce::Slider::LinearHorizontal);
        s.setTextBoxStyle(juce::Slider::TextBoxRight, false, 50, 20);
        s.setRange(-30.0, 6.0, 0.5);
        s.setTextValueSuffix(" dB");
        s.setScrollWheelEnabled(false);
        addAndMakeVisible(s);
    };

    setupField(masterVolLabel_);
    setupVolSlider(masterVolSlider_, "volume.master_db");
    masterVolSlider_.onValueChange = [this]() {
        float dbVal = static_cast<float>(masterVolSlider_.getValue());
        float lin = (dbVal <= -30.0f) ? 0.0f : std::pow(10.0f, dbVal / 20.0f);
        audioEngine_.setMasterGain(lin);
        saveSetting("volume.master_db", std::to_string(dbVal));
    };

    setupField(clickVolLabel_);
    setupVolSlider(clickVolSlider_, "volume.click_db");
    clickVolSlider_.onValueChange = [this]() {
        float dbVal = static_cast<float>(clickVolSlider_.getValue());
        float lin = (dbVal <= -30.0f) ? 0.0f : std::pow(10.0f, dbVal / 20.0f);
        audioEngine_.setClickGain(lin);
        saveSetting("volume.click_db", std::to_string(dbVal));
    };

    setupField(guideVolLabel_);
    setupVolSlider(guideVolSlider_, "volume.guide_db");
    guideVolSlider_.onValueChange = [this]() {
        float dbVal = static_cast<float>(guideVolSlider_.getValue());
        float lin = (dbVal <= -30.0f) ? 0.0f : std::pow(10.0f, dbVal / 20.0f);
        audioEngine_.setGuideGain(lin);
        saveSetting("volume.guide_db", std::to_string(dbVal));
    };

    // Audio Storage & Lossless FLAC section
    setupSection(storageSectionLabel_);
    storagePathLabel_.setFont(juce::Font(juce::FontOptions(11.0f, juce::Font::bold)));
    storagePathLabel_.setColour(juce::Label::textColourId, AppTheme::textLight);
    storagePathLabel_.setJustificationType(juce::Justification::centredLeft);
    storagePathLabel_.setMinimumHorizontalScale(0.75f);
    addAndMakeVisible(storagePathLabel_);

    storageStatsLabel_.setFont(juce::Font(juce::FontOptions(11.0f, juce::Font::plain)));
    storageStatsLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
    storageStatsLabel_.setJustificationType(juce::Justification::centredLeft);
    addAndMakeVisible(storageStatsLabel_);

    chooseStorageButton_.setWantsKeyboardFocus(false);
    chooseStorageButton_.setColour(juce::TextButton::buttonColourId, AppTheme::primaryBlue);
    chooseStorageButton_.setTooltip("Select a local or external drive folder for song audio stems (e.g. an external SSD)");
    chooseStorageButton_.onClick = [this]() { handleChooseStorageFolder(); };
    addAndMakeVisible(chooseStorageButton_);

    resetStorageButton_.setWantsKeyboardFocus(false);
    resetStorageButton_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel.brighter(0.08f));
    resetStorageButton_.setTooltip("Return audio storage to the default app folder");
    resetStorageButton_.onClick = [this]() { handleResetStorageFolder(); };
    addAndMakeVisible(resetStorageButton_);

    compressWavsButton_.setWantsKeyboardFocus(false);
    compressWavsButton_.setColour(juce::TextButton::buttonColourId, AppTheme::accentGreen.darker(0.25f));
    compressWavsButton_.setTooltip("Losslessly convert existing WAV stems in your library to FLAC (typically 60-75% smaller with zero quality loss)");
    compressWavsButton_.onClick = [this]() { handleCompressWavsToFlac(); };
    addAndMakeVisible(compressWavsButton_);

    storageStatusLabel_.setFont(juce::Font(juce::FontOptions(11.0f, juce::Font::plain)));
    storageStatusLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
    storageStatusLabel_.setJustificationType(juce::Justification::topLeft);
    addAndMakeVisible(storageStatusLabel_);

    // Chord Sheets Storage section
    setupSection(chordStorageSectionLabel_);
    chordStoragePathLabel_.setFont(juce::FontOptions(11.0f, juce::Font::bold));
    chordStoragePathLabel_.setColour(juce::Label::textColourId, AppTheme::textLight);
    chordStoragePathLabel_.setJustificationType(juce::Justification::centredLeft);
    chordStoragePathLabel_.setMinimumHorizontalScale(0.75f);
    addAndMakeVisible(chordStoragePathLabel_);

    chordStorageStatsLabel_.setFont(juce::FontOptions(11.0f));
    chordStorageStatsLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
    chordStorageStatsLabel_.setJustificationType(juce::Justification::centredLeft);
    addAndMakeVisible(chordStorageStatsLabel_);

    chooseChordStorageButton_.setWantsKeyboardFocus(false);
    chooseChordStorageButton_.setColour(juce::TextButton::buttonColourId, AppTheme::primaryBlue);
    chooseChordStorageButton_.setTooltip("Select a separate local, cloud-synced, or external folder for ChordPro chord sheets");
    chooseChordStorageButton_.onClick = [this]() { handleChooseChordStorageFolder(); };
    addAndMakeVisible(chooseChordStorageButton_);

    resetChordStorageButton_.setWantsKeyboardFocus(false);
    resetChordStorageButton_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel.brighter(0.08f));
    resetChordStorageButton_.setTooltip("Return chord sheets storage to the default chord_sheets folder");
    resetChordStorageButton_.onClick = [this]() { handleResetChordStorageFolder(); };
    addAndMakeVisible(resetChordStorageButton_);

    chordStorageStatusLabel_.setFont(juce::FontOptions(11.0f));
    chordStorageStatusLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
    chordStorageStatusLabel_.setJustificationType(juce::Justification::topLeft);
    addAndMakeVisible(chordStorageStatusLabel_);

    // Library Backup & Restore section
    setupSection(backupSectionLabel_);
    backupInfoLabel_.setFont(juce::Font(juce::FontOptions(11.5f, juce::Font::plain)));
    backupInfoLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
    backupInfoLabel_.setJustificationType(juce::Justification::topLeft);
    backupInfoLabel_.setText("Create a compressed .zip backup of your library, songs, arrangements, audio tracks, chord sheets, and setlists, or restore from an existing backup file.",
                             juce::dontSendNotification);
    addAndMakeVisible(backupInfoLabel_);

    backupLibraryButton_.setColour(juce::TextButton::buttonColourId, AppTheme::primaryBlue);
    backupLibraryButton_.onClick = [this]() { handleBackupLibrary(); };
    addAndMakeVisible(backupLibraryButton_);

    importBackupButton_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel.brighter(0.08f));
    importBackupButton_.onClick = [this]() { handleImportBackup(); };
    addAndMakeVisible(importBackupButton_);

    backupStatusLabel_.setFont(juce::Font(juce::FontOptions(11.5f, juce::Font::plain)));
    backupStatusLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
    backupStatusLabel_.setJustificationType(juce::Justification::topLeft);
    addAndMakeVisible(backupStatusLabel_);

    // MIDI & Keyboard Controls section
    setupSection(midiSectionLabel_);
    keyboardShortcutsToggle_.setWantsKeyboardFocus(false);
    keyboardShortcutsToggle_.setTooltip("Enable global keyboard shortcuts (disabled automatically while typing)");
    keyboardShortcutsToggle_.onClick = [this]() {
        controlSurface_.setKeyboardShortcutsEnabled(keyboardShortcutsToggle_.getToggleState());
        if (onControlBindingsChanged) onControlBindingsChanged();
    };
    addAndMakeVisible(keyboardShortcutsToggle_);

    resetKeysButton_.setWantsKeyboardFocus(false);
    resetKeysButton_.setTooltip("Restore default keyboard shortcuts");
    resetKeysButton_.onClick = [this]() {
        controlSurface_.resetDefaultKeyBindings();
        refreshMidiMappingRows();
        updateMidiStatusLabel();
        if (onControlBindingsChanged) onControlBindingsChanged();
    };
    addAndMakeVisible(resetKeysButton_);

    setupField(midiInputLabel_);
    midiInputBox_.onChange = [this]() {
        const int selId = midiInputBox_.getSelectedId();
        if (selId == 1) {
            controlSurface_.selectMidiInput(ControlSurfaceService::kAllMidiInputsId);
        } else if (selId == 2) {
            controlSurface_.selectMidiInput("");
        } else if (selId >= 100) {
            const size_t idx = static_cast<size_t>(selId - 100);
            if (idx < cachedMidiDevices_.size()) {
                controlSurface_.selectMidiInput(cachedMidiDevices_[idx].identifier);
            }
        }
        populateMidiProfiles();
        rebuildVisibleMidiRows();
        updateMidiStatusLabel();
        if (onControlBindingsChanged) onControlBindingsChanged();
    };
    addAndMakeVisible(midiInputBox_);

    refreshMidiButton_.setWantsKeyboardFocus(false);
    refreshMidiButton_.onClick = [this]() {
        controlSurface_.refreshMidiInputs();
        if (auto* midiOut = audioEngine_.getMidiOutputService()) {
            midiOut->refreshMidiOutputs();
        }
        refreshMidiDeviceState();
    };
    addAndMakeVisible(refreshMidiButton_);

    setupField(midiProfileLabel_);
    midiProfileBox_.setWantsKeyboardFocus(false);
    midiProfileBox_.setTooltip("Each MIDI device remembers its own set of control mappings automatically when attached");
    midiProfileBox_.onChange = [this]() {
        const int selId = midiProfileBox_.getSelectedId();
        if (selId < 200) return;
        const size_t idx = static_cast<size_t>(selId - 200);
        if (idx < cachedMidiProfiles_.size()) {
            const auto& prof = cachedMidiProfiles_[idx];
            controlSurface_.selectMidiProfile(prof.profileKey, prof.displayName);
            rebuildVisibleMidiRows();
            updateMidiStatusLabel();
            if (onControlBindingsChanged) onControlBindingsChanged();
        }
    };
    addAndMakeVisible(midiProfileBox_);

    setupField(midiOutputLabel_);
    midiOutputBox_.setWantsKeyboardFocus(false);
    midiOutputBox_.setTooltip("Destination MIDI device for MIDI Clock Out and per-section MIDI cues (e.g. Helix, Strymon, IAC Driver)");
    midiOutputBox_.onChange = [this]() {
        auto* midiOut = audioEngine_.getMidiOutputService();
        if (!midiOut) return;
        const int selId = midiOutputBox_.getSelectedId();
        if (selId == 1) {
            midiOut->selectMidiOutput("");
        } else if (selId == 2) {
            midiOut->selectMidiOutput(MidiOutputService::kAllMidiOutputsId);
        } else if (selId >= 100) {
            const size_t idx = static_cast<size_t>(selId - 100);
            if (idx < cachedMidiOutputs_.size()) {
                midiOut->selectMidiOutput(cachedMidiOutputs_[idx].identifier);
            }
        }
        const bool hasSel = !midiOut->getSelectedMidiOutputIdentifier().empty();
        midiClockOutToggle_.setEnabled(hasSel);
        midiSectionCuesToggle_.setEnabled(hasSel);
        midiOutputTestButton_.setEnabled(hasSel);
        updateMidiStatusLabel();
    };
    addAndMakeVisible(midiOutputBox_);

    midiClockOutToggle_.setWantsKeyboardFocus(false);
    midiClockOutToggle_.setTooltip("Stream 24-PPQN MIDI Clock + Start/Stop locked to live BPM and tempo ramps");
    midiClockOutToggle_.onClick = [this]() {
        if (auto* midiOut = audioEngine_.getMidiOutputService()) {
            midiOut->setMidiClockEnabled(midiClockOutToggle_.getToggleState());
            updateMidiStatusLabel();
        }
    };
    addAndMakeVisible(midiClockOutToggle_);

    midiSectionCuesToggle_.setWantsKeyboardFocus(false);
    midiSectionCuesToggle_.setTooltip("Fire per-section MIDI PC / CC / Note cues on Beat 1 when each section starts");
    midiSectionCuesToggle_.onClick = [this]() {
        if (auto* midiOut = audioEngine_.getMidiOutputService()) {
            midiOut->setSectionCuesEnabled(midiSectionCuesToggle_.getToggleState());
            updateMidiStatusLabel();
        }
    };
    addAndMakeVisible(midiSectionCuesToggle_);

    midiOutputTestButton_.setWantsKeyboardFocus(false);
    midiOutputTestButton_.setTooltip("Send a test MIDI message (CC 127 = 127 on Ch 1) to the selected MIDI Output");
    midiOutputTestButton_.onClick = [this]() {
        if (auto* midiOut = audioEngine_.getMidiOutputService()) {
            SectionMidiCue testCue;
            testCue.type = MidiCueType::ControlChange;
            testCue.channel = 1;
            testCue.data1 = 127;
            testCue.data2 = 127;
            midiOut->sendSectionCueNow(testCue);
            updateMidiStatusLabel("Sent test MIDI cue: CC 127=127 (Ch 1)");
        }
    };
    addAndMakeVisible(midiOutputTestButton_);

    midiStatusLabel_.setFont(juce::Font(juce::FontOptions(11.0f, juce::Font::plain)));
    midiStatusLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
    midiStatusLabel_.setJustificationType(juce::Justification::centredLeft);
    addAndMakeVisible(midiStatusLabel_);

    setupField(addControlLabel_);
    addControlBox_.setWantsKeyboardFocus(false);
    addControlBox_.setTextWhenNothingSelected("Select additional live control to assign...");
    addControlBox_.setTooltip("Add optional Play Live buttons or MIDI CC volume faders to assign shortcuts");
    addControlBox_.onChange = [this]() {
        const int selId = addControlBox_.getSelectedId();
        if (selId <= 0) return;
        const int actionIndex = selId - 1000;
        addControlBox_.setSelectedId(0, juce::dontSendNotification);
        if (actionIndex >= 0 && actionIndex < static_cast<int>(ControlAction::Count)) {
            addOptionalControlRow(static_cast<ControlAction>(actionIndex));
        }
    };
    addAndMakeVisible(addControlBox_);

    midiRowsViewport_.setScrollBarsShown(true, false);
    midiRowsViewport_.setScrollBarThickness(7);
    midiRowsContainer_ = std::make_unique<juce::Component>();
    midiRowsViewport_.setViewedComponent(midiRowsContainer_.get(), false);
    addAndMakeVisible(midiRowsViewport_);

    juce::Component::SafePointer<SettingsView> safeThis(this);
    controlSurface_.onMidiLearned = [safeThis](ControlAction, MidiBinding) {
        if (safeThis == nullptr) return;
        safeThis->populateMidiProfiles();
        safeThis->rebuildVisibleMidiRows();
        safeThis->updateMidiStatusLabel();
        if (safeThis->onControlBindingsChanged) safeThis->onControlBindingsChanged();
    };
    controlSurface_.onMidiActivity = [safeThis](const std::string& desc) {
        if (safeThis == nullptr) return;
        safeThis->updateMidiStatusLabel(desc);
    };

    rebuildVisibleMidiRows();

    // Network Stage Display card
    setupSection(stageSectionLabel_);
    stageStatusBadgeLabel_.setFont(juce::FontOptions(11.5f, juce::Font::bold));
    stageStatusBadgeLabel_.setJustificationType(juce::Justification::centredRight);
    addAndMakeVisible(stageStatusBadgeLabel_);

    stageEnableToggle_.setWantsKeyboardFocus(false);
    stageEnableToggle_.setTooltip("Host read-only live stage views over local Wi-Fi for phones, tablets, and TVs");
    stageEnableToggle_.onClick = [this]() { applyStageServerToggle(); };
    addAndMakeVisible(stageEnableToggle_);

    setupField(stagePortLabel_);
    stagePortEditor_.setJustification(juce::Justification::centred);
    stagePortEditor_.setInputRestrictions(5, "0123456789");
    stagePortEditor_.onReturnKey = [this]() { applyStageServerToggle(); };
    stagePortEditor_.onFocusLost = [this]() {
        if (stageEnableToggle_.getToggleState()) applyStageServerToggle();
        else saveSetting(StageDisplayServer::kPortSettingKey, stagePortEditor_.getText().toStdString());
    };
    addAndMakeVisible(stagePortEditor_);

    stageConfigureViewsButton_.setWantsKeyboardFocus(false);
    stageConfigureViewsButton_.setColour(juce::TextButton::buttonColourId, AppTheme::primaryBlue);
    stageConfigureViewsButton_.setTooltip("Create and customize Stage Display view presets");
    stageConfigureViewsButton_.onClick = [this]() { openStagePresetEditorDialog(); };
    addAndMakeVisible(stageConfigureViewsButton_);

    setupField(stagePresetLabel_);
    stagePresetBox_.setWantsKeyboardFocus(false);
    stagePresetBox_.onChange = [this]() { refreshStageDisplayStatus(); };
    addAndMakeVisible(stagePresetBox_);

    stageCopyUrlButton_.setWantsKeyboardFocus(false);
    stageCopyUrlButton_.setTooltip("Copy the selected Stage Display URL to clipboard");
    stageCopyUrlButton_.onClick = [this]() {
        const std::string url = getSelectedStageUrl();
        if (!url.empty()) {
            juce::SystemClipboard::copyTextToClipboard(juce::String(url));
            stageStatusBadgeLabel_.setColour(juce::Label::textColourId, AppTheme::accentGreen);
            stageStatusBadgeLabel_.setText("URL Copied!", juce::dontSendNotification);
        }
    };
    addAndMakeVisible(stageCopyUrlButton_);

    stageOpenBrowserButton_.setWantsKeyboardFocus(false);
    stageOpenBrowserButton_.setTooltip("Open this Stage Display view in your web browser");
    stageOpenBrowserButton_.onClick = [this]() {
        const std::string url = getSelectedStageUrl();
        if (!url.empty()) {
            juce::URL(juce::String(url)).launchInDefaultBrowser();
        }
    };
    addAndMakeVisible(stageOpenBrowserButton_);

    stageUrlLabel_.setFont(juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), 11.5f, juce::Font::plain));
    stageUrlLabel_.setColour(juce::Label::textColourId, juce::Colour(0xFF7DD3FC));
    stageUrlLabel_.setJustificationType(juce::Justification::centredLeft);
    addAndMakeVisible(stageUrlLabel_);

    setupField(stageClickScrollLabel_);
    stageClickScrollEditor_.setJustification(juce::Justification::centred);
    stageClickScrollEditor_.setInputRestrictions(6, "0123456789:");
    stageClickScrollEditor_.setTooltip("Default auto-scroll duration for click-only songs (m:ss or seconds, e.g. 4:00 or 240)");
    stageClickScrollEditor_.onReturnKey = [this]() { applyStageClickScrollSetting(); };
    stageClickScrollEditor_.onFocusLost = [this]() { applyStageClickScrollSetting(); };
    addAndMakeVisible(stageClickScrollEditor_);

    stageClickScrollHintLabel_.setFont(juce::FontOptions(11.0f));
    stageClickScrollHintLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
    stageClickScrollHintLabel_.setJustificationType(juce::Justification::centredLeft);
    addAndMakeVisible(stageClickScrollHintLabel_);

    stageRemoteEnableToggle_.setWantsKeyboardFocus(false);
    stageRemoteEnableToggle_.setTooltip("Allow the opt-in MD Remote Stage Display view to trigger transport, section jumps, setlist selection, and live mix tweaks");
    stageRemoteEnableToggle_.onClick = [this]() { applyStageRemoteSettings(); };
    addAndMakeVisible(stageRemoteEnableToggle_);

    setupField(stageRemotePinLabel_);
    stageRemotePinEditor_.setJustification(juce::Justification::centred);
    stageRemotePinEditor_.setInputRestrictions(4, "0123456789");
    stageRemotePinEditor_.setTextToShowWhenEmpty("None", AppTheme::textMuted.withAlpha(0.7f));
    stageRemotePinEditor_.setTooltip("Optional 4-digit PIN required to unlock MD Remote controls (leave empty for no PIN)");
    stageRemotePinEditor_.onReturnKey = [this]() { applyStageRemoteSettings(); };
    stageRemotePinEditor_.onFocusLost = [this]() { applyStageRemoteSettings(); };
    addAndMakeVisible(stageRemotePinEditor_);

    stageRemoteHintLabel_.setFont(juce::FontOptions(11.0f));
    stageRemoteHintLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
    stageRemoteHintLabel_.setJustificationType(juce::Justification::centredLeft);
    addAndMakeVisible(stageRemoteHintLabel_);

    stageQrCode_ = std::make_unique<StageQrCodeComponent>(true);
    addAndMakeVisible(stageQrCode_.get());

    refreshSettings();
    updateTabVisibility();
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
    if (stageQrCode_) stageQrCode_->setVisible(showStage);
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

void SettingsView::populateMidiInputs() {
    cachedMidiDevices_ = controlSurface_.getAvailableMidiInputs();
    const std::string selectedId = controlSurface_.getSelectedMidiInputIdentifier();

    midiInputBox_.clear(juce::dontSendNotification);
    midiInputBox_.addItem("All MIDI Inputs", 1);
    midiInputBox_.addItem("Disabled", 2);
    if (!cachedMidiDevices_.empty()) {
        midiInputBox_.addSeparator();
    }

    int chosenComboId = (selectedId.empty()) ? 2 : 1;
    for (size_t i = 0; i < cachedMidiDevices_.size(); ++i) {
        const int itemId = 100 + static_cast<int>(i);
        midiInputBox_.addItem(cachedMidiDevices_[i].name, itemId);
        if (!selectedId.empty() && selectedId != ControlSurfaceService::kAllMidiInputsId &&
            (cachedMidiDevices_[i].identifier == selectedId || cachedMidiDevices_[i].name == selectedId)) {
            chosenComboId = itemId;
        }
    }
    midiInputBox_.setSelectedId(chosenComboId, juce::dontSendNotification);
}

void SettingsView::populateMidiProfiles() {
    cachedMidiProfiles_ = controlSurface_.getAvailableMidiProfiles();
    const std::string activeKey = controlSurface_.getActiveMidiProfileKey();

    midiProfileBox_.clear(juce::dontSendNotification);
    int selectedId = 200;
    for (size_t i = 0; i < cachedMidiProfiles_.size(); ++i) {
        const auto& prof = cachedMidiProfiles_[i];
        const int itemId = 200 + static_cast<int>(i);
        juce::String label(prof.displayName);
        if (!prof.profileKey.empty()) {
            label += prof.isConnected ? " (Connected" : " (Saved";
            if (prof.bindingCount > 0) {
                label += ", " + juce::String(prof.bindingCount) + " mapped";
            }
            label += ")";
        } else if (prof.bindingCount > 0) {
            label += " (" + juce::String(prof.bindingCount) + " mapped)";
        }
        midiProfileBox_.addItem(label, itemId);
        if (prof.profileKey == activeKey) {
            selectedId = itemId;
        }
    }
    if (!cachedMidiProfiles_.empty()) {
        midiProfileBox_.setSelectedId(selectedId, juce::dontSendNotification);
    }
}

void SettingsView::populateMidiOutputs() {
    auto* midiOut = audioEngine_.getMidiOutputService();
    midiOutputBox_.clear(juce::dontSendNotification);
    cachedMidiOutputs_.clear();

    midiOutputBox_.addItem("Disabled", 1);
    midiOutputBox_.addItem("All MIDI Outputs", 2);

    if (!midiOut) {
        midiOutputBox_.setSelectedId(1, juce::dontSendNotification);
        midiClockOutToggle_.setToggleState(false, juce::dontSendNotification);
        midiSectionCuesToggle_.setToggleState(true, juce::dontSendNotification);
        midiClockOutToggle_.setEnabled(false);
        midiSectionCuesToggle_.setEnabled(false);
        midiOutputTestButton_.setEnabled(false);
        return;
    }

    cachedMidiOutputs_ = midiOut->getAvailableMidiOutputs();
    const std::string selectedId = midiOut->getSelectedMidiOutputIdentifier();
    if (!cachedMidiOutputs_.empty()) {
        midiOutputBox_.addSeparator();
    }

    int chosenId = selectedId.empty() ? 1 : (selectedId == MidiOutputService::kAllMidiOutputsId ? 2 : 1);
    bool foundSaved = selectedId.empty() || selectedId == MidiOutputService::kAllMidiOutputsId;
    for (size_t i = 0; i < cachedMidiOutputs_.size(); ++i) {
        const int itemId = 100 + static_cast<int>(i);
        midiOutputBox_.addItem(cachedMidiOutputs_[i].name, itemId);
        if (!selectedId.empty() && selectedId != MidiOutputService::kAllMidiOutputsId &&
            (cachedMidiOutputs_[i].identifier == selectedId || cachedMidiOutputs_[i].name == selectedId)) {
            chosenId = itemId;
            foundSaved = true;
        }
    }
    if (!foundSaved && !selectedId.empty()) {
        midiOutputBox_.addSeparator();
        midiOutputBox_.addItem(selectedId + " (Disconnected)", 9998);
        chosenId = 9998;
    }

    midiOutputBox_.setSelectedId(chosenId, juce::dontSendNotification);
    midiClockOutToggle_.setToggleState(midiOut->isMidiClockEnabled(), juce::dontSendNotification);
    midiSectionCuesToggle_.setToggleState(midiOut->isSectionCuesEnabled(), juce::dontSendNotification);
    const bool hasSel = !selectedId.empty();
    midiClockOutToggle_.setEnabled(hasSel);
    midiSectionCuesToggle_.setEnabled(hasSel);
    midiOutputTestButton_.setEnabled(hasSel);
}

void SettingsView::refreshMidiDeviceState() {
    populateMidiInputs();
    populateMidiOutputs();
    populateMidiProfiles();
    rebuildVisibleMidiRows();
    updateMidiStatusLabel();
}

void SettingsView::addOptionalControlRow(ControlAction action) {
    const auto& meta = getControlActionMeta(action);
    if (!meta.isDefaultVisible) {
        addedOptionalActions_.insert(action);
    }
    rebuildVisibleMidiRows(action);
}

void SettingsView::populateAddControlDropdown() {
    addControlBox_.clear(juce::dontSendNotification);
    std::string lastCategory;
    int availableCount = 0;

    for (const auto& meta : getAllControlActionMeta()) {
        if (meta.isDefaultVisible) continue;
        const bool hasKey = controlSurface_.getKeyBinding(meta.action).has_value();
        const bool hasMidi = controlSurface_.getBinding(meta.action).has_value();
        const bool alreadyVisible = hasKey || hasMidi ||
                                    (addedOptionalActions_.find(meta.action) != addedOptionalActions_.end());
        if (alreadyVisible) continue;

        const std::string cat = meta.category ? meta.category : "Additional";
        if (cat != lastCategory) {
            if (!lastCategory.empty()) {
                addControlBox_.addSeparator();
            }
            addControlBox_.addSectionHeading(cat);
            lastCategory = cat;
        }
        addControlBox_.addItem(meta.displayName, 1000 + static_cast<int>(meta.action));
        ++availableCount;
    }

    addControlBox_.setSelectedId(0, juce::dontSendNotification);
    addControlBox_.setEnabled(availableCount > 0);
    addControlBox_.setTextWhenNothingSelected(
        availableCount > 0 ? "Select additional live control to assign..." : "All live controls added");
}

void SettingsView::rebuildVisibleMidiRows(std::optional<ControlAction> scrollToAction) {
    midiRows_.clear();
    if (midiRowsContainer_) {
        midiRowsContainer_->removeAllChildren();
    } else {
        midiRowsContainer_ = std::make_unique<juce::Component>();
        midiRowsViewport_.setViewedComponent(midiRowsContainer_.get(), false);
    }

    int scrollTargetIndex = -1;
    for (const auto& meta : getAllControlActionMeta()) {
        const bool hasKey = controlSurface_.getKeyBinding(meta.action).has_value();
        const bool hasMidi = controlSurface_.getBinding(meta.action).has_value();
        const bool visible = meta.isDefaultVisible || hasKey || hasMidi ||
                             (addedOptionalActions_.find(meta.action) != addedOptionalActions_.end());
        if (!visible) continue;

        if (scrollToAction.has_value() && *scrollToAction == meta.action) {
            scrollTargetIndex = static_cast<int>(midiRows_.size());
        }

        auto row = std::make_unique<MidiMappingRowComponent>(
            meta,
            [this](ControlAction act) {
                if (getControlActionMeta(act).isContinuousCc) return;
                auto cur = controlSurface_.getLearningKeyAction();
                if (cur.has_value() && *cur == act) {
                    controlSurface_.cancelKeyLearn();
                } else {
                    controlSurface_.startKeyLearn(act);
                    if (auto* parent = getParentComponent()) {
                        parent->grabKeyboardFocus();
                    }
                }
                refreshMidiMappingRows();
                updateMidiStatusLabel();
            },
            [this](ControlAction act) {
                controlSurface_.clearKeyBinding(act);
                refreshMidiMappingRows();
                updateMidiStatusLabel();
                if (onControlBindingsChanged) onControlBindingsChanged();
            },
            [this](ControlAction act) {
                auto cur = controlSurface_.getLearningAction();
                if (cur.has_value() && *cur == act) {
                    controlSurface_.cancelMidiLearn();
                } else {
                    controlSurface_.startMidiLearn(act);
                }
                refreshMidiMappingRows();
                updateMidiStatusLabel();
            },
            [this](ControlAction act) {
                const auto& m = getControlActionMeta(act);
                const bool hadMidi = controlSurface_.getBinding(act).has_value();
                const bool hadKey = controlSurface_.getKeyBinding(act).has_value();
                if (hadMidi) {
                    controlSurface_.clearBinding(act);
                    populateMidiProfiles();
                } else if (!m.isDefaultVisible && hadKey) {
                    controlSurface_.clearKeyBinding(act);
                } else if (!m.isDefaultVisible) {
                    addedOptionalActions_.erase(act);
                    rebuildVisibleMidiRows();
                    updateMidiStatusLabel();
                    return;
                }
                refreshMidiMappingRows();
                updateMidiStatusLabel();
                if (onControlBindingsChanged) onControlBindingsChanged();
            });
        midiRowsContainer_->addAndMakeVisible(row.get());
        midiRows_.push_back(std::move(row));
    }

    populateAddControlDropdown();
    refreshMidiMappingRows();
    layoutMidiRows();

    if (scrollTargetIndex >= 0) {
        const int rowHeight = 26;
        const int targetY = std::max(0, (scrollTargetIndex + 1) * rowHeight - midiRowsViewport_.getHeight());
        midiRowsViewport_.setViewPosition(0, targetY);
    }
}

void SettingsView::layoutMidiRows() {
    const int rowHeight = 26;
    const int totalRowsH = static_cast<int>(midiRows_.size()) * rowHeight;
    const int viewH = midiRowsViewport_.getHeight();
    const bool needsScroll = totalRowsH > viewH;
    const int contentW = std::max(100, midiRowsViewport_.getWidth() - (needsScroll ? midiRowsViewport_.getScrollBarThickness() + 2 : 0));
    if (midiRowsContainer_) {
        midiRowsContainer_->setSize(contentW, totalRowsH);
        int y = 0;
        for (auto& row : midiRows_) {
            row->setBounds(0, y, contentW, rowHeight);
            y += rowHeight;
        }
    }
}

void SettingsView::refreshMidiMappingRows() {
    const auto learningKey = controlSurface_.getLearningKeyAction();
    const auto learningMidi = controlSurface_.getLearningAction();
    for (auto& row : midiRows_) {
        const ControlAction act = row->getAction();
        const bool isKeyLearning = learningKey.has_value() && *learningKey == act;
        const bool isMidiLearning = learningMidi.has_value() && *learningMidi == act;
        row->updateState(controlSurface_.getKeyBinding(act), isKeyLearning,
                         controlSurface_.getBinding(act), isMidiLearning);
    }
}

void SettingsView::updateMidiStatusLabel(const std::string& activityOverride) {
    if (auto learningKey = controlSurface_.getLearningKeyAction(); learningKey.has_value()) {
        midiStatusLabel_.setColour(juce::Label::textColourId, AppTheme::warningAmber);
        midiStatusLabel_.setText("Press any key to assign to " +
                                     juce::String(getControlActionMeta(*learningKey).displayName) +
                                     " (click Cancel to abort)",
                                 juce::dontSendNotification);
        return;
    }

    if (auto learning = controlSurface_.getLearningAction(); learning.has_value()) {
        const auto& meta = getControlActionMeta(*learning);
        midiStatusLabel_.setColour(juce::Label::textColourId, AppTheme::warningAmber);
        midiStatusLabel_.setText(juce::String(meta.isContinuousCc
                                                  ? "Move a MIDI fader or knob (CC) to assign to "
                                                  : "Press a MIDI pedal or key to assign to ") +
                                     juce::String(meta.displayName) +
                                     " (click Cancel to abort)",
                                 juce::dontSendNotification);
        return;
    }

    if (!activityOverride.empty()) {
        midiStatusLabel_.setColour(juce::Label::textColourId, AppTheme::accentGreen);
        midiStatusLabel_.setText(activityOverride, juce::dontSendNotification);
        return;
    }

    const std::string sel = controlSurface_.getSelectedMidiInputIdentifier();
    if (sel.empty()) {
        midiStatusLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
        midiStatusLabel_.setText("MIDI input disabled", juce::dontSendNotification);
        return;
    }

    const int activeCount = controlSurface_.getActiveMidiInputCount();
    if (activeCount > 0) {
        midiStatusLabel_.setColour(juce::Label::textColourId, AppTheme::accentGreen);
        midiStatusLabel_.setText("MIDI ready (" + juce::String(activeCount) +
                                     (activeCount == 1 ? " device connected)" : " devices connected)"),
                                 juce::dontSendNotification);
    } else {
        midiStatusLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
        midiStatusLabel_.setText("No MIDI controllers detected - plug in a device and click Refresh",
                                 juce::dontSendNotification);
    }
}

void SettingsView::refreshSettings() {
    {
        const std::string exclVal = db_.getAppSetting("audio.exclusive_output", "0");
        const bool wantExcl = (exclVal == "1" || exclVal == "true");
        if (wantExcl != audioEngine_.isExclusiveOutputEnabled()) {
            audioEngine_.setExclusiveOutputEnabled(wantExcl);
        }
    }
    populateDevices();
    applySavedChannelRouting();
    keyboardShortcutsToggle_.setToggleState(controlSurface_.isKeyboardShortcutsEnabled(), juce::dontSendNotification);
    refreshMidiDeviceState();

    // Sync Network Stage Display controls
    stagePresets_ = stageDisplayServer_
        ? stageDisplayServer_->getPresets()
        : StageDisplayServer::parsePresetsFromJson(db_.getAppSetting(StageDisplayServer::kPresetsSettingKey, ""));
    const std::string portStr = db_.getAppSetting(StageDisplayServer::kPortSettingKey,
                                                  std::to_string(StageDisplayServer::kDefaultPort));
    stagePortEditor_.setText(juce::String(portStr), false);
    const int savedClickScrollSecs = StageDisplayServer::parseScrollDurationSeconds(
        db_.getAppSetting(StageDisplayServer::kClickScrollSecondsSettingKey,
                          std::to_string(StageDisplayServer::kDefaultClickScrollSeconds)));
    stageClickScrollEditor_.setText(juce::String(StageDisplayServer::formatScrollDurationMmSs(savedClickScrollSecs)), false);
    const bool serverRunning = stageDisplayServer_ ? stageDisplayServer_->isRunning() : false;
    stageEnableToggle_.setToggleState(serverRunning, juce::dontSendNotification);
    const bool remoteEnabled = stageDisplayServer_
        ? stageDisplayServer_->isRemoteControlEnabled()
        : (db_.getAppSetting(StageDisplayServer::kRemoteEnabledSettingKey, "0") == "1");
    const std::string remotePin = stageDisplayServer_
        ? stageDisplayServer_->getRemotePin()
        : StageDisplayServer::sanitizeRemotePin(db_.getAppSetting(StageDisplayServer::kRemotePinSettingKey, ""));
    stageRemoteEnableToggle_.setToggleState(remoteEnabled, juce::dontSendNotification);
    stageRemotePinEditor_.setText(juce::String(remotePin), false);
    stageRemotePinEditor_.setEnabled(remoteEnabled);
    populateStagePresetBox();
    refreshStageDisplayStatus();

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

    refreshStorageInfo();
}

void SettingsView::saveSetting(const std::string& key, const std::string& val) {
    db_.setAppSetting(key, val);
}

void SettingsView::refreshStorageInfo() {
    const auto root = AudioAttachmentService::getAudioStorageRoot();
    const bool isCustom = AudioAttachmentService::isUsingCustomAudioStorageRoot();
    const auto stats = AudioAttachmentService::computeStorageStats(db_);
    const bool busy = backupBusy_.load() || storageBusy_.load();

    std::string displayPath = root.string();
    storagePathLabel_.setTooltip(displayPath);
    if (displayPath.size() > 54) {
        displayPath = "..." + displayPath.substr(displayPath.size() - 51);
    }
    storagePathLabel_.setText((isCustom ? "External/Custom: " : "Default: ") + displayPath,
                              juce::dontSendNotification);
    storagePathLabel_.setColour(juce::Label::textColourId,
                                stats.available ? AppTheme::textLight : AppTheme::warningAmber);

    if (!stats.available) {
        storageStatsLabel_.setColour(juce::Label::textColourId, AppTheme::warningAmber);
        storageStatsLabel_.setText("Drive not connected - click-only mode remains available",
                                   juce::dontSendNotification);
    } else if (stats.totalFiles == 0) {
        storageStatsLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
        storageStatsLabel_.setText("No audio stems stored yet (new WAVs auto-save as lossless FLAC)",
                                   juce::dontSendNotification);
    } else {
        std::string summary = std::to_string(stats.totalFiles) +
                              (stats.totalFiles == 1 ? " stem (" : " stems (") +
                              AudioAttachmentService::formatByteSize(stats.totalBytes) + ")";
        if (stats.wavFiles > 0) {
            summary += " - " + std::to_string(stats.wavFiles) +
                       (stats.wavFiles == 1 ? " WAV (" : " WAVs (") +
                       AudioAttachmentService::formatByteSize(stats.wavBytes) + ") can compress";
            storageStatsLabel_.setColour(juce::Label::textColourId, AppTheme::warningAmber);
        } else {
            summary += " - Lossless FLAC ready";
            storageStatsLabel_.setColour(juce::Label::textColourId, AppTheme::accentGreen);
        }
        storageStatsLabel_.setText(summary, juce::dontSendNotification);
    }

    chooseStorageButton_.setEnabled(!busy);
    resetStorageButton_.setEnabled(!busy && isCustom);
    compressWavsButton_.setEnabled(!busy && stats.available && stats.wavFiles > 0);
    compressWavsButton_.setButtonText(stats.wavFiles > 0
                                          ? ("Compress " + juce::String(stats.wavFiles) +
                                             (stats.wavFiles == 1 ? " WAV to FLAC" : " WAVs to FLAC"))
                                          : "All Tracks Compressed (FLAC)");

    refreshChordStorageInfo();
}

void SettingsView::refreshChordStorageInfo() {
    const auto root = ChordProService::getChordSheetsRoot();
    const bool isCustom = ChordProService::isUsingCustomChordSheetsRoot();
    const auto stats = ChordProService::computeStorageStats();
    const bool busy = backupBusy_.load() || storageBusy_.load();

    std::string displayPath = root.string();
    chordStoragePathLabel_.setTooltip(displayPath);
    if (displayPath.size() > 54) {
        displayPath = "..." + displayPath.substr(displayPath.size() - 51);
    }
    chordStoragePathLabel_.setText((isCustom ? "External/Custom: " : "Default: ") + displayPath,
                                   juce::dontSendNotification);
    chordStoragePathLabel_.setColour(juce::Label::textColourId,
                                     stats.available ? AppTheme::textLight : AppTheme::warningAmber);

    if (!stats.available) {
        chordStorageStatsLabel_.setColour(juce::Label::textColourId, AppTheme::warningAmber);
        chordStorageStatsLabel_.setText("Folder not connected - check drive or path",
                                        juce::dontSendNotification);
    } else if (stats.totalFiles == 0) {
        chordStorageStatsLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
        chordStorageStatsLabel_.setText("No chord sheets stored in this folder yet",
                                        juce::dontSendNotification);
    } else {
        std::string summary = std::to_string(stats.totalFiles) +
                              (stats.totalFiles == 1 ? " chord sheet (" : " chord sheets (") +
                              AudioAttachmentService::formatByteSize(stats.totalBytes) + ")";
        chordStorageStatsLabel_.setColour(juce::Label::textColourId, AppTheme::accentGreen);
        chordStorageStatsLabel_.setText(summary, juce::dontSendNotification);
    }

    chooseChordStorageButton_.setEnabled(!busy);
    resetChordStorageButton_.setEnabled(!busy && isCustom);
}

void SettingsView::setFileOperationsBusy(bool busy) {
    backupLibraryButton_.setEnabled(!busy);
    importBackupButton_.setEnabled(!busy);
    chooseStorageButton_.setEnabled(!busy);
    resetStorageButton_.setEnabled(!busy && AudioAttachmentService::isUsingCustomAudioStorageRoot());
    chooseChordStorageButton_.setEnabled(!busy);
    resetChordStorageButton_.setEnabled(!busy && ChordProService::isUsingCustomChordSheetsRoot());
    if (busy) {
        compressWavsButton_.setEnabled(false);
    }
}

void SettingsView::handleChooseStorageFolder() {
    if (backupBusy_.load() || storageBusy_.load()) return;

    auto currentRoot = AudioAttachmentService::getAudioStorageRoot();
    juce::File initialDir(currentRoot.string());
    if (!initialDir.exists()) {
        initialDir = juce::File::getSpecialLocation(juce::File::userHomeDirectory);
    }

    activeFileChooser_ = std::make_unique<juce::FileChooser>(
        "Select Audio Storage Folder (Local or External Drive)",
        initialDir);

    juce::Component::SafePointer<SettingsView> safeThis(this);
    activeFileChooser_->launchAsync(
        juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
        [safeThis](const juce::FileChooser& chooser) {
            if (safeThis == nullptr) return;
            auto chosen = chooser.getResult();
            if (!chosen.isDirectory()) return;
            safeThis->confirmAndRunStorageMigration(std::filesystem::path(chosen.getFullPathName().toStdString()), false);
        });
}

void SettingsView::handleResetStorageFolder() {
    if (backupBusy_.load() || storageBusy_.load()) return;
    if (!AudioAttachmentService::isUsingCustomAudioStorageRoot()) return;
    confirmAndRunStorageMigration(AudioAttachmentService::getDefaultAudioStorageRoot(), true);
}

void SettingsView::confirmAndRunStorageMigration(const std::filesystem::path& targetRoot, bool isReset) {
    const auto stats = AudioAttachmentService::computeStorageStats();
    const auto currentRoot = AudioAttachmentService::getAudioStorageRoot();
    if (currentRoot.lexically_normal() == targetRoot.lexically_normal()) {
        storageStatusLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
        storageStatusLabel_.setText("Audio storage is already using that folder.", juce::dontSendNotification);
        return;
    }

    if (!stats.available || stats.totalFiles == 0) {
        runStorageMigration(targetRoot, StorageMigrationMode::PointOnly);
        return;
    }

    juce::Component::SafePointer<SettingsView> safeThis(this);
    juce::String title = isReset ? "Reset Audio Storage to Default" : "Change Audio Storage Folder";
    juce::String body = "You currently have " + juce::String(stats.totalFiles) +
                        (stats.totalFiles == 1 ? " audio file (" : " audio files (") +
                        juce::String(AudioAttachmentService::formatByteSize(stats.totalBytes)) +
                        ") stored in the current folder.\n\nNew location:\n" +
                        juce::String(targetRoot.string()) +
                        "\n\nMove existing audio files to the new folder, or just switch the folder pointer?";

    juce::AlertWindow::showYesNoCancelBox(
        juce::MessageBoxIconType::QuestionIcon,
        title,
        body,
        "Move Audio",
        "Switch Only",
        "Cancel",
        this,
        juce::ModalCallbackFunction::create([safeThis, targetRoot](int result) {
            if (safeThis == nullptr || result == 0) return;
            const auto mode = (result == 1) ? StorageMigrationMode::MoveFiles : StorageMigrationMode::PointOnly;
            safeThis->runStorageMigration(targetRoot, mode);
        }));
}

void SettingsView::runStorageMigration(const std::filesystem::path& targetRoot, StorageMigrationMode mode) {
    if (storageWorker_.joinable()) {
        storageWorker_.join();
    }
    storageBusy_.store(true);
    setFileOperationsBusy(true);
    storageStatusLabel_.setColour(juce::Label::textColourId, AppTheme::warningAmber);
    storageStatusLabel_.setText("Updating audio storage folder...", juce::dontSendNotification);

    juce::Component::SafePointer<SettingsView> safeThis(this);
    storageWorker_ = std::thread([this, safeThis, targetRoot, mode]() {
        audioEngine_.clearAllCachedAudio();

        auto progressCb = [safeThis](const std::string& msg) {
            juce::MessageManager::callAsync([safeThis, msg]() {
                if (safeThis == nullptr) return;
                safeThis->storageStatusLabel_.setColour(juce::Label::textColourId, AppTheme::warningAmber);
                safeThis->storageStatusLabel_.setText(msg, juce::dontSendNotification);
            });
        };

        auto res = AudioAttachmentService::migrateAudioStorage(db_, targetRoot, mode, progressCb);

        juce::MessageManager::callAsync([safeThis, res]() {
            if (safeThis == nullptr) return;
            safeThis->storageBusy_.store(false);
            safeThis->setFileOperationsBusy(safeThis->backupBusy_.load());
            safeThis->refreshStorageInfo();
            safeThis->storageStatusLabel_.setColour(juce::Label::textColourId,
                                                    res.success ? AppTheme::accentGreen : AppTheme::dangerRed);
            safeThis->storageStatusLabel_.setText(res.message, juce::dontSendNotification);
            if (res.success && safeThis->onStorageChanged) {
                safeThis->onStorageChanged();
            }
        });
    });
}

void SettingsView::handleChooseChordStorageFolder() {
    if (backupBusy_.load() || storageBusy_.load()) return;

    auto currentRoot = ChordProService::getChordSheetsRoot();
    juce::File initialDir(currentRoot.string());
    if (!initialDir.exists()) {
        initialDir = juce::File::getSpecialLocation(juce::File::userHomeDirectory);
    }

    activeFileChooser_ = std::make_unique<juce::FileChooser>(
        "Select Chord Sheets Storage Folder (Local, Cloud, or External Drive)",
        initialDir);

    juce::Component::SafePointer<SettingsView> safeThis(this);
    activeFileChooser_->launchAsync(
        juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
        [safeThis](const juce::FileChooser& chooser) {
            if (safeThis == nullptr) return;
            auto chosen = chooser.getResult();
            if (!chosen.isDirectory()) return;
            safeThis->confirmAndRunChordStorageMigration(
                std::filesystem::path(chosen.getFullPathName().toStdString()), false);
        });
}

void SettingsView::handleResetChordStorageFolder() {
    if (backupBusy_.load() || storageBusy_.load()) return;
    if (!ChordProService::isUsingCustomChordSheetsRoot()) return;
    confirmAndRunChordStorageMigration(ChordProService::getDefaultChordSheetsRoot(), true);
}

void SettingsView::confirmAndRunChordStorageMigration(const std::filesystem::path& targetRoot, bool isReset) {
    const auto stats = ChordProService::computeStorageStats();
    const auto currentRoot = ChordProService::getChordSheetsRoot();
    if (currentRoot.lexically_normal() == targetRoot.lexically_normal()) {
        chordStorageStatusLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
        chordStorageStatusLabel_.setText("Chord sheets storage is already using that folder.", juce::dontSendNotification);
        return;
    }

    if (!stats.available || stats.totalFiles == 0) {
        runChordStorageMigration(targetRoot, StorageMigrationMode::PointOnly);
        return;
    }

    juce::Component::SafePointer<SettingsView> safeThis(this);
    juce::String title = isReset ? "Reset Chord Sheets Folder to Default" : "Change Chord Sheets Folder";
    juce::String body = "You currently have " + juce::String(stats.totalFiles) +
                        (stats.totalFiles == 1 ? " chord sheet (" : " chord sheets (") +
                        juce::String(AudioAttachmentService::formatByteSize(stats.totalBytes)) +
                        ") stored in the current folder.\n\nNew location:\n" +
                        juce::String(targetRoot.string()) +
                        "\n\nMove existing chord sheets to the new folder, or just switch the folder pointer?";

    juce::AlertWindow::showYesNoCancelBox(
        juce::MessageBoxIconType::QuestionIcon,
        title,
        body,
        "Move Charts",
        "Switch Only",
        "Cancel",
        this,
        juce::ModalCallbackFunction::create([safeThis, targetRoot](int result) {
            if (safeThis == nullptr || result == 0) return;
            const auto mode = (result == 1) ? StorageMigrationMode::MoveFiles : StorageMigrationMode::PointOnly;
            safeThis->runChordStorageMigration(targetRoot, mode);
        }));
}

void SettingsView::runChordStorageMigration(const std::filesystem::path& targetRoot, StorageMigrationMode mode) {
    if (storageWorker_.joinable()) {
        storageWorker_.join();
    }
    storageBusy_.store(true);
    setFileOperationsBusy(true);
    chordStorageStatusLabel_.setColour(juce::Label::textColourId, AppTheme::warningAmber);
    chordStorageStatusLabel_.setText("Updating chord sheets folder...", juce::dontSendNotification);

    juce::Component::SafePointer<SettingsView> safeThis(this);
    storageWorker_ = std::thread([this, safeThis, targetRoot, mode]() {
        auto progressCb = [safeThis](const std::string& msg) {
            juce::MessageManager::callAsync([safeThis, msg]() {
                if (safeThis == nullptr) return;
                safeThis->chordStorageStatusLabel_.setColour(juce::Label::textColourId, AppTheme::warningAmber);
                safeThis->chordStorageStatusLabel_.setText(msg, juce::dontSendNotification);
            });
        };

        auto res = ChordProService::migrateChordSheetsStorage(db_, targetRoot, mode, progressCb);

        juce::MessageManager::callAsync([safeThis, res]() {
            if (safeThis == nullptr) return;
            safeThis->storageBusy_.store(false);
            safeThis->setFileOperationsBusy(safeThis->backupBusy_.load());
            safeThis->refreshStorageInfo();
            safeThis->chordStorageStatusLabel_.setColour(juce::Label::textColourId,
                                                         res.success ? AppTheme::accentGreen : AppTheme::dangerRed);
            safeThis->chordStorageStatusLabel_.setText(res.message, juce::dontSendNotification);
            if (res.success && safeThis->onStorageChanged) {
                safeThis->onStorageChanged();
            }
        });
    });
}

void SettingsView::handleCompressWavsToFlac() {
    if (backupBusy_.load() || storageBusy_.load()) return;

    const auto stats = AudioAttachmentService::computeStorageStats(db_);
    if (!stats.available || stats.wavFiles <= 0) {
        refreshStorageInfo();
        return;
    }

    juce::Component::SafePointer<SettingsView> safeThis(this);
    juce::AlertWindow::showOkCancelBox(
        juce::MessageBoxIconType::QuestionIcon,
        "Compress WAVs to Lossless FLAC",
        "Convert " + juce::String(stats.wavFiles) +
            (stats.wavFiles == 1 ? " WAV file (" : " WAV files (") +
            juce::String(AudioAttachmentService::formatByteSize(stats.wavBytes)) +
            ") to lossless FLAC?\n\nAudio quality and sample-exact Beat Grid timing remain 100% identical, while typically saving 60-75% disk space. Original WAV files are removed only after each FLAC is verified.",
        "Compress",
        "Cancel",
        this,
        juce::ModalCallbackFunction::create([safeThis](int result) {
            if (safeThis == nullptr || result == 0) return;
            safeThis->runCompressWavsToFlac();
        }));
}

void SettingsView::runCompressWavsToFlac() {
    if (storageWorker_.joinable()) {
        storageWorker_.join();
    }
    storageBusy_.store(true);
    setFileOperationsBusy(true);
    storageStatusLabel_.setColour(juce::Label::textColourId, AppTheme::warningAmber);
    storageStatusLabel_.setText("Compressing WAV tracks to lossless FLAC...", juce::dontSendNotification);

    juce::Component::SafePointer<SettingsView> safeThis(this);
    storageWorker_ = std::thread([this, safeThis]() {
        audioEngine_.clearAllCachedAudio();

        auto progressCb = [safeThis](const std::string& msg) {
            juce::MessageManager::callAsync([safeThis, msg]() {
                if (safeThis == nullptr) return;
                safeThis->storageStatusLabel_.setColour(juce::Label::textColourId, AppTheme::warningAmber);
                safeThis->storageStatusLabel_.setText(msg, juce::dontSendNotification);
            });
        };

        auto res = AudioAttachmentService::compressLibraryWavsToFlac(db_, progressCb);

        juce::MessageManager::callAsync([safeThis, res]() {
            if (safeThis == nullptr) return;
            safeThis->storageBusy_.store(false);
            safeThis->setFileOperationsBusy(safeThis->backupBusy_.load());
            safeThis->refreshStorageInfo();
            safeThis->storageStatusLabel_.setColour(juce::Label::textColourId,
                                                    res.success ? AppTheme::accentGreen : AppTheme::dangerRed);
            safeThis->storageStatusLabel_.setText(res.message, juce::dontSendNotification);
            if (res.success && res.convertedFiles > 0 && safeThis->onStorageChanged) {
                safeThis->onStorageChanged();
            }
        });
    });
}

void SettingsView::handleBackupLibrary() {
    if (backupBusy_.load() || storageBusy_.load()) return;

    auto now = juce::Time::getCurrentTime();
    juce::String defaultName = "MDinabox_Backup_" + now.formatted("%Y-%m-%d") + ".zip";
    auto defaultDir = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory);
    auto initialFile = defaultDir.getChildFile(defaultName);

    activeFileChooser_ = std::make_unique<juce::FileChooser>(
        "Save Library Backup",
        initialFile,
        "*.zip");

    juce::Component::SafePointer<SettingsView> safeThis(this);
    activeFileChooser_->launchAsync(
        juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::warnAboutOverwriting,
        [safeThis](const juce::FileChooser& chooser) {
            if (safeThis == nullptr) return;
            auto chosen = chooser.getResult();
            if (chosen == juce::File()) return;

            if (!chosen.hasFileExtension(".zip")) {
                chosen = chosen.withFileExtension(".zip");
            }
            safeThis->runExportBackup(chosen.getFullPathName().toStdString());
        });
}

void SettingsView::handleImportBackup() {
    if (backupBusy_.load() || storageBusy_.load()) return;

    auto defaultDir = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory);
    activeFileChooser_ = std::make_unique<juce::FileChooser>(
        "Import Library Backup",
        defaultDir,
        "*.zip");

    juce::Component::SafePointer<SettingsView> safeThis(this);
    activeFileChooser_->launchAsync(
        juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [safeThis](const juce::FileChooser& chooser) {
            if (safeThis == nullptr) return;
            auto chosen = chooser.getResult();
            if (!chosen.existsAsFile()) return;

            juce::String zipPath = chosen.getFullPathName();
            juce::String fileName = chosen.getFileName();

            juce::AlertWindow::showOkCancelBox(
                juce::MessageBoxIconType::WarningIcon,
                "Import Library Backup",
                "Importing \"" + fileName + "\" will replace your current library, songs, tracks, and sets.\n\nDo you want to continue?",
                "Import",
                "Cancel",
                safeThis.getComponent(),
                juce::ModalCallbackFunction::create([safeThis, zipPath](int result) {
                    if (safeThis == nullptr || result == 0) return;
                    safeThis->runImportBackup(zipPath.toStdString());
                }));
        });
}

void SettingsView::runExportBackup(const std::string& destZipPath) {
    if (backupWorker_.joinable()) {
        backupWorker_.join();
    }
    backupBusy_.store(true);
    setFileOperationsBusy(true);
    backupStatusLabel_.setColour(juce::Label::textColourId, AppTheme::warningAmber);
    backupStatusLabel_.setText("Starting library backup...", juce::dontSendNotification);

    const auto tracksRoot = AudioAttachmentService::getAudioStorageRoot();
    juce::Component::SafePointer<SettingsView> safeThis(this);

    backupWorker_ = std::thread([this, safeThis, destZipPath, tracksRoot]() {
        auto progressCb = [safeThis](const std::string& msg) {
            juce::MessageManager::callAsync([safeThis, msg]() {
                if (safeThis == nullptr) return;
                safeThis->backupStatusLabel_.setColour(juce::Label::textColourId, AppTheme::warningAmber);
                safeThis->backupStatusLabel_.setText(msg, juce::dontSendNotification);
            });
        };

        auto res = LibraryBackupService::exportBackup(db_, destZipPath, tracksRoot, progressCb);

        juce::MessageManager::callAsync([safeThis, res]() {
            if (safeThis == nullptr) return;
            safeThis->backupBusy_.store(false);
            safeThis->setFileOperationsBusy(safeThis->storageBusy_.load());
            safeThis->refreshStorageInfo();
            safeThis->backupStatusLabel_.setColour(juce::Label::textColourId,
                                                   res.success ? AppTheme::accentGreen : AppTheme::dangerRed);
            safeThis->backupStatusLabel_.setText(res.message, juce::dontSendNotification);
        });
    });
}

void SettingsView::runImportBackup(const std::string& srcZipPath) {
    if (backupWorker_.joinable()) {
        backupWorker_.join();
    }
    backupBusy_.store(true);
    setFileOperationsBusy(true);
    backupStatusLabel_.setColour(juce::Label::textColourId, AppTheme::warningAmber);
    backupStatusLabel_.setText("Starting backup import...", juce::dontSendNotification);

    const auto tracksRoot = AudioAttachmentService::getAudioStorageRoot();
    juce::Component::SafePointer<SettingsView> safeThis(this);

    backupWorker_ = std::thread([this, safeThis, srcZipPath, tracksRoot]() {
        auto progressCb = [safeThis](const std::string& msg) {
            juce::MessageManager::callAsync([safeThis, msg]() {
                if (safeThis == nullptr) return;
                safeThis->backupStatusLabel_.setColour(juce::Label::textColourId, AppTheme::warningAmber);
                safeThis->backupStatusLabel_.setText(msg, juce::dontSendNotification);
            });
        };

        auto beforeReplaceCb = [this]() {
            audioEngine_.clearAllCachedAudio();
        };

        auto res = LibraryBackupService::importBackup(db_, srcZipPath, tracksRoot, beforeReplaceCb, progressCb);

        juce::MessageManager::callAsync([safeThis, res]() {
            if (safeThis == nullptr) return;
            safeThis->backupBusy_.store(false);
            safeThis->setFileOperationsBusy(safeThis->storageBusy_.load());
            safeThis->refreshStorageInfo();
            safeThis->backupStatusLabel_.setColour(juce::Label::textColourId,
                                                   res.success ? AppTheme::accentGreen : AppTheme::dangerRed);
            safeThis->backupStatusLabel_.setText(res.message, juce::dontSendNotification);
            if (res.success && safeThis->onLibraryImported) {
                safeThis->onLibraryImported();
            }
        });
    });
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

void SettingsView::populateStagePresetBox() {
    const int prevIdx = stagePresetBox_.getSelectedItemIndex();
    stagePresetBox_.clear(juce::dontSendNotification);
    stagePresetBox_.addItem("All Views (/views)", 1);
    for (size_t i = 0; i < stagePresets_.size(); ++i) {
        stagePresetBox_.addItem(juce::String::fromUTF8(stagePresets_[i].name.c_str()),
                                static_cast<int>(i + 2));
    }
    const int maxIdx = stagePresetBox_.getNumItems() - 1;
    const int targetIdx = (prevIdx >= 0 && prevIdx <= maxIdx) ? prevIdx : 0;
    stagePresetBox_.setSelectedItemIndex(targetIdx, juce::dontSendNotification);
}

std::string SettingsView::getStageViewsLandingUrl() const {
    int port = StageDisplayServer::kDefaultPort;
    if (stageDisplayServer_ && stageDisplayServer_->isRunning()) {
        port = stageDisplayServer_->getPort();
    } else {
        try {
            port = std::clamp(std::stoi(stagePortEditor_.getText().toStdString()), 1024, 65535);
        } catch (...) {
            port = StageDisplayServer::kDefaultPort;
        }
    }
    return "http://" + StageDisplayServer::detectLocalLanIpAddress() + ":" + std::to_string(port) + "/views";
}

std::string SettingsView::getSelectedStageUrl() const {
    const std::string viewsUrl = getStageViewsLandingUrl();
    const int selId = stagePresetBox_.getSelectedId();
    if (selId >= 2) {
        const size_t idx = static_cast<size_t>(selId - 2);
        if (idx < stagePresets_.size()) {
            const auto pos = viewsUrl.rfind("/views");
            const std::string base = (pos != std::string::npos) ? viewsUrl.substr(0, pos) : viewsUrl;
            return base + "/view/" + StageViewPreset::sanitizeSlug(stagePresets_[idx].id);
        }
    }
    return viewsUrl;
}

void SettingsView::refreshStageDisplayStatus() {
    const bool running = stageDisplayServer_ && stageDisplayServer_->isRunning();
    const int clients = running ? stageDisplayServer_->getConnectedClientCount() : 0;

    if (running) {
        stageStatusBadgeLabel_.setColour(juce::Label::textColourId, AppTheme::accentGreen);
        const juce::String msg = (clients == 0)
            ? "Running (0 viewers)"
            : ("Running (" + juce::String(clients) + (clients == 1 ? " viewer)" : " viewers)"));
        stageStatusBadgeLabel_.setText(msg, juce::dontSendNotification);
    } else {
        stageStatusBadgeLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
        stageStatusBadgeLabel_.setText("Stopped", juce::dontSendNotification);
    }

    const std::string url = getSelectedStageUrl();
    stageUrlLabel_.setText(juce::String(url), juce::dontSendNotification);
    stageUrlLabel_.setColour(juce::Label::textColourId,
                             running ? juce::Colour(0xFF7DD3FC) : AppTheme::textMuted);
    stageOpenBrowserButton_.setEnabled(running);

    if (stageQrCode_) {
        stageQrCode_->setUrl(getStageViewsLandingUrl(), running);
    }
}

void SettingsView::applyStageServerToggle() {
    if (!stageDisplayServer_) return;

    int port = StageDisplayServer::kDefaultPort;
    try {
        port = std::clamp(std::stoi(stagePortEditor_.getText().toStdString()), 1024, 65535);
    } catch (...) {
        port = StageDisplayServer::kDefaultPort;
    }
    stagePortEditor_.setText(juce::String(port), false);
    saveSetting(StageDisplayServer::kPortSettingKey, std::to_string(port));

    const bool wantEnabled = stageEnableToggle_.getToggleState();
    if (wantEnabled) {
        if (!stageDisplayServer_->isRunning() || stageDisplayServer_->getPort() != port) {
            std::string err;
            if (!stageDisplayServer_->start(port, &err)) {
                stageEnableToggle_.setToggleState(false, juce::dontSendNotification);
                saveSetting(StageDisplayServer::kEnabledSettingKey, "0");
                stageStatusBadgeLabel_.setColour(juce::Label::textColourId, AppTheme::dangerRed);
                stageStatusBadgeLabel_.setText(err.empty() ? "Failed to start server" : juce::String(err),
                                               juce::dontSendNotification);
                return;
            }
        }
        saveSetting(StageDisplayServer::kEnabledSettingKey, "1");
    } else {
        stageDisplayServer_->stop();
        saveSetting(StageDisplayServer::kEnabledSettingKey, "0");
    }

    refreshStageDisplayStatus();
    if (onStageDisplayChanged) {
        onStageDisplayChanged();
    }
}

void SettingsView::applyStageClickScrollSetting() {
    const int secs = StageDisplayServer::parseScrollDurationSeconds(
        stageClickScrollEditor_.getText().toStdString(),
        StageDisplayServer::kDefaultClickScrollSeconds);
    stageClickScrollEditor_.setText(juce::String(StageDisplayServer::formatScrollDurationMmSs(secs)), false);
    saveSetting(StageDisplayServer::kClickScrollSecondsSettingKey, std::to_string(secs));
    if (onStageDisplayChanged) {
        onStageDisplayChanged();
    }
}

void SettingsView::applyStageRemoteSettings() {
    const bool enabled = stageRemoteEnableToggle_.getToggleState();
    const std::string cleanPin = StageDisplayServer::sanitizeRemotePin(stageRemotePinEditor_.getText().toStdString());
    stageRemotePinEditor_.setText(juce::String(cleanPin), false);
    stageRemotePinEditor_.setEnabled(enabled);
    saveSetting(StageDisplayServer::kRemoteEnabledSettingKey, enabled ? "1" : "0");
    saveSetting(StageDisplayServer::kRemotePinSettingKey, cleanPin);
    if (stageDisplayServer_) {
        stageDisplayServer_->setRemoteControlConfig(enabled, cleanPin);
    }
}

void SettingsView::persistStagePresets(const std::vector<StageViewPreset>& presets) {
    stagePresets_ = presets.empty() ? getDefaultStageViewPresets() : presets;
    saveSetting(StageDisplayServer::kPresetsSettingKey, serializeStageViewPresetsToJson(stagePresets_));
    if (stageDisplayServer_) {
        stageDisplayServer_->setPresets(stagePresets_);
    }
    populateStagePresetBox();
    refreshStageDisplayStatus();
    if (onStageDisplayChanged) {
        onStageDisplayChanged();
    }
}

void SettingsView::openStagePresetEditorDialog() {
    class StagePresetEditorContent : public juce::Component, public juce::ListBoxModel {
    public:
        StagePresetEditorContent(std::vector<StageViewPreset> initialPresets,
                                 std::string baseUrl,
                                 bool serverRunning,
                                 std::function<void(const std::vector<StageViewPreset>&)> onChanged,
                                 std::function<void()> onClose)
            : presets_(std::move(initialPresets)),
              baseUrl_(std::move(baseUrl)),
              serverRunning_(serverRunning),
              onChanged_(std::move(onChanged)),
              onClose_(std::move(onClose)) {
            if (presets_.empty()) presets_ = getDefaultStageViewPresets();

            listBox_.setModel(this);
            listBox_.setRowHeight(30);
            addAndMakeVisible(listBox_);

            auto setupBtn = [this](juce::TextButton& b) {
                b.setWantsKeyboardFocus(false);
                addAndMakeVisible(b);
            };
            setupBtn(addBtn_);
            setupBtn(dupBtn_);
            setupBtn(delBtn_);
            setupBtn(copyBtn_);
            setupBtn(openBtn_);
            setupBtn(closeBtn_);
            delBtn_.setColour(juce::TextButton::buttonColourId, AppTheme::dangerRed);
            closeBtn_.setColour(juce::TextButton::buttonColourId, AppTheme::primaryBlue);
            openBtn_.setEnabled(serverRunning_);

            addBtn_.onClick = [this]() {
                StageViewPreset p;
                p.name = "Custom View " + std::to_string(presets_.size() + 1);
                p.id = makeUniqueSlug(p.name, -1);
                presets_.push_back(std::move(p));
                selectedIdx_ = static_cast<int>(presets_.size()) - 1;
                notifyAndRefreshList();
            };
            dupBtn_.onClick = [this]() {
                if (selectedIdx_ < 0 || selectedIdx_ >= static_cast<int>(presets_.size())) return;
                StageViewPreset copy = presets_[static_cast<size_t>(selectedIdx_)];
                copy.name += " Copy";
                copy.id = makeUniqueSlug(copy.name, -1);
                presets_.push_back(std::move(copy));
                selectedIdx_ = static_cast<int>(presets_.size()) - 1;
                notifyAndRefreshList();
            };
            delBtn_.onClick = [this]() {
                if (presets_.size() <= 1 || selectedIdx_ < 0 || selectedIdx_ >= static_cast<int>(presets_.size())) return;
                presets_.erase(presets_.begin() + selectedIdx_);
                selectedIdx_ = std::clamp(selectedIdx_, 0, static_cast<int>(presets_.size()) - 1);
                notifyAndRefreshList();
            };
            copyBtn_.onClick = [this]() {
                juce::SystemClipboard::copyTextToClipboard(urlLabel_.getText());
            };
            openBtn_.onClick = [this]() {
                juce::URL(urlLabel_.getText()).launchInDefaultBrowser();
            };
            closeBtn_.onClick = [this]() {
                if (onClose_) onClose_();
            };

            auto setupLbl = [this](juce::Label& l, bool section = false) {
                l.setFont(juce::FontOptions(section ? 12.0f : 11.5f, juce::Font::bold));
                l.setColour(juce::Label::textColourId, section ? AppTheme::textLight : AppTheme::textMuted);
                addAndMakeVisible(l);
            };
            setupLbl(nameLabel_);
            setupLbl(urlTitleLabel_);
            setupLbl(widgetsHeading_, true);
            setupLbl(appearanceHeading_, true);
            setupLbl(chordModeLabel_);
            setupLbl(themeLabel_);
            setupLbl(fontSizeLabel_);

            nameEditor_.onTextChange = [this]() {
                if (loading_ || selectedIdx_ < 0 || selectedIdx_ >= static_cast<int>(presets_.size())) return;
                auto& p = presets_[static_cast<size_t>(selectedIdx_)];
                p.name = nameEditor_.getText().toStdString();
                if (!p.name.empty()) {
                    p.id = makeUniqueSlug(p.name, selectedIdx_);
                }
                updateUrlPreview();
                listBox_.repaint();
                if (onChanged_) onChanged_(presets_);
            };
            addAndMakeVisible(nameEditor_);

            urlLabel_.setFont(juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), 11.5f, juce::Font::plain));
            urlLabel_.setColour(juce::Label::textColourId, juce::Colour(0xFF7DD3FC));
            addAndMakeVisible(urlLabel_);

            auto wireToggle = [this](juce::ToggleButton& tb, bool StageViewPreset::*member) {
                tb.setWantsKeyboardFocus(false);
                tb.onClick = [this, &tb, member]() {
                    if (loading_ || selectedIdx_ < 0 || selectedIdx_ >= static_cast<int>(presets_.size())) return;
                    presets_[static_cast<size_t>(selectedIdx_)].*member = tb.getToggleState();
                    chordModeBox_.setEnabled(showLyricsToggle_.getToggleState());
                    if (onChanged_) onChanged_(presets_);
                };
                addAndMakeVisible(tb);
            };
            wireToggle(showHeaderToggle_, &StageViewPreset::showSongHeader);
            wireToggle(showBannerToggle_, &StageViewPreset::showNowNextBanner);
            wireToggle(showBeatToggle_, &StageViewPreset::showBeatPulse);
            wireToggle(showWaveformToggle_, &StageViewPreset::showWaveformTimeline);
            wireToggle(showMdNotesToggle_, &StageViewPreset::showMdNotes);
            wireToggle(showLyricsToggle_, &StageViewPreset::showLyricsChords);
            wireToggle(sheetModeToggle_, &StageViewPreset::sheetMode);
            wireToggle(showSetlistToggle_, &StageViewPreset::showSetlistSidebar);
            wireToggle(allowRemoteToggle_, &StageViewPreset::allowRemoteControl);
            wireToggle(lockControlsToggle_, &StageViewPreset::lockViewerControls);

            chordModeBox_.addItem("Lyrics & Chords", 1);
            chordModeBox_.addItem("Lyrics Only", 2);
            chordModeBox_.addItem("Chords Only", 3);
            chordModeBox_.onChange = [this]() {
                if (loading_ || selectedIdx_ < 0 || selectedIdx_ >= static_cast<int>(presets_.size())) return;
                const int id = chordModeBox_.getSelectedId();
                presets_[static_cast<size_t>(selectedIdx_)].chordMode =
                    (id == 2) ? "lyrics" : ((id == 3) ? "chords" : "both");
                if (onChanged_) onChanged_(presets_);
            };
            addAndMakeVisible(chordModeBox_);

            themeBox_.addItem("MDinabox Dark", 1);
            themeBox_.addItem("Pure Black Stage", 2);
            themeBox_.onChange = [this]() {
                if (loading_ || selectedIdx_ < 0 || selectedIdx_ >= static_cast<int>(presets_.size())) return;
                presets_[static_cast<size_t>(selectedIdx_)].theme =
                    (themeBox_.getSelectedId() == 2) ? "black" : "dark";
                if (onChanged_) onChanged_(presets_);
            };
            addAndMakeVisible(themeBox_);

            fontSizeBox_.addItem("Small", 1);
            fontSizeBox_.addItem("Medium", 2);
            fontSizeBox_.addItem("Large", 3);
            fontSizeBox_.addItem("Extra Large", 4);
            fontSizeBox_.onChange = [this]() {
                if (loading_ || selectedIdx_ < 0 || selectedIdx_ >= static_cast<int>(presets_.size())) return;
                const int id = fontSizeBox_.getSelectedId();
                presets_[static_cast<size_t>(selectedIdx_)].fontSize =
                    (id == 1) ? "small" : ((id == 2) ? "medium" : ((id == 4) ? "xl" : "large"));
                if (onChanged_) onChanged_(presets_);
            };
            addAndMakeVisible(fontSizeBox_);

            listBox_.updateContent();
            listBox_.selectRow(0);
            loadSelectedPreset();
        }

        int getNumRows() override { return static_cast<int>(presets_.size()); }

        void paintListBoxItem(int row, juce::Graphics& g, int w, int h, bool selected) override {
            if (row < 0 || row >= static_cast<int>(presets_.size())) return;
            if (selected) {
                g.setColour(AppTheme::primaryBlue.withAlpha(0.28f));
                g.fillRect(0, 0, w, h);
            }
            g.setColour(AppTheme::textLight);
            g.setFont(juce::FontOptions(12.5f, selected ? juce::Font::bold : juce::Font::plain));
            g.drawText(juce::String::fromUTF8(presets_[static_cast<size_t>(row)].name.c_str()),
                       10, 0, w - 16, h, juce::Justification::centredLeft, true);
        }

        void selectedRowsChanged(int lastRowSelected) override {
            if (lastRowSelected >= 0 && lastRowSelected < static_cast<int>(presets_.size())) {
                selectedIdx_ = lastRowSelected;
                loadSelectedPreset();
            }
        }

        void paint(juce::Graphics& g) override {
            g.fillAll(AppTheme::bgDark);
            g.setColour(AppTheme::borderCol);
            g.drawVerticalLine(206, 12.0f, static_cast<float>(getHeight() - 12));
        }

        void resized() override {
            auto area = getLocalBounds().reduced(14);
            auto left = area.removeFromLeft(184);
            auto leftBtns = left.removeFromBottom(28);
            const int bw = (leftBtns.getWidth() - 8) / 3;
            addBtn_.setBounds(leftBtns.removeFromLeft(bw));
            leftBtns.removeFromLeft(4);
            dupBtn_.setBounds(leftBtns.removeFromLeft(bw));
            leftBtns.removeFromLeft(4);
            delBtn_.setBounds(leftBtns);
            left.removeFromBottom(8);
            listBox_.setBounds(left);

            area.removeFromLeft(18);
            auto footer = area.removeFromBottom(30);
            closeBtn_.setBounds(footer.removeFromRight(84));

            area.removeFromBottom(8);
            auto nameRow = area.removeFromTop(26);
            nameLabel_.setBounds(nameRow.removeFromLeft(66));
            nameEditor_.setBounds(nameRow);

            area.removeFromTop(8);
            auto urlRow = area.removeFromTop(26);
            urlTitleLabel_.setBounds(urlRow.removeFromLeft(66));
            openBtn_.setBounds(urlRow.removeFromRight(58));
            urlRow.removeFromRight(6);
            copyBtn_.setBounds(urlRow.removeFromRight(60));
            urlRow.removeFromRight(6);
            urlLabel_.setBounds(urlRow);

            area.removeFromTop(14);
            widgetsHeading_.setBounds(area.removeFromTop(20));
            area.removeFromTop(6);
            showHeaderToggle_.setBounds(area.removeFromTop(24));
            showBannerToggle_.setBounds(area.removeFromTop(24));
            showBeatToggle_.setBounds(area.removeFromTop(24));
            showWaveformToggle_.setBounds(area.removeFromTop(24));
            showMdNotesToggle_.setBounds(area.removeFromTop(24));

            auto lyricsRow = area.removeFromTop(26);
            showLyricsToggle_.setBounds(lyricsRow.removeFromLeft(205));
            chordModeLabel_.setBounds(lyricsRow.removeFromLeft(48));
            chordModeBox_.setBounds(lyricsRow);

            sheetModeToggle_.setBounds(area.removeFromTop(24));
            showSetlistToggle_.setBounds(area.removeFromTop(24));
            allowRemoteToggle_.setBounds(area.removeFromTop(24));

            area.removeFromTop(14);
            appearanceHeading_.setBounds(area.removeFromTop(20));
            area.removeFromTop(6);

            auto themeRow = area.removeFromTop(26);
            themeLabel_.setBounds(themeRow.removeFromLeft(78));
            themeBox_.setBounds(themeRow.removeFromLeft(170));

            area.removeFromTop(8);
            auto fsRow = area.removeFromTop(26);
            fontSizeLabel_.setBounds(fsRow.removeFromLeft(78));
            fontSizeBox_.setBounds(fsRow.removeFromLeft(170));

            area.removeFromTop(8);
            lockControlsToggle_.setBounds(area.removeFromTop(24));
        }

    private:
        std::string makeUniqueSlug(const std::string& name, int ignoreIdx) const {
            std::string base = StageViewPreset::sanitizeSlug(name);
            std::string candidate = base;
            int suffix = 2;
            auto exists = [&](const std::string& s) {
                for (size_t i = 0; i < presets_.size(); ++i) {
                    if (static_cast<int>(i) == ignoreIdx) continue;
                    if (presets_[i].id == s) return true;
                }
                return false;
            };
            while (exists(candidate)) {
                candidate = base + "-" + std::to_string(suffix++);
            }
            return candidate;
        }

        void updateUrlPreview() {
            if (selectedIdx_ < 0 || selectedIdx_ >= static_cast<int>(presets_.size())) return;
            urlLabel_.setText(juce::String(baseUrl_ + "/view/" + presets_[static_cast<size_t>(selectedIdx_)].id),
                              juce::dontSendNotification);
        }

        void loadSelectedPreset() {
            if (selectedIdx_ < 0 || selectedIdx_ >= static_cast<int>(presets_.size())) return;
            loading_ = true;
            const auto& p = presets_[static_cast<size_t>(selectedIdx_)];
            nameEditor_.setText(juce::String::fromUTF8(p.name.c_str()), false);
            updateUrlPreview();
            showHeaderToggle_.setToggleState(p.showSongHeader, juce::dontSendNotification);
            showBannerToggle_.setToggleState(p.showNowNextBanner, juce::dontSendNotification);
            showBeatToggle_.setToggleState(p.showBeatPulse, juce::dontSendNotification);
            showWaveformToggle_.setToggleState(p.showWaveformTimeline, juce::dontSendNotification);
            showMdNotesToggle_.setToggleState(p.showMdNotes, juce::dontSendNotification);
            showLyricsToggle_.setToggleState(p.showLyricsChords, juce::dontSendNotification);
            sheetModeToggle_.setToggleState(p.sheetMode, juce::dontSendNotification);
            showSetlistToggle_.setToggleState(p.showSetlistSidebar, juce::dontSendNotification);
            allowRemoteToggle_.setToggleState(p.allowRemoteControl, juce::dontSendNotification);
            lockControlsToggle_.setToggleState(p.lockViewerControls, juce::dontSendNotification);

            int cmId = (p.chordMode == "lyrics") ? 2 : ((p.chordMode == "chords") ? 3 : 1);
            chordModeBox_.setSelectedId(cmId, juce::dontSendNotification);
            chordModeBox_.setEnabled(p.showLyricsChords);
            themeBox_.setSelectedId(p.theme == "black" ? 2 : 1, juce::dontSendNotification);
            int fsId = (p.fontSize == "small") ? 1 : ((p.fontSize == "medium") ? 2 : ((p.fontSize == "xl") ? 4 : 3));
            fontSizeBox_.setSelectedId(fsId, juce::dontSendNotification);
            delBtn_.setEnabled(presets_.size() > 1);
            loading_ = false;
        }

        void notifyAndRefreshList() {
            listBox_.updateContent();
            listBox_.selectRow(selectedIdx_);
            loadSelectedPreset();
            if (onChanged_) onChanged_(presets_);
        }

        std::vector<StageViewPreset> presets_;
        std::string baseUrl_;
        bool serverRunning_ = false;
        std::function<void(const std::vector<StageViewPreset>&)> onChanged_;
        std::function<void()> onClose_;
        int selectedIdx_ = 0;
        bool loading_ = false;

        juce::ListBox listBox_;
        juce::TextButton addBtn_{"+ New"};
        juce::TextButton dupBtn_{"Dup"};
        juce::TextButton delBtn_{"Delete"};

        juce::Label nameLabel_{{}, "Name:"};
        juce::TextEditor nameEditor_;
        juce::Label urlTitleLabel_{{}, "URL:"};
        juce::Label urlLabel_;
        juce::TextButton copyBtn_{"Copy"};
        juce::TextButton openBtn_{"Open"};

        juce::Label widgetsHeading_{{}, "WIDGETS TO DISPLAY"};
        juce::ToggleButton showHeaderToggle_{"Song Header (Title, BPM, Key)"};
        juce::ToggleButton showBannerToggle_{"NOW / NEXT Section Banner & Countdown"};
        juce::ToggleButton showBeatToggle_{"Beat / Count-In Pulse Indicator"};
        juce::ToggleButton showWaveformToggle_{"Waveform & Section Timeline"};
        juce::ToggleButton showMdNotesToggle_{"MD Notes Callout (auto-hidden when empty)"};
        juce::ToggleButton showLyricsToggle_{"Scrolling Lyrics / Chords"};
        juce::ToggleButton sheetModeToggle_{"One-Screen Chord Sheets (Manual Scroll, No Auto-Scroll)"};
        juce::Label chordModeLabel_{{}, "Mode:"};
        juce::ComboBox chordModeBox_;
        juce::ToggleButton showSetlistToggle_{"Read-Only Setlist Sidebar"};
        juce::ToggleButton allowRemoteToggle_{"Allow Remote Control (MD Remote — interactive controls)"};

        juce::Label appearanceHeading_{{}, "APPEARANCE & LOCK"};
        juce::Label themeLabel_{{}, "Theme:"};
        juce::ComboBox themeBox_;
        juce::Label fontSizeLabel_{{}, "Text Size:"};
        juce::ComboBox fontSizeBox_;
        juce::ToggleButton lockControlsToggle_{"Lock viewer controls (hide gear icon for TVs)"};
        juce::TextButton closeBtn_{"Done"};
    };

    class StagePresetDialogWindow : public juce::DialogWindow {
    public:
        StagePresetDialogWindow(std::function<void()> onClose)
            : juce::DialogWindow("Configure Stage Display Views", AppTheme::bgDark, true, true),
              onClose_(std::move(onClose)) {}
        void closeButtonPressed() override {
            if (onClose_) onClose_();
        }
    private:
        std::function<void()> onClose_;
    };

    int port = StageDisplayServer::kDefaultPort;
    if (stageDisplayServer_ && stageDisplayServer_->isRunning()) {
        port = stageDisplayServer_->getPort();
    } else {
        try { port = std::clamp(std::stoi(stagePortEditor_.getText().toStdString()), 1024, 65535); } catch (...) {}
    }
    const std::string baseUrl = "http://" + StageDisplayServer::detectLocalLanIpAddress() + ":" + std::to_string(port);
    const bool running = stageDisplayServer_ && stageDisplayServer_->isRunning();

    juce::Component::SafePointer<SettingsView> safeThis(this);
    auto content = std::make_unique<StagePresetEditorContent>(
        stagePresets_,
        baseUrl,
        running,
        [safeThis](const std::vector<StageViewPreset>& updated) {
            if (safeThis != nullptr) safeThis->persistStagePresets(updated);
        },
        [safeThis]() {
            if (safeThis != nullptr) safeThis->stagePresetEditorWindow_.reset();
        });

    stagePresetEditorWindow_ = std::make_unique<StagePresetDialogWindow>([safeThis]() {
        if (safeThis != nullptr) safeThis->stagePresetEditorWindow_.reset();
    });
    stagePresetEditorWindow_->setUsingNativeTitleBar(true);
    stagePresetEditorWindow_->setResizable(true, true);
    stagePresetEditorWindow_->setResizeLimits(580, 492, 1000, 780);
    content->setSize(680, 524);
    stagePresetEditorWindow_->setContentOwned(content.release(), true);
    stagePresetEditorWindow_->centreAroundComponent(this, 680, 524);
    stagePresetEditorWindow_->setVisible(true);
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

    const int rowH = 26;
    const int gap = 8;

    if (activeTab_ == SettingsTab::Audio) {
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
    } else if (activeTab_ == SettingsTab::StorageAndBackup) {
        auto layoutAudioCard = [&](juce::Rectangle<int> bounds) {
            if (bounds.getHeight() < 110) return;
            auto card = bounds.reduced(16, 12);
            storageSectionLabel_.setBounds(card.removeFromTop(20));
            card.removeFromTop(6);
            storagePathLabel_.setBounds(card.removeFromTop(20));
            card.removeFromTop(4);
            storageStatsLabel_.setBounds(card.removeFromTop(20));
            card.removeFromTop(10);

            auto folderRow = card.removeFromTop(28);
            const int chooseW = std::min(156, std::max(110, (folderRow.getWidth() - 10) / 2));
            const int resetW = std::min(126, std::max(96, folderRow.getWidth() - chooseW - 10));
            chooseStorageButton_.setBounds(folderRow.removeFromLeft(chooseW));
            folderRow.removeFromLeft(10);
            resetStorageButton_.setBounds(folderRow.removeFromLeft(resetW));

            card.removeFromTop(8);
            auto flacRow = card.removeFromTop(28);
            compressWavsButton_.setBounds(flacRow.removeFromLeft(std::min(250, flacRow.getWidth())));

            card.removeFromTop(8);
            storageStatusLabel_.setBounds(card);
        };

        auto layoutChordCard = [&](juce::Rectangle<int> bounds) {
            if (bounds.getHeight() < 110) return;
            auto card = bounds.reduced(16, 12);
            chordStorageSectionLabel_.setBounds(card.removeFromTop(20));
            card.removeFromTop(6);
            chordStoragePathLabel_.setBounds(card.removeFromTop(20));
            card.removeFromTop(4);
            chordStorageStatsLabel_.setBounds(card.removeFromTop(20));
            card.removeFromTop(10);

            auto folderRow = card.removeFromTop(28);
            const int chooseW = std::min(156, std::max(110, (folderRow.getWidth() - 10) / 2));
            const int resetW = std::min(126, std::max(96, folderRow.getWidth() - chooseW - 10));
            chooseChordStorageButton_.setBounds(folderRow.removeFromLeft(chooseW));
            folderRow.removeFromLeft(10);
            resetChordStorageButton_.setBounds(folderRow.removeFromLeft(resetW));

            card.removeFromTop(10);
            chordStorageStatusLabel_.setBounds(card);
        };

        if (fullArea.getWidth() >= 760) {
            auto col = fullArea.withWidth(std::min(960, fullArea.getWidth()));

            // Top row: Audio Storage (left) & Chord Sheets Storage (right) side-by-side
            auto topRow = col.removeFromTop(std::min(214, col.getHeight()));
            const int leftW = (topRow.getWidth() - 16) / 2;
            storageCardBounds_ = topRow.removeFromLeft(leftW);
            topRow.removeFromLeft(16);
            chordStorageCardBounds_ = topRow;
            layoutAudioCard(storageCardBounds_);
            layoutChordCard(chordStorageCardBounds_);

            col.removeFromTop(16);

            // Bottom row: Library Backup & Restore full-width
            backupCardBounds_ = col.removeFromTop(std::min(168, col.getHeight()));
        } else {
            auto col = fullArea.withWidth(std::min(760, fullArea.getWidth()));
            storageCardBounds_ = col.removeFromTop(std::min(210, col.getHeight()));
            layoutAudioCard(storageCardBounds_);
            col.removeFromTop(12);
            chordStorageCardBounds_ = col.removeFromTop(std::min(166, col.getHeight()));
            layoutChordCard(chordStorageCardBounds_);
            col.removeFromTop(12);
            backupCardBounds_ = col.removeFromTop(std::min(164, col.getHeight()));
        }

        if (backupCardBounds_.getHeight() >= 100) {
            auto card = backupCardBounds_.reduced(16, 12);
            backupSectionLabel_.setBounds(card.removeFromTop(20));
            card.removeFromTop(6);
            backupInfoLabel_.setBounds(card.removeFromTop(34));
            card.removeFromTop(10);

            auto btnRow = card.removeFromTop(30);
            backupLibraryButton_.setBounds(btnRow.removeFromLeft(168));
            btnRow.removeFromLeft(10);
            importBackupButton_.setBounds(btnRow.removeFromLeft(168));

            card.removeFromTop(8);
            backupStatusLabel_.setBounds(card);
        }
    } else if (activeTab_ == SettingsTab::MidiAndShortcuts) {
        auto col = fullArea.withWidth(std::min(880, fullArea.getWidth()));
        midiCardBounds_ = col;
        if (midiCardBounds_.getHeight() > 80) {
            auto card = midiCardBounds_.reduced(16, 14);
            auto hdrRow = card.removeFromTop(24);
            resetKeysButton_.setBounds(hdrRow.removeFromRight(84));
            hdrRow.removeFromRight(10);
            keyboardShortcutsToggle_.setBounds(hdrRow.removeFromRight(154));
            midiSectionLabel_.setBounds(hdrRow);

            card.removeFromTop(10);
            auto devRow = card.removeFromTop(rowH);
            midiInputLabel_.setBounds(devRow.removeFromLeft(90));
            refreshMidiButton_.setBounds(devRow.removeFromRight(82));
            devRow.removeFromRight(8);
            midiInputBox_.setBounds(devRow);

            card.removeFromTop(6);
            auto profRow = card.removeFromTop(rowH);
            midiProfileLabel_.setBounds(profRow.removeFromLeft(90));
            midiProfileBox_.setBounds(profRow);

            card.removeFromTop(6);
            auto outRow = card.removeFromTop(rowH);
            midiOutputLabel_.setBounds(outRow.removeFromLeft(90));
            midiOutputTestButton_.setBounds(outRow.removeFromRight(58));
            outRow.removeFromRight(6);
            midiSectionCuesToggle_.setBounds(outRow.removeFromRight(114));
            outRow.removeFromRight(6);
            midiClockOutToggle_.setBounds(outRow.removeFromRight(98));
            outRow.removeFromRight(8);
            midiOutputBox_.setBounds(outRow);

            card.removeFromTop(5);
            midiStatusLabel_.setBounds(card.removeFromTop(18));

            card.removeFromTop(6);
            auto addRow = card.removeFromTop(rowH);
            addControlLabel_.setBounds(addRow.removeFromLeft(90));
            addControlBox_.setBounds(addRow);

            card.removeFromTop(8);
            midiRowsViewport_.setBounds(card);
            layoutMidiRows();
        }
    } else if (activeTab_ == SettingsTab::StageDisplay) {
        auto col = fullArea.withWidth(std::min(840, fullArea.getWidth()));
        stageDisplayCardBounds_ = col.removeFromTop(std::min(258, col.getHeight()));
        if (stageDisplayCardBounds_.getHeight() >= 120) {
            auto card = stageDisplayCardBounds_.reduced(16, 14);

            if (stageQrCode_) {
                const int qrW = std::min(184, std::max(110, card.getHeight() - 8));
                auto qrSlot = card.removeFromRight(qrW);
                card.removeFromRight(16);
                stageQrCode_->setBounds(qrSlot);
            }

            auto hdrRow = card.removeFromTop(22);
            stageStatusBadgeLabel_.setBounds(hdrRow.removeFromRight(160));
            stageSectionLabel_.setBounds(hdrRow);

            card.removeFromTop(10);
            auto topCtrlRow = card.removeFromTop(28);
            stageConfigureViewsButton_.setBounds(topCtrlRow.removeFromRight(136));
            topCtrlRow.removeFromRight(8);
            stagePortEditor_.setBounds(topCtrlRow.removeFromRight(60));
            topCtrlRow.removeFromRight(6);
            stagePortLabel_.setBounds(topCtrlRow.removeFromRight(36));
            topCtrlRow.removeFromRight(8);
            stageEnableToggle_.setBounds(topCtrlRow);

            card.removeFromTop(10);
            auto presetRow = card.removeFromTop(28);
            stagePresetLabel_.setBounds(presetRow.removeFromLeft(44));
            stageOpenBrowserButton_.setBounds(presetRow.removeFromRight(62));
            presetRow.removeFromRight(6);
            stageCopyUrlButton_.setBounds(presetRow.removeFromRight(82));
            presetRow.removeFromRight(8);
            stagePresetBox_.setBounds(presetRow);

            card.removeFromTop(10);
            auto scrollRow = card.removeFromTop(26);
            stageClickScrollLabel_.setBounds(scrollRow.removeFromLeft(84));
            stageClickScrollEditor_.setBounds(scrollRow.removeFromLeft(64));
            scrollRow.removeFromLeft(8);
            stageClickScrollHintLabel_.setBounds(scrollRow);

            card.removeFromTop(10);
            auto remoteRow = card.removeFromTop(26);
            stageRemoteEnableToggle_.setBounds(remoteRow.removeFromLeft(206));
            remoteRow.removeFromLeft(8);
            stageRemotePinLabel_.setBounds(remoteRow.removeFromLeft(34));
            stageRemotePinEditor_.setBounds(remoteRow.removeFromLeft(56));
            remoteRow.removeFromLeft(8);
            stageRemoteHintLabel_.setBounds(remoteRow);

            card.removeFromTop(10);
            stageUrlLabel_.setBounds(card.removeFromTop(20));
        }
    }
}

} // namespace tracks
