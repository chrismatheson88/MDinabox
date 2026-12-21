#include "TransportComponent.h"
#include "../../Common/AppTheme.h"
#include "../../Services/ChordProService.h"
#include <algorithm>
#include <cmath>

namespace tracks {

namespace {

std::vector<juce::String> computeShortTrackLabels(const std::vector<SongTrack>& tracks) {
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

void populateChannelCombo(juce::ComboBox& box, int numChannels) {
    int count = std::max(1, numChannels);
    box.clear(juce::dontSendNotification);
    for (int ch = 1; ch <= count; ++ch) {
        box.addItem("Ch " + juce::String(ch), ch);
    }
}

void populateTrackChannelCombo(juce::ComboBox& box, int numDeviceChannels, bool isStereoTrack) {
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

float linearToSliderDb(float linear) {
    if (linear <= 0.001f) return -30.0f;
    return std::clamp(20.0f * std::log10(linear), -30.0f, 6.0f);
}

float sliderDbToLinear(float db) {
    return (db <= -30.0f) ? 0.0f : std::pow(10.0f, db / 20.0f);
}

void styleMuteSoloButtons(juce::TextButton& muteBtn,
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

void selectOrAddComboText(juce::ComboBox& box, const std::string& value) {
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

} // namespace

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

namespace {

class SetNotePopoverContent : public juce::Component, private juce::Timer {
public:
    SetNotePopoverContent(const std::string& initialSetNote,
                          const std::string& libraryNote,
                          std::function<void(const std::string&)> onCommit)
        : libraryNote_(libraryNote),
          lastCommitted_(initialSetNote),
          onCommit_(std::move(onCommit)) {
        setSize(410, 226);

        titleLabel_.setText("SET NOTE", juce::dontSendNotification);
        titleLabel_.setFont(juce::FontOptions(12.0f, juce::Font::bold));
        titleLabel_.setColour(juce::Label::textColourId, AppTheme::warningAmber.brighter(0.2f));
        titleLabel_.setBorderSize(juce::BorderSize<int>(0));
        addAndMakeVisible(titleLabel_);

        hintLabel_.setText("Set-specific (Song Library note stays untouched)", juce::dontSendNotification);
        hintLabel_.setFont(juce::FontOptions(10.5f, juce::Font::plain));
        hintLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
        hintLabel_.setJustificationType(juce::Justification::centredRight);
        hintLabel_.setBorderSize(juce::BorderSize<int>(0));
        addAndMakeVisible(hintLabel_);

        editor_.setMultiLine(true, true);
        editor_.setReturnKeyStartsNewLine(true);
        editor_.setScrollbarsShown(true);
        editor_.setFont(juce::FontOptions(13.5f, juce::Font::plain));
        editor_.setColour(juce::TextEditor::backgroundColourId, AppTheme::bgInput);
        editor_.setColour(juce::TextEditor::textColourId, AppTheme::textLight);
        editor_.setColour(juce::TextEditor::outlineColourId, AppTheme::borderCol);
        editor_.setColour(juce::TextEditor::focusedOutlineColourId, AppTheme::warningAmber);
        editor_.setTextToShowWhenEmpty("Add performance notes for this set (e.g. Acoustic starts solo, big build into Bridge 2)...",
                                       AppTheme::textMuted.withAlpha(0.75f));
        editor_.setText(juce::String::fromUTF8(initialSetNote.c_str()), false);
        editor_.onTextChange = [this]() {
            dirty_ = true;
            updateButtonStates();
            startTimer(180);
        };
        addAndMakeVisible(editor_);

        clearBtn_.setButtonText("Clear");
        clearBtn_.setTooltip("Remove note from this set only");
        clearBtn_.onClick = [this]() {
            editor_.setText("", false);
            dirty_ = true;
            flushCommit();
            updateButtonStates();
        };
        addAndMakeVisible(clearBtn_);

        resetToSongBtn_.setButtonText("Reset to Song Note");
        resetToSongBtn_.setTooltip("Restore this song's default note from Song Library");
        resetToSongBtn_.onClick = [this]() {
            editor_.setText(juce::String::fromUTF8(libraryNote_.c_str()), false);
            dirty_ = true;
            flushCommit();
            updateButtonStates();
        };
        addAndMakeVisible(resetToSongBtn_);

        doneBtn_.setButtonText("Done");
        doneBtn_.setColour(juce::TextButton::buttonColourId, AppTheme::primaryBlue);
        doneBtn_.onClick = [this]() {
            flushCommit();
            if (auto* box = findParentComponentOfClass<juce::CallOutBox>()) {
                box->dismiss();
            }
        };
        addAndMakeVisible(doneBtn_);

        updateButtonStates();
        juce::MessageManager::callAsync([safe = juce::Component::SafePointer<SetNotePopoverContent>(this)]() {
            if (safe != nullptr) {
                safe->editor_.grabKeyboardFocus();
                safe->editor_.moveCaretToEnd();
            }
        });
    }

    ~SetNotePopoverContent() override {
        stopTimer();
        flushCommit();
    }

    void paint(juce::Graphics& g) override {
        g.fillAll(AppTheme::bgDark);
    }

    void resized() override {
        auto r = getLocalBounds().reduced(12, 10);
        auto header = r.removeFromTop(20);
        titleLabel_.setBounds(header.removeFromLeft(84));
        hintLabel_.setBounds(header);

        r.removeFromTop(6);
        auto footer = r.removeFromBottom(28);
        clearBtn_.setBounds(footer.removeFromLeft(66));
        footer.removeFromLeft(6);
        resetToSongBtn_.setBounds(footer.removeFromLeft(138));
        doneBtn_.setBounds(footer.removeFromRight(68));

        r.removeFromBottom(8);
        editor_.setBounds(r);
    }

private:
    void timerCallback() override {
        stopTimer();
        flushCommit();
    }

    void flushCommit() {
        if (!dirty_) return;
        dirty_ = false;
        const std::string text = editor_.getText().toStdString();
        if (text != lastCommitted_) {
            lastCommitted_ = text;
            if (onCommit_) {
                onCommit_(text);
            }
        }
    }

    void updateButtonStates() {
        const std::string cur = editor_.getText().toStdString();
        clearBtn_.setEnabled(!cur.empty());
        resetToSongBtn_.setEnabled(cur != libraryNote_);
    }

    std::string libraryNote_;
    std::string lastCommitted_;
    std::function<void(const std::string&)> onCommit_;
    bool dirty_ = false;

    juce::Label titleLabel_;
    juce::Label hintLabel_;
    juce::TextEditor editor_;
    juce::TextButton clearBtn_;
    juce::TextButton resetToSongBtn_;
    juce::TextButton doneBtn_;
};

} // namespace

TransportComponent::TransportComponent(AudioEngine& audioEngine)
    : audioEngine_(audioEngine),
      ambientPadPanel_(audioEngine),
      sleepAssertion_(audioEngine.isAudioDeviceOpen()) {
    setOpaque(true);

    // Back to Start button (shown only in "Just click" arrangement, to the left of Previous Song)
    backToStartButton_ = std::make_unique<TransportIconButton>("Back to Start", TransportIconButton::IconType::BackToStart, AppTheme::bgPanel);
    backToStartButton_->setEnabled(false);
    backToStartButton_->onClick = [this]() {
        audioEngine_.toggleClickRestart();
    };
    addChildComponent(backToStartButton_.get());

    // Previous song button
    prevSongButton_ = std::make_unique<TransportIconButton>("Previous Song", TransportIconButton::IconType::Previous, AppTheme::bgPanel);
    prevSongButton_->setEnabled(false);
    prevSongButton_->onClick = [this]() {
        if (onPreviousSongClicked) onPreviousSongClicked();
    };
    addChildComponent(prevSongButton_.get());

    // Skip back section/bar button (queues previous section in Section mode, or jumps back 1 bar in Bar mode)
    skipBackButton_ = std::make_unique<TransportIconButton>("Skip Back Section", TransportIconButton::IconType::SkipBack, AppTheme::bgPanel);
    skipBackButton_->setEnabled(false);
    skipBackButton_->onClick = [this]() {
        if (isBarScrubMode()) {
            audioEngine_.stepBar(-1);
        } else {
            audioEngine_.skipSection(-1);
        }
    };
    addAndMakeVisible(skipBackButton_.get());

    // Play/Pause button
    playPauseButton_ = std::make_unique<TransportIconButton>("Play", TransportIconButton::IconType::Play, AppTheme::primaryBlue);
    playPauseButton_->onClick = [this]() {
        if (!audioEngine_.isPlaying()) {
            if (onPlayClicked) onPlayClicked();
        } else if (audioEngine_.isPaused()) {
            if (onPlayClicked) onPlayClicked(); // Resume
        } else {
            if (onPauseClicked) onPauseClicked();
        }
    };
    addAndMakeVisible(playPauseButton_.get());

    // Stop button
    stopButton_ = std::make_unique<TransportIconButton>("Stop", TransportIconButton::IconType::Stop, AppTheme::bgPanel);
    stopButton_->onClick = [this]() {
        if (onStopClicked) onStopClicked();
    };
    addAndMakeVisible(stopButton_.get());

    // Fade-Out Stop button (smooth 4-second raised-cosine fade-out; click again for immediate stop)
    fadeOutButton_ = std::make_unique<TransportIconButton>("Fade Out & Stop (4s)", TransportIconButton::IconType::FadeOut, AppTheme::bgPanel);
    fadeOutButton_->setPillLabel("Fade Out");
    fadeOutButton_->setEnabled(false);
    fadeOutButton_->onClick = [this]() {
        audioEngine_.fadeOutAndStop(4.0);
    };
    addAndMakeVisible(fadeOutButton_.get());

    // Repeat current section button (with tracks) / Click Loop toggle (without tracks)
    repeatSectionButton_ = std::make_unique<TransportIconButton>("Repeat / Loop", TransportIconButton::IconType::Repeat, AppTheme::bgPanel);
    repeatSectionButton_->setPillLabel("Loop");
    repeatSectionButton_->setEnabled(false);
    repeatSectionButton_->onClick = [this]() {
        if (audioEngine_.isStructuredTimelineMode()) {
            audioEngine_.toggleRepeatCurrentSection();
        } else {
            audioEngine_.toggleClickLoop();
        }
    };
    addAndMakeVisible(repeatSectionButton_.get());

    // Go to Click button (fades backing tracks out, announces "Reverting to click loop", switches to Click Loop at barline with no count-in)
    goToClickButton_ = std::make_unique<TransportIconButton>("Go to Click", TransportIconButton::IconType::GoToClick, AppTheme::bgPanel);
    goToClickButton_->setPillLabel("Go to Click");
    goToClickButton_->setEnabled(false);
    goToClickButton_->onClick = [this]() {
        audioEngine_.toggleGoToClick();
    };
    addAndMakeVisible(goToClickButton_.get());

    // Skip forward section/bar button (queues next section in Section mode, or jumps forward 1 bar in Bar mode)
    skipForwardButton_ = std::make_unique<TransportIconButton>("Skip Forward Section", TransportIconButton::IconType::SkipForward, AppTheme::bgPanel);
    skipForwardButton_->setEnabled(false);
    skipForwardButton_->onClick = [this]() {
        if (isBarScrubMode()) {
            audioEngine_.stepBar(1);
        } else {
            audioEngine_.skipSection(1);
        }
    };
    addAndMakeVisible(skipForwardButton_.get());

    // Next song button
    nextSongButton_ = std::make_unique<TransportIconButton>("Next Song", TransportIconButton::IconType::Next, AppTheme::bgPanel);
    nextSongButton_->setEnabled(false);
    nextSongButton_->onClick = [this]() {
        if (onNextSongClicked) onNextSongClicked();
    };
    addChildComponent(nextSongButton_.get());

    // Song end transition dropdown (shown in Tier 2 of right Transport Deck in ExpandedPanel)
    transitionBox_.addItem("Stay in current song", 1);
    transitionBox_.addItem("Cue next song", 2);
    transitionBox_.addItem("Autoplay next song", 3);
    transitionBox_.addItem("Crossfade", 4);
    transitionBox_.setSelectedId(2, juce::dontSendNotification);
    transitionBox_.getProperties().set("lightBluePill", true);
    transitionBox_.getProperties().set("pillTag", "AT END");
    transitionBox_.setColour(juce::ComboBox::textColourId, juce::Colour(0xff38bdf8).brighter(0.28f));
    transitionBox_.setTooltip("Song end transition");
    transitionBox_.onChange = [this]() {
        int id = transitionBox_.getSelectedId();
        if (id >= 1 && id <= 4) {
            auto mode = clampTransitionMode(id - 1);
            resized();
            repaint();
            if (onTransitionChanged) {
                onTransitionChanged(mode, currentCrossfadeBars_);
            }
        }
    };
    addChildComponent(transitionBox_);

    crossfadeBarsStepper_ = std::make_unique<CrossfadeBarsStepper>();
    crossfadeBarsStepper_->setValue(1);
    crossfadeBarsStepper_->setTooltip("Bars to crossfade (1-4)");
    crossfadeBarsStepper_->onValueChanged = [this](int bars) {
        currentCrossfadeBars_ = clampCrossfadeBars(bars);
        if (onTransitionChanged && transitionBox_.getSelectedId() == 4) {
            onTransitionChanged(SongTransitionMode::Crossfade, currentCrossfadeBars_);
        }
    };
    addChildComponent(crossfadeBarsStepper_.get());

    // Docked bar header label ("CURRENT LIVE SET")
    dockedHeaderLabel_.setFont(juce::Font(juce::FontOptions(10.5f, juce::Font::bold)));
    dockedHeaderLabel_.setColour(juce::Label::textColourId, AppTheme::tabLiveAccent.brighter(0.32f));
    dockedHeaderLabel_.setJustificationType(juce::Justification::centredLeft);
    dockedHeaderLabel_.setBorderSize(juce::BorderSize<int>(0));
    addChildComponent(dockedHeaderLabel_);

    // Song info labels
    songTitleLabel_.setFont(juce::Font(juce::FontOptions(15.0f, juce::Font::bold)));
    songTitleLabel_.setColour(juce::Label::textColourId, AppTheme::textLight);
    songTitleLabel_.setText("No Song Selected", juce::dontSendNotification);
    addAndMakeVisible(songTitleLabel_);

    songArtistLabel_.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::plain)));
    songArtistLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
    songArtistLabel_.setText("Select a song from Live set", juce::dontSendNotification);
    addAndMakeVisible(songArtistLabel_);

    resetToDefaultsButton_.setWantsKeyboardFocus(false);
    resetToDefaultsButton_.setEnabled(false);
    resetToDefaultsButton_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel);
    resetToDefaultsButton_.setColour(juce::TextButton::textColourOffId, AppTheme::textMuted);
    resetToDefaultsButton_.setTooltip("Song is already at its Library defaults");
    resetToDefaultsButton_.onClick = [this]() {
        if (onResetToDefaultsClicked) {
            onResetToDefaultsClicked();
        }
    };
    addChildComponent(resetToDefaultsButton_);

    saveToLibraryButton_.setWantsKeyboardFocus(false);
    saveToLibraryButton_.setEnabled(false);
    saveToLibraryButton_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel);
    saveToLibraryButton_.setColour(juce::TextButton::textColourOffId, AppTheme::textMuted);
    saveToLibraryButton_.setTooltip("No unsaved Live changes for this song");
    saveToLibraryButton_.onClick = [this]() {
        if (onSaveChangesToLibraryClicked) {
            onSaveChangesToLibraryClicked();
        }
    };
    addChildComponent(saveToLibraryButton_);

    // Editable BPM / Key / Time Signature controls
    tempoDownButton_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel);
    tempoDownButton_.setTooltip("Decrease tempo by 1 BPM");
    tempoDownButton_.onClick = [this]() { nudgeTempo(-1); };
    addChildComponent(tempoDownButton_);

    tempoEditor_.setFont(juce::Font(juce::FontOptions(11.5f, juce::Font::bold)));
    tempoEditor_.setJustification(juce::Justification::centred);
    tempoEditor_.setInputRestrictions(3, "0123456789");
    tempoEditor_.setText("120", false);
    tempoEditor_.onTextChange = [this]() { commitTempoEditor(false); };
    tempoEditor_.onReturnKey = [this]() {
        commitTempoEditor(true);
        unfocusAllComponents();
    };
    tempoEditor_.onFocusLost = [this]() { commitTempoEditor(true); };
    addAndMakeVisible(tempoEditor_);

    tempoUpButton_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel);
    tempoUpButton_.setTooltip("Increase tempo by 1 BPM");
    tempoUpButton_.onClick = [this]() { nudgeTempo(1); };
    addChildComponent(tempoUpButton_);

    bpmSuffixLabel_.setFont(juce::Font(juce::FontOptions(11.0f, juce::Font::bold)));
    bpmSuffixLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
    bpmSuffixLabel_.setJustificationType(juce::Justification::centredLeft);
    addAndMakeVisible(bpmSuffixLabel_);

    tapTempoButton_.setWantsKeyboardFocus(false);
    tapTempoButton_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel);
    tapTempoButton_.setColour(juce::TextButton::textColourOffId, AppTheme::textLight);
    tapTempoButton_.setTooltip("Tap repeatedly to set tempo");
    tapTempoButton_.onClick = [this]() { handleTapTempo(); };
    addChildComponent(tapTempoButton_);

    keyPrefixLabel_.setFont(juce::Font(juce::FontOptions(11.0f, juce::Font::bold)));
    keyPrefixLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
    keyPrefixLabel_.setJustificationType(juce::Justification::centredRight);
    addChildComponent(keyPrefixLabel_);

    populateKeyBoxOptions(false, "");
    keyBox_.setSelectedId(1, juce::dontSendNotification);
    keyBox_.onChange = [this]() {
        std::string newKey = keyBox_.getText().toStdString();
        if (!newKey.empty() && newKey != currentKey_) {
            currentKey_ = newKey;
            liveChordPanel_.setTargetKey(currentKey_);
            ambientPadPanel_.setSongKey(currentKey_);
            if (isUsingTracks()) {
                arrangementTargetKey_ = newKey;
                applyCurrentKeyPitchShift();
            }
            notifySongParamsChanged();
        }
    };
    addAndMakeVisible(keyBox_);

    const char* sigs[] = { "4/4", "3/4", "6/8", "12/8", "2/4", "5/4", "7/8" };
    int sid = 1;
    for (const char* s : sigs) {
        timeSigBox_.addItem(s, sid++);
    }
    timeSigBox_.setSelectedId(1, juce::dontSendNotification);
    timeSigBox_.onChange = [this]() {
        std::string newSig = timeSigBox_.getText().toStdString();
        if (!newSig.empty() && newSig != currentTimeSig_) {
            currentTimeSig_ = newSig;
            audioEngine_.setTimeSignature(currentTimeSig_);
            notifySongParamsChanged();
        }
    };
    addAndMakeVisible(timeSigBox_);

    timeSigLockOverlay_ = std::make_unique<TimeSigLockOverlay>();
    addChildComponent(timeSigLockOverlay_.get());

    audioEngine_.setUseTracks(false);
    audioEngine_.setClickLoopMode(true);
    arrangementBox_.setTextWhenNothingSelected("No arrangement");
    arrangementBox_.setTextWhenNoChoicesAvailable("No arrangement");
    arrangementBox_.setTooltip("Arrangement - selects sections (for cues & timed autoscroll), optional audio stems, tempo, key, and time signature");
    arrangementBox_.setEnabled(false);
    arrangementBox_.onChange = [this]() {
        const int idx = arrangementBox_.getSelectedId() - 1;
        if (idx >= 0 && idx < static_cast<int>(currentArrangements_.size())) {
            const auto& arr = currentArrangements_[static_cast<size_t>(idx)];
            activeArrangementId_ = arr.id;
            const bool arrHasTracks = !arr.tracks.empty();
            if (selectedPlaybackMode_ == PlaybackMode::Tracks && !arrHasTracks) {
                selectedPlaybackMode_ = PlaybackMode::JustGuide;
            }
            syncPlaybackModeBoxOptions(true, arrHasTracks);
            audioEngine_.setClickLoopMode(selectedPlaybackMode_ == PlaybackMode::ClickLoop);
            audioEngine_.setUseTracks(selectedPlaybackMode_ == PlaybackMode::Tracks && arrHasTracks);
            if (arr.id.has_value() && onArrangementChanged) {
                onArrangementChanged(arr.id);
            } else {
                applyActiveModeSettings();
                updateTrackStripsEnabled();
                resized();
                repaint();
            }
        }
    };
    addAndMakeVisible(arrangementBox_);

    editArrangementButton_.setWantsKeyboardFocus(false);
    editArrangementButton_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel);
    editArrangementButton_.setTooltip("Edit this arrangement (sections, click subdivisions, tempo & meter, beat grid, tracks)");
    editArrangementButton_.setEnabled(false);
    editArrangementButton_.onClick = [this]() {
        if (onEditArrangementClicked && lastSongId_.has_value() && !currentArrangements_.empty()) {
            onEditArrangementClicked(lastSongId_, activeArrangementId_);
        }
    };
    addChildComponent(editArrangementButton_);

    playbackModeBox_.addItem("Click Loop", 1);
    playbackModeBox_.addItem("Guide", 2);
    playbackModeBox_.addItem("Tracks", 3);
    playbackModeBox_.setWantsKeyboardFocus(false);
    playbackModeBox_.setTooltip("Playback Mode - Click Loop (continuous click only), Guide (uses arrangement cues without loading audio files), or Tracks (full backing stems & cues)");
    syncPlaybackModeBoxOptions(false, false);
    playbackModeBox_.onChange = [this]() {
        const int selId = playbackModeBox_.getSelectedId();
        PlaybackMode requested = PlaybackMode::ClickLoop;
        if (selId == 2) requested = PlaybackMode::JustGuide;
        else if (selId == 3) requested = PlaybackMode::Tracks;

        bool activeArrHasTracks = false;
        if (activeArrangementId_.has_value()) {
            for (const auto& arr : currentArrangements_) {
                if (arr.id.has_value() && *arr.id == *activeArrangementId_) {
                    activeArrHasTracks = !arr.tracks.empty();
                    break;
                }
            }
        }
        if (currentArrangements_.empty()) {
            requested = PlaybackMode::ClickLoop;
        } else if (requested == PlaybackMode::Tracks && !activeArrHasTracks) {
            requested = PlaybackMode::JustGuide;
        }
        selectedPlaybackMode_ = requested;
        syncPlaybackModeBoxOptions(!currentArrangements_.empty(), activeArrHasTracks);

        audioEngine_.setClickLoopMode(selectedPlaybackMode_ == PlaybackMode::ClickLoop);
        audioEngine_.setUseTracks(selectedPlaybackMode_ == PlaybackMode::Tracks && activeArrHasTracks);
        if (onPlaybackModeChanged) {
            onPlaybackModeChanged(selectedPlaybackMode_);
        } else {
            applyActiveModeSettings();
            updateTrackStripsEnabled();
            resized();
            repaint();
        }
    };
    addAndMakeVisible(playbackModeBox_);

    chordSheetBox_.setWantsKeyboardFocus(false);
    chordSheetBox_.setTextWhenNothingSelected("No chord sheet");
    chordSheetBox_.setTextWhenNoChoicesAvailable("No chord sheet");
    chordSheetBox_.setTooltip("Chord Sheet - choose which ChordPro chart to display and print for this song (independent of arrangement)");
    chordSheetBox_.onChange = [this]() {
        const int idx = chordSheetBox_.getSelectedId() - 1;
        if (idx >= 0 && idx < static_cast<int>(currentChordSheets_.size())) {
            const auto& sheet = currentChordSheets_[static_cast<size_t>(idx)];
            activeChordSheetId_ = sheet.id;
            if (onChordSheetChanged) {
                onChordSheetChanged(sheet.id);
            }
        }
    };
    addChildComponent(chordSheetBox_);

    padAutoStartButton_.setWantsKeyboardFocus(false);
    padAutoStartButton_.setMouseCursor(juce::MouseCursor::PointingHandCursor);
    padAutoStartButton_.onClick = [this]() {
        const bool nextAuto = !audioEngine_.isAmbientPadAutoStart();
        setPadAutoStart(nextAuto, true);
        if (nextAuto && audioEngine_.isPlaying() && !audioEngine_.isPaused()) {
            ambientPadPanel_.setPadEnabled(true, true);
        }
    };
    updatePadAutoStartButtonUi();
    addChildComponent(padAutoStartButton_);

    accentToggle_.setToggleState(true, juce::dontSendNotification);
    accentToggle_.setTooltip("Accent the downbeat at the start of each bar (uncheck for even clicks on every beat)");
    accentToggle_.onClick = [this]() {
        audioEngine_.setClickAccentEnabled(accentToggle_.getToggleState());
        notifyClickSubdivisionsChanged();
    };
    addAndMakeVisible(accentToggle_);

    eighthsToggle_.setToggleState(false, juce::dontSendNotification);
    eighthsToggle_.onClick = [this]() {
        const bool e8 = eighthsToggle_.getToggleState();
        const bool e16 = sixteenthsToggle_.getToggleState();
        const bool liveOverride = audioEngine_.isPlaying() && audioEngine_.hasSectionSubdivisionAutomation();
        audioEngine_.setClickSubdivisions(e8, e16, liveOverride);
        if (!liveOverride) {
            baseEighthsEnabled_ = e8;
            baseSixteenthsEnabled_ = e16;
            notifyClickSubdivisionsChanged();
        }
        updateSubdivisionFaderVisibility();
        resized();
        repaint();
    };
    addAndMakeVisible(eighthsToggle_);

    sixteenthsToggle_.setToggleState(false, juce::dontSendNotification);
    sixteenthsToggle_.onClick = [this]() {
        const bool e8 = eighthsToggle_.getToggleState();
        const bool e16 = sixteenthsToggle_.getToggleState();
        const bool liveOverride = audioEngine_.isPlaying() && audioEngine_.hasSectionSubdivisionAutomation();
        audioEngine_.setClickSubdivisions(e8, e16, liveOverride);
        if (!liveOverride) {
            baseEighthsEnabled_ = e8;
            baseSixteenthsEnabled_ = e16;
            notifyClickSubdivisionsChanged();
        }
        updateSubdivisionFaderVisibility();
        resized();
        repaint();
    };
    addAndMakeVisible(sixteenthsToggle_);

    // Sliders
    auto setupSlider = [this](juce::Slider& s, juce::Label& l, bool initiallyVisible = true) {
        s.setSliderStyle(juce::Slider::LinearHorizontal);
        s.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
        s.setTextValueSuffix(" dB");
        s.setScrollWheelEnabled(false);
        s.setColour(juce::Slider::textBoxTextColourId, AppTheme::textMuted);
        s.setColour(juce::Slider::textBoxBackgroundColourId, juce::Colours::transparentBlack);
        s.setColour(juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
        s.setRange(-30.0, 6.0, 0.5);
        s.setDoubleClickReturnValue(true, 0.0);
        s.setValue(0.0);
        if (initiallyVisible) addAndMakeVisible(s);
        else addChildComponent(s);

        l.setFont(juce::Font(juce::FontOptions(10.0f, juce::Font::plain)));
        l.setColour(juce::Label::textColourId, AppTheme::textMuted);
        l.setJustificationType(juce::Justification::centredLeft);
        l.setMinimumHorizontalScale(0.7f);
        if (initiallyVisible) addAndMakeVisible(l);
        else addChildComponent(l);
    };

    setupSlider(masterSlider_, masterLabel_);
    masterSlider_.onValueChange = [this]() {
        float db = static_cast<float>(masterSlider_.getValue());
        float linear = (db <= -30.0f) ? 0.0f : std::pow(10.0f, db / 20.0f);
        if (onMasterGainChanged) onMasterGainChanged(linear);
    };

    setupSlider(clickSlider_, clickLabel_);
    clickSlider_.onValueChange = [this]() {
        applyMixerMuteAndSoloStates();
    };

    quarterClickSubLabel_.setFont(juce::Font(juce::FontOptions(9.5f, juce::Font::bold)));
    quarterClickSubLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted.brighter(0.25f));
    quarterClickSubLabel_.setJustificationType(juce::Justification::centred);
    quarterClickSubLabel_.setBorderSize(juce::BorderSize<int>(0));
    addChildComponent(quarterClickSubLabel_);

    clickMuteButton_.setWantsKeyboardFocus(false);
    clickMuteButton_.onClick = [this]() { toggleClickMute(); };
    addChildComponent(clickMuteButton_);

    clickSoloButton_.setWantsKeyboardFocus(false);
    clickSoloButton_.onClick = [this]() { toggleClickSolo(); };
    addChildComponent(clickSoloButton_);

    setupSlider(eighthClickSlider_, eighthClickLabel_, false);
    eighthClickSlider_.onValueChange = [this]() {
        float linear = sliderDbToLinear(static_cast<float>(eighthClickSlider_.getValue()));
        audioEngine_.setEighthClickGain(linear);
        notifyClickSubdivisionsChanged();
    };

    setupSlider(sixteenthClickSlider_, sixteenthClickLabel_, false);
    sixteenthClickSlider_.onValueChange = [this]() {
        float linear = sliderDbToLinear(static_cast<float>(sixteenthClickSlider_.getValue()));
        audioEngine_.setSixteenthClickGain(linear);
        notifyClickSubdivisionsChanged();
    };

    setupSlider(guideSlider_, guideLabel_);
    guideSlider_.onValueChange = [this]() {
        applyMixerMuteAndSoloStates();
    };

    guideMuteButton_.setWantsKeyboardFocus(false);
    guideMuteButton_.onClick = [this]() { toggleGuideMute(); };
    addChildComponent(guideMuteButton_);

    guideSoloButton_.setWantsKeyboardFocus(false);
    guideSoloButton_.onClick = [this]() { toggleGuideSolo(); };
    addChildComponent(guideSoloButton_);

    styleMuteSoloButtons(clickMuteButton_, clickSoloButton_, false, false, false);
    styleMuteSoloButtons(guideMuteButton_, guideSoloButton_, false, false, false);

    clearSoloBannerButton_.setWantsKeyboardFocus(false);
    clearSoloBannerButton_.setColour(juce::TextButton::buttonColourId, AppTheme::warningAmber.darker(0.10f));
    clearSoloBannerButton_.setColour(juce::TextButton::textColourOffId, juce::Colour(0xff111116));
    clearSoloBannerButton_.setColour(juce::TextButton::textColourOnId, juce::Colour(0xff111116));
    clearSoloBannerButton_.setTooltip("One or more mixer channels are soloed - click to clear all solos");
    clearSoloBannerButton_.onClick = [this]() { clearAllSolos(); };
    addChildComponent(clearSoloBannerButton_);

    lastDeviceChannelCount_ = std::max(1, audioEngine_.getCurrentOutputChannels());
    populateChannelCombo(clickChannelBox_, lastDeviceChannelCount_);
    clickChannelBox_.getProperties().set("hideDropdownArrow", true);
    clickChannelBox_.setJustificationType(juce::Justification::centred);
    clickChannelBox_.setSelectedId(std::clamp(audioEngine_.getClickChannel() + 1, 1, lastDeviceChannelCount_), juce::dontSendNotification);
    clickChannelBox_.onChange = [this]() {
        clickChannelBox_.resized();
        int ch = std::max(0, clickChannelBox_.getSelectedId() - 1);
        audioEngine_.setClickChannel(ch);
        if (onClickChannelChanged) onClickChannelChanged(ch);
    };
    addChildComponent(clickChannelBox_);

    populateChannelCombo(guideChannelBox_, lastDeviceChannelCount_);
    guideChannelBox_.getProperties().set("hideDropdownArrow", true);
    guideChannelBox_.setJustificationType(juce::Justification::centred);
    guideChannelBox_.setSelectedId(std::clamp(audioEngine_.getGuideChannel() + 1, 1, lastDeviceChannelCount_), juce::dontSendNotification);
    guideChannelBox_.onChange = [this]() {
        guideChannelBox_.resized();
        int ch = std::max(0, guideChannelBox_.getSelectedId() - 1);
        audioEngine_.setGuideChannel(ch);
        if (onGuideChannelChanged) onGuideChannelChanged(ch);
    };
    addChildComponent(guideChannelBox_);

    trackStripsViewport_.setScrollBarsShown(false, true);
    trackStripsViewport_.setScrollBarThickness(8);
    trackStripsContainer_ = std::make_unique<juce::Component>();
    trackStripsViewport_.setViewedComponent(trackStripsContainer_.get(), false);
    addChildComponent(trackStripsViewport_);

    beatPlayhead_.onSectionClicked = [this](int sectionIdx) {
        audioEngine_.selectOrQueueSection(sectionIdx);
    };
    beatPlayhead_.onBarClicked = [this](int audioBarZeroIdx, bool fromDrag) {
        audioEngine_.selectOrJumpToBar(audioBarZeroIdx, !fromDrag);
    };
    beatPlayhead_.onScrubGranularityChanged = [this](BeatPlayheadComponent::ScrubGranularity) {
        timerCallback();
    };
    addAndMakeVisible(beatPlayhead_);
    addAndMakeVisible(outputMeter_);

    liveChordPanel_.onDisplayModeChanged = [this](LiveChordDisplayMode mode) {
        if (onLiveChordDisplayModeChanged) {
            onLiveChordDisplayModeChanged(mode);
        }
    };
    liveChordPanel_.onDisplayedSectionChanged = [this]() {
        if (layoutMode_ == LayoutMode::ExpandedPanel && audioEngine_.isClickLoopMode()) {
            refreshNowNextBanner();
        }
    };
    addChildComponent(liveChordPanel_);

    ambientPadPanel_.onSettingsChanged = [this]() {
        if (onAmbientPadSettingsChanged) {
            onAmbientPadSettingsChanged();
        }
    };
    ambientPadPanel_.onPadStateChanged = [this](bool enabled) {
        if (padsToggleTab_) {
            padsToggleTab_->setLiveActiveGlow(enabled);
            padsToggleTab_->setStatusDotActive(audioEngine_.isAmbientPadAudible());
        }
        if (enabled && currentTimerHz_ != 30) {
            currentTimerHz_ = 30;
            startTimerHz(30);
        }
    };
    addChildComponent(ambientPadPanel_);

    lyricsToggleTab_ = std::make_unique<SideDrawerTabButton>(
        "LYRICS",
        AppTheme::tabLiveAccent,
        AppTheme::accentGreen,
        "Expand Lyrics & Chords panel",
        "Collapse Lyrics & Chords panel");
    lyricsToggleTab_->setExpanded(activeRightDrawer_ == RightDrawerTab::Lyrics);
    lyricsToggleTab_->onClick = [this]() {
        setActiveRightDrawer(activeRightDrawer_ == RightDrawerTab::Lyrics ? RightDrawerTab::None : RightDrawerTab::Lyrics, true);
    };
    addChildComponent(lyricsToggleTab_.get());

    padsToggleTab_ = std::make_unique<SideDrawerTabButton>(
        "PADS",
        AmbientPadPanelComponent::kPadAccent,
        AmbientPadPanelComponent::kPadAccent,
        "Expand Ambient Pads panel",
        "Collapse Ambient Pads panel");
    padsToggleTab_->setExpanded(activeRightDrawer_ == RightDrawerTab::Pads);
    padsToggleTab_->onClick = [this]() {
        setActiveRightDrawer(activeRightDrawer_ == RightDrawerTab::Pads ? RightDrawerTab::None : RightDrawerTab::Pads, true);
    };
    addChildComponent(padsToggleTab_.get());

    metersToggleTab_ = std::make_unique<SideDrawerTabButton>(
        "METERS",
        AppTheme::accentGreen,
        AppTheme::accentGreen,
        "Expand Output Meters panel",
        "Collapse Output Meters panel");
    metersToggleTab_->setExpanded(activeRightDrawer_ == RightDrawerTab::Meters);
    metersToggleTab_->onClick = [this]() {
        setActiveRightDrawer(activeRightDrawer_ == RightDrawerTab::Meters ? RightDrawerTab::None : RightDrawerTab::Meters, true);
    };
    addChildComponent(metersToggleTab_.get());

    mdNotePill_ = std::make_unique<MdNotePillButton>();
    mdNotePill_->onClick = [this]() {
        openSetNotePopover();
    };
    addChildComponent(mdNotePill_.get());

    currentTimerHz_ = 10;
    startTimerHz(currentTimerHz_); // Adaptive timer: 30 Hz during playback/metering, 5 Hz when idle
}

TransportComponent::~TransportComponent() {
    stopTimer();
}

void TransportComponent::syncSetNotes(const std::string& setNote,
                                      const std::string& libraryNote,
                                      bool hasActiveSong) {
    currentSetNote_ = setNote;
    currentLibraryNote_ = libraryNote;
    hasActiveSongForNote_ = hasActiveSong;
    if (mdNotePill_) {
        mdNotePill_->setNoteText(currentSetNote_);
    }
    if (layoutMode_ == LayoutMode::ExpandedPanel) {
        resized();
    }
}

bool TransportComponent::isMdNotePillVisible() const {
    return mdNotePill_ && mdNotePill_->isVisible();
}

juce::Rectangle<int> TransportComponent::getMdNotePillBounds() const {
    return mdNotePill_ ? mdNotePill_->getBounds() : juce::Rectangle<int>{};
}

void TransportComponent::openSetNotePopover() {
    if (!hasActiveSongForNote_ || !mdNotePill_) return;
    juce::Component::SafePointer<TransportComponent> safeThis(this);
    auto content = std::make_unique<SetNotePopoverContent>(
        currentSetNote_,
        currentLibraryNote_,
        [safeThis](const std::string& updatedNote) {
            if (safeThis == nullptr) return;
            safeThis->currentSetNote_ = updatedNote;
            if (safeThis->mdNotePill_) {
                safeThis->mdNotePill_->setNoteText(updatedNote);
            }
            if (safeThis->layoutMode_ == LayoutMode::ExpandedPanel) {
                safeThis->resized();
            }
            if (safeThis->onSetNoteChanged) {
                safeThis->onSetNoteChanged(updatedNote);
            }
        });
    auto* topLevel = getTopLevelComponent();
    if (!topLevel) return;
    const auto screenRect = topLevel->getLocalArea(this, mdNotePill_->getBounds());
    juce::CallOutBox::launchAsynchronously(std::move(content), screenRect, topLevel);
}

void TransportComponent::setSongInfo(const std::string& title,
                                     const std::string& artist,
                                     int tempo,
                                     const std::string& key,
                                     const std::string& timeSignature) {
    songTitleLabel_.setText(title.empty() ? "No Song Selected" : title, juce::dontSendNotification);
    songArtistLabel_.setText(artist.empty() ? "-" : artist, juce::dontSendNotification);
    if (layoutMode_ == LayoutMode::ExpandedPanel) {
        resized();
    }

    currentTempo_ = std::clamp(tempo > 0 ? tempo : 120, 20, 300);
    currentKey_ = key.empty() ? "C" : key;
    currentTimeSig_ = timeSignature.empty() ? "4/4" : timeSignature;

    tempoEditor_.setText(juce::String(currentTempo_), false);

    auto selectOrAddComboItem = [](juce::ComboBox& box, const std::string& value) {
        juce::String target(value);
        for (int i = 0; i < box.getNumItems(); ++i) {
            if (box.getItemText(i) == target) {
                box.setSelectedItemIndex(i, juce::dontSendNotification);
                return;
            }
        }
        int newId = box.getNumItems() + 1;
        box.addItem(target, newId);
        box.setSelectedId(newId, juce::dontSendNotification);
    };

    selectOrAddComboItem(keyBox_, currentKey_);
    selectOrAddComboItem(timeSigBox_, currentTimeSig_);
    liveChordPanel_.setTargetKey(currentKey_);
    ambientPadPanel_.setSongKey(currentKey_);
}

int TransportComponent::getActiveOriginalTrackTempo() const {
    if (!currentArrangements_.empty()) {
        const SongArrangement* activeArr = nullptr;
        if (activeArrangementId_.has_value()) {
            for (const auto& arr : currentArrangements_) {
                if (arr.id.has_value() && *arr.id == *activeArrangementId_) {
                    activeArr = &arr;
                    break;
                }
            }
        }
        if (!activeArr) activeArr = &currentArrangements_.front();
        if (activeArr && activeArr->tempo > 0) {
            return std::clamp(activeArr->tempo, 20, 300);
        }
    }
    return std::clamp(clickOnlyTempo_ > 0 ? clickOnlyTempo_ : 120, 20, 300);
}

void TransportComponent::syncPlaybackModeBoxOptions(bool hasArrangement, bool arrangementHasTracks) {
    playbackModeBox_.setItemEnabled(1, true);
    playbackModeBox_.setItemEnabled(2, hasArrangement);
    playbackModeBox_.setItemEnabled(3, hasArrangement && arrangementHasTracks);
    playbackModeBox_.setEnabled(hasArrangement);

    int targetId = 1;
    if (hasArrangement) {
        if (selectedPlaybackMode_ == PlaybackMode::Tracks && arrangementHasTracks) {
            targetId = 3;
        } else if (selectedPlaybackMode_ == PlaybackMode::JustGuide ||
                   (selectedPlaybackMode_ == PlaybackMode::Tracks && !arrangementHasTracks)) {
            targetId = 2;
        }
    }
    playbackModeBox_.setSelectedId(targetId, juce::dontSendNotification);
}

bool TransportComponent::isPlaybackModeItemEnabled(PlaybackMode mode) const {
    const int itemId = (mode == PlaybackMode::Tracks) ? 3 : ((mode == PlaybackMode::JustGuide) ? 2 : 1);
    return playbackModeBox_.isItemEnabled(itemId);
}

bool TransportComponent::isEffectiveClickOnlyMode() const {
    return selectedPlaybackMode_ == PlaybackMode::ClickLoop || currentArrangements_.empty();
}

bool TransportComponent::isUsingTracks() const {
    if (selectedPlaybackMode_ != PlaybackMode::Tracks || currentArrangements_.empty()) return false;
    return !currentTracks_.empty() || audioEngine_.hasLoadedTracks();
}

std::pair<int, int> TransportComponent::getCurrentAllowedTempoRange() const {
    if (isUsingTracks()) {
        return getAllowedTrackTempoRange(getActiveOriginalTrackTempo());
    }
    return { 20, 300 };
}

void TransportComponent::updateTempoControlsUi() {
    const bool usingTracks = isUsingTracks();
    const auto [minBpm, maxBpm] = getCurrentAllowedTempoRange();
    tempoDownButton_.setEnabled(currentTempo_ > minBpm);
    tempoUpButton_.setEnabled(currentTempo_ < maxBpm);

    if (usingTracks) {
        const int origTempo = getActiveOriginalTrackTempo();
        const int delta = currentTempo_ - origTempo;
        const double pct = (origTempo > 0) ? (100.0 * static_cast<double>(currentTempo_) / static_cast<double>(origTempo)) : 100.0;
        juce::String rangeStr = " (allowed: " + juce::String(minBpm) + "-" + juce::String(maxBpm) + " BPM)";
        if (delta != 0) {
            juce::String sign = (delta > 0) ? "+" : "";
            tempoEditor_.setTooltip("Time-stretched " + sign + juce::String(delta) + " BPM (" +
                                    juce::String(pct, 1) + "%) from " + juce::String(origTempo) + " BPM" + rangeStr);
        } else {
            tempoEditor_.setTooltip("Original arrangement tempo: " + juce::String(origTempo) + " BPM" + rangeStr);
        }
        tempoDownButton_.setTooltip("Decrease tempo by 1 BPM (min " + juce::String(minBpm) + " BPM)");
        tempoUpButton_.setTooltip("Increase tempo by 1 BPM (max " + juce::String(maxBpm) + " BPM)");
    } else {
        tempoEditor_.setTooltip("Song Tempo (20-300 BPM)");
        tempoDownButton_.setTooltip("Decrease tempo by 1 BPM");
        tempoUpButton_.setTooltip("Increase tempo by 1 BPM");
    }
}

void TransportComponent::nudgeTempo(int delta) {
    const auto [minBpm, maxBpm] = getCurrentAllowedTempoRange();
    int nextTempo = std::clamp(currentTempo_ + delta, minBpm, maxBpm);
    if (nextTempo == currentTempo_) return;

    currentTempo_ = nextTempo;
    if (isUsingTracks()) {
        arrangementTargetTempo_ = currentTempo_;
    }
    tempoEditor_.setText(juce::String(currentTempo_), false);
    audioEngine_.setTempo(currentTempo_);
    updateTempoControlsUi();
    notifySongParamsChanged();
}

void TransportComponent::handleTapTempo() {
    const auto [minBpm, maxBpm] = getCurrentAllowedTempoRange();
    tapFlashTicks_ = 4;
    tapTempoButton_.setColour(juce::TextButton::buttonColourId, AppTheme::tabLiveAccent);
    tapTempoButton_.setColour(juce::TextButton::textColourOffId, juce::Colours::white);
    tapTempoButton_.repaint();

    auto tapped = tapTempoTracker_.tapNow(minBpm, maxBpm);
    if (!tapped.has_value()) {
        return;
    }

    const int nextTempo = *tapped;
    if (nextTempo == currentTempo_) {
        return;
    }

    currentTempo_ = nextTempo;
    if (isUsingTracks()) {
        arrangementTargetTempo_ = currentTempo_;
    }
    tempoEditor_.setText(juce::String(currentTempo_), false);
    audioEngine_.setTempo(currentTempo_);
    updateTempoControlsUi();
    notifySongParamsChanged();
}

void TransportComponent::nudgeKey(int deltaSemitones) {
    const int count = keyBox_.getNumItems();
    if (count <= 1 || deltaSemitones == 0) return;
    const int curIdx = keyBox_.getSelectedItemIndex();
    if (curIdx < 0) return;

    // When full 24-key list is populated (12 major [0..11], 12 minor [12..23]), stay within major/minor group
    int nextIdx = curIdx;
    if (count == 24) {
        const int base = (curIdx < 12) ? 0 : 12;
        const int local = ((curIdx - base + deltaSemitones) % 12 + 12) % 12;
        nextIdx = base + local;
    } else {
        nextIdx = ((curIdx + deltaSemitones) % count + count) % count;
    }
    if (nextIdx != curIdx) {
        keyBox_.setSelectedItemIndex(nextIdx, juce::sendNotificationSync);
    }
}

void TransportComponent::toggleJustClickMode() {
    if (currentArrangements_.empty()) {
        return;
    }
    bool activeArrHasTracks = false;
    if (activeArrangementId_.has_value()) {
        for (const auto& arr : currentArrangements_) {
            if (arr.id.has_value() && *arr.id == *activeArrangementId_) {
                activeArrHasTracks = !arr.tracks.empty();
                break;
            }
        }
    }
    const int nextId = (selectedPlaybackMode_ == PlaybackMode::ClickLoop)
                           ? (activeArrHasTracks ? 3 : 2)
                           : 1;
    playbackModeBox_.setSelectedId(nextId, juce::sendNotificationSync);
}

void TransportComponent::toggleEighthsClick() {
    eighthsToggle_.setToggleState(!eighthsToggle_.getToggleState(), juce::sendNotificationSync);
}

void TransportComponent::toggleSixteenthsClick() {
    sixteenthsToggle_.setToggleState(!sixteenthsToggle_.getToggleState(), juce::sendNotificationSync);
}

void TransportComponent::cycleTransitionMode() {
    const int curId = std::clamp(transitionBox_.getSelectedId(), 1, 4);
    const int nextId = (curId % 4) + 1;
    transitionBox_.setSelectedId(nextId, juce::sendNotificationSync);
}

void TransportComponent::setMasterVolumeNormalized(float norm01) {
    const double dbVal = -30.0 + std::clamp(static_cast<double>(norm01), 0.0, 1.0) * 36.0;
    masterSlider_.setValue(dbVal, juce::sendNotificationSync);
}

void TransportComponent::setClickVolumeNormalized(float norm01) {
    const double dbVal = -30.0 + std::clamp(static_cast<double>(norm01), 0.0, 1.0) * 36.0;
    clickSlider_.setValue(dbVal, juce::sendNotificationSync);
}

void TransportComponent::setGuideVolumeNormalized(float norm01) {
    const double dbVal = -30.0 + std::clamp(static_cast<double>(norm01), 0.0, 1.0) * 36.0;
    guideSlider_.setValue(dbVal, juce::sendNotificationSync);
}

void TransportComponent::setTrackVolumeNormalized(int trackIndex, float norm01) {
    if (trackIndex < 0 || trackIndex >= static_cast<int>(trackStrips_.size())) return;
    trackStrips_[static_cast<size_t>(trackIndex)]->setVolumeNormalized(norm01);
}

float TransportComponent::getMasterVolumeNormalized() const {
    return static_cast<float>(std::clamp((masterSlider_.getValue() + 30.0) / 36.0, 0.0, 1.0));
}

float TransportComponent::getClickVolumeNormalized() const {
    return static_cast<float>(std::clamp((clickSlider_.getValue() + 30.0) / 36.0, 0.0, 1.0));
}

float TransportComponent::getGuideVolumeNormalized() const {
    return static_cast<float>(std::clamp((guideSlider_.getValue() + 30.0) / 36.0, 0.0, 1.0));
}

void TransportComponent::commitTempoEditor(bool clampAndFormat) {
    auto text = tempoEditor_.getText().trim();
    int parsed = text.getIntValue();
    const auto [minBpm, maxBpm] = getCurrentAllowedTempoRange();
    const bool usingTracks = isUsingTracks();

    if (clampAndFormat) {
        if (text.isEmpty() || parsed <= 0) {
            tempoEditor_.setText(juce::String(currentTempo_), false);
            return;
        }
        int clamped = std::clamp(parsed, minBpm, maxBpm);
        tempoEditor_.setText(juce::String(clamped), false);
        if (clamped != currentTempo_) {
            currentTempo_ = clamped;
            if (usingTracks) {
                arrangementTargetTempo_ = currentTempo_;
            }
            audioEngine_.setTempo(currentTempo_);
            updateTempoControlsUi();
            notifySongParamsChanged();
        }
    } else if (parsed >= minBpm && parsed <= maxBpm && parsed != currentTempo_) {
        currentTempo_ = parsed;
        if (usingTracks) {
            arrangementTargetTempo_ = currentTempo_;
        }
        audioEngine_.setTempo(currentTempo_);
        updateTempoControlsUi();
        notifySongParamsChanged();
    }
}

void TransportComponent::notifySongParamsChanged() {
    if (!isUsingTracks()) {
        clickOnlyTempo_ = currentTempo_;
        clickOnlyKey_ = currentKey_;
        clickOnlyTimeSig_ = currentTimeSig_;
    }
    if (onSongParamsChanged) {
        onSongParamsChanged(lastSongId_, currentTempo_, currentKey_, currentTimeSig_);
    }
}

bool TransportComponent::activeArrangementHasMeterChanges() const {
    if (isEffectiveClickOnlyMode()) return false;
    if (audioEngine_.hasMeterChanges()) return true;
    if (currentArrangements_.empty()) return false;
    const SongArrangement* activeArr = nullptr;
    if (activeArrangementId_.has_value()) {
        for (const auto& arr : currentArrangements_) {
            if (arr.id.has_value() && *arr.id == *activeArrangementId_) {
                activeArr = &arr;
                break;
            }
        }
    }
    if (!activeArr) activeArr = &currentArrangements_.front();
    return activeArr && activeArr->hasMeterChanges();
}

void TransportComponent::updateSongParamEditorsEnabled() {
    const bool usingTracks = isUsingTracks();
    const bool meterLocked = activeArrangementHasMeterChanges();
    const bool timeSigReadOnly = usingTracks || meterLocked;

    tempoEditor_.setEnabled(true); // Tempo can be varied live (limited to +/-10 BPM when tracks are enabled)
    keyBox_.setEnabled(true);      // Key can be transposed live via real-time pitch shifting (Drums & FX excluded)
    timeSigBox_.setEnabled(!timeSigReadOnly);

    juce::String lockTitle = "Time Signature Locked";
    juce::String lockTip = "Time Signature";
    if (meterLocked) {
        lockTitle = "Meter Controlled by Arrangement";
        lockTip = "Time signature is read-only because this arrangement has programmed meter changes. "
                  "Edit meter changes in Song Library -> Edit Arrangement -> Tempo & Meter.";
    } else if (usingTracks) {
        lockTitle = "Locked to Backing Tracks";
        lockTip = "Time signature is read-only while backing tracks are active. "
                  "Switch USING to Click Loop to change it freely.";
    }
    timeSigBox_.setTooltip(lockTip);

    if (timeSigLockOverlay_) {
        timeSigLockOverlay_->setVisible(timeSigReadOnly);
        timeSigLockOverlay_->setLockMessage(lockTitle, lockTip);
        if (timeSigReadOnly) {
            timeSigLockOverlay_->setBounds(timeSigBox_.getBounds());
            timeSigLockOverlay_->toFront(false);
        }
    }

    updateTempoControlsUi();
}

void TransportComponent::applyCurrentKeyPitchShift() {
    const bool usingTracks = isUsingTracks();
    if (!usingTracks) {
        audioEngine_.setPitchSemitones(0);
        keyBox_.setTooltip("Song Key (click-only mode)");
        return;
    }

    std::string sourceKey;
    if (!currentArrangements_.empty()) {
        const SongArrangement* activeArr = nullptr;
        if (activeArrangementId_.has_value()) {
            for (const auto& arr : currentArrangements_) {
                if (arr.id.has_value() && *arr.id == *activeArrangementId_) {
                    activeArr = &arr;
                    break;
                }
            }
        }
        if (!activeArr) activeArr = &currentArrangements_.front();
        sourceKey = activeArr->key;
    }
    if (sourceKey.empty() && !currentTracks_.empty()) {
        sourceKey = currentTracks_[0].trackKey;
    }

    int semitones = sourceKey.empty() ? 0 : computeSemitoneShift(sourceKey, currentKey_);
    audioEngine_.setPitchSemitones(semitones);

    if (semitones != 0 && !sourceKey.empty()) {
        juce::String sign = (semitones > 0) ? "+" : "";
        keyBox_.setTooltip("Pitch shifted " + sign + juce::String(semitones) +
                           " semitones from " + juce::String(sourceKey) + " (Drums & FX excluded)");
    } else if (!sourceKey.empty()) {
        keyBox_.setTooltip("Original arrangement key: " + juce::String(sourceKey));
    } else {
        keyBox_.setTooltip("Song Key");
    }
}

void TransportComponent::populateKeyBoxOptions(bool filterByTrackKey, const std::string& trackSourceKey) {
    static const char* kMajorKeys[] = { "C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B" };
    static const char* kMinorKeys[] = { "Am", "Bbm", "Bm", "Cm", "C#m", "Dm", "Ebm", "Em", "Fm", "F#m", "Gm", "Abm" };

    keyBox_.clear(juce::dontSendNotification);
    int kid = 1;

    if (filterByTrackKey && !trackSourceKey.empty()) {
        if (isMinorKey(trackSourceKey)) {
            for (const char* k : kMinorKeys) {
                keyBox_.addItem(k, kid++);
            }
        } else {
            for (const char* k : kMajorKeys) {
                keyBox_.addItem(k, kid++);
            }
        }
    } else {
        for (const char* k : kMajorKeys) {
            keyBox_.addItem(k, kid++);
        }
        for (const char* k : kMinorKeys) {
            keyBox_.addItem(k, kid++);
        }
    }
}

void TransportComponent::applyActiveModeSettings() {
    const bool usingTracks = isUsingTracks();
    updateSongParamEditorsEnabled();

    const SongArrangement* selectedArr = nullptr;
    if (!currentArrangements_.empty()) {
        if (activeArrangementId_.has_value()) {
            for (const auto& arr : currentArrangements_) {
                if (arr.id.has_value() && *arr.id == *activeArrangementId_) {
                    selectedArr = &arr;
                    break;
                }
            }
        }
        if (!selectedArr) selectedArr = &currentArrangements_.front();
    }
    const bool isTracklessOrClickLoop = (selectedArr != nullptr && (selectedPlaybackMode_ != PlaybackMode::Tracks || selectedArr->tracks.empty()));
    const SongArrangement* activeArr = (usingTracks || isTracklessOrClickLoop) ? selectedArr : nullptr;

    std::string trackSourceKey;
    if (usingTracks) {
        if (activeArr && !activeArr->key.empty()) {
            trackSourceKey = activeArr->key;
        } else if (!currentTracks_.empty() && !currentTracks_[0].trackKey.empty()) {
            trackSourceKey = currentTracks_[0].trackKey;
        }
    }

    populateKeyBoxOptions(usingTracks, trackSourceKey);

    int targetTempo = clickOnlyTempo_;
    if (usingTracks) {
        const int origTempo = getActiveOriginalTrackTempo();
        audioEngine_.setOriginalTrackTempo(origTempo);
        targetTempo = (arrangementTargetTempo_ > 0)
                          ? clampTrackTempoForUi(arrangementTargetTempo_, origTempo)
                          : origTempo;
        arrangementTargetTempo_ = targetTempo;
    } else if (isTracklessOrClickLoop) {
        const int origTempo = (activeArr->tempo > 0) ? activeArr->tempo : clickOnlyTempo_;
        audioEngine_.setOriginalTrackTempo(origTempo);
        targetTempo = (arrangementTargetTempo_ > 0)
                          ? std::clamp(arrangementTargetTempo_, 20, 300)
                          : origTempo;
        arrangementTargetTempo_ = targetTempo;
    } else {
        audioEngine_.setOriginalTrackTempo(clickOnlyTempo_);
    }

    std::string targetKey = activeArr
                                ? (!arrangementTargetKey_.empty() ? arrangementTargetKey_
                                                                  : (activeArr->key.empty() ? "C" : activeArr->key))
                                : clickOnlyKey_;
    if (usingTracks && !trackSourceKey.empty() && !targetKey.empty() &&
        isMinorKey(targetKey) != isMinorKey(trackSourceKey)) {
        targetKey = trackSourceKey;
        arrangementTargetKey_ = trackSourceKey;
    }
    std::string targetSig = activeArr ? (activeArr->timeSignature.empty() ? "4/4" : activeArr->timeSignature) : clickOnlyTimeSig_;
    bool targetAccent = activeArr ? activeArr->clickAccent : clickOnlyAccent_;
    bool target8 = activeArr ? activeArr->clickEighths : clickOnlyEighths_;
    bool target16 = activeArr ? activeArr->clickSixteenths : clickOnlySixteenths_;
    float target8Gain = activeArr ? activeArr->clickEighthsGain : clickOnlyEighthsGain_;
    float target16Gain = activeArr ? activeArr->clickSixteenthsGain : clickOnlySixteenthsGain_;

    currentTempo_ = std::clamp(targetTempo > 0 ? targetTempo : 120, 20, 300);
    currentKey_ = targetKey.empty() ? "C" : targetKey;
    currentTimeSig_ = targetSig.empty() ? "4/4" : targetSig;

    tempoEditor_.setText(juce::String(currentTempo_), false);
    auto selectOrAdd = [](juce::ComboBox& box, const std::string& value) {
        juce::String target(value);
        for (int i = 0; i < box.getNumItems(); ++i) {
            if (box.getItemText(i) == target) {
                box.setSelectedItemIndex(i, juce::dontSendNotification);
                return;
            }
        }
        int newId = box.getNumItems() + 1;
        box.addItem(target, newId);
        box.setSelectedId(newId, juce::dontSendNotification);
    };
    selectOrAdd(keyBox_, currentKey_);
    selectOrAdd(timeSigBox_, currentTimeSig_);
    liveChordPanel_.setTargetKey(currentKey_);
    ambientPadPanel_.setSongKey(currentKey_);

    audioEngine_.setTempo(currentTempo_);
    audioEngine_.setTimeSignature(currentTimeSig_);
    applyCurrentKeyPitchShift();
    updateTempoControlsUi();

    accentToggle_.setToggleState(targetAccent, juce::dontSendNotification);
    baseEighthsEnabled_ = target8;
    baseSixteenthsEnabled_ = target16;
    eighthsToggle_.setToggleState(target8, juce::dontSendNotification);
    sixteenthsToggle_.setToggleState(target16, juce::dontSendNotification);
    eighthClickSlider_.setValue(linearToSliderDb(target8Gain), juce::dontSendNotification);
    sixteenthClickSlider_.setValue(linearToSliderDb(target16Gain), juce::dontSendNotification);
    audioEngine_.setClickAccentEnabled(targetAccent);
    audioEngine_.setClickSubdivisions(target8, target16);
    audioEngine_.setEighthClickGain(target8Gain);
    audioEngine_.setSixteenthClickGain(target16Gain);
    updateSubdivisionFaderVisibility();
}

void TransportComponent::syncArrangements(const std::vector<SongArrangement>& arrangements,
                                          std::optional<int64_t> activeArrangementId,
                                          PlaybackMode playbackMode,
                                          int clickOnlyTempo,
                                          const std::string& clickOnlyKey,
                                          const std::string& clickOnlyTimeSig,
                                          bool clickOnlyEighths,
                                          bool clickOnlySixteenths,
                                          float clickOnlyEighthsGain,
                                          float clickOnlySixteenthsGain,
                                          bool clickOnlyAccent) {
    currentArrangements_ = arrangements;
    activeArrangementId_ = activeArrangementId;
    arrangementTargetTempo_ = currentTempo_; // Preserves any setlist-overridden tempo passed via setSongInfo()
    arrangementTargetKey_ = currentKey_;     // Preserves any setlist-overridden transposed key passed via setSongInfo()
    clickOnlyTempo_ = (clickOnlyTempo > 0) ? clickOnlyTempo : 120;
    clickOnlyKey_ = clickOnlyKey.empty() ? "C" : clickOnlyKey;
    clickOnlyTimeSig_ = clickOnlyTimeSig.empty() ? "4/4" : clickOnlyTimeSig;
    clickOnlyAccent_ = clickOnlyAccent;
    clickOnlyEighths_ = clickOnlyEighths;
    clickOnlySixteenths_ = clickOnlySixteenths;
    clickOnlyEighthsGain_ = clickOnlyEighthsGain;
    clickOnlySixteenthsGain_ = clickOnlySixteenthsGain;

    arrangementBox_.clear(juce::dontSendNotification);
    int selectedIdx = 0;
    for (size_t i = 0; i < currentArrangements_.size(); ++i) {
        const auto& arr = currentArrangements_[i];
        arrangementBox_.addItem(arr.name.empty() ? "Main" : arr.name, static_cast<int>(i + 1));
        if (activeArrangementId_.has_value() && arr.id.has_value() && *arr.id == *activeArrangementId_) {
            selectedIdx = static_cast<int>(i);
        }
    }

    if (currentArrangements_.empty()) {
        arrangementBox_.setEnabled(false);
        editArrangementButton_.setEnabled(false);
        arrangementBox_.setSelectedId(0, juce::dontSendNotification);
        activeArrangementId_ = std::nullopt;
        selectedPlaybackMode_ = PlaybackMode::ClickLoop;
        syncPlaybackModeBoxOptions(false, false);
        audioEngine_.setClickLoopMode(true);
        audioEngine_.setUseTracks(false);
    } else {
        arrangementBox_.setEnabled(true);
        editArrangementButton_.setEnabled(true);
        arrangementBox_.setSelectedId(selectedIdx + 1, juce::dontSendNotification);
        const auto& selArr = currentArrangements_[static_cast<size_t>(selectedIdx)];
        activeArrangementId_ = selArr.id;
        const bool arrHasTracks = !selArr.tracks.empty();
        selectedPlaybackMode_ = (playbackMode == PlaybackMode::Tracks && !arrHasTracks)
                                    ? PlaybackMode::JustGuide
                                    : playbackMode;
        syncPlaybackModeBoxOptions(true, arrHasTracks);
        audioEngine_.setClickLoopMode(selectedPlaybackMode_ == PlaybackMode::ClickLoop);
        audioEngine_.setUseTracks(selectedPlaybackMode_ == PlaybackMode::Tracks && arrHasTracks);
    }

    lastSectionLeadingCount_ = audioEngine_.hasLeadingCountSection();
    lastSectionClickLoopMode_ = audioEngine_.isClickLoopMode();
    currentSectionSpans_ = lastSectionClickLoopMode_
                               ? buildClickLoopSectionSpans(currentSections_)
                               : buildSectionSpans(currentSections_, lastSectionLeadingCount_);
    applyActiveModeSettings();
    updateSongParamEditorsEnabled();
    updateTrackStripsEnabled();
    updateLiveChordPanelSection();
    resized();
    repaint();
}

void TransportComponent::refreshAvailableChannels(int numChannels) {
    int count = std::max(1, numChannels);
    const bool countChanged = (count != lastDeviceChannelCount_);
    lastDeviceChannelCount_ = count;

    populateChannelCombo(clickChannelBox_, count);
    clickChannelBox_.setSelectedId(std::clamp(audioEngine_.getClickChannel() + 1, 1, count), juce::dontSendNotification);

    populateChannelCombo(guideChannelBox_, count);
    guideChannelBox_.setSelectedId(std::clamp(audioEngine_.getGuideChannel() + 1, 1, count), juce::dontSendNotification);

    for (size_t i = 0; i < trackStrips_.size() && i < currentTracks_.size(); ++i) {
        trackStrips_[i]->updateChannelOptions(count,
                                              currentTracks_[i].outputChannel,
                                              currentTracks_[i].stereoOutput);
    }
    ambientPadPanel_.updateAvailableChannels(count);
    if (countChanged && layoutMode_ == LayoutMode::ExpandedPanel && activeRightDrawer_ == RightDrawerTab::Meters) {
        resized();
    }
}

void TransportComponent::syncClickSubdivisions(std::optional<int64_t> songId,
                                               bool enableEighths,
                                               bool enableSixteenths,
                                               float eighthsGain,
                                               float sixteenthsGain,
                                               bool enableAccent) {
    lastSongId_ = songId;
    accentToggle_.setToggleState(enableAccent, juce::dontSendNotification);
    baseEighthsEnabled_ = enableEighths;
    baseSixteenthsEnabled_ = enableSixteenths;
    eighthsToggle_.setToggleState(enableEighths, juce::dontSendNotification);
    sixteenthsToggle_.setToggleState(enableSixteenths, juce::dontSendNotification);
    eighthClickSlider_.setValue(linearToSliderDb(eighthsGain), juce::dontSendNotification);
    sixteenthClickSlider_.setValue(linearToSliderDb(sixteenthsGain), juce::dontSendNotification);

    audioEngine_.setClickAccentEnabled(enableAccent);
    audioEngine_.setClickSubdivisions(enableEighths, enableSixteenths);
    audioEngine_.setEighthClickGain(eighthsGain);
    audioEngine_.setSixteenthClickGain(sixteenthsGain);

    updateSubdivisionFaderVisibility();
    resized();
    repaint();
}

void TransportComponent::notifyClickSubdivisionsChanged() {
    const bool accent = accentToggle_.getToggleState();
    const bool e8 = eighthsToggle_.getToggleState();
    const bool e16 = sixteenthsToggle_.getToggleState();
    const float g8 = sliderDbToLinear(static_cast<float>(eighthClickSlider_.getValue()));
    const float g16 = sliderDbToLinear(static_cast<float>(sixteenthClickSlider_.getValue()));

    std::optional<int64_t> targetArrId;
    if (activeArrangementId_.has_value()) {
        targetArrId = activeArrangementId_;
        for (auto& arr : currentArrangements_) {
            if (arr.id.has_value() && *arr.id == *targetArrId) {
                arr.clickAccent = accent;
                arr.clickEighths = e8;
                arr.clickSixteenths = e16;
                arr.clickEighthsGain = g8;
                arr.clickSixteenthsGain = g16;
                break;
            }
        }
    } else {
        clickOnlyAccent_ = accent;
        clickOnlyEighths_ = e8;
        clickOnlySixteenths_ = e16;
        clickOnlyEighthsGain_ = g8;
        clickOnlySixteenthsGain_ = g16;
    }

    if (!lastSongId_.has_value() || !onSongClickSubdivisionsChanged) return;
    onSongClickSubdivisionsChanged(*lastSongId_, targetArrId, e8, e16, g8, g16, accent);
}

bool TransportComponent::anySectionUsesEighths() const {
    if (isEffectiveClickOnlyMode()) return false;
    for (const auto& sec : currentSections_) {
        if (sec.clickEighths == 1) return true;
    }
    return false;
}

bool TransportComponent::anySectionUsesSixteenths() const {
    if (isEffectiveClickOnlyMode()) return false;
    for (const auto& sec : currentSections_) {
        if (sec.clickSixteenths == 1) return true;
    }
    return false;
}

bool TransportComponent::shouldShowEighthsFader() const {
    return eighthsToggle_.getToggleState() || baseEighthsEnabled_ || anySectionUsesEighths();
}

bool TransportComponent::shouldShowSixteenthsFader() const {
    return sixteenthsToggle_.getToggleState() || baseSixteenthsEnabled_ || anySectionUsesSixteenths();
}

void TransportComponent::updateSubdivisionFaderVisibility() {
    const bool showEighths = shouldShowEighthsFader();
    const bool showSixteenths = shouldShowSixteenthsFader();
    quarterClickSubLabel_.setVisible(layoutMode_ == LayoutMode::ExpandedPanel);
    eighthClickSlider_.setVisible(showEighths);
    eighthClickLabel_.setVisible(showEighths);
    sixteenthClickSlider_.setVisible(showSixteenths);
    sixteenthClickLabel_.setVisible(showSixteenths);
}

void TransportComponent::syncClickAndGuideChannels(int clickChannel, int guideChannel) {
    int count = std::max(1, audioEngine_.getCurrentOutputChannels());
    if (count != lastDeviceChannelCount_) {
        refreshAvailableChannels(count);
    }
    clickChannelBox_.setSelectedId(std::clamp(clickChannel + 1, 1, count), juce::dontSendNotification);
    guideChannelBox_.setSelectedId(std::clamp(guideChannel + 1, 1, count), juce::dontSendNotification);
}

void TransportComponent::applyResolvedChannelRoutings(int numChannels,
                                                      int clickChannel,
                                                      int guideChannel,
                                                      const std::vector<std::pair<int, bool>>& trackRoutings) {
    const int count = std::max(1, numChannels);
    const bool countChanged = (count != lastDeviceChannelCount_);
    lastDeviceChannelCount_ = count;

    populateChannelCombo(clickChannelBox_, count);
    clickChannelBox_.setSelectedId(std::clamp(clickChannel + 1, 1, count), juce::dontSendNotification);

    populateChannelCombo(guideChannelBox_, count);
    guideChannelBox_.setSelectedId(std::clamp(guideChannel + 1, 1, count), juce::dontSendNotification);

    for (size_t i = 0; i < trackStrips_.size() && i < currentTracks_.size(); ++i) {
        if (i < trackRoutings.size()) {
            currentTracks_[i].outputChannel = trackRoutings[i].first;
            currentTracks_[i].stereoOutput = trackRoutings[i].second;
        }
        trackStrips_[i]->updateChannelOptions(count,
                                              currentTracks_[i].outputChannel,
                                              currentTracks_[i].stereoOutput,
                                              false);
    }
    ambientPadPanel_.updateAvailableChannels(count);
    if (countChanged && layoutMode_ == LayoutMode::ExpandedPanel && activeRightDrawer_ == RightDrawerTab::Meters) {
        resized();
    }
}

void TransportComponent::setClickChannelSelection(int channelZeroIdx, bool notify) {
    const int count = std::max(1, audioEngine_.getCurrentOutputChannels());
    if (count != lastDeviceChannelCount_) {
        refreshAvailableChannels(count);
    }
    const int safeCh = std::clamp(channelZeroIdx, 0, count - 1);
    clickChannelBox_.setSelectedId(safeCh + 1, notify ? juce::sendNotificationSync : juce::dontSendNotification);
    if (!notify) {
        audioEngine_.setClickChannel(safeCh);
    }
}

void TransportComponent::setGuideChannelSelection(int channelZeroIdx, bool notify) {
    const int count = std::max(1, audioEngine_.getCurrentOutputChannels());
    if (count != lastDeviceChannelCount_) {
        refreshAvailableChannels(count);
    }
    const int safeCh = std::clamp(channelZeroIdx, 0, count - 1);
    guideChannelBox_.setSelectedId(safeCh + 1, notify ? juce::sendNotificationSync : juce::dontSendNotification);
    if (!notify) {
        audioEngine_.setGuideChannel(safeCh);
    }
}

void TransportComponent::setTrackChannelSelection(int trackIndex, int channelZeroIdx, bool stereoOutput, bool notify) {
    if (trackIndex < 0 || trackIndex >= static_cast<int>(trackStrips_.size()) ||
        trackIndex >= static_cast<int>(currentTracks_.size())) {
        return;
    }
    const int count = std::max(1, audioEngine_.getCurrentOutputChannels());
    const bool isStereoTrack = (currentTracks_[static_cast<size_t>(trackIndex)].numChannels != 1);
    const bool safeStereo = isStereoTrack && stereoOutput && (count >= 2);
    const int safeCh = safeStereo ? std::clamp(channelZeroIdx, 0, count - 2)
                                  : std::clamp(channelZeroIdx, 0, count - 1);
    if (!notify) {
        currentTracks_[static_cast<size_t>(trackIndex)].outputChannel = safeCh;
        currentTracks_[static_cast<size_t>(trackIndex)].stereoOutput = safeStereo;
        audioEngine_.setTrackOutputChannel(trackIndex, safeCh, safeStereo);
    }
    trackStrips_[static_cast<size_t>(trackIndex)]->updateChannelOptions(count, safeCh, safeStereo, notify);
}

int TransportComponent::getSelectedClickChannel() const {
    return std::max(0, clickChannelBox_.getSelectedId() - 1);
}

int TransportComponent::getSelectedGuideChannel() const {
    return std::max(0, guideChannelBox_.getSelectedId() - 1);
}

std::pair<int, bool> TransportComponent::getSelectedTrackChannel(int trackIndex) const {
    if (trackIndex < 0 || trackIndex >= static_cast<int>(trackStrips_.size())) {
        return { -1, false };
    }
    return trackStrips_[static_cast<size_t>(trackIndex)]->getSelectedChannelRouting();
}

void TransportComponent::syncTracksAvailability(std::optional<int64_t> songId,
                                                const std::vector<SongTrack>& tracks,
                                                bool hasLoadedTracks,
                                                const std::vector<SongSection>& sections) {
    currentSections_ = sections;
    updateSubdivisionFaderVisibility();
    lastSectionLeadingCount_ = audioEngine_.hasLeadingCountSection();
    lastSectionClickLoopMode_ = audioEngine_.isClickLoopMode();
    currentSectionSpans_ = lastSectionClickLoopMode_
                               ? buildClickLoopSectionSpans(currentSections_)
                               : buildSectionSpans(currentSections_, lastSectionLeadingCount_);
    beatPlayhead_.setSections(sections);
    std::vector<std::string> newPaths;
    newPaths.reserve(tracks.size());
    for (const auto& t : tracks) {
        if (!t.filePath.empty()) newPaths.push_back(t.filePath);
    }

    const bool hasTracks = hasLoadedTracks || !newPaths.empty();
    const bool isNewSong = (!songId.has_value() || songId != lastSongId_);
    const bool trackListChanged = isNewSong || (newPaths != lastTrackPaths_);

    if (!hasTracks) {
        audioEngine_.setUseTracks(false);
    } else {
        audioEngine_.setUseTracks(selectedPlaybackMode_ == PlaybackMode::Tracks);
    }

    lastSongId_ = songId;
    lastHadTracks_ = hasTracks;

    if (trackListChanged) {
        tapTempoTracker_.reset();
        lastTrackPaths_ = std::move(newPaths);
        currentTracks_.clear();
        for (const auto& t : tracks) {
            if (!t.filePath.empty()) currentTracks_.push_back(t);
        }
        clickSoloed_ = false;
        guideSoloed_ = false;
        trackSoloed_.assign(currentTracks_.size(), false);
        rebuildTrackStrips();
    } else {
        std::vector<SongTrack> filteredTracks;
        filteredTracks.reserve(tracks.size());
        for (const auto& t : tracks) {
            if (!t.filePath.empty()) filteredTracks.push_back(t);
        }
        if (filteredTracks.size() == currentTracks_.size() && filteredTracks.size() == trackStrips_.size()) {
            const int numDeviceChannels = std::max(1, audioEngine_.getCurrentOutputChannels());
            lastDeviceChannelCount_ = numDeviceChannels;
            for (size_t i = 0; i < filteredTracks.size(); ++i) {
                currentTracks_[i].id = filteredTracks[i].id;
                currentTracks_[i].gain = filteredTracks[i].gain;
                currentTracks_[i].muted = filteredTracks[i].muted;
                currentTracks_[i].outputChannel = filteredTracks[i].outputChannel;
                currentTracks_[i].stereoOutput = filteredTracks[i].stereoOutput;
                trackStrips_[i]->setGainSliderValue(currentTracks_[i].gain);
                trackStrips_[i]->updateChannelOptions(numDeviceChannels,
                                                      currentTracks_[i].outputChannel,
                                                      currentTracks_[i].stereoOutput,
                                                      false);
            }
        }
        updateTrackStripsEnabled();
        applyMixerMuteAndSoloStates();
        resized();
        repaint();
    }

    lastWaveformVersion_ = audioEngine_.getWaveformVersion();
    beatPlayhead_.setWaveformData(audioEngine_.getWaveformPeaks());
    auto layout = audioEngine_.getTimelineLayout();
    beatPlayhead_.setTimelineLayout(std::move(layout.barPositions),
                                    layout.waveformDurationFraction,
                                    layout.waveformStartFraction,
                                    std::move(layout.meterChanges));
    updateLiveChordPanelSection();
}

void TransportComponent::syncChordSheet(std::optional<int64_t> /*songId*/,
                                        const std::string& chordSheetPath,
                                        const std::string& chordFlow) {
    if (chordSheetPath.empty()) {
        liveChordPanel_.clearChordSheet();
        if (lyricsToggleTab_) lyricsToggleTab_->setStatusDotActive(false);
        return;
    }

    auto textOpt = ChordProService::readChordSheetText(chordSheetPath);
    if (!textOpt.has_value()) {
        liveChordPanel_.clearChordSheet();
        if (lyricsToggleTab_) lyricsToggleTab_->setStatusDotActive(false);
        return;
    }

    liveChordPanel_.setChordProText(*textOpt, currentKey_, chordFlow);
    liveChordPanel_.setTargetKey(currentKey_);
    if (lyricsToggleTab_) lyricsToggleTab_->setStatusDotActive(liveChordPanel_.hasChordSheet());
    updateLiveChordPanelSection();
}

void TransportComponent::syncChordSheetOptions(const std::vector<SongChordSheet>& chordSheets,
                                               std::optional<int64_t> activeChordSheetId) {
    currentChordSheets_ = chordSheets;
    activeChordSheetId_ = activeChordSheetId;
    chordSheetBox_.clear(juce::dontSendNotification);

    int selectedIdx = 0;
    const std::string fallbackTitle = songTitleLabel_.getText().toStdString();
    for (size_t i = 0; i < currentChordSheets_.size(); ++i) {
        const auto& cs = currentChordSheets_[i];
        const std::string label = cs.toDisplayLabel(
            !fallbackTitle.empty() ? fallbackTitle : ChordProService::deriveChordSheetName(cs.filePath));
        chordSheetBox_.addItem(juce::String::fromUTF8(label.c_str()), static_cast<int>(i + 1));
        if (activeChordSheetId_.has_value() && cs.id.has_value() && *cs.id == *activeChordSheetId_) {
            selectedIdx = static_cast<int>(i);
        }
    }

    if (!currentChordSheets_.empty()) {
        chordSheetBox_.setSelectedId(selectedIdx + 1, juce::dontSendNotification);
        if (!activeChordSheetId_.has_value()) {
            activeChordSheetId_ = currentChordSheets_[static_cast<size_t>(selectedIdx)].id;
        }
    } else {
        chordSheetBox_.setSelectedId(0, juce::dontSendNotification);
        activeChordSheetId_ = std::nullopt;
    }

    resized();
    repaint();
}

void TransportComponent::selectChordSheetOptionByIndex(int index) {
    if (index < 0 || index >= static_cast<int>(currentChordSheets_.size())) return;
    chordSheetBox_.setSelectedId(index + 1, juce::sendNotificationSync);
}

void TransportComponent::setLiveChordDisplayMode(LiveChordDisplayMode mode) {
    liveChordPanel_.setDisplayMode(mode, false);
}

void TransportComponent::setClickScrollDurationSeconds(int seconds) {
    liveChordPanel_.setClickScrollDurationSeconds(seconds);
}

juce::Rectangle<int> TransportComponent::getLiveSongSettingsBounds() const {
    juce::Rectangle<int> combined;
    for (const auto& box : settingGroupBoxes_) {
        combined = combined.isEmpty() ? box.bounds : combined.getUnion(box.bounds);
    }
    return combined;
}

juce::Rectangle<int> TransportComponent::getLyricsPulloutBounds() const {
    juce::Rectangle<int> bounds;
    if (lyricsToggleTab_ && !lyricsToggleTab_->getBounds().isEmpty()) {
        bounds = lyricsToggleTab_->getBounds();
    }
    if (padsToggleTab_ && !padsToggleTab_->getBounds().isEmpty()) {
        bounds = bounds.isEmpty() ? padsToggleTab_->getBounds() : bounds.getUnion(padsToggleTab_->getBounds());
    }
    if (metersToggleTab_ && !metersToggleTab_->getBounds().isEmpty()) {
        bounds = bounds.isEmpty() ? metersToggleTab_->getBounds() : bounds.getUnion(metersToggleTab_->getBounds());
    }
    if (activeRightDrawer_ == RightDrawerTab::Lyrics && !liveChordPanel_.getBounds().isEmpty()) {
        bounds = bounds.isEmpty() ? liveChordPanel_.getBounds() : bounds.getUnion(liveChordPanel_.getBounds());
    } else if (activeRightDrawer_ == RightDrawerTab::Pads && !ambientPadPanel_.getBounds().isEmpty()) {
        bounds = bounds.isEmpty() ? ambientPadPanel_.getBounds() : bounds.getUnion(ambientPadPanel_.getBounds());
    } else if (activeRightDrawer_ == RightDrawerTab::Meters && !outputMeter_.getBounds().isEmpty()) {
        bounds = bounds.isEmpty() ? outputMeter_.getBounds() : bounds.getUnion(outputMeter_.getBounds());
    }
    return bounds;
}

void TransportComponent::setActiveRightDrawer(RightDrawerTab tab, bool notify) {
    if (activeRightDrawer_ == tab) {
        if (lyricsToggleTab_) lyricsToggleTab_->setExpanded(tab == RightDrawerTab::Lyrics);
        if (padsToggleTab_) padsToggleTab_->setExpanded(tab == RightDrawerTab::Pads);
        if (metersToggleTab_) metersToggleTab_->setExpanded(tab == RightDrawerTab::Meters);
        return;
    }
    activeRightDrawer_ = tab;
    if (lyricsToggleTab_) lyricsToggleTab_->setExpanded(tab == RightDrawerTab::Lyrics);
    if (padsToggleTab_) padsToggleTab_->setExpanded(tab == RightDrawerTab::Pads);
    if (metersToggleTab_) metersToggleTab_->setExpanded(tab == RightDrawerTab::Meters);
    resized();
    repaint();
    if (notify) {
        if (onRightDrawerChanged) {
            onRightDrawerChanged(tab);
        }
        if (onLyricsPanelExpandedChanged) {
            onLyricsPanelExpandedChanged(tab == RightDrawerTab::Lyrics);
        }
    }
}

void TransportComponent::setLyricsPanelExpanded(bool expanded, bool notify) {
    if (expanded) {
        setActiveRightDrawer(RightDrawerTab::Lyrics, notify);
    } else if (activeRightDrawer_ == RightDrawerTab::Lyrics) {
        setActiveRightDrawer(RightDrawerTab::None, notify);
    }
}

void TransportComponent::toggleAmbientPad() {
    ambientPadPanel_.togglePadEnabled(true);
}

void TransportComponent::setPadAutoStart(bool autoStart, bool notify) {
    audioEngine_.setAmbientPadAutoStart(autoStart);
    updatePadAutoStartButtonUi();
    if (notify && onAmbientPadSettingsChanged) {
        onAmbientPadSettingsChanged();
    }
}

void TransportComponent::updatePadAutoStartButtonUi() {
    const bool isAuto = audioEngine_.isAmbientPadAutoStart();
    if (isAuto) {
        padAutoStartButton_.setButtonText("Auto");
        padAutoStartButton_.setColour(juce::TextButton::buttonColourId, AmbientPadPanelComponent::kPadAccent.darker(0.18f));
        padAutoStartButton_.setColour(juce::TextButton::textColourOffId, juce::Colours::white);
        padAutoStartButton_.setTooltip("Ambient Pad: Auto - starts automatically on Play and fades out on Stop / Fade Out / Song End (click to switch to Manual)");
    } else {
        padAutoStartButton_.setButtonText("Manual");
        padAutoStartButton_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel);
        padAutoStartButton_.setColour(juce::TextButton::textColourOffId, AppTheme::textLight.withAlpha(0.85f));
        padAutoStartButton_.setTooltip("Ambient Pad: Manual - start/stop manually from the Pads tab or shortcut; stays on while tracks are stopped (click to switch to Auto)");
    }
    padAutoStartButton_.repaint();
}

void TransportComponent::updateLiveChordPanelSection() {
    const bool hasTimedSections = !currentSectionSpans_.empty();

    liveChordPanel_.setClickLoopMode(audioEngine_.isClickLoopMode());
    liveChordPanel_.setPlaybackMeterContext(currentTempo_,
                                            audioEngine_.getBeatsPerBar(),
                                            audioEngine_.isCompoundMeter());
    int previewStartSec = audioEngine_.getSelectedStartSectionIndex();
    if (!audioEngine_.isPlaying() && previewStartSec < 0) {
        const int selBar = audioEngine_.getSelectedStartAudioBar();
        if (selBar >= 0) {
            previewStartSec = findSectionForAudioBar(currentSectionSpans_, selBar);
        }
    }
    liveChordPanel_.setTimelineSpans(currentSectionSpans_, hasTimedSections);
    liveChordPanel_.updatePlaybackPosition(audioEngine_.getTotalBarsElapsed(),
                                           audioEngine_.isPlaying(),
                                           previewStartSec,
                                           audioEngine_.isInSectionStartCountIn(),
                                           audioEngine_.getQueuedSectionIndex());
    if (layoutMode_ == LayoutMode::ExpandedPanel) {
        refreshNowNextBanner();
    }
}

void TransportComponent::refreshNowNextBanner() {
    const bool playing = audioEngine_.isPlaying();
    const bool paused = audioEngine_.isPaused();
    const bool showWaveform = audioEngine_.isStructuredTimelineMode();
    const bool clickLoopMode = audioEngine_.isClickLoopMode();
    const int curBar = audioEngine_.getCurrentBar();
    const int trackBarCount = audioEngine_.getTrackBarCount();
    const int queuedSec = audioEngine_.getQueuedSectionIndex();
    const int selectedStartSec = audioEngine_.getSelectedStartSectionIndex();
    const int selectedStartBar = audioEngine_.getSelectedStartAudioBar();
    const bool inSectionStartCountIn = audioEngine_.isInSectionStartCountIn();
    const bool fadingOut = audioEngine_.isFadingOut();
    const bool clickLoopOn = audioEngine_.isClickLoopEnabled();
    const bool clickRestartQueued = audioEngine_.isClickRestartQueued();

    NowNextBannerInfo updatedBanner;
    if (clickLoopMode) {
        // On a Click Loop, never count bar numbers or show song sections — just show Count In and Loop state.
        updatedBanner.isCountIn = playing && curBar < 2;
        updatedBanner.nowSubtext = (playing && paused) ? "Paused" : "";
        updatedBanner.nextSectionBars = 0;
        updatedBanner.nextCountdown.clear();

        if (!playing) {
            updatedBanner.nowLabel = "Click Loop";
            updatedBanner.nextLabel = clickLoopOn ? "LOOP ACTIVE" : "1-BAR CLICK (NO LOOP)";
            updatedBanner.nextKind = NowNextBannerInfo::NextKind::Idle;
        } else if (curBar < 2) {
            updatedBanner.nowLabel = "Count In";
            if (fadingOut) {
                updatedBanner.nextLabel = "FADING OUT";
                updatedBanner.nextKind = NowNextBannerInfo::NextKind::Warning;
            } else {
                updatedBanner.nextLabel = "NEXT: Click Loop";
                updatedBanner.nextKind = NowNextBannerInfo::NextKind::Normal;
            }
        } else {
            updatedBanner.nowLabel = paused ? "Paused" : "Click Loop";
            if (fadingOut) {
                updatedBanner.nextLabel = "FADING OUT";
                updatedBanner.nextKind = NowNextBannerInfo::NextKind::Warning;
            } else if (clickRestartQueued) {
                updatedBanner.nextLabel = "RESTART COUNT";
                updatedBanner.nextKind = NowNextBannerInfo::NextKind::Repeat;
                updatedBanner.isUrgent = true;
            } else if (!clickLoopOn) {
                updatedBanner.nextLabel = "STOPPING";
                updatedBanner.nextKind = NowNextBannerInfo::NextKind::Warning;
                updatedBanner.isUrgent = true;
            } else {
                updatedBanner.nextLabel = "LOOPING";
                updatedBanner.nextKind = NowNextBannerInfo::NextKind::Normal;
            }
        }
    } else {
        updatedBanner = computeNowNextBanner(currentSectionSpans_,
                                             showWaveform,
                                             playing,
                                             paused,
                                             curBar,
                                             trackBarCount,
                                             queuedSec,
                                             selectedStartSec,
                                             inSectionStartCountIn,
                                             fadingOut,
                                             clickLoopOn,
                                             clickRestartQueued,
                                             audioEngine_.getTransitionMode(),
                                             audioEngine_.hasNextSong(),
                                             selectedStartBar);
        if (playing && !fadingOut && audioEngine_.isGoToClickPending()) {
            const int targetBar = audioEngine_.getGoToClickTargetBar();
            const int barsLeft = std::max(1, targetBar - curBar);
            updatedBanner.nextLabel = "GO TO CLICK";
            updatedBanner.nextSectionBars = 0;
            updatedBanner.nextCountdown = (barsLeft == 1) ? "in 1 bar" : ("in " + std::to_string(barsLeft) + " bars");
            updatedBanner.nextKind = NowNextBannerInfo::NextKind::Repeat;
            updatedBanner.isUrgent = (barsLeft <= 1);
        }
    }

    const bool bannerChanged = (updatedBanner.nowLabel != nowNextBanner_.nowLabel) ||
                               (updatedBanner.nowSubtext != nowNextBanner_.nowSubtext) ||
                               (updatedBanner.nextLabel != nowNextBanner_.nextLabel) ||
                               (updatedBanner.nextCountdown != nowNextBanner_.nextCountdown) ||
                               (updatedBanner.nextSectionBars != nowNextBanner_.nextSectionBars) ||
                               (updatedBanner.nextKind != nowNextBanner_.nextKind) ||
                               (updatedBanner.isCountIn != nowNextBanner_.isCountIn) ||
                               (updatedBanner.isUrgent != nowNextBanner_.isUrgent);
    if (bannerChanged) {
        nowNextBanner_ = std::move(updatedBanner);
        if (!nowNextBannerBounds_.isEmpty()) {
            repaint(nowNextBannerBounds_);
        }
    }
}

void TransportComponent::rebuildTrackStrips() {
    trackStrips_.clear();
    trackStripsContainer_ = std::make_unique<juce::Component>();

    const int numDeviceChannels = std::max(1, audioEngine_.getCurrentOutputChannels());
    lastDeviceChannelCount_ = numDeviceChannels;

    auto shortLabels = computeShortTrackLabels(currentTracks_);
    for (size_t i = 0; i < currentTracks_.size(); ++i) {
        const auto& trk = currentTracks_[i];
        int trackIdx = static_cast<int>(i);
        bool isStereoTrack = (trk.numChannels != 1); // 2+ channels (or unknown legacy 0) can route as stereo pair
        auto strip = std::make_unique<TrackStripComponent>(
            shortLabels[i],
            juce::String(trk.name),
            trk.gain,
            trk.muted,
            trk.outputChannel,
            trk.stereoOutput,
            isStereoTrack,
            numDeviceChannels,
            [this, trackIdx](float linearGain) {
                audioEngine_.setTrackGain(trackIdx, linearGain);
                if (trackIdx >= 0 && trackIdx < static_cast<int>(currentTracks_.size())) {
                    auto& t = currentTracks_[static_cast<size_t>(trackIdx)];
                    t.gain = linearGain;
                    if (onTrackGainChanged) {
                        onTrackGainChanged(t.id.value_or(0), linearGain);
                    } else if (t.id.has_value() && onTrackMixChanged) {
                        onTrackMixChanged(*t.id, linearGain, t.outputChannel, t.stereoOutput);
                    }
                }
            },
            [this, trackIdx](int ch, bool stereoOut) {
                audioEngine_.setTrackOutputChannel(trackIdx, ch, stereoOut);
                if (trackIdx >= 0 && trackIdx < static_cast<int>(currentTracks_.size())) {
                    auto& t = currentTracks_[static_cast<size_t>(trackIdx)];
                    t.outputChannel = ch;
                    t.stereoOutput = stereoOut;
                    if (onTrackChannelChanged) {
                        onTrackChannelChanged(t.id.value_or(0), t, ch, stereoOut);
                    } else if (t.id.has_value() && onTrackMixChanged) {
                        onTrackMixChanged(*t.id, t.gain, ch, stereoOut);
                    }
                }
            },
            [this, trackIdx]() { toggleTrackMute(trackIdx); },
            [this, trackIdx]() { toggleTrackSolo(trackIdx); });
        trackStripsContainer_->addAndMakeVisible(strip.get());
        trackStrips_.push_back(std::move(strip));
    }

    if (trackSoloed_.size() != currentTracks_.size()) {
        trackSoloed_.assign(currentTracks_.size(), false);
    }

    trackStripsViewport_.setViewedComponent(trackStripsContainer_.get(), false);
    updateTrackStripsEnabled();
    applyMixerMuteAndSoloStates();
    resized();
    repaint();
}

void TransportComponent::toggleClickMute() {
    clickMuted_ = !clickMuted_;
    applyMixerMuteAndSoloStates();
}

void TransportComponent::toggleClickSolo() {
    clickSoloed_ = !clickSoloed_;
    applyMixerMuteAndSoloStates();
}

void TransportComponent::toggleGuideMute() {
    guideMuted_ = !guideMuted_;
    applyMixerMuteAndSoloStates();
}

void TransportComponent::toggleGuideSolo() {
    guideSoloed_ = !guideSoloed_;
    applyMixerMuteAndSoloStates();
}

void TransportComponent::toggleTrackMute(int trackIndex) {
    if (trackIndex < 0 || trackIndex >= static_cast<int>(currentTracks_.size())) return;
    auto& t = currentTracks_[static_cast<size_t>(trackIndex)];
    t.muted = !t.muted;
    applyMixerMuteAndSoloStates();
    if (t.id.has_value() && onTrackMutedChanged) {
        onTrackMutedChanged(*t.id, t.muted);
    }
}

void TransportComponent::toggleTrackSolo(int trackIndex) {
    if (trackIndex < 0 || trackIndex >= static_cast<int>(currentTracks_.size())) return;
    if (trackSoloed_.size() != currentTracks_.size()) {
        trackSoloed_.assign(currentTracks_.size(), false);
    }
    trackSoloed_[static_cast<size_t>(trackIndex)] = !trackSoloed_[static_cast<size_t>(trackIndex)];
    applyMixerMuteAndSoloStates();
}

void TransportComponent::clearAllSolos() {
    bool changed = clickSoloed_ || guideSoloed_;
    clickSoloed_ = false;
    guideSoloed_ = false;
    for (size_t i = 0; i < trackSoloed_.size(); ++i) {
        if (trackSoloed_[i]) {
            trackSoloed_[i] = false;
            changed = true;
        }
    }
    if (changed || anySoloActive_) {
        applyMixerMuteAndSoloStates();
    }
}

bool TransportComponent::isTrackMuted(int trackIndex) const {
    if (trackIndex < 0 || trackIndex >= static_cast<int>(currentTracks_.size())) return false;
    return currentTracks_[static_cast<size_t>(trackIndex)].muted;
}

bool TransportComponent::isTrackSoloed(int trackIndex) const {
    if (trackIndex < 0 || trackIndex >= static_cast<int>(trackSoloed_.size())) return false;
    return trackSoloed_[static_cast<size_t>(trackIndex)];
}

void TransportComponent::applyMixerMuteAndSoloStates() {
    std::vector<std::string> soloNames;
    if (clickSoloed_) soloNames.push_back("Click");
    if (guideSoloed_) soloNames.push_back("Guide");
    if (isUsingTracks()) {
        for (size_t i = 0; i < trackSoloed_.size() && i < currentTracks_.size(); ++i) {
            if (trackSoloed_[i]) {
                soloNames.push_back(currentTracks_[i].name.empty()
                                        ? ("Track " + std::to_string(i + 1))
                                        : currentTracks_[i].name);
            }
        }
    }
    const bool anySolo = !soloNames.empty();
    const bool soloBannerChanged = (anySolo != anySoloActive_);
    anySoloActive_ = anySolo;

    if (anySolo) {
        std::string namesStr;
        for (size_t i = 0; i < soloNames.size(); ++i) {
            if (i > 0) namesStr += ", ";
            namesStr += soloNames[i];
        }
        clearSoloBannerButton_.setButtonText("SOLO ACTIVE (" + juce::String(namesStr) + ") - Click to Clear Solo");
    }

    const bool clickSilenced = clickMuted_ || (anySolo && !clickSoloed_);
    const float clickLinear = clickSilenced ? 0.0f : sliderDbToLinear(static_cast<float>(clickSlider_.getValue()));
    if (onClickGainChanged) onClickGainChanged(clickLinear);
    else audioEngine_.setClickGain(clickLinear);
    styleMuteSoloButtons(clickMuteButton_, clickSoloButton_, clickMuted_, clickSoloed_, anySolo);
    const float subAlpha = clickSilenced ? 0.45f : 1.0f;
    quarterClickSubLabel_.setAlpha(subAlpha);
    eighthClickSlider_.setAlpha(subAlpha);
    eighthClickLabel_.setAlpha(subAlpha);
    sixteenthClickSlider_.setAlpha(subAlpha);
    sixteenthClickLabel_.setAlpha(subAlpha);

    const bool guideSilenced = guideMuted_ || (anySolo && !guideSoloed_);
    const float guideLinear = guideSilenced ? 0.0f : sliderDbToLinear(static_cast<float>(guideSlider_.getValue()));
    if (onGuideGainChanged) onGuideGainChanged(guideLinear);
    else audioEngine_.setGuideGain(guideLinear);
    styleMuteSoloButtons(guideMuteButton_, guideSoloButton_, guideMuted_, guideSoloed_, anySolo);

    for (size_t i = 0; i < trackStrips_.size() && i < currentTracks_.size(); ++i) {
        const bool muted = currentTracks_[i].muted;
        const bool soloed = (i < trackSoloed_.size()) ? trackSoloed_[i] : false;
        const bool effectivelyMuted = muted || (anySolo && !soloed);
        audioEngine_.setTrackMuted(static_cast<int>(i), effectivelyMuted);
        trackStrips_[i]->setMuteSoloVisualState(muted, soloed, anySolo);
    }

    if (soloBannerChanged) {
        resized();
        repaint();
    }
}

void TransportComponent::applyLiveRevertToClickLoop(int lockedBpm, const std::string& lockedTimeSig) {
    selectedPlaybackMode_ = PlaybackMode::ClickLoop;
    playbackModeBox_.setSelectedId(1, juce::dontSendNotification);

    currentTempo_ = std::clamp(lockedBpm > 0 ? lockedBpm : currentTempo_, 20, 300);
    if (!lockedTimeSig.empty()) {
        currentTimeSig_ = lockedTimeSig;
    }
    tempoEditor_.setText(juce::String(currentTempo_), false);
    selectOrAddComboText(timeSigBox_, currentTimeSig_);

    baseEighthsEnabled_ = audioEngine_.getEffectiveEighthsEnabled();
    baseSixteenthsEnabled_ = audioEngine_.getEffectiveSixteenthsEnabled();
    eighthsToggle_.setToggleState(baseEighthsEnabled_, juce::dontSendNotification);
    sixteenthsToggle_.setToggleState(baseSixteenthsEnabled_, juce::dontSendNotification);
    updateSubdivisionFaderVisibility();

    lastSectionLeadingCount_ = audioEngine_.hasLeadingCountSection();
    lastSectionClickLoopMode_ = audioEngine_.isClickLoopMode();
    currentSectionSpans_ = buildClickLoopSectionSpans(currentSections_);

    updateSongParamEditorsEnabled();
    updateTrackStripsEnabled();
    updateLiveChordPanelSection();
    refreshNowNextBanner();
    resized();
    repaint();
}

void TransportComponent::updateTrackStripsEnabled() {
    const bool enabled = isUsingTracks();
    for (auto& strip : trackStrips_) {
        strip->setEnabled(enabled);
        strip->repaint();
    }
}

void TransportComponent::layoutTrackStrips(int viewportWidth,
                                           int viewportHeight,
                                           int stripGap,
                                           int targetStripW,
                                           int extraPxCount) {
    if (!trackStripsContainer_ || trackStrips_.empty()) return;

    const int gap = std::max(2, stripGap);
    const int count = static_cast<int>(trackStrips_.size());
    const int minStripW = 48;
    const int baseStripW = std::max(minStripW, targetStripW);
    const int totalRequiredW = count * baseStripW + std::max(0, extraPxCount) + gap * (count - 1);
    const bool needsScroll = (totalRequiredW > viewportWidth + 1);
    const int contentW = needsScroll ? totalRequiredW : viewportWidth;
    const int stripH = needsScroll
                           ? std::max(40, viewportHeight - trackStripsViewport_.getScrollBarThickness() - 2)
                           : viewportHeight;

    trackStripsContainer_->setSize(contentW, stripH);

    int x = 0;
    for (int i = 0; i < count; ++i) {
        int w = baseStripW + (!needsScroll && i < extraPxCount ? 1 : 0);
        if (!needsScroll && i == count - 1) {
            w = std::max(minStripW, contentW - x);
        }
        trackStrips_[static_cast<size_t>(i)]->setBounds(x, 0, w, stripH);
        x += w + gap;
    }
}

void TransportComponent::setShortcutHints(
    const std::array<std::string, static_cast<size_t>(ControlAction::Count)>& hints) {
    shortcutHints_ = hints;
    refreshStaticTransportTooltips();
}

juce::String TransportComponent::withShortcutHint(const juce::String& baseTip, ControlAction action) const {
    const size_t idx = static_cast<size_t>(action);
    if (idx < shortcutHints_.size() && !shortcutHints_[idx].empty()) {
        return baseTip + " " + juce::String(shortcutHints_[idx]);
    }
    return baseTip;
}

void TransportComponent::refreshStaticTransportTooltips() {
    if (prevSongButton_) prevSongButton_->setTooltip(withShortcutHint("Previous Song", ControlAction::PreviousSong));
    if (nextSongButton_) nextSongButton_->setTooltip(withShortcutHint("Next Song", ControlAction::NextSong));
    if (stopButton_) stopButton_->setTooltip(withShortcutHint("Stop", ControlAction::Stop));
    tapTempoButton_.setTooltip(withShortcutHint("Tap repeatedly to set tempo", ControlAction::TapTempo));
    if (playPauseButton_) {
        const bool showingPause = (lastPlayingState_ && !lastPausedState_);
        playPauseButton_->setTooltip(withShortcutHint(showingPause ? "Pause" : "Play", ControlAction::PlayPause));
    }
}

void TransportComponent::setPlayingState(bool isPlaying, bool isPaused) {
    if (!playPauseButton_) return;
    if (isPlaying == lastPlayingState_ && isPaused == lastPausedState_) return;
    lastPlayingState_ = isPlaying;
    lastPausedState_ = isPaused;

    if (isPlaying && !isPaused) {
        sleepAssertion_.setActive(true, "MDinabox Live Audio Playback");
        playPauseButton_->setIconType(TransportIconButton::IconType::Pause);
        playPauseButton_->setBaseColour(AppTheme::warningAmber);
        playPauseButton_->setTooltip(withShortcutHint("Pause", ControlAction::PlayPause));
        if (currentTimerHz_ != 30) {
            currentTimerHz_ = 30;
            startTimerHz(30);
        }
    } else {
        if (!audioEngine_.isAmbientPadAudible()) {
            sleepAssertion_.setActive(false);
        }
        playPauseButton_->setIconType(TransportIconButton::IconType::Play);
        playPauseButton_->setBaseColour(AppTheme::primaryBlue);
        playPauseButton_->setTooltip(withShortcutHint("Play", ControlAction::PlayPause));
    }
}

void TransportComponent::setSongNavigationState(bool canGoPrev, bool canGoNext) {
    if (prevSongButton_) prevSongButton_->setEnabled(canGoPrev);
    if (nextSongButton_) nextSongButton_->setEnabled(canGoNext);
}

void TransportComponent::setCurrentSetName(const std::string& setName) {
    juce::String text = "CURRENT LIVE SET";
    if (!setName.empty()) {
        text += " - " + juce::String(setName);
    }
    dockedHeaderLabel_.setText(text, juce::dontSendNotification);
}

void TransportComponent::setSaveToLibraryState(bool enabled, const std::string& tooltip) {
    saveToLibraryButton_.setEnabled(enabled);
    if (enabled) {
        saveToLibraryButton_.setColour(juce::TextButton::buttonColourId, AppTheme::primaryBlue);
        saveToLibraryButton_.setColour(juce::TextButton::textColourOffId, juce::Colours::white);
    } else {
        saveToLibraryButton_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel);
        saveToLibraryButton_.setColour(juce::TextButton::textColourOffId, AppTheme::textMuted);
    }
    saveToLibraryButton_.setTooltip(tooltip.empty()
                                        ? (enabled ? "Save BPM, Key, and Time Signature changes to Library"
                                                   : "No unsaved Live changes for this song")
                                        : juce::String(tooltip));
    saveToLibraryButton_.repaint();
}

void TransportComponent::setResetToDefaultsState(bool enabled, const std::string& tooltip) {
    resetToDefaultsButton_.setEnabled(enabled);
    if (enabled) {
        resetToDefaultsButton_.setColour(juce::TextButton::buttonColourId, AppTheme::warningAmber.darker(0.35f));
        resetToDefaultsButton_.setColour(juce::TextButton::textColourOffId, juce::Colours::white);
    } else {
        resetToDefaultsButton_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel);
        resetToDefaultsButton_.setColour(juce::TextButton::textColourOffId, AppTheme::textMuted);
    }
    resetToDefaultsButton_.setTooltip(tooltip.empty()
                                          ? (enabled ? "Reset live BPM, Key, and Time Signature edits back to Library defaults"
                                                     : "Song is already at its Library defaults")
                                          : juce::String(tooltip));
    resetToDefaultsButton_.repaint();
}

void TransportComponent::setTransitionConfig(SongTransitionMode mode, int crossfadeBars) {
    currentCrossfadeBars_ = clampCrossfadeBars(crossfadeBars);
    transitionBox_.setSelectedId(static_cast<int>(mode) + 1, juce::dontSendNotification);
    if (crossfadeBarsStepper_) {
        crossfadeBarsStepper_->setValue(currentCrossfadeBars_);
    }
    resized();
    repaint();
}

void TransportComponent::timerCallback() {
    audioEngine_.flushPendingWaveformRebuild();

    int deviceChannels = std::max(1, audioEngine_.getCurrentOutputChannels());
    if (deviceChannels != lastDeviceChannelCount_) {
        refreshAvailableChannels(deviceChannels);
    }

    bool playing = audioEngine_.isPlaying();
    bool paused = audioEngine_.isPaused();
    setPlayingState(playing, paused);

    uint64_t wfVer = audioEngine_.getWaveformVersion();
    if (wfVer != lastWaveformVersion_) {
        lastWaveformVersion_ = wfVer;
        beatPlayhead_.setWaveformData(audioEngine_.getWaveformPeaks());
        auto layout = audioEngine_.getTimelineLayout();
        beatPlayhead_.setTimelineLayout(std::move(layout.barPositions),
                                    layout.waveformDurationFraction,
                                    layout.waveformStartFraction,
                                    std::move(layout.meterChanges));
    }

    // Live time-signature readout when arrangement has programmed meter changes
    if (audioEngine_.hasMeterChanges()) {
        const std::string displaySig = playing ? audioEngine_.getCurrentTimeSignature() : currentTimeSig_;
        if (!displaySig.empty() && timeSigBox_.getText().toStdString() != displaySig) {
            selectOrAddComboText(timeSigBox_, displaySig);
        }
    }

    // Live 8th/16th readout when arrangement has per-section click subdivision overrides
    if (audioEngine_.hasSectionSubdivisionAutomation()) {
        const bool target8 = playing ? audioEngine_.getEffectiveEighthsEnabled() : baseEighthsEnabled_;
        const bool target16 = playing ? audioEngine_.getEffectiveSixteenthsEnabled() : baseSixteenthsEnabled_;
        if (eighthsToggle_.getToggleState() != target8 || sixteenthsToggle_.getToggleState() != target16) {
            const bool prevShow8 = eighthClickSlider_.isVisible();
            const bool prevShow16 = sixteenthClickSlider_.isVisible();
            eighthsToggle_.setToggleState(target8, juce::dontSendNotification);
            sixteenthsToggle_.setToggleState(target16, juce::dontSendNotification);
            updateSubdivisionFaderVisibility();
            if (eighthClickSlider_.isVisible() != prevShow8 || sixteenthClickSlider_.isVisible() != prevShow16) {
                resized();
            }
        }
    }

    bool showWaveform = audioEngine_.isStructuredTimelineMode();
    const bool clickLoopMode = audioEngine_.isClickLoopMode();
    double totalBarsElapsed = audioEngine_.getTotalBarsElapsed();
    bool leadingCount = audioEngine_.hasLeadingCountSection();
    int queuedSec = audioEngine_.getQueuedSectionIndex();
    int selectedStartSec = audioEngine_.getSelectedStartSectionIndex();
    int selectedStartBar = audioEngine_.getSelectedStartAudioBar();
    bool inSectionStartCountIn = audioEngine_.isInSectionStartCountIn();
    const int curBar = audioEngine_.getCurrentBar();
    const int trackBarCount = audioEngine_.getTrackBarCount();
    const bool barScrubMode = isBarScrubMode();

    if (leadingCount != lastSectionLeadingCount_ || clickLoopMode != lastSectionClickLoopMode_) {
        lastSectionLeadingCount_ = leadingCount;
        lastSectionClickLoopMode_ = clickLoopMode;
        currentSectionSpans_ = clickLoopMode
                                   ? buildClickLoopSectionSpans(currentSections_)
                                   : buildSectionSpans(currentSections_, leadingCount);
    }

    bool canSkipBack = false;
    bool canSkipFwd = false;
    bool canRepeat = false;
    bool repeatActive = false;
    if (showWaveform) {
        if (playing && !currentSectionSpans_.empty()) {
            int currentBar = static_cast<int>(std::floor(std::max(0.0, totalBarsElapsed)));
            SectionContext ctx = computeSectionContext(currentSectionSpans_, currentBar);
            const int secCount = static_cast<int>(currentSectionSpans_.size());
            canRepeat = canRepeatCurrentSection(secCount, ctx);
            repeatActive = canRepeat && (queuedSec == ctx.currentSectionIndex);
            if (!barScrubMode) {
                canSkipBack = canSkipSectionInDirection(secCount, ctx, queuedSec, -1);
                canSkipFwd = canSkipSectionInDirection(secCount, ctx, queuedSec, 1);
            }
        } else if (!playing && !barScrubMode && !currentSectionSpans_.empty()) {
            canSkipBack = canStepStartSection(currentSectionSpans_, selectedStartSec, -1);
            canSkipFwd = canStepStartSection(currentSectionSpans_, selectedStartSec, 1);
        }

        if (barScrubMode && trackBarCount > 0) {
            const int prepended = audioEngine_.getPrependedCountBars();
            if (playing) {
                const int curAudioBar = std::clamp(curBar - prepended, 0, trackBarCount - 1);
                canSkipBack = (curAudioBar > 0);
                canSkipFwd = (curAudioBar < trackBarCount - 1);
            } else {
                int effStartBar = 0;
                if (selectedStartBar >= 0) {
                    effStartBar = selectedStartBar;
                } else if (selectedStartSec >= 0 &&
                           selectedStartSec < static_cast<int>(currentSectionSpans_.size())) {
                    effStartBar = std::max(0, currentSectionSpans_[static_cast<size_t>(selectedStartSec)].startBar - prepended);
                }
                canSkipBack = (effStartBar > 0);
                canSkipFwd = (effStartBar < trackBarCount - 1);
            }
        }
    }

    auto setBtnStateIfChanged = [](TransportIconButton* btn, bool enabled, const juce::String& tip) {
        if (!btn) return;
        if (btn->isEnabled() != enabled) btn->setEnabled(enabled);
        if (btn->getTooltip() != tip) btn->setTooltip(tip);
    };

    const juce::String skipBackTip = barScrubMode
                                         ? (playing ? "Jump Back 1 Bar" : "Select Previous Start Bar")
                                         : (playing ? "Skip Back to Previous Section" : "Select Earlier Start Section");
    const juce::String skipFwdTip = barScrubMode
                                        ? (playing ? "Jump Forward 1 Bar" : "Select Next Start Bar")
                                        : (playing ? "Skip Forward to Next Section" : "Select Later Start Section");
    setBtnStateIfChanged(skipBackButton_.get(), canSkipBack,
                         withShortcutHint(skipBackTip, ControlAction::SkipBackSection));
    setBtnStateIfChanged(skipForwardButton_.get(), canSkipFwd,
                         withShortcutHint(skipFwdTip, ControlAction::SkipForwardSection));

    const bool clickLoopOn = audioEngine_.isClickLoopEnabled();
    const bool clickRestartQueued = audioEngine_.isClickRestartQueued();
    const bool fadingOut = audioEngine_.isFadingOut();
    const bool goToClickPending = audioEngine_.isGoToClickPending();
    if (backToStartButton_) {
        const bool shouldShowBackToStart = (layoutMode_ == LayoutMode::ExpandedPanel) && isEffectiveClickOnlyMode();
        if (backToStartButton_->isVisible() != shouldShowBackToStart) {
            resized();
        }
        backToStartButton_->setActiveHighlight(clickRestartQueued);
        backToStartButton_->setBaseColour(clickRestartQueued ? juce::Colour(0xff0284c7) : AppTheme::bgPanel);
        setBtnStateIfChanged(backToStartButton_.get(),
                             shouldShowBackToStart && !showWaveform && playing && !paused && !fadingOut,
                             clickRestartQueued
                                 ? "Restarting From Count After This Bar - Click to Cancel"
                                 : "Back to Start (Restart Count After This Bar)");
    }
    if (fadeOutButton_) {
        fadeOutButton_->setActiveHighlight(fadingOut);
        fadeOutButton_->setBaseColour(fadingOut ? AppTheme::warningAmber.darker(0.25f) : AppTheme::bgPanel);
        setBtnStateIfChanged(fadeOutButton_.get(), (playing && !paused) || fadingOut,
                             withShortcutHint(fadingOut ? "Fading Out... Click Again to Stop Immediately" : "Fade Out & Stop (4s)",
                                              ControlAction::FadeOutStop));
    }
    if (repeatSectionButton_) {
        if (showWaveform) {
            const bool preSongLooping = repeatActive && audioEngine_.isPreSongLoopActive();
            repeatSectionButton_->setActiveHighlight(repeatActive);
            repeatSectionButton_->setBaseColour(repeatActive ? juce::Colour(0xff0284c7) : AppTheme::bgPanel);
            juce::String tip = preSongLooping
                                   ? "Looping Pre Song - Click to Exit Loop & Continue Into Song"
                                   : (repeatActive ? "Cancel Repeat Current Section" : "Repeat Current Section");
            setBtnStateIfChanged(repeatSectionButton_.get(), canRepeat,
                                 withShortcutHint(tip, ControlAction::RepeatSection));
        } else {
            repeatSectionButton_->setActiveHighlight(clickLoopOn);
            repeatSectionButton_->setBaseColour(clickLoopOn ? juce::Colour(0xff0284c7) : AppTheme::bgPanel);
            juce::String tip;
            if (clickRestartQueued) {
                tip = "Loop Temporarily Paused for Restart - Click to Cancel Restart & Keep Looping";
            } else if (playing) {
                tip = clickLoopOn ? "Loop Active - Click to End After This Bar"
                                  : "Ending After This Bar - Click to Keep Looping";
            } else {
                tip = clickLoopOn ? "Loop Click Bar (Active)"
                                  : "Loop Click Bar (Off - Plays 1 Bar After Count-In)";
            }
            setBtnStateIfChanged(repeatSectionButton_.get(), true, withShortcutHint(tip, ControlAction::RepeatSection));
        }
    }
    if (goToClickButton_) {
        const bool canGoToClick = playing && !paused && !fadingOut && !clickLoopMode;
        goToClickButton_->setActiveHighlight(goToClickPending);
        goToClickButton_->setBaseColour(goToClickPending ? juce::Colour(0xff0284c7) : AppTheme::bgPanel);
        const juce::String tip = goToClickPending
                                     ? "Reverting to Click Loop at bar end - Click to Cancel"
                                     : (clickLoopMode
                                            ? "Already in Click Loop"
                                            : "Go to Click - fade out tracks & switch to Click Loop at bar end (no count-in)");
        setBtnStateIfChanged(goToClickButton_.get(), canGoToClick,
                             withShortcutHint(tip, ControlAction::GoToClick));
    }

    const bool loadingTracks = audioEngine_.isLoadingTracks();

    if (tapFlashTicks_ > 0) {
        --tapFlashTicks_;
        if (tapFlashTicks_ == 0) {
            tapTempoButton_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel);
            tapTempoButton_.setColour(juce::TextButton::textColourOffId, AppTheme::textLight);
            tapTempoButton_.repaint();
        }
    }

    if (layoutMode_ == LayoutMode::ExpandedPanel) {
        updateLiveChordPanelSection();
        refreshNowNextBanner();
    }

    beatPlayhead_.updatePlayhead(totalBarsElapsed,
                                audioEngine_.getCurrentBeatInBar(),
                                curBar,
                                audioEngine_.getBeatsPerBar(),
                                playing,
                                paused,
                                audioEngine_.isCompoundMeter(),
                                showWaveform,
                                audioEngine_.getTrackDurationInBars(),
                                trackBarCount,
                                loadingTracks,
                                leadingCount,
                                queuedSec,
                                selectedStartSec,
                                inSectionStartCountIn,
                                clickLoopOn,
                                fadingOut,
                                clickRestartQueued,
                                selectedStartBar);

    auto peaks = audioEngine_.getOutputPeaks();
    bool anyPeakActive = false;
    float maxPeak = 0.0f;
    for (float p : peaks) {
        if (p > 0.0005f) {
            anyPeakActive = true;
        }
        if (p > maxPeak) maxPeak = p;
    }
    outputMeter_.updatePeaks(peaks);
    if (metersToggleTab_) {
        const bool hotPeak = maxPeak > 0.88f;
        const bool warmPeak = maxPeak > 0.50f;
        metersToggleTab_->setStatusDotActive(maxPeak > 0.01f);
        metersToggleTab_->setStatusDotColour(hotPeak ? AppTheme::dangerRed
                                                     : (warmPeak ? AppTheme::warningAmber : AppTheme::accentGreen));
        metersToggleTab_->setLiveActiveGlow(hotPeak);
    }

    const bool padAudible = audioEngine_.isAmbientPadAudible();
    const bool padEnabled = audioEngine_.isAmbientPadEnabled();
    ambientPadPanel_.refreshLiveStatus();
    if (padsToggleTab_) {
        padsToggleTab_->setLiveActiveGlow(padEnabled);
        padsToggleTab_->setStatusDotActive(padAudible);
    }
    const bool wantSleepLock = (playing && !paused) || padAudible;
    if (wantSleepLock) {
        sleepAssertion_.setActive(true, "MDinabox Live Audio Playback");
    } else {
        sleepAssertion_.setActive(false);
    }

    // Adapt GUI timer frequency: 30 Hz during active playback/metering/loading/pad, 5 Hz when idle
    const int desiredHz = ((playing && !paused) || anyPeakActive || loadingTracks || padAudible) ? 30 : 5;
    if (desiredHz != currentTimerHz_) {
        currentTimerHz_ = desiredHz;
        startTimerHz(desiredHz);
    }
}

void TransportComponent::setLayoutMode(LayoutMode mode) {
    if (layoutMode_ == mode) return;
    layoutMode_ = mode;

    const bool expanded = (layoutMode_ == LayoutMode::ExpandedPanel);

    songTitleLabel_.setFont(juce::Font(juce::FontOptions(expanded ? 26.0f : 15.0f, juce::Font::bold)));
    songArtistLabel_.setFont(juce::Font(juce::FontOptions(expanded ? 14.5f : 12.0f, juce::Font::plain)));
    songTitleLabel_.setJustificationType(juce::Justification::centredLeft);
    songArtistLabel_.setJustificationType(expanded ? juce::Justification::bottomLeft : juce::Justification::centredLeft);
    songTitleLabel_.setBorderSize(expanded ? juce::BorderSize<int>(0, 0, 0, 0) : juce::BorderSize<int>(1, 5, 1, 5));
    songArtistLabel_.setBorderSize(expanded ? juce::BorderSize<int>(0, 0, 5, 0) : juce::BorderSize<int>(1, 5, 1, 5));

    auto configureFader = [expanded](juce::Slider& s, juce::Label& l) {
        if (expanded) {
            s.setSliderStyle(juce::Slider::LinearVertical);
            s.setTextBoxStyle(juce::Slider::TextBoxBelow, true, 50, 18);
            l.setFont(juce::Font(juce::FontOptions(11.5f, juce::Font::bold)));
            l.setColour(juce::Label::textColourId, AppTheme::textLight);
            l.setJustificationType(juce::Justification::centred);
        } else {
            s.setSliderStyle(juce::Slider::LinearHorizontal);
            s.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
            l.setFont(juce::Font(juce::FontOptions(10.0f, juce::Font::plain)));
            l.setColour(juce::Label::textColourId, AppTheme::textMuted);
            l.setJustificationType(juce::Justification::centredLeft);
        }
    };

    configureFader(masterSlider_, masterLabel_);
    configureFader(clickSlider_, clickLabel_);
    configureFader(eighthClickSlider_, eighthClickLabel_);
    configureFader(sixteenthClickSlider_, sixteenthClickLabel_);
    configureFader(guideSlider_, guideLabel_);

    eighthClickLabel_.setText("8th", juce::dontSendNotification);
    sixteenthClickLabel_.setText("16th", juce::dontSendNotification);
    quarterClickSubLabel_.setVisible(expanded);

    clickChannelBox_.setVisible(expanded);
    guideChannelBox_.setVisible(expanded);
    const bool showTrackStrips = expanded && !trackStrips_.empty() && isUsingTracks();
    trackStripsViewport_.setVisible(showTrackStrips);
    liveChordPanel_.setVisible(expanded && activeRightDrawer_ == RightDrawerTab::Lyrics);
    ambientPadPanel_.setVisible(expanded && activeRightDrawer_ == RightDrawerTab::Pads);
    outputMeter_.setDrawerMode(expanded);
    outputMeter_.setVisible(!expanded || activeRightDrawer_ == RightDrawerTab::Meters);
    updateSubdivisionFaderVisibility();

    resized();
    repaint();
}

void TransportComponent::paintNowNextBanner(juce::Graphics& g, juce::Rectangle<int> bounds) const {
    if (bounds.isEmpty() || bounds.getWidth() < 160 || bounds.getHeight() < 28) return;

    const int gap = 10;
    const int halfW = (bounds.getWidth() - gap) / 2;
    auto nowBox = bounds.removeFromLeft(halfW);
    bounds.removeFromLeft(gap);
    auto nextBox = bounds;

    // --- Left Box: NOW (Purple / Indigo, or Amber during Count In) ---
    {
        auto r = nowBox.toFloat().reduced(0.5f);
        const juce::Colour nowAccent = nowNextBanner_.isCountIn ? AppTheme::warningAmber : AppTheme::tabLiveAccent;
        const juce::Colour nowBg = nowNextBanner_.isCountIn
                                       ? juce::Colour(0xff2c2214)
                                       : juce::Colour(0xff201a34);

        g.setColour(nowBg);
        g.fillRoundedRectangle(r, 6.0f);

        {
            juce::Graphics::ScopedSaveState state(g);
            juce::Path clip;
            clip.addRoundedRectangle(r, 6.0f);
            g.reduceClipRegion(clip);
            g.setColour(nowAccent);
            g.fillRect(r.getX(), r.getY(), 4.5f, r.getHeight());
        }

        g.setColour(nowAccent.withAlpha(0.55f));
        g.drawRoundedRectangle(r, 6.0f, 1.0f);

        auto inner = nowBox.reduced(12, 5);
        inner.removeFromLeft(2);
        auto nowTagArea = inner.removeFromLeft(42);
        auto tagPill = nowTagArea.withSizeKeepingCentre(38, 19).toFloat();
        g.setColour(nowAccent.withAlpha(0.28f));
        g.fillRoundedRectangle(tagPill, 4.0f);
        g.setColour(nowAccent.brighter(0.45f));
        g.setFont(juce::Font(juce::FontOptions(9.5f, juce::Font::bold)));
        g.drawText("NOW", tagPill.toNearestInt(), juce::Justification::centred, false);

        inner.removeFromLeft(8);
        if (!nowNextBanner_.nowSubtext.empty() && inner.getWidth() > 150) {
            auto subArea = inner.removeFromRight(std::min(126, inner.getWidth() / 3));
            g.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::bold)));
            g.setColour(AppTheme::textLight.withAlpha(0.75f));
            g.drawText(nowNextBanner_.nowSubtext, subArea, juce::Justification::centredRight, true);
            inner.removeFromRight(6);
        }

        g.setFont(juce::Font(juce::FontOptions(20.0f, juce::Font::bold)));
        g.setColour(nowNextBanner_.isCountIn ? AppTheme::warningAmber.brighter(0.35f) : juce::Colours::white);
        g.drawText(nowNextBanner_.nowLabel.empty() ? "Ready" : nowNextBanner_.nowLabel,
                   inner,
                   juce::Justification::centredLeft,
                   true);
    }

    // --- Right Box: NEXT (Emerald/Teal by default, Cyan on Repeat, Amber on Jump, Rose on Ending) ---
    {
        auto r = nextBox.toFloat().reduced(0.5f);
        juce::Colour nextAccent = AppTheme::accentGreen;
        juce::Colour nextBg = juce::Colour(0xff132824);
        juce::String tagText = "NEXT";

        switch (nowNextBanner_.nextKind) {
            case NowNextBannerInfo::NextKind::Repeat:
                nextAccent = juce::Colour(0xff38bdf8);
                nextBg = juce::Colour(0xff122736);
                tagText = "REPEAT";
                break;
            case NowNextBannerInfo::NextKind::Jump:
                nextAccent = AppTheme::warningAmber;
                nextBg = juce::Colour(0xff2e2112);
                tagText = "JUMP";
                break;
            case NowNextBannerInfo::NextKind::Ending:
                nextAccent = juce::Colour(0xfff472b6);
                nextBg = juce::Colour(0xff2d1727);
                tagText = "END";
                break;
            case NowNextBannerInfo::NextKind::Warning:
                nextAccent = AppTheme::warningAmber;
                nextBg = juce::Colour(0xff2e1e12);
                tagText = "ALERT";
                break;
            case NowNextBannerInfo::NextKind::Normal:
            case NowNextBannerInfo::NextKind::Idle:
            default:
                nextAccent = AppTheme::accentGreen;
                nextBg = juce::Colour(0xff132824);
                tagText = "NEXT";
                break;
        }

        // Strip redundant prefix from nextLabel so the pure section name stands out at full 20pt size
        juce::String displayNext(nowNextBanner_.nextLabel);
        if (displayNext.startsWith("NEXT: ")) {
            displayNext = displayNext.fromFirstOccurrenceOf("NEXT: ", false, false);
        } else if (displayNext.startsWith("REPEAT: ")) {
            displayNext = displayNext.fromFirstOccurrenceOf("REPEAT: ", false, false);
        } else if (displayNext.startsWith("JUMP -> ")) {
            displayNext = displayNext.fromFirstOccurrenceOf("JUMP -> ", false, false);
        }

        g.setColour(nextBg);
        g.fillRoundedRectangle(r, 6.0f);

        if (nowNextBanner_.isUrgent && nowNextBanner_.nextKind != NowNextBannerInfo::NextKind::Idle) {
            g.setColour(nextAccent.withAlpha(0.14f));
            g.fillRoundedRectangle(r, 6.0f);
        }

        {
            juce::Graphics::ScopedSaveState state(g);
            juce::Path clip;
            clip.addRoundedRectangle(r, 6.0f);
            g.reduceClipRegion(clip);
            g.setColour(nextAccent);
            g.fillRect(r.getX(), r.getY(), 4.5f, r.getHeight());
        }

        g.setColour(nowNextBanner_.isUrgent ? nextAccent.withAlpha(0.85f) : nextAccent.withAlpha(0.55f));
        g.drawRoundedRectangle(r, 6.0f, nowNextBanner_.isUrgent ? 1.5f : 1.0f);

        auto inner = nextBox.reduced(12, 5);
        inner.removeFromLeft(2);
        const int tagW = (tagText.length() > 4) ? 50 : 42;
        auto nextTagArea = inner.removeFromLeft(tagW);
        auto tagPill = nextTagArea.withSizeKeepingCentre(tagW - 4, 19).toFloat();
        g.setColour(nextAccent.withAlpha(0.28f));
        g.fillRoundedRectangle(tagPill, 4.0f);
        g.setColour(nextAccent.brighter(0.45f));
        g.setFont(juce::Font(juce::FontOptions(9.5f, juce::Font::bold)));
        g.drawText(tagText, tagPill.toNearestInt(), juce::Justification::centred, false);

        inner.removeFromLeft(8);
        if (!nowNextBanner_.nextCountdown.empty() && inner.getWidth() > 110) {
            auto cdArea = inner.removeFromRight(std::min(104, std::max(74, inner.getWidth() / 3)));
            auto cdPill = cdArea.withSizeKeepingCentre(cdArea.getWidth(), 26).toFloat();
            if (nowNextBanner_.isUrgent) {
                g.setColour(nextAccent);
                g.fillRoundedRectangle(cdPill, 5.0f);
                g.setColour(juce::Colour(0xff111116));
            } else {
                g.setColour(nextAccent.withAlpha(0.22f));
                g.fillRoundedRectangle(cdPill, 5.0f);
                g.setColour(nextAccent.withAlpha(0.60f));
                g.drawRoundedRectangle(cdPill, 5.0f, 1.0f);
                g.setColour(nextAccent.brighter(0.40f));
            }
            g.setFont(juce::Font(juce::FontOptions(12.5f, juce::Font::bold)));
            g.drawText(nowNextBanner_.nextCountdown, cdPill.toNearestInt(), juce::Justification::centred, true);
            inner.removeFromRight(8);
        }

        if (nowNextBanner_.nextSectionBars > 0 && inner.getWidth() > 115) {
            const juce::String lenText = juce::String(nowNextBanner_.nextSectionBars) +
                                         (nowNextBanner_.nextSectionBars == 1 ? " bar" : " bars");
            auto lenArea = inner.removeFromRight(std::min(62, inner.getWidth() / 3));
            g.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::bold)));
            g.setColour(AppTheme::textLight.withAlpha(0.75f));
            g.drawText(lenText, lenArea, juce::Justification::centredRight, true);
            inner.removeFromRight(6);
        }

        // Same 20pt bold high-contrast white visibility as the NOW section name
        g.setFont(juce::Font(juce::FontOptions(20.0f, juce::Font::bold)));
        g.setColour(juce::Colours::white);
        g.drawText(displayNext, inner, juce::Justification::centredLeft, true);
    }
}

void TransportComponent::paint(juce::Graphics& g) {
    if (layoutMode_ == LayoutMode::ExpandedPanel) {
        g.fillAll(AppTheme::pageBgLive);
        auto panelBounds = getLocalBounds().toFloat().reduced(0.5f);
        g.setColour(AppTheme::pageBgLive.brighter(0.04f));
        g.fillRoundedRectangle(panelBounds, 6.0f);
        g.setColour(AppTheme::borderCol.interpolatedWith(AppTheme::tabLiveAccent, 0.28f));
        g.drawRoundedRectangle(panelBounds, 6.0f, 1.0f);

        for (const auto& box : settingGroupBoxes_) {
            if (box.bounds.isEmpty()) continue;
            auto r = box.bounds.toFloat().reduced(0.5f);
            g.setColour(AppTheme::bgPanel.withAlpha(0.78f));
            g.fillRoundedRectangle(r, 5.0f);
            g.setColour(AppTheme::borderCol.withAlpha(0.88f));
            g.drawRoundedRectangle(r, 5.0f, 1.0f);

            g.setFont(juce::FontOptions(9.5f, juce::Font::bold));
            g.setColour(AppTheme::textMuted.brighter(0.18f));
            g.drawText(box.title,
                       box.bounds.getX() + 7,
                       box.bounds.getY() + 4,
                       box.bounds.getWidth() - 14,
                       11,
                       juce::Justification::centredLeft,
                       true);
        }

        if (!transportDeckBounds_.isEmpty()) {
            auto deck = transportDeckBounds_.toFloat().reduced(0.5f);
            g.setColour(juce::Colour(0xff1a1524).withAlpha(0.78f));
            g.fillRoundedRectangle(deck, 6.0f);
            g.setColour(juce::Colour(0xff362f4a));
            g.drawRoundedRectangle(deck, 6.0f, 1.0f);

            if (transportDeckDividerY_ > transportDeckBounds_.getY() &&
                transportDeckDividerY_ < transportDeckBounds_.getBottom()) {
                g.setColour(juce::Colour(0xff2d263d));
                g.drawLine(deck.getX() + 10.0f,
                           static_cast<float>(transportDeckDividerY_) + 0.5f,
                           deck.getRight() - 10.0f,
                           static_cast<float>(transportDeckDividerY_) + 0.5f,
                           1.0f);
            }
        }

        if (!transportTrayBounds_.isEmpty()) {
            auto tray = transportTrayBounds_.toFloat().reduced(0.5f);
            const float pillR = tray.getHeight() * 0.5f;
            g.setColour(juce::Colour(0xff13101a));
            g.fillRoundedRectangle(tray, pillR);
            g.setColour(juce::Colour(0xff3a334d));
            g.drawRoundedRectangle(tray, pillR, 1.0f);
        }

        paintNowNextBanner(g, nowNextBannerBounds_);

        for (const auto& strip : faderStripBounds_) {
            if (!strip.isEmpty()) {
                auto r = strip.toFloat().reduced(0.5f);
                g.setColour(AppTheme::bgPanel);
                g.fillRoundedRectangle(r, 4.0f);
                g.setColour(AppTheme::borderCol);
                g.drawRoundedRectangle(r, 4.0f, 1.0f);
            }
        }
        return;
    }

    g.fillAll(AppTheme::bgDark.brighter(0.04f));
    g.setColour(AppTheme::borderCol);
    g.drawHorizontalLine(0, 0.0f, static_cast<float>(getWidth()));
}

void TransportComponent::resized() {
    if (layoutMode_ == LayoutMode::ExpandedPanel) {
        auto area = getLocalBounds().withTrimmedLeft(8).withTrimmedRight(8).withTrimmedTop(2).withTrimmedBottom(6);

        // Top row: Song title + artist on left, compact MD Set Note pill immediately beside them
        dockedHeaderLabel_.setVisible(false);
        auto titleBlock = area.removeFromTop(30);

        const bool showNotePill = (mdNotePill_ != nullptr) && hasActiveSongForNote_ && titleBlock.getWidth() >= 340;
        const int noteGap = showNotePill ? 14 : 0;
        const int minNoteReserve = showNotePill ? (mdNotePill_->hasNote() ? 160 : 84) : 0;

        const juce::String artistText = songArtistLabel_.getText().trim();
        const bool hasArtist = artistText.isNotEmpty() && artistText != "-";
        songArtistLabel_.setVisible(hasArtist);

        const int desiredTitleW = static_cast<int>(std::ceil(
            juce::GlyphArrangement::getStringWidth(songTitleLabel_.getFont(), songTitleLabel_.getText()))) + 6;
        const int availForHeader = std::max(120, titleBlock.getWidth() - minNoteReserve - noteGap);

        if (hasArtist) {
            const int desiredArtistW = static_cast<int>(std::ceil(
                juce::GlyphArrangement::getStringWidth(songArtistLabel_.getFont(), artistText))) + 6;
            const int maxTitleW = std::max(120, availForHeader - std::min(desiredArtistW + 10, 120));
            const int titleW = std::min(availForHeader, std::min(desiredTitleW, maxTitleW));
            songTitleLabel_.setBounds(titleBlock.removeFromLeft(titleW));
            const int gap = std::min(10, titleBlock.getWidth());
            titleBlock.removeFromLeft(gap);
            const int remForArtist = std::max(0, titleBlock.getWidth() - minNoteReserve - noteGap);
            const int artistW = std::min(desiredArtistW, remForArtist);
            songArtistLabel_.setBounds(titleBlock.removeFromLeft(artistW));
        } else {
            const int titleW = std::min(desiredTitleW, availForHeader);
            songTitleLabel_.setBounds(titleBlock.removeFromLeft(titleW));
        }

        if (mdNotePill_) {
            mdNotePill_->setVisible(showNotePill);
            if (showNotePill) {
                titleBlock.removeFromLeft(std::min(noteGap, titleBlock.getWidth()));
                const int maxPillW = std::max(74, titleBlock.getWidth());
                const int pillW = mdNotePill_->getPreferredWidth(maxPillW);
                auto pillArea = titleBlock.removeFromLeft(std::min(pillW, titleBlock.getWidth()));
                mdNotePill_->setBounds(pillArea.withSizeKeepingCentre(pillArea.getWidth(), 24).translated(0, 2));
            }
        }
        area.removeFromTop(6);

        // Split Control Band (156px tall = 3 x 48px setting rows + 2 x 6px gaps):
        // Left Half:  Row 1 [TEMPO] [KEY] [TIME SIGNATURE]
        //             Row 2 [ARRANGEMENT & CLICK TYPE] [CLICK SOUNDS]
        //             Row 3 [CHORD SHEET]              [LIVE EDITS]
        // Right Half: 2-Tier Big-Button Transport Deck (Core Studio Pill Bar top, Fade Out / Loop / AT END bottom)
        constexpr int kBoxH = 48;
        constexpr int kRowGap = 6;
        constexpr int kSplitBandH = kBoxH * 3 + kRowGap * 2; // 156px
        auto splitBand = area.removeFromTop(kSplitBandH);

        const int halfGap = 10;
        const int leftW = (splitBand.getWidth() - halfGap) / 2;
        auto leftCol = splitBand.removeFromLeft(leftW);
        splitBand.removeFromLeft(halfGap);
        auto rightCol = splitBand;

        settingGroupBoxes_.clear();

        tempoDownButton_.setVisible(true);
        tempoUpButton_.setVisible(true);
        tapTempoButton_.setVisible(true);
        keyPrefixLabel_.setVisible(false);
        arrangementBox_.setVisible(true);
        editArrangementButton_.setVisible(true);
        playbackModeBox_.setVisible(true);
        chordSheetBox_.setVisible(true);
        chordSheetBox_.setEnabled(currentChordSheets_.size() > 1);
        padAutoStartButton_.setVisible(true);
        resetToDefaultsButton_.setVisible(true);
        saveToLibraryButton_.setVisible(true);

        auto controlRowOf = [](juce::Rectangle<int> boxBounds) {
            // 4px top + 11px title + 3px gap = 18px header; 24px control height; 6px bottom = 48px total
            return juce::Rectangle<int>(boxBounds.getX() + 7,
                                        boxBounds.getY() + 18,
                                        std::max(0, boxBounds.getWidth() - 14),
                                        24);
        };

        // --- LEFT HALF ROW 1: [TEMPO] [KEY] [TIME SIGNATURE] ---
        {
            auto row1 = leftCol.removeFromTop(kBoxH);
            const int g1 = 6;
            const int avail1 = std::max(0, row1.getWidth() - g1 * 2);
            int tempoBoxW = std::clamp(static_cast<int>(std::round(avail1 * 0.49f)), 176, 268);
            int keyBoxW = std::clamp(static_cast<int>(std::round(avail1 * 0.22f)), 68, 124);
            int timeSigBoxW = std::max(80, avail1 - tempoBoxW - keyBoxW);
            if (tempoBoxW + keyBoxW + timeSigBoxW > avail1) {
                const int excess = (tempoBoxW + keyBoxW + timeSigBoxW) - avail1;
                tempoBoxW = std::max(152, tempoBoxW - excess);
                timeSigBoxW = std::max(72, avail1 - tempoBoxW - keyBoxW);
            }

            // 1. TEMPO
            {
                auto box = row1.removeFromLeft(tempoBoxW);
                settingGroupBoxes_.push_back({ "TEMPO", box });
                auto r = controlRowOf(box);
                tempoDownButton_.setBounds(r.removeFromLeft(22));
                r.removeFromLeft(2);
                tempoEditor_.setBounds(r.removeFromLeft(44));
                r.removeFromLeft(2);
                tempoUpButton_.setBounds(r.removeFromLeft(22));
                r.removeFromLeft(4);
                bpmSuffixLabel_.setBounds(r.removeFromLeft(28));
                r.removeFromLeft(5);
                tapTempoButton_.setBounds(r.removeFromLeft(std::max(34, r.getWidth())));
            }
            row1.removeFromLeft(g1);

            // 2. KEY
            {
                auto box = row1.removeFromLeft(keyBoxW);
                settingGroupBoxes_.push_back({ "KEY", box });
                keyBox_.setBounds(controlRowOf(box));
            }
            row1.removeFromLeft(g1);

            // 3. TIME SIGNATURE
            {
                auto box = row1;
                settingGroupBoxes_.push_back({ "TIME SIGNATURE", box });
                timeSigBox_.setBounds(controlRowOf(box));
                if (timeSigLockOverlay_) {
                    timeSigLockOverlay_->setBounds(timeSigBox_.getBounds());
                    if (timeSigLockOverlay_->isVisible()) timeSigLockOverlay_->toFront(false);
                }
            }
        }
        leftCol.removeFromTop(kRowGap);

        // Shared 2-column split for Row 2 and Row 3 so:
        //   CHORD SHEET aligns directly below ARRANGEMENT
        //   AMBIENT PAD aligns directly below USING
        //   LIVE EDITS aligns directly below CLICK SOUNDS
        const int g23 = 6;
        const int avail23 = std::max(0, leftCol.getWidth() - g23);
        const int colRightW = std::clamp(static_cast<int>(std::round(avail23 * 0.42f)), 184, 240);
        const int colLeftW = std::max(140, avail23 - colRightW);
        const int modeBoxW = std::clamp(colLeftW * 35 / 100, 94, 114);
        const int arrBoxW = std::max(84, colLeftW - g23 - modeBoxW);

        // --- LEFT HALF ROW 2: [ARRANGEMENT] [USING] [CLICK SOUNDS] ---
        {
            auto row2 = leftCol.removeFromTop(kBoxH);
            auto leftPair = row2.removeFromLeft(colLeftW);

            // 4a. ARRANGEMENT
            {
                auto box = leftPair.removeFromLeft(arrBoxW);
                settingGroupBoxes_.push_back({ "ARRANGEMENT", box });
                auto r = controlRowOf(box);
                const int editW = std::clamp(r.getWidth() * 26 / 100, 36, 44);
                auto editBounds = r.removeFromRight(editW);
                r.removeFromRight(4);
                arrangementBox_.setBounds(r);
                editArrangementButton_.setBounds(editBounds);
            }
            leftPair.removeFromLeft(g23);

            // 4b. USING
            {
                auto box = leftPair;
                settingGroupBoxes_.push_back({ "USING", box });
                playbackModeBox_.setBounds(controlRowOf(box));
            }
            row2.removeFromLeft(g23);

            // 5. CLICK SOUNDS
            {
                auto box = row2;
                settingGroupBoxes_.push_back({ "CLICK SOUNDS", box });
                auto r = controlRowOf(box);
                const int toggleGap = 3;
                const int innerW = std::max(0, r.getWidth() - toggleGap * 2);
                const int accW = std::clamp(innerW * 36 / 100, 56, 72);
                const int eighthW = std::clamp(innerW * 31 / 100, 48, 64);
                accentToggle_.setBounds(r.removeFromLeft(accW));
                r.removeFromLeft(toggleGap);
                eighthsToggle_.setBounds(r.removeFromLeft(eighthW));
                r.removeFromLeft(toggleGap);
                sixteenthsToggle_.setBounds(r);
            }
        }
        leftCol.removeFromTop(kRowGap);

        // --- LEFT HALF ROW 3: [CHORD SHEET] [AMBIENT PAD] [LIVE EDITS] ---
        {
            auto row3 = leftCol.removeFromTop(kBoxH);
            auto leftPair = row3.removeFromLeft(colLeftW);

            // 6a. CHORD SHEET
            {
                auto box = leftPair.removeFromLeft(arrBoxW);
                settingGroupBoxes_.push_back({ "CHORD SHEET", box });
                chordSheetBox_.setBounds(controlRowOf(box));
            }
            leftPair.removeFromLeft(g23);

            // 6b. AMBIENT PAD (Manual / Auto)
            {
                auto box = leftPair;
                settingGroupBoxes_.push_back({ "AMBIENT PAD", box });
                padAutoStartButton_.setBounds(controlRowOf(box));
            }
            row3.removeFromLeft(g23);

            // 7. LIVE EDITS (Reset + Save to Library)
            {
                auto box = row3;
                settingGroupBoxes_.push_back({ "LIVE EDITS", box });
                auto r = controlRowOf(box);
                const int btnGap = 5;
                const int resetW = std::clamp((r.getWidth() - btnGap) * 37 / 100, 56, 86);
                resetToDefaultsButton_.setBounds(r.removeFromLeft(resetW));
                r.removeFromLeft(btnGap);
                saveToLibraryButton_.setBounds(r);
            }
        }

        // --- RIGHT HALF: 2-Tier Big-Button Transport Deck ---
        const auto prevDeckBounds = transportDeckBounds_;
        const int prevDeckDividerY = transportDeckDividerY_;
        const auto prevTrayBounds = transportTrayBounds_;

        transportDeckBounds_ = rightCol;
        auto deckInner = rightCol.reduced(10, 7);

        const bool showBackToStart = isEffectiveClickOnlyMode();
        if (backToStartButton_) {
            backToStartButton_->setVisible(showBackToStart);
            backToStartButton_->setVisualStyle(TransportIconButton::VisualStyle::OuterCircle);
        }
        prevSongButton_->setVisible(true);
        prevSongButton_->setVisualStyle(TransportIconButton::VisualStyle::OuterCircle);
        skipBackButton_->setVisible(true);
        skipBackButton_->setVisualStyle(TransportIconButton::VisualStyle::PrimaryCircle);
        playPauseButton_->setVisualStyle(TransportIconButton::VisualStyle::HeroPlayCircle);
        stopButton_->setVisible(true);
        stopButton_->setVisualStyle(TransportIconButton::VisualStyle::StopCircle);
        skipForwardButton_->setVisible(true);
        skipForwardButton_->setVisualStyle(TransportIconButton::VisualStyle::PrimaryCircle);
        nextSongButton_->setVisible(true);
        nextSongButton_->setVisualStyle(TransportIconButton::VisualStyle::OuterCircle);
        fadeOutButton_->setVisible(true);
        fadeOutButton_->setVisualStyle(TransportIconButton::VisualStyle::FadePill);
        repeatSectionButton_->setVisible(true);
        repeatSectionButton_->setVisualStyle(TransportIconButton::VisualStyle::PrimaryPill);
        if (goToClickButton_) {
            goToClickButton_->setVisible(true);
            goToClickButton_->setVisualStyle(TransportIconButton::VisualStyle::PrimaryPill);
        }

        transitionBox_.setVisible(true);

        const bool showCrossfadeInput = (transitionBox_.getSelectedId() == 4);
        if (crossfadeBarsStepper_) crossfadeBarsStepper_->setVisible(showCrossfadeInput);

        // Tier 2 (bottom bar inside deck): [Fade Out] [Loop] [Go to Click]   ...   [AT END | Dropdown] [BARS | N]
        auto tier2Row = deckInner.removeFromBottom(30);
        deckInner.removeFromBottom(6);
        transportDeckDividerY_ = deckInner.getBottom();
        deckInner.removeFromBottom(6);

        {
            const int pillGap = 5;
            const int fadeW = std::clamp(tier2Row.getWidth() * 18 / 100, 74, 92);
            const int loopW = std::clamp(tier2Row.getWidth() * 14 / 100, 58, 72);
            const int goClickW = std::clamp(tier2Row.getWidth() * 20 / 100, 82, 102);
            fadeOutButton_->setBounds(tier2Row.removeFromLeft(fadeW));
            tier2Row.removeFromLeft(pillGap);
            repeatSectionButton_->setBounds(tier2Row.removeFromLeft(loopW));
            tier2Row.removeFromLeft(pillGap);
            if (goToClickButton_) {
                goToClickButton_->setBounds(tier2Row.removeFromLeft(goClickW));
            }
            tier2Row.removeFromLeft(6);

            const int xfGap = 5;
            const int xfStepperW = 78;
            const int xfInputW = showCrossfadeInput ? (xfGap + xfStepperW) : 0;
            const int maxDropdownW = std::max(96, tier2Row.getWidth() - xfInputW);
            const int dropdownW = std::min(maxDropdownW, showCrossfadeInput ? 142 : 196);
            const int totalRightW = dropdownW + xfInputW;

            auto rightGroup = tier2Row.removeFromRight(std::min(tier2Row.getWidth(), totalRightW));
            auto comboSlot = rightGroup.removeFromLeft(std::min(rightGroup.getWidth(), dropdownW));
            transitionBox_.setBounds(comboSlot.withSizeKeepingCentre(comboSlot.getWidth(), 26));
            if (showCrossfadeInput) {
                rightGroup.removeFromLeft(xfGap);
                auto stepSlot = rightGroup.removeFromLeft(std::min(rightGroup.getWidth(), xfStepperW));
                if (crossfadeBarsStepper_) crossfadeBarsStepper_->setBounds(stepSlot.withSizeKeepingCentre(stepSlot.getWidth(), 26));
            }
        }

        // Tier 1 (upper ~100px inside deck): Full-size Core Studio Pill Bar
        // [Back to Start (Click Loop)] | Prev Song | Prev Section | Play/Pause (Hero) | Stop | Next Section | Next Song
        const int availForTray = std::max(240, deckInner.getWidth());
        const float idealHeroD = 72.0f;
        const float idealMedD = 54.0f;
        const float idealOuterD = 48.0f;
        const float idealGap = 10.0f;
        const float idealPadX = 14.0f;
        const float idealPadY = 6.0f;

        const int outerCount = showBackToStart ? 3 : 2;
        const int medCount = 3; // skipBack, stop, skipForward
        const int gapCount = showBackToStart ? 6 : 5;
        const float idealTrayW = idealPadX * 2.0f + idealHeroD + idealMedD * medCount + idealOuterD * outerCount
                                 + idealGap * gapCount;
        const float idealTrayH = idealHeroD + idealPadY * 2.0f;
        const float scaleW = (idealTrayW > static_cast<float>(availForTray))
                                 ? static_cast<float>(availForTray) / idealTrayW
                                 : 1.0f;
        const float scaleH = (idealTrayH > static_cast<float>(deckInner.getHeight()))
                                 ? static_cast<float>(deckInner.getHeight()) / idealTrayH
                                 : 1.0f;
        const float scale = std::max(0.55f, std::min(scaleW, scaleH));

        const int heroCircleD = std::max(44, static_cast<int>(std::round(idealHeroD * scale)));
        const int medCircleD = std::max(34, static_cast<int>(std::round(idealMedD * scale)));
        const int outerCircleD = std::max(30, static_cast<int>(std::round(idealOuterD * scale)));
        const int btnGap = std::max(5, static_cast<int>(std::round(idealGap * scale)));
        const int trayPadX = std::max(8, static_cast<int>(std::round(idealPadX * scale)));
        const int trayPadY = std::max(4, static_cast<int>(std::round(idealPadY * scale)));

        const int trayW = trayPadX * 2 + heroCircleD + medCircleD * medCount + outerCircleD * outerCount
                          + btnGap * gapCount;
        const int trayH = std::min(deckInner.getHeight(), heroCircleD + trayPadY * 2);

        transportTrayBounds_ = deckInner.withSizeKeepingCentre(std::min(trayW, deckInner.getWidth()), trayH);

        const int centreY = transportTrayBounds_.getCentreY();
        int cursorX = transportTrayBounds_.getX() + trayPadX;

        // Place each circular button with exact visual diameter (expanding component bounds by haloPad so glows never clip)
        auto placeCircleBtn = [&](TransportIconButton* btn, int visualD, int haloPad) {
            if (!btn) return;
            const int compD = visualD + haloPad * 2;
            const int cx = cursorX + visualD / 2;
            btn->setBounds(cx - compD / 2, centreY - compD / 2, compD, compD);
            cursorX += visualD;
        };

        if (showBackToStart && backToStartButton_) {
            placeCircleBtn(backToStartButton_.get(), outerCircleD, 3);
            cursorX += btnGap;
        }
        placeCircleBtn(prevSongButton_.get(), outerCircleD, 3);
        cursorX += btnGap;
        placeCircleBtn(skipBackButton_.get(), medCircleD, 3);
        cursorX += btnGap;
        placeCircleBtn(playPauseButton_.get(), heroCircleD, 4);
        cursorX += btnGap;
        placeCircleBtn(stopButton_.get(), medCircleD, 3);
        cursorX += btnGap;
        placeCircleBtn(skipForwardButton_.get(), medCircleD, 3);
        cursorX += btnGap;
        placeCircleBtn(nextSongButton_.get(), outerCircleD, 3);

        if (prevDeckBounds != transportDeckBounds_ || prevDeckDividerY != transportDeckDividerY_ ||
            prevTrayBounds != transportTrayBounds_) {
            repaint();
        }

        area.removeFromTop(8);

        // Stage "Now & Next" Glanceable Section Banner
        nowNextBannerBounds_ = area.removeFromTop(44);
        area.removeFromTop(6);

        // Middle row: Beat Playhead / Summed Tracks Waveform (expanded into reclaimed border space)
        int playheadH = std::clamp(static_cast<int>(area.getHeight() * 0.30f), 108, 152);
        beatPlayhead_.setBounds(area.removeFromTop(playheadH));

        area.removeFromTop(anySoloActive_ ? 6 : 8);
        clearSoloBannerButton_.setVisible(anySoloActive_);
        if (anySoloActive_) {
            clearSoloBannerButton_.setBounds(area.removeFromTop(24));
            area.removeFromTop(6);
        }

        // Bottom area: Vertical Mixer Faders + Output Peak Meters on the left,
        // with collapsible right-side Lyrics / Chords Panel + attached vertical tab handle
        const bool hasTrackStrips = !trackStrips_.empty() && isUsingTracks();
        const bool showEighths = shouldShowEighthsFader();
        const bool showSixteenths = shouldShowSixteenthsFader();
        clickChannelBox_.setVisible(true);
        clickMuteButton_.setVisible(true);
        clickSoloButton_.setVisible(true);
        guideChannelBox_.setVisible(true);
        guideMuteButton_.setVisible(true);
        guideSoloButton_.setVisible(true);
        trackStripsViewport_.setVisible(hasTrackStrips);
        const bool drawerOpen = (activeRightDrawer_ != RightDrawerTab::None);
        liveChordPanel_.setVisible(activeRightDrawer_ == RightDrawerTab::Lyrics);
        ambientPadPanel_.setVisible(activeRightDrawer_ == RightDrawerTab::Pads);
        outputMeter_.setDrawerMode(true);
        outputMeter_.setVisible(activeRightDrawer_ == RightDrawerTab::Meters);
        if (lyricsToggleTab_) {
            lyricsToggleTab_->setVisible(true);
            lyricsToggleTab_->setExpanded(activeRightDrawer_ == RightDrawerTab::Lyrics);
        }
        if (padsToggleTab_) {
            padsToggleTab_->setVisible(true);
            padsToggleTab_->setExpanded(activeRightDrawer_ == RightDrawerTab::Pads);
            padsToggleTab_->setLiveActiveGlow(audioEngine_.isAmbientPadEnabled());
            padsToggleTab_->setStatusDotActive(audioEngine_.isAmbientPadAudible());
        }
        if (metersToggleTab_) {
            metersToggleTab_->setVisible(true);
            metersToggleTab_->setExpanded(activeRightDrawer_ == RightDrawerTab::Meters);
        }
        updateSubdivisionFaderVisibility();

        auto layoutBaseStrip = [](juce::Rectangle<int> strip,
                                  juce::Label& lbl,
                                  juce::ComboBox* chBox,
                                  juce::TextButton* muteBtn,
                                  juce::TextButton* soloBtn,
                                  juce::Slider& slider) {
            auto inner = strip.reduced(3, 4);
            // 30px header + 2px gap = 32px total (exact match to Click's 2-line header so all dB dashes align)
            auto lblArea = inner.removeFromTop(30);
            lbl.setBounds(lblArea);
            lbl.setBorderSize(juce::BorderSize<int>(0, 1, 0, 1));
            lbl.setMinimumHorizontalScale(1.0f);
            {
                const float widthCap = std::clamp(10.0f + (static_cast<float>(strip.getWidth()) - 44.0f) * 0.11f, 10.0f, 13.5f);
                lbl.setFont(AppTheme::fitFontToWidth(lbl.getText(),
                                                     static_cast<float>(std::max(1, lblArea.getWidth() - 2)),
                                                     widthCap,
                                                     8.0f,
                                                     true));
            }
            inner.removeFromTop(2);
            auto chArea = inner.removeFromBottom(20);
            if (chBox != nullptr) {
                chBox->setBounds(chArea);
            }
            inner.removeFromBottom(3);
            auto msRow = inner.removeFromBottom(18);
            if (muteBtn != nullptr && soloBtn != nullptr) {
                const int halfW = std::max(14, (msRow.getWidth() - 3) / 2);
                muteBtn->setBounds(msRow.removeFromLeft(halfW));
                msRow.removeFromLeft(3);
                soloBtn->setBounds(msRow);
            }
            inner.removeFromBottom(3);
            slider.setBounds(inner);
        };

        auto layoutClickStrip = [&](juce::Rectangle<int> strip) {
            auto inner = strip.reduced(3, 4);
            auto titleArea = inner.removeFromTop(16);
            clickLabel_.setBounds(titleArea);
            clickLabel_.setBorderSize(juce::BorderSize<int>(0, 1, 0, 1));
            clickLabel_.setMinimumHorizontalScale(1.0f);
            {
                const float widthCap = std::clamp(8.5f + (static_cast<float>(strip.getWidth()) - 44.0f) * 0.10f, 8.5f, 11.5f);
                clickLabel_.setFont(AppTheme::fitFontToWidth(clickLabel_.getText(),
                                                             static_cast<float>(std::max(1, titleArea.getWidth() - 2)),
                                                             widthCap,
                                                             7.5f,
                                                             true));
            }
            inner.removeFromTop(1);
            auto subTitleRow = inner.removeFromTop(13);
            inner.removeFromTop(2);

            auto chArea = inner.removeFromBottom(20);
            clickChannelBox_.setBounds(chArea);
            inner.removeFromBottom(3);
            auto msRow = inner.removeFromBottom(18);
            {
                const int halfW = std::max(14, (msRow.getWidth() - 3) / 2);
                clickMuteButton_.setBounds(msRow.removeFromLeft(halfW));
                msRow.removeFromLeft(3);
                clickSoloButton_.setBounds(msRow);
            }
            inner.removeFromBottom(3);

            struct SubFader {
                juce::Label* subLabel;
                juce::Slider* slider;
            };
            std::vector<SubFader> subs;
            subs.push_back({ &quarterClickSubLabel_, &clickSlider_ });
            if (showEighths) subs.push_back({ &eighthClickLabel_, &eighthClickSlider_ });
            if (showSixteenths) subs.push_back({ &sixteenthClickLabel_, &sixteenthClickSlider_ });

            const int nSub = static_cast<int>(subs.size());
            const int subGap = (nSub > 1) ? 2 : 0;
            const int availSubW = std::max(1, inner.getWidth() - subGap * (nSub - 1));
            const int colW = availSubW / nSub;
            const int remSub = availSubW - colW * nSub;

            for (int i = 0; i < nSub; ++i) {
                const int w = colW + (i < remSub ? 1 : 0);
                auto lblCell = (i == nSub - 1) ? subTitleRow : subTitleRow.removeFromLeft(w);
                auto slCell = (i == nSub - 1) ? inner : inner.removeFromLeft(w);
                if (i < nSub - 1) {
                    subTitleRow.removeFromLeft(subGap);
                    inner.removeFromLeft(subGap);
                }

                auto* lbl = subs[static_cast<size_t>(i)].subLabel;
                lbl->setBounds(lblCell);
                lbl->setBorderSize(juce::BorderSize<int>(0, 1, 0, 1));
                lbl->setMinimumHorizontalScale(1.0f);
                lbl->setJustificationType(juce::Justification::centred);
                lbl->setColour(juce::Label::textColourId, AppTheme::textMuted.brighter(0.25f));
                lbl->setFont(AppTheme::fitFontToWidth(lbl->getText(),
                                                      static_cast<float>(std::max(1, lblCell.getWidth() - 2)),
                                                      9.5f,
                                                      7.0f,
                                                      true));
                subs[static_cast<size_t>(i)].slider->setBounds(slCell);
            }
        };

        const int fixedCount = 3; // Master, Click (unified Quart / 8th / 16th), Guide
        const int stripGap = drawerOpen ? 4 : 6;
        const int meterChannels = std::max(2, lastDeviceChannelCount_);
        const int totalW = area.getWidth();
        const int tabGap = 5;
        const int maxCombinedH = std::max(120, area.getHeight() - 6);
        const int singleTabH = std::clamp((maxCombinedH - tabGap * 2) / 3, 40, 102);
        const int totalTabsH = singleTabH * 3 + tabGap * 2;
        const int tabsTopY = area.getY() + std::max(0, (area.getHeight() - totalTabsH) / 2);
        const int lyricsTabY = tabsTopY;
        const int padsTabY = tabsTopY + singleTabH + tabGap;
        const int metersTabY = tabsTopY + (singleTabH + tabGap) * 2;

        juce::Rectangle<int> leftBlock;
        if (drawerOpen) {
            const int panelGap = 8;
            const int tabW = 24;
            int targetDrawerW = static_cast<int>(std::round(getWidth() * 0.40f));
            if (activeRightDrawer_ == RightDrawerTab::Pads) {
                targetDrawerW = std::clamp(static_cast<int>(std::round(getWidth() * 0.30f)), 260, 340);
            } else if (activeRightDrawer_ == RightDrawerTab::Meters) {
                const int maxMeterW = static_cast<int>(std::round(getWidth() * 0.45f));
                targetDrawerW = std::min(maxMeterW, OutputMeterComponent::getPreferredDrawerWidth(meterChannels));
            }
            const int drawerW = std::clamp(targetDrawerW, 0, std::max(0, totalW - panelGap - tabW - 180));
            const int leftBlockW = std::max(0, totalW - panelGap - tabW - drawerW);

            leftBlock = area.removeFromLeft(std::min(leftBlockW, totalW));
            area.removeFromLeft(std::min(panelGap, area.getWidth()));

            auto tabCol = area.removeFromLeft(std::min(tabW, area.getWidth()));
            if (lyricsToggleTab_) {
                const int extra = (activeRightDrawer_ == RightDrawerTab::Lyrics) ? 1 : 0;
                lyricsToggleTab_->setBounds(tabCol.getX(), lyricsTabY, tabCol.getWidth() + extra, singleTabH);
            }
            if (padsToggleTab_) {
                const int extra = (activeRightDrawer_ == RightDrawerTab::Pads) ? 1 : 0;
                padsToggleTab_->setBounds(tabCol.getX(), padsTabY, tabCol.getWidth() + extra, singleTabH);
            }
            if (metersToggleTab_) {
                const int extra = (activeRightDrawer_ == RightDrawerTab::Meters) ? 1 : 0;
                metersToggleTab_->setBounds(tabCol.getX(), metersTabY, tabCol.getWidth() + extra, singleTabH);
            }
            if (activeRightDrawer_ == RightDrawerTab::Lyrics) {
                liveChordPanel_.setBounds(area);
            } else if (activeRightDrawer_ == RightDrawerTab::Pads) {
                ambientPadPanel_.setBounds(area);
            } else if (activeRightDrawer_ == RightDrawerTab::Meters) {
                outputMeter_.setBounds(area);
            }
        } else {
            // Collapsed: attach all three vertical pull-tabs flush against the right edge of the Live panel
            const int tabW = 28;
            const int tabX = getWidth() - tabW - 1;
            if (lyricsToggleTab_) {
                lyricsToggleTab_->setBounds(tabX, lyricsTabY, tabW, singleTabH);
            }
            if (padsToggleTab_) {
                padsToggleTab_->setBounds(tabX, padsTabY, tabW, singleTabH);
            }
            if (metersToggleTab_) {
                metersToggleTab_->setBounds(tabX, metersTabY, tabW, singleTabH);
            }
            const int rightTrim = std::max(0, (area.getRight() - tabX) + 8);
            leftBlock = area.withTrimmedRight(rightTrim);
        }

        fadersAndMetersBounds_ = leftBlock;
        auto mixerArea = leftBlock;
        faderStripBounds_.clear();
        faderStripBounds_.reserve(fixedCount);

        const int trackCount = hasTrackStrips ? static_cast<int>(trackStrips_.size()) : 0;
        const int totalStrips = fixedCount + trackCount;
        const int availForStrips = std::max(0, mixerArea.getWidth() - stripGap * (totalStrips - 1));
        const int minStripW = hasTrackStrips ? 48 : 36;

        const int numClickFaders = 1 + (showEighths ? 1 : 0) + (showSixteenths ? 1 : 0);
        constexpr int kMinSubFaderW = 36;
        const int minClickBoxW = (numClickFaders == 1)
                                     ? minStripW
                                     : std::max(minStripW, 6 + numClickFaders * kMinSubFaderW + (numClickFaders - 1) * 2);

        const int evenW = availForStrips / totalStrips;
        int masterW = 0;
        int clickBoxW = 0;
        int guideW = 0;
        int trackStripW = 0;
        int trackRemPx = 0;

        if (evenW >= minClickBoxW) {
            // All fader boxes (Master, Click, Guide, and Tracks) share the exact same width
            const int baseW = std::max(minStripW, evenW);
            const int totalRem = std::max(0, availForStrips - baseW * totalStrips);
            masterW = baseW + (0 < totalRem ? 1 : 0);
            clickBoxW = baseW + (1 < totalRem ? 1 : 0);
            guideW = baseW + (2 < totalRem ? 1 : 0);
            trackStripW = baseW;
            trackRemPx = std::max(0, totalRem - 3);
        } else {
            // Only widen Click box when its 2-3 sub-faders physically cannot fit in evenW
            clickBoxW = hasTrackStrips
                            ? minClickBoxW
                            : std::min(minClickBoxW, std::max(minStripW, availForStrips - (fixedCount - 1) * minStripW));
            const int otherCount = std::max(1, totalStrips - 1);
            const int otherAvail = std::max(0, availForStrips - clickBoxW);
            const int otherEvenW = otherAvail / otherCount;
            const bool needsScroll = hasTrackStrips && (otherEvenW < minStripW);
            const int otherBaseW = needsScroll ? minStripW : std::max(minStripW, otherEvenW);
            const int otherRem = needsScroll ? 0 : std::max(0, otherAvail - otherBaseW * otherCount);
            masterW = otherBaseW + (0 < otherRem ? 1 : 0);
            guideW = otherBaseW + (1 < otherRem ? 1 : 0);
            trackStripW = otherBaseW;
            trackRemPx = std::max(0, otherRem - 2);
        }

        // 1. Master strip
        {
            auto rect = mixerArea.removeFromLeft(masterW);
            mixerArea.removeFromLeft(stripGap);
            faderStripBounds_.push_back(rect);
            layoutBaseStrip(rect, masterLabel_, nullptr, nullptr, nullptr, masterSlider_);
        }
        // 2. Unified Click strip (Quart + optional 8th & 16th)
        {
            auto rect = mixerArea.removeFromLeft(clickBoxW);
            mixerArea.removeFromLeft(stripGap);
            faderStripBounds_.push_back(rect);
            layoutClickStrip(rect);
        }
        // 3. Guide strip
        {
            auto rect = hasTrackStrips ? mixerArea.removeFromLeft(guideW) : mixerArea;
            if (hasTrackStrips) mixerArea.removeFromLeft(stripGap);
            faderStripBounds_.push_back(rect);
            layoutBaseStrip(rect, guideLabel_, &guideChannelBox_, &guideMuteButton_, &guideSoloButton_, guideSlider_);
        }

        if (hasTrackStrips) {
            trackStripsViewport_.setBounds(mixerArea);
            layoutTrackStrips(mixerArea.getWidth(),
                              mixerArea.getHeight(),
                              stripGap,
                              trackStripW,
                              trackRemPx);
        }
        return;
    }

    settingGroupBoxes_.clear();
    transportDeckBounds_ = {};
    transportDeckDividerY_ = -1;
    transportTrayBounds_ = {};
    nowNextBannerBounds_ = {};
    fadersAndMetersBounds_ = {};
    if (backToStartButton_) backToStartButton_->setVisualStyle(TransportIconButton::VisualStyle::DockedRect);
    prevSongButton_->setVisualStyle(TransportIconButton::VisualStyle::DockedRect);
    skipBackButton_->setVisualStyle(TransportIconButton::VisualStyle::DockedRect);
    playPauseButton_->setVisualStyle(TransportIconButton::VisualStyle::DockedRect);
    stopButton_->setVisualStyle(TransportIconButton::VisualStyle::DockedRect);
    fadeOutButton_->setVisualStyle(TransportIconButton::VisualStyle::DockedRect);
    repeatSectionButton_->setVisualStyle(TransportIconButton::VisualStyle::DockedRect);
    skipForwardButton_->setVisualStyle(TransportIconButton::VisualStyle::DockedRect);
    nextSongButton_->setVisualStyle(TransportIconButton::VisualStyle::DockedRect);
    clearSoloBannerButton_.setVisible(false);
    if (mdNotePill_) mdNotePill_->setVisible(false);
    liveChordPanel_.setVisible(false);
    ambientPadPanel_.setVisible(false);
    outputMeter_.setDrawerMode(false);
    outputMeter_.setVisible(true);
    if (lyricsToggleTab_) lyricsToggleTab_->setVisible(false);
    if (padsToggleTab_) padsToggleTab_->setVisible(false);
    if (metersToggleTab_) metersToggleTab_->setVisible(false);
    faderStripBounds_.clear();
    dockedHeaderLabel_.setVisible(true);
    resetToDefaultsButton_.setVisible(false);
    saveToLibraryButton_.setVisible(false);
    if (backToStartButton_) backToStartButton_->setVisible(false);
    prevSongButton_->setVisible(true);
    nextSongButton_->setVisible(true);
    transitionBox_.setVisible(false);
    if (crossfadeBarsStepper_) crossfadeBarsStepper_->setVisible(false);
    tempoDownButton_.setVisible(false);
    tempoUpButton_.setVisible(false);
    tapTempoButton_.setVisible(false);
    skipBackButton_->setVisible(true);
    fadeOutButton_->setVisible(true);
    repeatSectionButton_->setVisible(true);
    if (goToClickButton_) goToClickButton_->setVisible(false);
    skipForwardButton_->setVisible(true);
    arrangementBox_.setVisible(true);
    editArrangementButton_.setVisible(false);
    playbackModeBox_.setVisible(false);
    chordSheetBox_.setVisible(false);
    padAutoStartButton_.setVisible(false);
    clickChannelBox_.setVisible(false);
    clickMuteButton_.setVisible(false);
    clickSoloButton_.setVisible(false);
    guideChannelBox_.setVisible(false);
    guideMuteButton_.setVisible(false);
    guideSoloButton_.setVisible(false);
    trackStripsViewport_.setVisible(false);
    updateSubdivisionFaderVisibility();

    auto area = getLocalBounds().reduced(12, 6);
    dockedHeaderLabel_.setBounds(area.removeFromTop(14));
    area.removeFromTop(4);

    // Left controls: Prev Song | Skip Back | Play/Pause | Stop | Fade Out | Repeat Section | Skip Forward | Next Song
    auto btnArea = area.removeFromLeft(266).withSizeKeepingCentre(266, 36);
    prevSongButton_->setBounds(btnArea.removeFromLeft(26));
    btnArea.removeFromLeft(4);
    skipBackButton_->setBounds(btnArea.removeFromLeft(26));
    btnArea.removeFromLeft(4);
    playPauseButton_->setBounds(btnArea.removeFromLeft(40));
    btnArea.removeFromLeft(4);
    stopButton_->setBounds(btnArea.removeFromLeft(28));
    btnArea.removeFromLeft(4);
    fadeOutButton_->setBounds(btnArea.removeFromLeft(28));
    btnArea.removeFromLeft(4);
    repeatSectionButton_->setBounds(btnArea.removeFromLeft(26));
    btnArea.removeFromLeft(4);
    skipForwardButton_->setBounds(btnArea.removeFromLeft(26));
    btnArea.removeFromLeft(4);
    nextSongButton_->setBounds(btnArea);

    area.removeFromLeft(8);

    // Song info column
    songArtistLabel_.setVisible(true);
    auto infoArea = area.removeFromLeft(444);
    songTitleLabel_.setBounds(infoArea.removeFromTop(20));
    songArtistLabel_.setBounds(infoArea.removeFromTop(15));
    infoArea.removeFromTop(5);
    auto badgeRow = infoArea.removeFromTop(22);
    keyPrefixLabel_.setVisible(false);
    tempoEditor_.setBounds(badgeRow.removeFromLeft(34));
    badgeRow.removeFromLeft(2);
    bpmSuffixLabel_.setBounds(badgeRow.removeFromLeft(24));
    badgeRow.removeFromLeft(4);
    keyBox_.setBounds(badgeRow.removeFromLeft(50));
    badgeRow.removeFromLeft(4);
    timeSigBox_.setBounds(badgeRow.removeFromLeft(50));
    if (timeSigLockOverlay_) {
        timeSigLockOverlay_->setBounds(timeSigBox_.getBounds());
        if (timeSigLockOverlay_->isVisible()) timeSigLockOverlay_->toFront(false);
    }
    badgeRow.removeFromLeft(4);
    arrangementBox_.setBounds(badgeRow.removeFromLeft(90));
    badgeRow.removeFromLeft(2);
    accentToggle_.setBounds(badgeRow.removeFromLeft(60));
    badgeRow.removeFromLeft(2);
    eighthsToggle_.setBounds(badgeRow.removeFromLeft(50));
    badgeRow.removeFromLeft(2);
    sixteenthsToggle_.setBounds(badgeRow.removeFromLeft(52));

    area.removeFromLeft(8);

    // Center: Beat playhead
    auto playheadArea = area.removeFromLeft(132);
    beatPlayhead_.setBounds(playheadArea.withSizeKeepingCentre(128, 60));

    area.removeFromLeft(8);

    // Right: Output Peak Meter
    auto meterArea = area.removeFromRight(126);
    outputMeter_.setBounds(meterArea);

    area.removeFromRight(12);

    // Volume sliders
    auto slidersArea = area;
    int sliderH = 18;
    int gap = 4;

    auto row1 = slidersArea.removeFromTop(sliderH);
    masterLabel_.setBounds(row1.removeFromLeft(45));
    masterSlider_.setBounds(row1);

    slidersArea.removeFromTop(gap);
    auto row2 = slidersArea.removeFromTop(sliderH);
    const bool showEighths = shouldShowEighthsFader();
    const bool showSixteenths = shouldShowSixteenthsFader();
    const int clickCols = 1 + (showEighths ? 1 : 0) + (showSixteenths ? 1 : 0);
    if (clickCols == 1) {
        clickLabel_.setBounds(row2.removeFromLeft(45));
        clickSlider_.setBounds(row2);
    } else {
        int colW = (row2.getWidth() - 6 * (clickCols - 1)) / clickCols;
        auto c0 = row2.removeFromLeft(colW);
        clickLabel_.setBounds(c0.removeFromLeft(34));
        clickSlider_.setBounds(c0);
        if (showEighths) {
            row2.removeFromLeft(6);
            auto c1 = showSixteenths ? row2.removeFromLeft(colW) : row2;
            eighthClickLabel_.setBounds(c1.removeFromLeft(26));
            eighthClickSlider_.setBounds(c1);
        }
        if (showSixteenths) {
            row2.removeFromLeft(6);
            sixteenthClickLabel_.setBounds(row2.removeFromLeft(30));
            sixteenthClickSlider_.setBounds(row2);
        }
    }

    slidersArea.removeFromTop(gap);
    auto row3 = slidersArea.removeFromTop(sliderH);
    guideLabel_.setBounds(row3.removeFromLeft(45));
    guideSlider_.setBounds(row3);
}

} // namespace tracks
