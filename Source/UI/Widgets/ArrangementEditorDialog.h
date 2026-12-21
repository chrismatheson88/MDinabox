#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include "../../Audio/AudioEngine.h"
#include "../../Models/Song.h"
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace tracks {

struct ArrangementSectionCopySource {
    std::string displayLabel;
    std::string shortName;
    bool isSameSong = true;
    std::vector<SongSection> sections;
};

class ArrangementEditorDialog {
public:
    using ConfirmCallback = std::function<void(SongArrangement, bool, const juce::String&)>;

    static std::unique_ptr<juce::Component> createContent(
        AudioEngine& audioEngine,
        bool editMode,
        const SongArrangement& initialArr,
        const juce::String& initialDir,
        std::vector<ArrangementSectionCopySource> copySources,
        std::string songChordSheetPath,
        ConfirmCallback onConfirm);

    static void launchAsync(
        juce::Component* parentToCentreAround,
        AudioEngine& audioEngine,
        bool editMode,
        const SongArrangement& initialArr,
        const juce::String& initialDir,
        std::vector<ArrangementSectionCopySource> copySources,
        std::string songChordSheetPath,
        ConfirmCallback onConfirm);
};

} // namespace tracks
