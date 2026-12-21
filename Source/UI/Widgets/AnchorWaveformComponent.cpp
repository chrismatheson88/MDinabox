#include "AnchorWaveformComponent.h"
#include "../../Common/AppTheme.h"
#include "../../Audio/TempoMap.h"
#include "../../Services/AudioAttachmentService.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <iomanip>
#include <sstream>

namespace fs = std::filesystem;

namespace tracks {

namespace {
constexpr int kOverviewBins = 4096;
constexpr double kMaxZoom = 160.0;
} // namespace

// =============================================================================
// WaveformCanvas
// =============================================================================

AnchorWaveformComponent::WaveformCanvas::WaveformCanvas(AnchorWaveformComponent& owner)
    : owner_(owner) {
    setOpaque(false);
}

void AnchorWaveformComponent::WaveformCanvas::paint(juce::Graphics& g) {
    auto bounds = getLocalBounds().toFloat();
    g.setColour(AppTheme::bgInput);
    g.fillRoundedRectangle(bounds, 4.0f);
    g.setColour(AppTheme::borderCol);
    g.drawRoundedRectangle(bounds.reduced(0.5f), 4.0f, 1.0f);

    if (owner_.durationSeconds_ <= 0.0 || owner_.waveformPeaks_.empty()) {
        g.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::italic)));
        g.setColour(AppTheme::textMuted);
        g.drawText("Attach an audio folder or extract YouTube stems to view the waveform and set a beat-grid anchor.",
                   bounds.reduced(16.0f), juce::Justification::centred, true);
        return;
    }

    const float rulerTopH = 18.0f;
    const float rulerBotH = 16.0f;
    auto inner = bounds.reduced(1.0f);
    auto topRuler = inner.removeFromTop(rulerTopH);
    auto botRuler = inner.removeFromBottom(rulerBotH);
    auto waveArea = inner;

    // Top bar ruler background
    g.setColour(AppTheme::bgPanel.darker(0.18f));
    g.fillRect(topRuler);
    g.setColour(AppTheme::borderCol.withAlpha(0.6f));
    g.drawHorizontalLine(static_cast<int>(std::round(topRuler.getBottom())), topRuler.getX(), topRuler.getRight());

    // Bottom time ruler background
    g.setColour(AppTheme::bgPanel.darker(0.18f));
    g.fillRect(botRuler);
    g.setColour(AppTheme::borderCol.withAlpha(0.6f));
    g.drawHorizontalLine(static_cast<int>(std::round(botRuler.getY())), botRuler.getX(), botRuler.getRight());

    const double visibleDur = std::max(0.05, owner_.durationSeconds_ / std::max(1.0, owner_.zoomFactor_));
    const double viewStart = owner_.viewStartSeconds_;
    const double viewEnd = viewStart + visibleDur;

    // 1. Beat-grid lines radiating forward and backward from anchorSeconds_
    int pulsesPerBar = 4;
    bool isComp68 = false;
    bool isComp128 = false;
    const double secPerPulse = owner_.secondsPerPulse(pulsesPerBar, isComp68, isComp128);
    const double secPerBar = secPerPulse * static_cast<double>(pulsesPerBar);

    if (secPerBar > 1e-4) {
        // Subtle tint for pre-anchor audio (still plays! just visually distinguishes before vs from anchor)
        const float anchorX = static_cast<float>(owner_.timeToX(owner_.anchorSeconds_, waveArea));
        if (anchorX > waveArea.getX()) {
            const float preW = std::min(waveArea.getWidth(), anchorX - waveArea.getX());
            g.setColour(AppTheme::bgDark.withAlpha(0.28f));
            g.fillRect(waveArea.getX(), waveArea.getY(), preW, waveArea.getHeight());
        }

        if (owner_.anchorTempoMap_.hasAnyAutomation()) {
            constexpr double kGridRate = 48000.0;
            const double anchorMapSec = static_cast<double>(owner_.anchorTempoMap_.barToFrame(std::max(0, owner_.anchorBar_ - 1))) / kGridRate;
            const double mapOriginSec = owner_.anchorSeconds_ - anchorMapSec;

            // Find approximate visible musical bar range
            const double relStartFrames = (viewStart - mapOriginSec) * kGridRate;
            const double relEndFrames = (viewEnd - mapOriginSec) * kGridRate;
            int firstMusicalBar = 1;
            if (relStartFrames < 0.0) {
                firstMusicalBar = 1 + static_cast<int>(std::floor((viewStart - mapOriginSec) / secPerBar)) - 1;
            } else {
                firstMusicalBar = std::max(1, static_cast<int>(std::floor(owner_.anchorTempoMap_.frameToBarDouble(static_cast<int64_t>(std::llround(relStartFrames))))) + 1 - 1);
            }
            int lastMusicalBar = 1;
            if (relEndFrames <= 0.0) {
                lastMusicalBar = 1 + static_cast<int>(std::ceil((viewEnd - mapOriginSec) / secPerBar)) + 1;
            } else {
                lastMusicalBar = std::max(1, static_cast<int>(std::ceil(owner_.anchorTempoMap_.frameToBarDouble(static_cast<int64_t>(std::llround(relEndFrames))))) + 2);
            }

            const double pxPerBarApprox = (secPerBar / visibleDur) * static_cast<double>(waveArea.getWidth());
            int barStep = 1;
            if (pxPerBarApprox < 8.0) barStep = 4;
            if (pxPerBarApprox < 3.0) barStep = 8;
            int barLabelStep = 1;
            if (pxPerBarApprox < 40.0) barLabelStep = 2;
            if (pxPerBarApprox < 20.0) barLabelStep = 4;
            if (pxPerBarApprox < 10.0) barLabelStep = 8;
            if (pxPerBarApprox < 5.0) barLabelStep = 16;

            // Beat lines inside each visible bar
            for (int mb = firstMusicalBar; mb <= lastMusicalBar; ++mb) {
                const double barStartSec = owner_.musicalBarToSeconds(mb);
                const double barEndSec = owner_.musicalBarToSeconds(mb + 1);
                if (barEndSec < viewStart || barStartSec > viewEnd) continue;

                const auto meter = (mb >= 1) ? owner_.anchorTempoMap_.getMeterAtBar(mb - 1)
                                             : owner_.anchorTempoMap_.getMeterAtBar(0);
                const int barPulses = std::max(1, meter.pulseCountPerBar);
                const double barDurSec = std::max(1e-5, barEndSec - barStartSec);
                const double pxPerThisPulse = ((barDurSec / static_cast<double>(barPulses)) / visibleDur) * static_cast<double>(waveArea.getWidth());
                if (pxPerThisPulse >= 10.0) {
                    const double startPulse = (mb >= 1) ? owner_.anchorTempoMap_.barToStartPulse(mb - 1) : 0.0;
                    for (int p = 1; p < barPulses; ++p) {
                        if (meter.isCompound && barPulses == 6 && p != 3 && pxPerThisPulse < 22.0) continue;
                        if (meter.isCompound && barPulses == 12 && (p % 3 != 0) && pxPerThisPulse < 22.0) continue;
                        const double t = (mb >= 1)
                                             ? (mapOriginSec + owner_.anchorTempoMap_.pulseToSeconds(startPulse + static_cast<double>(p)))
                                             : (barStartSec + static_cast<double>(p) * (barDurSec / static_cast<double>(barPulses)));
                        if (t < viewStart || t > viewEnd) continue;
                        const float x = static_cast<float>(owner_.timeToX(t, waveArea));
                        g.setColour(AppTheme::borderCol.withAlpha(0.22f));
                        g.drawVerticalLine(static_cast<int>(std::round(x)), waveArea.getY(), waveArea.getBottom());
                    }
                }
            }

            // Bar lines + bar number labels + meter change badges in top ruler
            g.setFont(juce::Font(juce::FontOptions(9.5f, juce::Font::bold)));
            const juce::Colour meterCol(0xff38bdf8);
            for (int mb = firstMusicalBar; mb <= lastMusicalBar; ++mb) {
                const double t = owner_.musicalBarToSeconds(mb);
                if (t < viewStart - 1e-4 || t > viewEnd + 1e-4) continue;
                const float x = static_cast<float>(owner_.timeToX(t, waveArea));

                const bool isAnchorBar = (mb == owner_.anchorBar_);
                bool isMeterChangeBar = false;
                std::string newMeterText;
                if (mb > 1) {
                    const auto curM = owner_.anchorTempoMap_.getMeterAtBar(mb - 1);
                    const auto prevM = owner_.anchorTempoMap_.getMeterAtBar(mb - 2);
                    if (curM.beatsPerBar != prevM.beatsPerBar || curM.beatDivision != prevM.beatDivision) {
                        isMeterChangeBar = true;
                        newMeterText = curM.timeSignature;
                    }
                }

                if (!isAnchorBar && (isMeterChangeBar || (std::abs(mb - owner_.anchorBar_) % barStep == 0))) {
                    const bool isPhrase = (mb >= 1 && ((mb - 1) % 4 == 0));
                    g.setColour(isMeterChangeBar
                                    ? meterCol.withAlpha(0.75f)
                                    : (mb >= 1
                                           ? AppTheme::primaryBlue.withAlpha(isPhrase ? 0.42f : 0.22f)
                                           : AppTheme::textMuted.withAlpha(0.18f)));
                    g.drawVerticalLine(static_cast<int>(std::round(x)), waveArea.getY(), waveArea.getBottom());
                }

                if (mb >= 1 && (isMeterChangeBar || (std::abs(mb - owner_.anchorBar_) % barLabelStep == 0) || isAnchorBar)) {
                    g.setColour(isAnchorBar
                                    ? AppTheme::warningAmber
                                    : (isMeterChangeBar ? meterCol.brighter(0.2f) : AppTheme::textMuted.withAlpha(0.85f)));
                    std::string secName = owner_.findSectionLabelForBar(mb);
                    juce::String lbl = "B" + juce::String(mb);
                    if (isMeterChangeBar) {
                        lbl += " [" + juce::String::fromUTF8(newMeterText.c_str()) + "]";
                    }
                    if (!secName.empty()) {
                        lbl += " " + juce::String::fromUTF8(secName.c_str());
                    }
                    g.drawText(lbl, static_cast<int>(std::round(x)) + 3, static_cast<int>(topRuler.getY()),
                               130, static_cast<int>(topRuler.getHeight()),
                               juce::Justification::centredLeft, true);
                }
            }
        } else {
            const double pxPerBar = (secPerBar / visibleDur) * static_cast<double>(waveArea.getWidth());
            const double pxPerPulse = (secPerPulse / visibleDur) * static_cast<double>(waveArea.getWidth());

            const int firstRelBar = static_cast<int>(std::floor((viewStart - owner_.anchorSeconds_) / secPerBar)) - 1;
            const int lastRelBar = static_cast<int>(std::ceil((viewEnd - owner_.anchorSeconds_) / secPerBar)) + 1;

            int barStep = 1;
            if (pxPerBar < 8.0) barStep = 4;
            if (pxPerBar < 3.0) barStep = 8;
            int barLabelStep = 1;
            if (pxPerBar < 40.0) barLabelStep = 2;
            if (pxPerBar < 20.0) barLabelStep = 4;
            if (pxPerBar < 10.0) barLabelStep = 8;
            if (pxPerBar < 5.0) barLabelStep = 16;

            // Beat lines first (behind waveform)
            if (pxPerPulse >= 10.0) {
                const int firstPulse = static_cast<int>(std::floor((viewStart - owner_.anchorSeconds_) / secPerPulse)) - 1;
                const int lastPulse = static_cast<int>(std::ceil((viewEnd - owner_.anchorSeconds_) / secPerPulse)) + 1;
                for (int p = firstPulse; p <= lastPulse; ++p) {
                    int inBar = p % pulsesPerBar;
                    if (inBar < 0) inBar += pulsesPerBar;
                    if (inBar == 0) continue; // Drawn as bar line
                    if (isComp68 && inBar != 3 && pxPerPulse < 22.0) continue;
                    if (isComp128 && (inBar % 3 != 0) && pxPerPulse < 22.0) continue;
                    const double t = owner_.anchorSeconds_ + static_cast<double>(p) * secPerPulse;
                    if (t < viewStart || t > viewEnd) continue;
                    const float x = static_cast<float>(owner_.timeToX(t, waveArea));
                    g.setColour(AppTheme::borderCol.withAlpha(0.22f));
                    g.drawVerticalLine(static_cast<int>(std::round(x)), waveArea.getY(), waveArea.getBottom());
                }
            }

            // Bar lines + bar number labels in top ruler
            g.setFont(juce::Font(juce::FontOptions(9.5f, juce::Font::bold)));
            for (int rb = firstRelBar; rb <= lastRelBar; ++rb) {
                const int musicalBar = owner_.anchorBar_ + rb;
                const double t = owner_.anchorSeconds_ + static_cast<double>(rb) * secPerBar;
                if (t < viewStart - 1e-4 || t > viewEnd + 1e-4) continue;
                const float x = static_cast<float>(owner_.timeToX(t, waveArea));

                const bool isAnchorBar = (rb == 0);
                if (!isAnchorBar && (std::abs(rb) % barStep == 0)) {
                    const bool isPhrase = (musicalBar >= 1 && ((musicalBar - 1) % 4 == 0));
                    g.setColour(musicalBar >= 1
                                    ? AppTheme::primaryBlue.withAlpha(isPhrase ? 0.42f : 0.22f)
                                    : AppTheme::textMuted.withAlpha(0.18f));
                    g.drawVerticalLine(static_cast<int>(std::round(x)), waveArea.getY(), waveArea.getBottom());
                }

                if (musicalBar >= 1 && (std::abs(rb) % barLabelStep == 0 || isAnchorBar)) {
                    g.setColour(isAnchorBar ? AppTheme::warningAmber : AppTheme::textMuted.withAlpha(0.85f));
                    std::string secName = owner_.findSectionLabelForBar(musicalBar);
                    juce::String lbl = secName.empty()
                                           ? ("B" + juce::String(musicalBar))
                                           : ("B" + juce::String(musicalBar) + " " + juce::String::fromUTF8(secName.c_str()));
                    g.drawText(lbl, static_cast<int>(std::round(x)) + 3, static_cast<int>(topRuler.getY()),
                               110, static_cast<int>(topRuler.getHeight()),
                               juce::Justification::centredLeft, true);
                }
            }
        }
    }

    // 2. Waveform peaks
    {
        juce::Graphics::ScopedSaveState clipState(g);
        g.reduceClipRegion(waveArea.toNearestInt());

        const float midY = waveArea.getCentreY();
        const float maxHalfH = std::max(4.0f, waveArea.getHeight() * 0.44f);
        g.setColour(AppTheme::borderCol.withAlpha(0.30f));
        g.drawHorizontalLine(static_cast<int>(std::round(midY)), waveArea.getX(), waveArea.getRight());

        const int numBins = static_cast<int>(owner_.waveformPeaks_.size());
        const float w = waveArea.getWidth();
        const int pixW = std::max(1, static_cast<int>(std::ceil(w)));
        const float anchorX = static_cast<float>(owner_.timeToX(owner_.anchorSeconds_, waveArea));

        for (int px = 0; px < pixW; ++px) {
            const double t0 = viewStart + (static_cast<double>(px) / static_cast<double>(pixW)) * visibleDur;
            const double t1 = viewStart + (static_cast<double>(px + 1) / static_cast<double>(pixW)) * visibleDur;
            if (t1 <= 0.0 || t0 >= owner_.durationSeconds_) continue;

            int b0 = std::clamp(static_cast<int>(std::floor((t0 / owner_.durationSeconds_) * numBins)), 0, numBins - 1);
            int b1 = std::clamp(static_cast<int>(std::ceil((t1 / owner_.durationSeconds_) * numBins)), b0 + 1, numBins);
            float peak = 0.0f;
            for (int b = b0; b < b1; ++b) {
                peak = std::max(peak, owner_.waveformPeaks_[static_cast<size_t>(b)]);
            }

            const float halfH = std::max(1.0f, peak * maxHalfH);
            const float drawX = waveArea.getX() + static_cast<float>(px);
            g.setColour(drawX < anchorX
                            ? AppTheme::primaryBlue.withAlpha(0.45f)
                            : AppTheme::primaryBlue.brighter(0.2f).withAlpha(0.85f));
            g.fillRect(drawX, midY - halfH, 1.0f, halfH * 2.0f);
        }
    }

    // 3. Bottom time ruler ticks
    {
        const double targetTickSec = visibleDur / std::max(2.0, static_cast<double>(waveArea.getWidth()) / 76.0);
        static const double kSteps[] = { 0.05, 0.1, 0.2, 0.5, 1.0, 2.0, 5.0, 10.0, 15.0, 30.0, 60.0 };
        double tickStep = 60.0;
        for (double s : kSteps) {
            if (s >= targetTickSec) {
                tickStep = s;
                break;
            }
        }
        const int firstTick = static_cast<int>(std::ceil(viewStart / tickStep));
        const int lastTick = static_cast<int>(std::floor(viewEnd / tickStep));
        g.setFont(juce::Font(juce::FontOptions(9.5f, juce::Font::plain)));
        for (int k = firstTick; k <= lastTick; ++k) {
            const double t = static_cast<double>(k) * tickStep;
            if (t < 0.0 || t > owner_.durationSeconds_) continue;
            const float x = static_cast<float>(owner_.timeToX(t, waveArea));
            g.setColour(AppTheme::borderCol.withAlpha(0.7f));
            g.drawVerticalLine(static_cast<int>(std::round(x)), botRuler.getY(), botRuler.getY() + 4.0f);

            juce::String ts;
            if (tickStep < 1.0) {
                ts = AnchorWaveformComponent::formatTimestamp(t);
            } else {
                int totalSec = static_cast<int>(std::llround(t));
                int mins = totalSec / 60;
                int secs = totalSec % 60;
                ts = juce::String(mins) + ":" + juce::String(secs).paddedLeft('0', 2);
            }
            g.setColour(AppTheme::textMuted);
            g.drawText(ts, static_cast<int>(std::round(x)) + 2, static_cast<int>(botRuler.getY()),
                       62, static_cast<int>(botRuler.getHeight()),
                       juce::Justification::centredLeft, false);
        }
    }

    // 4. Hover guide line (subtle floating preview cursor before clicking)
    if (hoverX_ >= waveArea.getX() && hoverX_ <= waveArea.getRight() && !draggingAnchor_ && !panning_) {
        g.setColour(juce::Colours::white.withAlpha(0.25f));
        g.drawVerticalLine(static_cast<int>(std::round(hoverX_)), waveArea.getY(), waveArea.getBottom());
    }

    // 5. Live preview playhead line
    if (owner_.audioEngine_.isAnchorPreviewPlaying()) {
        const double previewSec = owner_.audioEngine_.getAnchorPreviewPositionSeconds();
        if (previewSec >= viewStart && previewSec <= viewEnd) {
            const float px = static_cast<float>(owner_.timeToX(previewSec, waveArea));
            g.setColour(AppTheme::accentGreen);
            g.drawLine(px, waveArea.getY(), px, waveArea.getBottom(), 2.0f);
        }
    }

    // 6. Floating Anchor Marker Bar + top grab handle
    const float anchorX = static_cast<float>(owner_.timeToX(owner_.anchorSeconds_, waveArea));
    if (anchorX >= waveArea.getX() - 2.0f && anchorX <= waveArea.getRight() + 2.0f) {
        g.setColour(AppTheme::warningAmber);
        g.drawLine(anchorX, topRuler.getY(), anchorX, waveArea.getBottom(), 2.2f);

        // Top triangle grab handle
        juce::Path handle;
        handle.addTriangle(anchorX - 6.0f, topRuler.getY(),
                           anchorX + 6.0f, topRuler.getY(),
                           anchorX, topRuler.getY() + 9.0f);
        g.fillPath(handle);

        // Floating pill badge showing current timestamp
        juce::String pillText = "Bar " + juce::String(owner_.anchorBar_) + " @ " +
                                AnchorWaveformComponent::formatTimestamp(owner_.anchorSeconds_);
        g.setFont(juce::Font(juce::FontOptions(10.0f, juce::Font::bold)));
        const float pillW = std::min(155.0f, juce::GlyphArrangement::getStringWidth(g.getCurrentFont(), pillText) + 12.0f);
        const float pillH = 16.0f;
        float pillX = anchorX + 6.0f;
        if (pillX + pillW > waveArea.getRight() - 4.0f) {
            pillX = anchorX - pillW - 6.0f;
        }
        pillX = std::clamp(pillX, waveArea.getX() + 2.0f, std::max(waveArea.getX() + 2.0f, waveArea.getRight() - pillW - 2.0f));
        juce::Rectangle<float> pillRect(pillX, waveArea.getY() + 4.0f, pillW, pillH);

        g.setColour(AppTheme::bgDark.withAlpha(0.88f));
        g.fillRoundedRectangle(pillRect, 3.0f);
        g.setColour(AppTheme::warningAmber);
        g.drawRoundedRectangle(pillRect, 3.0f, 1.0f);
        g.setColour(AppTheme::warningAmber.brighter(0.25f));
        g.drawText(pillText, pillRect.reduced(4.0f, 0.0f), juce::Justification::centred, true);
    }
}

void AnchorWaveformComponent::WaveformCanvas::mouseDown(const juce::MouseEvent& e) {
    if (owner_.durationSeconds_ <= 0.0) return;
    auto waveArea = getLocalBounds().toFloat().reduced(1.0f).withTrimmedTop(18.0f).withTrimmedBottom(16.0f);

    if (e.mods.isShiftDown() || e.mods.isMiddleButtonDown() || e.mods.isRightButtonDown()) {
        panning_ = true;
        panStartViewStart_ = owner_.viewStartSeconds_;
        panStartX_ = e.position.x;
        setMouseCursor(juce::MouseCursor::DraggingHandCursor);
        return;
    }

    draggingAnchor_ = true;
    const double clickedSec = std::clamp(owner_.xToTime(e.position.x, waveArea), 0.0, owner_.durationSeconds_);
    owner_.setAnchor(clickedSec, owner_.anchorBar_, true);
    setMouseCursor(juce::MouseCursor::LeftRightResizeCursor);
}

void AnchorWaveformComponent::WaveformCanvas::mouseDrag(const juce::MouseEvent& e) {
    if (owner_.durationSeconds_ <= 0.0) return;
    auto waveArea = getLocalBounds().toFloat().reduced(1.0f).withTrimmedTop(18.0f).withTrimmedBottom(16.0f);

    if (panning_) {
        const double visibleDur = owner_.durationSeconds_ / std::max(1.0, owner_.zoomFactor_);
        const double dxFrac = static_cast<double>(e.position.x - panStartX_) / std::max(1.0f, waveArea.getWidth());
        const double maxStart = std::max(0.0, owner_.durationSeconds_ - visibleDur);
        owner_.viewStartSeconds_ = std::clamp(panStartViewStart_ - dxFrac * visibleDur, 0.0, maxStart);
        owner_.updateScrollBar();
        repaint();
        return;
    }

    if (draggingAnchor_) {
        const double draggedSec = std::clamp(owner_.xToTime(e.position.x, waveArea), 0.0, owner_.durationSeconds_);
        owner_.setAnchor(draggedSec, owner_.anchorBar_, true);
    }
}

void AnchorWaveformComponent::WaveformCanvas::mouseUp(const juce::MouseEvent&) {
    draggingAnchor_ = false;
    panning_ = false;
    setMouseCursor(juce::MouseCursor::NormalCursor);
}

void AnchorWaveformComponent::WaveformCanvas::mouseMove(const juce::MouseEvent& e) {
    hoverX_ = e.position.x;
    if (owner_.durationSeconds_ > 0.0) {
        auto waveArea = getLocalBounds().toFloat().reduced(1.0f).withTrimmedTop(18.0f).withTrimmedBottom(16.0f);
        const float anchorX = static_cast<float>(owner_.timeToX(owner_.anchorSeconds_, waveArea));
        if (std::abs(e.position.x - anchorX) <= 7.0f) {
            setMouseCursor(juce::MouseCursor::LeftRightResizeCursor);
        } else if (waveArea.contains(e.position)) {
            setMouseCursor(juce::MouseCursor::CrosshairCursor);
        } else {
            setMouseCursor(juce::MouseCursor::NormalCursor);
        }
        repaint();
    }
}

void AnchorWaveformComponent::WaveformCanvas::mouseExit(const juce::MouseEvent&) {
    hoverX_ = -1.0f;
    if (!draggingAnchor_ && !panning_) {
        setMouseCursor(juce::MouseCursor::NormalCursor);
    }
    repaint();
}

void AnchorWaveformComponent::WaveformCanvas::mouseWheelMove(const juce::MouseEvent& e,
                                                             const juce::MouseWheelDetails& wheel) {
    if (owner_.durationSeconds_ <= 0.0) return;
    auto waveArea = getLocalBounds().toFloat().reduced(1.0f).withTrimmedTop(18.0f).withTrimmedBottom(16.0f);

    if (std::abs(wheel.deltaX) > std::abs(wheel.deltaY) && owner_.zoomFactor_ > 1.0) {
        const double visibleDur = owner_.durationSeconds_ / owner_.zoomFactor_;
        const double maxStart = std::max(0.0, owner_.durationSeconds_ - visibleDur);
        owner_.viewStartSeconds_ = std::clamp(owner_.viewStartSeconds_ - wheel.deltaX * visibleDur * 0.5, 0.0, maxStart);
        owner_.updateScrollBar();
        repaint();
        return;
    }

    if (std::abs(wheel.deltaY) > 1e-4f) {
        const double focusSec = owner_.xToTime(e.position.x, waveArea);
        const double scale = (wheel.deltaY > 0.0f) ? 1.35 : (1.0 / 1.35);
        owner_.setZoomFactor(owner_.zoomFactor_ * scale, focusSec);
    }
}

// =============================================================================
// AnchorWaveformComponent
// =============================================================================

AnchorWaveformComponent::AnchorWaveformComponent(AudioEngine& audioEngine)
    : audioEngine_(audioEngine) {
    auto setupLbl = [this](juce::Label& l, juce::Justification j = juce::Justification::centredRight) {
        l.setFont(juce::Font(juce::FontOptions(11.0f, juce::Font::bold)));
        l.setColour(juce::Label::textColourId, AppTheme::textMuted);
        l.setJustificationType(j);
        addAndMakeVisible(l);
    };

    setupLbl(stemLabel_, juce::Justification::centredLeft);
    stemBox_.onChange = [this]() {
        if (!updatingControls_) {
            rebuildPeaksForSelectedStem();
        }
    };
    addAndMakeVisible(stemBox_);

    zoomOutBtn_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel);
    zoomOutBtn_.setTooltip("Zoom out waveform");
    zoomOutBtn_.onClick = [this]() { setZoomFactor(zoomFactor_ / 1.6, anchorSeconds_); };
    addAndMakeVisible(zoomOutBtn_);

    zoomInBtn_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel);
    zoomInBtn_.setTooltip("Zoom in around anchor point");
    zoomInBtn_.onClick = [this]() { setZoomFactor(zoomFactor_ * 1.6, anchorSeconds_); };
    addAndMakeVisible(zoomInBtn_);

    zoomFitBtn_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel);
    zoomFitBtn_.setTooltip("Reset zoom to full song");
    zoomFitBtn_.onClick = [this]() { setZoomFactor(1.0, 0.0); };
    addAndMakeVisible(zoomFitBtn_);

    zoomLabel_.setFont(juce::Font(juce::FontOptions(10.5f, juce::Font::plain)));
    zoomLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
    zoomLabel_.setJustificationType(juce::Justification::centred);
    addAndMakeVisible(zoomLabel_);

    playPreRollBtn_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel);
    playPreRollBtn_.setTooltip("Preview starting 1 bar before anchor with click locked to Beat 1");
    playPreRollBtn_.onClick = [this]() { togglePreview(true); };
    addAndMakeVisible(playPreRollBtn_);

    playAnchorBtn_.setColour(juce::TextButton::buttonColourId, AppTheme::accentGreen.darker(0.15f));
    playAnchorBtn_.setTooltip("Preview starting right at the anchor point with Beat 1 click");
    playAnchorBtn_.onClick = [this]() { togglePreview(false); };
    addAndMakeVisible(playAnchorBtn_);

    canvas_ = std::make_unique<WaveformCanvas>(*this);
    addAndMakeVisible(canvas_.get());

    hScrollBar_.addListener(this);
    hScrollBar_.setAutoHide(false);
    addAndMakeVisible(hScrollBar_);

    setupLbl(timeLabel_, juce::Justification::centredLeft);
    timeEditor_.setJustification(juce::Justification::centred);
    timeEditor_.setText("0:00.000", false);
    timeEditor_.setTooltip("Anchor timestamp in m:ss.mmm or seconds (e.g. 0:02.450 or 2.45)");
    auto commitTimestamp = [this]() {
        if (updatingControls_) return;
        auto parsed = parseTimestamp(timeEditor_.getText().toStdString());
        if (parsed.has_value()) {
            double clamped = (durationSeconds_ > 0.0)
                                 ? std::clamp(*parsed, 0.0, durationSeconds_)
                                 : std::max(0.0, *parsed);
            setAnchor(clamped, anchorBar_, true);
        } else {
            syncUiFromAnchor();
        }
    };
    timeEditor_.onReturnKey = commitTimestamp;
    timeEditor_.onFocusLost = commitTimestamp;
    addAndMakeVisible(timeEditor_);

    nudgeBackBtn_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel);
    nudgeBackBtn_.setTooltip("Nudge anchor earlier by 10ms (hold Shift for 1ms)");
    nudgeBackBtn_.onClick = [this]() {
        const double step = juce::ModifierKeys::getCurrentModifiers().isShiftDown() ? 0.001 : 0.010;
        setAnchor(std::max(0.0, anchorSeconds_ - step), anchorBar_, true);
    };
    addAndMakeVisible(nudgeBackBtn_);

    nudgeFwdBtn_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel);
    nudgeFwdBtn_.setTooltip("Nudge anchor later by 10ms (hold Shift for 1ms)");
    nudgeFwdBtn_.onClick = [this]() {
        const double step = juce::ModifierKeys::getCurrentModifiers().isShiftDown() ? 0.001 : 0.010;
        double next = anchorSeconds_ + step;
        if (durationSeconds_ > 0.0) next = std::min(durationSeconds_, next);
        setAnchor(next, anchorBar_, true);
    };
    addAndMakeVisible(nudgeFwdBtn_);

    setupLbl(alignLabel_, juce::Justification::centredRight);
    alignSectionBox_.onChange = [this]() {
        if (updatingControls_) return;
        const int selId = alignSectionBox_.getSelectedId();
        if (selId >= 1) {
            setAnchor(anchorSeconds_, selId, true);
        }
    };
    addAndMakeVisible(alignSectionBox_);

    alignBarEditor_.setJustification(juce::Justification::centred);
    alignBarEditor_.setInputRestrictions(4, "0123456789");
    alignBarEditor_.setText("1", false);
    alignBarEditor_.setTooltip("1-indexed musical bar aligned to the anchor point");
    auto commitBar = [this]() {
        if (updatingControls_) return;
        int b = std::max(1, alignBarEditor_.getText().trim().getIntValue());
        setAnchor(anchorSeconds_, b, true);
    };
    alignBarEditor_.onReturnKey = commitBar;
    alignBarEditor_.onFocusLost = commitBar;
    addAndMakeVisible(alignBarEditor_);

    resetBtn_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel);
    resetBtn_.setTooltip("Reset anchor to 0:00.000 at Bar 1");
    resetBtn_.onClick = [this]() {
        setAnchor(0.0, 1, true);
        setZoomFactor(1.0, 0.0);
    };
    addAndMakeVisible(resetBtn_);

    rebuildSectionBarOptions();
    syncUiFromAnchor();
    updatePreviewButtonStates();
}

AnchorWaveformComponent::~AnchorWaveformComponent() {
    stopTimer();
    hScrollBar_.removeListener(this);
    stopPreview(true);
}

std::string AnchorWaveformComponent::formatTimestamp(double seconds) {
    const double clamped = std::max(0.0, seconds);
    const int64_t totalMs = static_cast<int64_t>(std::llround(clamped * 1000.0));
    const int64_t mins = totalMs / 60000;
    const int64_t secs = (totalMs % 60000) / 1000;
    const int64_t ms = totalMs % 1000;

    std::ostringstream oss;
    oss << mins << ":"
        << std::setw(2) << std::setfill('0') << secs << "."
        << std::setw(3) << std::setfill('0') << ms;
    return oss.str();
}

std::optional<double> AnchorWaveformComponent::parseTimestamp(const std::string& raw) {
    size_t start = 0;
    while (start < raw.size() && std::isspace(static_cast<unsigned char>(raw[start]))) ++start;
    size_t end = raw.size();
    while (end > start && std::isspace(static_cast<unsigned char>(raw[end - 1]))) --end;
    if (start >= end) return std::nullopt;

    std::string s = raw.substr(start, end - start);
    size_t colon = s.find(':');
    try {
        if (colon != std::string::npos) {
            std::string minPart = s.substr(0, colon);
            std::string secPart = s.substr(colon + 1);
            if (minPart.empty() || secPart.empty()) return std::nullopt;
            size_t mIdx = 0;
            size_t sIdx = 0;
            double mins = std::stod(minPart, &mIdx);
            double secs = std::stod(secPart, &sIdx);
            if (mIdx != minPart.size() || sIdx != secPart.size()) return std::nullopt;
            if (mins < 0.0 || secs < 0.0 || secs >= 60.0) return std::nullopt;
            return mins * 60.0 + secs;
        }
        size_t idx = 0;
        double secs = std::stod(s, &idx);
        if (idx != s.size() || secs < 0.0) return std::nullopt;
        return secs;
    } catch (...) {
        return std::nullopt;
    }
}

void AnchorWaveformComponent::setAudioFiles(const std::vector<std::string>& filePaths) {
    std::vector<std::string> resolvedPaths;
    resolvedPaths.reserve(filePaths.size());
    for (const auto& p : filePaths) {
        if (!p.empty()) {
            resolvedPaths.push_back(AudioAttachmentService::resolveTrackPath(p));
        }
    }
    if (audioFilePaths_ == resolvedPaths) {
        return;
    }
    stopPreview(true);
    audioFilePaths_ = std::move(resolvedPaths);
    stemDisplayNames_.clear();

    updatingControls_ = true;
    stemBox_.clear(juce::dontSendNotification);
    int defaultSelectId = 1;
    if (!audioFilePaths_.empty()) {
        stemBox_.addItem("All Stems", 1);
        for (size_t i = 0; i < audioFilePaths_.size(); ++i) {
            std::string stemName = fs::path(audioFilePaths_[i]).stem().string();
            stemDisplayNames_.push_back(stemName);
            stemBox_.addItem(stemName, static_cast<int>(i) + 2);
            // If a Drums stem exists, still default to All Stems so full intro is visible
        }
        stemBox_.setSelectedId(defaultSelectId, juce::dontSendNotification);
    }
    stemBox_.setEnabled(!audioFilePaths_.empty());
    updatingControls_ = false;

    zoomFactor_ = 1.0;
    viewStartSeconds_ = 0.0;
    rebuildPeaksForSelectedStem();
    updatePreviewButtonStates();
}

void AnchorWaveformComponent::setMusicalContext(int tempoBpm,
                                                const std::string& timeSignature,
                                                const std::vector<SongSection>& sections,
                                                const std::vector<TempoPoint>& tempoPoints) {
    tempoBpm_ = std::clamp(tempoBpm > 0 ? tempoBpm : 120, 20, 300);
    timeSignature_ = timeSignature.empty() ? "4/4" : timeSignature;
    sections_ = sections;
    tempoPoints_ = tempoPoints;
    rebuildAnchorTempoMap();
    rebuildSectionBarOptions();
    syncUiFromAnchor();
    if (audioEngine_.isAnchorPreviewPlaying()) {
        audioEngine_.updateAnchorPreviewGrid(anchorSeconds_, tempoBpm_, timeSignature_);
    }
    if (canvas_) canvas_->repaint();
}

void AnchorWaveformComponent::rebuildAnchorTempoMap() {
    anchorTempoMap_.rebuild(48000.0,
                            static_cast<double>(tempoBpm_),
                            1.0,
                            timeSignature_,
                            0,
                            tempoPoints_);
}

double AnchorWaveformComponent::musicalBarToSeconds(int musicalBarOneIdx) const {
    if (!anchorTempoMap_.hasAnyAutomation()) {
        return anchorSeconds_ + static_cast<double>(musicalBarOneIdx - anchorBar_) * secondsPerBar();
    }
    constexpr double kGridRate = 48000.0;
    const double anchorMapSec = static_cast<double>(anchorTempoMap_.barToFrame(std::max(0, anchorBar_ - 1))) / kGridRate;
    const double mapOriginSec = anchorSeconds_ - anchorMapSec;
    if (musicalBarOneIdx >= 1) {
        return mapOriginSec + static_cast<double>(anchorTempoMap_.barToFrame(musicalBarOneIdx - 1)) / kGridRate;
    }
    // Before Bar 1, extend backward at base meter/tempo
    return mapOriginSec + static_cast<double>(musicalBarOneIdx - 1) * secondsPerBar();
}

void AnchorWaveformComponent::setAnchor(double seconds, int bar, bool notify) {
    const double clampedSec = (durationSeconds_ > 0.0)
                                  ? std::clamp(seconds, 0.0, durationSeconds_)
                                  : std::max(0.0, seconds);
    const int clampedBar = std::max(1, bar);

    const bool changed = (std::abs(clampedSec - anchorSeconds_) > 1e-6) || (clampedBar != anchorBar_);
    anchorSeconds_ = clampedSec;
    anchorBar_ = clampedBar;
    syncUiFromAnchor();

    if (audioEngine_.isAnchorPreviewPlaying()) {
        audioEngine_.updateAnchorPreviewGrid(anchorSeconds_, tempoBpm_, timeSignature_);
    }

    if (canvas_) canvas_->repaint();
    if (notify && changed && onAnchorChanged) {
        onAnchorChanged(anchorSeconds_, anchorBar_);
    }
}

void AnchorWaveformComponent::setZoomFactor(double newZoom, double focusTimeSeconds) {
    if (durationSeconds_ <= 0.0) {
        zoomFactor_ = 1.0;
        viewStartSeconds_ = 0.0;
        zoomLabel_.setText("1.0x", juce::dontSendNotification);
        updateScrollBar();
        return;
    }

    const double oldZoom = std::max(1.0, zoomFactor_);
    const double clampedZoom = std::clamp(newZoom, 1.0, kMaxZoom);
    const double oldVisible = durationSeconds_ / oldZoom;
    const double newVisible = durationSeconds_ / clampedZoom;

    const double focus = (focusTimeSeconds >= 0.0)
                             ? std::clamp(focusTimeSeconds, 0.0, durationSeconds_)
                             : (viewStartSeconds_ + oldVisible * 0.5);
    const double focusRel = std::clamp((focus - viewStartSeconds_) / std::max(1e-6, oldVisible), 0.0, 1.0);

    zoomFactor_ = clampedZoom;
    const double maxStart = std::max(0.0, durationSeconds_ - newVisible);
    viewStartSeconds_ = std::clamp(focus - focusRel * newVisible, 0.0, maxStart);

    std::ostringstream oss;
    oss << std::fixed << std::setprecision(1) << zoomFactor_ << "x";
    zoomLabel_.setText(oss.str(), juce::dontSendNotification);
    updateScrollBar();
    if (canvas_) canvas_->repaint();
}

void AnchorWaveformComponent::stopPreview(bool clearCache) {
    stopTimer();
    audioEngine_.stopAnchorPreview(clearCache);
    updatePreviewButtonStates();
    if (canvas_) canvas_->repaint();
}

void AnchorWaveformComponent::rebuildPeaksForSelectedStem() {
    waveformPeaks_.clear();
    durationSeconds_ = 0.0;

    if (audioFilePaths_.empty()) {
        updateScrollBar();
        if (canvas_) canvas_->repaint();
        return;
    }

    std::vector<std::string> targets;
    const int selId = stemBox_.getSelectedId();
    if (selId >= 2 && (selId - 2) < static_cast<int>(audioFilePaths_.size())) {
        targets.push_back(audioFilePaths_[static_cast<size_t>(selId - 2)]);
    } else {
        targets = audioFilePaths_;
    }

    juce::AudioFormatManager fm;
    fm.registerBasicFormats();

    double maxDur = 0.0;
    struct FileMeta {
        std::string path;
        int64_t lengthSamples = 0;
        double sr = 44100.0;
        int channels = 0;
    };
    std::vector<FileMeta> metas;
    for (const auto& p : targets) {
        juce::File f(p);
        if (!f.existsAsFile()) continue;
        std::unique_ptr<juce::AudioFormatReader> reader(fm.createReaderFor(f));
        if (!reader || reader->lengthInSamples <= 0 || reader->sampleRate <= 0.0) continue;
        double d = static_cast<double>(reader->lengthInSamples) / reader->sampleRate;
        maxDur = std::max(maxDur, d);
        metas.push_back({ p, reader->lengthInSamples, reader->sampleRate, static_cast<int>(reader->numChannels) });
    }

    if (metas.empty() || maxDur <= 0.0) {
        updateScrollBar();
        if (canvas_) canvas_->repaint();
        return;
    }

    durationSeconds_ = maxDur;
    waveformPeaks_.assign(kOverviewBins, 0.0f);

    constexpr int kChunk = 32768;
    juce::AudioBuffer<float> scratch(2, kChunk);

    for (const auto& meta : metas) {
        std::unique_ptr<juce::AudioFormatReader> reader(fm.createReaderFor(juce::File(meta.path)));
        if (!reader) continue;

        const double totalFramesAtFileSr = maxDur * meta.sr;
        const double framesPerBin = std::max(1.0, totalFramesAtFileSr / static_cast<double>(kOverviewBins));

        int64_t pos = 0;
        while (pos < meta.lengthSamples) {
            const int toRead = static_cast<int>(std::min<int64_t>(kChunk, meta.lengthSamples - pos));
            scratch.clear();
            reader->read(&scratch, 0, toRead, pos, true, meta.channels >= 2);

            const float* c0 = scratch.getReadPointer(0);
            const float* c1 = (meta.channels >= 2) ? scratch.getReadPointer(1) : nullptr;

            int binStart = std::clamp(static_cast<int>(std::floor(static_cast<double>(pos) / framesPerBin)), 0, kOverviewBins - 1);
            int binEnd = std::clamp(static_cast<int>(std::ceil(static_cast<double>(pos + toRead) / framesPerBin)), binStart + 1, kOverviewBins);

            for (int b = binStart; b < binEnd; ++b) {
                int64_t bStart = static_cast<int64_t>(std::floor(static_cast<double>(b) * framesPerBin));
                int64_t bEnd = static_cast<int64_t>(std::ceil(static_cast<double>(b + 1) * framesPerBin));
                int s0 = static_cast<int>(std::max<int64_t>(0, bStart - pos));
                int s1 = static_cast<int>(std::min<int64_t>(toRead, bEnd - pos));
                if (s1 <= s0) continue;

                float localMax = 0.0f;
                const int stride = std::max(1, (s1 - s0) / 32);
                for (int i = s0; i < s1; i += stride) {
                    float v = std::abs(c0[i]);
                    if (c1) v = std::max(v, std::abs(c1[i]));
                    if (v > localMax) localMax = v;
                }
                waveformPeaks_[static_cast<size_t>(b)] = std::max(waveformPeaks_[static_cast<size_t>(b)], localMax);
            }

            pos += toRead;
        }
    }

    float maxPeak = 0.0f;
    for (float v : waveformPeaks_) maxPeak = std::max(maxPeak, v);
    if (maxPeak > 1e-4f) {
        const float inv = 1.0f / maxPeak;
        for (float& v : waveformPeaks_) v = std::clamp(v * inv, 0.0f, 1.0f);
    }

    if (anchorSeconds_ > durationSeconds_) {
        anchorSeconds_ = durationSeconds_;
        syncUiFromAnchor();
    }

    updateScrollBar();
    if (canvas_) canvas_->repaint();
}

void AnchorWaveformComponent::rebuildSectionBarOptions() {
    updatingControls_ = true;
    alignSectionBox_.clear(juce::dontSendNotification);

    // When a song starts with Pre Song, Bar 1 of the Beat Grid corresponds to the first
    // musical section after Pre Song + its manual Count section (matching AudioEngine's
    // audioOriginBar) so resizing Count never shifts audio alignment on Intro Beat 1.
    size_t startIndex = 0;
    if (!sections_.empty() && sections_[0].isPreSongSection()) {
        while (startIndex < sections_.size() && sections_[startIndex].isPreSongSection()) {
            ++startIndex;
        }
        while (startIndex < sections_.size() && sections_[startIndex].isCountSection()) {
            ++startIndex;
        }
    }

    int barCursor = 1;
    bool addedBar1 = false;
    for (size_t i = startIndex; i < sections_.size(); ++i) {
        const auto& sec = sections_[i];
        juce::String label = "Bar " + juce::String(barCursor) + " - " + juce::String::fromUTF8(sec.name.c_str());
        alignSectionBox_.addItem(label, barCursor);
        if (barCursor == 1) addedBar1 = true;
        barCursor += std::max(1, sec.lengthBars);
    }

    if (!addedBar1) {
        alignSectionBox_.addItem("Bar 1 (Start)", 1);
    }

    // Ensure currently selected anchorBar_ is represented in the dropdown
    if (alignSectionBox_.indexOfItemId(anchorBar_) < 0) {
        alignSectionBox_.addItem("Bar " + juce::String(anchorBar_), anchorBar_);
    }
    alignSectionBox_.setSelectedId(anchorBar_, juce::dontSendNotification);
    updatingControls_ = false;
}

void AnchorWaveformComponent::syncUiFromAnchor() {
    updatingControls_ = true;
    timeEditor_.setText(formatTimestamp(anchorSeconds_), false);
    alignBarEditor_.setText(juce::String(anchorBar_), false);
    if (alignSectionBox_.indexOfItemId(anchorBar_) < 0) {
        alignSectionBox_.addItem("Bar " + juce::String(anchorBar_), anchorBar_);
    }
    alignSectionBox_.setSelectedId(anchorBar_, juce::dontSendNotification);
    updatingControls_ = false;
}

void AnchorWaveformComponent::updateScrollBar() {
    if (durationSeconds_ <= 0.0) {
        hScrollBar_.setRangeLimits(0.0, 1.0, juce::dontSendNotification);
        hScrollBar_.setCurrentRange(0.0, 1.0, juce::dontSendNotification);
        return;
    }
    const double visible = durationSeconds_ / std::max(1.0, zoomFactor_);
    const double maxStart = std::max(0.0, durationSeconds_ - visible);
    viewStartSeconds_ = std::clamp(viewStartSeconds_, 0.0, maxStart);
    hScrollBar_.setRangeLimits(0.0, durationSeconds_, juce::dontSendNotification);
    hScrollBar_.setCurrentRange(viewStartSeconds_, visible, juce::dontSendNotification);
}

void AnchorWaveformComponent::scrollBarMoved(juce::ScrollBar*, double newRangeStart) {
    if (durationSeconds_ <= 0.0) return;
    const double visible = durationSeconds_ / std::max(1.0, zoomFactor_);
    const double maxStart = std::max(0.0, durationSeconds_ - visible);
    viewStartSeconds_ = std::clamp(newRangeStart, 0.0, maxStart);
    if (canvas_) canvas_->repaint();
}

void AnchorWaveformComponent::togglePreview(bool withPreRoll) {
    if (audioEngine_.isAnchorPreviewPlaying()) {
        stopPreview(false);
        return;
    }
    if (audioFilePaths_.empty()) return;

    std::vector<std::string> previewPaths = audioFilePaths_;
    const int selId = stemBox_.getSelectedId();
    if (selId >= 2 && (selId - 2) < static_cast<int>(audioFilePaths_.size())) {
        previewPaths = { audioFilePaths_[static_cast<size_t>(selId - 2)] };
    }

    const double preRoll = withPreRoll ? secondsPerBar() : 0.0;
    const double startSec = std::max(0.0, anchorSeconds_ - preRoll);
    if (audioEngine_.startAnchorPreview(previewPaths, startSec, anchorSeconds_, tempoBpm_, timeSignature_)) {
        startTimerHz(30);
    }
    updatePreviewButtonStates();
    if (canvas_) canvas_->repaint();
}

void AnchorWaveformComponent::updatePreviewButtonStates() {
    const bool hasAudio = !audioFilePaths_.empty();
    const bool playing = audioEngine_.isAnchorPreviewPlaying();

    playAnchorBtn_.setEnabled(hasAudio);
    playPreRollBtn_.setEnabled(hasAudio && !playing);
    playAnchorBtn_.setButtonText(playing ? "Stop Preview" : "Play w/ Click");
    playAnchorBtn_.setColour(juce::TextButton::buttonColourId,
                             playing ? AppTheme::dangerRed : AppTheme::accentGreen.darker(0.15f));
}

void AnchorWaveformComponent::timerCallback() {
    if (!audioEngine_.isAnchorPreviewPlaying()) {
        stopTimer();
        updatePreviewButtonStates();
    }
    if (canvas_) canvas_->repaint();
}

double AnchorWaveformComponent::secondsPerPulse(int& pulsesPerBar, bool& isCompound68, bool& isCompound128) const {
    int bpb = 4, div = 4;
    bool isComp = false;
    TempoMap::parseTimeSignature(timeSignature_.empty() ? "4/4" : timeSignature_, bpb, div, isComp, pulsesPerBar);
    pulsesPerBar = std::max(1, pulsesPerBar);
    isCompound68 = (isComp && pulsesPerBar == 6);
    isCompound128 = (isComp && pulsesPerBar == 12);
    const int clampedTempo = std::clamp(tempoBpm_ > 0 ? tempoBpm_ : 120, 20, 300);
    return isComp
               ? (60.0 / (static_cast<double>(clampedTempo) * 3.0))
               : (60.0 / static_cast<double>(clampedTempo));
}

double AnchorWaveformComponent::secondsPerBar() const {
    int ppb = 4;
    bool c68 = false, c128 = false;
    double spp = secondsPerPulse(ppb, c68, c128);
    return spp * static_cast<double>(ppb);
}

double AnchorWaveformComponent::timeToX(double sec, const juce::Rectangle<float>& waveArea) const {
    if (durationSeconds_ <= 0.0) return static_cast<double>(waveArea.getX());
    const double visible = durationSeconds_ / std::max(1.0, zoomFactor_);
    return static_cast<double>(waveArea.getX()) +
           ((sec - viewStartSeconds_) / std::max(1e-6, visible)) * static_cast<double>(waveArea.getWidth());
}

double AnchorWaveformComponent::xToTime(float x, const juce::Rectangle<float>& waveArea) const {
    if (durationSeconds_ <= 0.0 || waveArea.getWidth() <= 0.0f) return 0.0;
    const double visible = durationSeconds_ / std::max(1.0, zoomFactor_);
    const double frac = static_cast<double>(x - waveArea.getX()) / static_cast<double>(waveArea.getWidth());
    return viewStartSeconds_ + frac * visible;
}

std::string AnchorWaveformComponent::findSectionLabelForBar(int barOneIdx) const {
    int cursor = 1;
    for (const auto& sec : sections_) {
        if (cursor == barOneIdx) {
            return sec.name;
        }
        cursor += std::max(1, sec.lengthBars);
    }
    return {};
}

void AnchorWaveformComponent::paint(juce::Graphics& g) {
    g.fillAll(AppTheme::bgPanel);
}

void AnchorWaveformComponent::resized() {
    auto area = getLocalBounds().reduced(8);

    // Top toolbar
    auto topRow = area.removeFromTop(24);
    stemLabel_.setBounds(topRow.removeFromLeft(40));
    stemBox_.setBounds(topRow.removeFromLeft(116));
    topRow.removeFromLeft(8);
    zoomOutBtn_.setBounds(topRow.removeFromLeft(24));
    topRow.removeFromLeft(2);
    zoomInBtn_.setBounds(topRow.removeFromLeft(24));
    topRow.removeFromLeft(4);
    zoomFitBtn_.setBounds(topRow.removeFromLeft(34));
    topRow.removeFromLeft(4);
    zoomLabel_.setBounds(topRow.removeFromLeft(38));

    playAnchorBtn_.setBounds(topRow.removeFromRight(98));
    topRow.removeFromRight(6);
    playPreRollBtn_.setBounds(topRow.removeFromRight(72));

    area.removeFromTop(6);

    // Bottom anchor controls
    auto botRow = area.removeFromBottom(26);
    timeLabel_.setBounds(botRow.removeFromLeft(48));
    timeEditor_.setBounds(botRow.removeFromLeft(76));
    botRow.removeFromLeft(4);
    nudgeBackBtn_.setBounds(botRow.removeFromLeft(48));
    botRow.removeFromLeft(2);
    nudgeFwdBtn_.setBounds(botRow.removeFromLeft(50));
    botRow.removeFromLeft(8);

    resetBtn_.setBounds(botRow.removeFromRight(50));
    botRow.removeFromRight(6);
    alignBarEditor_.setBounds(botRow.removeFromRight(42));
    botRow.removeFromRight(4);
    alignLabel_.setBounds(botRow.removeFromLeft(54));
    botRow.removeFromLeft(4);
    alignSectionBox_.setBounds(botRow);

    area.removeFromBottom(6);

    // Horizontal scrollbar below waveform canvas
    hScrollBar_.setBounds(area.removeFromBottom(12));
    area.removeFromBottom(2);

    if (canvas_) {
        canvas_->setBounds(area);
    }
}

} // namespace tracks
