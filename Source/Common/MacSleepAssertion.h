#pragma once

#include <cstdint>
#include <string>

namespace tracks {

// RAII macOS display & idle-sleep prevention guard for live playback.
// Call setActive(true) from the main/GUI thread when live playback is running,
// and setActive(false) when paused or stopped. Safe no-op in headless/non-Apple builds.
class MacSleepAssertion {
public:
    explicit MacSleepAssertion(bool osAssertionEnabled = true);
    ~MacSleepAssertion();

    MacSleepAssertion(const MacSleepAssertion&) = delete;
    MacSleepAssertion& operator=(const MacSleepAssertion&) = delete;

    void setOsAssertionEnabled(bool enabled);
    void setActive(bool active, const std::string& reason = "MDinabox Live Playback");
    bool isActive() const { return active_; }

private:
    bool osAssertionEnabled_ = true;
    bool active_ = false;
    uint32_t assertionId_ = 0;
};

} // namespace tracks
