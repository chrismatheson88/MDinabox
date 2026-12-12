#include "SetlistPrintDialogComponent.h"
#include "../../Common/AppTheme.h"
#include "../../Common/MacPrintHelper.h"
#include "../../Services/ChordProPrintExporter.h"
#include "../../Services/ChordProService.h"
#include <algorithm>
#include <cmath>

namespace tracks {

// ============================================================================
// StackedSetCanvas: Vertically stacks A4 pages for all included songs in a set
// ============================================================================
class SetlistPrintDialogComponent::StackedSetCanvas : public juce::Component {
public:
    struct PageSlot {
        int itemIndex = -1;
        int localPageIndex = 0;
        int globalPageNumber = 1;
        int totalPages = 1;
    };

    explicit StackedSetCanvas(SetlistPrintDialogComponent& owner) : owner_(owner) {
        setOpaque(true);
    }

    void setSlots(std::vector<PageSlot> slots, int viewportWidth) {
        slots_ = std::move(slots);
        updateSize(std::max(340, viewportWidth));
        repaint();
    }

    void updateSize(int viewportWidth) {
        const float availW = static_cast<float>(std::max(320, viewportWidth - 40));
        displayScale_ = std::clamp(availW / PrintableA4SheetEngine::kA4W, 0.54f, 1.28f);
        const int numPages = std::max(1, static_cast<int>(slots_.size()));
        const float scaledH = PrintableA4SheetEngine::kA4H * displayScale_;
        const int totalH = static_cast<int>(std::ceil(kTopPad * 2.0f +
            static_cast<float>(numPages) * scaledH +
            static_cast<float>(std::max(0, numPages - 1)) * kPageGap));
        setSize(std::max(viewportWidth,
                         static_cast<int>(std::ceil(PrintableA4SheetEngine::kA4W * displayScale_)) + 32),
                std::max(totalH, 320));
    }

    int getPageTopY(int globalPageIndex) const {
        if (globalPageIndex < 0 || globalPageIndex >= static_cast<int>(slots_.size())) return 0;
        const float scaledH = PrintableA4SheetEngine::kA4H * displayScale_;
        return std::max(0, static_cast<int>(std::floor(
            kTopPad + static_cast<float>(globalPageIndex) * (scaledH + kPageGap) - 10.0f)));
    }

    int getTotalPageCount() const {
        return static_cast<int>(slots_.size());
    }

    const std::vector<PageSlot>& getSlots() const { return slots_; }

    void paint(juce::Graphics& g) override {
        g.fillAll(juce::Colour(0xFF1A1E29));

        if (slots_.empty()) {
            g.setColour(AppTheme::textMuted);
            g.setFont(juce::FontOptions(14.5f));
            g.drawText("No chord sheets included in this set.\nAttach ChordPro charts in Library or enable songs on the left.",
                       getLocalBounds().reduced(32),
                       juce::Justification::centred, true);
            return;
        }

        const float scaledW = PrintableA4SheetEngine::kA4W * displayScale_;
        const float scaledH = PrintableA4SheetEngine::kA4H * displayScale_;
        const float sheetX = std::max(16.0f, (static_cast<float>(getWidth()) - scaledW) * 0.5f);
        const auto clip = g.getClipBounds().toFloat();
        const int selectedIdx = owner_.selectedIndex_;

        for (size_t i = 0; i < slots_.size(); ++i) {
            const auto& slot = slots_[i];
            if (slot.itemIndex < 0 || slot.itemIndex >= static_cast<int>(owner_.items_.size())) continue;

            const float sheetY = kTopPad + static_cast<float>(i) * (scaledH + kPageGap);
            juce::Rectangle<float> paperRect(sheetX, sheetY, scaledW, scaledH);
            if (paperRect.getBottom() < clip.getY() - 24.0f || paperRect.getY() > clip.getBottom() + 24.0f) {
                continue;
            }

            // Realistic paper shadow
            g.setColour(juce::Colours::black.withAlpha(0.32f));
            g.fillRoundedRectangle(paperRect.translated(0.0f, 5.0f).expanded(2.0f), 3.0f);
            g.setColour(juce::Colours::black.withAlpha(0.18f));
            g.fillRoundedRectangle(paperRect.translated(0.0f, 10.0f).expanded(5.0f), 5.0f);

            // White A4 sheet
            g.setColour(juce::Colours::white);
            g.fillRect(paperRect);

            const auto& item = owner_.items_[static_cast<size_t>(slot.itemIndex)];
            const juce::String footer = (slot.totalPages > 1)
                ? ("Page " + juce::String(slot.globalPageNumber) + " of " + juce::String(slot.totalPages))
                : juce::String{};

            {
                juce::Graphics::ScopedSaveState s(g);
                g.reduceClipRegion(paperRect.toNearestInt());
                g.addTransform(juce::AffineTransform::scale(displayScale_).translated(sheetX, sheetY));
                item.engine.drawPageInA4Points(g, slot.localPageIndex, footer);
            }

            // Highlight ring around currently selected song's pages
            if (slot.itemIndex == selectedIdx) {
                g.setColour(AppTheme::primaryBlue.withAlpha(0.85f));
                g.drawRect(paperRect.expanded(1.5f), 2.2f);
            } else {
                g.setColour(juce::Colour(0xFF334155).withAlpha(0.45f));
                g.drawRect(paperRect, 1.0f);
            }
        }
    }

    void mouseDown(const juce::MouseEvent& e) override {
        if (slots_.empty()) return;
        const float scaledH = PrintableA4SheetEngine::kA4H * displayScale_;
        const float y = static_cast<float>(e.y);
        for (size_t i = 0; i < slots_.size(); ++i) {
            const float sheetY = kTopPad + static_cast<float>(i) * (scaledH + kPageGap);
            if (y >= sheetY - 4.0f && y <= sheetY + scaledH + 4.0f) {
                if (slots_[i].itemIndex != owner_.selectedIndex_) {
                    owner_.selectSong(slots_[i].itemIndex, false);
                }
                break;
            }
        }
    }

private:
    static constexpr float kTopPad = 20.0f;
    static constexpr float kPageGap = 22.0f;

    SetlistPrintDialogComponent& owner_;
    std::vector<PageSlot> slots_;
    float displayScale_ = 1.0f;
};

// ============================================================================
// SetlistPrintDialogComponent
// ============================================================================
SetlistPrintDialogComponent::SetlistPrintDialogComponent(const Setlist& setlist, DatabaseService& db)
    : setlist_(setlist), db_(db) {
    setOpaque(true);
    setWantsKeyboardFocus(true);

    // Top header buttons
    printPdfBtn_.setWantsKeyboardFocus(false);
    printPdfBtn_.setColour(juce::TextButton::buttonColourId, AppTheme::accentGreen.darker(0.18f));
    printPdfBtn_.setTooltip("Print or Save all included songs as a single combined A4 PDF (Cmd+P)");
    printPdfBtn_.onClick = [this]() { printPacket(); };
    addAndMakeVisible(printPdfBtn_);

    closeBtn_.setWantsKeyboardFocus(false);
    closeBtn_.setColour(juce::TextButton::buttonColourId, AppTheme::primaryBlue);
    closeBtn_.onClick = [this]() {
        if (onCloseClicked) onCloseClicked();
    };
    addAndMakeVisible(closeBtn_);

    // Left sidebar
    sidebarTitleLabel_.setFont(juce::FontOptions(11.0f, juce::Font::bold));
    sidebarTitleLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
    addAndMakeVisible(sidebarTitleLabel_);

    songListBox_.setModel(this);
    songListBox_.setRowHeight(54);
    songListBox_.setColour(juce::ListBox::backgroundColourId, juce::Colour(0xFF141720));
    addAndMakeVisible(songListBox_);

    // Right per-song controls (Row 1)
    keyLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
    keyLabel_.setFont(juce::FontOptions(12.5f, juce::Font::bold));
    keyLabel_.setJustificationType(juce::Justification::centredRight);
    addAndMakeVisible(keyLabel_);

    const auto& keys = ChordSheetLayoutHelpers::standardKeys();
    for (size_t i = 0; i < keys.size(); ++i) {
        keyCombo_.addItem(keys[i], static_cast<int>(i + 1));
    }
    keyCombo_.onChange = [this]() {
        if (updatingControls_) return;
        const std::string chosen = keyCombo_.getText().toStdString();
        if (!chosen.empty()) {
            setSelectedSongKey(chosen);
        }
    };
    addAndMakeVisible(keyCombo_);

    transposeDownBtn_.setWantsKeyboardFocus(false);
    transposeDownBtn_.setTooltip("Transpose this song down 1 semitone for printing");
    transposeDownBtn_.onClick = [this]() {
        if (selectedIndex_ < 0 || selectedIndex_ >= static_cast<int>(items_.size())) return;
        const std::string nextKey = ChordProParser::transposeKeyName(
            items_[static_cast<size_t>(selectedIndex_)].resolvedKey, -1);
        if (!nextKey.empty()) setSelectedSongKey(nextKey);
    };
    addAndMakeVisible(transposeDownBtn_);

    transposeUpBtn_.setWantsKeyboardFocus(false);
    transposeUpBtn_.setTooltip("Transpose this song up 1 semitone for printing");
    transposeUpBtn_.onClick = [this]() {
        if (selectedIndex_ < 0 || selectedIndex_ >= static_cast<int>(items_.size())) return;
        const std::string nextKey = ChordProParser::transposeKeyName(
            items_[static_cast<size_t>(selectedIndex_)].resolvedKey, 1);
        if (!nextKey.empty()) setSelectedSongKey(nextKey);
    };
    addAndMakeVisible(transposeUpBtn_);

    resetKeyBtn_.setWantsKeyboardFocus(false);
    resetKeyBtn_.setTooltip("Reset print key back to this setlist song's key");
    resetKeyBtn_.onClick = [this]() {
        if (selectedIndex_ < 0 || selectedIndex_ >= static_cast<int>(items_.size())) return;
        setSelectedSongKey(items_[static_cast<size_t>(selectedIndex_)].setEffectiveKey);
    };
    addAndMakeVisible(resetKeyBtn_);

    capoLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
    capoLabel_.setFont(juce::FontOptions(12.5f, juce::Font::bold));
    capoLabel_.setJustificationType(juce::Justification::centredRight);
    addAndMakeVisible(capoLabel_);

    capoCombo_.setTooltip("Show capo'd chords in brackets after each chord for this song");
    capoCombo_.onChange = [this]() {
        if (updatingControls_) return;
        const int id = capoCombo_.getSelectedId();
        setSelectedSongCapoFret(id > 1 ? (id - 1) : 0);
    };
    addAndMakeVisible(capoCombo_);

    saveToSongBtn_.setWantsKeyboardFocus(false);
    saveToSongBtn_.setColour(juce::TextButton::buttonColourId, AppTheme::primaryBlue.darker(0.12f));
    saveToSongBtn_.setTooltip("Promote this song's printable Columns, Text Size, and Capo settings to its permanent Library defaults");
    saveToSongBtn_.onClick = [this]() { saveSelectedSongSettingsToLibrary(); };
    addAndMakeVisible(saveToSongBtn_);

    resetOverridesBtn_.setWantsKeyboardFocus(false);
    resetOverridesBtn_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel.brighter(0.10f));
    resetOverridesBtn_.setTooltip("Clear set-specific print overrides and revert to this song's Library defaults");
    resetOverridesBtn_.onClick = [this]() { resetSelectedSongOverrides(); };
    addAndMakeVisible(resetOverridesBtn_);

    // Right per-song controls (Row 2)
    fontDownBtn_.setWantsKeyboardFocus(false);
    fontDownBtn_.setTooltip("Decrease print text size for selected song");
    fontDownBtn_.onClick = [this]() {
        setSelectedSongFontSizePt(getSelectedSongFontSizePt() - 0.6f);
    };
    addAndMakeVisible(fontDownBtn_);

    fontUpBtn_.setWantsKeyboardFocus(false);
    fontUpBtn_.setTooltip("Increase print text size for selected song");
    fontUpBtn_.onClick = [this]() {
        setSelectedSongFontSizePt(getSelectedSongFontSizePt() + 0.6f);
    };
    addAndMakeVisible(fontUpBtn_);

    twoColToggle_.setWantsKeyboardFocus(false);
    twoColToggle_.setTooltip("Toggle 2-column A4 layout for selected song");
    twoColToggle_.onClick = [this]() {
        setSelectedSongColumns(twoColToggle_.getToggleState());
    };
    addAndMakeVisible(twoColToggle_);

    fitOnePageBtn_.setWantsKeyboardFocus(false);
    fitOnePageBtn_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel.brighter(0.10f));
    fitOnePageBtn_.setTooltip("Shrink print text size for selected song so it fits onto 1 A4 page");
    fitOnePageBtn_.onClick = [this]() { fitSelectedSongToOnePage(); };
    addAndMakeVisible(fitOnePageBtn_);

    songPageBadgeLabel_.setFont(juce::FontOptions(11.5f, juce::Font::bold));
    songPageBadgeLabel_.setJustificationType(juce::Justification::centredLeft);
    addAndMakeVisible(songPageBadgeLabel_);

    selectedSongStatusLabel_.setFont(juce::FontOptions(11.5f, juce::Font::bold));
    selectedSongStatusLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
    selectedSongStatusLabel_.setJustificationType(juce::Justification::centredRight);
    addAndMakeVisible(selectedSongStatusLabel_);

    // Stacked A4 canvas & viewport
    stackedCanvas_ = std::make_unique<StackedSetCanvas>(*this);
    viewport_.setViewedComponent(stackedCanvas_.get(), false);
    viewport_.setScrollBarsShown(true, false);
    addAndMakeVisible(viewport_);

    loadSetlistItems();
}

SetlistPrintDialogComponent::~SetlistPrintDialogComponent() {
    songListBox_.setModel(nullptr);
}

void SetlistPrintDialogComponent::loadSetlistItems() {
    items_.clear();
    items_.reserve(setlist_.entries.size());

    for (size_t i = 0; i < setlist_.entries.size(); ++i) {
        items_.emplace_back();
        auto& item = items_.back();
        item.entry = setlist_.entries[i];
        if (!item.entry.song.has_value()) {
            item.entry.song = db_.loadSong(item.entry.songId);
        }

        const auto& songOpt = item.entry.song;
        item.title = songOpt.has_value() && !songOpt->title.empty() ? songOpt->title : "Untitled Song";
        item.artist = songOpt.has_value() ? songOpt->artist : "";
        item.tempo = std::to_string(item.entry.getEffectiveTempo());
        item.timeSig = item.entry.getEffectiveTimeSignature();
        item.setEffectiveKey = item.entry.getEffectiveKey();
        if (item.setEffectiveKey.empty()) item.setEffectiveKey = "C";

        const std::string effChartPath = item.entry.getEffectiveChordSheetPath();
        if (!effChartPath.empty()) {
            auto textOpt = ChordProService::readChordSheetText(effChartPath);
            if (textOpt.has_value() && !textOpt->empty()) {
                item.document = ChordProParser::parse(*textOpt);
                item.hasChart = true;
            }
        }

        item.baseKey = (item.hasChart && !item.document.key.empty())
            ? item.document.key
            : item.setEffectiveKey;
        if (item.baseKey.empty()) item.baseKey = "C";
    }

    for (size_t i = 0; i < items_.size(); ++i) {
        rebuildItemLayout(items_[i], static_cast<int>(i));
    }

    // Select first song with a chord sheet (or song 0 if none have charts)
    selectedIndex_ = -1;
    for (size_t i = 0; i < items_.size(); ++i) {
        if (items_[i].hasChart && items_[i].entry.printIncluded) {
            selectedIndex_ = static_cast<int>(i);
            break;
        }
    }
    if (selectedIndex_ < 0 && !items_.empty()) {
        selectedIndex_ = 0;
    }

    songListBox_.updateContent();
    if (selectedIndex_ >= 0) {
        songListBox_.selectRow(selectedIndex_, true, true);
    }

    rebuildStackedPacket(false);
    syncPerSongControls();
    updatePacketSummary();
}

void SetlistPrintDialogComponent::rebuildItemLayout(SongPrintItem& item, int songIndex) {
    const SongPrintSettings eff = item.entry.getEffectivePrintSettings();
    item.resolvedKey = !eff.key.empty() ? eff.key : item.setEffectiveKey;
    item.resolvedCapoFret = std::clamp(eff.capoFret, 0, 11);
    item.resolvedFontSizePt = (eff.fontSizePt > 0.0f)
        ? std::clamp(eff.fontSizePt, 7.0f, 15.0f)
        : ChordProPrintExporter::viewerFontToPrintFontPt(15.0f);

    if (!item.hasChart) {
        item.resolvedTwoColumns = (eff.columns == 2);
        item.pageCount = 0;
        return;
    }

    const int transposeSemi = ChordProParser::semitonesBetweenKeys(item.baseKey, item.resolvedKey);
    const bool preferFlats = ChordProParser::keyPrefersFlats(item.resolvedKey);
    const std::string capoKey = (item.resolvedCapoFret > 0)
        ? ChordProParser::transposeKeyName(item.resolvedKey, -item.resolvedCapoFret)
        : std::string{};
    const bool capoPreferFlats = ChordProParser::keyPrefersFlats(capoKey);

    PrintableA4SheetEngine::Config cfg;
    cfg.doc = &item.document;
    cfg.title = item.title;
    cfg.artist = item.artist;
    cfg.baseKey = item.baseKey;
    cfg.displayedKey = item.resolvedKey;
    cfg.tempo = item.tempo;
    cfg.timeSig = item.timeSig;
    cfg.transposeSemitones = transposeSemi;
    cfg.preferFlats = preferFlats;
    cfg.capoFret = item.resolvedCapoFret;
    cfg.capoKey = capoKey;
    cfg.capoPreferFlats = capoPreferFlats;
    cfg.printFontPt = item.resolvedFontSizePt;
    cfg.songNumber = songIndex + 1;
    if (const auto* arr = item.entry.getSelectedArrangement(); arr != nullptr) {
        cfg.chordFlow = arr->getEffectiveChordFlow();
    } else if (item.entry.song.has_value()) {
        for (const auto& candidate : item.entry.song->arrangements) {
            const std::string effFlow = candidate.getEffectiveChordFlow();
            if (!effFlow.empty()) {
                cfg.chordFlow = effFlow;
                break;
            }
        }
    }

    if (eff.columns == 1 || eff.columns == 2) {
        item.resolvedTwoColumns = (eff.columns == 2);
    } else {
        // Auto smart fit: default to 2 columns if 1 column would not fit on a single A4 portrait sheet
        const int singleColPages = item.engine.countPagesForLayout(cfg, false);
        item.resolvedTwoColumns = (singleColPages > 1);
    }

    cfg.twoColumns = item.resolvedTwoColumns;
    item.engine.build(cfg);
    item.pageCount = item.engine.getPageCount();
}

void SetlistPrintDialogComponent::rebuildStackedPacket(bool preserveScroll) {
    const int prevScrollY = viewport_.getViewPositionY();

    std::vector<StackedSetCanvas::PageSlot> slots;
    for (size_t i = 0; i < items_.size(); ++i) {
        auto& item = items_[i];
        if (!item.hasChart || !item.entry.printIncluded || item.pageCount <= 0) {
            item.firstGlobalPageIndex = -1;
            continue;
        }
        item.firstGlobalPageIndex = static_cast<int>(slots.size());
        for (int p = 0; p < item.pageCount; ++p) {
            StackedSetCanvas::PageSlot slot;
            slot.itemIndex = static_cast<int>(i);
            slot.localPageIndex = p;
            slots.push_back(slot);
        }
    }

    const int totalPages = static_cast<int>(slots.size());
    for (size_t i = 0; i < slots.size(); ++i) {
        slots[i].globalPageNumber = static_cast<int>(i + 1);
        slots[i].totalPages = totalPages;
    }

    const int viewW = std::max(340, viewport_.getWidth() - viewport_.getScrollBarThickness() - 2);
    if (stackedCanvas_) {
        stackedCanvas_->setSlots(std::move(slots), viewW);
    }
    if (preserveScroll) {
        viewport_.setViewPosition(0, prevScrollY);
    }
    updatePacketSummary();
}

void SetlistPrintDialogComponent::persistEntryOverrides(int index) {
    if (index < 0 || index >= static_cast<int>(items_.size())) return;
    const auto& entry = items_[static_cast<size_t>(index)].entry;
    if (entry.id.has_value()) {
        try {
            db_.updateSetlistItemPrintSettings(*entry.id, entry);
        } catch (...) {
        }
    }
    if (onEntryPrintSettingsChanged) {
        onEntryPrintSettingsChanged(index, entry);
    }
}

void SetlistPrintDialogComponent::selectSong(int index, bool scrollToPage) {
    if (index < 0 || index >= static_cast<int>(items_.size())) return;
    selectedIndex_ = index;
    songListBox_.selectRow(selectedIndex_, true, true);
    songListBox_.repaint();
    syncPerSongControls();
    if (stackedCanvas_) stackedCanvas_->repaint();
    if (scrollToPage) {
        jumpToSongPage(selectedIndex_);
    }
}

void SetlistPrintDialogComponent::jumpToSongPage(int index) {
    if (!stackedCanvas_ || index < 0 || index >= static_cast<int>(items_.size())) return;
    const int firstPage = items_[static_cast<size_t>(index)].firstGlobalPageIndex;
    if (firstPage >= 0) {
        const int targetY = stackedCanvas_->getPageTopY(firstPage);
        viewport_.setViewPosition(0, targetY);
    }
}

int SetlistPrintDialogComponent::getTotalPacketPageCount() const {
    return stackedCanvas_ ? stackedCanvas_->getTotalPageCount() : 0;
}

int SetlistPrintDialogComponent::getSongPageCount(int index) const {
    if (index < 0 || index >= static_cast<int>(items_.size())) return 0;
    return items_[static_cast<size_t>(index)].pageCount;
}

bool SetlistPrintDialogComponent::isSongIncluded(int index) const {
    if (index < 0 || index >= static_cast<int>(items_.size())) return false;
    return items_[static_cast<size_t>(index)].entry.printIncluded;
}

void SetlistPrintDialogComponent::setSongIncluded(int index, bool included) {
    if (index < 0 || index >= static_cast<int>(items_.size())) return;
    auto& item = items_[static_cast<size_t>(index)];
    if (!item.hasChart) return;
    if (item.entry.printIncluded == included) return;
    item.entry.printIncluded = included;
    persistEntryOverrides(index);
    rebuildStackedPacket(true);
    songListBox_.repaintRow(index);
    if (index == selectedIndex_) {
        syncPerSongControls();
    }
}

bool SetlistPrintDialogComponent::isSelectedSongTwoColumns() const {
    if (selectedIndex_ < 0 || selectedIndex_ >= static_cast<int>(items_.size())) return false;
    return items_[static_cast<size_t>(selectedIndex_)].resolvedTwoColumns;
}

void SetlistPrintDialogComponent::setSelectedSongColumns(bool twoColumns) {
    if (selectedIndex_ < 0 || selectedIndex_ >= static_cast<int>(items_.size())) return;
    auto& item = items_[static_cast<size_t>(selectedIndex_)];
    if (!item.hasChart) return;
    item.entry.printColumnsOverride = twoColumns ? 2 : 1;
    rebuildItemLayout(item, selectedIndex_);
    persistEntryOverrides(selectedIndex_);
    rebuildStackedPacket(true);
    songListBox_.repaintRow(selectedIndex_);
    syncPerSongControls();
}

float SetlistPrintDialogComponent::getSelectedSongFontSizePt() const {
    if (selectedIndex_ < 0 || selectedIndex_ >= static_cast<int>(items_.size())) return 10.5f;
    return items_[static_cast<size_t>(selectedIndex_)].resolvedFontSizePt;
}

void SetlistPrintDialogComponent::setSelectedSongFontSizePt(float pt) {
    if (selectedIndex_ < 0 || selectedIndex_ >= static_cast<int>(items_.size())) return;
    auto& item = items_[static_cast<size_t>(selectedIndex_)];
    if (!item.hasChart) return;
    const float clamped = std::clamp(pt, 7.0f, 15.0f);
    item.entry.printFontSizeOverride = clamped;
    rebuildItemLayout(item, selectedIndex_);
    persistEntryOverrides(selectedIndex_);
    rebuildStackedPacket(true);
    songListBox_.repaintRow(selectedIndex_);
    syncPerSongControls();
}

void SetlistPrintDialogComponent::fitSelectedSongToOnePage() {
    if (selectedIndex_ < 0 || selectedIndex_ >= static_cast<int>(items_.size())) return;
    auto& item = items_[static_cast<size_t>(selectedIndex_)];
    if (!item.hasChart || item.pageCount <= 1) return;

    float pt = item.resolvedFontSizePt;
    int guard = 0;
    while (item.pageCount > 1 && pt > 7.2f && guard++ < 16) {
        pt = std::max(7.2f, pt - 0.45f);
        item.entry.printFontSizeOverride = pt;
        rebuildItemLayout(item, selectedIndex_);
    }
    persistEntryOverrides(selectedIndex_);
    rebuildStackedPacket(true);
    songListBox_.repaintRow(selectedIndex_);
    syncPerSongControls();
}

int SetlistPrintDialogComponent::getSelectedSongCapoFret() const {
    if (selectedIndex_ < 0 || selectedIndex_ >= static_cast<int>(items_.size())) return 0;
    return items_[static_cast<size_t>(selectedIndex_)].resolvedCapoFret;
}

void SetlistPrintDialogComponent::setSelectedSongCapoFret(int fret) {
    if (selectedIndex_ < 0 || selectedIndex_ >= static_cast<int>(items_.size())) return;
    auto& item = items_[static_cast<size_t>(selectedIndex_)];
    if (!item.hasChart) return;
    item.entry.printCapoOverride = std::clamp(fret, 0, 11);
    rebuildItemLayout(item, selectedIndex_);
    persistEntryOverrides(selectedIndex_);
    rebuildStackedPacket(true);
    songListBox_.repaintRow(selectedIndex_);
    syncPerSongControls();
}

std::string SetlistPrintDialogComponent::getSelectedSongKey() const {
    if (selectedIndex_ < 0 || selectedIndex_ >= static_cast<int>(items_.size())) return "";
    return items_[static_cast<size_t>(selectedIndex_)].resolvedKey;
}

void SetlistPrintDialogComponent::setSelectedSongKey(const std::string& keyName) {
    if (selectedIndex_ < 0 || selectedIndex_ >= static_cast<int>(items_.size())) return;
    auto& item = items_[static_cast<size_t>(selectedIndex_)];
    if (!item.hasChart || keyName.empty()) return;

    if (keyName == item.setEffectiveKey) {
        item.entry.printKeyOverride.reset();
    } else {
        item.entry.printKeyOverride = keyName;
    }
    rebuildItemLayout(item, selectedIndex_);
    persistEntryOverrides(selectedIndex_);
    rebuildStackedPacket(true);
    songListBox_.repaintRow(selectedIndex_);
    syncPerSongControls();
}

bool SetlistPrintDialogComponent::selectedSongHasSetOverride() const {
    if (selectedIndex_ < 0 || selectedIndex_ >= static_cast<int>(items_.size())) return false;
    return items_[static_cast<size_t>(selectedIndex_)].entry.hasAnyPrintOverride();
}

void SetlistPrintDialogComponent::resetSelectedSongOverrides() {
    if (selectedIndex_ < 0 || selectedIndex_ >= static_cast<int>(items_.size())) return;
    auto& item = items_[static_cast<size_t>(selectedIndex_)];
    item.entry.printColumnsOverride.reset();
    item.entry.printFontSizeOverride.reset();
    item.entry.printCapoOverride.reset();
    item.entry.printKeyOverride.reset();
    rebuildItemLayout(item, selectedIndex_);
    persistEntryOverrides(selectedIndex_);
    rebuildStackedPacket(true);
    songListBox_.repaintRow(selectedIndex_);
    syncPerSongControls();
}

void SetlistPrintDialogComponent::saveSelectedSongSettingsToLibrary() {
    if (selectedIndex_ < 0 || selectedIndex_ >= static_cast<int>(items_.size())) return;
    auto& item = items_[static_cast<size_t>(selectedIndex_)];
    if (!item.hasChart || !item.entry.song.has_value()) return;

    SongPrintSettings newDefaults = item.entry.song->printSettings;
    if (item.entry.printColumnsOverride.has_value()) {
        newDefaults.columns = *item.entry.printColumnsOverride;
    } else {
        newDefaults.columns = item.resolvedTwoColumns ? 2 : 1;
    }
    if (item.entry.printFontSizeOverride.has_value()) {
        newDefaults.fontSizePt = *item.entry.printFontSizeOverride;
    } else {
        newDefaults.fontSizePt = item.resolvedFontSizePt;
    }
    newDefaults.capoFret = item.resolvedCapoFret;
    if (item.entry.printKeyOverride.has_value() && !item.entry.printKeyOverride->empty()) {
        newDefaults.key = *item.entry.printKeyOverride;
    }

    try {
        db_.updateSongPrintSettings(item.entry.songId, newDefaults);
    } catch (...) {
        return;
    }

    item.entry.song->printSettings = newDefaults;
    // Clear redundant set-level overrides now that they are saved as the song's Library defaults
    // (keep printKeyOverride only if it differs from the setlist entry's effective key)
    item.entry.printColumnsOverride.reset();
    item.entry.printFontSizeOverride.reset();
    item.entry.printCapoOverride.reset();

    // Also update any duplicate occurrences of the same song in this set that don't have their own overrides
    for (size_t i = 0; i < items_.size(); ++i) {
        if (items_[i].entry.songId == item.entry.songId && items_[i].entry.song.has_value()) {
            items_[i].entry.song->printSettings = newDefaults;
            rebuildItemLayout(items_[i], static_cast<int>(i));
        }
    }

    persistEntryOverrides(selectedIndex_);
    if (onSongPrintSettingsSaved) {
        onSongPrintSettingsSaved(item.entry.songId, newDefaults);
    }
    rebuildStackedPacket(true);
    songListBox_.repaint();
    syncPerSongControls();
    selectedSongStatusLabel_.setColour(juce::Label::textColourId, AppTheme::accentGreen.brighter(0.25f));
    selectedSongStatusLabel_.setText("Saved to Library defaults", juce::dontSendNotification);
}

std::vector<juce::Image> SetlistPrintDialogComponent::renderAllIncludedPages(int widthPx, int heightPx) const {
    std::vector<juce::Image> pages;
    if (!stackedCanvas_) return pages;
    const auto& slots = stackedCanvas_->getSlots();
    pages.reserve(slots.size());
    for (const auto& slot : slots) {
        if (slot.itemIndex < 0 || slot.itemIndex >= static_cast<int>(items_.size())) continue;
        const auto& item = items_[static_cast<size_t>(slot.itemIndex)];
        const juce::String footer = (slot.totalPages > 1)
            ? ("Page " + juce::String(slot.globalPageNumber) + " of " + juce::String(slot.totalPages))
            : juce::String{};
        pages.push_back(item.engine.renderPageToImage(slot.localPageIndex, widthPx, heightPx, footer));
    }
    return pages;
}

void SetlistPrintDialogComponent::printPacket() {
    auto pages = renderAllIncludedPages(1654, 2339);
    if (pages.empty()) return;
    const std::string jobTitle = setlist_.name.empty() ? "Setlist Chord Sheets" : setlist_.name;
    MacPrintHelper::printA4PortraitPages(pages, jobTitle);
}

void SetlistPrintDialogComponent::updateCapoComboForSelected() {
    updatingControls_ = true;
    capoCombo_.clear(juce::dontSendNotification);
    capoCombo_.addItem("Off", 1);
    std::string dispKey;
    int capoFret = 0;
    if (selectedIndex_ >= 0 && selectedIndex_ < static_cast<int>(items_.size())) {
        dispKey = items_[static_cast<size_t>(selectedIndex_)].resolvedKey;
        capoFret = items_[static_cast<size_t>(selectedIndex_)].resolvedCapoFret;
    }
    for (int fret = 1; fret <= 11; ++fret) {
        juce::String label = "Capo " + juce::String(fret);
        if (!dispKey.empty()) {
            const std::string capoK = ChordProParser::transposeKeyName(dispKey, -fret);
            if (!capoK.empty()) {
                label += " (play " + juce::String::fromUTF8(capoK.c_str()) + ")";
            }
        }
        capoCombo_.addItem(label, fret + 1);
    }
    capoCombo_.setSelectedId(std::clamp(capoFret, 0, 11) + 1, juce::dontSendNotification);
    updatingControls_ = false;
}

void SetlistPrintDialogComponent::syncPerSongControls() {
    const bool valid = (selectedIndex_ >= 0 && selectedIndex_ < static_cast<int>(items_.size()));
    const bool hasChart = valid && items_[static_cast<size_t>(selectedIndex_)].hasChart;

    keyCombo_.setEnabled(hasChart);
    transposeDownBtn_.setEnabled(hasChart);
    transposeUpBtn_.setEnabled(hasChart);
    capoCombo_.setEnabled(hasChart);
    fontDownBtn_.setEnabled(hasChart);
    fontUpBtn_.setEnabled(hasChart);
    twoColToggle_.setEnabled(hasChart);

    if (!valid) {
        resetKeyBtn_.setEnabled(false);
        fitOnePageBtn_.setEnabled(false);
        resetOverridesBtn_.setEnabled(false);
        saveToSongBtn_.setEnabled(false);
        songPageBadgeLabel_.setText("", juce::dontSendNotification);
        selectedSongStatusLabel_.setText("No songs in set", juce::dontSendNotification);
        updateCapoComboForSelected();
        return;
    }

    const auto& item = items_[static_cast<size_t>(selectedIndex_)];
    updatingControls_ = true;

    // Key combo selection
    const auto& keys = ChordSheetLayoutHelpers::standardKeys();
    int matchId = 0;
    for (size_t i = 0; i < keys.size(); ++i) {
        if (item.resolvedKey == keys[i]) {
            matchId = static_cast<int>(i + 1);
            break;
        }
    }
    if (matchId == 0) {
        size_t c = 0;
        const int pc = ChordProParser::noteToPitchClass(item.resolvedKey, c);
        const bool isMinor = (!item.resolvedKey.empty() && item.resolvedKey.back() == 'm');
        if (pc >= 0) {
            matchId = static_cast<int>((isMinor ? 12 : 0) + pc + 1);
        }
    }
    if (matchId > 0) {
        keyCombo_.setSelectedId(matchId, juce::dontSendNotification);
    }

    twoColToggle_.setToggleState(item.resolvedTwoColumns, juce::dontSendNotification);
    updatingControls_ = false;

    updateCapoComboForSelected();

    const bool hasKeyOverride = item.entry.printKeyOverride.has_value() && !item.entry.printKeyOverride->empty();
    const bool hasAnyOverride = item.entry.hasAnyPrintOverride();
    resetKeyBtn_.setEnabled(hasChart && hasKeyOverride);
    fitOnePageBtn_.setEnabled(hasChart && item.pageCount > 1);
    resetOverridesBtn_.setEnabled(hasChart && hasAnyOverride);
    saveToSongBtn_.setEnabled(hasChart && item.entry.song.has_value());

    if (!hasChart) {
        songPageBadgeLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
        songPageBadgeLabel_.setText("No chord sheet attached", juce::dontSendNotification);
    } else if (!item.entry.printIncluded) {
        songPageBadgeLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
        songPageBadgeLabel_.setText("Omitted (" + juce::String(item.pageCount) + "p)", juce::dontSendNotification);
    } else if (item.pageCount <= 1) {
        songPageBadgeLabel_.setColour(juce::Label::textColourId, AppTheme::accentGreen.brighter(0.25f));
        songPageBadgeLabel_.setText("1 A4 Page", juce::dontSendNotification);
    } else {
        songPageBadgeLabel_.setColour(juce::Label::textColourId, AppTheme::warningAmber.brighter(0.20f));
        songPageBadgeLabel_.setText(juce::String(item.pageCount) + " A4 Pages", juce::dontSendNotification);
    }

    selectedSongStatusLabel_.setColour(juce::Label::textColourId,
                                       hasAnyOverride ? AppTheme::warningAmber.brighter(0.15f) : AppTheme::textMuted);
    juce::String status = "#" + juce::String(selectedIndex_ + 1) + " " +
                          juce::String::fromUTF8(item.title.c_str());
    if (hasAnyOverride) {
        status += "  (Set Override)";
    }
    selectedSongStatusLabel_.setText(status, juce::dontSendNotification);
}

void SetlistPrintDialogComponent::updatePacketSummary() {
    const int totalPages = getTotalPacketPageCount();
    printPdfBtn_.setEnabled(totalPages > 0);
    repaint(0, 0, getWidth(), 56);
}

// ============================================================================
// Left Sidebar ListBoxModel
// ============================================================================
int SetlistPrintDialogComponent::getNumRows() {
    return static_cast<int>(items_.size());
}

void SetlistPrintDialogComponent::paintListBoxItem(int rowNumber,
                                                   juce::Graphics& g,
                                                   int width,
                                                   int height,
                                                   bool rowIsSelected) {
    if (rowNumber < 0 || rowNumber >= static_cast<int>(items_.size())) return;
    const auto& item = items_[static_cast<size_t>(rowNumber)];
    const bool active = item.hasChart && item.entry.printIncluded;

    // Row background
    if (rowIsSelected) {
        g.setColour(AppTheme::primaryBlue.withAlpha(0.24f));
        g.fillRect(0, 0, width, height);
        g.setColour(AppTheme::primaryBlue);
        g.fillRect(0, 0, 3, height);
    } else if (rowNumber % 2 == 1) {
        g.setColour(juce::Colour(0xFF181C27));
        g.fillRect(0, 0, width, height);
    }

    g.setColour(AppTheme::borderCol.withAlpha(0.35f));
    g.drawHorizontalLine(height - 1, 0.0f, static_cast<float>(width));

    // Include checkbox (left 28px)
    juce::Rectangle<float> cb(10.0f, (static_cast<float>(height) - 16.0f) * 0.5f, 16.0f, 16.0f);
    if (!item.hasChart) {
        g.setColour(AppTheme::borderCol.withAlpha(0.45f));
        g.drawRoundedRectangle(cb, 3.0f, 1.0f);
    } else if (item.entry.printIncluded) {
        g.setColour(AppTheme::accentGreen.darker(0.10f));
        g.fillRoundedRectangle(cb, 3.0f);
        g.setColour(juce::Colours::white);
        juce::Path tick;
        tick.startNewSubPath(cb.getX() + 3.5f, cb.getCentreY() + 0.5f);
        tick.lineTo(cb.getX() + 6.8f, cb.getBottom() - 4.0f);
        tick.lineTo(cb.getRight() - 3.2f, cb.getY() + 4.0f);
        g.strokePath(tick, juce::PathStrokeType(2.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    } else {
        g.setColour(AppTheme::bgDark);
        g.fillRoundedRectangle(cb, 3.0f);
        g.setColour(AppTheme::textMuted);
        g.drawRoundedRectangle(cb, 3.0f, 1.2f);
    }

    // Right page-count badge
    juce::String badge;
    juce::Colour badgeCol = AppTheme::textMuted;
    if (!item.hasChart) {
        badge = "No chart";
    } else if (!item.entry.printIncluded) {
        badge = "Skip";
    } else {
        badge = juce::String(item.pageCount) + "p";
        badgeCol = (item.pageCount <= 1) ? AppTheme::accentGreen : AppTheme::warningAmber;
    }

    const int badgeW = item.hasChart ? 34 : 56;
    juce::Rectangle<int> badgeRect(width - badgeW - 8, 9, badgeW, 18);
    g.setColour(badgeCol.withAlpha(0.16f));
    g.fillRoundedRectangle(badgeRect.toFloat(), 4.0f);
    g.setColour(badgeCol.brighter(0.35f));
    g.setFont(juce::FontOptions(10.5f, juce::Font::bold));
    g.drawText(badge, badgeRect, juce::Justification::centred, true);

    // Song title
    const int textLeft = 34;
    const int titleW = std::max(40, badgeRect.getX() - textLeft - 6);
    g.setColour(active ? (rowIsSelected ? juce::Colours::white : AppTheme::textLight)
                       : AppTheme::textMuted.withAlpha(0.65f));
    g.setFont(juce::FontOptions(12.5f, rowIsSelected ? juce::Font::bold : juce::Font::plain));
    const juce::String titleLine = juce::String(rowNumber + 1) + ". " + juce::String::fromUTF8(item.title.c_str());
    g.drawText(titleLine, textLeft, 7, titleW, 20, juce::Justification::centredLeft, true);

    // Subtitle metadata: Key, Capo, Columns, Override tag
    juce::String sub = "Key " + juce::String::fromUTF8(item.resolvedKey.c_str());
    if (item.hasChart) {
        if (item.resolvedCapoFret > 0) {
            const std::string capoK = ChordProParser::transposeKeyName(item.resolvedKey, -item.resolvedCapoFret);
            sub += "  |  Capo " + juce::String(item.resolvedCapoFret);
            if (!capoK.empty()) sub += " (" + juce::String::fromUTF8(capoK.c_str()) + ")";
        }
        sub += item.resolvedTwoColumns ? "  |  2 col" : "  |  1 col";
        if (item.entry.hasAnyPrintOverride()) {
            sub += "  |  Set";
        }
    }
    g.setColour(item.entry.hasAnyPrintOverride()
                    ? AppTheme::warningAmber.brighter(0.20f)
                    : AppTheme::textMuted);
    g.setFont(juce::FontOptions(10.8f));
    g.drawText(sub, textLeft, 29, width - textLeft - 10, 18, juce::Justification::centredLeft, true);
}

void SetlistPrintDialogComponent::listBoxItemClicked(int row, const juce::MouseEvent& e) {
    if (row < 0 || row >= static_cast<int>(items_.size())) return;
    if (e.x <= 30 && items_[static_cast<size_t>(row)].hasChart) {
        setSongIncluded(row, !items_[static_cast<size_t>(row)].entry.printIncluded);
        selectSong(row, items_[static_cast<size_t>(row)].entry.printIncluded);
        return;
    }
    selectSong(row, true);
}

// ============================================================================
// Component Paint / Layout / Shortcuts
// ============================================================================
bool SetlistPrintDialogComponent::keyPressed(const juce::KeyPress& key) {
    if (key == juce::KeyPress::escapeKey) {
        if (onCloseClicked) onCloseClicked();
        return true;
    }
    if (key == juce::KeyPress('p', juce::ModifierKeys::commandModifier, 0)) {
        printPacket();
        return true;
    }
    return false;
}

void SetlistPrintDialogComponent::paint(juce::Graphics& g) {
    g.fillAll(AppTheme::bgDark);

    // Top Header Band (54px)
    auto header = getLocalBounds().removeFromTop(54);
    g.setColour(AppTheme::bgPanel);
    g.fillRect(header);
    g.setColour(AppTheme::borderCol);
    g.drawHorizontalLine(54, 0.0f, static_cast<float>(getWidth()));

    int includedSongs = 0;
    for (const auto& item : items_) {
        if (item.hasChart && item.entry.printIncluded) ++includedSongs;
    }
    const int totalPages = getTotalPacketPageCount();

    const juce::String setTitle = setlist_.name.empty()
        ? "Print Chord Sheets"
        : ("Print Chord Sheets - " + juce::String::fromUTF8(setlist_.name.c_str()));

    juce::String sub;
    if (!setlist_.setDate.empty()) sub += juce::String::fromUTF8(setlist_.setDate.c_str());
    if (!setlist_.setTime.empty()) {
        if (sub.isNotEmpty()) sub += "  |  ";
        sub += juce::String::fromUTF8(setlist_.setTime.c_str());
    }
    if (sub.isNotEmpty()) sub += "  |  ";
    sub += juce::String(includedSongs) + (includedSongs == 1 ? " song" : " songs") + "  |  " +
           juce::String(totalPages) + (totalPages == 1 ? " A4 page" : " A4 pages");

    auto textArea = header.reduced(16, 7).withTrimmedRight(220);
    g.setColour(AppTheme::textLight);
    g.setFont(juce::FontOptions(17.5f, juce::Font::bold));
    g.drawText(setTitle, textArea.removeFromTop(22), juce::Justification::centredLeft, true);

    g.setColour(AppTheme::textMuted);
    g.setFont(juce::FontOptions(12.0f));
    g.drawText(sub, textArea, juce::Justification::centredLeft, true);

    // Left sidebar background & divider
    const int sidebarW = std::clamp(getWidth() / 4, 230, 290);
    auto body = getLocalBounds().withTrimmedTop(54);
    auto sidebarBg = body.removeFromLeft(sidebarW);
    g.setColour(juce::Colour(0xFF141720));
    g.fillRect(sidebarBg);

    g.setColour(AppTheme::borderCol);
    g.drawVerticalLine(sidebarW, 54.0f, static_cast<float>(getHeight()));
    g.drawHorizontalLine(54 + 28, 0.0f, static_cast<float>(sidebarW));

    // Right per-song toolbar background (74px = two 37px rows)
    auto toolbarBg = body.removeFromTop(74);
    g.setColour(juce::Colour(0xFF1A1D27));
    g.fillRect(toolbarBg);
    g.setColour(AppTheme::borderCol.withAlpha(0.45f));
    g.drawHorizontalLine(54 + 37, static_cast<float>(sidebarW), static_cast<float>(getWidth()));
    g.setColour(AppTheme::borderCol);
    g.drawHorizontalLine(54 + 74, static_cast<float>(sidebarW), static_cast<float>(getWidth()));
}

void SetlistPrintDialogComponent::resized() {
    auto area = getLocalBounds();

    // Header buttons
    auto header = area.removeFromTop(54).reduced(14, 11);
    if (onCloseClicked) {
        closeBtn_.setVisible(true);
        closeBtn_.setBounds(header.removeFromRight(68));
        header.removeFromRight(8);
    } else {
        closeBtn_.setVisible(false);
    }
    printPdfBtn_.setBounds(header.removeFromRight(118));

    // Left sidebar
    const int sidebarW = std::clamp(getWidth() / 4, 230, 290);
    auto sidebar = area.removeFromLeft(sidebarW);
    sidebarTitleLabel_.setBounds(sidebar.removeFromTop(28).reduced(12, 4));
    songListBox_.setBounds(sidebar);

    // Right pane: 2-row per-song toolbar + stacked A4 viewport
    auto row1 = area.removeFromTop(37).reduced(12, 5);
    auto row2 = area.removeFromTop(37).reduced(12, 5);

    // Row 1: Key + Capo on left; Save to Song + Reset on right
    resetOverridesBtn_.setBounds(row1.removeFromRight(60));
    row1.removeFromRight(6);
    saveToSongBtn_.setBounds(row1.removeFromRight(96));
    row1.removeFromRight(10);

    keyLabel_.setBounds(row1.removeFromLeft(32));
    row1.removeFromLeft(4);
    keyCombo_.setBounds(row1.removeFromLeft(64));
    row1.removeFromLeft(4);
    transposeDownBtn_.setBounds(row1.removeFromLeft(26));
    row1.removeFromLeft(2);
    transposeUpBtn_.setBounds(row1.removeFromLeft(26));
    row1.removeFromLeft(4);
    resetKeyBtn_.setBounds(row1.removeFromLeft(56));
    row1.removeFromLeft(10);
    capoLabel_.setBounds(row1.removeFromLeft(38));
    row1.removeFromLeft(4);
    capoCombo_.setBounds(row1.removeFromLeft(std::min(156, std::max(96, row1.getWidth()))));

    // Row 2: A- / A+ / 2 Columns / Fit 1 Page / Song Page Badge on left; Selected Song Status on right
    fontDownBtn_.setBounds(row2.removeFromLeft(40));
    row2.removeFromLeft(4);
    fontUpBtn_.setBounds(row2.removeFromLeft(40));
    row2.removeFromLeft(10);
    twoColToggle_.setBounds(row2.removeFromLeft(94));
    row2.removeFromLeft(8);
    fitOnePageBtn_.setBounds(row2.removeFromLeft(78));
    row2.removeFromLeft(10);
    songPageBadgeLabel_.setBounds(row2.removeFromLeft(116));
    row2.removeFromLeft(6);
    selectedSongStatusLabel_.setBounds(row2);

    viewport_.setBounds(area);
    if (stackedCanvas_) {
        const int viewW = std::max(340, viewport_.getWidth() - viewport_.getScrollBarThickness() - 2);
        stackedCanvas_->updateSize(viewW);
    }
}

} // namespace tracks
