#include "ControlSurfaceService.h"
#include <juce_events/juce_events.h>
#include <algorithm>
#include <cctype>
#include <chrono>
#include <set>

namespace tracks {

namespace {

constexpr const char* kSettingKeyboardEnabled = "controls.keyboard_enabled";
constexpr const char* kSettingMidiInputDevice = "midi.input_device";
constexpr const char* kSettingDeviceProfilePrefix = "midi.device_profile.";
constexpr const char* kSettingDeviceBindingPrefix = "midi.device_binding.";
constexpr int64_t kMidiDebounceMs = 60;

std::string defaultBindingSettingKey(ControlAction action) {
    return std::string("midi.binding.") + getControlActionMeta(action).settingKey;
}

std::string deviceBindingSettingKey(const std::string& profileKey, ControlAction action) {
    if (profileKey.empty()) {
        return defaultBindingSettingKey(action);
    }
    return std::string(kSettingDeviceBindingPrefix) + profileKey + "." + getControlActionMeta(action).settingKey;
}

std::string keyBindingSettingKey(ControlAction action) {
    return std::string("controls.key.") + getControlActionMeta(action).settingKey;
}

std::optional<ControlAction> actionFromSettingKey(const std::string& settingKey) {
    for (const auto& meta : getAllControlActionMeta()) {
        if (settingKey == meta.settingKey) {
            return meta.action;
        }
    }
    return std::nullopt;
}

} // namespace

std::string ControlSurfaceService::makeDeviceProfileKey(const std::string& deviceName) {
    std::string out;
    out.reserve(deviceName.size());
    bool lastWasUnderscore = false;
    for (unsigned char ch : deviceName) {
        if (std::isalnum(ch)) {
            out.push_back(static_cast<char>(std::tolower(ch)));
            lastWasUnderscore = false;
        } else {
            if (!out.empty() && !lastWasUnderscore) {
                out.push_back('_');
                lastWasUnderscore = true;
            }
        }
    }
    while (!out.empty() && out.back() == '_') {
        out.pop_back();
    }
    return out;
}

ControlSurfaceService::ControlSurfaceService(DatabaseService& db, bool openMidiDevices)
    : db_(db), openMidiDevices_(openMidiDevices) {
    lastTriggerMs_.fill(0);
    reloadFromDatabase();
}

ControlSurfaceService::~ControlSurfaceService() {
    alive_->store(false, std::memory_order_release);
    std::lock_guard<std::mutex> lock(mutex_);
    closeAllInputsLocked();
}

int ControlSurfaceService::countValidBindings(const BindingTable& table) {
    int count = 0;
    for (const auto& b : table) {
        if (b.has_value() && b->isValid()) {
            ++count;
        }
    }
    return count;
}

const ControlSurfaceService::BindingTable& ControlSurfaceService::getActiveTableLocked() const {
    if (!activeProfileKey_.empty()) {
        auto it = deviceBindings_.find(activeProfileKey_);
        if (it != deviceBindings_.end()) {
            return it->second;
        }
        static const BindingTable kEmptyTable{};
        return kEmptyTable;
    }
    return defaultBindings_;
}

ControlSurfaceService::BindingTable& ControlSurfaceService::getOrCreateTableLocked(const std::string& profileKey) {
    if (profileKey.empty()) {
        return defaultBindings_;
    }
    return deviceBindings_[profileKey];
}

void ControlSurfaceService::reloadFromDatabase() {
    const std::string kbVal = db_.getAppSetting(kSettingKeyboardEnabled, "1");
    keyboardShortcutsEnabled_.store(kbVal != "0" && kbVal != "false", std::memory_order_relaxed);

    const std::string savedInput = db_.getAppSetting(kSettingMidiInputDevice, kAllMidiInputsId);
    auto savedProfiles = db_.listAppSettingsWithPrefix(kSettingDeviceProfilePrefix);
    auto savedDeviceBindings = db_.listAppSettingsWithPrefix(kSettingDeviceBindingPrefix);

    std::lock_guard<std::mutex> lock(mutex_);
    selectedInputId_ = savedInput;
    learningAction_.reset();
    learningKeyAction_.reset();
    deviceBindings_.clear();
    deviceDisplayNames_.clear();

    for (const auto& [key, val] : savedProfiles) {
        const std::string profKey = key.substr(std::string(kSettingDeviceProfilePrefix).size());
        if (!profKey.empty() && !val.empty()) {
            deviceDisplayNames_[profKey] = val;
        }
    }

    for (const auto& [key, val] : savedDeviceBindings) {
        if (val.empty()) continue;
        const std::string rest = key.substr(std::string(kSettingDeviceBindingPrefix).size());
        const size_t dotPos = rest.rfind('.');
        if (dotPos == std::string::npos || dotPos == 0 || dotPos + 1 >= rest.size()) continue;
        const std::string profKey = rest.substr(0, dotPos);
        const std::string actKey = rest.substr(dotPos + 1);
        auto actOpt = actionFromSettingKey(actKey);
        auto bindOpt = MidiBinding::deserialize(val);
        if (actOpt.has_value() && bindOpt.has_value()) {
            deviceBindings_[profKey][static_cast<size_t>(*actOpt)] = *bindOpt;
            if (deviceDisplayNames_.find(profKey) == deviceDisplayNames_.end()) {
                deviceDisplayNames_[profKey] = profKey;
            }
        }
    }

    for (const auto& meta : getAllControlActionMeta()) {
        const std::string raw = db_.getAppSetting(defaultBindingSettingKey(meta.action), "");
        defaultBindings_[static_cast<size_t>(meta.action)] = MidiBinding::deserialize(raw);

        const std::string rawKey = db_.getAppSetting(keyBindingSettingKey(meta.action), "");
        if (meta.isContinuousCc) {
            keyBindings_[static_cast<size_t>(meta.action)].reset();
        } else if (rawKey.empty()) {
            auto def = KeyBinding::defaultForAction(meta.action);
            if (def.isValid()) keyBindings_[static_cast<size_t>(meta.action)] = def;
            else keyBindings_[static_cast<size_t>(meta.action)].reset();
        } else if (rawKey == "none") {
            keyBindings_[static_cast<size_t>(meta.action)].reset();
        } else {
            auto parsed = KeyBinding::deserialize(rawKey);
            if (parsed.has_value()) {
                keyBindings_[static_cast<size_t>(meta.action)] = parsed;
            } else {
                auto def = KeyBinding::defaultForAction(meta.action);
                if (def.isValid()) keyBindings_[static_cast<size_t>(meta.action)] = def;
                else keyBindings_[static_cast<size_t>(meta.action)].reset();
            }
        }
    }

    openConfiguredInputsLocked();
    userPinnedProfile_ = false;
    autoSelectActiveProfileLocked();
}

void ControlSurfaceService::autoSelectActiveProfileLocked() {
    if (userPinnedProfile_) {
        return;
    }

    // If a specific physical MIDI device is open, select its profile automatically.
    // When multiple devices are open under All MIDI Inputs, prefer one that already has saved bindings.
    std::string chosenKey;
    std::string chosenName;
    for (const auto& devName : openInputDeviceNames_) {
        const std::string key = makeDeviceProfileKey(devName);
        if (key.empty()) continue;
        auto it = deviceBindings_.find(key);
        if (it != deviceBindings_.end() && countValidBindings(it->second) > 0) {
            chosenKey = key;
            chosenName = devName;
            break;
        }
        if (chosenKey.empty()) {
            chosenKey = key;
            chosenName = devName;
        }
    }

    if (!chosenKey.empty()) {
        activeProfileKey_ = chosenKey;
        if (!chosenName.empty()) {
            deviceDisplayNames_[chosenKey] = chosenName;
        }
    } else {
        activeProfileKey_.clear();
    }
}

void ControlSurfaceService::setKeyboardShortcutsEnabled(bool enabled) {
    keyboardShortcutsEnabled_.store(enabled, std::memory_order_relaxed);
    db_.setAppSetting(kSettingKeyboardEnabled, enabled ? "1" : "0");
}

std::optional<KeyBinding> ControlSurfaceService::getKeyBinding(ControlAction action) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const size_t idx = static_cast<size_t>(action);
    if (idx >= keyBindings_.size()) return std::nullopt;
    return keyBindings_[idx];
}

void ControlSurfaceService::setKeyBinding(ControlAction action, const KeyBinding& binding) {
    if (getControlActionMeta(action).isContinuousCc) {
        return;
    }
    if (!binding.isValid()) {
        clearKeyBinding(action);
        return;
    }

    std::vector<ControlAction> clearedConflicts;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const size_t idx = static_cast<size_t>(action);
        if (idx >= keyBindings_.size()) return;

        for (size_t i = 0; i < keyBindings_.size(); ++i) {
            if (i != idx && keyBindings_[i].has_value() && *keyBindings_[i] == binding) {
                keyBindings_[i].reset();
                clearedConflicts.push_back(static_cast<ControlAction>(i));
            }
        }
        keyBindings_[idx] = binding;
        learningKeyAction_.reset();
    }

    for (auto conflict : clearedConflicts) {
        db_.setAppSetting(keyBindingSettingKey(conflict), "none");
    }
    db_.setAppSetting(keyBindingSettingKey(action), binding.serialize());
}

void ControlSurfaceService::clearKeyBinding(ControlAction action) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const size_t idx = static_cast<size_t>(action);
        if (idx >= keyBindings_.size()) return;
        keyBindings_[idx].reset();
        if (learningKeyAction_.has_value() && *learningKeyAction_ == action) {
            learningKeyAction_.reset();
        }
    }
    db_.setAppSetting(keyBindingSettingKey(action), "none");
}

void ControlSurfaceService::resetDefaultKeyBindings() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        learningKeyAction_.reset();
        for (const auto& meta : getAllControlActionMeta()) {
            auto def = KeyBinding::defaultForAction(meta.action);
            if (def.isValid() && !meta.isContinuousCc) {
                keyBindings_[static_cast<size_t>(meta.action)] = def;
            } else {
                keyBindings_[static_cast<size_t>(meta.action)].reset();
            }
        }
    }
    for (const auto& meta : getAllControlActionMeta()) {
        auto def = KeyBinding::defaultForAction(meta.action);
        db_.setAppSetting(keyBindingSettingKey(meta.action),
                          (def.isValid() && !meta.isContinuousCc) ? def.serialize() : "none");
    }
}

void ControlSurfaceService::startKeyLearn(ControlAction action) {
    if (getControlActionMeta(action).isContinuousCc) return;
    std::lock_guard<std::mutex> lock(mutex_);
    learningAction_.reset();
    learningKeyAction_ = action;
}

void ControlSurfaceService::cancelKeyLearn() {
    std::lock_guard<std::mutex> lock(mutex_);
    learningKeyAction_.reset();
}

std::optional<ControlAction> ControlSurfaceService::getLearningKeyAction() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return learningKeyAction_;
}

std::optional<ControlAction> ControlSurfaceService::matchKeyPress(const juce::KeyPress& key, bool allowSongNav) const {
    std::lock_guard<std::mutex> lock(mutex_);
    for (size_t i = 0; i < keyBindings_.size(); ++i) {
        const auto act = static_cast<ControlAction>(i);
        if (!allowSongNav && (act == ControlAction::PreviousSong || act == ControlAction::NextSong)) {
            continue;
        }
        if (keyBindings_[i].has_value() && keyBindings_[i]->matches(key)) {
            return act;
        }
    }
    return std::nullopt;
}

std::vector<MidiInputDeviceInfo> ControlSurfaceService::getAvailableMidiInputs() const {
    std::vector<MidiInputDeviceInfo> out;
    auto devices = juce::MidiInput::getAvailableDevices();
    out.reserve(static_cast<size_t>(devices.size()));
    for (const auto& dev : devices) {
        out.push_back({ dev.identifier.toStdString(), dev.name.toStdString() });
    }
    return out;
}

std::string ControlSurfaceService::getSelectedMidiInputIdentifier() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return selectedInputId_;
}

void ControlSurfaceService::selectMidiInput(const std::string& identifier) {
    db_.setAppSetting(kSettingMidiInputDevice, identifier);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        selectedInputId_ = identifier;
        openConfiguredInputsLocked();
        userPinnedProfile_ = false;
        autoSelectActiveProfileLocked();
    }
    if (onMidiDevicesChanged) {
        onMidiDevicesChanged();
    }
}

void ControlSurfaceService::refreshMidiInputs() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        openConfiguredInputsLocked();
        if (!userPinnedProfile_) {
            autoSelectActiveProfileLocked();
        }
    }
    if (onMidiDevicesChanged) {
        onMidiDevicesChanged();
    }
}

bool ControlSurfaceService::checkForMidiDeviceChanges() {
    if (!openMidiDevices_) return false;

    auto devices = juce::MidiInput::getAvailableDevices();
    std::vector<std::string> currentIds;
    currentIds.reserve(static_cast<size_t>(devices.size()));
    for (const auto& dev : devices) {
        currentIds.push_back(dev.identifier.toStdString() + "|" + dev.name.toStdString());
    }
    std::sort(currentIds.begin(), currentIds.end());

    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (currentIds != lastConnectedDeviceIds_) {
            changed = true;
            openConfiguredInputsLocked();
            // When hardware changes (device plugged/unplugged), auto-follow attached device
            userPinnedProfile_ = false;
            autoSelectActiveProfileLocked();
        }
    }

    if (changed && onMidiDevicesChanged) {
        onMidiDevicesChanged();
    }
    return changed;
}

int ControlSurfaceService::getActiveMidiInputCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return static_cast<int>(openInputs_.size());
}

void ControlSurfaceService::closeAllInputsLocked() {
    for (auto& inp : openInputs_) {
        if (inp) {
            inp->stop();
        }
    }
    openInputs_.clear();
    openInputDeviceNames_.clear();
}

void ControlSurfaceService::openConfiguredInputsLocked() {
    closeAllInputsLocked();

    if (!openMidiDevices_) {
        lastConnectedDeviceIds_.clear();
        return;
    }

    auto devices = juce::MidiInput::getAvailableDevices();
    lastConnectedDeviceIds_.clear();
    lastConnectedDeviceIds_.reserve(static_cast<size_t>(devices.size()));
    for (const auto& dev : devices) {
        lastConnectedDeviceIds_.push_back(dev.identifier.toStdString() + "|" + dev.name.toStdString());
    }
    std::sort(lastConnectedDeviceIds_.begin(), lastConnectedDeviceIds_.end());

    if (selectedInputId_.empty()) {
        return; // MIDI input explicitly disabled
    }

    for (const auto& dev : devices) {
        const std::string devId = dev.identifier.toStdString();
        const std::string devName = dev.name.toStdString();
        const bool match = (selectedInputId_ == kAllMidiInputsId) ||
                           (devId == selectedInputId_) ||
                           (devName == selectedInputId_);
        if (!match) continue;

        if (auto opened = juce::MidiInput::openDevice(dev.identifier, this)) {
            opened->start();
            openInputs_.push_back(std::move(opened));
            openInputDeviceNames_.push_back(devName);
            const std::string key = makeDeviceProfileKey(devName);
            if (!key.empty()) {
                deviceDisplayNames_[key] = devName;
            }
        }
    }
}

std::vector<MidiDeviceProfileInfo> ControlSurfaceService::getAvailableMidiProfiles() const {
    std::vector<MidiDeviceProfileInfo> out;
    std::set<std::string> seenKeys;

    auto connectedDevices = openMidiDevices_ ? juce::MidiInput::getAvailableDevices()
                                             : juce::Array<juce::MidiDeviceInfo>{};

    std::lock_guard<std::mutex> lock(mutex_);

    // 1. Currently connected MIDI devices first
    for (const auto& dev : connectedDevices) {
        const std::string devName = dev.name.toStdString();
        const std::string key = makeDeviceProfileKey(devName);
        if (key.empty() || seenKeys.count(key) > 0) continue;
        seenKeys.insert(key);

        int count = 0;
        if (auto it = deviceBindings_.find(key); it != deviceBindings_.end()) {
            count = countValidBindings(it->second);
        }
        out.push_back({ key, devName, true, count });
    }

    // 2. Saved offline device profiles (with at least 1 binding or currently selected)
    std::vector<std::string> offlineKeys;
    for (const auto& [key, table] : deviceBindings_) {
        if (seenKeys.count(key) > 0) continue;
        if (countValidBindings(table) > 0 || key == activeProfileKey_) {
            offlineKeys.push_back(key);
        }
    }
    if (!activeProfileKey_.empty() && seenKeys.count(activeProfileKey_) == 0 &&
        std::find(offlineKeys.begin(), offlineKeys.end(), activeProfileKey_) == offlineKeys.end()) {
        offlineKeys.push_back(activeProfileKey_);
    }
    std::sort(offlineKeys.begin(), offlineKeys.end());
    for (const auto& key : offlineKeys) {
        seenKeys.insert(key);
        std::string name = key;
        if (auto dit = deviceDisplayNames_.find(key); dit != deviceDisplayNames_.end() && !dit->second.empty()) {
            name = dit->second;
        }
        int count = 0;
        if (auto bit = deviceBindings_.find(key); bit != deviceBindings_.end()) {
            count = countValidBindings(bit->second);
        }
        out.push_back({ key, name, false, count });
    }

    // 3. Shared Default (Fallback) profile always available
    out.push_back({ "", "Default (All Devices)", false, countValidBindings(defaultBindings_) });
    return out;
}

std::string ControlSurfaceService::getActiveMidiProfileKey() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return activeProfileKey_;
}

std::string ControlSurfaceService::getActiveMidiProfileName() const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (activeProfileKey_.empty()) {
        return "Default (All Devices)";
    }
    if (auto it = deviceDisplayNames_.find(activeProfileKey_); it != deviceDisplayNames_.end() && !it->second.empty()) {
        return it->second;
    }
    return activeProfileKey_;
}

void ControlSurfaceService::selectMidiProfile(const std::string& profileKey, const std::string& displayName) {
    std::lock_guard<std::mutex> lock(mutex_);
    activeProfileKey_ = profileKey;
    userPinnedProfile_ = true;
    if (!profileKey.empty() && !displayName.empty()) {
        deviceDisplayNames_[profileKey] = displayName;
    }
}

std::optional<MidiBinding> ControlSurfaceService::getBinding(ControlAction action) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const size_t idx = static_cast<size_t>(action);
    const auto& table = getActiveTableLocked();
    if (idx >= table.size()) return std::nullopt;
    return table[idx];
}

std::optional<MidiBinding> ControlSurfaceService::getBindingForProfile(const std::string& profileKey,
                                                                       ControlAction action) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const size_t idx = static_cast<size_t>(action);
    if (idx >= static_cast<size_t>(ControlAction::Count)) return std::nullopt;
    if (profileKey.empty()) {
        return defaultBindings_[idx];
    }
    auto it = deviceBindings_.find(profileKey);
    if (it == deviceBindings_.end()) return std::nullopt;
    return it->second[idx];
}

void ControlSurfaceService::setBinding(ControlAction action, const MidiBinding& binding) {
    std::string profKey;
    std::string dispName;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        profKey = activeProfileKey_;
        if (!profKey.empty()) {
            if (auto it = deviceDisplayNames_.find(profKey); it != deviceDisplayNames_.end()) {
                dispName = it->second;
            }
        }
    }
    setBindingForProfile(profKey, dispName, action, binding);
}

void ControlSurfaceService::setBindingForProfile(const std::string& profileKey,
                                                 const std::string& displayName,
                                                 ControlAction action,
                                                 const MidiBinding& binding) {
    if (!binding.isValid()) {
        std::vector<ControlAction> unused;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            const size_t idx = static_cast<size_t>(action);
            if (idx < static_cast<size_t>(ControlAction::Count)) {
                auto& table = getOrCreateTableLocked(profileKey);
                table[idx].reset();
            }
        }
        db_.setAppSetting(deviceBindingSettingKey(profileKey, action), "");
        return;
    }

    std::vector<ControlAction> clearedConflicts;
    std::string finalDisplayName = displayName;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const size_t idx = static_cast<size_t>(action);
        if (idx >= static_cast<size_t>(ControlAction::Count)) return;

        auto& table = getOrCreateTableLocked(profileKey);
        for (size_t i = 0; i < table.size(); ++i) {
            if (i != idx && table[i].has_value() && *table[i] == binding) {
                table[i].reset();
                clearedConflicts.push_back(static_cast<ControlAction>(i));
            }
        }
        table[idx] = binding;

        if (!profileKey.empty()) {
            if (!finalDisplayName.empty()) {
                deviceDisplayNames_[profileKey] = finalDisplayName;
            } else if (auto it = deviceDisplayNames_.find(profileKey); it != deviceDisplayNames_.end()) {
                finalDisplayName = it->second;
            } else {
                finalDisplayName = profileKey;
                deviceDisplayNames_[profileKey] = finalDisplayName;
            }
        }
    }

    if (!profileKey.empty() && !finalDisplayName.empty()) {
        db_.setAppSetting(std::string(kSettingDeviceProfilePrefix) + profileKey, finalDisplayName);
    }
    for (auto conflict : clearedConflicts) {
        db_.setAppSetting(deviceBindingSettingKey(profileKey, conflict), "");
    }
    db_.setAppSetting(deviceBindingSettingKey(profileKey, action), binding.serialize());
}

void ControlSurfaceService::clearBinding(ControlAction action) {
    std::string profKey;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        profKey = activeProfileKey_;
        const size_t idx = static_cast<size_t>(action);
        if (idx >= static_cast<size_t>(ControlAction::Count)) return;
        if (profKey.empty()) {
            defaultBindings_[idx].reset();
        } else if (auto it = deviceBindings_.find(profKey); it != deviceBindings_.end()) {
            it->second[idx].reset();
        }
    }
    db_.setAppSetting(deviceBindingSettingKey(profKey, action), "");
}

void ControlSurfaceService::clearAllBindings() {
    std::string profKey;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        profKey = activeProfileKey_;
        if (profKey.empty()) {
            for (auto& b : defaultBindings_) b.reset();
        } else if (auto it = deviceBindings_.find(profKey); it != deviceBindings_.end()) {
            for (auto& b : it->second) b.reset();
        }
        learningAction_.reset();
    }
    for (const auto& meta : getAllControlActionMeta()) {
        db_.setAppSetting(deviceBindingSettingKey(profKey, meta.action), "");
    }
}

void ControlSurfaceService::startMidiLearn(ControlAction action) {
    std::lock_guard<std::mutex> lock(mutex_);
    learningKeyAction_.reset();
    learningAction_ = action;
}

void ControlSurfaceService::cancelMidiLearn() {
    std::lock_guard<std::mutex> lock(mutex_);
    learningAction_.reset();
}

std::optional<ControlAction> ControlSurfaceService::getLearningAction() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return learningAction_;
}

void ControlSurfaceService::processIncomingMidiMessage(const juce::MidiMessage& message,
                                                       const std::string& sourceDeviceName) {
    handleMidiMessageInternal(message, sourceDeviceName);
}

void ControlSurfaceService::handleIncomingMidiMessage(juce::MidiInput* source, const juce::MidiMessage& message) {
    const std::string sourceName = source ? source->getName().toStdString() : "";
    handleMidiMessageInternal(message, sourceName);
}

void ControlSurfaceService::handleMidiMessageInternal(const juce::MidiMessage& message,
                                                      const std::string& sourceDeviceName) {
    auto triggerOpt = MidiBinding::fromIncomingMessage(message, false);
    auto ccOpt = MidiBinding::fromIncomingMessage(message, true);
    if (!triggerOpt.has_value() && !ccOpt.has_value()) {
        return;
    }

    const std::string sourceKey = makeDeviceProfileKey(sourceDeviceName);

    std::optional<ControlAction> learnedAction;
    MidiBinding learnedBinding;
    std::string learnedProfileKey;
    std::string learnedDisplayName;
    std::string activityDesc;
    std::vector<ControlAction> triggeredActions;
    std::vector<std::pair<ControlAction, float>> continuousUpdates;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (learningAction_.has_value()) {
            const ControlAction act = *learningAction_;
            const bool wantsContinuous = getControlActionMeta(act).isContinuousCc;
            auto chosen = wantsContinuous ? ccOpt : triggerOpt;
            if (!chosen.has_value()) {
                return;
            }
            learnedAction = act;
            learnedBinding = *chosen;

            // If a physical device sent the message and the user didn't explicitly pin Default,
            // store the learned control directly on that device's per-device profile!
            if (!sourceKey.empty() && (!userPinnedProfile_ || !activeProfileKey_.empty())) {
                learnedProfileKey = sourceKey;
                learnedDisplayName = sourceDeviceName;
                activeProfileKey_ = sourceKey;
                deviceDisplayNames_[sourceKey] = sourceDeviceName;
            } else {
                learnedProfileKey = activeProfileKey_;
                if (!learnedProfileKey.empty()) {
                    if (auto it = deviceDisplayNames_.find(learnedProfileKey); it != deviceDisplayNames_.end()) {
                        learnedDisplayName = it->second;
                    }
                }
            }

            activityDesc = learnedBinding.toDisplayString();
            if (!learnedDisplayName.empty()) {
                activityDesc += " (" + learnedDisplayName + ")";
            }
            learningAction_.reset();
        } else {
            // Select the binding table for the exact physical device that sent this message;
            // fall back to Default (All Devices) if that device has no custom bindings yet.
            const BindingTable* matchTable = nullptr;
            if (!sourceKey.empty()) {
                if (auto it = deviceBindings_.find(sourceKey);
                    it != deviceBindings_.end() && countValidBindings(it->second) > 0) {
                    matchTable = &it->second;
                } else {
                    matchTable = &defaultBindings_;
                }
            } else {
                matchTable = &getActiveTableLocked();
            }

            const int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                      std::chrono::steady_clock::now().time_since_epoch())
                                      .count();
            const float ccNorm = message.isController()
                                     ? std::clamp(static_cast<float>(message.getControllerValue()) / 127.0f, 0.0f, 1.0f)
                                     : 0.0f;

            for (size_t i = 0; i < matchTable->size(); ++i) {
                if (!(*matchTable)[i].has_value()) continue;
                const auto act = static_cast<ControlAction>(i);
                const bool isContinuous = getControlActionMeta(act).isContinuousCc;
                if (isContinuous) {
                    if ((*matchTable)[i]->matches(message, true)) {
                        continuousUpdates.emplace_back(act, ccNorm);
                    }
                } else {
                    if ((*matchTable)[i]->matches(message, false)) {
                        if (nowMs - lastTriggerMs_[i] >= kMidiDebounceMs) {
                            lastTriggerMs_[i] = nowMs;
                            triggeredActions.push_back(act);
                        }
                    }
                }
            }

            if (triggerOpt.has_value()) {
                activityDesc = triggerOpt->toDisplayString();
            } else if (!continuousUpdates.empty() && ccOpt.has_value()) {
                activityDesc = ccOpt->toDisplayString() + " (" + std::to_string(message.getControllerValue()) + ")";
            }
            if (!activityDesc.empty() && !sourceDeviceName.empty()) {
                activityDesc += " [" + sourceDeviceName + "]";
            }
        }
    }

    auto alive = alive_;
    if (learnedAction.has_value()) {
        const ControlAction act = *learnedAction;
        juce::MessageManager::callAsync([this, alive, act, learnedBinding, learnedProfileKey, learnedDisplayName, activityDesc]() {
            if (!alive->load(std::memory_order_acquire)) return;
            setBindingForProfile(learnedProfileKey, learnedDisplayName, act, learnedBinding);
            if (onMidiActivity) onMidiActivity("Learned: " + activityDesc);
            if (onMidiLearned) onMidiLearned(act, learnedBinding);
        });
        return;
    }

    if (triggeredActions.empty() && continuousUpdates.empty() && activityDesc.empty()) {
        return;
    }

    juce::MessageManager::callAsync([this, alive,
                                     triggeredActions = std::move(triggeredActions),
                                     continuousUpdates = std::move(continuousUpdates),
                                     activityDesc]() {
        if (!alive->load(std::memory_order_acquire)) return;
        if (onMidiActivity && !activityDesc.empty()) onMidiActivity("Last MIDI: " + activityDesc);
        if (onContinuousControlChanged) {
            for (const auto& [act, norm] : continuousUpdates) {
                onContinuousControlChanged(act, norm);
            }
        }
        if (onActionTriggered) {
            for (ControlAction act : triggeredActions) {
                onActionTriggered(act);
            }
        }
    });
}

std::string ControlSurfaceService::formatShortcutHint(ControlAction action) const {
    const size_t idx = static_cast<size_t>(action);
    if (idx >= static_cast<size_t>(ControlAction::Count)) return "";

    std::lock_guard<std::mutex> lock(mutex_);
    std::string parts;
    if (keyboardShortcutsEnabled_.load(std::memory_order_relaxed)) {
        if (keyBindings_[idx].has_value() && keyBindings_[idx]->isValid()) {
            parts = keyBindings_[idx]->toDisplayString();
        }
    }
    const auto& table = getActiveTableLocked();
    if (!selectedInputId_.empty() && table[idx].has_value() && table[idx]->isValid()) {
        const std::string midiStr = "MIDI " + table[idx]->toDisplayString();
        if (!parts.empty()) parts += " / " + midiStr;
        else parts = midiStr;
    }
    return parts.empty() ? "" : ("[" + parts + "]");
}

std::array<std::string, static_cast<size_t>(ControlAction::Count)> ControlSurfaceService::getAllShortcutHints() const {
    std::array<std::string, static_cast<size_t>(ControlAction::Count)> hints;
    for (size_t i = 0; i < hints.size(); ++i) {
        hints[i] = formatShortcutHint(static_cast<ControlAction>(i));
    }
    return hints;
}

} // namespace tracks
