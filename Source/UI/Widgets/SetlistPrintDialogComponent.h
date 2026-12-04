#pragma once

#include "ChordSheetPrintRenderer.h"
#include "../../Database/DatabaseService.h"
#include "../../Models/Setlist.h"
#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace tracks {

// In-window Printable Setlist dialog:
// - Left sidebar: songs in set order with include/exclude checkboxes, key/capo/page badges,
//   and click-to-jump navigation.
// - Right top toolbar: per-song Key, Capo, Font Size (A-/A+/Fit 1 Page), 2 Columns,
//   Reset to Song Defaults, and Save to Song.
// - Right viewport: vertically stacked A4 portrait sheets for all included songs with
//   single-batch native macOS Print / Save-as-PDF export.
class SetlistPrintDialogComponent : public juce::Component,
                                    private juce::ListBoxModel {
public:
    SetlistPrintDialogComponent(const Setlist& setlist, DatabaseService& db);
    ~SetlistPrintDialogComponent() override;

    int getSongCount() const { return static_cast<int>(items_.size()); }
    int getSelectedSongIndex() const { return selectedIndex_; }
    void selectSong(int index, bool scrollToPage = true);

    int getTotalPacketPageCount() const;
    int getSongPageCount(int index) const;
    bool isSongIncluded(int index) const;
    void setSongIncluded(int index, bool included);

    bool isSelectedSongTwoColumns() const;
    void setSelectedSongColumns(bool twoColumns);
    float getSelectedSongFontSizePt() const;
    void setSelectedSongFontSizePt(float pt);
    void fitSelectedSongToOnePage();
    int getSelectedSongCapoFret() const;
    void setSelectedSongCapoFret(int fret);
    std::string getSelectedSongKey() const;
    void setSelectedSongKey(const std::string& keyName);
    bool selectedSongHasSetOverride() const;
    void resetSelectedSongOverrides();
    void saveSelectedSongSettingsToLibrary();

    int getViewportScrollY() const { return viewport_.getViewPositionY(); }
    std::vector<juce::Image> renderAllIncludedPages(int widthPx = 1654, int heightPx = 2339) const;
    void printPacket();

    std::function<void(int entryIndex, const SetlistEntry& updatedEntry)> onEntryPrintSettingsChanged;
    std::function<void(int64_t songId, const SongPrintSettings& newSongDefaults)> onSongPrintSettingsSaved;
    std::function<void()> onCloseClicked;

    void paint(juce::Graphics& g) override;
    void resized() override;
    bool keyPressed(const juce::KeyPress& key) override;

private:
    struct SongPrintItem {
        SetlistEntry entry;
        bool hasChart = false;
        ChordProDocument document;
        std::string title;
        std::string artist;
        std::string tempo;
        std::string timeSig;
        std::string baseKey;         // Chart's native key (for transposition math)
        std::string setEffectiveKey; // Setlist entry's effective key
        std::string resolvedKey;     // Effective key rendered on this printable sheet
        int resolvedCapoFret = 0;
        float resolvedFontSizePt = 10.5f;
        bool resolvedTwoColumns = false;
        PrintableA4SheetEngine engine;
        int firstGlobalPageIndex = -1;
        int pageCount = 0;
    };

    class StackedSetCanvas;

    // ListBoxModel for left sidebar
    int getNumRows() override;
    void paintListBoxItem(int rowNumber, juce::Graphics& g, int width, int height, bool rowIsSelected) override;
    void listBoxItemClicked(int row, const juce::MouseEvent& e) override;

    void loadSetlistItems();
    void rebuildItemLayout(SongPrintItem& item, int songIndex);
    void rebuildStackedPacket(bool preserveScroll = true);
    void persistEntryOverrides(int index);
    void syncPerSongControls();
    void updateCapoComboForSelected();
    void updatePacketSummary();
    void jumpToSongPage(int index);

    Setlist setlist_;
    DatabaseService& db_;
    std::vector<SongPrintItem> items_;
    int selectedIndex_ = -1;
    bool updatingControls_ = false;

    // Top header actions
    juce::TextButton printPdfBtn_{"Print / PDF..."};
    juce::TextButton closeBtn_{"Close"};

    // Left sidebar
    juce::Label sidebarTitleLabel_{{}, "SONGS IN SET"};
    juce::ListBox songListBox_;

    // Right per-song toolbar controls
    juce::Label keyLabel_{{}, "Key:"};
    juce::ComboBox keyCombo_;
    juce::TextButton transposeDownBtn_{"-"};
    juce::TextButton transposeUpBtn_{"+"};
    juce::TextButton resetKeyBtn_{"Set Key"};
    juce::Label capoLabel_{{}, "Capo:"};
    juce::ComboBox capoCombo_;
    juce::TextButton saveToSongBtn_{"Save to Song"};
    juce::TextButton resetOverridesBtn_{"Reset"};

    juce::TextButton fontDownBtn_{"A-"};
    juce::TextButton fontUpBtn_{"A+"};
    juce::ToggleButton twoColToggle_{"2 Columns"};
    juce::TextButton fitOnePageBtn_{"Fit 1 Page"};
    juce::Label songPageBadgeLabel_;
    juce::Label selectedSongStatusLabel_;

    // Stacked A4 viewport & canvas
    juce::Viewport viewport_;
    std::unique_ptr<StackedSetCanvas> stackedCanvas_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SetlistPrintDialogComponent)
};

} // namespace tracks
