#pragma once

#include "TransportComponent.h"
#include "../../Common/AppTheme.h"
#include <algorithm>
#include <cmath>

namespace tracks {

namespace transport_detail {

inline std::vector<juce::String> computeShortTrackLabels(const std::vector<SongTrack>& tracks) {
    std::vector<juce::String> labels;
    labels.reserve(tracks.size());
    for (const auto& t : tracks) {
        labels.push_back(t.name.empty() ? "Track" : juce::String(t.name));
    }

    if (labels.size() < 2) {
        return labels;
    }

    // Find longest common prefix across all track names
    juce::String prefix = labels[0];
    for (size_t i = 1; i < labels.size(); ++i) {
        int matchLen = 0;
        int maxLen = std::min(prefix.length(), labels[i].length());
        while (matchLen < maxLen && prefix[matchLen] == labels[i][matchLen]) {
            ++matchLen;
        }
        prefix = prefix.substring(0, matchLen);
        if (prefix.isEmpty()) break;
    }

    // Trim prefix back to a clean delimiter (' ', '-', '_') so words aren't chopped mid-word
    int cutLen = prefix.length();
    while (cutLen > 0) {
        auto c = prefix[cutLen - 1];
        if (c == ' ' || c == '-' || c == '_') break;
        --cutLen;
    }

    if (cutLen > 0) {
        bool allNonEmpty = true;
        std::vector<juce::String> trimmed;
        trimmed.reserve(labels.size());
        for (const auto& lbl : labels) {
            auto s = lbl.substring(cutLen).trim();
            if (s.isEmpty()) {
                allNonEmpty = false;
                break;
            }
            trimmed.push_back(s);
        }
        if (allNonEmpty) {
            return trimmed;
        }
    }

    return labels;
}

constexpr int kStereoChannelItemBaseId = 1000;

inline void populateChannelCombo(juce::ComboBox& box, int numChannels) {
    int count = std::max(1, numChannels);
    box.clear(juce::dontSendNotification);
    for (int ch = 1; ch <= count; ++ch) {
        box.addItem("Ch " + juce::String(ch), ch);
    }
}

inline void populateTrackChannelCombo(juce::ComboBox& box, int numDeviceChannels, bool isStereoTrack) {
    int count = std::max(1, numDeviceChannels);
    box.clear(juce::dontSendNotification);

    if (isStereoTrack && count >= 2) {
        box.addSectionHeading("Stereo");
        for (int ch = 0; ch < count - 1; ++ch) {
            box.addItem("Ch " + juce::String(ch + 1) + "-" + juce::String(ch + 2),
                        kStereoChannelItemBaseId + ch);
        }
        box.addSeparator();
        box.addSectionHeading("Mono");
    }

    for (int ch = 0; ch < count; ++ch) {
        box.addItem("Ch " + juce::String(ch + 1), ch + 1);
    }
}

inline float linearToSliderDb(float linear) {
    if (linear <= 0.001f) return -30.0f;
    return std::clamp(20.0f * std::log10(linear), -30.0f, 6.0f);
}

inline float sliderDbToLinear(float db) {
    return (db <= -30.0f) ? 0.0f : std::pow(10.0f, db / 20.0f);
}

inline void styleMuteSoloButtons(juce::TextButton& muteBtn,
                          juce::TextButton& soloBtn,
                          bool isMuted,
                          bool isSoloed,
                          bool anySoloActive) {
    if (isMuted) {
        muteBtn.setColour(juce::TextButton::buttonColourId, AppTheme::dangerRed);
        muteBtn.setColour(juce::TextButton::textColourOffId, juce::Colours::white);
        muteBtn.setTooltip("Unmute");
    } else if (anySoloActive && !isSoloed) {
        muteBtn.setColour(juce::TextButton::buttonColourId, AppTheme::dangerRed.withAlpha(0.22f));
        muteBtn.setColour(juce::TextButton::textColourOffId, AppTheme::textMuted);
        muteBtn.setTooltip("Mute (silenced by Solo)");
    } else {
        muteBtn.setColour(juce::TextButton::buttonColourId, AppTheme::bgInput);
        muteBtn.setColour(juce::TextButton::textColourOffId, AppTheme::textMuted);
        muteBtn.setTooltip("Mute");
    }

    if (isSoloed) {
        soloBtn.setColour(juce::TextButton::buttonColourId, AppTheme::warningAmber);
        soloBtn.setColour(juce::TextButton::textColourOffId, AppTheme::bgDark);
        soloBtn.setTooltip("Unsolo");
    } else {
        soloBtn.setColour(juce::TextButton::buttonColourId, AppTheme::bgInput);
        soloBtn.setColour(juce::TextButton::textColourOffId, AppTheme::textMuted);
        soloBtn.setTooltip("Solo");
    }

    muteBtn.repaint();
    soloBtn.repaint();
}

inline void selectOrAddComboText(juce::ComboBox& box, const std::string& value) {
    juce::String target(value);
    if (target.isEmpty()) return;
    for (int i = 0; i < box.getNumItems(); ++i) {
        if (box.getItemText(i) == target) {
            box.setSelectedItemIndex(i, juce::dontSendNotification);
            return;
        }
    }
    int nextId = 1;
    for (int i = 0; i < box.getNumItems(); ++i) {
        nextId = std::max(nextId, box.getItemId(i) + 1);
    }
    box.addItem(target, nextId);
    box.setSelectedId(nextId, juce::dontSendNotification);
}

} // namespace transport_detail

using transport_detail::computeShortTrackLabels;
using transport_detail::kStereoChannelItemBaseId;
using transport_detail::populateChannelCombo;
using transport_detail::populateTrackChannelCombo;
using transport_detail::linearToSliderDb;
using transport_detail::sliderDbToLinear;
using transport_detail::styleMuteSoloButtons;
using transport_detail::selectOrAddComboText;

class TransportComponent::TimeSigLockOverlay : public juce::Component,
                                               public juce::SettableTooltipClient {
public:
    TimeSigLockOverlay() {
        setWantsKeyboardFocus(false);
        setInterceptsMouseClicks(true, false);
    }

    void setLockMessage(const juce::String& title, const juce::String& detail) {
        title_ = title;
        detail_ = detail;
        setTooltip(detail);
    }

    void paint(juce::Graphics& g) override {
        if (hovered_) {
            auto r = getLocalBounds().toFloat().reduced(0.5f);
            g.setColour(juce::Colour(0xff38bdf8).withAlpha(0.10f));
            g.fillRoundedRectangle(r, 4.0f);
            g.setColour(juce::Colour(0xff38bdf8).withAlpha(0.45f));
            g.drawRoundedRectangle(r, 4.0f, 1.0f);
        }
    }

    void mouseEnter(const juce::MouseEvent&) override {
        hovered_ = true;
        repaint();
    }

    void mouseExit(const juce::MouseEvent&) override {
        hovered_ = false;
        repaint();
    }

    void mouseDown(const juce::MouseEvent&) override {
        if (detail_.isEmpty()) return;

        class LockHintContent : public juce::Component {
        public:
            LockHintContent(const juce::String& title, const juce::String& detail)
                : title_(title), detail_(detail) {
                setSize(310, 78);
            }

            void paint(juce::Graphics& g) override {
                auto area = getLocalBounds().reduced(10, 8);
                g.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::bold)));
                g.setColour(juce::Colour(0xff38bdf8));
                g.drawText(title_, area.removeFromTop(18), juce::Justification::centredLeft, true);
                area.removeFromTop(3);
                g.setFont(juce::Font(juce::FontOptions(11.5f, juce::Font::plain)));
                g.setColour(AppTheme::textLight);
                g.drawFittedText(detail_, area, juce::Justification::topLeft, 3, 1.0f);
            }

        private:
            juce::String title_;
            juce::String detail_;
        };

        auto content = std::make_unique<LockHintContent>(title_, detail_);
        juce::CallOutBox::launchAsynchronously(std::move(content), getScreenBounds(), nullptr);
    }

private:
    juce::String title_{"Time Signature Locked"};
    juce::String detail_;
    bool hovered_ = false;
};

class TransportComponent::TrackStripComponent : public juce::Component {
public:
    TrackStripComponent(const juce::String& shortName,
                        const juce::String& fullName,
                        float initialGain,
                        bool initialMuted,
                        int initialChannel,
                        bool initialStereoOutput,
                        bool isStereoTrack,
                        int numDeviceChannels,
                        std::function<void(float)> onGainChanged,
                        std::function<void(int, bool)> onChannelChanged,
                        std::function<void()> onMuteToggled,
                        std::function<void()> onSoloToggled)
        : isStereoTrack_(isStereoTrack),
          onGainChanged_(std::move(onGainChanged)),
          onChannelChanged_(std::move(onChannelChanged)),
          onMuteToggled_(std::move(onMuteToggled)),
          onSoloToggled_(std::move(onSoloToggled)) {
        nameLabel_.setText(shortName, juce::dontSendNotification);
        nameLabel_.setTooltip(fullName);
        nameLabel_.setFont(juce::Font(juce::FontOptions(11.0f, juce::Font::bold)));
        nameLabel_.setColour(juce::Label::textColourId, AppTheme::textLight);
        nameLabel_.setJustificationType(juce::Justification::centred);
        nameLabel_.setBorderSize(juce::BorderSize<int>(0, 1, 0, 1));
        nameLabel_.setMinimumHorizontalScale(1.0f);
        addAndMakeVisible(nameLabel_);

        muteButton_.setWantsKeyboardFocus(false);
        muteButton_.onClick = [this]() {
            if (onMuteToggled_) onMuteToggled_();
        };
        addAndMakeVisible(muteButton_);

        soloButton_.setWantsKeyboardFocus(false);
        soloButton_.onClick = [this]() {
            if (onSoloToggled_) onSoloToggled_();
        };
        addAndMakeVisible(soloButton_);
        setMuteSoloVisualState(initialMuted, false, false);

        updateChannelOptions(numDeviceChannels, initialChannel, initialStereoOutput);
        channelBox_.getProperties().set("hideDropdownArrow", true);
        channelBox_.setJustificationType(juce::Justification::centred);
        channelBox_.onChange = [this]() {
            channelBox_.resized();
            int id = channelBox_.getSelectedId();
            if (id >= kStereoChannelItemBaseId) {
                int ch = id - kStereoChannelItemBaseId;
                if (onChannelChanged_) onChannelChanged_(ch, true);
            } else if (id >= 1) {
                int ch = id - 1;
                if (onChannelChanged_) onChannelChanged_(ch, false);
            }
        };
        addAndMakeVisible(channelBox_);

        fader_.setSliderStyle(juce::Slider::LinearVertical);
        fader_.setTextBoxStyle(juce::Slider::TextBoxBelow, true, 54, 18);
        fader_.setTextValueSuffix(" dB");
        fader_.setScrollWheelEnabled(false);
        fader_.setColour(juce::Slider::textBoxTextColourId, AppTheme::textMuted);
        fader_.setColour(juce::Slider::textBoxBackgroundColourId, juce::Colours::transparentBlack);
        fader_.setColour(juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
        fader_.setRange(-30.0, 6.0, 0.5);
        fader_.setDoubleClickReturnValue(true, 0.0);
        fader_.setValue(linearToSliderDb(initialGain), juce::dontSendNotification);
        fader_.onValueChange = [this]() {
            float linear = sliderDbToLinear(static_cast<float>(fader_.getValue()));
            if (onGainChanged_) onGainChanged_(linear);
        };
        addAndMakeVisible(fader_);
    }

    void setMuteSoloVisualState(bool isMuted, bool isSoloed, bool anySoloActive) {
        styleMuteSoloButtons(muteButton_, soloButton_, isMuted, isSoloed, anySoloActive);
    }

    void setVolumeNormalized(float norm01) {
        const double dbVal = -30.0 + std::clamp(static_cast<double>(norm01), 0.0, 1.0) * 36.0;
        fader_.setValue(dbVal, juce::sendNotificationSync);
    }

    void setGainSliderValue(float linearGain) {
        fader_.setValue(linearToSliderDb(linearGain), juce::dontSendNotification);
    }

    void updateChannelOptions(int numDeviceChannels, int selectedChannel, bool stereoOutput, bool notify = false) {
        int count = std::max(1, numDeviceChannels);
        populateTrackChannelCombo(channelBox_, count, isStereoTrack_);
        const auto notif = notify ? juce::sendNotificationSync : juce::dontSendNotification;
        if (isStereoTrack_ && stereoOutput && count >= 2) {
            int clampedStart = std::clamp(selectedChannel, 0, count - 2);
            channelBox_.setSelectedId(kStereoChannelItemBaseId + clampedStart, notif);
        } else {
            int clampedMono = std::clamp(selectedChannel, 0, count - 1);
            channelBox_.setSelectedId(clampedMono + 1, notif);
        }
    }

    std::pair<int, bool> getSelectedChannelRouting() const {
        const int id = channelBox_.getSelectedId();
        if (id >= kStereoChannelItemBaseId) {
            return { id - kStereoChannelItemBaseId, true };
        }
        if (id >= 1) {
            return { id - 1, false };
        }
        return { 0, false };
    }

    void paint(juce::Graphics& g) override {
        auto r = getLocalBounds().toFloat().reduced(0.5f);
        g.setColour(isEnabled() ? AppTheme::bgPanel : AppTheme::bgPanel.withAlpha(0.55f));
        g.fillRoundedRectangle(r, 4.0f);
        g.setColour(AppTheme::borderCol);
        g.drawRoundedRectangle(r, 4.0f, 1.0f);
    }

    void resized() override {
        auto inner = getLocalBounds().reduced(3, 4);
        // 30px header + 2px gap = 32px total (exact match to Click's 2-line header so all dB dashes align)
        auto nameArea = inner.removeFromTop(30);
        nameLabel_.setBounds(nameArea);
        {
            const float widthCap = std::clamp(10.0f + (static_cast<float>(getWidth()) - 44.0f) * 0.11f, 10.0f, 13.5f);
            nameLabel_.setFont(AppTheme::fitFontToWidth(nameLabel_.getText(),
                                                        static_cast<float>(std::max(1, nameArea.getWidth() - 2)),
                                                        widthCap,
                                                        8.0f,
                                                        true));
        }
        inner.removeFromTop(2);
        channelBox_.setBounds(inner.removeFromBottom(20));
        inner.removeFromBottom(3);
        auto msRow = inner.removeFromBottom(18);
        const int halfW = std::max(14, (msRow.getWidth() - 3) / 2);
        muteButton_.setBounds(msRow.removeFromLeft(halfW));
        msRow.removeFromLeft(3);
        soloButton_.setBounds(msRow);
        inner.removeFromBottom(3);
        fader_.setBounds(inner);
    }

private:
    bool isStereoTrack_ = true;
    juce::Label nameLabel_;
    juce::TextButton muteButton_{"M"};
    juce::TextButton soloButton_{"S"};
    juce::ComboBox channelBox_;
    ConsoleFaderSlider fader_;
    std::function<void(float)> onGainChanged_;
    std::function<void(int, bool)> onChannelChanged_;
    std::function<void()> onMuteToggled_;
    std::function<void()> onSoloToggled_;
};

class TransportComponent::TransportIconButton : public juce::Button {
public:
    enum class IconType { BackToStart, Previous, SkipBack, Play, Pause, Stop, FadeOut, Repeat, GoToClick, SkipForward, Next };
    enum class VisualStyle { DockedRect, HeroPlayCircle, StopCircle, FadeCircle, PrimaryCircle, OuterCircle, FadePill, PrimaryPill };

    TransportIconButton(const juce::String& name, IconType type, juce::Colour baseColour)
        : juce::Button(name), iconType_(type), baseColour_(baseColour) {
        setTooltip(name);
        setWantsKeyboardFocus(false);
    }

    void setPillLabel(const juce::String& label) {
        if (pillLabel_ != label) {
            pillLabel_ = label;
            repaint();
        }
    }

    void setIconType(IconType type) {
        if (iconType_ != type) {
            iconType_ = type;
            repaint();
        }
    }

    void setBaseColour(juce::Colour col) {
        if (baseColour_ != col) {
            baseColour_ = col;
            repaint();
        }
    }

    void setActiveHighlight(bool active) {
        if (activeHighlight_ != active) {
            activeHighlight_ = active;
            repaint();
        }
    }

    void setVisualStyle(VisualStyle style) {
        if (visualStyle_ != style) {
            visualStyle_ = style;
            repaint();
        }
    }

    void paintButton(juce::Graphics& g, bool shouldDrawButtonAsHighlighted, bool shouldDrawButtonAsDown) override {
        const bool enabled = isEnabled();
        auto fullBounds = getLocalBounds().toFloat();
        juce::Colour iconColour = enabled ? (activeHighlight_ ? juce::Colours::white : AppTheme::textLight)
                                          : AppTheme::textMuted.withAlpha(0.45f);
        float iconH = 14.0f;
        float iconCenterX = fullBounds.getCentreX();

        if (visualStyle_ == VisualStyle::DockedRect) {
            auto bounds = fullBounds.reduced(0.5f);

            juce::Colour bg = baseColour_;
            if (!enabled) {
                bg = bg.withAlpha(0.45f);
            } else if (shouldDrawButtonAsDown) {
                bg = bg.darker(0.18f);
            } else if (shouldDrawButtonAsHighlighted) {
                bg = bg.brighter(0.14f);
            }

            const float cornerR = (bounds.getHeight() >= 52.0f) ? 8.5f : 5.0f;
            g.setColour(bg);
            g.fillRoundedRectangle(bounds, cornerR);

            if (enabled && activeHighlight_) {
                g.setColour(juce::Colour(0xff38bdf8));
                g.drawRoundedRectangle(bounds.reduced(0.5f), cornerR, (bounds.getHeight() >= 52.0f) ? 2.2f : 1.6f);
            } else {
                g.setColour(enabled ? AppTheme::borderCol.brighter(0.1f) : AppTheme::borderCol.withAlpha(0.45f));
                g.drawRoundedRectangle(bounds, cornerR, 1.0f);
            }

            iconH = std::min(28.0f, std::min(bounds.getHeight() * 0.42f, bounds.getWidth() * 0.44f));
        } else if (visualStyle_ == VisualStyle::FadePill || visualStyle_ == VisualStyle::PrimaryPill) {
            auto pill = fullBounds.reduced(1.5f);
            const float cornerR = pill.getHeight() * 0.5f;

            juce::Colour fillCol;
            juce::Colour borderCol;
            juce::Colour glyphCol;
            juce::Colour haloCol;
            float borderW = 1.15f;

            if (visualStyle_ == VisualStyle::FadePill) {
                if (enabled && activeHighlight_) {
                    fillCol = juce::Colour(0xff523714);
                    borderCol = juce::Colour(0xfff59e0b);
                    glyphCol = juce::Colours::white;
                    haloCol = juce::Colour(0xfff59e0b).withAlpha(0.26f);
                    borderW = 1.75f;
                } else {
                    fillCol = juce::Colour(0xff332718);
                    borderCol = juce::Colour(0xfff59e0b).withAlpha(0.52f);
                    glyphCol = juce::Colour(0xfffcd34d);
                }
            } else {
                if (enabled && activeHighlight_) {
                    fillCol = juce::Colour(0xff0284c7);
                    borderCol = juce::Colour(0xff38bdf8);
                    glyphCol = juce::Colours::white;
                    haloCol = juce::Colour(0xff38bdf8).withAlpha(0.28f);
                    borderW = 1.75f;
                } else {
                    fillCol = juce::Colour(0xff282336);
                    borderCol = juce::Colour(0xff453e5c);
                    glyphCol = juce::Colour(0xfff4f4f5);
                }
            }

            if (!enabled) {
                fillCol = fillCol.withAlpha(0.42f);
                borderCol = borderCol.withAlpha(0.35f);
                glyphCol = AppTheme::textMuted.withAlpha(0.38f);
            } else if (shouldDrawButtonAsDown) {
                fillCol = fillCol.darker(0.18f);
            } else if (shouldDrawButtonAsHighlighted) {
                fillCol = fillCol.brighter(0.16f);
                borderCol = borderCol.brighter(0.22f);
            }

            if (enabled && !haloCol.isTransparent()) {
                g.setColour(haloCol);
                g.fillRoundedRectangle(pill.expanded(1.5f), cornerR + 1.5f);
            }

            g.setColour(fillCol);
            g.fillRoundedRectangle(pill, cornerR);
            g.setColour(borderCol);
            g.drawRoundedRectangle(pill.reduced(0.5f), cornerR, borderW);

            iconColour = glyphCol;
            iconH = std::min(14.5f, pill.getHeight() * 0.48f);

            if (pillLabel_.isNotEmpty()) {
                const float padX = 9.0f;
                const float iconW = iconH * 1.15f;
                const float gap = 5.5f;
                const float maxTextW = std::max(18.0f, pill.getWidth() - padX * 2.0f - iconW - gap);
                const auto font = AppTheme::fitFontToWidth(pillLabel_, maxTextW, 11.5f, 8.5f, true);
                const float textW = std::min(maxTextW, juce::GlyphArrangement::getStringWidth(font, pillLabel_) + 2.0f);
                const float groupW = iconW + gap + textW;
                const float startX = pill.getCentreX() - groupW * 0.5f;
                iconCenterX = startX + iconW * 0.5f;

                g.setColour(iconColour);
                g.setFont(font);
                g.drawText(pillLabel_,
                           juce::Rectangle<float>(startX + iconW + gap, pill.getY(), textW + 2.0f, pill.getHeight()).toNearestInt(),
                           juce::Justification::centredLeft,
                           false);
            }
        } else {
            const float haloPad = (visualStyle_ == VisualStyle::HeroPlayCircle) ? 3.5f : 2.5f;
            const float diameter = std::max(12.0f, std::min(fullBounds.getWidth(), fullBounds.getHeight()) - haloPad * 2.0f);
            auto circle = juce::Rectangle<float>(diameter, diameter).withCentre(fullBounds.getCentre());

            if (visualStyle_ == VisualStyle::HeroPlayCircle) {
                const bool isPauseIcon = (iconType_ == IconType::Pause);
                // Soft ambient brand glow halo
                if (enabled) {
                    const float glowBoost = isPauseIcon ? 1.25f : 1.0f;
                    g.setColour(juce::Colour(0xff9d4eff).withAlpha(std::min(0.32f, 0.14f * glowBoost)));
                    g.fillEllipse(circle.expanded(3.0f));
                    g.setColour(juce::Colour(0xffec2e8c).withAlpha(std::min(0.22f, 0.10f * glowBoost)));
                    g.drawEllipse(circle.expanded(1.5f), 1.5f);
                }

                juce::Colour c1(0xff3b82f6);
                juce::Colour c2(0xff9d4eff);
                juce::Colour c3(0xffec2e8c);
                if (!enabled) {
                    c1 = c1.withAlpha(0.42f);
                    c2 = c2.withAlpha(0.42f);
                    c3 = c3.withAlpha(0.42f);
                } else if (shouldDrawButtonAsDown) {
                    c1 = c1.darker(0.18f);
                    c2 = c2.darker(0.18f);
                    c3 = c3.darker(0.18f);
                } else if (shouldDrawButtonAsHighlighted) {
                    c1 = c1.brighter(0.12f);
                    c2 = c2.brighter(0.12f);
                    c3 = c3.brighter(0.12f);
                }

                juce::ColourGradient grad(c1, circle.getBottomLeft(), c3, circle.getTopRight(), false);
                grad.addColour(0.50, c2);
                g.setGradientFill(grad);
                g.fillEllipse(circle);

                g.setColour(juce::Colours::white.withAlpha(enabled ? (shouldDrawButtonAsHighlighted ? 0.42f : 0.28f) : 0.14f));
                g.drawEllipse(circle.reduced(0.75f), 1.75f);

                iconColour = enabled ? juce::Colours::white : juce::Colours::white.withAlpha(0.45f);
                iconH = std::min(28.0f, diameter * 0.40f);
            } else {
                juce::Colour fillCol;
                juce::Colour borderCol;
                juce::Colour glyphCol;
                juce::Colour haloCol;
                float borderW = 1.15f;

                switch (visualStyle_) {
                    case VisualStyle::StopCircle:
                        fillCol = juce::Colour(0xff361c22);
                        borderCol = juce::Colour(0xffef4444).withAlpha(0.55f);
                        glyphCol = juce::Colour(0xfffca5a5);
                        break;
                    case VisualStyle::FadeCircle:
                        if (enabled && activeHighlight_) {
                            fillCol = juce::Colour(0xff523714);
                            borderCol = juce::Colour(0xfff59e0b);
                            glyphCol = juce::Colours::white;
                            haloCol = juce::Colour(0xfff59e0b).withAlpha(0.28f);
                            borderW = 1.9f;
                        } else {
                            fillCol = juce::Colour(0xff332718);
                            borderCol = juce::Colour(0xfff59e0b).withAlpha(0.50f);
                            glyphCol = juce::Colour(0xfffcd34d);
                        }
                        break;
                    case VisualStyle::OuterCircle:
                        if (enabled && activeHighlight_) {
                            fillCol = juce::Colour(0xff133852);
                            borderCol = juce::Colour(0xff38bdf8);
                            glyphCol = juce::Colours::white;
                            haloCol = juce::Colour(0xff38bdf8).withAlpha(0.26f);
                            borderW = 1.9f;
                        } else {
                            fillCol = juce::Colour(0xff221e2d);
                            borderCol = juce::Colour(0xff38324a);
                            glyphCol = juce::Colour(0xffd4d4d8);
                        }
                        break;
                    case VisualStyle::PrimaryCircle:
                    default:
                        if (enabled && activeHighlight_) {
                            fillCol = juce::Colour(0xff133852);
                            borderCol = juce::Colour(0xff38bdf8);
                            glyphCol = juce::Colours::white;
                            haloCol = juce::Colour(0xff38bdf8).withAlpha(0.26f);
                            borderW = 1.9f;
                        } else {
                            fillCol = juce::Colour(0xff282336);
                            borderCol = juce::Colour(0xff453e5c);
                            glyphCol = juce::Colour(0xfff4f4f5);
                        }
                        break;
                }

                if (!enabled) {
                    fillCol = fillCol.withAlpha(0.42f);
                    borderCol = borderCol.withAlpha(0.35f);
                    glyphCol = AppTheme::textMuted.withAlpha(0.38f);
                } else if (shouldDrawButtonAsDown) {
                    fillCol = fillCol.darker(0.20f);
                } else if (shouldDrawButtonAsHighlighted) {
                    fillCol = fillCol.brighter(0.18f);
                    borderCol = borderCol.brighter(0.22f);
                }

                if (enabled && !haloCol.isTransparent()) {
                    g.setColour(haloCol);
                    g.fillEllipse(circle.expanded(2.0f));
                }

                g.setColour(fillCol);
                g.fillEllipse(circle);

                g.setColour(borderCol);
                g.drawEllipse(circle.reduced(0.5f), borderW);

                iconColour = glyphCol;
                iconH = std::min(22.0f, diameter * 0.37f);
            }
        }

        const float cx = iconCenterX;
        const float cy = fullBounds.getCentreY();
        const float halfH = iconH * 0.5f;
        const float s = iconH / 14.0f;

        g.setColour(iconColour);

        switch (iconType_) {
            case IconType::BackToStart: {
                // Counter-clockwise restart circular arrow (back to start)
                const float r = halfH * 0.86f;
                const float startAng = -juce::MathConstants<float>::pi * 0.30f; // ~10 o'clock (upper-left)
                const float endAng = juce::MathConstants<float>::pi * 1.32f;    // ~8 o'clock (292 deg sweep)
                juce::Path arc;
                arc.addCentredArc(cx, cy, r, r, 0.0f, startAng, endAng, true);
                g.strokePath(arc, juce::PathStrokeType(1.9f * s, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

                // Exact counter-clockwise arrowhead at startAng along unit tangent (-cos, -sin) & normal (sin, -cos)
                const float px = cx + r * std::sin(startAng);
                const float py = cy - r * std::cos(startAng);
                const float tx = -std::cos(startAng);
                const float ty = -std::sin(startAng);
                const float nx = std::sin(startAng);
                const float ny = -std::cos(startAng);
                const float tipX = px + tx * (1.6f * s);
                const float tipY = py + ty * (1.6f * s);
                const float baseX = px - tx * (2.8f * s);
                const float baseY = py - ty * (2.8f * s);
                const float wing = 2.9f * s;
                juce::Path head;
                head.addTriangle(tipX, tipY,
                                 baseX + nx * wing, baseY + ny * wing,
                                 baseX - nx * wing, baseY - ny * wing);
                g.fillPath(head);
                break;
            }
            case IconType::Play: {
                const float triW = iconH * 0.88f;
                const float x0 = cx - triW * 0.42f;
                const float x1 = x0 + triW;
                juce::Path p;
                p.addTriangle(x0, cy - halfH, x0, cy + halfH, x1, cy);
                g.fillPath(p.createPathWithRoundedCorners(1.5f * s));
                break;
            }
            case IconType::Pause: {
                const float barW = 4.0f * s;
                const float gap = 4.5f * s;
                g.fillRoundedRectangle(cx - gap * 0.5f - barW, cy - halfH, barW, iconH, 1.2f * s);
                g.fillRoundedRectangle(cx + gap * 0.5f, cy - halfH, barW, iconH, 1.2f * s);
                break;
            }
            case IconType::Stop: {
                const float sq = iconH * 0.88f;
                g.fillRoundedRectangle(cx - sq * 0.5f, cy - sq * 0.5f, sq, sq, 2.0f * s);
                break;
            }
            case IconType::FadeOut: {
                // Descending 4-bar fade-out ramp icon (tall left -> short right)
                const float totalW = iconH * 1.15f;
                const float gap = 2.0f * s;
                const float barW = (totalW - gap * 3.0f) * 0.25f;
                const float startX = cx - totalW * 0.5f;
                const float bottomY = cy + halfH;
                const float heights[4] = { iconH, iconH * 0.72f, iconH * 0.45f, iconH * 0.20f };
                for (int i = 0; i < 4; ++i) {
                    const float h = std::max(2.0f * s, heights[i]);
                    g.fillRoundedRectangle(startX + static_cast<float>(i) * (barW + gap),
                                           bottomY - h,
                                           barW,
                                           h,
                                           1.0f * s);
                }
                break;
            }
            case IconType::Repeat: {
                // Classic rounded loop icon: top arrow pointing right, bottom arrow pointing left
                const float halfW = iconH * 0.62f;
                const float yTop = cy - halfH * 0.62f;
                const float yBot = cy + halfH * 0.62f;
                const float xLeft = cx - halfW;
                const float xRight = cx + halfW;
                const float r = 3.0f * s;
                const float ah = 3.4f * s;

                juce::Path topArc;
                topArc.startNewSubPath(xLeft, cy - 0.5f * s);
                topArc.lineTo(xLeft, yTop + r);
                topArc.quadraticTo(xLeft, yTop, xLeft + r, yTop);
                topArc.lineTo(xRight - ah * 0.6f, yTop);
                g.strokePath(topArc, juce::PathStrokeType(1.85f * s, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

                juce::Path topHead;
                topHead.addTriangle(xRight - ah, yTop - ah * 0.8f,
                                    xRight - ah, yTop + ah * 0.8f,
                                    xRight + 1.0f * s, yTop);
                g.fillPath(topHead);

                juce::Path botArc;
                botArc.startNewSubPath(xRight, cy + 0.5f * s);
                botArc.lineTo(xRight, yBot - r);
                botArc.quadraticTo(xRight, yBot, xRight - r, yBot);
                botArc.lineTo(xLeft + ah * 0.6f, yBot);
                g.strokePath(botArc, juce::PathStrokeType(1.85f * s, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

                juce::Path botHead;
                botHead.addTriangle(xLeft + ah, yBot - ah * 0.8f,
                                    xLeft + ah, yBot + ah * 0.8f,
                                    xLeft - 1.0f * s, yBot);
                g.fillPath(botHead);
                break;
            }
            case IconType::GoToClick: {
                // Classic metronome body + swinging pendulum arm
                const float topW = iconH * 0.34f;
                const float botW = iconH * 0.86f;
                const float yTop = cy - halfH * 0.92f;
                const float yBot = cy + halfH * 0.92f;
                juce::Path body;
                body.startNewSubPath(cx - topW * 0.5f, yTop);
                body.lineTo(cx + topW * 0.5f, yTop);
                body.lineTo(cx + botW * 0.5f, yBot);
                body.lineTo(cx - botW * 0.5f, yBot);
                body.closeSubPath();
                g.strokePath(body, juce::PathStrokeType(1.55f * s, juce::PathStrokeType::mitered, juce::PathStrokeType::rounded));
                // Pendulum arm angled up-right from bottom-center
                const float armX0 = cx;
                const float armY0 = yBot - 1.5f * s;
                const float armX1 = cx + botW * 0.46f;
                const float armY1 = yTop + 1.2f * s;
                g.drawLine(armX0, armY0, armX1, armY1, 1.7f * s);
                // Small weight dot on pendulum
                const float dotX = armX0 + (armX1 - armX0) * 0.64f;
                const float dotY = armY0 + (armY1 - armY0) * 0.64f;
                g.fillEllipse(dotX - 1.8f * s, dotY - 1.8f * s, 3.6f * s, 3.6f * s);
                break;
            }
            case IconType::Previous: {
                const float barW = 2.8f * s;
                const float triW = iconH * 0.72f;
                const float sep = 1.5f * s;
                const float totalW = barW + sep + triW;
                const float leftX = cx - totalW * 0.5f;
                g.fillRoundedRectangle(leftX, cy - halfH, barW, iconH, 1.0f * s);
                const float triLeft = leftX + barW + sep;
                juce::Path p;
                p.addTriangle(triLeft, cy, triLeft + triW, cy - halfH, triLeft + triW, cy + halfH);
                g.fillPath(p.createPathWithRoundedCorners(1.2f * s));
                break;
            }
            case IconType::SkipBack: {
                const float triW = iconH * 0.62f;
                const float overlap = 1.0f * s;
                const float totalW = triW * 2.0f - overlap;
                const float leftX = cx - totalW * 0.5f;
                juce::Path p1;
                p1.addTriangle(leftX, cy, leftX + triW, cy - halfH, leftX + triW, cy + halfH);
                g.fillPath(p1.createPathWithRoundedCorners(1.0f * s));
                const float secondX = leftX + triW - overlap;
                juce::Path p2;
                p2.addTriangle(secondX, cy, secondX + triW, cy - halfH, secondX + triW, cy + halfH);
                g.fillPath(p2.createPathWithRoundedCorners(1.0f * s));
                break;
            }
            case IconType::SkipForward: {
                const float triW = iconH * 0.62f;
                const float overlap = 1.0f * s;
                const float totalW = triW * 2.0f - overlap;
                const float leftX = cx - totalW * 0.5f;
                juce::Path p1;
                p1.addTriangle(leftX, cy - halfH, leftX, cy + halfH, leftX + triW, cy);
                g.fillPath(p1.createPathWithRoundedCorners(1.0f * s));
                const float secondX = leftX + triW - overlap;
                juce::Path p2;
                p2.addTriangle(secondX, cy - halfH, secondX, cy + halfH, secondX + triW, cy);
                g.fillPath(p2.createPathWithRoundedCorners(1.0f * s));
                break;
            }
            case IconType::Next: {
                const float barW = 2.8f * s;
                const float triW = iconH * 0.72f;
                const float sep = 1.5f * s;
                const float totalW = triW + sep + barW;
                const float leftX = cx - totalW * 0.5f;
                juce::Path p;
                p.addTriangle(leftX, cy - halfH, leftX, cy + halfH, leftX + triW, cy);
                g.fillPath(p.createPathWithRoundedCorners(1.2f * s));
                g.fillRoundedRectangle(leftX + triW + sep, cy - halfH, barW, iconH, 1.0f * s);
                break;
            }
        }
    }

private:
    IconType iconType_;
    juce::Colour baseColour_;
    bool activeHighlight_ = false;
    VisualStyle visualStyle_ = VisualStyle::DockedRect;
    juce::String pillLabel_;
};

class TransportComponent::CrossfadeBarsStepper : public juce::Component,
                                                 public juce::SettableTooltipClient {
public:
    std::function<void(int)> onValueChanged;

    CrossfadeBarsStepper() {
        setRepaintsOnMouseActivity(true);
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
    }

    void setValue(int v) {
        int clamped = clampCrossfadeBars(v);
        if (value_ != clamped) {
            value_ = clamped;
            repaint();
        }
    }

    int getValue() const { return value_; }

    void paint(juce::Graphics& g) override {
        auto bounds = getLocalBounds().toFloat().reduced(1.0f);
        const float cornerR = 5.0f;
        const juce::Colour sky(0xff38bdf8);
        const bool hovered = isMouseOver(true);

        g.setColour(sky.withAlpha(hovered ? 0.22f : 0.16f));
        g.fillRoundedRectangle(bounds, cornerR);

        const float arrowColW = 16.0f;
        const float splitX = bounds.getRight() - arrowColW;
        const float midY = bounds.getCentreY();

        // Arrow half hover / press fills (clipped to rounded bounds)
        juce::Rectangle<float> upRect(splitX, bounds.getY(), arrowColW, midY - bounds.getY());
        juce::Rectangle<float> downRect(splitX, midY, arrowColW, bounds.getBottom() - midY);

        {
            juce::Graphics::ScopedSaveState state(g);
            juce::Path clip;
            clip.addRoundedRectangle(bounds, cornerR);
            g.reduceClipRegion(clip);
            if (hoverZone_ == 1 && value_ < 4) {
                g.setColour(sky.withAlpha(pressedZone_ == 1 ? 0.38f : 0.24f));
                g.fillRect(upRect);
            } else if (hoverZone_ == -1 && value_ > 1) {
                g.setColour(sky.withAlpha(pressedZone_ == -1 ? 0.38f : 0.24f));
                g.fillRect(downRect);
            }
        }

        // Dividers & outer border
        g.setColour(sky.withAlpha(0.45f));
        g.drawVerticalLine(static_cast<int>(std::round(splitX)), bounds.getY() + 1.0f, bounds.getBottom() - 1.0f);
        g.drawHorizontalLine(static_cast<int>(std::round(midY)), splitX, bounds.getRight() - 1.0f);
        g.setColour(sky.withAlpha(hovered ? 0.95f : 0.75f));
        g.drawRoundedRectangle(bounds, cornerR, 1.15f);

        // Solid "BARS" tag block on the left (matching NOTE & AT END badge style)
        const juce::Font tagFont(juce::FontOptions(9.5f, juce::Font::bold));
        const float tagW = std::ceil(juce::GlyphArrangement::getStringWidth(tagFont, "BARS")) + 9.0f;
        auto tagRect = bounds.reduced(4.0f, 4.0f).removeFromLeft(tagW);
        g.setColour(sky);
        g.fillRoundedRectangle(tagRect, 3.5f);
        g.setFont(tagFont);
        g.setColour(AppTheme::bgDark);
        g.drawText("BARS", tagRect, juce::Justification::centred, false);

        // Numeric value
        const float valLeft = tagRect.getRight() + 2.0f;
        juce::Rectangle<float> valRect(valLeft, bounds.getY(), std::max(1.0f, splitX - valLeft), bounds.getHeight());
        g.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::bold)));
        g.setColour(sky.brighter(0.28f));
        g.drawText(juce::String(value_), valRect, juce::Justification::centred, false);

        // Tiny crisp up/down triangles
        const float triW = 3.2f;
        const float triH = 2.4f;
        {
            const float cx = upRect.getCentreX();
            const float cy = upRect.getCentreY() + 0.5f;
            juce::Path upTri;
            upTri.addTriangle(cx, cy - triH, cx - triW, cy + triH * 0.8f, cx + triW, cy + triH * 0.8f);
            g.setColour(value_ < 4 ? sky.brighter(0.25f) : sky.withAlpha(0.28f));
            g.fillPath(upTri);
        }
        {
            const float cx = downRect.getCentreX();
            const float cy = downRect.getCentreY() - 0.5f;
            juce::Path downTri;
            downTri.addTriangle(cx, cy + triH, cx - triW, cy - triH * 0.8f, cx + triW, cy - triH * 0.8f);
            g.setColour(value_ > 1 ? sky.brighter(0.25f) : sky.withAlpha(0.28f));
            g.fillPath(downTri);
        }
    }

    void mouseMove(const juce::MouseEvent& e) override {
        updateHoverZone(e.position);
    }

    void mouseExit(const juce::MouseEvent&) override {
        hoverZone_ = 0;
        pressedZone_ = 0;
        repaint();
    }

    void mouseDown(const juce::MouseEvent& e) override {
        updateHoverZone(e.position);
        const int zone = (e.position.y < getHeight() * 0.5f) ? 1 : -1;
        pressedZone_ = zone;
        stepBy(zone);
        repaint();
    }

    void mouseUp(const juce::MouseEvent&) override {
        pressedZone_ = 0;
        repaint();
    }

    void mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails& wheel) override {
        if (wheel.deltaY > 0.0f) stepBy(1);
        else if (wheel.deltaY < 0.0f) stepBy(-1);
    }

private:
    int value_ = 1;
    int hoverZone_ = 0;   // +1 = up, -1 = down, 0 = none
    int pressedZone_ = 0;

    void updateHoverZone(juce::Point<float> pos) {
        const float splitX = static_cast<float>(getWidth()) - 16.5f;
        int nextZone = 0;
        if (pos.x >= splitX) {
            nextZone = (pos.y < static_cast<float>(getHeight()) * 0.5f) ? 1 : -1;
        }
        if (nextZone != hoverZone_) {
            hoverZone_ = nextZone;
            repaint();
        }
    }

    void stepBy(int delta) {
        int next = clampCrossfadeBars(value_ + delta);
        if (next != value_) {
            value_ = next;
            repaint();
            if (onValueChanged) onValueChanged(value_);
        }
    }
};

class TransportComponent::SideDrawerTabButton : public juce::Button {
public:
    SideDrawerTabButton(juce::String verticalLabel,
                        juce::Colour accentColour,
                        juce::Colour statusDotColour,
                        juce::String expandTooltip,
                        juce::String collapseTooltip)
        : juce::Button(verticalLabel),
          verticalLabel_(std::move(verticalLabel)),
          accentColour_(accentColour),
          statusDotColour_(statusDotColour),
          expandTooltip_(std::move(expandTooltip)),
          collapseTooltip_(std::move(collapseTooltip)) {
        setWantsKeyboardFocus(false);
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
        updateTooltip();
    }

    void setExpanded(bool expanded) {
        if (expanded_ != expanded) {
            expanded_ = expanded;
            updateTooltip();
            repaint();
        }
    }

    void setStatusDotActive(bool active) {
        if (statusDotActive_ != active) {
            statusDotActive_ = active;
            repaint();
        }
    }

    void setStatusDotColour(juce::Colour colour) {
        if (statusDotColour_ != colour) {
            statusDotColour_ = colour;
            repaint();
        }
    }

    void setLiveActiveGlow(bool active) {
        if (liveActiveGlow_ != active) {
            liveActiveGlow_ = active;
            repaint();
        }
    }

    void paintButton(juce::Graphics& g, bool highlighted, bool down) override {
        const float w = static_cast<float>(getWidth());
        const float h = static_cast<float>(getHeight());
        if (w <= 2.0f || h <= 2.0f) return;

        // Left-rounded attached tab shape (flat on right edge to attach seamlessly to the
        // right wall when collapsed, or to the left border of the open drawer when expanded)
        const juce::Rectangle<float> r(0.5f, 0.5f, w - 0.5f, h - 1.0f);
        const float rad = std::min(7.0f, std::min(r.getWidth() * 0.45f, r.getHeight() * 0.25f));

        auto makeLeftRoundedPath = [&](bool closeRight) {
            juce::Path p;
            p.startNewSubPath(r.getRight(), r.getY());
            p.lineTo(r.getX() + rad, r.getY());
            p.quadraticTo(r.getX(), r.getY(), r.getX(), r.getY() + rad);
            p.lineTo(r.getX(), r.getBottom() - rad);
            p.quadraticTo(r.getX(), r.getBottom(), r.getX() + rad, r.getBottom());
            p.lineTo(r.getRight(), r.getBottom());
            if (closeRight) p.closeSubPath();
            return p;
        };

        auto fillPath = makeLeftRoundedPath(true);
        auto strokePath = makeLeftRoundedPath(false);
        const juce::Colour accent = accentColour_;

        if (expanded_) {
            juce::Colour baseBg(0xFF131620);
            if (down) baseBg = baseBg.darker(0.08f);
            else if (highlighted) baseBg = baseBg.brighter(0.08f);

            g.setColour(baseBg);
            g.fillPath(fillPath);

            juce::ColourGradient wash(accent.withAlpha(highlighted ? 0.24f : 0.16f), r.getX(), 0.0f,
                                      accent.withAlpha(0.04f), r.getRight(), 0.0f, false);
            g.setGradientFill(wash);
            g.fillPath(fillPath);

            // Crisp left accent bar clipped to rounded left corners
            {
                juce::Graphics::ScopedSaveState state(g);
                g.reduceClipRegion(fillPath);
                g.setColour(accent);
                g.fillRect(r.getX(), r.getY(), 3.0f, r.getHeight());
            }

            g.setColour(AppTheme::borderCol.interpolatedWith(accent, highlighted ? 0.72f : 0.52f));
            g.strokePath(strokePath, juce::PathStrokeType(1.0f));
        } else {
            juce::Colour bg = AppTheme::headerBg.brighter(0.08f);
            if (liveActiveGlow_) {
                bg = bg.interpolatedWith(accent, 0.22f);
            }
            if (down) bg = AppTheme::pageBgLive.darker(0.06f);
            else if (highlighted) bg = bg.interpolatedWith(AppTheme::pageBgLive, 0.55f).interpolatedWith(accent, 0.16f);

            g.setColour(bg);
            g.fillPath(fillPath);

            {
                juce::Graphics::ScopedSaveState state(g);
                g.reduceClipRegion(fillPath);
                g.setColour(accent.withAlpha((liveActiveGlow_ || highlighted) ? 0.95f : 0.55f));
                g.fillRect(r.getX(), r.getY(), liveActiveGlow_ ? 3.0f : 2.5f, r.getHeight());
            }

            g.setColour(AppTheme::borderCol.interpolatedWith(accent, (liveActiveGlow_ || highlighted) ? 0.65f : 0.28f));
            g.strokePath(strokePath, juce::PathStrokeType(1.0f));
        }

        const juce::Colour fg = (expanded_ || highlighted || liveActiveGlow_)
                                    ? AppTheme::textLight
                                    : AppTheme::textLight.withAlpha(0.82f);
        const float cx = r.getCentreX() + 1.0f;

        // Crisp chevron indicator near top (pointing left '<' to expand, right '>' to collapse)
        const float chevY = (h >= 62.0f) ? (r.getY() + 10.5f) : r.getCentreY();
        const float chevW = 3.2f;
        const float chevH = 4.2f;
        juce::Path chev;
        if (expanded_) {
            chev.startNewSubPath(cx - chevW * 0.6f, chevY - chevH);
            chev.lineTo(cx + chevW * 0.7f, chevY);
            chev.lineTo(cx - chevW * 0.6f, chevY + chevH);
        } else {
            chev.startNewSubPath(cx + chevW * 0.6f, chevY - chevH);
            chev.lineTo(cx - chevW * 0.7f, chevY);
            chev.lineTo(cx + chevW * 0.6f, chevY + chevH);
        }
        g.setColour(fg);
        g.strokePath(chev, juce::PathStrokeType(1.7f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

        // Vertical rotated label when tall enough
        if (h >= 62.0f) {
            const float labelCy = r.getCentreY() + 3.0f;
            juce::Graphics::ScopedSaveState state(g);
            g.addTransform(juce::AffineTransform::rotation(-juce::MathConstants<float>::halfPi, cx, labelCy));
            g.setFont(juce::FontOptions(h < 76.0f ? 9.5f : 10.0f, juce::Font::bold));
            g.setColour(fg);
            g.drawText(verticalLabel_,
                       juce::Rectangle<float>(cx - 32.0f, labelCy - 8.0f, 64.0f, 16.0f).toNearestInt(),
                       juce::Justification::centred,
                       false);
        }

        // Status dot at bottom (e.g. chord sheet attached, pad active, or live signal/clip on Meters)
        if (statusDotActive_ && h >= 72.0f && (!expanded_ || liveActiveGlow_)) {
            const float dotR = liveActiveGlow_ ? 3.0f : 2.4f;
            const float dotY = r.getBottom() - (h < 86.0f ? 7.5f : 10.0f);
            if (liveActiveGlow_) {
                g.setColour(statusDotColour_.withAlpha(0.32f));
                g.fillEllipse(cx - dotR - 2.0f, dotY - dotR - 2.0f, (dotR + 2.0f) * 2.0f, (dotR + 2.0f) * 2.0f);
            }
            g.setColour(statusDotColour_);
            g.fillEllipse(cx - dotR, dotY - dotR, dotR * 2.0f, dotR * 2.0f);
        }
    }

private:
    juce::String verticalLabel_;
    juce::Colour accentColour_;
    juce::Colour statusDotColour_;
    juce::String expandTooltip_;
    juce::String collapseTooltip_;
    bool expanded_ = false;
    bool statusDotActive_ = false;
    bool liveActiveGlow_ = false;

    void updateTooltip() {
        setTooltip(expanded_ ? collapseTooltip_ : expandTooltip_);
    }
};

class TransportComponent::MdNotePillButton : public juce::Button {
public:
    MdNotePillButton() : juce::Button("Set Note") {
        setWantsKeyboardFocus(false);
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
        setTooltip("Add a set-specific note for this song");
    }

    void setNoteText(const std::string& note) {
        if (rawNote_ == note) return;
        rawNote_ = note;
        // Collapse multi-line note into a clean single-line summary for the title-bar pill
        juce::String s = juce::String::fromUTF8(rawNote_.c_str()).trim();
        singleLineSummary_ = s.replace("\r\n", "\n")
                              .replace("\r", "\n")
                              .replace("\n", juce::String::fromUTF8(" \xC2\xB7 "));
        while (singleLineSummary_.contains("  ")) {
            singleLineSummary_ = singleLineSummary_.replace("  ", " ");
        }
        if (singleLineSummary_.isNotEmpty()) {
            setTooltip(s + "\n\nClick to view or edit set note");
        } else {
            setTooltip("Add a set-specific note for this song");
        }
        repaint();
    }

    bool hasNote() const { return singleLineSummary_.isNotEmpty(); }

    int getPreferredWidth(int maxWidth) const {
        if (!hasNote()) {
            return std::min(maxWidth, 74);
        }
        const juce::Font textFont(juce::FontOptions(12.0f, juce::Font::plain));
        const float textW = juce::GlyphArrangement::getStringWidth(textFont, singleLineSummary_);
        // 40px NOTE badge + 10px left/right padding + 8px gap + 18px right edit indicator
        const int desired = static_cast<int>(std::ceil(textW)) + 84;
        return std::clamp(desired, std::min(maxWidth, 148), std::max(74, maxWidth));
    }

    void paintButton(juce::Graphics& g, bool isHovered, bool isDown) override {
        auto r = getLocalBounds().toFloat().reduced(0.5f, 0.5f);
        if (!hasNote()) {
            const juce::Colour bg = isDown ? AppTheme::bgPanel.brighter(0.18f)
                                           : (isHovered ? AppTheme::bgPanel.brighter(0.10f) : AppTheme::bgPanel.withAlpha(0.75f));
            g.setColour(bg);
            g.fillRoundedRectangle(r, 6.0f);
            g.setColour(isHovered ? AppTheme::warningAmber.withAlpha(0.65f) : AppTheme::borderCol);
            g.drawRoundedRectangle(r, 6.0f, 1.0f);
            g.setFont(juce::FontOptions(11.5f, juce::Font::bold));
            g.setColour(isHovered ? AppTheme::warningAmber.brighter(0.25f) : AppTheme::textMuted);
            g.drawText("+ Note", r, juce::Justification::centred, false);
            return;
        }

        const float bgAlpha = isDown ? 0.28f : (isHovered ? 0.21f : 0.14f);
        g.setColour(AppTheme::warningAmber.withAlpha(bgAlpha));
        g.fillRoundedRectangle(r, 6.0f);
        g.setColour(AppTheme::warningAmber.withAlpha(isHovered ? 0.92f : 0.65f));
        g.drawRoundedRectangle(r, 6.0f, isHovered ? 1.25f : 1.0f);

        auto inner = r.reduced(6.0f, 3.0f);
        auto tagRect = inner.removeFromLeft(38.0f);
        g.setColour(AppTheme::warningAmber);
        g.fillRoundedRectangle(tagRect.reduced(0.0f, 1.0f), 3.5f);
        g.setFont(juce::FontOptions(9.5f, juce::Font::bold));
        g.setColour(AppTheme::bgDark);
        g.drawText("NOTE", tagRect, juce::Justification::centred, false);

        inner.removeFromLeft(7.0f);

        // Subtle right chevron/edit affordance
        auto rightHint = inner.removeFromRight(14.0f);
        g.setFont(juce::FontOptions(11.0f, juce::Font::bold));
        g.setColour(AppTheme::warningAmber.withAlpha(isHovered ? 1.0f : 0.65f));
        g.drawText(juce::String::fromUTF8("\xE2\x80\xA6"), rightHint, juce::Justification::centred, false);

        g.setFont(juce::FontOptions(12.0f, juce::Font::plain));
        g.setColour(AppTheme::textLight);
        g.drawText(singleLineSummary_, inner.toNearestInt(), juce::Justification::centredLeft, true);
    }

private:
    std::string rawNote_;
    juce::String singleLineSummary_;
};


} // namespace tracks
