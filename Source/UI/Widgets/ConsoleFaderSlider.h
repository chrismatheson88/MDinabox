#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include "../../Common/AppTheme.h"
#include <algorithm>

namespace tracks {

/**
 * Mixing-desk style vertical fader slider.
 *
 * In LinearVertical mode:
 *  - Tracks mouse hover strictly over the physical fader cap (setting the
 *    "faderCapHovered" / "faderCapDragging" properties read by AppTheme).
 *  - Ignores clicks, drags, and double-clicks anywhere outside the fader cap so
 *    stray clicks on the empty track slot can never jump or move levels on stage.
 *  - Tracks vertical drags 1:1 pixel-for-pixel from the initial grab point with
 *    zero jump on mouse-down.
 *
 * In LinearHorizontal mode (e.g. compact Docked Bar), delegates to standard
 * juce::Slider behavior.
 */
class ConsoleFaderSlider : public juce::Slider {
public:
    ConsoleFaderSlider() {
        getProperties().set("faderCapHovered", false);
        getProperties().set("faderCapDragging", false);
    }

    juce::Rectangle<float> getFaderCapBounds() {
        auto layout = getLookAndFeel().getSliderLayout(*this);
        const float pos = getPositionOfValue(getValue());
        return AppTheme::getVerticalFaderCapBounds(layout.sliderBounds.getX(),
                                                   layout.sliderBounds.getWidth(),
                                                   pos);
    }

    bool isCapHovered() const noexcept { return isCapHovered_; }
    bool isCapDragging() const noexcept { return isCapDragging_; }

    void mouseEnter(const juce::MouseEvent& e) override {
        if (!isVertical()) {
            clearCapStates();
            juce::Slider::mouseEnter(e);
            return;
        }
        updateHoverState(e.position);
    }

    void mouseMove(const juce::MouseEvent& e) override {
        if (!isVertical()) {
            clearCapStates();
            juce::Slider::mouseMove(e);
            return;
        }
        updateHoverState(e.position);
    }

    void mouseExit(const juce::MouseEvent& e) override {
        if (!isVertical()) {
            clearCapStates();
            juce::Slider::mouseExit(e);
            return;
        }
        if (isCapHovered_) {
            isCapHovered_ = false;
            getProperties().set("faderCapHovered", false);
            if (!isCapDragging_) {
                setMouseCursor(juce::MouseCursor::NormalCursor);
            }
            repaint();
        }
    }

    void mouseDown(const juce::MouseEvent& e) override {
        if (!isVertical()) {
            clearCapStates();
            juce::Slider::mouseDown(e);
            return;
        }
        if (!isEnabled() || !e.mods.isLeftButtonDown()) {
            return;
        }
        if (!isPointOverCap(e.position)) {
            isCapDragging_ = false;
            getProperties().set("faderCapDragging", false);
            return;
        }

        isCapDragging_ = true;
        isCapHovered_ = true;
        getProperties().set("faderCapDragging", true);
        getProperties().set("faderCapHovered", true);
        dragStartMouseY_ = e.position.y;
        dragStartSliderPos_ = getPositionOfValue(getValue());
        setMouseCursor(juce::MouseCursor::DraggingHandCursor);
        startedDragging();
        repaint();
    }

    void mouseDrag(const juce::MouseEvent& e) override {
        if (!isVertical()) {
            juce::Slider::mouseDrag(e);
            return;
        }
        if (!isCapDragging_ || !isEnabled()) {
            return;
        }

        auto layout = getLookAndFeel().getSliderLayout(*this);
        const float topY = static_cast<float>(layout.sliderBounds.getY());
        const float trackH = static_cast<float>(std::max(1, layout.sliderBounds.getHeight()));
        const float targetPos = std::clamp(dragStartSliderPos_ + (e.position.y - dragStartMouseY_),
                                           topY,
                                           topY + trackH);
        const double proportion = std::clamp(1.0 - static_cast<double>(targetPos - topY) / static_cast<double>(trackH),
                                             0.0,
                                             1.0);
        setValue(proportionOfLengthToValue(proportion), juce::sendNotificationSync);
    }

    void mouseUp(const juce::MouseEvent& e) override {
        if (!isVertical()) {
            juce::Slider::mouseUp(e);
            return;
        }
        if (!isCapDragging_) {
            return;
        }

        isCapDragging_ = false;
        getProperties().set("faderCapDragging", false);
        stoppedDragging();
        updateHoverState(e.position, true);
    }

    void mouseDoubleClick(const juce::MouseEvent& e) override {
        if (!isVertical()) {
            juce::Slider::mouseDoubleClick(e);
            return;
        }
        if (!isEnabled() || !isPointOverCap(e.position)) {
            return;
        }
        if (isDoubleClickReturnEnabled()) {
            setValue(getDoubleClickReturnValue(), juce::sendNotificationSync);
        }
    }

    void enablementChanged() override {
        juce::Slider::enablementChanged();
        if (!isEnabled()) {
            clearCapStates();
        }
    }

private:
    bool isPointOverCap(juce::Point<float> pos) {
        return getFaderCapBounds().expanded(1.5f).contains(pos);
    }

    void updateHoverState(juce::Point<float> pos, bool forceRepaint = false) {
        const bool over = isEnabled() && isPointOverCap(pos);
        const bool changed = (over != isCapHovered_);
        isCapHovered_ = over;
        getProperties().set("faderCapHovered", isCapHovered_);
        if (!isCapDragging_) {
            setMouseCursor(isCapHovered_ ? juce::MouseCursor::PointingHandCursor
                                         : juce::MouseCursor::NormalCursor);
        }
        if (changed || forceRepaint) {
            repaint();
        }
    }

    void clearCapStates() {
        const bool changed = isCapHovered_ || isCapDragging_;
        isCapHovered_ = false;
        isCapDragging_ = false;
        getProperties().set("faderCapHovered", false);
        getProperties().set("faderCapDragging", false);
        setMouseCursor(juce::MouseCursor::NormalCursor);
        if (changed) {
            repaint();
        }
    }

    bool isCapHovered_ = false;
    bool isCapDragging_ = false;
    float dragStartMouseY_ = 0.0f;
    float dragStartSliderPos_ = 0.0f;
};

} // namespace tracks
