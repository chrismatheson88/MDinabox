#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include <vector>

namespace tracks {

class OutputMeterComponent : public juce::Component {
public:
    OutputMeterComponent();
    ~OutputMeterComponent() override = default;

    void setDrawerMode(bool enabled);
    bool isDrawerMode() const { return drawerMode_; }
    static int getPreferredDrawerWidth(int numChannels);

    void updatePeaks(const std::vector<float>& peaks);

    void paint(juce::Graphics& g) override;

private:
    std::vector<float> peaks_;
    bool drawerMode_ = false;
};

} // namespace tracks
