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
    static std::string trim(const std::string& s) {
        size_t start = 0;
        while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) ++start;
        size_t end = s.size();
        while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) --end;
        return s.substr(start, end - start);
    }

    static std::string toLower(std::string s) {
        std::transform(s.begin(), s.end(), s.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return s;
    }

    static int noteToPitchClass(const std::string& token, size_t& consumedLen) {
        consumedLen = 0;
        if (token.empty()) return -1;
        const char letter = static_cast<char>(std::toupper(static_cast<unsigned char>(token[0])));
        int base = -1;
        switch (letter) {
            case 'C': base = 0; break;
            case 'D': base = 2; break;
            case 'E': base = 4; break;
            case 'F': base = 5; break;
            case 'G': base = 7; break;
            case 'A': base = 9; break;
            case 'B': base = 11; break;
            default: return -1;
        }
        consumedLen = 1;
        if (token.size() >= 2) {
            if (token[1] == '#') {
                base = (base + 1) % 12;
                consumedLen = 2;
            } else if (token[1] == 'b') {
                base = (base + 11) % 12;
                consumedLen = 2;
            }
        }
        return base;
    }

    static bool keyPrefersFlats(const std::string& keyName) {
        const std::string k = trim(keyName);
        if (k.empty()) return false;
        // Explicit flat keys + F major + flat minor keys (Dm, Gm, Cm, Fm, Bbm, Ebm)
        if (k.find('b') != std::string::npos) return true;
        if (k == "F" || k == "Dm" || k == "Gm" || k == "Cm" || k == "Fm") return true;
        return false;
    }

    static std::string pitchClassToNoteName(int pitchClass, bool preferFlats) {
        static constexpr std::array<const char*, 12> kSharps = {
            "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"
        };
        static constexpr std::array<const char*, 12> kFlats = {
            "C", "Db", "D", "Eb", "E", "F", "Gb", "G", "Ab", "A", "Bb", "B"
        };
        const int idx = ((pitchClass % 12) + 12) % 12;
        return preferFlats ? kFlats[static_cast<size_t>(idx)] : kSharps[static_cast<size_t>(idx)];
    }

    static int semitonesBetweenKeys(const std::string& fromKey, const std::string& toKey) {
        size_t c1 = 0, c2 = 0;
        const int pc1 = noteToPitchClass(trim(fromKey), c1);
        const int pc2 = noteToPitchClass(trim(toKey), c2);
        if (pc1 < 0 || pc2 < 0) return 0;
        int diff = (pc2 - pc1 + 12) % 12;
        if (diff > 6) diff -= 12;
        return diff;
    }

    // Transposes a single ChordPro chord symbol (including slash bass notes like "B/D#", "D/F#", "G#m7")
    // while preserving chord qualities and leaving non-chords like "N.C." untouched.
    static std::string transposeChord(const std::string& rawChord, int semitones, bool preferFlats = false) {
        const int shift = ((semitones % 12) + 12) % 12;
        if (shift == 0) return rawChord;

        const std::string trimmed = trim(rawChord);
        if (trimmed.empty()) return rawChord;

        const std::string lower = toLower(trimmed);
        if (lower == "n.c." || lower == "nc" || lower == "tacet") {
            return rawChord;
        }

        // Split optional slash bass note (e.g. "D/F#" -> "D" + "/" + "F#")
        std::string mainPart = trimmed;
        std::string bassPart;
        const size_t slashPos = trimmed.find('/');
        if (slashPos != std::string::npos) {
            mainPart = trimmed.substr(0, slashPos);
            bassPart = trimmed.substr(slashPos + 1);
        }

        size_t rootLen = 0;
        const int rootPc = noteToPitchClass(mainPart, rootLen);
        if (rootPc < 0) {
            return rawChord;
        }
        std::string out = pitchClassToNoteName(rootPc + shift, preferFlats) + mainPart.substr(rootLen);

        if (!bassPart.empty()) {
            size_t bassLen = 0;
            const int bassPc = noteToPitchClass(bassPart, bassLen);
            if (bassPc >= 0) {
                out += "/" + pitchClassToNoteName(bassPc + shift, preferFlats) + bassPart.substr(bassLen);
            } else {
                out += "/" + bassPart;
            }
        }
        return out;
    }

    static std::string transposeKeyName(const std::string& keyName, int semitones) {
        const std::string trimmed = trim(keyName);
        if (trimmed.empty()) return "";
        const bool isMinor = (!trimmed.empty() && trimmed.back() == 'm');
        size_t consumed = 0;
        const int basePc = noteToPitchClass(trimmed, consumed);
        if (basePc < 0) return trimmed;
        const int targetPc = ((basePc + semitones) % 12 + 12) % 12;
        static constexpr std::array<const char*, 12> kMajorKeys = {
            "C", "Db", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B"
        };
        static constexpr std::array<const char*, 12> kMinorKeys = {
            "Cm", "C#m", "Dm", "Ebm", "Em", "Fm", "F#m", "Gm", "G#m", "Am", "Bbm", "Bm"
        };
        return isMinor ? kMinorKeys[static_cast<size_t>(targetPc)]
                       : kMajorKeys[static_cast<size_t>(targetPc)];
    }

    // Computes the played chord shape for a capo on `capoFret` (1..11) relative to the concert
    // transposition `transposeSemitones`. Returns empty string when capo is off or `rawChord`
    // is a non-chord token (e.g. "N.C.", "|", "/").
    static std::string computeCapoChord(const std::string& rawChord,
                                        int transposeSemitones,
                                        int capoFret,
                                        bool capoPreferFlats) {
        const int fret = ((capoFret % 12) + 12) % 12;
        if (fret == 0) return {};

        const std::string trimmed = trim(rawChord);
        if (trimmed.empty()) return {};

        const std::string lower = toLower(trimmed);
        if (lower == "n.c." || lower == "nc" || lower == "tacet") {
            return {};
        }

        size_t rootLen = 0;
        if (noteToPitchClass(trimmed, rootLen) < 0) {
            return {};
        }

        const int capoTotalShift = transposeSemitones - fret;
        if (((capoTotalShift % 12) + 12) % 12 == 0) {
            // Re-spell root & optional bass with capoPreferFlats so enharmonics match the capo key
            std::string mainPart = trimmed;
            std::string bassPart;
            const size_t slashPos = trimmed.find('/');
            if (slashPos != std::string::npos) {
                mainPart = trimmed.substr(0, slashPos);
                bassPart = trimmed.substr(slashPos + 1);
            }
            size_t mLen = 0;
            const int rPc = noteToPitchClass(mainPart, mLen);
            if (rPc < 0) return {};
            std::string out = pitchClassToNoteName(rPc, capoPreferFlats) + mainPart.substr(mLen);
            if (!bassPart.empty()) {
                size_t bLen = 0;
                const int bPc = noteToPitchClass(bassPart, bLen);
                if (bPc >= 0) {
                    out += "/" + pitchClassToNoteName(bPc, capoPreferFlats) + bassPart.substr(bLen);
                } else {
                    out += "/" + bassPart;
                }
            }
            return out;
        }

        return transposeChord(trimmed, capoTotalShift, capoPreferFlats);
    }

    // Updates an existing {tempo: ...} / {bpm: ...} directive in place, or inserts {tempo: <bpm>}
    // right after the leading header metadata block when absent. Preserves CRLF/LF line endings
    // and trailing newline state.
    static std::string upsertTempoDirective(const std::string& rawContent, int tempoBpm) {
        const int clampedBpm = std::clamp(tempoBpm, 20, 300);
        const std::string newDirective = "{tempo: " + std::to_string(clampedBpm) + "}";

        std::string bom;
        std::string body = rawContent;
        if (body.size() >= 3 &&
            static_cast<unsigned char>(body[0]) == 0xEF &&
            static_cast<unsigned char>(body[1]) == 0xBB &&
            static_cast<unsigned char>(body[2]) == 0xBF) {
            bom = body.substr(0, 3);
            body.erase(0, 3);
        }

        const bool useCrlf = (body.find("\r\n") != std::string::npos);
        const std::string eol = useCrlf ? "\r\n" : "\n";
        const bool hadTrailingNewline = (!body.empty() && body.back() == '\n');

        std::vector<std::string> lines;
        {
            std::istringstream iss(body);
            std::string line;
            while (std::getline(iss, line)) {
                if (!line.empty() && line.back() == '\r') {
                    line.pop_back();
                }
                lines.push_back(std::move(line));
            }
        }

        auto extractDirectiveName = [](const std::string& line) -> std::string {
            const std::string t = trim(line);
            if (t.size() < 2 || t.front() != '{' || t.back() != '}') return {};
            const std::string inner = trim(t.substr(1, t.size() - 2));
            const size_t colonPos = inner.find(':');
            if (colonPos != std::string::npos) {
                return toLower(trim(inner.substr(0, colonPos)));
            }
            const size_t spacePos = inner.find(' ');
            if (spacePos != std::string::npos) {
                return toLower(trim(inner.substr(0, spacePos)));
            }
            return toLower(inner);
        };

        bool inTab = false;
        int existingTempoIdx = -1;
        int lastHeaderMetaIdx = -1;
        bool seenBodyContent = false;

        for (size_t i = 0; i < lines.size(); ++i) {
            const std::string t = trim(lines[i]);
            if (t.empty() || t[0] == '#') continue;

            const std::string dName = extractDirectiveName(t);
            if (dName == "start_of_tab" || dName == "sot") {
                inTab = true;
                seenBodyContent = true;
                continue;
            }
            if (dName == "end_of_tab" || dName == "eot") {
                inTab = false;
                continue;
            }
            if (inTab) continue;

            if (dName == "tempo" || dName == "bpm") {
                existingTempoIdx = static_cast<int>(i);
                break;
            }

            if (!seenBodyContent) {
                if (dName == "title" || dName == "t" ||
                    dName == "subtitle" || dName == "st" ||
                    dName == "artist" || dName == "a" ||
                    dName == "key" || dName == "k" ||
                    dName == "time" || dName == "capo" ||
                    dName == "flow") {
                    lastHeaderMetaIdx = static_cast<int>(i);
                } else {
                    seenBodyContent = true;
                }
            }
        }

        if (existingTempoIdx >= 0) {
            lines[static_cast<size_t>(existingTempoIdx)] = newDirective;
        } else {
            const size_t insertPos = (lastHeaderMetaIdx >= 0)
                ? static_cast<size_t>(lastHeaderMetaIdx + 1)
                : 0;
            lines.insert(lines.begin() + static_cast<std::ptrdiff_t>(insertPos), newDirective);
        }

        std::string out = bom;
        for (size_t i = 0; i < lines.size(); ++i) {
            out += lines[i];
            if (i + 1 < lines.size() || hadTrailingNewline || lines.size() == 1) {
                out += eol;
            }
        }
        return out;
    }

    static ChordProDocument parse(const std::string& rawContent) {
        ChordProDocument doc;
        // Strip UTF-8 BOM if present
        std::string content = rawContent;
        if (content.size() >= 3 &&
            static_cast<unsigned char>(content[0]) == 0xEF &&
            static_cast<unsigned char>(content[1]) == 0xBB &&
            static_cast<unsigned char>(content[2]) == 0xBF) {
            content.erase(0, 3);
        }

        std::istringstream stream(content);
        std::string rawLine;
        ChordProBlockType currentBlock = ChordProBlockType::Normal;
        ChordProBlockType blockBeforeGrid = ChordProBlockType::Normal;
        bool lastWasBlank = true;

        while (std::getline(stream, rawLine)) {
            if (!rawLine.empty() && rawLine.back() == '\r') {
                rawLine.pop_back();
            }

            const std::string trimmed = trim(rawLine);

            // Empty line
            if (trimmed.empty()) {
                if (!lastWasBlank && !doc.lines.empty()) {
                    ChordProLine blank;
                    blank.kind = ChordProLineKind::Blank;
                    blank.blockType = currentBlock;
                    doc.lines.push_back(std::move(blank));
                    lastWasBlank = true;
                }
                continue;
            }

            // ChordPro file comment line starting with '#'
            if (trimmed[0] == '#' && currentBlock != ChordProBlockType::Tab) {
                continue;
            }

            // Directive line: {name} or {name: value}
            if (trimmed.front() == '{' && trimmed.back() == '}' && trimmed.size() >= 2) {
                const std::string inner = trim(trimmed.substr(1, trimmed.size() - 2));
                std::string name;
                std::string value;
                const size_t colonPos = inner.find(':');
                if (colonPos != std::string::npos) {
                    name = toLower(trim(inner.substr(0, colonPos)));
                    value = trim(inner.substr(colonPos + 1));
                } else {
                    const size_t spacePos = inner.find(' ');
                    if (spacePos != std::string::npos) {
                        name = toLower(trim(inner.substr(0, spacePos)));
                        value = trim(inner.substr(spacePos + 1));
                    } else {
                        name = toLower(inner);
                    }
                }

                if (name == "title" || name == "t") {
                    if (doc.title.empty()) doc.title = value;
                } else if (name == "subtitle" || name == "st" || name == "artist" || name == "a") {
                    if (doc.artist.empty()) doc.artist = value;
                } else if (name == "key" || name == "k") {
                    if (doc.key.empty()) doc.key = value;
                } else if (name == "tempo" || name == "bpm") {
                    if (doc.tempo.empty()) doc.tempo = value;
                } else if (name == "time") {
                    if (doc.timeSignature.empty()) doc.timeSignature = value;
                } else if (name == "capo") {
                    if (doc.capo.empty()) doc.capo = value;
                } else if (name == "flow") {
                    if (doc.flow.empty()) doc.flow = value;
                } else if (name == "start_of_chorus" || name == "soc") {
                    currentBlock = ChordProBlockType::Chorus;
                    ChordProLine hdr;
                    hdr.kind = ChordProLineKind::SectionHeader;
                    hdr.blockType = currentBlock;
                    hdr.text = value.empty() ? "Chorus" : value;
                    doc.lines.push_back(std::move(hdr));
                    lastWasBlank = false;
                } else if (name == "end_of_chorus" || name == "eoc") {
                    currentBlock = ChordProBlockType::Normal;
                } else if (name == "chorus") {
                    ChordProLine hdr;
                    hdr.kind = ChordProLineKind::SectionHeader;
                    hdr.blockType = ChordProBlockType::Chorus;
                    hdr.text = value.empty() ? "Chorus" : value;
                    doc.lines.push_back(std::move(hdr));
                    lastWasBlank = false;
                } else if (name == "start_of_verse" || name == "sov") {
                    currentBlock = ChordProBlockType::Verse;
                    if (!value.empty()) {
                        ChordProLine hdr;
                        hdr.kind = ChordProLineKind::SectionHeader;
                        hdr.blockType = currentBlock;
                        hdr.text = value;
                        doc.lines.push_back(std::move(hdr));
                        lastWasBlank = false;
                    }
                } else if (name == "end_of_verse" || name == "eov") {
                    currentBlock = ChordProBlockType::Normal;
                } else if (name == "start_of_bridge" || name == "sob") {
                    currentBlock = ChordProBlockType::Bridge;
                    ChordProLine hdr;
                    hdr.kind = ChordProLineKind::SectionHeader;
                    hdr.blockType = currentBlock;
                    hdr.text = value.empty() ? "Bridge" : value;
                    doc.lines.push_back(std::move(hdr));
                    lastWasBlank = false;
                } else if (name == "end_of_bridge" || name == "eob") {
                    currentBlock = ChordProBlockType::Normal;
                } else if (name == "start_of_tab" || name == "sot") {
                    currentBlock = ChordProBlockType::Tab;
                    if (!value.empty()) {
                        ChordProLine hdr;
                        hdr.kind = ChordProLineKind::SectionHeader;
                        hdr.blockType = currentBlock;
                        hdr.text = value;
                        doc.lines.push_back(std::move(hdr));
                        lastWasBlank = false;
                    }
                } else if (name == "end_of_tab" || name == "eot") {
                    currentBlock = ChordProBlockType::Normal;
                } else if (name == "start_of_grid" || name == "sog") {
                    if (currentBlock != ChordProBlockType::Grid) {
                        blockBeforeGrid = currentBlock;
                    }
                    currentBlock = ChordProBlockType::Grid;
                    const std::string gridLabel = extractGridHeaderLabel(value);
                    if (!gridLabel.empty()) {
                        ChordProLine hdr;
                        hdr.kind = ChordProLineKind::SectionHeader;
                        hdr.blockType = blockBeforeGrid;
                        hdr.text = gridLabel;
                        doc.lines.push_back(std::move(hdr));
                        lastWasBlank = false;
                    }
                } else if (name == "end_of_grid" || name == "eog") {
                    currentBlock = (blockBeforeGrid == ChordProBlockType::Grid)
                        ? ChordProBlockType::Normal
                        : blockBeforeGrid;
                } else if (name == "comment" || name == "c" || name == "comment_bold" || name == "cb" ||
                           name == "comment_box" || name == "section") {
                    if (!value.empty()) {
                        ChordProLine hdr;
                        hdr.kind = ChordProLineKind::SectionHeader;
                        // Infer block tint when a song uses {comment: Chorus} / {comment: Bridge}
                        const std::string lowVal = toLower(value);
                        if (lowVal.find("chorus") != std::string::npos) {
                            currentBlock = ChordProBlockType::Chorus;
                        } else if (lowVal.find("bridge") != std::string::npos) {
                            currentBlock = ChordProBlockType::Bridge;
                        } else if (lowVal.find("verse") != std::string::npos) {
                            currentBlock = ChordProBlockType::Verse;
                        } else {
                            currentBlock = ChordProBlockType::Normal;
                        }
                        hdr.blockType = currentBlock;
                        hdr.text = value;
                        doc.lines.push_back(std::move(hdr));
                        lastWasBlank = false;
                    }
                } else if (name == "comment_italic" || name == "ci") {
                    if (!value.empty()) {
                        ChordProLine cmt;
                        cmt.kind = ChordProLineKind::Comment;
                        cmt.blockType = currentBlock;
                        cmt.text = value;
                        doc.lines.push_back(std::move(cmt));
                        lastWasBlank = false;
                    }
                }
                continue;
            }

            if (currentBlock == ChordProBlockType::Tab) {
                ChordProLine tab;
                tab.kind = ChordProLineKind::TabLine;
                tab.blockType = ChordProBlockType::Tab;
                tab.text = rawLine;
                doc.lines.push_back(std::move(tab));
                lastWasBlank = false;
                continue;
            }

            if (currentBlock == ChordProBlockType::Grid) {
                std::vector<ChordProGridToken> tokens;
                if (parseGridLineTokens(rawLine, false, tokens) && !tokens.empty()) {
                    ChordProLine gridLine;
                    gridLine.kind = ChordProLineKind::ChordGrid;
                    gridLine.blockType = blockBeforeGrid;
                    gridLine.text = rawLine;
                    gridLine.gridTokens = std::move(tokens);
                    doc.lines.push_back(std::move(gridLine));
                    lastWasBlank = false;
                } else {
                    ChordProLine cmt;
                    cmt.kind = ChordProLineKind::Comment;
                    cmt.blockType = blockBeforeGrid;
                    cmt.text = trimmed;
                    doc.lines.push_back(std::move(cmt));
                    lastWasBlank = false;
                }
                continue;
            }

            // Inline bar-line chord grid outside {sog}...{eog} (e.g. "| [G]  [D/F#] | [Em7]  [C2] |")
            if (trimmed.find('|') != std::string::npos && trimmed.find('[') != std::string::npos) {
                std::vector<ChordProGridToken> tokens;
                if (parseGridLineTokens(rawLine, true, tokens) && !tokens.empty()) {
                    ChordProLine gridLine;
                    gridLine.kind = ChordProLineKind::ChordGrid;
                    gridLine.blockType = currentBlock;
                    gridLine.text = rawLine;
                    gridLine.gridTokens = std::move(tokens);
                    doc.lines.push_back(std::move(gridLine));
                    lastWasBlank = false;
                    continue;
                }
            }

            // Note / performance cue lines without chords (e.g. "Note: we normally miss verse 3")
            if (trimmed.find('[') == std::string::npos) {
                const std::string lowTrim = toLower(trimmed);
                if (lowTrim.rfind("note:", 0) == 0 && trimmed.size() > 5) {
                    ChordProLine cmt;
                    cmt.kind = ChordProLineKind::Comment;
                    cmt.blockType = currentBlock;
                    cmt.text = trimmed;
                    doc.lines.push_back(std::move(cmt));
                    lastWasBlank = false;
                    continue;
                }

                // Bare OnSong/ChordPro section header ending with ':' (e.g. "V1:", "Ch:", "Verse 2:", "Pre-Chorus:")
                if (trimmed.back() == ':' && trimmed.size() >= 2 && trimmed.size() <= 40) {
                    std::string parsedHeader;
                    ChordProBlockType inferredBlock = ChordProBlockType::Normal;
                    if (tryParseBareSectionHeader(trimmed.substr(0, trimmed.size() - 1), parsedHeader, inferredBlock)) {
                        currentBlock = inferredBlock;
                        ChordProLine hdr;
                        hdr.kind = ChordProLineKind::SectionHeader;
                        hdr.blockType = currentBlock;
                        hdr.text = std::move(parsedHeader);
                        doc.lines.push_back(std::move(hdr));
                        lastWasBlank = false;
                        continue;
                    }
                }
            }

            // Parse inline [Chord] segments over lyrics
            ChordProLine line;
            line.kind = ChordProLineKind::LyricWithChords;
            line.blockType = currentBlock;

            size_t pos = 0;
            while (pos < rawLine.size()) {
                const size_t openBracket = rawLine.find('[', pos);
                if (openBracket == std::string::npos) {
                    std::string tail = rawLine.substr(pos);
                    if (!tail.empty()) {
                        line.segments.push_back({ "", std::move(tail) });
                    }
                    break;
                }

                if (openBracket > pos) {
                    line.segments.push_back({ "", rawLine.substr(pos, openBracket - pos) });
                }

                const size_t closeBracket = rawLine.find(']', openBracket + 1);
                if (closeBracket == std::string::npos) {
                    // Unclosed bracket -> treat remainder as literal lyric
                    line.segments.push_back({ "", rawLine.substr(openBracket) });
                    break;
                }

                std::string chordText = trim(rawLine.substr(openBracket + 1, closeBracket - openBracket - 1));
                const size_t nextOpen = rawLine.find('[', closeBracket + 1);
                std::string lyricText = (nextOpen == std::string::npos)
                                            ? rawLine.substr(closeBracket + 1)
                                            : rawLine.substr(closeBracket + 1, nextOpen - closeBracket - 1);

                line.segments.push_back({ std::move(chordText), std::move(lyricText) });
                pos = (nextOpen == std::string::npos) ? rawLine.size() : nextOpen;
            }

            if (!line.segments.empty()) {
                doc.lines.push_back(std::move(line));
                lastWasBlank = false;
            }
        }

        // Trim any trailing blank line
        while (!doc.lines.empty() && doc.lines.back().kind == ChordProLineKind::Blank) {
            doc.lines.pop_back();
        }
        return doc;
    }

    // Normalizes section names and common ChordPro/OnSong shorthands ("V1" -> "verse 1",
    // "Ch" -> "chorus", "Pre-Chorus 2" -> "pre chorus 2", "Br" -> "bridge", etc.)
    static std::string normalizeSectionKey(const std::string& rawName) {
        std::string cleaned;
        cleaned.reserve(rawName.size());
        bool prevSpace = true;
        for (unsigned char c : rawName) {
            if (std::isalnum(c)) {
                cleaned.push_back(static_cast<char>(std::tolower(c)));
                prevSpace = false;
            } else if (c == ' ' || c == '-' || c == '_' || c == '.' || c == '/') {
                if (!prevSpace) {
                    cleaned.push_back(' ');
                    prevSpace = true;
                }
            }
        }
        while (!cleaned.empty() && cleaned.back() == ' ') cleaned.pop_back();
        if (cleaned.empty()) return {};

        // Split into alphabetic head + optional numeric/alphanumeric suffix (handles "v1", "ch2", "verse 1")
        std::string head;
        std::string rest;
        size_t i = 0;
        while (i < cleaned.size() && std::isalpha(static_cast<unsigned char>(cleaned[i]))) {
            head.push_back(cleaned[i]);
            ++i;
        }
        // Check multi-word compound prefixes like "pre song", "pre chorus", "post chorus"
        const std::string afterFirst = trim(cleaned.substr(i));
        if (head == "pre" && afterFirst.rfind("song", 0) == 0) {
            std::string tail = trim(afterFirst.substr(4));
            return tail.empty() ? "pre song" : ("pre song " + tail);
        }
        if (head == "presong") {
            return afterFirst.empty() ? "pre song" : ("pre song " + afterFirst);
        }
        if ((head == "pre" || head == "post") && afterFirst.rfind("chorus", 0) == 0) {
            std::string tail = trim(afterFirst.substr(6));
            return head + " chorus" + (tail.empty() ? "" : (" " + tail));
        }
        if (head == "prechorus") {
            return "pre chorus" + (afterFirst.empty() ? "" : (" " + afterFirst));
        }
        if (head == "postchorus") {
            return "post chorus" + (afterFirst.empty() ? "" : (" " + afterFirst));
        }

        // Canonicalize shorthand prefixes
        std::string canon;
        if (head == "v" || head == "vs" || head == "ver" || head == "verse") {
            canon = "verse";
        } else if (head == "c" || head == "ch" || head == "cho" || head == "chorus") {
            canon = "chorus";
        } else if (head == "pc" || head == "pre" || head == "prech") {
            canon = "pre chorus";
        } else if (head == "b" || head == "br" || head == "brg" || head == "bridge") {
            canon = "bridge";
        } else if (head == "in" || head == "intro") {
            canon = "intro";
        } else if (head == "out" || head == "outro") {
            canon = "outro";
        } else if (head == "end" || head == "ending") {
            canon = "ending";
        } else if (head == "tag") {
            canon = "tag";
        } else if (head == "inst" || head == "instrumental") {
            canon = "instrumental";
        } else if (head == "int" || head == "interlude") {
            canon = "interlude";
        } else if (head == "turn" || head == "turnaround") {
            canon = "turnaround";
        } else if (head == "ref" || head == "refrain") {
            canon = "refrain";
        } else if (head == "solo") {
            canon = "solo";
        } else if (head == "vamp") {
            canon = "vamp";
        } else if (head == "breakdown") {
            canon = "breakdown";
        } else {
            return cleaned;
        }

        rest = afterFirst;
        return rest.empty() ? canon : (canon + " " + rest);
    }

    static bool tryParseBareSectionHeader(const std::string& labelWithoutColon,
                                          std::string& displayNameOut,
                                          ChordProBlockType& blockTypeOut) {
        const std::string norm = normalizeSectionKey(labelWithoutColon);
        if (norm.empty()) return false;

        // Extract base keyword and optional suffix (e.g. "verse 1" -> "verse", "1")
        std::string base = norm;
        std::string suffix;
        if (norm.rfind("pre chorus", 0) == 0) {
            base = "pre chorus";
            suffix = trim(norm.substr(10));
        } else if (norm.rfind("post chorus", 0) == 0) {
            base = "post chorus";
            suffix = trim(norm.substr(11));
        } else {
            const size_t sp = norm.find(' ');
            if (sp != std::string::npos) {
                base = norm.substr(0, sp);
                suffix = trim(norm.substr(sp + 1));
            }
        }

        // Only accept known section names with optional short numeric/letter qualifier (e.g. "1", "2a")
        if (!suffix.empty()) {
            if (suffix.size() > 4) return false;
            bool hasDigit = false;
            for (unsigned char c : suffix) {
                if (!std::isalnum(c)) return false;
                if (std::isdigit(c)) hasDigit = true;
            }
            if (!hasDigit) return false;
        }

        std::string pretty;
        blockTypeOut = ChordProBlockType::Normal;
        if (base == "verse") {
            pretty = "Verse";
            blockTypeOut = ChordProBlockType::Verse;
        } else if (base == "chorus") {
            pretty = "Chorus";
            blockTypeOut = ChordProBlockType::Chorus;
        } else if (base == "pre chorus") {
            pretty = "Pre-Chorus";
            blockTypeOut = ChordProBlockType::Normal;
        } else if (base == "post chorus") {
            pretty = "Post-Chorus";
            blockTypeOut = ChordProBlockType::Normal;
        } else if (base == "bridge") {
            pretty = "Bridge";
            blockTypeOut = ChordProBlockType::Bridge;
        } else if (base == "intro") {
            pretty = "Intro";
        } else if (base == "outro") {
            pretty = "Outro";
        } else if (base == "ending") {
            pretty = "Ending";
        } else if (base == "tag") {
            pretty = "Tag";
        } else if (base == "instrumental") {
            pretty = "Instrumental";
        } else if (base == "interlude") {
            pretty = "Interlude";
        } else if (base == "turnaround") {
            pretty = "Turnaround";
        } else if (base == "refrain") {
            pretty = "Refrain";
        } else if (base == "solo") {
            pretty = "Solo";
        } else if (base == "vamp") {
            pretty = "Vamp";
        } else if (base == "breakdown") {
            pretty = "Breakdown";
        } else {
            return false;
        }

        displayNameOut = suffix.empty() ? pretty : (pretty + " " + suffix);
        return true;
    }

    static bool sectionHasContent(const ChordProSection& sec) {
        for (const auto& line : sec.lines) {
            if (line.kind == ChordProLineKind::LyricWithChords ||
                line.kind == ChordProLineKind::TabLine ||
                line.kind == ChordProLineKind::ChordGrid) {
                return true;
            }
        }
        return false;
    }

    static std::vector<ChordProSection> extractSections(const ChordProDocument& doc) {
        std::vector<ChordProSection> sections;
        ChordProSection current;
        bool hasStarted = false;

        auto flushCurrent = [&]() {
            while (!current.lines.empty() && current.lines.back().kind == ChordProLineKind::Blank) {
                current.lines.pop_back();
            }
            if (hasStarted && (!current.header.empty() || !current.lines.empty())) {
                sections.push_back(std::move(current));
            }
            current = ChordProSection{};
        };

        for (const auto& line : doc.lines) {
            if (line.kind == ChordProLineKind::SectionHeader) {
                flushCurrent();
                current.header = line.text;
                current.blockType = line.blockType;
                hasStarted = true;
                continue;
            }
            if (!hasStarted) {
                if (line.kind == ChordProLineKind::Blank || line.kind == ChordProLineKind::Comment) continue;
                current.header = "Song";
                current.blockType = line.blockType;
                hasStarted = true;
            }
            if (current.lines.empty() && line.kind == ChordProLineKind::Blank) {
                continue;
            }
            current.lines.push_back(line);
        }
        flushCurrent();

        // Populate title-only sections (no lyrics/chords/tabs) from another populated section
        // with the same name (e.g. repeated "{comment: Chorus}", "{chorus}", "Ch:", or "Verse 3:").
        if (sections.size() > 1) {
            std::vector<bool> initiallyPopulated(sections.size(), false);
            std::vector<std::string> normKeys(sections.size());
            std::vector<std::string> baseKeys(sections.size());
            for (size_t i = 0; i < sections.size(); ++i) {
                initiallyPopulated[i] = sectionHasContent(sections[i]);
                normKeys[i] = normalizeSectionKey(sections[i].header);
                baseKeys[i] = stripSectionNumber(normKeys[i]);
            }

            auto findDonor = [&](size_t idx, auto predicate) -> int {
                // Prefer nearest earlier populated section
                for (size_t back = idx; back > 0; --back) {
                    const size_t j = back - 1;
                    if (initiallyPopulated[j] && predicate(j)) {
                        return static_cast<int>(j);
                    }
                }
                // Otherwise fall back to first later populated section
                for (size_t j = idx + 1; j < sections.size(); ++j) {
                    if (initiallyPopulated[j] && predicate(j)) {
                        return static_cast<int>(j);
                    }
                }
                return -1;
            };

            for (size_t i = 0; i < sections.size(); ++i) {
                if (initiallyPopulated[i] || normKeys[i].empty()) continue;

                const std::string& targetNorm = normKeys[i];
                const std::string& targetBase = baseKeys[i];

                // 1. Exact normalized section name match (e.g. "chorus" == "chorus", "verse 3" == "verse 3")
                int donor = findDonor(i, [&](size_t j) {
                    return normKeys[j] == targetNorm;
                });

                // 2. Numbered/unnumbered equivalence (e.g. empty "Chorus 2" -> "Chorus"/"Chorus 1",
                //    empty "Chorus" -> "Chorus 1", or unnumbered empty "Verse" -> "Verse 1";
                //    never copy Verse 1 into a different numbered Verse 3).
                if (donor < 0 && !targetBase.empty()) {
                    if (targetBase != "verse") {
                        donor = findDonor(i, [&](size_t j) {
                            return baseKeys[j] == targetBase;
                        });
                    } else if (targetNorm == "verse") {
                        donor = findDonor(i, [&](size_t j) {
                            return normKeys[j] == "verse 1";
                        });
                    }
                }

                if (donor >= 0) {
                    const auto& src = sections[static_cast<size_t>(donor)];
                    if (sections[i].lines.empty()) {
                        sections[i].lines = src.lines;
                    } else {
                        sections[i].lines.insert(sections[i].lines.end(), src.lines.begin(), src.lines.end());
                    }
                    if (sections[i].blockType == ChordProBlockType::Normal &&
                        src.blockType != ChordProBlockType::Normal) {
                        sections[i].blockType = src.blockType;
                    }
                }
            }
        }

        return sections;
    }

    static std::string stripSectionNumber(const std::string& normalizedKey) {
        std::string s = normalizedKey;
        while (!s.empty() && (std::isdigit(static_cast<unsigned char>(s.back())) || s.back() == ' ')) {
            s.pop_back();
        }
        return trim(s);
    }

    // Matches a Tracks timeline section name (e.g. "Verse 1", "Chorus 2", "Pre Chorus", "Ending")
    // against extracted ChordPro sections. Returns the index in `sections`, or -1 if unmatched.
    static int matchSectionIndex(const std::vector<ChordProSection>& sections,
                                 const std::string& songSectionName) {
        if (sections.empty() || songSectionName.empty()) return -1;

        const std::string targetNorm = normalizeSectionKey(songSectionName);
        if (targetNorm.empty() || targetNorm == "count" || targetNorm == "count in" || targetNorm == "pre song") {
            return -1;
        }
        const std::string targetBase = stripSectionNumber(targetNorm);

        auto findBest = [&](auto predicate) -> int {
            int fallbackEmpty = -1;
            for (size_t i = 0; i < sections.size(); ++i) {
                if (predicate(i)) {
                    if (sectionHasContent(sections[i])) {
                        return static_cast<int>(i);
                    }
                    if (fallbackEmpty < 0) {
                        fallbackEmpty = static_cast<int>(i);
                    }
                }
            }
            return fallbackEmpty;
        };

        // 1. Exact normalized match ("verse 2" == "verse 2", "pre chorus" == "pre chorus")
        if (int idx = findBest([&](size_t i) {
                return normalizeSectionKey(sections[i].header) == targetNorm;
            }); idx >= 0) {
            return idx;
        }

        // 2. Unnumbered ChordPro section matches numbered track section (e.g. Track "Chorus 2" -> Chart "Chorus")
        //    and unnumbered Track section matches "1" in chart (e.g. Track "Chorus" -> Chart "Chorus 1")
        if (int idx = findBest([&](size_t i) {
                const std::string secNorm = normalizeSectionKey(sections[i].header);
                return secNorm == targetBase ||
                       (targetNorm == targetBase && secNorm == (targetBase + " 1"));
            }); idx >= 0) {
            return idx;
        }

        // 3. Ending <-> Outro equivalence
        if (targetBase == "ending" || targetBase == "outro") {
            const std::string alt = (targetBase == "ending") ? "outro" : "ending";
            if (int idx = findBest([&](size_t i) {
                    return stripSectionNumber(normalizeSectionKey(sections[i].header)) == alt;
                }); idx >= 0) {
                return idx;
            }
        }

        // 4. Same base type fallback (only for Chorus / Pre-Chorus / Bridge / Tag / Refrain,
        //    NOT for Verse 3 -> Verse 1 so a missing verse doesn't falsely display the wrong verse!)
        if (targetBase != "verse") {
            if (int idx = findBest([&](size_t i) {
                    const std::string secBase = stripSectionNumber(normalizeSectionKey(sections[i].header));
                    return !secBase.empty() && secBase == targetBase;
                }); idx >= 0) {
                return idx;
            }
        }

        // 5. Compound names like "Vamp Chorus" -> fallback to "Chorus"
        if (int idx = findBest([&](size_t i) {
                const std::string secBase = stripSectionNumber(normalizeSectionKey(sections[i].header));
                return secBase.size() >= 3 && secBase != targetBase && targetNorm.find(secBase) != std::string::npos;
            }); idx >= 0) {
            return idx;
        }

        return -1;
    }

    // Maps an arbitrary ChordPro section header or flow token (e.g. "V1", "Ch", "Pre-Chorus",
    // "Chorus (Soft)", "Instrumental 2") to a canonical AvailableSections name, or "" if unrecognized.
    static std::string mapTitleToCanonicalSection(const std::string& rawTitle) {
        if (rawTitle.empty()) return {};

        // Strip any trailing parenthetical note like "Chorus (Quiet)" or "Bridge (2x)"
        std::string cleaned = rawTitle;
        const size_t parenPos = cleaned.find('(');
        if (parenPos != std::string::npos) {
            cleaned = trim(cleaned.substr(0, parenPos));
        }
        if (cleaned.empty()) return {};

        if (std::string exact = findCanonicalSectionName(cleaned); !exact.empty()) {
            return exact;
        }
        const std::string norm = normalizeSectionKey(cleaned);
        if (norm.empty()) return {};
        if (std::string byNorm = findCanonicalSectionName(norm); !byNorm.empty()) {
            return byNorm;
        }
        // Fallback: strip trailing number/qualifier (e.g. "Instrumental 2" -> "Instrumental", "Verse 1a" -> "Verse")
        const std::string base = stripSectionNumber(norm);
        if (!base.empty()) {
            if (std::string byBase = findCanonicalSectionName(base); !byBase.empty()) {
                return byBase;
            }
        }
        return {};
    }

    static int defaultSuggestedBarsForSection(const std::string& canonicalName) {
        const std::string norm = normalizeSectionKey(canonicalName);
        const std::string base = stripSectionNumber(norm);
        if (base == "count") return 2;
        if (base == "intro" || base == "pre chorus" || base == "post chorus" ||
            base == "tag" || base == "turnaround" || base == "interlude" ||
            base == "outro" || base == "ending") {
            return 4;
        }
        return 8;
    }

    // Tokenizes an app-stored or ChordPro {flow: ...} string into ordered section labels.
    // Supports comma/semicolon/pipe/newline-separated names (e.g. "Intro, Verse 1, Chorus, Verse 2, Chorus")
    // as well as compact whitespace-separated shorthand (e.g. "I V1 C V2 C B C O").
    static std::vector<std::string> parseFlowTokens(const std::string& flowStr) {
        std::vector<std::string> out;
        std::string trimmed = trim(flowStr);
        if (trimmed.empty()) return out;

        // Normalize arrow delimiters ("->" and Unicode "→") into commas
        auto replaceAll = [](std::string& s, const std::string& from, const std::string& to) {
            size_t pos = 0;
            while ((pos = s.find(from, pos)) != std::string::npos) {
                s.replace(pos, from.size(), to);
                pos += to.size();
            }
        };
        replaceAll(trimmed, "->", ",");
        replaceAll(trimmed, "\xE2\x86\x92", ",");

        const bool hasExplicitDelims =
            trimmed.find(',') != std::string::npos ||
            trimmed.find(';') != std::string::npos ||
            trimmed.find('|') != std::string::npos ||
            trimmed.find('\n') != std::string::npos;

        if (hasExplicitDelims) {
            std::string cur;
            for (char c : trimmed) {
                if (c == ',' || c == ';' || c == '|' || c == '\n' || c == '\r') {
                    std::string item = trim(cur);
                    if (!item.empty()) out.push_back(std::move(item));
                    cur.clear();
                } else {
                    cur.push_back(c);
                }
            }
            std::string item = trim(cur);
            if (!item.empty()) out.push_back(std::move(item));
            return out;
        }

        // Whitespace-separated shorthand (e.g. "Intro V1 Pre Chorus C V2 C")
        std::vector<std::string> raw;
        {
            std::istringstream iss(trimmed);
            std::string tok;
            while (iss >> tok) raw.push_back(std::move(tok));
        }

        auto isDigits = [](const std::string& s) {
            if (s.empty()) return false;
            for (unsigned char c : s) {
                if (!std::isdigit(c)) return false;
            }
            return true;
        };

        for (size_t i = 0; i < raw.size(); ++i) {
            std::string tok = raw[i];
            const std::string low = toLower(tok);
            if ((low == "pre" || low == "post") && i + 1 < raw.size()) {
                const std::string nextLow = toLower(raw[i + 1]);
                if (nextLow.rfind("chorus", 0) == 0 || nextLow.rfind("ch", 0) == 0) {
                    tok += " " + raw[i + 1];
                    ++i;
                }
            }
            if (i + 1 < raw.size() && isDigits(raw[i + 1])) {
                tok += " " + raw[i + 1];
                ++i;
            }
            out.push_back(std::move(tok));
        }
        return out;
    }

    static std::string joinFlowTokens(const std::vector<std::string>& items) {
        std::string out;
        for (const auto& raw : items) {
            const std::string t = trim(raw);
            if (t.empty()) continue;
            if (!out.empty()) out += ", ";
            out += t;
        }
        return out;
    }

    // Returns unique section names defined in a ChordPro document in first-appearance order.
    static std::vector<std::string> listUniqueSectionNames(const ChordProDocument& doc) {
        std::vector<std::string> names;
        std::vector<std::string> seenNorms;
        const auto sections = extractSections(doc);
        for (const auto& sec : sections) {
            const std::string h = trim(sec.header);
            if (h.empty()) continue;
            const std::string norm = normalizeSectionKey(h);
            if (norm.empty() || norm == "song") continue;
            if (std::find(seenNorms.begin(), seenNorms.end(), norm) == seenNorms.end()) {
                seenNorms.push_back(norm);
                names.push_back(h);
            }
        }
        return names;
    }

    // Extracts the default app-controlled flow for a newly imported ChordPro document:
    // uses {flow: ...} if present in the file, otherwise the ordered section headers written in the file.
    static std::string extractDefaultFlowFromDocument(const ChordProDocument& doc) {
        const auto sections = extractSections(doc);
        std::vector<std::string> resolved;

        if (!doc.flow.empty()) {
            for (const auto& tok : parseFlowTokens(doc.flow)) {
                const int matchIdx = matchSectionIndex(sections, tok);
                if (matchIdx >= 0 && matchIdx < static_cast<int>(sections.size()) &&
                    !sections[static_cast<size_t>(matchIdx)].header.empty()) {
                    resolved.push_back(sections[static_cast<size_t>(matchIdx)].header);
                } else {
                    const std::string canonical = mapTitleToCanonicalSection(tok);
                    resolved.push_back(canonical.empty() ? tok : canonical);
                }
            }
        }

        if (resolved.empty()) {
            for (const auto& sec : sections) {
                const std::string h = trim(sec.header);
                if (h.empty()) continue;
                const std::string norm = normalizeSectionKey(h);
                if (norm.empty() || norm == "song") continue;
                resolved.push_back(h);
            }
        }

        return joinFlowTokens(resolved);
    }

    // Produces a reordered ChordProDocument matching `chordFlow`.
    // - expandRepeats = true  (Stage Display / Live Lyrics): emits EVERY occurrence in flow order.
    // - expandRepeats = false (Printed Sheets): emits each unique matched section ONCE in
    //   first-appearance flow order (omitting sections excluded from the flow), while recording
    //   the full ordered sequence in `result.flow` for the printed Flow roadmap header.
    static ChordProDocument applyFlow(const ChordProDocument& doc,
                                      const std::string& chordFlow,
                                      bool expandRepeats) {
        const auto tokens = parseFlowTokens(chordFlow);
        if (tokens.empty()) return doc;

        const auto sections = extractSections(doc);
        if (sections.empty()) return doc;

        std::vector<int> matchedIndices;
        std::vector<std::string> resolvedFlowNames;
        matchedIndices.reserve(tokens.size());
        resolvedFlowNames.reserve(tokens.size());

        for (const auto& tok : tokens) {
            const int idx = matchSectionIndex(sections, tok);
            if (idx >= 0 && idx < static_cast<int>(sections.size())) {
                matchedIndices.push_back(idx);
                const std::string& hdr = sections[static_cast<size_t>(idx)].header;
                resolvedFlowNames.push_back(!hdr.empty() ? hdr : tok);
            } else {
                resolvedFlowNames.push_back(tok);
            }
        }

        if (matchedIndices.empty()) {
            return doc;
        }

        ChordProDocument result;
        result.title = doc.title;
        result.artist = doc.artist;
        result.key = doc.key;
        result.tempo = doc.tempo;
        result.timeSignature = doc.timeSignature;
        result.capo = doc.capo;
        result.flow = joinFlowTokens(resolvedFlowNames);

        std::vector<bool> emitted(sections.size(), false);
        for (size_t i = 0; i < matchedIndices.size(); ++i) {
            const int idx = matchedIndices[i];
            if (!expandRepeats && emitted[static_cast<size_t>(idx)]) {
                continue;
            }
            emitted[static_cast<size_t>(idx)] = true;

            const auto& sec = sections[static_cast<size_t>(idx)];
            if (!result.lines.empty()) {
                ChordProLine blank;
                blank.kind = ChordProLineKind::Blank;
                result.lines.push_back(std::move(blank));
            }
            if (!sec.header.empty()) {
                ChordProLine hdr;
                hdr.kind = ChordProLineKind::SectionHeader;
                hdr.blockType = sec.blockType;
                hdr.text = sec.header;
                result.lines.push_back(std::move(hdr));
            }
            for (const auto& ln : sec.lines) {
                result.lines.push_back(ln);
            }
        }

        return result;
    }

    // Converts a Just Click arrangement's chordFlow into Guided Cues SongSections,
    // mapping each section name to its canonical guided cue name when recognized
    // and assigning an assumed bar length (default: 8 bars per section).
    static std::vector<SongSection> buildGuidedSectionsFromFlow(const std::string& chordFlow,
                                                                int assumedBars = 8) {
        std::vector<SongSection> result;
        const int safeBars = std::max(1, assumedBars);
        for (const auto& rawTok : parseFlowTokens(chordFlow)) {
            const std::string trimmed = trim(rawTok);
            if (trimmed.empty()) continue;
            const std::string canonical = mapTitleToCanonicalSection(trimmed);
            SongSection sec;
            sec.name = !canonical.empty() ? canonical : trimmed;
            sec.lengthBars = safeBars;
            sec.orderIndex = static_cast<int>(result.size());
            result.push_back(std::move(sec));
        }
        return result;
    }

    // Extracts ordered section names (without bar numbers) from a Guided Cues
    // arrangement's Track Sections for copying into a Just Click arrangement
    // (automatically excluding Pre Song and Count).
    static std::vector<std::string> extractFlowNamesFromGuidedSections(const std::vector<SongSection>& sections) {
        std::vector<std::string> out;
        out.reserve(sections.size());
        for (const auto& sec : sections) {
            if (sec.isPreSongSection() || sec.isCountSection()) continue;
            const std::string trimmed = trim(sec.name);
            if (!trimmed.empty()) {
                out.push_back(trimmed);
            }
        }
        return out;
    }

    // Suggests an ordered list of canonical Track Sections from a ChordPro document.
    // Uses the {flow: ...} directive if present and valid; otherwise uses the document's section headers in order.
    static std::vector<SongSection> suggestTrackSections(const ChordProDocument& doc) {
        std::vector<std::string> rawTitles;

        if (!doc.flow.empty()) {
            // Tokenize {flow: ...} on whitespace, commas, semicolons, or pipes
            std::vector<std::string> tokens;
            std::string cur;
            for (char c : doc.flow) {
                if (std::isspace(static_cast<unsigned char>(c)) || c == ',' || c == ';' || c == '|') {
                    if (!cur.empty()) {
                        tokens.push_back(std::move(cur));
                        cur.clear();
                    }
                } else {
                    cur.push_back(c);
                }
            }
            if (!cur.empty()) tokens.push_back(std::move(cur));

            auto isDigits = [](const std::string& s) {
                if (s.empty()) return false;
                for (unsigned char c : s) {
                    if (!std::isdigit(c)) return false;
                }
                return true;
            };

            for (size_t i = 0; i < tokens.size(); ++i) {
                std::string tok = tokens[i];
                const std::string low = toLower(tok);
                // Merge two-word prefixes like "Pre" + "Chorus" or "Post" + "Chorus"
                if ((low == "pre" || low == "post") && i + 1 < tokens.size()) {
                    const std::string nextLow = toLower(tokens[i + 1]);
                    if (nextLow.rfind("chorus", 0) == 0 || nextLow.rfind("ch", 0) == 0) {
                        tok += " " + tokens[i + 1];
                        ++i;
                    }
                }
                // Merge trailing standalone number like "Verse" + "1" or "Chorus" + "2"
                if (i + 1 < tokens.size() && isDigits(tokens[i + 1])) {
                    tok += " " + tokens[i + 1];
                    ++i;
                }
                rawTitles.push_back(std::move(tok));
            }
        }

        std::vector<SongSection> result;
        auto appendIfValid = [&](const std::string& title) {
            const std::string canonical = mapTitleToCanonicalSection(title);
            if (canonical.empty()) return;
            SongSection sec;
            sec.name = canonical;
            sec.lengthBars = defaultSuggestedBarsForSection(canonical);
            sec.orderIndex = static_cast<int>(result.size());
            result.push_back(std::move(sec));
        };

        for (const auto& t : rawTitles) {
            appendIfValid(t);
        }

        // Fall back to ordered section headers in the chart body if {flow:} was absent or empty
        if (result.empty()) {
            const auto sections = extractSections(doc);
            for (const auto& sec : sections) {
                appendIfValid(sec.header);
            }
        }

        return result;
    }

    // =========================================================================
    // Chords-Over-Lyrics Detection & Conversion to ChordPro
    // =========================================================================

    struct ConversionResult {
        std::string chordProText;
        bool wasConverted = false;
    };

    // Returns true if `rawToken` is a valid chord symbol (e.g. "G", "Ab/Eb", "F#m7b5",
    // "Csus4", "Dadd9", "G(add9)", "N.C.") while rejecting ordinary English words.
    static bool isValidChordToken(const std::string& rawToken) {
        std::string tok = trim(rawToken);
        if (tok.empty()) return false;

        // Strip optional surrounding parentheses like "(G)" or "(Em7)"
        if (tok.size() >= 3 && tok.front() == '(' && tok.back() == ')') {
            tok = trim(tok.substr(1, tok.size() - 2));
        }
        // Strip optional trailing chart punctuation like "*", ",", ";"
        while (!tok.empty() && (tok.back() == '*' || tok.back() == ',' || tok.back() == ';')) {
            tok.pop_back();
        }
        if (tok.empty()) return false;

        const std::string low = toLower(tok);
        if (low == "n.c." || low == "nc" || low == "tacet") {
            return true;
        }

        // Chord root MUST be uppercase A-G (prevents matching lowercase English words like "a", "am", "add")
        const char root = tok[0];
        if (root < 'A' || root > 'G') {
            return false;
        }

        // Split optional slash bass note (e.g. "Ab/Eb", "D/F#"), preserving "6/9" extensions
        std::string mainPart = tok;
        const size_t slashPos = tok.rfind('/');
        if (slashPos != std::string::npos && slashPos > 0) {
            const std::string afterSlash = tok.substr(slashPos + 1);
            const bool isSixNine = (afterSlash == "9" && slashPos >= 2 && tok[slashPos - 1] == '6');
            if (!isSixNine) {
                if (afterSlash.empty() || afterSlash[0] < 'A' || afterSlash[0] > 'G') {
                    return false;
                }
                size_t bassLen = 1;
                if (bassLen < afterSlash.size() && (afterSlash[bassLen] == '#' || afterSlash[bassLen] == 'b')) {
                    ++bassLen;
                } else if (afterSlash.compare(bassLen, 3, "\xE2\x99\xAF") == 0 ||
                           afterSlash.compare(bassLen, 3, "\xE2\x99\xAD") == 0) {
                    bassLen += 3;
                }
                if (bassLen != afterSlash.size()) {
                    return false;
                }
                mainPart = tok.substr(0, slashPos);
            }
        }

        size_t pos = 1;
        if (pos < mainPart.size() && (mainPart[pos] == '#' || mainPart[pos] == 'b')) {
            ++pos;
        } else if (mainPart.compare(pos, 3, "\xE2\x99\xAF") == 0 ||
                   mainPart.compare(pos, 3, "\xE2\x99\xAD") == 0) {
            pos += 3;
        }

        auto matchPrefix = [&](const char* lit) -> bool {
            const size_t n = std::char_traits<char>::length(lit);
            if (pos + n <= mainPart.size() && mainPart.compare(pos, n, lit) == 0) {
                pos += n;
                return true;
            }
            return false;
        };

        auto isAllowedModifier = [](const std::string& mod) -> bool {
            static const char* kMods[] = {
                "add9", "add11", "add13", "add2", "add4", "add6",
                "sus2", "sus4", "sus",
                "no3", "no5", "omit3", "omit5",
                "b5", "#5", "b9", "#9", "#11", "b13",
                "maj7", "maj9", "maj11", "maj13",
                "2", "4", "5", "6", "7", "9", "11", "13", "6/9"
            };
            for (const char* m : kMods) {
                if (mod == m) return true;
            }
            return false;
        };

        while (pos < mainPart.size()) {
            // Parenthesized alterations like "(add9)", "(b5)", "(#9)", "(no3)"
            if (mainPart[pos] == '(') {
                const size_t closeP = mainPart.find(')', pos + 1);
                if (closeP == std::string::npos || closeP == pos + 1) return false;
                const std::string inner = mainPart.substr(pos + 1, closeP - pos - 1);
                if (!isAllowedModifier(inner)) return false;
                pos = closeP + 1;
                continue;
            }

            if (matchPrefix("maj") || matchPrefix("min") || matchPrefix("dim") ||
                matchPrefix("aug") || matchPrefix("sus") || matchPrefix("add") ||
                matchPrefix("omit3") || matchPrefix("omit5") ||
                matchPrefix("no3") || matchPrefix("no5") ||
                matchPrefix("6/9") ||
                matchPrefix("b13") || matchPrefix("#11") ||
                matchPrefix("b5") || matchPrefix("#5") || matchPrefix("b9") || matchPrefix("#9") ||
                matchPrefix("13") || matchPrefix("11") ||
                matchPrefix("M") || matchPrefix("m") ||
                matchPrefix("+") || matchPrefix("-") ||
                matchPrefix("\xC2\xB0") || matchPrefix("\xCE\x94") || // degree / delta
                matchPrefix("o7")) {
                continue;
            }

            const char c = mainPart[pos];
            if (c == '2' || c == '4' || c == '5' || c == '6' || c == '7' || c == '9') {
                ++pos;
                continue;
            }
            return false;
        }

        return true;
    }

    struct SplitChordToken {
        size_t colOffset = 0; // UTF-8 codepoint offset inside the whitespace-delimited token
        std::string chord;
    };

    static bool isQualifiedChordToken(const std::string& chord) {
        // Any valid chord of length >= 2 carries an accidental, quality, slash bass, or extension
        // (e.g. Am, Bb, F#, C2, Em7, Dsus4, G/B), distinguishing real chords from 1-letter ALL-CAPS letters.
        return chord.size() >= 2;
    }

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
                                          std::string* trailingPunctOut = nullptr) {
        outChords.clear();
        if (leadingPunctOut) leadingPunctOut->clear();
        if (trailingPunctOut) trailingPunctOut->clear();
        if (rawTok.empty()) return false;

        // Never re-parse existing ChordPro bracketed tokens or directives
        if (rawTok.find('[') != std::string::npos || rawTok.find(']') != std::string::npos ||
            rawTok.find('{') != std::string::npos || rawTok.find('}') != std::string::npos) {
            return false;
        }

        auto countCodepoints = [](const std::string& s) -> size_t {
            size_t count = 0;
            for (unsigned char c : s) {
                if ((c & 0xC0) != 0x80) ++count;
            }
            return count;
        };

        // Strip leading barline/repeat wrappers (e.g. "|G", "|:G")
        size_t start = 0;
        while (start < rawTok.size() && (rawTok[start] == '|' || rawTok[start] == ':')) {
            ++start;
        }
        // Strip trailing barline/repeat/comma/period/beat-slash wrappers (e.g. "G|", "G/B:|", "G/", "Dsus4,")
        size_t end = rawTok.size();
        while (end > start && (rawTok[end - 1] == '|' || rawTok[end - 1] == ':' ||
                               rawTok[end - 1] == ',' || rawTok[end - 1] == '.' ||
                               rawTok[end - 1] == '/')) {
            // Keep "N.C." intact if the trailing '.' is part of N.C.
            if (rawTok[end - 1] == '.' && end >= start + 4 &&
                toLower(rawTok.substr(start, end - start)) == "n.c.") {
                break;
            }
            --end;
        }

        if (start >= end) return false;
        std::string core = rawTok.substr(start, end - start);
        size_t leadCols = countCodepoints(rawTok.substr(0, start));
        std::string leadPunct = rawTok.substr(0, start);
        std::string trailPunct = rawTok.substr(end);

        // Fast path: already a single valid chord token
        if (isValidChordToken(core)) {
            outChords.push_back({ leadCols, core });
            if (leadingPunctOut) *leadingPunctOut = leadPunct;
            if (trailingPunctOut) *trailingPunctOut = trailPunct;
            return true;
        }

        // Strip balanced outer parentheses for concatenated/hyphenated passing chords like "(Dsus4D)"
        if (core.size() >= 4 && core.front() == '(' && core.back() == ')') {
            leadPunct.push_back('(');
            trailPunct.insert(trailPunct.begin(), ')');
            ++leadCols;
            core = core.substr(1, core.size() - 2);
            if (isValidChordToken(core)) {
                outChords.push_back({ leadCols, core });
                if (leadingPunctOut) *leadingPunctOut = leadPunct;
                if (trailingPunctOut) *trailingPunctOut = trailPunct;
                return true;
            }
        }

        // Helper: partition an unseparated concatenated chord string like "Dsus4D", "Gsus4G", "C2G/B", "G/BC"
        auto splitConcatenated = [&](const std::string& seg, size_t baseCol,
                                     std::vector<SplitChordToken>& dest) -> bool {
            if (seg.size() < 3 || seg.size() > 24) return false;
            if (seg[0] < 'A' || seg[0] > 'G') return false;

            // Candidate split boundaries: index 0 and any uppercase A..G not immediately following '/' or '('
            std::vector<size_t> cuts;
            cuts.push_back(0);
            for (size_t k = 1; k < seg.size(); ++k) {
                if (seg[k] >= 'A' && seg[k] <= 'G' && seg[k - 1] != '/' && seg[k - 1] != '(') {
                    cuts.push_back(k);
                }
            }
            cuts.push_back(seg.size());
            if (cuts.size() < 3) return false; // Needs at least 2 pieces

            std::vector<std::pair<size_t, std::string>> chosen;
            auto dfs = [&](auto&& self, size_t cutIdx) -> bool {
                const size_t pos = cuts[cutIdx];
                if (pos == seg.size()) {
                    if (chosen.size() < 2) return false;
                    // Safety rule against ALL-CAPS English words (FACE, DEAD, FADE, CAFE, BAD, DAD, etc.):
                    // require at least one piece to be a qualified chord (len >= 2).
                    for (const auto& p : chosen) {
                        if (isQualifiedChordToken(p.second)) return true;
                    }
                    return false;
                }
                if (chosen.size() >= 4) return false;

                // Try longest valid chord prefix first so "Dsus4D" -> "Dsus4" + "D", "G/BbC" -> "G/Bb" + "C"
                for (size_t nextIdx = cuts.size() - 1; nextIdx > cutIdx; --nextIdx) {
                    const size_t nextPos = cuts[nextIdx];
                    const std::string piece = seg.substr(pos, nextPos - pos);
                    if (isValidChordToken(piece)) {
                        chosen.push_back({ pos, piece });
                        if (self(self, nextIdx)) return true;
                        chosen.pop_back();
                    }
                }
                return false;
            };

            if (!dfs(dfs, 0)) return false;
            for (const auto& p : chosen) {
                const size_t relCol = countCodepoints(seg.substr(0, p.first));
                dest.push_back({ baseCol + relCol, p.second });
            }
            return true;
        };

        // 1. Hyphen-joined chords (e.g. "Dsus4-D", "Gsus4-G", "G-C-D", "C-G/B-Am")
        const size_t firstDash = core.find('-');
        if (firstDash != std::string::npos && firstDash > 0 && core.back() != '-') {
            std::vector<SplitChordToken> dashParts;
            bool allValid = true;
            size_t segStart = 0;
            int segCount = 0;
            while (segStart < core.size()) {
                size_t dash = core.find('-', segStart);
                if (dash == std::string::npos) dash = core.size();
                const std::string seg = core.substr(segStart, dash - segStart);
                ++segCount;
                const size_t segCol = leadCols + countCodepoints(core.substr(0, segStart));
                if (seg.empty()) {
                    allValid = false;
                    break;
                }
                if (isValidChordToken(seg)) {
                    dashParts.push_back({ segCol, seg });
                } else if (!splitConcatenated(seg, segCol, dashParts)) {
                    allValid = false;
                    break;
                }
                segStart = (dash < core.size()) ? (dash + 1) : core.size();
            }
            if (allValid && segCount >= 2 && dashParts.size() >= 2) {
                outChords = std::move(dashParts);
                if (leadingPunctOut) *leadingPunctOut = leadPunct;
                if (trailingPunctOut) *trailingPunctOut = trailPunct;
                return true;
            }
        }

        // 2. Unseparated concatenated chords (e.g. "Dsus4D", "Gsus4G", "Em7D", "C2G/B", "G/BC")
        if (splitConcatenated(core, leadCols, outChords)) {
            if (leadingPunctOut) *leadingPunctOut = leadPunct;
            if (trailingPunctOut) *trailingPunctOut = trailPunct;
            return true;
        }

        return false;
    }

    static bool isChordLineSeparatorToken(const std::string& tok) {
        if (tok.empty()) return true;
        if (tok == "|" || tok == "||" || tok == "|:" || tok == ":|" ||
            tok == "/" || tok == "%" || tok == "-" || tok == "--" || tok == "." || tok == ":") {
            return true;
        }
        // Repeat markers like "x2", "2x", "(2x)", "(x4)"
        std::string s = toLower(tok);
        if (s.size() >= 3 && s.front() == '(' && s.back() == ')') {
            s = s.substr(1, s.size() - 2);
        }
        if (s.size() == 2) {
            if ((s[0] == 'x' && std::isdigit(static_cast<unsigned char>(s[1]))) ||
                (std::isdigit(static_cast<unsigned char>(s[0])) && s[1] == 'x')) {
                return true;
            }
        }
        return false;
    }

    // Returns true if a line consists solely of valid chord symbols (including accidentally
    // concatenated chords like "Dsus4D"/"Gsus4G" and optional barlines/repeat markers)
    // with at least one chord symbol.
    static bool isChordOnlyLine(const std::string& rawLine) {
        const std::string trimmed = trim(rawLine);
        if (trimmed.empty()) return false;
        if (trimmed.front() == '{' || trimmed.front() == '#') return false;
        if (trimmed.find('[') != std::string::npos || trimmed.find(']') != std::string::npos) return false;

        int chordCount = 0;
        size_t pos = 0;
        std::vector<SplitChordToken> extracted;
        while (pos < trimmed.size()) {
            while (pos < trimmed.size() && std::isspace(static_cast<unsigned char>(trimmed[pos]))) ++pos;
            if (pos >= trimmed.size()) break;
            size_t end = pos;
            while (end < trimmed.size() && !std::isspace(static_cast<unsigned char>(trimmed[end]))) ++end;
            const std::string tok = trimmed.substr(pos, end - pos);
            if (tryExtractChordsFromToken(tok, extracted)) {
                chordCount += static_cast<int>(extracted.size());
            } else if (!isChordLineSeparatorToken(tok)) {
                return false;
            }
            pos = end;
        }
        return chordCount > 0;
    }

    // Returns true if the content is already in ChordPro format (inline [Chord] markers or ChordPro {directives}
    // without separate chord-only lines above lyrics). Note that bracketed section headers like [Verse 1] or
    // [Chorus] in plain-text chords-over-lyrics sheets are NOT mistaken for inline chords.
    static bool isChordProFormat(const std::string& rawContent) {
        std::string content = rawContent;
        if (content.size() >= 3 &&
            static_cast<unsigned char>(content[0]) == 0xEF &&
            static_cast<unsigned char>(content[1]) == 0xBB &&
            static_cast<unsigned char>(content[2]) == 0xBF) {
            content.erase(0, 3);
        }

        int inlineChordCount = 0;
        int chordProDirectiveCount = 0;
        int chordOnlyLineCount = 0;

        std::istringstream stream(content);
        std::string rawLine;
        while (std::getline(stream, rawLine)) {
            if (!rawLine.empty() && rawLine.back() == '\r') rawLine.pop_back();
            const std::string trimmed = trim(rawLine);
            if (trimmed.empty()) continue;

            if (trimmed.front() == '{' && trimmed.back() == '}' && trimmed.size() >= 3) {
                const std::string inner = trim(trimmed.substr(1, trimmed.size() - 2));
                const size_t sep = inner.find_first_of(": ");
                const std::string name = toLower(trim(sep == std::string::npos ? inner : inner.substr(0, sep)));
                if (name == "title" || name == "t" || name == "subtitle" || name == "st" ||
                    name == "artist" || name == "a" || name == "key" || name == "k" ||
                    name == "tempo" || name == "bpm" || name == "time" || name == "capo" ||
                    name == "flow" || name == "start_of_chorus" || name == "soc" ||
                    name == "end_of_chorus" || name == "eoc" || name == "chorus" ||
                    name == "start_of_verse" || name == "sov" || name == "end_of_verse" || name == "eov" ||
                    name == "start_of_bridge" || name == "sob" || name == "end_of_bridge" || name == "eob" ||
                    name == "start_of_tab" || name == "sot" || name == "end_of_tab" || name == "eot" ||
                    name == "start_of_grid" || name == "sog" || name == "end_of_grid" || name == "eog" ||
                    name == "comment" || name == "c" || name == "comment_italic" || name == "ci" ||
                    name == "comment_bold" || name == "cb" || name == "comment_box" || name == "section") {
                    ++chordProDirectiveCount;
                    continue;
                }
            }

            // Scan for genuine inline [Chord] tags (ignoring section headers like [Verse 1] / [Chorus])
            size_t pos = 0;
            while ((pos = rawLine.find('[', pos)) != std::string::npos) {
                const size_t close = rawLine.find(']', pos + 1);
                if (close == std::string::npos) break;
                const std::string inner = trim(rawLine.substr(pos + 1, close - pos - 1));
                if (isValidChordToken(inner)) {
                    ++inlineChordCount;
                }
                pos = close + 1;
            }

            if (isChordOnlyLine(rawLine)) {
                ++chordOnlyLineCount;
            }
        }

        if (inlineChordCount > 0) {
            return true;
        }
        if (chordProDirectiveCount > 0 && chordOnlyLineCount == 0) {
            return true;
        }
        return false;
    }

    // Converts a plain-text chords-over-lyrics file into clean ChordPro syntax.
    // Extracts plain-text metadata headers (Title, Artist, Key, Tempo/BPM, Time, Capo, Flow) into
    // ChordPro {directives}, normalizes section headers (e.g. [Verse 1] / CHORUS / Bridge:), and
    // merges each chord line inline above its corresponding lyric line at exact column offsets.
    static std::string convertChordsOverLyricsToChordPro(const std::string& rawContent) {
        std::string content = rawContent;
        if (content.size() >= 3 &&
            static_cast<unsigned char>(content[0]) == 0xEF &&
            static_cast<unsigned char>(content[1]) == 0xBB &&
            static_cast<unsigned char>(content[2]) == 0xBF) {
            content.erase(0, 3);
        }

        auto expandTabs = [](const std::string& line) -> std::string {
            if (line.find('\t') == std::string::npos) return line;
            std::string out;
            out.reserve(line.size() + 16);
            size_t col = 0;
            for (unsigned char c : line) {
                if (c == '\t') {
                    const size_t spaces = 4 - (col % 4);
                    out.append(spaces, ' ');
                    col += spaces;
                } else {
                    out.push_back(static_cast<char>(c));
                    if ((c & 0xC0) != 0x80) ++col;
                }
            }
            return out;
        };

        std::vector<std::string> lines;
        {
            std::istringstream stream(content);
            std::string line;
            while (std::getline(stream, line)) {
                if (!line.empty() && line.back() == '\r') line.pop_back();
                lines.push_back(expandTabs(line));
            }
        }

        auto tryParseSectionLine = [](const std::string& rawLine, std::string& headerOut) -> bool {
            const std::string trimmed = trim(rawLine);
            if (trimmed.empty() || trimmed.size() > 48) return false;
            if (isChordOnlyLine(trimmed)) return false;

            // Bracketed section header like "[Verse 1]", "[Chorus]", "[Pre-Chorus]", "[Bridge]"
            if (trimmed.front() == '[' && trimmed.back() == ']' && trimmed.size() >= 3) {
                const std::string inner = trim(trimmed.substr(1, trimmed.size() - 2));
                if (inner.empty() || isValidChordToken(inner)) return false;
                std::string parsed;
                ChordProBlockType bt = ChordProBlockType::Normal;
                if (tryParseBareSectionHeader(inner, parsed, bt)) {
                    headerOut = parsed + ":";
                    return true;
                }
                // Accept short custom bracketed header like "[Guitar Solo]" as a comment/section header
                if (inner.size() <= 36) {
                    headerOut = "{comment: " + inner + "}";
                    return true;
                }
                return false;
            }

            // Bare section header with or without trailing colon (e.g. "Verse 1:", "CHORUS", "Pre-Chorus")
            std::string candidate = trimmed;
            if (!candidate.empty() && candidate.back() == ':') {
                candidate = trim(candidate.substr(0, candidate.size() - 1));
            }
            std::string parsed;
            ChordProBlockType bt = ChordProBlockType::Normal;
            if (tryParseBareSectionHeader(candidate, parsed, bt)) {
                headerOut = parsed + ":";
                return true;
            }
            return false;
        };

        auto isKnownMetaLabel = [](const std::string& labelLower) -> std::string {
            if (labelLower == "title" || labelLower == "song" || labelLower == "song title") return "title";
            if (labelLower == "artist" || labelLower == "author" || labelLower == "by" ||
                labelLower == "writer" || labelLower == "writers" ||
                labelLower == "words and music" || labelLower == "words & music" ||
                labelLower == "words and music by" || labelLower == "words & music by") return "artist";
            if (labelLower == "key" || labelLower == "original key") return "key";
            if (labelLower == "tempo" || labelLower == "bpm") return "tempo";
            if (labelLower == "time" || labelLower == "time signature" || labelLower == "meter") return "time";
            if (labelLower == "capo") return "capo";
            if (labelLower == "flow" || labelLower == "order" || labelLower == "structure") return "flow";
            return {};
        };

        auto tryExtractMetaDirectives = [&](const std::string& rawLine,
                                            std::vector<std::pair<std::string, std::string>>& outPairs) -> bool {
            const std::string trimmed = trim(rawLine);
            if (trimmed.empty()) return false;

            // Already a ChordPro directive line: preserve as-is (handled elsewhere)
            if (trimmed.front() == '{' && trimmed.back() == '}') return false;

            // Bare "Capo 2" / "Capo on 2" / "Capo fret 2" without colon
            {
                const std::string low = toLower(trimmed);
                if (low.rfind("capo ", 0) == 0 && trimmed.find(':') == std::string::npos) {
                    std::string rest = trim(trimmed.substr(5));
                    const std::string restLow = toLower(rest);
                    if (restLow.rfind("on ", 0) == 0) rest = trim(rest.substr(3));
                    else if (restLow.rfind("fret ", 0) == 0) rest = trim(rest.substr(5));
                    if (!rest.empty() && rest.size() <= 16) {
                        outPairs.push_back({ "capo", rest });
                        return true;
                    }
                }
            }

            // Split multi-field metadata lines on '|' or Unicode bullets (e.g. "Key: G | Tempo: 72 | Time: 3/4")
            std::vector<std::string> chunks;
            {
                std::string cur;
                for (size_t i = 0; i < trimmed.size(); ++i) {
                    if (trimmed[i] == '|') {
                        if (!trim(cur).empty()) chunks.push_back(trim(cur));
                        cur.clear();
                    } else if (i + 2 < trimmed.size() &&
                               trimmed.compare(i, 3, "\xE2\x80\xA2") == 0) { // bullet
                        if (!trim(cur).empty()) chunks.push_back(trim(cur));
                        cur.clear();
                        i += 2;
                    } else if (i + 1 < trimmed.size() &&
                               trimmed.compare(i, 2, "\xC2\xB7") == 0) { // middle dot
                        if (!trim(cur).empty()) chunks.push_back(trim(cur));
                        cur.clear();
                        i += 1;
                    } else {
                        cur.push_back(trimmed[i]);
                    }
                }
                if (!trim(cur).empty()) chunks.push_back(trim(cur));
            }

            // Also split chunks on ", " ONLY when the part after the comma starts with a known metadata label
            std::vector<std::string> subChunks;
            for (const auto& chunk : chunks) {
                size_t segStart = 0;
                for (size_t i = 0; i < chunk.size(); ++i) {
                    if (chunk[i] == ',') {
                        const std::string tail = trim(chunk.substr(i + 1));
                        const size_t colon = tail.find(':');
                        if (colon != std::string::npos && !isKnownMetaLabel(toLower(trim(tail.substr(0, colon)))).empty()) {
                            subChunks.push_back(trim(chunk.substr(segStart, i - segStart)));
                            segStart = i + 1;
                        }
                    }
                }
                subChunks.push_back(trim(chunk.substr(segStart)));
            }

            std::vector<std::pair<std::string, std::string>> parsed;
            for (const auto& part : subChunks) {
                const size_t colon = part.find(':');
                if (colon == std::string::npos) {
                    return false;
                }
                const std::string key = isKnownMetaLabel(toLower(trim(part.substr(0, colon))));
                const std::string val = trim(part.substr(colon + 1));
                if (key.empty() || val.empty()) {
                    return false;
                }
                parsed.push_back({ key, val });
            }
            if (parsed.empty()) return false;
            outPairs.insert(outPairs.end(), parsed.begin(), parsed.end());
            return true;
        };

        // Helper: convert UTF-8 codepoint column index into byte offset in `s`
        auto codepointColToByteOffset = [](const std::string& s, size_t targetCol, size_t& totalColsOut) -> size_t {
            return codepointColToByteOffsetHelper(s, targetCol, totalColsOut);
        };
        (void)codepointColToByteOffset;

        auto mergeChordLineOverLyric = [](const std::string& chordLine, const std::string& lyricLine) -> std::string {
            return mergeChordLineOverLyricLine(chordLine, lyricLine);
        };

        auto formatStandaloneChordLine = [](const std::string& chordLine) -> std::string {
            return formatStandaloneChordLineText(chordLine);
        };

        std::vector<std::string> outLines;
        outLines.reserve(lines.size());
        bool hasTitle = false;
        bool hasArtist = false;
        bool inHeaderZone = true;

        auto isBodyTriggerLine = [&](size_t idx) -> bool {
            if (idx >= lines.size()) return true;
            const std::string t = trim(lines[idx]);
            if (t.empty()) return true;
            if (isChordOnlyLine(lines[idx])) return true;
            std::string secHdr;
            if (tryParseSectionLine(lines[idx], secHdr)) return true;
            std::vector<std::pair<std::string, std::string>> metaTmp;
            if (tryExtractMetaDirectives(lines[idx], metaTmp)) return true;
            return false;
        };

        size_t idx = 0;
        while (idx < lines.size()) {
            const std::string& raw = lines[idx];
            const std::string trimmed = trim(raw);

            if (trimmed.empty()) {
                outLines.emplace_back("");
                ++idx;
                continue;
            }

            // Preserve existing ChordPro directives or comment lines
            if (trimmed.front() == '{' && trimmed.back() == '}') {
                const std::string inner = toLower(trim(trimmed.substr(1, trimmed.size() - 2)));
                if (inner.rfind("title:", 0) == 0 || inner.rfind("t:", 0) == 0) hasTitle = true;
                if (inner.rfind("artist:", 0) == 0 || inner.rfind("st:", 0) == 0 || inner.rfind("subtitle:", 0) == 0) hasArtist = true;
                outLines.push_back(trimmed);
                ++idx;
                continue;
            }

            // Labeled metadata lines in header zone (Title:, Artist:, Key:, Tempo:, Time:, Capo:, Flow:)
            if (inHeaderZone) {
                std::vector<std::pair<std::string, std::string>> metaPairs;
                if (tryExtractMetaDirectives(raw, metaPairs)) {
                    for (const auto& [k, v] : metaPairs) {
                        if (k == "title") hasTitle = true;
                        if (k == "artist") hasArtist = true;
                        outLines.push_back("{" + k + ": " + v + "}");
                    }
                    ++idx;
                    continue;
                }
            }

            // Section header lines ([Verse 1], Verse 1:, CHORUS, etc.)
            std::string sectionHdr;
            if (tryParseSectionLine(raw, sectionHdr)) {
                inHeaderZone = false;
                outLines.push_back(sectionHdr);
                ++idx;
                continue;
            }

            // Note / performance cue lines
            if (toLower(trimmed).rfind("note:", 0) == 0) {
                inHeaderZone = false;
                outLines.push_back(trimmed);
                ++idx;
                continue;
            }

            // Unlabeled Title (and optional Artist) at the very top of a plain-text song sheet
            if (inHeaderZone && !hasTitle && !isChordOnlyLine(raw) && trimmed.size() <= 80) {
                // Confirm this is a header block (followed by blank, metadata, section header, or chord line
                // either immediately after line 0 or after line 1 for Title + Artist)
                if (isBodyTriggerLine(idx + 1)) {
                    hasTitle = true;
                    outLines.push_back("{title: " + trimmed + "}");
                    ++idx;
                    continue;
                }
                if (idx + 1 < lines.size()) {
                    const std::string nextTrim = trim(lines[idx + 1]);
                    if (!nextTrim.empty() && nextTrim.size() <= 80 && !isChordOnlyLine(lines[idx + 1]) &&
                        isBodyTriggerLine(idx + 2)) {
                        hasTitle = true;
                        hasArtist = true;
                        outLines.push_back("{title: " + trimmed + "}");
                        outLines.push_back("{artist: " + nextTrim + "}");
                        idx += 2;
                        continue;
                    }
                }
            }

            // Chord line -> merge into the following lyric line if present, else emit inline chords
            if (isChordOnlyLine(raw)) {
                inHeaderZone = false;
                bool mergeWithNext = false;
                if (idx + 1 < lines.size()) {
                    const std::string nextTrim = trim(lines[idx + 1]);
                    std::string nextSec;
                    if (!nextTrim.empty() &&
                        nextTrim.front() != '{' &&
                        nextTrim.front() != '#' &&
                        toLower(nextTrim).rfind("note:", 0) != 0 &&
                        !isChordOnlyLine(lines[idx + 1]) &&
                        !tryParseSectionLine(lines[idx + 1], nextSec)) {
                        mergeWithNext = true;
                    }
                }

                if (mergeWithNext) {
                    outLines.push_back(mergeChordLineOverLyric(raw, lines[idx + 1]));
                    idx += 2;
                } else {
                    outLines.push_back(formatStandaloneChordLine(raw));
                    ++idx;
                }
                continue;
            }

            // Plain lyric line
            inHeaderZone = false;
            outLines.push_back(raw);
            ++idx;
        }

        std::ostringstream oss;
        for (size_t i = 0; i < outLines.size(); ++i) {
            if (i > 0) oss << '\n';
            oss << outLines[i];
        }
        return oss.str();
    }

    // Auto-detects whether `rawContent` is already ChordPro; if not (chords-over-lyrics plain text),
    // converts it into ChordPro syntax before parsing or autofilling song metadata.
    static ConversionResult convertToChordProIfNeeded(const std::string& rawContent) {
        if (isChordProFormat(rawContent)) {
            return { rawContent, false };
        }
        return { convertChordsOverLyricsToChordPro(rawContent), true };
    }

    struct ReconvertResult {
        std::string chordProText;
        int convertedLineCount = 0;
    };

    static size_t codepointColToByteOffsetHelper(const std::string& s, size_t targetCol, size_t& totalColsOut) {
        size_t col = 0;
        size_t i = 0;
        size_t matchByte = std::string::npos;
        while (i < s.size()) {
            if (col == targetCol && matchByte == std::string::npos) {
                matchByte = i;
            }
            unsigned char c = static_cast<unsigned char>(s[i]);
            size_t charLen = 1;
            if ((c & 0xE0) == 0xC0) charLen = 2;
            else if ((c & 0xF0) == 0xE0) charLen = 3;
            else if ((c & 0xF8) == 0xF0) charLen = 4;
            i = std::min(s.size(), i + charLen);
            ++col;
        }
        totalColsOut = col;
        if (col == targetCol && matchByte == std::string::npos) {
            matchByte = s.size();
        }
        return matchByte;
    }

    static std::string expandTabsForAlignment(const std::string& line) {
        if (line.find('\t') == std::string::npos) return line;
        std::string out;
        out.reserve(line.size() + 16);
        size_t col = 0;
        for (unsigned char c : line) {
            if (c == '\t') {
                const size_t spaces = 4 - (col % 4);
                out.append(spaces, ' ');
                col += spaces;
            } else {
                out.push_back(static_cast<char>(c));
                if ((c & 0xC0) != 0x80) ++col;
            }
        }
        return out;
    }

    static std::string mergeChordLineOverLyricLine(const std::string& rawChordLine,
                                                   const std::string& rawLyricLine) {
        const std::string chordLine = expandTabsForAlignment(rawChordLine);
        const std::string lyricLine = expandTabsForAlignment(rawLyricLine);

        struct PositionedChord {
            size_t col = 0;
            std::string chord;
        };
        std::vector<PositionedChord> chords;
        std::vector<SplitChordToken> extracted;
        size_t col = 0;
        size_t i = 0;
        while (i < chordLine.size()) {
            if (std::isspace(static_cast<unsigned char>(chordLine[i]))) {
                ++i;
                ++col;
                continue;
            }
            const size_t startCol = col;
            const size_t startByte = i;
            while (i < chordLine.size() && !std::isspace(static_cast<unsigned char>(chordLine[i]))) {
                unsigned char c = static_cast<unsigned char>(chordLine[i]);
                size_t charLen = 1;
                if ((c & 0xE0) == 0xC0) charLen = 2;
                else if ((c & 0xF0) == 0xE0) charLen = 3;
                else if ((c & 0xF8) == 0xF0) charLen = 4;
                i = std::min(chordLine.size(), i + charLen);
                ++col;
            }
            const std::string tok = chordLine.substr(startByte, i - startByte);
            if (tryExtractChordsFromToken(tok, extracted)) {
                for (const auto& part : extracted) {
                    chords.push_back({ startCol + part.colOffset, part.chord });
                }
            }
        }
        if (chords.empty()) return lyricLine;

        std::string merged = lyricLine;
        std::vector<std::string> trailingChords;
        size_t lyricCols = 0;
        codepointColToByteOffsetHelper(merged, 0, lyricCols);

        std::vector<PositionedChord> inlineChords;
        for (const auto& pc : chords) {
            if (pc.col <= lyricCols) {
                inlineChords.push_back(pc);
            } else {
                trailingChords.push_back(pc.chord);
            }
        }

        // Insert inline chords right-to-left so byte offsets remain exact
        for (auto it = inlineChords.rbegin(); it != inlineChords.rend(); ++it) {
            size_t dummy = 0;
            const size_t bytePos = codepointColToByteOffsetHelper(merged, it->col, dummy);
            if (bytePos != std::string::npos) {
                merged.insert(bytePos, "[" + it->chord + "]");
            }
        }

        for (const auto& tc : trailingChords) {
            if (!merged.empty() && !std::isspace(static_cast<unsigned char>(merged.back()))) {
                merged.push_back(' ');
            }
            merged += "[" + tc + "]";
        }
        return merged;
    }

    static std::string formatStandaloneChordLineText(const std::string& rawChordLine) {
        const std::string chordLine = expandTabsForAlignment(rawChordLine);
        std::string out;
        size_t i = 0;
        bool first = true;
        std::vector<SplitChordToken> extracted;
        std::string leadPunct;
        std::string trailPunct;
        while (i < chordLine.size()) {
            while (i < chordLine.size() && std::isspace(static_cast<unsigned char>(chordLine[i]))) ++i;
            if (i >= chordLine.size()) break;
            size_t end = i;
            while (end < chordLine.size() && !std::isspace(static_cast<unsigned char>(chordLine[end]))) ++end;
            const std::string tok = chordLine.substr(i, end - i);
            if (!first) out.push_back(' ');
            first = false;
            if (tryExtractChordsFromToken(tok, extracted, &leadPunct, &trailPunct)) {
                out += leadPunct;
                for (size_t k = 0; k < extracted.size(); ++k) {
                    if (k > 0) out.push_back(' ');
                    out += "[" + extracted[k].chord + "]";
                }
                out += trailPunct;
            } else {
                out += tok;
            }
            i = end;
        }
        return out;
    }

    // Counts unconverted chords-over-lyrics lines inside a chart (ignoring {sot}/{eot} tab blocks).
    static int countUnconvertedChordLines(const std::string& rawContent) {
        std::string content = rawContent;
        if (content.size() >= 3 &&
            static_cast<unsigned char>(content[0]) == 0xEF &&
            static_cast<unsigned char>(content[1]) == 0xBB &&
            static_cast<unsigned char>(content[2]) == 0xBF) {
            content.erase(0, 3);
        }
        int count = 0;
        bool inTab = false;
        std::istringstream iss(content);
        std::string line;
        while (std::getline(iss, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            const std::string trimmed = trim(line);
            if (trimmed.size() >= 3 && trimmed.front() == '{' && trimmed.back() == '}') {
                const std::string inner = toLower(trim(trimmed.substr(1, trimmed.size() - 2)));
                const size_t sep = inner.find_first_of(": ");
                const std::string name = trim(sep == std::string::npos ? inner : inner.substr(0, sep));
                if (name == "start_of_tab" || name == "sot" ||
                    name == "start_of_grid" || name == "sog") inTab = true;
                else if (name == "end_of_tab" || name == "eot" ||
                         name == "end_of_grid" || name == "eog") inTab = false;
                continue;
            }
            if (!inTab && isChordOnlyLine(line)) {
                ++count;
            }
        }
        return count;
    }

    // Re-converts any remaining unconverted chords-over-lyrics lines inside an already-imported chart
    // (or runs full chords-over-lyrics conversion if the chart is not yet ChordPro).
    // Preserves all existing directives ({title:}, {key:}, {flow:}, etc.), section headers, comments,
    // tab blocks, and already-converted [Chord] lines 1-to-1.
    static ReconvertResult reconvertMissedChordLines(const std::string& rawContent) {
        std::string content = rawContent;
        if (content.size() >= 3 &&
            static_cast<unsigned char>(content[0]) == 0xEF &&
            static_cast<unsigned char>(content[1]) == 0xBB &&
            static_cast<unsigned char>(content[2]) == 0xBF) {
            content.erase(0, 3);
        }
        const bool hadTrailingNewline = (!content.empty() && content.back() == '\n');

        // If the document is not yet ChordPro at all, run full conversion
        if (!isChordProFormat(content)) {
            const int chordLines = countUnconvertedChordLines(content);
            std::string converted = convertChordsOverLyricsToChordPro(content);
            if (hadTrailingNewline && !converted.empty() && converted.back() != '\n') {
                converted.push_back('\n');
            }
            return { std::move(converted), std::max(chordLines, converted != content ? 1 : 0) };
        }

        std::vector<std::string> lines;
        {
            std::istringstream iss(content);
            std::string line;
            while (std::getline(iss, line)) {
                if (!line.empty() && line.back() == '\r') line.pop_back();
                lines.push_back(std::move(line));
            }
        }

        auto isSectionHeaderCandidate = [](const std::string& rawLine) -> bool {
            const std::string t = trim(rawLine);
            if (t.empty() || t.size() > 48) return false;
            if (t.front() == '[' && t.back() == ']' && t.size() >= 3) {
                const std::string inner = trim(t.substr(1, t.size() - 2));
                if (!inner.empty() && !isValidChordToken(inner)) {
                    std::string parsed;
                    ChordProBlockType bt = ChordProBlockType::Normal;
                    if (tryParseBareSectionHeader(inner, parsed, bt)) return true;
                }
            }
            std::string cand = t;
            if (cand.back() == ':') cand = trim(cand.substr(0, cand.size() - 1));
            std::string parsed;
            ChordProBlockType bt = ChordProBlockType::Normal;
            return tryParseBareSectionHeader(cand, parsed, bt);
        };

        std::vector<std::string> outLines;
        outLines.reserve(lines.size());
        bool inTab = false;
        int convertedCount = 0;

        size_t idx = 0;
        while (idx < lines.size()) {
            const std::string& raw = lines[idx];
            const std::string trimmed = trim(raw);

            if (trimmed.size() >= 3 && trimmed.front() == '{' && trimmed.back() == '}') {
                const std::string inner = toLower(trim(trimmed.substr(1, trimmed.size() - 2)));
                const size_t sep = inner.find_first_of(": ");
                const std::string name = trim(sep == std::string::npos ? inner : inner.substr(0, sep));
                if (name == "start_of_tab" || name == "sot" ||
                    name == "start_of_grid" || name == "sog") inTab = true;
                else if (name == "end_of_tab" || name == "eot" ||
                         name == "end_of_grid" || name == "eog") inTab = false;
                outLines.push_back(raw);
                ++idx;
                continue;
            }

            if (!inTab && isChordOnlyLine(raw)) {
                bool mergeWithNext = false;
                if (idx + 1 < lines.size()) {
                    const std::string nextTrim = trim(lines[idx + 1]);
                    if (!nextTrim.empty() &&
                        nextTrim.front() != '{' &&
                        nextTrim.front() != '#' &&
                        nextTrim.find('[') == std::string::npos &&
                        toLower(nextTrim).rfind("note:", 0) != 0 &&
                        !isChordOnlyLine(lines[idx + 1]) &&
                        !isSectionHeaderCandidate(lines[idx + 1])) {
                        mergeWithNext = true;
                    }
                }

                if (mergeWithNext) {
                    outLines.push_back(mergeChordLineOverLyricLine(raw, lines[idx + 1]));
                    idx += 2;
                } else {
                    outLines.push_back(formatStandaloneChordLineText(raw));
                    ++idx;
                }
                ++convertedCount;
                continue;
            }

            outLines.push_back(raw);
            ++idx;
        }

        if (convertedCount == 0) {
            return { rawContent, 0 };
        }

        std::ostringstream oss;
        for (size_t i = 0; i < outLines.size(); ++i) {
            if (i > 0) oss << '\n';
            oss << outLines[i];
        }
        if (hadTrailingNewline) {
            oss << '\n';
        }
        return { oss.str(), convertedCount };
    }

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
    static ParsedInlineLine parseInlineChordLine(const std::string& rawLine) {
        ParsedInlineLine out;
        size_t pos = 0;
        while (pos < rawLine.size()) {
            const size_t openB = rawLine.find('[', pos);
            if (openB == std::string::npos) {
                out.plainLyrics.append(rawLine, pos, rawLine.size() - pos);
                break;
            }
            if (openB > pos) {
                out.plainLyrics.append(rawLine, pos, openB - pos);
            }
            const size_t closeB = rawLine.find(']', openB + 1);
            if (closeB == std::string::npos) {
                out.plainLyrics.append(rawLine, openB, rawLine.size() - openB);
                break;
            }
            std::string chord = trim(rawLine.substr(openB + 1, closeB - openB - 1));
            if (!chord.empty()) {
                out.anchors.push_back({ out.plainLyrics.size(), std::move(chord) });
            }
            pos = closeB + 1;
        }
        return out;
    }

    // Rebuilds a single raw ChordPro lyric/chord line from plain lyrics and chord anchors (lossless).
    static std::string serializeInlineChordLine(const std::string& plainLyrics,
                                                const std::vector<InlineChordAnchor>& anchors) {
        std::vector<InlineChordAnchor> sorted = anchors;
        std::stable_sort(sorted.begin(), sorted.end(), [](const InlineChordAnchor& a, const InlineChordAnchor& b) {
            return a.bytePos < b.bytePos;
        });

        std::string out;
        out.reserve(plainLyrics.size() + sorted.size() * 6);
        size_t cursor = 0;
        for (const auto& anc : sorted) {
            const size_t clamped = std::min(anc.bytePos, plainLyrics.size());
            if (clamped > cursor) {
                out.append(plainLyrics, cursor, clamped - cursor);
                cursor = clamped;
            }
            if (!anc.chord.empty()) {
                out.push_back('[');
                out.append(anc.chord);
                out.push_back(']');
            }
        }
        if (cursor < plainLyrics.size()) {
            out.append(plainLyrics, cursor, plainLyrics.size() - cursor);
        }
        return out;
    }

    // Returns common diatonic + worship/pop colour & slash chords for a given musical key (e.g. "G", "Eb", "Em").
    static std::vector<std::string> getCommonChordsForKey(const std::string& keyName) {
        const std::string trimmed = trim(keyName);
        size_t consumed = 0;
        int rootPc = noteToPitchClass(trimmed, consumed);
        bool isMinor = false;
        if (rootPc < 0) {
            rootPc = 0; // Default to C major
        } else {
            const std::string rest = toLower(trim(trimmed.substr(consumed)));
            isMinor = (!rest.empty() && rest[0] == 'm' && rest.rfind("maj", 0) != 0);
        }

        const bool flats = keyPrefersFlats(trimmed.empty() ? "C" : trimmed);
        auto note = [&](int semitoneOffset) {
            return pitchClassToNoteName(rootPc + semitoneOffset, flats);
        };

        if (isMinor) {
            // Natural minor (relative major is +3 semitones)
            const std::string i   = note(0) + "m";
            const std::string III = note(3);
            const std::string iv  = note(5) + "m";
            const std::string v   = note(7) + "m";
            const std::string VI  = note(8);
            const std::string VII = note(10);
            return {
                i, III, iv, v, VI, VII,
                i + "7",
                note(7) + "7",                  // V7 harmonic minor
                III + "/" + note(7),            // III/5
                VII + "/" + note(2),            // VII/3
                VI + "2",
                VII + "sus4"
            };
        }

        // Major key: I, ii, iii, IV, V, vi + common slash & colour chords
        const std::string I   = note(0);
        const std::string ii  = note(2) + "m";
        const std::string iii = note(4) + "m";
        const std::string IV  = note(5);
        const std::string V   = note(7);
        const std::string vi  = note(9) + "m";
        return {
            I, ii, iii, IV, V, vi,
            I + "/" + note(4),                  // I/3  (e.g. G/B)
            V + "/" + note(11),                 // V/7  (e.g. D/F#)
            IV + "2",                           // IV2  (e.g. C2)
            V + "sus4",                         // Vsus4 (e.g. Dsus4)
            vi + "7",                           // vi7  (e.g. Em7)
            I + "sus4"                          // Isus4 (e.g. Gsus4)
        };
    }

    // =========================================================================
    // Chord Grid / Bar-Line Parsing & Measure Grouping ({sog}/{eog} & Inline)
    // =========================================================================

    static bool isGridBarToken(ChordProGridTokenKind k) {
        return k == ChordProGridTokenKind::BarSingle ||
               k == ChordProGridTokenKind::BarDouble ||
               k == ChordProGridTokenKind::BarRepeatStart ||
               k == ChordProGridTokenKind::BarRepeatEnd ||
               k == ChordProGridTokenKind::BarRepeatBoth;
    }

    static bool isGridRepeatAnnotation(const std::string& tok) {
        if (tok.empty()) return false;
        std::string s = toLower(tok);
        if (s.size() >= 3 && s.front() == '(' && s.back() == ')') {
            s = s.substr(1, s.size() - 2);
        }
        if (s.size() == 2) {
            if ((s[0] == 'x' && std::isdigit(static_cast<unsigned char>(s[1]))) ||
                (std::isdigit(static_cast<unsigned char>(s[0])) && s[1] == 'x')) {
                return true;
            }
            if (std::isdigit(static_cast<unsigned char>(s[0])) && s[1] == '.') {
                return true; // Volta ending marker "1.", "2."
            }
        }
        return false;
    }

    // Extracts an optional human-readable section label from a {start_of_grid: ...} / {sog: ...} value
    // while ignoring pure ChordPro grid dimension specs like "4x4" or "1+4x4+1".
    static std::string extractGridHeaderLabel(const std::string& value) {
        const std::string trimmed = trim(value);
        if (trimmed.empty()) return {};

        // Check explicit label="Intro" or label=Intro
        const std::string low = toLower(trimmed);
        const size_t lblPos = low.find("label=");
        if (lblPos != std::string::npos) {
            std::string rest = trim(trimmed.substr(lblPos + 6));
            if (!rest.empty() && (rest.front() == '"' || rest.front() == '\'')) {
                const char q = rest.front();
                const size_t closeQ = rest.find(q, 1);
                if (closeQ != std::string::npos) {
                    return trim(rest.substr(1, closeQ - 1));
                }
            }
            const size_t sp = rest.find_first_of(" \t");
            return trim(sp == std::string::npos ? rest : rest.substr(0, sp));
        }

        // Strip leading ChordPro grid dimension spec (digits, x, +, :) e.g. "4x4", "1+4x4+1", "4"
        auto isGridSpecToken = [](const std::string& tok) -> bool {
            if (tok.empty()) return false;
            bool hasDigit = false;
            for (unsigned char c : tok) {
                if (std::isdigit(c)) {
                    hasDigit = true;
                } else if (c != 'x' && c != 'X' && c != '+' && c != ':') {
                    return false;
                }
            }
            return hasDigit;
        };

        std::istringstream iss(trimmed);
        std::string tok;
        std::string label;
        bool skippingLeadingSpec = true;
        while (iss >> tok) {
            if (skippingLeadingSpec && isGridSpecToken(tok)) {
                continue;
            }
            skippingLeadingSpec = false;
            if (!label.empty()) label.push_back(' ');
            label += tok;
        }
        return trim(label);
    }

    // Tokenizes either a {start_of_grid}...{end_of_grid} line (strictInline = false)
    // or a standalone inline bar-line chord row like "| [G] [D/F#] | [Em7] [C2] |" (strictInline = true).
    static bool parseGridLineTokens(const std::string& rawLine,
                                    bool strictInline,
                                    std::vector<ChordProGridToken>& outTokens) {
        outTokens.clear();
        int barCount = 0;
        int chordCount = 0;

        size_t i = 0;
        const size_t n = rawLine.size();
        while (i < n) {
            if (std::isspace(static_cast<unsigned char>(rawLine[i]))) {
                ++i;
                continue;
            }

            // Multi-character barlines (longest match first)
            if (i + 2 < n && rawLine.compare(i, 3, ":|:") == 0) {
                outTokens.push_back({ ChordProGridTokenKind::BarRepeatBoth, ":|:" });
                ++barCount;
                i += 3;
                continue;
            }
            if (i + 1 < n && rawLine.compare(i, 2, "||") == 0) {
                outTokens.push_back({ ChordProGridTokenKind::BarDouble, "||" });
                ++barCount;
                i += 2;
                continue;
            }
            if (i + 1 < n && rawLine.compare(i, 2, "|:") == 0) {
                outTokens.push_back({ ChordProGridTokenKind::BarRepeatStart, "|:" });
                ++barCount;
                i += 2;
                continue;
            }
            if (i + 1 < n && rawLine.compare(i, 2, ":|") == 0) {
                outTokens.push_back({ ChordProGridTokenKind::BarRepeatEnd, ":|" });
                ++barCount;
                i += 2;
                continue;
            }
            if (rawLine[i] == '|') {
                outTokens.push_back({ ChordProGridTokenKind::BarSingle, "|" });
                ++barCount;
                ++i;
                continue;
            }

            // Bracketed [Chord]
            if (rawLine[i] == '[') {
                const size_t closeB = rawLine.find(']', i + 1);
                if (closeB == std::string::npos) return false;
                const std::string inner = trim(rawLine.substr(i + 1, closeB - i - 1));
                if (inner.empty()) {
                    i = closeB + 1;
                    continue;
                }
                if (strictInline && !isValidChordToken(inner)) {
                    std::vector<SplitChordToken> split;
                    if (!tryExtractChordsFromToken(inner, split)) {
                        return false;
                    }
                    for (const auto& sp : split) {
                        outTokens.push_back({ ChordProGridTokenKind::Chord, sp.chord });
                        ++chordCount;
                    }
                } else {
                    outTokens.push_back({ ChordProGridTokenKind::Chord, inner });
                    ++chordCount;
                }
                i = closeB + 1;
                continue;
            }

            // Single-character beat/repeat symbols
            if (rawLine[i] == '.' && (i + 1 >= n || std::isspace(static_cast<unsigned char>(rawLine[i + 1])) ||
                                      rawLine[i + 1] == '|' || rawLine[i + 1] == ':' || rawLine[i + 1] == '[')) {
                outTokens.push_back({ ChordProGridTokenKind::BeatDot, "." });
                ++i;
                continue;
            }
            if (rawLine[i] == '/') {
                outTokens.push_back({ ChordProGridTokenKind::BeatSlash, "/" });
                ++i;
                continue;
            }
            if (rawLine[i] == '%') {
                outTokens.push_back({ ChordProGridTokenKind::RepeatBar, "%" });
                ++i;
                continue;
            }
            if (rawLine[i] == '-' && (i + 1 >= n || std::isspace(static_cast<unsigned char>(rawLine[i + 1])) ||
                                      rawLine[i + 1] == '|' || rawLine[i + 1] == ':' || rawLine[i + 1] == '[')) {
                outTokens.push_back({ ChordProGridTokenKind::BeatDot, "." });
                ++i;
                continue;
            }

            // Consume non-whitespace word stopping before barline or bracket
            size_t end = i;
            while (end < n && !std::isspace(static_cast<unsigned char>(rawLine[end])) &&
                   rawLine[end] != '|' && rawLine[end] != '[') {
                // Stop before ":|" or ":|:"
                if (rawLine[end] == ':' && end + 1 < n && rawLine[end + 1] == '|') break;
                ++end;
            }
            if (end == i) {
                // Lone ':' outside barline
                ++i;
                continue;
            }
            const std::string word = rawLine.substr(i, end - i);
            i = end;

            if (isGridRepeatAnnotation(word)) {
                outTokens.push_back({ ChordProGridTokenKind::Annotation, word });
                continue;
            }

            if (strictInline) {
                // Outside {sog}, any bare word that isn't a grid separator or repeat marker means this is a lyric line
                return false;
            }

            // Inside {sog}...{eog}: parse bare chord symbols (including concatenated chords like Dsus4D)
            std::vector<SplitChordToken> split;
            std::string leadP, trailP;
            if (tryExtractChordsFromToken(word, split, &leadP, &trailP)) {
                for (const auto& sp : split) {
                    outTokens.push_back({ ChordProGridTokenKind::Chord, sp.chord });
                    ++chordCount;
                }
                for (char tc : trailP) {
                    if (tc == '/') outTokens.push_back({ ChordProGridTokenKind::BeatSlash, "/" });
                }
            } else {
                outTokens.push_back({ ChordProGridTokenKind::Annotation, word });
            }
        }

        if (strictInline) {
            return barCount >= 1 && chordCount >= 1;
        }
        return barCount >= 1 || chordCount >= 1;
    }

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

    static ParsedGridRow groupGridTokensIntoMeasures(const std::vector<ChordProGridToken>& tokens) {
        ParsedGridRow row;
        ParsedGridBar current;
        bool hasOpenBar = false;

        for (const auto& tok : tokens) {
            if (isGridBarToken(tok.kind)) {
                if (hasOpenBar && !current.beats.empty()) {
                    current.rightBar = tok.kind;
                    current.hasRightBar = true;
                    row.bars.push_back(std::move(current));
                    current = ParsedGridBar{};
                    // Opening bar of next measure shares this boundary (unless it's purely a closing bar)
                    current.leftBar = (tok.kind == ChordProGridTokenKind::BarRepeatEnd)
                        ? ChordProGridTokenKind::BarSingle
                        : tok.kind;
                    current.hasLeftBar = true;
                    hasOpenBar = true;
                } else if (!row.bars.empty() && !hasOpenBar) {
                    current.leftBar = tok.kind;
                    current.hasLeftBar = true;
                    hasOpenBar = true;
                } else {
                    // Leading barline or double barline before any beats
                    current.leftBar = tok.kind;
                    current.hasLeftBar = true;
                    hasOpenBar = true;
                }
            } else if (tok.kind == ChordProGridTokenKind::Annotation) {
                if (hasOpenBar && current.beats.empty() && !row.bars.empty()) {
                    row.trailingAnnotations.push_back(tok.text);
                } else {
                    current.beats.push_back(tok);
                    hasOpenBar = true;
                }
            } else {
                current.beats.push_back(tok);
                hasOpenBar = true;
            }
        }

        if (hasOpenBar && !current.beats.empty()) {
            row.bars.push_back(std::move(current));
        }

        return row;
    }
};

} // namespace tracks
