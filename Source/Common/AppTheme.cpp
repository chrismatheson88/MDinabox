#include "AppTheme.h"

namespace tracks {

const juce::Colour AppTheme::bgDark       = juce::Colour::fromString("#FF18181B");
const juce::Colour AppTheme::bgPanel      = juce::Colour::fromString("#FF27272A");
const juce::Colour AppTheme::bgInput      = juce::Colour::fromString("#FF202023");
const juce::Colour AppTheme::borderCol    = juce::Colour::fromString("#FF3F3F46");
const juce::Colour AppTheme::primaryBlue  = juce::Colour::fromString("#FF3B82F6");
const juce::Colour AppTheme::accentGreen  = juce::Colour::fromString("#FF22C55E");
const juce::Colour AppTheme::textLight    = juce::Colour::fromString("#FFF4F4F5");
const juce::Colour AppTheme::textMuted    = juce::Colour::fromString("#FFA1A1AA");
const juce::Colour AppTheme::dangerRed    = juce::Colour::fromString("#FFEF4444");
const juce::Colour AppTheme::warningAmber  = juce::Colour::fromString("#FFF59E0B");

const juce::Colour AppTheme::headerBg          = juce::Colour::fromString("#FF101014");
const juce::Colour AppTheme::tabLibraryAccent  = juce::Colour::fromString("#FF3B82F6");
const juce::Colour AppTheme::tabLiveAccent     = juce::Colour::fromString("#FF9D4EFF");
const juce::Colour AppTheme::tabSettingsAccent = juce::Colour::fromString("#FFEC2E8C");
const juce::Colour AppTheme::pageBgLibrary     = juce::Colour::fromString("#FF171B24");
const juce::Colour AppTheme::pageBgLive        = juce::Colour::fromString("#FF1D1826");
const juce::Colour AppTheme::pageBgSettings    = juce::Colour::fromString("#FF231820");

void AppTheme::paintTintedPageBackground(juce::Graphics& g,
                                         juce::Rectangle<int> bounds,
                                         const juce::Colour& baseBg,
                                         const juce::Colour& accent) {
    g.setColour(baseBg);
    g.fillRect(bounds);

    const float washH = std::min(48.0f, static_cast<float>(bounds.getHeight()));
    if (washH > 0.0f) {
        juce::ColourGradient topWash(accent.withAlpha(0.07f),
                                     static_cast<float>(bounds.getX()),
                                     static_cast<float>(bounds.getY()),
                                     accent.withAlpha(0.0f),
                                     static_cast<float>(bounds.getX()),
                                     static_cast<float>(bounds.getY()) + washH,
                                     false);
        g.setGradientFill(topWash);
        g.fillRect(bounds.getX(), bounds.getY(), bounds.getWidth(), static_cast<int>(washH));
    }
}

AppTheme::AppTheme() {
    setColour(juce::ResizableWindow::backgroundColourId, bgDark);
    setColour(juce::TextButton::buttonColourId, bgPanel);
    setColour(juce::TextButton::textColourOffId, textLight);
    setColour(juce::TextButton::textColourOnId, textLight);
    setColour(juce::ComboBox::backgroundColourId, bgInput);
    setColour(juce::ComboBox::textColourId, textLight);
    setColour(juce::ComboBox::outlineColourId, borderCol);
    setColour(juce::ComboBox::arrowColourId, textMuted);
    setColour(juce::PopupMenu::backgroundColourId, bgPanel);
    setColour(juce::PopupMenu::textColourId, textLight);
    setColour(juce::PopupMenu::headerTextColourId, primaryBlue.brighter(0.25f));
    setColour(juce::PopupMenu::highlightedBackgroundColourId, primaryBlue);
    setColour(juce::PopupMenu::highlightedTextColourId, juce::Colours::white);
    setColour(juce::TextEditor::backgroundColourId, bgInput);
    setColour(juce::TextEditor::textColourId, textLight);
    setColour(juce::TextEditor::outlineColourId, borderCol);
    setColour(juce::TextEditor::focusedOutlineColourId, primaryBlue);
    setColour(juce::ListBox::backgroundColourId, bgPanel);
    setColour(juce::ListBox::outlineColourId, borderCol);
    setColour(juce::Slider::trackColourId, primaryBlue);
    setColour(juce::Slider::thumbColourId, textLight);
    setColour(juce::ToggleButton::textColourId, textLight);
    setColour(juce::ToggleButton::tickColourId, primaryBlue);
    setColour(juce::ToggleButton::tickDisabledColourId, borderCol);
}

void AppTheme::drawButtonBackground(juce::Graphics& g,
                                    juce::Button& button,
                                    const juce::Colour& backgroundColour,
                                    bool shouldDrawButtonAsHighlighted,
                                    bool shouldDrawButtonAsDown) {
    auto bounds = button.getLocalBounds().toFloat().reduced(0.5f);
    auto baseCol = backgroundColour;

    if (shouldDrawButtonAsDown) {
        baseCol = baseCol.darker(0.2f);
    } else if (shouldDrawButtonAsHighlighted) {
        baseCol = baseCol.brighter(0.15f);
    }

    g.setColour(baseCol);
    g.fillRoundedRectangle(bounds, 4.0f);

    g.setColour(borderCol);
    g.drawRoundedRectangle(bounds, 4.0f, 1.0f);
}

void AppTheme::drawLinearSlider(juce::Graphics& g,
                                int x, int y, int width, int height,
                                float sliderPos,
                                float /*minSliderPos*/,
                                float /*maxSliderPos*/,
                                const juce::Slider::SliderStyle /*style*/,
                                juce::Slider& slider) {
    if (slider.isVertical()) {
        float trackWidth = 4.0f;
        float trackX = static_cast<float>(x) + (static_cast<float>(width) - trackWidth) * 0.5f;

        g.setColour(bgInput);
        g.fillRoundedRectangle(trackX, static_cast<float>(y), trackWidth, static_cast<float>(height), 2.0f);

        g.setColour(primaryBlue);
        g.fillRoundedRectangle(trackX, sliderPos, trackWidth, static_cast<float>(y + height) - sliderPos, 2.0f);

        // Thumb
        g.setColour(textLight);
        g.fillEllipse(trackX - 4.0f, sliderPos - 6.0f, 12.0f, 12.0f);
    } else {
        float trackHeight = 4.0f;
        float trackY = static_cast<float>(y) + (static_cast<float>(height) - trackHeight) * 0.5f;

        g.setColour(bgInput);
        g.fillRoundedRectangle(static_cast<float>(x), trackY, static_cast<float>(width), trackHeight, 2.0f);

        g.setColour(primaryBlue);
        g.fillRoundedRectangle(static_cast<float>(x), trackY, sliderPos - static_cast<float>(x), trackHeight, 2.0f);

        // Thumb
        g.setColour(textLight);
        g.fillEllipse(sliderPos - 6.0f, trackY - 4.0f, 12.0f, 12.0f);
    }
}

void AppTheme::drawComboBox(juce::Graphics& g, int width, int height, bool isButtonDown,
                            int buttonX, int buttonY, int buttonW, int buttonH,
                            juce::ComboBox& box) {
    const bool hideArrow = static_cast<bool>(box.getProperties().getWithDefault("hideDropdownArrow", false));
    auto bounds = box.getLocalBounds().toFloat().reduced(0.5f);
    juce::Colour fillCol = bgInput;
    if (hideArrow && box.isEnabled()) {
        if (isButtonDown) fillCol = bgPanel.darker(0.1f);
        else if (box.isMouseOver(true)) fillCol = bgInput.brighter(0.08f);
    }
    g.setColour(fillCol);
    g.fillRoundedRectangle(bounds, 4.0f);

    g.setColour(box.hasKeyboardFocus(true) ? primaryBlue : borderCol);
    g.drawRoundedRectangle(bounds, 4.0f, 1.0f);

    if (!hideArrow) {
        // Draw dropdown arrow
        juce::Path arrow;
        float arrowX = static_cast<float>(buttonX + buttonW / 2);
        float arrowY = static_cast<float>(buttonY + buttonH / 2);
        arrow.addTriangle(arrowX - 4.0f, arrowY - 2.0f,
                          arrowX + 4.0f, arrowY - 2.0f,
                          arrowX, arrowY + 3.0f);
        g.setColour(textMuted);
        g.fillPath(arrow);
    }
}

void AppTheme::positionComboBoxText(juce::ComboBox& box, juce::Label& label) {
    if (static_cast<bool>(box.getProperties().getWithDefault("hideDropdownArrow", false))) {
        label.setBounds(2, 1, std::max(1, box.getWidth() - 4), std::max(1, box.getHeight() - 2));
        label.setFont(getComboBoxFont(box));
        label.setMinimumHorizontalScale(0.7f);
        return;
    }
    juce::LookAndFeel_V4::positionComboBoxText(box, label);
}

void AppTheme::drawTableHeaderColumn(juce::Graphics& g, juce::TableHeaderComponent& /*header*/,
                                     const juce::String& columnName, int /*columnId*/,
                                     int width, int height, bool isMouseOver,
                                     bool /*isMouseDown*/, int /*columnFlags*/) {
    auto area = juce::Rectangle<int>(0, 0, width, height);
    g.setColour(isMouseOver ? bgPanel.brighter(0.05f) : bgPanel);
    g.fillRect(area);

    g.setColour(borderCol);
    g.drawHorizontalLine(height - 1, 0.0f, static_cast<float>(width));
    g.drawVerticalLine(width - 1, 0.0f, static_cast<float>(height));

    g.setColour(textMuted);
    g.setFont(juce::Font(12.0f, juce::Font::bold));
    g.drawText(columnName, area.reduced(6, 0), juce::Justification::centredLeft, true);
}

} // namespace tracks
