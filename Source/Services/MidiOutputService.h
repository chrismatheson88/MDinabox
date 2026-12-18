#pragma once

#include <juce_audio_devices/juce_audio_devices.h>
#include "../Database/DatabaseService.h"
#include "../Models/Song.h"
#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace tracks {

struct MidiOutputDeviceInfo {
    std::string identifier;
    std::string name;
};

class MidiOutputService {
public:
    static constexpr const char* kAllMidiOutputsId = "__ALL__";
    static constexpr const char* kDeviceSettingKey = "midi_out.device";
    static constexpr const char* kClockEnabledSettingKey = "midi_out.clock_enabled";
    static constexpr const char* kCuesEnabledSettingKey = "midi_out.cues_enabled";

    explicit MidiOutputService(DatabaseService& db, bool openMidiDevices = true);
    ~MidiOutputService();

    MidiOutputService(const MidiOutputService&) = delete;
    MidiOutputService& operator=(const MidiOutputService&) = delete;

    // Device management & hot-plug detection
    std::vector<MidiOutputDeviceInfo> getAvailableMidiOutputs() const;
    std::string getSelectedMidiOutputIdentifier() const;
    void selectMidiOutput(const std::string& identifier); // "" (disabled), kAllMidiOutputsId, or device identifier
    void refreshMidiOutputs();
    bool checkForMidiOutputDeviceChanges();
    int getActiveMidiOutputCount() const;

    // Feature toggles (persisted in app_settings)
    bool isMidiClockEnabled() const { return midiClockEnabled_.load(std::memory_order_relaxed); }
    void setMidiClockEnabled(bool enabled);

    bool isSectionCuesEnabled() const { return sectionCuesEnabled_.load(std::memory_order_relaxed); }
    void setSectionCuesEnabled(bool enabled);

    bool hasAnyOutputTarget() const { return hasOpenTarget_.load(std::memory_order_relaxed); }

    // Wait-free real-time safe enqueuing from the audio thread
    void enqueueMidiClockFromAudioThread(double sendAtMs = 0.0);
    void enqueueMidiStartFromAudioThread(double sendAtMs = 0.0);
    void enqueueMidiStopFromAudioThread(double sendAtMs = 0.0);
    void enqueueSectionCueFromAudioThread(const SectionMidiCue& cue, double sendAtMs = 0.0);

    // Non-RT convenience helpers (UI Test button, stop/pause cleanup)
    void sendMidiStartNow();
    void sendMidiStopNow();
    void sendSectionCueNow(const SectionMidiCue& cue);

    void reloadFromDatabase();

    // Testing hook (fires for every transmitted MIDI message, even when openMidiDevices == false)
    std::function<void(const juce::MidiMessage&, double)> onMidiMessageSentForTesting;
    void flushForTesting(bool includePendingNoteOffs = true);

    std::function<void()> onMidiOutputsChanged;

private:
    struct QueuedPacket {
        uint8_t bytes[3] = { 0, 0, 0 };
        uint8_t length = 0;
        bool autoNoteOff = false;
        double sendAtMs = 0.0;
    };

    static constexpr uint32_t kRingCapacity = 1024; // Power of 2
    static constexpr uint32_t kRingMask = kRingCapacity - 1;

    bool pushPacketWaitFree(const QueuedPacket& pkt);
    bool popPacket(QueuedPacket& out);
    void senderLoop();
    void drainPending(bool forceAllNow);
    void dispatchRawMessage(const uint8_t* bytes, uint8_t length, double timestampMs);

    void openConfiguredOutputsLocked();
    void closeAllOutputsLocked();

    DatabaseService& db_;
    bool openMidiDevices_ = true;

    mutable std::mutex deviceMutex_;
    std::string selectedOutputId_;
    std::vector<std::unique_ptr<juce::MidiOutput>> openOutputs_;
    std::vector<std::string> lastConnectedDeviceIds_;

    std::atomic<bool> midiClockEnabled_{false};
    std::atomic<bool> sectionCuesEnabled_{true};
    std::atomic<bool> hasOpenTarget_{false};
    std::atomic<bool> shuttingDown_{false};

    std::array<QueuedPacket, kRingCapacity> ring_{};
    std::atomic<uint32_t> ringWrite_{0};
    std::atomic<uint32_t> ringRead_{0};

    std::mutex deferredMutex_;
    std::vector<QueuedPacket> deferredPackets_;

    std::thread senderThread_;
};

} // namespace tracks
