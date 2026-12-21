#include "AudioEngine.h"
#include <algorithm>
#include <vector>
#if JUCE_MAC
#include <CoreAudio/AudioHardware.h>
#endif

namespace tracks {

#if JUCE_MAC
namespace {

OSStatus mdinaboxCoreAudioPropertyListener(AudioObjectID /*inObjectID*/,
                                           UInt32 /*inNumberAddresses*/,
                                           const AudioObjectPropertyAddress* /*inAddresses*/,
                                           void* inClientData) {
    if (auto* engine = static_cast<AudioEngine*>(inClientData)) {
        engine->triggerAudioDeviceReconcileFromHardware();
    }
    return noErr;
}

int getCoreAudioOutputChannelCount(AudioDeviceID deviceId) {
    AudioObjectPropertyAddress streamCfgAddr {
        kAudioDevicePropertyStreamConfiguration,
        kAudioDevicePropertyScopeOutput,
        static_cast<AudioObjectPropertyElement>(0)
    };
    UInt32 dataSize = 0;
    if (AudioObjectGetPropertyDataSize(deviceId, &streamCfgAddr, 0, nullptr, &dataSize) != noErr || dataSize == 0) {
        return 0;
    }
    std::vector<uint8_t> raw(dataSize, 0);
    if (AudioObjectGetPropertyData(deviceId, &streamCfgAddr, 0, nullptr, &dataSize, raw.data()) != noErr) {
        return 0;
    }
    const auto* abl = reinterpret_cast<const AudioBufferList*>(raw.data());
    int totalChannels = 0;
    for (UInt32 i = 0; i < abl->mNumberBuffers; ++i) {
        totalChannels += static_cast<int>(abl->mBuffers[i].mNumberChannels);
    }
    return totalChannels;
}

AudioDeviceID findCoreAudioOutputDeviceIdByName(const std::string& targetName) {
    if (targetName.empty()) return kAudioObjectUnknown;

    AudioObjectPropertyAddress devicesAddr {
        kAudioHardwarePropertyDevices,
        kAudioObjectPropertyScopeGlobal,
        static_cast<AudioObjectPropertyElement>(0)
    };
    UInt32 dataSize = 0;
    if (AudioObjectGetPropertyDataSize(kAudioObjectSystemObject, &devicesAddr, 0, nullptr, &dataSize) != noErr ||
        dataSize < sizeof(AudioDeviceID)) {
        return kAudioObjectUnknown;
    }

    const size_t count = dataSize / sizeof(AudioDeviceID);
    std::vector<AudioDeviceID> deviceIds(count, kAudioObjectUnknown);
    if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &devicesAddr, 0, nullptr, &dataSize, deviceIds.data()) != noErr) {
        return kAudioObjectUnknown;
    }

    // Match JUCE's CoreAudioIODeviceType enumeration & duplicate disambiguation exactly
    juce::StringArray outputNames;
    std::vector<AudioDeviceID> outputIds;
    outputIds.reserve(count);

    AudioObjectPropertyAddress nameAddr {
        kAudioDevicePropertyDeviceNameCFString,
        kAudioObjectPropertyScopeWildcard,
        static_cast<AudioObjectPropertyElement>(0)
    };

    for (AudioDeviceID devId : deviceIds) {
        if (devId == kAudioObjectUnknown) continue;
        if (getCoreAudioOutputChannelCount(devId) <= 0) continue;

        CFStringRef cfName = nullptr;
        UInt32 nameSize = sizeof(cfName);
        if (AudioObjectGetPropertyData(devId, &nameAddr, 0, nullptr, &nameSize, &cfName) == noErr && cfName != nullptr) {
            const juce::String jName = juce::String::fromCFString(cfName);
            CFRelease(cfName);
            outputNames.add(jName);
            outputIds.push_back(devId);
        }
    }

    outputNames.appendNumbersToDuplicates(false, true);

    const juce::String wanted = juce::String::fromUTF8(targetName.c_str());
    for (int i = 0; i < outputNames.size(); ++i) {
        if (outputNames[i] == wanted) {
            return outputIds[static_cast<size_t>(i)];
        }
    }
    return kAudioObjectUnknown;
}

bool resolveCoreAudioHogModeAddress(AudioDeviceID deviceId, AudioObjectPropertyAddress& outAddr) {
    if (deviceId == kAudioObjectUnknown) return false;
    const AudioObjectPropertyScope scopes[2] = {
        kAudioDevicePropertyScopeOutput,
        kAudioObjectPropertyScopeGlobal
    };
    for (AudioObjectPropertyScope scope : scopes) {
        AudioObjectPropertyAddress candidate {
            kAudioDevicePropertyHogMode,
            scope,
            static_cast<AudioObjectPropertyElement>(0)
        };
        if (!AudioObjectHasProperty(deviceId, &candidate)) continue;
        Boolean settable = false;
        if (AudioObjectIsPropertySettable(deviceId, &candidate, &settable) == noErr && settable) {
            outAddr = candidate;
            return true;
        }
    }
    return false;
}

AudioEngine::ExclusiveOutputStatus acquireCoreAudioHogMode(AudioDeviceID deviceId, AudioObjectPropertyScope& outScope) {
    AudioObjectPropertyAddress addr{};
    if (!resolveCoreAudioHogModeAddress(deviceId, addr)) {
        return AudioEngine::ExclusiveOutputStatus::Unsupported;
    }

    const pid_t selfPid = getpid();
    pid_t currentOwner = -1;
    UInt32 pidSize = sizeof(pid_t);
    if (AudioObjectGetPropertyData(deviceId, &addr, 0, nullptr, &pidSize, &currentOwner) == noErr) {
        if (currentOwner == selfPid) {
            outScope = addr.mScope;
            return AudioEngine::ExclusiveOutputStatus::Active;
        }
        if (currentOwner != -1 && currentOwner != selfPid) {
            return AudioEngine::ExclusiveOutputStatus::BusyByOtherApp;
        }
    }

    pid_t desiredOwner = selfPid;
    OSStatus setStatus = AudioObjectSetPropertyData(deviceId, &addr, 0, nullptr, sizeof(pid_t), &desiredOwner);
    if (setStatus != noErr) {
        return AudioEngine::ExclusiveOutputStatus::Unsupported;
    }

    pid_t verifiedOwner = -1;
    pidSize = sizeof(pid_t);
    if (AudioObjectGetPropertyData(deviceId, &addr, 0, nullptr, &pidSize, &verifiedOwner) == noErr &&
        verifiedOwner == selfPid) {
        outScope = addr.mScope;
        return AudioEngine::ExclusiveOutputStatus::Active;
    }
    return AudioEngine::ExclusiveOutputStatus::Unsupported;
}

void releaseCoreAudioHogMode(AudioDeviceID deviceId, AudioObjectPropertyScope scope) {
    if (deviceId == kAudioObjectUnknown) return;
    AudioObjectPropertyAddress addr {
        kAudioDevicePropertyHogMode,
        scope,
        static_cast<AudioObjectPropertyElement>(0)
    };
    if (!AudioObjectHasProperty(deviceId, &addr)) return;

    const pid_t selfPid = getpid();
    pid_t currentOwner = -1;
    UInt32 pidSize = sizeof(pid_t);
    if (AudioObjectGetPropertyData(deviceId, &addr, 0, nullptr, &pidSize, &currentOwner) == noErr &&
        currentOwner == selfPid) {
        pid_t released = -1;
        AudioObjectSetPropertyData(deviceId, &addr, 0, nullptr, sizeof(pid_t), &released);
    }
}

} // namespace
#endif

std::string AudioEngine::resolveOutputDeviceSelection(bool followSystemDefault,
                                                      const std::string& preferredDeviceName,
                                                      const std::vector<std::string>& availableOutputDevices,
                                                      const std::string& systemDefaultDeviceName) {
    if (availableOutputDevices.empty()) {
        return {};
    }

    auto isAvailable = [&](const std::string& name) {
        return !name.empty() &&
               std::find(availableOutputDevices.begin(), availableOutputDevices.end(), name) != availableOutputDevices.end();
    };

    const std::string systemFallback = isAvailable(systemDefaultDeviceName)
                                           ? systemDefaultDeviceName
                                           : availableOutputDevices.front();

    if (followSystemDefault || preferredDeviceName.empty() || preferredDeviceName == kSystemDefaultDeviceId) {
        return systemFallback;
    }

    if (isAvailable(preferredDeviceName)) {
        return preferredDeviceName;
    }

    // Preferred device was disconnected — fall back cleanly to macOS system default output
    return systemFallback;
}

void AudioEngine::installCoreAudioDeviceListeners() {
#if JUCE_MAC
    if (!openAudioDevice_ || coreAudioListenersInstalled_) return;
    AudioObjectPropertyAddress devicesAddr {
        kAudioHardwarePropertyDevices,
        kAudioObjectPropertyScopeGlobal,
        static_cast<AudioObjectPropertyElement>(0)
    };
    AudioObjectPropertyAddress defaultOutAddr {
        kAudioHardwarePropertyDefaultOutputDevice,
        kAudioObjectPropertyScopeGlobal,
        static_cast<AudioObjectPropertyElement>(0)
    };
    AudioObjectAddPropertyListener(kAudioObjectSystemObject, &devicesAddr, mdinaboxCoreAudioPropertyListener, this);
    AudioObjectAddPropertyListener(kAudioObjectSystemObject, &defaultOutAddr, mdinaboxCoreAudioPropertyListener, this);
    coreAudioListenersInstalled_ = true;
#endif
}

void AudioEngine::removeCoreAudioDeviceListeners() {
#if JUCE_MAC
    if (!coreAudioListenersInstalled_) return;
    AudioObjectPropertyAddress devicesAddr {
        kAudioHardwarePropertyDevices,
        kAudioObjectPropertyScopeGlobal,
        static_cast<AudioObjectPropertyElement>(0)
    };
    AudioObjectPropertyAddress defaultOutAddr {
        kAudioHardwarePropertyDefaultOutputDevice,
        kAudioObjectPropertyScopeGlobal,
        static_cast<AudioObjectPropertyElement>(0)
    };
    AudioObjectRemovePropertyListener(kAudioObjectSystemObject, &devicesAddr, mdinaboxCoreAudioPropertyListener, this);
    AudioObjectRemovePropertyListener(kAudioObjectSystemObject, &defaultOutAddr, mdinaboxCoreAudioPropertyListener, this);
    coreAudioListenersInstalled_ = false;
#endif
}

void AudioEngine::triggerAudioDeviceReconcileFromHardware() {
    if (!openAudioDevice_) return;
    pendingDeviceReconcile_.store(true, std::memory_order_release);
    triggerAsyncUpdate();
}

void AudioEngine::changeListenerCallback(juce::ChangeBroadcaster* source) {
    if (source != &deviceManager_ || !openAudioDevice_ || reconcilingAudioDevice_) {
        return;
    }
    pendingDeviceReconcile_.store(true, std::memory_order_release);
    triggerAsyncUpdate();
}

void AudioEngine::scheduleDelayedDeviceReconcile() {
    if (!openAudioDevice_) return;
    if (delayedReconcileScheduled_.exchange(true, std::memory_order_acq_rel)) {
        return;
    }
    auto alive = aliveFlag_;
    juce::Timer::callAfterDelay(350, [this, alive]() {
        if (!alive || !alive->load(std::memory_order_acquire)) return;
        delayedReconcileScheduled_.store(false, std::memory_order_release);
        reconcileAudioOutputDevice(false);
    });
}

std::string AudioEngine::getSystemDefaultOutputDeviceName() {
    auto* currentDeviceType = deviceManager_.getCurrentDeviceTypeObject();
    if (!currentDeviceType) return {};
    currentDeviceType->scanForDevices();
    auto deviceNames = currentDeviceType->getDeviceNames(false);
    const int defIdx = currentDeviceType->getDefaultDeviceIndex(false);
    if (defIdx >= 0 && defIdx < deviceNames.size()) {
        return deviceNames[defIdx].toStdString();
    }
    return deviceNames.isEmpty() ? std::string{} : deviceNames[0].toStdString();
}

std::string AudioEngine::getCurrentOutputDeviceName() const {
    auto* curDev = deviceManager_.getCurrentAudioDevice();
    if (curDev != nullptr && curDev->isOpen()) {
        return curDev->getName().toStdString();
    }
    return {};
}

bool AudioEngine::isFollowingSystemDefaultOutput() const {
    std::lock_guard<std::mutex> lock(deviceStateMutex_);
    return followSystemDefaultOutput_;
}

std::string AudioEngine::getPreferredOutputDeviceName() const {
    std::lock_guard<std::mutex> lock(deviceStateMutex_);
    return preferredOutputDeviceName_;
}

void AudioEngine::setFollowSystemDefaultOutput(bool follow) {
    {
        std::lock_guard<std::mutex> lock(deviceStateMutex_);
        followSystemDefaultOutput_ = follow;
        if (follow) {
            preferredOutputDeviceName_.clear();
        }
    }
    if (openAudioDevice_) {
        reconcileAudioOutputDevice(true);
    }
}

void AudioEngine::releaseExclusiveOutputLock() {
    uint32_t prevId = 0;
    uint32_t prevScope = 0;
    {
        std::lock_guard<std::mutex> lock(deviceStateMutex_);
        prevId = hoggedAudioDeviceId_;
        prevScope = hoggedAudioScope_;
        hoggedAudioDeviceId_ = 0;
        hoggedAudioScope_ = 0;
        hoggedAudioDeviceName_.clear();
    }
#if JUCE_MAC
    if (openAudioDevice_ && prevId != 0 && prevId != kAudioObjectUnknown) {
        releaseCoreAudioHogMode(static_cast<AudioDeviceID>(prevId),
                                static_cast<AudioObjectPropertyScope>(prevScope));
    }
#else
    (void)prevId;
    (void)prevScope;
#endif
}

AudioEngine::ExclusiveOutputStatus AudioEngine::applyExclusiveOutputToCurrentDevice(bool notifyIfChanged) {
    bool wantExclusive = false;
    ExclusiveOutputStatus prevStatus = ExclusiveOutputStatus::Off;
    std::string prevHoggedName;
    uint32_t prevHoggedId = 0;
    {
        std::lock_guard<std::mutex> lock(deviceStateMutex_);
        wantExclusive = exclusiveOutputEnabled_;
        prevStatus = exclusiveOutputStatus_;
        prevHoggedName = hoggedAudioDeviceName_;
        prevHoggedId = hoggedAudioDeviceId_;
    }

    if (!wantExclusive) {
        releaseExclusiveOutputLock();
        {
            std::lock_guard<std::mutex> lock(deviceStateMutex_);
            exclusiveOutputStatus_ = ExclusiveOutputStatus::Off;
        }
        if (notifyIfChanged && prevStatus != ExclusiveOutputStatus::Off && onAudioDeviceChanged) {
            onAudioDeviceChanged();
        }
        return ExclusiveOutputStatus::Off;
    }

    if (!openAudioDevice_) {
        // Headless test mode: simulate Active without touching macOS hardware
        {
            std::lock_guard<std::mutex> lock(deviceStateMutex_);
            exclusiveOutputStatus_ = ExclusiveOutputStatus::Active;
        }
        if (notifyIfChanged && prevStatus != ExclusiveOutputStatus::Active && onAudioDeviceChanged) {
            onAudioDeviceChanged();
        }
        return ExclusiveOutputStatus::Active;
    }

    const std::string activeName = getCurrentOutputDeviceName();
    if (activeName.empty()) {
        releaseExclusiveOutputLock();
        {
            std::lock_guard<std::mutex> lock(deviceStateMutex_);
            exclusiveOutputStatus_ = ExclusiveOutputStatus::NoDevice;
        }
        if (notifyIfChanged && prevStatus != ExclusiveOutputStatus::NoDevice && onAudioDeviceChanged) {
            onAudioDeviceChanged();
        }
        return ExclusiveOutputStatus::NoDevice;
    }

    ExclusiveOutputStatus nextStatus = ExclusiveOutputStatus::Unsupported;
#if JUCE_MAC
    const AudioDeviceID devId = findCoreAudioOutputDeviceIdByName(activeName);
    if (prevHoggedId != 0 && (prevHoggedId != static_cast<uint32_t>(devId) || prevHoggedName != activeName)) {
        releaseExclusiveOutputLock();
    }

    if (devId == kAudioObjectUnknown) {
        nextStatus = ExclusiveOutputStatus::Unsupported;
    } else {
        AudioObjectPropertyScope acquiredScope = kAudioDevicePropertyScopeOutput;
        nextStatus = acquireCoreAudioHogMode(devId, acquiredScope);
        if (nextStatus == ExclusiveOutputStatus::Active) {
            {
                std::lock_guard<std::mutex> lock(deviceStateMutex_);
                hoggedAudioDeviceId_ = static_cast<uint32_t>(devId);
                hoggedAudioScope_ = static_cast<uint32_t>(acquiredScope);
                hoggedAudioDeviceName_ = activeName;
            }
            if (auto* curDev = deviceManager_.getCurrentAudioDevice();
                curDev != nullptr && (!curDev->isOpen() || !curDev->isPlaying())) {
                scheduleDelayedDeviceReconcile();
            }
        }
    }
#else
    (void)prevHoggedName;
    (void)prevHoggedId;
    nextStatus = ExclusiveOutputStatus::Unsupported;
#endif

    {
        std::lock_guard<std::mutex> lock(deviceStateMutex_);
        exclusiveOutputStatus_ = nextStatus;
    }
    if (notifyIfChanged && nextStatus != prevStatus && onAudioDeviceChanged) {
        onAudioDeviceChanged();
    }
    return nextStatus;
}

bool AudioEngine::setExclusiveOutputEnabled(bool enabled) {
    bool wasEnabled = false;
    {
        std::lock_guard<std::mutex> lock(deviceStateMutex_);
        wasEnabled = exclusiveOutputEnabled_;
        exclusiveOutputEnabled_ = enabled;
    }
    const ExclusiveOutputStatus status = applyExclusiveOutputToCurrentDevice(false);
    if ((wasEnabled != enabled || status != ExclusiveOutputStatus::Off) && onAudioDeviceChanged) {
        onAudioDeviceChanged();
    }
    return !enabled || (status == ExclusiveOutputStatus::Active);
}

bool AudioEngine::isExclusiveOutputEnabled() const {
    std::lock_guard<std::mutex> lock(deviceStateMutex_);
    return exclusiveOutputEnabled_;
}

bool AudioEngine::isExclusiveOutputActive() const {
    std::lock_guard<std::mutex> lock(deviceStateMutex_);
    return exclusiveOutputEnabled_ && exclusiveOutputStatus_ == ExclusiveOutputStatus::Active;
}

AudioEngine::ExclusiveOutputStatus AudioEngine::getExclusiveOutputStatus() const {
    std::lock_guard<std::mutex> lock(deviceStateMutex_);
    return exclusiveOutputStatus_;
}

std::string AudioEngine::getExclusiveOutputStatusText() const {
    std::lock_guard<std::mutex> lock(deviceStateMutex_);
    if (!exclusiveOutputEnabled_) {
        return "Off - macOS alerts and other apps can share this output.";
    }
    switch (exclusiveOutputStatus_) {
        case ExclusiveOutputStatus::Active:
            return "Active (CoreAudio Hog Mode) - System alerts and other apps are blocked on this output.";
        case ExclusiveOutputStatus::NoDevice:
            return "Armed - will lock output exclusively once an audio device connects.";
        case ExclusiveOutputStatus::BusyByOtherApp:
            return "Another app currently holds exclusive control of this output device.";
        case ExclusiveOutputStatus::Unsupported:
            return "Not supported by this output device - macOS may still play alerts here.";
        case ExclusiveOutputStatus::Off:
        default:
            return "Off - macOS alerts and other apps can share this output.";
    }
}

bool AudioEngine::checkForAudioDeviceChanges(bool forceNotify) {
    if (!openAudioDevice_) return false;
    return reconcileAudioOutputDevice(forceNotify);
}

bool AudioEngine::openOutputDeviceByName(const std::string& deviceName, int preferredChannels) {
    if (!openAudioDevice_ || deviceName.empty()) return false;

    auto* currentDeviceType = deviceManager_.getCurrentDeviceTypeObject();
    if (!currentDeviceType) return false;
    currentDeviceType->scanForDevices();

    auto deviceNames = currentDeviceType->getDeviceNames(false);
    bool exists = false;
    for (int i = 0; i < deviceNames.size(); ++i) {
        if (deviceNames[i].toStdString() == deviceName) {
            exists = true;
            break;
        }
    }
    if (!exists) return false;

    if (auto* curDev = deviceManager_.getCurrentAudioDevice();
        curDev != nullptr && curDev->isOpen() && curDev->isPlaying() &&
        curDev->getName().toStdString() == deviceName) {
        int activeCh = curDev->getActiveOutputChannels().countNumberOfSetBits();
        if (activeCh <= 0) {
            activeCh = curDev->getOutputChannelNames().size();
        }
        currentOutputChannels_.store(std::max(1, activeCh), std::memory_order_relaxed);
        applyExclusiveOutputToCurrentDevice(false);
        return true;
    }

    // Release exclusive Hog Mode on any previous device before switching outputs
    releaseExclusiveOutputLock();

    auto tryOpen = [&](bool useDefaultChannels) -> bool {
        juce::AudioDeviceManager::AudioDeviceSetup setup;
        deviceManager_.getAudioDeviceSetup(setup);
        setup.inputDeviceName.clear();
        setup.useDefaultInputChannels = false;
        setup.inputChannels.clear();
        setup.outputDeviceName = deviceName;
        // Let CoreAudio select the new device's native sample rate and buffer size
        setup.sampleRate = 0;
        setup.bufferSize = 0;
        setup.useDefaultOutputChannels = useDefaultChannels;
        setup.outputChannels.clear();
        if (!useDefaultChannels) {
            for (int ch = 0; ch < preferredChannels; ++ch) {
                setup.outputChannels.setBit(ch);
            }
        }
        auto error = deviceManager_.setAudioDeviceSetup(setup, true);
        auto* dev = deviceManager_.getCurrentAudioDevice();
        if (error.isEmpty() && dev != nullptr && dev->isOpen()) {
            int activeCh = dev->getActiveOutputChannels().countNumberOfSetBits();
            if (activeCh <= 0) {
                activeCh = dev->getOutputChannelNames().size();
            }
            currentOutputChannels_.store(std::max(1, activeCh), std::memory_order_relaxed);
            applyExclusiveOutputToCurrentDevice(false);
            return true;
        }
        return false;
    };

    if (tryOpen(false)) return true;
    return tryOpen(true);
}

bool AudioEngine::reconcileAudioOutputDevice(bool forceNotify) {
    if (!openAudioDevice_ || reconcilingAudioDevice_) {
        return false;
    }

    reconcilingAudioDevice_ = true;
    struct ReconcileGuard {
        bool& flag;
        ~ReconcileGuard() { flag = false; }
    } guard{ reconcilingAudioDevice_ };

    auto* currentDeviceType = deviceManager_.getCurrentDeviceTypeObject();
    if (!currentDeviceType) {
        return false;
    }

    currentDeviceType->scanForDevices();
    auto juceNames = currentDeviceType->getDeviceNames(false);
    std::vector<std::string> availableNames;
    availableNames.reserve(static_cast<size_t>(juceNames.size()));
    for (int i = 0; i < juceNames.size(); ++i) {
        availableNames.push_back(juceNames[i].toStdString());
    }

    const int defIdx = currentDeviceType->getDefaultDeviceIndex(false);
    const std::string sysDefaultName =
        (defIdx >= 0 && defIdx < static_cast<int>(availableNames.size()))
            ? availableNames[static_cast<size_t>(defIdx)]
            : (availableNames.empty() ? std::string{} : availableNames.front());

    bool followSystem = true;
    std::string preferredName;
    {
        std::lock_guard<std::mutex> lock(deviceStateMutex_);
        followSystem = followSystemDefaultOutput_;
        preferredName = preferredOutputDeviceName_;
    }

    auto* curDev = deviceManager_.getCurrentAudioDevice();
    const std::string curActiveName = (curDev != nullptr && curDev->isOpen()) ? curDev->getName().toStdString() : "";
    const bool curStillPresent = !curActiveName.empty() &&
                                 std::find(availableNames.begin(), availableNames.end(), curActiveName) != availableNames.end();
    const bool curHealthy = (curDev != nullptr && curDev->isOpen() && curDev->isPlaying() && curStillPresent);

    const std::string desiredName =
        resolveOutputDeviceSelection(followSystem, preferredName, availableNames, sysDefaultName);

    if (!desiredName.empty() && (!curHealthy || curActiveName != desiredName)) {
        bool opened = openOutputDeviceByName(desiredName, 32);
        if (!opened && !sysDefaultName.empty() && sysDefaultName != desiredName) {
            opened = openOutputDeviceByName(sysDefaultName, 32);
        }
        if (!opened) {
            for (const auto& candidate : availableNames) {
                if (candidate == desiredName || candidate == sysDefaultName) continue;
                if (openOutputDeviceByName(candidate, 32)) {
                    opened = true;
                    break;
                }
            }
        }
        if (!opened) {
            scheduleDelayedDeviceReconcile();
        }
    } else if (desiredName.empty() && curDev != nullptr) {
        releaseExclusiveOutputLock();
        deviceManager_.closeAudioDevice();
    }

    const ExclusiveOutputStatus prevExclusiveStatus = getExclusiveOutputStatus();
    const ExclusiveOutputStatus newExclusiveStatus = applyExclusiveOutputToCurrentDevice(false);

    auto* finalDev = deviceManager_.getCurrentAudioDevice();
    const std::string newActiveName =
        (finalDev != nullptr && finalDev->isOpen()) ? finalDev->getName().toStdString() : "";
    int newActiveCh = currentOutputChannels_.load(std::memory_order_relaxed);
    if (finalDev != nullptr && finalDev->isOpen()) {
        int activeCh = finalDev->getActiveOutputChannels().countNumberOfSetBits();
        if (activeCh <= 0) {
            activeCh = finalDev->getOutputChannelNames().size();
        }
        newActiveCh = std::max(1, activeCh);
        currentOutputChannels_.store(newActiveCh, std::memory_order_relaxed);
    }

    bool changed = forceNotify || (newExclusiveStatus != prevExclusiveStatus);
    {
        std::lock_guard<std::mutex> lock(deviceStateMutex_);
        if (availableNames != lastKnownOutputDevices_ ||
            sysDefaultName != lastKnownSystemDefaultDevice_ ||
            newActiveName != lastActiveOutputDeviceName_ ||
            newActiveCh != lastActiveOutputChannels_) {
            lastKnownOutputDevices_ = availableNames;
            lastKnownSystemDefaultDevice_ = sysDefaultName;
            lastActiveOutputDeviceName_ = newActiveName;
            lastActiveOutputChannels_ = newActiveCh;
            changed = true;
        }
    }

    if (changed && onAudioDeviceChanged) {
        onAudioDeviceChanged();
    }
    return changed;
}

std::vector<AudioDeviceInfo> AudioEngine::getAvailableOutputDevices() {
    std::vector<AudioDeviceInfo> result;
    auto* currentDeviceType = deviceManager_.getCurrentDeviceTypeObject();
    if (!currentDeviceType) return result;

    currentDeviceType->scanForDevices();
    auto deviceNames = currentDeviceType->getDeviceNames(false); // output devices

    int currentIndex = 0;
    auto* curDev = deviceManager_.getCurrentAudioDevice();
    std::string activeName = (curDev != nullptr && curDev->isOpen()) ? curDev->getName().toStdString() : "";

    for (int i = 0; i < deviceNames.size(); ++i) {
        AudioDeviceInfo info;
        info.index = currentIndex++;
        info.name = deviceNames[i].toStdString();
        info.isDefault = (info.name == activeName);

        // Query max channels if possible
        info.maxOutputChannels = 8;
        info.maxInputChannels = 0;
        result.push_back(info);
    }
    return result;
}

bool AudioEngine::selectOutputDevice(const std::string& deviceName, int preferredChannels) {
    if (deviceName.empty() || deviceName == kSystemDefaultDeviceId) {
        setFollowSystemDefaultOutput(true);
        return isAudioDeviceOpen();
    }

    {
        std::lock_guard<std::mutex> lock(deviceStateMutex_);
        followSystemDefaultOutput_ = false;
        preferredOutputDeviceName_ = deviceName;
    }

    if (!openAudioDevice_) {
        return true;
    }

    reconcilingAudioDevice_ = true;
    bool opened = openOutputDeviceByName(deviceName, preferredChannels);
    reconcilingAudioDevice_ = false;

    if (!opened) {
        // Preferred device couldn't be opened — auto-failover to macOS system default instead of staying stuck
        reconcileAudioOutputDevice(true);
        return false;
    }

    reconcileAudioOutputDevice(true);
    return true;
}


void AudioEngine::setOutputChannelsForTest(int numChannels) {
    const int clamped = std::max(1, numChannels);
    currentOutputChannels_.store(clamped, std::memory_order_relaxed);
    activePeakChannels_.store(std::min(clamped, kMaxMeterChannels), std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lock(deviceStateMutex_);
        lastActiveOutputChannels_ = clamped;
    }
    if (onAudioDeviceChanged) {
        onAudioDeviceChanged();
    }
}


} // namespace tracks
