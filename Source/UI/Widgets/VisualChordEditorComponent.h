#pragma once

#include "../../Models/ChordProParser.h"
#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace tracks {

class VisualChordEditorComponent : public juce::Component {
public:
    VisualChordEditorComponent();
    ~VisualChordEditorComponent() override;

    void setRawChordProText(const std::string& rawText, const std::string& fallbackKey = "C");
    void applyRawChordProTextUndoable(const std::string& newRawText);
    std::string getRawChordProText() const;
    std::string getEffectiveKey() const { return effectiveKey_; }
    const std::vector<std::string>& getPaletteChords() const { return paletteChords_; }

    void setFontSize(float pt);
    float getFontSize() const { return fontSize_; }

    // Programmatic editing operations (all push Undo state & notify onRawTextChanged)
    void insertSectionHeader(const std::string& headerText);
    void insertChordGrid();
    bool insertChordAt(int lineIndex, size_t bytePos, const std::string& chord);
    bool insertGridSymbolAt(int lineIndex, size_t bytePos, const std::string& symbol, bool placeAfterAnchorsAtPos = false);
    bool moveGridSymbol(int srcLineIndex, size_t srcBytePos, int dstLineIndex, size_t dstBytePos, bool placeAfterAnchorsAtPos = false);
    bool removeGridSymbol(int lineIndex, size_t bytePos);
    bool moveChord(int srcLineIndex, int srcAnchorIndex, int dstLineIndex, size_t dstBytePos);
    bool removeChord(int lineIndex, int anchorIndex);
    bool renameChord(int lineIndex, int anchorIndex, const std::string& newChord);
    bool updateLineText(int lineIndex, const std::string& newText);
    bool insertBlankLineAt(int lineIndex);
    bool deleteLineAt(int lineIndex);

    bool undo();
    bool redo();
    bool canUndo() const { return !undoStack_.empty(); }
    bool canRedo() const { return !redoStack_.empty(); }
    void flushInlineEdits();

    std::function<void(const std::string& newRawText)> onRawTextChanged;
    std::function<void()> onUndoStateChanged;

    void paint(juce::Graphics& g) override;
    void paintOverChildren(juce::Graphics& g) override;
    void resized() override;
    bool keyPressed(const juce::KeyPress& key) override;

private:
    class PaletteBar;
    class VisualCanvas;

    struct DragState {
        bool active = false;
        bool fromPalette = false;
        bool isGridSymbol = false; // True when dragging "|" or "/"
        int srcLineIdx = -1;
        int srcAnchorIdx = -1;
        size_t srcSymbolBytePos = 0;
        std::string chord;
        juce::Point<float> pointerInEditor; // Coordinates in VisualChordEditorComponent
        bool hasSnapTarget = false;
        bool removeOnRelease = false;
        int targetLineIdx = -1;
        size_t targetBytePos = 0;
        bool targetPlaceAfterAnchors = false;
        float snapXInEditor = 0.0f;
        float snapChordYInEditor = 0.0f;
        float snapLyricTopYInEditor = 0.0f;
        float snapLyricBottomYInEditor = 0.0f;
    };

    std::vector<std::string> rawLines_;
    bool trailingNewline_ = false;
    std::vector<std::vector<std::string>> undoStack_;
    std::vector<std::vector<std::string>> redoStack_;

    std::string fallbackKey_ = "C";
    std::string effectiveKey_ = "C";
    std::vector<std::string> paletteChords_;
    std::vector<std::string> customPaletteChords_;
    float fontSize_ = 15.0f;
    int selectedLineIdx_ = -1;

    DragState drag_;

    std::unique_ptr<PaletteBar> paletteBar_;
    juce::Viewport viewport_;
    std::unique_ptr<VisualCanvas> canvas_;

    void pushUndoSnapshot();
    void notifyChanged(bool refreshKeyPalette);
    void refreshEffectiveKeyAndPalette();
    void rebuildCanvasLayout();

    void beginDragFromPalette(const std::string& chord, juce::Point<float> posInEditor, bool isGridSymbol = false);
    void beginDragFromCanvas(int lineIdx, int anchorIdx, const std::string& chord, juce::Point<float> posInEditor);
    void beginDragSymbolFromCanvas(int lineIdx, size_t bytePos, const std::string& symbol, juce::Point<float> posInEditor);
    void updateDragPosition(juce::Point<float> posInEditor);
    void endDrag(juce::Point<float> posInEditor);
    void addCustomChordToPalette(const std::string& rawChord);
    bool isLineInsideGridBlock(int lineIndex) const;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(VisualChordEditorComponent)
};

} // namespace tracks
