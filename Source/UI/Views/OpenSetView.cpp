#include "OpenSetView.h"
#include "../../Common/AppTheme.h"
#include "../../Services/ChordProService.h"
#include "../Widgets/SetlistPrintDialogComponent.h"
#include "../Widgets/TimePopupComponent.h"
#include <algorithm>
#include <cctype>

namespace tracks {

namespace {

std::string toLowerTrimmed(const std::string& s) {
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

std::vector<std::string> splitTokens(const std::string& norm) {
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

class OpenSetView::DraggableSetlistListBox : public juce::ListBox,
                                             public juce::DragAndDropTarget {
public:
    explicit DraggableSetlistListBox(OpenSetView& owner) : owner_(owner) {}

    bool isInterestedInDragSource(const SourceDetails& details) override {
        return details.description.toString().startsWith("setlist_row:");
    }

    void itemDragEnter(const SourceDetails& details) override {
        updateInsertIndex(details.localPosition.y);
    }

    void itemDragMove(const SourceDetails& details) override {
        updateInsertIndex(details.localPosition.y);
    }

    void itemDragExit(const SourceDetails&) override {
        clearDropIndicator();
    }

    void itemDropped(const SourceDetails& details) override {
        const juce::String desc = details.description.toString();
        const int insertSlot = dropInsertIndex_;
        clearDropIndicator();

        if (!desc.startsWith("setlist_row:") || insertSlot < 0) return;
        const int fromRow = desc.fromFirstOccurrenceOf("setlist_row:", false, false).getIntValue();
        const int targetRow = (insertSlot > fromRow) ? (insertSlot - 1) : insertSlot;
        owner_.reorderEntry(fromRow, targetRow);
    }

    void paintOverChildren(juce::Graphics& g) override {
        if (dropInsertIndex_ < 0) return;
        const int rowH = std::max(1, getRowHeight());
        const int numRows = owner_.getNumRows();
        const int clampedSlot = std::clamp(dropInsertIndex_, 0, numRows);
        const int scrollY = getViewport() ? getViewport()->getViewPositionY() : 0;
        const float y = static_cast<float>(clampedSlot * rowH - scrollY);
        if (y < -2.0f || y > static_cast<float>(getHeight()) + 2.0f) return;

        const float clampedY = std::clamp(y, 1.5f, static_cast<float>(getHeight()) - 1.5f);
        g.setColour(AppTheme::tabLiveAccent.brighter(0.25f));
        g.fillRect(6.0f, clampedY - 1.5f, static_cast<float>(std::max(0, getWidth() - 12)), 3.0f);
        g.fillEllipse(3.0f, clampedY - 3.5f, 7.0f, 7.0f);
    }

private:
    OpenSetView& owner_;
    int dropInsertIndex_ = -1;

    void updateInsertIndex(int localY) {
        const int numRows = owner_.getNumRows();
        if (numRows <= 0) {
            clearDropIndicator();
            return;
        }
        const int rowH = std::max(1, getRowHeight());
        const int scrollY = getViewport() ? getViewport()->getViewPositionY() : 0;
        const int contentY = std::max(0, localY + scrollY);
        const int slot = std::clamp((contentY + rowH / 2) / rowH, 0, numRows);
        if (slot != dropInsertIndex_) {
            dropInsertIndex_ = slot;
            repaint();
        }
    }

    void clearDropIndicator() {
        if (dropInsertIndex_ != -1) {
            dropInsertIndex_ = -1;
            repaint();
        }
    }
};

class OpenSetView::RowRemoveOverlay : public juce::Component {
public:
    explicit RowRemoveOverlay(OpenSetView& owner) : owner_(owner) {
        removeButton_.onClick = [this]() {
            const int row = rowIndex_;
            juce::Component::SafePointer<OpenSetView> safeOwner(&owner_);
            juce::MessageManager::callAsync([safeOwner, row]() {
                if (safeOwner != nullptr) {
                    safeOwner->removeEntryAt(row);
                }
            });
        };
        addAndMakeVisible(removeButton_);
    }

    void setRowIndex(int rowIndex) {
        rowIndex_ = rowIndex;
    }

    bool hitTest(int x, int y) override {
        return removeButton_.getBounds().expanded(2).contains(x, y);
    }

    void resized() override {
        constexpr int kBtnW = 18;
        constexpr int kRightGap = 5;
        constexpr int kTopGap = 6;
        constexpr int kBottomGap = 7; // leaves matching 6px gap above the 1px bottom row divider
        const int x = std::max(0, getWidth() - kBtnW - kRightGap);
        const int h = std::max(18, getHeight() - kTopGap - kBottomGap);
        removeButton_.setBounds(x, kTopGap, kBtnW, h);
    }

private:
    class RemoveXButton : public juce::Button {
    public:
        RemoveXButton() : juce::Button("Remove song from set") {
            setWantsKeyboardFocus(false);
            setTooltip("Remove song from set");
            setMouseCursor(juce::MouseCursor::PointingHandCursor);
        }

        void paintButton(juce::Graphics& g, bool shouldDrawButtonAsHighlighted, bool shouldDrawButtonAsDown) override {
            auto bounds = getLocalBounds().toFloat().reduced(0.5f);
            juce::Colour bg = AppTheme::dangerRed.withAlpha(0.06f);
            juce::Colour border = AppTheme::borderCol.interpolatedWith(AppTheme::dangerRed, 0.22f);
            juce::Colour xCol = AppTheme::textMuted.interpolatedWith(AppTheme::dangerRed, 0.40f);

            if (shouldDrawButtonAsDown) {
                bg = AppTheme::dangerRed.darker(0.18f);
                border = AppTheme::dangerRed;
                xCol = juce::Colours::white;
            } else if (shouldDrawButtonAsHighlighted) {
                bg = AppTheme::dangerRed.withAlpha(0.72f);
                border = AppTheme::dangerRed;
                xCol = juce::Colours::white;
            }

            g.setColour(bg);
            g.fillRoundedRectangle(bounds, 3.5f);
            g.setColour(border);
            g.drawRoundedRectangle(bounds, 3.5f, 1.0f);

            const float cx = bounds.getCentreX();
            const float cy = bounds.getCentreY();
            const float r = 3.5f;
            g.setColour(xCol);
            g.drawLine(cx - r, cy - r, cx + r, cy + r, 1.6f);
            g.drawLine(cx + r, cy - r, cx - r, cy + r, 1.6f);
        }
    };

    OpenSetView& owner_;
    int rowIndex_ = -1;
    RemoveXButton removeButton_;
};

class OpenSetView::SongFilterEditor : public juce::TextEditor {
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

class OpenSetView::SongDropdownToggle : public juce::Button {
public:
    SongDropdownToggle() : juce::Button("SongDropdown") {
        setWantsKeyboardFocus(false);
    }

    void paintButton(juce::Graphics& g, bool highlighted, bool down) override {
        auto r = getLocalBounds().toFloat().reduced(0.5f);
        const bool enabled = isEnabled();
        juce::Colour bg = AppTheme::bgInput;
        if (!enabled) bg = bg.withAlpha(0.45f);
        else if (down) bg = bg.darker(0.15f);
        else if (highlighted) bg = bg.brighter(0.12f);

        g.setColour(bg);
        g.fillRoundedRectangle(r, 3.0f);
        g.setColour(enabled ? AppTheme::borderCol : AppTheme::borderCol.withAlpha(0.45f));
        g.drawRoundedRectangle(r, 3.0f, 1.0f);

        const float cx = r.getCentreX();
        const float cy = r.getCentreY();
        juce::Path tri;
        tri.addTriangle(cx - 4.0f, cy - 2.0f, cx + 4.0f, cy - 2.0f, cx, cy + 3.0f);
        g.setColour(enabled ? AppTheme::textLight : AppTheme::textMuted.withAlpha(0.45f));
        g.fillPath(tri);
    }
};

class OpenSetView::SongDropdownOverlay : public juce::Component, public juce::ListBoxModel {
public:
    explicit SongDropdownOverlay(OpenSetView& owner) : owner_(owner) {
        setWantsKeyboardFocus(false);
        list_.setModel(this);
        list_.setRowHeight(26);
        list_.setWantsKeyboardFocus(false);
        list_.setColour(juce::ListBox::backgroundColourId, AppTheme::bgPanel.darker(0.15f));
        addAndMakeVisible(list_);
    }

    void setItems(std::vector<LibrarySongChoice> items) {
        items_ = std::move(items);
        highlightedRow_ = items_.empty() ? -1 : 0;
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

    std::optional<int64_t> getHighlightedSongId() const {
        if (highlightedRow_ >= 0 && highlightedRow_ < static_cast<int>(items_.size())) {
            return items_[static_cast<size_t>(highlightedRow_)].songId;
        }
        return std::nullopt;
    }

    int getDesiredHeight() const {
        int rows = std::max(1, std::min(8, static_cast<int>(items_.size())));
        return rows * 26 + 4;
    }

    int getNumRows() override {
        return items_.empty() ? 1 : static_cast<int>(items_.size());
    }

    void paintListBoxItem(int rowNumber, juce::Graphics& g, int width, int height, bool) override {
        if (items_.empty()) {
            g.setFont(juce::Font(juce::FontOptions(11.5f, juce::Font::italic)));
            g.setColour(AppTheme::textMuted);
            g.drawText("No matching songs", 8, 0, width - 16, height, juce::Justification::centredLeft, true);
            return;
        }
        if (rowNumber < 0 || rowNumber >= static_cast<int>(items_.size())) return;

        const bool isHighlighted = (rowNumber == highlightedRow_);
        if (isHighlighted) {
            g.setColour(AppTheme::primaryBlue.withAlpha(0.35f));
            g.fillRect(0, 0, width, height);
        }

        const auto& item = items_[static_cast<size_t>(rowNumber)];
        g.setFont(juce::Font(juce::FontOptions(12.0f, isHighlighted ? juce::Font::bold : juce::Font::plain)));
        g.setColour(isHighlighted ? juce::Colours::white : AppTheme::textLight);
        g.drawText(item.displayLabel, 8, 0, width - 16, height, juce::Justification::centredLeft, true);
    }

    void listBoxItemClicked(int row, const juce::MouseEvent&) override {
        if (row >= 0 && row < static_cast<int>(items_.size())) {
            owner_.addSongToCurrentSet(items_[static_cast<size_t>(row)].songId);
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
    OpenSetView& owner_;
    juce::ListBox list_;
    std::vector<LibrarySongChoice> items_;
    int highlightedRow_ = -1;
};

namespace {

juce::String formatSetDateTimeDisplay(const std::string& setDate, const std::string& setTime) {
    juce::String d = juce::String(setDate).trim();
    juce::String t = juce::String(setTime).trim();
    if (d.isNotEmpty() && t.isNotEmpty()) {
        return d + " " + t;
    }
    return d.isNotEmpty() ? d : t;
}

std::pair<std::string, std::string> parseSetDateTimeDisplay(const juce::String& raw) {
    juce::String s = raw.trim();
    if (s.isEmpty()) {
        return { "", "" };
    }

    const int firstSpace = s.indexOfChar(' ');
    const juce::String firstToken = (firstSpace >= 0) ? s.substring(0, firstSpace).trim() : s;
    const juce::String remainder = (firstSpace >= 0) ? s.substring(firstSpace + 1).trim() : juce::String();

    auto dashParts = juce::StringArray::fromTokens(firstToken, "-", "");
    auto slashParts = juce::StringArray::fromTokens(firstToken, "/", "");
    const bool looksLikeDate = (dashParts.size() == 3 && dashParts[0].getIntValue() >= 1970) ||
                               (slashParts.size() == 3 && slashParts[0].getIntValue() > 0);
    if (looksLikeDate) {
        return { firstToken.toStdString(), remainder.toStdString() };
    }

    const juce::String lower = s.toLowerCase();
    if (lower.contains(":") || lower.contains("am") || lower.contains("pm")) {
        return { "", s.toStdString() };
    }

    return { s.toStdString(), "" };
}

} // namespace

class OpenSetView::CalendarIconButton : public juce::Button {
public:
    CalendarIconButton() : juce::Button("Pick date & time") {
        setWantsKeyboardFocus(false);
        setTooltip("Pick date & time");
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
    }

    void paintButton(juce::Graphics& g, bool shouldDrawButtonAsHighlighted, bool shouldDrawButtonAsDown) override {
        auto bounds = getLocalBounds().toFloat().reduced(0.5f);
        const bool enabled = isEnabled();

        juce::Colour bg = AppTheme::bgInput;
        if (!enabled) {
            bg = bg.withAlpha(0.45f);
        } else if (shouldDrawButtonAsDown) {
            bg = bg.darker(0.18f);
        } else if (shouldDrawButtonAsHighlighted) {
            bg = bg.brighter(0.16f);
        }

        g.setColour(bg);
        g.fillRoundedRectangle(bounds, 4.0f);
        g.setColour(enabled ? (shouldDrawButtonAsHighlighted ? AppTheme::primaryBlue.withAlpha(0.75f) : AppTheme::borderCol)
                            : AppTheme::borderCol.withAlpha(0.45f));
        g.drawRoundedRectangle(bounds, 4.0f, 1.0f);

        // Centered vector calendar glyph
        const float cx = bounds.getCentreX();
        const float cy = bounds.getCentreY() + 0.5f;
        const float iconW = 13.0f;
        const float iconH = 11.5f;
        juce::Rectangle<float> cal(cx - iconW * 0.5f, cy - iconH * 0.5f, iconW, iconH);

        const juce::Colour strokeCol = enabled
                                           ? (shouldDrawButtonAsHighlighted ? juce::Colours::white : AppTheme::textLight)
                                           : AppTheme::textMuted.withAlpha(0.45f);

        // Top calendar header bar
        {
            juce::Graphics::ScopedSaveState state(g);
            juce::Path clip;
            clip.addRoundedRectangle(cal, 1.8f);
            g.reduceClipRegion(clip);
            g.setColour(enabled ? AppTheme::primaryBlue.withAlpha(shouldDrawButtonAsHighlighted ? 0.95f : 0.78f)
                                : AppTheme::textMuted.withAlpha(0.25f));
            g.fillRect(cal.getX(), cal.getY(), cal.getWidth(), 3.6f);
        }

        // Calendar frame outline
        g.setColour(strokeCol);
        g.drawRoundedRectangle(cal, 1.8f, 1.2f);

        // Two binder rings at top
        const float ringY0 = cal.getY() - 2.0f;
        const float ringY1 = cal.getY() + 1.2f;
        g.drawLine(cal.getX() + 3.4f, ringY0, cal.getX() + 3.4f, ringY1, 1.4f);
        g.drawLine(cal.getRight() - 3.4f, ringY0, cal.getRight() - 3.4f, ringY1, 1.4f);

        // Mini 3x2 day dots
        g.setColour(strokeCol.withAlpha(0.85f));
        const float gridTop = cal.getY() + 5.2f;
        const float dotSize = 1.6f;
        for (int r = 0; r < 2; ++r) {
            for (int c = 0; c < 3; ++c) {
                const float dx = cal.getX() + 2.6f + static_cast<float>(c) * 3.1f;
                const float dy = gridTop + static_cast<float>(r) * 2.7f;
                g.fillRect(dx, dy, dotSize, dotSize);
            }
        }
    }
};

class OpenSetView::SetlistPickerLookAndFeel : public AppTheme {
public:
    void setSubtitles(std::vector<juce::String> subtitles) {
        subtitles_ = std::move(subtitles);
    }

    void getIdealPopupMenuItemSize(const juce::String& text,
                                   bool isSeparator,
                                   int standardMenuItemHeight,
                                   int& idealWidth,
                                   int& idealHeight) override {
        AppTheme::getIdealPopupMenuItemSize(text, isSeparator, standardMenuItemHeight, idealWidth, idealHeight);
        if (!isSeparator) {
            idealHeight = 36;
            idealWidth = std::max(idealWidth + 16, 230);
        }
    }

    void drawPopupMenuItemWithOptions(juce::Graphics& g,
                                      const juce::Rectangle<int>& area,
                                      bool isHighlighted,
                                      const juce::PopupMenu::Item& item,
                                      const juce::PopupMenu::Options& options) override {
        if (item.isSeparator || item.isSectionHeader) {
            AppTheme::drawPopupMenuItemWithOptions(g, area, isHighlighted, item, options);
            return;
        }

        auto r = area.reduced(2, 1);
        if (isHighlighted && item.isEnabled) {
            g.setColour(AppTheme::primaryBlue);
            g.fillRoundedRectangle(r.toFloat(), 3.0f);
        }

        auto content = r.reduced(6, 2);
        auto tickArea = content.removeFromLeft(16);
        if (item.isTicked) {
            auto tick = getTickShape(0.75f);
            g.setColour(isHighlighted ? juce::Colours::white : AppTheme::primaryBlue);
            g.fillPath(tick, tick.getTransformToScaleToFit(tickArea.reduced(2, 9).toFloat(), true));
        }

        juce::String subtitle;
        const int idx = item.itemID - 1;
        if (idx >= 0 && idx < static_cast<int>(subtitles_.size())) {
            subtitle = subtitles_[static_cast<size_t>(idx)];
        }

        if (subtitle.isNotEmpty()) {
            auto titleArea = content.removeFromTop(17);
            g.setFont(juce::Font(juce::FontOptions(12.5f, item.isTicked ? juce::Font::bold : juce::Font::plain)));
            g.setColour(isHighlighted ? juce::Colours::white : AppTheme::textLight);
            g.drawText(item.text, titleArea, juce::Justification::centredLeft, true);

            g.setFont(juce::Font(juce::FontOptions(10.0f, juce::Font::plain)));
            g.setColour(isHighlighted ? AppTheme::textLight.withAlpha(0.72f) : AppTheme::textMuted);
            g.drawText(subtitle, content, juce::Justification::centredLeft, true);
        } else {
            g.setFont(juce::Font(juce::FontOptions(12.5f, item.isTicked ? juce::Font::bold : juce::Font::plain)));
            g.setColour(isHighlighted ? juce::Colours::white : AppTheme::textLight);
            g.drawText(item.text, content, juce::Justification::centredLeft, true);
        }

        g.setColour(AppTheme::borderCol.withAlpha(0.35f));
        g.drawHorizontalLine(area.getBottom() - 1, static_cast<float>(area.getX() + 6), static_cast<float>(area.getRight() - 6));
    }

private:
    std::vector<juce::String> subtitles_;
};

OpenSetView::OpenSetView(DatabaseService& db, AudioEngine& audioEngine)
    : db_(db), audioEngine_(audioEngine) {
    setOpaque(true);

    // Left sidebar set controls (Setlist picker, Date, Time, New/Delete)
    setSelectLabel_.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::bold)));
    setSelectLabel_.setColour(juce::Label::textColourId, AppTheme::textLight);
    setSelectLabel_.setJustificationType(juce::Justification::centredLeft);
    setSelectLabel_.setBorderSize(juce::BorderSize<int>(0, 0, 0, 4));
    addAndMakeVisible(setSelectLabel_);

    setPickerLookAndFeel_ = std::make_unique<SetlistPickerLookAndFeel>();
    setPicker_.setLookAndFeel(setPickerLookAndFeel_.get());
    setPicker_.setEditableText(true);
    setPicker_.onChange = [this]() {
        int idx = setPicker_.getSelectedItemIndex();
        if (idx >= 0 && idx < static_cast<int>(setlists_.size())) {
            if (setlists_[static_cast<size_t>(idx)].id.has_value()) {
                selectSetlist(*setlists_[static_cast<size_t>(idx)].id);
            } else {
                currentSetlist_ = setlists_[static_cast<size_t>(idx)];
                loadSetlistToUI(*currentSetlist_);
            }
        } else if (currentSetlist_.has_value()) {
            saveCurrentSetlist();
        }
    };
    addAndMakeVisible(setPicker_);

    timeLabel_.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::bold)));
    timeLabel_.setColour(juce::Label::textColourId, AppTheme::textLight);
    timeLabel_.setJustificationType(juce::Justification::centredLeft);
    timeLabel_.setBorderSize(juce::BorderSize<int>(0, 0, 0, 4));
    addAndMakeVisible(timeLabel_);

    dateTimeEditor_.setJustification(juce::Justification::centredLeft);
    dateTimeEditor_.setTextToShowWhenEmpty("YYYY-MM-DD HH:MM AM", AppTheme::textMuted.withAlpha(0.5f));
    dateTimeEditor_.onTextChange = [this]() { saveCurrentSetlist(); };
    addAndMakeVisible(dateTimeEditor_);

    dateTimePickerButton_ = std::make_unique<CalendarIconButton>();
    dateTimePickerButton_->onClick = [this]() { showTimePopup(); };
    addAndMakeVisible(dateTimePickerButton_.get());

    newSetButton_.setColour(juce::TextButton::buttonColourId, AppTheme::primaryBlue);
    newSetButton_.setTooltip("Create a new empty setlist");
    newSetButton_.onClick = [this]() {
        Setlist s;
        s.name = "New Setlist";
        s.setDate = "";
        s.setTime = "";
        s.notes = "";
        Setlist saved = db_.saveSetlist(s);
        refreshSetlists();
        if (saved.id.has_value()) {
            selectSetlist(*saved.id);
        }
    };
    addAndMakeVisible(newSetButton_);

    duplicateSetButton_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel.brighter(0.10f));
    duplicateSetButton_.setTooltip("Duplicate the current setlist with all songs, arrangements, and settings");
    duplicateSetButton_.onClick = [this]() { duplicateCurrentSetlist(); };
    addAndMakeVisible(duplicateSetButton_);

    deleteSetButton_.setColour(juce::TextButton::buttonColourId, AppTheme::dangerRed);
    deleteSetButton_.setTooltip("Delete the current setlist");
    deleteSetButton_.onClick = [this]() {
        if (!currentSetlist_ || !currentSetlist_->id.has_value()) return;

        const int64_t setId = *currentSetlist_->id;
        const juce::String setName = currentSetlist_->name.empty() ? "Untitled Set" : juce::String(currentSetlist_->name);
        juce::String details = "Are you sure you want to delete the set \"" + setName + "\"?";
        if (!currentSetlist_->entries.empty()) {
            details += "\n\nThis set contains " + juce::String(currentSetlist_->entries.size()) +
                       (currentSetlist_->entries.size() == 1 ? " song" : " songs") +
                       ". Songs in your library will not be deleted.";
        }

        juce::Component::SafePointer<OpenSetView> safeThis(this);
        juce::AlertWindow::showOkCancelBox(
            juce::MessageBoxIconType::WarningIcon,
            "Delete Set",
            details,
            "Delete",
            "Cancel",
            this,
            juce::ModalCallbackFunction::create([safeThis, setId](int result) {
                if (safeThis == nullptr || result == 0) return;
                if (!safeThis->currentSetlist_ || !safeThis->currentSetlist_->id.has_value() ||
                    *safeThis->currentSetlist_->id != setId) {
                    return;
                }
                safeThis->db_.deleteSetlist(setId);
                safeThis->currentSetlist_ = std::nullopt;
                safeThis->refreshSetlists();
            }));
    };
    addAndMakeVisible(deleteSetButton_);

    printSetButton_.setColour(juce::TextButton::buttonColourId, AppTheme::primaryBlue.darker(0.28f));
    printSetButton_.setTooltip("Open an in-window A4 printable packet for the whole set with per-song Capo, Columns & Text Size controls");
    printSetButton_.onClick = [this]() { openPrintableSetDialog(); };
    addAndMakeVisible(printSetButton_);

    // Set entries listbox (supports drag-and-drop reordering & per-row remove button)
    entryListBox_ = std::make_unique<DraggableSetlistListBox>(*this);
    entryListBox_->setModel(this);
    entryListBox_->setRowHeight(52);
    addAndMakeVisible(entryListBox_.get());

    // Filterable Add Song dropdown (type to filter, click or press Enter to add immediately)
    addSongFilterEditor_ = std::make_unique<SongFilterEditor>();
    addSongFilterEditor_->setJustification(juce::Justification::centredLeft);
    addSongFilterEditor_->setTextToShowWhenEmpty("Add song to set...", AppTheme::textMuted.withAlpha(0.65f));
    addSongFilterEditor_->onTextChange = [this]() {
        openAddSongDropdown();
    };
    addSongFilterEditor_->onFocusLost = [this]() {
        hideAddSongDropdown();
    };
    addSongFilterEditor_->onMouseClick = [this]() {
        if (addSongFilterEditor_->isEnabled()) {
            openAddSongDropdown();
        }
    };
    addSongFilterEditor_->onKeyInterceptor = [this](const juce::KeyPress& key) -> bool {
        if (key == juce::KeyPress::downKey) {
            if (!addSongDropdownOverlay_ || !addSongDropdownOverlay_->isVisible()) {
                openAddSongDropdown();
            } else {
                addSongDropdownOverlay_->moveHighlight(1);
            }
            return true;
        }
        if (key == juce::KeyPress::upKey) {
            if (addSongDropdownOverlay_ && addSongDropdownOverlay_->isVisible()) {
                addSongDropdownOverlay_->moveHighlight(-1);
                return true;
            }
        }
        if (key == juce::KeyPress::escapeKey) {
            if (addSongDropdownOverlay_ && addSongDropdownOverlay_->isVisible()) {
                hideAddSongDropdown();
                return true;
            }
        }
        if (key == juce::KeyPress::returnKey) {
            if (addSongDropdownOverlay_ && addSongDropdownOverlay_->isVisible()) {
                if (auto songId = addSongDropdownOverlay_->getHighlightedSongId(); songId.has_value()) {
                    addSongToCurrentSet(*songId);
                    return true;
                }
            }
            return true;
        }
        return false;
    };
    addAndMakeVisible(addSongFilterEditor_.get());

    addSongDropdownButton_ = std::make_unique<SongDropdownToggle>();
    addSongDropdownButton_->onClick = [this]() {
        if (!addSongDropdownOverlay_) return;
        if (addSongDropdownOverlay_->isVisible()) {
            hideAddSongDropdown();
        } else {
            if (addSongFilterEditor_) addSongFilterEditor_->grabKeyboardFocus();
            openAddSongDropdown();
        }
    };
    addAndMakeVisible(addSongDropdownButton_.get());

    addSongDropdownOverlay_ = std::make_unique<SongDropdownOverlay>(*this);
    addSongDropdownOverlay_->setAlwaysOnTop(true);
    addChildComponent(addSongDropdownOverlay_.get());

    refreshSetlists();
}

OpenSetView::~OpenSetView() {
    printSetWindow_.reset();
    setPicker_.setLookAndFeel(nullptr);
}

void OpenSetView::populateAddSongPicker() {
    librarySongChoices_.clear();
    auto allSongs = db_.listSongs();
    librarySongChoices_.reserve(allSongs.size());
    for (const auto& song : allSongs) {
        if (song.id.has_value()) {
            LibrarySongChoice choice;
            choice.songId = *song.id;
            choice.title = song.title;
            choice.artist = song.artist;
            choice.displayLabel = song.title;
            if (!song.artist.empty()) {
                choice.displayLabel += " (" + song.artist + ")";
            }
            librarySongChoices_.push_back(std::move(choice));
        }
    }
    if (addSongFilterEditor_) {
        addSongFilterEditor_->setTextToShowWhenEmpty(
            librarySongChoices_.empty() ? "No songs in library" : "Add song to set...",
            AppTheme::textMuted.withAlpha(0.65f));
    }
    if (addSongDropdownOverlay_ && addSongDropdownOverlay_->isVisible()) {
        updateFilteredAddSongList();
        positionAddSongDropdown();
    }
}

void OpenSetView::updateFilteredAddSongList() {
    if (!addSongDropdownOverlay_) return;
    std::string query = addSongFilterEditor_ ? toLowerTrimmed(addSongFilterEditor_->getText().toStdString()) : "";
    if (query.empty()) {
        addSongDropdownOverlay_->setItems(librarySongChoices_);
        return;
    }

    auto tokens = splitTokens(query);
    std::vector<LibrarySongChoice> titlePrefixMatches;
    std::vector<LibrarySongChoice> titleContainsMatches;
    std::vector<LibrarySongChoice> otherMatches;

    for (const auto& choice : librarySongChoices_) {
        std::string lowerTitle = toLowerTrimmed(choice.title);
        std::string lowerFull = toLowerTrimmed(choice.displayLabel);

        bool allTokensMatch = true;
        for (const auto& tok : tokens) {
            if (lowerFull.find(tok) == std::string::npos) {
                allTokensMatch = false;
                break;
            }
        }
        if (!allTokensMatch) continue;

        if (lowerTitle.rfind(query, 0) == 0) {
            titlePrefixMatches.push_back(choice);
        } else if (lowerTitle.find(query) != std::string::npos) {
            titleContainsMatches.push_back(choice);
        } else {
            otherMatches.push_back(choice);
        }
    }

    std::vector<LibrarySongChoice> filtered;
    filtered.reserve(titlePrefixMatches.size() + titleContainsMatches.size() + otherMatches.size());
    filtered.insert(filtered.end(), titlePrefixMatches.begin(), titlePrefixMatches.end());
    filtered.insert(filtered.end(), titleContainsMatches.begin(), titleContainsMatches.end());
    filtered.insert(filtered.end(), otherMatches.begin(), otherMatches.end());
    addSongDropdownOverlay_->setItems(std::move(filtered));
}

void OpenSetView::openAddSongDropdown() {
    if (!addSongDropdownOverlay_ || !currentSetlist_) return;
    updateFilteredAddSongList();
    positionAddSongDropdown();
    addSongDropdownOverlay_->setVisible(true);
    addSongDropdownOverlay_->toFront(false);
}

void OpenSetView::hideAddSongDropdown() {
    if (addSongDropdownOverlay_) {
        addSongDropdownOverlay_->setVisible(false);
    }
}

void OpenSetView::positionAddSongDropdown() {
    if (!addSongDropdownOverlay_ || addSongBarBounds_.isEmpty()) return;
    const int desiredH = addSongDropdownOverlay_->getDesiredHeight();
    const int minTop = 16;
    const int spaceAbove = addSongBarBounds_.getY() - minTop - 2;
    const int h = std::min(desiredH, std::max(72, spaceAbove));
    const int y = std::max(minTop, addSongBarBounds_.getY() - h - 2);
    addSongDropdownOverlay_->setBounds(addSongBarBounds_.getX(), y, addSongBarBounds_.getWidth(), h);
}

void OpenSetView::addSongToCurrentSet(int64_t songId) {
    hideAddSongDropdown();
    if (addSongFilterEditor_) {
        addSongFilterEditor_->setText("", false);
    }
    if (songId <= 0 || !currentSetlist_) return;

    auto songOpt = db_.loadSong(songId);
    if (!songOpt.has_value()) return;

    SetlistEntry entry;
    entry.songId = songId;
    entry.orderIndex = static_cast<int>(currentSetlist_->entries.size());
    entry.customNotes = songOpt->notes;
    entry.song = *songOpt;
    currentSetlist_->entries.push_back(entry);

    saveCurrentSetlist();
    preloadCurrentSetlist();
    entryListBox_->updateContent();
    entryListBox_->scrollToEnsureRowIsOnscreen(static_cast<int>(currentSetlist_->entries.size()) - 1);
    printSetButton_.setEnabled(currentSetlist_.has_value() && !currentSetlist_->entries.empty());
    notifySongNavigationState();
}

Song OpenSetView::buildEffectiveSongForEntry(const SetlistEntry& entry) const {
    Song effectiveSong = entry.song.value_or(Song{});
    effectiveSong.notes = entry.getEffectiveNotes();
    const PlaybackMode effMode = entry.getEffectivePlaybackMode();
    effectiveSong.playbackMode = effMode;
    effectiveSong.justClickMode = (effMode == PlaybackMode::ClickLoop);
    effectiveSong.activeChordSheetId = entry.chordSheetId;
    effectiveSong.chordSheetPath = entry.getEffectiveChordSheetPath();
    const auto* arr = entry.getSelectedArrangement();
    if (arr != nullptr) {
        effectiveSong.activeArrangementId = arr->id;
        const bool loadAudioTracks = (effMode == PlaybackMode::Tracks && !arr->tracks.empty());
        int baseTempo = (arr->tempo > 0) ? arr->tempo : effectiveSong.tempo;
        if (entry.overrideTempo.has_value() && *entry.overrideTempo > 0) {
            effectiveSong.tempo = loadAudioTracks
                                      ? clampTrackTempoForUi(*entry.overrideTempo, baseTempo)
                                      : std::clamp(*entry.overrideTempo, 20, 300);
        } else {
            effectiveSong.tempo = baseTempo;
        }
        std::string baseKey = arr->key.empty() ? effectiveSong.key : arr->key;
        effectiveSong.key = (entry.overrideKey.has_value() && !entry.overrideKey->empty()) ? *entry.overrideKey : baseKey;
        std::string baseSig = arr->timeSignature.empty() ? effectiveSong.timeSignature : arr->timeSignature;
        effectiveSong.timeSignature = (!loadAudioTracks && entry.overrideTimeSignature.has_value() && !entry.overrideTimeSignature->empty())
                                          ? *entry.overrideTimeSignature
                                          : baseSig;
        effectiveSong.clickAccent = arr->clickAccent;
        effectiveSong.clickEighths = arr->clickEighths;
        effectiveSong.clickSixteenths = arr->clickSixteenths;
        effectiveSong.clickEighthsGain = arr->clickEighthsGain;
        effectiveSong.clickSixteenthsGain = arr->clickSixteenthsGain;
        effectiveSong.sections = arr->sections;
        effectiveSong.activeChordFlow = arr->getEffectiveChordFlow();
        if (loadAudioTracks) {
            effectiveSong.tracks = arr->tracks;
            effectiveSong.tempoPoints = arr->tempoPoints;
            effectiveSong.audioAnchorSeconds = arr->audioAnchorSeconds;
            effectiveSong.audioAnchorBar = arr->audioAnchorBar;
        } else if (effMode == PlaybackMode::JustGuide) {
            // Just Guide uses arrangement sections & tempo map without loading any audio files
            effectiveSong.tracks.clear();
            effectiveSong.tempoPoints = arr->tempoPoints;
            effectiveSong.audioAnchorSeconds = 0.0;
            effectiveSong.audioAnchorBar = 1;
        } else {
            effectiveSong.tracks.clear();
            effectiveSong.tempoPoints.clear();
            effectiveSong.audioAnchorSeconds = 0.0;
            effectiveSong.audioAnchorBar = 1;
        }
    } else {
        effectiveSong.activeArrangementId = std::nullopt;
        effectiveSong.activeChordFlow.clear();
        effectiveSong.tempo = entry.overrideTempo.value_or(effectiveSong.tempo);
        effectiveSong.key = entry.overrideKey.value_or(effectiveSong.key);
        effectiveSong.timeSignature = entry.overrideTimeSignature.value_or(effectiveSong.timeSignature);
        effectiveSong.tracks.clear();
        effectiveSong.sections.clear();
        effectiveSong.tempoPoints.clear();
        effectiveSong.audioAnchorSeconds = 0.0;
        effectiveSong.audioAnchorBar = 1;
    }
    return effectiveSong;
}

std::optional<Song> OpenSetView::getClickOnlyBaselineForCurrentSong() const {
    if (!currentSetlist_ || selectedEntryIndex_ < 0 ||
        selectedEntryIndex_ >= static_cast<int>(currentSetlist_->entries.size()))
        return std::nullopt;
    const auto& entry = currentSetlist_->entries[static_cast<size_t>(selectedEntryIndex_)];
    if (!entry.song.has_value()) return std::nullopt;
    Song base = *entry.song;
    if (entry.overrideTempo.has_value() && *entry.overrideTempo > 0) base.tempo = *entry.overrideTempo;
    if (entry.overrideKey.has_value() && !entry.overrideKey->empty()) base.key = *entry.overrideKey;
    if (entry.overrideTimeSignature.has_value() && !entry.overrideTimeSignature->empty()) base.timeSignature = *entry.overrideTimeSignature;
    return base;
}

void OpenSetView::preloadCurrentSetlist() {
    if (!isVisible() || !currentSetlist_ || !currentSetlist_->id.has_value()) return;

    // Sliding-window preload: only cache the selected arrangement for the current, next, and previous songs
    // so song switching and crossfades stay instant while keeping RAM bounded regardless of setlist size.
    std::vector<Song> songsToPreload;
    const int n = static_cast<int>(currentSetlist_->entries.size());
    if (n > 0) {
        const int center = (selectedEntryIndex_ >= 0 && selectedEntryIndex_ < n) ? selectedEntryIndex_ : 0;
        const int candidateIndices[] = { center, center + 1, center - 1 };
        for (int idx : candidateIndices) {
            if (idx < 0 || idx >= n) continue;
            const auto& entry = currentSetlist_->entries[static_cast<size_t>(idx)];
            if (!entry.song.has_value() || entry.getEffectivePlaybackMode() != PlaybackMode::Tracks) continue;

            Song eff = buildEffectiveSongForEntry(entry);
            if (!eff.tracks.empty()) {
                songsToPreload.push_back(std::move(eff));
            }
        }
    }
    audioEngine_.preloadSetlist(*currentSetlist_->id, songsToPreload);
}

void OpenSetView::populateSetPickerItems() {
    setPicker_.clear(juce::dontSendNotification);
    std::vector<juce::String> subtitles;
    subtitles.reserve(setlists_.size());
    for (size_t i = 0; i < setlists_.size(); ++i) {
        const auto& s = setlists_[i];
        juce::String dateStr = juce::String(s.setDate).trim();
        juce::String timeStr = juce::String(s.setTime).trim();
        juce::String subtitle;
        if (dateStr.isNotEmpty() && timeStr.isNotEmpty()) {
            subtitle = dateStr + "  " + timeStr;
        } else if (dateStr.isNotEmpty()) {
            subtitle = dateStr;
        } else if (timeStr.isNotEmpty()) {
            subtitle = timeStr;
        }
        subtitles.push_back(std::move(subtitle));
        setPicker_.addItem(s.name.empty() ? "Untitled Set" : s.name, static_cast<int>(i + 1));
    }
    if (setPickerLookAndFeel_) {
        setPickerLookAndFeel_->setSubtitles(std::move(subtitles));
    }
}

void OpenSetView::refreshSetlists() {
    setlists_ = db_.listSetlists();
    populateSetPickerItems();
    setPicker_.setEditableText(!setlists_.empty());
    const bool canAddSongs = !setlists_.empty();
    if (addSongFilterEditor_) addSongFilterEditor_->setEnabled(canAddSongs);
    if (addSongDropdownButton_) addSongDropdownButton_->setEnabled(canAddSongs);
    if (!canAddSongs) hideAddSongDropdown();

    populateAddSongPicker();

    if (!setlists_.empty()) {
        if (currentSetlist_ && currentSetlist_->id.has_value()) {
            const int64_t currentId = *currentSetlist_->id;
            bool stillExists = false;
            for (size_t i = 0; i < setlists_.size(); ++i) {
                if (setlists_[i].id.has_value() && *setlists_[i].id == currentId) {
                    setPicker_.setSelectedId(static_cast<int>(i + 1), juce::dontSendNotification);
                    auto loaded = db_.loadSetlist(currentId);
                    if (loaded.has_value()) {
                        currentSetlist_ = loaded;
                        loadSetlistToUI(*currentSetlist_, true);
                        preloadCurrentSetlist();
                    }
                    stillExists = true;
                    break;
                }
            }
            if (!stillExists) {
                selectSetlist(*setlists_[0].id);
            }
        } else {
            selectSetlist(*setlists_[0].id);
        }
    } else {
        currentSetlist_ = std::nullopt;
        selectedEntryIndex_ = -1;
        setPicker_.setText("", juce::dontSendNotification);
        dateTimeEditor_.setText("", false);
        entryListBox_->updateContent();
        if (onCurrentSetlistNameChanged) {
            onCurrentSetlistNameChanged("");
        }
        notifySongNavigationState();
    }
    const bool hasCurrentSet = currentSetlist_.has_value();
    duplicateSetButton_.setEnabled(hasCurrentSet);
    deleteSetButton_.setEnabled(hasCurrentSet);
    printSetButton_.setEnabled(hasCurrentSet && !currentSetlist_->entries.empty());
}

bool OpenSetView::duplicateCurrentSetlist() {
    if (!currentSetlist_.has_value()) return false;

    Setlist dup = *currentSetlist_;
    dup.id = std::nullopt;
    const std::string baseName = dup.name.empty() ? "Untitled Set" : dup.name;
    dup.name = baseName + " (Copy)";
    for (size_t i = 0; i < dup.entries.size(); ++i) {
        dup.entries[i].id = std::nullopt;
        dup.entries[i].setlistId = 0;
        dup.entries[i].orderIndex = static_cast<int>(i);
    }

    Setlist saved = db_.saveSetlist(dup);
    refreshSetlists();
    if (saved.id.has_value()) {
        selectSetlist(*saved.id);
        return true;
    }
    return false;
}

bool OpenSetView::reorderEntry(int fromIndex, int toIndex) {
    if (!currentSetlist_) return false;
    const int count = static_cast<int>(currentSetlist_->entries.size());
    if (fromIndex < 0 || fromIndex >= count || toIndex < 0 || toIndex >= count || fromIndex == toIndex) {
        return false;
    }

    auto moved = std::move(currentSetlist_->entries[static_cast<size_t>(fromIndex)]);
    currentSetlist_->entries.erase(currentSetlist_->entries.begin() + fromIndex);
    currentSetlist_->entries.insert(currentSetlist_->entries.begin() + toIndex, std::move(moved));
    for (size_t i = 0; i < currentSetlist_->entries.size(); ++i) {
        currentSetlist_->entries[i].orderIndex = static_cast<int>(i);
    }

    if (selectedEntryIndex_ == fromIndex) {
        selectedEntryIndex_ = toIndex;
    } else if (fromIndex < selectedEntryIndex_ && selectedEntryIndex_ <= toIndex) {
        selectedEntryIndex_--;
    } else if (toIndex <= selectedEntryIndex_ && selectedEntryIndex_ < fromIndex) {
        selectedEntryIndex_++;
    }

    entryListBox_->updateContent();
    if (selectedEntryIndex_ >= 0 && selectedEntryIndex_ < count) {
        entryListBox_->selectRow(selectedEntryIndex_, false, false);
    }
    entryListBox_->repaint();
    saveCurrentSetlist();
    notifySongNavigationState();
    return true;
}

void OpenSetView::selectSetlist(int64_t setId) {
    for (size_t i = 0; i < setlists_.size(); ++i) {
        if (setlists_[i].id.has_value() && *setlists_[i].id == setId) {
            setPicker_.setSelectedId(static_cast<int>(i + 1), juce::dontSendNotification);
            auto loaded = db_.loadSetlist(setId);
            if (loaded.has_value()) {
                currentSetlist_ = loaded;
                loadSetlistToUI(*currentSetlist_, false);
                preloadCurrentSetlist();
            }
            break;
        }
    }
}

void OpenSetView::loadSetlistToUI(const Setlist& setlist, bool preserveSelection) {
    dateTimeEditor_.setText(formatSetDateTimeDisplay(setlist.setDate, setlist.setTime), false);

    if (!preserveSelection || selectedEntryIndex_ >= static_cast<int>(setlist.entries.size())) {
        selectedEntryIndex_ = -1;
    }
    if (selectedEntryIndex_ < 0 && !setlist.entries.empty()) {
        selectedEntryIndex_ = 0;
    }

    entryListBox_->updateContent();
    if (selectedEntryIndex_ >= 0 && selectedEntryIndex_ < static_cast<int>(setlist.entries.size())) {
        entryListBox_->selectRow(selectedEntryIndex_, false, false);
        const bool skipReloadWhilePlaying = preserveSelection && audioEngine_.isPlaying();
        if (!skipReloadWhilePlaying) {
            const auto& entry = setlist.entries[static_cast<size_t>(selectedEntryIndex_)];
            if (entry.song.has_value() && onSongSelectedForPlayback) {
                onSongSelectedForPlayback(buildEffectiveSongForEntry(entry));
            }
        }
    } else {
        entryListBox_->deselectAllRows();
    }
    entryListBox_->repaint();
    if (onCurrentSetlistNameChanged) {
        onCurrentSetlistNameChanged(getCurrentSetlistName());
    }
    notifySongNavigationState();
}

void OpenSetView::saveCurrentSetlist() {
    if (!currentSetlist_) return;

    currentSetlist_->name = setPicker_.getText().trim().toStdString();
    if (currentSetlist_->name.empty()) currentSetlist_->name = "Untitled Set";
    auto [parsedDate, parsedTime] = parseSetDateTimeDisplay(dateTimeEditor_.getText());
    currentSetlist_->setDate = std::move(parsedDate);
    currentSetlist_->setTime = std::move(parsedTime);

    Setlist saved = db_.saveSetlist(*currentSetlist_);
    currentSetlist_ = saved;

    if (saved.id.has_value()) {
        for (size_t i = 0; i < setlists_.size(); ++i) {
            if (setlists_[i].id.has_value() && *setlists_[i].id == *saved.id) {
                setlists_[i] = saved;
                int itemId = static_cast<int>(i + 1);
                populateSetPickerItems();
                setPicker_.setSelectedId(itemId, juce::dontSendNotification);
                break;
            }
        }
    }
}

int OpenSetView::getNumRows() {
    return currentSetlist_ ? static_cast<int>(currentSetlist_->entries.size()) : 0;
}

juce::var OpenSetView::getDragSourceDescription(const juce::SparseSet<int>& rowsToDescribe) {
    if (rowsToDescribe.isEmpty()) return {};
    const int row = rowsToDescribe[0];
    if (!currentSetlist_ || row < 0 || row >= static_cast<int>(currentSetlist_->entries.size())) {
        return {};
    }
    return "setlist_row:" + juce::String(row);
}

void OpenSetView::paintListBoxItem(int rowNumber, juce::Graphics& g, int width, int height, bool rowIsSelected) {
    if (!currentSetlist_ || rowNumber < 0 || rowNumber >= static_cast<int>(currentSetlist_->entries.size()))
        return;

    if (rowIsSelected) {
        g.setColour(AppTheme::primaryBlue.withAlpha(0.25f));
        g.fillRect(0, 0, width, height);
        g.setColour(AppTheme::primaryBlue);
        g.drawVerticalLine(0, 0.0f, static_cast<float>(height));
    }

    const auto& entry = currentSetlist_->entries[static_cast<size_t>(rowNumber)];
    std::string songTitle = entry.song ? entry.song->title : "Unknown Song";
    std::string songArtist = entry.song ? entry.song->artist : "";
    int effTempo = entry.getEffectiveTempo();
    std::string effKey = entry.getEffectiveKey();
    std::string effTimeSig = entry.getEffectiveTimeSignature();

    // Subtle 6-dot drag grip handle on the far left
    g.setColour(AppTheme::textMuted.withAlpha(rowIsSelected ? 0.65f : 0.35f));
    const float gripY0 = static_cast<float>(height) * 0.5f - 5.0f;
    for (int r = 0; r < 3; ++r) {
        const float dy = gripY0 + static_cast<float>(r) * 4.5f;
        g.fillEllipse(3.0f, dy, 2.0f, 2.0f);
        g.fillEllipse(6.5f, dy, 2.0f, 2.0f);
    }

    // Order number
    g.setFont(juce::Font(juce::FontOptions(11.5f, juce::Font::bold)));
    g.setColour(AppTheme::primaryBlue);
    g.drawText(juce::String(rowNumber + 1) + ".", 11, 4, 18, 16, juce::Justification::centredLeft);

    const int contentX = 29;
    const int contentW = std::max(0, width - contentX - 28);

    // Title (wraps cleanly across up to 2 lines; show arrangement name / mode tag when relevant + non-default transition tag)
    juce::String titleDisplay = songTitle;
    if (entry.song.has_value() && !entry.song->arrangements.empty()) {
        const auto* arr = entry.getSelectedArrangement();
        const bool showArrName = (entry.song->arrangements.size() > 1 && arr != nullptr && !arr->name.empty());
        const PlaybackMode effMode = entry.getEffectivePlaybackMode();
        const bool showJustGuideTag = (effMode == PlaybackMode::JustGuide && arr != nullptr && !arr->tracks.empty());
        if (effMode == PlaybackMode::ClickLoop && showArrName) {
            titleDisplay += "  [" + juce::String(arr->name) + " - Click Loop]";
        } else if (effMode == PlaybackMode::ClickLoop) {
            titleDisplay += "  [Click Loop]";
        } else if (showJustGuideTag && showArrName) {
            titleDisplay += "  [" + juce::String(arr->name) + " - Guide]";
        } else if (showJustGuideTag) {
            titleDisplay += "  [Guide]";
        } else if (showArrName) {
            titleDisplay += "  [" + juce::String(arr->name) + "]";
        }
    }
    juce::String transBadge;
    switch (entry.transitionMode) {
        case SongTransitionMode::StayInCurrentSong: transBadge = "Stay"; break;
        case SongTransitionMode::AutoplayNextSong:  transBadge = "Auto"; break;
        case SongTransitionMode::Crossfade:
            transBadge = "XF " + juce::String(clampCrossfadeBars(entry.transitionCrossfadeBars)) + "b";
            break;
        case SongTransitionMode::CueNextSong:
        default: break;
    }
    int titleW = contentW;
    if (transBadge.isNotEmpty()) {
        const juce::Font tagFont(juce::FontOptions(9.5f, juce::Font::bold));
        const int tagW = juce::GlyphArrangement::getStringWidthInt(tagFont, transBadge) + 10;
        juce::Rectangle<float> tagRect(static_cast<float>(contentX + contentW - tagW), 4.0f,
                                       static_cast<float>(tagW), 15.0f);
        const juce::Colour tagCol(0xff38bdf8);
        g.setColour(tagCol.withAlpha(0.16f));
        g.fillRoundedRectangle(tagRect, 3.0f);
        g.setColour(tagCol.withAlpha(0.75f));
        g.drawRoundedRectangle(tagRect, 3.0f, 1.0f);
        g.setFont(tagFont);
        g.setColour(tagCol.brighter(0.25f));
        g.drawText(transBadge, tagRect, juce::Justification::centred, false);
        titleW = std::max(0, contentW - tagW - 6);
    }
    g.setFont(juce::Font(juce::FontOptions(12.5f, juce::Font::bold)));
    g.setColour(AppTheme::textLight);
    g.drawFittedText(titleDisplay, contentX, 4, titleW, 30, juce::Justification::topLeft, 2, 1.0f);

    // Effective settings badge (bottom right)
    const int bottomRowY = height - 17;
    juce::String details = juce::String(effTempo) + " BPM | " + juce::String(effKey) + " | " + juce::String(effTimeSig);
    if (entry.overrideTempo.has_value() || entry.overrideKey.has_value() || entry.overrideTimeSignature.has_value()) {
        details += " *";
        g.setColour(AppTheme::warningAmber);
    } else {
        g.setColour(AppTheme::textMuted);
    }
    const juce::Font detailsFont(juce::FontOptions(10.0f, juce::Font::bold));
    g.setFont(detailsFont);
    const int detailsW = std::min(contentW, juce::GlyphArrangement::getStringWidthInt(detailsFont, details) + 4);
    g.drawText(details, contentX + contentW - detailsW, bottomRowY, detailsW, 14, juce::Justification::centredRight, true);

    // Artist (bottom left, remaining space)
    const int artistW = contentW - detailsW - 4;
    if (artistW > 20 && !songArtist.empty()) {
        g.setFont(juce::Font(juce::FontOptions(10.5f, juce::Font::plain)));
        g.setColour(AppTheme::textMuted);
        g.drawText(songArtist, contentX, bottomRowY, artistW, 14, juce::Justification::centredLeft, true);
    }

    g.setColour(AppTheme::borderCol);
    g.drawHorizontalLine(height - 1, 0.0f, static_cast<float>(width));
}

juce::Component* OpenSetView::refreshComponentForRow(int rowNumber,
                                                     bool /*isRowSelected*/,
                                                     juce::Component* existingComponentToUpdate) {
    if (rowNumber < 0 || rowNumber >= getNumRows()) {
        delete existingComponentToUpdate;
        return nullptr;
    }

    auto* overlay = dynamic_cast<RowRemoveOverlay*>(existingComponentToUpdate);
    if (overlay == nullptr) {
        delete existingComponentToUpdate;
        overlay = new RowRemoveOverlay(*this);
    }
    overlay->setRowIndex(rowNumber);
    return overlay;
}

void OpenSetView::removeEntryAt(int rowIndex) {
    if (!currentSetlist_ || rowIndex < 0 ||
        rowIndex >= static_cast<int>(currentSetlist_->entries.size())) {
        return;
    }

    const bool removedSelected = (rowIndex == selectedEntryIndex_);
    const int prevSelected = selectedEntryIndex_;

    currentSetlist_->entries.erase(currentSetlist_->entries.begin() + rowIndex);
    for (size_t i = 0; i < currentSetlist_->entries.size(); ++i) {
        currentSetlist_->entries[i].orderIndex = static_cast<int>(i);
    }

    if (removedSelected) {
        selectedEntryIndex_ = -1;
    } else if (prevSelected > rowIndex) {
        selectedEntryIndex_ = prevSelected - 1;
    }

    entryListBox_->updateContent();
    if (selectedEntryIndex_ >= 0 && selectedEntryIndex_ < static_cast<int>(currentSetlist_->entries.size())) {
        entryListBox_->selectRow(selectedEntryIndex_, false, false);
    } else {
        entryListBox_->deselectAllRows();
    }
    entryListBox_->repaint();

    saveCurrentSetlist();
    printSetButton_.setEnabled(currentSetlist_.has_value() && !currentSetlist_->entries.empty());
    notifySongNavigationState();
}

void OpenSetView::selectedRowsChanged(int lastRowSelected) {
    selectedEntryIndex_ = lastRowSelected;
    notifySongNavigationState();

    if (currentSetlist_ && selectedEntryIndex_ >= 0 &&
        selectedEntryIndex_ < static_cast<int>(currentSetlist_->entries.size())) {
        const auto& entry = currentSetlist_->entries[static_cast<size_t>(selectedEntryIndex_)];
        if (entry.song.has_value() && onSongSelectedForPlayback) {
            onSongSelectedForPlayback(buildEffectiveSongForEntry(entry));
        }
        preloadCurrentSetlist();
    }
}

void OpenSetView::selectArrangementForCurrentSong(std::optional<int64_t> arrangementId) {
    if (!currentSetlist_ || selectedEntryIndex_ < 0 ||
        selectedEntryIndex_ >= static_cast<int>(currentSetlist_->entries.size()))
        return;

    if (!arrangementId.has_value()) {
        setClickLoopForCurrentSong(true);
        return;
    }

    auto& entry = currentSetlist_->entries[static_cast<size_t>(selectedEntryIndex_)];
    if (entry.arrangementId.has_value() && *entry.arrangementId == *arrangementId) {
        return;
    }

    const bool wasPlaying = audioEngine_.isPlaying() && !audioEngine_.isPaused();
    if (audioEngine_.isPlaying()) {
        audioEngine_.stop();
    }

    entry.arrangementId = *arrangementId;
    entry.overrideTempo = std::nullopt;
    entry.overrideKey = std::nullopt;
    entry.overrideTimeSignature = std::nullopt;
    saveCurrentSetlist();
    entryListBox_->repaintRow(selectedEntryIndex_);
    notifySaveLibraryState();

    if (entry.song.has_value() && onSongSelectedForPlayback) {
        onSongSelectedForPlayback(buildEffectiveSongForEntry(entry));
        preloadCurrentSetlist();
        if (wasPlaying) {
            audioEngine_.play();
        }
    }
}

void OpenSetView::setPlaybackModeForCurrentSong(PlaybackMode mode) {
    if (!currentSetlist_ || selectedEntryIndex_ < 0 ||
        selectedEntryIndex_ >= static_cast<int>(currentSetlist_->entries.size()))
        return;

    auto& entry = currentSetlist_->entries[static_cast<size_t>(selectedEntryIndex_)];
    const auto* arr = entry.getSelectedArrangement();
    PlaybackMode resolvedMode = mode;
    if (arr == nullptr) {
        resolvedMode = PlaybackMode::ClickLoop;
    } else if (resolvedMode == PlaybackMode::Tracks && arr->tracks.empty()) {
        resolvedMode = PlaybackMode::JustGuide;
    }

    if (entry.getEffectivePlaybackMode() == resolvedMode &&
        entry.getRequestedPlaybackMode() == resolvedMode) {
        return;
    }

    const bool wasPlaying = audioEngine_.isPlaying() && !audioEngine_.isPaused();
    if (audioEngine_.isPlaying()) {
        audioEngine_.stop();
    }

    entry.setPlaybackMode(resolvedMode);
    saveCurrentSetlist();
    entryListBox_->repaintRow(selectedEntryIndex_);
    notifySaveLibraryState();

    if (entry.song.has_value() && onSongSelectedForPlayback) {
        onSongSelectedForPlayback(buildEffectiveSongForEntry(entry));
        preloadCurrentSetlist();
        if (wasPlaying) {
            audioEngine_.play();
        }
    }
}

void OpenSetView::setClickLoopForCurrentSong(bool clickLoop) {
    setPlaybackModeForCurrentSong(clickLoop ? PlaybackMode::ClickLoop : PlaybackMode::Tracks);
}

void OpenSetView::selectChordSheetForCurrentSong(std::optional<int64_t> chordSheetId) {
    if (!currentSetlist_ || selectedEntryIndex_ < 0 ||
        selectedEntryIndex_ >= static_cast<int>(currentSetlist_->entries.size())) {
        return;
    }

    auto& entry = currentSetlist_->entries[static_cast<size_t>(selectedEntryIndex_)];
    if (entry.chordSheetId == chordSheetId) {
        return;
    }

    entry.chordSheetId = chordSheetId;
    saveCurrentSetlist();

    if (entry.song.has_value() && onChordSheetSelectedForCurrentSong) {
        onChordSheetSelectedForCurrentSong(buildEffectiveSongForEntry(entry));
    }
}

std::optional<int64_t> OpenSetView::getSelectedChordSheetIdForCurrentSong() const {
    if (!currentSetlist_ || selectedEntryIndex_ < 0 ||
        selectedEntryIndex_ >= static_cast<int>(currentSetlist_->entries.size())) {
        return std::nullopt;
    }
    return currentSetlist_->entries[static_cast<size_t>(selectedEntryIndex_)].chordSheetId;
}

void OpenSetView::updateNotesForCurrentSong(const std::string& newNotes) {
    if (!currentSetlist_ || selectedEntryIndex_ < 0 ||
        selectedEntryIndex_ >= static_cast<int>(currentSetlist_->entries.size())) {
        return;
    }
    auto& entry = currentSetlist_->entries[static_cast<size_t>(selectedEntryIndex_)];
    if (entry.customNotes.has_value() && *entry.customNotes == newNotes) {
        return;
    }
    entry.customNotes = newNotes;
    if (entry.id.has_value()) {
        db_.updateSetlistItemNotes(*entry.id, newNotes);
    } else {
        saveCurrentSetlist();
    }
    if (onNotesUpdatedForCurrentSong) {
        onNotesUpdatedForCurrentSong(newNotes);
    }
}

std::string OpenSetView::getEffectiveNotesForCurrentSong() const {
    if (!currentSetlist_ || selectedEntryIndex_ < 0 ||
        selectedEntryIndex_ >= static_cast<int>(currentSetlist_->entries.size())) {
        return "";
    }
    return currentSetlist_->entries[static_cast<size_t>(selectedEntryIndex_)].getEffectiveNotes();
}

std::string OpenSetView::getLibraryNotesForCurrentSong() const {
    if (!currentSetlist_ || selectedEntryIndex_ < 0 ||
        selectedEntryIndex_ >= static_cast<int>(currentSetlist_->entries.size())) {
        return "";
    }
    const auto& entry = currentSetlist_->entries[static_cast<size_t>(selectedEntryIndex_)];
    return entry.song.has_value() ? entry.song->notes : "";
}

bool OpenSetView::canSelectPreviousSong() const {
    return currentSetlist_.has_value() && selectedEntryIndex_ > 0 &&
           selectedEntryIndex_ < static_cast<int>(currentSetlist_->entries.size());
}

bool OpenSetView::canSelectNextSong() const {
    if (!currentSetlist_.has_value() || currentSetlist_->entries.empty()) return false;
    return selectedEntryIndex_ < static_cast<int>(currentSetlist_->entries.size()) - 1;
}

void OpenSetView::selectPreviousSong() {
    if (!canSelectPreviousSong()) return;
    audioEngine_.stop();
    entryListBox_->selectRow(selectedEntryIndex_ - 1);
}

void OpenSetView::selectNextSong() {
    if (!canSelectNextSong()) return;
    audioEngine_.stop();
    int nextRow = (selectedEntryIndex_ < 0) ? 0 : (selectedEntryIndex_ + 1);
    entryListBox_->selectRow(nextRow);
}

void OpenSetView::selectEntryAt(int rowIndex) {
    if (!currentSetlist_.has_value()) return;
    if (rowIndex < 0 || rowIndex >= static_cast<int>(currentSetlist_->entries.size())) return;
    if (rowIndex == selectedEntryIndex_) return;
    audioEngine_.stop();
    entryListBox_->selectRow(rowIndex);
}

std::string OpenSetView::getCurrentSetlistName() const {
    return currentSetlist_.has_value() ? currentSetlist_->name : "";
}

std::vector<StageSetlistItemSnapshot> OpenSetView::getCurrentSetlistItemsSnapshot() const {
    std::vector<StageSetlistItemSnapshot> items;
    if (!currentSetlist_.has_value()) return items;
    items.reserve(currentSetlist_->entries.size());
    for (const auto& e : currentSetlist_->entries) {
        StageSetlistItemSnapshot snap;
        snap.title = e.song.has_value() ? e.song->title : "Unknown Song";
        snap.artist = e.song.has_value() ? e.song->artist : "";
        snap.tempo = e.getEffectiveTempo();
        snap.key = e.getEffectiveKey();
        snap.timeSignature = e.getEffectiveTimeSignature();
        snap.notes = e.getEffectiveNotes();
        if (e.song.has_value()) {
            const std::string effChartPath = e.getEffectiveChordSheetPath();
            if (!effChartPath.empty()) {
                if (auto txt = ChordProService::readChordSheetText(effChartPath); txt.has_value()) {
                    snap.rawChordProText = std::move(*txt);
                }
            }
            if (const auto* arr = e.getSelectedArrangement(); arr != nullptr) {
                snap.chordFlow = arr->getEffectiveChordFlow();
            }
            const auto effPrint = e.getEffectivePrintSettings();
            snap.printColumns = effPrint.columns;
            snap.printCapoFret = effPrint.capoFret;
        }
        items.push_back(std::move(snap));
    }
    return items;
}

void OpenSetView::notifySongNavigationState() {
    audioEngine_.setTransitionConfig(getCurrentSongTransitionMode(), getCurrentSongCrossfadeBars(), canSelectNextSong());
    if (onSongNavigationStateChanged) {
        onSongNavigationStateChanged(canSelectPreviousSong(), canSelectNextSong());
    }
    notifySaveLibraryState();
}

std::pair<bool, std::string> OpenSetView::getSaveToLibraryState() const {
    if (!currentSetlist_ || selectedEntryIndex_ < 0 ||
        selectedEntryIndex_ >= static_cast<int>(currentSetlist_->entries.size())) {
        return { false, "No song selected" };
    }

    const auto& entry = currentSetlist_->entries[static_cast<size_t>(selectedEntryIndex_)];
    const bool hasOverride = entry.overrideTempo.has_value() ||
                             entry.overrideKey.has_value() ||
                             entry.overrideTimeSignature.has_value();
    if (!hasOverride) {
        return { false, "No unsaved Live changes for this song" };
    }

    const auto* arr = entry.getSelectedArrangement();
    if (arr != nullptr && !arr->tracks.empty()) {
        return { false, "Audio track arrangements keep their recorded Library defaults (use Reset to defaults to revert Live edits)" };
    }

    return { true, arr != nullptr
                       ? "Save tempo, key, and time signature changes to this arrangement in the Library"
                       : "Save tempo, key, and time signature changes to this song in the Library" };
}

std::pair<bool, std::string> OpenSetView::getResetToDefaultsState() const {
    if (!currentSetlist_ || selectedEntryIndex_ < 0 ||
        selectedEntryIndex_ >= static_cast<int>(currentSetlist_->entries.size())) {
        return { false, "No song selected" };
    }

    const auto& entry = currentSetlist_->entries[static_cast<size_t>(selectedEntryIndex_)];
    const bool hasOverride = entry.overrideTempo.has_value() ||
                             entry.overrideKey.has_value() ||
                             entry.overrideTimeSignature.has_value();
    if (!hasOverride) {
        return { false, "Song is already at its Library defaults" };
    }

    return { true, "Reset live BPM, Key, and Time Signature edits back to Library defaults" };
}

void OpenSetView::notifySaveLibraryState() {
    if (onSaveLibraryStateChanged) {
        auto [canSave, tip] = getSaveToLibraryState();
        onSaveLibraryStateChanged(canSave, tip);
    }
    if (onResetToDefaultsStateChanged) {
        auto [canReset, tip] = getResetToDefaultsState();
        onResetToDefaultsStateChanged(canReset, tip);
    }
}

SongTransitionMode OpenSetView::getCurrentSongTransitionMode() const {
    if (!currentSetlist_ || selectedEntryIndex_ < 0 ||
        selectedEntryIndex_ >= static_cast<int>(currentSetlist_->entries.size())) {
        return SongTransitionMode::CueNextSong;
    }
    return currentSetlist_->entries[static_cast<size_t>(selectedEntryIndex_)].transitionMode;
}

int OpenSetView::getCurrentSongCrossfadeBars() const {
    if (!currentSetlist_ || selectedEntryIndex_ < 0 ||
        selectedEntryIndex_ >= static_cast<int>(currentSetlist_->entries.size())) {
        return 1;
    }
    return clampCrossfadeBars(currentSetlist_->entries[static_cast<size_t>(selectedEntryIndex_)].transitionCrossfadeBars);
}

void OpenSetView::setCurrentSongTransition(SongTransitionMode mode, int crossfadeBars) {
    if (!currentSetlist_ || selectedEntryIndex_ < 0 ||
        selectedEntryIndex_ >= static_cast<int>(currentSetlist_->entries.size())) {
        return;
    }
    auto& entry = currentSetlist_->entries[static_cast<size_t>(selectedEntryIndex_)];
    entry.transitionMode = mode;
    entry.transitionCrossfadeBars = clampCrossfadeBars(crossfadeBars);
    audioEngine_.setTransitionConfig(entry.transitionMode, entry.transitionCrossfadeBars, canSelectNextSong());
    saveCurrentSetlist();
    entryListBox_->repaintRow(selectedEntryIndex_);
}

void OpenSetView::executeSongTransition(AudioEngine::TransitionTrigger trigger) {
    if (!canSelectNextSong()) {
        audioEngine_.stop();
        return;
    }

    const int nextRow = (selectedEntryIndex_ < 0) ? 0 : (selectedEntryIndex_ + 1);
    if (trigger == AudioEngine::TransitionTrigger::CrossfadeNext) {
        audioEngine_.setPreserveCrossfadeOnNextLoad(true);
        entryListBox_->selectRow(nextRow);
        audioEngine_.play();
    } else if (trigger == AudioEngine::TransitionTrigger::AutoplayNext) {
        entryListBox_->selectRow(nextRow);
        audioEngine_.play();
    } else if (trigger == AudioEngine::TransitionTrigger::CueNext) {
        entryListBox_->selectRow(nextRow);
    }
}

void OpenSetView::applySongParameters(int tempo, const std::string& key, const std::string& timeSignature) {
    if (!currentSetlist_ || selectedEntryIndex_ < 0 ||
        selectedEntryIndex_ >= static_cast<int>(currentSetlist_->entries.size()))
        return;

    auto& entry = currentSetlist_->entries[static_cast<size_t>(selectedEntryIndex_)];
    const int clampedTempo = std::clamp(tempo, 20, 300);
    const std::string cleanKey = key.empty() ? "C" : key;
    const std::string cleanSig = timeSignature.empty() ? "4/4" : timeSignature;

    if (entry.song.has_value()) {
        const auto* arr = entry.getSelectedArrangement();
        const bool hasArr = (arr != nullptr);
        const int baseTempo = (hasArr && arr->tempo > 0) ? arr->tempo : entry.song->tempo;
        const std::string baseKey = (hasArr && !arr->key.empty()) ? arr->key : entry.song->key;
        const std::string baseSig = (hasArr && !arr->timeSignature.empty()) ? arr->timeSignature : entry.song->timeSignature;

        entry.overrideTempo = (clampedTempo == baseTempo) ? std::nullopt : std::optional<int>(clampedTempo);
        entry.overrideKey = (cleanKey == baseKey) ? std::nullopt : std::optional<std::string>(cleanKey);
        entry.overrideTimeSignature = (cleanSig == baseSig) ? std::nullopt : std::optional<std::string>(cleanSig);
    } else {
        entry.overrideTempo = clampedTempo;
        entry.overrideKey = cleanKey;
        entry.overrideTimeSignature = cleanSig;
    }

    saveCurrentSetlist();
    entryListBox_->repaintRow(selectedEntryIndex_);
    notifySaveLibraryState();
}

bool OpenSetView::saveCurrentSongChangesToLibrary() {
    if (!currentSetlist_ || selectedEntryIndex_ < 0 ||
        selectedEntryIndex_ >= static_cast<int>(currentSetlist_->entries.size())) {
        return false;
    }

    auto& entry = currentSetlist_->entries[static_cast<size_t>(selectedEntryIndex_)];
    if (!entry.song.has_value()) {
        return false;
    }

    const bool hasOverride = entry.overrideTempo.has_value() ||
                             entry.overrideKey.has_value() ||
                             entry.overrideTimeSignature.has_value();
    if (!hasOverride) {
        return false;
    }

    const auto* selectedArr = entry.getSelectedArrangement();
    if (selectedArr != nullptr && !selectedArr->tracks.empty()) {
        return false;
    }

    const int effTempo = std::clamp(entry.getEffectiveTempo(), 20, 300);
    const std::string effKey = entry.getEffectiveKey().empty() ? "C" : entry.getEffectiveKey();
    const std::string effSig = entry.getEffectiveTimeSignature().empty() ? "4/4" : entry.getEffectiveTimeSignature();

    if (selectedArr != nullptr && selectedArr->id.has_value()) {
        const int64_t arrId = *selectedArr->id;
        db_.updateArrangementBaseParams(arrId, effTempo, effKey, effSig);
        for (auto& e : currentSetlist_->entries) {
            if (e.songId == entry.songId && e.song.has_value()) {
                for (auto& arr : e.song->arrangements) {
                    if (arr.id.has_value() && *arr.id == arrId) {
                        arr.tempo = effTempo;
                        arr.key = effKey;
                        arr.timeSignature = effSig;
                    }
                }
            }
        }
    } else {
        db_.updateSongBaseParams(entry.songId, effTempo, effKey, effSig);
        if (entry.song.has_value() && entry.song->tempo != effTempo) {
            if (!entry.song->chordSheets.empty()) {
                for (const auto& cs : entry.song->chordSheets) {
                    if (!cs.filePath.empty()) {
                        ChordProService::updateChordSheetTempo(cs.filePath, effTempo);
                    }
                }
            } else if (!entry.song->chordSheetPath.empty()) {
                ChordProService::updateChordSheetTempo(entry.song->chordSheetPath, effTempo);
            }
        }
        for (auto& e : currentSetlist_->entries) {
            if (e.songId == entry.songId && e.song.has_value()) {
                e.song->tempo = effTempo;
                e.song->key = effKey;
                e.song->timeSignature = effSig;
            }
        }
    }

    entry.overrideTempo = std::nullopt;
    entry.overrideKey = std::nullopt;
    entry.overrideTimeSignature = std::nullopt;
    saveCurrentSetlist();
    entryListBox_->repaint();
    notifySaveLibraryState();
    return true;
}

bool OpenSetView::resetCurrentSongToDefaults() {
    if (!currentSetlist_ || selectedEntryIndex_ < 0 ||
        selectedEntryIndex_ >= static_cast<int>(currentSetlist_->entries.size())) {
        return false;
    }

    auto& entry = currentSetlist_->entries[static_cast<size_t>(selectedEntryIndex_)];
    const bool hasOverride = entry.overrideTempo.has_value() ||
                             entry.overrideKey.has_value() ||
                             entry.overrideTimeSignature.has_value();
    if (!hasOverride) {
        return false;
    }

    entry.overrideTempo = std::nullopt;
    entry.overrideKey = std::nullopt;
    entry.overrideTimeSignature = std::nullopt;
    saveCurrentSetlist();
    entryListBox_->repaintRow(selectedEntryIndex_);
    notifySaveLibraryState();

    if (entry.song.has_value() && onSongResetToDefaults) {
        onSongResetToDefaults(buildEffectiveSongForEntry(entry));
    }
    return true;
}

void OpenSetView::syncSongClickSubdivisions(int64_t songId,
                                            std::optional<int64_t> arrangementId,
                                            bool clickEighths,
                                            bool clickSixteenths,
                                            float clickEighthsGain,
                                            float clickSixteenthsGain,
                                            bool clickAccent) {
    if (!currentSetlist_) return;
    for (auto& entry : currentSetlist_->entries) {
        if (entry.songId == songId && entry.song.has_value()) {
            if (arrangementId.has_value()) {
                for (auto& arr : entry.song->arrangements) {
                    if (arr.id.has_value() && *arr.id == *arrangementId) {
                        arr.clickAccent = clickAccent;
                        arr.clickEighths = clickEighths;
                        arr.clickSixteenths = clickSixteenths;
                        arr.clickEighthsGain = clickEighthsGain;
                        arr.clickSixteenthsGain = clickSixteenthsGain;
                    }
                }
            } else {
                entry.song->clickAccent = clickAccent;
                entry.song->clickEighths = clickEighths;
                entry.song->clickSixteenths = clickSixteenths;
                entry.song->clickEighthsGain = clickEighthsGain;
                entry.song->clickSixteenthsGain = clickSixteenthsGain;
            }
        }
    }
}

void OpenSetView::syncTrackMuted(int64_t trackId, bool muted) {
    if (!currentSetlist_) return;
    for (auto& entry : currentSetlist_->entries) {
        if (!entry.song.has_value()) continue;
        for (auto& tr : entry.song->tracks) {
            if (tr.id.has_value() && *tr.id == trackId) {
                tr.muted = muted;
            }
        }
        for (auto& arr : entry.song->arrangements) {
            for (auto& tr : arr.tracks) {
                if (tr.id.has_value() && *tr.id == trackId) {
                    tr.muted = muted;
                }
            }
        }
    }
}

void OpenSetView::syncTrackGain(int64_t trackId, float gain) {
    if (!currentSetlist_) return;
    for (auto& entry : currentSetlist_->entries) {
        if (!entry.song.has_value()) continue;
        for (auto& tr : entry.song->tracks) {
            if (tr.id.has_value() && *tr.id == trackId) {
                tr.gain = gain;
            }
        }
        for (auto& arr : entry.song->arrangements) {
            for (auto& tr : arr.tracks) {
                if (tr.id.has_value() && *tr.id == trackId) {
                    tr.gain = gain;
                }
            }
        }
    }
}

void OpenSetView::paint(juce::Graphics& g) {
    AppTheme::paintTintedPageBackground(g, getLocalBounds(), AppTheme::pageBgLive, AppTheme::tabLiveAccent);

    auto paintSidebarCard = [&](const juce::Rectangle<int>& bounds, const juce::String& title) {
        if (bounds.isEmpty()) return;
        auto r = bounds.toFloat().reduced(0.5f);
        g.setColour(AppTheme::bgPanel.withAlpha(0.68f));
        g.fillRoundedRectangle(r, 6.0f);
        g.setColour(AppTheme::borderCol.interpolatedWith(AppTheme::tabLiveAccent, 0.28f));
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

    paintSidebarCard(setControlsCardBounds_, "SET");
    paintSidebarCard(songsCardBounds_, "SONGS");
}

void OpenSetView::mouseDown(const juce::MouseEvent&) {
    hideAddSongDropdown();
}

void OpenSetView::resized() {
    // Left Area: Set controls card + Songs card (20% of window width, aligned flush with right panel)
    const int setlistWidth = std::max(195, getWidth() / 5);
    auto leftArea = juce::Rectangle<int>(8, 4, setlistWidth, std::max(0, getHeight() - 8));

    // Top Card: "Set" (Setlist picker -> Print Chord Sheets)
    const int labelW = 50;
    const int pickBtnW = 28;
    const int rowGap = 6;
    const int cardPadX = 8;
    const int cardHeaderTop = 34; // 6px top + 22px title + 6px gap
    const int cardPadBottom = 8;
    const int setCardH = cardHeaderTop + 28 + rowGap + 26 + rowGap + 26 + rowGap + 26 + cardPadBottom;
    setControlsCardBounds_ = leftArea.removeFromTop(setCardH);
    auto setInner = setControlsCardBounds_.reduced(cardPadX, 0)
                                          .withTrimmedTop(cardHeaderTop)
                                          .withTrimmedBottom(cardPadBottom);

    auto setRow = setInner.removeFromTop(28);
    setSelectLabel_.setBounds(setRow.removeFromLeft(labelW));
    setPicker_.setBounds(setRow);

    setInner.removeFromTop(rowGap);

    auto timeRow = setInner.removeFromTop(26);
    timeLabel_.setBounds(timeRow.removeFromLeft(labelW));
    if (dateTimePickerButton_) {
        dateTimePickerButton_->setBounds(timeRow.removeFromRight(pickBtnW));
        timeRow.removeFromRight(4);
    }
    dateTimeEditor_.setBounds(timeRow);

    setInner.removeFromTop(rowGap);

    auto setBtnRow = setInner.removeFromTop(26);
    const int setBtnGap = 5;
    const int availSetBtnW = std::max(0, setBtnRow.getWidth() - setBtnGap * 2);
    const int newW = availSetBtnW / 3;
    const int dupW = availSetBtnW / 3;
    newSetButton_.setBounds(setBtnRow.removeFromLeft(newW));
    setBtnRow.removeFromLeft(setBtnGap);
    duplicateSetButton_.setBounds(setBtnRow.removeFromLeft(dupW));
    setBtnRow.removeFromLeft(setBtnGap);
    deleteSetButton_.setBounds(setBtnRow);

    setInner.removeFromTop(rowGap);
    printSetButton_.setBounds(setInner.removeFromTop(26));

    leftArea.removeFromTop(8);

    // Bottom Card: "SONGS" (Song list + Add song bar)
    songsCardBounds_ = leftArea;
    auto songsInner = songsCardBounds_.reduced(cardPadX, 0)
                                      .withTrimmedTop(cardHeaderTop)
                                      .withTrimmedBottom(cardPadBottom);

    auto addSongBar = songsInner.removeFromBottom(28);
    addSongBarBounds_ = addSongBar;
    auto toggleBounds = addSongBar.removeFromRight(26);
    addSongBar.removeFromRight(2);
    if (addSongFilterEditor_) addSongFilterEditor_->setBounds(addSongBar);
    if (addSongDropdownButton_) addSongDropdownButton_->setBounds(toggleBounds);
    if (addSongDropdownOverlay_ && addSongDropdownOverlay_->isVisible()) {
        positionAddSongDropdown();
    }

    songsInner.removeFromBottom(8);
    entryListBox_->setBounds(songsInner);

    // Right Area: Full-height playback & mixer panel with 8px gap from sidebar cards
    const int rightX = leftArea.getRight() + 8;
    transportArea_ = juce::Rectangle<int>(rightX,
                                          4,
                                          std::max(0, getWidth() - rightX - 4),
                                          std::max(0, getHeight() - 8));
}

void OpenSetView::showTimePopup() {
    auto [curDate, curTime] = parseSetDateTimeDisplay(dateTimeEditor_.getText());
    auto timePop = std::make_unique<TimePopupComponent>(curDate, curTime);
    timePop->onDateTimeSelected = [this](const juce::String& selectedDate, const juce::String& selectedTime) {
        dateTimeEditor_.setText(formatSetDateTimeDisplay(selectedDate.toStdString(), selectedTime.toStdString()), false);
        saveCurrentSetlist();
    };
    juce::CallOutBox::launchAsynchronously(std::move(timePop), dateTimeEditor_.getScreenBounds(), nullptr);
}

void OpenSetView::openPrintableSetDialog() {
    if (!currentSetlist_.has_value() || currentSetlist_->entries.empty()) return;

    // Reload from DB so we have fresh song printSettings & chordSheetPaths while preserving live set state
    Setlist setForPrint = *currentSetlist_;
    if (setForPrint.id.has_value()) {
        if (auto fresh = db_.loadSetlist(*setForPrint.id); fresh.has_value()) {
            setForPrint = std::move(*fresh);
            currentSetlist_ = setForPrint;
        }
    }

    class SetPrintDialogWindow : public juce::DialogWindow {
    public:
        SetPrintDialogWindow(const juce::String& title, std::function<void()> onClose)
            : juce::DialogWindow(title, AppTheme::bgDark, true, true),
              onClose_(std::move(onClose)) {}

        void closeButtonPressed() override {
            if (onClose_) onClose_();
        }

    private:
        std::function<void()> onClose_;
    };

    const juce::String windowTitle = setForPrint.name.empty()
        ? "Print Chord Sheets"
        : ("Print Chord Sheets - " + juce::String::fromUTF8(setForPrint.name.c_str()));

    auto dlg = std::make_unique<SetlistPrintDialogComponent>(setForPrint, db_);

    juce::Component::SafePointer<OpenSetView> safeThis(this);
    const std::optional<int64_t> targetSetId = setForPrint.id;

    dlg->onEntryPrintSettingsChanged = [safeThis, targetSetId](int entryIndex, const SetlistEntry& updatedEntry) {
        if (safeThis == nullptr) return;
        if (safeThis->currentSetlist_.has_value() && safeThis->currentSetlist_->id == targetSetId &&
            entryIndex >= 0 && entryIndex < static_cast<int>(safeThis->currentSetlist_->entries.size())) {
            auto& target = safeThis->currentSetlist_->entries[static_cast<size_t>(entryIndex)];
            target.printColumnsOverride = updatedEntry.printColumnsOverride;
            target.printFontSizeOverride = updatedEntry.printFontSizeOverride;
            target.printCapoOverride = updatedEntry.printCapoOverride;
            target.printKeyOverride = updatedEntry.printKeyOverride;
            target.printIncluded = updatedEntry.printIncluded;
        }
    };

    dlg->onSongPrintSettingsSaved = [safeThis](int64_t songId, const SongPrintSettings& newDefaults) {
        if (safeThis == nullptr || !safeThis->currentSetlist_.has_value()) return;
        for (auto& e : safeThis->currentSetlist_->entries) {
            if (e.songId == songId && e.song.has_value()) {
                e.song->printSettings = newDefaults;
            }
        }
    };

    dlg->onCloseClicked = [safeThis]() {
        if (safeThis != nullptr) safeThis->printSetWindow_.reset();
    };

    const int defaultW = 1140;
    const int defaultH = 800;

    if (!printSetWindow_) {
        printSetWindow_ = std::make_unique<SetPrintDialogWindow>(windowTitle, [safeThis]() {
            if (safeThis != nullptr) safeThis->printSetWindow_.reset();
        });
        printSetWindow_->setUsingNativeTitleBar(true);
        printSetWindow_->setResizable(true, true);
        printSetWindow_->setResizeLimits(760, 520, 1920, 1440);
        dlg->setSize(defaultW, defaultH);
        printSetWindow_->setContentOwned(dlg.release(), true);
        printSetWindow_->centreAroundComponent(this, defaultW, defaultH);
        printSetWindow_->setVisible(true);
    } else {
        printSetWindow_->setName(windowTitle);
        const int prevW = std::max(defaultW, printSetWindow_->getContentComponent()
                                             ? printSetWindow_->getContentComponent()->getWidth()
                                             : defaultW);
        const int prevH = std::max(520, printSetWindow_->getContentComponent()
                                            ? printSetWindow_->getContentComponent()->getHeight()
                                            : defaultH);
        dlg->setSize(prevW, prevH);
        printSetWindow_->setContentOwned(dlg.release(), true);
        printSetWindow_->setVisible(true);
        printSetWindow_->toFront(true);
    }
}

} // namespace tracks
