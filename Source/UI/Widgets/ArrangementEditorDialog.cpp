#include "ArrangementEditorDialog.h"
#include "AnchorWaveformComponent.h"
#include "../../Audio/BpmDetector.h"
#include "../../Audio/MidiTempoImporter.h"
#include "../../Audio/SectionJumpUtils.h"
#include "../../Audio/TapTempoUtils.h"
#include "../../Common/AppTheme.h"
#include "../../Models/AvailableSections.h"
#include "../../Models/ChordProParser.h"
#include "../../Services/AudioAttachmentService.h"
#include "../../Services/ChordProService.h"
#include "../../Services/MidiOutputService.h"
#include "../../Services/YouTubeStemService.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <iomanip>
#include <sstream>

namespace tracks {

namespace {

class ArrangementDialogContent : public juce::Component {
public:
    ArrangementDialogContent(AudioEngine& audioEngine,
                             bool editMode,
                             const SongArrangement& initialArr,
                             const juce::String& initialDir,
                             std::vector<ArrangementSectionCopySource> copySources,
                             std::string songChordSheetPath,
                             std::function<void(SongArrangement, bool, const juce::String&)> onConfirm)
        : audioEngine_(audioEngine),
          isEditMode_(editMode),
          originalArr_(initialArr),
          initialDir_(initialDir),
          copySources_(std::move(copySources)),
          songChordSheetPath_(std::move(songChordSheetPath)),
          sections_(!initialArr.sections.empty()
                        ? initialArr.sections
                        : (!initialArr.chordFlow.empty()
                               ? ChordProParser::buildGuidedSectionsFromFlow(initialArr.chordFlow, 8)
                               : std::vector<SongSection>{})),
          tempoPoints_(initialArr.tempoPoints),
          audioAnchorSeconds_(std::max(0.0, initialArr.audioAnchorSeconds)),
          audioAnchorBar_(std::max(1, initialArr.audioAnchorBar)),
          onConfirm_(std::move(onConfirm)) {
        sortAndReindexTempoPoints();
        auto setupLbl = [this](juce::Label& l) {
            l.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::bold)));
            l.setColour(juce::Label::textColourId, AppTheme::textLight);
            addAndMakeVisible(l);
        };

        setupLbl(nameLabel_);
        nameEditor_.setJustification(juce::Justification::centredLeft);
        nameEditor_.setText(initialArr.name, false);
        nameEditor_.setTextToShowWhenEmpty("e.g. Full Band, Acoustic Click, Quiet Ending...", AppTheme::textMuted.withAlpha(0.6f));
        addAndMakeVisible(nameEditor_);

        setupLbl(dirLabel_);
        dirEditor_.setJustification(juce::Justification::centredLeft);
        dirEditor_.setText("", false);
        dirEditor_.setTextToShowWhenEmpty(
            (editMode && !initialArr.tracks.empty())
                ? "Leave blank to keep current tracks, or browse to replace..."
                : (!initialArr.tracks.empty()
                       ? "Leave blank to copy existing tracks, or browse to replace..."
                       : "Optional - leave blank for click/guide-only arrangement..."),
            AppTheme::textMuted.withAlpha(0.6f));
        dirEditor_.onTextChange = [this]() {
            const bool empty = dirEditor_.getText().trim().isEmpty();
            if (empty) {
                pendingImportedTracks_.clear();
                restoreDefaultTrackStatusAndWaveform();
            } else {
                tracksCleared_ = false;
            }
            clearDirButton_.setEnabled(!empty);
            refreshTracksPanel();
            confirmButton_.setEnabled(true);
        };
        addAndMakeVisible(dirEditor_);

        browseButton_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel);
        browseButton_.onClick = [this]() { openFolderChooser(); };
        addAndMakeVisible(browseButton_);

        clearDirButton_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel);
        clearDirButton_.setTooltip("Clear the selected import folder path (does not remove attached tracks)");
        clearDirButton_.setEnabled(false);
        clearDirButton_.onClick = [this]() {
            dirEditor_.setText("", false);
            clearDirButton_.setEnabled(false);
            pendingImportedTracks_.clear();
            bpmJobGen_.fetch_add(1, std::memory_order_relaxed);
            detectedBpm_.reset();
            applyDetectedBpmButton_.setVisible(false);
            confirmButton_.setEnabled(true);
            restoreDefaultTrackStatusAndWaveform();
            refreshTracksPanel();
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
            selectOrAddTimeSignature(timeSigBox_, initialArr.timeSignature);
        } else {
            timeSigBox_.setSelectedId(1, juce::dontSendNotification);
        }
        timeSigBox_.onChange = [this]() {
            updateSummary();
            syncAnchorWaveformMusicalContext();
        };
        addAndMakeVisible(timeSigBox_);

        currentTracksHeaderLabel_.setFont(juce::Font(juce::FontOptions(11.0f, juce::Font::bold)));
        currentTracksHeaderLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
        currentTracksHeaderLabel_.setJustificationType(juce::Justification::centredLeft);
        addChildComponent(currentTracksHeaderLabel_);

        currentTracksBox_.setMultiLine(true, true);
        currentTracksBox_.setReadOnly(true);
        currentTracksBox_.setScrollbarsShown(true);
        currentTracksBox_.setCaretVisible(false);
        currentTracksBox_.setFont(juce::Font(juce::FontOptions(11.5f, juce::Font::plain)));
        currentTracksBox_.setColour(juce::TextEditor::backgroundColourId, AppTheme::bgInput);
        currentTracksBox_.setColour(juce::TextEditor::outlineColourId, AppTheme::borderCol);
        currentTracksBox_.setColour(juce::TextEditor::focusedOutlineColourId, AppTheme::borderCol);
        addChildComponent(currentTracksBox_);

        removeCurrentTracksButton_.setWantsKeyboardFocus(false);
        removeCurrentTracksButton_.onClick = [this]() {
            if (originalArr_.tracks.empty()) return;
            if (!tracksCleared_) {
                tracksCleared_ = true;
                dirEditor_.setText("", false);
                clearDirButton_.setEnabled(false);
                pendingImportedTracks_.clear();
                bpmJobGen_.fetch_add(1, std::memory_order_relaxed);
                detectedBpm_.reset();
                applyDetectedBpmButton_.setVisible(false);
                syncAnchorWaveformAudioFiles({});
                restoreDefaultTrackStatusAndWaveform();
            } else {
                tracksCleared_ = false;
                restoreDefaultTrackStatusAndWaveform();
            }
            confirmButton_.setEnabled(true);
            refreshTracksPanel();
        };
        addChildComponent(removeCurrentTracksButton_);

        statusBox_.setMultiLine(true, true);
        statusBox_.setReadOnly(true);
        statusBox_.setScrollbarsShown(true);
        statusBox_.setCaretVisible(false);
        statusBox_.setFont(juce::Font(juce::FontOptions(11.5f, juce::Font::plain)));
        addAndMakeVisible(statusBox_);
        restoreDefaultTrackStatusAndWaveform();

        // Tab buttons: Sections | Tempo Map | Beat Grid
        sectionsTabButton_.onClick = [this]() { setActiveTab(0); };
        addAndMakeVisible(sectionsTabButton_);

        tempoTabButton_.onClick = [this]() { setActiveTab(1); };
        addAndMakeVisible(tempoTabButton_);

        anchorTabButton_.onClick = [this]() { setActiveTab(2); };
        addAndMakeVisible(anchorTabButton_);

        summaryLabel_.setFont(juce::Font(juce::FontOptions(11.5f, juce::Font::bold)));
        summaryLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
        summaryLabel_.setJustificationType(juce::Justification::centredRight);
        addAndMakeVisible(summaryLabel_);

        auto setupColHdr = [this](juce::Label& l, juce::Justification just) {
            l.setFont(juce::Font(juce::FontOptions(11.0f, juce::Font::bold)));
            l.setColour(juce::Label::textColourId, AppTheme::textMuted);
            l.setJustificationType(just);
            addAndMakeVisible(l);
        };
        setupColHdr(colNumLabel_, juce::Justification::centredLeft);
        setupColHdr(colNameLabel_, juce::Justification::centredLeft);
        setupColHdr(colDirectionLabel_, juce::Justification::centredLeft);
        setupColHdr(colMidiLabel_, juce::Justification::centred);
        setupColHdr(colClickLabel_, juce::Justification::centred);
        setupColHdr(colBarsLabel_, juce::Justification::centredRight);

        setupColHdr(tempoColNumLabel_, juce::Justification::centredLeft);
        setupColHdr(tempoColPosLabel_, juce::Justification::centredLeft);
        setupColHdr(tempoColBpmLabel_, juce::Justification::centredLeft);
        setupColHdr(tempoColMeterLabel_, juce::Justification::centredLeft);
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

        anchorHintLabel_.setFont(juce::Font(juce::FontOptions(10.5f, juce::Font::italic)));
        anchorHintLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted.withAlpha(0.85f));
        anchorHintLabel_.setJustificationType(juce::Justification::centredLeft);
        addAndMakeVisible(anchorHintLabel_);

        sectionErrorLabel_.setFont(juce::Font(juce::FontOptions(11.0f, juce::Font::plain)));
        sectionErrorLabel_.setColour(juce::Label::textColourId, AppTheme::dangerRed);
        addAndMakeVisible(sectionErrorLabel_);

        tempoStatusLabel_.setFont(juce::Font(juce::FontOptions(11.0f, juce::Font::plain)));
        tempoStatusLabel_.setColour(juce::Label::textColourId, AppTheme::dangerRed);
        addAndMakeVisible(tempoStatusLabel_);

        copyFromLabel_.setFont(juce::Font(juce::FontOptions(11.5f, juce::Font::bold)));
        copyFromLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
        copyFromLabel_.setJustificationType(juce::Justification::centredLeft);
        addAndMakeVisible(copyFromLabel_);

        copySectionsButton_.setColour(juce::TextButton::buttonColourId, AppTheme::primaryBlue.withAlpha(0.85f));
        const bool hasCopySources = std::any_of(
            copySources_.begin(), copySources_.end(),
            [](const ArrangementSectionCopySource& src) { return !src.sections.empty(); });
        copySectionsButton_.setEnabled(hasCopySources);
        copySectionsButton_.setTooltip(hasCopySources
                                           ? "Copy sections from another arrangement"
                                           : "No other arrangements with sections to copy from");
        copySectionsButton_.onClick = [this]() { openCopySectionsMenu(); };
        addAndMakeVisible(copySectionsButton_);

        const bool hasChordSheet = !songChordSheetPath_.empty();
        importChordProButton_.setButtonText("ChordPro");
        importChordProButton_.setColour(juce::TextButton::buttonColourId, AppTheme::tabLiveAccent.darker(0.25f));
        importChordProButton_.setEnabled(hasChordSheet);
        importChordProButton_.setTooltip(hasChordSheet
                                             ? "Copy suggested track sections from this song's attached ChordPro chart"
                                             : "No ChordPro chart attached to this song");
        importChordProButton_.onClick = [this]() { handleImportSectionsFromChordPro(); };
        addAndMakeVisible(importChordProButton_);

        sectionHintLabel_.setFont(juce::Font(juce::FontOptions(11.0f, juce::Font::italic)));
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
            syncAnchorWaveformMusicalContext();
        };
        addAndMakeVisible(removeTempoButton_);

        clearTempoButton_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel);
        clearTempoButton_.onClick = [this]() {
            cancelTempoInlineEdit(false);
            tempoPoints_.clear();
            selectedTempoRow_ = -1;
            tempoStatusLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
            tempoStatusLabel_.setText("Cleared tempo & meter changes (using base tempo & time signature).", juce::dontSendNotification);
            refreshTempoRowsLayout(false);
            updateSummary();
            syncAnchorWaveformMusicalContext();
        };
        addAndMakeVisible(clearTempoButton_);

        tempoHintLabel_.setFont(juce::Font(juce::FontOptions(11.0f, juce::Font::italic)));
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
        refreshTracksPanel();
        updateSummary();
        setSize(810, 690);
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
        if (editingRow_ >= 0) {
            commitActiveEditIfValid();
            refreshRowsLayout(false);
        }
    }

    void resized() override {
        auto area = getLocalBounds().reduced(16);

        auto row0 = area.removeFromTop(28);
        nameLabel_.setBounds(row0.removeFromLeft(96));
        nameEditor_.setBounds(row0);

        area.removeFromTop(8);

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
        if (currentTracksBox_.isVisible()) {
            currentTracksHeaderLabel_.setBounds(area.removeFromTop(16));
            area.removeFromTop(2);
            auto tracksRow = area.removeFromTop(46);
            if (removeCurrentTracksButton_.isVisible()) {
                auto btnCol = tracksRow.removeFromRight(156);
                tracksRow.removeFromRight(8);
                removeCurrentTracksButton_.setBounds(btnCol.withSizeKeepingCentre(156, 28));
            }
            currentTracksBox_.setBounds(tracksRow);
            area.removeFromTop(6);
        }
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

        // Tabs row + right-aligned summary
        auto tabRow = area.removeFromTop(26);
        sectionsTabButton_.setBounds(tabRow.removeFromLeft(134));
        tabRow.removeFromLeft(5);
        tempoTabButton_.setBounds(tabRow.removeFromLeft(144));
        tabRow.removeFromLeft(5);
        anchorTabButton_.setBounds(tabRow.removeFromLeft(128));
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
                auto barsHdrArea = secCols.removeFromRight(172);
                colBarsLabel_.setBounds(barsHdrArea.withTrimmedRight(10));
                colClickLabel_.setBounds(secCols.removeFromRight(68));
                colMidiLabel_.setBounds(secCols.removeFromRight(58));
                const int splitGap = 6;
                const int halfW = std::max(60, (secCols.getWidth() - splitGap) / 2);
                colNameLabel_.setBounds(secCols.removeFromLeft(halfW));
                secCols.removeFromLeft(splitGap);
                colDirectionLabel_.setBounds(secCols);
            }
            {
                auto tpCols = colRow;
                tempoColNumLabel_.setBounds(tpCols.removeFromLeft(34));
                tempoColPosLabel_.setBounds(tpCols.removeFromLeft(134));
                tempoColBpmLabel_.setBounds(tpCols.removeFromLeft(102));
                tempoColMeterLabel_.setBounds(tpCols.removeFromLeft(72));
                tempoColTransLabel_.setBounds(tpCols.withTrimmedRight(10));
            }

            area.removeFromTop(4);

            // Per-tab toolbar row
            auto editRow = area.removeFromBottom(26);
            {
                auto secTools = editRow;
                copyFromLabel_.setBounds(secTools.removeFromLeft(68));
                secTools.removeFromLeft(6);
                copySectionsButton_.setBounds(secTools.removeFromLeft(132));
                secTools.removeFromLeft(6);
                importChordProButton_.setBounds(secTools.removeFromLeft(84));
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
                g.setFont(juce::Font(juce::FontOptions(11.5f, juce::Font::italic)));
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

            g.setFont(juce::Font(juce::FontOptions(12.0f, isHighlighted ? juce::Font::bold : juce::Font::plain)));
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
                    owner_.cancelNewRowDraft();
                    return true;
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

            directionEditor_.setJustification(juce::Justification::centredLeft);
            directionEditor_.setTextToShowWhenEmpty("Direction (optional)...", AppTheme::textMuted.withAlpha(0.55f));
            directionEditor_.setTooltip("Optional spoken direction announced after section name (e.g. 'drop down' -> 'Chorus, drop down')");
            directionEditor_.onTextChange = [this]() {
                owner_.onInlineDirectionChanged();
            };
            directionEditor_.onReturnKey = [this]() {
                owner_.submitInlineRow();
            };
            directionEditor_.onEscapeKey = [this]() {
                if (owner_.editingRow_ >= 0) {
                    owner_.cancelInlineEdit(true);
                } else {
                    owner_.cancelNewRowDraft();
                }
            };
            addAndMakeVisible(directionEditor_);

            barsEditor_.setJustification(juce::Justification::centred);
            barsEditor_.setInputRestrictions(4, "0123456789");
            barsEditor_.setText("4", false);
            barsEditor_.onTextChange = [this]() {
                owner_.onInlineBarsChanged();
            };
            barsEditor_.onReturnKey = [this]() {
                owner_.submitInlineRow();
            };
            barsEditor_.onEscapeKey = [this]() {
                if (owner_.editingRow_ >= 0) {
                    owner_.cancelInlineEdit(true);
                } else {
                    owner_.cancelNewRowDraft();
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

            barsUnitLabel_.setFont(juce::Font(juce::FontOptions(11.0f, juce::Font::plain)));
            barsUnitLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
            barsUnitLabel_.setJustificationType(juce::Justification::centredLeft);
            addAndMakeVisible(barsUnitLabel_);

            addBtn_.setColour(juce::TextButton::buttonColourId, AppTheme::primaryBlue);
            addBtn_.onClick = [this]() {
                owner_.submitInlineRow();
            };
            addAndMakeVisible(addBtn_);

            cancelNewBtn_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel);
            cancelNewBtn_.setTooltip("Clear and cancel adding a new section");
            cancelNewBtn_.setWantsKeyboardFocus(false);
            cancelNewBtn_.onClick = [this]() {
                owner_.cancelNewRowDraft();
            };
            addAndMakeVisible(cancelNewBtn_);

            duplicateBtn_.setColour(juce::TextButton::buttonColourId, AppTheme::tabLiveAccent.darker(0.20f));
            duplicateBtn_.setColour(juce::TextButton::textColourOffId, juce::Colours::white);
            duplicateBtn_.setTooltip("Duplicate this section directly below");
            duplicateBtn_.setWantsKeyboardFocus(false);
            duplicateBtn_.onClick = [this]() {
                owner_.duplicateEditingSection();
            };
            addChildComponent(duplicateBtn_);

            deleteBtn_.setColour(juce::TextButton::buttonColourId, AppTheme::dangerRed);
            deleteBtn_.setColour(juce::TextButton::textColourOffId, juce::Colours::white);
            deleteBtn_.setTooltip("Delete this section");
            deleteBtn_.setWantsKeyboardFocus(false);
            deleteBtn_.onClick = [this]() {
                owner_.deleteEditingSection();
            };
            addChildComponent(deleteBtn_);

            clickSubBox_.addItem("Keep", 1);
            clickSubBox_.addItem("Quarter", 2);
            clickSubBox_.addItem("+8ths", 3);
            clickSubBox_.addItem("+16ths", 4);
            clickSubBox_.addItem("+8 & 16", 5);
            clickSubBox_.setSelectedId(1, juce::dontSendNotification);
            clickSubBox_.setWantsKeyboardFocus(false);
            clickSubBox_.setTooltip("Click subdivision from this section onward (Keep carries forward from previous section; first section uses song's 8ths/16ths checkboxes)");
            clickSubBox_.onChange = [this]() {
                owner_.onInlineClickSubChanged();
            };
            addAndMakeVisible(clickSubBox_);

            midiCueBtn_.setWantsKeyboardFocus(false);
            midiCueBtn_.onClick = [this]() { openMidiCuePopover(); };
            addAndMakeVisible(midiCueBtn_);
            updateMidiCueButtonVisual();
        }

        std::string getFilterText() const { return filterEditor_.getText().trim().toStdString(); }
        void setFilterText(const std::string& text) { filterEditor_.setText(text, false); }
        std::string getDirectionText() const { return directionEditor_.getText().trim().toStdString(); }
        void setDirectionText(const std::string& text) { directionEditor_.setText(text, false); }
        std::string getMidiCueSerialized() const { return currentMidiCue_.serialize(); }
        void setMidiCueSerialized(const std::string& raw) {
            currentMidiCue_ = SectionMidiCue::parse(raw);
            updateMidiCueButtonVisual();
        }
        void updateMidiCueButtonVisual() {
            if (currentMidiCue_.isValid()) {
                midiCueBtn_.setButtonText(currentMidiCue_.shortBadge());
                midiCueBtn_.setColour(juce::TextButton::buttonColourId, AppTheme::tabLiveAccent.darker(0.12f));
                midiCueBtn_.setColour(juce::TextButton::textColourOffId, juce::Colours::white);
                midiCueBtn_.setTooltip("MIDI Cue on Beat 1: " + currentMidiCue_.displayLabel() + " (click to edit)");
            } else {
                midiCueBtn_.setButtonText("MIDI");
                midiCueBtn_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel);
                midiCueBtn_.setColour(juce::TextButton::textColourOffId, AppTheme::textMuted);
                midiCueBtn_.setTooltip("Optional outgoing MIDI cue (PC / CC / Note) fired on Beat 1 of this section");
            }
        }
        void openMidiCuePopover() {
            class MidiCuePopover : public juce::Component {
            public:
                MidiCuePopover(SectionMidiCue initial,
                               MidiOutputService* midiOut,
                               std::function<void(SectionMidiCue)> onChanged)
                    : cue_(initial), midiOut_(midiOut), onChanged_(std::move(onChanged)) {
                    auto setupLbl = [this](juce::Label& l) {
                        l.setFont(juce::Font(juce::FontOptions(11.5f, juce::Font::bold)));
                        l.setColour(juce::Label::textColourId, AppTheme::textMuted);
                        addAndMakeVisible(l);
                    };
                    titleLabel_.setFont(juce::Font(juce::FontOptions(12.5f, juce::Font::bold)));
                    titleLabel_.setColour(juce::Label::textColourId, AppTheme::tabLiveAccent.brighter(0.30f));
                    addAndMakeVisible(titleLabel_);

                    setupLbl(typeLabel_);
                    typeBox_.addItem("None", 1);
                    typeBox_.addItem("Program Change (PC)", 2);
                    typeBox_.addItem("Control Change (CC)", 3);
                    typeBox_.addItem("Note On/Off", 4);
                    typeBox_.setSelectedId(static_cast<int>(cue_.type) + 1, juce::dontSendNotification);
                    typeBox_.onChange = [this]() { emitFromControls(); };
                    addAndMakeVisible(typeBox_);

                    setupLbl(chLabel_);
                    for (int ch = 1; ch <= 16; ++ch) chBox_.addItem("Ch " + juce::String(ch), ch);
                    chBox_.setSelectedId(std::clamp(cue_.channel, 1, 16), juce::dontSendNotification);
                    chBox_.onChange = [this]() { emitFromControls(); };
                    addAndMakeVisible(chBox_);

                    setupLbl(d1Label_);
                    d1Editor_.setInputRestrictions(3, "0123456789");
                    d1Editor_.setJustification(juce::Justification::centred);
                    d1Editor_.setText(juce::String(std::clamp(cue_.data1, 0, 127)), false);
                    d1Editor_.onTextChange = [this]() { emitFromControls(); };
                    addAndMakeVisible(d1Editor_);

                    setupLbl(d2Label_);
                    d2Editor_.setInputRestrictions(3, "0123456789");
                    d2Editor_.setJustification(juce::Justification::centred);
                    d2Editor_.setText(juce::String(std::clamp(cue_.data2, 0, 127)), false);
                    d2Editor_.onTextChange = [this]() { emitFromControls(); };
                    addAndMakeVisible(d2Editor_);

                    testBtn_.setColour(juce::TextButton::buttonColourId, AppTheme::primaryBlue);
                    testBtn_.onClick = [this]() {
                        if (midiOut_ && cue_.isValid()) {
                            midiOut_->sendSectionCueNow(cue_);
                        }
                    };
                    addAndMakeVisible(testBtn_);

                    clearBtn_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel);
                    clearBtn_.onClick = [this]() {
                        typeBox_.setSelectedId(1, juce::sendNotificationSync);
                    };
                    addAndMakeVisible(clearBtn_);

                    refreshControlState();
                    setSize(286, 178);
                }

                void resized() override {
                    auto area = getLocalBounds().reduced(12, 10);
                    titleLabel_.setBounds(area.removeFromTop(20));
                    area.removeFromTop(6);

                    auto r1 = area.removeFromTop(26);
                    typeLabel_.setBounds(r1.removeFromLeft(68));
                    typeBox_.setBounds(r1);
                    area.removeFromTop(6);

                    auto r2 = area.removeFromTop(26);
                    chLabel_.setBounds(r2.removeFromLeft(68));
                    chBox_.setBounds(r2.removeFromLeft(78));
                    r2.removeFromLeft(8);
                    d1Label_.setBounds(r2.removeFromLeft(56));
                    d1Editor_.setBounds(r2);
                    area.removeFromTop(6);

                    auto r3 = area.removeFromTop(26);
                    d2Label_.setBounds(r3.removeFromLeft(68));
                    d2Editor_.setBounds(r3.removeFromLeft(64));
                    area.removeFromTop(10);

                    auto btnRow = area.removeFromTop(26);
                    clearBtn_.setBounds(btnRow.removeFromRight(66));
                    btnRow.removeFromRight(6);
                    testBtn_.setBounds(btnRow.removeFromRight(72));
                }

            private:
                void refreshControlState() {
                    const bool hasCue = cue_.isValid();
                    const bool needsD2 = (cue_.type == MidiCueType::ControlChange || cue_.type == MidiCueType::NoteOn);
                    chBox_.setEnabled(hasCue);
                    d1Editor_.setEnabled(hasCue);
                    d2Label_.setVisible(needsD2);
                    d2Editor_.setVisible(needsD2);
                    d2Editor_.setEnabled(needsD2);
                    if (cue_.type == MidiCueType::ProgramChange) {
                        d1Label_.setText("Program:", juce::dontSendNotification);
                    } else if (cue_.type == MidiCueType::ControlChange) {
                        d1Label_.setText("CC #:", juce::dontSendNotification);
                        d2Label_.setText("Value:", juce::dontSendNotification);
                    } else if (cue_.type == MidiCueType::NoteOn) {
                        d1Label_.setText("Note #:", juce::dontSendNotification);
                        d2Label_.setText("Velocity:", juce::dontSendNotification);
                    } else {
                        d1Label_.setText("Number:", juce::dontSendNotification);
                    }
                    testBtn_.setEnabled(hasCue && midiOut_ != nullptr);
                    clearBtn_.setEnabled(hasCue);
                }

                void emitFromControls() {
                    const int tid = typeBox_.getSelectedId();
                    cue_.type = static_cast<MidiCueType>(std::clamp(tid - 1, 0, 3));
                    cue_.channel = std::clamp(chBox_.getSelectedId(), 1, 16);
                    cue_.data1 = std::clamp(d1Editor_.getText().trim().getIntValue(), 0, 127);
                    int v2 = std::clamp(d2Editor_.getText().trim().getIntValue(), 0, 127);
                    if (cue_.type == MidiCueType::NoteOn) v2 = std::max(1, v2);
                    cue_.data2 = v2;
                    refreshControlState();
                    if (onChanged_) onChanged_(cue_);
                }

                SectionMidiCue cue_;
                MidiOutputService* midiOut_ = nullptr;
                std::function<void(SectionMidiCue)> onChanged_;
                juce::Label titleLabel_{{}, "SECTION MIDI CUE (BEAT 1)"};
                juce::Label typeLabel_{{}, "Message:"};
                juce::ComboBox typeBox_;
                juce::Label chLabel_{{}, "Channel:"};
                juce::ComboBox chBox_;
                juce::Label d1Label_{{}, "Program:"};
                juce::TextEditor d1Editor_;
                juce::Label d2Label_{{}, "Value:"};
                juce::TextEditor d2Editor_;
                juce::TextButton testBtn_{"Test"};
                juce::TextButton clearBtn_{"Clear"};
            };

            juce::Component::SafePointer<RowsContainer> safeRows(this);
            auto pop = std::make_unique<MidiCuePopover>(
                currentMidiCue_,
                owner_.audioEngine_.getMidiOutputService(),
                [safeRows](SectionMidiCue updated) {
                    if (safeRows == nullptr) return;
                    safeRows->currentMidiCue_ = updated;
                    safeRows->updateMidiCueButtonVisual();
                    safeRows->owner_.onInlineMidiCueChanged();
                });
            juce::CallOutBox::launchAsynchronously(std::move(pop), midiCueBtn_.getScreenBounds(), nullptr);
        }
        int getBarsValue() const { return barsEditor_.getText().trim().getIntValue(); }
        void setBarsValue(int bars) { barsEditor_.setText(juce::String(std::max(1, bars)), false); }
        void getClickSubdivisionValues(int& outEighths, int& outSixteenths) const {
            switch (clickSubBox_.getSelectedId()) {
                case 2: outEighths = 0; outSixteenths = 0; break;
                case 3: outEighths = 1; outSixteenths = 0; break;
                case 4: outEighths = 0; outSixteenths = 1; break;
                case 5: outEighths = 1; outSixteenths = 1; break;
                default: outEighths = -1; outSixteenths = -1; break;
            }
        }
        void setClickSubdivisionValues(int clickEighths, int clickSixteenths) {
            int id = 1;
            if (clickEighths == 1 && clickSixteenths == 1) id = 5;
            else if (clickEighths == 1) id = 3;
            else if (clickSixteenths == 1) id = 4;
            else if (clickEighths == 0 || clickSixteenths == 0) id = 2;
            clickSubBox_.setSelectedId(id, juce::dontSendNotification);
        }
        void stepBars(int delta) {
            const int cur = getBarsValue();
            const int next = std::clamp((cur > 0 ? cur : 1) + delta, 1, 999);
            setBarsValue(next);
            owner_.onInlineBarsChanged();
        }

        void setEditModeVisual(bool isEditingExisting) {
            addBtn_.setVisible(!isEditingExisting);
            cancelNewBtn_.setVisible(!isEditingExisting);
            duplicateBtn_.setVisible(isEditingExisting);
            deleteBtn_.setVisible(isEditingExisting);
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

        void focusDirectionEditorAndSelectAll() {
            directionEditor_.grabKeyboardFocus();
            directionEditor_.selectAll();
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
                auto delBounds = row.removeFromRight(54);
                row.removeFromRight(4);
                auto dupBounds = row.removeFromRight(68);
                addBtn_.setVisible(false);
                cancelNewBtn_.setVisible(false);
                duplicateBtn_.setVisible(true);
                deleteBtn_.setVisible(true);
                duplicateBtn_.setBounds(dupBounds);
                deleteBtn_.setBounds(delBounds);
            } else {
                duplicateBtn_.setVisible(false);
                deleteBtn_.setVisible(false);
                auto cancelBounds = row.removeFromRight(56);
                row.removeFromRight(4);
                auto addBounds = row.removeFromRight(48);
                addBtn_.setVisible(true);
                cancelNewBtn_.setVisible(true);
                addBtn_.setBounds(addBounds);
                cancelNewBtn_.setBounds(cancelBounds);
            }
            row.removeFromRight(6);
            auto clickSubBounds = row.removeFromRight(76);
            row.removeFromRight(5);
            auto midiBtnBounds = row.removeFromRight(54);
            row.removeFromRight(6);
            auto unitBounds = row.removeFromRight(30);
            row.removeFromRight(3);
            auto barsGroup = row.removeFromRight(56);
            auto stepperCol = barsGroup.removeFromRight(15);
            auto barsBounds = barsGroup;
            row.removeFromRight(6);

            const int splitGap = 6;
            const int leftHalfW = std::max(80, (row.getWidth() - splitGap) / 2);
            auto nameArea = row.removeFromLeft(leftHalfW);
            row.removeFromLeft(splitGap);
            auto dirBounds = row;

            auto dropBtnBounds = nameArea.removeFromRight(24);
            nameArea.removeFromRight(2);
            auto filterBounds = nameArea;

            filterEditor_.setBounds(filterBounds);
            dropdownBtn_.setBounds(dropBtnBounds);
            directionEditor_.setBounds(dirBounds);
            barsEditor_.setBounds(barsBounds);
            const int halfH = stepperCol.getHeight() / 2;
            barsUpBtn_.setBounds(stepperCol.removeFromTop(halfH));
            barsDownBtn_.setBounds(stepperCol);
            barsUnitLabel_.setBounds(unitBounds);
            midiCueBtn_.setBounds(midiBtnBounds);
            clickSubBox_.setBounds(clickSubBounds);
        }

        void paint(juce::Graphics& g) override {
            const int w = getWidth();
            const int n = static_cast<int>(owner_.sections_.size());
            int startBar = 1;
            bool carried8 = owner_.originalArr_.clickEighths;
            bool carried16 = owner_.originalArr_.clickSixteenths;
            bool hasExplicitChange = false;

            for (int i = 0; i < n; ++i) {
                const int y = i * kRowHeight;
                const auto& sec = owner_.sections_[static_cast<size_t>(i)];
                const int len = std::max(1, sec.lengthBars);
                const int endBar = startBar + len - 1;
                const bool isEditingThis = (i == owner_.editingRow_);
                const bool isDraggedRow = (isDragging_ && i == dragPressedRow_);

                const bool isExplicit = sec.hasClickSubdivisionOverride();
                if (isExplicit) {
                    carried8 = (sec.clickEighths == 1);
                    carried16 = (sec.clickSixteenths == 1);
                    hasExplicitChange = true;
                }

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

                g.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::bold)));
                g.setColour(isEditingThis ? AppTheme::accentGreen : AppTheme::primaryBlue);
                g.drawText(juce::String(i + 1) + ".", 16, y, 24, kRowHeight, juce::Justification::centredLeft);

                if (!isEditingThis) {
                    const int clickColX = w - 238;
                    const int clickColW = 64;
                    const int midiColX = clickColX - 58;
                    const int midiColW = 54;
                    const int textRegionX = 42;
                    const int textRegionW = std::max(80, midiColX - textRegionX - 6);
                    const int splitGap = 6;
                    const int nameColW = std::max(40, (textRegionW - splitGap) / 2);
                    const int dirColX = textRegionX + nameColW + splitGap;
                    const int dirColW = std::max(40, textRegionW - nameColW - splitGap);

                    g.setFont(juce::Font(juce::FontOptions(12.5f, juce::Font::bold)));
                    const juce::Colour nameCol = sec.isPreSongSection()
                                                     ? AppTheme::tabLiveAccent.brighter(0.30f)
                                                     : (sec.isCountSection() ? AppTheme::warningAmber : AppTheme::textLight);
                    g.setColour(isDraggedRow ? nameCol.withAlpha(0.65f) : nameCol);
                    g.drawText(sec.name, textRegionX, y, nameColW, kRowHeight, juce::Justification::centredLeft, true);

                    const std::string dirTrimmed = sec.trimmedDirection();
                    if (!dirTrimmed.empty()) {
                        g.setFont(juce::Font(juce::FontOptions(11.5f, juce::Font::italic)));
                        const juce::Colour dirCol = juce::Colour(0xff93c5fd);
                        g.setColour(isDraggedRow ? dirCol.withAlpha(0.55f) : dirCol.withAlpha(0.92f));
                        g.drawText(juce::String::fromUTF8(dirTrimmed.c_str()),
                                   dirColX,
                                   y,
                                   dirColW,
                                   kRowHeight,
                                   juce::Justification::centredLeft,
                                   true);
                    }

                    // Outgoing MIDI Cue badge column
                    const auto parsedMidi = sec.parsedMidiCue();
                    if (parsedMidi.isValid()) {
                        const juce::Colour midiCol = AppTheme::tabLiveAccent.brighter(0.28f);
                        juce::Rectangle<float> mPill(static_cast<float>(midiColX) + 3.0f,
                                                     static_cast<float>(y) + 8.0f,
                                                     static_cast<float>(midiColW) - 6.0f,
                                                     static_cast<float>(kRowHeight) - 16.0f);
                        g.setColour(midiCol.withAlpha(0.20f));
                        g.fillRoundedRectangle(mPill, 4.0f);
                        g.setColour(midiCol.withAlpha(0.78f));
                        g.drawRoundedRectangle(mPill, 4.0f, 1.0f);
                        g.setFont(juce::Font(juce::FontOptions(10.0f, juce::Font::bold)));
                        g.setColour(midiCol.brighter(0.25f));
                        g.drawText(parsedMidi.shortBadge(), mPill, juce::Justification::centred, true);
                    } else {
                        g.setFont(juce::Font(juce::FontOptions(11.5f, juce::Font::plain)));
                        g.setColour(AppTheme::textMuted.withAlpha(0.35f));
                        g.drawText(juce::String::fromUTF8("\xE2\x80\x94"), midiColX, y, midiColW, kRowHeight,
                                   juce::Justification::centred, false);
                    }

                    // Click subdivision badge column (bright pill where changed; subtle carried-forward tag after)
                    if (isExplicit) {
                        juce::String badgeTxt;
                        juce::Colour badgeCol = AppTheme::textMuted;
                        if (carried8 && carried16) {
                            badgeTxt = "8+16";
                            badgeCol = juce::Colour(0xff818cf8);
                        } else if (carried8) {
                            badgeTxt = "8ths";
                            badgeCol = juce::Colour(0xff38bdf8);
                        } else if (carried16) {
                            badgeTxt = "16ths";
                            badgeCol = AppTheme::tabLiveAccent.brighter(0.25f);
                        } else {
                            badgeTxt = "Qtr";
                            badgeCol = AppTheme::textMuted;
                        }
                        juce::Rectangle<float> pill(static_cast<float>(clickColX) + 6.0f,
                                                    static_cast<float>(y) + 8.0f,
                                                    static_cast<float>(clickColW) - 12.0f,
                                                    static_cast<float>(kRowHeight) - 16.0f);
                        g.setColour(badgeCol.withAlpha(0.18f));
                        g.fillRoundedRectangle(pill, 4.0f);
                        g.setColour(badgeCol.withAlpha(0.75f));
                        g.drawRoundedRectangle(pill, 4.0f, 1.0f);
                        g.setFont(juce::Font(juce::FontOptions(10.5f, juce::Font::bold)));
                        g.setColour(badgeCol.brighter(0.2f));
                        g.drawText(badgeTxt, pill, juce::Justification::centred, false);
                    } else if (hasExplicitChange) {
                        juce::String inheritTxt = juce::String::fromUTF8("\xE2\x86\xB3 ");
                        juce::Colour inheritCol = AppTheme::textMuted;
                        if (carried8 && carried16) {
                            inheritTxt += "8+16";
                            inheritCol = juce::Colour(0xff818cf8);
                        } else if (carried8) {
                            inheritTxt += "8ths";
                            inheritCol = juce::Colour(0xff38bdf8);
                        } else if (carried16) {
                            inheritTxt += "16ths";
                            inheritCol = AppTheme::tabLiveAccent.brighter(0.25f);
                        } else {
                            inheritTxt += "Qtr";
                            inheritCol = AppTheme::textMuted;
                        }
                        g.setFont(juce::Font(juce::FontOptions(10.0f, juce::Font::plain)));
                        g.setColour(inheritCol.withAlpha(0.58f));
                        g.drawText(inheritTxt, clickColX, y, clickColW, kRowHeight,
                                   juce::Justification::centred, false);
                    } else {
                        g.setFont(juce::Font(juce::FontOptions(11.5f, juce::Font::plain)));
                        g.setColour(AppTheme::textMuted.withAlpha(0.45f));
                        g.drawText(juce::String::fromUTF8("\xE2\x80\x94"), clickColX, y, clickColW, kRowHeight,
                                   juce::Justification::centred, false);
                    }

                    juce::String barInfo = juce::String(len) + (len == 1 ? " bar" : " bars") +
                                           "  (Bars " + juce::String(startBar) + "-" + juce::String(endBar) + ")";
                    g.setFont(juce::Font(juce::FontOptions(11.5f, juce::Font::plain)));
                    g.setColour(AppTheme::textMuted);
                    g.drawText(barInfo, w - 172, y, 162, kRowHeight, juce::Justification::centredRight, true);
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
            g.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::bold)));
            g.setColour(AppTheme::primaryBlue.brighter(0.2f));
            g.drawText(juce::String(n + 1) + ".", 16, nextY, 24, kRowHeight, juce::Justification::centredLeft);
            if (!editorAtBottom) {
                g.setFont(juce::Font(juce::FontOptions(11.5f, juce::Font::italic)));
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
                const int midiColX = getWidth() - 296;
                const int dirStartX = 42 + std::max(40, (std::max(80, midiColX - 48) - 6) / 2) + 6;
                if (e.x >= getWidth() - 185) {
                    dragPressedFocusCol_ = 2; // Bars
                } else if (e.x >= dirStartX && e.x < midiColX) {
                    dragPressedFocusCol_ = 1; // Direction
                } else {
                    dragPressedFocusCol_ = 0; // Section Name
                }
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
            const int focusCol = dragPressedFocusCol_;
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
                owner_.beginInlineEdit(pressedRow, focusCol);
            }
        }

        void resized() override {
            layoutInlineRow();
        }

    private:
        ArrangementDialogContent& owner_;
        FilterTextEditor filterEditor_;
        DropdownToggleButton dropdownBtn_;
        FilterTextEditor directionEditor_;
        FilterTextEditor barsEditor_;
        MiniStepArrowButton barsUpBtn_{true};
        MiniStepArrowButton barsDownBtn_{false};
        juce::Label barsUnitLabel_{{}, "bars"};
        juce::TextButton midiCueBtn_{"MIDI"};
        SectionMidiCue currentMidiCue_;
        juce::ComboBox clickSubBox_;
        juce::TextButton addBtn_{"Add"};
        juce::TextButton cancelNewBtn_{"Cancel"};
        juce::TextButton duplicateBtn_{"Duplicate"};
        juce::TextButton deleteBtn_{"Delete"};

        int dragPressedRow_ = -1;
        int dragPressedFocusCol_ = 0; // 0 = Name, 1 = Direction, 2 = Bars
        int dragInsertIndex_ = -1;
        bool isDragging_ = false;
        int hoveredRow_ = -1;
    };

    class TempoRowsContainer : public juce::Component {
    public:
        explicit TempoRowsContainer(ArrangementDialogContent& owner) : owner_(owner) {
            auto setupTinyLbl = [this](juce::Label& l) {
                l.setFont(juce::Font(juce::FontOptions(11.0f, juce::Font::plain)));
                l.setColour(juce::Label::textColourId, AppTheme::textMuted);
                l.setJustificationType(juce::Justification::centredRight);
                addAndMakeVisible(l);
            };
            setupTinyLbl(barLbl_);
            setupTinyLbl(beatLbl_);
            setupTinyLbl(bpmLbl_);
            setupTinyLbl(meterLbl_);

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
            bpmEd_.setTextToShowWhenEmpty("Keep", AppTheme::textMuted.withAlpha(0.55f));
            bpmEd_.onTextChange = [this]() { updateRampEditorState(); };
            bpmEd_.onReturnKey = [this]() { owner_.submitTempoInlineRow(); };
            bpmEd_.onEscapeKey = [this]() {
                if (owner_.editingTempoRow_ >= 0) owner_.cancelTempoInlineEdit(true);
            };
            addAndMakeVisible(bpmEd_);

            meterBox_.addItem("Keep", 1);
            const char* meterOpts[] = { "4/4", "3/4", "2/4", "6/8", "12/8", "5/4", "7/8" };
            int mid = 2;
            for (const char* m : meterOpts) {
                meterBox_.addItem(m, mid++);
            }
            meterBox_.setSelectedId(1, juce::dontSendNotification);
            meterBox_.onChange = [this]() {
                if (meterBox_.getSelectedId() > 1) {
                    beatEd_.setText("1", false);
                }
                updateRampEditorState();
            };
            addAndMakeVisible(meterBox_);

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

            barsUnitLbl_.setFont(juce::Font(juce::FontOptions(11.0f, juce::Font::plain)));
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

        bool hasTempoInput() const { return bpmEd_.getText().trim().isNotEmpty(); }
        std::string getTimeSignatureValue() const {
            if (meterBox_.getSelectedId() <= 1) return {};
            return meterBox_.getText().trim().toStdString();
        }
        bool hasDraftEntry() const {
            return barEd_.getText().trim().isNotEmpty() &&
                   (hasTempoInput() || !getTimeSignatureValue().empty());
        }
        int getBarValue() const { return barEd_.getText().trim().getIntValue(); }
        double getBeatValue() const {
            auto t = beatEd_.getText().trim();
            return t.isEmpty() ? 1.0 : t.getDoubleValue();
        }
        double getBpmValue() const {
            return hasTempoInput() ? bpmEd_.getText().trim().getDoubleValue() : 0.0;
        }
        bool isRampSelected() const { return hasTempoInput() && curveBox_.getSelectedId() == 1; }
        double getRampBarsValue() const {
            if (!isRampSelected()) return 0.0;
            return rampBarsEd_.getText().trim().getDoubleValue();
        }

        void setPointValues(const TempoPoint& pt) {
            barEd_.setText(juce::String(std::max(1, pt.bar)), false);
            beatEd_.setText(formatCleanDecimal(std::max(1.0, pt.beat)), false);
            if (pt.hasTempoChange()) {
                bpmEd_.setText(formatCleanDecimal(pt.bpm), false);
            } else {
                bpmEd_.setText("", false);
            }
            if (pt.hasTimeSignatureChange()) {
                ArrangementDialogContent::selectOrAddTimeSignature(meterBox_, pt.timeSignature);
            } else {
                meterBox_.setSelectedId(1, juce::dontSendNotification);
            }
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
            meterBox_.setSelectedId(1, juce::dontSendNotification);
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
            } else if (col == 3) {
                meterBox_.grabKeyboardFocus();
            } else {
                barEd_.grabKeyboardFocus();
                barEd_.selectAll();
            }
        }

        void updateRampEditorState() {
            const bool hasTempo = hasTempoInput();
            const bool hasMeter = !getTimeSignatureValue().empty();
            curveBox_.setEnabled(hasTempo);
            curveBox_.setAlpha(hasTempo ? 1.0f : 0.38f);
            const bool ramp = hasTempo && curveBox_.getSelectedId() == 1;
            rampBarsEd_.setEnabled(ramp);
            rampBarsEd_.setAlpha(ramp ? 1.0f : 0.38f);
            barsUnitLbl_.setAlpha(ramp ? 1.0f : 0.38f);
            if (ramp && rampBarsEd_.getText().trim().getDoubleValue() <= 0.0) {
                rampBarsEd_.setText("4", false);
            }
            beatEd_.setEnabled(!hasMeter);
            beatEd_.setAlpha(hasMeter ? 0.55f : 1.0f);
        }

        void layoutInlineRow() {
            const int n = static_cast<int>(owner_.tempoPoints_.size());
            const int activeRow = (owner_.editingTempoRow_ >= 0 && owner_.editingTempoRow_ < n) ? owner_.editingTempoRow_ : n;
            const int y = activeRow * kRowHeight;
            auto row = juce::Rectangle<int>(0, y, getWidth(), kRowHeight).reduced(6, 4);

            row.removeFromLeft(24); // Room for row number "N."
            barLbl_.setBounds(row.removeFromLeft(22));
            row.removeFromLeft(2);
            barEd_.setBounds(row.removeFromLeft(40));
            row.removeFromLeft(4);

            beatLbl_.setBounds(row.removeFromLeft(26));
            row.removeFromLeft(2);
            beatEd_.setBounds(row.removeFromLeft(34));
            row.removeFromLeft(5);

            bpmLbl_.setBounds(row.removeFromLeft(26));
            row.removeFromLeft(2);
            bpmEd_.setBounds(row.removeFromLeft(48));
            row.removeFromLeft(5);

            meterLbl_.setBounds(row.removeFromLeft(34));
            row.removeFromLeft(2);
            meterBox_.setBounds(row.removeFromLeft(70));
            row.removeFromLeft(6);

            auto addBounds = row.removeFromRight(52);
            row.removeFromRight(5);
            auto unitBounds = row.removeFromRight(28);
            row.removeFromRight(2);
            auto rampBounds = row.removeFromRight(36);
            row.removeFromRight(5);
            auto curveBounds = row;

            curveBox_.setBounds(curveBounds);
            rampBarsEd_.setBounds(rampBounds);
            barsUnitLbl_.setBounds(unitBounds);
            addBtn_.setBounds(addBounds);
        }

        void paint(juce::Graphics& g) override {
            const int w = getWidth();
            const int n = static_cast<int>(owner_.tempoPoints_.size());
            const juce::Colour meterAccent(0xff38bdf8);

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

                g.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::bold)));
                g.setColour(isEditingThis ? AppTheme::accentGreen : AppTheme::primaryBlue);
                g.drawText(juce::String(i + 1) + ".", 8, y, 26, kRowHeight, juce::Justification::centredLeft);

                if (!isEditingThis) {
                    juce::String posText = "Bar " + juce::String(pt.bar) + ", Beat " + formatCleanDecimal(pt.beat);
                    g.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::bold)));
                    g.setColour(AppTheme::textLight);
                    g.drawText(posText, 34, y, 134, kRowHeight, juce::Justification::centredLeft, true);

                    if (pt.hasTempoChange()) {
                        juce::String bpmText = juce::String::fromUTF8("\xE2\x86\x92 ") + formatCleanDecimal(pt.bpm) + " BPM";
                        g.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::bold)));
                        g.setColour(AppTheme::warningAmber);
                        g.drawText(bpmText, 168, y, 102, kRowHeight, juce::Justification::centredLeft, true);
                    } else {
                        g.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::plain)));
                        g.setColour(AppTheme::textMuted.withAlpha(0.55f));
                        g.drawText(juce::String::fromUTF8("\xE2\x80\x94"), 168, y, 102, kRowHeight, juce::Justification::centredLeft, true);
                    }

                    if (pt.hasTimeSignatureChange()) {
                        juce::Rectangle<float> pill(270.0f, static_cast<float>(y) + 7.0f, 52.0f, static_cast<float>(kRowHeight) - 14.0f);
                        g.setColour(meterAccent.withAlpha(0.18f));
                        g.fillRoundedRectangle(pill, 4.0f);
                        g.setColour(meterAccent.withAlpha(0.75f));
                        g.drawRoundedRectangle(pill, 4.0f, 1.0f);
                        g.setFont(juce::Font(juce::FontOptions(11.5f, juce::Font::bold)));
                        g.setColour(meterAccent.brighter(0.2f));
                        g.drawText(juce::String::fromUTF8(pt.timeSignature.c_str()), pill, juce::Justification::centred, true);
                    } else {
                        g.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::plain)));
                        g.setColour(AppTheme::textMuted.withAlpha(0.55f));
                        g.drawText(juce::String::fromUTF8("\xE2\x80\x94"), 270, y, 72, kRowHeight, juce::Justification::centredLeft, true);
                    }

                    juce::String transText;
                    if (pt.hasTempoChange()) {
                        if (pt.isRamp()) {
                            transText = "Ramp over " + formatCleanDecimal(pt.rampBars) +
                                        (std::abs(pt.rampBars - 1.0) < 1e-4 ? " bar" : " bars");
                            g.setColour(AppTheme::accentGreen);
                        } else {
                            transText = "Instant (Step)";
                            g.setColour(AppTheme::textMuted);
                        }
                    } else {
                        transText = "Bar downbeat";
                        g.setColour(meterAccent.withAlpha(0.85f));
                    }
                    g.setFont(juce::Font(juce::FontOptions(11.5f, juce::Font::plain)));
                    g.drawText(transText, 342, y, std::max(0, w - 352), kRowHeight, juce::Justification::centredRight, true);
                }

                g.setColour(AppTheme::borderCol.withAlpha(0.55f));
                g.drawHorizontalLine(y + kRowHeight - 1, 0.0f, static_cast<float>(w));
            }

            // Bottom "next available row"
            const int nextY = n * kRowHeight;
            const bool editorAtBottom = (owner_.editingTempoRow_ < 0 || owner_.editingTempoRow_ >= n);
            g.setColour(AppTheme::primaryBlue.withAlpha(editorAtBottom ? 0.08f : 0.04f));
            g.fillRect(0, nextY, w, kRowHeight);
            g.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::bold)));
            g.setColour(AppTheme::primaryBlue.brighter(0.2f));
            g.drawText(juce::String(n + 1) + ".", 8, nextY, 26, kRowHeight, juce::Justification::centredLeft);
            if (!editorAtBottom) {
                g.setFont(juce::Font(juce::FontOptions(11.5f, juce::Font::italic)));
                g.setColour(AppTheme::textMuted.withAlpha(0.8f));
                g.drawText("Click here to add a tempo or meter change...", 34, nextY, w - 44, kRowHeight,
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
                if (e.x >= 168 && e.x < 270) focusCol = 1;
                else if (e.x >= 270 && e.x < 342) focusCol = 3;
                else if (e.x >= 342) focusCol = 2;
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
        juce::Label meterLbl_{{}, "Meter"};
        juce::ComboBox meterBox_;
        juce::ComboBox curveBox_;
        juce::TextEditor rampBarsEd_;
        juce::Label barsUnitLbl_{{}, "bars"};
        juce::TextButton addBtn_{"Add"};
    };

    AudioEngine& audioEngine_;
    bool isEditMode_ = false;
    SongArrangement originalArr_;
    juce::String initialDir_;
    std::vector<ArrangementSectionCopySource> copySources_;
    std::vector<SongSection> sections_;
    std::vector<TempoPoint> tempoPoints_;
    double audioAnchorSeconds_ = 0.0;
    int audioAnchorBar_ = 1;
    int activeTab_ = 0; // 0 = Sections, 1 = Tempo Map, 2 = Beat Grid
    int selectedRow_ = -1;
    int editingRow_ = -1;
    int selectedTempoRow_ = -1;
    int editingTempoRow_ = -1;
    int dividerY_ = 0;
    juce::Rectangle<int> listFrameBounds_;

    juce::Label nameLabel_{{}, "Arrangement:"};
    juce::TextEditor nameEditor_;

    juce::Label dirLabel_{{}, "Import Tracks:"};
    juce::TextEditor dirEditor_;
    juce::TextButton browseButton_{"Browse..."};
    juce::TextButton clearDirButton_{"Clear"};
    bool tracksCleared_ = false;
    std::vector<SongTrack> pendingImportedTracks_;

    juce::Label currentTracksHeaderLabel_;
    juce::TextEditor currentTracksBox_;
    juce::TextButton removeCurrentTracksButton_{"Remove Current Tracks"};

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

    juce::TextButton sectionsTabButton_{"Sections"};
    juce::TextButton tempoTabButton_{"Tempo & Meter"};
    juce::TextButton anchorTabButton_{"Beat Grid"};
    juce::Label summaryLabel_;

    juce::Label colNumLabel_{{}, "#"};
    juce::Label colNameLabel_{{}, "Section Name"};
    juce::Label colDirectionLabel_{{}, "Direction"};
    juce::Label colMidiLabel_{{}, "MIDI"};
    juce::Label colClickLabel_{{}, "Click"};
    juce::Label colBarsLabel_{{}, "Length"};

    juce::Label tempoColNumLabel_{{}, "#"};
    juce::Label tempoColPosLabel_{{}, "Start Position"};
    juce::Label tempoColBpmLabel_{{}, "Tempo"};
    juce::Label tempoColMeterLabel_{{}, "Meter"};
    juce::Label tempoColTransLabel_{{}, "Transition"};

    SectionListViewport viewport_;
    std::unique_ptr<RowsContainer> rowsContent_;
    std::unique_ptr<DropdownOverlay> dropdownOverlay_;

    juce::Viewport tempoViewport_;
    std::unique_ptr<TempoRowsContainer> tempoRowsContent_;

    std::unique_ptr<AnchorWaveformComponent> anchorWaveform_;
    juce::Label anchorHintLabel_{{}, "Click/drag bar to place Beat 1  |  Scroll to zoom  |  Shift+drag to pan  |  Shift+click +/-10ms for 1ms"};

    juce::Label sectionErrorLabel_;
    juce::Label copyFromLabel_{{}, "Copy from:"};
    juce::TextButton copySectionsButton_{"Other Arrangement"};
    juce::TextButton importChordProButton_{"ChordPro"};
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

    static void selectOrAddTimeSignature(juce::ComboBox& box, const std::string& sig) {
        juce::String target = juce::String::fromUTF8(sig.c_str()).trim();
        if (target.isEmpty()) return;
        for (int i = 0; i < box.getNumItems(); ++i) {
            if (box.getItemText(i) == target) {
                box.setSelectedItemIndex(i, juce::dontSendNotification);
                return;
            }
        }
        int nextId = 1;
        for (int i = 0; i < box.getNumItems(); ++i) {
            nextId = std::max(nextId, box.getItemId(i) + 1);
        }
        box.addItem(target, nextId);
        box.setSelectedId(nextId, juce::dontSendNotification);
    }

    void syncAnchorWaveformMusicalContext() {
        if (!anchorWaveform_) return;
        int bpm = tempoEditor_.getText().trim().getIntValue();
        if (bpm <= 0) bpm = 120;
        anchorWaveform_->setMusicalContext(bpm, timeSigBox_.getText().toStdString(), sections_, tempoPoints_);
    }

    void syncAnchorWaveformAudioFiles(const std::vector<std::string>& paths) {
        if (!anchorWaveform_) return;
        anchorWaveform_->setAudioFiles(paths);
    }

    void setActiveTab(int tab) {
        tab = std::clamp(tab, 0, 2);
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
        colDirectionLabel_.setVisible(showSections);
        colMidiLabel_.setVisible(showSections);
        colClickLabel_.setVisible(showSections);
        colBarsLabel_.setVisible(showSections);
        viewport_.setVisible(showSections);
        sectionErrorLabel_.setVisible(showSections);
        copyFromLabel_.setVisible(showSections);
        copySectionsButton_.setVisible(showSections);
        importChordProButton_.setVisible(showSections);
        sectionHintLabel_.setVisible(showSections);

        tempoColNumLabel_.setVisible(showTempo);
        tempoColPosLabel_.setVisible(showTempo);
        tempoColBpmLabel_.setVisible(showTempo);
        tempoColMeterLabel_.setVisible(showTempo);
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
        if (editingRow_ >= 0) {
            applyLiveEditIfValid(false);
        }
    }

    void onInlineDirectionChanged() {
        if (editingRow_ >= 0) {
            applyLiveEditIfValid(false);
        }
    }

    void onInlineBarsChanged() {
        if (editingRow_ >= 0) {
            applyLiveEditIfValid(false);
        }
    }

    void onInlineClickSubChanged() {
        if (editingRow_ >= 0) {
            applyLiveEditIfValid(false);
        }
    }

    void onInlineMidiCueChanged() {
        if (editingRow_ >= 0) {
            applyLiveEditIfValid(false);
        }
    }

    void commitDropdownSelection(const std::string& canonicalName) {
        if (!rowsContent_) return;
        rowsContent_->setFilterText(canonicalName);
        sectionErrorLabel_.setText("", juce::dontSendNotification);
        hideDropdown();
        if (editingRow_ >= 0) {
            applyLiveEditIfValid(true);
        }
        rowsContent_->focusBarsEditorAndSelectAll();
    }

    void applyLiveEditIfValid(bool allowPreSongAutoInsert) {
        if (editingRow_ < 0 || editingRow_ >= static_cast<int>(sections_.size()) || !rowsContent_) {
            return;
        }
        auto& sec = sections_[static_cast<size_t>(editingRow_)];
        bool changed = false;

        const int bars = rowsContent_->getBarsValue();
        if (bars > 0 && sec.lengthBars != bars) {
            sec.lengthBars = bars;
            changed = true;
        }

        const std::string dirText = rowsContent_->getDirectionText();
        if (sec.direction != dirText) {
            sec.direction = dirText;
            changed = true;
        }

        const std::string midiCueText = rowsContent_->getMidiCueSerialized();
        if (sec.midiCue != midiCueText) {
            sec.midiCue = midiCueText;
            changed = true;
        }

        int c8 = -1, c16 = -1;
        rowsContent_->getClickSubdivisionValues(c8, c16);
        if (sec.clickEighths != c8 || sec.clickSixteenths != c16) {
            sec.clickEighths = c8;
            sec.clickSixteenths = c16;
            changed = true;
        }

        const std::string secName = findCanonicalSectionName(rowsContent_->getFilterText());
        if (!secName.empty() && sec.name != secName) {
            SongSection probe;
            probe.name = secName;
            const bool isPreSong = probe.isPreSongSection();
            bool blockedByPreSong = false;
            if (isPreSong) {
                for (int i = 0; i < editingRow_; ++i) {
                    if (!sections_[static_cast<size_t>(i)].isPreSongSection()) {
                        blockedByPreSong = true;
                        break;
                    }
                }
            }
            if (blockedByPreSong) {
                sectionErrorLabel_.setColour(juce::Label::textColourId, AppTheme::dangerRed);
                sectionErrorLabel_.setText("Pre Song must be at the start of the song.", juce::dontSendNotification);
            } else {
                sec.name = secName;
                sectionErrorLabel_.setText("", juce::dontSendNotification);
                changed = true;
                if (isPreSong && allowPreSongAutoInsert) {
                    size_t afterIdx = 0;
                    while (afterIdx < sections_.size() && sections_[afterIdx].isPreSongSection()) {
                        ++afterIdx;
                    }
                    if (afterIdx >= sections_.size() || !sections_[afterIdx].isCountSection()) {
                        SongSection countSec;
                        countSec.name = "Count";
                        countSec.lengthBars = 2;
                        sections_.insert(sections_.begin() + static_cast<std::ptrdiff_t>(afterIdx), std::move(countSec));
                        reindexSections();
                        sectionErrorLabel_.setColour(juce::Label::textColourId, AppTheme::accentGreen);
                        sectionErrorLabel_.setText("Added Count (2 bars) after Pre Song - click Count to adjust length.",
                                                   juce::dontSendNotification);
                    }
                }
            }
        }

        if (changed) {
            updateSummary();
            syncAnchorWaveformMusicalContext();
            refreshRowsLayout(false);
        }
    }

    void cancelNewRowDraft() {
        hideDropdown();
        sectionErrorLabel_.setText("", juce::dontSendNotification);
        if (rowsContent_) {
            rowsContent_->setFilterText("");
            rowsContent_->setDirectionText("");
            rowsContent_->setMidiCueSerialized("");
            rowsContent_->setBarsValue(4);
            rowsContent_->setClickSubdivisionValues(-1, -1);
        }
        unfocusAllComponents();
    }

    void deleteEditingSection() {
        hideDropdown();
        if (editingRow_ < 0 || editingRow_ >= static_cast<int>(sections_.size())) {
            return;
        }
        const int delIdx = editingRow_;
        sections_.erase(sections_.begin() + delIdx);
        reindexSections();
        editingRow_ = -1;
        if (sections_.empty()) {
            selectedRow_ = -1;
        } else {
            selectedRow_ = std::min(delIdx, static_cast<int>(sections_.size()) - 1);
        }
        sectionErrorLabel_.setText("", juce::dontSendNotification);
        if (rowsContent_) {
            rowsContent_->setFilterText("");
            rowsContent_->setDirectionText("");
            rowsContent_->setMidiCueSerialized("");
            rowsContent_->setBarsValue(4);
            rowsContent_->setClickSubdivisionValues(-1, -1);
            rowsContent_->setEditModeVisual(false);
        }
        refreshRowsLayout(false);
        updateSummary();
        syncAnchorWaveformMusicalContext();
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

    void beginInlineEdit(int rowIdx, int focusCol) {
        if (!rowsContent_ || rowIdx < 0 || rowIdx >= static_cast<int>(sections_.size())) return;
        if (editingRow_ >= 0 && editingRow_ != rowIdx) {
            commitActiveEditIfValid();
        }

        selectedRow_ = rowIdx;
        editingRow_ = rowIdx;
        const auto& sec = sections_[static_cast<size_t>(rowIdx)];
        rowsContent_->setFilterText(sec.name);
        rowsContent_->setDirectionText(sec.direction);
        rowsContent_->setMidiCueSerialized(sec.midiCue);
        rowsContent_->setBarsValue(sec.lengthBars);
        rowsContent_->setClickSubdivisionValues(sec.clickEighths, sec.clickSixteenths);
        rowsContent_->setEditModeVisual(true);
        sectionErrorLabel_.setText("", juce::dontSendNotification);
        refreshRowsLayout(false);

        if (focusCol == 2) {
            rowsContent_->focusBarsEditorAndSelectAll();
        } else if (focusCol == 1) {
            rowsContent_->focusDirectionEditorAndSelectAll();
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
            rowsContent_->setDirectionText("");
            rowsContent_->setMidiCueSerialized("");
            rowsContent_->setBarsValue(4);
            rowsContent_->setClickSubdivisionValues(-1, -1);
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
        applyLiveEditIfValid(true);
        cancelInlineEdit(false);
    }

    static bool validatePreSongPlacement(const std::vector<SongSection>& secs, std::string& errorOut) {
        bool sawPreSong = false;
        bool sawNonPreSong = false;
        size_t firstAfterPreSong = secs.size();
        for (size_t i = 0; i < secs.size(); ++i) {
            if (secs[i].isPreSongSection()) {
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
            if (firstAfterPreSong >= secs.size() || !secs[firstAfterPreSong].isCountSection()) {
                errorOut = "Pre Song must be followed by a Count section (choose its length in bars).";
                return false;
            }
        }
        return true;
    }

    bool validatePreSongPlacement(std::string& errorOut) const {
        return validatePreSongPlacement(sections_, errorOut);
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
            int c8 = -1, c16 = -1;
            rowsContent_->getClickSubdivisionValues(c8, c16);
            sections_[static_cast<size_t>(editingRow_)].name = secName;
            sections_[static_cast<size_t>(editingRow_)].direction = rowsContent_->getDirectionText();
            sections_[static_cast<size_t>(editingRow_)].midiCue = rowsContent_->getMidiCueSerialized();
            sections_[static_cast<size_t>(editingRow_)].lengthBars = bars;
            sections_[static_cast<size_t>(editingRow_)].clickEighths = c8;
            sections_[static_cast<size_t>(editingRow_)].clickSixteenths = c16;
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
            rowsContent_->setDirectionText("");
            rowsContent_->setMidiCueSerialized("");
            rowsContent_->setBarsValue(4);
            rowsContent_->setClickSubdivisionValues(-1, -1);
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
            sec.direction = rowsContent_->getDirectionText();
            sec.midiCue = rowsContent_->getMidiCueSerialized();
            sec.lengthBars = bars;
            rowsContent_->getClickSubdivisionValues(sec.clickEighths, sec.clickSixteenths);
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
            rowsContent_->setDirectionText("");
            rowsContent_->setMidiCueSerialized("");
            rowsContent_->setClickSubdivisionValues(-1, -1);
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
        sec.direction = rowsContent_->getDirectionText();
        sec.midiCue = rowsContent_->getMidiCueSerialized();
        sec.lengthBars = bars;
        rowsContent_->getClickSubdivisionValues(sec.clickEighths, sec.clickSixteenths);
        sec.orderIndex = static_cast<int>(sections_.size());
        sections_.push_back(std::move(sec));

        selectedRow_ = static_cast<int>(sections_.size()) - 1;
        rowsContent_->setFilterText("");
        rowsContent_->setDirectionText("");
        rowsContent_->setMidiCueSerialized("");
        rowsContent_->setClickSubdivisionValues(-1, -1);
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
            sections_[static_cast<size_t>(srcRow)].direction = rowsContent_->getDirectionText();
            sections_[static_cast<size_t>(srcRow)].midiCue = rowsContent_->getMidiCueSerialized();
            sections_[static_cast<size_t>(srcRow)].lengthBars = editedBars;
            rowsContent_->getClickSubdivisionValues(sections_[static_cast<size_t>(srcRow)].clickEighths,
                                                    sections_[static_cast<size_t>(srcRow)].clickSixteenths);
        }

        const int insertedIdx = duplicateSectionAt(sections_, srcRow);
        if (insertedIdx < 0) return;

        selectedRow_ = insertedIdx;
        editingRow_ = insertedIdx;
        const auto& dup = sections_[static_cast<size_t>(insertedIdx)];
        rowsContent_->setFilterText(dup.name);
        rowsContent_->setDirectionText(dup.direction);
        rowsContent_->setMidiCueSerialized(dup.midiCue);
        rowsContent_->setBarsValue(dup.lengthBars);
        rowsContent_->setClickSubdivisionValues(dup.clickEighths, dup.clickSixteenths);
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
                ? "Sections"
                : ("Sections (" + juce::String(sections_.size()) + ")"));
        tempoTabButton_.setButtonText(
            tempoPoints_.empty()
                ? "Tempo & Meter"
                : ("Tempo & Meter (" + juce::String(tempoPoints_.size()) + ")"));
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
            juce::String baseSig = timeSigBox_.getText().trim();
            if (baseSig.isEmpty()) baseSig = "4/4";
            juce::String txt = "Base: " + juce::String(baseTempo) + " BPM, " + baseSig + "  -  ";
            if (tempoPoints_.empty()) {
                txt += "Constant";
            } else {
                int tempoCount = 0;
                int meterCount = 0;
                for (const auto& pt : tempoPoints_) {
                    if (pt.hasTempoChange()) ++tempoCount;
                    if (pt.hasTimeSignatureChange()) ++meterCount;
                }
                juce::String parts;
                if (tempoCount > 0) parts += juce::String(tempoCount) + " tempo";
                if (meterCount > 0) {
                    if (parts.isNotEmpty()) parts += ", ";
                    parts += juce::String(meterCount) + " meter";
                }
                txt += parts.isNotEmpty() ? parts : (juce::String(tempoPoints_.size()) + " changes");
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

    int getCurrentPulseCountPerBar(int forBar = 1) const {
        TempoMap map;
        int baseTempo = tempoEditor_.getText().trim().getIntValue();
        if (baseTempo <= 0) baseTempo = 120;
        map.rebuild(44100.0,
                    static_cast<double>(baseTempo),
                    1.0,
                    timeSigBox_.getText().toStdString(),
                    0,
                    tempoPoints_);
        const auto meter = map.getMeterAtBar(std::max(0, forBar - 1));
        return std::max(1, meter.pulseCountPerBar);
    }

    void commitTempoEditIfValid() {
        if (editingTempoRow_ < 0 || editingTempoRow_ >= static_cast<int>(tempoPoints_.size()) || !tempoRowsContent_) {
            editingTempoRow_ = -1;
            return;
        }
        const int bar = tempoRowsContent_->getBarValue();
        const std::string timeSig = tempoRowsContent_->getTimeSignatureValue();
        const bool hasMeter = !timeSig.empty();
        const double beat = hasMeter ? 1.0 : tempoRowsContent_->getBeatValue();
        const bool hasTempo = tempoRowsContent_->hasTempoInput();
        const double bpm = hasTempo ? tempoRowsContent_->getBpmValue() : 0.0;
        const bool isRamp = hasTempo && tempoRowsContent_->isRampSelected();
        const double rampBars = isRamp ? tempoRowsContent_->getRampBarsValue() : 0.0;
        const int maxBeat = getCurrentPulseCountPerBar(bar);

        const bool tempoValid = !hasTempo || (bpm >= 20.0 && bpm <= 300.0 && (!isRamp || rampBars > 0.0));
        if (bar >= 1 && (hasTempo || hasMeter) && tempoValid &&
            beat >= 1.0 && beat < static_cast<double>(maxBeat) + 1.0) {
            auto& pt = tempoPoints_[static_cast<size_t>(editingTempoRow_)];
            pt.bar = bar;
            pt.beat = beat;
            pt.bpm = hasTempo ? bpm : 0.0;
            pt.rampBars = hasTempo ? rampBars : 0.0;
            pt.timeSignature = timeSig;
            sortAndReindexTempoPoints();
            updateSummary();
            syncAnchorWaveformMusicalContext();
        }
        cancelTempoInlineEdit(false);
    }

    void submitTempoInlineRow() {
        if (!tempoRowsContent_) return;
        const int bar = tempoRowsContent_->getBarValue();
        const std::string timeSig = tempoRowsContent_->getTimeSignatureValue();
        const bool hasMeter = !timeSig.empty();
        const double beat = hasMeter ? 1.0 : tempoRowsContent_->getBeatValue();
        const bool hasTempo = tempoRowsContent_->hasTempoInput();
        const double bpm = hasTempo ? tempoRowsContent_->getBpmValue() : 0.0;
        const bool isRamp = hasTempo && tempoRowsContent_->isRampSelected();
        const double rampBars = isRamp ? tempoRowsContent_->getRampBarsValue() : 0.0;
        const int maxBeat = getCurrentPulseCountPerBar(bar);

        tempoStatusLabel_.setColour(juce::Label::textColourId, AppTheme::dangerRed);
        if (bar < 1) {
            tempoStatusLabel_.setText("Enter a start bar of 1 or higher.", juce::dontSendNotification);
            tempoRowsContent_->focusField(0);
            return;
        }
        if (!hasTempo && !hasMeter) {
            tempoStatusLabel_.setText("Enter a target BPM, choose a Meter, or set both.", juce::dontSendNotification);
            tempoRowsContent_->focusField(1);
            return;
        }
        if (beat < 1.0 || beat >= static_cast<double>(maxBeat) + 1.0) {
            tempoStatusLabel_.setText("Beat must be between 1 and " + juce::String(maxBeat) + ".", juce::dontSendNotification);
            return;
        }
        if (hasTempo && (bpm < 20.0 || bpm > 300.0)) {
            tempoStatusLabel_.setText("Target BPM must be between 20 and 300 (or leave blank to keep tempo).", juce::dontSendNotification);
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
            pt.bpm = hasTempo ? bpm : 0.0;
            pt.rampBars = hasTempo ? rampBars : 0.0;
            pt.timeSignature = timeSig;
            editingTempoRow_ = -1;
            sortAndReindexTempoPoints();
            tempoRowsContent_->resetToNewEntryDefaults();
            refreshTempoRowsLayout(false);
            updateSummary();
            syncAnchorWaveformMusicalContext();
            return;
        }

        TempoPoint pt;
        pt.bar = bar;
        pt.beat = beat;
        pt.bpm = hasTempo ? bpm : 0.0;
        pt.rampBars = hasTempo ? rampBars : 0.0;
        pt.timeSignature = timeSig;
        tempoPoints_.push_back(pt);
        sortAndReindexTempoPoints();
        selectedTempoRow_ = static_cast<int>(tempoPoints_.size()) - 1;
        tempoRowsContent_->resetToNewEntryDefaults();
        refreshTempoRowsLayout(true);
        updateSummary();
        syncAnchorWaveformMusicalContext();
        tempoRowsContent_->focusField(0);
    }

    void applyCopiedSections(const ArrangementSectionCopySource& src) {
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
        juce::String copiedMsg =
            "Copied " + juce::String(sections_.size()) +
            (sections_.size() == 1 ? " section from \"" : " sections from \"") +
            juce::String::fromUTF8(src.shortName.c_str()) + "\".";
        sectionErrorLabel_.setText(copiedMsg, juce::dontSendNotification);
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
            if (copySources_[i].sections.empty()) continue;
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
        if (!hasSameSong && !hasOtherSongs) return;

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
                    "Replace Sections",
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
            if (res.detectedBaseTimeSignature.has_value() && !res.detectedBaseTimeSignature->empty()) {
                selectOrAddTimeSignature(safeThis->timeSigBox_, *res.detectedBaseTimeSignature);
            }
            safeThis->tempoPoints_ = std::move(res.points);
            safeThis->sortAndReindexTempoPoints();
            safeThis->selectedTempoRow_ = -1;
            safeThis->tempoStatusLabel_.setColour(juce::Label::textColourId, AppTheme::accentGreen);
            safeThis->tempoStatusLabel_.setText(res.message, juce::dontSendNotification);
            safeThis->refreshTempoRowsLayout(false);
            safeThis->updateSummary();
            safeThis->syncAnchorWaveformMusicalContext();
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

    static juce::String formatTrackListLines(const std::vector<SongTrack>& tracks) {
        juce::String out;
        for (size_t i = 0; i < tracks.size(); ++i) {
            if (i > 0) out += ", ";
            const auto& t = tracks[i];
            juce::String displayName = juce::String::fromUTF8(t.name.c_str()).trim();
            if (displayName.isEmpty() && !t.filePath.empty()) {
                displayName = juce::File(t.filePath).getFileNameWithoutExtension();
            }
            out += displayName;
        }
        return out;
    }

    void restoreDefaultTrackStatusAndWaveform() {
        if (!originalArr_.tracks.empty()) {
            if (tracksCleared_) {
                setStatusMessage(
                    isEditMode_
                        ? "Current tracks marked for removal (will be deleted when you save)."
                        : "Copied tracks removed (new arrangement will be click/guide-only).",
                    AppTheme::warningAmber,
                    false);
                syncAnchorWaveformAudioFiles({});
            } else {
                setStatusMessage(
                    juce::String(originalArr_.tracks.size()) +
                        (isEditMode_
                             ? " existing audio file(s) attached (browse above to replace)"
                             : " audio file(s) will be copied into new arrangement (browse above to replace)"),
                    AppTheme::textMuted,
                    false);
                std::vector<std::string> origPaths;
                for (const auto& t : originalArr_.tracks) {
                    if (!t.filePath.empty()) {
                        origPaths.push_back(AudioAttachmentService::resolveTrackPath(t.filePath));
                    }
                }
                syncAnchorWaveformAudioFiles(origPaths);
            }
        } else {
            setStatusMessage("No audio tracks (click/guide-only arrangement - browse to add stems)",
                             AppTheme::textMuted,
                             false);
            syncAnchorWaveformAudioFiles({});
        }
    }

    void refreshTracksPanel() {
        const bool hasOriginal = !originalArr_.tracks.empty();
        const bool hasPending = !pendingImportedTracks_.empty();
        const bool showPanel = hasOriginal || hasPending;
        const bool showRemoveBtn = hasOriginal;
        const bool visibilityChanged = (currentTracksBox_.isVisible() != showPanel) ||
                                       (removeCurrentTracksButton_.isVisible() != showRemoveBtn);

        currentTracksHeaderLabel_.setVisible(showPanel);
        currentTracksBox_.setVisible(showPanel);
        removeCurrentTracksButton_.setVisible(showRemoveBtn);

        if (showPanel) {
            if (hasPending) {
                juce::String hdr = "TRACKS TO IMPORT (" + juce::String(pendingImportedTracks_.size()) + ")";
                juce::Colour hdrCol = AppTheme::accentGreen;
                if (hasOriginal) {
                    hdr = "NEW TRACKS TO IMPORT (" + juce::String(pendingImportedTracks_.size()) +
                          (isEditMode_
                               ? (") - WILL REPLACE " + juce::String(originalArr_.tracks.size()) + " EXISTING ON SAVE")
                               : (") - REPLACING " + juce::String(originalArr_.tracks.size()) + " COPIED TRACKS"));
                    hdrCol = AppTheme::warningAmber;
                }
                currentTracksHeaderLabel_.setText(hdr, juce::dontSendNotification);
                currentTracksHeaderLabel_.setColour(juce::Label::textColourId, hdrCol);
                currentTracksBox_.setColour(juce::TextEditor::textColourId, AppTheme::textLight);
                currentTracksBox_.setText(formatTrackListLines(pendingImportedTracks_), false);
            } else {
                if (tracksCleared_) {
                    currentTracksHeaderLabel_.setText(
                        (isEditMode_ ? "CURRENT TRACKS (" : "COPIED TRACKS (") +
                            juce::String(originalArr_.tracks.size()) +
                            (isEditMode_ ? ") - WILL BE REMOVED ON SAVE" : ") - REMOVED FOR NEW ARRANGEMENT"),
                        juce::dontSendNotification);
                    currentTracksHeaderLabel_.setColour(juce::Label::textColourId, AppTheme::dangerRed);
                    currentTracksBox_.setColour(juce::TextEditor::textColourId,
                                                AppTheme::textMuted.withAlpha(0.55f));
                } else {
                    currentTracksHeaderLabel_.setText(
                        (isEditMode_ ? "CURRENT TRACKS (" : "COPIED TRACKS (") +
                            juce::String(originalArr_.tracks.size()) + ")",
                        juce::dontSendNotification);
                    currentTracksHeaderLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
                    currentTracksBox_.setColour(juce::TextEditor::textColourId, AppTheme::textLight);
                }
                currentTracksBox_.setText(formatTrackListLines(originalArr_.tracks), false);
            }
            currentTracksBox_.setCaretPosition(0);
        }

        if (showRemoveBtn) {
            if (tracksCleared_) {
                removeCurrentTracksButton_.setButtonText("Undo Remove");
                removeCurrentTracksButton_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel);
                removeCurrentTracksButton_.setTooltip(isEditMode_
                                                          ? "Keep the current attached tracks"
                                                          : "Keep the copied audio tracks in this new arrangement");
            } else {
                removeCurrentTracksButton_.setButtonText(isEditMode_ ? "Remove Current Tracks" : "Remove Copied Tracks");
                removeCurrentTracksButton_.setColour(juce::TextButton::buttonColourId, AppTheme::dangerRed);
                removeCurrentTracksButton_.setTooltip(
                    isEditMode_
                        ? "Mark all currently attached tracks to be removed when you click Save Changes"
                        : "Create this new arrangement without audio tracks (original arrangement is untouched)");
            }
        }

        if (visibilityChanged) {
            resized();
            repaint();
        }
    }

    void setExtractionUiRunning(bool running) {
        extractionActive_ = running;
        dirEditor_.setEnabled(!running);
        browseButton_.setEnabled(!running);
        clearDirButton_.setEnabled(!running && dirEditor_.getText().trim().isNotEmpty());
        removeCurrentTracksButton_.setEnabled(!running);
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
                        safeThis->pendingImportedTracks_.clear();
                        safeThis->refreshTracksPanel();
                        safeThis->setStatusMessage(juce::String::fromUTF8(insp.error->c_str()),
                                                   AppTheme::dangerRed, true);
                        safeThis->confirmButton_.setEnabled(false);
                        return;
                    }

                    safeThis->pendingImportedTracks_ = insp.tracks;
                    safeThis->refreshTracksPanel();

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

        chooser_ = std::make_unique<juce::FileChooser>("Select Folder to Import Tracks", startDir);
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
                safeThis->pendingImportedTracks_.clear();
                safeThis->refreshTracksPanel();
                safeThis->setStatusMessage(*insp.error, AppTheme::dangerRed, true);
                safeThis->confirmButton_.setEnabled(false);
            } else {
                safeThis->pendingImportedTracks_ = insp.tracks;
                safeThis->refreshTracksPanel();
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

    void finishConfirmSelection(SongArrangement arr,
                                bool filesReplacedOrRenamed,
                                const juce::String& warningStatus) {
        if (anchorWaveform_) {
            anchorWaveform_->stopPreview(true);
        }
        if (onConfirm_) {
            onConfirm_(std::move(arr), filesReplacedOrRenamed, warningStatus);
        }
        closeDialog();
    }

    void confirmSelection() {
        hideDropdown();
        auto dirText = dirEditor_.getText().trim();
        const bool hasInitialTracks = !originalArr_.tracks.empty();
        const bool dirChanged = dirText.isNotEmpty() && (!hasInitialTracks || dirText != initialDir_);
        const bool willReplaceExistingTracks = isEditMode_ &&
                                               hasInitialTracks &&
                                               dirText.isNotEmpty() &&
                                               dirChanged;
        const bool willRemoveExistingTracks = isEditMode_ &&
                                              hasInitialTracks &&
                                              dirText.isEmpty() &&
                                              tracksCleared_;

        SongArrangement arr = originalArr_;
        if (!isEditMode_) {
            arr.id = std::nullopt;
        }
        arr.name = nameEditor_.getText().trim().toStdString();
        if (arr.name.empty()) arr.name = "Main";
        arr.clickOnly = false;
        int parsedTempo = tempoEditor_.getText().trim().getIntValue();
        arr.tempo = (parsedTempo > 0) ? std::clamp(parsedTempo, 20, 300) : 120;
        arr.key = keyBox_.getText().toStdString();
        if (arr.key.empty()) arr.key = "C";
        arr.timeSignature = timeSigBox_.getText().toStdString();
        if (arr.timeSignature.empty()) arr.timeSignature = "4/4";

        juce::String warningStatus;
        bool filesReplacedOrRenamed = (isEditMode_ && arr.name != originalArr_.name);

        if (dirText.isEmpty()) {
            if (!hasInitialTracks || tracksCleared_) {
                if (!arr.tracks.empty()) {
                    filesReplacedOrRenamed = true;
                }
                arr.tracks.clear();
            } else {
                for (auto& track : arr.tracks) {
                    track.trackKey = arr.key;
                }
                if (!isEditMode_) {
                    filesReplacedOrRenamed = true;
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

        // Build finalized sections (without mutating live dialog state in case user cancels replace confirmation)
        std::vector<SongSection> finalSections = sections_;
        if (editingRow_ >= 0 && editingRow_ < static_cast<int>(finalSections.size()) && rowsContent_) {
            std::string secName = findCanonicalSectionName(rowsContent_->getFilterText());
            int bars = rowsContent_->getBarsValue();
            if (!secName.empty() && bars > 0) {
                finalSections[static_cast<size_t>(editingRow_)].name = secName;
                finalSections[static_cast<size_t>(editingRow_)].direction = rowsContent_->getDirectionText();
                finalSections[static_cast<size_t>(editingRow_)].midiCue = rowsContent_->getMidiCueSerialized();
                finalSections[static_cast<size_t>(editingRow_)].lengthBars = bars;
                rowsContent_->getClickSubdivisionValues(finalSections[static_cast<size_t>(editingRow_)].clickEighths,
                                                        finalSections[static_cast<size_t>(editingRow_)].clickSixteenths);
            }
        } else if (rowsContent_) {
            std::string pendingName = findCanonicalSectionName(rowsContent_->getFilterText());
            int pendingBars = rowsContent_->getBarsValue();
            if (!pendingName.empty() && pendingBars > 0) {
                SongSection sec;
                sec.name = pendingName;
                sec.direction = rowsContent_->getDirectionText();
                sec.midiCue = rowsContent_->getMidiCueSerialized();
                sec.lengthBars = pendingBars;
                rowsContent_->getClickSubdivisionValues(sec.clickEighths, sec.clickSixteenths);
                sec.orderIndex = static_cast<int>(finalSections.size());
                finalSections.push_back(std::move(sec));
            }
        }
        for (size_t i = 0; i < finalSections.size(); ++i) {
            finalSections[i].orderIndex = static_cast<int>(i);
        }
        std::string preSongErr;
        if (!validatePreSongPlacement(finalSections, preSongErr)) {
            setActiveTab(0);
            sectionErrorLabel_.setColour(juce::Label::textColourId, AppTheme::dangerRed);
            sectionErrorLabel_.setText(juce::String::fromUTF8(preSongErr.c_str()), juce::dontSendNotification);
            return;
        }
        arr.sections = std::move(finalSections);
        arr.chordFlow.clear();

        // Build finalized tempo & meter map points
        std::vector<TempoPoint> finalTempoPoints = tempoPoints_;
        if (editingTempoRow_ >= 0 && editingTempoRow_ < static_cast<int>(finalTempoPoints.size()) && tempoRowsContent_) {
            const int bar = tempoRowsContent_->getBarValue();
            const std::string timeSig = tempoRowsContent_->getTimeSignatureValue();
            const bool hasMeter = !timeSig.empty();
            const double beat = hasMeter ? 1.0 : tempoRowsContent_->getBeatValue();
            const bool hasTempo = tempoRowsContent_->hasTempoInput();
            const double bpm = hasTempo ? tempoRowsContent_->getBpmValue() : 0.0;
            const bool isRamp = hasTempo && tempoRowsContent_->isRampSelected();
            const double rampBars = isRamp ? tempoRowsContent_->getRampBarsValue() : 0.0;
            const int maxBeat = getCurrentPulseCountPerBar(bar);
            const bool tempoValid = !hasTempo || (bpm >= 20.0 && bpm <= 300.0 && (!isRamp || rampBars > 0.0));
            if (bar >= 1 && (hasTempo || hasMeter) && tempoValid &&
                beat >= 1.0 && beat < static_cast<double>(maxBeat) + 1.0) {
                auto& pt = finalTempoPoints[static_cast<size_t>(editingTempoRow_)];
                pt.bar = bar;
                pt.beat = beat;
                pt.bpm = hasTempo ? bpm : 0.0;
                pt.rampBars = hasTempo ? rampBars : 0.0;
                pt.timeSignature = timeSig;
            }
        } else if (tempoRowsContent_ && tempoRowsContent_->hasDraftEntry()) {
            const int bar = tempoRowsContent_->getBarValue();
            const std::string timeSig = tempoRowsContent_->getTimeSignatureValue();
            const bool hasMeter = !timeSig.empty();
            const double beat = hasMeter ? 1.0 : tempoRowsContent_->getBeatValue();
            const bool hasTempo = tempoRowsContent_->hasTempoInput();
            const double bpm = hasTempo ? tempoRowsContent_->getBpmValue() : 0.0;
            const bool isRamp = hasTempo && tempoRowsContent_->isRampSelected();
            const double rampBars = isRamp ? tempoRowsContent_->getRampBarsValue() : 0.0;
            const int maxBeat = getCurrentPulseCountPerBar(bar);
            const bool tempoValid = !hasTempo || (bpm >= 20.0 && bpm <= 300.0 && (!isRamp || rampBars > 0.0));
            if (bar >= 1 && (hasTempo || hasMeter) && tempoValid &&
                beat >= 1.0 && beat < static_cast<double>(maxBeat) + 1.0) {
                TempoPoint pt;
                pt.bar = bar;
                pt.beat = beat;
                pt.bpm = hasTempo ? bpm : 0.0;
                pt.rampBars = hasTempo ? rampBars : 0.0;
                pt.timeSignature = timeSig;
                finalTempoPoints.push_back(pt);
            }
        }
        std::sort(finalTempoPoints.begin(), finalTempoPoints.end(), [](const TempoPoint& a, const TempoPoint& b) {
            if (a.bar != b.bar) return a.bar < b.bar;
            return a.beat < b.beat;
        });
        for (size_t i = 0; i < finalTempoPoints.size(); ++i) {
            finalTempoPoints[i].orderIndex = static_cast<int>(i);
        }
        arr.tempoPoints = std::move(finalTempoPoints);
        arr.audioAnchorSeconds = std::max(0.0, audioAnchorSeconds_);
        arr.audioAnchorBar = std::max(1, audioAnchorBar_);

        if (willRemoveExistingTracks) {
            const size_t oldCount = originalArr_.tracks.size();
            juce::String msg = "Saving will remove all " +
                               juce::String(oldCount) + (oldCount == 1 ? " attached track" : " attached tracks") +
                               " from this arrangement and delete " +
                               (oldCount == 1 ? "its stored audio file" : "their stored audio files") +
                               ".\n\nDo you want to continue?";
            juce::Component::SafePointer<ArrangementDialogContent> safeThis(this);
            juce::AlertWindow::showOkCancelBox(
                juce::MessageBoxIconType::WarningIcon,
                "Remove Current Tracks?",
                msg,
                "Remove Tracks",
                "Cancel",
                this,
                juce::ModalCallbackFunction::create(
                    [safeThis,
                     pendingArr = std::move(arr),
                     filesReplacedOrRenamed,
                     warningStatus](int result) mutable {
                        if (safeThis == nullptr || result == 0) return;
                        safeThis->finishConfirmSelection(std::move(pendingArr),
                                                         filesReplacedOrRenamed,
                                                         warningStatus);
                    }));
            return;
        }

        if (willReplaceExistingTracks) {
            const size_t oldCount = originalArr_.tracks.size();
            const size_t newCount = arr.tracks.size();
            juce::String msg = "Saving with a new folder will replace the " +
                               juce::String(oldCount) + (oldCount == 1 ? " existing track" : " existing tracks") +
                               " in this arrangement with " +
                               juce::String(newCount) + (newCount == 1 ? " new track" : " new tracks") +
                               ".\n\nExisting audio files for this arrangement will be replaced. Do you want to continue?";
            juce::Component::SafePointer<ArrangementDialogContent> safeThis(this);
            juce::AlertWindow::showOkCancelBox(
                juce::MessageBoxIconType::WarningIcon,
                "Replace Existing Tracks?",
                msg,
                "Replace Tracks",
                "Cancel",
                this,
                juce::ModalCallbackFunction::create(
                    [safeThis,
                     pendingArr = std::move(arr),
                     filesReplacedOrRenamed,
                     warningStatus](int result) mutable {
                        if (safeThis == nullptr || result == 0) return;
                        safeThis->finishConfirmSelection(std::move(pendingArr),
                                                         filesReplacedOrRenamed,
                                                         warningStatus);
                    }));
            return;
        }

        finishConfirmSelection(std::move(arr), filesReplacedOrRenamed, warningStatus);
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

} // namespace

std::unique_ptr<juce::Component> ArrangementEditorDialog::createContent(
    AudioEngine& audioEngine,
    bool editMode,
    const SongArrangement& initialArr,
    const juce::String& initialDir,
    std::vector<ArrangementSectionCopySource> copySources,
    std::string songChordSheetPath,
    ConfirmCallback onConfirm) {
    return std::make_unique<ArrangementDialogContent>(
        audioEngine,
        editMode,
        initialArr,
        initialDir,
        std::move(copySources),
        std::move(songChordSheetPath),
        std::move(onConfirm));
}

void ArrangementEditorDialog::launchAsync(
    juce::Component* parentToCentreAround,
    AudioEngine& audioEngine,
    bool editMode,
    const SongArrangement& initialArr,
    const juce::String& initialDir,
    std::vector<ArrangementSectionCopySource> copySources,
    std::string songChordSheetPath,
    ConfirmCallback onConfirm) {
    auto content = createContent(
        audioEngine,
        editMode,
        initialArr,
        initialDir,
        std::move(copySources),
        std::move(songChordSheetPath),
        std::move(onConfirm));

    juce::DialogWindow::LaunchOptions options;
    options.dialogTitle = editMode ? "Edit Arrangement" : "Add Arrangement";
    options.content.setOwned(content.release());
    options.componentToCentreAround = parentToCentreAround;
    options.dialogBackgroundColour = AppTheme::bgDark;
    options.escapeKeyTriggersCloseButton = true;
    options.useNativeTitleBar = true;
    options.resizable = false;
    options.launchAsync();
}

} // namespace tracks
