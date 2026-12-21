#include "VisualChordEditorComponent.h"
#include "ChordGridRenderer.h"
#include "../../Common/AppTheme.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <sstream>

namespace tracks {

namespace {

constexpr size_t kMaxUndoSnapshots = 60;

enum class RawLineKind {
    Blank,
    MetadataDirective,
    SectionHeader,
    BlockEndDirective,
    Comment,
    ChordGrid,
    LyricWithChords
};

RawLineKind classifyRawLine(const std::string& rawLine,
                            std::string& displayLabelOut,
                            ChordProBlockType& blockTypeOut) {
    displayLabelOut.clear();
    blockTypeOut = ChordProBlockType::Normal;

    const std::string trimmed = ChordProParser::trim(rawLine);
    if (trimmed.empty()) {
        return RawLineKind::Blank;
    }

    if (trimmed[0] == '#') {
        displayLabelOut = trimmed;
        return RawLineKind::Comment;
    }

    if (trimmed.front() == '{' && trimmed.back() == '}' && trimmed.size() >= 3) {
        const std::string inner = ChordProParser::trim(trimmed.substr(1, trimmed.size() - 2));
        std::string name;
        std::string value;
        const size_t colon = inner.find(':');
        if (colon != std::string::npos) {
            name = ChordProParser::toLower(ChordProParser::trim(inner.substr(0, colon)));
            value = ChordProParser::trim(inner.substr(colon + 1));
        } else {
            const size_t sp = inner.find(' ');
            if (sp != std::string::npos) {
                name = ChordProParser::toLower(ChordProParser::trim(inner.substr(0, sp)));
                value = ChordProParser::trim(inner.substr(sp + 1));
            } else {
                name = ChordProParser::toLower(inner);
            }
        }

        if (name == "title" || name == "t" || name == "subtitle" || name == "st" ||
            name == "artist" || name == "a" || name == "key" || name == "k" ||
            name == "tempo" || name == "bpm" || name == "time" || name == "capo" || name == "flow") {
            displayLabelOut = trimmed;
            return RawLineKind::MetadataDirective;
        }
        if (name == "start_of_chorus" || name == "soc" || name == "chorus") {
            blockTypeOut = ChordProBlockType::Chorus;
            displayLabelOut = value.empty() ? "Chorus" : value;
            return RawLineKind::SectionHeader;
        }
        if (name == "start_of_bridge" || name == "sob") {
            blockTypeOut = ChordProBlockType::Bridge;
            displayLabelOut = value.empty() ? "Bridge" : value;
            return RawLineKind::SectionHeader;
        }
        if (name == "start_of_verse" || name == "sov") {
            blockTypeOut = ChordProBlockType::Verse;
            displayLabelOut = value.empty() ? "Verse" : value;
            return RawLineKind::SectionHeader;
        }
        if (name == "comment" || name == "c" || name == "comment_bold" || name == "cb" ||
            name == "comment_box" || name == "section") {
            displayLabelOut = value.empty() ? trimmed : value;
            const std::string low = ChordProParser::toLower(displayLabelOut);
            if (low.find("chorus") != std::string::npos) blockTypeOut = ChordProBlockType::Chorus;
            else if (low.find("bridge") != std::string::npos) blockTypeOut = ChordProBlockType::Bridge;
            else if (low.find("verse") != std::string::npos) blockTypeOut = ChordProBlockType::Verse;
            return RawLineKind::SectionHeader;
        }
        if (name == "comment_italic" || name == "ci") {
            displayLabelOut = value.empty() ? trimmed : value;
            return RawLineKind::Comment;
        }
        if (name == "end_of_chorus" || name == "eoc" || name == "end_of_verse" || name == "eov" ||
            name == "end_of_bridge" || name == "eob" || name == "start_of_tab" || name == "sot" ||
            name == "end_of_tab" || name == "eot" || name == "start_of_grid" || name == "sog" ||
            name == "end_of_grid" || name == "eog") {
            displayLabelOut = trimmed;
            return RawLineKind::BlockEndDirective;
        }
        displayLabelOut = trimmed;
        return RawLineKind::MetadataDirective;
    }

    if (trimmed.find('[') == std::string::npos) {
        const std::string low = ChordProParser::toLower(trimmed);
        if (low.rfind("note:", 0) == 0 && trimmed.size() > 5) {
            displayLabelOut = trimmed;
            return RawLineKind::Comment;
        }
        if (trimmed.back() == ':' && trimmed.size() >= 2 && trimmed.size() <= 40) {
            std::string parsedHdr;
            ChordProBlockType inferred = ChordProBlockType::Normal;
            if (ChordProParser::tryParseBareSectionHeader(trimmed.substr(0, trimmed.size() - 1), parsedHdr, inferred)) {
                displayLabelOut = trimmed;
                blockTypeOut = inferred;
                return RawLineKind::SectionHeader;
            }
        }
    }

    return RawLineKind::LyricWithChords;
}

float measureStringAdvance(const juce::Font& font, const juce::String& text) {
    if (text.isEmpty()) return 0.0f;
    juce::GlyphArrangement ga;
    ga.addLineOfText(font, text, 0.0f, 0.0f);
    if (ga.getNumGlyphs() == 0) return 0.0f;
    return ga.getBoundingBox(0, -1, true).getRight();
}

float measureStringWidth(const juce::Font& font, const juce::String& text) {
    if (text.isEmpty()) return 0.0f;
    juce::GlyphArrangement ga;
    ga.addLineOfText(font, text, 0.0f, 0.0f);
    return ga.getBoundingBox(0, -1, true).getWidth();
}

juce::Colour sectionBadgeColour(const std::string& header, ChordProBlockType blockType) {
    if (blockType == ChordProBlockType::Chorus) return AppTheme::tabLiveAccent;
    if (blockType == ChordProBlockType::Bridge) return AppTheme::warningAmber;
    const std::string low = ChordProParser::toLower(header);
    if (low.find("chorus") != std::string::npos || low == "ch:") return AppTheme::tabLiveAccent;
    if (low.find("bridge") != std::string::npos || low == "br:") return AppTheme::warningAmber;
    return AppTheme::primaryBlue;
}

std::vector<size_t> utf8Boundaries(const std::string& s) {
    std::vector<size_t> boundaries;
    boundaries.reserve(s.size() + 1);
    size_t i = 0;
    while (i < s.size()) {
        boundaries.push_back(i);
        const unsigned char c = static_cast<unsigned char>(s[i]);
        size_t len = 1;
        if ((c & 0xE0) == 0xC0) len = 2;
        else if ((c & 0xF0) == 0xE0) len = 3;
        else if ((c & 0xF8) == 0xF0) len = 4;
        i = std::min(s.size(), i + len);
    }
    boundaries.push_back(s.size());
    return boundaries;
}

// Compute pixel X offset of every UTF-8 character boundary in `plainLyrics` relative to lyric start X = 0.
// Uses a single GlyphArrangement pass per line (O(N) instead of O(N^2) CoreText shaping calls).
std::vector<float> computeBoundaryPixelOffsets(const juce::Font& font,
                                               const std::string& plainLyrics,
                                               const std::vector<size_t>& boundaries) {
    std::vector<float> xs;
    xs.reserve(boundaries.size());
    xs.push_back(0.0f);
    if (boundaries.size() <= 1 || plainLyrics.empty()) {
        return xs;
    }

    const juce::String jStr = juce::String::fromUTF8(plainLyrics.c_str());
    juce::GlyphArrangement ga;
    ga.addLineOfText(font, jStr, 0.0f, 0.0f);

    const size_t expectedChars = boundaries.size() - 1;
    if (static_cast<size_t>(ga.getNumGlyphs()) == expectedChars) {
        float cursor = 0.0f;
        for (size_t i = 0; i < expectedChars; ++i) {
            const float right = ga.getGlyph(static_cast<int>(i)).getRight();
            cursor = std::max(cursor, right);
            xs.push_back(cursor);
        }
        return xs;
    }

    // Rare fallback (e.g. combining marks or multi-codepoint ligatures where glyph count != codepoint count)
    for (size_t i = 1; i < boundaries.size(); ++i) {
        const std::string prefix = plainLyrics.substr(0, boundaries[i]);
        xs.push_back(measureStringAdvance(font, juce::String::fromUTF8(prefix.c_str())));
    }
    return xs;
}

} // namespace

// ============================================================================
// PaletteBar: Key-based draggable chord pills + custom chord adder
// ============================================================================
class VisualChordEditorComponent::PaletteBar : public juce::Component,
                                               public juce::SettableTooltipClient {
public:
    explicit PaletteBar(VisualChordEditorComponent& owner) : owner_(owner) {
        setOpaque(true);

        customChordEditor_.setFont(juce::FontOptions(12.5f, juce::Font::bold));
        customChordEditor_.setColour(juce::TextEditor::backgroundColourId, AppTheme::bgInput);
        customChordEditor_.setColour(juce::TextEditor::textColourId, AppTheme::textLight);
        customChordEditor_.setColour(juce::TextEditor::outlineColourId, AppTheme::borderCol);
        customChordEditor_.setTextToShowWhenEmpty("Other...", AppTheme::textMuted.withAlpha(0.65f));
        customChordEditor_.onReturnKey = [this]() { commitCustomChord(); };
        addAndMakeVisible(customChordEditor_);

        addCustomBtn_.setWantsKeyboardFocus(false);
        addCustomBtn_.setColour(juce::TextButton::buttonColourId, AppTheme::primaryBlue.darker(0.20f));
        addCustomBtn_.setTooltip("Add a custom chord pill to the palette");
        addCustomBtn_.onClick = [this]() { commitCustomChord(); };
        addAndMakeVisible(addCustomBtn_);
    }

    void refreshChords(const std::string& keyName,
                       const std::vector<std::string>& chords,
                       size_t keyDefaultCount) {
        keyName_ = keyName;
        chords_ = chords;
        keyDefaultCount_ = keyDefaultCount;
        layoutPills();
        repaint();
    }

    int getPreferredHeight(int availableWidth) const {
        if (availableWidth <= 320 || chords_.empty()) return 44;
        // Reserve right side for [|] [/] bar-symbol pills + divider + [Other...] [+]
        const float maxX = static_cast<float>(availableWidth - 204);
        const juce::Font pillFont { juce::FontOptions(12.5f, juce::Font::bold) };
        float x = 122.0f;
        int rows = 1;
        for (const auto& ch : chords_) {
            const float w = std::max(34.0f, std::ceil(measureStringWidth(pillFont, juce::String::fromUTF8(ch.c_str()))) + 16.0f);
            if (x > 122.0f && x + w > maxX) {
                ++rows;
                x = 122.0f;
            }
            x += w + 6.0f;
        }
        return std::min(140, 18 + rows * 26 + (rows - 1) * 6);
    }

    void paint(juce::Graphics& g) override {
        g.fillAll(juce::Colour(0xFF161A24));
        g.setColour(AppTheme::borderCol);
        g.drawHorizontalLine(getHeight() - 1, 0.0f, static_cast<float>(getWidth()));

        g.setColour(AppTheme::textMuted);
        g.setFont(juce::FontOptions(11.0f, juce::Font::bold));
        const juce::String lbl = "KEY " + juce::String::fromUTF8(keyName_.c_str()).toUpperCase() + " CHORDS:";
        g.drawText(lbl, 12, 9, 108, 26, juce::Justification::centredLeft, true);

        const juce::Font pillFont { juce::FontOptions(12.5f, juce::Font::bold) };
        g.setFont(pillFont);
        for (size_t i = 0; i < pillRects_.size() && i < chords_.size(); ++i) {
            const auto& r = pillRects_[i];
            const bool hovered = (static_cast<int>(i) == hoveredPill_);
            const bool isPrimary = (i < 6);
            const bool isSongOrCustom = (i >= keyDefaultCount_);

            juce::Colour base = isSongOrCustom
                ? AppTheme::accentGreen
                : (isPrimary ? AppTheme::primaryBlue : AppTheme::tabLiveAccent);
            g.setColour(base.withAlpha(hovered ? 0.34f : 0.18f));
            g.fillRoundedRectangle(r, 5.0f);
            g.setColour(base.withAlpha(hovered ? 0.95f : 0.60f));
            g.drawRoundedRectangle(r, 5.0f, hovered ? 1.5f : 1.0f);
            g.setColour(hovered ? juce::Colours::white : base.brighter(0.60f));
            g.drawText(juce::String::fromUTF8(chords_[i].c_str()), r.toNearestInt(), juce::Justification::centred, false);
        }

        // Subtle divider before draggable "|" and "/" bar/rhythm pills
        if (!barSymbolRects_[0].isEmpty()) {
            const float divX = barSymbolRects_[0].getX() - 8.0f;
            g.setColour(AppTheme::borderCol.withAlpha(0.70f));
            g.drawLine(divX, 9.0f, divX, 35.0f, 1.0f);

            const float rightDivX = barSymbolRects_[1].getRight() + 8.0f;
            g.drawLine(rightDivX, 9.0f, rightDivX, 35.0f, 1.0f);
        }

        // Draggable "|" (bar line) and "/" (beat slash) pills
        const juce::Font symFont { juce::FontOptions(14.0f, juce::Font::bold) };
        g.setFont(symFont);
        for (size_t i = 0; i < barSymbolRects_.size(); ++i) {
            const auto& r = barSymbolRects_[i];
            if (r.isEmpty()) continue;
            const bool hovered = (static_cast<int>(i) == hoveredBarSymbol_);
            const juce::Colour base = AppTheme::warningAmber;
            g.setColour(base.withAlpha(hovered ? 0.34f : 0.16f));
            g.fillRoundedRectangle(r, 5.0f);
            g.setColour(base.withAlpha(hovered ? 0.95f : 0.62f));
            g.drawRoundedRectangle(r, 5.0f, hovered ? 1.5f : 1.0f);
            g.setColour(hovered ? juce::Colours::white : base.brighter(0.55f));
            g.drawText(juce::String::fromUTF8(barSymbolLabels_[i].c_str()), r.toNearestInt(), juce::Justification::centred, false);
        }
    }

    void resized() override {
        auto topRow = getLocalBounds().removeFromTop(44).reduced(10, 8);
        addCustomBtn_.setBounds(topRow.removeFromRight(28));
        topRow.removeFromRight(4);
        customChordEditor_.setBounds(topRow.removeFromRight(76));
        topRow.removeFromRight(15); // divider + breathing room
        auto slashBox = topRow.removeFromRight(28);
        topRow.removeFromRight(5);
        auto barBox = topRow.removeFromRight(28);
        barSymbolRects_[0] = barBox.toFloat().withHeight(26.0f).withY(9.0f);
        barSymbolRects_[1] = slashBox.toFloat().withHeight(26.0f).withY(9.0f);
        layoutPills();
    }

    void mouseMove(const juce::MouseEvent& e) override {
        const int hit = hitTestPill(e.position);
        const int barHit = (hit < 0) ? hitTestBarSymbol(e.position) : -1;
        if (hit != hoveredPill_ || barHit != hoveredBarSymbol_) {
            hoveredPill_ = hit;
            hoveredBarSymbol_ = barHit;
            const bool anyHit = (hit >= 0 || barHit >= 0);
            setMouseCursor(anyHit ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
            if (barHit == 0) {
                setTooltip("Drag onto any line to insert a bar line |");
            } else if (barHit == 1) {
                setTooltip("Drag onto any line to insert a beat slash /");
            } else {
                setTooltip("");
            }
            repaint();
        }
    }

    void mouseExit(const juce::MouseEvent&) override {
        if (hoveredPill_ >= 0 || hoveredBarSymbol_ >= 0) {
            hoveredPill_ = -1;
            hoveredBarSymbol_ = -1;
            setMouseCursor(juce::MouseCursor::NormalCursor);
            setTooltip("");
            repaint();
        }
    }

    void mouseDown(const juce::MouseEvent& e) override {
        if (e.mods.isPopupMenu()) return;
        const int hit = hitTestPill(e.position);
        pressedPill_ = hit;
        pressedBarSymbol_ = -1;
        if (hit >= 0 && hit < static_cast<int>(chords_.size())) {
            const auto ptInOwner = owner_.getLocalPoint(this, e.position);
            owner_.beginDragFromPalette(chords_[static_cast<size_t>(hit)], ptInOwner, false);
            setMouseCursor(juce::MouseCursor::DraggingHandCursor);
            return;
        }
        const int barHit = hitTestBarSymbol(e.position);
        if (barHit >= 0 && barHit < static_cast<int>(barSymbolLabels_.size())) {
            pressedBarSymbol_ = barHit;
            const auto ptInOwner = owner_.getLocalPoint(this, e.position);
            owner_.beginDragFromPalette(barSymbolLabels_[static_cast<size_t>(barHit)], ptInOwner, true);
            setMouseCursor(juce::MouseCursor::DraggingHandCursor);
        }
    }

    void mouseDrag(const juce::MouseEvent& e) override {
        if (pressedPill_ >= 0 || pressedBarSymbol_ >= 0) {
            const auto ptInOwner = owner_.getLocalPoint(this, e.position);
            owner_.updateDragPosition(ptInOwner);
        }
    }

    void mouseUp(const juce::MouseEvent& e) override {
        if (pressedPill_ >= 0 || pressedBarSymbol_ >= 0) {
            const auto ptInOwner = owner_.getLocalPoint(this, e.position);
            owner_.endDrag(ptInOwner);
            pressedPill_ = -1;
            pressedBarSymbol_ = -1;
            setMouseCursor(juce::MouseCursor::NormalCursor);
        }
    }

private:
    VisualChordEditorComponent& owner_;
    std::string keyName_ = "C";
    std::vector<std::string> chords_;
    size_t keyDefaultCount_ = 0;
    std::vector<juce::Rectangle<float>> pillRects_;
    std::array<std::string, 2> barSymbolLabels_ = { "|", "/" };
    std::array<juce::Rectangle<float>, 2> barSymbolRects_;
    int hoveredPill_ = -1;
    int pressedPill_ = -1;
    int hoveredBarSymbol_ = -1;
    int pressedBarSymbol_ = -1;

    juce::TextEditor customChordEditor_;
    juce::TextButton addCustomBtn_{"+"};

    void commitCustomChord() {
        const std::string c = ChordProParser::trim(customChordEditor_.getText().toStdString());
        if (!c.empty()) {
            owner_.addCustomChordToPalette(c);
            customChordEditor_.setText("", false);
        }
    }

    void layoutPills() {
        pillRects_.clear();
        const float rightLimit = !barSymbolRects_[0].isEmpty()
            ? (barSymbolRects_[0].getX() - 16.0f)
            : static_cast<float>(customChordEditor_.getX() - 10);
        const float maxX = std::max(180.0f, rightLimit);
        const juce::Font pillFont { juce::FontOptions(12.5f, juce::Font::bold) };
        float x = 122.0f;
        float y = 9.0f;
        const float pillH = 26.0f;
        const float rowGap = 6.0f;

        for (const auto& ch : chords_) {
            const float w = std::max(34.0f, std::ceil(measureStringWidth(pillFont, juce::String::fromUTF8(ch.c_str()))) + 16.0f);
            if (x > 122.0f && x + w > maxX) {
                x = 122.0f;
                y += pillH + rowGap;
                if (y + pillH > static_cast<float>(getHeight()) - 2.0f) break;
            }
            pillRects_.emplace_back(x, y, w, pillH);
            x += w + 6.0f;
        }
    }

    int hitTestPill(juce::Point<float> pt) const {
        for (size_t i = 0; i < pillRects_.size(); ++i) {
            if (pillRects_[i].contains(pt)) return static_cast<int>(i);
        }
        return -1;
    }

    int hitTestBarSymbol(juce::Point<float> pt) const {
        for (size_t i = 0; i < barSymbolRects_.size(); ++i) {
            if (barSymbolRects_[i].contains(pt)) return static_cast<int>(i);
        }
        return -1;
    }
};

// ============================================================================
// VisualCanvas: 1-to-1 raw lines rendered as chords-over-lyrics with snap & inline edits
// ============================================================================
class VisualChordEditorComponent::VisualCanvas : public juce::Component {
public:
    struct ChordHit {
        int lineIdx = -1;
        int anchorIdx = -1;
        std::string chord;
        juce::Rectangle<float> rect;
        float textX = 0.0f;
    };

    struct SymbolHit {
        int lineIdx = -1;
        size_t bytePos = 0;
        std::string symbol;
        juce::Rectangle<float> rect;
    };

    struct SnapSlot {
        size_t bytePos = 0;
        float x = 0.0f;
        bool placeAfterAnchors = false;
    };

    struct VisualRow {
        int lineIdx = 0;
        RawLineKind kind = RawLineKind::Blank;
        ChordProBlockType blockType = ChordProBlockType::Normal;
        std::string displayLabel;
        std::string plainLyrics;
        std::string displayLyrics;
        bool hasRealLyrics = false;
        std::vector<ChordProParser::InlineChordAnchor> anchors;
        std::vector<ChordHit> chordHits;
        std::vector<SymbolHit> symbolHits;
        std::vector<SnapSlot> snapSlots;
        ChordProParser::ParsedGridRow gridRow;
        int gridAlignedBars = 4;

        float topY = 0.0f;
        float height = 0.0f;
        float chordTopY = 0.0f;
        float lyricTopY = 0.0f;
        float lyricHeight = 0.0f;
        float contentX = 48.0f;
    };

    class InlineEditorField : public juce::TextEditor {
    public:
        std::function<bool(const juce::KeyPress&)> onSpecialKey;
        bool keyPressed(const juce::KeyPress& key) override {
            if (onSpecialKey && onSpecialKey(key)) return true;
            return juce::TextEditor::keyPressed(key);
        }
    };

    explicit VisualCanvas(VisualChordEditorComponent& owner) : owner_(owner) {
        setOpaque(true);

        inlineLineEditor_.setColour(juce::TextEditor::backgroundColourId, juce::Colour(0xFF0E121C));
        inlineLineEditor_.setColour(juce::TextEditor::textColourId, juce::Colours::white);
        inlineLineEditor_.setColour(juce::TextEditor::outlineColourId, AppTheme::primaryBlue);
        inlineLineEditor_.onFocusLost = [this]() { commitLineEdit(false); };
        inlineLineEditor_.onSpecialKey = [this](const juce::KeyPress& key) -> bool {
            if (key == juce::KeyPress::returnKey) {
                const int editedLine = editingLineIdx_;
                commitLineEdit(false);
                if (editedLine >= 0) {
                    const int newIdx = editedLine + 1;
                    owner_.insertBlankLineAt(newIdx);
                    beginLineEdit(newIdx);
                }
                return true;
            }
            if (key == juce::KeyPress::escapeKey) {
                commitLineEdit(false);
                return true;
            }
            if (key == juce::KeyPress::backspaceKey && inlineLineEditor_.getText().isEmpty() && editingLineIdx_ >= 0) {
                const int idx = editingLineIdx_;
                cancelAllInlineEdits();
                if (owner_.rawLines_.size() > 1) {
                    owner_.deleteLineAt(idx);
                    if (idx > 0) beginLineEdit(idx - 1);
                }
                return true;
            }
            return false;
        };
        addChildComponent(inlineLineEditor_);

        inlineChordEditor_.setJustification(juce::Justification::centred);
        inlineChordEditor_.setColour(juce::TextEditor::backgroundColourId, juce::Colour(0xFF0E121C));
        inlineChordEditor_.setColour(juce::TextEditor::textColourId, juce::Colour(0xFF93C5FD));
        inlineChordEditor_.setColour(juce::TextEditor::outlineColourId, AppTheme::primaryBlue);
        inlineChordEditor_.onFocusLost = [this]() { commitChordEdit(); };
        inlineChordEditor_.onSpecialKey = [this](const juce::KeyPress& key) -> bool {
            if (key == juce::KeyPress::returnKey) {
                commitChordEdit();
                return true;
            }
            if (key == juce::KeyPress::escapeKey) {
                cancelAllInlineEdits();
                return true;
            }
            return false;
        };
        addChildComponent(inlineChordEditor_);
    }

    void flushInlineEdits() {
        if (editingLineIdx_ >= 0) commitLineEdit(false);
        if (editingChordLineIdx_ >= 0) commitChordEdit();
    }

    void cancelAllInlineEdits() {
        editingLineIdx_ = -1;
        editingChordLineIdx_ = -1;
        editingChordAnchorIdx_ = -1;
        inlineLineEditor_.setVisible(false);
        inlineChordEditor_.setVisible(false);
        repaint();
    }

    void rebuildLayout(int viewportWidth, float fontSize) {
        fontSize_ = fontSize;
        lyricFont_ = juce::Font(juce::FontOptions(fontSize_));
        chordFont_ = juce::Font(juce::FontOptions(std::max(11.5f, fontSize_ - 0.5f), juce::Font::bold));
        headerFont_ = juce::Font(juce::FontOptions(std::max(11.5f, fontSize_ - 2.0f), juce::Font::bold));
        commentFont_ = juce::Font(juce::FontOptions(std::max(11.5f, fontSize_ - 2.0f), juce::Font::italic));
        metaFont_ = juce::Font(juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), 12.0f, juce::Font::plain));

        const float chordLaneH = chordFont_.getHeight() + 8.0f;
        const float lyricLaneH = lyricFont_.getHeight() + 5.0f;
        const float chordGap = std::max(8.0f, chordFont_.getHeight() * 0.55f);
        const float padLeft = 48.0f;
        const float padTop = 14.0f;
        float y = padTop;
        float maxContentRight = static_cast<float>(std::max(360, viewportWidth));

        rows_.clear();
        rows_.reserve(owner_.rawLines_.size());

        bool inGridBlock = false;
        for (size_t i = 0; i < owner_.rawLines_.size(); ++i) {
            VisualRow row;
            row.lineIdx = static_cast<int>(i);
            row.contentX = padLeft;
            row.topY = y;
            row.kind = classifyRawLine(owner_.rawLines_[i], row.displayLabel, row.blockType);

            const std::string lowRaw = ChordProParser::toLower(ChordProParser::trim(owner_.rawLines_[i]));
            if (row.kind == RawLineKind::BlockEndDirective) {
                if (lowRaw.rfind("{sog", 0) == 0 || lowRaw.rfind("{start_of_grid", 0) == 0) {
                    inGridBlock = true;
                } else if (lowRaw.rfind("{eog", 0) == 0 || lowRaw.rfind("{end_of_grid", 0) == 0) {
                    inGridBlock = false;
                }
            } else if (inGridBlock && row.kind == RawLineKind::LyricWithChords) {
                std::vector<ChordProGridToken> gridToks;
                if (ChordProParser::parseGridLineTokens(owner_.rawLines_[i], false, gridToks) && !gridToks.empty()) {
                    row.kind = RawLineKind::ChordGrid;
                    row.gridRow = ChordProParser::groupGridTokensIntoMeasures(gridToks);
                }
            }

            switch (row.kind) {
                case RawLineKind::Blank: {
                    row.height = 24.0f;
                    row.chordTopY = y + 2.0f;
                    row.lyricTopY = y + 2.0f;
                    row.lyricHeight = 20.0f;
                    row.snapSlots.push_back({ 0, padLeft });
                    break;
                }
                case RawLineKind::MetadataDirective: {
                    row.height = 24.0f;
                    row.lyricTopY = y + 2.0f;
                    row.lyricHeight = 20.0f;
                    break;
                }
                case RawLineKind::BlockEndDirective: {
                    row.height = 22.0f;
                    row.lyricTopY = y + 2.0f;
                    row.lyricHeight = 18.0f;
                    break;
                }
                case RawLineKind::Comment: {
                    row.height = commentFont_.getHeight() + 10.0f;
                    row.lyricTopY = y + 4.0f;
                    row.lyricHeight = commentFont_.getHeight() + 4.0f;
                    break;
                }
                case RawLineKind::SectionHeader: {
                    row.height = headerFont_.getHeight() + 16.0f;
                    row.lyricTopY = y + 4.0f;
                    row.lyricHeight = headerFont_.getHeight() + 10.0f;
                    break;
                }
                case RawLineKind::ChordGrid: {
                    row.height = std::max(32.0f, chordFont_.getHeight() + 16.0f);
                    row.chordTopY = y + 2.0f;
                    row.lyricTopY = y + 4.0f;
                    row.lyricHeight = row.height - 8.0f;
                    break;
                }
                case RawLineKind::LyricWithChords: {
                    const auto parsed = ChordProParser::parseInlineChordLine(owner_.rawLines_[i]);
                    row.plainLyrics = parsed.plainLyrics;
                    row.anchors = parsed.anchors;

                    const auto boundaries = utf8Boundaries(row.plainLyrics);
                    const auto boundaryXs = computeBoundaryPixelOffsets(lyricFont_, row.plainLyrics, boundaries);

                    // Find standalone "|" and "/" symbols in plainLyrics to promote onto the chord lane
                    // (never touching slash chords like D/F# or lyric words like "and/or")
                    std::vector<size_t> promotedSymPositions;
                    row.displayLyrics = row.plainLyrics;
                    for (size_t b = 0; b + 1 < boundaries.size(); ++b) {
                        const size_t bp = boundaries[b];
                        const size_t nextBp = boundaries[b + 1];
                        if (nextBp != bp + 1) continue;
                        const char ch = row.plainLyrics[bp];
                        bool promote = (ch == '|');
                        if (ch == '/') {
                            const bool prevOk = (bp == 0 || std::isspace(static_cast<unsigned char>(row.plainLyrics[bp - 1])) ||
                                                 row.plainLyrics[bp - 1] == '|');
                            const bool nextOk = (bp + 1 >= row.plainLyrics.size() ||
                                                 std::isspace(static_cast<unsigned char>(row.plainLyrics[bp + 1])) ||
                                                 row.plainLyrics[bp + 1] == '|');
                            promote = (prevOk && nextOk);
                        }
                        if (promote) {
                            promotedSymPositions.push_back(bp);
                            row.displayLyrics[bp] = ' '; // Mask out underneath so it renders only on the chord lane
                        }
                    }

                    row.hasRealLyrics = !ChordProParser::trim(row.displayLyrics).empty();

                    // Build unified left-to-right chord-lane item list (chords + promoted "|" and "/" pills)
                    struct LaneItem {
                        size_t bytePos = 0;
                        bool isSymbol = false; // false = chord anchor (comes BEFORE char at bytePos), true = symbol
                        int anchorIdx = -1;
                        std::string text;
                    };
                    std::vector<LaneItem> laneItems;
                    laneItems.reserve(row.anchors.size() + promotedSymPositions.size());
                    for (size_t ai = 0; ai < row.anchors.size(); ++ai) {
                        laneItems.push_back({ row.anchors[ai].bytePos, false, static_cast<int>(ai), row.anchors[ai].chord });
                    }
                    for (size_t bp : promotedSymPositions) {
                        laneItems.push_back({ bp, true, -1, std::string(1, row.plainLyrics[bp]) });
                    }
                    std::stable_sort(laneItems.begin(), laneItems.end(), [](const LaneItem& a, const LaneItem& b) {
                        if (a.bytePos != b.bytePos) return a.bytePos < b.bytePos;
                        return !a.isSymbol && b.isSymbol;
                    });

                    if (!row.hasRealLyrics) {
                        // Pure chord + bar/slash rhythm line: single compact chord lane with snap slots around every pill
                        row.chordTopY = y + 3.0f;
                        row.lyricTopY = y + 3.0f;
                        row.lyricHeight = chordLaneH;
                        row.height = chordLaneH + 8.0f;

                        float cx = padLeft;
                        row.snapSlots.push_back({ 0, cx, false });
                        const float itemGap = 7.0f;
                        for (const auto& item : laneItems) {
                            if (item.isSymbol) {
                                const float pillW = 22.0f;
                                row.symbolHits.push_back({
                                    row.lineIdx,
                                    item.bytePos,
                                    item.text,
                                    juce::Rectangle<float>(cx - 2.0f, row.chordTopY, pillW, chordLaneH - 2.0f)
                                });
                                cx += pillW + itemGap;
                                size_t afterPos = std::min(row.plainLyrics.size(), item.bytePos + 1);
                                if (afterPos < row.plainLyrics.size() && row.plainLyrics[afterPos] == ' ') {
                                    ++afterPos;
                                }
                                row.snapSlots.push_back({ afterPos, cx, false });
                            } else {
                                const float cw = std::max(24.0f, measureStringWidth(chordFont_, juce::String::fromUTF8(item.text.c_str())));
                                const float pillW = cw + 12.0f;
                                row.chordHits.push_back({
                                    row.lineIdx,
                                    item.anchorIdx,
                                    item.text,
                                    juce::Rectangle<float>(cx - 4.0f, row.chordTopY, pillW, chordLaneH - 2.0f),
                                    cx + 2.0f
                                });
                                cx += pillW + itemGap;
                                row.snapSlots.push_back({ item.bytePos, cx, true });
                            }
                        }
                        maxContentRight = std::max(maxContentRight, cx + 60.0f);
                    } else {
                        // Lyric line with chords + optional promoted "|" / "/" pills aligned on the chord lane above
                        row.chordTopY = y + 2.0f;
                        row.lyricTopY = y + chordLaneH;
                        row.lyricHeight = lyricLaneH;
                        row.height = chordLaneH + lyricLaneH + 6.0f;

                        for (size_t b = 0; b < boundaries.size(); ++b) {
                            row.snapSlots.push_back({ boundaries[b], padLeft + boundaryXs[b], false });
                        }
                        const float lyricEndX = padLeft + (boundaryXs.empty() ? 0.0f : boundaryXs.back());
                        float chordCursorRight = padLeft;

                        for (const auto& item : laneItems) {
                            float targetX = lyricEndX;
                            for (size_t b = 0; b < boundaries.size(); ++b) {
                                if (boundaries[b] >= item.bytePos) {
                                    targetX = padLeft + boundaryXs[b];
                                    break;
                                }
                            }
                            const float drawX = std::max(targetX, chordCursorRight);
                            if (item.isSymbol) {
                                const float pillW = 20.0f;
                                row.symbolHits.push_back({
                                    row.lineIdx,
                                    item.bytePos,
                                    item.text,
                                    juce::Rectangle<float>(drawX - 2.0f, row.chordTopY, pillW, chordLaneH - 2.0f)
                                });
                                chordCursorRight = drawX + pillW + 4.0f;
                            } else {
                                const float cw = std::max(18.0f, measureStringWidth(chordFont_, juce::String::fromUTF8(item.text.c_str())));
                                const float pillW = cw + 10.0f;
                                row.chordHits.push_back({
                                    row.lineIdx,
                                    item.anchorIdx,
                                    item.text,
                                    juce::Rectangle<float>(drawX - 4.0f, row.chordTopY, pillW, chordLaneH - 2.0f),
                                    drawX + 1.0f
                                });
                                chordCursorRight = drawX + pillW + 4.0f;
                            }
                        }

                        if (chordCursorRight > lyricEndX + 8.0f) {
                            row.snapSlots.push_back({ row.plainLyrics.size(), chordCursorRight, true });
                        }
                        maxContentRight = std::max(maxContentRight, std::max(lyricEndX, chordCursorRight) + 60.0f);
                    }
                    (void)chordGap;
                    break;
                }
            }

            y += row.height;
            rows_.push_back(std::move(row));
        }

        // Align bar counts and build droppable token snap slots across contiguous ChordGrid rows
        for (size_t r = 0; r < rows_.size();) {
            if (rows_[r].kind != RawLineKind::ChordGrid) {
                ++r;
                continue;
            }
            size_t runEnd = r;
            int maxBars = 1;
            while (runEnd < rows_.size() && rows_[runEnd].kind == RawLineKind::ChordGrid) {
                maxBars = std::max(maxBars, static_cast<int>(rows_[runEnd].gridRow.bars.size()));
                ++runEnd;
            }
            for (size_t k = r; k < runEnd; ++k) {
                rows_[k].gridAlignedBars = maxBars;
                std::vector<ChordProGridToken> toks;
                ChordProParser::parseGridLineTokens(owner_.rawLines_[static_cast<size_t>(rows_[k].lineIdx)], false, toks);
                const float gridMaxW = std::max(260.0f, maxContentRight - rows_[k].contentX - 24.0f);
                const int slotsCount = std::max(1, maxBars);
                const float barW = std::clamp((gridMaxW - 6.0f) / static_cast<float>(slotsCount), 64.0f, 220.0f);
                const float totalW = barW * static_cast<float>(std::max<size_t>(1, rows_[k].gridRow.bars.size()));
                rows_[k].snapSlots.clear();
                const size_t nToks = toks.size();
                for (size_t t = 0; t <= nToks; ++t) {
                    const float frac = (nToks > 0) ? (static_cast<float>(t) / static_cast<float>(nToks)) : 0.0f;
                    rows_[k].snapSlots.push_back({ t, rows_[k].contentX + frac * totalW, false });
                }
            }
            r = runEnd;
        }

        const int contentW = std::max(viewportWidth, static_cast<int>(std::ceil(maxContentRight)));
        const int contentH = std::max(300, static_cast<int>(std::ceil(y + 96.0f)));
        setSize(contentW, contentH);
        repositionActiveInlineEditors();
        repaint();
    }

    // Finds the exact snapped character boundary (or grid token slot) on any droppable line.
    bool computeSnapTarget(juce::Point<float> ptInCanvas,
                           int& outLineIdx,
                           size_t& outBytePos,
                           bool& outPlaceAfterAnchors,
                           float& outSnapX,
                           float& outChordY,
                           float& outLyricTopY,
                           float& outLyricBottomY) const {
        for (const auto& row : rows_) {
            if (row.kind != RawLineKind::LyricWithChords &&
                row.kind != RawLineKind::Blank &&
                row.kind != RawLineKind::ChordGrid) {
                continue;
            }
            if (ptInCanvas.y >= row.topY - 4.0f && ptInCanvas.y <= row.topY + row.height + 4.0f) {
                if (row.snapSlots.empty()) return false;
                size_t bestIdx = 0;
                float bestDist = std::abs(ptInCanvas.x - row.snapSlots[0].x);
                for (size_t s = 1; s < row.snapSlots.size(); ++s) {
                    const float d = std::abs(ptInCanvas.x - row.snapSlots[s].x);
                    if (d < bestDist) {
                        bestDist = d;
                        bestIdx = s;
                    }
                }
                outLineIdx = row.lineIdx;
                outBytePos = row.snapSlots[bestIdx].bytePos;
                outPlaceAfterAnchors = row.snapSlots[bestIdx].placeAfterAnchors;
                outSnapX = row.snapSlots[bestIdx].x;
                outChordY = row.chordTopY;
                outLyricTopY = row.lyricTopY;
                outLyricBottomY = row.lyricTopY + row.lyricHeight;
                return true;
            }
        }
        return false;
    }

    void paint(juce::Graphics& g) override {
        g.fillAll(juce::Colour(0xFF141720));

        // Subtle left gutter for line numbers
        g.setColour(juce::Colour(0xFF10131B));
        g.fillRect(0, 0, 38, getHeight());
        g.setColour(AppTheme::borderCol.withAlpha(0.45f));
        g.drawVerticalLine(38, 0.0f, static_cast<float>(getHeight()));

        const auto clip = g.getClipBounds();
        const float clipTop = static_cast<float>(clip.getY()) - 40.0f;
        const float clipBot = static_cast<float>(clip.getBottom()) + 40.0f;

        for (const auto& row : rows_) {
            if (row.topY + row.height < clipTop || row.topY > clipBot) continue;

            const bool isSelected = (row.lineIdx == owner_.selectedLineIdx_);
            const bool isHovered = (row.lineIdx == hoveredLineIdx_ && !owner_.drag_.active);
            const bool isDropRow = (owner_.drag_.active && owner_.drag_.hasSnapTarget &&
                                    owner_.drag_.targetLineIdx == row.lineIdx);

            if (isDropRow) {
                g.setColour(juce::Colour(0xFF38BDF8).withAlpha(0.10f));
                g.fillRect(39.0f, row.topY, static_cast<float>(getWidth() - 39), row.height);
            } else if (isSelected) {
                g.setColour(AppTheme::primaryBlue.withAlpha(0.08f));
                g.fillRect(39.0f, row.topY, static_cast<float>(getWidth() - 39), row.height);
            } else if (isHovered) {
                g.setColour(juce::Colours::white.withAlpha(0.03f));
                g.fillRect(39.0f, row.topY, static_cast<float>(getWidth() - 39), row.height);
            }

            // Line number in gutter
            g.setFont(juce::FontOptions(10.0f));
            g.setColour(isSelected ? AppTheme::primaryBlue.brighter(0.3f) : AppTheme::textMuted.withAlpha(0.42f));
            g.drawText(juce::String(row.lineIdx + 1), 2, static_cast<int>(row.lyricTopY),
                       32, static_cast<int>(std::max(16.0f, row.lyricHeight)),
                       juce::Justification::centredRight, false);

            // Skip drawing text of the line currently being edited inline (editor sits on top)
            if (row.lineIdx == editingLineIdx_) {
                continue;
            }

            switch (row.kind) {
                case RawLineKind::Blank: {
                    if (isHovered || isDropRow) {
                        g.setFont(juce::FontOptions(11.0f, juce::Font::italic));
                        g.setColour(AppTheme::textMuted.withAlpha(0.45f));
                        g.drawText(isDropRow ? "Drop chord here" : "Double-click to type lyrics, or drop a chord here",
                                   static_cast<int>(row.contentX), static_cast<int>(row.topY),
                                   getWidth() - 60, static_cast<int>(row.height),
                                   juce::Justification::centredLeft, true);
                    }
                    break;
                }
                case RawLineKind::MetadataDirective: {
                    g.setFont(metaFont_);
                    g.setColour(AppTheme::textMuted.withAlpha(0.75f));
                    g.drawText(juce::String::fromUTF8(row.displayLabel.c_str()),
                               static_cast<int>(row.contentX), static_cast<int>(row.topY),
                               getWidth() - 60, static_cast<int>(row.height),
                               juce::Justification::centredLeft, true);
                    break;
                }
                case RawLineKind::BlockEndDirective: {
                    g.setFont(metaFont_);
                    g.setColour(AppTheme::textMuted.withAlpha(0.45f));
                    g.drawText(juce::String::fromUTF8(row.displayLabel.c_str()),
                               static_cast<int>(row.contentX), static_cast<int>(row.topY),
                               getWidth() - 60, static_cast<int>(row.height),
                               juce::Justification::centredLeft, true);
                    break;
                }
                case RawLineKind::Comment: {
                    g.setFont(commentFont_);
                    g.setColour(AppTheme::textMuted.brighter(0.15f));
                    g.drawText(juce::String::fromUTF8(row.displayLabel.c_str()),
                               static_cast<int>(row.contentX), static_cast<int>(row.topY),
                               getWidth() - 60, static_cast<int>(row.height),
                               juce::Justification::centredLeft, true);
                    break;
                }
                case RawLineKind::SectionHeader: {
                    const juce::Colour accent = sectionBadgeColour(row.displayLabel, row.blockType);
                    const juce::String label = juce::String::fromUTF8(row.displayLabel.c_str());
                    const float pillW = std::max(70.0f, std::ceil(measureStringWidth(headerFont_, label)) + 20.0f);
                    juce::Rectangle<float> pill(row.contentX, row.topY + 4.0f, pillW, row.height - 8.0f);
                    g.setColour(accent.withAlpha(0.20f));
                    g.fillRoundedRectangle(pill, 5.0f);
                    g.setColour(accent.withAlpha(0.70f));
                    g.drawRoundedRectangle(pill, 5.0f, 1.0f);
                    g.setColour(accent.brighter(0.55f));
                    g.setFont(headerFont_);
                    g.drawText(label, pill.toNearestInt(), juce::Justification::centred, true);
                    break;
                }
                case RawLineKind::ChordGrid: {
                    const float gridMaxW = std::max(260.0f, static_cast<float>(getWidth()) - row.contentX - 24.0f);
                    ChordGridRenderer::drawChordGridRow(
                        g, row.gridRow, row.gridAlignedBars,
                        row.contentX, row.topY, gridMaxW, row.height - 4.0f,
                        chordFont_, 0, false, 1.0f);
                    break;
                }
                case RawLineKind::LyricWithChords: {
                    // Draw draggable chord pills above the lyrics
                    g.setFont(chordFont_);
                    const float chordBaseline = row.chordTopY + chordFont_.getAscent() + 2.0f;
                    for (const auto& ch : row.chordHits) {
                        if (ch.lineIdx == editingChordLineIdx_ && ch.anchorIdx == editingChordAnchorIdx_) {
                            continue;
                        }
                        const bool isBeingDragged = (owner_.drag_.active && !owner_.drag_.fromPalette &&
                                                     owner_.drag_.srcLineIdx == ch.lineIdx &&
                                                     owner_.drag_.srcAnchorIdx == ch.anchorIdx);
                        const bool isHoveredChord = (!owner_.drag_.active &&
                                                     hoveredChordLineIdx_ == ch.lineIdx &&
                                                     hoveredChordAnchorIdx_ == ch.anchorIdx);

                        if (isBeingDragged) {
                            g.setColour(AppTheme::primaryBlue.withAlpha(0.12f));
                            g.fillRoundedRectangle(ch.rect, 4.0f);
                            g.setColour(AppTheme::primaryBlue.withAlpha(0.35f));
                            g.drawRoundedRectangle(ch.rect, 4.0f, 1.0f);
                            continue;
                        }

                        g.setColour(AppTheme::primaryBlue.withAlpha(isHoveredChord ? 0.28f : 0.12f));
                        g.fillRoundedRectangle(ch.rect, 4.0f);
                        g.setColour(AppTheme::primaryBlue.withAlpha(isHoveredChord ? 0.85f : 0.35f));
                        g.drawRoundedRectangle(ch.rect, 4.0f, isHoveredChord ? 1.3f : 0.8f);
                        g.setColour(isHoveredChord ? juce::Colours::white : juce::Colour(0xFF60A5FA));
                        g.drawSingleLineText(juce::String::fromUTF8(ch.chord.c_str()),
                                             static_cast<int>(std::round(ch.textX)),
                                             static_cast<int>(std::round(chordBaseline)));
                    }

                    // Draw draggable "|" and "/" pills right on the chord lane alongside the chords
                    g.setFont(chordFont_);
                    for (const auto& sym : row.symbolHits) {
                        const bool isDraggingSym = (owner_.drag_.active && !owner_.drag_.fromPalette &&
                                                    owner_.drag_.isGridSymbol &&
                                                    owner_.drag_.srcLineIdx == sym.lineIdx &&
                                                    owner_.drag_.srcSymbolBytePos == sym.bytePos);
                        const bool isHoveredSym = (!owner_.drag_.active &&
                                                   hoveredSymbolLineIdx_ == sym.lineIdx &&
                                                   hoveredSymbolBytePos_ == sym.bytePos);
                        if (isDraggingSym) {
                            g.setColour(AppTheme::warningAmber.withAlpha(0.12f));
                            g.fillRoundedRectangle(sym.rect, 4.0f);
                            g.setColour(AppTheme::warningAmber.withAlpha(0.35f));
                            g.drawRoundedRectangle(sym.rect, 4.0f, 1.0f);
                            continue;
                        }
                        g.setColour(AppTheme::warningAmber.withAlpha(isHoveredSym ? 0.30f : 0.16f));
                        g.fillRoundedRectangle(sym.rect, 4.0f);
                        g.setColour(AppTheme::warningAmber.withAlpha(isHoveredSym ? 0.90f : 0.55f));
                        g.drawRoundedRectangle(sym.rect, 4.0f, isHoveredSym ? 1.3f : 0.9f);
                        g.setColour(isHoveredSym ? juce::Colours::white : AppTheme::warningAmber.brighter(0.55f));
                        g.drawText(juce::String::fromUTF8(sym.symbol.c_str()),
                                   sym.rect.toNearestInt(), juce::Justification::centred, false);
                    }

                    // Draw plain lyrics underneath (with promoted "|" and "/" masked out so they only appear on the chord lane)
                    if (row.hasRealLyrics && !row.displayLyrics.empty()) {
                        g.setFont(lyricFont_);
                        g.setColour(AppTheme::textLight);
                        const int lyricBaseline = static_cast<int>(std::round(row.lyricTopY + lyricFont_.getAscent()));
                        g.drawSingleLineText(juce::String::fromUTF8(row.displayLyrics.c_str()),
                                             static_cast<int>(std::round(row.contentX)),
                                             lyricBaseline);
                    }
                    break;
                }
            }
        }

        // Bottom hint to double-click to add a new line
        if (!rows_.empty()) {
            const float footerY = rows_.back().topY + rows_.back().height + 12.0f;
            g.setFont(juce::FontOptions(11.5f, juce::Font::italic));
            g.setColour(AppTheme::textMuted.withAlpha(0.50f));
            g.drawText("Drag chords from the key bar or pick up existing chords to slide along a line  |  Double-click any line or chord to edit  |  Right-click for line/chord actions",
                       48, static_cast<int>(footerY), std::max(200, getWidth() - 60), 22,
                       juce::Justification::centredLeft, true);
        }
    }

    void mouseMove(const juce::MouseEvent& e) override {
        if (owner_.drag_.active) return;
        int newChordLine = -1, newChordAnchor = -1;
        int newSymLine = -1;
        size_t newSymPos = 0;
        if (const auto* ch = hitTestChord(e.position)) {
            newChordLine = ch->lineIdx;
            newChordAnchor = ch->anchorIdx;
        } else if (const auto* sym = hitTestSymbol(e.position)) {
            newSymLine = sym->lineIdx;
            newSymPos = sym->bytePos;
        }
        const int newLine = hitTestRow(e.position.y);
        if (newChordLine != hoveredChordLineIdx_ || newChordAnchor != hoveredChordAnchorIdx_ ||
            newSymLine != hoveredSymbolLineIdx_ || newSymPos != hoveredSymbolBytePos_ ||
            newLine != hoveredLineIdx_) {
            hoveredChordLineIdx_ = newChordLine;
            hoveredChordAnchorIdx_ = newChordAnchor;
            hoveredSymbolLineIdx_ = newSymLine;
            hoveredSymbolBytePos_ = newSymPos;
            hoveredLineIdx_ = newLine;
            const bool hand = (newChordLine >= 0 || newSymLine >= 0);
            setMouseCursor(hand ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
            repaint();
        }
    }

    void mouseExit(const juce::MouseEvent&) override {
        if (!owner_.drag_.active) {
            hoveredChordLineIdx_ = -1;
            hoveredChordAnchorIdx_ = -1;
            hoveredSymbolLineIdx_ = -1;
            hoveredSymbolBytePos_ = 0;
            hoveredLineIdx_ = -1;
            setMouseCursor(juce::MouseCursor::NormalCursor);
            repaint();
        }
    }

    void mouseDown(const juce::MouseEvent& e) override {
        flushInlineEdits();

        if (e.mods.isPopupMenu()) {
            if (const auto* ch = hitTestChord(e.position)) {
                showChordContextMenu(ch->lineIdx, ch->anchorIdx);
                return;
            }
            if (const auto* sym = hitTestSymbol(e.position)) {
                showSymbolContextMenu(sym->lineIdx, sym->bytePos, sym->symbol);
                return;
            }
            const int rowIdx = hitTestRow(e.position.y);
            if (rowIdx >= 0) {
                owner_.selectedLineIdx_ = rowIdx;
                repaint();
                showLineContextMenu(rowIdx);
            }
            return;
        }

        if (const auto* ch = hitTestChord(e.position)) {
            pressedChordLineIdx_ = ch->lineIdx;
            pressedChordAnchorIdx_ = ch->anchorIdx;
            pressedChordText_ = ch->chord;
            pressedSymbolLineIdx_ = -1;
            chordDragStarted_ = false;
            owner_.selectedLineIdx_ = ch->lineIdx;
            repaint();
            return;
        }

        if (const auto* sym = hitTestSymbol(e.position)) {
            pressedSymbolLineIdx_ = sym->lineIdx;
            pressedSymbolBytePos_ = sym->bytePos;
            pressedSymbolText_ = sym->symbol;
            pressedChordLineIdx_ = -1;
            pressedChordAnchorIdx_ = -1;
            chordDragStarted_ = false;
            owner_.selectedLineIdx_ = sym->lineIdx;
            repaint();
            return;
        }

        pressedChordLineIdx_ = -1;
        pressedChordAnchorIdx_ = -1;
        pressedSymbolLineIdx_ = -1;
        chordDragStarted_ = false;

        const int rowIdx = hitTestRow(e.position.y);
        owner_.selectedLineIdx_ = rowIdx;
        repaint();
    }

    void mouseDrag(const juce::MouseEvent& e) override {
        if (pressedChordLineIdx_ < 0 && pressedSymbolLineIdx_ < 0) return;

        const auto ptInOwner = owner_.getLocalPoint(this, e.position);
        if (!chordDragStarted_ && e.getDistanceFromDragStart() >= 4) {
            chordDragStarted_ = true;
            if (pressedChordLineIdx_ >= 0) {
                owner_.beginDragFromCanvas(pressedChordLineIdx_, pressedChordAnchorIdx_, pressedChordText_, ptInOwner);
            } else {
                owner_.beginDragSymbolFromCanvas(pressedSymbolLineIdx_, pressedSymbolBytePos_, pressedSymbolText_, ptInOwner);
            }
            setMouseCursor(juce::MouseCursor::DraggingHandCursor);
        }
        if (chordDragStarted_) {
            owner_.updateDragPosition(ptInOwner);
        }
    }

    void mouseUp(const juce::MouseEvent& e) override {
        if (chordDragStarted_) {
            const auto ptInOwner = owner_.getLocalPoint(this, e.position);
            owner_.endDrag(ptInOwner);
            chordDragStarted_ = false;
            setMouseCursor(juce::MouseCursor::NormalCursor);
        }
        pressedChordLineIdx_ = -1;
        pressedChordAnchorIdx_ = -1;
        pressedSymbolLineIdx_ = -1;
    }

    void mouseDoubleClick(const juce::MouseEvent& e) override {
        if (e.mods.isPopupMenu()) return;

        if (const auto* ch = hitTestChord(e.position)) {
            beginChordEdit(ch->lineIdx, ch->anchorIdx, ch->chord, ch->rect);
            return;
        }

        const int rowIdx = hitTestRow(e.position.y);
        if (rowIdx >= 0) {
            beginLineEdit(rowIdx);
        } else {
            // Double-click below the last line appends a new blank line and edits it immediately
            const int newIdx = static_cast<int>(owner_.rawLines_.size());
            owner_.insertBlankLineAt(newIdx);
            beginLineEdit(newIdx);
        }
    }

    void beginLineEdit(int lineIdx) {
        if (lineIdx < 0 || lineIdx >= static_cast<int>(rows_.size())) return;
        cancelAllInlineEdits();

        editingLineIdx_ = lineIdx;
        owner_.selectedLineIdx_ = lineIdx;
        const auto& row = rows_[static_cast<size_t>(lineIdx)];

        std::string editText;
        if (row.kind == RawLineKind::LyricWithChords) {
            editText = row.plainLyrics;
            inlineLineEditor_.setFont(lyricFont_);
        } else {
            editText = owner_.rawLines_[static_cast<size_t>(lineIdx)];
            inlineLineEditor_.setFont(row.kind == RawLineKind::MetadataDirective ? metaFont_ : lyricFont_);
        }

        inlineLineEditor_.setText(juce::String::fromUTF8(editText.c_str()), false);
        inlineLineEditor_.setVisible(true);
        repositionActiveInlineEditors();
        inlineLineEditor_.grabKeyboardFocus();
        inlineLineEditor_.moveCaretToEnd();
        repaint();
    }

private:
    VisualChordEditorComponent& owner_;
    std::vector<VisualRow> rows_;
    float fontSize_ = 15.0f;

    juce::Font lyricFont_ { juce::FontOptions(15.0f) };
    juce::Font chordFont_ { juce::FontOptions(14.5f, juce::Font::bold) };
    juce::Font headerFont_ { juce::FontOptions(13.0f, juce::Font::bold) };
    juce::Font commentFont_ { juce::FontOptions(13.0f, juce::Font::italic) };
    juce::Font metaFont_ { juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), 12.0f, juce::Font::plain) };

    int hoveredLineIdx_ = -1;
    int hoveredChordLineIdx_ = -1;
    int hoveredChordAnchorIdx_ = -1;
    int hoveredSymbolLineIdx_ = -1;
    size_t hoveredSymbolBytePos_ = 0;

    int pressedChordLineIdx_ = -1;
    int pressedChordAnchorIdx_ = -1;
    std::string pressedChordText_;
    int pressedSymbolLineIdx_ = -1;
    size_t pressedSymbolBytePos_ = 0;
    std::string pressedSymbolText_;
    bool chordDragStarted_ = false;

    int editingLineIdx_ = -1;
    int editingChordLineIdx_ = -1;
    int editingChordAnchorIdx_ = -1;
    juce::Rectangle<float> editingChordRect_;
    InlineEditorField inlineLineEditor_;
    InlineEditorField inlineChordEditor_;

    const ChordHit* hitTestChord(juce::Point<float> pt) const {
        for (const auto& row : rows_) {
            if (pt.y < row.topY || pt.y > row.topY + row.height) continue;
            for (const auto& ch : row.chordHits) {
                if (ch.rect.expanded(2.0f, 2.0f).contains(pt)) {
                    return &ch;
                }
            }
        }
        return nullptr;
    }

    const SymbolHit* hitTestSymbol(juce::Point<float> pt) const {
        for (const auto& row : rows_) {
            if (pt.y < row.topY || pt.y > row.topY + row.height) continue;
            for (const auto& sym : row.symbolHits) {
                if (sym.rect.expanded(2.0f, 2.0f).contains(pt)) {
                    return &sym;
                }
            }
        }
        return nullptr;
    }

    void showSymbolContextMenu(int lineIdx, size_t bytePos, const std::string& symbol) {
        juce::PopupMenu menu;
        menu.addItem(1, "Delete " + juce::String::fromUTF8(symbol.c_str()));
        juce::Component::SafePointer<VisualCanvas> safeThis(this);
        menu.showMenuAsync(juce::PopupMenu::Options(), [safeThis, lineIdx, bytePos](int id) {
            if (safeThis == nullptr || id != 1) return;
            safeThis->owner_.removeGridSymbol(lineIdx, bytePos);
        });
    }

    int hitTestRow(float y) const {
        for (const auto& row : rows_) {
            if (y >= row.topY && y < row.topY + row.height) {
                return row.lineIdx;
            }
        }
        return -1;
    }

    void beginChordEdit(int lineIdx, int anchorIdx, const std::string& chord, juce::Rectangle<float> rect) {
        cancelAllInlineEdits();
        editingChordLineIdx_ = lineIdx;
        editingChordAnchorIdx_ = anchorIdx;
        editingChordRect_ = rect;

        inlineChordEditor_.setFont(chordFont_);
        inlineChordEditor_.setText(juce::String::fromUTF8(chord.c_str()), false);
        inlineChordEditor_.setVisible(true);
        repositionActiveInlineEditors();
        inlineChordEditor_.grabKeyboardFocus();
        inlineChordEditor_.selectAll();
        repaint();
    }

    void repositionActiveInlineEditors() {
        if (editingLineIdx_ >= 0 && editingLineIdx_ < static_cast<int>(rows_.size()) && inlineLineEditor_.isVisible()) {
            const auto& row = rows_[static_cast<size_t>(editingLineIdx_)];
            const int y = static_cast<int>(row.lyricTopY) - 2;
            const int h = std::max(24, static_cast<int>(std::ceil(row.lyricHeight)) + 4);
            inlineLineEditor_.setBounds(static_cast<int>(row.contentX) - 4, y,
                                        std::max(180, getWidth() - static_cast<int>(row.contentX) - 20), h);
        }
        if (editingChordLineIdx_ >= 0 && inlineChordEditor_.isVisible()) {
            const int w = std::max(58, static_cast<int>(std::ceil(editingChordRect_.getWidth())) + 16);
            const int h = std::max(22, static_cast<int>(std::ceil(editingChordRect_.getHeight())) + 2);
            inlineChordEditor_.setBounds(static_cast<int>(editingChordRect_.getX()) - 2,
                                         static_cast<int>(editingChordRect_.getY()) - 1, w, h);
        }
    }

    void commitLineEdit(bool) {
        if (editingLineIdx_ < 0) return;
        const int idx = editingLineIdx_;
        const std::string newText = inlineLineEditor_.getText().toStdString();
        editingLineIdx_ = -1;
        inlineLineEditor_.setVisible(false);
        owner_.updateLineText(idx, newText);
    }

    void commitChordEdit() {
        if (editingChordLineIdx_ < 0) return;
        const int lIdx = editingChordLineIdx_;
        const int aIdx = editingChordAnchorIdx_;
        const std::string newChord = ChordProParser::trim(inlineChordEditor_.getText().toStdString());
        editingChordLineIdx_ = -1;
        editingChordAnchorIdx_ = -1;
        inlineChordEditor_.setVisible(false);
        if (newChord.empty()) {
            owner_.removeChord(lIdx, aIdx);
        } else {
            owner_.renameChord(lIdx, aIdx, newChord);
        }
    }

    void showChordContextMenu(int lineIdx, int anchorIdx) {
        juce::PopupMenu menu;
        menu.addItem(1, "Edit Chord...");
        menu.addItem(2, "Delete Chord");

        juce::Component::SafePointer<VisualCanvas> safeThis(this);
        menu.showMenuAsync(juce::PopupMenu::Options(), [safeThis, lineIdx, anchorIdx](int id) {
            if (safeThis == nullptr || id <= 0) return;
            if (id == 1) {
                for (const auto& row : safeThis->rows_) {
                    if (row.lineIdx == lineIdx) {
                        for (const auto& ch : row.chordHits) {
                            if (ch.anchorIdx == anchorIdx) {
                                safeThis->beginChordEdit(lineIdx, anchorIdx, ch.chord, ch.rect);
                                return;
                            }
                        }
                    }
                }
            } else if (id == 2) {
                safeThis->owner_.removeChord(lineIdx, anchorIdx);
            }
        });
    }

    void showLineContextMenu(int lineIdx) {
        juce::PopupMenu menu;
        menu.addItem(1, "Edit Line");
        menu.addItem(2, "Insert Blank Line Above");
        menu.addItem(3, "Insert Blank Line Below");
        menu.addSeparator();
        menu.addItem(4, "Delete Line");

        juce::Component::SafePointer<VisualCanvas> safeThis(this);
        menu.showMenuAsync(juce::PopupMenu::Options(), [safeThis, lineIdx](int id) {
            if (safeThis == nullptr || id <= 0) return;
            if (id == 1) {
                safeThis->beginLineEdit(lineIdx);
            } else if (id == 2) {
                safeThis->owner_.insertBlankLineAt(lineIdx);
                safeThis->beginLineEdit(lineIdx);
            } else if (id == 3) {
                safeThis->owner_.insertBlankLineAt(lineIdx + 1);
                safeThis->beginLineEdit(lineIdx + 1);
            } else if (id == 4) {
                safeThis->owner_.deleteLineAt(lineIdx);
            }
        });
    }
};

// ============================================================================
// VisualChordEditorComponent
// ============================================================================
VisualChordEditorComponent::VisualChordEditorComponent() {
    setOpaque(true);
    setWantsKeyboardFocus(true);

    paletteBar_ = std::make_unique<PaletteBar>(*this);
    addAndMakeVisible(paletteBar_.get());

    canvas_ = std::make_unique<VisualCanvas>(*this);
    viewport_.setViewedComponent(canvas_.get(), false);
    viewport_.setScrollBarsShown(true, true);
    addAndMakeVisible(viewport_);
}

VisualChordEditorComponent::~VisualChordEditorComponent() = default;

void VisualChordEditorComponent::setRawChordProText(const std::string& rawText, const std::string& fallbackKey) {
    if (canvas_) canvas_->cancelAllInlineEdits();
    fallbackKey_ = fallbackKey.empty() ? "C" : fallbackKey;
    undoStack_.clear();
    redoStack_.clear();
    selectedLineIdx_ = -1;
    drag_ = DragState{};

    rawLines_.clear();
    std::string normalized = rawText;
    if (normalized.size() >= 3 &&
        static_cast<unsigned char>(normalized[0]) == 0xEF &&
        static_cast<unsigned char>(normalized[1]) == 0xBB &&
        static_cast<unsigned char>(normalized[2]) == 0xBF) {
        normalized.erase(0, 3);
    }
    trailingNewline_ = (!normalized.empty() && normalized.back() == '\n');

    std::istringstream iss(normalized);
    std::string line;
    while (std::getline(iss, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        rawLines_.push_back(std::move(line));
    }
    if (rawLines_.empty()) {
        rawLines_.emplace_back("");
    }

    refreshEffectiveKeyAndPalette();
    rebuildCanvasLayout();
    if (onUndoStateChanged) onUndoStateChanged();
}

void VisualChordEditorComponent::applyRawChordProTextUndoable(const std::string& newRawText) {
    if (canvas_) canvas_->flushInlineEdits();
    if (newRawText == getRawChordProText()) return;

    pushUndoSnapshot();
    selectedLineIdx_ = -1;
    drag_ = DragState{};

    rawLines_.clear();
    std::string normalized = newRawText;
    if (normalized.size() >= 3 &&
        static_cast<unsigned char>(normalized[0]) == 0xEF &&
        static_cast<unsigned char>(normalized[1]) == 0xBB &&
        static_cast<unsigned char>(normalized[2]) == 0xBF) {
        normalized.erase(0, 3);
    }
    trailingNewline_ = (!normalized.empty() && normalized.back() == '\n');

    std::istringstream iss(normalized);
    std::string line;
    while (std::getline(iss, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        rawLines_.push_back(std::move(line));
    }
    if (rawLines_.empty()) {
        rawLines_.emplace_back("");
    }

    notifyChanged(true);
}

std::string VisualChordEditorComponent::getRawChordProText() const {
    std::ostringstream oss;
    for (size_t i = 0; i < rawLines_.size(); ++i) {
        if (i > 0) oss << '\n';
        oss << rawLines_[i];
    }
    if (trailingNewline_) {
        oss << '\n';
    }
    return oss.str();
}

void VisualChordEditorComponent::setFontSize(float pt) {
    fontSize_ = std::clamp(pt, 11.0f, 24.0f);
    rebuildCanvasLayout();
}

void VisualChordEditorComponent::flushInlineEdits() {
    if (canvas_) canvas_->flushInlineEdits();
}

void VisualChordEditorComponent::pushUndoSnapshot() {
    undoStack_.push_back(rawLines_);
    if (undoStack_.size() > kMaxUndoSnapshots) {
        undoStack_.erase(undoStack_.begin());
    }
    redoStack_.clear();
    if (onUndoStateChanged) onUndoStateChanged();
}

void VisualChordEditorComponent::notifyChanged(bool refreshKeyPalette) {
    if (refreshKeyPalette) {
        refreshEffectiveKeyAndPalette();
    }
    rebuildCanvasLayout();
    if (onRawTextChanged) {
        onRawTextChanged(getRawChordProText());
    }
}

void VisualChordEditorComponent::refreshEffectiveKeyAndPalette() {
    const ChordProDocument doc = ChordProParser::parse(getRawChordProText());
    effectiveKey_ = !doc.key.empty() ? doc.key : fallbackKey_;
    if (effectiveKey_.empty()) effectiveKey_ = "C";

    paletteChords_ = ChordProParser::getCommonChordsForKey(effectiveKey_);
    const size_t keyDefaultCount = paletteChords_.size();

    auto appendUnique = [&](const std::string& ch) {
        const std::string cleaned = ChordProParser::trim(ch);
        if (cleaned.empty()) return;
        if (std::find(paletteChords_.begin(), paletteChords_.end(), cleaned) == paletteChords_.end()) {
            paletteChords_.push_back(cleaned);
        }
    };

    // Append all unique chords actually used in the current song (in order of first appearance)
    for (const auto& line : doc.lines) {
        if (line.kind == ChordProLineKind::LyricWithChords) {
            for (const auto& seg : line.segments) {
                if (!seg.chord.empty()) {
                    appendUnique(seg.chord);
                }
            }
        } else if (line.kind == ChordProLineKind::ChordGrid) {
            for (const auto& tok : line.gridTokens) {
                if (tok.kind == ChordProGridTokenKind::Chord && !tok.text.empty()) {
                    appendUnique(tok.text);
                }
            }
        }
    }

    // Append any user-added custom chords
    for (const auto& custom : customPaletteChords_) {
        appendUnique(custom);
    }

    if (paletteBar_) {
        const int oldH = paletteBar_->getHeight();
        paletteBar_->refreshChords(effectiveKey_, paletteChords_, keyDefaultCount);
        const int newH = paletteBar_->getPreferredHeight(getWidth());
        if (getWidth() > 0 && newH != oldH) {
            resized();
        }
    }
}

void VisualChordEditorComponent::addCustomChordToPalette(const std::string& rawChord) {
    const std::string cleaned = ChordProParser::trim(rawChord);
    if (cleaned.empty()) return;
    if (std::find(customPaletteChords_.begin(), customPaletteChords_.end(), cleaned) == customPaletteChords_.end()) {
        customPaletteChords_.push_back(cleaned);
    }
    refreshEffectiveKeyAndPalette();
}

void VisualChordEditorComponent::rebuildCanvasLayout() {
    if (!canvas_) return;
    const int viewW = std::max(320, viewport_.getWidth() - viewport_.getScrollBarThickness() - 2);
    canvas_->rebuildLayout(viewW, fontSize_);
}

void VisualChordEditorComponent::insertSectionHeader(const std::string& headerText) {
    flushInlineEdits();
    pushUndoSnapshot();

    int insertAt = (selectedLineIdx_ >= 0 && selectedLineIdx_ < static_cast<int>(rawLines_.size()))
                       ? (selectedLineIdx_ + 1)
                       : static_cast<int>(rawLines_.size());

    // Add a blank separator line above if previous line isn't already blank
    if (insertAt > 0 && !ChordProParser::trim(rawLines_[static_cast<size_t>(insertAt - 1)]).empty()) {
        rawLines_.insert(rawLines_.begin() + insertAt, "");
        ++insertAt;
    }
    rawLines_.insert(rawLines_.begin() + insertAt, headerText);
    // Add an empty lyric line right below for immediate typing/dropping
    rawLines_.insert(rawLines_.begin() + insertAt + 1, "");
    selectedLineIdx_ = insertAt + 1;
    notifyChanged(false);
    if (canvas_) canvas_->beginLineEdit(selectedLineIdx_);
}

void VisualChordEditorComponent::insertChordGrid() {
    flushInlineEdits();
    pushUndoSnapshot();

    int insertAt = (selectedLineIdx_ >= 0 && selectedLineIdx_ < static_cast<int>(rawLines_.size()))
                       ? (selectedLineIdx_ + 1)
                       : static_cast<int>(rawLines_.size());

    if (insertAt > 0 && !ChordProParser::trim(rawLines_[static_cast<size_t>(insertAt - 1)]).empty()) {
        rawLines_.insert(rawLines_.begin() + insertAt, "");
        ++insertAt;
    }

    const auto keyChords = ChordProParser::getCommonChordsForKey(effectiveKey_);
    const std::string c1 = keyChords.size() > 0 ? keyChords[0] : "C";
    const std::string c2 = keyChords.size() > 4 ? keyChords[4] : "G";
    const std::string c3 = keyChords.size() > 5 ? keyChords[5] : "Am";
    const std::string c4 = keyChords.size() > 3 ? keyChords[3] : "F";
    const std::string gridLine = "| " + c1 + " . . . | " + c2 + " . . . | " + c3 + " . . . | " + c4 + " . . . |";

    rawLines_.insert(rawLines_.begin() + insertAt, "{sog}");
    rawLines_.insert(rawLines_.begin() + insertAt + 1, gridLine);
    rawLines_.insert(rawLines_.begin() + insertAt + 2, "{eog}");
    selectedLineIdx_ = insertAt + 1;
    notifyChanged(true);
    if (canvas_) canvas_->beginLineEdit(selectedLineIdx_);
}

bool VisualChordEditorComponent::isLineInsideGridBlock(int lineIndex) const {
    if (lineIndex < 0 || lineIndex >= static_cast<int>(rawLines_.size())) return false;
    bool inGrid = false;
    for (int i = 0; i < lineIndex; ++i) {
        const std::string low = ChordProParser::toLower(ChordProParser::trim(rawLines_[static_cast<size_t>(i)]));
        if (low.rfind("{sog", 0) == 0 || low.rfind("{start_of_grid", 0) == 0) inGrid = true;
        else if (low.rfind("{eog", 0) == 0 || low.rfind("{end_of_grid", 0) == 0) inGrid = false;
    }
    if (!inGrid) return false;
    const std::string curLow = ChordProParser::toLower(ChordProParser::trim(rawLines_[static_cast<size_t>(lineIndex)]));
    if (curLow.rfind("{eog", 0) == 0 || curLow.rfind("{end_of_grid", 0) == 0) return false;
    return true;
}

bool VisualChordEditorComponent::insertChordAt(int lineIndex, size_t bytePos, const std::string& chord) {
    const std::string trimmedChord = ChordProParser::trim(chord);
    if (trimmedChord.empty() || lineIndex < 0 || lineIndex >= static_cast<int>(rawLines_.size())) {
        return false;
    }
    pushUndoSnapshot();
    if (isLineInsideGridBlock(lineIndex)) {
        std::vector<ChordProGridToken> toks;
        ChordProParser::parseGridLineTokens(rawLines_[static_cast<size_t>(lineIndex)], false, toks);
        const size_t insertIdx = std::min(bytePos, toks.size());
        toks.insert(toks.begin() + static_cast<std::ptrdiff_t>(insertIdx),
                    ChordProGridToken{ ChordProGridTokenKind::Chord, trimmedChord });
        std::string rebuilt;
        for (size_t i = 0; i < toks.size(); ++i) {
            if (i > 0) rebuilt.push_back(' ');
            rebuilt += toks[i].text;
        }
        rawLines_[static_cast<size_t>(lineIndex)] = std::move(rebuilt);
    } else {
        auto parsed = ChordProParser::parseInlineChordLine(rawLines_[static_cast<size_t>(lineIndex)]);
        const size_t clampedPos = std::min(bytePos, parsed.plainLyrics.size());
        parsed.anchors.push_back({ clampedPos, trimmedChord });
        rawLines_[static_cast<size_t>(lineIndex)] =
            ChordProParser::serializeInlineChordLine(parsed.plainLyrics, parsed.anchors);
    }
    selectedLineIdx_ = lineIndex;
    notifyChanged(true);
    return true;
}

bool VisualChordEditorComponent::insertGridSymbolAt(int lineIndex,
                                                    size_t bytePos,
                                                    const std::string& symbol,
                                                    bool placeAfterAnchorsAtPos) {
    const std::string sym = ChordProParser::trim(symbol);
    if (sym.empty() || lineIndex < 0 || lineIndex >= static_cast<int>(rawLines_.size())) {
        return false;
    }

    pushUndoSnapshot();

    if (isLineInsideGridBlock(lineIndex)) {
        std::vector<ChordProGridToken> toks;
        ChordProParser::parseGridLineTokens(rawLines_[static_cast<size_t>(lineIndex)], false, toks);
        const size_t insertIdx = std::min(bytePos, toks.size());
        const ChordProGridTokenKind kind = (sym == "|") ? ChordProGridTokenKind::BarSingle
                                                        : ChordProGridTokenKind::BeatSlash;
        toks.insert(toks.begin() + static_cast<std::ptrdiff_t>(insertIdx), ChordProGridToken{ kind, sym });
        std::string rebuilt;
        for (size_t i = 0; i < toks.size(); ++i) {
            if (i > 0) rebuilt.push_back(' ');
            rebuilt += toks[i].text;
        }
        rawLines_[static_cast<size_t>(lineIndex)] = std::move(rebuilt);
    } else {
        auto parsed = ChordProParser::parseInlineChordLine(rawLines_[static_cast<size_t>(lineIndex)]);
        const size_t pos = std::min(bytePos, parsed.plainLyrics.size());
        bool hasAnchorAtPos = false;
        for (const auto& anc : parsed.anchors) {
            if (anc.bytePos == pos) {
                hasAnchorAtPos = true;
                break;
            }
        }

        const bool needLeadingSpace =
            (pos > 0 && !std::isspace(static_cast<unsigned char>(parsed.plainLyrics[pos - 1]))) ||
            (placeAfterAnchorsAtPos && hasAnchorAtPos);
        const bool needTrailingSpace =
            (pos < parsed.plainLyrics.size() && !std::isspace(static_cast<unsigned char>(parsed.plainLyrics[pos]))) ||
            (!placeAfterAnchorsAtPos && hasAnchorAtPos) ||
            (parsed.plainLyrics.empty() && parsed.anchors.empty());

        std::string ins;
        if (needLeadingSpace) ins.push_back(' ');
        ins += sym;
        if (needTrailingSpace) ins.push_back(' ');

        parsed.plainLyrics.insert(pos, ins);
        for (auto& anc : parsed.anchors) {
            if (placeAfterAnchorsAtPos) {
                if (anc.bytePos > pos) anc.bytePos += ins.size();
            } else {
                if (anc.bytePos >= pos) anc.bytePos += ins.size();
            }
        }
        rawLines_[static_cast<size_t>(lineIndex)] =
            ChordProParser::serializeInlineChordLine(parsed.plainLyrics, parsed.anchors);
    }

    selectedLineIdx_ = lineIndex;
    notifyChanged(false);
    return true;
}

bool VisualChordEditorComponent::removeGridSymbol(int lineIndex, size_t bytePos) {
    if (lineIndex < 0 || lineIndex >= static_cast<int>(rawLines_.size())) return false;
    auto parsed = ChordProParser::parseInlineChordLine(rawLines_[static_cast<size_t>(lineIndex)]);
    if (bytePos >= parsed.plainLyrics.size()) return false;
    const char ch = parsed.plainLyrics[bytePos];
    if (ch != '|' && ch != '/') return false;

    pushUndoSnapshot();
    size_t eraseStart = bytePos;
    size_t eraseLen = 1;
    // Collapse redundant double spaces left behind when deleting a padded symbol
    if (eraseStart > 0 && parsed.plainLyrics[eraseStart - 1] == ' ' &&
        eraseStart + 1 < parsed.plainLyrics.size() && parsed.plainLyrics[eraseStart + 1] == ' ') {
        ++eraseLen;
    } else if (eraseStart == 0 && eraseStart + 1 < parsed.plainLyrics.size() &&
               parsed.plainLyrics[eraseStart + 1] == ' ') {
        ++eraseLen;
    } else if (eraseStart > 0 && parsed.plainLyrics[eraseStart - 1] == ' ' &&
               eraseStart + 1 == parsed.plainLyrics.size()) {
        --eraseStart;
        ++eraseLen;
    }

    parsed.plainLyrics.erase(eraseStart, eraseLen);
    for (auto& anc : parsed.anchors) {
        if (anc.bytePos > eraseStart) {
            anc.bytePos = (anc.bytePos >= eraseStart + eraseLen) ? (anc.bytePos - eraseLen) : eraseStart;
        }
    }
    rawLines_[static_cast<size_t>(lineIndex)] =
        ChordProParser::serializeInlineChordLine(parsed.plainLyrics, parsed.anchors);
    selectedLineIdx_ = lineIndex;
    notifyChanged(false);
    return true;
}

bool VisualChordEditorComponent::moveGridSymbol(int srcLineIndex,
                                                size_t srcBytePos,
                                                int dstLineIndex,
                                                size_t dstBytePos,
                                                bool placeAfterAnchorsAtPos) {
    if (srcLineIndex < 0 || srcLineIndex >= static_cast<int>(rawLines_.size()) ||
        dstLineIndex < 0 || dstLineIndex >= static_cast<int>(rawLines_.size())) {
        return false;
    }
    auto srcParsed = ChordProParser::parseInlineChordLine(rawLines_[static_cast<size_t>(srcLineIndex)]);
    if (srcBytePos >= srcParsed.plainLyrics.size()) return false;
    const char ch = srcParsed.plainLyrics[srcBytePos];
    if (ch != '|' && ch != '/') return false;
    if (srcLineIndex == dstLineIndex && (dstBytePos == srcBytePos || dstBytePos == srcBytePos + 1)) {
        return false; // Dropped on same spot
    }

    const std::string sym(1, ch);
    pushUndoSnapshot();

    // Remove from source line
    size_t eraseStart = srcBytePos;
    size_t eraseLen = 1;
    if (eraseStart > 0 && srcParsed.plainLyrics[eraseStart - 1] == ' ' &&
        eraseStart + 1 < srcParsed.plainLyrics.size() && srcParsed.plainLyrics[eraseStart + 1] == ' ') {
        ++eraseLen;
    }
    srcParsed.plainLyrics.erase(eraseStart, eraseLen);
    for (auto& anc : srcParsed.anchors) {
        if (anc.bytePos > eraseStart) {
            anc.bytePos = (anc.bytePos >= eraseStart + eraseLen) ? (anc.bytePos - eraseLen) : eraseStart;
        }
    }
    rawLines_[static_cast<size_t>(srcLineIndex)] =
        ChordProParser::serializeInlineChordLine(srcParsed.plainLyrics, srcParsed.anchors);

    size_t adjustedDstPos = dstBytePos;
    if (srcLineIndex == dstLineIndex && adjustedDstPos > eraseStart) {
        adjustedDstPos = (adjustedDstPos >= eraseStart + eraseLen) ? (adjustedDstPos - eraseLen) : eraseStart;
    }

    // Insert into destination line without pushing a second Undo snapshot
    if (isLineInsideGridBlock(dstLineIndex)) {
        std::vector<ChordProGridToken> toks;
        ChordProParser::parseGridLineTokens(rawLines_[static_cast<size_t>(dstLineIndex)], false, toks);
        const size_t insertIdx = std::min(adjustedDstPos, toks.size());
        const ChordProGridTokenKind kind = (sym == "|") ? ChordProGridTokenKind::BarSingle
                                                        : ChordProGridTokenKind::BeatSlash;
        toks.insert(toks.begin() + static_cast<std::ptrdiff_t>(insertIdx), ChordProGridToken{ kind, sym });
        std::string rebuilt;
        for (size_t i = 0; i < toks.size(); ++i) {
            if (i > 0) rebuilt.push_back(' ');
            rebuilt += toks[i].text;
        }
        rawLines_[static_cast<size_t>(dstLineIndex)] = std::move(rebuilt);
    } else {
        auto dstParsed = ChordProParser::parseInlineChordLine(rawLines_[static_cast<size_t>(dstLineIndex)]);
        const size_t pos = std::min(adjustedDstPos, dstParsed.plainLyrics.size());
        bool hasAnchorAtPos = false;
        for (const auto& anc : dstParsed.anchors) {
            if (anc.bytePos == pos) {
                hasAnchorAtPos = true;
                break;
            }
        }
        const bool needLeadingSpace =
            (pos > 0 && !std::isspace(static_cast<unsigned char>(dstParsed.plainLyrics[pos - 1]))) ||
            (placeAfterAnchorsAtPos && hasAnchorAtPos);
        const bool needTrailingSpace =
            (pos < dstParsed.plainLyrics.size() && !std::isspace(static_cast<unsigned char>(dstParsed.plainLyrics[pos]))) ||
            (!placeAfterAnchorsAtPos && hasAnchorAtPos);

        std::string ins;
        if (needLeadingSpace) ins.push_back(' ');
        ins += sym;
        if (needTrailingSpace) ins.push_back(' ');

        dstParsed.plainLyrics.insert(pos, ins);
        for (auto& anc : dstParsed.anchors) {
            if (placeAfterAnchorsAtPos) {
                if (anc.bytePos > pos) anc.bytePos += ins.size();
            } else {
                if (anc.bytePos >= pos) anc.bytePos += ins.size();
            }
        }
        rawLines_[static_cast<size_t>(dstLineIndex)] =
            ChordProParser::serializeInlineChordLine(dstParsed.plainLyrics, dstParsed.anchors);
    }

    selectedLineIdx_ = dstLineIndex;
    notifyChanged(false);
    return true;
}

bool VisualChordEditorComponent::moveChord(int srcLineIndex, int srcAnchorIndex, int dstLineIndex, size_t dstBytePos) {
    if (srcLineIndex < 0 || srcLineIndex >= static_cast<int>(rawLines_.size()) ||
        dstLineIndex < 0 || dstLineIndex >= static_cast<int>(rawLines_.size())) {
        return false;
    }

    auto srcParsed = ChordProParser::parseInlineChordLine(rawLines_[static_cast<size_t>(srcLineIndex)]);
    if (srcAnchorIndex < 0 || srcAnchorIndex >= static_cast<int>(srcParsed.anchors.size())) {
        return false;
    }

    const std::string chord = srcParsed.anchors[static_cast<size_t>(srcAnchorIndex)].chord;
    const size_t oldPos = srcParsed.anchors[static_cast<size_t>(srcAnchorIndex)].bytePos;
    if (srcLineIndex == dstLineIndex && oldPos == std::min(dstBytePos, srcParsed.plainLyrics.size())) {
        return false; // Dropped on the exact same spot
    }

    pushUndoSnapshot();
    srcParsed.anchors.erase(srcParsed.anchors.begin() + srcAnchorIndex);

    if (srcLineIndex == dstLineIndex) {
        const size_t clamped = std::min(dstBytePos, srcParsed.plainLyrics.size());
        srcParsed.anchors.push_back({ clamped, chord });
        rawLines_[static_cast<size_t>(srcLineIndex)] =
            ChordProParser::serializeInlineChordLine(srcParsed.plainLyrics, srcParsed.anchors);
    } else {
        rawLines_[static_cast<size_t>(srcLineIndex)] =
            ChordProParser::serializeInlineChordLine(srcParsed.plainLyrics, srcParsed.anchors);
        auto dstParsed = ChordProParser::parseInlineChordLine(rawLines_[static_cast<size_t>(dstLineIndex)]);
        const size_t clamped = std::min(dstBytePos, dstParsed.plainLyrics.size());
        dstParsed.anchors.push_back({ clamped, chord });
        rawLines_[static_cast<size_t>(dstLineIndex)] =
            ChordProParser::serializeInlineChordLine(dstParsed.plainLyrics, dstParsed.anchors);
    }

    selectedLineIdx_ = dstLineIndex;
    notifyChanged(false);
    return true;
}

bool VisualChordEditorComponent::removeChord(int lineIndex, int anchorIndex) {
    if (lineIndex < 0 || lineIndex >= static_cast<int>(rawLines_.size())) return false;
    auto parsed = ChordProParser::parseInlineChordLine(rawLines_[static_cast<size_t>(lineIndex)]);
    if (anchorIndex < 0 || anchorIndex >= static_cast<int>(parsed.anchors.size())) return false;

    pushUndoSnapshot();
    parsed.anchors.erase(parsed.anchors.begin() + anchorIndex);
    rawLines_[static_cast<size_t>(lineIndex)] =
        ChordProParser::serializeInlineChordLine(parsed.plainLyrics, parsed.anchors);
    selectedLineIdx_ = lineIndex;
    notifyChanged(true);
    return true;
}

bool VisualChordEditorComponent::renameChord(int lineIndex, int anchorIndex, const std::string& newChord) {
    const std::string cleaned = ChordProParser::trim(newChord);
    if (cleaned.empty()) return removeChord(lineIndex, anchorIndex);
    if (lineIndex < 0 || lineIndex >= static_cast<int>(rawLines_.size())) return false;
    auto parsed = ChordProParser::parseInlineChordLine(rawLines_[static_cast<size_t>(lineIndex)]);
    if (anchorIndex < 0 || anchorIndex >= static_cast<int>(parsed.anchors.size())) return false;
    if (parsed.anchors[static_cast<size_t>(anchorIndex)].chord == cleaned) return false;

    pushUndoSnapshot();
    parsed.anchors[static_cast<size_t>(anchorIndex)].chord = cleaned;
    rawLines_[static_cast<size_t>(lineIndex)] =
        ChordProParser::serializeInlineChordLine(parsed.plainLyrics, parsed.anchors);
    selectedLineIdx_ = lineIndex;
    notifyChanged(true);
    return true;
}

bool VisualChordEditorComponent::updateLineText(int lineIndex, const std::string& newText) {
    if (lineIndex < 0 || lineIndex >= static_cast<int>(rawLines_.size())) return false;

    bool inGridBlock = false;
    for (int i = 0; i < lineIndex; ++i) {
        const std::string low = ChordProParser::toLower(ChordProParser::trim(rawLines_[static_cast<size_t>(i)]));
        if (low.rfind("{sog", 0) == 0 || low.rfind("{start_of_grid", 0) == 0) inGridBlock = true;
        else if (low.rfind("{eog", 0) == 0 || low.rfind("{end_of_grid", 0) == 0) inGridBlock = false;
    }

    std::string lbl;
    ChordProBlockType bt = ChordProBlockType::Normal;
    const RawLineKind kind = classifyRawLine(rawLines_[static_cast<size_t>(lineIndex)], lbl, bt);

    std::string updatedRaw;
    if (!inGridBlock && kind == RawLineKind::LyricWithChords) {
        auto parsed = ChordProParser::parseInlineChordLine(rawLines_[static_cast<size_t>(lineIndex)]);
        if (parsed.plainLyrics == newText) return false;
        // Preserve existing chords clamped cleanly to valid UTF-8 boundaries in the edited lyrics
        const auto boundaries = utf8Boundaries(newText);
        for (auto& anc : parsed.anchors) {
            size_t best = 0;
            for (size_t b : boundaries) {
                if (b <= anc.bytePos) best = b;
                else break;
            }
            anc.bytePos = best;
        }
        updatedRaw = ChordProParser::serializeInlineChordLine(newText, parsed.anchors);
    } else {
        if (rawLines_[static_cast<size_t>(lineIndex)] == newText) return false;
        updatedRaw = newText;
    }

    pushUndoSnapshot();
    rawLines_[static_cast<size_t>(lineIndex)] = updatedRaw;
    notifyChanged(inGridBlock || kind == RawLineKind::MetadataDirective ||
                  (!updatedRaw.empty() && updatedRaw.front() == '{'));
    return true;
}

bool VisualChordEditorComponent::insertBlankLineAt(int lineIndex) {
    const int clamped = std::clamp(lineIndex, 0, static_cast<int>(rawLines_.size()));
    pushUndoSnapshot();
    rawLines_.insert(rawLines_.begin() + clamped, "");
    selectedLineIdx_ = clamped;
    notifyChanged(false);
    return true;
}

bool VisualChordEditorComponent::deleteLineAt(int lineIndex) {
    if (lineIndex < 0 || lineIndex >= static_cast<int>(rawLines_.size())) return false;
    pushUndoSnapshot();
    if (rawLines_.size() == 1) {
        rawLines_[0].clear();
        selectedLineIdx_ = 0;
    } else {
        rawLines_.erase(rawLines_.begin() + lineIndex);
        selectedLineIdx_ = std::clamp(lineIndex, 0, static_cast<int>(rawLines_.size()) - 1);
    }
    notifyChanged(true);
    return true;
}

bool VisualChordEditorComponent::undo() {
    flushInlineEdits();
    if (undoStack_.empty()) return false;
    redoStack_.push_back(rawLines_);
    rawLines_ = std::move(undoStack_.back());
    undoStack_.pop_back();
    if (onUndoStateChanged) onUndoStateChanged();
    notifyChanged(true);
    return true;
}

bool VisualChordEditorComponent::redo() {
    flushInlineEdits();
    if (redoStack_.empty()) return false;
    undoStack_.push_back(rawLines_);
    rawLines_ = std::move(redoStack_.back());
    redoStack_.pop_back();
    if (onUndoStateChanged) onUndoStateChanged();
    notifyChanged(true);
    return true;
}

void VisualChordEditorComponent::beginDragFromPalette(const std::string& chord,
                                                      juce::Point<float> posInEditor,
                                                      bool isGridSymbol) {
    flushInlineEdits();
    drag_ = DragState{};
    drag_.active = true;
    drag_.fromPalette = true;
    drag_.isGridSymbol = isGridSymbol;
    drag_.chord = chord;
    updateDragPosition(posInEditor);
}

void VisualChordEditorComponent::beginDragFromCanvas(int lineIdx,
                                                     int anchorIdx,
                                                     const std::string& chord,
                                                     juce::Point<float> posInEditor) {
    flushInlineEdits();
    drag_ = DragState{};
    drag_.active = true;
    drag_.fromPalette = false;
    drag_.isGridSymbol = false;
    drag_.srcLineIdx = lineIdx;
    drag_.srcAnchorIdx = anchorIdx;
    drag_.chord = chord;
    updateDragPosition(posInEditor);
}

void VisualChordEditorComponent::beginDragSymbolFromCanvas(int lineIdx,
                                                           size_t bytePos,
                                                           const std::string& symbol,
                                                           juce::Point<float> posInEditor) {
    flushInlineEdits();
    drag_ = DragState{};
    drag_.active = true;
    drag_.fromPalette = false;
    drag_.isGridSymbol = true;
    drag_.srcLineIdx = lineIdx;
    drag_.srcSymbolBytePos = bytePos;
    drag_.chord = symbol;
    updateDragPosition(posInEditor);
}

void VisualChordEditorComponent::updateDragPosition(juce::Point<float> posInEditor) {
    if (!drag_.active || !canvas_) return;
    drag_.pointerInEditor = posInEditor;

    const auto vpBounds = viewport_.getBounds().toFloat();
    const bool insideViewport = vpBounds.contains(posInEditor);

    // Auto-scroll viewport gently while dragging near top or bottom edge
    if (insideViewport) {
        const int curY = viewport_.getViewPositionY();
        if (posInEditor.y < vpBounds.getY() + 26.0f && curY > 0) {
            viewport_.setViewPosition(viewport_.getViewPositionX(), std::max(0, curY - 14));
        } else if (posInEditor.y > vpBounds.getBottom() - 26.0f) {
            const int maxY = std::max(0, canvas_->getHeight() - viewport_.getViewHeight());
            viewport_.setViewPosition(viewport_.getViewPositionX(), std::min(maxY, curY + 14));
        }
    }

    drag_.hasSnapTarget = false;
    drag_.removeOnRelease = false;

    if (insideViewport) {
        const auto ptInCanvas = canvas_->getLocalPoint(this, posInEditor);
        int lineIdx = -1;
        size_t bytePos = 0;
        bool placeAfter = false;
        float snapX = 0.0f, chordY = 0.0f, lyricTop = 0.0f, lyricBot = 0.0f;
        if (canvas_->computeSnapTarget(ptInCanvas, lineIdx, bytePos, placeAfter, snapX, chordY, lyricTop, lyricBot)) {
            drag_.hasSnapTarget = true;
            drag_.targetLineIdx = lineIdx;
            drag_.targetBytePos = bytePos;
            drag_.targetPlaceAfterAnchors = placeAfter;

            const auto snapTopInEd = getLocalPoint(canvas_.get(), juce::Point<float>(snapX, chordY));
            const auto lyricTopInEd = getLocalPoint(canvas_.get(), juce::Point<float>(snapX, lyricTop));
            const auto lyricBotInEd = getLocalPoint(canvas_.get(), juce::Point<float>(snapX, lyricBot));
            drag_.snapXInEditor = snapTopInEd.x;
            drag_.snapChordYInEditor = snapTopInEd.y;
            drag_.snapLyricTopYInEditor = lyricTopInEd.y;
            drag_.snapLyricBottomYInEditor = lyricBotInEd.y;
        }
    } else if (!drag_.fromPalette) {
        // Dragging an existing chord or bar/slash symbol off the canvas removes it on release
        drag_.removeOnRelease = true;
    }

    canvas_->repaint();
    repaint();
}

void VisualChordEditorComponent::endDrag(juce::Point<float> posInEditor) {
    if (!drag_.active) return;
    updateDragPosition(posInEditor);

    const DragState finished = drag_;
    drag_ = DragState{};

    if (finished.hasSnapTarget) {
        if (finished.isGridSymbol) {
            if (finished.fromPalette) {
                insertGridSymbolAt(finished.targetLineIdx, finished.targetBytePos,
                                   finished.chord, finished.targetPlaceAfterAnchors);
            } else {
                moveGridSymbol(finished.srcLineIdx, finished.srcSymbolBytePos,
                               finished.targetLineIdx, finished.targetBytePos,
                               finished.targetPlaceAfterAnchors);
            }
        } else {
            if (finished.fromPalette) {
                insertChordAt(finished.targetLineIdx, finished.targetBytePos, finished.chord);
            } else {
                moveChord(finished.srcLineIdx, finished.srcAnchorIdx, finished.targetLineIdx, finished.targetBytePos);
            }
        }
    } else if (!finished.fromPalette && finished.removeOnRelease) {
        if (finished.isGridSymbol) {
            removeGridSymbol(finished.srcLineIdx, finished.srcSymbolBytePos);
        } else {
            removeChord(finished.srcLineIdx, finished.srcAnchorIdx);
        }
    }

    if (canvas_) canvas_->repaint();
    repaint();
}

void VisualChordEditorComponent::paint(juce::Graphics& g) {
    g.fillAll(juce::Colour(0xFF141720));
}

void VisualChordEditorComponent::paintOverChildren(juce::Graphics& g) {
    if (!drag_.active) return;

    const juce::Font pillFont { juce::FontOptions(std::max(12.0f, fontSize_ - 0.5f), juce::Font::bold) };
    const juce::String text = drag_.removeOnRelease
                                  ? ("x " + juce::String::fromUTF8(drag_.chord.c_str()))
                                  : juce::String::fromUTF8(drag_.chord.c_str());
    const float pillW = std::max(32.0f, std::ceil(measureStringWidth(pillFont, text)) + 16.0f);
    const float pillH = pillFont.getHeight() + 8.0f;

    if (drag_.hasSnapTarget) {
        // Clip snap indicator cleanly to viewport bounds
        juce::Graphics::ScopedSaveState s(g);
        g.reduceClipRegion(viewport_.getBounds());

        const juce::Colour snapCol = drag_.isGridSymbol ? AppTheme::warningAmber : juce::Colour(0xFF38BDF8);
        const juce::Colour fillCol = drag_.isGridSymbol ? AppTheme::warningAmber.darker(0.30f) : juce::Colour(0xFF0284C7);
        // Vertical snap hairline dropping straight onto the exact lyric/grid boundary
        g.setColour(snapCol.withAlpha(0.90f));
        g.fillRect(drag_.snapXInEditor - 1.0f, drag_.snapChordYInEditor + pillH - 2.0f,
                   2.0f, std::max(8.0f, drag_.snapLyricBottomYInEditor - (drag_.snapChordYInEditor + pillH - 2.0f)));

        // Glowing snapped pill locked at the exact drop position
        juce::Rectangle<float> snappedPill(drag_.snapXInEditor - 4.0f, drag_.snapChordYInEditor, pillW, pillH);
        g.setColour(snapCol.withAlpha(0.28f));
        g.fillRoundedRectangle(snappedPill.expanded(2.0f), 6.0f);
        g.setColour(fillCol);
        g.fillRoundedRectangle(snappedPill, 5.0f);
        g.setColour(snapCol.brighter(0.35f));
        g.drawRoundedRectangle(snappedPill, 5.0f, 1.5f);
        g.setFont(pillFont);
        g.setColour(juce::Colours::white);
        g.drawText(text, snappedPill.toNearestInt(), juce::Justification::centred, false);
        return;
    }

    // Floating ghost pill under cursor when not snapped onto a line
    juce::Rectangle<float> ghost(drag_.pointerInEditor.x - pillW * 0.5f,
                                 drag_.pointerInEditor.y - pillH * 0.5f,
                                 pillW, pillH);
    const juce::Colour bg = drag_.removeOnRelease
                                ? AppTheme::dangerRed
                                : (drag_.isGridSymbol ? AppTheme::warningAmber.darker(0.20f) : AppTheme::primaryBlue);
    g.setColour(juce::Colours::black.withAlpha(0.35f));
    g.fillRoundedRectangle(ghost.translated(0.0f, 3.0f), 5.0f);
    g.setColour(bg.withAlpha(0.90f));
    g.fillRoundedRectangle(ghost, 5.0f);
    g.setColour(juce::Colours::white.withAlpha(0.85f));
    g.drawRoundedRectangle(ghost, 5.0f, 1.2f);
    g.setFont(pillFont);
    g.setColour(juce::Colours::white);
    g.drawText(text, ghost.toNearestInt(), juce::Justification::centred, false);
}

void VisualChordEditorComponent::resized() {
    auto area = getLocalBounds();
    if (paletteBar_) {
        const int palH = paletteBar_->getPreferredHeight(area.getWidth());
        paletteBar_->setBounds(area.removeFromTop(palH));
    }
    viewport_.setBounds(area);
    rebuildCanvasLayout();
}

bool VisualChordEditorComponent::keyPressed(const juce::KeyPress& key) {
    if (key == juce::KeyPress('z', juce::ModifierKeys::commandModifier, 0)) {
        return undo();
    }
    if (key == juce::KeyPress('z', juce::ModifierKeys::commandModifier | juce::ModifierKeys::shiftModifier, 0)) {
        return redo();
    }
    return false;
}

} // namespace tracks
