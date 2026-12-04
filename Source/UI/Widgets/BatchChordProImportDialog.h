#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include "../../Models/Song.h"
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace tracks {

struct BatchChordProCandidate {
    std::string sourcePath;
    std::string fileName;
    std::string convertedChordProText;
    bool wasConverted = false;
    bool isDuplicate = false;
    bool hasError = false;
    std::string errorMessage;
    bool selected = true;

    // Editable song metadata (autofilled from converted ChordPro prior to review)
    std::string title;
    std::string artist;
    int tempo = 120;
    bool tempoFromFile = false;
    std::string key = "C";
    bool keyFromFile = false;
    std::string timeSignature = "4/4";
    bool timeSigFromFile = false;
    std::string notes;
};

class BatchChordProImportDialog : public juce::Component {
public:
    static std::vector<BatchChordProCandidate> prepareCandidates(
        const std::vector<std::string>& filePaths,
        const std::vector<Song>& existingSongs);

    static std::vector<std::string> collectChordFilesInDirectory(const std::string& directoryPath);

    BatchChordProImportDialog(std::vector<BatchChordProCandidate> candidates,
                              std::vector<Song> existingSongs,
                              std::function<void(std::vector<BatchChordProCandidate>)> onConfirm);
    ~BatchChordProImportDialog() override;

    int getCandidateCount() const { return static_cast<int>(candidates_.size()); }
    int getSelectedCount() const;
    const std::vector<BatchChordProCandidate>& getCandidates() const { return candidates_; }
    void selectRowForEdit(int rowIndex);
    void setRowSelected(int rowIndex, bool selected);
    void setActiveRowEdits(const std::string& title,
                           const std::string& artist,
                           int tempo,
                           const std::string& key,
                           const std::string& timeSig);
    void selectAllValid();
    void deselectAll();
    void confirmImport();

    void paint(juce::Graphics& g) override;
    void resized() override;
    bool keyPressed(const juce::KeyPress& key) override;

private:
    class TableRowsComponent;

    std::vector<BatchChordProCandidate> candidates_;
    std::vector<std::string> existingTitlesLower_;
    std::function<void(std::vector<BatchChordProCandidate>)> onConfirm_;

    int activeRow_ = -1;

    juce::Label titleLabel_{{}, "Review ChordPro Batch Import"};
    juce::Label summaryLabel_;
    juce::TextButton selectAllBtn_{"Select All Valid"};
    juce::TextButton deselectAllBtn_{"Deselect All"};

    juce::Viewport tableViewport_;
    std::unique_ptr<TableRowsComponent> rowsComponent_;

    juce::Label previewHeaderLabel_;
    juce::TextEditor previewBox_;

    juce::Label legendLabel_{{}, "* = default value (not found in file)   |   Click checkbox to toggle   |   Click any row to edit & preview"};
    juce::TextButton cancelButton_{"Cancel"};
    juce::TextButton importButton_{"Import Songs"};

    juce::Rectangle<int> tableFrameBounds_;
    juce::Rectangle<int> columnHeaderBounds_;
    juce::Rectangle<int> previewFrameBounds_;

    bool isTitleDuplicateOfLibrary(const std::string& title) const;
    void updateSummaryAndButtons();
    void updatePreviewForActiveRow();
    void closeDialog();
};

} // namespace tracks
