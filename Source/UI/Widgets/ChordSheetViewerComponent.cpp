#include "ChordSheetViewerComponent.h"
#include "ChordGridRenderer.h"
#include "ChordSheetPrintRenderer.h"
#include "../../Common/AppTheme.h"
#include "../../Common/MacPrintHelper.h"
#include "../../Services/ChordProPrintExporter.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <unordered_map>
#include <vector>

namespace tracks {

namespace {

const std::array<const char*, 24>& standardKeys() {
    static const std::array<const char*, 24> kKeys = {
        "C", "Db", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B",
        "Am", "Bbm", "Bm", "Cm", "C#m", "Dm", "Ebm", "Em", "Fm", "F#m", "Gm", "G#m"
    };
    return kKeys;
}

float measureTextWidth(const juce::Font& font, const juce::String& text) {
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

juce::Colour sectionBadgeColour(const std::string& headerText, ChordProBlockType blockType) {
    const std::string lower = ChordProParser::toLower(headerText);
    if (blockType == ChordProBlockType::Chorus || lower.find("chorus") != std::string::npos) {
        return AppTheme::tabLiveAccent; // Purple
    }
    if (blockType == ChordProBlockType::Bridge || lower.find("bridge") != std::string::npos) {
        return AppTheme::warningAmber; // Amber
    }
    if (blockType == ChordProBlockType::Verse || lower.find("verse") != std::string::npos) {
        return AppTheme::primaryBlue; // Blue
    }
    if (lower.find("intro") != std::string::npos || lower.find("outro") != std::string::npos ||
        lower.find("ending") != std::string::npos || lower.find("interlude") != std::string::npos ||
        lower.find("instrumental") != std::string::npos || lower.find("tag") != std::string::npos ||
        lower.find("turnaround") != std::string::npos) {
        return AppTheme::accentGreen; // Green
    }
    return juce::Colour(0xFF64748B); // Slate
}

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

std::vector<WrappedSubLine> layoutLyricLine(const ChordProLine& line,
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

} // namespace

// ============================================================================
// ChordSheetCanvas: Pre-laid-out, viewport-culled scrollable chart renderer
// ============================================================================
class ChordSheetViewerComponent::ChordSheetCanvas : public juce::Component {
public:
    ChordSheetCanvas() {
        setOpaque(true);
    }

    void configure(const ChordProDocument* doc,
                   int transposeSemitones,
                   bool preferFlats,
                   float fontSize,
                   bool twoColumns,
                   int viewportWidth,
                   int capoFret = 0,
                   bool capoPreferFlats = false) {
        doc_ = doc;
        transposeSemitones_ = transposeSemitones;
        preferFlats_ = preferFlats;
        fontSize_ = fontSize;
        twoColumns_ = twoColumns;
        capoFret_ = std::clamp(capoFret, 0, 11);
        capoPreferFlats_ = capoPreferFlats;

        const int contentW = std::max(280, viewportWidth);
        const int contentH = rebuildLayout(contentW);
        setSize(contentW, std::max(contentH, 200));
        repaint();
    }

    void paint(juce::Graphics& g) override {
        g.fillAll(juce::Colour(0xFF141720));

        if (cachedSections_.empty()) {
            g.setColour(AppTheme::textMuted);
            g.setFont(juce::FontOptions(14.5f));
            g.drawText("Type ChordPro chords and lyrics on the left to see your formatted chart here.",
                       getLocalBounds().reduced(24),
                       juce::Justification::centredTop);
            return;
        }

        if (hasDividerLine_) {
            g.setColour(AppTheme::borderCol.withAlpha(0.55f));
            g.drawLine(dividerX_, 20.0f, dividerX_, static_cast<float>(getHeight()) - 20.0f, 1.0f);
        }

        const auto clip = g.getClipBounds();
        const float clipTop = static_cast<float>(clip.getY()) - 32.0f;
        const float clipBottom = static_cast<float>(clip.getBottom()) + 32.0f;

        const float chordAscent = chordFont_.getAscent();
        const float lyricAscent = lyricFont_.getAscent();

        for (const auto& sec : cachedSections_) {
            if (sec.originY + sec.height < clipTop || sec.originY > clipBottom) {
                continue;
            }

            const float sx = sec.originX;
            const float sy = sec.originY;

            if (sec.hasAccentBar) {
                g.setColour(sec.accentBarColour);
                g.fillRoundedRectangle(sx + sec.accentBarRect.getX(),
                                       sy + sec.accentBarRect.getY(),
                                       sec.accentBarRect.getWidth(),
                                       sec.accentBarRect.getHeight(),
                                       2.0f);
            }

            for (const auto& item : sec.items) {
                const float itemTop = sy + item.relY;
                const float itemBot = itemTop + item.height;
                if (itemBot < clipTop || itemTop > clipBottom) {
                    continue;
                }

                switch (item.kind) {
                    case CachedItem::Kind::SectionHeader: {
                        juce::Rectangle<float> pill(sx, itemTop, item.width, item.height);
                        g.setColour(item.accent.withAlpha(0.18f));
                        g.fillRoundedRectangle(pill, 5.0f);
                        g.setColour(item.accent.withAlpha(0.65f));
                        g.drawRoundedRectangle(pill, 5.0f, 1.0f);
                        g.setColour(item.accent.brighter(0.55f));
                        g.setFont(headerFont_);
                        g.drawText(item.text, pill.toNearestInt(), juce::Justification::centred, true);
                        break;
                    }
                    case CachedItem::Kind::Comment: {
                        g.setColour(AppTheme::textMuted.brighter(0.15f));
                        g.setFont(commentFont_);
                        g.drawText(item.text,
                                   static_cast<int>(sx + item.relX), static_cast<int>(itemTop),
                                   static_cast<int>(item.width), static_cast<int>(item.height),
                                   juce::Justification::centredLeft, true);
                        break;
                    }
                    case CachedItem::Kind::TabLine: {
                        const float bx = sx + item.relX;
                        g.setColour(juce::Colour(0xFF0E1118));
                        g.fillRect(bx - 4.0f, itemTop, item.width + 8.0f, item.height);
                        g.setColour(juce::Colour(0xFF93C5FD));
                        g.setFont(tabFont_);
                        g.drawText(item.text,
                                   static_cast<int>(bx + 4.0f), static_cast<int>(itemTop),
                                   static_cast<int>(item.width - 8.0f), static_cast<int>(item.height),
                                   juce::Justification::centredLeft, false);
                        break;
                    }
                    case CachedItem::Kind::ChordGrid: {
                        const float bx = sx + item.relX;
                        ChordGridRenderer::drawChordGridRow(
                            g, item.gridRow, item.gridAlignedBars,
                            bx, itemTop, item.width, item.height - 4.0f,
                            chordFont_, transposeSemitones_, preferFlats_, 1.0f);
                        break;
                    }
                    case CachedItem::Kind::LyricSubLine: {
                        const float bx = sx + item.relX;
                        if (item.subLine.hasChord) {
                            const int baselineY = static_cast<int>(std::round(itemTop + chordAscent));
                            for (const auto& run : item.subLine.runs) {
                                if (run.chord.isNotEmpty()) {
                                    g.setColour(juce::Colour(0xFF60A5FA));
                                    g.setFont(chordFont_);
                                    g.drawSingleLineText(run.chord,
                                                         static_cast<int>(std::round(bx + run.x)),
                                                         baselineY);
                                    if (run.capoChord.isNotEmpty()) {
                                        g.setColour(AppTheme::warningAmber.brighter(0.25f));
                                        g.setFont(capoFont_);
                                        g.drawSingleLineText(run.capoChord,
                                                             static_cast<int>(std::round(bx + run.x + run.chordWidth)),
                                                             baselineY);
                                    }
                                }
                            }
                        }
                        if (item.subLine.hasLyric) {
                            g.setColour(AppTheme::textLight);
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

private:
    struct CachedItem {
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
        WrappedSubLine subLine;
        ChordProParser::ParsedGridRow gridRow;
        int gridAlignedBars = 4;
    };

    struct CachedSection {
        float originX = 0.0f;
        float originY = 0.0f;
        float height = 0.0f;
        bool hasAccentBar = false;
        juce::Rectangle<float> accentBarRect;
        juce::Colour accentBarColour;
        std::vector<CachedItem> items;
    };

    std::vector<SectionGroup> buildSectionGroups() const {
        std::vector<SectionGroup> groups;
        if (!doc_) return groups;

        SectionGroup current;
        for (const auto& line : doc_->lines) {
            if (line.kind == ChordProLineKind::SectionHeader && !current.lines.empty()) {
                while (!current.lines.empty() && current.lines.back()->kind == ChordProLineKind::Blank) {
                    current.lines.pop_back();
                }
                if (!current.lines.empty()) {
                    groups.push_back(std::move(current));
                }
                current = SectionGroup{};
            }
            if (current.lines.empty() && line.kind == ChordProLineKind::Blank) {
                continue;
            }
            current.lines.push_back(&line);
        }
        while (!current.lines.empty() && current.lines.back()->kind == ChordProLineKind::Blank) {
            current.lines.pop_back();
        }
        if (!current.lines.empty()) {
            groups.push_back(std::move(current));
        }
        return groups;
    }

    CachedSection layoutSectionRelative(const SectionGroup& group, float colWidth) {
        CachedSection sec;

        const float chordLineH = chordFont_.getHeight() + 2.0f;
        const float lyricLineH = lyricFont_.getHeight() + 3.0f;
        const float lineGap = std::max(5.0f, fontSize_ * 0.38f);
        const float sectionBottomGap = std::max(14.0f, fontSize_ * 1.0f);

        ChordProBlockType sectionBlock = ChordProBlockType::Normal;
        for (const auto* line : group.lines) {
            if (line->kind == ChordProLineKind::SectionHeader) {
                const std::string lower = ChordProParser::toLower(line->text);
                if (lower.find("chorus") != std::string::npos) {
                    sectionBlock = ChordProBlockType::Chorus;
                } else if (lower.find("bridge") != std::string::npos) {
                    sectionBlock = ChordProBlockType::Bridge;
                }
            }
            if (line->blockType == ChordProBlockType::Chorus ||
                line->blockType == ChordProBlockType::Bridge) {
                sectionBlock = line->blockType;
            }
        }

        const bool drawAccentIndent = (sectionBlock == ChordProBlockType::Chorus ||
                                       sectionBlock == ChordProBlockType::Bridge);
        const float indentX = drawAccentIndent ? 14.0f : 0.0f;
        const float bodyW = std::max(120.0f, colWidth - indentX);

        // Compute max bar count across ChordGrid lines in this section so consecutive rows align vertically
        int sectionMaxGridBars = 0;
        for (const auto* line : group.lines) {
            if (line->kind == ChordProLineKind::ChordGrid) {
                const auto parsedGrid = ChordProParser::groupGridTokensIntoMeasures(line->gridTokens);
                sectionMaxGridBars = std::max(sectionMaxGridBars, static_cast<int>(parsedGrid.bars.size()));
            }
        }
        if (sectionMaxGridBars <= 0) sectionMaxGridBars = 4;

        float y = 0.0f;
        float accentStartY = -1.0f;
        float accentEndY = 0.0f;

        for (const auto* line : group.lines) {
            switch (line->kind) {
                case ChordProLineKind::Blank: {
                    y += lyricLineH * 0.45f;
                    break;
                }
                case ChordProLineKind::SectionHeader: {
                    const juce::String badgeText = juce::String::fromUTF8(line->text.c_str()).toUpperCase();
                    const float textW = widthCache_.getHeaderWidth(headerFont_, badgeText.toStdString());
                    const float pillW = std::min(colWidth, textW + 20.0f);
                    const float pillH = headerFont_.getHeight() + 8.0f;

                    CachedItem item;
                    item.kind = CachedItem::Kind::SectionHeader;
                    item.relX = 0.0f;
                    item.relY = y;
                    item.width = pillW;
                    item.height = pillH;
                    item.text = badgeText;
                    item.accent = sectionBadgeColour(line->text, line->blockType);
                    sec.items.push_back(std::move(item));

                    y += pillH + 8.0f;
                    if (drawAccentIndent && accentStartY < 0.0f) {
                        accentStartY = y - 2.0f;
                    }
                    break;
                }
                case ChordProLineKind::Comment: {
                    if (drawAccentIndent && accentStartY < 0.0f) accentStartY = y;
                    const float h = commentFont_.getHeight() + 4.0f;
                    CachedItem item;
                    item.kind = CachedItem::Kind::Comment;
                    item.relX = indentX;
                    item.relY = y;
                    item.width = bodyW;
                    item.height = h;
                    item.text = juce::String::fromUTF8(line->text.c_str());
                    sec.items.push_back(std::move(item));

                    y += h + 4.0f;
                    accentEndY = y;
                    break;
                }
                case ChordProLineKind::TabLine: {
                    const float h = tabFont_.getHeight() + 4.0f;
                    CachedItem item;
                    item.kind = CachedItem::Kind::TabLine;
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
                    if (drawAccentIndent && accentStartY < 0.0f) accentStartY = y;
                    auto parsedGrid = ChordProParser::groupGridTokensIntoMeasures(line->gridTokens);
                    if (!parsedGrid.bars.empty()) {
                        const float rowH = std::max(30.0f, chordFont_.getHeight() + 16.0f);
                        CachedItem item;
                        item.kind = CachedItem::Kind::ChordGrid;
                        item.relX = indentX;
                        item.relY = y;
                        item.width = bodyW;
                        item.height = rowH;
                        item.gridRow = std::move(parsedGrid);
                        item.gridAlignedBars = sectionMaxGridBars;
                        sec.items.push_back(std::move(item));

                        y += rowH;
                        accentEndY = y - 2.0f;
                    }
                    break;
                }
                case ChordProLineKind::LyricWithChords: {
                    if (drawAccentIndent && accentStartY < 0.0f) accentStartY = y;
                    auto subLines = layoutLyricLine(*line, transposeSemitones_, preferFlats_,
                                                    chordFont_, lyricFont_, bodyW, widthCache_,
                                                    capoFret_, capoPreferFlats_, &capoFont_);
                    for (auto& sub : subLines) {
                        float stepH = 0.0f;
                        if (sub.hasChord && sub.hasLyric) {
                            stepH = chordLineH + lyricLineH + lineGap;
                        } else if (sub.hasChord) {
                            stepH = chordLineH + lineGap * 1.15f;
                        } else {
                            stepH = lyricLineH + lineGap * 0.85f;
                        }

                        CachedItem item;
                        item.kind = CachedItem::Kind::LyricSubLine;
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

        if (drawAccentIndent && accentStartY >= 0.0f && accentEndY > accentStartY + 4.0f) {
            const juce::Colour barCol = (sectionBlock == ChordProBlockType::Chorus)
                ? AppTheme::tabLiveAccent
                : AppTheme::warningAmber;
            sec.hasAccentBar = true;
            sec.accentBarRect = juce::Rectangle<float>(2.0f, accentStartY, 3.5f, accentEndY - accentStartY);
            sec.accentBarColour = barCol.withAlpha(0.75f);
        }

        sec.height = y + sectionBottomGap;
        return sec;
    }

    int rebuildLayout(int totalWidth) {
        cachedSections_.clear();
        hasDividerLine_ = false;
        if (!doc_ || doc_->lines.empty()) return 200;

        lyricFont_ = juce::Font { juce::FontOptions(fontSize_) };
        chordFont_ = juce::Font { juce::FontOptions(fontSize_ * 0.94f, juce::Font::bold) };
        capoFont_ = juce::Font { juce::FontOptions(std::max(10.0f, fontSize_ * 0.84f), juce::Font::plain) };
        headerFont_ = juce::Font { juce::FontOptions(std::max(11.0f, fontSize_ * 0.80f), juce::Font::bold) };
        commentFont_ = juce::Font { juce::FontOptions(fontSize_ * 0.88f, juce::Font::italic) };
        tabFont_ = juce::Font { juce::FontOptions(juce::Font::getDefaultMonospacedFontName(),
                                                  fontSize_ * 0.84f, juce::Font::plain) };
        widthCache_.prepare(fontSize_, lyricFont_);

        const bool useTwoCols = twoColumns_ && totalWidth >= 420;
        const float padX = (useTwoCols && totalWidth < 680) ? 14.0f : 24.0f;
        const float padY = 20.0f;
        const float colGap = (useTwoCols && totalWidth < 680) ? 20.0f : 32.0f;

        const auto groups = buildSectionGroups();
        const float colWidth = useTwoCols
            ? (static_cast<float>(totalWidth) - 2.0f * padX - colGap) * 0.5f
            : (static_cast<float>(totalWidth) - 2.0f * padX);

        cachedSections_.reserve(groups.size());
        float totalH = 0.0f;
        for (const auto& g : groups) {
            auto sec = layoutSectionRelative(g, colWidth);
            totalH += sec.height;
            cachedSections_.push_back(std::move(sec));
        }

        if (!useTwoCols) {
            float y = padY;
            for (auto& sec : cachedSections_) {
                sec.originX = padX;
                sec.originY = y;
                y += sec.height;
            }
            return static_cast<int>(std::ceil(y + padY));
        }

        size_t splitIdx = cachedSections_.size();
        float bestDiff = totalH;
        float running = 0.0f;
        for (size_t i = 0; i < cachedSections_.size(); ++i) {
            running += cachedSections_[i].height;
            const float diff = std::abs(running - (totalH - running));
            if (diff <= bestDiff) {
                bestDiff = diff;
                splitIdx = i + 1;
            }
        }

        hasDividerLine_ = true;
        dividerX_ = padX + colWidth + colGap * 0.5f;

        float yLeft = padY;
        for (size_t i = 0; i < splitIdx && i < cachedSections_.size(); ++i) {
            cachedSections_[i].originX = padX;
            cachedSections_[i].originY = yLeft;
            yLeft += cachedSections_[i].height;
        }

        float yRight = padY;
        const float rightX = padX + colWidth + colGap;
        for (size_t i = splitIdx; i < cachedSections_.size(); ++i) {
            cachedSections_[i].originX = rightX;
            cachedSections_[i].originY = yRight;
            yRight += cachedSections_[i].height;
        }

        return static_cast<int>(std::ceil(std::max(yLeft, yRight) + padY));
    }

    const ChordProDocument* doc_ = nullptr;
    int transposeSemitones_ = 0;
    bool preferFlats_ = false;
    float fontSize_ = 15.0f;
    bool twoColumns_ = false;
    int capoFret_ = 0;
    bool capoPreferFlats_ = false;

    juce::Font lyricFont_ { juce::FontOptions(15.0f) };
    juce::Font chordFont_ { juce::FontOptions(14.0f, juce::Font::bold) };
    juce::Font capoFont_ { juce::FontOptions(12.5f, juce::Font::plain) };
    juce::Font headerFont_ { juce::FontOptions(12.0f, juce::Font::bold) };
    juce::Font commentFont_ { juce::FontOptions(13.0f, juce::Font::italic) };
    juce::Font tabFont_ { juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), 12.5f, juce::Font::plain) };
    FontWidthCache widthCache_;
    std::vector<CachedSection> cachedSections_;
    bool hasDividerLine_ = false;
    float dividerX_ = 0.0f;
};

// ============================================================================
// PrintableSheetCanvas: Native A4 Portrait (210mm x 297mm) Sheet Renderer
// ============================================================================
class ChordSheetViewerComponent::PrintableSheetCanvas : public juce::Component {
public:
    static constexpr float kA4W = PrintableA4SheetEngine::kA4W;
    static constexpr float kA4H = PrintableA4SheetEngine::kA4H;

    PrintableSheetCanvas() {
        setOpaque(true);
    }

    struct Config : public PrintableA4SheetEngine::Config {
        int viewportWidth = 760;
    };

    void configure(const Config& cfg) {
        engine_.build(cfg);
        updateComponentSize(std::max(360, cfg.viewportWidth));
        repaint();
    }

    int countPagesForLayout(const Config& cfg, bool testTwoColumns) {
        return engine_.countPagesForLayout(cfg, testTwoColumns);
    }

    int getPageCount() const {
        return engine_.getPageCount();
    }

    juce::Image renderPageToImage(int pageIndex, int widthPx = 1654, int heightPx = 2339) const {
        return engine_.renderPageToImage(pageIndex, widthPx, heightPx);
    }

    void paint(juce::Graphics& g) override {
        g.fillAll(juce::Colour(0xFF1A1E29));

        const int numPages = engine_.getPageCount();
        const float scaledW = kA4W * displayScale_;
        const float scaledH = kA4H * displayScale_;
        const float sheetX = std::max(16.0f, (static_cast<float>(getWidth()) - scaledW) * 0.5f);
        const float topPad = 20.0f;
        const float pageGap = 22.0f;

        const auto clip = g.getClipBounds().toFloat();

        for (int p = 0; p < numPages; ++p) {
            const float sheetY = topPad + static_cast<float>(p) * (scaledH + pageGap);
            juce::Rectangle<float> paperRect(sheetX, sheetY, scaledW, scaledH);
            if (paperRect.getBottom() < clip.getY() - 20.0f || paperRect.getY() > clip.getBottom() + 20.0f) {
                continue;
            }

            g.setColour(juce::Colours::black.withAlpha(0.32f));
            g.fillRoundedRectangle(paperRect.translated(0.0f, 5.0f).expanded(2.0f), 3.0f);
            g.setColour(juce::Colours::black.withAlpha(0.18f));
            g.fillRoundedRectangle(paperRect.translated(0.0f, 10.0f).expanded(5.0f), 5.0f);

            g.setColour(juce::Colours::white);
            g.fillRect(paperRect);

            {
                juce::Graphics::ScopedSaveState s(g);
                g.reduceClipRegion(paperRect.toNearestInt());
                g.addTransform(juce::AffineTransform::scale(displayScale_).translated(sheetX, sheetY));
                engine_.drawPageInA4Points(g, p);
            }

            g.setColour(juce::Colour(0xFF334155).withAlpha(0.45f));
            g.drawRect(paperRect, 1.0f);
        }
    }

private:
    void updateComponentSize(int viewportWidth) {
        const float availW = static_cast<float>(std::max(340, viewportWidth - 40));
        displayScale_ = std::clamp(availW / kA4W, 0.58f, 1.32f);
        const int numPages = engine_.getPageCount();
        const float scaledH = kA4H * displayScale_;
        const int totalH = static_cast<int>(std::ceil(40.0f + numPages * scaledH + std::max(0, numPages - 1) * 22.0f));
        setSize(std::max(viewportWidth, static_cast<int>(std::ceil(kA4W * displayScale_)) + 32), totalH);
    }

    PrintableA4SheetEngine engine_;
    float displayScale_ = 1.0f;
};

// ============================================================================
// ChordSheetViewerComponent
// ============================================================================
ChordSheetViewerComponent::ChordSheetViewerComponent(const std::string& rawChordProText,
                                                     const std::string& fallbackTitle,
                                                     const std::string& fallbackArtist,
                                                     const std::string& initialKey,
                                                     const std::string& fallbackTempo,
                                                     const std::string& fallbackTimeSig,
                                                     bool startInEditMode,
                                                     bool isNewChart)
    : isNewChart_(isNewChart) {
    setOpaque(true);
    setWantsKeyboardFocus(true);

    canvas_ = std::make_unique<ChordSheetCanvas>();
    printableCanvas_ = std::make_unique<PrintableSheetCanvas>();
    viewport_.setViewedComponent(canvas_.get(), false);
    viewport_.setScrollBarsShown(true, false);
    addAndMakeVisible(viewport_);

    // Header editable Chart Title & Version boxes (rendered in place of the static title)
    chartTitleEditor_.setFont(juce::Font(juce::FontOptions(18.5f, juce::Font::bold)));
    chartTitleEditor_.setColour(juce::TextEditor::backgroundColourId, AppTheme::bgDark.brighter(0.06f));
    chartTitleEditor_.setColour(juce::TextEditor::textColourId, AppTheme::textLight);
    chartTitleEditor_.setColour(juce::TextEditor::outlineColourId, AppTheme::borderCol.withAlpha(0.65f));
    chartTitleEditor_.setColour(juce::TextEditor::focusedOutlineColourId, AppTheme::primaryBlue);
    chartTitleEditor_.setTextToShowWhenEmpty("Chart title", AppTheme::textMuted.withAlpha(0.55f));
    chartTitleEditor_.setTooltip("Edit chord sheet title (displayed as Title - Version)");
    chartTitleEditor_.setJustification(juce::Justification::centredLeft);
    chartTitleEditor_.setIndents(7, 3);
    chartTitleEditor_.onTextChange = [this]() {
        if (!updatingControls_) handleHeaderMetadataEdited();
    };
    chartTitleEditor_.onReturnKey = [this]() {
        handleHeaderMetadataEdited();
        chartTitleEditor_.giveAwayKeyboardFocus();
    };
    addChildComponent(chartTitleEditor_);

    chartVersionEditor_.setFont(juce::Font(juce::FontOptions(14.5f, juce::Font::bold)));
    chartVersionEditor_.setColour(juce::TextEditor::backgroundColourId, AppTheme::primaryBlue.withAlpha(0.14f));
    chartVersionEditor_.setColour(juce::TextEditor::textColourId, AppTheme::primaryBlue.brighter(0.55f));
    chartVersionEditor_.setColour(juce::TextEditor::outlineColourId, AppTheme::primaryBlue.withAlpha(0.45f));
    chartVersionEditor_.setColour(juce::TextEditor::focusedOutlineColourId, AppTheme::primaryBlue.brighter(0.25f));
    chartVersionEditor_.setTextToShowWhenEmpty("v1", AppTheme::textMuted.withAlpha(0.55f));
    chartVersionEditor_.setTooltip("Edit chord sheet version (e.g. v1, v2, Acoustic)");
    chartVersionEditor_.setJustification(juce::Justification::centred);
    chartVersionEditor_.setIndents(6, 4);
    chartVersionEditor_.onTextChange = [this]() {
        if (!updatingControls_) handleHeaderMetadataEdited();
    };
    chartVersionEditor_.onReturnKey = [this]() {
        handleHeaderMetadataEdited();
        chartVersionEditor_.giveAwayKeyboardFocus();
    };
    chartVersionEditor_.onFocusLost = [this]() {
        if (!isNewChart_ && !versionErrorMsg_.empty()) {
            updatingControls_ = true;
            chartVersion_ = lastValidChartVersion_;
            chartVersionEditor_.setText(juce::String::fromUTF8(lastValidChartVersion_.c_str()), false);
            updatingControls_ = false;
            versionErrorMsg_.clear();
            chartVersionEditor_.setColour(juce::TextEditor::outlineColourId, AppTheme::primaryBlue.withAlpha(0.45f));
            chartVersionEditor_.setColour(juce::TextEditor::focusedOutlineColourId, AppTheme::primaryBlue.brighter(0.25f));
            layoutHeaderMetadataEditors();
            repaint();
        }
    };
    addChildComponent(chartVersionEditor_);

    // View-mode toolbar controls
    keyLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
    keyLabel_.setFont(juce::FontOptions(12.5f, juce::Font::bold));
    keyLabel_.setJustificationType(juce::Justification::centredRight);
    addAndMakeVisible(keyLabel_);

    for (int semi = -5; semi <= 6; ++semi) {
        juce::String label = (semi > 0) ? ("+" + juce::String(semi)) : juce::String(semi);
        keyCombo_.addItem(label, semi + 6); // IDs 1..12 map to -5..+6
    }
    keyCombo_.setTooltip("Transpose chords by semitones (-5 to +6)");
    keyCombo_.onChange = [this]() {
        if (updatingControls_) return;
        const int id = keyCombo_.getSelectedId();
        if (id >= 1 && id <= 12) {
            setTransposeSemitones(id - 6);
        }
    };
    addAndMakeVisible(keyCombo_);

    transposeDownBtn_.setTooltip("Transpose down 1 semitone");
    transposeDownBtn_.onClick = [this]() { setTransposeSemitones(transposeSemitones_ - 1); };
    addAndMakeVisible(transposeDownBtn_);

    transposeUpBtn_.setTooltip("Transpose up 1 semitone");
    transposeUpBtn_.onClick = [this]() { setTransposeSemitones(transposeSemitones_ + 1); };
    addAndMakeVisible(transposeUpBtn_);

    resetKeyBtn_.setTooltip("Reset transpose to 0 (song's key)");
    resetKeyBtn_.onClick = [this]() { setTransposeSemitones(0); };
    addAndMakeVisible(resetKeyBtn_);

    textSizeLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
    textSizeLabel_.setFont(juce::FontOptions(12.5f, juce::Font::bold));
    textSizeLabel_.setJustificationType(juce::Justification::centredRight);
    addAndMakeVisible(textSizeLabel_);

    fontDownBtn_.setTooltip("Decrease chart text size");
    fontDownBtn_.onClick = [this]() {
        if (printableMode_) {
            setPrintableFontSizePt(printFontSizePt_ - 0.6f);
        } else {
            setFontSize(fontSize_ - 1.5f);
        }
    };
    addAndMakeVisible(fontDownBtn_);

    fontUpBtn_.setTooltip("Increase chart text size");
    fontUpBtn_.onClick = [this]() {
        if (printableMode_) {
            setPrintableFontSizePt(printFontSizePt_ + 0.6f);
        } else {
            setFontSize(fontSize_ + 1.5f);
        }
    };
    addAndMakeVisible(fontUpBtn_);

    twoColToggle_.setTooltip("Toggle side-by-side 2-column chart layout");
    twoColToggle_.onClick = [this]() {
        setTwoColumnLayout(twoColToggle_.getToggleState(), true);
    };
    addAndMakeVisible(twoColToggle_);

    capoLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
    capoLabel_.setFont(juce::FontOptions(12.5f, juce::Font::bold));
    capoLabel_.setJustificationType(juce::Justification::centredRight);
    addAndMakeVisible(capoLabel_);

    capoCombo_.setTooltip("Capo fret (0-11) - shows capo'd chord shapes in brackets after each chord");
    capoCombo_.onChange = [this]() {
        if (updatingControls_) return;
        const int id = capoCombo_.getSelectedId();
        setPrintableCapoFret(id > 1 ? (id - 1) : 0);
    };
    addAndMakeVisible(capoCombo_);

    useArrangementFlowToggle_.setWantsKeyboardFocus(false);
    useArrangementFlowToggle_.setTooltip("When ticked, displays sections in the selected arrangement's order; when unticked, uses the source file order");
    useArrangementFlowToggle_.onClick = [this]() {
        if (updatingControls_) return;
        setUseArrangementFlow(useArrangementFlowToggle_.getToggleState());
    };
    addAndMakeVisible(useArrangementFlowToggle_);

    printableBtn_.setWantsKeyboardFocus(false);
    printableBtn_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel.brighter(0.12f));
    printableBtn_.setTooltip("Switch between dark Visual view and A4 Printable layout");
    printableBtn_.onClick = [this]() { setPrintableMode(!printableMode_); };
    addAndMakeVisible(printableBtn_);

    fitOnePageBtn_.setWantsKeyboardFocus(false);
    fitOnePageBtn_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel.brighter(0.10f));
    fitOnePageBtn_.setTooltip("Scale print text size down slightly so the chart fits on a single A4 portrait sheet");
    fitOnePageBtn_.onClick = [this]() { fitPrintableToOnePage(); };
    addChildComponent(fitOnePageBtn_);

    printPageBadgeLabel_.setFont(juce::FontOptions(11.5f, juce::Font::bold));
    printPageBadgeLabel_.setJustificationType(juce::Justification::centred);
    addChildComponent(printPageBadgeLabel_);

    printPdfBtn_.setWantsKeyboardFocus(false);
    printPdfBtn_.setColour(juce::TextButton::buttonColourId, AppTheme::accentGreen.darker(0.18f));
    printPdfBtn_.setTooltip("Print or Save as PDF using the native macOS A4 print dialog");
    printPdfBtn_.onClick = [this]() { printCurrentPrintablePages(); };
    addChildComponent(printPdfBtn_);

    exitPrintableBtn_.setWantsKeyboardFocus(false);
    exitPrintableBtn_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel.brighter(0.12f));
    exitPrintableBtn_.setTooltip("Return to dark Chord Sheet view (Esc)");
    exitPrintableBtn_.onClick = [this]() { setPrintableMode(false); };
    addChildComponent(exitPrintableBtn_);

    editBtn_.setTooltip("Edit this ChordPro chart with live preview");
    editBtn_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel.brighter(0.12f));
    editBtn_.onClick = [this]() {
        if (onEditRequested) {
            onEditRequested();
        } else {
            setEditMode(true);
        }
    };
    addAndMakeVisible(editBtn_);

    replaceBtn_.setTooltip("Import a different ChordPro file for this song");
    replaceBtn_.onClick = [this]() {
        if (onReplaceClicked) onReplaceClicked();
    };
    addAndMakeVisible(replaceBtn_);

    closeBtn_.setColour(juce::TextButton::buttonColourId, AppTheme::primaryBlue);
    closeBtn_.onClick = [this]() {
        if (onCloseClicked) onCloseClicked();
    };
    addAndMakeVisible(closeBtn_);

    // Edit-mode Visual / Source mode toggle + Visual toolbar controls
    visualModeBtn_.setWantsKeyboardFocus(false);
    visualModeBtn_.setTooltip("Visual chords-over-lyrics editor with drag-and-drop chords");
    visualModeBtn_.onClick = [this]() { setVisualEditMode(true); };
    addChildComponent(visualModeBtn_);

    sourceModeBtn_.setWantsKeyboardFocus(false);
    sourceModeBtn_.setTooltip("Raw ChordPro text editor with live formatted preview");
    sourceModeBtn_.onClick = [this]() { setVisualEditMode(false); };
    addChildComponent(sourceModeBtn_);

    addSectionBtn_.setWantsKeyboardFocus(false);
    addSectionBtn_.setTooltip("Insert a new section header or note line");
    addSectionBtn_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel.brighter(0.10f));
    addSectionBtn_.onClick = [this]() { showAddSectionMenu(); };
    addChildComponent(addSectionBtn_);

    undoBtn_.setWantsKeyboardFocus(false);
    undoBtn_.setTooltip("Undo (Cmd+Z)");
    undoBtn_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel.brighter(0.08f));
    undoBtn_.onClick = [this]() {
        if (visualEditor_) visualEditor_->undo();
    };
    undoBtn_.setEnabled(false);
    addChildComponent(undoBtn_);

    redoBtn_.setWantsKeyboardFocus(false);
    redoBtn_.setTooltip("Redo (Cmd+Shift+Z)");
    redoBtn_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel.brighter(0.08f));
    redoBtn_.onClick = [this]() {
        if (visualEditor_) visualEditor_->redo();
    };
    redoBtn_.setEnabled(false);
    addChildComponent(redoBtn_);

    reconvertBtn_.setWantsKeyboardFocus(false);
    reconvertBtn_.setTooltip("Scan and convert any plain chords-over-lyrics lines (including run-together chords like Dsus4D) into ChordPro");
    reconvertBtn_.onClick = [this]() { reconvertChordLines(); };
    addChildComponent(reconvertBtn_);

    // Edit-mode snippet toolbar & save/cancel controls
    auto setupSnippetBtn = [this](juce::TextButton& btn, const juce::String& tip,
                                  const juce::String& snippet, int offsetFromEnd = 0) {
        btn.setWantsKeyboardFocus(false);
        btn.setTooltip(tip);
        btn.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel.brighter(0.08f));
        btn.onClick = [this, snippet, offsetFromEnd]() { insertSnippet(snippet, offsetFromEnd); };
        addChildComponent(btn);
    };

    setupSnippetBtn(insertVerseBtn_, "Insert Verse section header", "\n{comment: Verse}\n");
    setupSnippetBtn(insertChorusBtn_, "Insert Chorus block", "\n{soc: Chorus}\n\n{eoc}\n", 7);
    setupSnippetBtn(insertBridgeBtn_, "Insert Bridge block", "\n{sob: Bridge}\n\n{eob}\n", 7);
    setupSnippetBtn(insertPreChorusBtn_, "Insert Pre-Chorus section header", "\n{comment: Pre-Chorus}\n");
    setupSnippetBtn(insertIntroBtn_, "Insert Intro section header", "\n{comment: Intro}\n");
    setupSnippetBtn(insertOutroBtn_, "Insert Outro section header", "\n{comment: Outro}\n");
    setupSnippetBtn(insertGridBtn_, "Insert a bar-line Chord Grid block", "\n{sog}\n| G . D . | Em7 . C2 . |\n{eog}\n", 7);
    setupSnippetBtn(insertChordBtn_, "Insert chord brackets [ ] at cursor", "[]", 1);

    saveBtn_.setColour(juce::TextButton::buttonColourId, AppTheme::accentGreen.darker(0.15f));
    saveBtn_.setTooltip("Save chord sheet to app storage (Cmd+S)");
    saveBtn_.onClick = [this]() { saveEdits(); };
    addChildComponent(saveBtn_);

    cancelEditBtn_.setTooltip("Discard unsaved edits");
    cancelEditBtn_.onClick = [this]() { handleCancelEdit(); };
    addChildComponent(cancelEditBtn_);

    // Edit-mode split panes
    sourcePaneLabel_.setFont(juce::FontOptions(11.0f, juce::Font::bold));
    sourcePaneLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
    addChildComponent(sourcePaneLabel_);

    previewPaneLabel_.setFont(juce::FontOptions(11.0f, juce::Font::bold));
    previewPaneLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
    addChildComponent(previewPaneLabel_);

    editStatusLabel_.setFont(juce::FontOptions(11.5f, juce::Font::bold));
    editStatusLabel_.setColour(juce::Label::textColourId, AppTheme::warningAmber);
    editStatusLabel_.setJustificationType(juce::Justification::centredRight);
    addChildComponent(editStatusLabel_);

    codeEditor_.setOpaque(true);
    codeEditor_.setMultiLine(true, true);
    codeEditor_.setReturnKeyStartsNewLine(true);
    codeEditor_.setTabKeyUsedAsCharacter(true);
    codeEditor_.setScrollbarsShown(true);
    codeEditor_.setFont(juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), 13.5f, juce::Font::plain));
    codeEditor_.setColour(juce::TextEditor::backgroundColourId, juce::Colour(0xFF0E1118));
    codeEditor_.setColour(juce::TextEditor::textColourId, AppTheme::textLight);
    codeEditor_.setColour(juce::TextEditor::outlineColourId, AppTheme::borderCol);
    codeEditor_.setColour(juce::TextEditor::focusedOutlineColourId, AppTheme::primaryBlue);
    codeEditor_.onTextChange = [this]() {
        if (updatingControls_ || !editMode_) return;
        if (editStatusLabel_.getText().isNotEmpty()) {
            editStatusLabel_.setText("", juce::dontSendNotification);
        }
        // Debounce live preview re-parsing & layout so rapid typing has zero main-thread lag
        previewDirty_ = true;
        startTimer(120);
    };
    addChildComponent(codeEditor_);

    visualEditor_ = std::make_unique<VisualChordEditorComponent>();
    visualEditor_->onRawTextChanged = [this](const std::string& raw) {
        if (updatingControls_ || !editMode_) return;
        if (editStatusLabel_.getText().isNotEmpty()) {
            editStatusLabel_.setText("", juce::dontSendNotification);
        }
        updatingControls_ = true;
        codeEditor_.setText(juce::String::fromUTF8(raw.c_str()), false);
        updatingControls_ = false;

        const std::string prevTitle = document_.title;
        const std::string prevArtist = document_.artist;
        const std::string prevKey = document_.key;
        const std::string prevTempo = document_.tempo;
        const std::string prevTime = document_.timeSignature;
        const std::string prevCapo = document_.capo;

        document_ = ChordProParser::parse(raw);
        if (!document_.key.empty()) {
            baseKey_ = document_.key;
            preferFlats_ = ChordProParser::keyPrefersFlats(baseKey_);
        }
        if (document_.title != prevTitle || document_.artist != prevArtist ||
            document_.key != prevKey || document_.tempo != prevTempo ||
            document_.timeSignature != prevTime || document_.capo != prevCapo) {
            repaint(0, 0, getWidth(), 66);
        }
        updateReconvertButtonStyle();
    };
    visualEditor_->onUndoStateChanged = [this]() {
        if (!visualEditor_) return;
        undoBtn_.setEnabled(visualEditor_->canUndo());
        redoBtn_.setEnabled(visualEditor_->canRedo());
    };
    addChildComponent(*visualEditor_);

    updateEditModeToggleStyles();
    setChordProText(rawChordProText, fallbackTitle, fallbackArtist, initialKey, fallbackTempo, fallbackTimeSig);
    if (startInEditMode) {
        setEditMode(true);
    }
}

ChordSheetViewerComponent::~ChordSheetViewerComponent() {
    stopTimer();
}

void ChordSheetViewerComponent::timerCallback() {
    flushLivePreview();
}

void ChordSheetViewerComponent::flushLivePreview() {
    stopTimer();
    if (!previewDirty_ || !editMode_) return;
    previewDirty_ = false;

    const std::string prevTitle = document_.title;
    const std::string prevArtist = document_.artist;
    const std::string prevKey = document_.key;
    const std::string prevTempo = document_.tempo;
    const std::string prevTime = document_.timeSignature;
    const std::string prevCapo = document_.capo;

    const std::string liveText = codeEditor_.getText().toStdString();
    document_ = ChordProParser::parse(liveText);
    if (!document_.key.empty()) {
        baseKey_ = document_.key;
        preferFlats_ = ChordProParser::keyPrefersFlats(baseKey_);
    }

    refreshCanvas();
    updateReconvertButtonStyle();

    if (document_.title != prevTitle || document_.artist != prevArtist ||
        document_.key != prevKey || document_.tempo != prevTempo ||
        document_.timeSignature != prevTime || document_.capo != prevCapo) {
        repaint(0, 0, getWidth(), 66);
    }
}

void ChordSheetViewerComponent::setChordProText(const std::string& rawChordProText,
                                                const std::string& fallbackTitle,
                                                const std::string& fallbackArtist,
                                                const std::string& initialKey,
                                                const std::string& fallbackTempo,
                                                const std::string& fallbackTimeSig) {
    stopTimer();
    previewDirty_ = false;
    savedRawText_ = rawChordProText;
    document_ = ChordProParser::parse(rawChordProText);
    fallbackTitle_ = fallbackTitle;
    fallbackArtist_ = fallbackArtist;
    fallbackTempo_ = fallbackTempo;
    fallbackTimeSig_ = fallbackTimeSig;
    initialTargetKey_ = initialKey;
    userExplicitColumnChoice_ = false;
    printableCapoFret_ = 0;
    savedPrintSettings_ = SongPrintSettings{};

    baseKey_ = !document_.key.empty() ? document_.key : initialKey;
    if (baseKey_.empty()) baseKey_ = "C";

    chartKeyOffset_ = (!initialKey.empty() && !document_.key.empty())
        ? ChordProParser::semitonesBetweenKeys(document_.key, initialKey)
        : 0;
    transposeSemitones_ = 0; // Transpose 0 always represents the key the song is in
    preferFlats_ = ChordProParser::keyPrefersFlats(getSongReferenceKey());

    if (editMode_) {
        ensureEditControlsSynced();
    } else {
        editControlsSynced_ = false;
    }

    rebuildHeaderAndControls();
    refreshCanvas();
    repaint();
}

void ChordSheetViewerComponent::ensureEditControlsSynced() {
    if (editControlsSynced_) return;
    updatingControls_ = true;
    codeEditor_.setText(juce::String::fromUTF8(savedRawText_.c_str()), false);
    if (visualEditor_) {
        visualEditor_->setFontSize(fontSize_);
        visualEditor_->setRawChordProText(savedRawText_, baseKey_);
        undoBtn_.setEnabled(visualEditor_->canUndo());
        redoBtn_.setEnabled(visualEditor_->canRedo());
    }
    updatingControls_ = false;
    editControlsSynced_ = true;
}

VisualChordEditorComponent* ChordSheetViewerComponent::getVisualEditor() {
    ensureEditControlsSynced();
    return visualEditor_.get();
}

void ChordSheetViewerComponent::setEditMode(bool editing) {
    if (editMode_ == editing) return;
    if (editing && printableMode_) {
        setPrintableMode(false);
    }
    stopTimer();
    previewDirty_ = false;
    if (editMode_ && visualEditor_) {
        visualEditor_->flushInlineEdits();
    }
    editMode_ = editing;
    editStatusLabel_.setText("", juce::dontSendNotification);

    if (editMode_) {
        savedTransposeSemitones_ = transposeSemitones_;
        transposeSemitones_ = 0; // Show raw chords matching source while editing
        preferFlats_ = ChordProParser::keyPrefersFlats(baseKey_);

        editControlsSynced_ = false;
        ensureEditControlsSynced();

        document_ = ChordProParser::parse(savedRawText_);
    } else {
        transposeSemitones_ = savedTransposeSemitones_;
        preferFlats_ = ChordProParser::keyPrefersFlats(getDisplayedKey());
        updateKeyComboSelection();
    }

    updateEditModeToggleStyles();
    updateToolbarVisibility();
    resized();
    repaint();

    if (editMode_) {
        if (visualEditMode_ && visualEditor_) {
            visualEditor_->grabKeyboardFocus();
        } else {
            codeEditor_.grabKeyboardFocus();
        }
    }
}

void ChordSheetViewerComponent::setVisualEditMode(bool visual) {
    if (visualEditMode_ == visual) return;
    stopTimer();
    previewDirty_ = false;

    if (editMode_) {
        if (visualEditMode_ && !visual) {
            // Switching Visual -> Source: commit any open inline editor and sync raw text
            if (visualEditor_) {
                visualEditor_->flushInlineEdits();
                const std::string raw = visualEditor_->getRawChordProText();
                updatingControls_ = true;
                codeEditor_.setText(juce::String::fromUTF8(raw.c_str()), false);
                updatingControls_ = false;
                document_ = ChordProParser::parse(raw);
                if (!document_.key.empty()) {
                    baseKey_ = document_.key;
                    preferFlats_ = ChordProParser::keyPrefersFlats(baseKey_);
                }
            }
        } else if (!visualEditMode_ && visual) {
            // Switching Source -> Visual: sync from raw text editor
            const std::string raw = codeEditor_.getText().toStdString();
            document_ = ChordProParser::parse(raw);
            if (!document_.key.empty()) {
                baseKey_ = document_.key;
                preferFlats_ = ChordProParser::keyPrefersFlats(baseKey_);
            }
            if (visualEditor_) {
                updatingControls_ = true;
                visualEditor_->setFontSize(fontSize_);
                visualEditor_->setRawChordProText(raw, baseKey_);
                undoBtn_.setEnabled(visualEditor_->canUndo());
                redoBtn_.setEnabled(visualEditor_->canRedo());
                updatingControls_ = false;
            }
        }
    }

    visualEditMode_ = visual;
    updateEditModeToggleStyles();
    updateToolbarVisibility();
    resized();
    repaint();

    if (editMode_) {
        if (visualEditMode_ && visualEditor_) {
            visualEditor_->grabKeyboardFocus();
        } else {
            codeEditor_.grabKeyboardFocus();
        }
    }
}

void ChordSheetViewerComponent::updateEditModeToggleStyles() {
    const juce::Colour activeCol = AppTheme::primaryBlue;
    const juce::Colour inactiveCol = AppTheme::bgPanel.brighter(0.08f);
    visualModeBtn_.setColour(juce::TextButton::buttonColourId, visualEditMode_ ? activeCol : inactiveCol);
    sourceModeBtn_.setColour(juce::TextButton::buttonColourId, visualEditMode_ ? inactiveCol : activeCol);
}

void ChordSheetViewerComponent::updateReconvertButtonStyle() {
    const std::string text = getCurrentRawText();
    const int pendingLines = ChordProParser::countUnconvertedChordLines(text);
    if (pendingLines > 0) {
        reconvertBtn_.setColour(juce::TextButton::buttonColourId, AppTheme::warningAmber.darker(0.35f));
        reconvertBtn_.setTooltip(
            juce::String(pendingLines) +
            (pendingLines == 1 ? " unconverted chord line detected" : " unconverted chord lines detected") +
            " - click to merge into ChordPro");
    } else {
        reconvertBtn_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel.brighter(0.08f));
        reconvertBtn_.setTooltip(
            "Scan and convert any plain chords-over-lyrics lines (including run-together chords like Dsus4D) into ChordPro");
    }
}

int ChordSheetViewerComponent::reconvertChordLines() {
    if (!editMode_) {
        setEditMode(true);
    }
    stopTimer();
    previewDirty_ = false;
    if (visualEditMode_ && visualEditor_) {
        visualEditor_->flushInlineEdits();
    }

    const std::string currentRaw = getCurrentRawText();
    const auto res = ChordProParser::reconvertMissedChordLines(currentRaw);

    if (res.convertedLineCount <= 0 || res.chordProText == currentRaw) {
        editStatusLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
        editStatusLabel_.setText("No unconverted chord lines found", juce::dontSendNotification);
        updateReconvertButtonStyle();
        return 0;
    }

    if (visualEditMode_ && visualEditor_) {
        visualEditor_->applyRawChordProTextUndoable(res.chordProText);
    } else {
        updatingControls_ = true;
        codeEditor_.setText(juce::String::fromUTF8(res.chordProText.c_str()), false);
        document_ = ChordProParser::parse(res.chordProText);
        if (!document_.key.empty()) {
            baseKey_ = document_.key;
            preferFlats_ = ChordProParser::keyPrefersFlats(baseKey_);
        }
        if (visualEditor_) {
            visualEditor_->setRawChordProText(res.chordProText, baseKey_);
            undoBtn_.setEnabled(visualEditor_->canUndo());
            redoBtn_.setEnabled(visualEditor_->canRedo());
        }
        updatingControls_ = false;
        refreshCanvas();
        repaint();
    }

    editStatusLabel_.setColour(juce::Label::textColourId, AppTheme::accentGreen.brighter(0.2f));
    editStatusLabel_.setText(
        "Converted " + juce::String(res.convertedLineCount) +
        (res.convertedLineCount == 1 ? " chord line" : " chord lines"),
        juce::dontSendNotification);
    updateReconvertButtonStyle();
    return res.convertedLineCount;
}

void ChordSheetViewerComponent::showAddSectionMenu() {
    if (!visualEditor_) return;
    juce::PopupMenu menu;
    const std::vector<std::string> sections = {
        "Verse 1:",
        "Verse 2:",
        "Verse 3:",
        "Pre-Chorus:",
        "Chorus:",
        "Bridge:",
        "Intro:",
        "Instrumental:",
        "Tag:",
        "Outro:"
    };
    for (size_t i = 0; i < sections.size(); ++i) {
        menu.addItem(static_cast<int>(i + 1), juce::String::fromUTF8(sections[i].c_str()));
    }
    menu.addSeparator();
    const int gridId = static_cast<int>(sections.size() + 1);
    const int noteId = static_cast<int>(sections.size() + 2);
    menu.addItem(gridId, "Chord Grid (bar lines)");
    menu.addItem(noteId, "Note: (comment line)");

    juce::Component::SafePointer<ChordSheetViewerComponent> safeThis(this);
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&addSectionBtn_),
                       [safeThis, sections, gridId, noteId](int choice) {
                           if (safeThis == nullptr || !safeThis->visualEditor_ || choice <= 0) return;
                           if (choice == gridId) {
                               safeThis->visualEditor_->insertChordGrid();
                           } else if (choice == noteId) {
                               safeThis->visualEditor_->insertSectionHeader("Note: ");
                           } else if (choice <= static_cast<int>(sections.size())) {
                               safeThis->visualEditor_->insertSectionHeader(sections[static_cast<size_t>(choice - 1)]);
                           }
                       });
}

bool ChordSheetViewerComponent::hasUnsavedEdits() const {
    if (!editMode_) return false;
    return getCurrentRawText() != savedRawText_;
}

std::string ChordSheetViewerComponent::getCurrentRawText() const {
    if (!editMode_) return savedRawText_;
    if (visualEditMode_ && visualEditor_) {
        return visualEditor_->getRawChordProText();
    }
    return codeEditor_.getText().toStdString();
}

void ChordSheetViewerComponent::setRawEditorText(const std::string& rawText) {
    stopTimer();
    previewDirty_ = false;
    updatingControls_ = true;
    codeEditor_.setText(juce::String::fromUTF8(rawText.c_str()), false);
    document_ = ChordProParser::parse(rawText);
    if (!document_.key.empty()) {
        baseKey_ = document_.key;
        preferFlats_ = ChordProParser::keyPrefersFlats(baseKey_);
    }
    if (visualEditor_) {
        visualEditor_->setRawChordProText(rawText, baseKey_);
        undoBtn_.setEnabled(visualEditor_->canUndo());
        redoBtn_.setEnabled(visualEditor_->canRedo());
    }
    updatingControls_ = false;

    if (!editMode_) {
        savedRawText_ = rawText;
    }
    editControlsSynced_ = true;
    refreshCanvas();
    repaint();
}

bool ChordSheetViewerComponent::saveEdits() {
    stopTimer();
    previewDirty_ = false;
    if (editMode_ && visualEditMode_ && visualEditor_) {
        visualEditor_->flushInlineEdits();
    }
    if (hasChartMetadata_) {
        std::string verErr;
        if (!versionErrorMsg_.empty()) {
            verErr = versionErrorMsg_;
        } else if (isNewChart_ && onValidateChartVersion && !onValidateChartVersion(getChartVersion(), &verErr)) {
            if (verErr.empty()) verErr = "That version name already exists for this song.";
        }
        if (!verErr.empty()) {
            versionErrorMsg_ = verErr;
            chartVersionEditor_.setColour(juce::TextEditor::outlineColourId, AppTheme::dangerRed);
            chartVersionEditor_.setColour(juce::TextEditor::focusedOutlineColourId, AppTheme::dangerRed);
            editStatusLabel_.setColour(juce::Label::textColourId, AppTheme::dangerRed.brighter(0.25f));
            editStatusLabel_.setText(juce::String::fromUTF8(verErr.c_str()), juce::dontSendNotification);
            repaint();
            return false;
        }
    }
    const std::string editedText = getCurrentRawText();
    std::string err;
    if (onSaveText) {
        if (!onSaveText(editedText, &err)) {
            editStatusLabel_.setColour(juce::Label::textColourId, AppTheme::dangerRed.brighter(0.25f));
            editStatusLabel_.setText(err.empty() ? "Could not save chord sheet." : juce::String(err),
                                     juce::dontSendNotification);
            return false;
        }
    }

    savedRawText_ = editedText;
    isNewChart_ = false;
    document_ = ChordProParser::parse(savedRawText_);
    baseKey_ = !document_.key.empty() ? document_.key : (!initialTargetKey_.empty() ? initialTargetKey_ : "C");
    chartKeyOffset_ = (!initialTargetKey_.empty() && !document_.key.empty())
        ? ChordProParser::semitonesBetweenKeys(document_.key, initialTargetKey_)
        : 0;
    savedTransposeSemitones_ = 0;

    editStatusLabel_.setText("", juce::dontSendNotification);
    if (editMode_) {
        setEditMode(false);
    } else {
        refreshCanvas();
        repaint();
    }
    return true;
}

void ChordSheetViewerComponent::handleCancelEdit() {
    if (isNewChart_) {
        if (onCloseClicked) onCloseClicked();
        return;
    }
    document_ = ChordProParser::parse(savedRawText_);
    baseKey_ = !document_.key.empty() ? document_.key : (!initialTargetKey_.empty() ? initialTargetKey_ : "C");
    chartKeyOffset_ = (!initialTargetKey_.empty() && !document_.key.empty())
        ? ChordProParser::semitonesBetweenKeys(document_.key, initialTargetKey_)
        : 0;
    setEditMode(false);
}

void ChordSheetViewerComponent::insertSnippet(const juce::String& snippet, int cursorOffsetFromEnd) {
    if (!editMode_) return;
    codeEditor_.insertTextAtCaret(snippet);
    if (cursorOffsetFromEnd > 0) {
        const int pos = std::max(0, codeEditor_.getCaretPosition() - cursorOffsetFromEnd);
        codeEditor_.setCaretPosition(pos);
    }
    codeEditor_.grabKeyboardFocus();
}

bool ChordSheetViewerComponent::keyPressed(const juce::KeyPress& key) {
    if (printableMode_ && key == juce::KeyPress::escapeKey) {
        setPrintableMode(false);
        return true;
    }
    if (printableMode_ && key == juce::KeyPress('p', juce::ModifierKeys::commandModifier, 0)) {
        printCurrentPrintablePages();
        return true;
    }
    if (editMode_ && key == juce::KeyPress('s', juce::ModifierKeys::commandModifier, 0)) {
        saveEdits();
        return true;
    }
    if (editMode_ && visualEditMode_ && visualEditor_) {
        if (visualEditor_->keyPressed(key)) {
            return true;
        }
    }
    return false;
}

void ChordSheetViewerComponent::setTransposeSemitones(int semitones) {
    int wrapped = ((semitones % 12) + 12) % 12;
    if (wrapped > 6) wrapped -= 12;
    transposeSemitones_ = wrapped;

    const std::string displayed = getDisplayedKey();
    preferFlats_ = ChordProParser::keyPrefersFlats(displayed);
    updateKeyComboSelection();
    updateCapoComboItems();
    refreshCanvas();
    repaint();
    if (printableMode_) {
        const std::string songDefaultKey = !initialTargetKey_.empty() ? initialTargetKey_ : baseKey_;
        savedPrintSettings_.key = (!displayed.empty() && displayed != songDefaultKey) ? displayed : "";
        notifyPrintSettingsChanged();
    }
}

std::string ChordSheetViewerComponent::getSongReferenceKey() const {
    return !initialTargetKey_.empty() ? initialTargetKey_ : baseKey_;
}

int ChordSheetViewerComponent::getEffectiveChordTransposeSemitones() const {
    int wrapped = (((chartKeyOffset_ + transposeSemitones_) % 12) + 12) % 12;
    if (wrapped > 6) wrapped -= 12;
    return wrapped;
}

std::string ChordSheetViewerComponent::getDisplayedKey() const {
    const std::string refKey = getSongReferenceKey();
    if (refKey.empty()) return "";
    if (transposeSemitones_ == 0) return refKey;

    const bool isMinor = (!refKey.empty() && refKey.back() == 'm');
    size_t consumed = 0;
    const int basePc = ChordProParser::noteToPitchClass(refKey, consumed);
    if (basePc < 0) return refKey;
    const int targetPc = ((basePc + transposeSemitones_) % 12 + 12) % 12;

    const auto& keys = standardKeys();
    const size_t offset = isMinor ? 12 : 0;
    return keys[offset + static_cast<size_t>(targetPc)];
}

void ChordSheetViewerComponent::setFontSize(float pt) {
    fontSize_ = std::clamp(pt, 11.0f, 24.0f);
    if (editMode_ && visualEditor_) {
        visualEditor_->setFontSize(fontSize_);
    } else if (visualEditor_) {
        editControlsSynced_ = false;
    }
    refreshCanvas();
}

void ChordSheetViewerComponent::setTwoColumnLayout(bool enabled, bool explicitUserChoice) {
    if (printableMode_) {
        printableTwoColumns_ = enabled;
        if (explicitUserChoice) {
            userExplicitColumnChoice_ = true;
            savedPrintSettings_.columns = enabled ? 2 : 1;
            notifyPrintSettingsChanged();
        }
    } else {
        twoColumnLayout_ = enabled;
        if (explicitUserChoice) {
            userExplicitColumnChoice_ = true;
        }
    }
    twoColToggle_.setToggleState(enabled, juce::dontSendNotification);
    refreshCanvas();
}

void ChordSheetViewerComponent::setShowHeaderBar(bool show) {
    if (showHeaderBar_ == show) return;
    showHeaderBar_ = show;
    resized();
    repaint();
}

void ChordSheetViewerComponent::setShowEditButton(bool show) {
    if (showEditButton_ == show) return;
    showEditButton_ = show;
    updateToolbarVisibility();
    resized();
    repaint();
}

void ChordSheetViewerComponent::setSavedPrintSettings(const SongPrintSettings& settings) {
    savedPrintSettings_.columns = (settings.columns == 1 || settings.columns == 2) ? settings.columns : -1;
    savedPrintSettings_.fontSizePt = (settings.fontSizePt > 0.0f)
        ? std::clamp(settings.fontSizePt, 7.0f, 15.0f)
        : 0.0f;
    savedPrintSettings_.capoFret = std::clamp(settings.capoFret, 0, 11);
    savedPrintSettings_.key = settings.key;

    printableCapoFret_ = savedPrintSettings_.capoFret;
    if (savedPrintSettings_.fontSizePt > 0.0f) {
        printFontSizePt_ = savedPrintSettings_.fontSizePt;
    }
    if (savedPrintSettings_.columns == 1 || savedPrintSettings_.columns == 2) {
        printableTwoColumns_ = (savedPrintSettings_.columns == 2);
    }

    if (printableMode_) {
        const std::string refKey = getSongReferenceKey();
        if (!savedPrintSettings_.key.empty() && !refKey.empty()) {
            transposeSemitones_ = ChordProParser::semitonesBetweenKeys(refKey, savedPrintSettings_.key);
            preferFlats_ = ChordProParser::keyPrefersFlats(savedPrintSettings_.key);
            updateKeyComboSelection();
        }
        twoColToggle_.setToggleState(printableTwoColumns_, juce::dontSendNotification);
    }
    updateCapoComboItems();
    if (printableMode_) {
        refreshCanvas();
        repaint();
    }
}

void ChordSheetViewerComponent::notifyPrintSettingsChanged() {
    if (onPrintSettingsChanged) {
        onPrintSettingsChanged(savedPrintSettings_);
    }
}

void ChordSheetViewerComponent::setChartMetadata(const std::string& chartTitle, const std::string& chartVersion) {
    chartTitle_ = chartTitle;
    chartVersion_ = chartVersion;
    lastValidChartTitle_ = chartTitle;
    lastValidChartVersion_ = chartVersion;
    versionErrorMsg_.clear();
    hasChartMetadata_ = true;

    updatingControls_ = true;
    chartTitleEditor_.setText(juce::String::fromUTF8(chartTitle_.c_str()), false);
    chartVersionEditor_.setText(juce::String::fromUTF8(chartVersion_.c_str()), false);
    updatingControls_ = false;
    chartVersionEditor_.setColour(juce::TextEditor::outlineColourId, AppTheme::primaryBlue.withAlpha(0.45f));
    chartVersionEditor_.setColour(juce::TextEditor::focusedOutlineColourId, AppTheme::primaryBlue.brighter(0.25f));

    updateToolbarVisibility();
    layoutHeaderMetadataEditors();
    repaint();
}

std::string ChordSheetViewerComponent::getChartTitle() const {
    if (hasChartMetadata_) {
        return ChordProParser::trim(chartTitleEditor_.getText().toStdString());
    }
    return !document_.title.empty() ? document_.title : fallbackTitle_;
}

std::string ChordSheetViewerComponent::getChartVersion() const {
    if (hasChartMetadata_) {
        return ChordProParser::trim(chartVersionEditor_.getText().toStdString());
    }
    return chartVersion_;
}

void ChordSheetViewerComponent::handleHeaderMetadataEdited() {
    if (!hasChartMetadata_) return;
    chartTitle_ = ChordProParser::trim(chartTitleEditor_.getText().toStdString());
    chartVersion_ = ChordProParser::trim(chartVersionEditor_.getText().toStdString());
    layoutHeaderMetadataEditors();

    std::string err;
    bool valid = true;
    if (!isNewChart_ && onChartMetadataChanged) {
        valid = onChartMetadataChanged(chartTitle_, chartVersion_, &err);
    } else if (isNewChart_ && onValidateChartVersion) {
        valid = onValidateChartVersion(chartVersion_, &err);
    }

    if (valid) {
        versionErrorMsg_.clear();
        lastValidChartTitle_ = chartTitle_;
        lastValidChartVersion_ = chartVersion_;
        chartVersionEditor_.setColour(juce::TextEditor::outlineColourId, AppTheme::primaryBlue.withAlpha(0.45f));
        chartVersionEditor_.setColour(juce::TextEditor::focusedOutlineColourId, AppTheme::primaryBlue.brighter(0.25f));
    } else {
        versionErrorMsg_ = err.empty() ? "Version already exists" : err;
        chartVersionEditor_.setColour(juce::TextEditor::outlineColourId, AppTheme::dangerRed);
        chartVersionEditor_.setColour(juce::TextEditor::focusedOutlineColourId, AppTheme::dangerRed);
    }
    repaint();
}

int ChordSheetViewerComponent::computeHeaderBadgesLeftX() const {
    auto headerArea = getLocalBounds().removeFromTop(66);
    auto leftHeader = headerArea.reduced(18, 10);

    std::vector<juce::String> badgeTexts;
    if (editMode_) {
        badgeTexts.emplace_back(isNewChart_ ? "NEW CHART" : "EDITING");
    } else if (printableMode_) {
        badgeTexts.emplace_back("A4 PRINTABLE");
    }
    const std::string dispKey = editMode_ ? baseKey_ : getDisplayedKey();
    const std::string refKey = getSongReferenceKey();
    if (!dispKey.empty()) {
        juce::String keyBadge = "Key: " + juce::String::fromUTF8(dispKey.c_str());
        if (!editMode_ && transposeSemitones_ != 0) {
            keyBadge += " (orig. " + juce::String::fromUTF8(refKey.c_str()) + ")";
        }
        badgeTexts.push_back(std::move(keyBadge));
    }
    const std::string tempoStr = !document_.tempo.empty() ? document_.tempo : fallbackTempo_;
    if (!tempoStr.empty()) {
        juce::String t = juce::String::fromUTF8(tempoStr.c_str());
        if (!t.containsIgnoreCase("bpm")) t += " BPM";
        badgeTexts.push_back(std::move(t));
    }
    const std::string timeStr = !document_.timeSignature.empty() ? document_.timeSignature : fallbackTimeSig_;
    if (!timeStr.empty()) {
        badgeTexts.push_back(juce::String::fromUTF8(timeStr.c_str()));
    }
    if (!editMode_ && printableMode_ && printableCapoFret_ > 0) {
        juce::String capoTxt = "Capo " + juce::String(printableCapoFret_);
        const std::string capoK = getPrintableCapoKey();
        if (!capoK.empty()) {
            capoTxt += " (" + juce::String::fromUTF8(capoK.c_str()) + ")";
        }
        badgeTexts.push_back(std::move(capoTxt));
    } else if (!document_.capo.empty()) {
        badgeTexts.push_back("Capo " + juce::String::fromUTF8(document_.capo.c_str()));
    }

    const juce::Font badgeFont { juce::FontOptions(12.0f, juce::Font::bold) };
    int rightEdge = leftHeader.getRight();
    for (auto it = badgeTexts.rbegin(); it != badgeTexts.rend(); ++it) {
        const int w = static_cast<int>(std::ceil(measureTextWidth(badgeFont, *it))) + 18;
        rightEdge -= (w + 8);
    }
    return rightEdge;
}

void ChordSheetViewerComponent::layoutHeaderMetadataEditors() {
    const bool showEditors = showHeaderBar_ && hasChartMetadata_ && !printableMode_;
    chartTitleEditor_.setVisible(showEditors);
    chartVersionEditor_.setVisible(showEditors);
    if (!showEditors) {
        headerDashBounds_ = {};
        return;
    }

    auto headerArea = getLocalBounds().removeFromTop(66);
    auto leftHeader = headerArea.reduced(18, 8);
    const int badgesLeftX = computeHeaderBadgesLeftX();
    const int maxRight = std::max(leftHeader.getX() + 200, badgesLeftX - 12);
    auto titleRow = leftHeader.withRight(maxRight).removeFromTop(28);

    const juce::Font titleFont(juce::FontOptions(18.5f, juce::Font::bold));
    const juce::Font verFont(juce::FontOptions(14.5f, juce::Font::bold));
    const juce::String titleSample = chartTitleEditor_.getText().isEmpty() ? juce::String("Chart title") : chartTitleEditor_.getText();
    const juce::String verSample = chartVersionEditor_.getText().isEmpty() ? juce::String("v1") : chartVersionEditor_.getText();

    const int dashW = 20;
    const int desiredVerW = std::clamp(static_cast<int>(std::ceil(measureTextWidth(verFont, verSample))) + 26, 56, 148);
    const int maxTitleW = std::max(110, titleRow.getWidth() - dashW - desiredVerW);
    const int desiredTitleW = std::clamp(static_cast<int>(std::ceil(measureTextWidth(titleFont, titleSample))) + 28,
                                         std::min(140, maxTitleW),
                                         maxTitleW);

    chartTitleEditor_.setBounds(titleRow.removeFromLeft(desiredTitleW));
    headerDashBounds_ = titleRow.removeFromLeft(dashW);
    chartVersionEditor_.setBounds(titleRow.removeFromLeft(std::min(desiredVerW, std::max(48, titleRow.getWidth()))));
}

void ChordSheetViewerComponent::setFlowOptions(std::vector<ChordFlowOption> options, int initialIndex) {
    flowOptions_ = std::move(options);
    if (flowOptions_.empty()) {
        selectedFlowIndex_ = 0;
        preferredFlowIndex_ = 0;
    } else {
        selectedFlowIndex_ = std::clamp(initialIndex, 0, static_cast<int>(flowOptions_.size()) - 1);
        preferredFlowIndex_ = 0;
        if (selectedFlowIndex_ > 0 && !flowOptions_[static_cast<size_t>(selectedFlowIndex_)].chordFlow.empty()) {
            preferredFlowIndex_ = selectedFlowIndex_;
        } else {
            for (size_t i = 1; i < flowOptions_.size(); ++i) {
                if (!flowOptions_[i].chordFlow.empty()) {
                    preferredFlowIndex_ = static_cast<int>(i);
                    break;
                }
            }
        }
    }

    const bool hasArrFlow = (preferredFlowIndex_ > 0);
    updatingControls_ = true;
    useArrangementFlowToggle_.setEnabled(hasArrFlow);
    useArrangementFlowToggle_.setToggleState(hasArrFlow && selectedFlowIndex_ > 0, juce::dontSendNotification);
    if (hasArrFlow) {
        const auto& lbl = flowOptions_[static_cast<size_t>(preferredFlowIndex_)].label;
        useArrangementFlowToggle_.setTooltip(
            "When ticked, displays sections using \"" + juce::String::fromUTF8(lbl.c_str()) +
            "\" arrangement order; when unticked, uses the source file order");
    } else {
        useArrangementFlowToggle_.setTooltip("Selected arrangement has no section flow defined (using source file order)");
    }
    updatingControls_ = false;

    updateToolbarVisibility();
    resized();
    if (!editMode_) {
        refreshCanvas();
        repaint();
    }
}

void ChordSheetViewerComponent::setSelectedFlowIndex(int index) {
    if (flowOptions_.empty()) {
        selectedFlowIndex_ = 0;
        return;
    }
    const int clamped = std::clamp(index, 0, static_cast<int>(flowOptions_.size()) - 1);
    if (selectedFlowIndex_ == clamped) return;
    selectedFlowIndex_ = clamped;
    if (selectedFlowIndex_ > 0) {
        preferredFlowIndex_ = selectedFlowIndex_;
    }

    updatingControls_ = true;
    useArrangementFlowToggle_.setToggleState(selectedFlowIndex_ > 0, juce::dontSendNotification);
    updatingControls_ = false;

    if (!editMode_) {
        refreshCanvas();
        repaint();
    }
}

void ChordSheetViewerComponent::setUseArrangementFlow(bool enabled) {
    if (enabled && preferredFlowIndex_ > 0 && preferredFlowIndex_ < static_cast<int>(flowOptions_.size())) {
        setSelectedFlowIndex(preferredFlowIndex_);
    } else {
        setSelectedFlowIndex(0);
    }
}

std::string ChordSheetViewerComponent::getActivePrintableChordFlow() const {
    if (selectedFlowIndex_ >= 0 && selectedFlowIndex_ < static_cast<int>(flowOptions_.size())) {
        return flowOptions_[static_cast<size_t>(selectedFlowIndex_)].chordFlow;
    }
    return "";
}

void ChordSheetViewerComponent::setPrintableFontSizePt(float pt) {
    const float clamped = std::clamp(pt, 7.0f, 15.0f);
    if (std::abs(printFontSizePt_ - clamped) < 0.01f &&
        std::abs(savedPrintSettings_.fontSizePt - clamped) < 0.01f) {
        return;
    }
    printFontSizePt_ = clamped;
    savedPrintSettings_.fontSizePt = clamped;
    if (printableMode_) {
        refreshCanvas();
        notifyPrintSettingsChanged();
    }
}

void ChordSheetViewerComponent::setPrintableMode(bool enabled) {
    if (printableMode_ == enabled) return;
    if (enabled && editMode_) {
        setEditMode(false);
    }

    printableMode_ = enabled;
    if (printableMode_) {
        prePrintableTransposeSemitones_ = transposeSemitones_;
        prePrintablePreferFlats_ = preferFlats_;

        const std::string refKey = getSongReferenceKey();
        if (!savedPrintSettings_.key.empty() && !refKey.empty()) {
            transposeSemitones_ = ChordProParser::semitonesBetweenKeys(refKey, savedPrintSettings_.key);
            preferFlats_ = ChordProParser::keyPrefersFlats(savedPrintSettings_.key);
            updateKeyComboSelection();
        }

        printableCapoFret_ = std::clamp(savedPrintSettings_.capoFret, 0, 11);
        updateCapoComboItems();

        printFontSizePt_ = (savedPrintSettings_.fontSizePt > 0.0f)
            ? std::clamp(savedPrintSettings_.fontSizePt, 7.0f, 15.0f)
            : ChordProPrintExporter::viewerFontToPrintFontPt(fontSize_);

        if (savedPrintSettings_.columns == 1 || savedPrintSettings_.columns == 2) {
            printableTwoColumns_ = (savedPrintSettings_.columns == 2);
        } else if (userExplicitColumnChoice_) {
            printableTwoColumns_ = twoColumnLayout_;
        } else if (twoColumnLayout_) {
            printableTwoColumns_ = true;
        } else {
            // Default: automatically select 2 columns if 1 column would not fit on a single A4 portrait sheet
            PrintableSheetCanvas::Config probe;
            probe.doc = &document_;
            probe.title = fallbackTitle_;
            probe.artist = fallbackArtist_;
            probe.baseKey = refKey;
            probe.displayedKey = getDisplayedKey();
            probe.tempo = fallbackTempo_;
            probe.timeSig = fallbackTimeSig_;
            probe.transposeSemitones = getEffectiveChordTransposeSemitones();
            probe.preferFlats = preferFlats_;
            probe.capoFret = printableCapoFret_;
            probe.capoKey = getPrintableCapoKey();
            probe.capoPreferFlats = ChordProParser::keyPrefersFlats(probe.capoKey);
            probe.chordFlow = getActivePrintableChordFlow();
            probe.printFontPt = printFontSizePt_;
            probe.twoColumns = false;
            probe.viewportWidth = std::max(400, viewport_.getWidth());
            const int singleColPages = printableCanvas_ ? printableCanvas_->countPagesForLayout(probe, false) : 1;
            printableTwoColumns_ = (singleColPages > 1);
        }

        twoColToggle_.setToggleState(printableTwoColumns_, juce::dontSendNotification);
        if (printableCanvas_) {
            viewport_.setViewedComponent(printableCanvas_.get(), false);
            viewport_.setViewPosition(0, 0);
        }
    } else {
        transposeSemitones_ = prePrintableTransposeSemitones_;
        preferFlats_ = prePrintablePreferFlats_;
        updateKeyComboSelection();
        twoColToggle_.setToggleState(twoColumnLayout_, juce::dontSendNotification);
        if (canvas_) {
            viewport_.setViewedComponent(canvas_.get(), false);
            viewport_.setViewPosition(0, 0);
        }
    }

    updateToolbarVisibility();
    resized();
    repaint();
}

int ChordSheetViewerComponent::getPrintablePageCount() const {
    return printableCanvas_ ? printableCanvas_->getPageCount() : 1;
}

void ChordSheetViewerComponent::setPrintableCapoFret(int fret) {
    const int clamped = std::clamp(fret, 0, 11);
    if (printableCapoFret_ == clamped && savedPrintSettings_.capoFret == clamped) return;
    printableCapoFret_ = clamped;
    savedPrintSettings_.capoFret = clamped;
    updatingControls_ = true;
    capoCombo_.setSelectedId(printableCapoFret_ + 1, juce::dontSendNotification);
    updatingControls_ = false;
    if (!editMode_) {
        refreshCanvas();
        repaint();
    }
    notifyPrintSettingsChanged();
}

std::string ChordSheetViewerComponent::getPrintableCapoKey() const {
    if (printableCapoFret_ <= 0) return "";
    const std::string dispKey = getDisplayedKey();
    if (dispKey.empty()) return "";
    return ChordProParser::transposeKeyName(dispKey, -printableCapoFret_);
}

void ChordSheetViewerComponent::updateCapoComboItems() {
    updatingControls_ = true;
    capoCombo_.clear(juce::dontSendNotification);
    for (int fret = 0; fret <= 11; ++fret) {
        capoCombo_.addItem(juce::String(fret), fret + 1);
    }
    capoCombo_.setSelectedId(std::clamp(printableCapoFret_, 0, 11) + 1, juce::dontSendNotification);
    updatingControls_ = false;
}

void ChordSheetViewerComponent::fitPrintableToOnePage() {
    if (!printableMode_ || !printableCanvas_) return;
    const float prevPt = printFontSizePt_;
    int guard = 0;
    while (printableCanvas_->getPageCount() > 1 && printFontSizePt_ > 7.2f && guard++ < 16) {
        printFontSizePt_ = std::max(7.2f, printFontSizePt_ - 0.45f);
        refreshCanvas();
    }
    if (std::abs(printFontSizePt_ - prevPt) >= 0.01f) {
        savedPrintSettings_.fontSizePt = printFontSizePt_;
        notifyPrintSettingsChanged();
    }
}

void ChordSheetViewerComponent::printCurrentPrintablePages() {
    if (!printableCanvas_) return;
    if (!printableMode_) {
        setPrintableMode(true);
    }
    refreshCanvas();

    const int count = printableCanvas_->getPageCount();
    std::vector<juce::Image> pages;
    pages.reserve(static_cast<size_t>(count));
    for (int i = 0; i < count; ++i) {
        pages.push_back(printableCanvas_->renderPageToImage(i, 1654, 2339));
    }
    const std::string jobTitle = !document_.title.empty()
        ? document_.title
        : (!fallbackTitle_.empty() ? fallbackTitle_ : "Chord Sheet");
    MacPrintHelper::printA4PortraitPages(pages, jobTitle);
}

void ChordSheetViewerComponent::updatePrintablePageBadge() {
    const int pages = getPrintablePageCount();
    if (pages <= 1) {
        printPageBadgeLabel_.setColour(juce::Label::textColourId, AppTheme::accentGreen.brighter(0.25f));
        printPageBadgeLabel_.setText("1 A4 Page", juce::dontSendNotification);
    } else {
        printPageBadgeLabel_.setColour(juce::Label::textColourId, AppTheme::warningAmber.brighter(0.20f));
        printPageBadgeLabel_.setText(juce::String(pages) + " A4 Pages", juce::dontSendNotification);
    }
    fitOnePageBtn_.setEnabled(pages > 1);
}

bool ChordSheetViewerComponent::resolvePrintableTwoColumns() const {
    if (printableMode_) return printableTwoColumns_;
    if (savedPrintSettings_.columns == 1 || savedPrintSettings_.columns == 2) {
        return savedPrintSettings_.columns == 2;
    }
    if (userExplicitColumnChoice_) return twoColumnLayout_;
    if (twoColumnLayout_) return true;
    if (printableCanvas_) {
        PrintableSheetCanvas::Config probe;
        probe.doc = &document_;
        probe.title = fallbackTitle_;
        probe.artist = fallbackArtist_;
        probe.baseKey = getSongReferenceKey();
        probe.displayedKey = getDisplayedKey();
        probe.tempo = fallbackTempo_;
        probe.timeSig = fallbackTimeSig_;
        probe.transposeSemitones = getEffectiveChordTransposeSemitones();
        probe.preferFlats = preferFlats_;
        probe.capoFret = printableCapoFret_;
        probe.capoKey = getPrintableCapoKey();
        probe.capoPreferFlats = ChordProParser::keyPrefersFlats(probe.capoKey);
        probe.chordFlow = getActivePrintableChordFlow();
        probe.printFontPt = ChordProPrintExporter::viewerFontToPrintFontPt(fontSize_);
        probe.twoColumns = false;
        probe.viewportWidth = std::max(400, viewport_.getWidth());
        return printableCanvas_->countPagesForLayout(probe, false) > 1;
    }
    ChordProPrintOptions opts;
    opts.document = document_;
    opts.viewerFontSizePt = fontSize_;
    opts.viewerTwoColumns = twoColumnLayout_;
    opts.userExplicitColumnChoice = userExplicitColumnChoice_;
    return ChordProPrintExporter::resolveUseTwoColumns(opts);
}

std::string ChordSheetViewerComponent::buildPrintableHtml(bool* usedTwoColumnsOut) const {
    ChordProPrintOptions opts;
    opts.document = document_;
    opts.fallbackTitle = fallbackTitle_;
    opts.fallbackArtist = fallbackArtist_;
    opts.baseKey = getSongReferenceKey();
    opts.displayedKey = getDisplayedKey();
    opts.fallbackTempo = fallbackTempo_;
    opts.fallbackTimeSig = fallbackTimeSig_;
    opts.transposeSemitones = getEffectiveChordTransposeSemitones();
    opts.preferFlats = preferFlats_;
    opts.viewerFontSizePt = fontSize_;
    opts.viewerTwoColumns = printableMode_ ? printableTwoColumns_ : twoColumnLayout_;
    opts.userExplicitColumnChoice = userExplicitColumnChoice_ || printableMode_;
    return ChordProPrintExporter::generatePrintableHtml(opts, usedTwoColumnsOut);
}

void ChordSheetViewerComponent::openPrintableVersion() {
    setPrintableMode(true);
}

void ChordSheetViewerComponent::rebuildHeaderAndControls() {
    updateKeyComboSelection();
    updateCapoComboItems();
    updateToolbarVisibility();
    layoutHeaderMetadataEditors();
}

void ChordSheetViewerComponent::updateToolbarVisibility() {
    const bool inVisualEdit = editMode_ && visualEditMode_;
    const bool inSourceEdit = editMode_ && !visualEditMode_;
    const bool inPrintable = !editMode_ && printableMode_;
    const bool inNormalView = !editMode_ && !printableMode_;
    const bool showViewReconvert = inNormalView && static_cast<bool>(onSaveText) &&
                                   ChordProParser::countUnconvertedChordLines(savedRawText_) > 0;

    // Shared View & Printable controls
    keyLabel_.setVisible(!editMode_);
    keyCombo_.setVisible(!editMode_);
    transposeDownBtn_.setVisible(!editMode_);
    transposeUpBtn_.setVisible(!editMode_);
    resetKeyBtn_.setVisible(!editMode_);
    textSizeLabel_.setVisible(!editMode_);
    twoColToggle_.setVisible(!editMode_);
    capoLabel_.setVisible(!editMode_);
    capoCombo_.setVisible(!editMode_);
    useArrangementFlowToggle_.setVisible(!editMode_);
    useArrangementFlowToggle_.setEnabled(preferredFlowIndex_ > 0);
    printableBtn_.setVisible(!editMode_);
    printableBtn_.setButtonText(inPrintable ? "Visual Version" : "Printable Version");
    printableBtn_.setTooltip(inPrintable ? "Switch back to dark Visual Chord Sheet view (Esc)"
                                         : "Switch to an A4 portrait printable layout");
    printableBtn_.setColour(juce::TextButton::buttonColourId,
                            inPrintable ? AppTheme::primaryBlue : AppTheme::bgPanel.brighter(0.12f));
    closeBtn_.setVisible(!editMode_ && static_cast<bool>(onCloseClicked));

    // Normal View-only controls
    editBtn_.setVisible(inNormalView && showEditButton_ &&
                        (static_cast<bool>(onSaveText) || static_cast<bool>(onEditRequested)));
    replaceBtn_.setVisible(inNormalView && static_cast<bool>(onReplaceClicked));

    // Printable View-only controls
    fitOnePageBtn_.setVisible(inPrintable);
    printPageBadgeLabel_.setVisible(inPrintable);
    printPdfBtn_.setVisible(inPrintable);
    exitPrintableBtn_.setVisible(false);

    // Shared Edit-mode controls
    visualModeBtn_.setVisible(editMode_);
    sourceModeBtn_.setVisible(editMode_);
    reconvertBtn_.setVisible(editMode_ || showViewReconvert);
    saveBtn_.setVisible(editMode_);
    cancelEditBtn_.setVisible(editMode_);
    editStatusLabel_.setVisible(editMode_);
    updateReconvertButtonStyle();

    // Visual Edit-mode controls
    addSectionBtn_.setVisible(inVisualEdit);
    undoBtn_.setVisible(inVisualEdit);
    redoBtn_.setVisible(inVisualEdit);
    if (visualEditor_) {
        visualEditor_->setVisible(inVisualEdit);
    }

    // Source Edit-mode controls
    insertVerseBtn_.setVisible(inSourceEdit);
    insertChorusBtn_.setVisible(inSourceEdit);
    insertBridgeBtn_.setVisible(inSourceEdit);
    insertPreChorusBtn_.setVisible(inSourceEdit);
    insertIntroBtn_.setVisible(inSourceEdit);
    insertOutroBtn_.setVisible(inSourceEdit);
    insertGridBtn_.setVisible(inSourceEdit);
    insertChordBtn_.setVisible(inSourceEdit);
    sourcePaneLabel_.setVisible(inSourceEdit);
    previewPaneLabel_.setVisible(inSourceEdit);
    codeEditor_.setVisible(inSourceEdit);

    // Formatted view / Source live-preview viewport
    viewport_.setVisible(!inVisualEdit);

    // Header editable title & version boxes (visible in both View and Edit modes, read-only in Printable)
    const bool showHeaderMetaEditors = showHeaderBar_ && hasChartMetadata_ && !printableMode_;
    chartTitleEditor_.setVisible(showHeaderMetaEditors);
    chartVersionEditor_.setVisible(showHeaderMetaEditors);
}

void ChordSheetViewerComponent::updateKeyComboSelection() {
    updatingControls_ = true;
    int wrapped = ((transposeSemitones_ % 12) + 12) % 12;
    if (wrapped > 6) wrapped -= 12;
    transposeSemitones_ = wrapped;

    keyCombo_.setSelectedId(transposeSemitones_ + 6, juce::dontSendNotification);

    const bool isTransposed = (transposeSemitones_ != 0);
    resetKeyBtn_.setEnabled(isTransposed);
    if (isTransposed) {
        resetKeyBtn_.setColour(juce::TextButton::buttonColourId, AppTheme::warningAmber.darker(0.15f));
        resetKeyBtn_.setColour(juce::TextButton::textColourOffId, juce::Colours::white);
    } else {
        resetKeyBtn_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel);
        resetKeyBtn_.setColour(juce::TextButton::textColourOffId, AppTheme::textMuted);
    }
    resetKeyBtn_.repaint();
    updatingControls_ = false;
}

void ChordSheetViewerComponent::refreshCanvas() {
    const int viewW = std::max(280, viewport_.getWidth() - viewport_.getScrollBarThickness() - 2);
    if (!editMode_ && printableMode_) {
        if (!printableCanvas_) return;
        PrintableSheetCanvas::Config cfg;
        cfg.doc = &document_;
        cfg.title = fallbackTitle_;
        cfg.artist = fallbackArtist_;
        cfg.baseKey = getSongReferenceKey();
        cfg.displayedKey = getDisplayedKey();
        cfg.tempo = fallbackTempo_;
        cfg.timeSig = fallbackTimeSig_;
        cfg.transposeSemitones = getEffectiveChordTransposeSemitones();
        cfg.preferFlats = preferFlats_;
        cfg.capoFret = printableCapoFret_;
        cfg.capoKey = getPrintableCapoKey();
        cfg.capoPreferFlats = ChordProParser::keyPrefersFlats(cfg.capoKey);
        cfg.chordFlow = getActivePrintableChordFlow();
        cfg.printFontPt = printFontSizePt_;
        cfg.twoColumns = printableTwoColumns_;
        cfg.viewportWidth = viewW;
        printableCanvas_->configure(cfg);
        updatePrintablePageBadge();
        return;
    }
    if (!canvas_) return;
    const bool useTwoCols = editMode_ ? false : twoColumnLayout_;
    const int effectiveTranspose = editMode_ ? 0 : getEffectiveChordTransposeSemitones();
    const int effectiveCapo = editMode_ ? 0 : printableCapoFret_;
    const bool capoFlats = (effectiveCapo > 0) ? ChordProParser::keyPrefersFlats(getPrintableCapoKey()) : false;
    const ChordProDocument* docToRender = &document_;
    if (!editMode_) {
        const std::string activeFlow = getActivePrintableChordFlow();
        if (!activeFlow.empty()) {
            viewFlowDocument_ = ChordProParser::applyFlow(document_, activeFlow, true);
            docToRender = &viewFlowDocument_;
        }
    }
    canvas_->configure(docToRender, effectiveTranspose, preferFlats_, fontSize_, useTwoCols, viewW, effectiveCapo, capoFlats);
}

void ChordSheetViewerComponent::paint(juce::Graphics& g) {
    g.fillAll(AppTheme::bgDark);

    const int headerH = showHeaderBar_ ? 66 : 0;

    // Header band (optional — hidden when embedded inside Song Library card)
    juce::Rectangle<int> headerArea;
    if (showHeaderBar_) {
        headerArea = getLocalBounds().removeFromTop(headerH);
        g.setColour(AppTheme::bgPanel);
        g.fillRect(headerArea);
    }

    // Toolbar band (consistent 2-row layout across both Visual & Printable modes; single row in Edit mode)
    const int toolbarH = (!editMode_) ? 76 : 44;
    auto toolbarArea = getLocalBounds().withTrimmedTop(headerH).removeFromTop(toolbarH);
    g.setColour(juce::Colour(0xFF1A1D27));
    g.fillRect(toolbarArea);

    g.setColour(AppTheme::borderCol);
    if (showHeaderBar_) {
        g.drawHorizontalLine(headerH, 0.0f, static_cast<float>(getWidth()));
    }
    if (!editMode_) {
        g.setColour(AppTheme::borderCol.withAlpha(0.45f));
        g.drawHorizontalLine(headerH + 38, 0.0f, static_cast<float>(getWidth()));
        g.setColour(AppTheme::borderCol);
    }
    g.drawHorizontalLine(headerH + toolbarH, 0.0f, static_cast<float>(getWidth()));

    // Split divider & pane headers in Source Edit Mode
    if (editMode_ && !visualEditMode_) {
        const int bodyTop = headerH + 44;
        const int paneHeaderH = 26;
        g.setColour(juce::Colour(0xFF141720));
        g.fillRect(0, bodyTop, getWidth(), paneHeaderH);
        g.setColour(AppTheme::borderCol);
        g.drawHorizontalLine(bodyTop + paneHeaderH, 0.0f, static_cast<float>(getWidth()));
        const int midX = getWidth() / 2;
        g.drawVerticalLine(midX, static_cast<float>(bodyTop), static_cast<float>(getHeight()));
    }

    if (!showHeaderBar_) {
        return;
    }

    // Title & Artist on left of header
    auto leftHeader = headerArea.reduced(18, 10);
    const std::string titleStr = !document_.title.empty() ? document_.title : fallbackTitle_;
    const std::string artistStr = !document_.artist.empty() ? document_.artist : fallbackArtist_;

    // Metadata badges on right of header
    std::vector<std::pair<juce::String, juce::Colour>> badges;
    if (editMode_) {
        badges.emplace_back(isNewChart_ ? "NEW CHART" : "EDITING", AppTheme::accentGreen);
    } else if (printableMode_) {
        badges.emplace_back("A4 PRINTABLE", AppTheme::accentGreen);
    }
    const std::string dispKey = editMode_ ? baseKey_ : getDisplayedKey();
    const std::string refKey = getSongReferenceKey();
    if (!dispKey.empty()) {
        juce::String keyBadge = "Key: " + juce::String::fromUTF8(dispKey.c_str());
        if (!editMode_ && transposeSemitones_ != 0) {
            keyBadge += " (orig. " + juce::String::fromUTF8(refKey.c_str()) + ")";
        }
        badges.emplace_back(keyBadge, (!editMode_ && transposeSemitones_ != 0) ? AppTheme::tabLiveAccent : AppTheme::primaryBlue);
    }
    const std::string tempoStr = !document_.tempo.empty() ? document_.tempo : fallbackTempo_;
    if (!tempoStr.empty()) {
        juce::String t = juce::String::fromUTF8(tempoStr.c_str());
        if (!t.containsIgnoreCase("bpm")) t += " BPM";
        badges.emplace_back(t, juce::Colour(0xFF475569));
    }
    const std::string timeStr = !document_.timeSignature.empty() ? document_.timeSignature : fallbackTimeSig_;
    if (!timeStr.empty()) {
        badges.emplace_back(juce::String::fromUTF8(timeStr.c_str()), juce::Colour(0xFF475569));
    }
    if (!editMode_ && printableMode_ && printableCapoFret_ > 0) {
        juce::String capoTxt = "Capo " + juce::String(printableCapoFret_);
        const std::string capoK = getPrintableCapoKey();
        if (!capoK.empty()) {
            capoTxt += " (" + juce::String::fromUTF8(capoK.c_str()) + ")";
        }
        badges.emplace_back(capoTxt, AppTheme::warningAmber);
    } else if (!document_.capo.empty()) {
        badges.emplace_back("Capo " + juce::String::fromUTF8(document_.capo.c_str()), AppTheme::warningAmber);
    }

    const juce::Font badgeFont { juce::FontOptions(12.0f, juce::Font::bold) };
    int rightEdge = leftHeader.getRight();
    const int badgeY = headerArea.getCentreY() - 12;
    for (auto it = badges.rbegin(); it != badges.rend(); ++it) {
        const int w = static_cast<int>(std::ceil(measureTextWidth(badgeFont, it->first))) + 18;
        juce::Rectangle<int> pill(rightEdge - w, badgeY, w, 24);
        g.setColour(it->second.withAlpha(0.22f));
        g.fillRoundedRectangle(pill.toFloat(), 6.0f);
        g.setColour(it->second.withAlpha(0.75f));
        g.drawRoundedRectangle(pill.toFloat(), 6.0f, 1.0f);
        g.setColour(it->second.brighter(0.65f));
        g.setFont(badgeFont);
        g.drawText(it->first, pill, juce::Justification::centred, true);
        rightEdge -= (w + 8);
    }

    auto titleBox = leftHeader.withRight(std::max(leftHeader.getX() + 120, rightEdge - 10));
    if (hasChartMetadata_ && !printableMode_) {
        // Editable chartTitleEditor_ & chartVersionEditor_ render in the top 28px; paint the " - " separator between them
        titleBox.removeFromTop(28);
        if (!headerDashBounds_.isEmpty()) {
            g.setColour(AppTheme::textMuted);
            g.setFont(juce::FontOptions(18.0f, juce::Font::bold));
            g.drawText("-", headerDashBounds_, juce::Justification::centred, false);
        }
    } else {
        std::string displayTitleLine;
        if (hasChartMetadata_) {
            const std::string baseT = !chartTitle_.empty() ? chartTitle_ : (titleStr.empty() ? "Chord Sheet" : titleStr);
            displayTitleLine = !chartVersion_.empty() ? (baseT + " - " + chartVersion_) : baseT;
        } else {
            displayTitleLine = titleStr.empty() ? "Chord Sheet" : titleStr;
        }
        g.setColour(AppTheme::textLight);
        g.setFont(juce::FontOptions(20.0f, juce::Font::bold));
        g.drawText(juce::String::fromUTF8(displayTitleLine.c_str()),
                   titleBox.removeFromTop(26), juce::Justification::centredLeft, true);
    }

    if (!versionErrorMsg_.empty() && hasChartMetadata_ && !printableMode_) {
        g.setColour(AppTheme::dangerRed.brighter(0.28f));
        g.setFont(juce::FontOptions(12.5f, juce::Font::bold));
        g.drawText(juce::String::fromUTF8(versionErrorMsg_.c_str()),
                   titleBox.removeFromTop(18), juce::Justification::centredLeft, true);
    } else if (!artistStr.empty()) {
        g.setColour(AppTheme::textMuted);
        g.setFont(juce::FontOptions(13.0f));
        g.drawText(juce::String::fromUTF8(artistStr.c_str()),
                   titleBox.removeFromTop(18), juce::Justification::centredLeft, true);
    }
}

void ChordSheetViewerComponent::resized() {
    auto area = getLocalBounds();
    if (showHeaderBar_) {
        area.removeFromTop(66); // Header painted in paint()
    }

    updateToolbarVisibility();
    layoutHeaderMetadataEditors();

    if (!editMode_) {
        auto toolbarTop = area.removeFromTop(38).reduced(10, 5);
        auto toolbarBot = area.removeFromTop(38).reduced(10, 5);

        // Row 1 (identical in Visual & Printable modes):
        // Transpose (-5..+6) + Reset | Text: A- A+ 2 Columns | Capo: 0-11
        keyLabel_.setBounds(toolbarTop.removeFromLeft(66));
        toolbarTop.removeFromLeft(3);
        keyCombo_.setBounds(toolbarTop.removeFromLeft(52));
        toolbarTop.removeFromLeft(3);
        transposeDownBtn_.setBounds(toolbarTop.removeFromLeft(26));
        toolbarTop.removeFromLeft(2);
        transposeUpBtn_.setBounds(toolbarTop.removeFromLeft(26));
        toolbarTop.removeFromLeft(3);
        resetKeyBtn_.setBounds(toolbarTop.removeFromLeft(48));
        toolbarTop.removeFromLeft(10);
        textSizeLabel_.setBounds(toolbarTop.removeFromLeft(34));
        toolbarTop.removeFromLeft(3);
        fontDownBtn_.setBounds(toolbarTop.removeFromLeft(36));
        toolbarTop.removeFromLeft(3);
        fontUpBtn_.setBounds(toolbarTop.removeFromLeft(36));
        toolbarTop.removeFromLeft(6);
        twoColToggle_.setBounds(toolbarTop.removeFromLeft(86));
        toolbarTop.removeFromLeft(10);
        capoLabel_.setBounds(toolbarTop.removeFromLeft(36));
        toolbarTop.removeFromLeft(3);
        capoCombo_.setBounds(toolbarTop.removeFromLeft(std::min(52, std::max(42, toolbarTop.getWidth()))));

        // Row 2: "Use Arrangement flow" tickbox + Printable/Visual Version toggle (+ Fit to 1 Page & Print/PDF in Printable mode)
        if (closeBtn_.isVisible()) {
            closeBtn_.setBounds(toolbarBot.removeFromRight(66));
            toolbarBot.removeFromRight(6);
        }
        if (reconvertBtn_.isVisible()) {
            reconvertBtn_.setBounds(toolbarBot.removeFromRight(90));
            toolbarBot.removeFromRight(6);
        }
        if (replaceBtn_.isVisible()) {
            replaceBtn_.setBounds(toolbarBot.removeFromRight(84));
            toolbarBot.removeFromRight(6);
        }

        const int printableToggleW = 124;
        const int fitW = 88;
        const int printPdfW = 96;
        const int editW = 58;
        useArrangementFlowToggle_.setBounds(toolbarBot.removeFromLeft(164));
        toolbarBot.removeFromLeft(10);

        printableBtn_.setBounds(toolbarBot.removeFromLeft(printableToggleW));
        if (printableMode_) {
            toolbarBot.removeFromLeft(6);
            fitOnePageBtn_.setBounds(toolbarBot.removeFromLeft(fitW));
            toolbarBot.removeFromLeft(6);
            printPdfBtn_.setBounds(toolbarBot.removeFromLeft(printPdfW));
            if (toolbarBot.getWidth() >= 64) {
                toolbarBot.removeFromLeft(6);
                printPageBadgeLabel_.setVisible(true);
                printPageBadgeLabel_.setBounds(toolbarBot.removeFromRight(std::min(78, toolbarBot.getWidth())));
            } else {
                printPageBadgeLabel_.setVisible(false);
                printPageBadgeLabel_.setBounds(0, 0, 0, 0);
            }
        } else if (editBtn_.isVisible()) {
            toolbarBot.removeFromLeft(6);
            editBtn_.setBounds(toolbarBot.removeFromLeft(editW));
        }

        viewport_.setBounds(area);
    } else if (visualEditMode_) {
        auto toolbar = area.removeFromTop(44).reduced(14, 7);
        cancelEditBtn_.setBounds(toolbar.removeFromRight(74));
        toolbar.removeFromRight(8);
        saveBtn_.setBounds(toolbar.removeFromRight(74));
        toolbar.removeFromRight(12);
        fontUpBtn_.setBounds(toolbar.removeFromRight(40));
        toolbar.removeFromRight(4);
        fontDownBtn_.setBounds(toolbar.removeFromRight(40));
        toolbar.removeFromRight(12);

        visualModeBtn_.setBounds(toolbar.removeFromLeft(66));
        toolbar.removeFromLeft(2);
        sourceModeBtn_.setBounds(toolbar.removeFromLeft(68));
        toolbar.removeFromLeft(14);
        addSectionBtn_.setBounds(toolbar.removeFromLeft(96));
        toolbar.removeFromLeft(8);
        reconvertBtn_.setBounds(toolbar.removeFromLeft(92));
        toolbar.removeFromLeft(8);
        undoBtn_.setBounds(toolbar.removeFromLeft(58));
        toolbar.removeFromLeft(4);
        redoBtn_.setBounds(toolbar.removeFromLeft(58));
        toolbar.removeFromLeft(10);
        editStatusLabel_.setBounds(toolbar);

        if (visualEditor_) {
            visualEditor_->setBounds(area);
        }
    } else {
        auto toolbar = area.removeFromTop(44).reduced(14, 7);
        cancelEditBtn_.setBounds(toolbar.removeFromRight(74));
        toolbar.removeFromRight(8);
        saveBtn_.setBounds(toolbar.removeFromRight(74));
        toolbar.removeFromRight(10);
        reconvertBtn_.setBounds(toolbar.removeFromRight(90));
        toolbar.removeFromRight(10);
        fontUpBtn_.setBounds(toolbar.removeFromRight(40));
        toolbar.removeFromRight(4);
        fontDownBtn_.setBounds(toolbar.removeFromRight(40));
        toolbar.removeFromRight(10);

        visualModeBtn_.setBounds(toolbar.removeFromLeft(66));
        toolbar.removeFromLeft(2);
        sourceModeBtn_.setBounds(toolbar.removeFromLeft(68));
        toolbar.removeFromLeft(12);

        auto placeSnippet = [&](juce::TextButton& btn, int w) {
            if (toolbar.getWidth() >= w) {
                btn.setBounds(toolbar.removeFromLeft(w));
                toolbar.removeFromLeft(4);
            } else {
                btn.setBounds(0, 0, 0, 0);
            }
        };
        placeSnippet(insertVerseBtn_, 64);
        placeSnippet(insertChorusBtn_, 72);
        placeSnippet(insertBridgeBtn_, 68);
        placeSnippet(insertPreChorusBtn_, 70);
        placeSnippet(insertIntroBtn_, 58);
        placeSnippet(insertOutroBtn_, 62);
        placeSnippet(insertGridBtn_, 58);
        placeSnippet(insertChordBtn_, 78);

        // Split body: left ChordPro source, right live formatted preview
        auto paneHeaders = area.removeFromTop(26);
        const int halfW = area.getWidth() / 2;

        auto leftHeader = paneHeaders.removeFromLeft(halfW).reduced(10, 2);
        editStatusLabel_.setBounds(leftHeader.removeFromRight(std::min(220, leftHeader.getWidth() / 2)));
        sourcePaneLabel_.setBounds(leftHeader);

        auto rightHeader = paneHeaders.reduced(10, 2);
        previewPaneLabel_.setBounds(rightHeader);

        auto leftPane = area.removeFromLeft(halfW);
        codeEditor_.setBounds(leftPane.reduced(8, 8));
        area.removeFromLeft(1); // divider line
        viewport_.setBounds(area);
    }

    if (!editMode_ || !visualEditMode_) {
        refreshCanvas();
    }
}

} // namespace tracks
