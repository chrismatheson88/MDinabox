#include "SettingsView.h"
#include "../../Common/AppTheme.h"
#include "../../Common/QrCodeGenerator.h"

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


void SettingsView::StageQrCodeDeleter::operator()(StageQrCodeComponent* p) const {
    delete p;
}

void SettingsView::setStageQrCodeVisible(bool visible) {
    if (stageQrCode_) stageQrCode_->setVisible(visible);
}

void SettingsView::initStageDisplayTab() {
    // Network Stage Display card
    styleSectionLabel(stageSectionLabel_);
    stageStatusBadgeLabel_.setFont(juce::FontOptions(11.5f, juce::Font::bold));
    stageStatusBadgeLabel_.setJustificationType(juce::Justification::centredRight);
    addAndMakeVisible(stageStatusBadgeLabel_);

    stageEnableToggle_.setWantsKeyboardFocus(false);
    stageEnableToggle_.setTooltip("Host read-only live stage views over local Wi-Fi for phones, tablets, and TVs");
    stageEnableToggle_.onClick = [this]() { applyStageServerToggle(); };
    addAndMakeVisible(stageEnableToggle_);

    styleFieldLabel(stagePortLabel_);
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

    styleFieldLabel(stagePresetLabel_);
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

    styleFieldLabel(stageClickScrollLabel_);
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

    styleFieldLabel(stageRemotePinLabel_);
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

    stageQrCode_.reset(new StageQrCodeComponent(true));
    addAndMakeVisible(stageQrCode_.get());

}

void SettingsView::refreshStageDisplaySettings() {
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

void SettingsView::layoutStageDisplayTab(juce::Rectangle<int> fullArea) {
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

} // namespace tracks
