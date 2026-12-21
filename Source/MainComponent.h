#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include "Common/AppTheme.h"
#include "Database/DatabaseService.h"
#include "Audio/AudioEngine.h"
#include "Services/ControlSurfaceService.h"
#include "Services/MidiOutputService.h"
#include "Services/StageDisplayServer.h"
#include "UI/Widgets/OnboardingTourOverlay.h"
#include "UI/Widgets/TransportComponent.h"
#include "UI/Views/LibraryView.h"
#include "UI/Views/OpenSetView.h"
#include "UI/Views/SettingsView.h"
#include <memory>

namespace tracks {

class MainComponent : public juce::Component,
                      private juce::KeyListener,
                      private juce::Timer {
public:
    enum class ActiveView {
        Library,
        OpenSet,
        Settings
    };

    explicit MainComponent(const std::string& dbPathOverride = "", bool headless = false);
    ~MainComponent() override;

    void switchView(ActiveView view);
    ActiveView getActiveView() const { return activeView_; }
    AudioEngine* getAudioEngine() { return audioEngine_.get(); }
    DatabaseService* getDatabase() { return db_.get(); }
    MidiOutputService* getMidiOutputService() { return midiOutput_.get(); }
    OpenSetView* getOpenSetView() { return openSetView_.get(); }
    LibraryView* getLibraryView() { return libraryView_.get(); }
    SettingsView* getSettingsView() { return settingsView_.get(); }
    TransportComponent* getTransport() { return transport_.get(); }
    StageDisplayServer* getStageDisplayServer() { return stageDisplayServer_.get(); }
    OnboardingTourOverlay* getTourOverlay() { return tourOverlay_.get(); }
    int getAnnouncementCount() const { return songAnnouncementCount_; }
    bool dispatchKeyPress(const juce::KeyPress& key) { return keyPressed(key, this); }

    void openHelpDialog();
    void startGuidedTour();
    void openPrintableGuide();

    void resized() override;
    void paint(juce::Graphics& g) override;

private:
    class NavTabButton;
    class HardwareStatusPill;

    AppTheme theme_;
    std::unique_ptr<DatabaseService> db_;
    std::unique_ptr<AudioEngine> audioEngine_;
    std::unique_ptr<ControlSurfaceService> controlSurface_;
    std::unique_ptr<MidiOutputService> midiOutput_;
    std::unique_ptr<StageDisplayServer> stageDisplayServer_;

    // Top Navigation Bar
    juce::Image brandWordmark_;
    juce::Rectangle<int> brandWordmarkBounds_;
    std::unique_ptr<NavTabButton> navLibraryButton_;
    std::unique_ptr<NavTabButton> navOpenSetButton_;
    std::unique_ptr<NavTabButton> navSettingsButton_;
    std::unique_ptr<HardwareStatusPill> audioStatusPill_;
    std::unique_ptr<HardwareStatusPill> midiStatusPill_;
    std::unique_ptr<HardwareStatusPill> storageStatusPill_;
    std::unique_ptr<HardwareStatusPill> stageStatusPill_;
    juce::TextButton helpButton_{"?"};
    juce::TextButton relaunchButton_{"Relaunch"};

    // Views
    std::unique_ptr<LibraryView> libraryView_;
    std::unique_ptr<OpenSetView> openSetView_;
    std::unique_ptr<SettingsView> settingsView_;
    ActiveView activeView_ = ActiveView::Library;

    // Bottom Transport Bar
    std::unique_ptr<TransportComponent> transport_;

    // Interactive Spotlight Onboarding Tour Overlay
    std::unique_ptr<OnboardingTourOverlay> tourOverlay_;

    bool announceSongName_ = true;
    bool suppressSongAnnouncement_ = true;
    std::string lastAnnouncedSongKey_;
    int songAnnouncementCount_ = 0;
    std::optional<Song> lastStageSong_;
    uint64_t lastStageWaveformVersion_ = 0;
    int timerTickCounter_ = 0;

    void updateNavButtonStyles();
    void updateHardwareStatusPills();
    void syncShortcutHints();
    void publishStageSongSnapshot();
    void publishStagePlaybackTick();
    void timerCallback() override;
    void playSong(const Song& song);
    void resolveSongChannelRouting(Song& song, int channelCount, int& outClickCh, int& outGuideCh);
    void applyPadRoutingForChannelCount(int channelCount);
    void savePadRoutingForChannelCount(int channelCount, int padCh, bool padStereo);
    void reapplyActiveSongRoutingForChannelCount(int channelCount);
    void executeControlAction(ControlAction action);
    void executeContinuousControl(ControlAction action, float normalizedValue);
    bool keyPressed(const juce::KeyPress& key, juce::Component* originatingComponent) override;
    void relaunchApp();
};

} // namespace tracks
