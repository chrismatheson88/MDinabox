#pragma once

#include "../Audio/SectionJumpUtils.h"
#include "../Models/StageViewPreset.h"
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace juce {
class StreamingSocket;
}

namespace tracks {

struct StageSetlistItemSnapshot {
    std::string title;
    std::string artist;
    int tempo = 120;
    std::string key = "C";
    std::string timeSignature = "4/4";
    std::string notes;           // Set-specific MD note (auto-hidden on Stage Display when empty)
    std::string rawChordProText; // Attached ChordPro text for one-screen Chord Sheets stage view
    std::string chordFlow;       // Effective arrangement section order (Just Click chordFlow or Guided sections)
    int printColumns = -1;       // -1 = auto (1 col if fits on 1 screen, else 2 cols), 1 = 1 col, 2 = 2 cols
    int printCapoFret = 0;       // Optional saved Capo fret (0 = off)
};

struct StageSongSnapshot {
    std::string title;
    std::string artist;
    std::string key = "C";
    std::string timeSignature = "4/4";
    int tempo = 120;
    std::string notes; // Set-specific MD note for the active song
    std::string setlistName;
    int activeSetlistIndex = -1;
    std::vector<StageSetlistItemSnapshot> setlist;
    std::vector<SectionSpan> sectionSpans;
    bool hasStructuredTimeline = false;
    bool clickLoopMode = false;
    double totalTimelineBars = 0.0;
    std::string rawChordProText;
    std::string chordFlow; // App-controlled flow for click-loop stage expansion (repeats expanded in full)
    std::vector<float> waveformPeaks;
    double waveformStartFraction = 0.0;
    double waveformDurationFraction = 1.0;
    int clickScrollSeconds = 240; // Default auto-scroll duration for click-only songs
};

struct StagePlaybackTick {
    bool playing = false;
    bool paused = false;
    double totalBarsElapsed = 0.0;
    int currentBar = 0;
    int currentBeat = 0;
    int beatsPerBar = 4;
    bool compoundMeter = false;
    int tempo = 120;
    std::string key = "C";
    std::string timeSignature = "4/4";
    int selectedStartSection = -1;
    int queuedSection = -1;
    bool inSectionStartCountIn = false;
    bool isCountIn = false;
    bool isFadingOut = false;
    bool goToClickPending = false;
    bool clickLoopEnabled = true;
    bool clickRestartQueued = false;
    bool preSongLoopActive = false;
    bool clickMuted = false;
    bool guideMuted = false;
    float masterVol = 0.8333f;
    float clickVol = 0.8333f;
    float guideVol = 0.8333f;
    bool canPrevSong = false;
    bool canNextSong = false;
    NowNextBannerInfo banner;
};

struct StageRemoteCommand {
    std::string action;
    int index = -1;
    int delta = 0;
    float value = 0.0f;
};

class StageDisplayServer {
public:
    static constexpr const char* kEnabledSettingKey = "stage_display.enabled";
    static constexpr const char* kPortSettingKey = "stage_display.port";
    static constexpr const char* kPresetsSettingKey = "stage_display.presets";
    static constexpr const char* kClickScrollSecondsSettingKey = "stage_display.click_scroll_seconds";
    static constexpr const char* kRemoteEnabledSettingKey = "stage_display.remote_enabled";
    static constexpr const char* kRemotePinSettingKey = "stage_display.remote_pin";
    static constexpr int kDefaultPort = 8090;
    static constexpr int kDefaultClickScrollSeconds = 240;

    static int parseScrollDurationSeconds(const std::string& text, int fallback = kDefaultClickScrollSeconds);
    static std::string formatScrollDurationMmSs(int seconds);
    static std::string sanitizeRemotePin(const std::string& raw);

    StageDisplayServer();
    ~StageDisplayServer();

    void setHtmlDocument(std::string html);
    void setHelpHtmlDocument(std::string html);

    bool start(int port, std::string* errorOut = nullptr);
    void stop();
    bool isRunning() const { return running_.load(std::memory_order_acquire); }
    int getPort() const { return activePort_.load(std::memory_order_relaxed); }
    int getConnectedClientCount() const { return connectedClients_.load(std::memory_order_relaxed); }

    std::string getLanIpAddress() const;
    std::string getBaseUrl() const;
    std::string getViewsLandingUrl() const;
    std::string getHelpUrl() const;
    std::string getPresetUrl(const std::string& slug) const;

    static std::string detectLocalLanIpAddress();
    static std::vector<StageViewPreset> parsePresetsFromJson(const std::string& jsonText);

    void setPresets(const std::vector<StageViewPreset>& presets);
    std::vector<StageViewPreset> getPresets() const;

    void setRemoteControlConfig(bool enabled, const std::string& pin);
    bool isRemoteControlEnabled() const;
    bool isRemotePinRequired() const;
    std::string getRemotePin() const;
    std::function<void(const StageRemoteCommand&)> onRemoteCommand;

    // Validates and executes a remote control JSON payload (used by POST /api/control & /api/remote/verify).
    // Returns {httpStatusCode, jsonResponseBody}.
    std::pair<int, std::string> processRemoteControlJson(const std::string& path, const std::string& jsonBody);

    void publishSongSnapshot(const StageSongSnapshot& snapshot);
    void publishPlaybackTick(const StagePlaybackTick& tick);

    std::string buildFullStateJson() const;

private:
    struct SseClient {
        std::unique_ptr<juce::StreamingSocket> socket;
        uint64_t lastSongVersion = 0;
        uint64_t lastTickVersion = 0;
    };

    void acceptLoop();
    void broadcastLoop();
    void handleConnection(std::unique_ptr<juce::StreamingSocket> client);
    std::string buildSongJsonLocked() const;
    static std::string buildTickJson(const StagePlaybackTick& tick);
    static bool writeAll(juce::StreamingSocket& sock, const std::string& data);

    std::string htmlDocument_;
    std::string helpHtmlDocument_;
    std::unique_ptr<juce::StreamingSocket> listener_;
    std::atomic<bool> running_{false};
    std::atomic<bool> stopRequested_{false};
    std::atomic<int> activePort_{kDefaultPort};
    std::atomic<int> connectedClients_{0};

    std::thread acceptThread_;
    std::thread broadcastThread_;

    mutable std::mutex stateMutex_;
    std::condition_variable broadcastCv_;
    std::vector<StageViewPreset> presets_;
    bool remoteEnabled_ = false;
    std::string remotePin_;
    StageSongSnapshot currentSong_;
    std::string cachedSongJson_;
    std::string cachedTickJson_;
    uint64_t songVersion_ = 1;
    uint64_t tickVersion_ = 1;

    std::mutex clientsMutex_;
    std::vector<SseClient> sseClients_;
};

} // namespace tracks
