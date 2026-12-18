#include "MidiOutputService.h"
#include <algorithm>
#include <chrono>

namespace tracks {

MidiOutputService::MidiOutputService(DatabaseService& db, bool openMidiDevices)
    : db_(db), openMidiDevices_(openMidiDevices) {
    reloadFromDatabase();
    if (openMidiDevices_) {
        senderThread_ = std::thread([this]() { senderLoop(); });
    }
}

MidiOutputService::~MidiOutputService() {
    shuttingDown_.store(true, std::memory_order_release);
    if (senderThread_.joinable()) {
        senderThread_.join();
    }
    std::lock_guard<std::mutex> lock(deviceMutex_);
    closeAllOutputsLocked();
}

void MidiOutputService::reloadFromDatabase() {
    const std::string savedDev = db_.getAppSetting(kDeviceSettingKey, "");
    const std::string clockVal = db_.getAppSetting(kClockEnabledSettingKey, "0");
    const std::string cuesVal = db_.getAppSetting(kCuesEnabledSettingKey, "1");

    midiClockEnabled_.store(clockVal == "1" || clockVal == "true", std::memory_order_relaxed);
    sectionCuesEnabled_.store(cuesVal != "0" && cuesVal != "false", std::memory_order_relaxed);

    {
        std::lock_guard<std::mutex> lock(deviceMutex_);
        selectedOutputId_ = savedDev;
        if (openMidiDevices_) {
            openConfiguredOutputsLocked();
        } else {
            hasOpenTarget_.store(!selectedOutputId_.empty(), std::memory_order_relaxed);
        }
    }
}

std::vector<MidiOutputDeviceInfo> MidiOutputService::getAvailableMidiOutputs() const {
    std::vector<MidiOutputDeviceInfo> out;
    if (!openMidiDevices_) return out;

    auto devices = juce::MidiOutput::getAvailableDevices();
    out.reserve(static_cast<size_t>(devices.size()));
    for (const auto& d : devices) {
        out.push_back({ d.identifier.toStdString(), d.name.toStdString() });
    }
    return out;
}

std::string MidiOutputService::getSelectedMidiOutputIdentifier() const {
    std::lock_guard<std::mutex> lock(deviceMutex_);
    return selectedOutputId_;
}

void MidiOutputService::selectMidiOutput(const std::string& identifier) {
    db_.setAppSetting(kDeviceSettingKey, identifier);
    {
        std::lock_guard<std::mutex> lock(deviceMutex_);
        selectedOutputId_ = identifier;
        if (openMidiDevices_) {
            openConfiguredOutputsLocked();
        } else {
            hasOpenTarget_.store(!selectedOutputId_.empty(), std::memory_order_relaxed);
        }
    }
}

void MidiOutputService::refreshMidiOutputs() {
    if (!openMidiDevices_) return;
    std::lock_guard<std::mutex> lock(deviceMutex_);
    openConfiguredOutputsLocked();
}

bool MidiOutputService::checkForMidiOutputDeviceChanges() {
    if (!openMidiDevices_) return false;

    auto devices = juce::MidiOutput::getAvailableDevices();
    std::vector<std::string> currentIds;
    currentIds.reserve(static_cast<size_t>(devices.size()));
    for (const auto& d : devices) {
        currentIds.push_back(d.identifier.toStdString());
    }
    std::sort(currentIds.begin(), currentIds.end());

    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(deviceMutex_);
        if (currentIds != lastConnectedDeviceIds_) {
            lastConnectedDeviceIds_ = currentIds;
            openConfiguredOutputsLocked();
            changed = true;
        }
    }

    if (changed && onMidiOutputsChanged) {
        onMidiOutputsChanged();
    }
    return changed;
}

int MidiOutputService::getActiveMidiOutputCount() const {
    std::lock_guard<std::mutex> lock(deviceMutex_);
    return static_cast<int>(openOutputs_.size());
}

void MidiOutputService::setMidiClockEnabled(bool enabled) {
    const bool wasEnabled = midiClockEnabled_.exchange(enabled, std::memory_order_relaxed);
    db_.setAppSetting(kClockEnabledSettingKey, enabled ? "1" : "0");
    if (wasEnabled && !enabled) {
        sendMidiStopNow();
    }
}

void MidiOutputService::setSectionCuesEnabled(bool enabled) {
    sectionCuesEnabled_.store(enabled, std::memory_order_relaxed);
    db_.setAppSetting(kCuesEnabledSettingKey, enabled ? "1" : "0");
}

void MidiOutputService::openConfiguredOutputsLocked() {
    closeAllOutputsLocked();

    auto devices = juce::MidiOutput::getAvailableDevices();
    lastConnectedDeviceIds_.clear();
    lastConnectedDeviceIds_.reserve(static_cast<size_t>(devices.size()));
    for (const auto& d : devices) {
        lastConnectedDeviceIds_.push_back(d.identifier.toStdString());
    }
    std::sort(lastConnectedDeviceIds_.begin(), lastConnectedDeviceIds_.end());

    if (selectedOutputId_.empty()) {
        hasOpenTarget_.store(false, std::memory_order_relaxed);
        return;
    }

    for (const auto& d : devices) {
        const std::string id = d.identifier.toStdString();
        const std::string name = d.name.toStdString();
        if (selectedOutputId_ == kAllMidiOutputsId || id == selectedOutputId_ || name == selectedOutputId_) {
            if (auto out = juce::MidiOutput::openDevice(d.identifier)) {
                openOutputs_.push_back(std::move(out));
            }
        }
    }
    hasOpenTarget_.store(!openOutputs_.empty(), std::memory_order_relaxed);
}

void MidiOutputService::closeAllOutputsLocked() {
    openOutputs_.clear();
    hasOpenTarget_.store(false, std::memory_order_relaxed);
}

bool MidiOutputService::pushPacketWaitFree(const QueuedPacket& pkt) {
    const uint32_t w = ringWrite_.load(std::memory_order_relaxed);
    const uint32_t nextW = (w + 1) & kRingMask;
    if (nextW == ringRead_.load(std::memory_order_acquire)) {
        return false; // Ring full — drop gracefully instead of blocking RT thread
    }
    ring_[w] = pkt;
    ringWrite_.store(nextW, std::memory_order_release);
    return true;
}

bool MidiOutputService::popPacket(QueuedPacket& out) {
    const uint32_t r = ringRead_.load(std::memory_order_relaxed);
    if (r == ringWrite_.load(std::memory_order_acquire)) {
        return false;
    }
    out = ring_[r];
    ringRead_.store((r + 1) & kRingMask, std::memory_order_release);
    return true;
}

void MidiOutputService::enqueueMidiClockFromAudioThread(double sendAtMs) {
    if (!midiClockEnabled_.load(std::memory_order_relaxed)) return;
    if (openMidiDevices_ && !hasOpenTarget_.load(std::memory_order_relaxed)) return;
    QueuedPacket pkt;
    pkt.bytes[0] = 0xF8;
    pkt.length = 1;
    pkt.sendAtMs = sendAtMs;
    pushPacketWaitFree(pkt);
}

void MidiOutputService::enqueueMidiStartFromAudioThread(double sendAtMs) {
    if (!midiClockEnabled_.load(std::memory_order_relaxed)) return;
    if (openMidiDevices_ && !hasOpenTarget_.load(std::memory_order_relaxed)) return;
    QueuedPacket pkt;
    pkt.bytes[0] = 0xFA;
    pkt.length = 1;
    pkt.sendAtMs = sendAtMs;
    pushPacketWaitFree(pkt);
}

void MidiOutputService::enqueueMidiStopFromAudioThread(double sendAtMs) {
    if (!midiClockEnabled_.load(std::memory_order_relaxed)) return;
    if (openMidiDevices_ && !hasOpenTarget_.load(std::memory_order_relaxed)) return;
    QueuedPacket pkt;
    pkt.bytes[0] = 0xFC;
    pkt.length = 1;
    pkt.sendAtMs = sendAtMs;
    pushPacketWaitFree(pkt);
}

void MidiOutputService::enqueueSectionCueFromAudioThread(const SectionMidiCue& cue, double sendAtMs) {
    if (!sectionCuesEnabled_.load(std::memory_order_relaxed) || !cue.isValid()) return;
    if (openMidiDevices_ && !hasOpenTarget_.load(std::memory_order_relaxed)) return;

    const uint8_t ch = static_cast<uint8_t>(std::clamp(cue.channel, 1, 16) - 1);
    const uint8_t d1 = static_cast<uint8_t>(std::clamp(cue.data1, 0, 127));
    const uint8_t d2 = static_cast<uint8_t>(std::clamp(cue.data2, 0, 127));

    QueuedPacket pkt;
    pkt.sendAtMs = sendAtMs;
    if (cue.type == MidiCueType::ProgramChange) {
        pkt.bytes[0] = static_cast<uint8_t>(0xC0 | ch);
        pkt.bytes[1] = d1;
        pkt.length = 2;
    } else if (cue.type == MidiCueType::ControlChange) {
        pkt.bytes[0] = static_cast<uint8_t>(0xB0 | ch);
        pkt.bytes[1] = d1;
        pkt.bytes[2] = d2;
        pkt.length = 3;
    } else if (cue.type == MidiCueType::NoteOn) {
        pkt.bytes[0] = static_cast<uint8_t>(0x90 | ch);
        pkt.bytes[1] = d1;
        pkt.bytes[2] = std::max<uint8_t>(1, d2);
        pkt.length = 3;
        pkt.autoNoteOff = true;
    } else {
        return;
    }
    pushPacketWaitFree(pkt);
}

void MidiOutputService::sendMidiStartNow() {
    if (!midiClockEnabled_.load(std::memory_order_relaxed)) return;
    const uint8_t b[1] = { 0xFA };
    dispatchRawMessage(b, 1, juce::Time::getMillisecondCounterHiRes());
}

void MidiOutputService::sendMidiStopNow() {
    if (!midiClockEnabled_.load(std::memory_order_relaxed)) return;
    const uint8_t b[1] = { 0xFC };
    dispatchRawMessage(b, 1, juce::Time::getMillisecondCounterHiRes());
}

void MidiOutputService::sendSectionCueNow(const SectionMidiCue& cue) {
    if (!cue.isValid()) return;
    const double nowMs = juce::Time::getMillisecondCounterHiRes();
    const uint8_t ch = static_cast<uint8_t>(std::clamp(cue.channel, 1, 16) - 1);
    const uint8_t d1 = static_cast<uint8_t>(std::clamp(cue.data1, 0, 127));
    const uint8_t d2 = static_cast<uint8_t>(std::clamp(cue.data2, 0, 127));

    if (cue.type == MidiCueType::ProgramChange) {
        const uint8_t b[2] = { static_cast<uint8_t>(0xC0 | ch), d1 };
        dispatchRawMessage(b, 2, nowMs);
    } else if (cue.type == MidiCueType::ControlChange) {
        const uint8_t b[3] = { static_cast<uint8_t>(0xB0 | ch), d1, d2 };
        dispatchRawMessage(b, 3, nowMs);
    } else if (cue.type == MidiCueType::NoteOn) {
        const uint8_t bOn[3] = { static_cast<uint8_t>(0x90 | ch), d1, std::max<uint8_t>(1, d2) };
        dispatchRawMessage(bOn, 3, nowMs);

        QueuedPacket offPkt;
        offPkt.bytes[0] = static_cast<uint8_t>(0x80 | ch);
        offPkt.bytes[1] = d1;
        offPkt.bytes[2] = 0;
        offPkt.length = 3;
        offPkt.sendAtMs = nowMs + 100.0;
        if (openMidiDevices_) {
            std::lock_guard<std::mutex> lock(deferredMutex_);
            deferredPackets_.push_back(offPkt);
        } else {
            dispatchRawMessage(offPkt.bytes, 3, offPkt.sendAtMs);
        }
    }
}

void MidiOutputService::dispatchRawMessage(const uint8_t* bytes, uint8_t length, double timestampMs) {
    if (!bytes || length == 0 || length > 3) return;
    juce::MidiMessage msg(bytes, static_cast<int>(length));
    if (openMidiDevices_) {
        std::lock_guard<std::mutex> lock(deviceMutex_);
        for (auto& out : openOutputs_) {
            if (out) {
                out->sendMessageNow(msg);
            }
        }
    }
    if (onMidiMessageSentForTesting) {
        onMidiMessageSentForTesting(msg, timestampMs);
    }
}

void MidiOutputService::drainPending(bool forceAllNow) {
    QueuedPacket pkt;
    std::vector<QueuedPacket> fresh;
    while (popPacket(pkt)) {
        fresh.push_back(pkt);
    }

    const double nowMs = juce::Time::getMillisecondCounterHiRes();
    std::vector<QueuedPacket> toSendNow;
    std::vector<QueuedPacket> keepDeferred;

    {
        std::lock_guard<std::mutex> lock(deferredMutex_);
        for (auto& p : fresh) {
            deferredPackets_.push_back(p);
        }
        std::stable_sort(deferredPackets_.begin(), deferredPackets_.end(),
                         [](const QueuedPacket& a, const QueuedPacket& b) {
                             return a.sendAtMs < b.sendAtMs;
                         });

        for (const auto& p : deferredPackets_) {
            if (forceAllNow || p.sendAtMs <= 0.0 || p.sendAtMs <= nowMs + 0.35) {
                toSendNow.push_back(p);
                if (p.autoNoteOff && p.length == 3) {
                    QueuedPacket offPkt;
                    offPkt.bytes[0] = static_cast<uint8_t>(0x80 | (p.bytes[0] & 0x0F));
                    offPkt.bytes[1] = p.bytes[1];
                    offPkt.bytes[2] = 0;
                    offPkt.length = 3;
                    offPkt.sendAtMs = ((p.sendAtMs > 0.0) ? p.sendAtMs : nowMs) + 100.0;
                    if (forceAllNow) {
                        toSendNow.push_back(offPkt);
                    } else {
                        keepDeferred.push_back(offPkt);
                    }
                }
            } else {
                keepDeferred.push_back(p);
            }
        }
        deferredPackets_ = std::move(keepDeferred);
    }

    for (const auto& p : toSendNow) {
        dispatchRawMessage(p.bytes, p.length, p.sendAtMs > 0.0 ? p.sendAtMs : nowMs);
    }
}

void MidiOutputService::flushForTesting(bool includePendingNoteOffs) {
    drainPending(includePendingNoteOffs);
}

void MidiOutputService::senderLoop() {
    while (!shuttingDown_.load(std::memory_order_acquire)) {
        drainPending(false);
        bool hasDeferred = false;
        {
            std::lock_guard<std::mutex> lock(deferredMutex_);
            hasDeferred = !deferredPackets_.empty();
        }
        std::this_thread::sleep_for(std::chrono::microseconds(hasDeferred ? 400 : 1500));
    }
}

} // namespace tracks
