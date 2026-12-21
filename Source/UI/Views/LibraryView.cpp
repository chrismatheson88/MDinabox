#include "LibraryView.h"
#include "../../Common/AppTheme.h"
#include "../../Models/ChordProParser.h"
#include "../../Audio/SectionJumpUtils.h"
#include "../../Services/ChordProService.h"
#include "../Widgets/AnchorWaveformComponent.h"
#include "../Widgets/ArrangementEditorDialog.h"
#include "../Widgets/ChordSheetViewerComponent.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <iomanip>
#include <sstream>

namespace tracks {

namespace {

std::string toLowerNorm(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    bool prevSpace = true;
    for (unsigned char c : s) {
        if (std::isspace(c)) {
            if (!prevSpace) {
                out.push_back(' ');
                prevSpace = true;
            }
        } else {
            out.push_back(static_cast<char>(std::tolower(c)));
            prevSpace = false;
        }
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

std::vector<std::string> splitSearchTokens(const std::string& norm) {
    std::vector<std::string> tokens;
    size_t pos = 0;
    while (pos < norm.size()) {
        size_t next = norm.find(' ', pos);
        if (next == std::string::npos) {
            tokens.push_back(norm.substr(pos));
            break;
        }
        if (next > pos) tokens.push_back(norm.substr(pos, next - pos));
        pos = next + 1;
    }
    return tokens;
}

} // namespace

class LibraryView::RowAddToSetOverlay : public juce::Component {
public:
    explicit RowAddToSetOverlay(LibraryView& owner) : owner_(owner) {
        addButton_.onClick = [this]() {
            const int row = rowIndex_;
            juce::Component::SafePointer<LibraryView> safeOwner(&owner_);
            juce::Component::SafePointer<juce::Component> safeBtn(&addButton_);
            juce::MessageManager::callAsync([safeOwner, safeBtn, row]() {
                if (safeOwner != nullptr) {
                    safeOwner->handleAddSongRowToSetClick(row, safeBtn.getComponent());
                }
            });
        };
        addAndMakeVisible(addButton_);
    }

    void setRowIndex(int rowIndex) {
        rowIndex_ = rowIndex;
    }

    bool hitTest(int x, int y) override {
        return addButton_.getBounds().expanded(2).contains(x, y);
    }

    void resized() override {
        constexpr int kBtnW = 20;
        constexpr int kRightGap = 5;
        constexpr int kTopGap = 5;
        constexpr int kBottomGap = 6; // leaves 5px gap above the 1px bottom row divider
        const int x = std::max(0, getWidth() - kBtnW - kRightGap);
        const int h = std::max(18, getHeight() - kTopGap - kBottomGap);
        addButton_.setBounds(x, kTopGap, kBtnW, h);
    }

private:
    class AddPlusButton : public juce::Button {
    public:
        AddPlusButton() : juce::Button("Add song to set") {
            setWantsKeyboardFocus(false);
            setTooltip("Add song to a setlist");
            setMouseCursor(juce::MouseCursor::PointingHandCursor);
        }

        void paintButton(juce::Graphics& g, bool shouldDrawButtonAsHighlighted, bool shouldDrawButtonAsDown) override {
            auto bounds = getLocalBounds().toFloat().reduced(0.5f);
            juce::Colour bg = AppTheme::bgPanel.withAlpha(0.55f);
            juce::Colour border = AppTheme::borderCol.brighter(0.08f);
            juce::Colour plusCol = AppTheme::textMuted.brighter(0.25f);

            if (shouldDrawButtonAsDown) {
                bg = AppTheme::primaryBlue.darker(0.18f);
                border = AppTheme::primaryBlue;
                plusCol = juce::Colours::white;
            } else if (shouldDrawButtonAsHighlighted) {
                bg = AppTheme::primaryBlue.withAlpha(0.75f);
                border = AppTheme::primaryBlue;
                plusCol = juce::Colours::white;
            }

            g.setColour(bg);
            g.fillRoundedRectangle(bounds, 3.5f);
            g.setColour(border);
            g.drawRoundedRectangle(bounds, 3.5f, 1.0f);

            const float cx = bounds.getCentreX();
            const float cy = bounds.getCentreY();
            const float arm = 3.8f;
            g.setColour(plusCol);
            g.drawLine(cx - arm, cy, cx + arm, cy, 1.7f);
            g.drawLine(cx, cy - arm, cx, cy + arm, 1.7f);
        }
    };

    LibraryView& owner_;
    AddPlusButton addButton_;
    int rowIndex_ = -1;
};

LibraryView::LibraryView(DatabaseService& db, AudioEngine& audioEngine)
    : db_(db), audioEngine_(audioEngine) {
    setOpaque(true);

    // Search bar above song list
    searchEditor_.setJustification(juce::Justification::centredLeft);
    searchEditor_.setTextToShowWhenEmpty("Search songs...", AppTheme::textMuted.withAlpha(0.65f));
    searchEditor_.onTextChange = [this]() {
        const bool hasText = searchEditor_.getText().isNotEmpty();
        if (searchClearButton_.isVisible() != hasText) {
            searchClearButton_.setVisible(hasText);
            resized();
        }
        applySongFilter(false);
    };
    searchEditor_.onEscapeKey = [this]() {
        if (searchEditor_.getText().isNotEmpty()) {
            searchEditor_.setText("", true);
        }
    };
    searchEditor_.onReturnKey = [this]() {
        if (!songs_.empty()) {
            songListBox_.selectRow(0, false, true);
            selectedRowsChanged(0);
        }
    };
    addAndMakeVisible(searchEditor_);

    searchClearButton_.setColour(juce::TextButton::buttonColourId, AppTheme::bgInput);
    searchClearButton_.setTooltip("Clear search");
    searchClearButton_.setVisible(false);
    searchClearButton_.onClick = [this]() {
        searchEditor_.setText("", true);
        searchEditor_.grabKeyboardFocus();
    };
    addChildComponent(searchClearButton_);

    // Song List
    songListBox_.setModel(this);
    songListBox_.setRowHeight(36);
    addAndMakeVisible(songListBox_);

    newSongButton_.setTooltip("Create a new song manually or import song details from a ChordPro file");
    newSongButton_.onClick = [this]() { handleNewSongClick(); };
    addAndMakeVisible(newSongButton_);

    deleteSongButton_.setColour(juce::TextButton::buttonColourId, AppTheme::dangerRed);
    deleteSongButton_.onClick = [this]() {
        if (!currentSong_ || !currentSong_->id.has_value()) return;

        const int64_t songId = *currentSong_->id;
        const juce::String songTitle = currentSong_->title.empty() ? "Untitled Song" : juce::String(currentSong_->title);
        juce::String details = "Are you sure you want to delete \"" + songTitle + "\" from your library?\n\n"
                               "This will permanently delete its arrangements, attached audio files, chord sheet, and remove it from any sets.";

        juce::Component::SafePointer<LibraryView> safeThis(this);
        juce::AlertWindow::showOkCancelBox(
            juce::MessageBoxIconType::WarningIcon,
            "Delete Song",
            details,
            "Delete",
            "Cancel",
            this,
            juce::ModalCallbackFunction::create([safeThis, songId](int result) {
                if (safeThis == nullptr || result == 0) return;
                if (!safeThis->currentSong_ || !safeThis->currentSong_->id.has_value() ||
                    *safeThis->currentSong_->id != songId) {
                    return;
                }
                std::vector<std::string> chordPathsToDelete;
                for (const auto& cs : safeThis->currentSong_->chordSheets) {
                    if (!cs.filePath.empty()) chordPathsToDelete.push_back(cs.filePath);
                }
                if (!safeThis->currentSong_->chordSheetPath.empty()) {
                    chordPathsToDelete.push_back(safeThis->currentSong_->chordSheetPath);
                }
                safeThis->stopTimer();
                safeThis->hasPendingAutoSave_ = false;
                safeThis->chordSheetWindow_.reset();
                safeThis->audioEngine_.invalidateCachedSong(songId);
                safeThis->db_.deleteSong(songId);
                AudioAttachmentService::removeSongStorage(songId);
                for (const auto& cp : chordPathsToDelete) {
                    ChordProService::removeChordSheetFile(cp);
                }
                ChordProService::removeSongChordSheet(songId);
                safeThis->clearEditor();
                safeThis->refreshSongList();
            }));
    };
    addAndMakeVisible(deleteSongButton_);

    // Editor fields (headerLabel_, addToSetButton_, and titleLabel_ hidden; titleEditor_ serves as the top editable title)
    headerLabel_.setFont(juce::Font(juce::FontOptions(18.0f, juce::Font::bold)));
    headerLabel_.setColour(juce::Label::textColourId, AppTheme::textLight);
    addChildComponent(headerLabel_);

    autoSaveStatusLabel_.setFont(juce::Font(juce::FontOptions(11.5f, juce::Font::plain)));
    autoSaveStatusLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
    autoSaveStatusLabel_.setJustificationType(juce::Justification::centredRight);
    addAndMakeVisible(autoSaveStatusLabel_);

    addToSetButton_.setWantsKeyboardFocus(false);
    addToSetButton_.setColour(juce::TextButton::buttonColourId, AppTheme::tabLiveAccent.darker(0.15f));
    addToSetButton_.setColour(juce::TextButton::textColourOffId, juce::Colours::white);
    addToSetButton_.setTooltip("Add this song (and selected arrangement) straight to a setlist");
    addToSetButton_.setEnabled(false);
    addToSetButton_.onClick = [this]() { handleAddToSetClick(); };
    addChildComponent(addToSetButton_);

    auto setupField = [this](juce::Label& lbl, juce::TextEditor& ed, bool flushOnReturn) {
        lbl.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::bold)));
        lbl.setColour(juce::Label::textColourId, AppTheme::textMuted);
        addAndMakeVisible(lbl);

        ed.onTextChange = [this]() {
            if (!isLoadingToEditor_) scheduleAutoSave();
        };
        ed.onFocusLost = [this]() {
            if (!isLoadingToEditor_ && hasPendingAutoSave_) {
                flushPendingAutoSave();
            }
        };
        if (flushOnReturn) {
            ed.onReturnKey = [this]() {
                if (!isLoadingToEditor_) {
                    flushPendingAutoSave();
                }
            };
        }
        addAndMakeVisible(ed);
    };

    setupField(titleLabel_, titleEditor_, true);
    titleLabel_.setJustificationType(juce::Justification::topLeft);
    titleLabel_.setBorderSize(juce::BorderSize<int>(8, 2, 0, 2));
    titleEditor_.setMultiLine(true, true);
    titleEditor_.setReturnKeyStartsNewLine(false);
    titleEditor_.setScrollbarsShown(false);
    titleEditor_.setFont(juce::Font(juce::FontOptions(18.0f, juce::Font::bold)));
    titleEditor_.setColour(juce::TextEditor::textColourId, AppTheme::textLight);
    titleEditor_.setTextToShowWhenEmpty("Song Title", AppTheme::textMuted.withAlpha(0.55f));
    titleEditor_.onTextChange = [this]() {
        if (!isLoadingToEditor_) {
            resized();
            scheduleAutoSave();
        }
    };
    setupField(artistLabel_, artistEditor_, true);
    setupField(tempoLabel_, tempoEditor_, true);

    tempoTapButton_.setWantsKeyboardFocus(false);
    tempoTapButton_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel);
    tempoTapButton_.setTooltip("Tap repeatedly to set song tempo");
    tempoTapButton_.onClick = [this]() {
        if (auto bpm = tapTempoTracker_.tapNow(20, 300); bpm.has_value()) {
            tempoEditor_.setText(juce::String(*bpm), false);
            if (!isLoadingToEditor_) {
                scheduleAutoSave();
            }
        }
    };
    addAndMakeVisible(tempoTapButton_);

    setupField(notesLabel_, notesEditor_, false);
    notesEditor_.setMultiLine(true);
    notesEditor_.setReturnKeyStartsNewLine(true);

    // Chord Sheets (ChordPro) row
    chordSheetLabel_.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::bold)));
    chordSheetLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
    addAndMakeVisible(chordSheetLabel_);

    chordSheetPicker_.setWantsKeyboardFocus(false);
    chordSheetPicker_.setTextWhenNoChoicesAvailable("None attached");
    chordSheetPicker_.setTextWhenNothingSelected("None attached");
    chordSheetPicker_.onChange = [this]() {
        if (isLoadingToEditor_) return;
        const int selId = chordSheetPicker_.getSelectedId();
        if (selId > 0) {
            selectedChordSheetIndex_ = selId - 1;
            updateChordSheetControls();
        }
    };
    addAndMakeVisible(chordSheetPicker_);

    viewChordSheetButton_.setWantsKeyboardFocus(false);
    viewChordSheetButton_.setColour(juce::TextButton::buttonColourId, AppTheme::primaryBlue);
    viewChordSheetButton_.setTooltip("Open formatted ChordPro chart viewer for the selected sheet");
    viewChordSheetButton_.setEnabled(false);
    viewChordSheetButton_.onClick = [this]() { handleViewChordSheet(); };
    addAndMakeVisible(viewChordSheetButton_);

    editChordSheetButton_.setWantsKeyboardFocus(false);
    editChordSheetButton_.setColour(juce::TextButton::buttonColourId, AppTheme::accentGreen.darker(0.25f));
    editChordSheetButton_.setTooltip("Edit the selected chord sheet or create a new one");
    editChordSheetButton_.onClick = [this]() { handleEditOrCreateChordSheet(); };
    addAndMakeVisible(editChordSheetButton_);

    addChordSheetButton_.setWantsKeyboardFocus(false);
    addChordSheetButton_.setTooltip("Import another ChordPro file, create a new chart, or replace the selected sheet");
    addChordSheetButton_.onClick = [this]() { handleAddChordSheetMenu(); };
    addAndMakeVisible(addChordSheetButton_);

    removeChordSheetButton_.setWantsKeyboardFocus(false);
    removeChordSheetButton_.setColour(juce::TextButton::buttonColourId, AppTheme::dangerRed);
    removeChordSheetButton_.setTooltip("Remove the selected chord sheet from this song");
    removeChordSheetButton_.setEnabled(false);
    removeChordSheetButton_.onClick = [this]() { handleRemoveChordSheet(); };
    addAndMakeVisible(removeChordSheetButton_);

    // Key ComboBox
    keyLabel_.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::bold)));
    keyLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
    addAndMakeVisible(keyLabel_);

    const char* keys[] = { "C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B",
                           "Am", "Bbm", "Bm", "Cm", "C#m", "Dm", "Ebm", "Em", "Fm", "F#m", "Gm", "Abm" };
    int kid = 1;
    for (const char* k : keys) {
        keyBox_.addItem(k, kid++);
    }
    keyBox_.onChange = [this]() {
        if (!isLoadingToEditor_) {
            stopTimer();
            saveCurrentSong(false, false);
        }
    };
    addAndMakeVisible(keyBox_);

    // Time Signature ComboBox
    timeSigLabel_.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::bold)));
    timeSigLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
    addAndMakeVisible(timeSigLabel_);

    const char* sigs[] = { "4/4", "3/4", "6/8", "12/8", "2/4", "5/4", "7/8" };
    int sid = 1;
    for (const char* s : sigs) {
        timeSigBox_.addItem(s, sid++);
    }
    timeSigBox_.onChange = [this]() {
        if (!isLoadingToEditor_) {
            stopTimer();
            saveCurrentSong(false, false);
        }
    };
    addAndMakeVisible(timeSigBox_);

    // Arrangements header & controls
    attachmentHeader_.setFont(juce::Font(juce::FontOptions(14.0f, juce::Font::bold)));
    attachmentHeader_.setColour(juce::Label::textColourId, AppTheme::textLight);
    addAndMakeVisible(attachmentHeader_);

    arrangementPicker_.setTextWhenNoChoicesAvailable("No arrangements");
    arrangementPicker_.setTextWhenNothingSelected("No arrangements");
    arrangementPicker_.onChange = [this]() {
        int idx = arrangementPicker_.getSelectedItemIndex();
        if (idx >= 0 && idx < static_cast<int>(pendingArrangements_.size())) {
            selectedArrangementIndex_ = idx;
            setAttachmentWarning("");
            updateAttachmentStatusAndButtons();
            rebuildTrackWidgets();
            refreshEmbeddedChordPreview();
        }
    };
    addAndMakeVisible(arrangementPicker_);

    attachFolderButton_.onClick = [this]() { handleChooseFolder(); };
    addAndMakeVisible(attachFolderButton_);

    editArrangementButton_.setEnabled(false);
    editArrangementButton_.onClick = [this]() { handleEditArrangement(); };
    addAndMakeVisible(editArrangementButton_);

    duplicateArrangementButton_.setEnabled(false);
    duplicateArrangementButton_.setTooltip("Create a new arrangement pre-populated from the selected arrangement");
    duplicateArrangementButton_.onClick = [this]() { handleDuplicateArrangement(); };
    addAndMakeVisible(duplicateArrangementButton_);

    removeArrangementButton_.setColour(juce::TextButton::buttonColourId, AppTheme::dangerRed);
    removeArrangementButton_.setEnabled(false);
    removeArrangementButton_.onClick = [this]() { handleRemoveArrangement(); };
    addAndMakeVisible(removeArrangementButton_);

    attachmentStatusLabel_.setFont(juce::Font(juce::FontOptions(11.0f, juce::Font::plain)));
    attachmentStatusLabel_.setColour(juce::Label::textColourId, AppTheme::warningAmber);
    attachmentStatusLabel_.setJustificationType(juce::Justification::topLeft);
    attachmentStatusLabel_.setMinimumHorizontalScale(1.0f);
    addAndMakeVisible(attachmentStatusLabel_);

    attachmentWarningBox_.setMultiLine(true, true);
    attachmentWarningBox_.setReadOnly(true);
    attachmentWarningBox_.setScrollbarsShown(true);
    attachmentWarningBox_.setCaretVisible(false);
    attachmentWarningBox_.setFont(juce::Font(juce::FontOptions(11.5f, juce::Font::plain)));
    attachmentWarningBox_.setColour(juce::TextEditor::textColourId, AppTheme::warningAmber);
    attachmentWarningBox_.setColour(juce::TextEditor::backgroundColourId, AppTheme::warningAmber.withAlpha(0.10f));
    attachmentWarningBox_.setColour(juce::TextEditor::outlineColourId, AppTheme::warningAmber.withAlpha(0.55f));
    attachmentWarningBox_.setColour(juce::TextEditor::focusedOutlineColourId, AppTheme::warningAmber.withAlpha(0.75f));
    attachmentWarningBox_.setVisible(false);
    addChildComponent(attachmentWarningBox_);

    // Tracks viewport
    tracksViewport_.setScrollBarsShown(true, false);
    addAndMakeVisible(tracksViewport_);

    refreshSongList();
}

LibraryView::~LibraryView() {
    songListBox_.setModel(nullptr);
    chordSheetWindow_.reset();
    flushPendingAutoSave();
    stopTimer();
}

void LibraryView::refreshSongList() {
    allSongs_ = db_.listSongs();
    applySongFilter(true);
}

void LibraryView::applySongFilter(bool allowAutoSelectFirst) {
    const std::string query = toLowerNorm(searchEditor_.getText().toStdString());
    if (query.empty()) {
        songs_ = allSongs_;
    } else {
        auto tokens = splitSearchTokens(query);
        std::vector<Song> prefixMatches;
        std::vector<Song> titleMatches;
        std::vector<Song> otherMatches;

        for (const auto& s : allSongs_) {
            const std::string lowerTitle = toLowerNorm(s.title);
            const std::string lowerHaystack = toLowerNorm(s.title + " " + s.artist + " " + s.key + " " + s.notes);

            bool allTokensMatch = true;
            for (const auto& tok : tokens) {
                if (lowerHaystack.find(tok) == std::string::npos) {
                    allTokensMatch = false;
                    break;
                }
            }
            if (!allTokensMatch) continue;

            if (lowerTitle.rfind(query, 0) == 0) {
                prefixMatches.push_back(s);
            } else if (lowerTitle.find(query) != std::string::npos) {
                titleMatches.push_back(s);
            } else {
                otherMatches.push_back(s);
            }
        }

        songs_.clear();
        songs_.reserve(prefixMatches.size() + titleMatches.size() + otherMatches.size());
        songs_.insert(songs_.end(), prefixMatches.begin(), prefixMatches.end());
        songs_.insert(songs_.end(), titleMatches.begin(), titleMatches.end());
        songs_.insert(songs_.end(), otherMatches.begin(), otherMatches.end());
    }

    songListBox_.updateContent();

    if (allSongs_.empty()) {
        songListBox_.deselectAllRows();
        if (currentSong_.has_value()) {
            clearEditor();
        }
        songListBox_.repaint();
        return;
    }

    int visibleMatchIdx = -1;
    bool currentExistsInLibrary = false;
    if (currentSong_.has_value() && currentSong_->id.has_value()) {
        for (size_t i = 0; i < songs_.size(); ++i) {
            if (songs_[i].id.has_value() && *songs_[i].id == *currentSong_->id) {
                visibleMatchIdx = static_cast<int>(i);
                break;
            }
        }
        for (const auto& s : allSongs_) {
            if (s.id.has_value() && *s.id == *currentSong_->id) {
                currentExistsInLibrary = true;
                break;
            }
        }
    }

    if (visibleMatchIdx >= 0) {
        if (songListBox_.getSelectedRow() != visibleMatchIdx) {
            juce::SparseSet<int> sel;
            sel.addRange({ visibleMatchIdx, visibleMatchIdx + 1 });
            songListBox_.setSelectedRows(sel, juce::dontSendNotification);
        }
    } else if (currentExistsInLibrary) {
        // Current song still exists in library, just hidden by current search filter
        songListBox_.deselectAllRows();
    } else if (allowAutoSelectFirst) {
        if (!songs_.empty()) {
            currentSong_ = songs_[0];
            juce::SparseSet<int> sel;
            sel.addRange({ 0, 1 });
            songListBox_.setSelectedRows(sel, juce::dontSendNotification);
            songListBox_.scrollToEnsureRowIsOnscreen(0);
            loadSongToEditor(*currentSong_);
        } else {
            currentSong_ = allSongs_[0];
            songListBox_.deselectAllRows();
            loadSongToEditor(*currentSong_);
        }
    } else {
        songListBox_.deselectAllRows();
    }

    songListBox_.repaint();
}

void LibraryView::reloadAfterImport() {
    stopTimer();
    hasPendingAutoSave_ = false;
    searchEditor_.setText("", false);
    searchClearButton_.setVisible(false);
    clearEditor();
    songListBox_.deselectAllRows();
    refreshSongList();
    resized();
}

void LibraryView::flushPendingAutoSave() {
    if (isTimerRunning()) {
        stopTimer();
    }
    if (hasPendingAutoSave_) {
        saveCurrentSong(false, true);
    }
}

void LibraryView::setSearchQuery(const std::string& query) {
    searchEditor_.setText(query, false);
    const bool hasText = searchEditor_.getText().isNotEmpty();
    if (searchClearButton_.isVisible() != hasText) {
        searchClearButton_.setVisible(hasText);
        resized();
    }
    applySongFilter(false);
}

void LibraryView::selectSong(int64_t songId) {
    for (size_t i = 0; i < songs_.size(); ++i) {
        if (songs_[i].id.has_value() && *songs_[i].id == songId) {
            songListBox_.selectRow(static_cast<int>(i), false, true);
            selectedRowsChanged(static_cast<int>(i));
            return;
        }
    }
}

void LibraryView::applyTitleEdit(const std::string& newTitle) {
    titleEditor_.setText(newTitle, false);
    scheduleAutoSave();
}

void LibraryView::timerCallback() {
    stopTimer();
    if (hasPendingAutoSave_) {
        saveCurrentSong(false, false);
    }
}

void LibraryView::scheduleAutoSave() {
    hasPendingAutoSave_ = true;
    setAutoSaveStatus("Saving...", AppTheme::textMuted);
    startTimer(450);
}

void LibraryView::setAutoSaveStatus(const juce::String& text, juce::Colour colour) {
    autoSaveStatusLabel_.setText(text, juce::dontSendNotification);
    autoSaveStatusLabel_.setColour(juce::Label::textColourId, colour);
}

int LibraryView::getNumRows() {
    return static_cast<int>(songs_.size());
}

void LibraryView::paintListBoxItem(int rowNumber, juce::Graphics& g, int width, int height, bool rowIsSelected) {
    if (rowNumber < 0 || rowNumber >= static_cast<int>(songs_.size())) return;

    if (rowIsSelected) {
        g.setColour(AppTheme::primaryBlue.withAlpha(0.25f));
        g.fillRect(0, 0, width, height);
        g.setColour(AppTheme::primaryBlue);
        g.drawVerticalLine(0, 0.0f, static_cast<float>(height));
    }

    const auto& s = songs_[static_cast<size_t>(rowNumber)];
    const bool hasChart = !s.chordSheetPath.empty();
    const int actionRightMargin = 29; // space for right-edge '+' add-to-set button
    const int titleRightMargin = actionRightMargin + (hasChart ? 50 : 4);

    g.setFont(juce::Font(juce::FontOptions(13.0f, juce::Font::bold)));
    g.setColour(AppTheme::textLight);
    g.drawText(s.title, 12, 4, std::max(40, width - 12 - titleRightMargin), 16, juce::Justification::centredLeft, true);

    if (hasChart) {
        juce::Rectangle<float> pill(static_cast<float>(width - actionRightMargin - 46), 5.0f, 44.0f, 15.0f);
        g.setColour(AppTheme::primaryBlue.withAlpha(0.22f));
        g.fillRoundedRectangle(pill, 4.0f);
        g.setColour(AppTheme::primaryBlue.withAlpha(0.75f));
        g.drawRoundedRectangle(pill, 4.0f, 1.0f);
        g.setFont(juce::Font(juce::FontOptions(9.5f, juce::Font::bold)));
        g.setColour(AppTheme::primaryBlue.brighter(0.55f));
        g.drawText("CHART", pill.toNearestInt(), juce::Justification::centred, false);
    }

    g.setFont(juce::Font(juce::FontOptions(11.0f, juce::Font::plain)));
    g.setColour(AppTheme::textMuted);
    juce::String subtitle = juce::String(s.artist) + " (" + juce::String(s.tempo) + " BPM, " + juce::String(s.key) + ", " + juce::String(s.timeSignature) + ")";
    g.drawText(subtitle, 12, 20, std::max(40, width - 12 - actionRightMargin - 4), 14, juce::Justification::centredLeft, true);

    g.setColour(AppTheme::borderCol);
    g.drawHorizontalLine(height - 1, 0.0f, static_cast<float>(width));
}

juce::Component* LibraryView::refreshComponentForRow(int rowNumber,
                                                     bool /*isRowSelected*/,
                                                     juce::Component* existingComponentToUpdate) {
    if (rowNumber < 0 || rowNumber >= getNumRows()) {
        delete existingComponentToUpdate;
        return nullptr;
    }

    auto* overlay = dynamic_cast<RowAddToSetOverlay*>(existingComponentToUpdate);
    if (overlay == nullptr) {
        delete existingComponentToUpdate;
        overlay = new RowAddToSetOverlay(*this);
    }
    overlay->setRowIndex(rowNumber);
    return overlay;
}

void LibraryView::selectedRowsChanged(int lastRowSelected) {
    if (lastRowSelected < 0 || lastRowSelected >= static_cast<int>(songs_.size())) return;

    const auto targetId = songs_[static_cast<size_t>(lastRowSelected)].id;
    if (currentSong_.has_value() && currentSong_->id.has_value() && targetId.has_value() &&
        *currentSong_->id == *targetId) {
        return;
    }

    if (hasPendingAutoSave_) {
        flushPendingAutoSave();
    }

    if (targetId.has_value()) {
        for (size_t i = 0; i < songs_.size(); ++i) {
            if (songs_[i].id.has_value() && *songs_[i].id == *targetId) {
                currentSong_ = songs_[i];
                juce::SparseSet<int> sel;
                sel.addRange({ static_cast<int>(i), static_cast<int>(i) + 1 });
                songListBox_.setSelectedRows(sel, juce::dontSendNotification);
                loadSongToEditor(*currentSong_);
                return;
            }
        }
    }

    if (lastRowSelected >= 0 && lastRowSelected < static_cast<int>(songs_.size())) {
        currentSong_ = songs_[static_cast<size_t>(lastRowSelected)];
        loadSongToEditor(*currentSong_);
    }
}

void LibraryView::loadSongToEditor(const Song& song) {
    isLoadingToEditor_ = true;
    stopTimer();
    tapTempoTracker_.reset();
    hasPendingAutoSave_ = false;

    headerLabel_.setText("Edit Song: " + song.title, juce::dontSendNotification);
    titleEditor_.setText(song.title, false);
    titleEditor_.applyFontToAllText(titleEditor_.getFont(), true);
    artistEditor_.setText(song.artist, false);
    tempoEditor_.setText(juce::String(song.tempo), false);

    keyBox_.setText(song.key, juce::dontSendNotification);
    timeSigBox_.setText(song.timeSignature, juce::dontSendNotification);
    notesEditor_.setText(song.notes, false);

    pendingArrangements_ = song.arrangements;
    if (pendingArrangements_.empty() && (!song.tracks.empty() || !song.sections.empty() || !song.tempoPoints.empty())) {
        SongArrangement fallback;
        fallback.name = "Main";
        fallback.tempo = song.tempo;
        fallback.key = song.key;
        fallback.timeSignature = song.timeSignature;
        fallback.tracks = song.tracks;
        fallback.sections = song.sections;
        fallback.tempoPoints = song.tempoPoints;
        fallback.audioAnchorSeconds = song.audioAnchorSeconds;
        fallback.audioAnchorBar = song.audioAnchorBar;
        pendingArrangements_.push_back(std::move(fallback));
    }
    removedArrangementIds_.clear();
    selectedArrangementIndex_ = pendingArrangements_.empty() ? -1 : 0;
    selectedChordSheetIndex_ = song.chordSheets.empty() ? -1 : 0;
    tracksModified_ = false;
    setAttachmentWarning("");
    refreshArrangementPicker();
    updateAttachmentStatusAndButtons();
    updateChordSheetControls();
    rebuildTrackWidgets();
    addToSetButton_.setEnabled(song.id.has_value());
    setAutoSaveStatus("Saved", AppTheme::textMuted.withAlpha(0.75f));
    isLoadingToEditor_ = false;
    resized();
}

void LibraryView::clearEditor() {
    isLoadingToEditor_ = true;
    stopTimer();
    tapTempoTracker_.reset();
    hasPendingAutoSave_ = false;

    currentSong_ = std::nullopt;
    addToSetButton_.setEnabled(false);
    headerLabel_.setText("Create New Song", juce::dontSendNotification);
    titleEditor_.setText("", false);
    artistEditor_.setText("", false);
    tempoEditor_.setText("120", false);
    keyBox_.setText("C", juce::dontSendNotification);
    timeSigBox_.setText("4/4", juce::dontSendNotification);
    notesEditor_.setText("", false);
    pendingArrangements_.clear();
    removedArrangementIds_.clear();
    selectedArrangementIndex_ = -1;
    selectedChordSheetIndex_ = -1;
    tracksModified_ = false;
    setAttachmentWarning("");
    refreshArrangementPicker();
    updateAttachmentStatusAndButtons();
    updateChordSheetControls();
    rebuildTrackWidgets();
    setAutoSaveStatus("", AppTheme::textMuted);
    isLoadingToEditor_ = false;
    resized();
}

void LibraryView::refreshArrangementPicker() {
    arrangementPicker_.clear(juce::dontSendNotification);
    for (size_t i = 0; i < pendingArrangements_.size(); ++i) {
        arrangementPicker_.addItem(pendingArrangements_[i].toDisplayLabel(), static_cast<int>(i + 1));
    }
    if (pendingArrangements_.empty()) {
        selectedArrangementIndex_ = -1;
        arrangementPicker_.setSelectedId(0, juce::dontSendNotification);
        arrangementPicker_.setEnabled(false);
    } else {
        if (selectedArrangementIndex_ < 0 || selectedArrangementIndex_ >= static_cast<int>(pendingArrangements_.size())) {
            selectedArrangementIndex_ = 0;
        }
        arrangementPicker_.setEnabled(true);
        arrangementPicker_.setSelectedId(selectedArrangementIndex_ + 1, juce::dontSendNotification);
    }
}

void LibraryView::updateAttachmentStatusAndButtons() {
    const bool hasSelection = (selectedArrangementIndex_ >= 0 &&
                               selectedArrangementIndex_ < static_cast<int>(pendingArrangements_.size()));
    editArrangementButton_.setEnabled(hasSelection);
    duplicateArrangementButton_.setEnabled(hasSelection);
    removeArrangementButton_.setEnabled(hasSelection);

    if (!hasSelection) {
        attachmentStatusLabel_.setText("", juce::dontSendNotification);
        return;
    }

    const auto& arr = pendingArrangements_[static_cast<size_t>(selectedArrangementIndex_)];

    juce::String status;
    if (arr.tracks.empty()) {
        status = "Click / Guide only";
    } else {
        status = juce::String(arr.tracks.size()) + " audio file(s)";
    }
    status += "  |  " + juce::String(arr.tempo) + " BPM, Key: " + juce::String(arr.key.empty() ? "C" : arr.key) +
              ", " + juce::String(arr.timeSignature.empty() ? "4/4" : arr.timeSignature);
    if (!arr.sections.empty()) {
        int totalBars = 0;
        for (const auto& sec : arr.sections) {
            totalBars += std::max(1, sec.lengthBars);
        }
        status += "  |  " + juce::String(arr.sections.size()) +
                  (arr.sections.size() == 1 ? " section (" : " sections (") +
                  juce::String(totalBars) + " bars)";
    }
    if (!arr.tempoPoints.empty()) {
        int tempoCount = 0;
        int meterCount = 0;
        for (const auto& pt : arr.tempoPoints) {
            if (pt.hasTempoChange()) ++tempoCount;
            if (pt.hasTimeSignatureChange()) ++meterCount;
        }
        juce::String tmSummary;
        if (tempoCount > 0) {
            tmSummary += juce::String(tempoCount) + " tempo";
        }
        if (meterCount > 0) {
            if (tmSummary.isNotEmpty()) tmSummary += ", ";
            tmSummary += juce::String(meterCount) + " meter";
        }
        if (tmSummary.isEmpty()) {
            tmSummary = juce::String(arr.tempoPoints.size());
        }
        status += "  |  " + tmSummary +
                  ((tempoCount + meterCount == 1) ? " change" : " changes");
    }
    if (arr.audioAnchorSeconds > 1e-4 || arr.audioAnchorBar > 1) {
        status += "  |  Anchor: Bar " + juce::String(std::max(1, arr.audioAnchorBar)) +
                  " @ " + juce::String(AnchorWaveformComponent::formatTimestamp(arr.audioAnchorSeconds));
    }
    attachmentStatusLabel_.setText(status, juce::dontSendNotification);
}

void LibraryView::setAttachmentWarning(const juce::String& warningText) {
    const bool show = warningText.trim().isNotEmpty();
    attachmentWarningBox_.setText(warningText, false);
    attachmentWarningBox_.setCaretPosition(0);
    if (attachmentWarningBox_.isVisible() != show) {
        attachmentWarningBox_.setVisible(show);
        resized();
    }
}

void LibraryView::handleRemoveArrangement() {
    if (selectedArrangementIndex_ < 0 ||
        selectedArrangementIndex_ >= static_cast<int>(pendingArrangements_.size())) {
        return;
    }

    const int targetIdx = selectedArrangementIndex_;
    const auto& targetArr = pendingArrangements_[static_cast<size_t>(targetIdx)];
    const std::optional<int64_t> targetId = targetArr.id;
    const juce::String arrName = targetArr.name.empty() ? "Main" : juce::String(targetArr.name);

    juce::String details = "Are you sure you want to remove the arrangement \"" + arrName + "\"?";
    if (!targetArr.tracks.empty()) {
        details += "\n\nThis will also permanently delete its " + juce::String(targetArr.tracks.size()) +
                   " attached audio file(s), along with any sections and tempo changes.";
    } else if (!targetArr.sections.empty() || !targetArr.tempoPoints.empty()) {
        details += "\n\nThis will also remove its sections and tempo map.";
    }

    juce::Component::SafePointer<LibraryView> safeThis(this);
    juce::AlertWindow::showOkCancelBox(
        juce::MessageBoxIconType::WarningIcon,
        "Remove Arrangement",
        details,
        "Remove",
        "Cancel",
        this,
        juce::ModalCallbackFunction::create([safeThis, targetIdx, targetId](int result) {
            if (safeThis == nullptr || result == 0) return;

            int removeIdx = -1;
            if (targetId.has_value()) {
                for (size_t i = 0; i < safeThis->pendingArrangements_.size(); ++i) {
                    if (safeThis->pendingArrangements_[i].id.has_value() &&
                        *safeThis->pendingArrangements_[i].id == *targetId) {
                        removeIdx = static_cast<int>(i);
                        break;
                    }
                }
            } else if (targetIdx >= 0 && targetIdx < static_cast<int>(safeThis->pendingArrangements_.size())) {
                removeIdx = targetIdx;
            }
            if (removeIdx < 0) return;

            safeThis->stopTimer();
            safeThis->setAttachmentWarning("");
            const auto& removed = safeThis->pendingArrangements_[static_cast<size_t>(removeIdx)];
            if (removed.id.has_value()) {
                safeThis->removedArrangementIds_.push_back(*removed.id);
            }
            safeThis->pendingArrangements_.erase(safeThis->pendingArrangements_.begin() + removeIdx);
            if (safeThis->selectedArrangementIndex_ >= static_cast<int>(safeThis->pendingArrangements_.size())) {
                safeThis->selectedArrangementIndex_ = static_cast<int>(safeThis->pendingArrangements_.size()) - 1;
            }
            safeThis->tracksModified_ = true;
            safeThis->saveCurrentSong(true, false);
        }));
}

void LibraryView::handleChooseFolder() {
    flushPendingAutoSave();
    openArrangementDialog(std::nullopt);
}

void LibraryView::handleEditArrangement() {
    if (selectedArrangementIndex_ < 0 ||
        selectedArrangementIndex_ >= static_cast<int>(pendingArrangements_.size())) {
        return;
    }
    flushPendingAutoSave();
    openArrangementDialog(selectedArrangementIndex_);
}

void LibraryView::handleDuplicateArrangement() {
    if (selectedArrangementIndex_ < 0 ||
        selectedArrangementIndex_ >= static_cast<int>(pendingArrangements_.size())) {
        return;
    }
    flushPendingAutoSave();
    openArrangementDialog(std::nullopt, nullptr, selectedArrangementIndex_);
}

SongArrangement LibraryView::makeDuplicateArrangementSeed(const SongArrangement& source) {
    SongArrangement copy = source;
    copy.id = std::nullopt;
    const std::string baseName = source.name.empty() ? "Main" : source.name;
    copy.name = baseName + " copy";
    for (auto& track : copy.tracks) {
        track.id = std::nullopt;
    }
    for (auto& sec : copy.sections) {
        sec.id = std::nullopt;
    }
    for (auto& pt : copy.tempoPoints) {
        pt.id = std::nullopt;
    }
    return copy;
}

bool LibraryView::openEditArrangementDialogForSong(int64_t songId,
                                                   std::optional<int64_t> arrangementId,
                                                   std::function<void()> onSaved) {
    flushPendingAutoSave();
    refreshSongList();
    selectSong(songId);
    if (!currentSong_.has_value() || !currentSong_->id.has_value() || *currentSong_->id != songId) {
        setSearchQuery("");
        selectSong(songId);
    }
    if (!currentSong_.has_value() || !currentSong_->id.has_value() || *currentSong_->id != songId) {
        return false;
    }
    if (pendingArrangements_.empty()) {
        return false;
    }

    int targetIdx = 0;
    if (arrangementId.has_value()) {
        for (size_t i = 0; i < pendingArrangements_.size(); ++i) {
            if (pendingArrangements_[i].id.has_value() && *pendingArrangements_[i].id == *arrangementId) {
                targetIdx = static_cast<int>(i);
                break;
            }
        }
    }
    selectedArrangementIndex_ = targetIdx;
    arrangementPicker_.setSelectedId(targetIdx + 1, juce::dontSendNotification);
    updateAttachmentStatusAndButtons();
    openArrangementDialog(targetIdx, std::move(onSaved));
    return true;
}

void LibraryView::openArrangementDialog(std::optional<int> editIndex,
                                        std::function<void()> onSaved,
                                        std::optional<int> duplicateFromIndex) {
    const bool isEditMode = editIndex.has_value() &&
                            *editIndex >= 0 &&
                            *editIndex < static_cast<int>(pendingArrangements_.size());
    const bool isDuplicateMode = !isEditMode &&
                                 duplicateFromIndex.has_value() &&
                                 *duplicateFromIndex >= 0 &&
                                 *duplicateFromIndex < static_cast<int>(pendingArrangements_.size());

    SongArrangement initialArr;
    juce::String initialDir;
    if (isEditMode) {
        initialArr = pendingArrangements_[static_cast<size_t>(*editIndex)];
        if (!initialArr.tracks.empty() && !initialArr.tracks[0].filePath.empty()) {
            const std::string resolved = AudioAttachmentService::resolveTrackPath(initialArr.tracks[0].filePath);
            initialDir = juce::File(resolved).getParentDirectory().getFullPathName();
        }
    } else if (isDuplicateMode) {
        initialArr = makeDuplicateArrangementSeed(pendingArrangements_[static_cast<size_t>(*duplicateFromIndex)]);
        if (!initialArr.tracks.empty() && !initialArr.tracks[0].filePath.empty()) {
            const std::string resolved = AudioAttachmentService::resolveTrackPath(initialArr.tracks[0].filePath);
            initialDir = juce::File(resolved).getParentDirectory().getFullPathName();
        }
    } else {
        initialArr.name = pendingArrangements_.empty()
                              ? "Main"
                              : ("Arrangement " + std::to_string(pendingArrangements_.size() + 1));
        int defaultTempo = tempoEditor_.getText().trim().getIntValue();
        initialArr.tempo = (defaultTempo > 0) ? defaultTempo : 120;
        initialArr.key = keyBox_.getText().toStdString();
        if (initialArr.key.empty()) initialArr.key = "C";
        initialArr.timeSignature = timeSigBox_.getText().toStdString();
        if (initialArr.timeSignature.empty()) initialArr.timeSignature = "4/4";
    }

    auto appendCopySourceFromArrangement = [](std::vector<ArrangementSectionCopySource>& out,
                                              const SongArrangement& arr,
                                              const std::string& labelPrefix,
                                              bool isSameSong) {
        std::vector<SongSection> secs = arr.sections;
        if (secs.empty() && !arr.chordFlow.empty()) {
            secs = ChordProParser::buildGuidedSectionsFromFlow(arr.chordFlow, 8);
        }
        if (secs.empty()) return;
        int totalBars = 0;
        for (const auto& s : secs) totalBars += std::max(1, s.lengthBars);
        ArrangementSectionCopySource src;
        src.displayLabel = labelPrefix + " (" + std::to_string(secs.size()) +
                           (secs.size() == 1 ? " section, " : " sections, ") +
                           std::to_string(totalBars) + (totalBars == 1 ? " bar)" : " bars)");
        src.shortName = labelPrefix;
        src.isSameSong = isSameSong;
        src.sections = std::move(secs);
        out.push_back(std::move(src));
    };

    std::vector<ArrangementSectionCopySource> copySources;
    for (size_t i = 0; i < pendingArrangements_.size(); ++i) {
        if (isEditMode && static_cast<int>(i) == *editIndex) continue;
        const auto& arr = pendingArrangements_[i];
        std::string arrName = arr.name.empty() ? "Main" : arr.name;
        appendCopySourceFromArrangement(copySources, arr, arrName, true);
    }

    const int64_t curSongId = (currentSong_ && currentSong_->id.has_value()) ? *currentSong_->id : -1;
    for (const auto& otherSong : allSongs_) {
        if (otherSong.id.has_value() && *otherSong.id == curSongId) continue;
        std::string songTitle = otherSong.title.empty() ? "Untitled Song" : otherSong.title;
        for (const auto& arr : otherSong.arrangements) {
            std::string arrName = arr.name.empty() ? "Main" : arr.name;
            std::string shortName = songTitle + " - " + arrName;
            appendCopySourceFromArrangement(copySources, arr, shortName, false);
        }
    }

    const std::string songChordSheetPath = getCurrentChordSheetPath();

    juce::Component::SafePointer<LibraryView> safeView(this);
    ArrangementEditorDialog::launchAsync(
        getTopLevelComponent(),
        audioEngine_,
        isEditMode,
        initialArr,
        initialDir,
        std::move(copySources),
        songChordSheetPath,
        [safeView, editIndex, isEditMode, onSaved = std::move(onSaved)](SongArrangement updatedArr, bool filesChanged, const juce::String& warningStatus) {
            if (safeView == nullptr) return;
            if (isEditMode && *editIndex >= 0 && *editIndex < static_cast<int>(safeView->pendingArrangements_.size())) {
                safeView->pendingArrangements_[static_cast<size_t>(*editIndex)] = std::move(updatedArr);
                safeView->selectedArrangementIndex_ = *editIndex;
            } else {
                safeView->pendingArrangements_.push_back(std::move(updatedArr));
                safeView->selectedArrangementIndex_ = static_cast<int>(safeView->pendingArrangements_.size()) - 1;
            }
            if (filesChanged || !isEditMode) {
                safeView->tracksModified_ = true;
            }
            safeView->stopTimer();
            safeView->saveCurrentSong(true, false);
            safeView->setAttachmentWarning(warningStatus);
            if (onSaved) {
                onSaved();
            }
        });
}

void LibraryView::rebuildTrackWidgets() {
    struct FileRowInfo {
        juce::String fileName;
        int numChannels = 0;
    };

    class TrackFileListComponent : public juce::Component {
    public:
        TrackFileListComponent(std::vector<FileRowInfo> rows, int rowHeight, juce::String emptyMessage)
            : rows_(std::move(rows)), rowHeight_(rowHeight), emptyMessage_(std::move(emptyMessage)) {}

        void paint(juce::Graphics& g) override {
            g.fillAll(AppTheme::bgPanel);
            g.setColour(AppTheme::borderCol);
            g.drawRect(getLocalBounds(), 1);

            if (rows_.empty()) {
                g.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::plain)));
                g.setColour(AppTheme::textMuted);
                g.drawFittedText(emptyMessage_, getLocalBounds().reduced(12, 8),
                                 juce::Justification::topLeft, 4, 1.0f);
                return;
            }

            const int badgeW = 64;
            const int badgeH = 18;
            for (size_t i = 0; i < rows_.size(); ++i) {
                int y = static_cast<int>(i) * rowHeight_;
                const auto& row = rows_[i];

                g.setFont(juce::Font(juce::FontOptions(12.5f, juce::Font::plain)));
                g.setColour(AppTheme::textLight);
                g.drawText(row.fileName, 10, y, std::max(0, getWidth() - badgeW - 24), rowHeight_,
                           juce::Justification::centredLeft, true);

                if (row.numChannels > 0) {
                    juce::String badgeText = (row.numChannels == 1)
                                                 ? "Mono"
                                                 : (row.numChannels == 2 ? "Stereo"
                                                                         : (juce::String(row.numChannels) + "-ch"));
                    juce::Colour badgeCol = (row.numChannels == 2) ? AppTheme::primaryBlue : AppTheme::textMuted;

                    juce::Rectangle<float> badgeRect(static_cast<float>(getWidth() - badgeW - 10),
                                                     static_cast<float>(y) + static_cast<float>(rowHeight_ - badgeH) * 0.5f,
                                                     static_cast<float>(badgeW),
                                                     static_cast<float>(badgeH));
                    g.setColour(badgeCol.withAlpha(0.18f));
                    g.fillRoundedRectangle(badgeRect, 4.0f);
                    g.setColour(badgeCol.withAlpha(0.65f));
                    g.drawRoundedRectangle(badgeRect, 4.0f, 1.0f);

                    g.setFont(juce::Font(juce::FontOptions(10.5f, juce::Font::bold)));
                    g.setColour(row.numChannels == 2 ? AppTheme::primaryBlue.brighter(0.35f) : AppTheme::textLight);
                    g.drawText(badgeText, badgeRect, juce::Justification::centred, false);
                }

                g.setColour(AppTheme::borderCol.withAlpha(0.6f));
                g.drawHorizontalLine(y + rowHeight_ - 1, 1.0f, static_cast<float>(getWidth() - 1));
            }
        }

    private:
        std::vector<FileRowInfo> rows_;
        int rowHeight_ = 28;
        juce::String emptyMessage_;
    };

    std::vector<FileRowInfo> rows;
    juce::String emptyMessage = "No audio files attached.";
    if (selectedArrangementIndex_ >= 0 &&
        selectedArrangementIndex_ < static_cast<int>(pendingArrangements_.size())) {
        auto& activeArr = pendingArrangements_[static_cast<size_t>(selectedArrangementIndex_)];
        auto& activeTracks = activeArr.tracks;
        rows.reserve(activeTracks.size());
        for (auto& track : activeTracks) {
            FileRowInfo info;
            if (!track.filePath.empty()) {
                const std::string resolved = AudioAttachmentService::resolveTrackPath(track.filePath);
                info.fileName = juce::File(resolved).getFileName();
                if (track.numChannels <= 0) {
                    track.numChannels = AudioAttachmentService::getAudioChannelCount(resolved);
                }
            } else {
                info.fileName = track.name;
            }
            info.numChannels = track.numChannels;
            rows.push_back(std::move(info));
        }
        if (rows.empty()) {
            const std::string effFlow = activeArr.getEffectiveChordFlow();
            if (!effFlow.empty()) {
                const auto flowToks = ChordProParser::parseFlowTokens(effFlow);
                juce::String flowJoined;
                for (size_t i = 0; i < flowToks.size(); ++i) {
                    if (i > 0) flowJoined += juce::String::fromUTF8(" \xE2\x86\x92 ");
                    flowJoined += juce::String::fromUTF8(flowToks[i].c_str());
                }
                emptyMessage = "Click / Guide only (no audio tracks).\nSections: " + flowJoined;
            } else {
                emptyMessage = "Click / Guide only (no audio tracks).";
            }
        }
    }

    int rowH = 28;
    int totalH = static_cast<int>(rows.size()) * rowH;
    tracksContainer_ = std::make_unique<TrackFileListComponent>(std::move(rows), rowH, std::move(emptyMessage));
    int w = std::max(100, tracksViewport_.getWidth() - 16);
    tracksContainer_->setSize(w, std::max(totalH, 80));
    tracksViewport_.setViewedComponent(tracksContainer_.get(), false);
}

void LibraryView::saveCurrentSong(bool refreshTrackPanel, bool forceFallbackForEmptyFields) {
    Song s;
    const bool isNewSong = !(currentSong_ && currentSong_->id.has_value());
    const std::string previousTitle = currentSong_ ? currentSong_->title : "";

    std::string rawTitle = titleEditor_.getText().replaceCharacters("\r\n", "  ").trim().toStdString();
    std::string rawArtist = artistEditor_.getText().trim().toStdString();
    std::string rawNotes = notesEditor_.getText().toStdString();
    int rawTempo = tempoEditor_.getText().trim().getIntValue();

    // When library is completely empty and user hasn't entered anything yet, don't create an empty phantom song
    if (isNewSong && !forceFallbackForEmptyFields && rawTitle.empty() && rawArtist.empty() &&
        rawNotes.empty() && pendingArrangements_.empty()) {
        hasPendingAutoSave_ = false;
        setAutoSaveStatus("", AppTheme::textMuted);
        return;
    }

    std::optional<Song> persistedSong;
    if (currentSong_ && currentSong_->id.has_value()) {
        s.id = currentSong_->id;
        persistedSong = db_.loadSong(*currentSong_->id);
        if (persistedSong.has_value()) {
            s.clickAccent = persistedSong->clickAccent;
            s.clickEighths = persistedSong->clickEighths;
            s.clickSixteenths = persistedSong->clickSixteenths;
            s.clickEighthsGain = persistedSong->clickEighthsGain;
            s.clickSixteenthsGain = persistedSong->clickSixteenthsGain;
            s.chordSheetPath = persistedSong->chordSheetPath;
            s.chordSheets = persistedSong->chordSheets;
            s.printSettings = persistedSong->printSettings;
        } else {
            s.clickAccent = currentSong_->clickAccent;
            s.clickEighths = currentSong_->clickEighths;
            s.clickSixteenths = currentSong_->clickSixteenths;
            s.clickEighthsGain = currentSong_->clickEighthsGain;
            s.clickSixteenthsGain = currentSong_->clickSixteenthsGain;
            s.chordSheetPath = currentSong_->chordSheetPath;
            s.chordSheets = currentSong_->chordSheets;
            s.printSettings = currentSong_->printSettings;
        }
    }

    if (rawTitle.empty()) {
        if (!forceFallbackForEmptyFields && titleEditor_.hasKeyboardFocus(true) && !previousTitle.empty()) {
            s.title = previousTitle;
        } else {
            s.title = "Untitled Song";
            if (!titleEditor_.hasKeyboardFocus(true)) {
                isLoadingToEditor_ = true;
                titleEditor_.setText(s.title, false);
                isLoadingToEditor_ = false;
            }
        }
    } else {
        s.title = rawTitle;
    }

    s.artist = rawArtist;
    if (rawTempo <= 0) {
        if (!forceFallbackForEmptyFields && tempoEditor_.hasKeyboardFocus(true) && currentSong_.has_value() && currentSong_->tempo > 0) {
            s.tempo = currentSong_->tempo;
        } else {
            s.tempo = 120;
            if (!tempoEditor_.hasKeyboardFocus(true)) {
                isLoadingToEditor_ = true;
                tempoEditor_.setText("120", false);
                isLoadingToEditor_ = false;
            }
        }
    } else {
        s.tempo = std::clamp(rawTempo, 20, 300);
    }

    s.key = keyBox_.getText().toStdString();
    if (s.key.empty()) s.key = "C";
    s.timeSignature = timeSigBox_.getText().toStdString();
    if (s.timeSignature.empty()) s.timeSignature = "4/4";
    s.notes = rawNotes;

    // Preserve per-arrangement click subdivisions remembered from sets
    s.arrangements = pendingArrangements_;
    if (persistedSong.has_value()) {
        for (auto& arr : s.arrangements) {
            if (!arr.id.has_value()) continue;
            for (const auto& pArr : persistedSong->arrangements) {
                if (pArr.id.has_value() && *pArr.id == *arr.id) {
                    arr.clickAccent = pArr.clickAccent;
                    arr.clickEighths = pArr.clickEighths;
                    arr.clickSixteenths = pArr.clickSixteenths;
                    arr.clickEighthsGain = pArr.clickEighthsGain;
                    arr.clickSixteenthsGain = pArr.clickSixteenthsGain;
                    break;
                }
            }
        }
    }

    const bool titleChanged = (!isNewSong && s.title != previousTitle);
    const bool audioFilesChanged = isNewSong || tracksModified_ || titleChanged;
    const int previouslySelectedArrIdx = selectedArrangementIndex_;

    // 1. Save to DB first to acquire song ID and any new arrangement IDs
    Song saved = db_.saveSong(s);

    // Keep attached ChordPro files' {tempo: ...} directive in sync when the song's tempo changes in Library
    if (persistedSong.has_value() && persistedSong->tempo != saved.tempo) {
        if (!saved.chordSheets.empty()) {
            for (const auto& cs : saved.chordSheets) {
                if (!cs.filePath.empty()) {
                    ChordProService::updateChordSheetTempo(cs.filePath, saved.tempo);
                }
            }
        } else if (!saved.chordSheetPath.empty()) {
            ChordProService::updateChordSheetTempo(saved.chordSheetPath, saved.tempo);
        }
    }

    // 2. Copy/migrate audio files per arrangement when tracks or song folder name changed
    if (saved.id.has_value() && audioFilesChanged) {
        for (int64_t removedId : removedArrangementIds_) {
            AudioAttachmentService::removeArrangementStorage(*saved.id, removedId);
        }
        bool updatedPaths = false;
        bool anyTracksLeft = false;
        for (auto& arr : saved.arrangements) {
            if (arr.id.has_value()) {
                if (!arr.tracks.empty()) {
                    arr.tracks = AudioAttachmentService::copyTracksToArrangementDirectory(
                        *saved.id, saved.title, *arr.id, arr.name, arr.tracks);
                    updatedPaths = true;
                    anyTracksLeft = true;
                } else {
                    AudioAttachmentService::removeArrangementStorage(*saved.id, *arr.id);
                }
            }
        }
        if (saved.arrangements.empty() || !anyTracksLeft) {
            AudioAttachmentService::removeSongStorage(*saved.id);
        } else if (titleChanged) {
            AudioAttachmentService::cleanupStaleSongDirs(*saved.id, saved.title);
        }
        if (updatedPaths) {
            saved = db_.saveSong(saved);
        }
    }

    if (saved.id.has_value() && (audioFilesChanged || refreshTrackPanel)) {
        audioEngine_.invalidateCachedSong(*saved.id);
    }

    currentSong_ = saved;
    addToSetButton_.setEnabled(saved.id.has_value());
    updateChordSheetControls();
    pendingArrangements_ = saved.arrangements;
    removedArrangementIds_.clear();
    tracksModified_ = false;
    hasPendingAutoSave_ = false;

    headerLabel_.setText("Edit Song: " + saved.title, juce::dontSendNotification);

    if (refreshTrackPanel || audioFilesChanged) {
        if (previouslySelectedArrIdx >= 0 && previouslySelectedArrIdx < static_cast<int>(pendingArrangements_.size())) {
            selectedArrangementIndex_ = previouslySelectedArrIdx;
        } else {
            selectedArrangementIndex_ = pendingArrangements_.empty() ? -1 : 0;
        }
        refreshArrangementPicker();
        updateAttachmentStatusAndButtons();
        rebuildTrackWidgets();
    }

    refreshSongList();
    setAutoSaveStatus("Saved", AppTheme::accentGreen.withAlpha(0.85f));
}

bool LibraryView::addSongToSetlist(int64_t songId, int64_t setlistId) {
    const bool isCurrentSong = currentSong_.has_value() && currentSong_->id.has_value() && *currentSong_->id == songId;
    if (isCurrentSong) {
        flushPendingAutoSave();
    }

    std::optional<Song> targetSong;
    if (isCurrentSong) {
        targetSong = currentSong_;
    } else {
        for (const auto& s : allSongs_) {
            if (s.id.has_value() && *s.id == songId) {
                targetSong = s;
                break;
            }
        }
        if (!targetSong.has_value()) {
            targetSong = db_.loadSong(songId);
        }
    }
    if (!targetSong.has_value() || !targetSong->id.has_value()) {
        return false;
    }

    auto loadedSet = db_.loadSetlist(setlistId);
    if (!loadedSet.has_value()) {
        return false;
    }

    SetlistEntry entry;
    entry.songId = *targetSong->id;
    entry.orderIndex = static_cast<int>(loadedSet->entries.size());
    entry.customNotes = targetSong->notes;
    if (isCurrentSong &&
        selectedArrangementIndex_ >= 0 &&
        selectedArrangementIndex_ < static_cast<int>(pendingArrangements_.size()) &&
        pendingArrangements_[static_cast<size_t>(selectedArrangementIndex_)].id.has_value()) {
        const auto& arr = pendingArrangements_[static_cast<size_t>(selectedArrangementIndex_)];
        entry.arrangementId = arr.id;
        entry.setPlaybackMode(arr.tracks.empty() ? PlaybackMode::JustGuide : PlaybackMode::Tracks);
    } else if (!targetSong->arrangements.empty() && targetSong->arrangements[0].id.has_value()) {
        entry.arrangementId = targetSong->arrangements[0].id;
        entry.setPlaybackMode(targetSong->arrangements[0].tracks.empty() ? PlaybackMode::JustGuide : PlaybackMode::Tracks);
    } else {
        entry.setPlaybackMode(PlaybackMode::ClickLoop);
    }

    loadedSet->entries.push_back(std::move(entry));
    Setlist saved = db_.saveSetlist(*loadedSet);

    const std::string displayName = saved.name.empty() ? "Setlist" : saved.name;
    setAutoSaveStatus("Added to " + juce::String(displayName), AppTheme::accentGreen);
    if (onSongAddedToSetlist && saved.id.has_value()) {
        onSongAddedToSetlist(*saved.id);
    }
    return true;
}

bool LibraryView::addCurrentSongToSetlist(int64_t setlistId) {
    flushPendingAutoSave();
    if (!currentSong_.has_value() || !currentSong_->id.has_value()) {
        return false;
    }
    return addSongToSetlist(*currentSong_->id, setlistId);
}

void LibraryView::handleAddSongRowToSetClick(int rowIndex, juce::Component* targetComponent) {
    if (rowIndex < 0 || rowIndex >= static_cast<int>(songs_.size())) {
        return;
    }

    const Song targetSong = songs_[static_cast<size_t>(rowIndex)];
    if (!targetSong.id.has_value()) {
        return;
    }
    const int64_t songId = *targetSong.id;

    if (currentSong_.has_value() && currentSong_->id.has_value() && *currentSong_->id == songId) {
        flushPendingAutoSave();
    }

    auto setlists = db_.listSetlists();
    juce::PopupMenu menu;
    constexpr int kNewSetItemId = 999999;

    const juce::String songTitle = targetSong.title.empty() ? "Untitled Song" : juce::String(targetSong.title);
    if (setlists.empty()) {
        menu.addSectionHeader("Add \"" + songTitle + "\" to set:");
        menu.addItem(kNewSetItemId, "Create New Setlist & Add");
    } else {
        menu.addSectionHeader("Add \"" + songTitle + "\" to set:");
        for (size_t i = 0; i < setlists.size(); ++i) {
            if (!setlists[i].id.has_value()) continue;
            juce::String label = setlists[i].name.empty() ? "Untitled Set" : juce::String(setlists[i].name);
            if (!setlists[i].setDate.empty()) {
                label += "  (" + juce::String(setlists[i].setDate) + ")";
            }
            menu.addItem(static_cast<int>(i + 1), label);
        }
        menu.addSeparator();
        menu.addItem(kNewSetItemId, "+ Create New Setlist & Add");
    }

    juce::Component* anchor = (targetComponent != nullptr) ? targetComponent : static_cast<juce::Component*>(&songListBox_);
    juce::Component::SafePointer<LibraryView> safeThis(this);
    menu.showMenuAsync(
        juce::PopupMenu::Options().withTargetComponent(anchor),
        [safeThis, songId, setlists = std::move(setlists)](int chosenId) {
            if (safeThis == nullptr || chosenId <= 0) return;
            if (chosenId == kNewSetItemId) {
                Setlist s;
                s.name = "New Setlist";
                Setlist saved = safeThis->db_.saveSetlist(s);
                if (saved.id.has_value()) {
                    safeThis->addSongToSetlist(songId, *saved.id);
                }
                return;
            }
            const size_t idx = static_cast<size_t>(chosenId - 1);
            if (idx < setlists.size() && setlists[idx].id.has_value()) {
                safeThis->addSongToSetlist(songId, *setlists[idx].id);
            }
        });
}

void LibraryView::handleAddToSetClick() {
    flushPendingAutoSave();
    if (!currentSong_.has_value() || !currentSong_->id.has_value()) {
        return;
    }

    for (size_t i = 0; i < songs_.size(); ++i) {
        if (songs_[i].id.has_value() && *songs_[i].id == *currentSong_->id) {
            handleAddSongRowToSetClick(static_cast<int>(i), &addToSetButton_);
            return;
        }
    }
}

const SongChordSheet* LibraryView::getSelectedChordSheet() const {
    if (!currentSong_.has_value() || currentSong_->chordSheets.empty()) {
        return nullptr;
    }
    const int idx = std::clamp(selectedChordSheetIndex_, 0, static_cast<int>(currentSong_->chordSheets.size()) - 1);
    return &currentSong_->chordSheets[static_cast<size_t>(idx)];
}

void LibraryView::updateChordSheetControls() {
    const auto& sheets = currentSong_.has_value() ? currentSong_->chordSheets : std::vector<SongChordSheet>{};
    const std::string songTitleFallback = currentSong_.has_value() ? currentSong_->title : std::string{};
    chordSheetPicker_.clear(juce::dontSendNotification);

    if (!sheets.empty()) {
        if (selectedChordSheetIndex_ < 0 || selectedChordSheetIndex_ >= static_cast<int>(sheets.size())) {
            selectedChordSheetIndex_ = 0;
        }
        std::error_code ec;
        for (size_t i = 0; i < sheets.size(); ++i) {
            const auto& cs = sheets[i];
            std::string label = cs.toDisplayLabel(songTitleFallback);
            const std::string resolved = ChordProService::resolveChordSheetPath(cs.filePath);
            const bool existsOnDisk = !resolved.empty() && std::filesystem::exists(resolved, ec);
            if (!existsOnDisk) {
                label += " (missing file)";
            }
            chordSheetPicker_.addItem(juce::String::fromUTF8(label.c_str()), static_cast<int>(i + 1));
        }
        chordSheetPicker_.setEnabled(true);
        chordSheetPicker_.setSelectedId(selectedChordSheetIndex_ + 1, juce::dontSendNotification);
    } else if (currentSong_.has_value() && !currentSong_->chordSheetPath.empty()) {
        // Fallback for an unsynced legacy song struct
        SongChordSheet tmp;
        tmp.name = !songTitleFallback.empty() ? songTitleFallback : ChordProService::deriveChordSheetName(currentSong_->chordSheetPath);
        tmp.version = "v1";
        std::string label = tmp.toDisplayLabel();
        chordSheetPicker_.addItem(juce::String::fromUTF8(label.c_str()), 1);
        chordSheetPicker_.setEnabled(true);
        chordSheetPicker_.setSelectedId(1, juce::dontSendNotification);
        selectedChordSheetIndex_ = 0;
    } else {
        selectedChordSheetIndex_ = -1;
        chordSheetPicker_.setSelectedId(0, juce::dontSendNotification);
        chordSheetPicker_.setEnabled(false);
    }

    const std::string path = getCurrentChordSheetPath();
    const bool hasChart = !path.empty();
    viewChordSheetButton_.setEnabled(hasChart);
    removeChordSheetButton_.setEnabled(hasChart);

    if (hasChart) {
        editChordSheetButton_.setButtonText("Edit");
        editChordSheetButton_.setTooltip("Edit the selected chord sheet with live formatted preview");
        editChordSheetButton_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel.brighter(0.12f));
    } else {
        editChordSheetButton_.setButtonText("New");
        editChordSheetButton_.setTooltip("Create a new ChordPro chart manually with live preview");
        editChordSheetButton_.setColour(juce::TextButton::buttonColourId, AppTheme::accentGreen.darker(0.25f));
    }

    refreshEmbeddedChordPreview();
}

void LibraryView::refreshEmbeddedChordPreview(bool forceReload) {
    const std::string activePath = getCurrentChordSheetPath();
    const SongChordSheet* selSheet = getSelectedChordSheet();

    if (activePath.empty()) {
        embeddedChordViewerHasChart_ = false;
        embeddedPreviewSignature_.clear();
        embeddedPreviewMissingMsg_.clear();
        if (embeddedChordViewer_) {
            embeddedChordViewer_->setVisible(false);
        }
        repaint();
        return;
    }

    // Resolve song metadata (preferring selected arrangement when available, matching View window)
    std::string displayTitle = currentSong_.has_value()
        ? currentSong_->title
        : titleEditor_.getText().trim().toStdString();
    std::string displayArtist = currentSong_.has_value()
        ? currentSong_->artist
        : artistEditor_.getText().trim().toStdString();
    std::string displayKey = currentSong_.has_value()
        ? currentSong_->key
        : keyBox_.getText().toStdString();
    int displayTempoInt = currentSong_.has_value()
        ? currentSong_->tempo
        : std::clamp(tempoEditor_.getText().getIntValue() > 0 ? tempoEditor_.getText().getIntValue() : 120, 20, 300);
    std::string displayTimeSig = currentSong_.has_value()
        ? currentSong_->timeSignature
        : timeSigBox_.getText().toStdString();

    if (selectedArrangementIndex_ >= 0 &&
        selectedArrangementIndex_ < static_cast<int>(pendingArrangements_.size())) {
        const auto& arr = pendingArrangements_[static_cast<size_t>(selectedArrangementIndex_)];
        if (!arr.key.empty()) displayKey = arr.key;
        if (arr.tempo > 0) displayTempoInt = arr.tempo;
        if (!arr.timeSignature.empty()) displayTimeSig = arr.timeSignature;
    }
    if (displayKey.empty()) displayKey = "C";
    if (displayTimeSig.empty()) displayTimeSig = "4/4";
    const std::string displayTempo = std::to_string(displayTempoInt);

    const std::string chartTitle = (selSheet != nullptr && !selSheet->name.empty())
        ? selSheet->name
        : (!displayTitle.empty() ? displayTitle : ChordProService::deriveChordSheetName(activePath));
    const std::string chartVersion = (selSheet != nullptr) ? selSheet->version : std::string("v1");

    // Build flow options from the currently selected arrangement in the ARRANGEMENTS pane
    std::vector<ChordSheetViewerComponent::ChordFlowOption> flowOptions;
    flowOptions.push_back({"Chart Order", ""});
    std::string flowSig;
    if (selectedArrangementIndex_ >= 0 &&
        selectedArrangementIndex_ < static_cast<int>(pendingArrangements_.size())) {
        const auto& arr = pendingArrangements_[static_cast<size_t>(selectedArrangementIndex_)];
        const std::string effFlow = arr.getEffectiveChordFlow();
        if (!effFlow.empty()) {
            flowOptions.push_back({arr.name.empty() ? "Arrangement" : arr.name, effFlow});
            flowSig = arr.name + ":" + effFlow;
        }
    }
    const bool keepUnticked = (embeddedChordViewer_ != nullptr && !embeddedChordViewer_->isUsingArrangementFlow() &&
                               !embeddedPreviewSignature_.empty());
    const int initialFlowIdx = (flowOptions.size() > 1 && !keepUnticked) ? 1 : 0;

    // Include file size + mtime in signature so edits saved to disk reload immediately
    std::error_code ec;
    const std::string resolvedPath = ChordProService::resolveChordSheetPath(activePath);
    std::uintmax_t fileSize = 0;
    long long mtimeTicks = 0;
    if (!resolvedPath.empty() && std::filesystem::exists(resolvedPath, ec)) {
        fileSize = std::filesystem::file_size(resolvedPath, ec);
        auto wt = std::filesystem::last_write_time(resolvedPath, ec);
        if (!ec) {
            mtimeTicks = static_cast<long long>(wt.time_since_epoch().count());
        }
    }

    const std::string songIdStr = (currentSong_.has_value() && currentSong_->id.has_value())
        ? std::to_string(*currentSong_->id)
        : "0";
    const std::string signature = songIdStr + "|" + activePath + "|" + std::to_string(fileSize) + "|" +
                                  std::to_string(mtimeTicks) + "|" + displayTitle + "|" + displayArtist + "|" +
                                  displayKey + "|" + displayTempo + "|" + displayTimeSig + "|" +
                                  chartTitle + "|" + chartVersion + "|" + std::to_string(initialFlowIdx) + "|" + flowSig;

    if (!forceReload && embeddedChordViewer_ != nullptr && embeddedChordViewerHasChart_ &&
        signature == embeddedPreviewSignature_) {
        if (!embeddedChordViewer_->isVisible()) {
            embeddedChordViewer_->setVisible(true);
            resized();
        }
        return;
    }

    std::string readErr;
    auto textOpt = ChordProService::readChordSheetText(activePath, &readErr);
    if (!textOpt.has_value()) {
        embeddedChordViewerHasChart_ = false;
        embeddedPreviewSignature_.clear();
        embeddedPreviewMissingMsg_ = readErr.empty() ? "Could not open the attached chord sheet." : readErr;
        if (embeddedChordViewer_) {
            embeddedChordViewer_->setVisible(false);
        }
        repaint();
        return;
    }

    embeddedPreviewSignature_ = signature;
    embeddedPreviewMissingMsg_.clear();
    embeddedChordViewerHasChart_ = true;

    if (!embeddedChordViewer_) {
        embeddedChordViewer_ = std::make_unique<ChordSheetViewerComponent>(
            *textOpt,
            displayTitle,
            displayArtist,
            displayKey,
            displayTempo,
            displayTimeSig,
            false,
            false);
        embeddedChordViewer_->setShowHeaderBar(false);
        embeddedChordViewer_->setShowEditButton(false);

        juce::Component::SafePointer<LibraryView> safeThis(this);
        embeddedChordViewer_->onEditRequested = [safeThis]() {
            if (safeThis != nullptr) {
                safeThis->openChordSheetWindow(true, false);
            }
        };
        embeddedChordViewer_->onChartMetadataChanged = [safeThis](const std::string& newTitle,
                                                                  const std::string& newVersion,
                                                                  std::string* errOut) -> bool {
            if (safeThis == nullptr) return false;
            return safeThis->updateCurrentChordSheetMetadata(newTitle, newVersion, errOut);
        };
        embeddedChordViewer_->onPrintSettingsChanged = [safeThis](const SongPrintSettings& settings) {
            if (safeThis == nullptr || !safeThis->currentSong_.has_value() || !safeThis->currentSong_->id.has_value()) {
                return;
            }
            const int64_t songId = *safeThis->currentSong_->id;
            try {
                safeThis->db_.updateSongPrintSettings(songId, settings);
            } catch (...) {}
            safeThis->currentSong_->printSettings = settings;
            for (auto& s : safeThis->allSongs_) {
                if (s.id == songId) { s.printSettings = settings; break; }
            }
            for (auto& s : safeThis->songs_) {
                if (s.id == songId) { s.printSettings = settings; break; }
            }
        };
        embeddedChordViewer_->onSaveText = [safeThis](const std::string& newRawText, std::string* errOut) -> bool {
            if (safeThis == nullptr) return false;
            const std::string editedTitle = safeThis->embeddedChordViewer_
                ? safeThis->embeddedChordViewer_->getChartTitle() : std::string{};
            const std::string editedVersion = safeThis->embeddedChordViewer_
                ? safeThis->embeddedChordViewer_->getChartVersion() : std::string{};
            return safeThis->saveManualChordSheetText(newRawText, errOut, false, editedTitle, editedVersion);
        };

        addAndMakeVisible(embeddedChordViewer_.get());
    } else {
        embeddedChordViewer_->setChordProText(
            *textOpt,
            displayTitle,
            displayArtist,
            displayKey,
            displayTempo,
            displayTimeSig);
        embeddedChordViewer_->setVisible(true);
    }

    embeddedChordViewer_->setChartMetadata(chartTitle, chartVersion);
    if (currentSong_.has_value()) {
        embeddedChordViewer_->setSavedPrintSettings(currentSong_->printSettings);
    }
    embeddedChordViewer_->setFlowOptions(std::move(flowOptions), initialFlowIdx);

    if (!chordPreviewCardBounds_.isEmpty()) {
        constexpr int kChordTopBarH = 70; // 34px "CHORDS" title + 36px selector bar
        embeddedChordViewer_->setBounds(chordPreviewCardBounds_.reduced(1).withTrimmedTop(kChordTopBarH));
    }
    repaint();
}

std::string LibraryView::getCurrentChordSheetPath() const {
    if (!currentSong_.has_value()) return {};
    if (const auto* sel = getSelectedChordSheet(); sel != nullptr && !sel->filePath.empty()) {
        return sel->filePath;
    }
    return currentSong_->chordSheetPath;
}

std::string LibraryView::getCurrentChordSheetDisplayName() const {
    if (!currentSong_.has_value()) return {};
    if (const auto* sel = getSelectedChordSheet(); sel != nullptr) {
        return sel->toDisplayLabel(currentSong_->title);
    }
    return {};
}

int LibraryView::getCurrentChordSheetCount() const {
    if (!currentSong_.has_value()) return 0;
    if (!currentSong_->chordSheets.empty()) {
        return static_cast<int>(currentSong_->chordSheets.size());
    }
    return currentSong_->chordSheetPath.empty() ? 0 : 1;
}

void LibraryView::selectChordSheetIndex(int index) {
    if (!currentSong_.has_value() || currentSong_->chordSheets.empty()) {
        selectedChordSheetIndex_ = -1;
        updateChordSheetControls();
        return;
    }
    selectedChordSheetIndex_ = std::clamp(index, 0, static_cast<int>(currentSong_->chordSheets.size()) - 1);
    updateChordSheetControls();
}

bool LibraryView::updateCurrentChordSheetMetadata(const std::string& newTitle,
                                                  const std::string& newVersion,
                                                  std::string* errorOut) {
    if (!currentSong_.has_value() || !currentSong_->id.has_value()) return false;
    if (selectedChordSheetIndex_ < 0 ||
        selectedChordSheetIndex_ >= static_cast<int>(currentSong_->chordSheets.size())) {
        return false;
    }
    std::string trimmedTitle = ChordProParser::trim(newTitle);
    std::string trimmedVer = ChordProParser::trim(newVersion);
    if (trimmedTitle.empty()) {
        trimmedTitle = !currentSong_->title.empty() ? currentSong_->title : "Chart";
    }

    auto& cs = currentSong_->chordSheets[static_cast<size_t>(selectedChordSheetIndex_)];
    if (!cs.id.has_value()) return false;
    if (cs.name == trimmedTitle && cs.version == trimmedVer) {
        return true;
    }

    if (db_.hasDuplicateChordSheetVersion(*currentSong_->id, trimmedVer, *cs.id)) {
        if (errorOut) {
            *errorOut = trimmedVer.empty()
                ? "Another chord sheet on this song already has an empty version."
                : ("Version \"" + trimmedVer + "\" already exists for this song.");
        }
        return false;
    }

    std::string updatedFilePath = cs.filePath;
    if (!cs.filePath.empty()) {
        std::string renameErr;
        if (auto renamed = ChordProService::renameChordSheetFile(cs.filePath, trimmedTitle, trimmedVer, &renameErr);
            renamed.has_value()) {
            updatedFilePath = *renamed;
        }
    }

    if (!db_.updateSongChordSheet(*currentSong_->id, *cs.id, trimmedTitle, updatedFilePath, trimmedVer)) {
        if (errorOut) *errorOut = "Version \"" + trimmedVer + "\" already exists for this song.";
        return false;
    }
    cs.name = trimmedTitle;
    cs.version = trimmedVer;
    cs.filePath = updatedFilePath;
    if (!currentSong_->chordSheets.empty()) {
        currentSong_->chordSheetPath = currentSong_->chordSheets.front().filePath;
    }
    for (auto& s : allSongs_) {
        if (s.id == currentSong_->id) {
            s.chordSheets = currentSong_->chordSheets;
            s.chordSheetPath = currentSong_->chordSheetPath;
            break;
        }
    }
    for (auto& s : songs_) {
        if (s.id == currentSong_->id) {
            s.chordSheets = currentSong_->chordSheets;
            s.chordSheetPath = currentSong_->chordSheetPath;
            break;
        }
    }
    updateChordSheetControls();
    setAutoSaveStatus("Saved", AppTheme::textMuted.withAlpha(0.75f));
    return true;
}

bool LibraryView::renameCurrentChordSheet(const std::string& newName) {
    const auto* sel = getSelectedChordSheet();
    if (sel == nullptr) return false;
    return updateCurrentChordSheetMetadata(newName, sel->version);
}

namespace {

std::string normalizeKeyForLibraryPicker(const std::string& rawKey) {
    const std::string trimmed = ChordProParser::trim(rawKey);
    if (trimmed.empty()) return {};

    size_t consumed = 0;
    const int pc = ChordProParser::noteToPitchClass(trimmed, consumed);
    if (pc < 0 || consumed == 0) return {};

    const std::string restLower = ChordProParser::toLower(ChordProParser::trim(trimmed.substr(consumed)));
    const bool isMinor = (!restLower.empty() && restLower[0] == 'm' && restLower.rfind("maj", 0) != 0);

    static const char* kMajorKeys[12] = { "C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B" };
    static const char* kMinorKeys[12] = { "Cm", "C#m", "Dm", "Ebm", "Em", "Fm", "F#m", "Gm", "Abm", "Am", "Bbm", "Bm" };
    const int idx = ((pc % 12) + 12) % 12;
    return isMinor ? kMinorKeys[idx] : kMajorKeys[idx];
}

std::optional<int> parseTempoBpmFromChordPro(const std::string& rawTempo) {
    size_t start = 0;
    while (start < rawTempo.size() && !std::isdigit(static_cast<unsigned char>(rawTempo[start]))) {
        ++start;
    }
    if (start >= rawTempo.size()) return std::nullopt;

    size_t end = start;
    bool seenDot = false;
    while (end < rawTempo.size()) {
        const unsigned char c = static_cast<unsigned char>(rawTempo[end]);
        if (std::isdigit(c)) {
            ++end;
        } else if (c == '.' && !seenDot) {
            seenDot = true;
            ++end;
        } else {
            break;
        }
    }
    try {
        const double val = std::stod(rawTempo.substr(start, end - start));
        if (val > 0.0) {
            return std::clamp(static_cast<int>(std::lround(val)), 20, 300);
        }
    } catch (...) {}
    return std::nullopt;
}

std::string normalizeTimeSignatureForLibraryPicker(const std::string& rawSig) {
    std::string compact;
    for (unsigned char c : rawSig) {
        if (!std::isspace(c)) compact.push_back(static_cast<char>(c));
    }
    static const char* kSupportedSigs[] = { "4/4", "3/4", "6/8", "12/8", "2/4", "5/4", "7/8" };
    for (const char* sig : kSupportedSigs) {
        if (compact == sig) return sig;
    }
    return {};
}

std::string fallbackTitleFromChordProPath(const std::filesystem::path& path) {
    std::string stem = path.stem().string();
    if (stem.find(' ') == std::string::npos && stem.find('_') != std::string::npos) {
        std::replace(stem.begin(), stem.end(), '_', ' ');
    }
    stem = ChordProParser::trim(stem);
    return stem.empty() ? "Untitled Song" : stem;
}

} // namespace

bool LibraryView::importChordSheetFromFile(const std::string& filePath, std::string* errorOut, bool replaceSelected) {
    flushPendingAutoSave();

    // Read, auto-convert chords-above-lyrics -> ChordPro if needed, and parse BEFORE autofilling any details
    std::string parseErr;
    const std::filesystem::path srcPath(filePath);
    if (!ChordProService::isSupportedChordSheetExtension(srcPath.extension().string())) {
        if (errorOut) *errorOut = "Unsupported file format. Please choose a .cho, .chordpro, .chopro, .crd, .pro, or .txt file.";
        return false;
    }

    std::string rawText;
    {
        auto maybeText = ChordProService::readChordSheetText(filePath, &parseErr);
        if (!maybeText.has_value()) {
            if (errorOut) *errorOut = parseErr.empty() ? "Could not read chord sheet file." : parseErr;
            return false;
        }
        rawText = *maybeText;
    }
    const auto converted = ChordProParser::convertToChordProIfNeeded(rawText);
    const ChordProDocument parsed = ChordProParser::parse(converted.chordProText);

    // Ensure a song exists in DB before copying into chord_sheets/<songId>_<title>/
    if (!currentSong_.has_value() || !currentSong_->id.has_value()) {
        Song s;
        const std::string editorTitle = titleEditor_.getText().trim().toStdString();
        s.title = !editorTitle.empty()
            ? editorTitle
            : (!parsed.title.empty() ? parsed.title : fallbackTitleFromChordProPath(srcPath));
        const std::string editorArtist = artistEditor_.getText().trim().toStdString();
        s.artist = !editorArtist.empty() ? editorArtist : parsed.artist;

        int tempo = tempoEditor_.getText().getIntValue();
        if (tempo <= 0 || (tempo == 120 && !parsed.tempo.empty())) {
            if (auto parsedBpm = parseTempoBpmFromChordPro(parsed.tempo); parsedBpm.has_value()) {
                tempo = *parsedBpm;
            }
        }
        s.tempo = std::clamp(tempo > 0 ? tempo : 120, 20, 300);

        s.key = keyBox_.getText().toStdString();
        const std::string normKey = normalizeKeyForLibraryPicker(parsed.key);
        if (s.key.empty() || (s.key == "C" && !normKey.empty())) {
            s.key = !normKey.empty() ? normKey : "C";
        }
        s.timeSignature = timeSigBox_.getText().toStdString();
        const std::string normSig = normalizeTimeSignatureForLibraryPicker(parsed.timeSignature);
        if (s.timeSignature.empty() || (s.timeSignature == "4/4" && !normSig.empty())) {
            s.timeSignature = !normSig.empty() ? normSig : "4/4";
        }
        s.notes = notesEditor_.getText().toStdString();
        if (s.notes.empty() && !parsed.capo.empty()) {
            s.notes = "Capo " + parsed.capo;
        }

        Song saved = db_.saveSong(s);
        currentSong_ = saved;
        loadSongToEditor(saved);
    } else {
        // Fill blank/default fields on freshly-created "New Song" without overwriting user edits
        bool metadataUpdated = false;
        const bool isDefaultNewSong = (currentSong_->title == "New Song" || currentSong_->title == "Untitled Song");
        if (isDefaultNewSong && !parsed.title.empty()) {
            titleEditor_.setText(juce::String::fromUTF8(parsed.title.c_str()), false);
            metadataUpdated = true;
        }
        if (artistEditor_.getText().trim().isEmpty() && !parsed.artist.empty()) {
            artistEditor_.setText(juce::String::fromUTF8(parsed.artist.c_str()), false);
            metadataUpdated = true;
        }
        if (isDefaultNewSong) {
            if (auto parsedBpm = parseTempoBpmFromChordPro(parsed.tempo); parsedBpm.has_value()) {
                tempoEditor_.setText(juce::String(*parsedBpm), false);
                metadataUpdated = true;
            }
        }
        if (isDefaultNewSong) {
            const std::string normKey = normalizeKeyForLibraryPicker(parsed.key);
            if (!normKey.empty()) {
                keyBox_.setText(juce::String::fromUTF8(normKey.c_str()), juce::dontSendNotification);
                metadataUpdated = true;
            }
        }
        if (isDefaultNewSong) {
            const std::string normSig = normalizeTimeSignatureForLibraryPicker(parsed.timeSignature);
            if (!normSig.empty()) {
                timeSigBox_.setText(juce::String::fromUTF8(normSig.c_str()), juce::dontSendNotification);
                metadataUpdated = true;
            }
        }
        if (notesEditor_.getText().trim().isEmpty() && !parsed.capo.empty()) {
            notesEditor_.setText(juce::String::fromUTF8(("Capo " + parsed.capo).c_str()), false);
            metadataUpdated = true;
        }
        if (metadataUpdated) {
            saveCurrentSong(false, false);
        }
    }

    if (!currentSong_.has_value() || !currentSong_->id.has_value()) {
        if (errorOut) *errorOut = "Could not save song before importing chord sheet.";
        return false;
    }

    const bool replacingTarget =
        replaceSelected &&
        selectedChordSheetIndex_ >= 0 &&
        selectedChordSheetIndex_ < static_cast<int>(currentSong_->chordSheets.size()) &&
        currentSong_->chordSheets[static_cast<size_t>(selectedChordSheetIndex_)].id.has_value();

    const std::string defaultChartTitle = !currentSong_->title.empty()
        ? currentSong_->title
        : ChordProService::deriveChordSheetName(srcPath.filename().string());
    const std::string targetTitle = replacingTarget
        ? (!currentSong_->chordSheets[static_cast<size_t>(selectedChordSheetIndex_)].name.empty()
               ? currentSong_->chordSheets[static_cast<size_t>(selectedChordSheetIndex_)].name
               : defaultChartTitle)
        : defaultChartTitle;
    const std::string targetVersion = replacingTarget
        ? (!currentSong_->chordSheets[static_cast<size_t>(selectedChordSheetIndex_)].version.empty()
               ? currentSong_->chordSheets[static_cast<size_t>(selectedChordSheetIndex_)].version
               : std::string("v1"))
        : currentSong_->nextDefaultChordSheetVersion();

    std::string importErr;
    auto storedRelPath = ChordProService::importChordSheetForSong(
        *currentSong_->id, targetTitle, srcPath, &importErr, targetVersion);
    if (!storedRelPath.has_value()) {
        if (errorOut) *errorOut = importErr;
        return false;
    }

    if (replacingTarget) {
        auto& targetCs = currentSong_->chordSheets[static_cast<size_t>(selectedChordSheetIndex_)];
        const std::string oldPath = targetCs.filePath;
        std::string finalPath = *storedRelPath;
        if (!oldPath.empty() && oldPath != finalPath) {
            ChordProService::removeChordSheetFile(oldPath);
            // If old file occupied the exact canonical name, rename the newly imported file cleanly to it
            if (auto canonical = ChordProService::renameChordSheetFile(finalPath, targetTitle, targetVersion);
                canonical.has_value()) {
                finalPath = *canonical;
            }
        }
        db_.updateSongChordSheet(*currentSong_->id, *targetCs.id, targetTitle, finalPath, targetVersion);
        targetCs.name = targetTitle;
        targetCs.version = targetVersion;
        targetCs.filePath = finalPath;
        currentSong_->chordSheetPath = currentSong_->chordSheets.front().filePath;
    } else {
        SongChordSheet added = db_.addSongChordSheet(*currentSong_->id, targetTitle, *storedRelPath, targetVersion);
        currentSong_->chordSheets.push_back(added);
        selectedChordSheetIndex_ = static_cast<int>(currentSong_->chordSheets.size()) - 1;
        currentSong_->chordSheetPath = currentSong_->chordSheets.front().filePath;
    }

    // Auto-create a default arrangement from {flow:} (or file section order) if no arrangement has sections yet
    const std::string defaultFlow = ChordProParser::extractDefaultFlowFromDocument(parsed);
    if (!defaultFlow.empty()) {
        bool hasSectionArr = false;
        for (const auto& a : currentSong_->arrangements) {
            if (!a.sections.empty()) {
                hasSectionArr = true;
                break;
            }
        }
        if (!hasSectionArr) {
            auto defaultSections = ChordProParser::buildGuidedSectionsFromFlow(defaultFlow, 8);
            if (!defaultSections.empty()) {
                SongArrangement defaultArr;
                defaultArr.name = currentSong_->arrangements.empty() ? "Default" : "Chart Default";
                defaultArr.clickOnly = false;
                defaultArr.tempo = currentSong_->tempo;
                defaultArr.key = currentSong_->key.empty() ? "C" : currentSong_->key;
                defaultArr.timeSignature = currentSong_->timeSignature.empty() ? "4/4" : currentSong_->timeSignature;
                defaultArr.sections = std::move(defaultSections);
                currentSong_->arrangements.push_back(std::move(defaultArr));
                *currentSong_ = db_.saveSong(*currentSong_);
                pendingArrangements_ = currentSong_->arrangements;
                if (selectedArrangementIndex_ < 0 || selectedArrangementIndex_ >= static_cast<int>(pendingArrangements_.size())) {
                    selectedArrangementIndex_ = static_cast<int>(pendingArrangements_.size()) - 1;
                }
                refreshArrangementPicker();
                updateAttachmentStatusAndButtons();
                rebuildTrackWidgets();
            }
        }
    }

    updateChordSheetControls();
    refreshSongList();
    setAutoSaveStatus(converted.wasConverted ? "Converted & imported chord sheet" : "Chord sheet imported",
                      AppTheme::accentGreen.withAlpha(0.9f));
    return true;
}

bool LibraryView::saveManualChordSheetText(const std::string& rawText,
                                           std::string* errorOut,
                                           bool createNew,
                                           const std::string& chartTitleOverride,
                                           const std::string& chartVersionOverride) {
    flushPendingAutoSave();

    const ChordProDocument parsed = ChordProParser::parse(rawText);

    // Ensure a song exists in DB before saving into chord_sheets/<songId>_<title>/
    if (!currentSong_.has_value() || !currentSong_->id.has_value()) {
        Song s;
        const std::string editorTitle = titleEditor_.getText().trim().toStdString();
        s.title = !editorTitle.empty()
            ? editorTitle
            : (!parsed.title.empty() ? parsed.title : "Untitled Song");
        const std::string editorArtist = artistEditor_.getText().trim().toStdString();
        s.artist = !editorArtist.empty() ? editorArtist : parsed.artist;

        int tempo = tempoEditor_.getText().getIntValue();
        if (tempo <= 0 && !parsed.tempo.empty()) {
            try { tempo = std::stoi(parsed.tempo); } catch (...) {}
        }
        s.tempo = std::clamp(tempo > 0 ? tempo : 120, 20, 300);

        s.key = keyBox_.getText().toStdString();
        if (s.key.empty() || (s.key == "C" && !parsed.key.empty())) {
            s.key = !parsed.key.empty() ? parsed.key : "C";
        }
        s.timeSignature = timeSigBox_.getText().toStdString();
        if (s.timeSignature.empty() || (s.timeSignature == "4/4" && !parsed.timeSignature.empty())) {
            s.timeSignature = !parsed.timeSignature.empty() ? parsed.timeSignature : "4/4";
        }
        s.notes = notesEditor_.getText().toStdString();

        Song saved = db_.saveSong(s);
        currentSong_ = saved;
        loadSongToEditor(saved);
    } else {
        bool metadataUpdated = false;
        const bool isDefaultNewSong = (currentSong_->title == "New Song" || currentSong_->title == "Untitled Song");
        if (isDefaultNewSong && !parsed.title.empty()) {
            titleEditor_.setText(juce::String::fromUTF8(parsed.title.c_str()), false);
            metadataUpdated = true;
        }
        if (artistEditor_.getText().trim().isEmpty() && !parsed.artist.empty()) {
            artistEditor_.setText(juce::String::fromUTF8(parsed.artist.c_str()), false);
            metadataUpdated = true;
        }
        if (isDefaultNewSong && !parsed.tempo.empty()) {
            try {
                int bpm = std::clamp(std::stoi(parsed.tempo), 20, 300);
                tempoEditor_.setText(juce::String(bpm), false);
                metadataUpdated = true;
            } catch (...) {}
        }
        if (isDefaultNewSong && !parsed.key.empty()) {
            keyBox_.setText(juce::String::fromUTF8(parsed.key.c_str()), juce::dontSendNotification);
            metadataUpdated = true;
        }
        if (isDefaultNewSong && !parsed.timeSignature.empty()) {
            timeSigBox_.setText(juce::String::fromUTF8(parsed.timeSignature.c_str()), juce::dontSendNotification);
            metadataUpdated = true;
        }
        if (metadataUpdated) {
            saveCurrentSong(false, false);
        }
    }

    if (!currentSong_.has_value() || !currentSong_->id.has_value()) {
        if (errorOut) *errorOut = "Could not save song before storing chord sheet.";
        return false;
    }

    const bool updatingExisting =
        !createNew &&
        selectedChordSheetIndex_ >= 0 &&
        selectedChordSheetIndex_ < static_cast<int>(currentSong_->chordSheets.size()) &&
        currentSong_->chordSheets[static_cast<size_t>(selectedChordSheetIndex_)].id.has_value();

    const std::string trimmedTitleOverride = ChordProParser::trim(chartTitleOverride);
    const std::string trimmedVersionOverride = ChordProParser::trim(chartVersionOverride);

    const std::string targetTitle = updatingExisting
        ? (!trimmedTitleOverride.empty()
               ? trimmedTitleOverride
               : (!currentSong_->chordSheets[static_cast<size_t>(selectedChordSheetIndex_)].name.empty()
                      ? currentSong_->chordSheets[static_cast<size_t>(selectedChordSheetIndex_)].name
                      : currentSong_->title))
        : (!trimmedTitleOverride.empty() ? trimmedTitleOverride : currentSong_->title);

    const std::string targetVersion = updatingExisting
        ? (!trimmedVersionOverride.empty()
               ? trimmedVersionOverride
               : (!currentSong_->chordSheets[static_cast<size_t>(selectedChordSheetIndex_)].version.empty()
                      ? currentSong_->chordSheets[static_cast<size_t>(selectedChordSheetIndex_)].version
                      : std::string("v1")))
        : (!trimmedVersionOverride.empty()
               ? trimmedVersionOverride
               : currentSong_->nextDefaultChordSheetVersion());

    const std::optional<int64_t> excludeId = updatingExisting
        ? currentSong_->chordSheets[static_cast<size_t>(selectedChordSheetIndex_)].id
        : std::nullopt;
    if (db_.hasDuplicateChordSheetVersion(*currentSong_->id, targetVersion, excludeId)) {
        if (errorOut) *errorOut = "Version \"" + targetVersion + "\" already exists for this song.";
        return false;
    }

    const std::string existingPath = updatingExisting
        ? currentSong_->chordSheets[static_cast<size_t>(selectedChordSheetIndex_)].filePath
        : std::string{};

    std::string saveErr;
    auto storedRelPath = ChordProService::saveChordSheetTextForSong(
        *currentSong_->id, targetTitle, rawText, existingPath, &saveErr, targetVersion);
    if (!storedRelPath.has_value()) {
        if (errorOut) *errorOut = saveErr;
        return false;
    }

    if (updatingExisting) {
        auto& targetCs = currentSong_->chordSheets[static_cast<size_t>(selectedChordSheetIndex_)];
        std::string finalPath = *storedRelPath;
        if (auto renamed = ChordProService::renameChordSheetFile(finalPath, targetTitle, targetVersion);
            renamed.has_value()) {
            finalPath = *renamed;
        }
        db_.updateSongChordSheet(*currentSong_->id, *targetCs.id, targetTitle, finalPath, targetVersion);
        targetCs.name = targetTitle;
        targetCs.version = targetVersion;
        targetCs.filePath = finalPath;
        currentSong_->chordSheetPath = currentSong_->chordSheets.front().filePath;
    } else {
        SongChordSheet added = db_.addSongChordSheet(*currentSong_->id, targetTitle, *storedRelPath, targetVersion);
        currentSong_->chordSheets.push_back(added);
        selectedChordSheetIndex_ = static_cast<int>(currentSong_->chordSheets.size()) - 1;
        currentSong_->chordSheetPath = currentSong_->chordSheets.front().filePath;
    }

    // Auto-create a default arrangement from {flow:} (or file section order) if no arrangement has sections yet
    const std::string defaultFlow = ChordProParser::extractDefaultFlowFromDocument(parsed);
    if (!defaultFlow.empty()) {
        bool hasSectionArr = false;
        for (const auto& a : currentSong_->arrangements) {
            if (!a.sections.empty()) {
                hasSectionArr = true;
                break;
            }
        }
        if (!hasSectionArr) {
            auto defaultSections = ChordProParser::buildGuidedSectionsFromFlow(defaultFlow, 8);
            if (!defaultSections.empty()) {
                SongArrangement defaultArr;
                defaultArr.name = currentSong_->arrangements.empty() ? "Default" : "Chart Default";
                defaultArr.clickOnly = false;
                defaultArr.tempo = currentSong_->tempo;
                defaultArr.key = currentSong_->key.empty() ? "C" : currentSong_->key;
                defaultArr.timeSignature = currentSong_->timeSignature.empty() ? "4/4" : currentSong_->timeSignature;
                defaultArr.sections = std::move(defaultSections);
                currentSong_->arrangements.push_back(std::move(defaultArr));
                *currentSong_ = db_.saveSong(*currentSong_);
                pendingArrangements_ = currentSong_->arrangements;
                if (selectedArrangementIndex_ < 0 || selectedArrangementIndex_ >= static_cast<int>(pendingArrangements_.size())) {
                    selectedArrangementIndex_ = static_cast<int>(pendingArrangements_.size()) - 1;
                }
                refreshArrangementPicker();
                updateAttachmentStatusAndButtons();
                rebuildTrackWidgets();
            }
        }
    }

    updateChordSheetControls();
    refreshSongList();
    setAutoSaveStatus("Chord sheet saved", AppTheme::accentGreen.withAlpha(0.9f));
    return true;
}

bool LibraryView::removeCurrentChordSheet() {
    if (!currentSong_.has_value() || !currentSong_->id.has_value()) {
        return false;
    }
    const int64_t songId = *currentSong_->id;
    if (!currentSong_->chordSheets.empty() &&
        selectedChordSheetIndex_ >= 0 &&
        selectedChordSheetIndex_ < static_cast<int>(currentSong_->chordSheets.size())) {
        const auto removed = currentSong_->chordSheets[static_cast<size_t>(selectedChordSheetIndex_)];
        chordSheetWindow_.reset();
        ChordProService::removeChordSheetFile(removed.filePath);
        if (removed.id.has_value()) {
            db_.deleteSongChordSheet(songId, *removed.id);
        }
        currentSong_->chordSheets.erase(currentSong_->chordSheets.begin() + selectedChordSheetIndex_);
        if (currentSong_->chordSheets.empty()) {
            selectedChordSheetIndex_ = -1;
            currentSong_->chordSheetPath.clear();
        } else {
            selectedChordSheetIndex_ = std::min(selectedChordSheetIndex_,
                                                static_cast<int>(currentSong_->chordSheets.size()) - 1);
            currentSong_->chordSheetPath = currentSong_->chordSheets.front().filePath;
        }
        updateChordSheetControls();
        refreshSongList();
        setAutoSaveStatus("Chord sheet removed", AppTheme::textMuted);
        return true;
    }

    if (currentSong_->chordSheetPath.empty()) {
        return false;
    }
    chordSheetWindow_.reset();
    ChordProService::removeSongChordSheet(songId);
    db_.updateSongChordSheetPath(songId, "");
    currentSong_->chordSheetPath.clear();
    selectedChordSheetIndex_ = -1;
    updateChordSheetControls();
    refreshSongList();
    setAutoSaveStatus("Chord sheet removed", AppTheme::textMuted);
    return true;
}

void LibraryView::handleNewSongClick() {
    juce::PopupMenu menu;
    menu.addItem(1, "Enter Manually");
    menu.addItem(2, "Add from ChordPro... (1 or Multiple Files)");
    menu.addItem(3, "Import ChordPro Folder...");

    juce::Component::SafePointer<LibraryView> safeThis(this);
    menu.showMenuAsync(
        juce::PopupMenu::Options()
            .withTargetComponent(&newSongButton_)
            .withMinimumWidth(newSongButton_.getWidth())
            .withPreferredPopupDirection(juce::PopupMenu::Options::PopupDirection::downwards),
        [safeThis](int chosenId) {
            if (safeThis == nullptr || chosenId <= 0) return;
            if (chosenId == 1) {
                safeThis->startManualNewSong();
            } else if (chosenId == 2) {
                safeThis->handleNewSongFromChordPro();
            } else if (chosenId == 3) {
                safeThis->handleNewSongsFromChordProFolder();
            }
        });
}

void LibraryView::startManualNewSong() {
    flushPendingAutoSave();
    if (searchEditor_.getText().isNotEmpty()) {
        searchEditor_.setText("", false);
        searchClearButton_.setVisible(false);
        applySongFilter(false);
        resized();
    }
    songListBox_.deselectAllRows();
    clearEditor();
    titleEditor_.grabKeyboardFocus();
}

bool LibraryView::createSongFromChordProFile(const std::string& filePath, std::string* errorOut) {
    flushPendingAutoSave();

    const std::filesystem::path srcPath(filePath);
    if (!ChordProService::isSupportedChordSheetExtension(srcPath.extension().string())) {
        if (errorOut) *errorOut = "Unsupported file format. Please choose a .cho, .chordpro, .chopro, .crd, .pro, or .txt file.";
        return false;
    }

    std::string readErr;
    auto maybeText = ChordProService::readChordSheetText(filePath, &readErr);
    if (!maybeText.has_value()) {
        if (errorOut) *errorOut = readErr.empty() ? "Could not read chord sheet file." : readErr;
        return false;
    }

    // Recognize non-ChordPro chords-over-lyrics text files and convert to ChordPro BEFORE autofilling song details
    const auto converted = ChordProParser::convertToChordProIfNeeded(*maybeText);
    const ChordProDocument parsed = ChordProParser::parse(converted.chordProText);

    // Populate song details from any metadata present in the ChordPro file; do NOT create arrangements.
    Song s;
    s.title = !parsed.title.empty() ? parsed.title : fallbackTitleFromChordProPath(srcPath);
    s.artist = parsed.artist;
    s.tempo = parseTempoBpmFromChordPro(parsed.tempo).value_or(120);
    const std::string normKey = normalizeKeyForLibraryPicker(parsed.key);
    s.key = !normKey.empty() ? normKey : "C";
    const std::string normSig = normalizeTimeSignatureForLibraryPicker(parsed.timeSignature);
    s.timeSignature = !normSig.empty() ? normSig : "4/4";
    if (!parsed.capo.empty()) {
        s.notes = "Capo " + parsed.capo;
    }
    s.arrangements.clear();
    const std::string defaultFlow = ChordProParser::extractDefaultFlowFromDocument(parsed);
    if (!defaultFlow.empty()) {
        auto defaultSections = ChordProParser::buildGuidedSectionsFromFlow(defaultFlow, 8);
        if (!defaultSections.empty()) {
            SongArrangement defaultArr;
            defaultArr.name = "Default";
            defaultArr.clickOnly = false;
            defaultArr.tempo = s.tempo;
            defaultArr.key = s.key;
            defaultArr.timeSignature = s.timeSignature;
            defaultArr.sections = std::move(defaultSections);
            s.arrangements.push_back(std::move(defaultArr));
        }
    }

    Song saved = db_.saveSong(s);
    if (!saved.id.has_value()) {
        if (errorOut) *errorOut = "Could not create song in database.";
        return false;
    }

    std::string importErr;
    auto storedRelPath = ChordProService::importChordSheetForSong(
        *saved.id, saved.title, srcPath, &importErr, "v1");
    if (storedRelPath.has_value()) {
        db_.updateSongChordSheetPath(*saved.id, *storedRelPath);
        if (auto reloaded = db_.loadSong(*saved.id); reloaded.has_value()) {
            saved = std::move(*reloaded);
        } else {
            saved.chordSheetPath = *storedRelPath;
        }
    } else if (errorOut) {
        *errorOut = importErr;
    }

    if (searchEditor_.getText().isNotEmpty()) {
        searchEditor_.setText("", false);
        searchClearButton_.setVisible(false);
        resized();
    }

    currentSong_ = saved;
    loadSongToEditor(saved);
    refreshSongList();
    setAutoSaveStatus(converted.wasConverted ? "Converted & added from ChordPro" : "Added from ChordPro",
                      AppTheme::accentGreen.withAlpha(0.9f));
    return storedRelPath.has_value();
}

int LibraryView::importPreparedChordProCandidates(const std::vector<BatchChordProCandidate>& candidates) {
    flushPendingAutoSave();

    int importedCount = 0;
    std::optional<Song> lastImported;

    for (const auto& cand : candidates) {
        if (!cand.selected || cand.hasError) continue;

        Song s;
        s.title = ChordProParser::trim(cand.title);
        if (s.title.empty()) {
            s.title = fallbackTitleFromChordProPath(std::filesystem::path(cand.sourcePath));
        }
        s.artist = ChordProParser::trim(cand.artist);
        s.tempo = std::clamp(cand.tempo > 0 ? cand.tempo : 120, 20, 300);
        const std::string normKey = normalizeKeyForLibraryPicker(cand.key);
        s.key = !normKey.empty() ? normKey : "C";
        const std::string normSig = normalizeTimeSignatureForLibraryPicker(cand.timeSignature);
        s.timeSignature = !normSig.empty() ? normSig : "4/4";
        s.notes = cand.notes;
        s.arrangements.clear();
        const ChordProDocument parsedCand = ChordProParser::parse(cand.convertedChordProText);
        const std::string defaultFlow = ChordProParser::extractDefaultFlowFromDocument(parsedCand);
        if (!defaultFlow.empty()) {
            auto defaultSections = ChordProParser::buildGuidedSectionsFromFlow(defaultFlow, 8);
            if (!defaultSections.empty()) {
                SongArrangement defaultArr;
                defaultArr.name = "Default";
                defaultArr.clickOnly = false;
                defaultArr.tempo = s.tempo;
                defaultArr.key = s.key;
                defaultArr.timeSignature = s.timeSignature;
                defaultArr.sections = std::move(defaultSections);
                s.arrangements.push_back(std::move(defaultArr));
            }
        }

        Song saved = db_.saveSong(s);
        if (!saved.id.has_value()) continue;

        std::string saveErr;
        auto storedRelPath = ChordProService::saveChordSheetTextForSong(
            *saved.id, saved.title, cand.convertedChordProText, "", &saveErr, "v1");
        if (storedRelPath.has_value()) {
            db_.updateSongChordSheetPath(*saved.id, *storedRelPath);
            if (auto reloaded = db_.loadSong(*saved.id); reloaded.has_value()) {
                saved = std::move(*reloaded);
            } else {
                saved.chordSheetPath = *storedRelPath;
            }
        }
        lastImported = saved;
        ++importedCount;
    }

    if (importedCount > 0 && lastImported.has_value()) {
        if (searchEditor_.getText().isNotEmpty()) {
            searchEditor_.setText("", false);
            searchClearButton_.setVisible(false);
            resized();
        }
        currentSong_ = *lastImported;
        loadSongToEditor(*lastImported);
        refreshSongList();
        setAutoSaveStatus(importedCount == 1
                              ? "Added 1 song from ChordPro"
                              : ("Imported " + juce::String(importedCount) + " songs from ChordPro"),
                          AppTheme::accentGreen.withAlpha(0.95f));
    }
    return importedCount;
}

void LibraryView::openBatchChordProReview(const std::vector<std::string>& filePaths) {
    if (filePaths.empty()) {
        juce::AlertWindow::showMessageBoxAsync(
            juce::MessageBoxIconType::InfoIcon,
            "No Chord Sheets Found",
            "No supported ChordPro or text files (.cho, .chordpro, .chopro, .crd, .pro, .txt) were found.");
        return;
    }

    auto existingSongs = db_.listSongs();
    auto candidates = BatchChordProImportDialog::prepareCandidates(filePaths, existingSongs);

    juce::Component::SafePointer<LibraryView> safeThis(this);
    auto* content = new BatchChordProImportDialog(
        std::move(candidates),
        std::move(existingSongs),
        [safeThis](std::vector<BatchChordProCandidate> confirmed) {
            if (safeThis != nullptr) {
                safeThis->importPreparedChordProCandidates(confirmed);
            }
        });

    juce::DialogWindow::LaunchOptions opts;
    opts.content.setOwned(content);
    opts.dialogTitle = "Review ChordPro Batch Import";
    opts.dialogBackgroundColour = AppTheme::bgDark;
    opts.escapeKeyTriggersCloseButton = true;
    opts.useNativeTitleBar = true;
    opts.resizable = true;
    opts.componentToCentreAround = this;
    opts.launchAsync();
}

void LibraryView::handleNewSongFromChordPro() {
    flushPendingAutoSave();
    fileChooser_ = std::make_unique<juce::FileChooser>(
        "Add Song(s) from ChordPro",
        juce::File::getSpecialLocation(juce::File::userHomeDirectory),
        "*.cho;*.chordpro;*.chopro;*.crd;*.pro;*.txt");

    juce::Component::SafePointer<LibraryView> safeThis(this);
    fileChooser_->launchAsync(
        juce::FileBrowserComponent::openMode |
            juce::FileBrowserComponent::canSelectFiles |
            juce::FileBrowserComponent::canSelectMultipleItems,
        [safeThis](const juce::FileChooser& chooser) {
            if (safeThis == nullptr) return;
            const auto results = chooser.getResults();
            if (results.isEmpty()) return;

            if (results.size() == 1) {
                const auto chosen = results[0];
                if (!chosen.existsAsFile()) return;
                std::string err;
                if (!safeThis->createSongFromChordProFile(chosen.getFullPathName().toStdString(), &err)) {
                    juce::AlertWindow::showMessageBoxAsync(
                        juce::MessageBoxIconType::WarningIcon,
                        "Add from ChordPro Failed",
                        err.empty() ? "Could not create song from the selected ChordPro file." : juce::String(err));
                }
                return;
            }

            std::vector<std::string> paths;
            paths.reserve(static_cast<size_t>(results.size()));
            for (const auto& f : results) {
                if (f.existsAsFile()) {
                    paths.push_back(f.getFullPathName().toStdString());
                }
            }
            safeThis->openBatchChordProReview(paths);
        });
}

void LibraryView::handleNewSongsFromChordProFolder() {
    flushPendingAutoSave();
    fileChooser_ = std::make_unique<juce::FileChooser>(
        "Import Folder of ChordPro / Chord Sheet Files",
        juce::File::getSpecialLocation(juce::File::userHomeDirectory));

    juce::Component::SafePointer<LibraryView> safeThis(this);
    fileChooser_->launchAsync(
        juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
        [safeThis](const juce::FileChooser& chooser) {
            if (safeThis == nullptr) return;
            const auto dir = chooser.getResult();
            if (!dir.isDirectory()) return;
            auto files = BatchChordProImportDialog::collectChordFilesInDirectory(dir.getFullPathName().toStdString());
            safeThis->openBatchChordProReview(files);
        });
}

void LibraryView::handleAddChordSheetMenu() {
    juce::PopupMenu menu;
    menu.addItem(1, "Import ChordPro File...");
    menu.addItem(2, "Create New Blank Chart");
    const bool hasSelected = getSelectedChordSheet() != nullptr;
    if (hasSelected) {
        menu.addSeparator();
        menu.addItem(4, "Replace Selected File...");
    }

    juce::Component::SafePointer<LibraryView> safeThis(this);
    menu.showMenuAsync(
        juce::PopupMenu::Options().withTargetComponent(&addChordSheetButton_),
        [safeThis](int chosenId) {
            if (safeThis == nullptr || chosenId <= 0) return;
            if (chosenId == 1) {
                safeThis->handleImportChordSheet(false);
            } else if (chosenId == 2) {
                safeThis->openChordSheetWindow(true, true);
            } else if (chosenId == 4) {
                safeThis->handleImportChordSheet(true);
            }
        });
}

void LibraryView::handleImportChordSheet(bool replaceSelected) {
    fileChooser_ = std::make_unique<juce::FileChooser>(
        replaceSelected ? "Replace Selected ChordPro Sheet" : "Add ChordPro Chord Sheet",
        juce::File::getSpecialLocation(juce::File::userHomeDirectory),
        "*.cho;*.chordpro;*.chopro;*.crd;*.pro;*.txt");

    juce::Component::SafePointer<LibraryView> safeThis(this);
    fileChooser_->launchAsync(
        juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [safeThis, replaceSelected](const juce::FileChooser& chooser) {
            if (safeThis == nullptr) return;
            const auto chosen = chooser.getResult();
            if (!chosen.existsAsFile()) return;

            std::string err;
            if (!safeThis->importChordSheetFromFile(chosen.getFullPathName().toStdString(), &err, replaceSelected)) {
                juce::AlertWindow::showMessageBoxAsync(
                    juce::MessageBoxIconType::WarningIcon,
                    "Chord Sheet Import Failed",
                    err.empty() ? "Could not import the selected chord sheet file." : juce::String(err));
                return;
            }

            // If the chart viewer window is currently open, refresh it immediately
            if (safeThis->chordSheetWindow_ != nullptr && safeThis->chordSheetWindow_->isVisible()) {
                safeThis->handleViewChordSheet();
            }
        });
}

void LibraryView::handleViewChordSheet() {
    openChordSheetWindow(false, false);
}

void LibraryView::handleEditOrCreateChordSheet() {
    openChordSheetWindow(true, false);
}

void LibraryView::openChordSheetWindow(bool startInEditMode, bool createNewChart) {
    flushPendingAutoSave();

    const std::string activePath = createNewChart ? std::string{} : getCurrentChordSheetPath();
    const bool hasAttachedPath = !activePath.empty();
    if (!hasAttachedPath && !startInEditMode) return;

    const auto* selSheet = createNewChart ? nullptr : getSelectedChordSheet();
    const std::string initialChartTitle = (selSheet != nullptr && !selSheet->name.empty())
        ? selSheet->name
        : (currentSong_.has_value() && !currentSong_->title.empty() ? currentSong_->title : std::string{});
    const std::string initialChartVersion = (selSheet != nullptr)
        ? selSheet->version
        : (currentSong_.has_value() ? currentSong_->nextDefaultChordSheetVersion() : std::string("v1"));
    const std::optional<int64_t> targetSheetId = (selSheet != nullptr) ? selSheet->id : std::nullopt;
    const std::string targetSheetLabel = !initialChartVersion.empty() && !initialChartTitle.empty()
        ? (initialChartTitle + " - " + initialChartVersion)
        : initialChartTitle;

    // Resolve song metadata (preferring selected arrangement when available)
    std::string displayTitle = currentSong_.has_value()
        ? currentSong_->title
        : titleEditor_.getText().trim().toStdString();
    std::string displayArtist = currentSong_.has_value()
        ? currentSong_->artist
        : artistEditor_.getText().trim().toStdString();
    std::string displayKey = currentSong_.has_value()
        ? currentSong_->key
        : keyBox_.getText().toStdString();
    int displayTempoInt = currentSong_.has_value()
        ? currentSong_->tempo
        : std::clamp(tempoEditor_.getText().getIntValue() > 0 ? tempoEditor_.getText().getIntValue() : 120, 20, 300);
    std::string displayTimeSig = currentSong_.has_value()
        ? currentSong_->timeSignature
        : timeSigBox_.getText().toStdString();

    if (selectedArrangementIndex_ >= 0 &&
        selectedArrangementIndex_ < static_cast<int>(pendingArrangements_.size())) {
        const auto& arr = pendingArrangements_[static_cast<size_t>(selectedArrangementIndex_)];
        if (!arr.key.empty()) displayKey = arr.key;
        if (arr.tempo > 0) displayTempoInt = arr.tempo;
        if (!arr.timeSignature.empty()) displayTimeSig = arr.timeSignature;
    }
    if (displayKey.empty()) displayKey = "C";
    if (displayTimeSig.empty()) displayTimeSig = "4/4";
    const std::string displayTempo = std::to_string(displayTempoInt);

    std::string chartText;
    bool isNewChart = !hasAttachedPath;
    if (hasAttachedPath) {
        std::string readErr;
        auto textOpt = ChordProService::readChordSheetText(activePath, &readErr);
        if (textOpt.has_value()) {
            chartText = *textOpt;
        } else if (startInEditMode) {
            // File missing on disk, let user recreate it cleanly in Edit mode
            chartText = ChordProService::buildChordProTemplate(
                displayTitle, displayArtist, displayKey, displayTempoInt, displayTimeSig);
            isNewChart = true;
        } else {
            juce::AlertWindow::showMessageBoxAsync(
                juce::MessageBoxIconType::WarningIcon,
                "Chord Sheet Unavailable",
                readErr.empty() ? "Could not open the attached chord sheet." : juce::String(readErr));
            updateChordSheetControls();
            return;
        }
    } else {
        chartText = ChordProService::buildChordProTemplate(
            displayTitle, displayArtist, displayKey, displayTempoInt, displayTimeSig);
    }

    class ChordSheetDialogWindow : public juce::DialogWindow {
    public:
        ChordSheetDialogWindow(const juce::String& title, std::function<void()> onClose)
            : juce::DialogWindow(title, AppTheme::bgDark, true, true),
              onClose_(std::move(onClose)) {}

        void closeButtonPressed() override {
            if (onClose_) onClose_();
        }

    private:
        std::function<void()> onClose_;
    };

    const juce::String baseTitle = juce::String::fromUTF8((displayTitle.empty() ? "Untitled Song" : displayTitle).c_str());
    const juce::String windowTitle = !targetSheetLabel.empty()
        ? ("Chord Sheet - " + juce::String::fromUTF8(targetSheetLabel.c_str()))
        : ("Chord Sheet - " + baseTitle);

    auto viewer = std::make_unique<ChordSheetViewerComponent>(
        chartText,
        displayTitle,
        displayArtist,
        displayKey,
        displayTempo,
        displayTimeSig,
        startInEditMode,
        isNewChart);

    juce::Component::SafePointer<LibraryView> safeThis(this);
    const std::optional<int64_t> targetSongId = currentSong_.has_value() ? currentSong_->id : std::nullopt;
    auto activeSheetId = std::make_shared<std::optional<int64_t>>(targetSheetId);
    auto creatingNew = std::make_shared<bool>(createNewChart || !hasAttachedPath);
    viewer->setChartMetadata(
        !initialChartTitle.empty() ? initialChartTitle : displayTitle,
        initialChartVersion);
    if (currentSong_.has_value()) {
        viewer->setSavedPrintSettings(currentSong_->printSettings);
    }
    {
        std::vector<ChordSheetViewerComponent::ChordFlowOption> flowOptions;
        flowOptions.push_back({"Chart Order", ""});
        int initialFlowIdx = 0;
        for (size_t i = 0; i < pendingArrangements_.size(); ++i) {
            const auto& arr = pendingArrangements_[i];
            const std::string effFlow = arr.getEffectiveChordFlow();
            if (!effFlow.empty()) {
                const int optIdx = static_cast<int>(flowOptions.size());
                flowOptions.push_back({arr.name.empty() ? "Arrangement" : arr.name, effFlow});
                if (static_cast<int>(i) == selectedArrangementIndex_) {
                    initialFlowIdx = optIdx;
                }
            }
        }
        if (initialFlowIdx == 0 && flowOptions.size() > 1) {
            initialFlowIdx = 1;
        }
        viewer->setFlowOptions(std::move(flowOptions), initialFlowIdx);
    }
    viewer->onPrintSettingsChanged = [safeThis, targetSongId](const SongPrintSettings& settings) {
        if (safeThis == nullptr) return;
        std::optional<int64_t> effectiveSongId = targetSongId;
        if (!effectiveSongId.has_value() && safeThis->currentSong_.has_value() && safeThis->currentSong_->id.has_value()) {
            effectiveSongId = safeThis->currentSong_->id;
        }
        if (effectiveSongId.has_value()) {
            try {
                safeThis->db_.updateSongPrintSettings(*effectiveSongId, settings);
            } catch (...) {
                return;
            }
            if (safeThis->currentSong_.has_value() && safeThis->currentSong_->id.has_value() &&
                *safeThis->currentSong_->id == *effectiveSongId) {
                safeThis->currentSong_->printSettings = settings;
            }
            for (auto& song : safeThis->songs_) {
                if (song.id.has_value() && *song.id == *effectiveSongId) {
                    song.printSettings = settings;
                    break;
                }
            }
        } else if (safeThis->currentSong_.has_value()) {
            safeThis->currentSong_->printSettings = settings;
        }
    };
    juce::Component::SafePointer<ChordSheetViewerComponent> safeViewer(viewer.get());
    viewer->onValidateChartVersion = [safeThis, targetSongId, activeSheetId](const std::string& version, std::string* errorOut) -> bool {
        if (safeThis == nullptr) return true;
        std::optional<int64_t> sid = targetSongId;
        if (!sid.has_value() && safeThis->currentSong_.has_value()) sid = safeThis->currentSong_->id;
        if (!sid.has_value()) return true;
        const std::string trimmedVer = ChordProParser::trim(version);
        if (safeThis->db_.hasDuplicateChordSheetVersion(*sid, trimmedVer, *activeSheetId)) {
            if (errorOut) {
                *errorOut = trimmedVer.empty()
                    ? "Another chord sheet on this song already has an empty version."
                    : ("Version \"" + trimmedVer + "\" already exists for this song.");
            }
            return false;
        }
        return true;
    };
    viewer->onChartMetadataChanged = [safeThis, targetSongId, activeSheetId](const std::string& newTitle,
                                                                             const std::string& newVersion,
                                                                             std::string* errorOut) -> bool {
        if (safeThis == nullptr || !activeSheetId->has_value()) return true;
        const std::string trimmedTitle = ChordProParser::trim(newTitle);
        const std::string trimmedVer = ChordProParser::trim(newVersion);

        if (safeThis->currentSong_.has_value() && safeThis->currentSong_->id.has_value() &&
            (!targetSongId.has_value() || *safeThis->currentSong_->id == *targetSongId)) {
            for (size_t i = 0; i < safeThis->currentSong_->chordSheets.size(); ++i) {
                if (safeThis->currentSong_->chordSheets[i].id == *activeSheetId) {
                    safeThis->selectedChordSheetIndex_ = static_cast<int>(i);
                    if (!safeThis->updateCurrentChordSheetMetadata(trimmedTitle, trimmedVer, errorOut)) {
                        return false;
                    }
                    if (safeThis->chordSheetWindow_ != nullptr) {
                        const std::string lbl = safeThis->currentSong_->chordSheets[i].toDisplayLabel(safeThis->currentSong_->title);
                        safeThis->chordSheetWindow_->setName("Chord Sheet - " + juce::String::fromUTF8(lbl.c_str()));
                    }
                    return true;
                }
            }
        }
        if (targetSongId.has_value()) {
            if (auto targetSong = safeThis->db_.loadSong(*targetSongId); targetSong.has_value()) {
                if (const auto* sheet = targetSong->findChordSheet(*activeSheetId); sheet != nullptr && sheet->id.has_value()) {
                    if (safeThis->db_.hasDuplicateChordSheetVersion(*targetSong->id, trimmedVer, *sheet->id)) {
                        if (errorOut) *errorOut = "Version \"" + trimmedVer + "\" already exists for this song.";
                        return false;
                    }
                    const std::string effTitle = trimmedTitle.empty() ? targetSong->title : trimmedTitle;
                    std::string updatedPath = sheet->filePath;
                    if (auto renamed = ChordProService::renameChordSheetFile(sheet->filePath, effTitle, trimmedVer);
                        renamed.has_value()) {
                        updatedPath = *renamed;
                    }
                    if (!safeThis->db_.updateSongChordSheet(*targetSong->id, *sheet->id, effTitle, updatedPath, trimmedVer)) {
                        if (errorOut) *errorOut = "Version \"" + trimmedVer + "\" already exists for this song.";
                        return false;
                    }
                    safeThis->refreshSongList();
                    if (safeThis->chordSheetWindow_ != nullptr) {
                        const std::string lbl = trimmedVer.empty() ? effTitle : (effTitle + " - " + trimmedVer);
                        safeThis->chordSheetWindow_->setName("Chord Sheet - " + juce::String::fromUTF8(lbl.c_str()));
                    }
                }
            }
        }
        return true;
    };
    viewer->onSaveText = [safeThis, safeViewer, targetSongId, activeSheetId, creatingNew](const std::string& newRawText, std::string* errOut) -> bool {
        if (safeThis == nullptr) return false;
        const std::string editedTitle = safeViewer != nullptr ? safeViewer->getChartTitle() : std::string{};
        const std::string editedVersion = safeViewer != nullptr ? safeViewer->getChartVersion() : std::string{};
        const bool isCreating = *creatingNew;

        if (targetSongId.has_value()) {
            // Ensure we save to the same song that opened this chart
            if (!safeThis->currentSong_.has_value() || !safeThis->currentSong_->id.has_value() ||
                *safeThis->currentSong_->id != *targetSongId) {
                auto targetSong = safeThis->db_.loadSong(*targetSongId);
                if (!targetSong.has_value()) {
                    if (errOut) *errOut = "Song no longer exists in library.";
                    return false;
                }
                const auto* sheet = isCreating ? nullptr : targetSong->findChordSheet(*activeSheetId);
                const std::string effTitle = !editedTitle.empty()
                    ? editedTitle
                    : (sheet != nullptr && !sheet->name.empty() ? sheet->name : targetSong->title);
                const std::string effVersion = !editedVersion.empty()
                    ? editedVersion
                    : (sheet != nullptr ? sheet->version : targetSong->nextDefaultChordSheetVersion());
                if (safeThis->db_.hasDuplicateChordSheetVersion(*targetSong->id, effVersion, sheet ? sheet->id : std::nullopt)) {
                    if (errOut) *errOut = "Version \"" + effVersion + "\" already exists for this song.";
                    return false;
                }
                const std::string existingPath = (sheet != nullptr) ? sheet->filePath : std::string{};
                auto stored = ChordProService::saveChordSheetTextForSong(
                    *targetSong->id, effTitle, newRawText, existingPath, errOut, effVersion);
                if (!stored.has_value()) return false;
                std::string finalPath = *stored;
                if (auto renamed = ChordProService::renameChordSheetFile(finalPath, effTitle, effVersion);
                    renamed.has_value()) {
                    finalPath = *renamed;
                }
                if (sheet != nullptr && sheet->id.has_value()) {
                    safeThis->db_.updateSongChordSheet(*targetSong->id, *sheet->id, effTitle, finalPath, effVersion);
                    *activeSheetId = sheet->id;
                } else {
                    auto added = safeThis->db_.addSongChordSheet(*targetSong->id, effTitle, finalPath, effVersion);
                    *activeSheetId = added.id;
                }
                *creatingNew = false;
                safeThis->refreshSongList();
                return true;
            }
            if (!isCreating && activeSheetId->has_value()) {
                for (size_t i = 0; i < safeThis->currentSong_->chordSheets.size(); ++i) {
                    if (safeThis->currentSong_->chordSheets[i].id == *activeSheetId) {
                        safeThis->selectedChordSheetIndex_ = static_cast<int>(i);
                        break;
                    }
                }
            }
        }
        const bool ok = safeThis->saveManualChordSheetText(newRawText, errOut, isCreating, editedTitle, editedVersion);
        if (ok) {
            *creatingNew = false;
            if (const auto* savedSheet = safeThis->getSelectedChordSheet(); savedSheet != nullptr) {
                *activeSheetId = savedSheet->id;
                if (safeThis->chordSheetWindow_ != nullptr && safeThis->currentSong_.has_value()) {
                    const std::string lbl = savedSheet->toDisplayLabel(safeThis->currentSong_->title);
                    safeThis->chordSheetWindow_->setName("Chord Sheet - " + juce::String::fromUTF8(lbl.c_str()));
                }
            }
            safeThis->refreshEmbeddedChordPreview(true);
        }
        return ok;
    };
    viewer->onReplaceClicked = [safeThis]() {
        if (safeThis != nullptr) safeThis->handleImportChordSheet(true);
    };
    viewer->onCloseClicked = [safeThis]() {
        if (safeThis != nullptr) safeThis->chordSheetWindow_.reset();
    };

    const int defaultW = startInEditMode ? 1060 : 860;
    const int defaultH = 760;

    if (!chordSheetWindow_) {
        chordSheetWindow_ = std::make_unique<ChordSheetDialogWindow>(windowTitle, [safeThis]() {
            if (safeThis != nullptr) safeThis->chordSheetWindow_.reset();
        });
        chordSheetWindow_->setUsingNativeTitleBar(true);
        chordSheetWindow_->setResizable(true, true);
        chordSheetWindow_->setResizeLimits(620, 460, 1800, 1400);
        viewer->setSize(defaultW, defaultH);
        chordSheetWindow_->setContentOwned(viewer.release(), true);
        chordSheetWindow_->centreAroundComponent(this, defaultW, defaultH);
        chordSheetWindow_->setVisible(true);
    } else {
        chordSheetWindow_->setName(windowTitle);
        const int prevW = std::max(defaultW, chordSheetWindow_->getContentComponent()
                                            ? chordSheetWindow_->getContentComponent()->getWidth()
                                            : defaultW);
        const int prevH = std::max(460, chordSheetWindow_->getContentComponent()
                                            ? chordSheetWindow_->getContentComponent()->getHeight()
                                            : defaultH);
        viewer->setSize(prevW, prevH);
        chordSheetWindow_->setContentOwned(viewer.release(), true);
        chordSheetWindow_->setVisible(true);
        chordSheetWindow_->toFront(true);
    }
}

void LibraryView::handleRemoveChordSheet() {
    if (!currentSong_.has_value() || !currentSong_->id.has_value() || getCurrentChordSheetPath().empty()) {
        return;
    }

    const int64_t songId = *currentSong_->id;
    const auto* sel = getSelectedChordSheet();
    const std::string displayLabel = (sel != nullptr)
        ? sel->toDisplayLabel(currentSong_->title)
        : ChordProService::getDisplayFileName(getCurrentChordSheetPath());
    juce::Component::SafePointer<LibraryView> safeThis(this);
    juce::AlertWindow::showOkCancelBox(
        juce::MessageBoxIconType::WarningIcon,
        "Remove Chord Sheet",
        "Remove \"" + juce::String::fromUTF8(displayLabel.c_str()) + "\" from this song?\n\n"
        "This will delete the stored chord sheet copy from app storage.",
        "Remove",
        "Cancel",
        this,
        juce::ModalCallbackFunction::create([safeThis, songId](int result) {
            if (safeThis == nullptr || result == 0) return;
            if (!safeThis->currentSong_.has_value() || !safeThis->currentSong_->id.has_value() ||
                *safeThis->currentSong_->id != songId) {
                return;
            }
            safeThis->removeCurrentChordSheet();
        }));
}

void LibraryView::paint(juce::Graphics& g) {
    AppTheme::paintTintedPageBackground(g, getLocalBounds(), AppTheme::pageBgLibrary, AppTheme::tabLibraryAccent);

    const auto cardBorder = AppTheme::borderCol.interpolatedWith(AppTheme::tabLibraryAccent, 0.28f);

    auto paintTitledCard = [&](const juce::Rectangle<int>& bounds, const juce::String& title, juce::Colour fillCol) {
        if (bounds.isEmpty()) return;
        auto r = bounds.toFloat().reduced(0.5f);
        g.setColour(fillCol);
        g.fillRoundedRectangle(r, 6.0f);
        g.setColour(cardBorder);
        g.drawRoundedRectangle(r, 6.0f, 1.0f);

        g.setFont(juce::FontOptions(19.0f, juce::Font::bold));
        g.setColour(AppTheme::textMuted.brighter(0.18f));
        g.drawText(title,
                   bounds.getX() + 8,
                   bounds.getY() + 6,
                   std::max(0, bounds.getWidth() - 16),
                   22,
                   juce::Justification::centred,
                   true);
    };

    // Left Card: "SONGS" (matching Play Live sidebar card style)
    paintTitledCard(songsCardBounds_, "SONGS", AppTheme::bgPanel.withAlpha(0.68f));

    // Middle Top Card: "SONG DETAILS"
    paintTitledCard(songDetailsCardBounds_, "SONG DETAILS", AppTheme::pageBgLibrary.brighter(0.04f));

    // Middle Bottom Card: "ARRANGEMENTS"
    paintTitledCard(arrangementsCardBounds_, "ARRANGEMENTS", AppTheme::pageBgLibrary.brighter(0.04f));

    // Right Card: "CHORDS" titled card + selector/Add/Remove bar + live visual Chord Sheet viewer
    if (!chordPreviewCardBounds_.isEmpty()) {
        constexpr int kChordTopBarH = 70; // 34px "CHORDS" title + 36px selector bar
        auto r = chordPreviewCardBounds_.toFloat().reduced(0.5f);
        g.setColour(AppTheme::bgDark);
        g.fillRoundedRectangle(r, 6.0f);

        // Top header + selector bar background (clipped cleanly to card rounded corners)
        {
            juce::Graphics::ScopedSaveState state(g);
            juce::Path clip;
            clip.addRoundedRectangle(r, 6.0f);
            g.reduceClipRegion(clip);
            g.setColour(AppTheme::pageBgLibrary.brighter(0.04f));
            g.fillRect(chordPreviewCardBounds_.getX(),
                       chordPreviewCardBounds_.getY(),
                       chordPreviewCardBounds_.getWidth(),
                       kChordTopBarH);
            g.setColour(AppTheme::borderCol);
            g.drawHorizontalLine(chordPreviewCardBounds_.getY() + kChordTopBarH,
                                 static_cast<float>(chordPreviewCardBounds_.getX()),
                                 static_cast<float>(chordPreviewCardBounds_.getRight()));
        }

        g.setFont(juce::FontOptions(19.0f, juce::Font::bold));
        g.setColour(AppTheme::textMuted.brighter(0.18f));
        g.drawText("CHORDS",
                   chordPreviewCardBounds_.getX() + 8,
                   chordPreviewCardBounds_.getY() + 6,
                   std::max(0, chordPreviewCardBounds_.getWidth() - 16),
                   22,
                   juce::Justification::centred,
                   true);

        g.setColour(cardBorder);
        g.drawRoundedRectangle(r, 6.0f, 1.0f);

        if (!embeddedChordViewerHasChart_) {
            auto inner = chordPreviewCardBounds_.withTrimmedTop(kChordTopBarH).reduced(16);
            auto msgArea = inner.withSizeKeepingCentre(std::min(340, inner.getWidth()), 64);
            g.setFont(juce::FontOptions(15.0f, juce::Font::bold));
            g.setColour(AppTheme::textMuted);
            g.drawText(embeddedPreviewMissingMsg_.empty() ? "No Chord Sheet Attached" : "Chord Sheet Unavailable",
                       msgArea.removeFromTop(24),
                       juce::Justification::centred,
                       true);
            g.setFont(juce::FontOptions(12.5f));
            g.setColour(AppTheme::textMuted.withAlpha(0.75f));
            g.drawFittedText(embeddedPreviewMissingMsg_.empty()
                                 ? "Click + Add above to import a ChordPro file or create a new chart."
                                 : juce::String(embeddedPreviewMissingMsg_),
                             msgArea,
                             juce::Justification::centred,
                             3);
        }
    }
}

void LibraryView::resized() {
    // Left Card: New Song button (top) + Search bar + Songs list
    const int baseLeftCardW = std::clamp(getWidth() / 5, 220, 286);
    const int leftCardW = static_cast<int>(std::round(static_cast<double>(baseLeftCardW) * 1.20));
    songsCardBounds_ = juce::Rectangle<int>(8, 4, leftCardW, std::max(0, getHeight() - 8));
    auto leftCol = songsCardBounds_.reduced(8, 0)
                                   .withTrimmedTop(34)
                                   .withTrimmedBottom(8);

    newSongButton_.setBounds(leftCol.removeFromTop(28));
    leftCol.removeFromTop(6);

    auto searchRow = leftCol.removeFromTop(28);
    if (searchClearButton_.isVisible()) {
        searchClearButton_.setBounds(searchRow.removeFromRight(26));
        searchRow.removeFromRight(4);
    }
    searchEditor_.setBounds(searchRow);
    leftCol.removeFromTop(8);

    songListBox_.setBounds(leftCol);

    // Keep Middle Card (Song Editor) at its exact 40% baseline width; give the +20% Songs increase out of Right Card (Chord Sheet)
    const int cardGap = 8;
    const int baseMidStartX = 8 + baseLeftCardW + cardGap;
    const int baseRemainingW = std::max(0, getWidth() - baseMidStartX - 4);
    const int desiredEditorW = std::max(0, static_cast<int>(std::round(static_cast<double>(std::max(0, baseRemainingW - cardGap)) * 0.40)));

    const int midStartX = songsCardBounds_.getRight() + cardGap;
    const int remainingW = std::max(0, getWidth() - midStartX - 4);
    const int editorW = std::min(desiredEditorW, std::max(0, remainingW - cardGap - 200));

    auto midColumn = juce::Rectangle<int>(midStartX, 4, editorW, std::max(0, getHeight() - 8));
    chordPreviewCardBounds_ = juce::Rectangle<int>(midColumn.getRight() + cardGap,
                                                   4,
                                                   std::max(0, remainingW - editorW - cardGap),
                                                   std::max(0, getHeight() - 8));

    // Right Card: "CHORDS" title (34px) + selector bar (36px): [Chord Sheet Picker] [+ Add] [Edit] [Remove]
    constexpr int kChordTitleH = 34;
    constexpr int kChordSelectorH = 36;
    constexpr int kChordTopBarH = kChordTitleH + kChordSelectorH; // 70px
    chordSheetLabel_.setVisible(false);
    viewChordSheetButton_.setVisible(false);
    editChordSheetButton_.setVisible(true);
    {
        auto chordTopBar = chordPreviewCardBounds_.reduced(1, 1)
                                                  .withTrimmedTop(kChordTitleH)
                                                  .removeFromTop(kChordSelectorH)
                                                  .reduced(10, 5);
        removeChordSheetButton_.setBounds(chordTopBar.removeFromRight(70));
        chordTopBar.removeFromRight(6);
        editChordSheetButton_.setBounds(chordTopBar.removeFromRight(56));
        chordTopBar.removeFromRight(6);
        addChordSheetButton_.setBounds(chordTopBar.removeFromRight(66));
        chordTopBar.removeFromRight(8);
        chordSheetPicker_.setBounds(chordTopBar);
    }

    if (embeddedChordViewer_) {
        embeddedChordViewer_->setBounds(chordPreviewCardBounds_.reduced(1).withTrimmedTop(kChordTopBarH));
    }

    // Middle Column split into two stacked titled cards: "SONG DETAILS" (top) and "ARRANGEMENTS" (bottom)
    headerLabel_.setVisible(false);
    addToSetButton_.setVisible(false);
    attachmentHeader_.setVisible(false);
    titleLabel_.setVisible(true);

    const int cardHeaderTop = 34; // 6px top + 22px title + 6px gap (matches Play Live SET/SONGS cards)
    const int cardPadX = 10;
    const int cardPadBottom = 10;
    const int labelW = 84;
    const int rowH = 26;
    const int gap = 7;

    const int detailsInnerW = std::max(0, midColumn.getWidth() - cardPadX * 2);
    const float availTitleTextW = static_cast<float>(std::max(60, detailsInnerW - labelW - 16));
    const float titleTextW = juce::GlyphArrangement::getStringWidth(titleEditor_.getFont(), titleEditor_.getText());
    const bool wrapsTwoLines = (titleTextW > availTitleTextW);
    const int titleH = wrapsTwoLines ? 56 : 34;
    const bool singleRowTempoKeyTime = (detailsInnerW >= 360);
    const int tempoKeyTimeH = singleRowTempoKeyTime ? rowH : (rowH * 2 + gap);
    const int notesH = 48;
    const int deleteBtnH = 26;

    const int detailsCardH = cardHeaderTop + titleH + (gap + 2) + rowH + gap + tempoKeyTimeH + gap + notesH + gap + deleteBtnH + cardPadBottom;
    songDetailsCardBounds_ = midColumn.removeFromTop(std::min(detailsCardH, std::max(0, midColumn.getHeight() - 120)));

    // Subtle auto-save status tucked in top-right of SONG DETAILS card header
    autoSaveStatusLabel_.setBounds(songDetailsCardBounds_.getRight() - 96,
                                   songDetailsCardBounds_.getY() + 8,
                                   86,
                                   18);

    auto detailsCol = songDetailsCardBounds_.reduced(cardPadX, 0)
                                            .withTrimmedTop(cardHeaderTop)
                                            .withTrimmedBottom(cardPadBottom);

    {
        auto row1 = detailsCol.removeFromTop(titleH);
        titleLabel_.setBounds(row1.removeFromLeft(labelW));
        titleEditor_.setBounds(row1);
    }

    detailsCol.removeFromTop(gap + 2);
    auto row2 = detailsCol.removeFromTop(rowH);
    artistLabel_.setBounds(row2.removeFromLeft(labelW));
    artistEditor_.setBounds(row2);

    detailsCol.removeFromTop(gap);
    if (singleRowTempoKeyTime) {
        auto row3 = detailsCol.removeFromTop(rowH);
        const int tempoLblW = std::min(labelW, std::max(46, detailsCol.getWidth() - 320));
        tempoLabel_.setBounds(row3.removeFromLeft(tempoLblW));
        tempoEditor_.setBounds(row3.removeFromLeft(48));
        row3.removeFromLeft(3);
        tempoTapButton_.setBounds(row3.removeFromLeft(36));

        const int segGap = std::clamp((row3.getWidth() - 196) / 2, 6, 14);
        row3.removeFromLeft(segGap);
        keyLabel_.setBounds(row3.removeFromLeft(30));
        keyBox_.setBounds(row3.removeFromLeft(64));

        row3.removeFromLeft(segGap);
        timeSigLabel_.setBounds(row3.removeFromLeft(38));
        timeSigBox_.setBounds(row3.removeFromLeft(std::min(68, std::max(52, row3.getWidth()))));
    } else {
        auto row3a = detailsCol.removeFromTop(rowH);
        tempoLabel_.setBounds(row3a.removeFromLeft(labelW));
        tempoEditor_.setBounds(row3a.removeFromLeft(50));
        row3a.removeFromLeft(4);
        tempoTapButton_.setBounds(row3a.removeFromLeft(38));
        row3a.removeFromLeft(8);
        keyLabel_.setBounds(row3a.removeFromLeft(30));
        keyBox_.setBounds(row3a.removeFromLeft(std::min(68, std::max(50, row3a.getWidth()))));

        detailsCol.removeFromTop(gap);
        auto row3b = detailsCol.removeFromTop(rowH);
        timeSigLabel_.setBounds(row3b.removeFromLeft(labelW));
        timeSigBox_.setBounds(row3b.removeFromLeft(72));
    }

    detailsCol.removeFromTop(gap);
    auto row4 = detailsCol.removeFromTop(notesH);
    notesLabel_.setBounds(row4.removeFromLeft(labelW));
    notesEditor_.setBounds(row4);

    detailsCol.removeFromTop(gap);
    auto deleteRow = detailsCol.removeFromTop(deleteBtnH);
    deleteSongButton_.setBounds(deleteRow.removeFromRight(std::min(120, deleteRow.getWidth())));

    midColumn.removeFromTop(cardGap);

    // Bottom Middle Card: "ARRANGEMENTS" (arrangement picker, buttons, summary, warnings, track list)
    arrangementsCardBounds_ = midColumn;
    auto arrCol = arrangementsCardBounds_.reduced(cardPadX, 0)
                                         .withTrimmedTop(cardHeaderTop)
                                         .withTrimmedBottom(cardPadBottom);

    arrangementPicker_.setBounds(arrCol.removeFromTop(26));

    arrCol.removeFromTop(6);
    {
        const int bGap = 5;
        if (arrCol.getWidth() >= 540) {
            auto attachRow2 = arrCol.removeFromTop(26);
            const int avail = std::max(0, attachRow2.getWidth() - bGap * 3);
            const int w1 = avail / 4;
            const int w2 = avail / 4;
            const int w3 = avail / 4;
            const int w4 = std::max(0, avail - w1 - w2 - w3);
            attachFolderButton_.setBounds(attachRow2.removeFromLeft(w1));
            attachRow2.removeFromLeft(bGap);
            editArrangementButton_.setBounds(attachRow2.removeFromLeft(w2));
            attachRow2.removeFromLeft(bGap);
            duplicateArrangementButton_.setBounds(attachRow2.removeFromLeft(w3));
            attachRow2.removeFromLeft(bGap);
            removeArrangementButton_.setBounds(attachRow2.removeFromLeft(w4));
        } else {
            auto attachRow2a = arrCol.removeFromTop(26);
            const int availA = std::max(0, attachRow2a.getWidth() - bGap);
            const int leftW = availA / 2;
            const int rightW = std::max(0, availA - leftW);
            attachFolderButton_.setBounds(attachRow2a.removeFromLeft(leftW));
            attachRow2a.removeFromLeft(bGap);
            editArrangementButton_.setBounds(attachRow2a.removeFromLeft(rightW));

            arrCol.removeFromTop(5);
            auto attachRow2b = arrCol.removeFromTop(26);
            duplicateArrangementButton_.setBounds(attachRow2b.removeFromLeft(leftW));
            attachRow2b.removeFromLeft(bGap);
            removeArrangementButton_.setBounds(attachRow2b.removeFromLeft(rightW));
        }
    }

    arrCol.removeFromTop(6);
    const bool hasStatusText = attachmentStatusLabel_.getText().trim().isNotEmpty();
    attachmentStatusLabel_.setBounds(arrCol.removeFromTop(hasStatusText ? 30 : 18));

    if (attachmentWarningBox_.isVisible()) {
        arrCol.removeFromTop(4);
        attachmentWarningBox_.setBounds(arrCol.removeFromTop(76));
    }

    arrCol.removeFromTop(6);
    tracksViewport_.setBounds(arrCol);
    if (tracksContainer_) {
        tracksContainer_->setSize(std::max(100, tracksViewport_.getWidth() - 18), tracksContainer_->getHeight());
    }
}

} // namespace tracks
