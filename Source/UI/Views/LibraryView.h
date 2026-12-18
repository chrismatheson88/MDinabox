#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include "../../Database/DatabaseService.h"
#include "../../Audio/AudioEngine.h"
#include "../../Audio/TapTempoUtils.h"
#include "../../Services/AudioAttachmentService.h"
#include "../Widgets/BatchChordProImportDialog.h"
#include "../Widgets/ChordSheetViewerComponent.h"
#include <vector>
#include <optional>

namespace tracks {

class LibraryView : public juce::Component, public juce::ListBoxModel, private juce::Timer {
public:
    LibraryView(DatabaseService& db, AudioEngine& audioEngine);
    ~LibraryView() override;

    void refreshSongList();
    void reloadAfterImport();
    void flushPendingAutoSave();
    void selectSong(int64_t songId);
    void setSearchQuery(const std::string& query);
    std::optional<int64_t> getSelectedSongId() const { return currentSong_.has_value() ? currentSong_->id : std::nullopt; }
    void applyTitleEdit(const std::string& newTitle);
    void startManualNewSong();
    bool createSongFromChordProFile(const std::string& filePath, std::string* errorOut = nullptr);
    int importPreparedChordProCandidates(const std::vector<BatchChordProCandidate>& candidates);
    bool addCurrentSongToSetlist(int64_t setlistId);
    bool addSongToSetlist(int64_t songId, int64_t setlistId);
    bool importChordSheetFromFile(const std::string& filePath, std::string* errorOut = nullptr, bool replaceSelected = false);
    bool saveManualChordSheetText(const std::string& rawText,
                                  std::string* errorOut = nullptr,
                                  bool createNew = false,
                                  const std::string& chartTitleOverride = "",
                                  const std::string& chartVersionOverride = "");
    bool removeCurrentChordSheet();
    bool renameCurrentChordSheet(const std::string& newName);
    bool updateCurrentChordSheetMetadata(const std::string& newTitle,
                                         const std::string& newVersion,
                                         std::string* errorOut = nullptr);
    std::string getCurrentChordSheetPath() const;
    std::string getCurrentChordSheetDisplayName() const;
    int getCurrentChordSheetCount() const;
    void selectChordSheetIndex(int index);
    bool openEditArrangementDialogForSong(int64_t songId,
                                          std::optional<int64_t> arrangementId,
                                          std::function<void()> onSaved = nullptr);
    static SongArrangement makeDuplicateArrangementSeed(const SongArrangement& source);

    std::function<void(const Song&)> onSongLoadedForPlayback;
    std::function<void(int64_t)> onSongAddedToSetlist;

    // ListBoxModel overrides
    int getNumRows() override;
    void paintListBoxItem(int rowNumber, juce::Graphics& g, int width, int height, bool rowIsSelected) override;
    juce::Component* refreshComponentForRow(int rowNumber,
                                            bool isRowSelected,
                                            juce::Component* existingComponentToUpdate) override;
    void selectedRowsChanged(int lastRowSelected) override;

    void resized() override;
    void paint(juce::Graphics& g) override;

    // Tour spotlight bounds (in LibraryView local coordinates)
    juce::Rectangle<int> getSongsCardBounds() const { return songsCardBounds_; }
    juce::Rectangle<int> getSongDetailsCardBounds() const { return songDetailsCardBounds_; }
    juce::Rectangle<int> getArrangementsCardBounds() const { return arrangementsCardBounds_; }
    juce::Rectangle<int> getChordPreviewCardBounds() const { return chordPreviewCardBounds_; }

private:
    DatabaseService& db_;
    AudioEngine& audioEngine_;

    std::vector<Song> allSongs_;
    std::vector<Song> songs_;
    std::optional<Song> currentSong_;
    std::vector<SongArrangement> pendingArrangements_;
    std::vector<int64_t> removedArrangementIds_;
    int selectedArrangementIndex_ = -1;
    int selectedChordSheetIndex_ = -1;
    bool hasPendingAutoSave_ = false;
    bool isLoadingToEditor_ = false;
    bool tracksModified_ = false;

    // Left panel: Song search + list
    juce::TextEditor searchEditor_;
    juce::TextButton searchClearButton_{"x"};
    juce::ListBox songListBox_;
    juce::TextButton newSongButton_{"Add new song"};
    juce::TextButton deleteSongButton_{"Delete Song"};

    // Right panel: Editor
    juce::Label headerLabel_{{}, "Edit Song"};
    juce::Label autoSaveStatusLabel_;
    juce::TextButton addToSetButton_{"Add to Set..."};

    juce::Label titleLabel_{{}, "Title:"};
    juce::TextEditor titleEditor_;

    juce::Label artistLabel_{{}, "Artist:"};
    juce::TextEditor artistEditor_;

    juce::Label tempoLabel_{{}, "Tempo:"};
    juce::TextEditor tempoEditor_;
    juce::TextButton tempoTapButton_{"Tap"};
    TapTempoTracker tapTempoTracker_;

    juce::Label keyLabel_{{}, "Key:"};
    juce::ComboBox keyBox_;

    juce::Label timeSigLabel_{{}, "Time:"};
    juce::ComboBox timeSigBox_;

    juce::Label notesLabel_{{}, "Notes:"};
    juce::TextEditor notesEditor_;

    // Chord sheets (ChordPro) section
    juce::Label chordSheetLabel_{{}, "Chord Sheets:"};
    juce::ComboBox chordSheetPicker_;
    juce::TextButton viewChordSheetButton_{"View"};
    juce::TextButton editChordSheetButton_{"New"};
    juce::TextButton addChordSheetButton_{"+ Add"};
    juce::TextButton removeChordSheetButton_{"Remove"};

    // Arrangements / Backing tracks section
    juce::Label attachmentHeader_{{}, "Arrangements:"};
    juce::ComboBox arrangementPicker_;
    juce::TextButton attachFolderButton_{"Add Arrangement"};
    juce::TextButton editArrangementButton_{"Edit Arrangement"};
    juce::TextButton duplicateArrangementButton_{"Duplicate Arrangement"};
    juce::TextButton removeArrangementButton_{"Delete Arrangement"};
    juce::Label attachmentStatusLabel_;
    juce::TextEditor attachmentWarningBox_;

    // Tracks viewport / component
    juce::Viewport tracksViewport_;
    std::unique_ptr<juce::Component> tracksContainer_;

    juce::Rectangle<int> songsCardBounds_;
    juce::Rectangle<int> songDetailsCardBounds_;
    juce::Rectangle<int> arrangementsCardBounds_;
    juce::Rectangle<int> chordPreviewCardBounds_;
    std::unique_ptr<ChordSheetViewerComponent> embeddedChordViewer_;
    bool embeddedChordViewerHasChart_ = false;
    std::string embeddedPreviewSignature_;
    std::string embeddedPreviewMissingMsg_;

    std::unique_ptr<juce::FileChooser> fileChooser_;
    std::unique_ptr<juce::DialogWindow> chordSheetWindow_;

    void timerCallback() override;
    void applySongFilter(bool allowAutoSelectFirst);
    void loadSongToEditor(const Song& song);
    void clearEditor();
    void scheduleAutoSave();
    void setAutoSaveStatus(const juce::String& text, juce::Colour colour);
    void refreshArrangementPicker();
    void updateAttachmentStatusAndButtons();
    void updateChordSheetControls();
    void refreshEmbeddedChordPreview(bool forceReload = false);
    void setAttachmentWarning(const juce::String& warningText);
    void rebuildTrackWidgets();
    void saveCurrentSong(bool refreshTrackPanel = false, bool forceFallbackForEmptyFields = false);
    void openArrangementDialog(std::optional<int> editIndex,
                               std::function<void()> onSaved = nullptr,
                               std::optional<int> duplicateFromIndex = std::nullopt);
    void handleChooseFolder();
    void handleEditArrangement();
    void handleDuplicateArrangement();
    void handleRemoveArrangement();
    class RowAddToSetOverlay;

    void handleAddToSetClick();
    void handleAddSongRowToSetClick(int rowIndex, juce::Component* targetComponent);
    void handleNewSongClick();
    void handleNewSongFromChordPro();
    void handleNewSongsFromChordProFolder();
    void openBatchChordProReview(const std::vector<std::string>& filePaths);
    void handleAddChordSheetMenu();
    void handleImportChordSheet(bool replaceSelected = false);
    void handleViewChordSheet();
    void handleEditOrCreateChordSheet();
    void openChordSheetWindow(bool startInEditMode, bool createNewChart = false);
    void handleRemoveChordSheet();
    const SongChordSheet* getSelectedChordSheet() const;
};

} // namespace tracks
