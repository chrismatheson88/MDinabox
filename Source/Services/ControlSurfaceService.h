#pragma once

#include <juce_audio_devices/juce_audio_devices.h>
#include "../Database/DatabaseService.h"
#include "../Models/MidiBinding.h"
#include <array>
#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace tracks {

struct MidiInputDeviceInfo {
    std::string identifier;
    std::string name;
};

struct MidiDeviceProfileInfo {
    std::string profileKey;   // "" for shared Default profile, or sanitized device name (e.g. "morningstar_mc6")
    std::string displayName;  // "Default (All Devices)" or physical device name
    bool isConnected = false;
    int bindingCount = 0;
};

class ControlSurfaceService : private juce::MidiInputCallback {
public:
    static constexpr const char* kAllMidiInputsId = "__ALL__";

    explicit ControlSurfaceService(DatabaseService& db, bool openMidiDevices = true);
    ~ControlSurfaceService() override;

    // Converts a physical MIDI device name into a stable storage key (empty for blank/default)
    static std::string makeDeviceProfileKey(const std::string& deviceName);

    // Callbacks (always delivered on the JUCE Message Thread)
    std::function<void(ControlAction)> onActionTriggered;
    std::function<void(ControlAction, float)> onContinuousControlChanged;
    std::function<void(ControlAction, MidiBinding)> onMidiLearned;
    std::function<void(const std::string&)> onMidiActivity;
    std::function<void()> onMidiDevicesChanged;

    // Keyboard shortcuts setting & bindings (shared across MIDI devices)
    bool isKeyboardShortcutsEnabled() const { return keyboardShortcutsEnabled_.load(std::memory_order_relaxed); }
    void setKeyboardShortcutsEnabled(bool enabled);

    std::optional<KeyBinding> getKeyBinding(ControlAction action) const;
    void setKeyBinding(ControlAction action, const KeyBinding& binding);
    void clearKeyBinding(ControlAction action);
    void resetDefaultKeyBindings();
    void startKeyLearn(ControlAction action);
    void cancelKeyLearn();
    std::optional<ControlAction> getLearningKeyAction() const;
    std::optional<ControlAction> matchKeyPress(const juce::KeyPress& key, bool allowSongNav) const;

    // MIDI device management & automatic hot-plug detection
    std::vector<MidiInputDeviceInfo> getAvailableMidiInputs() const;
    std::string getSelectedMidiInputIdentifier() const;
    void selectMidiInput(const std::string& identifier); // kAllMidiInputsId, empty (off), or device identifier
    void refreshMidiInputs();
    bool checkForMidiDeviceChanges();
    int getActiveMidiInputCount() const;

    // Per-device MIDI profile management
    std::vector<MidiDeviceProfileInfo> getAvailableMidiProfiles() const;
    std::string getActiveMidiProfileKey() const;
    std::string getActiveMidiProfileName() const;
    void selectMidiProfile(const std::string& profileKey, const std::string& displayName = "");

    // MIDI bindings & MIDI Learn (operates on the currently active MIDI profile)
    std::optional<MidiBinding> getBinding(ControlAction action) const;
    std::optional<MidiBinding> getBindingForProfile(const std::string& profileKey, ControlAction action) const;
    void setBinding(ControlAction action, const MidiBinding& binding);
    void setBindingForProfile(const std::string& profileKey,
                              const std::string& displayName,
                              ControlAction action,
                              const MidiBinding& binding);
    void clearBinding(ControlAction action);
    void clearAllBindings();

    void startMidiLearn(ControlAction action);
    void cancelMidiLearn();
    std::optional<ControlAction> getLearningAction() const;

    void reloadFromDatabase();
    void processIncomingMidiMessage(const juce::MidiMessage& message, const std::string& sourceDeviceName = "");

    // Formats active keyboard/MIDI bindings for an action as a concise tooltip hint, e.g. "[Space]" or "[Space / MIDI CC 64]"
    std::string formatShortcutHint(ControlAction action) const;
    std::array<std::string, static_cast<size_t>(ControlAction::Count)> getAllShortcutHints() const;

private:
    using BindingTable = std::array<std::optional<MidiBinding>, static_cast<size_t>(ControlAction::Count)>;

    DatabaseService& db_;
    bool openMidiDevices_ = true;
    mutable std::mutex mutex_;
    std::shared_ptr<std::atomic<bool>> alive_ = std::make_shared<std::atomic<bool>>(true);

    std::atomic<bool> keyboardShortcutsEnabled_{true};
    std::string selectedInputId_ = kAllMidiInputsId;
    std::vector<std::unique_ptr<juce::MidiInput>> openInputs_;
    std::vector<std::string> openInputDeviceNames_;
    std::vector<std::string> lastConnectedDeviceIds_;

    BindingTable defaultBindings_;
    std::unordered_map<std::string, BindingTable> deviceBindings_;
    std::unordered_map<std::string, std::string> deviceDisplayNames_;
    std::string activeProfileKey_; // "" = Default (All Devices)
    bool userPinnedProfile_ = false;

    std::array<std::optional<KeyBinding>, static_cast<size_t>(ControlAction::Count)> keyBindings_;
    std::array<int64_t, static_cast<size_t>(ControlAction::Count)> lastTriggerMs_{};
    std::optional<ControlAction> learningAction_;
    std::optional<ControlAction> learningKeyAction_;

    void openConfiguredInputsLocked();
    void closeAllInputsLocked();
    void autoSelectActiveProfileLocked();
    const BindingTable& getActiveTableLocked() const;
    BindingTable& getOrCreateTableLocked(const std::string& profileKey);
    static int countValidBindings(const BindingTable& table);
    void handleMidiMessageInternal(const juce::MidiMessage& message, const std::string& sourceDeviceName);
    void handleIncomingMidiMessage(juce::MidiInput* source, const juce::MidiMessage& message) override;
};

} // namespace tracks
