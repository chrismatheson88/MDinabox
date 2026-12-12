#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>

namespace tracks {

/**
 * Combined Date & Time picker popup for scheduling a setlist in a single window.
 * Left pane: month calendar grid with Today shortcut.
 * Right pane: AM/PM, 1..12 hour grid, :00/:15/:30/:45 minutes, and Now shortcut.
 * Footer: live formatted preview, Clear, and Done buttons.
 */
class TimePopupComponent : public juce::Component {
public:
    TimePopupComponent(const juce::String& initialDateStr = {},
                       const juce::String& initialTimeStr = {});
    ~TimePopupComponent() override = default;

    std::function<void(const juce::String& formattedDate, const juce::String& formattedTime)> onDateTimeSelected;

    juce::String getFormattedDate() const;
    juce::String getFormattedTime() const;

    void resized() override;
    void paint(juce::Graphics& g) override;

private:
    // Date state
    int viewYear_ = 2026;
    int viewMonth_ = 10; // 0-based: 0 = Jan, 11 = Dec
    int selectedYear_ = 2026;
    int selectedMonth_ = 10;
    int selectedDay_ = 1;
    int todayYear_ = 2026;
    int todayMonth_ = 10;
    int todayDay_ = 1;

    // Time state
    int selectedHour_ = 10;
    int selectedMinute_ = 0; // 0, 15, 30, 45
    bool isPm_ = false;

    // Calendar controls
    juce::TextButton prevMonthButton_{"<"};
    juce::TextButton nextMonthButton_{">"};
    juce::Label monthYearLabel_;
    juce::TextButton todayButton_{"Today"};
    static constexpr int totalCells = 42; // 6 weeks * 7 days
    juce::TextButton dayButtons_[totalCells];

    // Time controls
    juce::TextButton amButton_{"AM"};
    juce::TextButton pmButton_{"PM"};
    juce::TextButton nowButton_{"Now"};
    juce::TextButton hourButtons_[12];
    juce::TextButton minuteButtons_[4];

    // Footer controls
    juce::Label previewLabel_;
    juce::TextButton clearButton_{"Clear"};
    juce::TextButton doneButton_{"Done"};

    // Layout geometry cached for paint()
    juce::Rectangle<int> calendarPaneBounds_;
    juce::Rectangle<int> timePaneBounds_;
    int paneDividerX_ = 0;
    int hourMinDividerX_ = 0;
    int footerTopY_ = 0;

    void parseInitialDate(const juce::String& str);
    void parseInitialTime(const juce::String& str);
    void updateMonthView();
    void updateTimeHighlights();
    void updatePreviewLabel();
    void notifySelection();
    void dismissPopup();
    static int getDaysInMonth(int year, int month);
};

} // namespace tracks
