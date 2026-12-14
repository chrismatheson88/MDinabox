#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include "../../Audio/AudioEngine.h"
#include "../../Audio/TempoMap.h"
#include "../../Models/Song.h"
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace tracks {

class AnchorWaveformComponent : public juce::Component,
                                private juce::Timer,
                                private juce::ScrollBar::Listener {
public:
    explicit AnchorWaveformComponent(AudioEngine& audioEngine);
    ~AnchorWaveformComponent() override;

    std::function<void(double anchorSeconds, int anchorBar)> onAnchorChanged;

    void setAudioFiles(const std::vector<std::string>& filePaths);
    void setMusicalContext(int tempoBpm,
                           const std::string& timeSignature,
                           const std::vector<SongSection>& sections,
                           const std::vector<TempoPoint>& tempoPoints = {});
    void setAnchor(double seconds, int bar, bool notify = false);

    double getAnchorSeconds() const { return anchorSeconds_; }
    int getAnchorBar() const { return anchorBar_; }
    double getDurationSeconds() const { return durationSeconds_; }
    double getZoomFactor() const { return zoomFactor_; }

    void setZoomFactor(double newZoom, double focusTimeSeconds = -1.0);
    void stopPreview(bool clearCache = false);

    // Timestamp helpers ("m:ss.mmm" <-> seconds)
    static std::string formatTimestamp(double seconds);
    static std::optional<double> parseTimestamp(const std::string& text);

    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    class WaveformCanvas : public juce::Component {
    public:
        explicit WaveformCanvas(AnchorWaveformComponent& owner);
        void paint(juce::Graphics& g) override;
        void mouseDown(const juce::MouseEvent& e) override;
        void mouseDrag(const juce::MouseEvent& e) override;
        void mouseUp(const juce::MouseEvent& e) override;
        void mouseMove(const juce::MouseEvent& e) override;
        void mouseExit(const juce::MouseEvent& e) override;
        void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override;

    private:
        AnchorWaveformComponent& owner_;
        bool draggingAnchor_ = false;
        bool panning_ = false;
        double panStartViewStart_ = 0.0;
        float panStartX_ = 0.0f;
        float hoverX_ = -1.0f;
    };

    void timerCallback() override;
    void scrollBarMoved(juce::ScrollBar* scrollBar, double newRangeStart) override;

    void rebuildPeaksForSelectedStem();
    void rebuildSectionBarOptions();
    void syncUiFromAnchor();
    void updateScrollBar();
    void togglePreview(bool withPreRoll);
    void updatePreviewButtonStates();
    double secondsPerBar() const;
    double secondsPerPulse(int& pulsesPerBar, bool& isCompound68, bool& isCompound128) const;
    void rebuildAnchorTempoMap();
    double musicalBarToSeconds(int musicalBarOneIdx) const;
    double timeToX(double sec, const juce::Rectangle<float>& waveArea) const;
    double xToTime(float x, const juce::Rectangle<float>& waveArea) const;
    std::string findSectionLabelForBar(int barOneIdx) const;

    AudioEngine& audioEngine_;
    std::vector<std::string> audioFilePaths_;
    std::vector<std::string> stemDisplayNames_;
    std::vector<float> waveformPeaks_;
    double durationSeconds_ = 0.0;

    int tempoBpm_ = 120;
    std::string timeSignature_ = "4/4";
    std::vector<SongSection> sections_;
    std::vector<TempoPoint> tempoPoints_;
    TempoMap anchorTempoMap_;

    double anchorSeconds_ = 0.0;
    int anchorBar_ = 1;

    double zoomFactor_ = 1.0;        // 1.0 = full track, up to 160.0
    double viewStartSeconds_ = 0.0;  // Left edge of visible waveform window
    bool updatingControls_ = false;

    // Top bar
    juce::Label stemLabel_{{}, "Wave:"};
    juce::ComboBox stemBox_;
    juce::TextButton zoomOutBtn_{"-"};
    juce::TextButton zoomInBtn_{"+"};
    juce::TextButton zoomFitBtn_{"Fit"};
    juce::Label zoomLabel_{{}, "1.0x"};
    juce::TextButton playPreRollBtn_{"Pre-Roll"};
    juce::TextButton playAnchorBtn_{"Play w/ Click"};

    // Canvas & scrollbar
    std::unique_ptr<WaveformCanvas> canvas_;
    juce::ScrollBar hScrollBar_{false};

    // Bottom anchor controls
    juce::Label timeLabel_{{}, "Anchor:"};
    juce::TextEditor timeEditor_;
    juce::TextButton nudgeBackBtn_{"-10ms"};
    juce::TextButton nudgeFwdBtn_{"+10ms"};
    juce::Label alignLabel_{{}, "Align to:"};
    juce::ComboBox alignSectionBox_;
    juce::TextEditor alignBarEditor_;
    juce::TextButton resetBtn_{"Reset"};
};

} // namespace tracks
