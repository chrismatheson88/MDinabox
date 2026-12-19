#pragma once

#include "../../Audio/AudioEngine.h"
#include <juce_gui_basics/juce_gui_basics.h>
#include <array>
#include <functional>
#include <string>

namespace tracks {

class AmbientPadPanelComponent : public juce::Component {
public:
    static inline const juce::Colour kPadAccent { 0xFF14B8A6 }; // Warm stage teal

    explicit AmbientPadPanelComponent(AudioEngine& audioEngine);
    ~AmbientPadPanelComponent() override = default;

    // Called whenever the active song's key changes on Play Live
    void setSongKey(const std::string& songKey);
    std::string getSongKey() const { return songKey_; }

    // Called when output device channel count changes
    void updateAvailableChannels(int numOutputChannels);

    // State accessors & programmatic setters (used for persistence, shortcuts & tests)
    void setPadEnabled(bool enabled, bool notify = true);
    void togglePadEnabled(bool notify = true);
    bool isPadEnabled() const { return audioEngine_.isAmbientPadEnabled(); }
    bool isPadAudible() const { return audioEngine_.isAmbientPadAudible(); }

    void setFollowSongKey(bool follow, bool notify = true);
    bool isFollowingSongKey() const { return followSongKey_; }

    void setManualPitchClass(int pitchClass, bool notify = true);
    int getActivePitchClass() const { return audioEngine_.getAmbientPadPitchClass(); }
    std::string getActiveKeyName() const { return audioEngine_.getAmbientPadKeyName(); }

    void setPadGain(float gain01, bool notify = true);
    float getPadGain() const { return audioEngine_.getAmbientPadGain(); }

    void setPadTone(float tone01, bool notify = true);
    float getPadTone() const { return audioEngine_.getAmbientPadTone(); }

    void setPadPreset(AmbientPadPreset preset, bool notify = true);
    AmbientPadPreset getPadPreset() const { return audioEngine_.getAmbientPadPreset(); }

    void setPadFadeSeconds(float seconds, bool notify = true);
    float getPadFadeSeconds() const { return audioEngine_.getAmbientPadFadeSeconds(); }

    void setPadOutputRouting(int channelZeroIdx, bool stereo, bool notify = true);
    int getPadOutputChannel() const { return audioEngine_.getAmbientPadOutputChannel(); }
    bool isPadStereoOutput() const { return audioEngine_.isAmbientPadStereoOutput(); }

    void refreshLiveStatus();

    std::function<void()> onSettingsChanged;
    std::function<void(bool)> onPadStateChanged;

    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    AudioEngine& audioEngine_;
    std::string songKey_ = "C";
    bool followSongKey_ = true;
    int availableChannels_ = 2;
    bool lastVisualEnabled_ = false;
    bool lastVisualAudible_ = false;
    int lastVisualPitchClass_ = 0;

    juce::TextButton powerButton_;
    juce::ToggleButton followKeyToggle_{"Follow Song Key"};
    juce::Label songKeyHintLabel_;

    std::array<juce::TextButton, 12> keyButtons_;

    juce::Label presetLabel_{{}, "SOUND"};
    std::array<juce::TextButton, 3> presetButtons_;

    juce::Label levelLabel_{{}, "LEVEL"};
    juce::Slider levelSlider_;
    juce::Label levelValueLabel_;

    juce::Label toneLabel_{{}, "TONE"};
    juce::Slider toneSlider_;
    juce::Label toneValueLabel_;

    juce::Label fadeLabel_{{}, "FADE"};
    juce::ComboBox fadeBox_;

    juce::Label outputLabel_{{}, "OUT"};
    juce::ComboBox outputChannelBox_;

    struct OutputRouteOption {
        int channel = 0;
        bool stereo = false;
    };
    std::vector<OutputRouteOption> outputOptions_;

    void updatePowerButtonAppearance();
    void updateKeyButtonHighlights();
    void updatePresetButtonHighlights();
    void updateValueLabels();
    void syncOutputChannelBoxSelection();
    void notifyChanged();
};

} // namespace tracks
