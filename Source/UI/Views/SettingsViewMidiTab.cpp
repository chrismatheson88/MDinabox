#include "SettingsView.h"
#include "../../Common/AppTheme.h"

namespace tracks {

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


void SettingsView::MidiRowDeleter::operator()(MidiMappingRowComponent* p) const {
    delete p;
}

void SettingsView::initMidiAndShortcutsTab() {
    // MIDI & Keyboard Controls section
    styleSectionLabel(midiSectionLabel_);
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

    styleFieldLabel(midiInputLabel_);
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

    styleFieldLabel(midiProfileLabel_);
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

    styleFieldLabel(midiOutputLabel_);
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

    styleFieldLabel(addControlLabel_);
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

        std::unique_ptr<MidiMappingRowComponent, MidiRowDeleter> row(new MidiMappingRowComponent(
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
            }));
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

void SettingsView::layoutMidiAndShortcutsTab(juce::Rectangle<int> fullArea) {
    const int rowH = 26;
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
}

} // namespace tracks
