#include "OutputMeterComponent.h"
#include "../../Common/AppTheme.h"
#include <cmath>
#include <algorithm>

namespace tracks {

OutputMeterComponent::OutputMeterComponent() {
    setOpaque(false);
    peaks_.assign(2, 0.0f);
}

void OutputMeterComponent::setDrawerMode(bool enabled) {
    if (drawerMode_ != enabled) {
        drawerMode_ = enabled;
        repaint();
    }
}

int OutputMeterComponent::getPreferredDrawerWidth(int numChannels) {
    const int ch = std::max(2, numChannels);
    const int perCh = (ch <= 4) ? 30 : (ch <= 8 ? 26 : (ch <= 16 ? 22 : 18));
    // 20px outer padding + 24px dB scale column + channel bars
    return std::clamp(44 + ch * perCh, 116, 480);
}

void OutputMeterComponent::updatePeaks(const std::vector<float>& peaks) {
    bool changed = (peaks.size() != peaks_.size());
    if (!changed) {
        for (size_t i = 0; i < peaks.size(); ++i) {
            if (std::abs(peaks[i] - peaks_[i]) > 0.0005f) {
                changed = true;
                break;
            }
        }
    }
    if (!changed) return;
    peaks_ = peaks;
    repaint();
}

void OutputMeterComponent::paint(juce::Graphics& g) {
    auto bounds = getLocalBounds().toFloat();

    if (drawerMode_) {
        auto r = bounds.reduced(0.5f);
        g.setColour(juce::Colour(0xFF131620));
        g.fillRoundedRectangle(r, 6.0f);
        g.setColour(AppTheme::borderCol.interpolatedWith(AppTheme::accentGreen, 0.35f));
        g.drawRoundedRectangle(r, 6.0f, 1.0f);

        const int numChannels = std::max(1, static_cast<int>(peaks_.size()));

        // Header bar matching Lyrics & Pads drawer styling
        auto hdr = getLocalBounds().reduced(10, 0).removeFromTop(32);
        g.setFont(juce::Font(juce::FontOptions(11.5f, juce::Font::bold)));
        g.setColour(AppTheme::accentGreen.brighter(0.30f));
        g.drawText("METERS", hdr.removeFromLeft(62), juce::Justification::centredLeft, false);

        const juce::String chBadge = juce::String(numChannels) + " CH";
        const int badgeW = (numChannels >= 10) ? 38 : 34;
        auto badgeRect = hdr.removeFromRight(badgeW).withSizeKeepingCentre(badgeW, 18).toFloat();
        g.setColour(AppTheme::accentGreen.withAlpha(0.18f));
        g.fillRoundedRectangle(badgeRect, 4.0f);
        g.setColour(AppTheme::accentGreen.withAlpha(0.65f));
        g.drawRoundedRectangle(badgeRect, 4.0f, 1.0f);
        g.setFont(juce::Font(juce::FontOptions(9.0f, juce::Font::bold)));
        g.setColour(AppTheme::accentGreen.brighter(0.35f));
        g.drawText(chBadge, badgeRect.toNearestInt(), juce::Justification::centred, false);

        g.setColour(AppTheme::borderCol.withAlpha(0.7f));
        g.drawHorizontalLine(32, 8.0f, static_cast<float>(getWidth() - 8));

        if (peaks_.empty()) return;

        auto content = bounds.withTrimmedTop(38.0f).reduced(8.0f, 6.0f);
        const float labelH = 14.0f;
        const float meterH = std::max(24.0f, content.getHeight() - labelH - 4.0f);
        const float meterY = content.getY();

        // Compact dB scale on the left when wide enough
        const bool showScale = (content.getWidth() >= 86.0f);
        const float scaleW = showScale ? 22.0f : 0.0f;
        if (showScale) {
            static constexpr float kTicksDb[] = { 0.0f, -6.0f, -12.0f, -24.0f, -36.0f };
            g.setFont(juce::Font(juce::FontOptions(8.5f, juce::Font::plain)));
            for (float dbTick : kTicksDb) {
                const float norm = std::clamp((dbTick + 48.0f) / 48.0f, 0.0f, 1.0f);
                const float y = meterY + meterH * (1.0f - norm);
                g.setColour(AppTheme::textMuted.withAlpha(0.72f));
                g.drawText(juce::String(static_cast<int>(dbTick)),
                           static_cast<int>(content.getX()),
                           static_cast<int>(y - 5.0f),
                           static_cast<int>(scaleW - 3.0f),
                           11,
                           juce::Justification::centredRight,
                           false);
                g.setColour(AppTheme::borderCol.withAlpha(0.35f));
                g.drawHorizontalLine(static_cast<int>(std::round(y)),
                                     content.getX() + scaleW,
                                     content.getRight());
            }
        }

        const float barsX = content.getX() + scaleW + (showScale ? 2.0f : 0.0f);
        const float barsW = std::max(12.0f, content.getRight() - barsX);
        const float barGap = (numChannels > 12) ? 3.0f : 5.0f;
        const float totalGaps = static_cast<float>(numChannels - 1) * barGap;
        const float barW = std::max(5.0f, (barsW - totalGaps) / static_cast<float>(numChannels));

        for (int ch = 0; ch < numChannels; ++ch) {
            const float x = barsX + static_cast<float>(ch) * (barW + barGap);

            g.setColour(AppTheme::bgInput);
            g.fillRoundedRectangle(x, meterY, barW, meterH, 2.5f);

            const float linear = std::clamp(peaks_[static_cast<size_t>(ch)], 0.0f, 1.0f);
            const float db = (linear > 0.00001f) ? 20.0f * std::log10(linear) : -60.0f;
            const float norm = std::clamp((db + 48.0f) / 48.0f, 0.0f, 1.0f);

            if (norm > 0.001f) {
                const float fillH = norm * meterH;
                const float fillY = meterY + meterH - fillH;

                juce::Colour barCol = AppTheme::accentGreen;
                if (db > -1.0f) barCol = AppTheme::dangerRed;
                else if (db > -6.0f) barCol = AppTheme::warningAmber;

                g.setColour(barCol);
                g.fillRoundedRectangle(x, fillY, barW, fillH, 2.5f);
            }

            g.setFont(juce::Font(juce::FontOptions(numChannels > 16 ? 8.0f : 9.5f, juce::Font::bold)));
            g.setColour(AppTheme::textMuted);
            g.drawText(juce::String(ch + 1),
                       static_cast<int>(x - 2.0f),
                       static_cast<int>(meterY + meterH + 3.0f),
                       static_cast<int>(barW + 4.0f),
                       static_cast<int>(labelH),
                       juce::Justification::centred,
                       false);
        }
        return;
    }

    // Compact DockedBar style (Song Library / Settings bottom bar)
    g.setColour(AppTheme::bgPanel);
    g.fillRoundedRectangle(bounds, 4.0f);
    g.setColour(AppTheme::borderCol);
    g.drawRoundedRectangle(bounds, 4.0f, 1.0f);

    if (peaks_.empty()) return;

    int numChannels = static_cast<int>(peaks_.size());
    float pad = 6.0f;
    float contentX = bounds.getX() + pad;
    float contentY = bounds.getY() + pad;
    float contentW = bounds.getWidth() - pad * 2.0f;
    float contentH = bounds.getHeight() - pad * 2.0f;

    float labelH = 12.0f;
    float meterH = contentH - labelH - 4.0f;

    float barGap = 4.0f;
    float totalGaps = static_cast<float>(numChannels - 1) * barGap;
    float barW = std::max(4.0f, (contentW - totalGaps) / static_cast<float>(numChannels));

    for (int ch = 0; ch < numChannels; ++ch) {
        float x = contentX + static_cast<float>(ch) * (barW + barGap);
        float meterY = contentY;

        g.setColour(AppTheme::bgInput);
        g.fillRoundedRectangle(x, meterY, barW, meterH, 2.0f);

        float linear = std::clamp(peaks_[static_cast<size_t>(ch)], 0.0f, 1.0f);
        float db = (linear > 0.00001f) ? 20.0f * std::log10(linear) : -60.0f;
        float norm = std::clamp((db + 48.0f) / 48.0f, 0.0f, 1.0f);

        if (norm > 0.001f) {
            float fillH = norm * meterH;
            float fillY = meterY + meterH - fillH;

            juce::Colour barCol = AppTheme::accentGreen;
            if (db > -1.0f) {
                barCol = AppTheme::dangerRed;
            } else if (db > -6.0f) {
                barCol = AppTheme::warningAmber;
            }

            g.setColour(barCol);
            g.fillRoundedRectangle(x, fillY, barW, fillH, 2.0f);
        }

        g.setFont(juce::Font(juce::FontOptions(9.0f, juce::Font::bold)));
        g.setColour(AppTheme::textMuted);
        g.drawText(juce::String(ch + 1), x - 2.0f, contentY + meterH + 4.0f, barW + 4.0f, labelH, juce::Justification::centred);
    }
}

} // namespace tracks
