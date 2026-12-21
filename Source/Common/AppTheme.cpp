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

int AppTheme::getSliderThumbRadius(juce::Slider& slider) {
    if (slider.isVertical()) {
        return 17;
    }
    return juce::LookAndFeel_V4::getSliderThumbRadius(slider);
}

juce::Rectangle<float> AppTheme::getVerticalFaderCapBounds(int trackX, int trackWidth, float sliderPos) {
    const float cx = static_cast<float>(trackX) + static_cast<float>(trackWidth) * 0.5f;
    const float capW = std::clamp(static_cast<float>(trackWidth) * 0.54f, 20.0f, 30.0f);
    const float capH = 30.0f;
    return juce::Rectangle<float>(cx - capW * 0.5f, sliderPos - capH * 0.5f, capW, capH);
}

void AppTheme::drawLinearSlider(juce::Graphics& g,
                                int x, int y, int width, int height,
                                float sliderPos,
                                float /*minSliderPos*/,
                                float /*maxSliderPos*/,
                                const juce::Slider::SliderStyle /*style*/,
                                juce::Slider& slider) {
    if (slider.isVertical()) {
        const bool enabled = slider.isEnabled();
        const bool hasCustomCapHover = slider.getProperties().contains("faderCapHovered");
        const bool isCapHovered = enabled && (hasCustomCapHover
                                                  ? static_cast<bool>(slider.getProperties()["faderCapHovered"])
                                                  : slider.isMouseOver());
        const bool isCapDragging = enabled && (slider.getProperties().contains("faderCapDragging")
                                                   ? static_cast<bool>(slider.getProperties()["faderCapDragging"])
                                                   : slider.isMouseButtonDown());
        const bool highlighted = isCapHovered || isCapDragging;

        const float fx = static_cast<float>(x);
        const float fy = static_cast<float>(y);
        const float fw = static_cast<float>(width);
        const float fh = static_cast<float>(height);
        const float cx = fx + fw * 0.5f;
        const float alphaMul = enabled ? 1.0f : 0.45f;

        // 1. Console dB scale tick marks on both sides of the fader slot (flanking the fader cap)
        if (fw >= 28.0f && fh >= 40.0f) {
            const double minVal = slider.getMinimum();
            const double maxVal = slider.getMaximum();
            const bool isDbScale = (std::abs(minVal - (-30.0)) < 0.1 && std::abs(maxVal - 6.0) < 0.1);
            const float halfCapW = getVerticalFaderCapBounds(x, width, sliderPos).getWidth() * 0.5f;
            const float tickInnerOffset = 6.5f;
            const float maxHalfSpan = std::max(0.0f, fw * 0.5f - 2.0f);

            auto drawTickPair = [&](double value, float outBeyondCap, float thickness, juce::Colour col) {
                const float ty = slider.getPositionOfValue(value);
                const float xIn = tickInnerOffset;
                const float xOut = std::min(maxHalfSpan, std::max(tickInnerOffset + 4.0f, halfCapW + outBeyondCap));
                if (xOut <= xIn + 1.0f) return;
                g.setColour(col.withMultipliedAlpha(alphaMul));
                g.drawLine(cx - xOut, ty, cx - xIn, ty, thickness);
                g.drawLine(cx + xIn, ty, cx + xOut, ty, thickness);
            };

            if (isDbScale) {
                const double majorMarks[] = { 6.0, 0.0, -6.0, -12.0, -18.0, -24.0, -30.0 };
                for (double db : majorMarks) {
                    const bool isUnity = (std::abs(db) < 0.01);
                    const bool isEnd = (std::abs(db - 6.0) < 0.01 || std::abs(db - (-30.0)) < 0.01);
                    const float outBeyondCap = isUnity ? 8.5f : (isEnd ? 6.0f : 4.5f);
                    const float thick = isUnity ? 1.5f : 1.0f;
                    const juce::Colour col = isUnity ? textLight.withAlpha(0.75f)
                                                     : textMuted.withAlpha(isEnd ? 0.52f : 0.38f);
                    drawTickPair(db, outBeyondCap, thick, col);
                }
                if (fh >= 92.0f) {
                    const double minorMarks[] = { 3.0, -3.0, -9.0, -15.0, -21.0, -27.0 };
                    for (double db : minorMarks) {
                        drawTickPair(db, 2.2f, 0.9f, textMuted.withAlpha(0.24f));
                    }
                }
            } else if (maxVal > minVal) {
                for (int i = 0; i <= 6; ++i) {
                    const double v = minVal + (maxVal - minVal) * (static_cast<double>(i) / 6.0);
                    drawTickPair(v, (i == 0 || i == 6) ? 6.0f : 4.0f, 1.0f, textMuted.withAlpha(0.35f));
                }
            }
        }

        // 2. Recessed console fader slot (machined dark track channel)
        const float slotW = 6.0f;
        const float slotX = cx - slotW * 0.5f;
        juce::Rectangle<float> slotRect(slotX, fy - 2.0f, slotW, fh + 4.0f);

        // Outer metallic slot bevel
        g.setColour(juce::Colour(0xff3e3e48).withAlpha(0.65f * alphaMul));
        g.fillRoundedRectangle(slotRect.expanded(1.0f), 3.5f);

        // Deep dark recessed well
        g.setColour(juce::Colour(0xff0d0d11).withAlpha(enabled ? 0.98f : 0.65f));
        g.fillRoundedRectangle(slotRect, 2.5f);

        // Inner top shadow & subtle bottom-fill accent strip inside the slot
        const float fillBottom = fy + fh;
        const float fillTop = std::clamp(sliderPos, fy, fillBottom);
        const float fillH = fillBottom - fillTop;
        if (fillH > 1.0f) {
            const juce::Colour stripCol = isCapDragging
                                              ? primaryBlue.brighter(0.25f)
                                              : (isCapHovered ? primaryBlue.brighter(0.12f) : primaryBlue.withAlpha(0.68f));
            g.setColour(stripCol.withMultipliedAlpha(alphaMul));
            g.fillRoundedRectangle(cx - 1.2f, fillTop, 2.4f, fillH, 1.2f);
        }

        // 3. Tactile sculpted mixing-desk fader cap
        auto cap = getVerticalFaderCapBounds(x, width, sliderPos);
        const float cornerR = 3.0f;

        // Soft cast drop shadow beneath the floating hardware cap
        if (enabled) {
            g.setColour(juce::Colours::black.withAlpha(0.32f));
            g.fillRoundedRectangle(cap.translated(0.0f, 3.0f).expanded(1.5f, 1.0f), cornerR + 1.0f);
            g.setColour(juce::Colours::black.withAlpha(0.50f));
            g.fillRoundedRectangle(cap.translated(0.0f, 1.8f).expanded(0.4f, 0.2f), cornerR);
        }

        // Subtle outer glow when mouse hovers directly over the cap (or while dragging)
        if (highlighted) {
            const juce::Colour glowCol = isCapDragging
                                             ? primaryBlue.withAlpha(0.32f)
                                             : juce::Colours::white.withAlpha(0.11f);
            g.setColour(glowCol);
            g.fillRoundedRectangle(cap.expanded(2.0f), cornerR + 1.5f);
        }

        // Base cap gradient — sculpted concave grip (bright top lip -> dipped center -> catching lower lip -> dark bottom bevel)
        const float lift = isCapDragging ? 0.14f : (isCapHovered ? 0.09f : 0.0f);
        auto shade = [lift, alphaMul](uint32_t argb) {
            auto c = juce::Colour(argb);
            if (lift > 0.0f) c = c.brighter(lift);
            return c.withMultipliedAlpha(alphaMul);
        };

        juce::ColourGradient capGrad(shade(0xff686874), cap.getX(), cap.getY(),
                                     shade(0xff1e1e25), cap.getX(), cap.getBottom(),
                                     false);
        capGrad.addColour(0.13, shade(0xff4c4c57)); // upper lip crease
        capGrad.addColour(0.44, shade(0xff2c2c34)); // upper concave dip
        capGrad.addColour(0.50, shade(0xff23232a)); // center valley behind index line
        capGrad.addColour(0.56, shade(0xff2c2c34)); // lower concave rise
        capGrad.addColour(0.86, shade(0xff4b4b56)); // lower lip catch-light
        capGrad.addColour(0.94, shade(0xff2c2c34)); // bottom chamfer
        g.setGradientFill(capGrad);
        g.fillRoundedRectangle(cap, cornerR);

        // Subtle horizontal metallic catch-light along the top & bottom lip ridges
        const float insetX = 2.5f;
        g.setColour(juce::Colours::white.withAlpha((highlighted ? 0.24f : 0.15f) * alphaMul));
        g.drawLine(cap.getX() + insetX, cap.getY() + 1.5f, cap.getRight() - insetX, cap.getY() + 1.5f, 1.0f);

        // Fine tactile grip grooves above and below the center indicator
        const float grooveOffsets[] = { -7.5f, -5.0f, 5.0f, 7.5f };
        for (float dy : grooveOffsets) {
            const float gy = cap.getCentreY() + dy;
            g.setColour(juce::Colours::black.withAlpha(0.32f * alphaMul));
            g.drawLine(cap.getX() + 3.5f, gy, cap.getRight() - 3.5f, gy, 0.85f);
            g.setColour(juce::Colours::white.withAlpha(0.08f * alphaMul));
            g.drawLine(cap.getX() + 3.5f, gy + 0.9f, cap.getRight() - 3.5f, gy + 0.9f, 0.7f);
        }

        // Outer machined rim around the cap
        juce::Colour rimCol = isCapDragging
                                  ? primaryBlue.brighter(0.42f)
                                  : (isCapHovered ? juce::Colour(0xff9a9aa8) : juce::Colour(0xff5a5a66));
        g.setColour(rimCol.withMultipliedAlpha(alphaMul));
        g.drawRoundedRectangle(cap.reduced(0.5f), cornerR, isCapDragging ? 1.35f : 1.0f);

        // Crisp center index line across the fader cap (aligns dead-on with the console tick marks)
        const float lineY = cap.getCentreY();
        g.setColour(juce::Colours::black.withAlpha(0.45f * alphaMul));
        g.drawLine(cap.getX() + 1.8f, lineY + 1.0f, cap.getRight() - 1.8f, lineY + 1.0f, 1.0f);

        juce::Colour indexCol = isCapDragging
                                    ? juce::Colour(0xffe0f2fe)
                                    : (isCapHovered ? juce::Colours::white : textLight.withAlpha(0.92f));
        g.setColour(indexCol.withMultipliedAlpha(alphaMul));
        g.drawLine(cap.getX() + 1.8f, lineY, cap.getRight() - 1.8f, lineY, 2.0f);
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
    const bool lightBluePill = static_cast<bool>(box.getProperties().getWithDefault("lightBluePill", false));
    if (lightBluePill) {
        auto pill = box.getLocalBounds().toFloat().reduced(1.0f);
        const float cornerR = 5.0f;
        const juce::Colour sky(0xff38bdf8);
        const bool hovered = box.isEnabled() && box.isMouseOver(true);
        const float fillAlpha = isButtonDown ? 0.28f : (hovered ? 0.22f : 0.16f);
        const float borderAlpha = (hovered || box.hasKeyboardFocus(true)) ? 0.95f : 0.75f;

        g.setColour(sky.withAlpha(fillAlpha));
        g.fillRoundedRectangle(pill, cornerR);
        g.setColour(sky.withAlpha(borderAlpha));
        g.drawRoundedRectangle(pill, cornerR, 1.15f);

        const juce::String pillTag = box.getProperties().getWithDefault("pillTag", "").toString();
        if (pillTag.isNotEmpty()) {
            const juce::Font tagFont(juce::FontOptions(9.5f, juce::Font::bold));
            const float tagW = std::ceil(juce::GlyphArrangement::getStringWidth(tagFont, pillTag)) + 9.0f;
            auto tagRect = pill.reduced(4.0f, 4.0f).removeFromLeft(tagW);
            g.setColour(sky);
            g.fillRoundedRectangle(tagRect, 3.5f);
            g.setFont(tagFont);
            g.setColour(bgDark);
            g.drawText(pillTag, tagRect, juce::Justification::centred, false);
        }

        juce::Path arrow;
        const float arrowX = pill.getRight() - 10.5f;
        const float arrowY = pill.getCentreY();
        arrow.addTriangle(arrowX - 3.6f, arrowY - 1.8f,
                          arrowX + 3.6f, arrowY - 1.8f,
                          arrowX, arrowY + 2.8f);
        g.setColour(sky.brighter(0.25f));
        g.fillPath(arrow);
        return;
    }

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

juce::Font AppTheme::fitFontToWidth(const juce::String& text,
                                    float maxWidth,
                                    float maxPointSize,
                                    float minPointSize,
                                    bool bold) {
    const float clampedMin = std::max(6.5f, minPointSize);
    const float clampedMax = std::max(clampedMin, maxPointSize);
    auto makeFont = [bold](float pt) {
        return juce::Font(juce::FontOptions(pt, bold ? juce::Font::bold : juce::Font::plain));
    };

    if (text.isEmpty() || maxWidth <= 2.0f) {
        return makeFont(clampedMin);
    }

    float pt = clampedMax;
    juce::Font f = makeFont(pt);
    while (pt > clampedMin && juce::GlyphArrangement::getStringWidth(f, text) > maxWidth) {
        pt = std::max(clampedMin, pt - 0.5f);
        f = makeFont(pt);
    }
    return f;
}

juce::Label* AppTheme::createSliderTextBox(juce::Slider& slider) {
    class ProportionalSliderLabel : public juce::Label {
    public:
        void resized() override {
            juce::Label::resized();
            updateProportionalFont();
        }
        void textWasChanged() override {
            juce::Label::textWasChanged();
            updateProportionalFont();
        }

    private:
        void updateProportionalFont() {
            const int w = getWidth();
            if (w <= 4) return;
            setBorderSize(juce::BorderSize<int>(0, 1, 0, 1));
            setMinimumHorizontalScale(1.0f);
            const float widthCap = std::clamp(8.0f + (static_cast<float>(w) - 38.0f) * 0.12f, 8.0f, 11.0f);
            const juce::String sample = getText().isNotEmpty() ? getText() : "-30.0 dB";
            setFont(AppTheme::fitFontToWidth(sample, static_cast<float>(w - 2), widthCap, 7.5f, false));
        }
    };

    if (slider.isVertical()) {
        auto* l = new ProportionalSliderLabel();
        l->setJustificationType(juce::Justification::centred);
        l->setKeyboardType(juce::TextInputTarget::decimalKeyboard);
        l->setColour(juce::Label::textColourId, slider.findColour(juce::Slider::textBoxTextColourId));
        l->setColour(juce::Label::backgroundColourId, slider.findColour(juce::Slider::textBoxBackgroundColourId));
        l->setColour(juce::Label::outlineColourId, slider.findColour(juce::Slider::textBoxOutlineColourId));
        l->setColour(juce::TextEditor::textColourId, slider.findColour(juce::Slider::textBoxTextColourId));
        l->setColour(juce::TextEditor::backgroundColourId, slider.findColour(juce::Slider::textBoxBackgroundColourId));
        l->setColour(juce::TextEditor::outlineColourId, slider.findColour(juce::Slider::textBoxHighlightColourId));
        l->setBorderSize(juce::BorderSize<int>(0, 1, 0, 1));
        l->setMinimumHorizontalScale(1.0f);
        return l;
    }

    return juce::LookAndFeel_V4::createSliderTextBox(slider);
}

juce::Font AppTheme::getComboBoxFont(juce::ComboBox& box) {
    if (static_cast<bool>(box.getProperties().getWithDefault("lightBluePill", false))) {
        return juce::Font(juce::FontOptions(11.5f, juce::Font::bold));
    }
    if (static_cast<bool>(box.getProperties().getWithDefault("hideDropdownArrow", false))) {
        const float innerW = static_cast<float>(std::max(1, box.getWidth() - 4));
        const float widthCap = std::clamp(8.5f + (static_cast<float>(box.getWidth()) - 40.0f) * 0.10f, 8.5f, 11.0f);
        const juce::String sample = box.getText().isNotEmpty() ? box.getText() : "Ch 1-2";
        return fitFontToWidth(sample, innerW - 2.0f, widthCap, 7.5f, false);
    }
    return juce::LookAndFeel_V4::getComboBoxFont(box);
}

void AppTheme::positionComboBoxText(juce::ComboBox& box, juce::Label& label) {
    if (static_cast<bool>(box.getProperties().getWithDefault("lightBluePill", false))) {
        int leftX = 7;
        const juce::String pillTag = box.getProperties().getWithDefault("pillTag", "").toString();
        if (pillTag.isNotEmpty()) {
            const juce::Font tagFont(juce::FontOptions(9.5f, juce::Font::bold));
            const int tagW = static_cast<int>(std::ceil(juce::GlyphArrangement::getStringWidth(tagFont, pillTag))) + 9;
            leftX = 1 + 4 + tagW + 5;
        }
        const int rightReserve = 18;
        label.setBounds(leftX, 1, std::max(1, box.getWidth() - leftX - rightReserve), std::max(1, box.getHeight() - 2));
        label.setBorderSize(juce::BorderSize<int>(0, 1, 0, 1));
        label.setMinimumHorizontalScale(0.85f);
        label.setFont(getComboBoxFont(box));
        return;
    }
    if (static_cast<bool>(box.getProperties().getWithDefault("hideDropdownArrow", false))) {
        label.setBounds(2, 1, std::max(1, box.getWidth() - 4), std::max(1, box.getHeight() - 2));
        label.setBorderSize(juce::BorderSize<int>(0, 1, 0, 1));
        label.setMinimumHorizontalScale(1.0f);
        label.setFont(getComboBoxFont(box));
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
    g.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::bold)));
    g.drawText(columnName, area.reduced(6, 0), juce::Justification::centredLeft, true);
}

} // namespace tracks
