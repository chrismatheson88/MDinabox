#include "TimePopupComponent.h"
#include "../../Common/AppTheme.h"
#include <iomanip>
#include <sstream>

namespace tracks {

TimePopupComponent::TimePopupComponent(const juce::String& initialDateStr,
                                       const juce::String& initialTimeStr) {
    auto now = juce::Time::getCurrentTime();
    todayYear_ = now.getYear();
    todayMonth_ = now.getMonth();
    todayDay_ = now.getDayOfMonth();

    parseInitialDate(initialDateStr);
    parseInitialTime(initialTimeStr);

    // --- Calendar Controls ---
    prevMonthButton_.setWantsKeyboardFocus(false);
    prevMonthButton_.setColour(juce::TextButton::buttonColourId, AppTheme::bgInput);
    prevMonthButton_.onClick = [this]() {
        viewMonth_--;
        if (viewMonth_ < 0) {
            viewMonth_ = 11;
            viewYear_--;
        }
        updateMonthView();
    };
    addAndMakeVisible(prevMonthButton_);

    nextMonthButton_.setWantsKeyboardFocus(false);
    nextMonthButton_.setColour(juce::TextButton::buttonColourId, AppTheme::bgInput);
    nextMonthButton_.onClick = [this]() {
        viewMonth_++;
        if (viewMonth_ > 11) {
            viewMonth_ = 0;
            viewYear_++;
        }
        updateMonthView();
    };
    addAndMakeVisible(nextMonthButton_);

    monthYearLabel_.setFont(juce::Font(juce::FontOptions(12.5f, juce::Font::bold)));
    monthYearLabel_.setColour(juce::Label::textColourId, AppTheme::textLight);
    monthYearLabel_.setJustificationType(juce::Justification::centred);
    addAndMakeVisible(monthYearLabel_);

    todayButton_.setWantsKeyboardFocus(false);
    todayButton_.setColour(juce::TextButton::buttonColourId, AppTheme::bgInput);
    todayButton_.onClick = [this]() {
        viewYear_ = todayYear_;
        viewMonth_ = todayMonth_;
        selectedYear_ = todayYear_;
        selectedMonth_ = todayMonth_;
        selectedDay_ = todayDay_;
        updateMonthView();
        updatePreviewLabel();
        notifySelection();
    };
    addAndMakeVisible(todayButton_);

    for (int i = 0; i < totalCells; ++i) {
        dayButtons_[i].setWantsKeyboardFocus(false);
        dayButtons_[i].setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel);
        addAndMakeVisible(dayButtons_[i]);
    }

    // --- Time Controls ---
    amButton_.setWantsKeyboardFocus(false);
    amButton_.onClick = [this]() {
        isPm_ = false;
        updateTimeHighlights();
        updatePreviewLabel();
        notifySelection();
    };
    addAndMakeVisible(amButton_);

    pmButton_.setWantsKeyboardFocus(false);
    pmButton_.onClick = [this]() {
        isPm_ = true;
        updateTimeHighlights();
        updatePreviewLabel();
        notifySelection();
    };
    addAndMakeVisible(pmButton_);

    nowButton_.setWantsKeyboardFocus(false);
    nowButton_.setColour(juce::TextButton::buttonColourId, AppTheme::bgInput);
    nowButton_.setTooltip("Set date to today and time to now");
    nowButton_.onClick = [this]() {
        auto current = juce::Time::getCurrentTime();
        viewYear_ = selectedYear_ = todayYear_ = current.getYear();
        viewMonth_ = selectedMonth_ = todayMonth_ = current.getMonth();
        selectedDay_ = todayDay_ = current.getDayOfMonth();

        int h = current.getHours();
        isPm_ = (h >= 12);
        selectedHour_ = h % 12;
        if (selectedHour_ == 0) selectedHour_ = 12;

        int m = current.getMinutes();
        if (m < 8) selectedMinute_ = 0;
        else if (m < 23) selectedMinute_ = 15;
        else if (m < 38) selectedMinute_ = 30;
        else if (m < 53) selectedMinute_ = 45;
        else {
            selectedMinute_ = 0;
            selectedHour_ = (selectedHour_ % 12) + 1;
            if (selectedHour_ == 12) {
                isPm_ = !isPm_;
            }
        }

        updateMonthView();
        updateTimeHighlights();
        updatePreviewLabel();
        notifySelection();
    };
    addAndMakeVisible(nowButton_);

    for (int i = 0; i < 12; ++i) {
        int h = i + 1;
        hourButtons_[i].setWantsKeyboardFocus(false);
        hourButtons_[i].setButtonText(juce::String(h));
        hourButtons_[i].onClick = [this, h]() {
            selectedHour_ = h;
            updateTimeHighlights();
            updatePreviewLabel();
            notifySelection();
        };
        addAndMakeVisible(hourButtons_[i]);
    }

    const char* minLabels[4] = { ":00", ":15", ":30", ":45" };
    const int minVals[4] = { 0, 15, 30, 45 };
    for (int i = 0; i < 4; ++i) {
        int m = minVals[i];
        minuteButtons_[i].setWantsKeyboardFocus(false);
        minuteButtons_[i].setButtonText(minLabels[i]);
        minuteButtons_[i].onClick = [this, m]() {
            selectedMinute_ = m;
            updateTimeHighlights();
            updatePreviewLabel();
            notifySelection();
        };
        addAndMakeVisible(minuteButtons_[i]);
    }

    // --- Footer Controls ---
    previewLabel_.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::bold)));
    previewLabel_.setColour(juce::Label::textColourId, AppTheme::textLight);
    previewLabel_.setJustificationType(juce::Justification::centredLeft);
    addAndMakeVisible(previewLabel_);

    clearButton_.setWantsKeyboardFocus(false);
    clearButton_.setColour(juce::TextButton::buttonColourId, AppTheme::bgInput);
    clearButton_.onClick = [this]() {
        if (onDateTimeSelected) {
            onDateTimeSelected({}, {});
        }
        dismissPopup();
    };
    addAndMakeVisible(clearButton_);

    doneButton_.setWantsKeyboardFocus(false);
    doneButton_.setColour(juce::TextButton::buttonColourId, AppTheme::primaryBlue);
    doneButton_.setColour(juce::TextButton::textColourOffId, juce::Colours::white);
    doneButton_.onClick = [this]() {
        notifySelection();
        dismissPopup();
    };
    addAndMakeVisible(doneButton_);

    updateMonthView();
    updateTimeHighlights();
    updatePreviewLabel();
    setSize(490, 282);
}

void TimePopupComponent::parseInitialDate(const juce::String& str) {
    auto parts = juce::StringArray::fromTokens(str.trim(), "-", "");
    if (parts.size() == 3) {
        int y = parts[0].getIntValue();
        int m = parts[1].getIntValue() - 1; // 1-based to 0-based
        int d = parts[2].getIntValue();
        if (y >= 1970 && m >= 0 && m <= 11 && d >= 1 && d <= 31) {
            selectedYear_ = y;
            selectedMonth_ = m;
            selectedDay_ = std::min(d, getDaysInMonth(y, m));
            viewYear_ = y;
            viewMonth_ = m;
            return;
        }
    }
    selectedYear_ = todayYear_;
    selectedMonth_ = todayMonth_;
    selectedDay_ = todayDay_;
    viewYear_ = todayYear_;
    viewMonth_ = todayMonth_;
}

void TimePopupComponent::parseInitialTime(const juce::String& str) {
    juce::String s = str.trim().toLowerCase();
    if (s.isEmpty()) {
        selectedHour_ = 10;
        selectedMinute_ = 0;
        isPm_ = false;
        return;
    }

    isPm_ = s.contains("pm");
    s = s.replace("am", "").replace("pm", "").trim();

    auto parts = juce::StringArray::fromTokens(s, ":", "");
    if (!parts.isEmpty()) {
        int h = parts[0].getIntValue();
        if (h == 0) {
            isPm_ = false;
            selectedHour_ = 12;
        } else if (h >= 13 && h <= 23) {
            isPm_ = true;
            selectedHour_ = h - 12;
        } else if (h >= 1 && h <= 12) {
            selectedHour_ = h;
        }

        if (parts.size() >= 2) {
            int m = parts[1].getIntValue();
            if (m < 8) selectedMinute_ = 0;
            else if (m < 23) selectedMinute_ = 15;
            else if (m < 38) selectedMinute_ = 30;
            else selectedMinute_ = 45;
        }
    }
}

int TimePopupComponent::getDaysInMonth(int year, int month) {
    if (month == 1) {
        bool isLeap = (year % 4 == 0 && (year % 100 != 0 || year % 400 == 0));
        return isLeap ? 29 : 28;
    }
    if (month == 3 || month == 5 || month == 8 || month == 10) {
        return 30;
    }
    return 31;
}

juce::String TimePopupComponent::getFormattedDate() const {
    std::ostringstream oss;
    oss << selectedYear_ << "-"
        << std::setw(2) << std::setfill('0') << (selectedMonth_ + 1) << "-"
        << std::setw(2) << std::setfill('0') << selectedDay_;
    return oss.str();
}

juce::String TimePopupComponent::getFormattedTime() const {
    std::ostringstream oss;
    oss << selectedHour_ << ":"
        << std::setw(2) << std::setfill('0') << selectedMinute_
        << (isPm_ ? " PM" : " AM");
    return oss.str();
}

void TimePopupComponent::updateMonthView() {
    juce::Time firstDay(viewYear_, viewMonth_, 1, 12, 0);
    monthYearLabel_.setText(firstDay.getMonthName(false) + " " + juce::String(viewYear_), juce::dontSendNotification);

    int startDayOfWeek = firstDay.getDayOfWeek(); // 0 = Sun, 6 = Sat
    int daysInCurrentMonth = getDaysInMonth(viewYear_, viewMonth_);

    for (int i = 0; i < totalCells; ++i) {
        int dayNum = i - startDayOfWeek + 1;
        if (dayNum >= 1 && dayNum <= daysInCurrentMonth) {
            dayButtons_[i].setVisible(true);
            dayButtons_[i].setButtonText(juce::String(dayNum));

            bool isSelected = (viewYear_ == selectedYear_ && viewMonth_ == selectedMonth_ && dayNum == selectedDay_);
            bool isToday = (viewYear_ == todayYear_ && viewMonth_ == todayMonth_ && dayNum == todayDay_);

            if (isSelected) {
                dayButtons_[i].setColour(juce::TextButton::buttonColourId, AppTheme::primaryBlue);
            } else if (isToday) {
                dayButtons_[i].setColour(juce::TextButton::buttonColourId, AppTheme::accentGreen.withAlpha(0.4f));
            } else {
                dayButtons_[i].setColour(juce::TextButton::buttonColourId, AppTheme::bgInput);
            }

            dayButtons_[i].onClick = [this, dayNum]() {
                selectedYear_ = viewYear_;
                selectedMonth_ = viewMonth_;
                selectedDay_ = dayNum;
                updateMonthView();
                updatePreviewLabel();
                notifySelection();
            };
        } else {
            dayButtons_[i].setVisible(false);
        }
    }
}

void TimePopupComponent::updateTimeHighlights() {
    amButton_.setColour(juce::TextButton::buttonColourId,
                        !isPm_ ? AppTheme::primaryBlue : AppTheme::bgInput);
    pmButton_.setColour(juce::TextButton::buttonColourId,
                        isPm_ ? AppTheme::primaryBlue : AppTheme::bgInput);

    for (int i = 0; i < 12; ++i) {
        int h = i + 1;
        bool isSel = (h == selectedHour_);
        hourButtons_[i].setColour(juce::TextButton::buttonColourId,
                                  isSel ? AppTheme::primaryBlue : AppTheme::bgInput);
    }

    const int minVals[4] = { 0, 15, 30, 45 };
    for (int i = 0; i < 4; ++i) {
        bool isSel = (minVals[i] == selectedMinute_);
        minuteButtons_[i].setColour(juce::TextButton::buttonColourId,
                                    isSel ? AppTheme::accentGreen : AppTheme::bgInput);
    }
}

void TimePopupComponent::updatePreviewLabel() {
    previewLabel_.setText(getFormattedDate() + "   " + getFormattedTime(), juce::dontSendNotification);
}

void TimePopupComponent::notifySelection() {
    if (onDateTimeSelected) {
        onDateTimeSelected(getFormattedDate(), getFormattedTime());
    }
}

void TimePopupComponent::dismissPopup() {
    if (auto* callout = findParentComponentOfClass<juce::CallOutBox>()) {
        callout->dismiss();
    }
}

void TimePopupComponent::paint(juce::Graphics& g) {
    g.fillAll(AppTheme::bgPanel);

    // Calendar pane weekday header
    g.setFont(juce::Font(juce::FontOptions(10.0f, juce::Font::bold)));
    g.setColour(AppTheme::textMuted);

    const char* days[] = { "Su", "Mo", "Tu", "We", "Th", "Fr", "Sa" };
    const float calX = static_cast<float>(calendarPaneBounds_.getX());
    const float calW = static_cast<float>(calendarPaneBounds_.getWidth());
    const float colW = calW / 7.0f;
    const float weekHeaderY = static_cast<float>(calendarPaneBounds_.getY() + 30);
    for (int i = 0; i < 7; ++i) {
        g.drawText(days[i], calX + static_cast<float>(i) * colW, weekHeaderY, colW, 15.0f, juce::Justification::centred);
    }

    g.setColour(AppTheme::borderCol);
    g.drawHorizontalLine(calendarPaneBounds_.getY() + 47, calX, calX + calW);

    // Vertical divider between Calendar pane and Time pane
    g.drawVerticalLine(paneDividerX_,
                       static_cast<float>(calendarPaneBounds_.getY()),
                       static_cast<float>(footerTopY_ - 6));

    // Time pane sub-headers (HOUR / MIN)
    const int timeSubY = timePaneBounds_.getY() + 30;
    g.setColour(AppTheme::textMuted);
    g.drawText("HOUR",
               timePaneBounds_.getX(),
               timeSubY,
               std::max(1, hourMinDividerX_ - timePaneBounds_.getX() - 4),
               15,
               juce::Justification::centredLeft);
    g.drawText("MIN",
               hourMinDividerX_ + 6,
               timeSubY,
               std::max(1, timePaneBounds_.getRight() - (hourMinDividerX_ + 6)),
               15,
               juce::Justification::centredLeft);

    g.setColour(AppTheme::borderCol);
    g.drawHorizontalLine(timePaneBounds_.getY() + 47,
                         static_cast<float>(timePaneBounds_.getX()),
                         static_cast<float>(timePaneBounds_.getRight()));
    g.drawVerticalLine(hourMinDividerX_,
                       static_cast<float>(timeSubY),
                       static_cast<float>(footerTopY_ - 6));

    // Footer top divider
    g.drawHorizontalLine(footerTopY_, 8.0f, static_cast<float>(getWidth() - 8));
}

void TimePopupComponent::resized() {
    auto area = getLocalBounds().reduced(10, 8);

    // Footer bar at bottom
    auto footer = area.removeFromBottom(30);
    footerTopY_ = footer.getY() - 6;
    area.removeFromBottom(12);

    doneButton_.setBounds(footer.removeFromRight(62));
    footer.removeFromRight(6);
    clearButton_.setBounds(footer.removeFromRight(52));
    footer.removeFromRight(8);
    previewLabel_.setBounds(footer);

    // Left pane: Calendar (~53% width)
    const int calW = 248;
    calendarPaneBounds_ = area.removeFromLeft(calW);
    auto calArea = calendarPaneBounds_;

    paneDividerX_ = area.getX() + 7;
    area.removeFromLeft(15);

    // Right pane: Time
    timePaneBounds_ = area;
    auto timeArea = timePaneBounds_;

    // Calendar header: < > Month Year Today
    auto calHeader = calArea.removeFromTop(26);
    prevMonthButton_.setBounds(calHeader.removeFromLeft(24));
    calHeader.removeFromLeft(4);
    nextMonthButton_.setBounds(calHeader.removeFromLeft(24));
    calHeader.removeFromLeft(4);
    todayButton_.setBounds(calHeader.removeFromRight(46));
    monthYearLabel_.setBounds(calHeader);

    calArea.removeFromTop(24); // space for weekday header painted in paint()

    const float dayColW = static_cast<float>(calArea.getWidth()) / 7.0f;
    const float dayRowH = static_cast<float>(calArea.getHeight()) / 6.0f;
    for (int r = 0; r < 6; ++r) {
        for (int c = 0; c < 7; ++c) {
            int idx = r * 7 + c;
            int x = calArea.getX() + static_cast<int>(static_cast<float>(c) * dayColW + 1.0f);
            int y = calArea.getY() + static_cast<int>(static_cast<float>(r) * dayRowH + 1.0f);
            int w = static_cast<int>(dayColW - 2.0f);
            int h = static_cast<int>(dayRowH - 2.0f);
            dayButtons_[idx].setBounds(x, y, w, h);
        }
    }

    // Time header: AM PM Now
    auto timeHeader = timeArea.removeFromTop(26);
    amButton_.setBounds(timeHeader.removeFromLeft(42));
    timeHeader.removeFromLeft(4);
    pmButton_.setBounds(timeHeader.removeFromLeft(42));
    nowButton_.setBounds(timeHeader.removeFromRight(46));

    timeArea.removeFromTop(24); // space for HOUR / MIN labels painted in paint()

    // Left part of time pane: 3x4 hour grid
    const int minColW = 58;
    auto hourArea = timeArea.removeFromLeft(std::max(60, timeArea.getWidth() - minColW - 12));
    hourMinDividerX_ = timeArea.getX() + 5;
    timeArea.removeFromLeft(12);
    auto minArea = timeArea;

    const float hColW = static_cast<float>(hourArea.getWidth()) / 3.0f;
    const float hRowH = static_cast<float>(hourArea.getHeight()) / 4.0f;
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 3; ++c) {
            int idx = r * 3 + c;
            int x = hourArea.getX() + static_cast<int>(static_cast<float>(c) * hColW + 1.0f);
            int y = hourArea.getY() + static_cast<int>(static_cast<float>(r) * hRowH + 1.0f);
            int w = static_cast<int>(hColW - 2.0f);
            int h = static_cast<int>(hRowH - 2.0f);
            hourButtons_[idx].setBounds(x, y, w, h);
        }
    }

    const float mRowH = static_cast<float>(minArea.getHeight()) / 4.0f;
    for (int i = 0; i < 4; ++i) {
        int y = minArea.getY() + static_cast<int>(static_cast<float>(i) * mRowH + 1.0f);
        int h = static_cast<int>(mRowH - 2.0f);
        minuteButtons_[i].setBounds(minArea.getX(), y, minArea.getWidth(), h);
    }
}

} // namespace tracks
