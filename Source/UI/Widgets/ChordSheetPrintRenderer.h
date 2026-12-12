#pragma once

#include "ChordGridRenderer.h"
#include "../../Models/ChordProParser.h"
#include <juce_gui_basics/juce_gui_basics.h>
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace tracks {

struct ChordSheetLayoutHelpers {
    static const std::array<const char*, 24>& standardKeys() {
        static const std::array<const char*, 24> kKeys = {
            "C", "Db", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B",
            "Am", "Bbm", "Bm", "Cm", "C#m", "Dm", "Ebm", "Em", "Fm", "F#m", "Gm", "G#m"
        };
        return kKeys;
    }

    static float measureTextWidth(const juce::Font& font, const juce::String& text) {
        if (text.isEmpty()) return 0.0f;
        juce::GlyphArrangement ga;
        ga.addLineOfText(font, text, 0.0f, 0.0f);
        return ga.getBoundingBox(0, -1, true).getWidth();
    }

    struct FontWidthCache {
        float fontSize = -1.0f;
        float lyricSentinelW = 0.0f;
        std::unordered_map<std::string, float> chordWidths;
        std::unordered_map<std::string, float> capoWidths;
        std::unordered_map<std::string, float> lyricWidths;
        std::unordered_map<std::string, float> headerWidths;

        void prepare(float newFontSize, const juce::Font& lyricFont) {
            if (std::abs(fontSize - newFontSize) > 0.01f) {
                fontSize = newFontSize;
                chordWidths.clear();
                capoWidths.clear();
                lyricWidths.clear();
                headerWidths.clear();
                lyricSentinelW = measureTextWidth(lyricFont, "|");
            }
            if (chordWidths.size() > 1024) chordWidths.clear();
            if (capoWidths.size() > 1024) capoWidths.clear();
            if (lyricWidths.size() > 2048) lyricWidths.clear();
            if (headerWidths.size() > 512) headerWidths.clear();
        }

        float getChordWidth(const juce::Font& font, const std::string& text) {
            if (text.empty()) return 0.0f;
            auto it = chordWidths.find(text);
            if (it != chordWidths.end()) return it->second;
            const float w = measureTextWidth(font, juce::String::fromUTF8(text.c_str()));
            chordWidths.emplace(text, w);
            return w;
        }

        float getCapoWidth(const juce::Font& font, const std::string& text) {
            if (text.empty()) return 0.0f;
            auto it = capoWidths.find(text);
            if (it != capoWidths.end()) return it->second;
            const float w = measureTextWidth(font, juce::String::fromUTF8(text.c_str()));
            capoWidths.emplace(text, w);
            return w;
        }

        float getLyricAdvance(const juce::Font& font, const std::string& text) {
            if (text.empty()) return 0.0f;
            auto it = lyricWidths.find(text);
            if (it != lyricWidths.end()) return it->second;
            const float withSentinel = measureTextWidth(font, juce::String::fromUTF8(text.c_str()) + "|");
            const float w = std::max(0.0f, withSentinel - lyricSentinelW);
            lyricWidths.emplace(text, w);
            return w;
        }

        float getHeaderWidth(const juce::Font& font, const std::string& upperText) {
            if (upperText.empty()) return 0.0f;
            auto it = headerWidths.find(upperText);
            if (it != headerWidths.end()) return it->second;
            const float w = measureTextWidth(font, juce::String::fromUTF8(upperText.c_str()));
            headerWidths.emplace(upperText, w);
            return w;
        }
    };

    struct SectionGroup {
        std::vector<const ChordProLine*> lines;
    };

    struct VisualRun {
        juce::String chord;
        juce::String capoChord;
        juce::String lyric;
        float x = 0.0f;
        float chordWidth = 0.0f;
    };

    struct WrappedSubLine {
        std::vector<VisualRun> runs;
        bool hasChord = false;
        bool hasLyric = false;
    };

    static std::vector<WrappedSubLine> layoutLyricLine(const ChordProLine& line,
                                                       int transposeSemitones,
                                                       bool preferFlats,
                                                       const juce::Font& chordFont,
                                                       const juce::Font& lyricFont,
                                                       float maxWidth,
                                                       FontWidthCache& cache,
                                                       int capoFret = 0,
                                                       bool capoPreferFlats = false,
                                                       const juce::Font* capoFont = nullptr) {
        std::vector<WrappedSubLine> result;
        WrappedSubLine current;

        const float chordGap = std::max(6.0f, chordFont.getHeight() * 0.45f);
        const juce::Font& effectiveCapoFont = capoFont ? *capoFont : chordFont;
        float cursorX = 0.0f;
        float chordRightX = 0.0f;

        auto flushCurrent = [&]() {
            if (!current.runs.empty()) {
                result.push_back(std::move(current));
                current = WrappedSubLine{};
            }
            cursorX = 0.0f;
            chordRightX = 0.0f;
        };

        for (const auto& seg : line.segments) {
            const std::string chordStr = seg.chord.empty()
                ? std::string{}
                : ChordProParser::transposeChord(seg.chord, transposeSemitones, preferFlats);
            std::string capoDispStr;
            if (capoFret > 0 && !seg.chord.empty()) {
                const std::string capoSym = ChordProParser::computeCapoChord(
                    seg.chord, transposeSemitones, capoFret, capoPreferFlats);
                if (!capoSym.empty()) {
                    capoDispStr = " (" + capoSym + ")";
                }
            }
            const std::string& lyricStr = seg.lyric;

            const float chordW = cache.getChordWidth(chordFont, chordStr);
            const float capoW = capoDispStr.empty() ? 0.0f : cache.getCapoWidth(effectiveCapoFont, capoDispStr);
            const float totalChordW = chordW + capoW;
            const float lyricW = cache.getLyricAdvance(lyricFont, lyricStr);

            float drawX = chordStr.empty() ? cursorX : std::max(cursorX, chordRightX);
            const float segRight = std::max(drawX + lyricW, chordStr.empty() ? 0.0f : (drawX + totalChordW));

            if (!current.runs.empty() && maxWidth > 120.0f && segRight > maxWidth) {
                flushCurrent();
                drawX = 0.0f;
            }

            VisualRun run;
            if (!chordStr.empty()) run.chord = juce::String::fromUTF8(chordStr.c_str());
            if (!capoDispStr.empty()) run.capoChord = juce::String::fromUTF8(capoDispStr.c_str());
            if (!lyricStr.empty()) run.lyric = juce::String::fromUTF8(lyricStr.c_str());
            run.x = drawX;
            run.chordWidth = chordW;

            if (!chordStr.empty()) {
                current.hasChord = true;
                chordRightX = drawX + totalChordW + chordGap;
            }
            for (unsigned char c : lyricStr) {
                if (!std::isspace(c)) {
                    current.hasLyric = true;
                    break;
                }
            }

            cursorX = drawX + lyricW;
            if (lyricStr.empty() && !chordStr.empty()) {
                cursorX = chordRightX;
            }
            current.runs.push_back(std::move(run));
        }

        flushCurrent();
        return result;
    }
};

// Shared A4 Portrait (210mm x 297mm = 595.28pt x 841.89pt) chord sheet pagination & drawing engine.
// Used identically by single-song Printable View and whole-set Printable Setlist view.
class PrintableA4SheetEngine {
public:
    static constexpr float kA4W = 595.28f;
    static constexpr float kA4H = 841.89f;
    static constexpr float kMarginX = 39.7f;    // ~14mm
    static constexpr float kMarginTop = 34.0f;  // ~12mm
    static constexpr float kMarginBot = 32.0f;
    static constexpr float kColGap = 24.0f;

    struct Config {
        const ChordProDocument* doc = nullptr;
        std::string title;
        std::string artist;
        std::string baseKey;
        std::string displayedKey;
        std::string tempo;
        std::string timeSig;
        int transposeSemitones = 0;
        bool preferFlats = false;
        int capoFret = 0;
        bool capoPreferFlats = false;
        std::string capoKey;
        float printFontPt = 10.5f;
        bool twoColumns = false;
        int songNumber = 0; // Optional 1-indexed set position prefix (e.g. "1. Song Title")
        std::string chordFlow; // Optional app-controlled flow (unique sections shown once + Flow roadmap)
    };

    void build(const Config& cfg) {
        cfg_ = cfg;
        snapshotDocMetadata(cfg.doc);
        ChordProDocument flowedDoc;
        if (cfg.doc && !cfg.chordFlow.empty()) {
            flowedDoc = ChordProParser::applyFlow(*cfg.doc, cfg.chordFlow, false);
            cfg_.doc = &flowedDoc;
            flowRoadmap_ = buildFlowRoadmap(flowedDoc.flow);
        } else {
            flowRoadmap_.clear();
        }
        rebuildPages(cfg_.twoColumns);
        cfg_.doc = nullptr; // Never retain external pointer past build()
    }

    int countPagesForLayout(const Config& cfg, bool testTwoColumns) {
        cfg_ = cfg;
        cfg_.twoColumns = testTwoColumns;
        snapshotDocMetadata(cfg.doc);
        ChordProDocument flowedDoc;
        if (cfg.doc && !cfg.chordFlow.empty()) {
            flowedDoc = ChordProParser::applyFlow(*cfg.doc, cfg.chordFlow, false);
            cfg_.doc = &flowedDoc;
            flowRoadmap_ = buildFlowRoadmap(flowedDoc.flow);
        } else {
            flowRoadmap_.clear();
        }
        rebuildPages(testTwoColumns);
        cfg_.doc = nullptr; // Never retain external pointer past countPagesForLayout()
        return std::max(1, static_cast<int>(pages_.size()));
    }

    int getPageCount() const {
        return std::max(1, static_cast<int>(pages_.size()));
    }

    const Config& getConfig() const { return cfg_; }

    juce::Image renderPageToImage(int pageIndex,
                                  int widthPx = 1654,
                                  int heightPx = 2339,
                                  const juce::String& footerOverride = {}) const {
        juce::Image img(juce::Image::RGB, widthPx, heightPx, true);
        juce::Graphics g(img);
        g.fillAll(juce::Colours::white);
        const float sx = static_cast<float>(widthPx) / kA4W;
        const float sy = static_cast<float>(heightPx) / kA4H;
        g.addTransform(juce::AffineTransform::scale(sx, sy));
        drawPageInA4Points(g, pageIndex, footerOverride);
        return img;
    }

    void drawPageInA4Points(juce::Graphics& g,
                            int pageIndex,
                            const juce::String& footerOverride = {}) const {
        const std::string rawTitle = !docTitle_.empty()
            ? docTitle_
            : (!cfg_.title.empty() ? cfg_.title : "Chord Sheet");
        const std::string titleStr = (cfg_.songNumber > 0)
            ? (std::to_string(cfg_.songNumber) + ". " + rawTitle)
            : rawTitle;
        const std::string artistStr = !docArtist_.empty() ? docArtist_ : cfg_.artist;

        // Page header
        if (pageIndex == 0) {
            const float headerTop = kMarginTop;
            const float rightEdgeStart = kA4W - kMarginX;

            std::vector<std::pair<juce::String, juce::Colour>> pills;
            if (!cfg_.displayedKey.empty()) {
                juce::String kTxt = "Key: " + juce::String::fromUTF8(cfg_.displayedKey.c_str());
                if (cfg_.transposeSemitones != 0 && !cfg_.baseKey.empty() && cfg_.baseKey != cfg_.displayedKey) {
                    kTxt += " (orig. " + juce::String::fromUTF8(cfg_.baseKey.c_str()) + ")";
                }
                pills.emplace_back(kTxt, juce::Colour(0xFF1D4ED8));
            }
            const std::string tempoStr = !cfg_.tempo.empty() ? cfg_.tempo : docTempo_;
            if (!tempoStr.empty()) {
                juce::String t = juce::String::fromUTF8(tempoStr.c_str());
                if (!t.containsIgnoreCase("bpm")) t += " BPM";
                pills.emplace_back(t, juce::Colour(0xFF334155));
            }
            const std::string timeStr = !docTimeSig_.empty() ? docTimeSig_ : cfg_.timeSig;
            if (!timeStr.empty()) {
                pills.emplace_back(juce::String::fromUTF8(timeStr.c_str()), juce::Colour(0xFF334155));
            }
            if (cfg_.capoFret > 0) {
                juce::String capoPill = "Capo " + juce::String(cfg_.capoFret);
                if (!cfg_.capoKey.empty()) {
                    capoPill += " (" + juce::String::fromUTF8(cfg_.capoKey.c_str()) + ")";
                }
                pills.emplace_back(capoPill, juce::Colour(0xFFB45309));
            } else if (!docCapo_.empty()) {
                pills.emplace_back("Capo " + juce::String::fromUTF8(docCapo_.c_str()), juce::Colour(0xFFB45309));
            }

            const juce::Font pillFont { juce::FontOptions(8.8f, juce::Font::bold) };
            float rightEdge = rightEdgeStart;
            for (auto it = pills.rbegin(); it != pills.rend(); ++it) {
                const float w = std::ceil(ChordSheetLayoutHelpers::measureTextWidth(pillFont, it->first)) + 13.0f;
                juce::Rectangle<float> r(rightEdge - w, headerTop + 4.0f, w, 17.0f);
                g.setColour(it->second.withAlpha(0.10f));
                g.fillRoundedRectangle(r, 3.5f);
                g.setColour(it->second.withAlpha(0.45f));
                g.drawRoundedRectangle(r, 3.5f, 0.75f);
                g.setColour(it->second);
                g.setFont(pillFont);
                g.drawText(it->first, r.toNearestInt(), juce::Justification::centred, true);
                rightEdge -= (w + 5.0f);
            }

            const float titleMaxW = std::max(140.0f, rightEdge - kMarginX - 8.0f);
            g.setColour(juce::Colour(0xFF0F172A));
            g.setFont(juce::FontOptions(17.5f, juce::Font::bold));
            g.drawText(juce::String::fromUTF8(titleStr.c_str()),
                       static_cast<int>(kMarginX), static_cast<int>(headerTop),
                       static_cast<int>(titleMaxW), 22,
                       juce::Justification::centredLeft, true);

            if (!artistStr.empty()) {
                g.setColour(juce::Colour(0xFF475569));
                g.setFont(juce::FontOptions(9.8f));
                g.drawText(juce::String::fromUTF8(artistStr.c_str()),
                           static_cast<int>(kMarginX), static_cast<int>(headerTop + 22.0f),
                           static_cast<int>(titleMaxW), 14,
                           juce::Justification::centredLeft, true);
            }

            g.setColour(juce::Colour(0xFF1E293B));
            g.fillRect(kMarginX, headerTop + 43.0f, kA4W - 2.0f * kMarginX, 1.4f);

            if (flowRoadmap_.isNotEmpty()) {
                juce::Rectangle<float> flowStrip(kMarginX, headerTop + 47.0f, kA4W - 2.0f * kMarginX, 15.0f);
                g.setColour(juce::Colour(0xFFF1F5F9));
                g.fillRoundedRectangle(flowStrip, 3.0f);
                g.setColour(juce::Colour(0xFFCBD5E1));
                g.drawRoundedRectangle(flowStrip, 3.0f, 0.6f);
                g.setColour(juce::Colour(0xFF334155));
                g.setFont(juce::FontOptions(8.2f, juce::Font::bold));
                g.drawText(flowRoadmap_, flowStrip.reduced(6.0f, 0.0f).toNearestInt(),
                           juce::Justification::centredLeft, true);
            }
        } else {
            g.setColour(juce::Colour(0xFF64748B));
            g.setFont(juce::FontOptions(8.5f, juce::Font::bold));
            g.drawText(juce::String::fromUTF8(titleStr.c_str()),
                       static_cast<int>(kMarginX), static_cast<int>(kMarginTop),
                       340, 14, juce::Justification::centredLeft, true);
            g.setColour(juce::Colour(0xFFCBD5E1));
            g.fillRect(kMarginX, kMarginTop + 15.0f, kA4W - 2.0f * kMarginX, 0.75f);
        }

        // Page sections
        if (pageIndex >= 0 && pageIndex < static_cast<int>(pages_.size())) {
            const auto& page = pages_[static_cast<size_t>(pageIndex)];
            if (page.hasDivider && page.dividerBottom > page.dividerTop) {
                g.setColour(juce::Colour(0xFFE2E8F0));
                g.drawLine(page.dividerX, page.dividerTop, page.dividerX, page.dividerBottom, 0.8f);
            }

            const float chordAscent = chordFont_.getAscent();
            const float lyricAscent = lyricFont_.getAscent();

            for (const auto& ps : page.placed) {
                if (ps.sectionIndex >= sections_.size()) continue;
                const auto& sec = sections_[ps.sectionIndex];
                const float sx = ps.x;
                const float sy = ps.y;

                if (sec.hasAccentBar) {
                    g.setColour(sec.accentBarColour);
                    g.fillRoundedRectangle(sx + sec.accentBarRect.getX(),
                                           sy + sec.accentBarRect.getY(),
                                           sec.accentBarRect.getWidth(),
                                           sec.accentBarRect.getHeight(),
                                           1.2f);
                }

                for (const auto& item : sec.items) {
                    const float itemTop = sy + item.relY;
                    switch (item.kind) {
                        case PrintItem::Kind::SectionHeader: {
                            juce::Rectangle<float> pill(sx, itemTop, item.width, item.height);
                            g.setColour(item.accent.withAlpha(0.09f));
                            g.fillRoundedRectangle(pill, 3.0f);
                            g.setColour(item.accent.withAlpha(0.38f));
                            g.drawRoundedRectangle(pill, 3.0f, 0.75f);
                            g.setColour(item.accent);
                            g.setFont(headerFont_);
                            g.drawText(item.text, pill.toNearestInt(), juce::Justification::centred, true);
                            break;
                        }
                        case PrintItem::Kind::Comment: {
                            g.setColour(juce::Colour(0xFF475569));
                            g.setFont(commentFont_);
                            g.drawText(item.text,
                                       static_cast<int>(sx + item.relX), static_cast<int>(itemTop),
                                       static_cast<int>(item.width), static_cast<int>(item.height),
                                       juce::Justification::centredLeft, true);
                            break;
                        }
                        case PrintItem::Kind::TabLine: {
                            const float bx = sx + item.relX;
                            g.setColour(juce::Colour(0xFFF8FAFC));
                            g.fillRect(bx - 2.0f, itemTop, item.width + 4.0f, item.height);
                            g.setColour(juce::Colour(0xFF1E3A8A));
                            g.setFont(tabFont_);
                            g.drawText(item.text,
                                       static_cast<int>(bx + 2.0f), static_cast<int>(itemTop),
                                       static_cast<int>(item.width - 4.0f), static_cast<int>(item.height),
                                       juce::Justification::centredLeft, false);
                            break;
                        }
                        case PrintItem::Kind::ChordGrid: {
                            ChordGridRenderer::drawChordGridRow(
                                g, item.gridRow, item.gridAlignedBars,
                                sx + item.relX, itemTop, item.width, item.height - 2.0f,
                                chordFont_, cfg_.transposeSemitones, cfg_.preferFlats, 1.0f, true,
                                cfg_.capoFret, cfg_.capoPreferFlats);
                            break;
                        }
                        case PrintItem::Kind::LyricSubLine: {
                            const float bx = sx + item.relX;
                            if (item.subLine.hasChord) {
                                const int baselineY = static_cast<int>(std::round(itemTop + chordAscent));
                                for (const auto& run : item.subLine.runs) {
                                    if (run.chord.isNotEmpty()) {
                                        g.setColour(juce::Colour(0xFF1D4ED8));
                                        g.setFont(chordFont_);
                                        g.drawSingleLineText(run.chord,
                                                             static_cast<int>(std::round(bx + run.x)),
                                                             baselineY);
                                        if (run.capoChord.isNotEmpty()) {
                                            g.setColour(juce::Colour(0xFFB45309));
                                            g.setFont(capoChordFont_);
                                            g.drawSingleLineText(run.capoChord,
                                                                 static_cast<int>(std::round(bx + run.x + run.chordWidth)),
                                                                 baselineY);
                                        }
                                    }
                                }
                            }
                            if (item.subLine.hasLyric) {
                                g.setColour(juce::Colour(0xFF111827));
                                g.setFont(lyricFont_);
                                const int baselineY = static_cast<int>(std::round(itemTop + item.lyricOffsetY + lyricAscent));
                                for (const auto& run : item.subLine.runs) {
                                    if (run.lyric.isNotEmpty()) {
                                        g.drawSingleLineText(run.lyric,
                                                             static_cast<int>(std::round(bx + run.x)),
                                                             baselineY);
                                    }
                                }
                            }
                            break;
                        }
                    }
                }
            }
        }

        // Footer page number
        juce::String pgTxt = footerOverride;
        if (pgTxt.isEmpty() && pages_.size() > 1) {
            pgTxt = "Page " + juce::String(pageIndex + 1) + " of " + juce::String(static_cast<int>(pages_.size()));
        }
        if (pgTxt.isNotEmpty()) {
            g.setColour(juce::Colour(0xFF64748B));
            g.setFont(juce::FontOptions(8.2f));
            g.drawText(pgTxt,
                       static_cast<int>(kMarginX), static_cast<int>(kA4H - kMarginBot + 2.0f),
                       static_cast<int>(kA4W - 2.0f * kMarginX), 14,
                       juce::Justification::centredRight, false);
        }
    }

private:
    struct PrintItem {
        enum class Kind {
            SectionHeader,
            Comment,
            TabLine,
            ChordGrid,
            LyricSubLine
        };
        Kind kind = Kind::LyricSubLine;
        float relX = 0.0f;
        float relY = 0.0f;
        float width = 0.0f;
        float height = 0.0f;
        float lyricOffsetY = 0.0f;
        juce::String text;
        juce::Colour accent;
        ChordSheetLayoutHelpers::WrappedSubLine subLine;
        ChordProParser::ParsedGridRow gridRow;
        int gridAlignedBars = 4;
    };

    struct PrintSection {
        float height = 0.0f;
        bool hasAccentBar = false;
        juce::Rectangle<float> accentBarRect;
        juce::Colour accentBarColour;
        std::vector<PrintItem> items;
    };

    struct PlacedSection {
        size_t sectionIndex = 0;
        float x = 0.0f;
        float y = 0.0f;
    };

    void snapshotDocMetadata(const ChordProDocument* doc) {
        if (doc) {
            docTitle_ = doc->title;
            docArtist_ = doc->artist;
            docTempo_ = doc->tempo;
            docTimeSig_ = doc->timeSignature;
            docCapo_ = doc->capo;
        } else {
            docTitle_.clear();
            docArtist_.clear();
            docTempo_.clear();
            docTimeSig_.clear();
            docCapo_.clear();
        }
    }

    struct PrintPage {
        std::vector<PlacedSection> placed;
        bool hasDivider = false;
        float dividerX = 0.0f;
        float dividerTop = 0.0f;
        float dividerBottom = 0.0f;
    };

    static juce::Colour printHeaderColour(const std::string& headerText, ChordProBlockType blockType) {
        const std::string low = ChordProParser::toLower(headerText);
        if (blockType == ChordProBlockType::Chorus || low.find("chorus") != std::string::npos) {
            return juce::Colour(0xFF6D28D9);
        }
        if (blockType == ChordProBlockType::Bridge || low.find("bridge") != std::string::npos) {
            return juce::Colour(0xFFB45309);
        }
        if (blockType == ChordProBlockType::Verse || low.find("verse") != std::string::npos) {
            return juce::Colour(0xFF1D4ED8);
        }
        if (low.find("intro") != std::string::npos || low.find("outro") != std::string::npos ||
            low.find("ending") != std::string::npos || low.find("interlude") != std::string::npos ||
            low.find("instrumental") != std::string::npos || low.find("tag") != std::string::npos ||
            low.find("turnaround") != std::string::npos) {
            return juce::Colour(0xFF047857);
        }
        return juce::Colour(0xFF334155);
    }

    std::vector<ChordSheetLayoutHelpers::SectionGroup> buildGroups() const {
        std::vector<ChordSheetLayoutHelpers::SectionGroup> groups;
        if (!cfg_.doc) return groups;
        ChordSheetLayoutHelpers::SectionGroup current;
        for (const auto& line : cfg_.doc->lines) {
            if (line.kind == ChordProLineKind::SectionHeader && !current.lines.empty()) {
                while (!current.lines.empty() && current.lines.back()->kind == ChordProLineKind::Blank) {
                    current.lines.pop_back();
                }
                if (!current.lines.empty()) groups.push_back(std::move(current));
                current = ChordSheetLayoutHelpers::SectionGroup{};
            }
            if (current.lines.empty() && line.kind == ChordProLineKind::Blank) continue;
            current.lines.push_back(&line);
        }
        while (!current.lines.empty() && current.lines.back()->kind == ChordProLineKind::Blank) {
            current.lines.pop_back();
        }
        if (!current.lines.empty()) groups.push_back(std::move(current));
        return groups;
    }

    PrintSection layoutSection(const ChordSheetLayoutHelpers::SectionGroup& group, float colW) {
        PrintSection sec;
        const float pt = cfg_.printFontPt;
        const float chordLineH = chordFont_.getHeight() + 1.4f;
        const float lyricLineH = lyricFont_.getHeight() + 2.0f;
        const float lineGap = std::max(3.2f, pt * 0.34f);
        const float sectionBottomGap = std::max(8.0f, pt * 0.90f);

        ChordProBlockType sectionBlock = ChordProBlockType::Normal;
        for (const auto* line : group.lines) {
            if (line->kind == ChordProLineKind::SectionHeader) {
                const std::string low = ChordProParser::toLower(line->text);
                if (low.find("chorus") != std::string::npos) sectionBlock = ChordProBlockType::Chorus;
                else if (low.find("bridge") != std::string::npos) sectionBlock = ChordProBlockType::Bridge;
            }
            if (line->blockType == ChordProBlockType::Chorus || line->blockType == ChordProBlockType::Bridge) {
                sectionBlock = line->blockType;
            }
        }

        const bool drawAccent = (sectionBlock == ChordProBlockType::Chorus || sectionBlock == ChordProBlockType::Bridge);
        const float indentX = drawAccent ? 10.0f : 0.0f;
        const float bodyW = std::max(100.0f, colW - indentX);

        int maxGridBars = 0;
        for (const auto* line : group.lines) {
            if (line->kind == ChordProLineKind::ChordGrid) {
                const auto pg = ChordProParser::groupGridTokensIntoMeasures(line->gridTokens);
                maxGridBars = std::max(maxGridBars, static_cast<int>(pg.bars.size()));
            }
        }
        if (maxGridBars <= 0) maxGridBars = 4;

        float y = 0.0f;
        float accentStartY = -1.0f;
        float accentEndY = 0.0f;

        for (const auto* line : group.lines) {
            switch (line->kind) {
                case ChordProLineKind::Blank:
                    y += lyricLineH * 0.45f;
                    break;
                case ChordProLineKind::SectionHeader: {
                    const juce::String badgeText = juce::String::fromUTF8(line->text.c_str()).toUpperCase();
                    const float textW = widthCache_.getHeaderWidth(headerFont_, badgeText.toStdString());
                    const float pillW = std::min(colW, textW + 14.0f);
                    const float pillH = headerFont_.getHeight() + 5.5f;

                    PrintItem item;
                    item.kind = PrintItem::Kind::SectionHeader;
                    item.relX = 0.0f;
                    item.relY = y;
                    item.width = pillW;
                    item.height = pillH;
                    item.text = badgeText;
                    item.accent = printHeaderColour(line->text, line->blockType);
                    sec.items.push_back(std::move(item));

                    y += pillH + 5.0f;
                    if (drawAccent && accentStartY < 0.0f) accentStartY = y - 1.5f;
                    break;
                }
                case ChordProLineKind::Comment: {
                    if (drawAccent && accentStartY < 0.0f) accentStartY = y;
                    const float h = commentFont_.getHeight() + 3.0f;
                    PrintItem item;
                    item.kind = PrintItem::Kind::Comment;
                    item.relX = indentX;
                    item.relY = y;
                    item.width = bodyW;
                    item.height = h;
                    item.text = juce::String::fromUTF8(line->text.c_str());
                    sec.items.push_back(std::move(item));
                    y += h + 2.5f;
                    accentEndY = y;
                    break;
                }
                case ChordProLineKind::TabLine: {
                    const float h = tabFont_.getHeight() + 2.5f;
                    PrintItem item;
                    item.kind = PrintItem::Kind::TabLine;
                    item.relX = indentX;
                    item.relY = y;
                    item.width = bodyW;
                    item.height = h;
                    item.text = juce::String::fromUTF8(line->text.c_str());
                    sec.items.push_back(std::move(item));
                    y += h;
                    break;
                }
                case ChordProLineKind::ChordGrid: {
                    if (drawAccent && accentStartY < 0.0f) accentStartY = y;
                    auto pg = ChordProParser::groupGridTokensIntoMeasures(line->gridTokens);
                    if (!pg.bars.empty()) {
                        const float rowH = std::max(22.0f, chordFont_.getHeight() + 11.0f);
                        PrintItem item;
                        item.kind = PrintItem::Kind::ChordGrid;
                        item.relX = indentX;
                        item.relY = y;
                        item.width = bodyW;
                        item.height = rowH;
                        item.gridRow = std::move(pg);
                        item.gridAlignedBars = maxGridBars;
                        sec.items.push_back(std::move(item));
                        y += rowH;
                        accentEndY = y - 1.5f;
                    }
                    break;
                }
                case ChordProLineKind::LyricWithChords: {
                    if (drawAccent && accentStartY < 0.0f) accentStartY = y;
                    auto subLines = ChordSheetLayoutHelpers::layoutLyricLine(
                        *line, cfg_.transposeSemitones, cfg_.preferFlats,
                        chordFont_, lyricFont_, bodyW, widthCache_,
                        cfg_.capoFret, cfg_.capoPreferFlats, &capoChordFont_);
                    for (auto& sub : subLines) {
                        float stepH = 0.0f;
                        if (sub.hasChord && sub.hasLyric) stepH = chordLineH + lyricLineH + lineGap;
                        else if (sub.hasChord) stepH = chordLineH + lineGap * 1.1f;
                        else stepH = lyricLineH + lineGap * 0.8f;

                        PrintItem item;
                        item.kind = PrintItem::Kind::LyricSubLine;
                        item.relX = indentX;
                        item.relY = y;
                        item.width = bodyW;
                        item.height = stepH;
                        item.lyricOffsetY = sub.hasChord ? chordLineH : 0.0f;
                        item.subLine = std::move(sub);
                        sec.items.push_back(std::move(item));
                        y += stepH;
                    }
                    accentEndY = y - lineGap * 0.5f;
                    break;
                }
            }
        }

        if (drawAccent && accentStartY >= 0.0f && accentEndY > accentStartY + 3.0f) {
            sec.hasAccentBar = true;
            sec.accentBarRect = juce::Rectangle<float>(1.5f, accentStartY, 2.5f, accentEndY - accentStartY);
            sec.accentBarColour = (sectionBlock == ChordProBlockType::Chorus)
                ? juce::Colour(0xFF8B5CF6)
                : juce::Colour(0xFFF59E0B);
        }

        sec.height = y + sectionBottomGap;
        return sec;
    }

    void rebuildPages(bool useTwoCols) {
        sections_.clear();
        pages_.clear();

        const float pt = std::clamp(cfg_.printFontPt, 7.0f, 15.0f);
        lyricFont_ = juce::Font { juce::FontOptions(pt) };
        chordFont_ = juce::Font { juce::FontOptions(pt * 0.96f, juce::Font::bold) };
        capoChordFont_ = juce::Font { juce::FontOptions(std::max(6.5f, pt * 0.85f), juce::Font::plain) };
        headerFont_ = juce::Font { juce::FontOptions(std::max(7.8f, pt * 0.78f), juce::Font::bold) };
        commentFont_ = juce::Font { juce::FontOptions(pt * 0.88f, juce::Font::italic) };
        tabFont_ = juce::Font { juce::FontOptions(juce::Font::getDefaultMonospacedFontName(),
                                                  pt * 0.80f, juce::Font::plain) };
        widthCache_.prepare(pt, lyricFont_);

        const float contentW = kA4W - 2.0f * kMarginX;
        const float colW = useTwoCols ? ((contentW - kColGap) * 0.5f) : contentW;

        const auto groups = buildGroups();
        sections_.reserve(groups.size());
        float totalH = 0.0f;
        for (const auto& g : groups) {
            auto sec = layoutSection(g, colW);
            totalH += sec.height;
            sections_.push_back(std::move(sec));
        }

        const float page1BodyTop = kMarginTop + (flowRoadmap_.isNotEmpty() ? 70.0f : 56.0f);
        const float contBodyTop = kMarginTop + 22.0f;
        const float bodyBottom = kA4H - kMarginBot - 12.0f;
        const float page1BodyH = bodyBottom - page1BodyTop;

        if (sections_.empty()) {
            pages_.push_back(PrintPage{});
            return;
        }

        if (!useTwoCols) {
            PrintPage cur;
            float y = page1BodyTop;
            for (size_t i = 0; i < sections_.size(); ++i) {
                const auto& sec = sections_[i];
                if (!cur.placed.empty() && y + sec.height > bodyBottom) {
                    pages_.push_back(std::move(cur));
                    cur = PrintPage{};
                    y = contBodyTop;
                }
                cur.placed.push_back({ i, kMarginX, y });
                y += sec.height;
            }
            if (!cur.placed.empty()) pages_.push_back(std::move(cur));
            return;
        }

        // 2-Column Mode: first try balanced single-page split
        size_t bestSplit = sections_.size();
        float bestDiff = totalH;
        float running = 0.0f;
        for (size_t i = 0; i < sections_.size(); ++i) {
            running += sections_[i].height;
            const float diff = std::abs(running - (totalH - running));
            if (diff <= bestDiff) {
                bestDiff = diff;
                bestSplit = i + 1;
            }
        }

        float leftTotal = 0.0f;
        for (size_t i = 0; i < bestSplit && i < sections_.size(); ++i) leftTotal += sections_[i].height;
        float rightTotal = 0.0f;
        for (size_t i = bestSplit; i < sections_.size(); ++i) rightTotal += sections_[i].height;

        const float rightX = kMarginX + colW + kColGap;
        const float divX = kMarginX + colW + kColGap * 0.5f;

        if (std::max(leftTotal, rightTotal) <= page1BodyH) {
            PrintPage page;
            float yL = page1BodyTop;
            for (size_t i = 0; i < bestSplit && i < sections_.size(); ++i) {
                page.placed.push_back({ i, kMarginX, yL });
                yL += sections_[i].height;
            }
            float yR = page1BodyTop;
            for (size_t i = bestSplit; i < sections_.size(); ++i) {
                page.placed.push_back({ i, rightX, yR });
                yR += sections_[i].height;
            }
            if (bestSplit < sections_.size()) {
                page.hasDivider = true;
                page.dividerX = divX;
                page.dividerTop = page1BodyTop;
                page.dividerBottom = std::max(yL, yR) - 6.0f;
            }
            pages_.push_back(std::move(page));
            return;
        }

        // Multi-page 2-column flow: fill left column then right column on each A4 page
        PrintPage cur;
        int col = 0;
        float pageTop = page1BodyTop;
        float y = pageTop;
        float maxColBottom = pageTop;

        for (size_t i = 0; i < sections_.size(); ++i) {
            const auto& sec = sections_[i];
            if (!cur.placed.empty() && y + sec.height > bodyBottom) {
                if (col == 0) {
                    col = 1;
                    y = pageTop;
                } else {
                    if (cur.hasDivider) {
                        cur.dividerTop = pageTop;
                        cur.dividerBottom = std::max(pageTop + 20.0f, maxColBottom - 6.0f);
                    }
                    pages_.push_back(std::move(cur));
                    cur = PrintPage{};
                    col = 0;
                    pageTop = contBodyTop;
                    y = pageTop;
                    maxColBottom = pageTop;
                }
            }
            const float x = (col == 0) ? kMarginX : rightX;
            if (col == 1) {
                cur.hasDivider = true;
                cur.dividerX = divX;
            }
            cur.placed.push_back({ i, x, y });
            y += sec.height;
            maxColBottom = std::max(maxColBottom, y);
        }
        if (!cur.placed.empty()) {
            if (cur.hasDivider) {
                cur.dividerTop = pageTop;
                cur.dividerBottom = std::max(pageTop + 20.0f, maxColBottom - 6.0f);
            }
            pages_.push_back(std::move(cur));
        }
    }

    static juce::String buildFlowRoadmap(const std::string& resolvedFlow) {
        const auto toks = ChordProParser::parseFlowTokens(resolvedFlow);
        if (toks.empty()) return {};
        juce::String out = "Flow: ";
        const juce::String arrow = juce::String::fromUTF8("  \xE2\x86\x92  ");
        for (size_t i = 0; i < toks.size(); ++i) {
            if (i > 0) out += arrow;
            out += juce::String::fromUTF8(toks[i].c_str());
        }
        return out;
    }

    Config cfg_;
    juce::String flowRoadmap_;
    std::string docTitle_;
    std::string docArtist_;
    std::string docTempo_;
    std::string docTimeSig_;
    std::string docCapo_;
    juce::Font lyricFont_ { juce::FontOptions(10.5f) };
    juce::Font chordFont_ { juce::FontOptions(10.0f, juce::Font::bold) };
    juce::Font capoChordFont_ { juce::FontOptions(9.0f, juce::Font::plain) };
    juce::Font headerFont_ { juce::FontOptions(8.5f, juce::Font::bold) };
    juce::Font commentFont_ { juce::FontOptions(9.2f, juce::Font::italic) };
    juce::Font tabFont_ { juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), 8.5f, juce::Font::plain) };
    ChordSheetLayoutHelpers::FontWidthCache widthCache_;
    std::vector<PrintSection> sections_;
    std::vector<PrintPage> pages_;
};

} // namespace tracks
