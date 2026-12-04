#include "BatchChordProImportDialog.h"
#include "../../Common/AppTheme.h"
#include "../../Models/ChordProParser.h"
#include "../../Services/ChordProService.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <optional>
#include <unordered_set>

namespace fs = std::filesystem;

namespace tracks {

namespace {

constexpr const char* kBatchKeys[24] = {
    "C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B",
    "Am", "Bbm", "Bm", "Cm", "C#m", "Dm", "Ebm", "Em", "Fm", "F#m", "Gm", "Abm"
};

constexpr const char* kBatchSigs[7] = { "4/4", "3/4", "6/8", "12/8", "2/4", "5/4", "7/8" };

std::string normalizeKeyForBatchPicker(const std::string& rawKey) {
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

std::optional<int> parseTempoBpmForBatch(const std::string& rawTempo) {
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

std::string normalizeTimeSigForBatch(const std::string& rawSig) {
    std::string compact;
    for (unsigned char c : rawSig) {
        if (!std::isspace(c)) compact.push_back(static_cast<char>(c));
    }
    for (const char* sig : kBatchSigs) {
        if (compact == sig) return sig;
    }
    return {};
}

std::string fallbackTitleFromPath(const fs::path& p) {
    std::string stem = p.stem().string();
    if (stem.find(' ') == std::string::npos && stem.find('_') != std::string::npos) {
        std::replace(stem.begin(), stem.end(), '_', ' ');
    }
    stem = ChordProParser::trim(stem);
    return stem.empty() ? "Untitled Song" : stem;
}

std::string normalizedTitleKey(const std::string& title) {
    return ChordProParser::toLower(ChordProParser::trim(title));
}

struct TableColLayout {
    int checkX = 0, checkW = 34;
    int titleX = 34, titleW = 240;
    int artistX = 274, artistW = 190;
    int keyX = 464, keyW = 72;
    int bpmX = 536, bpmW = 64;
    int timeX = 600, timeW = 70;
    int statusX = 670, statusW = 140;

    static TableColLayout compute(int totalW) {
        TableColLayout c;
        c.checkX = 0;
        c.checkW = 36;
        c.statusW = 132;
        c.timeW = 74;
        c.bpmW = 64;
        c.keyW = 74;

        const int fixedW = c.checkW + c.keyW + c.bpmW + c.timeW + c.statusW + 24;
        const int flexW = std::max(180, totalW - fixedW);
        c.titleW = static_cast<int>(flexW * 0.56f);
        c.artistW = flexW - c.titleW;

        int x = c.checkW;
        c.titleX = x; x += c.titleW + 6;
        c.artistX = x; x += c.artistW + 6;
        c.keyX = x; x += c.keyW + 4;
        c.bpmX = x; x += c.bpmW + 4;
        c.timeX = x; x += c.timeW + 4;
        c.statusX = x;
        return c;
    }
};

} // namespace

// ============================================================================
// TableRowsComponent: Scrollable candidate rows with single floating inline editor
// ============================================================================
class BatchChordProImportDialog::TableRowsComponent : public juce::Component {
public:
    enum { kRowHeight = 36 };

    explicit TableRowsComponent(BatchChordProImportDialog& owner) : owner_(owner) {
        auto setupEd = [this](juce::TextEditor& ed, const juce::String& placeholder) {
            ed.setFont(juce::FontOptions(12.5f));
            ed.setColour(juce::TextEditor::backgroundColourId, AppTheme::bgInput);
            ed.setColour(juce::TextEditor::textColourId, AppTheme::textLight);
            ed.setColour(juce::TextEditor::outlineColourId, AppTheme::primaryBlue.withAlpha(0.75f));
            ed.setTextToShowWhenEmpty(placeholder, AppTheme::textMuted.withAlpha(0.55f));
            ed.onTextChange = [this]() {
                if (!syncingEditors_) commitInlineEditors();
            };
            addChildComponent(ed);
        };

        setupEd(titleEd_, "Song Title");
        setupEd(artistEd_, "Artist");
        setupEd(tempoEd_, "120");
        tempoEd_.setInputRestrictions(3, "0123456789");
        tempoEd_.setJustification(juce::Justification::centred);

        for (int i = 0; i < 24; ++i) {
            keyBox_.addItem(kBatchKeys[i], i + 1);
        }
        keyBox_.setWantsKeyboardFocus(false);
        keyBox_.onChange = [this]() {
            if (!syncingEditors_) commitInlineEditors();
        };
        addChildComponent(keyBox_);

        for (int i = 0; i < 7; ++i) {
            timeSigBox_.addItem(kBatchSigs[i], i + 1);
        }
        timeSigBox_.setWantsKeyboardFocus(false);
        timeSigBox_.onChange = [this]() {
            if (!syncingEditors_) commitInlineEditors();
        };
        addChildComponent(timeSigBox_);
    }

    void syncEditorsToActiveRow() {
        const int row = owner_.activeRow_;
        const bool showEditors = (row >= 0 && row < static_cast<int>(owner_.candidates_.size()) &&
                                  !owner_.candidates_[static_cast<size_t>(row)].hasError);
        titleEd_.setVisible(showEditors);
        artistEd_.setVisible(showEditors);
        keyBox_.setVisible(showEditors);
        tempoEd_.setVisible(showEditors);
        timeSigBox_.setVisible(showEditors);

        if (!showEditors) {
            repaint();
            return;
        }

        const auto& cand = owner_.candidates_[static_cast<size_t>(row)];
        syncingEditors_ = true;
        titleEd_.setText(juce::String::fromUTF8(cand.title.c_str()), false);
        artistEd_.setText(juce::String::fromUTF8(cand.artist.c_str()), false);
        tempoEd_.setText(juce::String(cand.tempo), false);
        keyBox_.setText(juce::String::fromUTF8(cand.key.c_str()), juce::dontSendNotification);
        timeSigBox_.setText(juce::String::fromUTF8(cand.timeSignature.c_str()), juce::dontSendNotification);
        syncingEditors_ = false;

        layoutEditorsForActiveRow();
        repaint();
    }

    void commitInlineEditors() {
        const int row = owner_.activeRow_;
        if (row < 0 || row >= static_cast<int>(owner_.candidates_.size())) return;
        auto& cand = owner_.candidates_[static_cast<size_t>(row)];
        if (cand.hasError) return;

        cand.title = titleEd_.getText().trim().toStdString();
        cand.artist = artistEd_.getText().trim().toStdString();
        const int parsedBpm = tempoEd_.getText().trim().getIntValue();
        if (parsedBpm >= 20 && parsedBpm <= 300) {
            cand.tempo = parsedBpm;
            cand.tempoFromFile = true;
        }
        const std::string chosenKey = keyBox_.getText().toStdString();
        if (!chosenKey.empty()) {
            if (chosenKey != cand.key) cand.keyFromFile = true;
            cand.key = chosenKey;
        }
        const std::string chosenSig = timeSigBox_.getText().toStdString();
        if (!chosenSig.empty()) {
            if (chosenSig != cand.timeSignature) cand.timeSigFromFile = true;
            cand.timeSignature = chosenSig;
        }

        cand.isDuplicate = owner_.isTitleDuplicateOfLibrary(cand.title);
        owner_.updateSummaryAndButtons();
        repaint();
    }

    void layoutEditorsForActiveRow() {
        const int row = owner_.activeRow_;
        if (row < 0 || row >= static_cast<int>(owner_.candidates_.size()) ||
            owner_.candidates_[static_cast<size_t>(row)].hasError) {
            return;
        }
        const auto cols = TableColLayout::compute(getWidth());
        const int y = row * kRowHeight + 4;
        const int h = kRowHeight - 8;

        titleEd_.setBounds(cols.titleX, y, cols.titleW, h);
        artistEd_.setBounds(cols.artistX, y, cols.artistW, h);
        keyBox_.setBounds(cols.keyX, y, cols.keyW, h);
        tempoEd_.setBounds(cols.bpmX, y, cols.bpmW, h);
        timeSigBox_.setBounds(cols.timeX, y, cols.timeW, h);
    }

    void paint(juce::Graphics& g) override {
        g.fillAll(AppTheme::bgPanel);
        const int w = getWidth();
        const auto cols = TableColLayout::compute(w);
        const int n = static_cast<int>(owner_.candidates_.size());

        for (int i = 0; i < n; ++i) {
            const int y = i * kRowHeight;
            const auto& cand = owner_.candidates_[static_cast<size_t>(i)];
            const bool isActive = (i == owner_.activeRow_);

            if (isActive) {
                g.setColour(AppTheme::primaryBlue.withAlpha(0.20f));
                g.fillRect(0, y, w, kRowHeight);
            } else if (i % 2 == 1) {
                g.setColour(AppTheme::bgDark.withAlpha(0.28f));
                g.fillRect(0, y, w, kRowHeight);
            }

            // Checkbox in column 0
            juce::Rectangle<float> box(10.0f, static_cast<float>(y) + (static_cast<float>(kRowHeight) - 16.0f) * 0.5f,
                                       16.0f, 16.0f);
            if (cand.hasError) {
                g.setColour(AppTheme::bgInput.withAlpha(0.4f));
                g.fillRoundedRectangle(box, 3.0f);
                g.setColour(AppTheme::dangerRed.withAlpha(0.45f));
                g.drawRoundedRectangle(box, 3.0f, 1.0f);
            } else if (cand.selected) {
                g.setColour(AppTheme::primaryBlue);
                g.fillRoundedRectangle(box, 3.0f);
                juce::Path check;
                check.startNewSubPath(box.getX() + 3.5f, box.getCentreY());
                check.lineTo(box.getX() + 6.8f, box.getBottom() - 3.5f);
                check.lineTo(box.getRight() - 3.0f, box.getY() + 3.5f);
                g.setColour(juce::Colours::white);
                g.strokePath(check, juce::PathStrokeType(2.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            } else {
                g.setColour(AppTheme::bgInput);
                g.fillRoundedRectangle(box, 3.0f);
                g.setColour(AppTheme::borderCol.brighter(0.25f));
                g.drawRoundedRectangle(box, 3.0f, 1.2f);
            }

            const bool editingThisRow = (isActive && !cand.hasError);
            const float textAlpha = cand.hasError ? 0.55f : (cand.selected ? 1.0f : 0.52f);

            if (!editingThisRow) {
                // Title
                g.setFont(juce::FontOptions(12.5f, juce::Font::bold));
                g.setColour((cand.hasError ? AppTheme::dangerRed.brighter(0.2f) : AppTheme::textLight).withAlpha(textAlpha));
                const std::string dispTitle = cand.title.empty() ? cand.fileName : cand.title;
                g.drawText(juce::String::fromUTF8(dispTitle.c_str()),
                           cols.titleX + 2, y, cols.titleW - 4, kRowHeight, juce::Justification::centredLeft, true);

                // Artist (or error summary on error rows)
                g.setFont(juce::FontOptions(12.0f));
                if (cand.hasError) {
                    g.setColour(AppTheme::dangerRed.brighter(0.25f));
                    g.drawText(juce::String::fromUTF8(cand.errorMessage.c_str()),
                               cols.artistX + 2, y, cols.artistW + cols.keyW + cols.bpmW + cols.timeW, kRowHeight,
                               juce::Justification::centredLeft, true);
                } else {
                    g.setColour(AppTheme::textMuted.withAlpha(textAlpha));
                    g.drawText(cand.artist.empty() ? "-" : juce::String::fromUTF8(cand.artist.c_str()),
                               cols.artistX + 2, y, cols.artistW - 4, kRowHeight, juce::Justification::centredLeft, true);

                    // Key
                    g.setColour((cand.keyFromFile ? AppTheme::textLight : AppTheme::textMuted).withAlpha(textAlpha));
                    g.drawText(juce::String::fromUTF8((cand.key + (cand.keyFromFile ? "" : "*")).c_str()),
                               cols.keyX, y, cols.keyW, kRowHeight, juce::Justification::centred, true);

                    // Tempo
                    g.setColour((cand.tempoFromFile ? AppTheme::textLight : AppTheme::textMuted).withAlpha(textAlpha));
                    g.drawText(juce::String(cand.tempo) + (cand.tempoFromFile ? "" : "*"),
                               cols.bpmX, y, cols.bpmW, kRowHeight, juce::Justification::centred, true);

                    // Time Sig
                    g.setColour((cand.timeSigFromFile ? AppTheme::textLight : AppTheme::textMuted).withAlpha(textAlpha));
                    g.drawText(juce::String::fromUTF8((cand.timeSignature + (cand.timeSigFromFile ? "" : "*")).c_str()),
                               cols.timeX, y, cols.timeW, kRowHeight, juce::Justification::centred, true);
                }
            }

            // Status pill in rightmost column
            juce::String badgeText;
            juce::Colour badgeCol = AppTheme::accentGreen;
            if (cand.hasError) {
                badgeText = "Error";
                badgeCol = AppTheme::dangerRed;
            } else if (cand.isDuplicate) {
                badgeText = "Already in Library";
                badgeCol = AppTheme::warningAmber;
            } else if (cand.wasConverted) {
                badgeText = "Auto-Converted";
                badgeCol = AppTheme::primaryBlue;
            } else {
                badgeText = "ChordPro";
                badgeCol = AppTheme::accentGreen;
            }

            juce::Rectangle<float> pill(static_cast<float>(cols.statusX),
                                        static_cast<float>(y) + 7.0f,
                                        static_cast<float>(std::max(60, w - cols.statusX - 8)),
                                        static_cast<float>(kRowHeight) - 14.0f);
            g.setColour(badgeCol.withAlpha(0.18f));
            g.fillRoundedRectangle(pill, 4.0f);
            g.setColour(badgeCol.withAlpha(0.65f));
            g.drawRoundedRectangle(pill, 4.0f, 1.0f);
            g.setFont(juce::FontOptions(10.5f, juce::Font::bold));
            g.setColour(badgeCol.brighter(0.45f));
            g.drawText(badgeText, pill.toNearestInt(), juce::Justification::centred, true);

            g.setColour(AppTheme::borderCol.withAlpha(0.45f));
            g.drawHorizontalLine(y + kRowHeight - 1, 0.0f, static_cast<float>(w));
        }
    }

    void mouseDown(const juce::MouseEvent& e) override {
        const int n = static_cast<int>(owner_.candidates_.size());
        const int row = e.y / kRowHeight;
        if (row < 0 || row >= n) return;

        const auto cols = TableColLayout::compute(getWidth());
        if (e.x < cols.checkW) {
            if (!owner_.candidates_[static_cast<size_t>(row)].hasError) {
                owner_.setRowSelected(row, !owner_.candidates_[static_cast<size_t>(row)].selected);
            }
            return;
        }
        owner_.selectRowForEdit(row);
    }

    void resized() override {
        layoutEditorsForActiveRow();
    }

private:
    BatchChordProImportDialog& owner_;
    juce::TextEditor titleEd_;
    juce::TextEditor artistEd_;
    juce::ComboBox keyBox_;
    juce::TextEditor tempoEd_;
    juce::ComboBox timeSigBox_;
    bool syncingEditors_ = false;
};

// ============================================================================
// BatchChordProImportDialog Static Preparation Helpers
// ============================================================================
std::vector<std::string> BatchChordProImportDialog::collectChordFilesInDirectory(const std::string& directoryPath) {
    std::vector<std::string> result;
    std::error_code ec;
    const fs::path dir(directoryPath);
    if (!fs::exists(dir, ec) || !fs::is_directory(dir, ec)) {
        return result;
    }
    for (const auto& entry : fs::directory_iterator(dir, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        const std::string name = entry.path().filename().string();
        if (!name.empty() && name[0] == '.') continue;
        if (ChordProService::isSupportedChordSheetExtension(entry.path().extension().string())) {
            result.push_back(entry.path().string());
        }
    }
    std::sort(result.begin(), result.end());
    return result;
}

std::vector<BatchChordProCandidate> BatchChordProImportDialog::prepareCandidates(
    const std::vector<std::string>& filePaths,
    const std::vector<Song>& existingSongs) {
    std::unordered_set<std::string> existingTitles;
    for (const auto& s : existingSongs) {
        const std::string norm = normalizedTitleKey(s.title);
        if (!norm.empty()) existingTitles.insert(norm);
    }

    std::vector<BatchChordProCandidate> out;
    out.reserve(filePaths.size());

    for (const auto& filePath : filePaths) {
        BatchChordProCandidate cand;
        const fs::path srcPath(filePath);
        cand.sourcePath = filePath;
        cand.fileName = srcPath.filename().string();
        cand.title = fallbackTitleFromPath(srcPath);

        if (!ChordProService::isSupportedChordSheetExtension(srcPath.extension().string())) {
            cand.hasError = true;
            cand.selected = false;
            cand.errorMessage = "Unsupported file extension";
            out.push_back(std::move(cand));
            continue;
        }

        std::string readErr;
        auto maybeText = ChordProService::readChordSheetText(filePath, &readErr);
        if (!maybeText.has_value()) {
            cand.hasError = true;
            cand.selected = false;
            cand.errorMessage = readErr.empty() ? "Could not read file" : readErr;
            out.push_back(std::move(cand));
            continue;
        }

        bool hasVisible = false;
        for (unsigned char ch : *maybeText) {
            if (!std::isspace(ch)) {
                hasVisible = true;
                break;
            }
        }
        if (!hasVisible) {
            cand.hasError = true;
            cand.selected = false;
            cand.errorMessage = "File is empty";
            out.push_back(std::move(cand));
            continue;
        }

        // Convert plain-text chords-over-lyrics -> ChordPro BEFORE autofilling song details
        const auto conv = ChordProParser::convertToChordProIfNeeded(*maybeText);
        cand.convertedChordProText = conv.chordProText;
        cand.wasConverted = conv.wasConverted;

        const ChordProDocument parsed = ChordProParser::parse(cand.convertedChordProText);
        cand.title = !parsed.title.empty() ? parsed.title : fallbackTitleFromPath(srcPath);
        cand.artist = parsed.artist;

        if (auto bpm = parseTempoBpmForBatch(parsed.tempo); bpm.has_value()) {
            cand.tempo = *bpm;
            cand.tempoFromFile = true;
        } else {
            cand.tempo = 120;
            cand.tempoFromFile = false;
        }

        const std::string normKey = normalizeKeyForBatchPicker(parsed.key);
        if (!normKey.empty()) {
            cand.key = normKey;
            cand.keyFromFile = true;
        } else {
            cand.key = "C";
            cand.keyFromFile = false;
        }

        const std::string normSig = normalizeTimeSigForBatch(parsed.timeSignature);
        if (!normSig.empty()) {
            cand.timeSignature = normSig;
            cand.timeSigFromFile = true;
        } else {
            cand.timeSignature = "4/4";
            cand.timeSigFromFile = false;
        }

        if (!parsed.capo.empty()) {
            cand.notes = "Capo " + parsed.capo;
        }

        cand.isDuplicate = (existingTitles.count(normalizedTitleKey(cand.title)) > 0);
        cand.selected = !cand.hasError && !cand.isDuplicate;
        out.push_back(std::move(cand));
    }

    return out;
}

// ============================================================================
// BatchChordProImportDialog
// ============================================================================
BatchChordProImportDialog::BatchChordProImportDialog(
    std::vector<BatchChordProCandidate> candidates,
    std::vector<Song> existingSongs,
    std::function<void(std::vector<BatchChordProCandidate>)> onConfirm)
    : candidates_(std::move(candidates)),
      onConfirm_(std::move(onConfirm)) {
    setWantsKeyboardFocus(true);
    for (const auto& s : existingSongs) {
        const std::string norm = normalizedTitleKey(s.title);
        if (!norm.empty()) existingTitlesLower_.push_back(norm);
    }

    titleLabel_.setFont(juce::FontOptions(18.0f, juce::Font::bold));
    titleLabel_.setColour(juce::Label::textColourId, AppTheme::textLight);
    addAndMakeVisible(titleLabel_);

    summaryLabel_.setFont(juce::FontOptions(12.0f));
    summaryLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
    addAndMakeVisible(summaryLabel_);

    selectAllBtn_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel);
    selectAllBtn_.setWantsKeyboardFocus(false);
    selectAllBtn_.onClick = [this]() { selectAllValid(); };
    addAndMakeVisible(selectAllBtn_);

    deselectAllBtn_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel);
    deselectAllBtn_.setWantsKeyboardFocus(false);
    deselectAllBtn_.onClick = [this]() { deselectAll(); };
    addAndMakeVisible(deselectAllBtn_);

    rowsComponent_ = std::make_unique<TableRowsComponent>(*this);
    tableViewport_.setViewedComponent(rowsComponent_.get(), false);
    tableViewport_.setScrollBarsShown(true, false);
    tableViewport_.setScrollBarThickness(8);
    addAndMakeVisible(tableViewport_);

    previewHeaderLabel_.setFont(juce::FontOptions(12.0f, juce::Font::bold));
    previewHeaderLabel_.setColour(juce::Label::textColourId, AppTheme::textLight);
    addAndMakeVisible(previewHeaderLabel_);

    previewBox_.setMultiLine(true, true);
    previewBox_.setReadOnly(true);
    previewBox_.setScrollbarsShown(true);
    previewBox_.setCaretVisible(false);
    previewBox_.setFont(juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), 12.0f, juce::Font::plain));
    previewBox_.setColour(juce::TextEditor::backgroundColourId, juce::Colour(0xFF0E1118));
    previewBox_.setColour(juce::TextEditor::textColourId, AppTheme::textLight.withAlpha(0.90f));
    previewBox_.setColour(juce::TextEditor::outlineColourId, AppTheme::borderCol);
    addAndMakeVisible(previewBox_);

    legendLabel_.setFont(juce::FontOptions(11.0f, juce::Font::italic));
    legendLabel_.setColour(juce::Label::textColourId, AppTheme::textMuted);
    addAndMakeVisible(legendLabel_);

    cancelButton_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel);
    cancelButton_.onClick = [this]() { closeDialog(); };
    addAndMakeVisible(cancelButton_);

    importButton_.setColour(juce::TextButton::buttonColourId, AppTheme::primaryBlue);
    importButton_.setColour(juce::TextButton::textColourOffId, juce::Colours::white);
    importButton_.onClick = [this]() { confirmImport(); };
    addAndMakeVisible(importButton_);

    setSize(980, 660);
    if (!candidates_.empty()) {
        selectRowForEdit(0);
    }
    updateSummaryAndButtons();
}

BatchChordProImportDialog::~BatchChordProImportDialog() = default;

bool BatchChordProImportDialog::isTitleDuplicateOfLibrary(const std::string& title) const {
    const std::string norm = normalizedTitleKey(title);
    if (norm.empty()) return false;
    return std::find(existingTitlesLower_.begin(), existingTitlesLower_.end(), norm) != existingTitlesLower_.end();
}

int BatchChordProImportDialog::getSelectedCount() const {
    int count = 0;
    for (const auto& c : candidates_) {
        if (c.selected && !c.hasError) ++count;
    }
    return count;
}

void BatchChordProImportDialog::selectRowForEdit(int rowIndex) {
    if (rowIndex < 0 || rowIndex >= static_cast<int>(candidates_.size())) return;
    if (rowsComponent_) {
        rowsComponent_->commitInlineEditors();
    }
    activeRow_ = rowIndex;
    if (rowsComponent_) {
        rowsComponent_->syncEditorsToActiveRow();
    }
    updatePreviewForActiveRow();
}

void BatchChordProImportDialog::setRowSelected(int rowIndex, bool selected) {
    if (rowIndex < 0 || rowIndex >= static_cast<int>(candidates_.size())) return;
    auto& cand = candidates_[static_cast<size_t>(rowIndex)];
    if (cand.hasError) return;
    cand.selected = selected;
    updateSummaryAndButtons();
    if (rowsComponent_) rowsComponent_->repaint();
}

void BatchChordProImportDialog::setActiveRowEdits(const std::string& title,
                                                  const std::string& artist,
                                                  int tempo,
                                                  const std::string& key,
                                                  const std::string& timeSig) {
    if (activeRow_ < 0 || activeRow_ >= static_cast<int>(candidates_.size())) return;
    auto& cand = candidates_[static_cast<size_t>(activeRow_)];
    if (cand.hasError) return;
    cand.title = title;
    cand.artist = artist;
    cand.tempo = std::clamp(tempo, 20, 300);
    cand.tempoFromFile = true;
    if (!key.empty()) {
        cand.key = key;
        cand.keyFromFile = true;
    }
    if (!timeSig.empty()) {
        cand.timeSignature = timeSig;
        cand.timeSigFromFile = true;
    }
    cand.isDuplicate = isTitleDuplicateOfLibrary(cand.title);
    if (rowsComponent_) rowsComponent_->syncEditorsToActiveRow();
    updateSummaryAndButtons();
}

void BatchChordProImportDialog::selectAllValid() {
    for (auto& c : candidates_) {
        if (!c.hasError) c.selected = true;
    }
    updateSummaryAndButtons();
    if (rowsComponent_) rowsComponent_->repaint();
}

void BatchChordProImportDialog::deselectAll() {
    for (auto& c : candidates_) {
        c.selected = false;
    }
    updateSummaryAndButtons();
    if (rowsComponent_) rowsComponent_->repaint();
}

void BatchChordProImportDialog::updateSummaryAndButtons() {
    int total = static_cast<int>(candidates_.size());
    int nativeCount = 0;
    int convertedCount = 0;
    int dupCount = 0;
    int errCount = 0;
    int selectedCount = 0;

    for (const auto& c : candidates_) {
        if (c.hasError) {
            ++errCount;
        } else {
            if (c.wasConverted) ++convertedCount;
            else ++nativeCount;
            if (c.isDuplicate) ++dupCount;
            if (c.selected) ++selectedCount;
        }
    }

    juce::String sum = juce::String(total) + (total == 1 ? " file scanned" : " files scanned");
    juce::StringArray parts;
    if (nativeCount > 0) parts.add(juce::String(nativeCount) + " ChordPro");
    if (convertedCount > 0) parts.add(juce::String(convertedCount) + " Auto-Converted");
    if (dupCount > 0) parts.add(juce::String(dupCount) + (dupCount == 1 ? " Duplicate" : " Duplicates"));
    if (errCount > 0) parts.add(juce::String(errCount) + (errCount == 1 ? " Error" : " Errors"));
    if (!parts.isEmpty()) {
        sum += "  -  " + parts.joinIntoString(", ");
    }
    summaryLabel_.setText(sum, juce::dontSendNotification);

    importButton_.setButtonText(selectedCount == 1
                                    ? "Import 1 Song"
                                    : ("Import " + juce::String(selectedCount) + " Songs"));
    importButton_.setEnabled(selectedCount > 0);
}

void BatchChordProImportDialog::updatePreviewForActiveRow() {
    if (activeRow_ < 0 || activeRow_ >= static_cast<int>(candidates_.size())) {
        previewHeaderLabel_.setText("Converted ChordPro Preview", juce::dontSendNotification);
        previewBox_.setText("", false);
        return;
    }

    const auto& cand = candidates_[static_cast<size_t>(activeRow_)];
    juce::String hdr = "Preview: " + juce::String::fromUTF8(cand.fileName.c_str());
    if (cand.hasError) {
        hdr += "  [Error]";
        previewHeaderLabel_.setColour(juce::Label::textColourId, AppTheme::dangerRed.brighter(0.25f));
        previewBox_.setText("Cannot import this file:\n" + juce::String::fromUTF8(cand.errorMessage.c_str()), false);
    } else {
        hdr += cand.wasConverted ? "  [Auto-Converted to ChordPro]" : "  [Native ChordPro]";
        if (!cand.notes.empty()) {
            hdr += "  -  " + juce::String::fromUTF8(cand.notes.c_str());
        }
        previewHeaderLabel_.setColour(juce::Label::textColourId,
                                      cand.wasConverted ? AppTheme::primaryBlue.brighter(0.35f) : AppTheme::textLight);
        previewBox_.setText(juce::String::fromUTF8(cand.convertedChordProText.c_str()), false);
    }
    previewHeaderLabel_.setText(hdr, juce::dontSendNotification);
    previewBox_.moveCaretToTop(false);
}

void BatchChordProImportDialog::confirmImport() {
    if (rowsComponent_) {
        rowsComponent_->commitInlineEditors();
    }
    std::vector<BatchChordProCandidate> chosen;
    for (auto& c : candidates_) {
        if (c.selected && !c.hasError) {
            if (ChordProParser::trim(c.title).empty()) {
                c.title = fallbackTitleFromPath(fs::path(c.sourcePath));
            }
            chosen.push_back(c);
        }
    }
    auto cb = onConfirm_;
    closeDialog();
    if (cb && !chosen.empty()) {
        cb(std::move(chosen));
    }
}

void BatchChordProImportDialog::closeDialog() {
    if (auto* dw = findParentComponentOfClass<juce::DialogWindow>()) {
        dw->exitModalState(0);
    }
}

void BatchChordProImportDialog::paint(juce::Graphics& g) {
    g.fillAll(AppTheme::bgDark);

    // Table frame & column headers
    if (!tableFrameBounds_.isEmpty()) {
        auto r = tableFrameBounds_.toFloat().reduced(0.5f);
        g.setColour(AppTheme::bgPanel);
        g.fillRoundedRectangle(r, 6.0f);
        g.setColour(AppTheme::borderCol);
        g.drawRoundedRectangle(r, 6.0f, 1.0f);
    }

    if (!columnHeaderBounds_.isEmpty()) {
        g.setColour(AppTheme::headerBg);
        g.fillRect(columnHeaderBounds_);
        g.setColour(AppTheme::borderCol);
        g.drawHorizontalLine(columnHeaderBounds_.getBottom(),
                             static_cast<float>(columnHeaderBounds_.getX()),
                             static_cast<float>(columnHeaderBounds_.getRight()));

        const int contentW = rowsComponent_ ? rowsComponent_->getWidth() : columnHeaderBounds_.getWidth();
        const auto cols = TableColLayout::compute(contentW);
        const int ox = columnHeaderBounds_.getX();
        const int oy = columnHeaderBounds_.getY();
        const int oh = columnHeaderBounds_.getHeight();

        g.setFont(juce::FontOptions(11.0f, juce::Font::bold));
        g.setColour(AppTheme::textMuted);
        g.drawText("TITLE", ox + cols.titleX + 2, oy, cols.titleW, oh, juce::Justification::centredLeft);
        g.drawText("ARTIST", ox + cols.artistX + 2, oy, cols.artistW, oh, juce::Justification::centredLeft);
        g.drawText("KEY", ox + cols.keyX, oy, cols.keyW, oh, juce::Justification::centred);
        g.drawText("BPM", ox + cols.bpmX, oy, cols.bpmW, oh, juce::Justification::centred);
        g.drawText("TIME", ox + cols.timeX, oy, cols.timeW, oh, juce::Justification::centred);
        g.drawText("STATUS", ox + cols.statusX, oy, std::max(60, contentW - cols.statusX - 8), oh, juce::Justification::centred);
    }
}

void BatchChordProImportDialog::resized() {
    auto area = getLocalBounds().reduced(16);

    // Top header row
    auto topRow = area.removeFromTop(44);
    auto rightBtns = topRow.removeFromRight(224);
    deselectAllBtn_.setBounds(rightBtns.removeFromRight(102).withSizeKeepingCentre(102, 28));
    rightBtns.removeFromRight(8);
    selectAllBtn_.setBounds(rightBtns.removeFromRight(114).withSizeKeepingCentre(114, 28));

    titleLabel_.setBounds(topRow.removeFromTop(24));
    summaryLabel_.setBounds(topRow);

    area.removeFromTop(10);

    // Bottom footer buttons
    auto footer = area.removeFromBottom(34);
    importButton_.setBounds(footer.removeFromRight(156));
    footer.removeFromRight(8);
    cancelButton_.setBounds(footer.removeFromRight(84));
    footer.removeFromRight(12);
    legendLabel_.setBounds(footer);

    area.removeFromBottom(10);

    // Preview section at bottom (~30% height, min 135px)
    const int previewTotalH = std::clamp(static_cast<int>(area.getHeight() * 0.32f), 135, 200);
    auto previewArea = area.removeFromBottom(previewTotalH);
    previewHeaderLabel_.setBounds(previewArea.removeFromTop(20));
    previewArea.removeFromTop(4);
    previewFrameBounds_ = previewArea;
    previewBox_.setBounds(previewArea);

    area.removeFromBottom(12);

    // Table area
    tableFrameBounds_ = area;
    auto innerTable = area.reduced(1);
    columnHeaderBounds_ = innerTable.removeFromTop(26);
    tableViewport_.setBounds(innerTable);

    if (rowsComponent_) {
        const int totalH = static_cast<int>(candidates_.size()) * TableRowsComponent::kRowHeight;
        const int scrollW = (totalH > innerTable.getHeight()) ? tableViewport_.getScrollBarThickness() : 0;
        const int contentW = std::max(360, innerTable.getWidth() - scrollW);
        rowsComponent_->setSize(contentW, std::max(innerTable.getHeight(), totalH));
        rowsComponent_->layoutEditorsForActiveRow();
    }
}

bool BatchChordProImportDialog::keyPressed(const juce::KeyPress& key) {
    if (key == juce::KeyPress::escapeKey) {
        closeDialog();
        return true;
    }
    return false;
}

} // namespace tracks
