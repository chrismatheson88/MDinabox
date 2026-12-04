#pragma once

#include "../../Common/AppTheme.h"
#include "../../Models/ChordProParser.h"
#include <juce_gui_basics/juce_gui_basics.h>
#include <algorithm>
#include <cmath>
#include <string>

namespace tracks {

class ChordGridRenderer {
public:
    static void drawBarLine(juce::Graphics& g,
                            float x,
                            float topY,
                            float bottomY,
                            ChordProGridTokenKind kind,
                            juce::Colour colour) {
        const float h = std::max(8.0f, bottomY - topY);
        const float midY = topY + h * 0.5f;
        const float dotOffset = h * 0.18f;
        const float dotR = 1.65f;

        g.setColour(colour);
        switch (kind) {
            case ChordProGridTokenKind::BarSingle:
                g.fillRect(x - 0.75f, topY, 1.5f, h);
                break;

            case ChordProGridTokenKind::BarDouble:
                g.fillRect(x - 2.6f, topY, 1.3f, h);
                g.fillRect(x + 0.6f, topY, 2.2f, h);
                break;

            case ChordProGridTokenKind::BarRepeatStart:
                g.fillRect(x - 1.2f, topY, 2.5f, h);
                g.fillRect(x + 3.0f, topY, 1.2f, h);
                g.fillEllipse(x + 6.4f - dotR, midY - dotOffset - dotR, dotR * 2.0f, dotR * 2.0f);
                g.fillEllipse(x + 6.4f - dotR, midY + dotOffset - dotR, dotR * 2.0f, dotR * 2.0f);
                break;

            case ChordProGridTokenKind::BarRepeatEnd:
                g.fillEllipse(x - 6.4f - dotR, midY - dotOffset - dotR, dotR * 2.0f, dotR * 2.0f);
                g.fillEllipse(x - 6.4f - dotR, midY + dotOffset - dotR, dotR * 2.0f, dotR * 2.0f);
                g.fillRect(x - 4.2f, topY, 1.2f, h);
                g.fillRect(x - 1.3f, topY, 2.5f, h);
                break;

            case ChordProGridTokenKind::BarRepeatBoth:
                g.fillEllipse(x - 7.4f - dotR, midY - dotOffset - dotR, dotR * 2.0f, dotR * 2.0f);
                g.fillEllipse(x - 7.4f - dotR, midY + dotOffset - dotR, dotR * 2.0f, dotR * 2.0f);
                g.fillRect(x - 5.0f, topY, 1.1f, h);
                g.fillRect(x - 1.2f, topY, 2.4f, h);
                g.fillRect(x + 3.9f, topY, 1.1f, h);
                g.fillEllipse(x + 7.4f - dotR, midY - dotOffset - dotR, dotR * 2.0f, dotR * 2.0f);
                g.fillEllipse(x + 7.4f - dotR, midY + dotOffset - dotR, dotR * 2.0f, dotR * 2.0f);
                break;

            default:
                g.fillRect(x - 0.75f, topY, 1.5f, h);
                break;
        }
    }

    static void drawChordGridRow(juce::Graphics& g,
                                 const ChordProParser::ParsedGridRow& row,
                                 int alignedBarCount,
                                 float originX,
                                 float topY,
                                 float maxWidth,
                                 float rowHeight,
                                 const juce::Font& chordFont,
                                 int transposeSemitones,
                                 bool preferFlats,
                                 float alpha = 1.0f,
                                 bool lightTheme = false,
                                 int capoFret = 0,
                                 bool capoPreferFlats = false) {
        const int numBars = static_cast<int>(row.bars.size());
        if (numBars <= 0) return;

        const juce::Font annotFont { juce::FontOptions(std::max(8.5f, chordFont.getHeight() * 0.76f), juce::Font::bold) };
        std::string annotText;
        for (size_t i = 0; i < row.trailingAnnotations.size(); ++i) {
            if (i > 0) annotText += " ";
            annotText += row.trailingAnnotations[i];
        }
        float annotReserve = 0.0f;
        if (!annotText.empty()) {
            juce::GlyphArrangement ga;
            ga.addLineOfText(annotFont, juce::String::fromUTF8(annotText.c_str()), 0.0f, 0.0f);
            annotReserve = std::ceil(ga.getBoundingBox(0, -1, true).getWidth()) + 22.0f;
        }

        const int slotsCount = std::max(numBars, std::max(1, alignedBarCount));
        const float usableW = std::max(80.0f, maxWidth - annotReserve - 6.0f);
        const float barW = std::clamp(usableW / static_cast<float>(slotsCount), 48.0f, 220.0f);
        const float totalGridW = barW * static_cast<float>(numBars);

        const float boxTop = topY + 2.0f;
        const float boxH = std::max(18.0f, rowHeight - 4.0f);
        const float boxBot = boxTop + boxH;
        const float midY = boxTop + boxH * 0.5f;

        // Clean bar-strip background
        juce::Rectangle<float> stripRect(originX, boxTop, totalGridW, boxH);
        g.setColour((lightTheme ? juce::Colour(0xFFF8FAFC) : juce::Colour(0xFF1A2030)).withAlpha((lightTheme ? 1.0f : 0.82f) * alpha));
        g.fillRoundedRectangle(stripRect, 3.0f);
        g.setColour((lightTheme ? juce::Colour(0xFFCBD5E1) : juce::Colour(0xFF2D3748)).withAlpha((lightTheme ? 0.90f : 0.55f) * alpha));
        g.drawHorizontalLine(static_cast<int>(std::round(boxTop)), originX, originX + totalGridW);
        g.drawHorizontalLine(static_cast<int>(std::round(boxBot)), originX, originX + totalGridW);

        const juce::Colour barCol = (lightTheme ? juce::Colour(0xFF1E293B) : juce::Colour(0xFF94A3B8)).withAlpha(0.90f * alpha);
        const juce::Colour chordCol = (lightTheme ? juce::Colour(0xFF1D4ED8) : juce::Colour(0xFF60A5FA)).withAlpha(alpha);
        const juce::Colour capoCol = (lightTheme ? juce::Colour(0xFFB45309) : juce::Colour(0xFFFBBF24)).withAlpha(0.92f * alpha);
        const juce::Colour beatCol = (lightTheme ? juce::Colour(0xFF64748B) : juce::Colour(0xFF64748B)).withAlpha(0.90f * alpha);
        const juce::Colour repeatBarCol = (lightTheme ? juce::Colour(0xFF334155) : juce::Colour(0xFF94A3B8)).withAlpha(0.92f * alpha);

        const juce::Font baseCapoFont { juce::FontOptions(std::max(6.5f, chordFont.getHeight() * 0.84f), juce::Font::plain) };
        const float textBaseline = midY + chordFont.getAscent() * 0.5f - chordFont.getDescent() * 0.35f;

        for (int b = 0; b < numBars; ++b) {
            const auto& bar = row.bars[static_cast<size_t>(b)];
            const float barLeft = originX + static_cast<float>(b) * barW;
            const float barRight = barLeft + barW;

            // Left barline for first measure
            if (b == 0) {
                drawBarLine(g, barLeft, boxTop, boxBot,
                            bar.hasLeftBar ? bar.leftBar : ChordProGridTokenKind::BarSingle,
                            barCol);
            }

            // Right barline (shared boundary with next measure or closing bar of row)
            ChordProGridTokenKind boundaryKind = bar.hasRightBar ? bar.rightBar : ChordProGridTokenKind::BarSingle;
            if (b + 1 < numBars) {
                const auto& nextBar = row.bars[static_cast<size_t>(b + 1)];
                if (boundaryKind == ChordProGridTokenKind::BarRepeatEnd &&
                    nextBar.hasLeftBar && nextBar.leftBar == ChordProGridTokenKind::BarRepeatStart) {
                    boundaryKind = ChordProGridTokenKind::BarRepeatBoth;
                }
            }
            drawBarLine(g, barRight, boxTop, boxBot, boundaryKind, barCol);

            // Inner beat cells
            const float padL = (bar.hasLeftBar && (bar.leftBar == ChordProGridTokenKind::BarRepeatStart ||
                                                   bar.leftBar == ChordProGridTokenKind::BarRepeatBoth))
                                   ? 13.0f : 9.0f;
            const float padR = (boundaryKind == ChordProGridTokenKind::BarRepeatEnd ||
                                boundaryKind == ChordProGridTokenKind::BarRepeatBoth)
                                   ? 13.0f : 7.0f;
            const float innerX = barLeft + padL;
            const float innerW = std::max(24.0f, barW - padL - padR);
            const int beatCount = static_cast<int>(bar.beats.size());
            if (beatCount <= 0) continue;

            const float slotW = innerW / static_cast<float>(beatCount);
            float prevRightX = innerX;

            // If capo brackets are shown in a tight measure, shrink slightly so chords stay inside barlines
            juce::Font barChordFont = chordFont;
            juce::Font barCapoFont = baseCapoFont;
            float barBaseline = textBaseline;
            if (capoFret > 0) {
                float estW = 0.0f;
                for (int si = 0; si < beatCount; ++si) {
                    const auto& beat = bar.beats[static_cast<size_t>(si)];
                    if (beat.kind == ChordProGridTokenKind::Chord) {
                        const std::string disp = (transposeSemitones != 0)
                            ? ChordProParser::transposeChord(beat.text, transposeSemitones, preferFlats)
                            : beat.text;
                        const std::string capoStr = ChordProParser::computeCapoChord(
                            beat.text, transposeSemitones, capoFret, capoPreferFlats);
                        juce::GlyphArrangement ga;
                        ga.addLineOfText(barChordFont, juce::String::fromUTF8(disp.c_str()), 0.0f, 0.0f);
                        estW += ga.getBoundingBox(0, -1, true).getWidth() + 4.0f;
                        if (!capoStr.empty()) {
                            juce::GlyphArrangement cga;
                            cga.addLineOfText(barCapoFont, " (" + juce::String::fromUTF8(capoStr.c_str()) + ")", 0.0f, 0.0f);
                            estW += cga.getBoundingBox(0, -1, true).getWidth();
                        }
                    } else {
                        estW += 8.0f;
                    }
                }
                if (estW > innerW && estW > 1.0f) {
                    const float shrink = std::clamp(innerW / estW, 0.72f, 1.0f);
                    barChordFont = juce::Font { juce::FontOptions(std::max(6.5f, chordFont.getHeight() * shrink), juce::Font::bold) };
                    barCapoFont = juce::Font { juce::FontOptions(std::max(6.0f, baseCapoFont.getHeight() * shrink), juce::Font::plain) };
                    barBaseline = midY + barChordFont.getAscent() * 0.5f - barChordFont.getDescent() * 0.35f;
                }
            }

            for (int si = 0; si < beatCount; ++si) {
                const auto& beat = bar.beats[static_cast<size_t>(si)];
                const float slotX = innerX + static_cast<float>(si) * slotW;
                const float drawX = std::max(slotX, prevRightX);

                switch (beat.kind) {
                    case ChordProGridTokenKind::Chord: {
                        const std::string disp = (transposeSemitones != 0)
                            ? ChordProParser::transposeChord(beat.text, transposeSemitones, preferFlats)
                            : beat.text;
                        const juce::String chordStr = juce::String::fromUTF8(disp.c_str());
                        g.setFont(barChordFont);
                        g.setColour(chordCol);
                        g.drawSingleLineText(chordStr,
                                             static_cast<int>(std::round(drawX)),
                                             static_cast<int>(std::round(barBaseline)));
                        juce::GlyphArrangement ga;
                        ga.addLineOfText(barChordFont, chordStr, 0.0f, 0.0f);
                        float rightX = drawX + ga.getBoundingBox(0, -1, true).getWidth();

                        if (capoFret > 0) {
                            const std::string capoStr = ChordProParser::computeCapoChord(
                                beat.text, transposeSemitones, capoFret, capoPreferFlats);
                            if (!capoStr.empty()) {
                                const juce::String capoDisp = " (" + juce::String::fromUTF8(capoStr.c_str()) + ")";
                                g.setFont(barCapoFont);
                                g.setColour(capoCol);
                                g.drawSingleLineText(capoDisp,
                                                     static_cast<int>(std::round(rightX)),
                                                     static_cast<int>(std::round(barBaseline)));
                                juce::GlyphArrangement cga;
                                cga.addLineOfText(barCapoFont, capoDisp, 0.0f, 0.0f);
                                rightX += cga.getBoundingBox(0, -1, true).getWidth();
                            }
                        }
                        prevRightX = rightX + 4.5f;
                        break;
                    }
                    case ChordProGridTokenKind::BeatSlash: {
                        const float cx = std::max(slotX + 4.0f, prevRightX + 2.0f);
                        const float halfH = chordFont.getHeight() * 0.30f;
                        g.setColour(beatCol);
                        g.drawLine(cx - 2.2f, midY + halfH, cx + 2.4f, midY - halfH, 1.55f);
                        prevRightX = cx + 6.0f;
                        break;
                    }
                    case ChordProGridTokenKind::BeatDot: {
                        const float cx = std::max(slotX + 4.0f, prevRightX + 2.0f);
                        g.setColour(beatCol);
                        g.fillEllipse(cx - 1.7f, midY - 1.7f, 3.4f, 3.4f);
                        prevRightX = cx + 5.5f;
                        break;
                    }
                    case ChordProGridTokenKind::RepeatBar: {
                        const float cx = innerX + innerW * 0.5f;
                        g.setFont(chordFont);
                        g.setColour(repeatBarCol);
                        g.drawText("%",
                                   static_cast<int>(cx - 10.0f), static_cast<int>(boxTop),
                                   20, static_cast<int>(boxH),
                                   juce::Justification::centred, false);
                        prevRightX = cx + 10.0f;
                        break;
                    }
                    case ChordProGridTokenKind::Annotation: {
                        const juce::String str = juce::String::fromUTF8(beat.text.c_str());
                        g.setFont(annotFont);
                        g.setColour(AppTheme::warningAmber.withAlpha(0.90f * alpha));
                        g.drawSingleLineText(str,
                                             static_cast<int>(std::round(drawX)),
                                             static_cast<int>(std::round(textBaseline)));
                        juce::GlyphArrangement ga;
                        ga.addLineOfText(annotFont, str, 0.0f, 0.0f);
                        prevRightX = drawX + ga.getBoundingBox(0, -1, true).getWidth() + 5.0f;
                        break;
                    }
                    default:
                        break;
                }
            }
        }

        // Trailing repeat/volta annotation pill (e.g. "(2x)", "x2")
        if (!annotText.empty()) {
            const float px = originX + totalGridW + 8.0f;
            const float pw = std::max(28.0f, annotReserve - 10.0f);
            juce::Rectangle<float> pill(px, midY - 10.0f, pw, 20.0f);
            g.setColour(lightTheme ? juce::Colour(0xFFFFFBEB) : AppTheme::warningAmber.withAlpha(0.18f * alpha));
            g.fillRoundedRectangle(pill, 4.0f);
            g.setColour(lightTheme ? juce::Colour(0xFFFCD34D) : AppTheme::warningAmber.withAlpha(0.60f * alpha));
            g.drawRoundedRectangle(pill, 4.0f, 1.0f);
            g.setFont(annotFont);
            g.setColour(lightTheme ? juce::Colour(0xFFB45309) : AppTheme::warningAmber.brighter(0.45f).withAlpha(alpha));
            g.drawText(juce::String::fromUTF8(annotText.c_str()), pill.toNearestInt(), juce::Justification::centred, true);
        }
    }
};

} // namespace tracks
