#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>
#include <string>
#include <vector>

namespace tracks {

class OnboardingTourOverlay : public juce::Component {
public:
    struct TourStep {
        std::string title;
        std::string body;
        std::string tip;
        juce::Colour accent;
        std::function<void()> onEnter;
        std::function<juce::Rectangle<int>()> getSpotlightBounds;
    };

    OnboardingTourOverlay();
    ~OnboardingTourOverlay() override = default;

    void setSteps(std::vector<TourStep> steps);
    void start();
    void stop(bool completed);

    void goToStep(int index);
    void nextStep();
    void previousStep();

    bool isActive() const { return isVisible() && !steps_.empty(); }
    int getCurrentStepIndex() const { return currentStep_; }
    int getStepCount() const { return static_cast<int>(steps_.size()); }

    std::function<void(bool completed)> onFinished;

    void paint(juce::Graphics& g) override;
    void resized() override;
    bool keyPressed(const juce::KeyPress& key) override;

private:
    std::vector<TourStep> steps_;
    int currentStep_ = 0;

    juce::Rectangle<float> spotlightRect_;
    juce::Rectangle<float> cardRect_;
    juce::Rectangle<float> bodyRect_;
    juce::Rectangle<float> tipRect_;

    juce::TextButton skipButton_{"Skip Tour"};
    juce::TextButton backButton_{"Back"};
    juce::TextButton nextButton_{"Next"};

    void updateLayoutForCurrentStep();
};

} // namespace tracks
