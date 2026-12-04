#pragma once

#include "../../Models/ChordProParser.h"
#include "../../Models/Song.h"
#include "VisualChordEditorComponent.h"
#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>
#include <memory>
#include <string>

namespace tracks {

class ChordSheetViewerComponent : public juce::Component,
                                  private juce::Timer {
public:
    ChordSheetViewerComponent(const std::string& rawChordProText,
                              const std::string& fallbackTitle = "",
                              const std::string& fallbackArtist = "",
                              const std::string& initialKey = "",
                              const std::string& fallbackTempo = "",
                              const std::string& fallbackTimeSig = "",
                              bool startInEditMode = false,
                              bool isNewChart = false);
    ~ChordSheetViewerComponent() override;

    void setChordProText(const std::string& rawChordProText,
                         const std::string& fallbackTitle = "",
                         const std::string& fallbackArtist = "",
                         const std::string& initialKey = "",
                         const std::string& fallbackTempo = "",
                         const std::string& fallbackTimeSig = "");

    void setTransposeSemitones(int semitones);
    int getTransposeSemitones() const { return transposeSemitones_; }
    std::string getDisplayedKey() const;

    void setFontSize(float pt);
    float getFontSize() const { return fontSize_; }

    void setTwoColumnLayout(bool enabled, bool explicitUserChoice = true);
    bool isTwoColumnLayout() const { return twoColumnLayout_; }

    void setPrintableMode(bool enabled);
    bool isPrintableMode() const { return printableMode_; }
    bool isPrintableTwoColumns() const { return printableTwoColumns_; }
    void setPrintableCapoFret(int fret);
    int getPrintableCapoFret() const { return printableCapoFret_; }
    std::string getPrintableCapoKey() const;
    void setPrintableFontSizePt(float pt);
    float getPrintableFontSizePt() const { return printFontSizePt_; }
    void setSavedPrintSettings(const SongPrintSettings& settings);
    SongPrintSettings getSavedPrintSettings() const { return savedPrintSettings_; }
    int getPrintablePageCount() const;
    void fitPrintableToOnePage();
    void printCurrentPrintablePages();
    bool resolvePrintableTwoColumns() const;
    std::string buildPrintableHtml(bool* usedTwoColumnsOut = nullptr) const;
    void openPrintableVersion();

    void setEditMode(bool editing);
    bool isEditMode() const { return editMode_; }
    void setVisualEditMode(bool visual);
    bool isVisualEditMode() const { return visualEditMode_; }
    VisualChordEditorComponent* getVisualEditor() { return visualEditor_.get(); }
    bool hasUnsavedEdits() const;
    std::string getCurrentRawText() const;
    void setRawEditorText(const std::string& rawText);
    int reconvertChordLines();
    bool saveEdits();

    const ChordProDocument& getDocument() const { return document_; }

    // Called when user saves edits or a new manual chart. Returns true on success.
    std::function<bool(const std::string& newRawText, std::string* errorOut)> onSaveText;
    // Called whenever the user edits Printable View settings (columns, font size, capo, key).
    std::function<void(const SongPrintSettings&)> onPrintSettingsChanged;
    std::function<void()> onReplaceClicked;
    std::function<void()> onCloseClicked;

    void paint(juce::Graphics& g) override;
    void resized() override;
    bool keyPressed(const juce::KeyPress& key) override;

private:
    class ChordSheetCanvas;
    class PrintableSheetCanvas;

    void rebuildHeaderAndControls();
    void updateKeyComboSelection();
    void updateCapoComboItems();
    void updateToolbarVisibility();
    void updateEditModeToggleStyles();
    void updateReconvertButtonStyle();
    void updatePrintablePageBadge();
    void notifyPrintSettingsChanged();
    void showAddSectionMenu();
    void refreshCanvas();
    void flushLivePreview();
    void timerCallback() override;
    void insertSnippet(const juce::String& snippet, int cursorOffsetFromEnd = 0);
    void handleCancelEdit();

    ChordProDocument document_;
    std::string savedRawText_;
    std::string fallbackTitle_;
    std::string fallbackArtist_;
    std::string fallbackTempo_;
    std::string fallbackTimeSig_;
    std::string initialTargetKey_;
    std::string baseKey_;          // Document's original key (or song's key if chart omitted {key:})
    int transposeSemitones_ = 0;   // Semitone shift relative to baseKey_
    int savedTransposeSemitones_ = 0;
    int prePrintableTransposeSemitones_ = 0;
    bool prePrintablePreferFlats_ = false;
    bool preferFlats_ = false;
    float fontSize_ = 15.0f;
    float printFontSizePt_ = 10.5f;
    bool twoColumnLayout_ = false;
    bool printableTwoColumns_ = false;
    int printableCapoFret_ = 0;
    SongPrintSettings savedPrintSettings_;
    bool userExplicitColumnChoice_ = false;
    bool printableMode_ = false;
    bool editMode_ = false;
    bool visualEditMode_ = true;
    bool isNewChart_ = false;

    // View-mode toolbar controls
    juce::Label keyLabel_{{}, "Key:"};
    juce::ComboBox keyCombo_;
    juce::TextButton transposeDownBtn_{"-"};
    juce::TextButton transposeUpBtn_{"+"};
    juce::TextButton resetKeyBtn_{"Orig"};
    juce::TextButton fontDownBtn_{"A-"};
    juce::TextButton fontUpBtn_{"A+"};
    juce::ToggleButton twoColToggle_{"2 Columns"};
    juce::Label capoLabel_{{}, "Capo:"};
    juce::ComboBox capoCombo_;
    juce::TextButton printableBtn_{"Printable Version"};
    juce::TextButton fitOnePageBtn_{"Fit 1 Page"};
    juce::Label printPageBadgeLabel_;
    juce::TextButton printPdfBtn_{"Print / PDF..."};
    juce::TextButton exitPrintableBtn_{"Back to View"};
    juce::TextButton editBtn_{"Edit"};
    juce::TextButton replaceBtn_{"Replace..."};
    juce::TextButton closeBtn_{"Close"};

    // Edit-mode toolbar & snippet controls
    juce::TextButton visualModeBtn_{"Visual"};
    juce::TextButton sourceModeBtn_{"Source"};
    juce::TextButton addSectionBtn_{"+ Section..."};
    juce::TextButton undoBtn_{"Undo"};
    juce::TextButton redoBtn_{"Redo"};
    juce::TextButton reconvertBtn_{"Re-Convert"};
    juce::TextButton insertVerseBtn_{"+ Verse"};
    juce::TextButton insertChorusBtn_{"+ Chorus"};
    juce::TextButton insertBridgeBtn_{"+ Bridge"};
    juce::TextButton insertPreChorusBtn_{"+ Pre-Ch"};
    juce::TextButton insertIntroBtn_{"+ Intro"};
    juce::TextButton insertOutroBtn_{"+ Outro"};
    juce::TextButton insertGridBtn_{"+ Grid"};
    juce::TextButton insertChordBtn_{"+ [Chord]"};
    juce::TextButton saveBtn_{"Save"};
    juce::TextButton cancelEditBtn_{"Cancel"};

    // Edit-mode pane widgets
    juce::Label sourcePaneLabel_{{}, "CHORDPRO SOURCE  (Cmd+S to save)"};
    juce::Label previewPaneLabel_{{}, "LIVE FORMATTED PREVIEW"};
    juce::Label editStatusLabel_;
    juce::TextEditor codeEditor_;
    std::unique_ptr<VisualChordEditorComponent> visualEditor_;

    juce::Viewport viewport_;
    std::unique_ptr<ChordSheetCanvas> canvas_;
    std::unique_ptr<PrintableSheetCanvas> printableCanvas_;

    bool updatingControls_ = false;
    bool previewDirty_ = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ChordSheetViewerComponent)
};

} // namespace tracks
