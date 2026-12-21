#include "AmbientPadPanelComponent.h"
#include "../../Common/AppTheme.h"
#include <algorithm>
#include <cmath>

namespace tracks {

namespace {
constexpr int kCustomPackIdBase = 100;
} // namespace

AmbientPadPanelComponent::AmbientPadPanelComponent(AudioEngine& audioEngine)
    : audioEngine_(audioEngine) {
    setOpaque(true);

    // Big stage-ready Power toggle button
    powerButton_.setWantsKeyboardFocus(false);
    powerButton_.setMouseCursor(juce::MouseCursor::PointingHandCursor);
    powerButton_.setTooltip("Fade Ambient Pad in or out smoothly (stays on even when click & tracks are stopped)");
    powerButton_.onClick = [this]() {
        togglePadEnabled(true);
    };
    addAndMakeVisible(powerButton_);

    // Follow Song Key toggle
    followKeyToggle_.setWantsKeyboardFocus(false);
    followKeyToggle_.setToggleState(true, juce::dontSendNotification);
    followKeyToggle_.setTooltip("Automatically crossfade the ambient pad whenever the active song's key changes");
    followKeyToggle_.onClick = [this]() {
        setFollowSongKey(followKeyToggle_.getToggleState(), true);
    };
    addAndMakeVisible(followKeyToggle_);

    songKeyHintLabel_.setFont(juce::Font(juce::FontOptions(11.0f, juce::Font::bold)));
    songKeyHintLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
    songKeyHintLabel_.setJustificationType(juce::Justification::centredRight);
    songKeyHintLabel_.setBorderSize(juce::BorderSize<int>(0));
    addAndMakeVisible(songKeyHintLabel_);

    // 12-key pad grid
    for (int pc = 0; pc < 12; ++pc) {
        auto& btn = keyButtons_[static_cast<size_t>(pc)];
        btn.setButtonText(pitchClassToPadKeyName(pc));
        btn.setWantsKeyboardFocus(false);
        btn.setMouseCursor(juce::MouseCursor::PointingHandCursor);
        btn.setTooltip(juce::String("Play ambient pad in ") + pitchClassToPadKeyName(pc) + " (smooth crossfade)");
        btn.onClick = [this, pc]() {
            setManualPitchClass(pc, true);
        };
        addAndMakeVisible(btn);
    }

    auto configureRowLabel = [](juce::Label& lbl) {
        lbl.setFont(juce::Font(juce::FontOptions(10.0f, juce::Font::bold)));
        lbl.setColour(juce::Label::textColourId, AppTheme::textMuted);
        lbl.setJustificationType(juce::Justification::centredLeft);
        lbl.setBorderSize(juce::BorderSize<int>(0));
    };

    // Sound selector (Built-in Warm / Shimmer / Deep + imported Custom Pad Packs)
    configureRowLabel(soundLabel_);
    addAndMakeVisible(soundLabel_);

    soundBox_.setWantsKeyboardFocus(false);
    soundBox_.setTooltip("Choose a built-in synth pad or an imported custom audio pad pack (WAV, FLAC, MP3, M4A)");
    soundBox_.onChange = [this]() {
        const int selId = soundBox_.getSelectedId();
        if (selId >= 1 && selId <= 3) {
            setPadPreset(clampAmbientPadPreset(selId - 1), true);
        } else if (selId >= kCustomPackIdBase) {
            const int idx = selId - kCustomPackIdBase;
            if (idx >= 0 && idx < static_cast<int>(customPacks_.size())) {
                setPadCustomPack(customPacks_[static_cast<size_t>(idx)].id, true, false);
            }
        }
    };
    addAndMakeVisible(soundBox_);

    importPadButton_.setWantsKeyboardFocus(false);
    importPadButton_.setMouseCursor(juce::MouseCursor::PointingHandCursor);
    importPadButton_.setColour(juce::TextButton::buttonColourId, kPadAccent.withAlpha(0.24f));
    importPadButton_.setColour(juce::TextButton::textColourOffId, kPadAccent.brighter(0.45f));
    importPadButton_.setTooltip("Import custom pad pack (folder of 12 keys, or a single audio file like a Spitfire bounce)");
    importPadButton_.onClick = [this]() {
        showImportPadMenu();
    };
    addAndMakeVisible(importPadButton_);

    deletePadButton_.setWantsKeyboardFocus(false);
    deletePadButton_.setMouseCursor(juce::MouseCursor::PointingHandCursor);
    deletePadButton_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel);
    deletePadButton_.setColour(juce::TextButton::textColourOffId, AppTheme::textMuted);
    deletePadButton_.setTooltip("Remove selected custom pad pack");
    deletePadButton_.setEnabled(false);
    deletePadButton_.onClick = [this]() {
        confirmDeleteSelectedCustomPack();
    };
    addAndMakeVisible(deletePadButton_);

    // Level slider
    configureRowLabel(levelLabel_);
    addAndMakeVisible(levelLabel_);
    levelSlider_.setSliderStyle(juce::Slider::LinearHorizontal);
    levelSlider_.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
    levelSlider_.setRange(0.0, 1.0, 0.01);
    levelSlider_.setValue(audioEngine_.getAmbientPadGain(), juce::dontSendNotification);
    levelSlider_.setWantsKeyboardFocus(false);
    levelSlider_.setScrollWheelEnabled(false);
    levelSlider_.setTooltip("Ambient pad output level");
    levelSlider_.onValueChange = [this]() {
        const float g = static_cast<float>(levelSlider_.getValue());
        audioEngine_.setAmbientPadGain(g);
        updateValueLabels();
        notifyChanged();
    };
    addAndMakeVisible(levelSlider_);

    levelValueLabel_.setFont(juce::Font(juce::FontOptions(11.0f, juce::Font::bold)));
    levelValueLabel_.setColour(juce::Label::textColourId, AppTheme::textLight);
    levelValueLabel_.setJustificationType(juce::Justification::centredRight);
    levelValueLabel_.setBorderSize(juce::BorderSize<int>(0));
    addAndMakeVisible(levelValueLabel_);

    // Tone slider
    configureRowLabel(toneLabel_);
    addAndMakeVisible(toneLabel_);
    toneSlider_.setSliderStyle(juce::Slider::LinearHorizontal);
    toneSlider_.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
    toneSlider_.setRange(0.0, 1.0, 0.01);
    toneSlider_.setValue(audioEngine_.getAmbientPadTone(), juce::dontSendNotification);
    toneSlider_.setWantsKeyboardFocus(false);
    toneSlider_.setScrollWheelEnabled(false);
    toneSlider_.setTooltip("Low-pass filter warmth / brightness (at Bright / 100%, custom audio pads pass through transparently)");
    toneSlider_.onValueChange = [this]() {
        const float t = static_cast<float>(toneSlider_.getValue());
        audioEngine_.setAmbientPadTone(t);
        updateValueLabels();
        notifyChanged();
    };
    addAndMakeVisible(toneSlider_);

    toneValueLabel_.setFont(juce::Font(juce::FontOptions(11.0f, juce::Font::bold)));
    toneValueLabel_.setColour(juce::Label::textColourId, AppTheme::textLight);
    toneValueLabel_.setJustificationType(juce::Justification::centredRight);
    toneValueLabel_.setBorderSize(juce::BorderSize<int>(0));
    addAndMakeVisible(toneValueLabel_);

    // Fade time dropdown
    configureRowLabel(fadeLabel_);
    addAndMakeVisible(fadeLabel_);
    fadeBox_.addItem("1.5s", 1);
    fadeBox_.addItem("3.0s", 2);
    fadeBox_.addItem("5.0s", 3);
    fadeBox_.setSelectedId(2, juce::dontSendNotification);
    fadeBox_.setWantsKeyboardFocus(false);
    fadeBox_.setTooltip("Fade-in, fade-out, and key crossfade duration");
    fadeBox_.onChange = [this]() {
        float sec = 3.0f;
        const int id = fadeBox_.getSelectedId();
        if (id == 1) sec = 1.5f;
        else if (id == 3) sec = 5.0f;
        audioEngine_.setAmbientPadFadeSeconds(sec);
        notifyChanged();
    };
    addAndMakeVisible(fadeBox_);

    // Output channel selector
    configureRowLabel(outputLabel_);
    addAndMakeVisible(outputLabel_);
    outputChannelBox_.setWantsKeyboardFocus(false);
    outputChannelBox_.setTooltip("Output channel routing for Ambient Pads (defaults to Ch 2 R to match Tracks)");
    outputChannelBox_.onChange = [this]() {
        const int idx = outputChannelBox_.getSelectedId() - 1;
        if (idx >= 0 && idx < static_cast<int>(outputOptions_.size())) {
            const auto& opt = outputOptions_[static_cast<size_t>(idx)];
            audioEngine_.setAmbientPadOutputRouting(opt.channel, opt.stereo);
            notifyChanged();
        }
    };
    addAndMakeVisible(outputChannelBox_);

    refreshCustomPadPacks();
    updateAvailableChannels(std::max(2, audioEngine_.getCurrentOutputChannels()));
    setSongKey("C");
    updatePowerButtonAppearance();
    updateKeyButtonHighlights();
    updateValueLabels();
}

void AmbientPadPanelComponent::refreshCustomPadPacks() {
    customPacks_ = PadPackService::listCustomPadPacks();
    soundBox_.clear(juce::dontSendNotification);

    soundBox_.addSectionHeading("Built-in Synth");
    soundBox_.addItem("Warm", 1);
    soundBox_.addItem("Shimmer", 2);
    soundBox_.addItem("Deep", 3);

    if (!customPacks_.empty()) {
        soundBox_.addSeparator();
        soundBox_.addSectionHeading("Custom Pad Packs");
        for (size_t i = 0; i < customPacks_.size(); ++i) {
            const auto& pack = customPacks_[i];
            const int nKeys = pack.nativeKeyCount();
            juce::String label = juce::String::fromUTF8(pack.name.c_str());
            if (nKeys == 12) label += " (12 keys)";
            else if (nKeys == 1) label += " (1 key -> all)";
            else label += " (" + juce::String(nKeys) + " keys)";
            soundBox_.addItem(label, kCustomPackIdBase + static_cast<int>(i));
        }
    }

    syncSoundBoxSelection();
}

void AmbientPadPanelComponent::syncSoundBoxSelection() {
    const std::string activePackId = audioEngine_.getAmbientPadCustomPackId();
    bool matchedCustom = false;
    if (!activePackId.empty()) {
        for (size_t i = 0; i < customPacks_.size(); ++i) {
            if (customPacks_[i].id == activePackId) {
                soundBox_.setSelectedId(kCustomPackIdBase + static_cast<int>(i), juce::dontSendNotification);
                matchedCustom = true;
                break;
            }
        }
    }
    if (!matchedCustom) {
        const int presetId = std::clamp(static_cast<int>(audioEngine_.getAmbientPadPreset()) + 1, 1, 3);
        soundBox_.setSelectedId(presetId, juce::dontSendNotification);
    }

    deletePadButton_.setEnabled(matchedCustom);
    deletePadButton_.setColour(juce::TextButton::textColourOffId,
                               matchedCustom ? AppTheme::dangerRed.brighter(0.25f) : AppTheme::textMuted.withAlpha(0.4f));
}

void AmbientPadPanelComponent::setSongKey(const std::string& songKey) {
    songKey_ = songKey.empty() ? "C" : songKey;
    songKeyHintLabel_.setText("Song: " + juce::String(songKey_), juce::dontSendNotification);

    if (followSongKey_) {
        if (audioEngine_.setAmbientPadKey(songKey_)) {
            updatePowerButtonAppearance();
            updateKeyButtonHighlights();
            repaint();
        }
    }
}

void AmbientPadPanelComponent::updateAvailableChannels(int numOutputChannels) {
    availableChannels_ = std::max(1, numOutputChannels);
    outputOptions_.clear();
    outputChannelBox_.clear(juce::dontSendNotification);

    int itemId = 1;
    if (availableChannels_ >= 2) {
        for (int ch = 0; ch + 1 < availableChannels_; ch += 2) {
            juce::String lbl = "Ch " + juce::String(ch + 1) + "-" + juce::String(ch + 2);
            if (ch == 0) lbl += " (L+R)";
            outputChannelBox_.addItem(lbl, itemId++);
            outputOptions_.push_back({ ch, true });
        }
    }
    for (int ch = 0; ch < availableChannels_; ++ch) {
        juce::String lbl = "Ch " + juce::String(ch + 1);
        if (ch == 0) lbl += " (L)";
        else if (ch == 1) lbl += " (R)";
        outputChannelBox_.addItem(lbl, itemId++);
        outputOptions_.push_back({ ch, false });
    }

    syncOutputChannelBoxSelection();
}

void AmbientPadPanelComponent::syncOutputChannelBoxSelection() {
    const int curCh = std::clamp(audioEngine_.getAmbientPadOutputChannel(), 0, std::max(0, availableChannels_ - 1));
    const bool curStereo = audioEngine_.isAmbientPadStereoOutput() && (curCh + 1 < availableChannels_);

    for (size_t i = 0; i < outputOptions_.size(); ++i) {
        if (outputOptions_[i].channel == curCh && outputOptions_[i].stereo == curStereo) {
            outputChannelBox_.setSelectedId(static_cast<int>(i + 1), juce::dontSendNotification);
            return;
        }
    }
    for (size_t i = 0; i < outputOptions_.size(); ++i) {
        if (outputOptions_[i].channel == curCh && !outputOptions_[i].stereo) {
            outputChannelBox_.setSelectedId(static_cast<int>(i + 1), juce::dontSendNotification);
            return;
        }
    }
    if (!outputOptions_.empty()) {
        outputChannelBox_.setSelectedId(1, juce::dontSendNotification);
    }
}

void AmbientPadPanelComponent::setPadEnabled(bool enabled, bool notify) {
    if (audioEngine_.isAmbientPadEnabled() == enabled) {
        updatePowerButtonAppearance();
        return;
    }
    audioEngine_.setAmbientPadEnabled(enabled);
    updatePowerButtonAppearance();
    repaint();
    if (notify && onPadStateChanged) {
        onPadStateChanged(enabled);
    }
}

void AmbientPadPanelComponent::togglePadEnabled(bool notify) {
    setPadEnabled(!isPadEnabled(), notify);
}

void AmbientPadPanelComponent::setFollowSongKey(bool follow, bool notify) {
    followSongKey_ = follow;
    followKeyToggle_.setToggleState(follow, juce::dontSendNotification);
    if (followSongKey_) {
        audioEngine_.setAmbientPadKey(songKey_);
    }
    updatePowerButtonAppearance();
    updateKeyButtonHighlights();
    repaint();
    if (notify) notifyChanged();
}

void AmbientPadPanelComponent::setManualPitchClass(int pitchClass, bool notify) {
    int norm = pitchClass % 12;
    if (norm < 0) norm += 12;
    audioEngine_.setAmbientPadPitchClass(norm);

    auto songPc = parseKeyToPitchClass(songKey_);
    if (followSongKey_ && (!songPc.has_value() || *songPc != norm)) {
        followSongKey_ = false;
        followKeyToggle_.setToggleState(false, juce::dontSendNotification);
    }

    updatePowerButtonAppearance();
    updateKeyButtonHighlights();
    repaint();
    if (notify) notifyChanged();
}

void AmbientPadPanelComponent::setPadGain(float gain01, bool notify) {
    const float clamped = std::clamp(gain01, 0.0f, 1.0f);
    audioEngine_.setAmbientPadGain(clamped);
    levelSlider_.setValue(clamped, juce::dontSendNotification);
    updateValueLabels();
    if (notify) notifyChanged();
}

void AmbientPadPanelComponent::setPadTone(float tone01, bool notify) {
    const float clamped = std::clamp(tone01, 0.0f, 1.0f);
    audioEngine_.setAmbientPadTone(clamped);
    toneSlider_.setValue(clamped, juce::dontSendNotification);
    updateValueLabels();
    if (notify) notifyChanged();
}

void AmbientPadPanelComponent::setPadPreset(AmbientPadPreset preset, bool notify) {
    audioEngine_.setAmbientPadPreset(preset);
    syncSoundBoxSelection();
    repaint();
    if (notify) notifyChanged();
}

bool AmbientPadPanelComponent::setPadCustomPack(const std::string& packId, bool notify, bool loadSynchronously) {
    if (packId.empty()) {
        audioEngine_.clearAmbientPadCustomPack();
        syncSoundBoxSelection();
        repaint();
        if (notify) notifyChanged();
        return true;
    }

    const bool ok = audioEngine_.selectAmbientPadCustomPack(packId, loadSynchronously);
    if (!ok) {
        refreshCustomPadPacks();
    } else {
        syncSoundBoxSelection();
    }
    repaint();
    if (notify) notifyChanged();
    return ok;
}

void AmbientPadPanelComponent::setPadFadeSeconds(float seconds, bool notify) {
    audioEngine_.setAmbientPadFadeSeconds(seconds);
    int id = 2;
    if (seconds <= 2.2f) id = 1;
    else if (seconds >= 4.0f) id = 3;
    fadeBox_.setSelectedId(id, juce::dontSendNotification);
    if (notify) notifyChanged();
}

void AmbientPadPanelComponent::setPadOutputRouting(int channelZeroIdx, bool stereo, bool notify) {
    audioEngine_.setAmbientPadOutputRouting(channelZeroIdx, stereo);
    syncOutputChannelBoxSelection();
    if (notify) notifyChanged();
}

void AmbientPadPanelComponent::refreshLiveStatus() {
    const bool en = audioEngine_.isAmbientPadEnabled();
    const bool aud = audioEngine_.isAmbientPadAudible();
    const int pc = audioEngine_.getAmbientPadPitchClass();
    if (en != lastVisualEnabled_ || aud != lastVisualAudible_ || pc != lastVisualPitchClass_) {
        lastVisualEnabled_ = en;
        lastVisualAudible_ = aud;
        lastVisualPitchClass_ = pc;
        updatePowerButtonAppearance();
        updateKeyButtonHighlights();
        repaint();
    }
}

void AmbientPadPanelComponent::showImportPadMenu() {
    juce::PopupMenu menu;
    menu.addItem(1, "Import Pad Folder (12-Key / Multi-Key Pack)...");
    menu.addItem(2, "Import Single Audio File (e.g. Spitfire Bounce)...");

    juce::Component::SafePointer<AmbientPadPanelComponent> safeThis(this);
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&importPadButton_),
                       [safeThis](int choice) {
                           if (!safeThis) return;
                           if (choice == 1) safeThis->browseImportPadFolder();
                           else if (choice == 2) safeThis->browseImportSinglePadFile();
                       });
}

void AmbientPadPanelComponent::browseImportPadFolder() {
    fileChooser_ = std::make_unique<juce::FileChooser>(
        "Select Folder of Pad Audio Files (WAV, FLAC, MP3, M4A)");
    juce::Component::SafePointer<AmbientPadPanelComponent> safeThis(this);
    fileChooser_->launchAsync(
        juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
        [safeThis](const juce::FileChooser& fc) {
            if (!safeThis) return;
            auto dir = fc.getResult();
            if (!dir.isDirectory()) return;

            std::string err;
            auto imported = PadPackService::importPadFolder(dir.getFullPathName().toStdString(), "", &err);
            if (!imported.has_value()) {
                juce::AlertWindow::showMessageBoxAsync(
                    juce::MessageBoxIconType::WarningIcon,
                    "Import Pad Pack",
                    err.empty() ? "Could not import pad folder." : err);
                return;
            }

            safeThis->refreshCustomPadPacks();
            safeThis->setPadCustomPack(imported->id, true, false);
            const int nKeys = imported->nativeKeyCount();
            juce::String summary = "Imported \"" + juce::String::fromUTF8(imported->name.c_str()) + "\" (" +
                                   juce::String(nKeys) + (nKeys == 1 ? " key" : " keys") + " detected).";
            if (nKeys < 12) {
                summary += "\nMissing keys will be pitch-shifted automatically from the nearest key.";
            }
            juce::AlertWindow::showMessageBoxAsync(
                juce::MessageBoxIconType::InfoIcon,
                "Custom Pad Pack Imported",
                summary);
        });
}

void AmbientPadPanelComponent::browseImportSinglePadFile() {
    fileChooser_ = std::make_unique<juce::FileChooser>(
        "Select Single Pad Audio File (e.g. Spitfire Bounce)",
        juce::File(),
        "*.wav;*.flac;*.mp3;*.m4a;*.aif;*.aiff");
    juce::Component::SafePointer<AmbientPadPanelComponent> safeThis(this);
    fileChooser_->launchAsync(
        juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [safeThis](const juce::FileChooser& fc) {
            if (!safeThis) return;
            auto f = fc.getResult();
            if (!f.existsAsFile()) return;
            safeThis->promptAndImportSinglePadFile(f.getFullPathName().toStdString());
        });
}

void AmbientPadPanelComponent::promptAndImportSinglePadFile(const std::filesystem::path& sourceFile) {
    auto* aw = new juce::AlertWindow(
        "Import Custom Pad File",
        "Choose a display name and the musical key of this audio file.\n"
        "MDinabox will loop it seamlessly and pitch-shift it across all 12 keys automatically.",
        juce::MessageBoxIconType::NoIcon);

    std::string defaultName = sourceFile.stem().string();
    std::replace(defaultName.begin(), defaultName.end(), '_', ' ');
    aw->addTextEditor("name", juce::String::fromUTF8(defaultName.c_str()), "Pack Name:");

    juce::StringArray keyChoices;
    for (int pc = 0; pc < 12; ++pc) {
        keyChoices.add(pitchClassToPadKeyName(pc));
    }
    aw->addComboBox("key", keyChoices, "Recorded Key:");
    if (auto* keyBox = aw->getComboBoxComponent("key")) {
        int detected = PadPackService::detectPitchClassFromFilename(sourceFile.filename().string()).value_or(0);
        keyBox->setSelectedItemIndex(std::clamp(detected, 0, 11), juce::dontSendNotification);
    }

    aw->addButton("Import", 1, juce::KeyPress(juce::KeyPress::returnKey));
    aw->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));

    juce::Component::SafePointer<AmbientPadPanelComponent> safeThis(this);
    aw->enterModalState(true, juce::ModalCallbackFunction::create([safeThis, aw, sourceFile](int res) {
        std::unique_ptr<juce::AlertWindow> deleter(aw);
        if (res != 1 || !safeThis) return;

        const std::string chosenName = aw->getTextEditorContents("name").trim().toStdString();
        int chosenPc = 0;
        if (auto* keyBox = aw->getComboBoxComponent("key")) {
            chosenPc = std::clamp(keyBox->getSelectedItemIndex(), 0, 11);
        }

        std::string err;
        auto imported = PadPackService::importSinglePadFile(sourceFile, chosenName, chosenPc, &err);
        if (!imported.has_value()) {
            juce::AlertWindow::showMessageBoxAsync(
                juce::MessageBoxIconType::WarningIcon,
                "Import Custom Pad",
                err.empty() ? "Could not import pad audio file." : err);
            return;
        }

        safeThis->refreshCustomPadPacks();
        safeThis->setPadCustomPack(imported->id, true, false);
    }), true);
}

void AmbientPadPanelComponent::confirmDeleteSelectedCustomPack() {
    const std::string packId = audioEngine_.getAmbientPadCustomPackId();
    if (packId.empty()) return;

    std::string packName = packId;
    for (const auto& p : customPacks_) {
        if (p.id == packId) {
            packName = p.name;
            break;
        }
    }

    juce::Component::SafePointer<AmbientPadPanelComponent> safeThis(this);
    auto opts = juce::MessageBoxOptions()
                    .withIconType(juce::MessageBoxIconType::QuestionIcon)
                    .withTitle("Remove Custom Pad Pack")
                    .withMessage("Delete custom pad pack \"" + juce::String::fromUTF8(packName.c_str()) +
                                 "\" from MDinabox storage?")
                    .withButton("Delete")
                    .withButton("Cancel");
    juce::AlertWindow::showAsync(opts, [safeThis, packId](int res) {
        if (res != 1 || !safeThis) return;
        std::string err;
        if (!PadPackService::deleteCustomPadPack(packId, &err)) {
            juce::AlertWindow::showMessageBoxAsync(
                juce::MessageBoxIconType::WarningIcon,
                "Remove Custom Pad Pack",
                err.empty() ? "Could not delete custom pad pack." : err);
            return;
        }
        safeThis->audioEngine_.invalidateCustomPadCache(packId);
        safeThis->refreshCustomPadPacks();
        safeThis->notifyChanged();
        safeThis->repaint();
    });
}

void AmbientPadPanelComponent::updatePowerButtonAppearance() {
    const bool on = audioEngine_.isAmbientPadEnabled();
    const bool audible = audioEngine_.isAmbientPadAudible();
    const juce::String keyName(audioEngine_.getAmbientPadKeyName());

    if (on) {
        powerButton_.setButtonText("Pad Active (" + keyName + ")  -  Fade Out");
        powerButton_.setColour(juce::TextButton::buttonColourId, kPadAccent.darker(0.15f));
        powerButton_.setColour(juce::TextButton::textColourOffId, juce::Colours::white);
    } else if (audible) {
        powerButton_.setButtonText("Fading Out (" + keyName + ")  -  Click to Resume");
        powerButton_.setColour(juce::TextButton::buttonColourId, kPadAccent.withAlpha(0.32f));
        powerButton_.setColour(juce::TextButton::textColourOffId, juce::Colours::white);
    } else {
        powerButton_.setButtonText("Start Ambient Pad (" + keyName + ")");
        powerButton_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel.brighter(0.08f));
        powerButton_.setColour(juce::TextButton::textColourOffId, kPadAccent.brighter(0.35f));
    }
}

void AmbientPadPanelComponent::updateKeyButtonHighlights() {
    const int activePc = audioEngine_.getAmbientPadPitchClass();
    const bool on = audioEngine_.isAmbientPadEnabled();

    for (int pc = 0; pc < 12; ++pc) {
        auto& btn = keyButtons_[static_cast<size_t>(pc)];
        const bool selected = (pc == activePc);
        if (selected) {
            btn.setColour(juce::TextButton::buttonColourId,
                          on ? kPadAccent : kPadAccent.withAlpha(0.38f));
            btn.setColour(juce::TextButton::textColourOffId,
                          on ? AppTheme::bgDark : juce::Colours::white);
        } else {
            btn.setColour(juce::TextButton::buttonColourId, AppTheme::bgInput);
            btn.setColour(juce::TextButton::textColourOffId, AppTheme::textLight.withAlpha(0.85f));
        }
    }
}

void AmbientPadPanelComponent::updateValueLabels() {
    const int pct = static_cast<int>(std::round(levelSlider_.getValue() * 100.0));
    levelValueLabel_.setText(juce::String(pct) + "%", juce::dontSendNotification);

    const double t = toneSlider_.getValue();
    juce::String toneTxt = "Warm";
    if (t < 0.25) toneTxt = "Dark";
    else if (t < 0.55) toneTxt = "Warm";
    else if (t < 0.80) toneTxt = "Open";
    else toneTxt = "Bright";
    toneValueLabel_.setText(toneTxt, juce::dontSendNotification);
}

void AmbientPadPanelComponent::notifyChanged() {
    if (onSettingsChanged) {
        onSettingsChanged();
    }
}

void AmbientPadPanelComponent::paint(juce::Graphics& g) {
    auto r = getLocalBounds().toFloat().reduced(0.5f);
    g.setColour(juce::Colour(0xFF131620));
    g.fillRoundedRectangle(r, 6.0f);

    const bool on = audioEngine_.isAmbientPadEnabled();
    const bool audible = audioEngine_.isAmbientPadAudible();

    g.setColour(on ? kPadAccent.withAlpha(0.65f) : AppTheme::borderCol);
    g.drawRoundedRectangle(r, 6.0f, 1.0f);

    // Header bar
    auto hdr = getLocalBounds().reduced(10, 0).removeFromTop(32);
    g.setFont(juce::Font(juce::FontOptions(11.5f, juce::Font::bold)));
    g.setColour(kPadAccent.brighter(0.32f));
    g.drawText("AMBIENT PADS", hdr.removeFromLeft(110), juce::Justification::centredLeft, false);

    // Status pill on right of header
    const juce::String keyName(audioEngine_.getAmbientPadKeyName());
    juce::String badgeText = on ? ("ON - " + keyName) : (audible ? "FADING" : "OFF");
    const juce::Colour badgeCol = on ? kPadAccent : (audible ? AppTheme::warningAmber : AppTheme::textMuted);
    const int badgeW = on ? 68 : (audible ? 58 : 38);
    auto badgeRect = hdr.removeFromRight(badgeW).withSizeKeepingCentre(badgeW, 18).toFloat();
    g.setColour(badgeCol.withAlpha(on ? 0.24f : 0.14f));
    g.fillRoundedRectangle(badgeRect, 4.0f);
    g.setColour(badgeCol.withAlpha(on ? 0.85f : 0.45f));
    g.drawRoundedRectangle(badgeRect, 4.0f, 1.0f);
    g.setFont(juce::Font(juce::FontOptions(9.5f, juce::Font::bold)));
    g.setColour(badgeCol.brighter(0.35f));
    g.drawText(badgeText, badgeRect.toNearestInt(), juce::Justification::centred, false);

    // Divider below header
    g.setColour(AppTheme::borderCol.withAlpha(0.7f));
    g.drawHorizontalLine(32, 8.0f, static_cast<float>(getWidth() - 8));
}

void AmbientPadPanelComponent::resized() {
    auto area = getLocalBounds().reduced(10, 6);
    area.removeFromTop(28); // space for painted header + divider

    const int availH = std::max(120, area.getHeight());
    const bool compact = (availH < 235);
    const int gap = compact ? 4 : 7;
    const int heroH = compact ? 28 : 34;
    const int rowH = compact ? 20 : 24;
    const int keyRowH = compact ? 22 : 26;

    // 1. Hero Start / Fade Out button
    powerButton_.setBounds(area.removeFromTop(heroH));
    area.removeFromTop(gap);

    // 2. Follow Song Key row
    {
        auto row = area.removeFromTop(rowH);
        const int hintW = std::min(72, row.getWidth() / 3);
        songKeyHintLabel_.setBounds(row.removeFromRight(hintW));
        followKeyToggle_.setBounds(row);
    }
    area.removeFromTop(compact ? 3 : 5);

    // 3. 12-Key Pad Grid (2 rows x 6 cols)
    {
        const int keyGap = 4;
        for (int rIdx = 0; rIdx < 2; ++rIdx) {
            auto row = area.removeFromTop(keyRowH);
            const int cellW = std::max(24, (row.getWidth() - keyGap * 5) / 6);
            for (int cIdx = 0; cIdx < 6; ++cIdx) {
                const int pc = rIdx * 6 + cIdx;
                auto cell = (cIdx == 5) ? row : row.removeFromLeft(cellW);
                keyButtons_[static_cast<size_t>(pc)].setBounds(cell);
                if (cIdx < 5) row.removeFromLeft(keyGap);
            }
            if (rIdx == 0) area.removeFromTop(keyGap);
        }
    }
    area.removeFromTop(gap);

    // 4. Sound selector row: SOUND [Dropdown] [+] [x]
    {
        auto row = area.removeFromTop(rowH);
        soundLabel_.setBounds(row.removeFromLeft(44));
        const int iconBtnW = 24;
        deletePadButton_.setBounds(row.removeFromRight(iconBtnW));
        row.removeFromRight(3);
        importPadButton_.setBounds(row.removeFromRight(iconBtnW));
        row.removeFromRight(4);
        soundBox_.setBounds(row);
    }
    area.removeFromTop(gap);

    // 5. Level slider
    {
        auto row = area.removeFromTop(rowH);
        levelLabel_.setBounds(row.removeFromLeft(44));
        levelValueLabel_.setBounds(row.removeFromRight(38));
        levelSlider_.setBounds(row.reduced(2, 0));
    }
    area.removeFromTop(compact ? 3 : 5);

    // 6. Tone slider
    {
        auto row = area.removeFromTop(rowH);
        toneLabel_.setBounds(row.removeFromLeft(44));
        toneValueLabel_.setBounds(row.removeFromRight(38));
        toneSlider_.setBounds(row.reduced(2, 0));
    }
    area.removeFromTop(gap);

    // 7. Bottom row: Fade Time + Output Channel
    {
        auto row = area.removeFromTop(std::min(rowH + 2, std::max(20, area.getHeight())));
        fadeLabel_.setBounds(row.removeFromLeft(34));
        const int fadeW = std::clamp(row.getWidth() * 34 / 100, 56, 70);
        fadeBox_.setBounds(row.removeFromLeft(fadeW));
        row.removeFromLeft(8);
        outputLabel_.setBounds(row.removeFromLeft(28));
        outputChannelBox_.setBounds(row);
    }
}

} // namespace tracks
