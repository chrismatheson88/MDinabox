#pragma once

#include "AvailableSections.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <sstream>
#include <string>
#include <vector>

namespace tracks {

struct ChordLyricSegment {
    std::string chord; // Empty if no chord starts on this lyric fragment
    std::string lyric; // Text following the chord (may be empty for chord-only lines)
};

enum class ChordProGridTokenKind {
    BarSingle,      // |
    BarDouble,      // ||
    BarRepeatStart, // |:
    BarRepeatEnd,   // :|
    BarRepeatBoth,  // :|:
    Chord,          // Transposable chord symbol (e.g. G, D/F#, Em7, N.C.)
    BeatDot,        // . (beat hold / subdivision dot)
    BeatSlash,      // / (beat strum slash)
    RepeatBar,      // % (repeat previous measure)
    Annotation      // Optional repeat count or volta marker (e.g. x2, (2x))
};

struct ChordProGridToken {
    ChordProGridTokenKind kind = ChordProGridTokenKind::Chord;
    std::string text;
};

enum class ChordProLineKind {
    Blank,
    SectionHeader,
    Comment,
    LyricWithChords,
    TabLine,
    ChordGrid
};

enum class ChordProBlockType {
    Normal,
    Verse,
    Chorus,
    Bridge,
    Tab,
    Grid
};

struct ChordProLine {
    ChordProLineKind kind = ChordProLineKind::Blank;
    ChordProBlockType blockType = ChordProBlockType::Normal;
    std::string text; // Used for SectionHeader, Comment, TabLine, or raw grid line
    std::vector<ChordLyricSegment> segments; // Used for LyricWithChords
    std::vector<ChordProGridToken> gridTokens; // Used for ChordGrid

    bool hasAnyChord() const {
        if (kind == ChordProLineKind::ChordGrid) {
            for (const auto& tok : gridTokens) {
                if (tok.kind == ChordProGridTokenKind::Chord && !tok.text.empty()) return true;
            }
            return false;
        }
        for (const auto& seg : segments) {
            if (!seg.chord.empty()) return true;
        }
        return false;
    }

    bool hasAnyLyric() const {
        if (kind == ChordProLineKind::ChordGrid) return false;
        for (const auto& seg : segments) {
            for (unsigned char c : seg.lyric) {
                if (!std::isspace(c)) return true;
            }
        }
        return false;
    }
};

struct ChordProDocument {
    std::string title;
    std::string artist;
    std::string key;
    std::string tempo;
    std::string timeSignature;
    std::string capo;
    std::string flow;
    std::vector<ChordProLine> lines;

    bool empty() const {
        return title.empty() && lines.empty();
    }
};

struct ChordProSection {
    std::string header;
    ChordProBlockType blockType = ChordProBlockType::Normal;
    std::vector<ChordProLine> lines;
};

class ChordProParser {
public:
    static std::string trim(const std::string& s);

    static std::string toLower(std::string s);

    static int noteToPitchClass(const std::string& token, size_t& consumedLen);

    static bool keyPrefersFlats(const std::string& keyName);

    static std::string pitchClassToNoteName(int pitchClass, bool preferFlats);

    static int semitonesBetweenKeys(const std::string& fromKey, const std::string& toKey);

    // Transposes a single ChordPro chord symbol (including slash bass notes like "B/D#", "D/F#", "G#m7")
    // while preserving chord qualities and leaving non-chords like "N.C." untouched.
    static std::string transposeChord(const std::string& rawChord, int semitones, bool preferFlats = false);

    static std::string transposeKeyName(const std::string& keyName, int semitones);

    // Computes the played chord shape for a capo on `capoFret` (1..11) relative to the concert
    // transposition `transposeSemitones`. Returns empty string when capo is off or `rawChord`
    // is a non-chord token (e.g. "N.C.", "|", "/").
    static std::string computeCapoChord(const std::string& rawChord,
                                        int transposeSemitones,
                                        int capoFret,
                                        bool capoPreferFlats);

    // Updates an existing {tempo: ...} / {bpm: ...} directive in place, or inserts {tempo: <bpm>}
    // right after the leading header metadata block when absent. Preserves CRLF/LF line endings
    // and trailing newline state.
    static std::string upsertTempoDirective(const std::string& rawContent, int tempoBpm);

    static ChordProDocument parse(const std::string& rawContent);

    // Normalizes section names and common ChordPro/OnSong shorthands ("V1" -> "verse 1",
    // "Ch" -> "chorus", "Pre-Chorus 2" -> "pre chorus 2", "Br" -> "bridge", etc.)
    static std::string normalizeSectionKey(const std::string& rawName);

    static bool tryParseBareSectionHeader(const std::string& labelWithoutColon,
                                          std::string& displayNameOut,
                                          ChordProBlockType& blockTypeOut);

    static bool sectionHasContent(const ChordProSection& sec);

    static std::vector<ChordProSection> extractSections(const ChordProDocument& doc);

    static std::string stripSectionNumber(const std::string& normalizedKey);

    // Matches a Tracks timeline section name (e.g. "Verse 1", "Chorus 2", "Pre Chorus", "Ending")
    // against extracted ChordPro sections. Returns the index in `sections`, or -1 if unmatched.
    static int matchSectionIndex(const std::vector<ChordProSection>& sections,
                                 const std::string& songSectionName);

    // Maps an arbitrary ChordPro section header or flow token (e.g. "V1", "Ch", "Pre-Chorus",
    // "Chorus (Soft)", "Instrumental 2") to a canonical AvailableSections name, or "" if unrecognized.
    static std::string mapTitleToCanonicalSection(const std::string& rawTitle);

    static int defaultSuggestedBarsForSection(const std::string& canonicalName);

    // Tokenizes an app-stored or ChordPro {flow: ...} string into ordered section labels.
    // Supports comma/semicolon/pipe/newline-separated names (e.g. "Intro, Verse 1, Chorus, Verse 2, Chorus")
    // as well as compact whitespace-separated shorthand (e.g. "I V1 C V2 C B C O").
    static std::vector<std::string> parseFlowTokens(const std::string& flowStr);

    static std::string joinFlowTokens(const std::vector<std::string>& items);

    // Returns unique section names defined in a ChordPro document in first-appearance order.
    static std::vector<std::string> listUniqueSectionNames(const ChordProDocument& doc);

    // Extracts the default app-controlled flow for a newly imported ChordPro document:
    // uses {flow: ...} if present in the file, otherwise the ordered section headers written in the file.
    static std::string extractDefaultFlowFromDocument(const ChordProDocument& doc);

    // Produces a reordered ChordProDocument matching `chordFlow`.
    // - expandRepeats = true  (Stage Display / Live Lyrics): emits EVERY occurrence in flow order.
    // - expandRepeats = false (Printed Sheets): emits each unique matched section ONCE in
    //   first-appearance flow order (omitting sections excluded from the flow), while recording
    //   the full ordered sequence in `result.flow` for the printed Flow roadmap header.
    static ChordProDocument applyFlow(const ChordProDocument& doc,
                                      const std::string& chordFlow,
                                      bool expandRepeats);

    // Converts a Just Click arrangement's chordFlow into Guided Cues SongSections,
    // mapping each section name to its canonical guided cue name when recognized
    // and assigning an assumed bar length (default: 8 bars per section).
    static std::vector<SongSection> buildGuidedSectionsFromFlow(const std::string& chordFlow,
                                                                int assumedBars = 8);

    // Extracts ordered section names (without bar numbers) from a Guided Cues
    // arrangement's Track Sections for copying into a Just Click arrangement
    // (automatically excluding Pre Song and Count).
    static std::vector<std::string> extractFlowNamesFromGuidedSections(const std::vector<SongSection>& sections);

    // Suggests an ordered list of canonical Track Sections from a ChordPro document.
    // Uses the {flow: ...} directive if present and valid; otherwise uses the document's section headers in order.
    static std::vector<SongSection> suggestTrackSections(const ChordProDocument& doc);

    // =========================================================================
    // Chords-Over-Lyrics Detection & Conversion to ChordPro
    // =========================================================================

    struct ConversionResult {
        std::string chordProText;
        bool wasConverted = false;
    };

    // Returns true if `rawToken` is a valid chord symbol (e.g. "G", "Ab/Eb", "F#m7b5",
    // "Csus4", "Dadd9", "G(add9)", "N.C.") while rejecting ordinary English words.
    static bool isValidChordToken(const std::string& rawToken);

    struct SplitChordToken {
        size_t colOffset = 0; // UTF-8 codepoint offset inside the whitespace-delimited token
        std::string chord;
    };

    static bool isQualifiedChordToken(const std::string& chord);

    // Attempts to extract one or more valid chord symbols from a single non-whitespace token.
    // Handles:
    //  - Normal single chords ("Dsus4", "D/F#", "(G)", "Cadd9")
    //  - Chords touching barlines/slashes/punctuation ("|G", "D/F#|", "G/", "C/G/")
    //  - Hyphen-joined passing chords ("Dsus4-D", "G-C-D")
    //  - Accidentally concatenated chords with no space ("Dsus4D", "Gsus4G", "Em7D", "C2G/B", "G/BC")
    // Rejects ALL-CAPS English words like "FACE", "DEAD", "FADE", "CAFE" by requiring at least one
    // qualified chord in any unseparated multi-chord split.
    static bool tryExtractChordsFromToken(const std::string& rawTok,
                                          std::vector<SplitChordToken>& outChords,
                                          std::string* leadingPunctOut = nullptr,
                                          std::string* trailingPunctOut = nullptr);

    static bool isChordLineSeparatorToken(const std::string& tok);

    // Returns true if a line consists solely of valid chord symbols (including accidentally
    // concatenated chords like "Dsus4D"/"Gsus4G" and optional barlines/repeat markers)
    // with at least one chord symbol.
    static bool isChordOnlyLine(const std::string& rawLine);

    // Returns true if the content is already in ChordPro format (inline [Chord] markers or ChordPro {directives}
    // without separate chord-only lines above lyrics). Note that bracketed section headers like [Verse 1] or
    // [Chorus] in plain-text chords-over-lyrics sheets are NOT mistaken for inline chords.
    static bool isChordProFormat(const std::string& rawContent);

    // Converts a plain-text chords-over-lyrics file into clean ChordPro syntax.
    // Extracts plain-text metadata headers (Title, Artist, Key, Tempo/BPM, Time, Capo, Flow) into
    // ChordPro {directives}, normalizes section headers (e.g. [Verse 1] / CHORUS / Bridge:), and
    // merges each chord line inline above its corresponding lyric line at exact column offsets.
    static std::string convertChordsOverLyricsToChordPro(const std::string& rawContent);

    // Auto-detects whether `rawContent` is already ChordPro; if not (chords-over-lyrics plain text),
    // converts it into ChordPro syntax before parsing or autofilling song metadata.
    static ConversionResult convertToChordProIfNeeded(const std::string& rawContent);

    struct ReconvertResult {
        std::string chordProText;
        int convertedLineCount = 0;
    };

    static size_t codepointColToByteOffsetHelper(const std::string& s, size_t targetCol, size_t& totalColsOut);

    static std::string expandTabsForAlignment(const std::string& line);

    static std::string mergeChordLineOverLyricLine(const std::string& rawChordLine,
                                                   const std::string& rawLyricLine);

    static std::string formatStandaloneChordLineText(const std::string& rawChordLine);

    // Counts unconverted chords-over-lyrics lines inside a chart (ignoring {sot}/{eot} tab blocks).
    static int countUnconvertedChordLines(const std::string& rawContent);

    // Re-converts any remaining unconverted chords-over-lyrics lines inside an already-imported chart
    // (or runs full chords-over-lyrics conversion if the chart is not yet ChordPro).
    // Preserves all existing directives ({title:}, {key:}, {flow:}, etc.), section headers, comments,
    // tab blocks, and already-converted [Chord] lines 1-to-1.
    static ReconvertResult reconvertMissedChordLines(const std::string& rawContent);

    // =========================================================================
    // Visual Chord Editor Helpers (Key Palette & Lossless 1-to-1 Raw Line Ops)
    // =========================================================================

    struct InlineChordAnchor {
        size_t bytePos = 0; // UTF-8 character-boundary byte offset into plainLyrics
        std::string chord;
    };

    struct ParsedInlineLine {
        std::string plainLyrics;
        std::vector<InlineChordAnchor> anchors;
    };

    // Splits a single raw ChordPro lyric/chord line into plain lyrics + exact UTF-8 byte-offset chord anchors.
    static ParsedInlineLine parseInlineChordLine(const std::string& rawLine);

    // Rebuilds a single raw ChordPro lyric/chord line from plain lyrics and chord anchors (lossless).
    static std::string serializeInlineChordLine(const std::string& plainLyrics,
                                                const std::vector<InlineChordAnchor>& anchors);

    // Returns common diatonic + worship/pop colour & slash chords for a given musical key (e.g. "G", "Eb", "Em").
    static std::vector<std::string> getCommonChordsForKey(const std::string& keyName);

    // =========================================================================
    // Chord Grid / Bar-Line Parsing & Measure Grouping ({sog}/{eog} & Inline)
    // =========================================================================

    static bool isGridBarToken(ChordProGridTokenKind k);

    static bool isGridRepeatAnnotation(const std::string& tok);

    // Extracts an optional human-readable section label from a {start_of_grid: ...} / {sog: ...} value
    // while ignoring pure ChordPro grid dimension specs like "4x4" or "1+4x4+1".
    static std::string extractGridHeaderLabel(const std::string& value);

    // Tokenizes either a {start_of_grid}...{end_of_grid} line (strictInline = false)
    // or a standalone inline bar-line chord row like "| [G] [D/F#] | [Em7] [C2] |" (strictInline = true).
    static bool parseGridLineTokens(const std::string& rawLine,
                                    bool strictInline,
                                    std::vector<ChordProGridToken>& outTokens);

    struct ParsedGridBar {
        ChordProGridTokenKind leftBar = ChordProGridTokenKind::BarSingle;
        bool hasLeftBar = false;
        std::vector<ChordProGridToken> beats;
        ChordProGridTokenKind rightBar = ChordProGridTokenKind::BarSingle;
        bool hasRightBar = false;
    };

    struct ParsedGridRow {
        std::vector<ParsedGridBar> bars;
        std::vector<std::string> trailingAnnotations;
    };

    static ParsedGridRow groupGridTokensIntoMeasures(const std::vector<ChordProGridToken>& tokens);
};

} // namespace tracks
