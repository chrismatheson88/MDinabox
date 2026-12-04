#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include "../../Services/ControlSurfaceService.h"
#include "../../Services/StageDisplayServer.h"
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace tracks {

class HelpDialogComponent : public juce::Component {
public:
    struct TopicCard {
        std::string heading;
        std::string body;
        std::string tip; // Optional highlighted tip callout
    };

    struct HelpCategory {
        std::string id;
        std::string title;
        std::string subtitle;
        juce::Colour accent;
        std::vector<TopicCard> cards;
        bool isShortcutsTab = false;
    };

    HelpDialogComponent(const ControlSurfaceService* controlSurface,
                        const StageDisplayServer* stageServer,
                        std::function<void()> onStartGuidedTour,
                        std::function<void()> onOpenPrintableGuide);
    ~HelpDialogComponent() override;

    void selectCategory(int index);
    int getSelectedCategoryIndex() const { return selectedCategory_; }
    void setSearchQuery(const std::string& query);
    int getCategoryCount() const { return static_cast<int>(categories_.size()); }
    int getVisibleCardCount() const;

    void paint(juce::Graphics& g) override;
    void resized() override;
    bool keyPressed(const juce::KeyPress& key) override;

private:
    class ContentCanvas;

    const ControlSurfaceService* controlSurface_ = nullptr;
    const StageDisplayServer* stageServer_ = nullptr;
    std::function<void()> onStartGuidedTour_;
    std::function<void()> onOpenPrintableGuide_;

    std::vector<HelpCategory> categories_;
    int selectedCategory_ = 0;
    std::string searchQuery_;

    juce::TextEditor searchBox_;
    juce::TextButton startTourButton_{"Start Guided Tour"};
    juce::TextButton printableGuideButton_{"Printable Guide"};
    juce::TextButton closeButton_{"Close"};

    std::vector<std::unique_ptr<juce::TextButton>> categoryButtons_;
    juce::Viewport viewport_;
    std::unique_ptr<ContentCanvas> canvas_;

    void buildCategories();
    void updateCategoryButtonStyles();
    void rebuildCanvasContent();
    void closeDialog();
};

} // namespace tracks
