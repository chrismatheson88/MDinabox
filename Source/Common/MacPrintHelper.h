#pragma once

#include <juce_graphics/juce_graphics.h>
#include <string>
#include <vector>

namespace tracks {

class MacPrintHelper {
public:
    // Opens the native macOS Print / Save-as-PDF dialog configured for A4 Portrait
    // with one crisp page per image in `pageImages`.
    static bool printA4PortraitPages(const std::vector<juce::Image>& pageImages,
                                     const std::string& jobTitle);
};

} // namespace tracks
