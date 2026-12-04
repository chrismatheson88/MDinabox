#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include "../../Database/DatabaseService.h"
#include "../../Audio/AudioEngine.h"
#include "../../Services/StageDisplayServer.h"
#include <vector>
#include <optional>

namespace tracks {

class OpenSetView : public juce::Component,
                    public juce::ListBoxModel,
                    public juce::DragAndDropContainer {
public:
    OpenSetView(DatabaseService& db, AudioEngine& audioEngine);
    ~OpenSetView() override;

    void refreshSetlists();
    void selectSetlist(int64_t setId);
    void selectPreviousSong();
    void selectNextSong();
    bool canSelectPreviousSong() const;
    bool canSelectNextSong() const;
    int getSelectedEntryIndex() const { return selectedEntryIndex_; }
    std::string getCurrentSetlistName() const;
    std::vector<StageSetlistItemSnapshot> getCurrentSetlistItemsSnapshot() const;
    void addSongToCurrentSet(int64_t songId);
    bool duplicateCurrentSetlist();
    bool reorderEntry(int fromIndex, int toIndex);
    SongTransitionMode getCurrentSongTransitionMode() const;
    int getCurrentSongCrossfadeBars() const;
    void setCurrentSongTransition(SongTransitionMode mode, int crossfadeBars);
    void executeSongTransition(AudioEngine::TransitionTrigger trigger);
    void selectArrangementForCurrentSong(std::optional<int64_t> arrangementId);
    void applySongParameters(int tempo, const std::string& key, const std::string& timeSignature);
    bool saveCurrentSongChangesToLibrary();
    bool resetCurrentSongToDefaults();
    std::pair<bool, std::string> getSaveToLibraryState() const;
    std::pair<bool, std::string> getResetToDefaultsState() const;
    void syncSongClickSubdivisions(int64_t songId,
                                   std::optional<int64_t> arrangementId,
                                   bool clickEighths,
                                   bool clickSixteenths,
                                   float clickEighthsGain,
                                   float clickSixteenthsGain,
                                   bool clickAccent = true);
    void syncTrackMuted(int64_t trackId, bool muted);
    std::optional<Song> getClickOnlyBaselineForCurrentSong() const;

    std::function<void(const Song&)> onSongSelectedForPlayback;
    std::function<void(const Song&)> onSongResetToDefaults;
    std::function<void(bool, bool)> onSongNavigationStateChanged;
    std::function<void(bool, const std::string&)> onSaveLibraryStateChanged;
    std::function<void(bool, const std::string&)> onResetToDefaultsStateChanged;
    std::function<void(const std::string&)> onCurrentSetlistNameChanged;

    // ListBoxModel
    int getNumRows() override;
    void paintListBoxItem(int rowNumber, juce::Graphics& g, int width, int height, bool rowIsSelected) override;
    void selectedRowsChanged(int lastRowSelected) override;
    juce::var getDragSourceDescription(const juce::SparseSet<int>& rowsToDescribe) override;

    void resized() override;
    void paint(juce::Graphics& g) override;
    void mouseDown(const juce::MouseEvent& e) override;
    juce::Rectangle<int> getTransportArea() const { return transportArea_; }

private:
    struct LibrarySongChoice {
        int64_t songId = 0;
        std::string title;
        std::string artist;
        std::string displayLabel;
    };

    class SongFilterEditor;
    class SongDropdownToggle;
    class SongDropdownOverlay;
    class SetlistPickerLookAndFeel;
    class DraggableSetlistListBox;

    DatabaseService& db_;
    AudioEngine& audioEngine_;

    std::vector<Setlist> setlists_;
    std::optional<Setlist> currentSetlist_;
    int selectedEntryIndex_ = -1;

    // Top set selection, date, and time
    juce::Label setSelectLabel_{{}, "Setlist:"};
    std::unique_ptr<SetlistPickerLookAndFeel> setPickerLookAndFeel_;
    juce::ComboBox setPicker_;
    juce::Label dateLabel_{{}, "Date:"};
    juce::TextEditor dateEditor_;
    juce::TextButton datePickerButton_{"Pick"};
    juce::Label timeLabel_{{}, "Time:"};
    juce::TextEditor timeEditor_;
    juce::TextButton timePickerButton_{"Pick"};
    juce::TextButton newSetButton_{"New Set"};
    juce::TextButton duplicateSetButton_{"Duplicate"};
    juce::TextButton deleteSetButton_{"Delete"};
    juce::TextButton printSetButton_{"Printable Set..."};
    std::unique_ptr<juce::DialogWindow> printSetWindow_;

    // Set songs table
    std::unique_ptr<DraggableSetlistListBox> entryListBox_;
    juce::TextButton moveUpButton_{"Move Up"};
    juce::TextButton moveDownButton_{"Move Down"};
    juce::TextButton removeSongButton_{"Remove"};

    std::vector<LibrarySongChoice> librarySongChoices_;
    std::unique_ptr<SongFilterEditor> addSongFilterEditor_;
    std::unique_ptr<SongDropdownToggle> addSongDropdownButton_;
    std::unique_ptr<SongDropdownOverlay> addSongDropdownOverlay_;
    juce::Rectangle<int> addSongBarBounds_;
    juce::Rectangle<int> transportArea_;
    int setHeaderBottomY_ = 0;

    void loadSetlistToUI(const Setlist& setlist, bool preserveSelection = false);
    Song buildEffectiveSongForEntry(const SetlistEntry& entry) const;
    void preloadCurrentSetlist();
    void saveCurrentSetlist();
    void populateSetPickerItems();
    void notifySongNavigationState();
    void notifySaveLibraryState();
    void populateAddSongPicker();
    void openAddSongDropdown();
    void hideAddSongDropdown();
    void positionAddSongDropdown();
    void updateFilteredAddSongList();
    void showCalendarPopup();
    void showTimePopup();
    void openPrintableSetDialog();
};

} // namespace tracks
