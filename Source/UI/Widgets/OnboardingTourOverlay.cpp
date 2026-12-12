#include "OnboardingTourOverlay.h"
#include "../../Common/AppTheme.h"
#include <algorithm>
#include <cmath>

namespace tracks {

OnboardingTourOverlay::OnboardingTourOverlay() {
    setOpaque(false);
    setInterceptsMouseClicks(true, true);
    setWantsKeyboardFocus(true);

    skipButton_.setColour(juce::TextButton::buttonColourId, AppTheme::bgInput);
    skipButton_.setColour(juce::TextButton::textColourOffId, AppTheme::textMuted);
    skipButton_.setWantsKeyboardFocus(false);
    skipButton_.onClick = [this]() { stop(false); };
    addAndMakeVisible(skipButton_);

    backButton_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel.brighter(0.08f));
    backButton_.setWantsKeyboardFocus(false);
    backButton_.onClick = [this]() { previousStep(); };
    addAndMakeVisible(backButton_);

    nextButton_.setColour(juce::TextButton::buttonColourId, AppTheme::primaryBlue);
    nextButton_.setColour(juce::TextButton::textColourOffId, juce::Colours::white);
    nextButton_.setWantsKeyboardFocus(false);
    nextButton_.onClick = [this]() { nextStep(); };
    addAndMakeVisible(nextButton_);

    setVisible(false);
}

void OnboardingTourOverlay::setSteps(std::vector<TourStep> steps) {
    steps_ = std::move(steps);
    currentStep_ = 0;
}

void OnboardingTourOverlay::start() {
    if (steps_.empty()) return;
    setVisible(true);
    toFront(true);
    goToStep(0);
    grabKeyboardFocus();
}

void OnboardingTourOverlay::stop(bool completed) {
    const bool wasVisible = isVisible();
    setVisible(false);
    if (wasVisible && onFinished) {
        onFinished(completed);
    }
}

void OnboardingTourOverlay::goToStep(int index) {
    if (steps_.empty()) return;
    currentStep_ = std::clamp(index, 0, static_cast<int>(steps_.size()) - 1);

    if (steps_[static_cast<size_t>(currentStep_)].onEnter) {
        steps_[static_cast<size_t>(currentStep_)].onEnter();
    }

    const bool isFirst = (currentStep_ == 0);
    const bool isLast = (currentStep_ == static_cast<int>(steps_.size()) - 1);
    backButton_.setEnabled(!isFirst);
    backButton_.setVisible(!isFirst);
    nextButton_.setButtonText(isLast ? "Finish" : "Next");
    nextButton_.setColour(juce::TextButton::buttonColourId,
                          steps_[static_cast<size_t>(currentStep_)].accent);

    toFront(true);
    updateLayoutForCurrentStep();
    repaint();
}

void OnboardingTourOverlay::nextStep() {
    if (steps_.empty()) return;
    if (currentStep_ + 1 >= static_cast<int>(steps_.size())) {
        stop(true);
    } else {
        goToStep(currentStep_ + 1);
    }
}

void OnboardingTourOverlay::previousStep() {
    if (currentStep_ > 0) {
        goToStep(currentStep_ - 1);
    }
}

void OnboardingTourOverlay::updateLayoutForCurrentStep() {
    const int w = getWidth();
    const int h = getHeight();
    if (w <= 0 || h <= 0 || steps_.empty()) return;

    const auto& step = steps_[static_cast<size_t>(currentStep_)];
    juce::Rectangle<int> rawSpot;
    if (step.getSpotlightBounds) {
        rawSpot = step.getSpotlightBounds();
    }
    rawSpot = rawSpot.getIntersection(getLocalBounds());
    spotlightRect_ = rawSpot.isEmpty() ? juce::Rectangle<float>() : rawSpot.toFloat().expanded(4.0f);
    if (!spotlightRect_.isEmpty()) {
        spotlightRect_ = spotlightRect_.getIntersection(getLocalBounds().toFloat().reduced(2.0f));
    }

    // Measure card content height dynamically
    const float cardW = std::min(430.0f, static_cast<float>(w) - 32.0f);
    const float innerW = cardW - 36.0f;

    auto measureHeight = [](const std::string& text, float fontPt, float maxW) -> float {
        if (text.empty()) return 0.0f;
        juce::AttributedString attr;
        attr.setWordWrap(juce::AttributedString::byWord);
        attr.setLineSpacing(3.5f);
        attr.append(juce::String::fromUTF8(text.c_str()), juce::Font(juce::FontOptions(fontPt)), AppTheme::textLight);
        juce::TextLayout tl;
        tl.createLayout(attr, std::max(100.0f, maxW));
        return std::ceil(tl.getHeight()) + 4.0f;
    };

    const float bodyH = measureHeight(step.body, 13.5f, innerW);
    const float tipH = step.tip.empty() ? 0.0f : (measureHeight("Tip: " + step.tip, 12.0f, innerW - 18.0f) + 14.0f);
    const float cardH = 18.0f + 20.0f + 28.0f + bodyH + (tipH > 0.0f ? (10.0f + tipH) : 0.0f) + 18.0f + 34.0f + 16.0f;

    // Choose the cleanest non-overlapping position around the spotlight
    const float margin = 16.0f;
    const float gap = 14.0f;
    float cx = (static_cast<float>(w) - cardW) * 0.5f;
    float cy = (static_cast<float>(h) - cardH) * 0.5f;

    if (!spotlightRect_.isEmpty()) {
        const float spaceBelow = static_cast<float>(h) - spotlightRect_.getBottom() - margin;
        const float spaceAbove = spotlightRect_.getY() - margin;
        const float spaceRight = static_cast<float>(w) - spotlightRect_.getRight() - margin;
        const float spaceLeft = spotlightRect_.getX() - margin;

        if (spaceBelow >= cardH + gap) {
            cx = spotlightRect_.getCentreX() - cardW * 0.5f;
            cy = spotlightRect_.getBottom() + gap;
        } else if (spaceRight >= cardW + gap) {
            cx = spotlightRect_.getRight() + gap;
            cy = spotlightRect_.getCentreY() - cardH * 0.5f;
        } else if (spaceLeft >= cardW + gap) {
            cx = spotlightRect_.getX() - gap - cardW;
            cy = spotlightRect_.getCentreY() - cardH * 0.5f;
        } else if (spaceAbove >= cardH + gap) {
            cx = spotlightRect_.getCentreX() - cardW * 0.5f;
            cy = spotlightRect_.getY() - gap - cardH;
        } else {
            // Large spotlight (e.g. full Settings page): anchor cleanly near bottom-right corner
            cx = static_cast<float>(w) - cardW - 24.0f;
            cy = static_cast<float>(h) - cardH - 24.0f;
        }
    }

    cx = std::clamp(cx, margin, std::max(margin, static_cast<float>(w) - cardW - margin));
    cy = std::clamp(cy, margin, std::max(margin, static_cast<float>(h) - cardH - margin));
    cardRect_ = juce::Rectangle<float>(cx, cy, cardW, cardH);

    float y = cardRect_.getY() + 18.0f + 20.0f + 28.0f;
    bodyRect_ = juce::Rectangle<float>(cardRect_.getX() + 18.0f, y, innerW, bodyH);
    y += bodyH;
    if (tipH > 0.0f) {
        y += 10.0f;
        tipRect_ = juce::Rectangle<float>(cardRect_.getX() + 18.0f, y, innerW, tipH);
    } else {
        tipRect_ = {};
    }

    // Layout buttons in footer of card
    auto footer = cardRect_.toNearestInt().reduced(18, 0).removeFromBottom(48);
    footer = footer.withSizeKeepingCentre(footer.getWidth(), 30);
    skipButton_.setBounds(footer.removeFromLeft(84));
    nextButton_.setBounds(footer.removeFromRight(84));
    footer.removeFromRight(8);
    backButton_.setBounds(footer.removeFromRight(72));
}

void OnboardingTourOverlay::paint(juce::Graphics& g) {
    if (steps_.empty()) return;
    const auto& step = steps_[static_cast<size_t>(currentStep_)];

    // Dimmed backdrop with smooth even-odd spotlight cutout
    juce::Path mask;
    mask.setUsingNonZeroWinding(false);
    mask.addRectangle(getLocalBounds().toFloat());
    if (!spotlightRect_.isEmpty()) {
        mask.addRoundedRectangle(spotlightRect_, 10.0f);
    }
    g.setColour(juce::Colour(0xBF070910));
    g.fillPath(mask);

    // Glowing spotlight ring
    if (!spotlightRect_.isEmpty()) {
        g.setColour(step.accent.withAlpha(0.28f));
        g.drawRoundedRectangle(spotlightRect_.expanded(3.0f), 12.0f, 4.0f);
        g.setColour(step.accent.brighter(0.25f));
        g.drawRoundedRectangle(spotlightRect_, 10.0f, 2.0f);
    }

    // Floating Tour Card shadow & body
    g.setColour(juce::Colours::black.withAlpha(0.45f));
    g.fillRoundedRectangle(cardRect_.translated(0.0f, 6.0f).expanded(2.0f), 12.0f);

    g.setColour(juce::Colour(0xFF181C28));
    g.fillRoundedRectangle(cardRect_, 11.0f);
    g.setColour(step.accent.withAlpha(0.75f));
    g.drawRoundedRectangle(cardRect_, 11.0f, 1.5f);

    // Top accent bar inside card
    g.setColour(step.accent);
    g.fillRoundedRectangle(cardRect_.getX() + 18.0f, cardRect_.getY() + 1.0f, 56.0f, 3.0f, 1.5f);

    // Step pill & progress dots
    const float x = cardRect_.getX() + 18.0f;
    const float topY = cardRect_.getY() + 16.0f;
    const juce::String stepLabel = "STEP " + juce::String(currentStep_ + 1) + " OF " + juce::String(steps_.size());
    g.setColour(step.accent.brighter(0.45f));
    g.setFont(juce::FontOptions(10.5f, juce::Font::bold));
    g.drawText(stepLabel, static_cast<int>(x), static_cast<int>(topY), 120, 18, juce::Justification::centredLeft);

    const int nSteps = static_cast<int>(steps_.size());
    const float dotSize = (nSteps > 10) ? 5.5f : 6.0f;
    const float dotGap = (nSteps > 10) ? 4.5f : 6.0f;
    const float totalDotsW = static_cast<float>(nSteps) * dotSize + static_cast<float>(std::max(0, nSteps - 1)) * dotGap;
    float dotX = cardRect_.getRight() - 18.0f - totalDotsW;
    const float dotY = topY + 6.0f;
    for (int i = 0; i < nSteps; ++i) {
        g.setColour(i == currentStep_
                        ? step.accent.brighter(0.3f)
                        : (i < currentStep_ ? step.accent.withAlpha(0.45f) : AppTheme::borderCol));
        g.fillEllipse(dotX, dotY, dotSize, dotSize);
        dotX += dotSize + dotGap;
    }

    // Step Title
    g.setColour(AppTheme::textLight);
    g.setFont(juce::FontOptions(17.0f, juce::Font::bold));
    g.drawText(juce::String::fromUTF8(step.title.c_str()),
               static_cast<int>(x), static_cast<int>(topY + 20.0f),
               static_cast<int>(cardRect_.getWidth() - 36.0f), 26,
               juce::Justification::centredLeft, true);

    // Wrapped Body
    auto drawWrapped = [&](const std::string& text, float fontPt, juce::Colour colour, juce::Rectangle<float> area) {
        if (text.empty() || area.isEmpty()) return;
        juce::AttributedString attr;
        attr.setWordWrap(juce::AttributedString::byWord);
        attr.setLineSpacing(3.5f);
        attr.append(juce::String::fromUTF8(text.c_str()), juce::Font(juce::FontOptions(fontPt)), colour);
        juce::TextLayout tl;
        tl.createLayout(attr, area.getWidth());
        tl.draw(g, area);
    };

    drawWrapped(step.body, 13.5f, AppTheme::textLight.withAlpha(0.90f), bodyRect_);

    if (!step.tip.empty() && !tipRect_.isEmpty()) {
        g.setColour(step.accent.withAlpha(0.12f));
        g.fillRoundedRectangle(tipRect_, 6.0f);
        g.setColour(step.accent.withAlpha(0.42f));
        g.drawRoundedRectangle(tipRect_, 6.0f, 1.0f);
        drawWrapped("Tip: " + step.tip, 12.0f, step.accent.brighter(0.55f), tipRect_.reduced(9.0f, 7.0f));
    }
}

void OnboardingTourOverlay::resized() {
    updateLayoutForCurrentStep();
}

bool OnboardingTourOverlay::keyPressed(const juce::KeyPress& key) {
    if (!isVisible()) return false;
    if (key == juce::KeyPress::escapeKey) {
        stop(false);
        return true;
    }
    if (key == juce::KeyPress::rightKey || key == juce::KeyPress::returnKey || key == juce::KeyPress::spaceKey) {
        nextStep();
        return true;
    }
    if (key == juce::KeyPress::leftKey) {
        previousStep();
        return true;
    }
    return false;
}

} // namespace tracks
