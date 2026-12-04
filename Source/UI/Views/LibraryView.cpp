#include "LibraryView.h"
#include "../../Common/AppTheme.h"
#include "../../Models/AvailableSections.h"
#include "../../Models/ChordProParser.h"
#include "../../Audio/BpmDetector.h"
#include "../../Audio/MidiTempoImporter.h"
#include "../../Audio/SectionJumpUtils.h"
#include "../../Services/ChordProService.h"
#include "../../Services/YouTubeStemService.h"
#include "../Widgets/AnchorWaveformComponent.h"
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

    newSongButton_.setColour(juce::TextButton::buttonColourId, AppTheme::primaryBlue);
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
                safeThis->stopTimer();
                safeThis->hasPendingAutoSave_ = false;
                safeThis->chordSheetWindow_.reset();
                safeThis->audioEngine_.invalidateCachedSong(songId);
                safeThis->db_.deleteSong(songId);
                AudioAttachmentService::removeSongStorage(songId);
                ChordProService::removeSongChordSheet(songId);
                safeThis->clearEditor();
                safeThis->refreshSongList();
            }));
    };
    addAndMakeVisible(deleteSongButton_);

    // Editor fields
    headerLabel_.setFont(juce::Font(18.0f, juce::Font::bold));
    headerLabel_.setColour(juce::Label::textColourId, AppTheme::textLight);
    addAndMakeVisible(headerLabel_);

    autoSaveStatusLabel_.setFont(juce::Font(11.5f, juce::Font::plain));
    autoSaveStatusLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
    autoSaveStatusLabel_.setJustificationType(juce::Justification::centredRight);
    addAndMakeVisible(autoSaveStatusLabel_);

    addToSetButton_.setWantsKeyboardFocus(false);
    addToSetButton_.setColour(juce::TextButton::buttonColourId, AppTheme::tabLiveAccent.darker(0.15f));
    addToSetButton_.setColour(juce::TextButton::textColourOffId, juce::Colours::white);
    addToSetButton_.setTooltip("Add this song (and selected arrangement) straight to a setlist");
    addToSetButton_.setEnabled(false);
    addToSetButton_.onClick = [this]() { handleAddToSetClick(); };
    addAndMakeVisible(addToSetButton_);

    auto setupField = [this](juce::Label& lbl, juce::TextEditor& ed, bool flushOnReturn) {
        lbl.setFont(juce::Font(12.0f, juce::Font::bold));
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

    // Chord Sheet (ChordPro) row
    chordSheetLabel_.setFont(juce::Font(12.0f, juce::Font::bold));
    chordSheetLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
    addAndMakeVisible(chordSheetLabel_);

    chordSheetStatusLabel_.setFont(juce::Font(12.0f, juce::Font::plain));
    chordSheetStatusLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
    chordSheetStatusLabel_.setText("None attached", juce::dontSendNotification);
    addAndMakeVisible(chordSheetStatusLabel_);

    viewChordSheetButton_.setWantsKeyboardFocus(false);
    viewChordSheetButton_.setColour(juce::TextButton::buttonColourId, AppTheme::primaryBlue);
    viewChordSheetButton_.setTooltip("Open formatted ChordPro chart viewer");
    viewChordSheetButton_.setEnabled(false);
    viewChordSheetButton_.onClick = [this]() { handleViewChordSheet(); };
    addAndMakeVisible(viewChordSheetButton_);

    editChordSheetButton_.setWantsKeyboardFocus(false);
    editChordSheetButton_.setColour(juce::TextButton::buttonColourId, AppTheme::accentGreen.darker(0.25f));
    editChordSheetButton_.setTooltip("Create a new ChordPro chart manually with live preview");
    editChordSheetButton_.onClick = [this]() { handleEditOrCreateChordSheet(); };
    addAndMakeVisible(editChordSheetButton_);

    importChordSheetButton_.setWantsKeyboardFocus(false);
    importChordSheetButton_.setTooltip("Import a ChordPro chord sheet (.cho, .chordpro, .txt)");
    importChordSheetButton_.onClick = [this]() { handleImportChordSheet(); };
    addAndMakeVisible(importChordSheetButton_);

    removeChordSheetButton_.setWantsKeyboardFocus(false);
    removeChordSheetButton_.setColour(juce::TextButton::buttonColourId, AppTheme::dangerRed);
    removeChordSheetButton_.setTooltip("Remove attached chord sheet from this song");
    removeChordSheetButton_.setEnabled(false);
    removeChordSheetButton_.onClick = [this]() { handleRemoveChordSheet(); };
    addAndMakeVisible(removeChordSheetButton_);

    // Key ComboBox
    keyLabel_.setFont(juce::Font(12.0f, juce::Font::bold));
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
    timeSigLabel_.setFont(juce::Font(12.0f, juce::Font::bold));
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
    attachmentHeader_.setFont(juce::Font(14.0f, juce::Font::bold));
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
        }
    };
    addAndMakeVisible(arrangementPicker_);

    attachFolderButton_.onClick = [this]() { handleChooseFolder(); };
    addAndMakeVisible(attachFolderButton_);

    editArrangementButton_.setEnabled(false);
    editArrangementButton_.onClick = [this]() { handleEditArrangement(); };
    addAndMakeVisible(editArrangementButton_);

    removeArrangementButton_.setColour(juce::TextButton::buttonColourId, AppTheme::dangerRed);
    removeArrangementButton_.setEnabled(false);
    removeArrangementButton_.onClick = [this]() { handleRemoveArrangement(); };
    addAndMakeVisible(removeArrangementButton_);

    attachmentStatusLabel_.setFont(juce::Font(11.0f, juce::Font::plain));
    attachmentStatusLabel_.setColour(juce::Label::textColourId, AppTheme::warningAmber);
    addAndMakeVisible(attachmentStatusLabel_);

    attachmentWarningBox_.setMultiLine(true, true);
    attachmentWarningBox_.setReadOnly(true);
    attachmentWarningBox_.setScrollbarsShown(true);
    attachmentWarningBox_.setCaretVisible(false);
    attachmentWarningBox_.setFont(juce::Font(11.5f, juce::Font::plain));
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
    const int titleRightMargin = hasChart ? 62 : 12;

    g.setFont(juce::Font(13.0f, juce::Font::bold));
    g.setColour(AppTheme::textLight);
    g.drawText(s.title, 12, 4, std::max(40, width - 12 - titleRightMargin), 16, juce::Justification::centredLeft, true);

    if (hasChart) {
        juce::Rectangle<float> pill(static_cast<float>(width - 54), 5.0f, 44.0f, 15.0f);
        g.setColour(AppTheme::primaryBlue.withAlpha(0.22f));
        g.fillRoundedRectangle(pill, 4.0f);
        g.setColour(AppTheme::primaryBlue.withAlpha(0.75f));
        g.drawRoundedRectangle(pill, 4.0f, 1.0f);
        g.setFont(juce::Font(9.5f, juce::Font::bold));
        g.setColour(AppTheme::primaryBlue.brighter(0.55f));
        g.drawText("CHART", pill.toNearestInt(), juce::Justification::centred, false);
    }

    g.setFont(juce::Font(11.0f, juce::Font::plain));
    g.setColour(AppTheme::textMuted);
    juce::String subtitle = juce::String(s.artist) + " (" + juce::String(s.tempo) + " BPM, " + juce::String(s.key) + ", " + juce::String(s.timeSignature) + ")";
    g.drawText(subtitle, 12, 20, width - 24, 14, juce::Justification::centredLeft, true);

    g.setColour(AppTheme::borderCol);
    g.drawHorizontalLine(height - 1, 0.0f, static_cast<float>(width));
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
    tracksModified_ = false;
    setAttachmentWarning("");
    refreshArrangementPicker();
    updateAttachmentStatusAndButtons();
    updateChordSheetControls();
    rebuildTrackWidgets();
    addToSetButton_.setEnabled(song.id.has_value());
    setAutoSaveStatus("Saved", AppTheme::textMuted.withAlpha(0.75f));
    isLoadingToEditor_ = false;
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
    tracksModified_ = false;
    setAttachmentWarning("");
    refreshArrangementPicker();
    updateAttachmentStatusAndButtons();
    updateChordSheetControls();
    rebuildTrackWidgets();
    setAutoSaveStatus("", AppTheme::textMuted);
    isLoadingToEditor_ = false;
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
    removeArrangementButton_.setEnabled(hasSelection);

    if (!hasSelection) {
        attachmentStatusLabel_.setText("", juce::dontSendNotification);
        return;
    }

    const auto& arr = pendingArrangements_[static_cast<size_t>(selectedArrangementIndex_)];

    juce::String status = arr.tracks.empty()
                              ? "No audio tracks (click/guide only)"
                              : (juce::String(arr.tracks.size()) + " audio file(s)");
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
        status += "  |  " + juce::String(arr.tempoPoints.size()) +
                  (arr.tempoPoints.size() == 1 ? " tempo change" : " tempo changes");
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

void LibraryView::openArrangementDialog(std::optional<int> editIndex) {
    const bool isEditMode = editIndex.has_value() &&
                            *editIndex >= 0 &&
                            *editIndex < static_cast<int>(pendingArrangements_.size());

    struct SectionCopySource {
        std::string displayLabel;
        std::string shortName;
        bool isSameSong = true;
        std::vector<SongSection> sections;
    };

    class ArrangementDialogContent : public juce::Component {
    public:
        ArrangementDialogContent(AudioEngine& audioEngine,
                                 bool editMode,
                                 const SongArrangement& initialArr,
                                 const juce::String& initialDir,
                                 std::vector<SectionCopySource> copySources,
                                 std::string songChordSheetPath,
                                 std::function<void(SongArrangement, bool, const juce::String&)> onConfirm)
            : audioEngine_(audioEngine),
              isEditMode_(editMode),
              originalArr_(initialArr),
              initialDir_(initialDir),
              copySources_(std::move(copySources)),
              songChordSheetPath_(std::move(songChordSheetPath)),
              sections_(initialArr.sections),
              tempoPoints_(initialArr.tempoPoints),
              audioAnchorSeconds_(std::max(0.0, initialArr.audioAnchorSeconds)),
              audioAnchorBar_(std::max(1, initialArr.audioAnchorBar)),
              onConfirm_(std::move(onConfirm)) {
            sortAndReindexTempoPoints();
            auto setupLbl = [this](juce::Label& l) {
                l.setFont(juce::Font(12.0f, juce::Font::bold));
                l.setColour(juce::Label::textColourId, AppTheme::textLight);
                addAndMakeVisible(l);
            };

            setupLbl(nameLabel_);
            nameEditor_.setJustification(juce::Justification::centredLeft);
            nameEditor_.setText(initialArr.name, false);
            nameEditor_.setTextToShowWhenEmpty("e.g. Loud Final Chorus, Quiet Ending...", AppTheme::textMuted.withAlpha(0.6f));
            addAndMakeVisible(nameEditor_);

            setupLbl(dirLabel_);
            dirEditor_.setJustification(juce::Justification::centredLeft);
            dirEditor_.setText(initialDir, false);
            dirEditor_.setTextToShowWhenEmpty(
                (editMode && !initialArr.tracks.empty())
                    ? "Keep current audio files, browse to replace, or Clear for click-only..."
                    : "Optional - leave blank for click/guide-only arrangement...",
                AppTheme::textMuted.withAlpha(0.6f));
            dirEditor_.onTextChange = [this]() {
                const bool empty = dirEditor_.getText().trim().isEmpty();
                if (empty && !originalArr_.tracks.empty()) {
                    tracksCleared_ = true;
                    setStatusMessage("No audio tracks (click/guide-only arrangement)", AppTheme::textMuted, false);
                } else if (empty) {
                    setStatusMessage("No audio tracks (click/guide-only arrangement)", AppTheme::textMuted, false);
                }
                clearDirButton_.setEnabled(!empty || (!tracksCleared_ && !originalArr_.tracks.empty()));
                confirmButton_.setEnabled(true);
            };
            addAndMakeVisible(dirEditor_);

            browseButton_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel);
            browseButton_.onClick = [this]() { openFolderChooser(); };
            addAndMakeVisible(browseButton_);

            clearDirButton_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel);
            clearDirButton_.setTooltip("Remove audio tracks from this arrangement");
            clearDirButton_.setEnabled(initialDir.isNotEmpty() || !initialArr.tracks.empty());
            clearDirButton_.onClick = [this]() {
                tracksCleared_ = true;
                dirEditor_.setText("", false);
                clearDirButton_.setEnabled(false);
                confirmButton_.setEnabled(true);
                setStatusMessage("Audio tracks cleared (click/guide-only arrangement)", AppTheme::textMuted, false);
                syncAnchorWaveformAudioFiles({});
            };
            addAndMakeVisible(clearDirButton_);

            setupLbl(ytLabel_);
            ytUrlEditor_.setJustification(juce::Justification::centredLeft);
            ytUrlEditor_.setTextToShowWhenEmpty(
                "Paste YouTube URL to extract stems (always includes Vocals)...",
                AppTheme::textMuted.withAlpha(0.6f));
            ytUrlEditor_.onReturnKey = [this]() {
                if (stemService_ && !stemService_->isRunning() && ytUrlEditor_.getText().trim().isNotEmpty()) {
                    handleYouTubeExtractClick();
                }
            };
            addAndMakeVisible(ytUrlEditor_);

            ytStemModeBox_.addItem("4 Stems", 4);
            ytStemModeBox_.addItem("6 Stems", 6);
            ytStemModeBox_.setSelectedId(4, juce::dontSendNotification);
            ytStemModeBox_.setTooltip("4 Stems: Drums, Bass, Other, Vocals\n6 Stems: Drums, Bass, Guitar, Piano, Other, Vocals");
            addAndMakeVisible(ytStemModeBox_);

            extractYtButton_.setColour(juce::TextButton::buttonColourId, AppTheme::tabLiveAccent);
            extractYtButton_.setTooltip("Download audio from YouTube and separate into 4 or 6 lossless stereo FLAC stems (always keeping Vocals.flac)");
            extractYtButton_.onClick = [this]() { handleYouTubeExtractClick(); };
            addAndMakeVisible(extractYtButton_);

            setupLbl(tempoLabel_);
            tempoEditor_.setJustification(juce::Justification::centred);
            tempoEditor_.setInputRestrictions(3, "0123456789");
            tempoEditor_.setText(juce::String(initialArr.tempo > 0 ? initialArr.tempo : 120), false);
            tempoEditor_.onTextChange = [this]() {
                updateSummary();
                syncAnchorWaveformMusicalContext();
            };
            addAndMakeVisible(tempoEditor_);

            tempoTapButton_.setWantsKeyboardFocus(false);
            tempoTapButton_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel);
            tempoTapButton_.setTooltip("Tap repeatedly to set arrangement tempo");
            tempoTapButton_.onClick = [this]() {
                if (auto bpm = tapTempoTracker_.tapNow(20, 300); bpm.has_value()) {
                    tempoEditor_.setText(juce::String(*bpm), false);
                    updateSummary();
                    syncAnchorWaveformMusicalContext();
                }
            };
            addAndMakeVisible(tempoTapButton_);

            applyDetectedBpmButton_.setWantsKeyboardFocus(false);
            applyDetectedBpmButton_.setColour(juce::TextButton::buttonColourId, AppTheme::accentGreen.darker(0.25f));
            applyDetectedBpmButton_.setColour(juce::TextButton::textColourOffId, juce::Colours::white);
            applyDetectedBpmButton_.onClick = [this]() {
                if (detectedBpm_.has_value()) {
                    tempoEditor_.setText(juce::String(*detectedBpm_), false);
                    updateSummary();
                    syncAnchorWaveformMusicalContext();
                    applyDetectedBpmButton_.setVisible(false);
                    resized();
                    repaint();
                }
            };
            addChildComponent(applyDetectedBpmButton_);

            setupLbl(keyLabel_);
            const char* keys[] = { "C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B",
                                   "Am", "Bbm", "Bm", "Cm", "C#m", "Dm", "Ebm", "Em", "Fm", "F#m", "Gm", "Abm" };
            int kid = 1;
            for (const char* k : keys) {
                keyBox_.addItem(k, kid++);
            }
            if (!initialArr.key.empty()) {
                keyBox_.setText(initialArr.key, juce::dontSendNotification);
            } else {
                keyBox_.setSelectedId(1, juce::dontSendNotification);
            }
            addAndMakeVisible(keyBox_);

            setupLbl(timeSigLabel_);
            const char* sigs[] = { "4/4", "3/4", "6/8", "12/8", "2/4", "5/4", "7/8" };
            int sid = 1;
            for (const char* s : sigs) {
                timeSigBox_.addItem(s, sid++);
            }
            if (!initialArr.timeSignature.empty()) {
                timeSigBox_.setText(initialArr.timeSignature, juce::dontSendNotification);
            } else {
                timeSigBox_.setSelectedId(1, juce::dontSendNotification);
            }
            timeSigBox_.onChange = [this]() { syncAnchorWaveformMusicalContext(); };
            addAndMakeVisible(timeSigBox_);

            statusBox_.setMultiLine(true, true);
            statusBox_.setReadOnly(true);
            statusBox_.setScrollbarsShown(true);
            statusBox_.setCaretVisible(false);
            statusBox_.setFont(juce::Font(11.5f, juce::Font::plain));
            addAndMakeVisible(statusBox_);
            if (isEditMode_ && !originalArr_.tracks.empty()) {
                setStatusMessage(juce::String(originalArr_.tracks.size()) + " existing audio file(s) attached (browse to replace, or Clear)",
                                 AppTheme::textMuted,
                                 false);
            } else {
                setStatusMessage("No audio tracks (click/guide-only arrangement - browse to add stems)",
                                 AppTheme::textMuted,
                                 false);
            }

            // Tab buttons: Track Sections | Tempo Map | Beat Grid
            sectionsTabButton_.onClick = [this]() { setActiveTab(0); };
            addAndMakeVisible(sectionsTabButton_);

            tempoTabButton_.onClick = [this]() { setActiveTab(1); };
            addAndMakeVisible(tempoTabButton_);

            anchorTabButton_.onClick = [this]() { setActiveTab(2); };
            addAndMakeVisible(anchorTabButton_);

            summaryLabel_.setFont(juce::Font(11.5f, juce::Font::bold));
            summaryLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
            summaryLabel_.setJustificationType(juce::Justification::centredRight);
            addAndMakeVisible(summaryLabel_);

            auto setupColHdr = [this](juce::Label& l, juce::Justification just) {
                l.setFont(juce::Font(11.0f, juce::Font::bold));
                l.setColour(juce::Label::textColourId, AppTheme::textMuted);
                l.setJustificationType(just);
                addAndMakeVisible(l);
            };
            setupColHdr(colNumLabel_, juce::Justification::centredLeft);
            setupColHdr(colNameLabel_, juce::Justification::centredLeft);
            setupColHdr(colBarsLabel_, juce::Justification::centredRight);

            setupColHdr(tempoColNumLabel_, juce::Justification::centredLeft);
            setupColHdr(tempoColPosLabel_, juce::Justification::centredLeft);
            setupColHdr(tempoColBpmLabel_, juce::Justification::centredLeft);
            setupColHdr(tempoColTransLabel_, juce::Justification::centredRight);

            rowsContent_ = std::make_unique<RowsContainer>(*this);
            viewport_.setViewedComponent(rowsContent_.get(), false);
            viewport_.setScrollBarsShown(true, false);
            viewport_.setScrollBarThickness(8);
            viewport_.onScrolled = [this]() {
                if (isDropdownVisible()) {
                    positionDropdown();
                }
            };
            addAndMakeVisible(viewport_);

            tempoRowsContent_ = std::make_unique<TempoRowsContainer>(*this);
            tempoViewport_.setViewedComponent(tempoRowsContent_.get(), false);
            tempoViewport_.setScrollBarsShown(true, false);
            tempoViewport_.setScrollBarThickness(8);
            addAndMakeVisible(tempoViewport_);

            anchorWaveform_ = std::make_unique<AnchorWaveformComponent>(audioEngine_);
            anchorWaveform_->onAnchorChanged = [this](double sec, int bar) {
                audioAnchorSeconds_ = std::max(0.0, sec);
                audioAnchorBar_ = std::max(1, bar);
                updateSummary();
            };
            addAndMakeVisible(anchorWaveform_.get());

            anchorHintLabel_.setFont(juce::Font(10.5f, juce::Font::italic));
            anchorHintLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted.withAlpha(0.85f));
            anchorHintLabel_.setJustificationType(juce::Justification::centredLeft);
            addAndMakeVisible(anchorHintLabel_);

            sectionErrorLabel_.setFont(juce::Font(11.0f, juce::Font::plain));
            sectionErrorLabel_.setColour(juce::Label::textColourId, AppTheme::dangerRed);
            addAndMakeVisible(sectionErrorLabel_);

            tempoStatusLabel_.setFont(juce::Font(11.0f, juce::Font::plain));
            tempoStatusLabel_.setColour(juce::Label::textColourId, AppTheme::dangerRed);
            addAndMakeVisible(tempoStatusLabel_);

            moveUpButton_.onClick = [this]() {
                hideDropdown();
                commitActiveEditIfValid();
                if (selectedRow_ <= 0 || selectedRow_ >= static_cast<int>(sections_.size())) return;
                std::swap(sections_[static_cast<size_t>(selectedRow_)], sections_[static_cast<size_t>(selectedRow_ - 1)]);
                reindexSections();
                selectedRow_--;
                refreshRowsLayout(false);
                updateSummary();
            };
            addAndMakeVisible(moveUpButton_);

            moveDownButton_.onClick = [this]() {
                hideDropdown();
                commitActiveEditIfValid();
                if (selectedRow_ < 0 || selectedRow_ >= static_cast<int>(sections_.size()) - 1) return;
                std::swap(sections_[static_cast<size_t>(selectedRow_)], sections_[static_cast<size_t>(selectedRow_ + 1)]);
                reindexSections();
                selectedRow_++;
                refreshRowsLayout(false);
                updateSummary();
            };
            addAndMakeVisible(moveDownButton_);

            removeSectionButton_.setColour(juce::TextButton::buttonColourId, AppTheme::dangerRed);
            removeSectionButton_.onClick = [this]() {
                hideDropdown();
                cancelInlineEdit(false);
                if (selectedRow_ < 0 || selectedRow_ >= static_cast<int>(sections_.size())) return;
                sections_.erase(sections_.begin() + selectedRow_);
                reindexSections();
                selectedRow_ = -1;
                refreshRowsLayout(false);
                updateSummary();
            };
            addAndMakeVisible(removeSectionButton_);

            copySectionsButton_.setColour(juce::TextButton::buttonColourId, AppTheme::primaryBlue.withAlpha(0.85f));
            copySectionsButton_.setEnabled(!copySources_.empty());
            copySectionsButton_.setTooltip(copySources_.empty()
                                               ? "No other arrangements with track sections to copy from"
                                               : "Copy track sections from another arrangement");
            copySectionsButton_.onClick = [this]() { openCopySectionsMenu(); };
            addAndMakeVisible(copySectionsButton_);

            importChordProButton_.setButtonText(songChordSheetPath_.empty() ? "From ChordPro..." : "From ChordPro");
            importChordProButton_.setColour(juce::TextButton::buttonColourId, AppTheme::tabLiveAccent.darker(0.25f));
            importChordProButton_.setTooltip(songChordSheetPath_.empty()
                                                 ? "Choose a ChordPro file to suggest track sections from"
                                                 : "Suggest track sections from this song's attached ChordPro chart");
            importChordProButton_.onClick = [this]() { handleImportSectionsFromChordPro(); };
            addAndMakeVisible(importChordProButton_);

            sectionHintLabel_.setFont(juce::Font(11.0f, juce::Font::italic));
            sectionHintLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted.withAlpha(0.8f));
            sectionHintLabel_.setJustificationType(juce::Justification::centredRight);
            addAndMakeVisible(sectionHintLabel_);

            // Tempo Map tab controls
            importMidiButton_.setColour(juce::TextButton::buttonColourId, AppTheme::primaryBlue.withAlpha(0.85f));
            importMidiButton_.onClick = [this]() { openMidiTempoChooser(); };
            addAndMakeVisible(importMidiButton_);

            removeTempoButton_.setColour(juce::TextButton::buttonColourId, AppTheme::dangerRed);
            removeTempoButton_.onClick = [this]() {
                cancelTempoInlineEdit(false);
                if (selectedTempoRow_ < 0 || selectedTempoRow_ >= static_cast<int>(tempoPoints_.size())) return;
                tempoPoints_.erase(tempoPoints_.begin() + selectedTempoRow_);
                sortAndReindexTempoPoints();
                selectedTempoRow_ = -1;
                refreshTempoRowsLayout(false);
                updateSummary();
            };
            addAndMakeVisible(removeTempoButton_);

            clearTempoButton_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel);
            clearTempoButton_.onClick = [this]() {
                cancelTempoInlineEdit(false);
                tempoPoints_.clear();
                selectedTempoRow_ = -1;
                tempoStatusLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
                tempoStatusLabel_.setText("Cleared tempo map (using constant base tempo).", juce::dontSendNotification);
                refreshTempoRowsLayout(false);
                updateSummary();
            };
            addAndMakeVisible(clearTempoButton_);

            tempoHintLabel_.setFont(juce::Font(11.0f, juce::Font::italic));
            tempoHintLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted.withAlpha(0.8f));
            tempoHintLabel_.setJustificationType(juce::Justification::centredRight);
            addAndMakeVisible(tempoHintLabel_);

            cancelButton_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel);
            cancelButton_.onClick = [this]() { closeDialog(); };
            addAndMakeVisible(cancelButton_);

            confirmButton_.setButtonText(isEditMode_ ? "Save Changes" : "Add Arrangement");
            confirmButton_.setColour(juce::TextButton::buttonColourId, AppTheme::primaryBlue);
            confirmButton_.setEnabled(true);
            confirmButton_.onClick = [this]() { confirmSelection(); };
            addAndMakeVisible(confirmButton_);

            dropdownOverlay_ = std::make_unique<DropdownOverlay>(*this);
            dropdownOverlay_->setAlwaysOnTop(true);
            addChildComponent(dropdownOverlay_.get());

            setActiveTab(0);
            syncAnchorWaveformMusicalContext();
            {
                std::vector<std::string> initPaths;
                for (const auto& t : initialArr.tracks) {
                    if (!t.filePath.empty()) initPaths.push_back(AudioAttachmentService::resolveTrackPath(t.filePath));
                }
                if (initPaths.empty() && initialDir.isNotEmpty()) {
                    auto insp = AudioAttachmentService::inspectAudioDirectory(initialDir.toStdString());
                    if (!insp.error.has_value()) {
                        for (const auto& t : insp.tracks) initPaths.push_back(t.filePath);
                    }
                }
                syncAnchorWaveformAudioFiles(initPaths);
            }
            if (anchorWaveform_) {
                anchorWaveform_->setAnchor(audioAnchorSeconds_, audioAnchorBar_, false);
            }
            updateSummary();
            setSize(660, 685);
            refreshRowsLayout(true);
            refreshTempoRowsLayout(true);
        }

        ~ArrangementDialogContent() override {
            bpmJobGen_.fetch_add(1, std::memory_order_relaxed);
            if (bpmWorker_.joinable()) {
                bpmWorker_.join();
            }
            if (anchorWaveform_) {
                anchorWaveform_->stopPreview(true);
            }
            // Destroy service first so any running extraction cancels & joins before deleting staging folders.
            stemService_.reset();
            for (const auto& dir : stagingDirs_) {
                YouTubeStemService::cleanupStagingDirectory(dir);
            }
        }

        void paint(juce::Graphics& g) override {
            g.fillAll(AppTheme::bgDark);

            if (extractionActive_ && !progressBarBounds_.isEmpty()) {
                auto pb = progressBarBounds_.toFloat();
                g.setColour(AppTheme::bgInput);
                g.fillRoundedRectangle(pb, 3.0f);
                g.setColour(AppTheme::borderCol);
                g.drawRoundedRectangle(pb, 3.0f, 1.0f);

                const float fillW = std::max(6.0f, pb.getWidth() * static_cast<float>(std::clamp(extractionProgress_, 0.0, 1.0)));
                g.setColour(AppTheme::tabLiveAccent);
                g.fillRoundedRectangle(pb.withWidth(fillW), 3.0f);
            }

            if (dividerY_ > 0) {
                g.setColour(AppTheme::borderCol);
                g.drawHorizontalLine(dividerY_, 16.0f, static_cast<float>(getWidth() - 16));
            }

            if (!listFrameBounds_.isEmpty()) {
                auto r = listFrameBounds_.toFloat().reduced(0.5f);
                g.setColour(AppTheme::bgPanel);
                g.fillRoundedRectangle(r, 4.0f);
                g.setColour(AppTheme::borderCol);
                g.drawRoundedRectangle(r, 4.0f, 1.0f);
            }
        }

        void mouseDown(const juce::MouseEvent&) override {
            hideDropdown();
        }

        void resized() override {
            auto area = getLocalBounds().reduced(16);

            auto row0 = area.removeFromTop(28);
            nameLabel_.setBounds(row0.removeFromLeft(96));
            nameEditor_.setBounds(row0);

            area.removeFromTop(10);

            auto row1 = area.removeFromTop(28);
            dirLabel_.setBounds(row1.removeFromLeft(96));
            clearDirButton_.setBounds(row1.removeFromRight(58));
            row1.removeFromRight(6);
            browseButton_.setBounds(row1.removeFromRight(84));
            row1.removeFromRight(8);
            dirEditor_.setBounds(row1);

            area.removeFromTop(8);

            auto rowYt = area.removeFromTop(28);
            ytLabel_.setBounds(rowYt.removeFromLeft(96));
            extractYtButton_.setBounds(rowYt.removeFromRight(116));
            rowYt.removeFromRight(6);
            ytStemModeBox_.setBounds(rowYt.removeFromRight(84));
            rowYt.removeFromRight(8);
            ytUrlEditor_.setBounds(rowYt);

            area.removeFromTop(10);

            auto row2 = area.removeFromTop(28);
            tempoLabel_.setBounds(row2.removeFromLeft(96));
            tempoEditor_.setBounds(row2.removeFromLeft(58));
            row2.removeFromLeft(4);
            tempoTapButton_.setBounds(row2.removeFromLeft(40));
            row2.removeFromLeft(14);
            keyLabel_.setBounds(row2.removeFromLeft(34));
            keyBox_.setBounds(row2.removeFromLeft(78));
            row2.removeFromLeft(14);
            timeSigLabel_.setBounds(row2.removeFromLeft(70));
            timeSigBox_.setBounds(row2);

            area.removeFromTop(6);
            if (applyDetectedBpmButton_.isVisible()) {
                auto bpmBar = area.removeFromTop(24);
                bpmBar.removeFromLeft(96);
                applyDetectedBpmButton_.setBounds(bpmBar.removeFromLeft(std::min(250, bpmBar.getWidth())));
                area.removeFromTop(4);
            }
            if (extractionActive_) {
                progressBarBounds_ = area.removeFromTop(8);
                area.removeFromTop(4);
            } else {
                progressBarBounds_ = {};
            }
            statusBox_.setBounds(area.removeFromTop(statusExpanded_ ? 96 : 24));

            area.removeFromTop(10);
            dividerY_ = area.getY();
            area.removeFromTop(10);

            // Tabs row (Track Sections | Tempo Map | Beat Grid) + right-aligned summary
            auto tabRow = area.removeFromTop(26);
            sectionsTabButton_.setBounds(tabRow.removeFromLeft(130));
            tabRow.removeFromLeft(5);
            tempoTabButton_.setBounds(tabRow.removeFromLeft(118));
            tabRow.removeFromLeft(5);
            anchorTabButton_.setBounds(tabRow.removeFromLeft(140));
            tabRow.removeFromLeft(8);
            summaryLabel_.setBounds(tabRow);

            area.removeFromTop(6);

            // Bottom action buttons
            auto bottomRow = area.removeFromBottom(32);
            confirmButton_.setBounds(bottomRow.removeFromRight(136));
            bottomRow.removeFromRight(8);
            cancelButton_.setBounds(bottomRow.removeFromRight(84));

            area.removeFromBottom(10);

            if (activeTab_ == 2) {
                auto hintRow = area.removeFromBottom(16);
                anchorHintLabel_.setBounds(hintRow);
                area.removeFromBottom(4);
                listFrameBounds_ = area;
                if (anchorWaveform_) {
                    anchorWaveform_->setBounds(area.reduced(1));
                }
            } else {
                auto colRow = area.removeFromTop(18);
                {
                    auto secCols = colRow;
                    colNumLabel_.setBounds(secCols.removeFromLeft(42).withTrimmedLeft(12));
                    auto barsHdrArea = secCols.removeFromRight(180);
                    colBarsLabel_.setBounds(barsHdrArea.withTrimmedRight(10));
                    colNameLabel_.setBounds(secCols);
                }
                {
                    auto tpCols = colRow;
                    tempoColNumLabel_.setBounds(tpCols.removeFromLeft(34));
                    tempoColPosLabel_.setBounds(tpCols.removeFromLeft(152));
                    tempoColBpmLabel_.setBounds(tpCols.removeFromLeft(116));
                    tempoColTransLabel_.setBounds(tpCols.withTrimmedRight(10));
                }

                area.removeFromTop(4);

                // Per-tab toolbar row
                auto editRow = area.removeFromBottom(26);
                {
                    auto secTools = editRow;
                    moveUpButton_.setBounds(secTools.removeFromLeft(72));
                    secTools.removeFromLeft(5);
                    moveDownButton_.setBounds(secTools.removeFromLeft(82));
                    secTools.removeFromLeft(5);
                    removeSectionButton_.setBounds(secTools.removeFromLeft(68));
                    secTools.removeFromLeft(5);
                    copySectionsButton_.setBounds(secTools.removeFromLeft(94));
                    secTools.removeFromLeft(5);
                    importChordProButton_.setBounds(secTools.removeFromLeft(126));
                    sectionHintLabel_.setBounds(secTools);
                }
                {
                    auto tpTools = editRow;
                    importMidiButton_.setBounds(tpTools.removeFromLeft(118));
                    tpTools.removeFromLeft(6);
                    removeTempoButton_.setBounds(tpTools.removeFromLeft(76));
                    tpTools.removeFromLeft(6);
                    clearTempoButton_.setBounds(tpTools.removeFromLeft(76));
                    tempoHintLabel_.setBounds(tpTools);
                }

                area.removeFromBottom(4);
                auto errRow = area.removeFromBottom(16);
                sectionErrorLabel_.setBounds(errRow);
                tempoStatusLabel_.setBounds(errRow);
                area.removeFromBottom(6);

                listFrameBounds_ = area;
                viewport_.setBounds(area.reduced(1));
                tempoViewport_.setBounds(area.reduced(1));
                refreshRowsLayout(false);
                refreshTempoRowsLayout(false);
            }
            if (dropdownOverlay_ && dropdownOverlay_->isVisible()) {
                positionDropdown();
            }
        }

    private:
        enum { kRowHeight = 34 };

        class SectionListViewport : public juce::Viewport {
        public:
            std::function<void()> onScrolled;
            void visibleAreaChanged(const juce::Rectangle<int>&) override {
                if (onScrolled) onScrolled();
            }
        };

        class FilterTextEditor : public juce::TextEditor {
        public:
            std::function<bool(const juce::KeyPress&)> onKeyInterceptor;
            std::function<void()> onMouseClick;

            bool keyPressed(const juce::KeyPress& key) override {
                if (onKeyInterceptor && onKeyInterceptor(key)) {
                    return true;
                }
                return juce::TextEditor::keyPressed(key);
            }

            void mouseDown(const juce::MouseEvent& e) override {
                juce::TextEditor::mouseDown(e);
                if (onMouseClick) onMouseClick();
            }
        };

        class DropdownToggleButton : public juce::Button {
        public:
            DropdownToggleButton() : juce::Button("Dropdown") {
                setWantsKeyboardFocus(false);
            }

            void paintButton(juce::Graphics& g, bool highlighted, bool down) override {
                auto r = getLocalBounds().toFloat().reduced(0.5f);
                juce::Colour bg = AppTheme::bgInput;
                if (down) bg = bg.darker(0.15f);
                else if (highlighted) bg = bg.brighter(0.12f);
                g.setColour(bg);
                g.fillRoundedRectangle(r, 3.0f);
                g.setColour(AppTheme::borderCol);
                g.drawRoundedRectangle(r, 3.0f, 1.0f);

                const float cx = r.getCentreX();
                const float cy = r.getCentreY();
                juce::Path tri;
                tri.addTriangle(cx - 4.0f, cy - 2.0f, cx + 4.0f, cy - 2.0f, cx, cy + 3.0f);
                g.setColour(AppTheme::textLight);
                g.fillPath(tri);
            }
        };

        class MiniStepArrowButton : public juce::Button {
        public:
            explicit MiniStepArrowButton(bool isUp)
                : juce::Button(isUp ? "StepUp" : "StepDown"), isUp_(isUp) {
                setWantsKeyboardFocus(false);
                setRepeatSpeed(320, 75);
            }

            void paintButton(juce::Graphics& g, bool highlighted, bool down) override {
                auto r = getLocalBounds().toFloat();
                juce::Colour bg = AppTheme::bgInput.brighter(0.05f);
                if (down) bg = AppTheme::primaryBlue.withAlpha(0.45f);
                else if (highlighted) bg = AppTheme::bgInput.brighter(0.18f);

                g.setColour(bg);
                g.fillRect(r);
                g.setColour(AppTheme::borderCol.withAlpha(0.85f));
                g.drawRect(r, 0.75f);

                const float cx = r.getCentreX();
                const float cy = r.getCentreY();
                juce::Path tri;
                if (isUp_) {
                    tri.addTriangle(cx - 3.0f, cy + 1.8f, cx + 3.0f, cy + 1.8f, cx, cy - 2.0f);
                } else {
                    tri.addTriangle(cx - 3.0f, cy - 1.8f, cx + 3.0f, cy - 1.8f, cx, cy + 2.0f);
                }
                g.setColour((highlighted || down) ? juce::Colours::white : AppTheme::textMuted.brighter(0.25f));
                g.fillPath(tri);
            }

        private:
            bool isUp_ = true;
        };

        class DropdownOverlay : public juce::Component, public juce::ListBoxModel {
        public:
            explicit DropdownOverlay(ArrangementDialogContent& owner) : owner_(owner) {
                setWantsKeyboardFocus(false);
                list_.setModel(this);
                list_.setRowHeight(24);
                list_.setWantsKeyboardFocus(false);
                list_.setColour(juce::ListBox::backgroundColourId, AppTheme::bgPanel.darker(0.15f));
                addAndMakeVisible(list_);
            }

            void setItems(std::vector<std::string> items, const std::string& highlightItem = "") {
                items_ = std::move(items);
                highlightedRow_ = items_.empty() ? -1 : 0;
                if (!highlightItem.empty()) {
                    for (size_t i = 0; i < items_.size(); ++i) {
                        if (items_[i] == highlightItem) {
                            highlightedRow_ = static_cast<int>(i);
                            break;
                        }
                    }
                }
                list_.updateContent();
                if (highlightedRow_ >= 0) {
                    list_.scrollToEnsureRowIsOnscreen(highlightedRow_);
                }
                repaint();
            }

            void moveHighlight(int delta) {
                if (items_.empty()) return;
                if (highlightedRow_ < 0) highlightedRow_ = 0;
                else highlightedRow_ = std::clamp(highlightedRow_ + delta, 0, static_cast<int>(items_.size()) - 1);
                list_.scrollToEnsureRowIsOnscreen(highlightedRow_);
                list_.repaint();
            }

            std::string getHighlightedItem() const {
                if (highlightedRow_ >= 0 && highlightedRow_ < static_cast<int>(items_.size())) {
                    return items_[static_cast<size_t>(highlightedRow_)];
                }
                return {};
            }

            int getDesiredHeight() const {
                int rows = std::max(1, std::min(7, static_cast<int>(items_.size())));
                return rows * 24 + 4;
            }

            int getNumRows() override {
                return items_.empty() ? 1 : static_cast<int>(items_.size());
            }

            void paintListBoxItem(int rowNumber, juce::Graphics& g, int width, int height, bool) override {
                if (items_.empty()) {
                    g.setFont(juce::Font(11.5f, juce::Font::italic));
                    g.setColour(AppTheme::textMuted);
                    g.drawText("No matching sections", 8, 0, width - 16, height, juce::Justification::centredLeft, true);
                    return;
                }
                if (rowNumber < 0 || rowNumber >= static_cast<int>(items_.size())) return;

                const bool isHighlighted = (rowNumber == highlightedRow_);
                if (isHighlighted) {
                    g.setColour(AppTheme::primaryBlue.withAlpha(0.35f));
                    g.fillRect(0, 0, width, height);
                }

                g.setFont(juce::Font(12.0f, isHighlighted ? juce::Font::bold : juce::Font::plain));
                g.setColour(isHighlighted ? juce::Colours::white : AppTheme::textLight);
                g.drawText(items_[static_cast<size_t>(rowNumber)], 8, 0, width - 16, height,
                           juce::Justification::centredLeft, true);
            }

            void listBoxItemClicked(int row, const juce::MouseEvent&) override {
                if (row >= 0 && row < static_cast<int>(items_.size())) {
                    owner_.commitDropdownSelection(items_[static_cast<size_t>(row)]);
                }
            }

            void paint(juce::Graphics& g) override {
                auto r = getLocalBounds().toFloat().reduced(0.5f);
                g.setColour(AppTheme::bgPanel.darker(0.15f));
                g.fillRoundedRectangle(r, 4.0f);
                g.setColour(AppTheme::primaryBlue.withAlpha(0.75f));
                g.drawRoundedRectangle(r, 4.0f, 1.2f);
            }

            void resized() override {
                list_.setBounds(getLocalBounds().reduced(2));
            }

        private:
            ArrangementDialogContent& owner_;
            juce::ListBox list_;
            std::vector<std::string> items_;
            int highlightedRow_ = -1;
        };

        class RowsContainer : public juce::Component {
        public:
            explicit RowsContainer(ArrangementDialogContent& owner) : owner_(owner) {
                filterEditor_.setJustification(juce::Justification::centredLeft);
                filterEditor_.setTextToShowWhenEmpty("Type or select section...", AppTheme::textMuted.withAlpha(0.6f));
                filterEditor_.onTextChange = [this]() {
                    owner_.onFilterTextChanged();
                };
                filterEditor_.onFocusLost = [this]() {
                    owner_.hideDropdown();
                };
                filterEditor_.onMouseClick = [this]() {
                    owner_.openDropdownForCurrentText(false);
                };
                filterEditor_.onKeyInterceptor = [this](const juce::KeyPress& key) -> bool {
                    if (key == juce::KeyPress::downKey) {
                        if (!owner_.isDropdownVisible()) {
                            owner_.openDropdownForCurrentText(false);
                        } else {
                            owner_.moveDropdownHighlight(1);
                        }
                        return true;
                    }
                    if (key == juce::KeyPress::upKey) {
                        if (owner_.isDropdownVisible()) {
                            owner_.moveDropdownHighlight(-1);
                            return true;
                        }
                    }
                    if (key == juce::KeyPress::escapeKey) {
                        if (owner_.isDropdownVisible()) {
                            owner_.hideDropdown();
                            return true;
                        }
                        if (owner_.editingRow_ >= 0) {
                            owner_.cancelInlineEdit(true);
                            return true;
                        }
                    }
                    if (key == juce::KeyPress::returnKey) {
                        if (owner_.isDropdownVisible()) {
                            std::string picked = owner_.getDropdownHighlightedItem();
                            if (!picked.empty()) {
                                owner_.commitDropdownSelection(picked);
                                return true;
                            }
                        }
                        owner_.submitInlineRow();
                        return true;
                    }
                    return false;
                };
                addAndMakeVisible(filterEditor_);

                dropdownBtn_.onClick = [this]() {
                    if (owner_.isDropdownVisible()) {
                        owner_.hideDropdown();
                    } else {
                        filterEditor_.grabKeyboardFocus();
                        owner_.openDropdownForCurrentText(true);
                    }
                };
                addAndMakeVisible(dropdownBtn_);

                barsEditor_.setJustification(juce::Justification::centred);
                barsEditor_.setInputRestrictions(4, "0123456789");
                barsEditor_.setText("4", false);
                barsEditor_.onReturnKey = [this]() {
                    owner_.submitInlineRow();
                };
                barsEditor_.onEscapeKey = [this]() {
                    if (owner_.editingRow_ >= 0) {
                        owner_.cancelInlineEdit(true);
                    }
                };
                barsEditor_.onKeyInterceptor = [this](const juce::KeyPress& key) -> bool {
                    if (key == juce::KeyPress::upKey) {
                        stepBars(1);
                        return true;
                    }
                    if (key == juce::KeyPress::downKey) {
                        stepBars(-1);
                        return true;
                    }
                    return false;
                };
                addAndMakeVisible(barsEditor_);

                barsUpBtn_.setTooltip("Increase bars");
                barsUpBtn_.onClick = [this]() { stepBars(1); };
                addAndMakeVisible(barsUpBtn_);

                barsDownBtn_.setTooltip("Decrease bars");
                barsDownBtn_.onClick = [this]() { stepBars(-1); };
                addAndMakeVisible(barsDownBtn_);

                barsUnitLabel_.setFont(juce::Font(11.0f, juce::Font::plain));
                barsUnitLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
                barsUnitLabel_.setJustificationType(juce::Justification::centredLeft);
                addAndMakeVisible(barsUnitLabel_);

                addBtn_.setColour(juce::TextButton::buttonColourId, AppTheme::primaryBlue);
                addBtn_.onClick = [this]() {
                    owner_.submitInlineRow();
                };
                addAndMakeVisible(addBtn_);

                duplicateBtn_.setColour(juce::TextButton::buttonColourId, AppTheme::tabLiveAccent.darker(0.20f));
                duplicateBtn_.setColour(juce::TextButton::textColourOffId, juce::Colours::white);
                duplicateBtn_.setTooltip("Duplicate this section directly below");
                duplicateBtn_.setWantsKeyboardFocus(false);
                duplicateBtn_.onClick = [this]() {
                    owner_.duplicateEditingSection();
                };
                addChildComponent(duplicateBtn_);
            }

            std::string getFilterText() const { return filterEditor_.getText().trim().toStdString(); }
            void setFilterText(const std::string& text) { filterEditor_.setText(text, false); }
            int getBarsValue() const { return barsEditor_.getText().trim().getIntValue(); }
            void setBarsValue(int bars) { barsEditor_.setText(juce::String(std::max(1, bars)), false); }
            void stepBars(int delta) {
                const int cur = getBarsValue();
                const int next = std::clamp((cur > 0 ? cur : 1) + delta, 1, 999);
                setBarsValue(next);
            }

            void setEditModeVisual(bool isEditingExisting) {
                addBtn_.setButtonText(isEditingExisting ? "Save" : "Add");
                addBtn_.setColour(juce::TextButton::buttonColourId,
                                  isEditingExisting ? AppTheme::accentGreen : AppTheme::primaryBlue);
                duplicateBtn_.setVisible(isEditingExisting);
            }

            void focusFilterEditor(bool selectAll = false) {
                filterEditor_.grabKeyboardFocus();
                if (selectAll) {
                    filterEditor_.selectAll();
                }
            }

            void focusBarsEditorAndSelectAll() {
                barsEditor_.grabKeyboardFocus();
                barsEditor_.selectAll();
            }

            juce::Rectangle<int> getDropdownAnchorBounds() const {
                return filterEditor_.getBounds().getUnion(dropdownBtn_.getBounds());
            }

            void layoutInlineRow() {
                const int n = static_cast<int>(owner_.sections_.size());
                const bool isEditingExisting = (owner_.editingRow_ >= 0 && owner_.editingRow_ < n);
                const int activeRow = isEditingExisting ? owner_.editingRow_ : n;
                const int y = activeRow * kRowHeight;
                auto row = juce::Rectangle<int>(0, y, getWidth(), kRowHeight).reduced(6, 4);

                row.removeFromLeft(36); // Room for drag grip + row number "N."
                if (isEditingExisting) {
                    auto dupBounds = row.removeFromRight(72);
                    row.removeFromRight(4);
                    auto addBounds = row.removeFromRight(52);
                    duplicateBtn_.setVisible(true);
                    duplicateBtn_.setBounds(dupBounds);
                    addBtn_.setBounds(addBounds);
                } else {
                    duplicateBtn_.setVisible(false);
                    auto addBounds = row.removeFromRight(58);
                    addBtn_.setBounds(addBounds);
                }
                row.removeFromRight(6);
                auto unitBounds = row.removeFromRight(32);
                row.removeFromRight(4);
                auto barsGroup = row.removeFromRight(58);
                auto stepperCol = barsGroup.removeFromRight(15);
                auto barsBounds = barsGroup;
                row.removeFromRight(8);

                auto dropBtnBounds = row.removeFromRight(24);
                row.removeFromRight(2);
                auto filterBounds = row;

                filterEditor_.setBounds(filterBounds);
                dropdownBtn_.setBounds(dropBtnBounds);
                barsEditor_.setBounds(barsBounds);
                const int halfH = stepperCol.getHeight() / 2;
                barsUpBtn_.setBounds(stepperCol.removeFromTop(halfH));
                barsDownBtn_.setBounds(stepperCol);
                barsUnitLabel_.setBounds(unitBounds);
            }

            void paint(juce::Graphics& g) override {
                const int w = getWidth();
                const int n = static_cast<int>(owner_.sections_.size());
                int startBar = 1;

                for (int i = 0; i < n; ++i) {
                    const int y = i * kRowHeight;
                    const auto& sec = owner_.sections_[static_cast<size_t>(i)];
                    const int len = std::max(1, sec.lengthBars);
                    const int endBar = startBar + len - 1;
                    const bool isEditingThis = (i == owner_.editingRow_);
                    const bool isDraggedRow = (isDragging_ && i == dragPressedRow_);

                    if (isDraggedRow) {
                        g.setColour(AppTheme::primaryBlue.withAlpha(0.32f));
                        g.fillRect(0, y, w, kRowHeight);
                    } else if (isEditingThis) {
                        g.setColour(AppTheme::primaryBlue.withAlpha(0.18f));
                        g.fillRect(0, y, w, kRowHeight);
                    } else if (i == owner_.selectedRow_) {
                        g.setColour(AppTheme::primaryBlue.withAlpha(0.25f));
                        g.fillRect(0, y, w, kRowHeight);
                    } else if (i == hoveredRow_ && !isDragging_) {
                        g.setColour(juce::Colours::white.withAlpha(0.05f));
                        g.fillRect(0, y, w, kRowHeight);
                    } else if (i % 2 == 1) {
                        g.setColour(AppTheme::bgDark.withAlpha(0.28f));
                        g.fillRect(0, y, w, kRowHeight);
                    }

                    // Subtle 6-dot drag grip handle on far left
                    const bool gripBright = isDraggedRow || isEditingThis || i == owner_.selectedRow_ || i == hoveredRow_;
                    g.setColour(AppTheme::textMuted.withAlpha(gripBright ? 0.72f : 0.35f));
                    const float gripY0 = static_cast<float>(y) + static_cast<float>(kRowHeight) * 0.5f - 5.0f;
                    for (int r = 0; r < 3; ++r) {
                        const float dy = gripY0 + static_cast<float>(r) * 4.5f;
                        g.fillEllipse(4.0f, dy, 2.0f, 2.0f);
                        g.fillEllipse(8.0f, dy, 2.0f, 2.0f);
                    }

                    g.setFont(juce::Font(12.0f, juce::Font::bold));
                    g.setColour(isEditingThis ? AppTheme::accentGreen : AppTheme::primaryBlue);
                    g.drawText(juce::String(i + 1) + ".", 16, y, 24, kRowHeight, juce::Justification::centredLeft);

                    if (!isEditingThis) {
                        g.setFont(juce::Font(12.5f, juce::Font::bold));
                        const juce::Colour nameCol = sec.isPreSongSection()
                                                         ? AppTheme::tabLiveAccent.brighter(0.30f)
                                                         : (sec.isCountSection() ? AppTheme::warningAmber : AppTheme::textLight);
                        g.setColour(isDraggedRow ? nameCol.withAlpha(0.65f) : nameCol);
                        g.drawText(sec.name, 42, y, w - 218, kRowHeight, juce::Justification::centredLeft, true);

                        juce::String barInfo = juce::String(len) + (len == 1 ? " bar" : " bars") +
                                               "  (Bars " + juce::String(startBar) + "-" + juce::String(endBar) + ")";
                        g.setFont(juce::Font(11.5f, juce::Font::plain));
                        g.setColour(AppTheme::textMuted);
                        g.drawText(barInfo, w - 180, y, 170, kRowHeight, juce::Justification::centredRight, true);
                    }

                    g.setColour(AppTheme::borderCol.withAlpha(0.55f));
                    g.drawHorizontalLine(y + kRowHeight - 1, 0.0f, static_cast<float>(w));

                    startBar += len;
                }

                // Bottom "next available row"
                const int nextY = n * kRowHeight;
                const bool editorAtBottom = (owner_.editingRow_ < 0 || owner_.editingRow_ >= n);
                g.setColour(AppTheme::primaryBlue.withAlpha(editorAtBottom ? 0.08f : 0.04f));
                g.fillRect(0, nextY, w, kRowHeight);
                g.setFont(juce::Font(12.0f, juce::Font::bold));
                g.setColour(AppTheme::primaryBlue.brighter(0.2f));
                g.drawText(juce::String(n + 1) + ".", 16, nextY, 24, kRowHeight, juce::Justification::centredLeft);
                if (!editorAtBottom) {
                    g.setFont(juce::Font(11.5f, juce::Font::italic));
                    g.setColour(AppTheme::textMuted.withAlpha(0.8f));
                    g.drawText("Click here to add a new section...", 42, nextY, w - 52, kRowHeight,
                               juce::Justification::centredLeft, true);
                }
                g.setColour(AppTheme::borderCol.withAlpha(0.45f));
                g.drawHorizontalLine(nextY + kRowHeight - 1, 0.0f, static_cast<float>(w));

                // Drag-and-drop insertion indicator line
                if (isDragging_ && dragInsertIndex_ >= 0 && dragInsertIndex_ <= n) {
                    const float lineY = std::clamp(static_cast<float>(dragInsertIndex_ * kRowHeight),
                                                   1.5f,
                                                   static_cast<float>(n * kRowHeight) - 1.5f);
                    const juce::Colour dropCol(0xff38bdf8);
                    g.setColour(dropCol);
                    g.fillRect(4.0f, lineY - 1.25f, static_cast<float>(w) - 8.0f, 2.5f);
                    g.fillEllipse(2.0f, lineY - 3.5f, 7.0f, 7.0f);
                    g.fillEllipse(static_cast<float>(w) - 9.0f, lineY - 3.5f, 7.0f, 7.0f);
                }
            }

            void mouseMove(const juce::MouseEvent& e) override {
                const int n = static_cast<int>(owner_.sections_.size());
                const int row = (e.y >= 0 && e.y < n * kRowHeight) ? (e.y / kRowHeight) : -1;
                if (row != hoveredRow_) {
                    hoveredRow_ = row;
                    repaint();
                }
                if (row >= 0 && e.x < 38) {
                    setMouseCursor(juce::MouseCursor::PointingHandCursor);
                } else {
                    setMouseCursor(juce::MouseCursor::NormalCursor);
                }
            }

            void mouseExit(const juce::MouseEvent&) override {
                if (!isDragging_) {
                    hoveredRow_ = -1;
                    setMouseCursor(juce::MouseCursor::NormalCursor);
                    repaint();
                }
            }

            void mouseDown(const juce::MouseEvent& e) override {
                owner_.hideDropdown();
                const int n = static_cast<int>(owner_.sections_.size());
                const int clickedRow = e.y / kRowHeight;
                if (clickedRow >= 0 && clickedRow < n) {
                    dragPressedRow_ = clickedRow;
                    dragPressedBarsCol_ = (e.x >= getWidth() - 185);
                    isDragging_ = false;
                    dragInsertIndex_ = -1;
                } else {
                    dragPressedRow_ = -1;
                    isDragging_ = false;
                    dragInsertIndex_ = -1;
                    owner_.commitActiveEditIfValid();
                    owner_.selectedRow_ = -1;
                    owner_.refreshRowsLayout(false);
                    if (clickedRow == n) {
                        focusFilterEditor(false);
                    }
                }
            }

            void mouseDrag(const juce::MouseEvent& e) override {
                const int n = static_cast<int>(owner_.sections_.size());
                if (dragPressedRow_ < 0 || dragPressedRow_ >= n) return;

                if (!isDragging_ && e.getDistanceFromDragStart() >= 5) {
                    isDragging_ = true;
                    if (owner_.editingRow_ >= 0) {
                        owner_.commitActiveEditIfValid();
                    }
                    owner_.selectedRow_ = dragPressedRow_;
                    setMouseCursor(juce::MouseCursor::DraggingHandCursor);
                }

                if (isDragging_) {
                    const int slot = std::clamp((e.y + kRowHeight / 2) / kRowHeight, 0, n);
                    // Gentle auto-scroll when dragging near viewport top/bottom edge
                    const int viewY = owner_.viewport_.getViewPositionY();
                    const int viewH = owner_.viewport_.getViewHeight();
                    if (e.y < viewY + 20 && viewY > 0) {
                        owner_.viewport_.setViewPosition(0, std::max(0, viewY - 12));
                    } else if (e.y > viewY + viewH - 20) {
                        const int maxScroll = std::max(0, getHeight() - viewH);
                        owner_.viewport_.setViewPosition(0, std::min(maxScroll, viewY + 12));
                    }

                    if (slot != dragInsertIndex_) {
                        dragInsertIndex_ = slot;
                        repaint();
                    }
                }
            }

            void mouseUp(const juce::MouseEvent&) override {
                setMouseCursor(juce::MouseCursor::NormalCursor);
                const int n = static_cast<int>(owner_.sections_.size());
                const int pressedRow = dragPressedRow_;
                const bool wasBarsCol = dragPressedBarsCol_;
                const bool wasDragging = isDragging_;
                const int dropSlot = dragInsertIndex_;

                dragPressedRow_ = -1;
                isDragging_ = false;
                dragInsertIndex_ = -1;

                if (wasDragging) {
                    if (pressedRow >= 0 && pressedRow < n && dropSlot >= 0 && dropSlot <= n) {
                        owner_.moveSectionToInsertionIndex(pressedRow, dropSlot);
                    }
                    repaint();
                } else if (pressedRow >= 0 && pressedRow < n) {
                    owner_.beginInlineEdit(pressedRow, wasBarsCol);
                }
            }

            void resized() override {
                layoutInlineRow();
            }

        private:
            ArrangementDialogContent& owner_;
            FilterTextEditor filterEditor_;
            DropdownToggleButton dropdownBtn_;
            FilterTextEditor barsEditor_;
            MiniStepArrowButton barsUpBtn_{true};
            MiniStepArrowButton barsDownBtn_{false};
            juce::Label barsUnitLabel_{{}, "bars"};
            juce::TextButton addBtn_{"Add"};
            juce::TextButton duplicateBtn_{"Duplicate"};

            int dragPressedRow_ = -1;
            bool dragPressedBarsCol_ = false;
            int dragInsertIndex_ = -1;
            bool isDragging_ = false;
            int hoveredRow_ = -1;
        };

        class TempoRowsContainer : public juce::Component {
        public:
            explicit TempoRowsContainer(ArrangementDialogContent& owner) : owner_(owner) {
                auto setupTinyLbl = [this](juce::Label& l) {
                    l.setFont(juce::Font(11.0f, juce::Font::plain));
                    l.setColour(juce::Label::textColourId, AppTheme::textMuted);
                    l.setJustificationType(juce::Justification::centredRight);
                    addAndMakeVisible(l);
                };
                setupTinyLbl(barLbl_);
                setupTinyLbl(beatLbl_);
                setupTinyLbl(bpmLbl_);

                barEd_.setJustification(juce::Justification::centred);
                barEd_.setInputRestrictions(4, "0123456789");
                barEd_.setTextToShowWhenEmpty("Bar", AppTheme::textMuted.withAlpha(0.55f));
                barEd_.onReturnKey = [this]() { owner_.submitTempoInlineRow(); };
                barEd_.onEscapeKey = [this]() {
                    if (owner_.editingTempoRow_ >= 0) owner_.cancelTempoInlineEdit(true);
                };
                addAndMakeVisible(barEd_);

                beatEd_.setJustification(juce::Justification::centred);
                beatEd_.setInputRestrictions(5, "0123456789.");
                beatEd_.setText("1", false);
                beatEd_.onReturnKey = [this]() { owner_.submitTempoInlineRow(); };
                beatEd_.onEscapeKey = [this]() {
                    if (owner_.editingTempoRow_ >= 0) owner_.cancelTempoInlineEdit(true);
                };
                addAndMakeVisible(beatEd_);

                bpmEd_.setJustification(juce::Justification::centred);
                bpmEd_.setInputRestrictions(6, "0123456789.");
                bpmEd_.setTextToShowWhenEmpty("BPM", AppTheme::textMuted.withAlpha(0.55f));
                bpmEd_.onReturnKey = [this]() { owner_.submitTempoInlineRow(); };
                bpmEd_.onEscapeKey = [this]() {
                    if (owner_.editingTempoRow_ >= 0) owner_.cancelTempoInlineEdit(true);
                };
                addAndMakeVisible(bpmEd_);

                curveBox_.addItem("Ramp", 1);
                curveBox_.addItem("Step", 2);
                curveBox_.setSelectedId(1, juce::dontSendNotification);
                curveBox_.onChange = [this]() { updateRampEditorState(); };
                addAndMakeVisible(curveBox_);

                rampBarsEd_.setJustification(juce::Justification::centred);
                rampBarsEd_.setInputRestrictions(5, "0123456789.");
                rampBarsEd_.setText("4", false);
                rampBarsEd_.onReturnKey = [this]() { owner_.submitTempoInlineRow(); };
                rampBarsEd_.onEscapeKey = [this]() {
                    if (owner_.editingTempoRow_ >= 0) owner_.cancelTempoInlineEdit(true);
                };
                addAndMakeVisible(rampBarsEd_);

                barsUnitLbl_.setFont(juce::Font(11.0f, juce::Font::plain));
                barsUnitLbl_.setColour(juce::Label::textColourId, AppTheme::textMuted);
                barsUnitLbl_.setJustificationType(juce::Justification::centredLeft);
                addAndMakeVisible(barsUnitLbl_);

                addBtn_.setColour(juce::TextButton::buttonColourId, AppTheme::primaryBlue);
                addBtn_.onClick = [this]() { owner_.submitTempoInlineRow(); };
                addAndMakeVisible(addBtn_);

                updateRampEditorState();
            }

            static juce::String formatCleanDecimal(double v) {
                double rounded = std::round(v * 100.0) / 100.0;
                if (std::abs(rounded - std::round(rounded)) < 1e-4) {
                    return juce::String(static_cast<int>(std::llround(rounded)));
                }
                std::ostringstream oss;
                oss << std::fixed << std::setprecision(2) << rounded;
                std::string s = oss.str();
                while (!s.empty() && s.back() == '0') s.pop_back();
                if (!s.empty() && s.back() == '.') s.pop_back();
                return juce::String(s);
            }

            bool hasDraftEntry() const {
                return barEd_.getText().trim().isNotEmpty() && bpmEd_.getText().trim().isNotEmpty();
            }
            int getBarValue() const { return barEd_.getText().trim().getIntValue(); }
            double getBeatValue() const {
                auto t = beatEd_.getText().trim();
                return t.isEmpty() ? 1.0 : t.getDoubleValue();
            }
            double getBpmValue() const { return bpmEd_.getText().trim().getDoubleValue(); }
            bool isRampSelected() const { return curveBox_.getSelectedId() == 1; }
            double getRampBarsValue() const {
                if (!isRampSelected()) return 0.0;
                return rampBarsEd_.getText().trim().getDoubleValue();
            }

            void setPointValues(const TempoPoint& pt) {
                barEd_.setText(juce::String(std::max(1, pt.bar)), false);
                beatEd_.setText(formatCleanDecimal(std::max(1.0, pt.beat)), false);
                bpmEd_.setText(formatCleanDecimal(pt.bpm), false);
                if (pt.isRamp()) {
                    curveBox_.setSelectedId(1, juce::dontSendNotification);
                    rampBarsEd_.setText(formatCleanDecimal(pt.rampBars), false);
                } else {
                    curveBox_.setSelectedId(2, juce::dontSendNotification);
                    rampBarsEd_.setText("0", false);
                }
                updateRampEditorState();
            }

            void resetToNewEntryDefaults() {
                barEd_.setText("", false);
                beatEd_.setText("1", false);
                bpmEd_.setText("", false);
                curveBox_.setSelectedId(1, juce::dontSendNotification);
                rampBarsEd_.setText("4", false);
                updateRampEditorState();
                setEditModeVisual(false);
            }

            void setEditModeVisual(bool isEditingExisting) {
                addBtn_.setButtonText(isEditingExisting ? "Save" : "Add");
                addBtn_.setColour(juce::TextButton::buttonColourId,
                                  isEditingExisting ? AppTheme::accentGreen : AppTheme::primaryBlue);
            }

            void focusField(int col) {
                if (col == 1) {
                    bpmEd_.grabKeyboardFocus();
                    bpmEd_.selectAll();
                } else if (col == 2 && isRampSelected()) {
                    rampBarsEd_.grabKeyboardFocus();
                    rampBarsEd_.selectAll();
                } else {
                    barEd_.grabKeyboardFocus();
                    barEd_.selectAll();
                }
            }

            void updateRampEditorState() {
                const bool ramp = isRampSelected();
                rampBarsEd_.setEnabled(ramp);
                rampBarsEd_.setAlpha(ramp ? 1.0f : 0.38f);
                barsUnitLbl_.setAlpha(ramp ? 1.0f : 0.38f);
                if (ramp && rampBarsEd_.getText().trim().getDoubleValue() <= 0.0) {
                    rampBarsEd_.setText("4", false);
                }
            }

            void layoutInlineRow() {
                const int n = static_cast<int>(owner_.tempoPoints_.size());
                const int activeRow = (owner_.editingTempoRow_ >= 0 && owner_.editingTempoRow_ < n) ? owner_.editingTempoRow_ : n;
                const int y = activeRow * kRowHeight;
                auto row = juce::Rectangle<int>(0, y, getWidth(), kRowHeight).reduced(6, 4);

                row.removeFromLeft(26); // Room for row number "N."
                barLbl_.setBounds(row.removeFromLeft(24));
                row.removeFromLeft(2);
                barEd_.setBounds(row.removeFromLeft(44));
                row.removeFromLeft(6);

                beatLbl_.setBounds(row.removeFromLeft(30));
                row.removeFromLeft(2);
                beatEd_.setBounds(row.removeFromLeft(38));
                row.removeFromLeft(8);

                bpmLbl_.setBounds(row.removeFromLeft(30));
                row.removeFromLeft(2);
                bpmEd_.setBounds(row.removeFromLeft(52));
                row.removeFromLeft(8);

                auto addBounds = row.removeFromRight(58);
                row.removeFromRight(6);
                auto unitBounds = row.removeFromRight(32);
                row.removeFromRight(3);
                auto rampBounds = row.removeFromRight(42);
                row.removeFromRight(6);
                auto curveBounds = row;

                curveBox_.setBounds(curveBounds);
                rampBarsEd_.setBounds(rampBounds);
                barsUnitLbl_.setBounds(unitBounds);
                addBtn_.setBounds(addBounds);
            }

            void paint(juce::Graphics& g) override {
                const int w = getWidth();
                const int n = static_cast<int>(owner_.tempoPoints_.size());

                for (int i = 0; i < n; ++i) {
                    const int y = i * kRowHeight;
                    const auto& pt = owner_.tempoPoints_[static_cast<size_t>(i)];
                    const bool isEditingThis = (i == owner_.editingTempoRow_);

                    if (isEditingThis) {
                        g.setColour(AppTheme::primaryBlue.withAlpha(0.18f));
                        g.fillRect(0, y, w, kRowHeight);
                    } else if (i == owner_.selectedTempoRow_) {
                        g.setColour(AppTheme::primaryBlue.withAlpha(0.25f));
                        g.fillRect(0, y, w, kRowHeight);
                    } else if (i % 2 == 1) {
                        g.setColour(AppTheme::bgDark.withAlpha(0.28f));
                        g.fillRect(0, y, w, kRowHeight);
                    }

                    g.setFont(juce::Font(12.0f, juce::Font::bold));
                    g.setColour(isEditingThis ? AppTheme::accentGreen : AppTheme::primaryBlue);
                    g.drawText(juce::String(i + 1) + ".", 8, y, 26, kRowHeight, juce::Justification::centredLeft);

                    if (!isEditingThis) {
                        juce::String posText = "Bar " + juce::String(pt.bar) + ", Beat " + formatCleanDecimal(pt.beat);
                        g.setFont(juce::Font(12.5f, juce::Font::bold));
                        g.setColour(AppTheme::textLight);
                        g.drawText(posText, 34, y, 152, kRowHeight, juce::Justification::centredLeft, true);

                        juce::String bpmText = juce::String::fromUTF8("\xE2\x86\x92 ") + formatCleanDecimal(pt.bpm) + " BPM";
                        g.setFont(juce::Font(12.5f, juce::Font::bold));
                        g.setColour(AppTheme::warningAmber);
                        g.drawText(bpmText, 186, y, 116, kRowHeight, juce::Justification::centredLeft, true);

                        juce::String transText;
                        if (pt.isRamp()) {
                            transText = "Ramp over " + formatCleanDecimal(pt.rampBars) +
                                        (std::abs(pt.rampBars - 1.0) < 1e-4 ? " bar" : " bars");
                            g.setColour(AppTheme::accentGreen);
                        } else {
                            transText = "Instant (Step)";
                            g.setColour(AppTheme::textMuted);
                        }
                        g.setFont(juce::Font(11.5f, juce::Font::plain));
                        g.drawText(transText, 304, y, std::max(0, w - 314), kRowHeight, juce::Justification::centredRight, true);
                    }

                    g.setColour(AppTheme::borderCol.withAlpha(0.55f));
                    g.drawHorizontalLine(y + kRowHeight - 1, 0.0f, static_cast<float>(w));
                }

                // Bottom "next available row"
                const int nextY = n * kRowHeight;
                const bool editorAtBottom = (owner_.editingTempoRow_ < 0 || owner_.editingTempoRow_ >= n);
                g.setColour(AppTheme::primaryBlue.withAlpha(editorAtBottom ? 0.08f : 0.04f));
                g.fillRect(0, nextY, w, kRowHeight);
                g.setFont(juce::Font(12.0f, juce::Font::bold));
                g.setColour(AppTheme::primaryBlue.brighter(0.2f));
                g.drawText(juce::String(n + 1) + ".", 8, nextY, 26, kRowHeight, juce::Justification::centredLeft);
                if (!editorAtBottom) {
                    g.setFont(juce::Font(11.5f, juce::Font::italic));
                    g.setColour(AppTheme::textMuted.withAlpha(0.8f));
                    g.drawText("Click here to add a new tempo change...", 34, nextY, w - 44, kRowHeight,
                               juce::Justification::centredLeft, true);
                }
                g.setColour(AppTheme::borderCol.withAlpha(0.45f));
                g.drawHorizontalLine(nextY + kRowHeight - 1, 0.0f, static_cast<float>(w));
            }

            void mouseDown(const juce::MouseEvent& e) override {
                const int n = static_cast<int>(owner_.tempoPoints_.size());
                const int clickedRow = e.y / kRowHeight;
                if (clickedRow >= 0 && clickedRow < n) {
                    int focusCol = 0;
                    if (e.x >= 186 && e.x < 304) focusCol = 1;
                    else if (e.x >= 304) focusCol = 2;
                    owner_.beginTempoInlineEdit(clickedRow, focusCol);
                } else {
                    owner_.commitTempoEditIfValid();
                    owner_.selectedTempoRow_ = -1;
                    owner_.refreshTempoRowsLayout(false);
                    if (clickedRow == n) {
                        focusField(0);
                    }
                }
            }

            void resized() override {
                layoutInlineRow();
            }

        private:
            ArrangementDialogContent& owner_;
            juce::Label barLbl_{{}, "Bar"};
            juce::TextEditor barEd_;
            juce::Label beatLbl_{{}, "Beat"};
            juce::TextEditor beatEd_;
            juce::Label bpmLbl_{{}, "BPM"};
            juce::TextEditor bpmEd_;
            juce::ComboBox curveBox_;
            juce::TextEditor rampBarsEd_;
            juce::Label barsUnitLbl_{{}, "bars"};
            juce::TextButton addBtn_{"Add"};
        };

        AudioEngine& audioEngine_;
        bool isEditMode_ = false;
        SongArrangement originalArr_;
        juce::String initialDir_;
        std::vector<SectionCopySource> copySources_;
        std::vector<SongSection> sections_;
        std::vector<TempoPoint> tempoPoints_;
        double audioAnchorSeconds_ = 0.0;
        int audioAnchorBar_ = 1;
        int activeTab_ = 0; // 0 = Track Sections, 1 = Tempo Map, 2 = Beat Grid / Anchor
        int selectedRow_ = -1;
        int editingRow_ = -1;
        int selectedTempoRow_ = -1;
        int editingTempoRow_ = -1;
        int dividerY_ = 0;
        juce::Rectangle<int> listFrameBounds_;

        juce::Label nameLabel_{{}, "Arrangement:"};
        juce::TextEditor nameEditor_;

        juce::Label dirLabel_{{}, "Audio Folder:"};
        juce::TextEditor dirEditor_;
        juce::TextButton browseButton_{"Browse..."};
        juce::TextButton clearDirButton_{"Clear"};
        bool tracksCleared_ = false;

        juce::Label ytLabel_{{}, "YouTube URL:"};
        juce::TextEditor ytUrlEditor_;
        juce::ComboBox ytStemModeBox_;
        juce::TextButton extractYtButton_{"Extract Stems"};
        bool extractionActive_ = false;
        double extractionProgress_ = 0.0;
        juce::Rectangle<int> progressBarBounds_;
        std::unique_ptr<YouTubeStemService> stemService_ = std::make_unique<YouTubeStemService>();
        std::vector<std::string> stagingDirs_;

        juce::Label tempoLabel_{{}, "Tempo (BPM):"};
        juce::TextEditor tempoEditor_;
        juce::TextButton tempoTapButton_{"Tap"};
        TapTempoTracker tapTempoTracker_;
        juce::TextButton applyDetectedBpmButton_;
        std::optional<int> detectedBpm_;
        std::thread bpmWorker_;
        std::atomic<uint64_t> bpmJobGen_{0};

        juce::Label keyLabel_{{}, "Key:"};
        juce::ComboBox keyBox_;

        juce::Label timeSigLabel_{{}, "Time Sig:"};
        juce::ComboBox timeSigBox_;

        juce::TextEditor statusBox_;
        bool statusExpanded_ = false;

        juce::TextButton sectionsTabButton_{"Track Sections"};
        juce::TextButton tempoTabButton_{"Tempo Map"};
        juce::TextButton anchorTabButton_{"Beat Grid"};
        juce::Label summaryLabel_;

        juce::Label colNumLabel_{{}, "#"};
        juce::Label colNameLabel_{{}, "Section Name"};
        juce::Label colBarsLabel_{{}, "Length"};

        juce::Label tempoColNumLabel_{{}, "#"};
        juce::Label tempoColPosLabel_{{}, "Start Position"};
        juce::Label tempoColBpmLabel_{{}, "Target BPM"};
        juce::Label tempoColTransLabel_{{}, "Transition"};

        SectionListViewport viewport_;
        std::unique_ptr<RowsContainer> rowsContent_;
        std::unique_ptr<DropdownOverlay> dropdownOverlay_;

        juce::Viewport tempoViewport_;
        std::unique_ptr<TempoRowsContainer> tempoRowsContent_;

        std::unique_ptr<AnchorWaveformComponent> anchorWaveform_;
        juce::Label anchorHintLabel_{{}, "Click/drag bar to place Beat 1  |  Scroll to zoom  |  Shift+drag to pan  |  Shift+click +/-10ms for 1ms"};

        juce::Label sectionErrorLabel_;
        juce::TextButton moveUpButton_{"Move Up"};
        juce::TextButton moveDownButton_{"Move Down"};
        juce::TextButton removeSectionButton_{"Remove"};
        juce::TextButton copySectionsButton_{"Copy From..."};
        juce::TextButton importChordProButton_{"From ChordPro"};
        juce::Label sectionHintLabel_{{}, "Click to edit  |  Drag to reorder"};
        std::string songChordSheetPath_;
        std::unique_ptr<juce::FileChooser> chordProChooser_;

        juce::Label tempoStatusLabel_;
        juce::TextButton importMidiButton_{"Import MIDI..."};
        juce::TextButton removeTempoButton_{"Remove"};
        juce::TextButton clearTempoButton_{"Clear All"};
        juce::Label tempoHintLabel_{{}, "Click any point to edit"};

        juce::TextButton cancelButton_{"Cancel"};
        juce::TextButton confirmButton_{"Add Arrangement"};

        std::unique_ptr<juce::FileChooser> chooser_;
        std::unique_ptr<juce::FileChooser> midiChooser_;
        std::function<void(SongArrangement, bool, const juce::String&)> onConfirm_;

        void syncAnchorWaveformMusicalContext() {
            if (!anchorWaveform_) return;
            int bpm = tempoEditor_.getText().trim().getIntValue();
            if (bpm <= 0) bpm = 120;
            anchorWaveform_->setMusicalContext(bpm, timeSigBox_.getText().toStdString(), sections_);
        }

        void syncAnchorWaveformAudioFiles(const std::vector<std::string>& paths) {
            if (!anchorWaveform_) return;
            anchorWaveform_->setAudioFiles(paths);
        }

        void setActiveTab(int tab) {
            if (tab != activeTab_) {
                hideDropdown();
                commitActiveEditIfValid();
                commitTempoEditIfValid();
                if (activeTab_ == 2 && anchorWaveform_) {
                    anchorWaveform_->stopPreview(false);
                }
            }
            activeTab_ = tab;
            const bool showSections = (activeTab_ == 0);
            const bool showTempo = (activeTab_ == 1);
            const bool showAnchor = (activeTab_ == 2);

            sectionsTabButton_.setColour(juce::TextButton::buttonColourId,
                                         showSections ? AppTheme::primaryBlue : AppTheme::bgPanel);
            tempoTabButton_.setColour(juce::TextButton::buttonColourId,
                                      showTempo ? AppTheme::primaryBlue : AppTheme::bgPanel);
            anchorTabButton_.setColour(juce::TextButton::buttonColourId,
                                       showAnchor ? AppTheme::warningAmber.darker(0.25f) : AppTheme::bgPanel);

            colNumLabel_.setVisible(showSections);
            colNameLabel_.setVisible(showSections);
            colBarsLabel_.setVisible(showSections);
            viewport_.setVisible(showSections);
            sectionErrorLabel_.setVisible(showSections);
            moveUpButton_.setVisible(showSections);
            moveDownButton_.setVisible(showSections);
            removeSectionButton_.setVisible(showSections);
            copySectionsButton_.setVisible(showSections);
            importChordProButton_.setVisible(showSections);
            sectionHintLabel_.setVisible(showSections);

            tempoColNumLabel_.setVisible(showTempo);
            tempoColPosLabel_.setVisible(showTempo);
            tempoColBpmLabel_.setVisible(showTempo);
            tempoColTransLabel_.setVisible(showTempo);
            tempoViewport_.setVisible(showTempo);
            tempoStatusLabel_.setVisible(showTempo);
            importMidiButton_.setVisible(showTempo);
            removeTempoButton_.setVisible(showTempo);
            clearTempoButton_.setVisible(showTempo);
            tempoHintLabel_.setVisible(showTempo);

            if (anchorWaveform_) anchorWaveform_->setVisible(showAnchor);
            anchorHintLabel_.setVisible(showAnchor);

            if (showAnchor) {
                syncAnchorWaveformMusicalContext();
            }

            resized();
            updateSummary();
            if (showSections) refreshRowsLayout(false);
            else if (showTempo) refreshTempoRowsLayout(false);
        }

        bool isDropdownVisible() const {
            return dropdownOverlay_ && dropdownOverlay_->isVisible();
        }

        void hideDropdown() {
            if (dropdownOverlay_) {
                dropdownOverlay_->setVisible(false);
            }
        }

        void moveDropdownHighlight(int delta) {
            if (dropdownOverlay_) dropdownOverlay_->moveHighlight(delta);
        }

        std::string getDropdownHighlightedItem() const {
            return dropdownOverlay_ ? dropdownOverlay_->getHighlightedItem() : std::string{};
        }

        void openDropdownForCurrentText(bool showAllIfExactMatch) {
            if (!rowsContent_ || !dropdownOverlay_) return;
            std::string raw = rowsContent_->getFilterText();
            std::string exact = findCanonicalSectionName(raw);
            if (showAllIfExactMatch && !exact.empty()) {
                dropdownOverlay_->setItems(getAvailableSections(), exact);
            } else {
                dropdownOverlay_->setItems(filterAvailableSections(raw), exact);
            }
            positionDropdown();
            dropdownOverlay_->setVisible(true);
            dropdownOverlay_->toFront(false);
        }

        void onFilterTextChanged() {
            if (!rowsContent_ || !dropdownOverlay_) return;
            sectionErrorLabel_.setText("", juce::dontSendNotification);
            std::string raw = rowsContent_->getFilterText();
            dropdownOverlay_->setItems(filterAvailableSections(raw), findCanonicalSectionName(raw));
            positionDropdown();
            dropdownOverlay_->setVisible(true);
            dropdownOverlay_->toFront(false);
        }

        void commitDropdownSelection(const std::string& canonicalName) {
            if (!rowsContent_) return;
            rowsContent_->setFilterText(canonicalName);
            sectionErrorLabel_.setText("", juce::dontSendNotification);
            hideDropdown();
            rowsContent_->focusBarsEditorAndSelectAll();
        }

        void positionDropdown() {
            if (!rowsContent_ || !dropdownOverlay_) return;
            auto anchorInRows = rowsContent_->getDropdownAnchorBounds();
            auto anchorInDialog = getLocalArea(rowsContent_.get(), anchorInRows);
            const int desiredH = dropdownOverlay_->getDesiredHeight();
            const int spaceBelow = getHeight() - anchorInDialog.getBottom() - 8;
            const int spaceAbove = anchorInDialog.getY() - 8;

            int y = anchorInDialog.getBottom() + 2;
            int h = desiredH;
            if (spaceBelow < desiredH && spaceAbove > spaceBelow) {
                h = std::min(desiredH, std::max(60, spaceAbove - 2));
                y = anchorInDialog.getY() - h - 2;
            } else {
                h = std::min(desiredH, std::max(60, spaceBelow));
            }
            dropdownOverlay_->setBounds(anchorInDialog.getX(), y, anchorInDialog.getWidth(), h);
        }

        void refreshRowsLayout(bool scrollToBottom) {
            if (!rowsContent_) return;
            const int totalRows = static_cast<int>(sections_.size()) + 1;
            const int neededH = std::max(viewport_.getHeight(), totalRows * kRowHeight);
            const int scrollBarW = (totalRows * kRowHeight > viewport_.getHeight()) ? viewport_.getScrollBarThickness() : 0;
            const int contentW = std::max(100, viewport_.getWidth() - scrollBarW);
            rowsContent_->setSize(contentW, neededH);
            rowsContent_->layoutInlineRow();
            rowsContent_->repaint();

            if (scrollToBottom) {
                int maxScrollY = std::max(0, totalRows * kRowHeight - viewport_.getHeight());
                viewport_.setViewPosition(0, maxScrollY);
            }
        }

        void beginInlineEdit(int rowIdx, bool focusBars) {
            if (!rowsContent_ || rowIdx < 0 || rowIdx >= static_cast<int>(sections_.size())) return;
            if (editingRow_ >= 0 && editingRow_ != rowIdx) {
                commitActiveEditIfValid();
            }

            selectedRow_ = rowIdx;
            editingRow_ = rowIdx;
            const auto& sec = sections_[static_cast<size_t>(rowIdx)];
            rowsContent_->setFilterText(sec.name);
            rowsContent_->setBarsValue(sec.lengthBars);
            rowsContent_->setEditModeVisual(true);
            sectionErrorLabel_.setText("", juce::dontSendNotification);
            refreshRowsLayout(false);

            if (focusBars) {
                rowsContent_->focusBarsEditorAndSelectAll();
            } else {
                rowsContent_->focusFilterEditor(true);
            }
        }

        void cancelInlineEdit(bool refreshUi) {
            if (editingRow_ < 0) return;
            editingRow_ = -1;
            hideDropdown();
            sectionErrorLabel_.setText("", juce::dontSendNotification);
            if (rowsContent_) {
                rowsContent_->setFilterText("");
                rowsContent_->setBarsValue(4);
                rowsContent_->setEditModeVisual(false);
            }
            if (refreshUi) {
                refreshRowsLayout(false);
            }
        }

        void commitActiveEditIfValid() {
            if (editingRow_ < 0 || editingRow_ >= static_cast<int>(sections_.size()) || !rowsContent_) {
                editingRow_ = -1;
                return;
            }
            std::string secName = findCanonicalSectionName(rowsContent_->getFilterText());
            int bars = rowsContent_->getBarsValue();
            if (!secName.empty() && bars > 0) {
                sections_[static_cast<size_t>(editingRow_)].name = secName;
                sections_[static_cast<size_t>(editingRow_)].lengthBars = bars;
                updateSummary();
            }
            cancelInlineEdit(false);
        }

        bool validatePreSongPlacement(std::string& errorOut) const {
            bool sawPreSong = false;
            bool sawNonPreSong = false;
            size_t firstAfterPreSong = sections_.size();
            for (size_t i = 0; i < sections_.size(); ++i) {
                if (sections_[i].isPreSongSection()) {
                    if (sawNonPreSong) {
                        errorOut = "Pre Song must be placed at the start of the song.";
                        return false;
                    }
                    sawPreSong = true;
                } else {
                    if (!sawNonPreSong) {
                        firstAfterPreSong = i;
                    }
                    sawNonPreSong = true;
                }
            }
            if (sawPreSong) {
                if (firstAfterPreSong >= sections_.size() || !sections_[firstAfterPreSong].isCountSection()) {
                    errorOut = "Pre Song must be followed by a Count section (choose its length in bars).";
                    return false;
                }
            }
            return true;
        }

        void submitInlineRow() {
            if (!rowsContent_) return;
            std::string rawName = rowsContent_->getFilterText();
            std::string secName = findCanonicalSectionName(rawName);
            int bars = rowsContent_->getBarsValue();

            if (secName.empty()) {
                sectionErrorLabel_.setColour(juce::Label::textColourId, AppTheme::dangerRed);
                sectionErrorLabel_.setText("Select a valid section from the filtered list.", juce::dontSendNotification);
                openDropdownForCurrentText(false);
                rowsContent_->focusFilterEditor(false);
                return;
            }
            if (bars <= 0) {
                sectionErrorLabel_.setColour(juce::Label::textColourId, AppTheme::dangerRed);
                sectionErrorLabel_.setText("Enter a section length of at least 1 bar.", juce::dontSendNotification);
                rowsContent_->focusBarsEditorAndSelectAll();
                return;
            }

            SongSection probe;
            probe.name = secName;
            const bool isPreSong = probe.isPreSongSection();

            sectionErrorLabel_.setText("", juce::dontSendNotification);
            hideDropdown();

            if (editingRow_ >= 0 && editingRow_ < static_cast<int>(sections_.size())) {
                if (isPreSong) {
                    for (int i = 0; i < editingRow_; ++i) {
                        if (!sections_[static_cast<size_t>(i)].isPreSongSection()) {
                            sectionErrorLabel_.setColour(juce::Label::textColourId, AppTheme::dangerRed);
                            sectionErrorLabel_.setText("Pre Song must be at the start of the song.", juce::dontSendNotification);
                            return;
                        }
                    }
                }
                sections_[static_cast<size_t>(editingRow_)].name = secName;
                sections_[static_cast<size_t>(editingRow_)].lengthBars = bars;
                bool insertedCount = false;
                if (isPreSong) {
                    size_t afterIdx = 0;
                    while (afterIdx < sections_.size() && sections_[afterIdx].isPreSongSection()) {
                        ++afterIdx;
                    }
                    if (afterIdx >= sections_.size() || !sections_[afterIdx].isCountSection()) {
                        SongSection countSec;
                        countSec.name = "Count";
                        countSec.lengthBars = 2;
                        sections_.insert(sections_.begin() + static_cast<std::ptrdiff_t>(afterIdx), std::move(countSec));
                        insertedCount = true;
                    }
                    reindexSections();
                }
                selectedRow_ = editingRow_;
                editingRow_ = -1;
                rowsContent_->setFilterText("");
                rowsContent_->setBarsValue(4);
                rowsContent_->setEditModeVisual(false);
                refreshRowsLayout(false);
                updateSummary();
                syncAnchorWaveformMusicalContext();
                if (insertedCount) {
                    sectionErrorLabel_.setColour(juce::Label::textColourId, AppTheme::accentGreen);
                    sectionErrorLabel_.setText("Added Count (2 bars) after Pre Song - click Count to adjust length.",
                                               juce::dontSendNotification);
                }
                return;
            }

            if (isPreSong) {
                size_t insertIdx = 0;
                while (insertIdx < sections_.size() && sections_[insertIdx].isPreSongSection()) {
                    ++insertIdx;
                }
                SongSection sec;
                sec.name = secName;
                sec.lengthBars = bars;
                sections_.insert(sections_.begin() + static_cast<std::ptrdiff_t>(insertIdx), std::move(sec));

                bool insertedCount = false;
                const size_t afterIdx = insertIdx + 1;
                if (afterIdx >= sections_.size() || !sections_[afterIdx].isCountSection()) {
                    SongSection countSec;
                    countSec.name = "Count";
                    countSec.lengthBars = 2;
                    sections_.insert(sections_.begin() + static_cast<std::ptrdiff_t>(afterIdx), std::move(countSec));
                    insertedCount = true;
                }
                reindexSections();
                selectedRow_ = static_cast<int>(insertIdx);
                rowsContent_->setFilterText("");
                refreshRowsLayout(false);
                viewport_.setViewPosition(0, 0);
                updateSummary();
                syncAnchorWaveformMusicalContext();
                sectionErrorLabel_.setColour(juce::Label::textColourId, AppTheme::accentGreen);
                sectionErrorLabel_.setText(
                    insertedCount
                        ? "Added Pre Song + Count (2 bars) at start - click Count to adjust length."
                        : "Added Pre Song at start before Count.",
                    juce::dontSendNotification);
                rowsContent_->focusFilterEditor(false);
                return;
            }

            SongSection sec;
            sec.name = secName;
            sec.lengthBars = bars;
            sec.orderIndex = static_cast<int>(sections_.size());
            sections_.push_back(std::move(sec));

            selectedRow_ = static_cast<int>(sections_.size()) - 1;
            rowsContent_->setFilterText("");
            refreshRowsLayout(true);
            updateSummary();
            syncAnchorWaveformMusicalContext();
            rowsContent_->focusFilterEditor(false);
        }

        void duplicateEditingSection() {
            hideDropdown();
            if (editingRow_ < 0 || editingRow_ >= static_cast<int>(sections_.size()) || !rowsContent_) {
                return;
            }
            const int srcRow = editingRow_;
            const std::string editedName = findCanonicalSectionName(rowsContent_->getFilterText());
            const int editedBars = rowsContent_->getBarsValue();
            if (!editedName.empty() && editedBars > 0) {
                sections_[static_cast<size_t>(srcRow)].name = editedName;
                sections_[static_cast<size_t>(srcRow)].lengthBars = editedBars;
            }

            const int insertedIdx = duplicateSectionAt(sections_, srcRow);
            if (insertedIdx < 0) return;

            selectedRow_ = insertedIdx;
            editingRow_ = insertedIdx;
            const auto& dup = sections_[static_cast<size_t>(insertedIdx)];
            rowsContent_->setFilterText(dup.name);
            rowsContent_->setBarsValue(dup.lengthBars);
            rowsContent_->setEditModeVisual(true);
            sectionErrorLabel_.setText("", juce::dontSendNotification);
            refreshRowsLayout(false);
            // Keep newly duplicated row visible inside viewport
            const int rowBottom = (insertedIdx + 1) * kRowHeight;
            const int viewY = viewport_.getViewPositionY();
            const int viewH = viewport_.getViewHeight();
            if (rowBottom > viewY + viewH) {
                viewport_.setViewPosition(0, std::max(0, rowBottom - viewH));
            }
            updateSummary();
            syncAnchorWaveformMusicalContext();
        }

        void moveSectionToInsertionIndex(int fromRow, int insertSlot) {
            hideDropdown();
            const int destIdx = reorderSectionToInsertionSlot(sections_, fromRow, insertSlot);
            if (destIdx < 0) return;
            selectedRow_ = destIdx;
            editingRow_ = -1;
            refreshRowsLayout(false);
            updateSummary();
            syncAnchorWaveformMusicalContext();
        }

        void reindexSections() {
            for (size_t i = 0; i < sections_.size(); ++i) {
                sections_[i].orderIndex = static_cast<int>(i);
            }
        }

        void updateSummary() {
            sectionsTabButton_.setButtonText(
                sections_.empty()
                    ? "Track Sections"
                    : ("Track Sections (" + juce::String(sections_.size()) + ")"));
            tempoTabButton_.setButtonText(
                tempoPoints_.empty()
                    ? "Tempo Map"
                    : ("Tempo Map (" + juce::String(tempoPoints_.size()) + ")"));
            anchorTabButton_.setButtonText(
                (audioAnchorSeconds_ > 1e-4 || audioAnchorBar_ > 1)
                    ? ("Beat Grid (" + juce::String(AnchorWaveformComponent::formatTimestamp(audioAnchorSeconds_)) + ")")
                    : "Beat Grid");

            if (activeTab_ == 0) {
                int totalBars = 0;
                for (const auto& s : sections_) {
                    totalBars += std::max(1, s.lengthBars);
                }
                summaryLabel_.setText(juce::String(sections_.size()) +
                                          (sections_.size() == 1 ? " section" : " sections") +
                                          "  -  Total: " + juce::String(totalBars) +
                                          (totalBars == 1 ? " bar" : " bars"),
                                      juce::dontSendNotification);
            } else if (activeTab_ == 1) {
                int baseTempo = tempoEditor_.getText().trim().getIntValue();
                if (baseTempo <= 0) baseTempo = 120;
                juce::String txt = "Base: " + juce::String(baseTempo) + " BPM  -  ";
                if (tempoPoints_.empty()) {
                    txt += "Constant tempo";
                } else {
                    txt += juce::String(tempoPoints_.size()) +
                           (tempoPoints_.size() == 1 ? " change" : " changes");
                }
                summaryLabel_.setText(txt, juce::dontSendNotification);
            } else {
                juce::String txt = "Bar " + juce::String(std::max(1, audioAnchorBar_)) + " @ " +
                                   juce::String(AnchorWaveformComponent::formatTimestamp(audioAnchorSeconds_));
                summaryLabel_.setText(txt, juce::dontSendNotification);
            }
        }

        void sortAndReindexTempoPoints() {
            std::stable_sort(tempoPoints_.begin(), tempoPoints_.end(),
                             [](const TempoPoint& a, const TempoPoint& b) {
                                 if (a.bar != b.bar) return a.bar < b.bar;
                                 return a.beat < b.beat;
                             });
            for (size_t i = 0; i < tempoPoints_.size(); ++i) {
                tempoPoints_[i].orderIndex = static_cast<int>(i);
            }
        }

        void refreshTempoRowsLayout(bool scrollToBottom) {
            if (!tempoRowsContent_) return;
            const int totalRows = static_cast<int>(tempoPoints_.size()) + 1;
            const int neededH = std::max(tempoViewport_.getHeight(), totalRows * kRowHeight);
            const int scrollBarW = (totalRows * kRowHeight > tempoViewport_.getHeight()) ? tempoViewport_.getScrollBarThickness() : 0;
            const int contentW = std::max(100, tempoViewport_.getWidth() - scrollBarW);
            tempoRowsContent_->setSize(contentW, neededH);
            tempoRowsContent_->layoutInlineRow();
            tempoRowsContent_->repaint();

            if (scrollToBottom) {
                int maxScrollY = std::max(0, totalRows * kRowHeight - tempoViewport_.getHeight());
                tempoViewport_.setViewPosition(0, maxScrollY);
            }
        }

        void beginTempoInlineEdit(int rowIdx, int focusCol) {
            if (!tempoRowsContent_ || rowIdx < 0 || rowIdx >= static_cast<int>(tempoPoints_.size())) return;
            if (editingTempoRow_ >= 0 && editingTempoRow_ != rowIdx) {
                commitTempoEditIfValid();
            }
            selectedTempoRow_ = rowIdx;
            editingTempoRow_ = rowIdx;
            tempoRowsContent_->setPointValues(tempoPoints_[static_cast<size_t>(rowIdx)]);
            tempoRowsContent_->setEditModeVisual(true);
            tempoStatusLabel_.setText("", juce::dontSendNotification);
            refreshTempoRowsLayout(false);
            tempoRowsContent_->focusField(focusCol);
        }

        void cancelTempoInlineEdit(bool refreshUi) {
            if (editingTempoRow_ < 0) return;
            editingTempoRow_ = -1;
            tempoStatusLabel_.setText("", juce::dontSendNotification);
            if (tempoRowsContent_) {
                tempoRowsContent_->resetToNewEntryDefaults();
            }
            if (refreshUi) {
                refreshTempoRowsLayout(false);
            }
        }

        int getCurrentPulseCountPerBar() const {
            int bpb = 4, div = 4, pulses = 4;
            bool comp = false;
            TempoMap::parseTimeSignature(timeSigBox_.getText().toStdString(), bpb, div, comp, pulses);
            return std::max(1, pulses);
        }

        void commitTempoEditIfValid() {
            if (editingTempoRow_ < 0 || editingTempoRow_ >= static_cast<int>(tempoPoints_.size()) || !tempoRowsContent_) {
                editingTempoRow_ = -1;
                return;
            }
            const int bar = tempoRowsContent_->getBarValue();
            const double beat = tempoRowsContent_->getBeatValue();
            const double bpm = tempoRowsContent_->getBpmValue();
            const double rampBars = tempoRowsContent_->isRampSelected() ? tempoRowsContent_->getRampBarsValue() : 0.0;
            const int maxBeat = getCurrentPulseCountPerBar();

            if (bar >= 1 && beat >= 1.0 && beat < static_cast<double>(maxBeat) + 1.0 &&
                bpm >= 20.0 && bpm <= 300.0 &&
                (!tempoRowsContent_->isRampSelected() || rampBars > 0.0)) {
                auto& pt = tempoPoints_[static_cast<size_t>(editingTempoRow_)];
                pt.bar = bar;
                pt.beat = beat;
                pt.bpm = bpm;
                pt.rampBars = rampBars;
                sortAndReindexTempoPoints();
                updateSummary();
            }
            cancelTempoInlineEdit(false);
        }

        void submitTempoInlineRow() {
            if (!tempoRowsContent_) return;
            const int bar = tempoRowsContent_->getBarValue();
            const double beat = tempoRowsContent_->getBeatValue();
            const double bpm = tempoRowsContent_->getBpmValue();
            const bool isRamp = tempoRowsContent_->isRampSelected();
            const double rampBars = isRamp ? tempoRowsContent_->getRampBarsValue() : 0.0;
            const int maxBeat = getCurrentPulseCountPerBar();

            tempoStatusLabel_.setColour(juce::Label::textColourId, AppTheme::dangerRed);
            if (bar < 1) {
                tempoStatusLabel_.setText("Enter a start bar of 1 or higher.", juce::dontSendNotification);
                tempoRowsContent_->focusField(0);
                return;
            }
            if (beat < 1.0 || beat >= static_cast<double>(maxBeat) + 1.0) {
                tempoStatusLabel_.setText("Beat must be between 1 and " + juce::String(maxBeat) + ".", juce::dontSendNotification);
                return;
            }
            if (bpm < 20.0 || bpm > 300.0) {
                tempoStatusLabel_.setText("Target BPM must be between 20 and 300.", juce::dontSendNotification);
                tempoRowsContent_->focusField(1);
                return;
            }
            if (isRamp && rampBars <= 0.0) {
                tempoStatusLabel_.setText("Ramp length must be greater than 0 bars (or switch to Step).", juce::dontSendNotification);
                tempoRowsContent_->focusField(2);
                return;
            }

            tempoStatusLabel_.setText("", juce::dontSendNotification);

            if (editingTempoRow_ >= 0 && editingTempoRow_ < static_cast<int>(tempoPoints_.size())) {
                auto& pt = tempoPoints_[static_cast<size_t>(editingTempoRow_)];
                pt.bar = bar;
                pt.beat = beat;
                pt.bpm = bpm;
                pt.rampBars = rampBars;
                editingTempoRow_ = -1;
                sortAndReindexTempoPoints();
                tempoRowsContent_->resetToNewEntryDefaults();
                refreshTempoRowsLayout(false);
                updateSummary();
                return;
            }

            TempoPoint pt;
            pt.bar = bar;
            pt.beat = beat;
            pt.bpm = bpm;
            pt.rampBars = rampBars;
            tempoPoints_.push_back(pt);
            sortAndReindexTempoPoints();
            selectedTempoRow_ = static_cast<int>(tempoPoints_.size()) - 1;
            tempoRowsContent_->resetToNewEntryDefaults();
            refreshTempoRowsLayout(true);
            updateSummary();
            tempoRowsContent_->focusField(0);
        }

        void applyCopiedSections(const SectionCopySource& src) {
            hideDropdown();
            cancelInlineEdit(false);
            sections_.clear();
            sections_.reserve(src.sections.size());
            for (const auto& s : src.sections) {
                SongSection copy = s;
                copy.id = std::nullopt;
                sections_.push_back(std::move(copy));
            }
            reindexSections();
            selectedRow_ = -1;
            refreshRowsLayout(false);
            updateSummary();
            syncAnchorWaveformMusicalContext();
            sectionErrorLabel_.setColour(juce::Label::textColourId, AppTheme::accentGreen);
            sectionErrorLabel_.setText(
                "Copied " + juce::String(sections_.size()) +
                    (sections_.size() == 1 ? " section from \"" : " sections from \"") +
                    juce::String::fromUTF8(src.shortName.c_str()) + "\".",
                juce::dontSendNotification);
        }

        void openCopySectionsMenu() {
            hideDropdown();
            commitActiveEditIfValid();
            if (copySources_.empty()) return;

            juce::PopupMenu menu;
            juce::PopupMenu otherSongsMenu;
            bool hasSameSong = false;
            bool hasOtherSongs = false;

            for (size_t i = 0; i < copySources_.size(); ++i) {
                const int itemId = static_cast<int>(i) + 1;
                juce::String label = juce::String::fromUTF8(copySources_[i].displayLabel.c_str());
                if (copySources_[i].isSameSong) {
                    if (!hasSameSong) {
                        menu.addSectionHeader("This Song");
                        hasSameSong = true;
                    }
                    menu.addItem(itemId, label);
                } else {
                    otherSongsMenu.addItem(itemId, label);
                    hasOtherSongs = true;
                }
            }

            if (hasOtherSongs) {
                if (hasSameSong) menu.addSeparator();
                menu.addSubMenu("Other Songs", otherSongsMenu);
            }

            juce::Component::SafePointer<ArrangementDialogContent> safeThis(this);
            menu.showMenuAsync(
                juce::PopupMenu::Options().withTargetComponent(&copySectionsButton_),
                [safeThis](int chosenId) {
                    if (safeThis == nullptr || chosenId <= 0) return;
                    const size_t idx = static_cast<size_t>(chosenId - 1);
                    if (idx >= safeThis->copySources_.size()) return;
                    const auto src = safeThis->copySources_[idx];

                    if (safeThis->sections_.empty()) {
                        safeThis->applyCopiedSections(src);
                        return;
                    }

                    juce::String msg = "Replace the " + juce::String(safeThis->sections_.size()) +
                                       (safeThis->sections_.size() == 1 ? " existing section" : " existing sections") +
                                       " with " + juce::String(src.sections.size()) +
                                       (src.sections.size() == 1 ? " section" : " sections") +
                                       " from \"" + juce::String::fromUTF8(src.shortName.c_str()) + "\"?";

                    juce::AlertWindow::showOkCancelBox(
                        juce::MessageBoxIconType::QuestionIcon,
                        "Replace Track Sections",
                        msg,
                        "Replace",
                        "Cancel",
                        safeThis.getComponent(),
                        juce::ModalCallbackFunction::create([safeThis, src](int res) {
                            if (safeThis == nullptr || res == 0) return;
                            safeThis->applyCopiedSections(src);
                        }));
                });
        }

        void applySuggestedChordProSections(const std::vector<SongSection>& suggested,
                                            const std::string& sourceLabel) {
            hideDropdown();
            cancelInlineEdit(false);
            sections_.clear();
            sections_.reserve(suggested.size());
            for (const auto& s : suggested) {
                SongSection copy;
                copy.name = s.name;
                copy.lengthBars = std::max(1, s.lengthBars);
                sections_.push_back(std::move(copy));
            }
            reindexSections();
            selectedRow_ = -1;
            refreshRowsLayout(false);
            updateSummary();
            syncAnchorWaveformMusicalContext();
            sectionErrorLabel_.setColour(juce::Label::textColourId, AppTheme::accentGreen);
            sectionErrorLabel_.setText(
                "Suggested " + juce::String(sections_.size()) +
                    (sections_.size() == 1 ? " section from " : " sections from ") +
                    juce::String::fromUTF8(sourceLabel.c_str()) + " (adjust bar lengths as needed).",
                juce::dontSendNotification);
        }

        void importSectionsFromChordProText(const std::string& rawText, const std::string& sourceLabel) {
            const auto converted = ChordProParser::convertToChordProIfNeeded(rawText);
            const ChordProDocument doc = ChordProParser::parse(converted.chordProText);
            const auto suggested = ChordProParser::suggestTrackSections(doc);
            if (suggested.empty()) {
                sectionErrorLabel_.setColour(juce::Label::textColourId, AppTheme::warningAmber);
                sectionErrorLabel_.setText("No recognized section titles found in the ChordPro chart.",
                                           juce::dontSendNotification);
                return;
            }

            if (sections_.empty()) {
                applySuggestedChordProSections(suggested, sourceLabel);
                return;
            }

            juce::String msg = "Replace the " + juce::String(sections_.size()) +
                               (sections_.size() == 1 ? " existing section" : " existing sections") +
                               " with " + juce::String(suggested.size()) +
                               (suggested.size() == 1 ? " suggested section" : " suggested sections") +
                               " from " + juce::String::fromUTF8(sourceLabel.c_str()) + "?";

            juce::Component::SafePointer<ArrangementDialogContent> safeThis(this);
            juce::AlertWindow::showOkCancelBox(
                juce::MessageBoxIconType::QuestionIcon,
                "Replace Track Sections",
                msg,
                "Replace",
                "Cancel",
                this,
                juce::ModalCallbackFunction::create([safeThis, suggested, sourceLabel](int res) {
                    if (safeThis == nullptr || res == 0) return;
                    safeThis->applySuggestedChordProSections(suggested, sourceLabel);
                }));
        }

        void handleImportSectionsFromChordPro() {
            hideDropdown();
            commitActiveEditIfValid();

            if (!songChordSheetPath_.empty()) {
                std::string readErr;
                auto textOpt = ChordProService::readChordSheetText(songChordSheetPath_, &readErr);
                if (!textOpt.has_value()) {
                    sectionErrorLabel_.setColour(juce::Label::textColourId, AppTheme::dangerRed);
                    sectionErrorLabel_.setText(readErr.empty()
                                                   ? "Could not read this song's attached ChordPro chart."
                                                   : juce::String::fromUTF8(readErr.c_str()),
                                               juce::dontSendNotification);
                    return;
                }
                importSectionsFromChordProText(*textOpt, "ChordPro");
                return;
            }

            chordProChooser_ = std::make_unique<juce::FileChooser>(
                "Import Track Sections from ChordPro",
                juce::File::getSpecialLocation(juce::File::userHomeDirectory),
                "*.cho;*.chopro;*.chordpro;*.pro;*.crd;*.txt");
            auto flags = juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles;

            juce::Component::SafePointer<ArrangementDialogContent> safeThis(this);
            chordProChooser_->launchAsync(flags, [safeThis](const juce::FileChooser& fc) {
                if (safeThis == nullptr) return;
                auto file = fc.getResult();
                if (!file.existsAsFile()) return;
                const std::string text = file.loadFileAsString().toStdString();
                safeThis->importSectionsFromChordProText(text, "\"" + file.getFileName().toStdString() + "\"");
            });
        }

        void openMidiTempoChooser() {
            midiChooser_ = std::make_unique<juce::FileChooser>(
                "Import MIDI Tempo Map",
                juce::File::getSpecialLocation(juce::File::userHomeDirectory),
                "*.mid;*.midi");
            auto flags = juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles;

            juce::Component::SafePointer<ArrangementDialogContent> safeThis(this);
            midiChooser_->launchAsync(flags, [safeThis](const juce::FileChooser& fc) {
                if (safeThis == nullptr) return;
                auto file = fc.getResult();
                if (!file.existsAsFile()) return;

                int fallbackBase = safeThis->tempoEditor_.getText().trim().getIntValue();
                if (fallbackBase <= 0) fallbackBase = 120;
                auto res = importMidiTempoMapFromFile(file.getFullPathName().toStdString(),
                                                      safeThis->timeSigBox_.getText().toStdString(),
                                                      fallbackBase);
                if (!res.success) {
                    safeThis->tempoStatusLabel_.setColour(juce::Label::textColourId, AppTheme::dangerRed);
                    safeThis->tempoStatusLabel_.setText(res.message, juce::dontSendNotification);
                    return;
                }

                safeThis->cancelTempoInlineEdit(false);
                if (res.detectedBaseTempo.has_value()) {
                    safeThis->tempoEditor_.setText(juce::String(*res.detectedBaseTempo), false);
                }
                safeThis->tempoPoints_ = std::move(res.points);
                safeThis->sortAndReindexTempoPoints();
                safeThis->selectedTempoRow_ = -1;
                safeThis->tempoStatusLabel_.setColour(juce::Label::textColourId, AppTheme::accentGreen);
                safeThis->tempoStatusLabel_.setText(res.message, juce::dontSendNotification);
                safeThis->refreshTempoRowsLayout(false);
                safeThis->updateSummary();
            });
        }

        void setStatusMessage(const juce::String& text, juce::Colour colour, bool expanded) {
            statusBox_.setColour(juce::TextEditor::textColourId, colour);
            if (expanded) {
                statusBox_.setColour(juce::TextEditor::backgroundColourId, colour.withAlpha(0.10f));
                statusBox_.setColour(juce::TextEditor::outlineColourId, colour.withAlpha(0.55f));
                statusBox_.setColour(juce::TextEditor::focusedOutlineColourId, colour.withAlpha(0.75f));
            } else {
                statusBox_.setColour(juce::TextEditor::backgroundColourId, juce::Colours::transparentBlack);
                statusBox_.setColour(juce::TextEditor::outlineColourId, juce::Colours::transparentBlack);
                statusBox_.setColour(juce::TextEditor::focusedOutlineColourId, juce::Colours::transparentBlack);
            }
            statusBox_.setText(text, false);
            statusBox_.setCaretPosition(0);
            if (statusExpanded_ != expanded) {
                statusExpanded_ = expanded;
                resized();
                repaint();
            }
        }

        static juce::String formatAllMismatches(const std::vector<std::string>& mismatches) {
            juce::String out;
            for (size_t i = 0; i < mismatches.size(); ++i) {
                if (i > 0) out += "\n";
                out += juce::String(mismatches[i]);
            }
            return out;
        }

        void setExtractionUiRunning(bool running) {
            extractionActive_ = running;
            dirEditor_.setEnabled(!running);
            browseButton_.setEnabled(!running);
            clearDirButton_.setEnabled(!running && (dirEditor_.getText().trim().isNotEmpty() ||
                                                    (!tracksCleared_ && !originalArr_.tracks.empty())));
            ytUrlEditor_.setEnabled(!running);
            ytStemModeBox_.setEnabled(!running);
            confirmButton_.setEnabled(!running);
            extractYtButton_.setButtonText(running ? "Cancel Extract" : "Extract Stems");
            extractYtButton_.setColour(juce::TextButton::buttonColourId,
                                       running ? AppTheme::dangerRed : AppTheme::tabLiveAccent);
            resized();
            repaint();
        }

        void handleYouTubeExtractClick() {
            hideDropdown();
            if (!stemService_) return;

            if (stemService_->isRunning()) {
                setStatusMessage("Cancelling stem extraction...", AppTheme::warningAmber, false);
                stemService_->cancel();
                return;
            }

            const std::string url = ytUrlEditor_.getText().trim().toStdString();
            if (!YouTubeStemService::isValidYouTubeUrl(url)) {
                setStatusMessage("Please paste a valid YouTube link (youtube.com or youtu.be).",
                                 AppTheme::dangerRed, false);
                ytUrlEditor_.grabKeyboardFocus();
                return;
            }

            if (!YouTubeStemService::isExtractorAvailable()) {
                setStatusMessage("Stem extractor unavailable (.venv/bin/python3 or scripts/youtube_stem_extractor.py missing).",
                                 AppTheme::dangerRed, true);
                return;
            }

            const std::string stagingDir = YouTubeStemService::createStagingDirectory();
            stagingDirs_.push_back(stagingDir);

            const StemSplitMode splitMode = (ytStemModeBox_.getSelectedId() == 6)
                                                ? StemSplitMode::SixStems
                                                : StemSplitMode::FourStems;
            extractionProgress_ = 0.02;
            setExtractionUiRunning(true);
            setStatusMessage(splitMode == StemSplitMode::SixStems
                                 ? "Starting 6-stem YouTube extraction..."
                                 : "Starting 4-stem YouTube extraction...",
                             AppTheme::tabLiveAccent.brighter(0.25f), false);

            juce::Component::SafePointer<ArrangementDialogContent> safeThis(this);
            const bool started = stemService_->startUrlExtraction(
                url,
                stagingDir,
                [safeThis](const StemExtractionProgress& p) {
                    juce::MessageManager::callAsync([safeThis, p]() {
                        if (safeThis == nullptr) return;
                        safeThis->extractionProgress_ = std::clamp(p.percent, 0, 100) / 100.0;
                        juce::String msg = juce::String(p.percent) + "% - " + juce::String::fromUTF8(p.message.c_str());
                        safeThis->setStatusMessage(msg, AppTheme::tabLiveAccent.brighter(0.25f), false);
                        safeThis->repaint(safeThis->progressBarBounds_);
                    });
                },
                [safeThis](const std::string& title) {
                    juce::MessageManager::callAsync([safeThis, title]() {
                        if (safeThis == nullptr || title.empty()) return;
                        if (safeThis->nameEditor_.getText().trim().isEmpty()) {
                            safeThis->nameEditor_.setText(juce::String::fromUTF8(title.c_str()), false);
                        }
                    });
                },
                [safeThis, stagingDir, splitMode](const StemExtractionResult& res) {
                    juce::MessageManager::callAsync([safeThis, stagingDir, splitMode, res]() {
                        if (safeThis == nullptr) return;
                        safeThis->extractionProgress_ = res.success ? 1.0 : 0.0;
                        safeThis->setExtractionUiRunning(false);

                        if (res.cancelled) {
                            YouTubeStemService::cleanupStagingDirectory(stagingDir);
                            safeThis->setStatusMessage("Stem extraction cancelled.", AppTheme::textMuted, false);
                            return;
                        }

                        if (!res.success) {
                            YouTubeStemService::cleanupStagingDirectory(stagingDir);
                            juce::String errMsg = res.error.empty()
                                                      ? "Stem extraction failed."
                                                      : juce::String::fromUTF8(res.error.c_str());
                            safeThis->setStatusMessage(errMsg, AppTheme::dangerRed, errMsg.length() > 75);
                            return;
                        }

                        safeThis->tracksCleared_ = false;
                        safeThis->dirEditor_.setText(juce::String::fromUTF8(res.outputDir.c_str()), false);
                        safeThis->clearDirButton_.setEnabled(true);

                        auto insp = AudioAttachmentService::inspectAudioDirectory(res.outputDir);
                        if (insp.error.has_value()) {
                            safeThis->setStatusMessage(juce::String::fromUTF8(insp.error->c_str()),
                                                       AppTheme::dangerRed, true);
                            safeThis->confirmButton_.setEnabled(false);
                            return;
                        }

                        juce::String stemSummary = (splitMode == StemSplitMode::SixStems)
                                                       ? "Drums, Bass, Guitar, Piano, Other, Vocals"
                                                       : "Drums, Bass, Other, Vocals";
                        juce::String msg = "Extracted " + juce::String(insp.tracks.size()) +
                                           " stereo stems (" + stemSummary + ")";
                        if (!res.title.empty()) {
                            msg += " from \"" + juce::String::fromUTF8(res.title.c_str()) + "\"";
                        }
                        if (!insp.mismatches.empty()) {
                            msg += "\n" + formatAllMismatches(insp.mismatches);
                            safeThis->setStatusMessage(msg, AppTheme::warningAmber, true);
                        } else {
                            safeThis->setStatusMessage(msg, AppTheme::accentGreen, false);
                        }
                        std::vector<std::string> extractedPaths;
                        for (const auto& t : insp.tracks) extractedPaths.push_back(t.filePath);
                        safeThis->syncAnchorWaveformAudioFiles(extractedPaths);
                        safeThis->startAutoBpmDetection(extractedPaths);
                        safeThis->confirmButton_.setEnabled(true);
                    });
                },
                splitMode);

            if (!started) {
                setExtractionUiRunning(false);
                YouTubeStemService::cleanupStagingDirectory(stagingDir);
            }
        }

        void openFolderChooser() {
            hideDropdown();
            auto startDir = dirEditor_.getText().trim().isNotEmpty()
                                ? juce::File(dirEditor_.getText().trim())
                                : juce::File::getSpecialLocation(juce::File::userHomeDirectory);
            if (!startDir.isDirectory()) {
                startDir = juce::File::getSpecialLocation(juce::File::userHomeDirectory);
            }

            chooser_ = std::make_unique<juce::FileChooser>("Select Audio Folder with Stems", startDir);
            auto flags = juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories;

            juce::Component::SafePointer<ArrangementDialogContent> safeThis(this);
            chooser_->launchAsync(flags, [safeThis](const juce::FileChooser& fc) {
                if (safeThis == nullptr) return;
                auto result = fc.getResult();
                if (!result.isDirectory()) return;

                safeThis->tracksCleared_ = false;
                safeThis->dirEditor_.setText(result.getFullPathName(), false);
                safeThis->clearDirButton_.setEnabled(true);
                auto insp = AudioAttachmentService::inspectAudioDirectory(result.getFullPathName().toStdString());
                if (insp.error.has_value()) {
                    safeThis->setStatusMessage(*insp.error, AppTheme::dangerRed, true);
                    safeThis->confirmButton_.setEnabled(false);
                } else {
                    int monoCount = 0;
                    int stereoCount = 0;
                    for (const auto& t : insp.tracks) {
                        if (t.numChannels == 1) ++monoCount;
                        else if (t.numChannels == 2) ++stereoCount;
                    }
                    juce::String msg = juce::String(insp.tracks.size()) + " audio file(s) found";
                    if (monoCount > 0 || stereoCount > 0) {
                        msg += " (";
                        if (stereoCount > 0) msg += juce::String(stereoCount) + " stereo";
                        if (stereoCount > 0 && monoCount > 0) msg += ", ";
                        if (monoCount > 0) msg += juce::String(monoCount) + " mono";
                        msg += ")";
                    }
                    if (!insp.mismatches.empty()) {
                        msg += "\n" + formatAllMismatches(insp.mismatches);
                        safeThis->setStatusMessage(msg, AppTheme::warningAmber, true);
                    } else {
                        safeThis->setStatusMessage(msg, AppTheme::accentGreen, false);
                    }
                    std::vector<std::string> chosenPaths;
                    for (const auto& t : insp.tracks) chosenPaths.push_back(t.filePath);
                    safeThis->syncAnchorWaveformAudioFiles(chosenPaths);
                    safeThis->startAutoBpmDetection(chosenPaths);
                    safeThis->confirmButton_.setEnabled(true);
                }
            });
        }

        void startAutoBpmDetection(std::vector<std::string> audioPaths) {
            const uint64_t jobGen = bpmJobGen_.fetch_add(1, std::memory_order_relaxed) + 1;
            if (bpmWorker_.joinable()) {
                bpmWorker_.join();
            }
            detectedBpm_.reset();
            applyDetectedBpmButton_.setVisible(false);
            resized();

            if (audioPaths.empty()) return;

            juce::Component::SafePointer<ArrangementDialogContent> safeThis(this);
            bpmWorker_ = std::thread([this, safeThis, jobGen, paths = std::move(audioPaths)]() {
                auto res = BpmDetector::detectFromAudioFiles(paths);
                if (bpmJobGen_.load(std::memory_order_relaxed) != jobGen) {
                    return;
                }
                if (res.bpm < 40 || res.bpm > 240 || res.confidence < 0.08) {
                    return;
                }
                juce::MessageManager::callAsync([safeThis, jobGen, res]() {
                    if (safeThis == nullptr) return;
                    if (safeThis->bpmJobGen_.load(std::memory_order_relaxed) != jobGen) return;
                    const int curTempo = safeThis->tempoEditor_.getText().trim().getIntValue();
                    safeThis->detectedBpm_ = res.bpm;
                    juce::String btnText = "Detected ~" + juce::String(res.bpm) + " BPM";
                    if (curTempo != res.bpm) {
                        btnText += " - Apply";
                    } else {
                        btnText += " (Matches)";
                    }
                    safeThis->applyDetectedBpmButton_.setButtonText(btnText);
                    safeThis->applyDetectedBpmButton_.setEnabled(curTempo != res.bpm);
                    juce::String tip = "Auto-detected ~" + juce::String(res.bpm) + " BPM";
                    if (!res.sourceStemName.empty()) {
                        tip += " from " + juce::String(res.sourceStemName);
                    }
                    tip += " (click to apply to arrangement tempo)";
                    safeThis->applyDetectedBpmButton_.setTooltip(tip);
                    safeThis->applyDetectedBpmButton_.setVisible(true);
                    safeThis->resized();
                    safeThis->repaint();
                });
            });
        }

        void confirmSelection() {
            hideDropdown();
            auto dirText = dirEditor_.getText().trim();
            const bool dirChanged = (!isEditMode_) || (dirText.isNotEmpty() && dirText != initialDir_);

            SongArrangement arr = isEditMode_ ? originalArr_ : SongArrangement{};
            arr.name = nameEditor_.getText().trim().toStdString();
            if (arr.name.empty()) arr.name = "Main";
            int parsedTempo = tempoEditor_.getText().trim().getIntValue();
            arr.tempo = (parsedTempo > 0) ? std::clamp(parsedTempo, 20, 300) : 120;
            arr.key = keyBox_.getText().toStdString();
            if (arr.key.empty()) arr.key = "C";
            arr.timeSignature = timeSigBox_.getText().toStdString();
            if (arr.timeSignature.empty()) arr.timeSignature = "4/4";

            juce::String warningStatus;
            bool filesReplacedOrRenamed = (isEditMode_ && arr.name != originalArr_.name);

            if (dirText.isEmpty()) {
                if (!isEditMode_ || tracksCleared_) {
                    if (!arr.tracks.empty()) {
                        filesReplacedOrRenamed = true;
                    }
                    arr.tracks.clear();
                } else {
                    for (auto& track : arr.tracks) {
                        track.trackKey = arr.key;
                    }
                }
            } else if (dirChanged) {
                auto insp = AudioAttachmentService::inspectAudioDirectory(dirText.toStdString());
                if (insp.error.has_value()) {
                    setStatusMessage(*insp.error, AppTheme::dangerRed, true);
                    return;
                }
                for (auto& track : insp.tracks) {
                    track.trackKey = arr.key;
                }
                arr.tracks = std::move(insp.tracks);
                filesReplacedOrRenamed = true;

                if (!insp.mismatches.empty()) {
                    warningStatus = juce::String(arr.tracks.size()) + " audio file(s) attached to \"" +
                                    juce::String(arr.name) + "\"\n" + formatAllMismatches(insp.mismatches);
                }
            } else {
                for (auto& track : arr.tracks) {
                    track.trackKey = arr.key;
                }
            }

            // Finalize any in-progress inline section edit or pending bottom row entry
            if (editingRow_ >= 0 && editingRow_ < static_cast<int>(sections_.size())) {
                commitActiveEditIfValid();
            } else if (rowsContent_) {
                std::string pendingName = findCanonicalSectionName(rowsContent_->getFilterText());
                int pendingBars = rowsContent_->getBarsValue();
                if (!pendingName.empty() && pendingBars > 0) {
                    SongSection sec;
                    sec.name = pendingName;
                    sec.lengthBars = pendingBars;
                    sec.orderIndex = static_cast<int>(sections_.size());
                    sections_.push_back(std::move(sec));
                }
            }
            reindexSections();
            std::string preSongErr;
            if (!validatePreSongPlacement(preSongErr)) {
                setActiveTab(0);
                sectionErrorLabel_.setColour(juce::Label::textColourId, AppTheme::dangerRed);
                sectionErrorLabel_.setText(juce::String::fromUTF8(preSongErr.c_str()), juce::dontSendNotification);
                return;
            }
            arr.sections = sections_;

            // Finalize any in-progress tempo map inline edit or valid bottom row entry
            if (editingTempoRow_ >= 0 && editingTempoRow_ < static_cast<int>(tempoPoints_.size())) {
                commitTempoEditIfValid();
            } else if (tempoRowsContent_ && tempoRowsContent_->hasDraftEntry()) {
                const int bar = tempoRowsContent_->getBarValue();
                const double beat = tempoRowsContent_->getBeatValue();
                const double bpm = tempoRowsContent_->getBpmValue();
                const bool isRamp = tempoRowsContent_->isRampSelected();
                const double rampBars = isRamp ? tempoRowsContent_->getRampBarsValue() : 0.0;
                const int maxBeat = getCurrentPulseCountPerBar();
                if (bar >= 1 && beat >= 1.0 && beat < static_cast<double>(maxBeat) + 1.0 &&
                    bpm >= 20.0 && bpm <= 300.0 && (!isRamp || rampBars > 0.0)) {
                    TempoPoint pt;
                    pt.bar = bar;
                    pt.beat = beat;
                    pt.bpm = bpm;
                    pt.rampBars = rampBars;
                    tempoPoints_.push_back(pt);
                }
            }
            sortAndReindexTempoPoints();
            arr.tempoPoints = tempoPoints_;
            arr.audioAnchorSeconds = std::max(0.0, audioAnchorSeconds_);
            arr.audioAnchorBar = std::max(1, audioAnchorBar_);

            if (anchorWaveform_) {
                anchorWaveform_->stopPreview(true);
            }
            if (onConfirm_) {
                onConfirm_(std::move(arr), filesReplacedOrRenamed, warningStatus);
            }
            closeDialog();
        }

        void closeDialog() {
            if (anchorWaveform_) {
                anchorWaveform_->stopPreview(true);
            }
            if (stemService_) {
                stemService_->cancel();
            }
            if (auto* dw = findParentComponentOfClass<juce::DialogWindow>()) {
                dw->exitModalState(0);
            }
        }
    };

    SongArrangement initialArr;
    juce::String initialDir;
    if (isEditMode) {
        initialArr = pendingArrangements_[static_cast<size_t>(*editIndex)];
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

    auto formatSectionCopyLabel = [](const std::string& prefix, const std::vector<SongSection>& secs) -> std::string {
        int totalBars = 0;
        for (const auto& s : secs) totalBars += std::max(1, s.lengthBars);
        return prefix + " (" + std::to_string(secs.size()) +
               (secs.size() == 1 ? " section, " : " sections, ") +
               std::to_string(totalBars) + (totalBars == 1 ? " bar)" : " bars)");
    };

    std::vector<SectionCopySource> copySources;
    for (size_t i = 0; i < pendingArrangements_.size(); ++i) {
        if (isEditMode && static_cast<int>(i) == *editIndex) continue;
        const auto& arr = pendingArrangements_[i];
        if (arr.sections.empty()) continue;
        std::string arrName = arr.name.empty() ? "Main" : arr.name;
        copySources.push_back({
            formatSectionCopyLabel(arrName, arr.sections),
            arrName,
            true,
            arr.sections
        });
    }

    const int64_t curSongId = (currentSong_ && currentSong_->id.has_value()) ? *currentSong_->id : -1;
    for (const auto& otherSong : allSongs_) {
        if (otherSong.id.has_value() && *otherSong.id == curSongId) continue;
        std::string songTitle = otherSong.title.empty() ? "Untitled Song" : otherSong.title;
        for (const auto& arr : otherSong.arrangements) {
            if (arr.sections.empty()) continue;
            std::string arrName = arr.name.empty() ? "Main" : arr.name;
            std::string shortName = songTitle + " - " + arrName;
            copySources.push_back({
                formatSectionCopyLabel(shortName, arr.sections),
                shortName,
                false,
                arr.sections
            });
        }
    }

    const std::string songChordSheetPath = currentSong_.has_value() ? currentSong_->chordSheetPath : std::string{};

    juce::Component::SafePointer<LibraryView> safeView(this);
    auto* content = new ArrangementDialogContent(
        audioEngine_,
        isEditMode,
        initialArr,
        initialDir,
        std::move(copySources),
        songChordSheetPath,
        [safeView, editIndex, isEditMode](SongArrangement updatedArr, bool filesChanged, const juce::String& warningStatus) {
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
        });

    juce::DialogWindow::LaunchOptions options;
    options.dialogTitle = isEditMode ? "Edit Arrangement" : "Add Arrangement";
    options.content.setOwned(content);
    options.componentToCentreAround = getTopLevelComponent();
    options.dialogBackgroundColour = AppTheme::bgDark;
    options.escapeKeyTriggersCloseButton = true;
    options.useNativeTitleBar = true;
    options.resizable = false;
    options.launchAsync();
}

void LibraryView::rebuildTrackWidgets() {
    struct FileRowInfo {
        juce::String fileName;
        int numChannels = 0;
    };

    class TrackFileListComponent : public juce::Component {
    public:
        TrackFileListComponent(std::vector<FileRowInfo> rows, int rowHeight)
            : rows_(std::move(rows)), rowHeight_(rowHeight) {}

        void paint(juce::Graphics& g) override {
            g.fillAll(AppTheme::bgPanel);
            g.setColour(AppTheme::borderCol);
            g.drawRect(getLocalBounds(), 1);

            if (rows_.empty()) {
                g.setFont(juce::Font(12.0f, juce::Font::plain));
                g.setColour(AppTheme::textMuted);
                g.drawText("No audio files attached.", getLocalBounds().reduced(12, 8),
                           juce::Justification::topLeft, true);
                return;
            }

            const int badgeW = 64;
            const int badgeH = 18;
            for (size_t i = 0; i < rows_.size(); ++i) {
                int y = static_cast<int>(i) * rowHeight_;
                const auto& row = rows_[i];

                g.setFont(juce::Font(12.5f, juce::Font::plain));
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

                    g.setFont(juce::Font(10.5f, juce::Font::bold));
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
    };

    std::vector<FileRowInfo> rows;
    if (selectedArrangementIndex_ >= 0 &&
        selectedArrangementIndex_ < static_cast<int>(pendingArrangements_.size())) {
        auto& activeTracks = pendingArrangements_[static_cast<size_t>(selectedArrangementIndex_)].tracks;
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
    }

    int rowH = 28;
    int totalH = static_cast<int>(rows.size()) * rowH;
    tracksContainer_ = std::make_unique<TrackFileListComponent>(std::move(rows), rowH);
    int w = std::max(100, tracksViewport_.getWidth() - 16);
    tracksContainer_->setSize(w, std::max(totalH, 80));
    tracksViewport_.setViewedComponent(tracksContainer_.get(), false);
}

void LibraryView::saveCurrentSong(bool refreshTrackPanel, bool forceFallbackForEmptyFields) {
    Song s;
    const bool isNewSong = !(currentSong_ && currentSong_->id.has_value());
    const std::string previousTitle = currentSong_ ? currentSong_->title : "";

    std::string rawTitle = titleEditor_.getText().trim().toStdString();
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
            s.printSettings = persistedSong->printSettings;
        } else {
            s.clickAccent = currentSong_->clickAccent;
            s.clickEighths = currentSong_->clickEighths;
            s.clickSixteenths = currentSong_->clickSixteenths;
            s.clickEighthsGain = currentSong_->clickEighthsGain;
            s.clickSixteenthsGain = currentSong_->clickSixteenthsGain;
            s.chordSheetPath = currentSong_->chordSheetPath;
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

bool LibraryView::addCurrentSongToSetlist(int64_t setlistId) {
    flushPendingAutoSave();
    if (!currentSong_.has_value() || !currentSong_->id.has_value()) {
        return false;
    }

    auto loadedSet = db_.loadSetlist(setlistId);
    if (!loadedSet.has_value()) {
        return false;
    }

    SetlistEntry entry;
    entry.songId = *currentSong_->id;
    entry.orderIndex = static_cast<int>(loadedSet->entries.size());
    if (selectedArrangementIndex_ >= 0 &&
        selectedArrangementIndex_ < static_cast<int>(pendingArrangements_.size()) &&
        pendingArrangements_[static_cast<size_t>(selectedArrangementIndex_)].id.has_value()) {
        entry.arrangementId = pendingArrangements_[static_cast<size_t>(selectedArrangementIndex_)].id;
        entry.justClick = false;
    } else if (!currentSong_->arrangements.empty() && currentSong_->arrangements[0].id.has_value()) {
        entry.arrangementId = currentSong_->arrangements[0].id;
        entry.justClick = false;
    } else {
        entry.justClick = true;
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

void LibraryView::handleAddToSetClick() {
    flushPendingAutoSave();
    if (!currentSong_.has_value() || !currentSong_->id.has_value()) {
        return;
    }

    auto setlists = db_.listSetlists();
    juce::PopupMenu menu;
    constexpr int kNewSetItemId = 999999;

    if (setlists.empty()) {
        menu.addItem(kNewSetItemId, "Create New Setlist & Add");
    } else {
        menu.addSectionHeader("Add \"" + juce::String(currentSong_->title) + "\" to set:");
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

    juce::Component::SafePointer<LibraryView> safeThis(this);
    menu.showMenuAsync(
        juce::PopupMenu::Options().withTargetComponent(&addToSetButton_),
        [safeThis, setlists = std::move(setlists)](int chosenId) {
            if (safeThis == nullptr || chosenId <= 0) return;
            if (chosenId == kNewSetItemId) {
                Setlist s;
                s.name = "New Setlist";
                Setlist saved = safeThis->db_.saveSetlist(s);
                if (saved.id.has_value()) {
                    safeThis->addCurrentSongToSetlist(*saved.id);
                }
                return;
            }
            const size_t idx = static_cast<size_t>(chosenId - 1);
            if (idx < setlists.size() && setlists[idx].id.has_value()) {
                safeThis->addCurrentSongToSetlist(*setlists[idx].id);
            }
        });
}

void LibraryView::updateChordSheetControls() {
    const std::string path = currentSong_.has_value() ? currentSong_->chordSheetPath : std::string{};
    const bool hasChart = !path.empty();
    viewChordSheetButton_.setEnabled(hasChart);
    removeChordSheetButton_.setEnabled(hasChart);

    if (hasChart) {
        editChordSheetButton_.setButtonText("Edit Chart");
        editChordSheetButton_.setTooltip("Edit this chord sheet with live formatted preview");
        editChordSheetButton_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel.brighter(0.12f));

        const std::string displayName = ChordProService::getDisplayFileName(path);
        const std::string resolved = ChordProService::resolveChordSheetPath(path);
        std::error_code ec;
        const bool existsOnDisk = !resolved.empty() && std::filesystem::exists(resolved, ec);
        if (existsOnDisk) {
            chordSheetStatusLabel_.setText(juce::String::fromUTF8(displayName.c_str()),
                                           juce::dontSendNotification);
            chordSheetStatusLabel_.setColour(juce::Label::textColourId, AppTheme::accentGreen.brighter(0.2f));
        } else {
            chordSheetStatusLabel_.setText(juce::String::fromUTF8(displayName.c_str()) + " (missing file)",
                                           juce::dontSendNotification);
            chordSheetStatusLabel_.setColour(juce::Label::textColourId, AppTheme::warningAmber);
        }
    } else {
        editChordSheetButton_.setButtonText("New Chart");
        editChordSheetButton_.setTooltip("Create a new ChordPro chart manually with live preview");
        editChordSheetButton_.setColour(juce::TextButton::buttonColourId, AppTheme::accentGreen.darker(0.25f));

        chordSheetStatusLabel_.setText("None attached", juce::dontSendNotification);
        chordSheetStatusLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
    }
}

std::string LibraryView::getCurrentChordSheetPath() const {
    return currentSong_.has_value() ? currentSong_->chordSheetPath : std::string{};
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

bool LibraryView::importChordSheetFromFile(const std::string& filePath, std::string* errorOut) {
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

    std::string importErr;
    auto storedRelPath = ChordProService::importChordSheetForSong(
        *currentSong_->id, currentSong_->title, srcPath, &importErr);
    if (!storedRelPath.has_value()) {
        if (errorOut) *errorOut = importErr;
        return false;
    }

    db_.updateSongChordSheetPath(*currentSong_->id, *storedRelPath);
    currentSong_->chordSheetPath = *storedRelPath;
    updateChordSheetControls();
    refreshSongList();
    setAutoSaveStatus(converted.wasConverted ? "Converted & imported chord sheet" : "Chord sheet imported",
                      AppTheme::accentGreen.withAlpha(0.9f));
    return true;
}

bool LibraryView::saveManualChordSheetText(const std::string& rawText, std::string* errorOut) {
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

    std::string saveErr;
    auto storedRelPath = ChordProService::saveChordSheetTextForSong(
        *currentSong_->id, currentSong_->title, rawText, currentSong_->chordSheetPath, &saveErr);
    if (!storedRelPath.has_value()) {
        if (errorOut) *errorOut = saveErr;
        return false;
    }

    db_.updateSongChordSheetPath(*currentSong_->id, *storedRelPath);
    currentSong_->chordSheetPath = *storedRelPath;
    updateChordSheetControls();
    refreshSongList();
    setAutoSaveStatus("Chord sheet saved", AppTheme::accentGreen.withAlpha(0.9f));
    return true;
}

bool LibraryView::removeCurrentChordSheet() {
    if (!currentSong_.has_value() || !currentSong_->id.has_value() || currentSong_->chordSheetPath.empty()) {
        return false;
    }
    const int64_t songId = *currentSong_->id;
    chordSheetWindow_.reset();
    ChordProService::removeSongChordSheet(songId);
    db_.updateSongChordSheetPath(songId, "");
    currentSong_->chordSheetPath.clear();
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
        juce::PopupMenu::Options().withTargetComponent(&newSongButton_),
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

    Song saved = db_.saveSong(s);
    if (!saved.id.has_value()) {
        if (errorOut) *errorOut = "Could not create song in database.";
        return false;
    }

    std::string importErr;
    auto storedRelPath = ChordProService::importChordSheetForSong(
        *saved.id, saved.title, srcPath, &importErr);
    if (storedRelPath.has_value()) {
        db_.updateSongChordSheetPath(*saved.id, *storedRelPath);
        saved.chordSheetPath = *storedRelPath;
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

        Song saved = db_.saveSong(s);
        if (!saved.id.has_value()) continue;

        std::string saveErr;
        auto storedRelPath = ChordProService::saveChordSheetTextForSong(
            *saved.id, saved.title, cand.convertedChordProText, "", &saveErr);
        if (storedRelPath.has_value()) {
            db_.updateSongChordSheetPath(*saved.id, *storedRelPath);
            saved.chordSheetPath = *storedRelPath;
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

void LibraryView::handleImportChordSheet() {
    fileChooser_ = std::make_unique<juce::FileChooser>(
        "Import ChordPro Chord Sheet",
        juce::File::getSpecialLocation(juce::File::userHomeDirectory),
        "*.cho;*.chordpro;*.chopro;*.crd;*.pro;*.txt");

    juce::Component::SafePointer<LibraryView> safeThis(this);
    fileChooser_->launchAsync(
        juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [safeThis](const juce::FileChooser& chooser) {
            if (safeThis == nullptr) return;
            const auto chosen = chooser.getResult();
            if (!chosen.existsAsFile()) return;

            std::string err;
            if (!safeThis->importChordSheetFromFile(chosen.getFullPathName().toStdString(), &err)) {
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
    openChordSheetWindow(false);
}

void LibraryView::handleEditOrCreateChordSheet() {
    openChordSheetWindow(true);
}

void LibraryView::openChordSheetWindow(bool startInEditMode) {
    flushPendingAutoSave();

    const bool hasAttachedPath = currentSong_.has_value() && !currentSong_->chordSheetPath.empty();
    if (!hasAttachedPath && !startInEditMode) return;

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
        auto textOpt = ChordProService::readChordSheetText(currentSong_->chordSheetPath, &readErr);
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

    const juce::String windowTitle = "Chord Sheet - " +
        juce::String::fromUTF8((displayTitle.empty() ? "Untitled Song" : displayTitle).c_str());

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
    if (currentSong_.has_value()) {
        viewer->setSavedPrintSettings(currentSong_->printSettings);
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
    viewer->onSaveText = [safeThis, targetSongId](const std::string& newRawText, std::string* errOut) -> bool {
        if (safeThis == nullptr) return false;
        if (targetSongId.has_value()) {
            // Ensure we save to the same song that opened this chart
            if (!safeThis->currentSong_.has_value() || !safeThis->currentSong_->id.has_value() ||
                *safeThis->currentSong_->id != *targetSongId) {
                auto targetSong = safeThis->db_.loadSong(*targetSongId);
                if (!targetSong.has_value()) {
                    if (errOut) *errOut = "Song no longer exists in library.";
                    return false;
                }
                auto stored = ChordProService::saveChordSheetTextForSong(
                    *targetSong->id, targetSong->title, newRawText, targetSong->chordSheetPath, errOut);
                if (!stored.has_value()) return false;
                safeThis->db_.updateSongChordSheetPath(*targetSong->id, *stored);
                safeThis->refreshSongList();
                return true;
            }
        }
        return safeThis->saveManualChordSheetText(newRawText, errOut);
    };
    viewer->onReplaceClicked = [safeThis]() {
        if (safeThis != nullptr) safeThis->handleImportChordSheet();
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
    if (!currentSong_.has_value() || !currentSong_->id.has_value() || currentSong_->chordSheetPath.empty()) {
        return;
    }

    const int64_t songId = *currentSong_->id;
    const std::string fileName = ChordProService::getDisplayFileName(currentSong_->chordSheetPath);
    juce::Component::SafePointer<LibraryView> safeThis(this);
    juce::AlertWindow::showOkCancelBox(
        juce::MessageBoxIconType::WarningIcon,
        "Remove Chord Sheet",
        "Remove \"" + juce::String::fromUTF8(fileName.c_str()) + "\" from this song?\n\n"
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

    // Divider line between song list and editor
    g.setColour(AppTheme::borderCol.interpolatedWith(AppTheme::tabLibraryAccent, 0.22f));
    g.drawVerticalLine(320, 0.0f, static_cast<float>(getHeight()));
}

void LibraryView::resized() {
    auto area = getLocalBounds().reduced(16);

    // Left column: Search bar + Songs list
    auto leftCol = area.removeFromLeft(290);
    auto searchRow = leftCol.removeFromTop(28);
    if (searchClearButton_.isVisible()) {
        searchClearButton_.setBounds(searchRow.removeFromRight(26));
        searchRow.removeFromRight(4);
    }
    searchEditor_.setBounds(searchRow);
    leftCol.removeFromTop(8);

    auto leftButtons = leftCol.removeFromBottom(36);
    newSongButton_.setBounds(leftButtons.removeFromLeft(140));
    deleteSongButton_.setBounds(leftButtons.removeFromRight(120));

    leftCol.removeFromBottom(12);
    songListBox_.setBounds(leftCol);

    area.removeFromLeft(24);

    // Right column: Editor
    auto rightCol = area;
    auto headerRow = rightCol.removeFromTop(28);
    addToSetButton_.setBounds(headerRow.removeFromRight(106));
    headerRow.removeFromRight(8);
    autoSaveStatusLabel_.setBounds(headerRow.removeFromRight(140));
    headerRow.removeFromRight(8);
    headerLabel_.setBounds(headerRow);
    rightCol.removeFromTop(12);

    int rowH = 26;
    int gap = 8;

    auto row1 = rightCol.removeFromTop(rowH);
    titleLabel_.setBounds(row1.removeFromLeft(100));
    titleEditor_.setBounds(row1);

    rightCol.removeFromTop(gap);
    auto row2 = rightCol.removeFromTop(rowH);
    artistLabel_.setBounds(row2.removeFromLeft(100));
    artistEditor_.setBounds(row2);

    rightCol.removeFromTop(gap);
    auto row3 = rightCol.removeFromTop(rowH);
    tempoLabel_.setBounds(row3.removeFromLeft(100));
    tempoEditor_.setBounds(row3.removeFromLeft(64));
    row3.removeFromLeft(4);
    tempoTapButton_.setBounds(row3.removeFromLeft(42));

    row3.removeFromLeft(14);
    keyLabel_.setBounds(row3.removeFromLeft(38));
    keyBox_.setBounds(row3.removeFromLeft(76));

    row3.removeFromLeft(14);
    timeSigLabel_.setBounds(row3.removeFromLeft(106));
    timeSigBox_.setBounds(row3.removeFromLeft(76));

    rightCol.removeFromTop(gap);
    auto row4 = rightCol.removeFromTop(54);
    notesLabel_.setBounds(row4.removeFromLeft(100));
    notesEditor_.setBounds(row4);

    rightCol.removeFromTop(gap);
    auto chordRow = rightCol.removeFromTop(28);
    chordSheetLabel_.setBounds(chordRow.removeFromLeft(100));
    removeChordSheetButton_.setBounds(chordRow.removeFromRight(68));
    chordRow.removeFromRight(6);
    importChordSheetButton_.setBounds(chordRow.removeFromRight(76));
    chordRow.removeFromRight(6);
    editChordSheetButton_.setBounds(chordRow.removeFromRight(84));
    chordRow.removeFromRight(6);
    viewChordSheetButton_.setBounds(chordRow.removeFromRight(82));
    chordRow.removeFromRight(8);
    chordSheetStatusLabel_.setBounds(chordRow);

    rightCol.removeFromTop(12);
    auto attachRow1 = rightCol.removeFromTop(28);
    attachmentHeader_.setBounds(attachRow1.removeFromLeft(110));
    arrangementPicker_.setBounds(attachRow1);

    rightCol.removeFromTop(6);
    auto attachRow2 = rightCol.removeFromTop(28);
    attachFolderButton_.setBounds(attachRow2.removeFromLeft(136));
    attachRow2.removeFromLeft(6);
    editArrangementButton_.setBounds(attachRow2.removeFromLeft(136));
    attachRow2.removeFromLeft(6);
    removeArrangementButton_.setBounds(attachRow2.removeFromLeft(84));

    rightCol.removeFromTop(4);
    attachmentStatusLabel_.setBounds(rightCol.removeFromTop(20));

    if (attachmentWarningBox_.isVisible()) {
        rightCol.removeFromTop(4);
        attachmentWarningBox_.setBounds(rightCol.removeFromTop(84));
    }

    rightCol.removeFromTop(8);
    tracksViewport_.setBounds(rightCol);
    if (tracksContainer_) {
        tracksContainer_->setSize(tracksViewport_.getWidth() - 20, tracksContainer_->getHeight());
    }
}

} // namespace tracks
