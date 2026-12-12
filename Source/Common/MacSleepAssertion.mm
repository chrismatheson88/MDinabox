#include "MacSleepAssertion.h"

#if defined(__APPLE__)
#import <CoreFoundation/CoreFoundation.h>
#import <IOKit/pwr_mgt/IOPMLib.h>
#endif

namespace tracks {

MacSleepAssertion::MacSleepAssertion(bool osAssertionEnabled)
    : osAssertionEnabled_(osAssertionEnabled) {}

MacSleepAssertion::~MacSleepAssertion() {
    setActive(false);
}

void MacSleepAssertion::setOsAssertionEnabled(bool enabled) {
    if (osAssertionEnabled_ == enabled) return;
    if (!enabled && active_) {
        setActive(false);
    }
    osAssertionEnabled_ = enabled;
}

void MacSleepAssertion::setActive(bool active, const std::string& reason) {
    if (active_ == active) return;

    if (active) {
        if (osAssertionEnabled_) {
#if defined(__APPLE__)
            CFStringRef cfReason = CFStringCreateWithCString(
                kCFAllocatorDefault,
                reason.empty() ? "MDinabox Live Playback" : reason.c_str(),
                kCFStringEncodingUTF8);
            IOPMAssertionID id = kIOPMNullAssertionID;
            IOReturn rc = IOPMAssertionCreateWithName(
                kIOPMAssertionTypePreventUserIdleDisplaySleep,
                kIOPMAssertionLevelOn,
                cfReason ? cfReason : CFSTR("MDinabox Live Playback"),
                &id);
            if (cfReason != nullptr) {
                CFRelease(cfReason);
            }
            if (rc == kIOReturnSuccess) {
                assertionId_ = static_cast<uint32_t>(id);
            } else {
                assertionId_ = 0;
            }
#else
            (void)reason;
#endif
        }
        active_ = true;
    } else {
        if (assertionId_ != 0) {
#if defined(__APPLE__)
            IOPMAssertionRelease(static_cast<IOPMAssertionID>(assertionId_));
#endif
            assertionId_ = 0;
        }
        active_ = false;
    }
}

} // namespace tracks
