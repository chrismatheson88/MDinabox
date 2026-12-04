#include "HelpDialogComponent.h"
#include "../../Common/AppTheme.h"
#include <algorithm>
#include <cctype>
#include <cmath>

namespace tracks {

namespace {

std::string toLowerCopy(const std::string& s) {
    std::string out = s;
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return out;
}

bool containsAllTokens(const std::string& haystackLower, const std::string& queryLower) {
    size_t pos = 0;
    while (pos < queryLower.size()) {
        while (pos < queryLower.size() && std::isspace(static_cast<unsigned char>(queryLower[pos]))) ++pos;
        if (pos >= queryLower.size()) break;
        size_t end = pos;
        while (end < queryLower.size() && !std::isspace(static_cast<unsigned char>(queryLower[end]))) ++end;
        const std::string token = queryLower.substr(pos, end - pos);
        if (haystackLower.find(token) == std::string::npos) {
            return false;
        }
        pos = end;
    }
    return true;
}

} // namespace

// ============================================================================
// ContentCanvas: Pre-laid-out scrollable cards + dynamic Shortcuts/MIDI table
// ============================================================================
class HelpDialogComponent::ContentCanvas : public juce::Component {
public:
    struct ShortcutRow {
        std::string actionName;
        std::string category;
        std::string keyText;
        std::string midiText;
    };

    struct DisplayCard {
        std::string categoryTag;
        juce::Colour accent;
        std::string heading;
        std::string body;
        std::string tip;
        juce::Rectangle<float> bounds;
        juce::Rectangle<float> bodyBounds;
        juce::Rectangle<float> tipBounds;
    };

    ContentCanvas() { setOpaque(true); }

    void setContent(const std::string& headerTitle,
                    const std::string& headerSubtitle,
                    juce::Colour headerAccent,
                    std::vector<DisplayCard> cards,
                    std::vector<ShortcutRow> shortcutRows,
                    const std::string& shortcutsSummary,
                    int viewportWidth) {
        headerTitle_ = headerTitle;
        headerSubtitle_ = headerSubtitle;
        headerAccent_ = headerAccent;
        cards_ = std::move(cards);
        shortcutRows_ = std::move(shortcutRows);
        shortcutsSummary_ = shortcutsSummary;
        relayout(std::max(320, viewportWidth));
        repaint();
    }

    int getVisibleCardCount() const { return static_cast<int>(cards_.size()); }

    void relayout(int width) {
        const float padX = 22.0f;
        const float innerW = std::max(260.0f, static_cast<float>(width) - padX * 2.0f);
        float y = 20.0f;

        // Category title + subtitle block
        headerRect_ = juce::Rectangle<float>(padX, y, innerW, 28.0f);
        y += 30.0f;
        if (!headerSubtitle_.empty()) {
            subtitleRect_ = juce::Rectangle<float>(padX, y, innerW, 20.0f);
            y += 28.0f;
        } else {
            subtitleRect_ = {};
            y += 8.0f;
        }

        const juce::Font bodyFont { juce::FontOptions(13.5f) };
        const juce::Font tipFont { juce::FontOptions(12.5f) };

        auto measureWrappedHeight = [](const std::string& text, const juce::Font& font, float maxW) -> float {
            if (text.empty()) return 0.0f;
            juce::AttributedString attr;
            attr.setWordWrap(juce::AttributedString::byWord);
            attr.setLineSpacing(3.5f);
            attr.append(juce::String::fromUTF8(text.c_str()), font, AppTheme::textLight);
            juce::TextLayout tl;
            tl.createLayout(attr, std::max(80.0f, maxW));
            return std::ceil(tl.getHeight()) + 4.0f;
        };

        for (auto& card : cards_) {
            const float cardPad = 14.0f;
            const float textW = std::max(120.0f, innerW - cardPad * 2.0f);
            float cy = y + cardPad;
            if (!card.categoryTag.empty()) {
                cy += 20.0f;
            }
            cy += 24.0f; // heading
            const float bodyH = measureWrappedHeight(card.body, bodyFont, textW);
            card.bodyBounds = juce::Rectangle<float>(padX + cardPad, cy, textW, bodyH);
            cy += bodyH;

            if (!card.tip.empty()) {
                cy += 8.0f;
                const float tipH = measureWrappedHeight("Tip: " + card.tip, tipFont, textW - 20.0f) + 14.0f;
                card.tipBounds = juce::Rectangle<float>(padX + cardPad, cy, textW, tipH);
                cy += tipH;
            } else {
                card.tipBounds = {};
            }

            cy += cardPad;
            card.bounds = juce::Rectangle<float>(padX, y, innerW, cy - y);
            y = cy + 12.0f;
        }

        // Dynamic shortcuts / MIDI table (when active)
        tableTopY_ = y;
        if (!shortcutRows_.empty()) {
            if (!shortcutsSummary_.empty()) {
                summaryRect_ = juce::Rectangle<float>(padX, y, innerW, 22.0f);
                y += 30.0f;
            } else {
                summaryRect_ = {};
            }
            tableHeaderY_ = y;
            y += 28.0f;
            y += static_cast<float>(shortcutRows_.size()) * 32.0f + 16.0f;
        }

        setSize(width, std::max(320, static_cast<int>(std::ceil(y + 18.0f))));
    }

    void paint(juce::Graphics& g) override {
        g.fillAll(juce::Colour(0xFF131620));

        // Header
        g.setColour(AppTheme::textLight);
        g.setFont(juce::FontOptions(20.0f, juce::Font::bold));
        g.drawText(juce::String::fromUTF8(headerTitle_.c_str()),
                   headerRect_.toNearestInt(), juce::Justification::centredLeft, true);

        if (!headerSubtitle_.empty() && !subtitleRect_.isEmpty()) {
            g.setColour(AppTheme::textMuted);
            g.setFont(juce::FontOptions(13.0f));
            g.drawText(juce::String::fromUTF8(headerSubtitle_.c_str()),
                       subtitleRect_.toNearestInt(), juce::Justification::centredLeft, true);
        }

        if (cards_.empty() && shortcutRows_.empty()) {
            g.setColour(AppTheme::textMuted);
            g.setFont(juce::FontOptions(14.0f));
            g.drawText("No help topics matched your search. Try words like \"Pre Song\", \"Beat Grid\", \"MIDI\", or \"QR\".",
                       22, 92, getWidth() - 44, 60, juce::Justification::centredLeft, true);
            return;
        }

        const juce::Font bodyFont { juce::FontOptions(13.5f) };
        const juce::Font tipFont { juce::FontOptions(12.5f) };

        auto drawWrapped = [&](const std::string& text,
                               const juce::Font& font,
                               juce::Colour colour,
                               juce::Rectangle<float> area) {
            if (text.empty() || area.isEmpty()) return;
            juce::AttributedString attr;
            attr.setWordWrap(juce::AttributedString::byWord);
            attr.setLineSpacing(3.5f);
            attr.append(juce::String::fromUTF8(text.c_str()), font, colour);
            juce::TextLayout tl;
            tl.createLayout(attr, area.getWidth());
            tl.draw(g, area);
        };

        for (const auto& card : cards_) {
            g.setColour(AppTheme::bgPanel);
            g.fillRoundedRectangle(card.bounds, 8.0f);
            g.setColour(AppTheme::borderCol);
            g.drawRoundedRectangle(card.bounds, 8.0f, 1.0f);

            // Subtle left accent strip
            g.setColour(card.accent.withAlpha(0.85f));
            g.fillRoundedRectangle(card.bounds.getX(), card.bounds.getY() + 10.0f, 3.0f,
                                   std::max(16.0f, card.bounds.getHeight() - 20.0f), 1.5f);

            float y = card.bounds.getY() + 14.0f;
            const float x = card.bounds.getX() + 14.0f;
            const float w = card.bounds.getWidth() - 28.0f;

            if (!card.categoryTag.empty()) {
                g.setColour(card.accent.brighter(0.35f));
                g.setFont(juce::FontOptions(10.5f, juce::Font::bold));
                g.drawText(juce::String::fromUTF8(card.categoryTag.c_str()).toUpperCase(),
                           static_cast<int>(x), static_cast<int>(y), static_cast<int>(w), 16,
                           juce::Justification::centredLeft, true);
                y += 20.0f;
            }

            g.setColour(AppTheme::textLight);
            g.setFont(juce::FontOptions(15.0f, juce::Font::bold));
            g.drawText(juce::String::fromUTF8(card.heading.c_str()),
                       static_cast<int>(x), static_cast<int>(y), static_cast<int>(w), 22,
                       juce::Justification::centredLeft, true);

            drawWrapped(card.body, bodyFont, AppTheme::textLight.withAlpha(0.88f), card.bodyBounds);

            if (!card.tip.empty() && !card.tipBounds.isEmpty()) {
                g.setColour(card.accent.withAlpha(0.11f));
                g.fillRoundedRectangle(card.tipBounds, 6.0f);
                g.setColour(card.accent.withAlpha(0.45f));
                g.drawRoundedRectangle(card.tipBounds, 6.0f, 1.0f);
                drawWrapped("Tip: " + card.tip, tipFont, card.accent.brighter(0.55f),
                            card.tipBounds.reduced(10.0f, 7.0f));
            }
        }

        if (!shortcutRows_.empty()) {
            const float padX = 22.0f;
            const float innerW = std::max(260.0f, static_cast<float>(getWidth()) - padX * 2.0f);

            if (!shortcutsSummary_.empty() && !summaryRect_.isEmpty()) {
                g.setColour(AppTheme::textMuted);
                g.setFont(juce::FontOptions(12.5f));
                g.drawText(juce::String::fromUTF8(shortcutsSummary_.c_str()),
                           summaryRect_.toNearestInt(), juce::Justification::centredLeft, true);
            }

            const float actionW = innerW * 0.46f;
            const float keyW = innerW * 0.25f;
            const float midiW = innerW - actionW - keyW;

            juce::Rectangle<float> hdr(padX, tableHeaderY_, innerW, 26.0f);
            g.setColour(AppTheme::bgInput);
            g.fillRoundedRectangle(hdr, 5.0f);
            g.setColour(AppTheme::textMuted);
            g.setFont(juce::FontOptions(11.0f, juce::Font::bold));
            g.drawText("ACTION", static_cast<int>(padX + 10), static_cast<int>(tableHeaderY_),
                       static_cast<int>(actionW - 10), 26, juce::Justification::centredLeft);
            g.drawText("KEYBOARD SHORTCUT", static_cast<int>(padX + actionW), static_cast<int>(tableHeaderY_),
                       static_cast<int>(keyW), 26, juce::Justification::centredLeft);
            g.drawText("MIDI BINDING", static_cast<int>(padX + actionW + keyW), static_cast<int>(tableHeaderY_),
                       static_cast<int>(midiW - 8), 26, juce::Justification::centredLeft);

            float rowY = tableHeaderY_ + 28.0f;
            for (size_t i = 0; i < shortcutRows_.size(); ++i) {
                const auto& r = shortcutRows_[i];
                juce::Rectangle<float> rowRect(padX, rowY, innerW, 30.0f);
                if (i % 2 == 1) {
                    g.setColour(AppTheme::bgPanel.withAlpha(0.55f));
                    g.fillRoundedRectangle(rowRect, 4.0f);
                }
                g.setColour(AppTheme::textLight);
                g.setFont(juce::FontOptions(13.0f));
                g.drawText(juce::String::fromUTF8(r.actionName.c_str()),
                           static_cast<int>(padX + 10), static_cast<int>(rowY),
                           static_cast<int>(actionW - 14), 30, juce::Justification::centredLeft, true);

                auto drawKeyPill = [&](const std::string& txt, float colX, float colW, juce::Colour col) {
                    if (txt.empty() || txt == "-") {
                        g.setColour(AppTheme::textMuted.withAlpha(0.5f));
                        g.setFont(juce::FontOptions(12.5f));
                        g.drawText("-", static_cast<int>(colX), static_cast<int>(rowY),
                                   static_cast<int>(colW - 8), 30, juce::Justification::centredLeft);
                        return;
                    }
                    juce::Font f { juce::FontOptions(12.0f, juce::Font::bold) };
                    juce::String jTxt = juce::String::fromUTF8(txt.c_str());
                    juce::GlyphArrangement ga;
                    ga.addLineOfText(f, jTxt, 0.0f, 0.0f);
                    const float pillW = std::min(colW - 10.0f, std::max(34.0f, ga.getBoundingBox(0, -1, true).getWidth() + 16.0f));
                    juce::Rectangle<float> pill(colX, rowY + 4.0f, pillW, 22.0f);
                    g.setColour(col.withAlpha(0.18f));
                    g.fillRoundedRectangle(pill, 4.0f);
                    g.setColour(col.withAlpha(0.65f));
                    g.drawRoundedRectangle(pill, 4.0f, 1.0f);
                    g.setColour(col.brighter(0.55f));
                    g.setFont(f);
                    g.drawText(jTxt, pill.toNearestInt(), juce::Justification::centred, true);
                };

                drawKeyPill(r.keyText, padX + actionW, keyW, AppTheme::primaryBlue);
                drawKeyPill(r.midiText, padX + actionW + keyW, midiW, AppTheme::tabLiveAccent);
                rowY += 32.0f;
            }
        }
    }

private:
    std::string headerTitle_;
    std::string headerSubtitle_;
    juce::Colour headerAccent_ = AppTheme::primaryBlue;
    std::vector<DisplayCard> cards_;
    std::vector<ShortcutRow> shortcutRows_;
    std::string shortcutsSummary_;

    juce::Rectangle<float> headerRect_;
    juce::Rectangle<float> subtitleRect_;
    juce::Rectangle<float> summaryRect_;
    float tableTopY_ = 0.0f;
    float tableHeaderY_ = 0.0f;
};

// ============================================================================
// HelpDialogComponent
// ============================================================================
HelpDialogComponent::HelpDialogComponent(const ControlSurfaceService* controlSurface,
                                         const StageDisplayServer* stageServer,
                                         std::function<void()> onStartGuidedTour,
                                         std::function<void()> onOpenPrintableGuide)
    : controlSurface_(controlSurface),
      stageServer_(stageServer),
      onStartGuidedTour_(std::move(onStartGuidedTour)),
      onOpenPrintableGuide_(std::move(onOpenPrintableGuide)) {
    setWantsKeyboardFocus(true);
    buildCategories();

    searchBox_.setTextToShowWhenEmpty("Search help topics (e.g. Pre Song, Beat Grid, QR, MIDI)...", AppTheme::textMuted);
    searchBox_.setColour(juce::TextEditor::backgroundColourId, AppTheme::bgInput);
    searchBox_.setColour(juce::TextEditor::textColourId, AppTheme::textLight);
    searchBox_.setColour(juce::TextEditor::outlineColourId, AppTheme::borderCol);
    searchBox_.onTextChange = [this]() {
        setSearchQuery(searchBox_.getText().toStdString());
    };
    addAndMakeVisible(searchBox_);

    startTourButton_.setColour(juce::TextButton::buttonColourId, AppTheme::tabLiveAccent.darker(0.20f));
    startTourButton_.setColour(juce::TextButton::textColourOffId, juce::Colours::white);
    startTourButton_.onClick = [this]() {
        auto cb = onStartGuidedTour_;
        closeDialog();
        if (cb) cb();
    };
    addAndMakeVisible(startTourButton_);

    printableGuideButton_.setColour(juce::TextButton::buttonColourId, AppTheme::primaryBlue.darker(0.25f));
    printableGuideButton_.setColour(juce::TextButton::textColourOffId, juce::Colours::white);
    printableGuideButton_.setTooltip("Open the full printable User Guide in your browser (Print / Save as PDF)");
    printableGuideButton_.onClick = [this]() {
        if (onOpenPrintableGuide_) onOpenPrintableGuide_();
    };
    addAndMakeVisible(printableGuideButton_);

    closeButton_.setColour(juce::TextButton::buttonColourId, AppTheme::bgPanel);
    closeButton_.onClick = [this]() { closeDialog(); };
    addAndMakeVisible(closeButton_);

    for (size_t i = 0; i < categories_.size(); ++i) {
        auto btn = std::make_unique<juce::TextButton>(juce::String::fromUTF8(categories_[i].title.c_str()));
        btn->setWantsKeyboardFocus(false);
        const int idx = static_cast<int>(i);
        btn->onClick = [this, idx]() {
            if (!searchQuery_.empty()) {
                searchBox_.setText("", false);
                searchQuery_.clear();
            }
            selectCategory(idx);
        };
        addAndMakeVisible(btn.get());
        categoryButtons_.push_back(std::move(btn));
    }

    canvas_ = std::make_unique<ContentCanvas>();
    viewport_.setViewedComponent(canvas_.get(), false);
    viewport_.setScrollBarsShown(true, false);
    addAndMakeVisible(viewport_);

    setSize(880, 620);
    selectCategory(0);
}

HelpDialogComponent::~HelpDialogComponent() = default;

void HelpDialogComponent::buildCategories() {
    categories_.clear();

    categories_.push_back({
        "quick_start",
        "Quick Start",
        "Get up and running in five steps",
        AppTheme::primaryBlue,
        {
            {
                "1. Pick Your Audio Output (Settings)",
                "Open the Settings tab and select your audio interface or speakers under Audio Device. "
                "You can also choose your Click Sound Pack (tone, Classic, Blip) and Guide Voice Pack.",
                "Tracks automatically resamples 44.1 kHz stems on 48 kHz devices like AirPods or audio interfaces so stems stay 100% locked to the click."
            },
            {
                "2. Add Songs & Arrangements (Song Library)",
                "Click + New Song in Song Library and enter Title, Artist, Tempo, Key, and Time Signature. "
                "Everything auto-saves as you work. Click + Add Arrangement to attach WAV/FLAC/MP3/M4A stems, extract stems from YouTube/local audio, or create a click-only arrangement.",
                "One song can hold multiple arrangements (e.g. Full Band, Acoustic, Short Ending) and a ChordPro chart."
            },
            {
                "3. Build a Setlist (Play Live)",
                "Switch to Play Live, click New Set, and use the searchable Add song to set... bar at the bottom of the left sidebar. Drag songs up or down to reorder them.",
                "Live BPM, Key, and Time Signature tweaks stay local to your set (marked with an amber *) until you click Save changes to library."
            },
            {
                "4. Perform Live & Share Band Screens",
                "Press Space to start, click sections on the timeline to jump or repeat, and toggle the vertical LYRICS tab on the right edge to view scrolling lyrics and chords. "
                "Turn on Stage Display in Settings so musicians can scan the QR code and follow along on their own devices.",
                "Click Start Guided Tour above for a 60-second interactive spotlight walkthrough of the app."
            }
        },
        false
    });

    categories_.push_back({
        "library",
        "Library & Arrangements",
        "Songs, stems, AI separation, Track Sections, Pre Song, Tempo Maps & Beat Grid",
        AppTheme::tabLibraryAccent,
        {
            {
                "Tracks, Trackless & AI Stem Separation",
                "Attach a folder of WAV, FLAC, MP3, or M4A stems, leave audio blank for a click/guide-only arrangement, "
                "or paste a YouTube URL / pick a local audio file inside Add / Edit Arrangement to split it into 4 or 6 lossless FLAC stems automatically.",
                "Audio files are only copied/compressed when you confirm the arrangement - browsing folders never modifies files."
            },
            {
                "Track Sections & From ChordPro",
                "Define your song's structure (Intro, Verse 1, Chorus 1, Bridge, Ending) and bar counts in the Track Sections tab so Tracks can announce upcoming cues and let you jump live. "
                "If a ChordPro chart is attached, click From ChordPro to suggest sections automatically from {flow: ...} or chart headers.",
                ""
            },
            {
                "Pre Song Section (Auto-Looping Intro Space)",
                "Add Pre Song when you want click-only intro space before backing tracks start. Tracks places Pre Song at the beginning and automatically inserts a manual-length Count section after it (click Count to edit its bars).\n\n"
                "- Pressing Play loops Pre Song automatically with zero backing-track audio.\n"
                "- Turn Repeat/Loop off (R, button, or MIDI) to finish the current pass and flow straight into Count and the song.\n"
                "- If pre-roll audio is longer than Count, audio before the end of Pre Song is cleanly cut off.\n"
                "- Pre Song is never assigned lyrics and holds the teleprompter stationary until Count begins.",
                "In Beat Grid, Bar 1 aligns to the first musical section after Pre Song + Count, so resizing Count keeps Beat 1 locked."
            },
            {
                "Tempo Map & Beat Grid Anchor",
                "Use the Tempo Map tab for step or gradual linear-ramp tempo changes, or import a Standard MIDI File (.mid). "
                "Use Beat Grid to detect BPM automatically (Auto-BPM prefers the Drums stem), align Beat 1 visually on the waveform, and audition the click with Preview.",
                ""
            }
        },
        false
    });

    categories_.push_back({
        "live",
        "Play Live",
        "Transport, section jumps, transitions, mixer routing, click accent & Live Lyrics",
        AppTheme::tabLiveAccent,
        {
            {
                "Section Navigation, Repeat & Fade-Out Stop",
                "- Before Play: Click any section on the waveform (or press Left/Right) to start there with a 1-bar count-in.\n"
                "- During Play: Click any section to queue a seamless jump at the end of the current section, or click the active section / Repeat (R) to loop it.\n"
                "- Fade-Out Stop (F): Performs a smooth 4-second raised-cosine fade-out across all outputs (press again to stop immediately).",
                "In Just Click mode, Repeat becomes a bar Loop toggle and Back to Start replays the full count-in at the end of the bar."
            },
            {
                "Live Pitch, Tempo, Tap Tempo & Transitions",
                "Transpose melodic stems live (+/-6 semitones; drums, percussion, FX, click, and guide stay unpitched), adjust tempo (+/-10 BPM on tracks, 20-300 BPM click-only), or tap along with Tap Tempo (T). "
                "Use the At end dropdown per song to Stay, Cue next song, Autoplay next song, or Crossfade (1-4 bars).",
                ""
            },
            {
                "Mixer, Click Accent & Output Routing",
                "Adjust Master, Click, Guide, and stem faders directly (scroll-wheel is disabled to prevent accidental bumps). "
                "Toggle Accent (uncheck for even normal clicks on every beat), 8ths, and 16ths beside the Click fader. "
                "Click the channel button underneath any fader to route it to a hardware mono output or stereo pair.",
                "Click the vertical LYRICS tab on the right side of Play Live to expand or collapse the live scrolling lyrics/chords panel."
            }
        },
        false
    });

    categories_.push_back({
        "stage",
        "Stage Display",
        "Wireless lyrics, transposed chords, cues & beat pulse for phones, tablets, and TVs",
        juce::Colour(0xFF0EA5E9),
        {
            {
                "Connecting Devices via /views & QR Code",
                "Turn on Stage Display Server in Settings, then let band members scan the on-screen QR code (or visit http://<your-ip>:8090/views). "
                "No app installation or internet connection is required - devices only need to be on the same local Wi-Fi network.",
                stageServer_ && stageServer_->isRunning()
                    ? ("Stage Display is currently running at " + stageServer_->getViewsLandingUrl() + " (Guide at " + stageServer_->getHelpUrl() + ").")
                    : "Enable Stage Display in Settings to generate your live LAN URL and scannable QR code."
            },
            {
                "Stage Views & Per-Device Settings",
                "From /views, each musician chooses Full Band, Lyrics, Band Chords, or MD / Drums. "
                "Tapping the gear button on any tablet lets that player customize their own Theme, Font Size, Line Spacing, and (on chord views) Personal Capo without affecting anyone else.",
                "Band members can also open this User Guide directly from the link at the bottom of /views or at /help."
            }
        },
        false
    });

    categories_.push_back({
        "chordpro",
        "ChordPro Syntax",
        "Formatting chord sheets that transpose and scroll automatically",
        AppTheme::accentGreen,
        {
            {
                "Directives & Inline Chords",
                "Place metadata directives at the top in curly braces and chords inline in square brackets right before the syllable:\n\n"
                "{title: Amazing Grace}\n"
                "{artist: Traditional}\n"
                "{key: G}\n"
                "{tempo: 72}\n"
                "{flow: Verse 1, Chorus, Verse 2, Chorus}\n\n"
                "Verse 1:\n"
                "[G]Amazing [G7]grace how [C]sweet the [G]sound",
                "The split-pane editor in Song Library lets you edit ChordPro text on the left with a live formatted preview on the right."
            },
            {
                "Auto-Repeating Empty Sections & Shorthands",
                "If a repeated section only has a title with no lines underneath (for example a second \"Chorus:\" or \"{chorus}\"), "
                "Tracks automatically reuses the lyrics and chords from the matching populated section.\n\n"
                "Shorthand headers like V1:, Ch:, PC:, Br:, Intro:, Outro:, and Tag: are automatically matched to your Track Sections.",
                "Use {flow: ...} at the top of a chart so the From ChordPro button in the Arrangement editor builds your exact section order."
            }
        },
        false
    });

    categories_.push_back({
        "shortcuts",
        "Shortcuts & MIDI",
        "Your currently active keyboard shortcuts and MIDI bindings (live from Settings)",
        AppTheme::tabSettingsAccent,
        {},
        true
    });

    categories_.push_back({
        "settings",
        "Settings & Backups",
        "Neural TTS announcements, external storage, FLAC compression & .zip backups",
        AppTheme::warningAmber,
        {
            {
                "Offline Song Announcements (TTS)",
                "Enable Announce song names on Guide in Settings to hear the selected song title spoken on your Guide channel before pressing Play. "
                "Pick from 8 offline neural voices (loudness-matched to guide cues) or macOS system voice.",
                ""
            },
            {
                "External Storage & Lossless FLAC Compression",
                "Point Tracks to a custom folder or external drive for stem storage, and optionally compress WAV stems to lossless FLAC to save 40-60% disk space with zero audio quality loss.",
                ""
            },
            {
                "Portable .zip Library Backup & Restore",
                "Export your entire library (database, songs, setlists, stems, and ChordPro charts) into one self-contained .zip archive from Settings, and restore it cleanly on any Mac.",
                "Before a big live event, take a quick .zip backup so you have an instant safety copy of your full set."
            }
        },
        false
    });
}

void HelpDialogComponent::selectCategory(int index) {
    if (categories_.empty()) return;
    selectedCategory_ = std::clamp(index, 0, static_cast<int>(categories_.size()) - 1);
    updateCategoryButtonStyles();
    rebuildCanvasContent();
    viewport_.setViewPosition(0, 0);
}

void HelpDialogComponent::setSearchQuery(const std::string& query) {
    searchQuery_ = query;
    updateCategoryButtonStyles();
    rebuildCanvasContent();
    viewport_.setViewPosition(0, 0);
}

int HelpDialogComponent::getVisibleCardCount() const {
    return canvas_ ? canvas_->getVisibleCardCount() : 0;
}

void HelpDialogComponent::updateCategoryButtonStyles() {
    const bool searching = !searchQuery_.empty();
    for (size_t i = 0; i < categoryButtons_.size() && i < categories_.size(); ++i) {
        const bool active = !searching && (static_cast<int>(i) == selectedCategory_);
        auto* btn = categoryButtons_[i].get();
        btn->setColour(juce::TextButton::buttonColourId,
                       active ? categories_[i].accent.withAlpha(0.28f) : AppTheme::bgPanel);
        btn->setColour(juce::TextButton::textColourOffId,
                       active ? juce::Colours::white : AppTheme::textLight.withAlpha(0.85f));
    }
}

void HelpDialogComponent::rebuildCanvasContent() {
    if (!canvas_) return;
    const int viewW = std::max(320, viewport_.getWidth() - viewport_.getScrollBarThickness() - 2);

    auto collectShortcutRows = [&](const std::string& filterLower) {
        std::vector<ContentCanvas::ShortcutRow> rows;
        const auto& meta = getAllControlActionMeta();
        for (const auto& m : meta) {
            std::string keyTxt;
            std::string midiTxt;
            if (controlSurface_) {
                if (auto kb = controlSurface_->getKeyBinding(m.action); kb.has_value()) {
                    keyTxt = kb->toDisplayString();
                }
                if (auto mb = controlSurface_->getBinding(m.action); mb.has_value()) {
                    midiTxt = mb->toDisplayString();
                }
            } else if (m.shortcutLabel && m.shortcutLabel[0] != '\0') {
                keyTxt = m.shortcutLabel;
            }

            // Show all core actions plus any optional actions that have an active binding or match a search
            const bool hasBinding = !keyTxt.empty() || !midiTxt.empty();
            if (!m.isDefaultVisible && !hasBinding && filterLower.empty()) {
                continue;
            }
            if (!filterLower.empty()) {
                const std::string hay = toLowerCopy(std::string(m.displayName) + " " + m.category + " " + keyTxt + " " + midiTxt + " shortcut midi key");
                if (!containsAllTokens(hay, filterLower)) continue;
            }
            rows.push_back({
                m.displayName,
                m.category,
                keyTxt.empty() ? "-" : keyTxt,
                midiTxt.empty() ? "-" : midiTxt
            });
        }
        // Always mention F1 / Cmd+/ built-in Help shortcut
        if (filterLower.empty() || containsAllTokens("open user guide help f1 cmd / shortcut", filterLower)) {
            rows.push_back({ "Open User Guide & Help", "App", "F1 / Cmd+/", "-" });
        }
        return rows;
    };

    const std::string qLower = toLowerCopy(searchQuery_);
    if (!qLower.empty()) {
        std::vector<ContentCanvas::DisplayCard> matches;
        for (const auto& cat : categories_) {
            for (const auto& card : cat.cards) {
                const std::string hay = toLowerCopy(cat.title + " " + card.heading + " " + card.body + " " + card.tip);
                if (containsAllTokens(hay, qLower)) {
                    matches.push_back({ cat.title, cat.accent, card.heading, card.body, card.tip, {}, {}, {} });
                }
            }
        }
        auto shortcutMatches = collectShortcutRows(qLower);
        const std::string sub = "Showing " + std::to_string(matches.size()) +
                                (matches.size() == 1 ? " topic" : " topics") +
                                (shortcutMatches.empty() ? "" : (" + " + std::to_string(shortcutMatches.size()) + " shortcut(s)"));
        canvas_->setContent("Search Results", sub, AppTheme::primaryBlue,
                            std::move(matches), std::move(shortcutMatches),
                            "Customize any shortcut or MIDI binding in Settings.", viewW);
        return;
    }

    const auto& cat = categories_[static_cast<size_t>(selectedCategory_)];
    std::vector<ContentCanvas::DisplayCard> cards;
    for (const auto& c : cat.cards) {
        cards.push_back({ "", cat.accent, c.heading, c.body, c.tip, {}, {}, {} });
    }

    std::vector<ContentCanvas::ShortcutRow> rows;
    std::string summary;
    if (cat.isShortcutsTab) {
        rows = collectShortcutRows("");
        if (controlSurface_) {
            const bool keysOn = controlSurface_->isKeyboardShortcutsEnabled();
            summary = std::string("Keyboard shortcuts: ") + (keysOn ? "Enabled" : "Disabled") +
                      "  |  Active MIDI profile: " + controlSurface_->getActiveMidiProfileName() +
                      "  (edit all 54 actions in Settings)";
        } else {
            summary = "Customize all keyboard shortcuts and MIDI bindings in Settings.";
        }
    }

    canvas_->setContent(cat.title, cat.subtitle, cat.accent,
                        std::move(cards), std::move(rows), summary, viewW);
}

void HelpDialogComponent::paint(juce::Graphics& g) {
    g.fillAll(AppTheme::bgDark);

    // Top bar background
    auto topBar = getLocalBounds().removeFromTop(58);
    g.setColour(AppTheme::headerBg);
    g.fillRect(topBar);
    g.setColour(AppTheme::borderCol);
    g.drawHorizontalLine(58, 0.0f, static_cast<float>(getWidth()));

    g.setColour(AppTheme::textLight);
    g.setFont(juce::FontOptions(17.5f, juce::Font::bold));
    g.drawText("Tracks User Guide", 18, 12, 190, 34, juce::Justification::centredLeft);

    // Left sidebar background
    auto sidebar = getLocalBounds().withTrimmedTop(58).removeFromLeft(196);
    g.setColour(AppTheme::bgPanel.darker(0.18f));
    g.fillRect(sidebar);
    g.setColour(AppTheme::borderCol);
    g.drawVerticalLine(196, 58.0f, static_cast<float>(getHeight()));
}

void HelpDialogComponent::resized() {
    auto area = getLocalBounds();
    auto topBar = area.removeFromTop(58).reduced(14, 12);
    topBar.removeFromLeft(176); // Title space

    closeButton_.setBounds(topBar.removeFromRight(68));
    topBar.removeFromRight(8);
    printableGuideButton_.setBounds(topBar.removeFromRight(118));
    topBar.removeFromRight(8);
    startTourButton_.setBounds(topBar.removeFromRight(136));
    topBar.removeFromRight(12);
    searchBox_.setBounds(topBar);

    auto sidebar = area.removeFromLeft(196).reduced(10, 12);
    for (auto& btn : categoryButtons_) {
        btn->setBounds(sidebar.removeFromTop(36));
        sidebar.removeFromTop(5);
    }

    area.removeFromLeft(1); // divider
    viewport_.setBounds(area);
    if (canvas_) {
        const int viewW = std::max(320, viewport_.getWidth() - viewport_.getScrollBarThickness() - 2);
        canvas_->relayout(viewW);
    }
}

bool HelpDialogComponent::keyPressed(const juce::KeyPress& key) {
    if (key == juce::KeyPress::escapeKey) {
        closeDialog();
        return true;
    }
    return false;
}

void HelpDialogComponent::closeDialog() {
    if (auto* dw = findParentComponentOfClass<juce::DialogWindow>()) {
        dw->exitModalState(0);
    }
}

} // namespace tracks
