#pragma once

#include "../Models/ChordProParser.h"
#include <juce_core/juce_core.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <iomanip>
#include <sstream>
#include <string>
#include <vector>

namespace tracks {

struct ChordProPrintOptions {
    ChordProDocument document;
    std::string fallbackTitle;
    std::string fallbackArtist;
    std::string baseKey;
    std::string displayedKey;
    std::string fallbackTempo;
    std::string fallbackTimeSig;
    int transposeSemitones = 0;
    bool preferFlats = false;
    float viewerFontSizePt = 15.0f;
    bool viewerTwoColumns = false;
    bool userExplicitColumnChoice = false;
};

class ChordProPrintExporter {
public:
    // A4 Portrait (210mm x 297mm = 595.28pt x 841.89pt) with 12mm top/bottom & 14mm left/right margins:
    // Printable body height after the song header (~56pt) is ~716pt.
    static constexpr float kA4SinglePageBodyLimitPt = 708.0f;

    static float viewerFontToPrintFontPt(float viewerFontSizePt) {
        return std::clamp(viewerFontSizePt * 0.70f, 8.5f, 14.0f);
    }

    struct PrintSectionGroup {
        std::vector<const ChordProLine*> lines;
    };

    static std::vector<PrintSectionGroup> buildSectionGroups(const ChordProDocument& doc) {
        std::vector<PrintSectionGroup> groups;
        PrintSectionGroup current;
        for (const auto& line : doc.lines) {
            if (line.kind == ChordProLineKind::SectionHeader && !current.lines.empty()) {
                while (!current.lines.empty() && current.lines.back()->kind == ChordProLineKind::Blank) {
                    current.lines.pop_back();
                }
                if (!current.lines.empty()) {
                    groups.push_back(std::move(current));
                }
                current = PrintSectionGroup{};
            }
            if (current.lines.empty() && line.kind == ChordProLineKind::Blank) {
                continue;
            }
            current.lines.push_back(&line);
        }
        while (!current.lines.empty() && current.lines.back()->kind == ChordProLineKind::Blank) {
            current.lines.pop_back();
        }
        if (!current.lines.empty()) {
            groups.push_back(std::move(current));
        }
        return groups;
    }

    // Estimates the vertical height (in typographic points) required to render `doc`
    // in a single column on an A4 portrait page at `printFontPt`.
    static float estimateSingleColumnHeightPt(const ChordProDocument& doc, float printFontPt) {
        const float pt = std::clamp(printFontPt, 8.0f, 16.0f);
        const auto groups = buildSectionGroups(doc);
        if (groups.empty()) return 0.0f;

        // Printable single-column width is ~516pt; average char advance is ~0.50 * pt
        const float charsPerLine = std::max(40.0f, 500.0f / (pt * 0.50f));
        float totalPt = 0.0f;

        for (size_t gi = 0; gi < groups.size(); ++gi) {
            const auto& grp = groups[gi];
            for (const auto* line : grp.lines) {
                switch (line->kind) {
                    case ChordProLineKind::Blank:
                        totalPt += pt * 0.65f;
                        break;
                    case ChordProLineKind::SectionHeader:
                        totalPt += pt * 1.95f + 4.0f;
                        break;
                    case ChordProLineKind::Comment:
                        totalPt += pt * 1.25f + 3.5f;
                        break;
                    case ChordProLineKind::TabLine:
                        totalPt += pt * 1.15f;
                        break;
                    case ChordProLineKind::ChordGrid:
                        totalPt += pt * 2.30f + 5.0f;
                        break;
                    case ChordProLineKind::LyricWithChords: {
                        const bool hasChords = line->hasAnyChord();
                        const bool hasLyrics = line->hasAnyLyric();
                        size_t charCount = 0;
                        for (const auto& seg : line->segments) {
                            charCount += std::max(seg.lyric.size(), seg.chord.empty() ? 0 : seg.chord.size() + 2);
                        }
                        const float wrappedRows = std::max(1.0f, std::ceil(static_cast<float>(charCount) / charsPerLine));
                        if (hasChords && hasLyrics) {
                            totalPt += wrappedRows * (pt * 2.48f + 4.5f);
                        } else if (hasChords) {
                            totalPt += wrappedRows * (pt * 1.45f + 4.0f);
                        } else {
                            totalPt += wrappedRows * (pt * 1.35f + 3.5f);
                        }
                        break;
                    }
                }
            }
            if (gi + 1 < groups.size()) {
                totalPt += pt * 1.05f; // Section bottom spacing
            }
        }
        return totalPt;
    }

    static bool shouldDefaultToTwoColumns(const ChordProDocument& doc, float printFontPt) {
        return estimateSingleColumnHeightPt(doc, printFontPt) > kA4SinglePageBodyLimitPt;
    }

    static bool resolveUseTwoColumns(const ChordProPrintOptions& opts) {
        if (opts.userExplicitColumnChoice) {
            return opts.viewerTwoColumns;
        }
        if (opts.viewerTwoColumns) {
            return true;
        }
        return shouldDefaultToTwoColumns(opts.document, viewerFontToPrintFontPt(opts.viewerFontSizePt));
    }

    static std::string htmlEscape(const std::string& s) {
        std::string out;
        out.reserve(s.size() + 16);
        for (char c : s) {
            switch (c) {
                case '&':  out += "&amp;";  break;
                case '<':  out += "&lt;";   break;
                case '>':  out += "&gt;";   break;
                case '"':  out += "&quot;"; break;
                case '\'': out += "&#39;";  break;
                default:   out.push_back(c); break;
            }
        }
        return out;
    }

    static std::string sanitizeFilename(const std::string& raw) {
        std::string out;
        for (unsigned char c : raw) {
            if (std::isalnum(c) || c == '-' || c == '_') {
                out.push_back(static_cast<char>(c));
            } else if (std::isspace(c)) {
                if (!out.empty() && out.back() != '_') out.push_back('_');
            }
        }
        while (!out.empty() && out.back() == '_') out.pop_back();
        if (out.empty()) out = "Chord_Sheet";
        if (out.size() > 60) out.resize(60);
        return out;
    }

    static std::string generatePrintableHtml(const ChordProPrintOptions& opts, bool* usedTwoColumnsOut = nullptr) {
        const float printFontPt = viewerFontToPrintFontPt(opts.viewerFontSizePt);
        const bool useTwoCols = resolveUseTwoColumns(opts);
        const bool autoSelectedTwoCols = (!opts.userExplicitColumnChoice && !opts.viewerTwoColumns && useTwoCols);
        if (usedTwoColumnsOut) *usedTwoColumnsOut = useTwoCols;

        const std::string title = !opts.document.title.empty()
            ? opts.document.title
            : (!opts.fallbackTitle.empty() ? opts.fallbackTitle : "Chord Sheet");
        const std::string artist = !opts.document.artist.empty() ? opts.document.artist : opts.fallbackArtist;
        const std::string dispKey = !opts.displayedKey.empty()
            ? opts.displayedKey
            : (!opts.document.key.empty() ? opts.document.key : opts.baseKey);
        const std::string tempoStr = !opts.document.tempo.empty() ? opts.document.tempo : opts.fallbackTempo;
        const std::string timeStr = !opts.document.timeSignature.empty() ? opts.document.timeSignature : opts.fallbackTimeSig;
        const std::string capoStr = opts.document.capo;

        const auto groups = buildSectionGroups(opts.document);

        auto sectionKindClass = [](const std::string& header, ChordProBlockType bt) -> std::string {
            const std::string low = ChordProParser::toLower(header);
            if (bt == ChordProBlockType::Chorus || low.find("chorus") != std::string::npos) return "chorus";
            if (bt == ChordProBlockType::Bridge || low.find("bridge") != std::string::npos) return "bridge";
            if (bt == ChordProBlockType::Verse || low.find("verse") != std::string::npos) return "verse";
            if (low.find("intro") != std::string::npos || low.find("outro") != std::string::npos ||
                low.find("ending") != std::string::npos || low.find("interlude") != std::string::npos ||
                low.find("instrumental") != std::string::npos || low.find("tag") != std::string::npos ||
                low.find("turnaround") != std::string::npos) {
                return "accent";
            }
            return "neutral";
        };

        std::ostringstream sectionsHtml;
        for (const auto& grp : groups) {
            ChordProBlockType secBlock = ChordProBlockType::Normal;
            for (const auto* ln : grp.lines) {
                if (ln->kind == ChordProLineKind::SectionHeader) {
                    const std::string low = ChordProParser::toLower(ln->text);
                    if (low.find("chorus") != std::string::npos) secBlock = ChordProBlockType::Chorus;
                    else if (low.find("bridge") != std::string::npos) secBlock = ChordProBlockType::Bridge;
                }
                if (ln->blockType == ChordProBlockType::Chorus || ln->blockType == ChordProBlockType::Bridge) {
                    secBlock = ln->blockType;
                }
            }
            const bool indentBlock = (secBlock == ChordProBlockType::Chorus || secBlock == ChordProBlockType::Bridge);
            const std::string indentCls = (secBlock == ChordProBlockType::Chorus)
                ? " indent-chorus"
                : ((secBlock == ChordProBlockType::Bridge) ? " indent-bridge" : "");

            int sectionMaxGridBars = 0;
            for (const auto* ln : grp.lines) {
                if (ln->kind == ChordProLineKind::ChordGrid) {
                    const auto pg = ChordProParser::groupGridTokensIntoMeasures(ln->gridTokens);
                    sectionMaxGridBars = std::max(sectionMaxGridBars, static_cast<int>(pg.bars.size()));
                }
            }
            if (sectionMaxGridBars <= 0) sectionMaxGridBars = 4;

            sectionsHtml << "<section class=\"cp-section\">\n";
            bool bodyOpened = false;
            auto ensureBodyOpen = [&]() {
                if (!bodyOpened) {
                    sectionsHtml << "  <div class=\"cp-body" << (indentBlock ? indentCls : "") << "\">\n";
                    bodyOpened = true;
                }
            };

            for (const auto* ln : grp.lines) {
                switch (ln->kind) {
                    case ChordProLineKind::SectionHeader: {
                        if (bodyOpened) {
                            sectionsHtml << "  </div>\n";
                            bodyOpened = false;
                        }
                        const std::string cls = sectionKindClass(ln->text, ln->blockType);
                        sectionsHtml << "  <div class=\"cp-hdr hdr-" << cls << "\">"
                                     << htmlEscape(ln->text) << "</div>\n";
                        break;
                    }
                    case ChordProLineKind::Blank: {
                        ensureBodyOpen();
                        sectionsHtml << "    <div class=\"cp-blank\"></div>\n";
                        break;
                    }
                    case ChordProLineKind::Comment: {
                        ensureBodyOpen();
                        sectionsHtml << "    <div class=\"cp-comment\">" << htmlEscape(ln->text) << "</div>\n";
                        break;
                    }
                    case ChordProLineKind::TabLine: {
                        ensureBodyOpen();
                        sectionsHtml << "    <div class=\"cp-tab\">" << htmlEscape(ln->text) << "</div>\n";
                        break;
                    }
                    case ChordProLineKind::ChordGrid: {
                        ensureBodyOpen();
                        const auto pg = ChordProParser::groupGridTokensIntoMeasures(ln->gridTokens);
                        if (pg.bars.empty()) break;
                        const int cols = std::max(sectionMaxGridBars, static_cast<int>(pg.bars.size()));
                        sectionsHtml << "    <div class=\"cp-grid-row\"><div class=\"cp-grid-bars\" style=\"grid-template-columns:repeat("
                                     << cols << ",minmax(0,1fr));\">";
                        for (size_t bi = 0; bi < pg.bars.size(); ++bi) {
                            const auto& bar = pg.bars[bi];
                            std::string barCls = "cp-grid-bar";
                            if (bi == 0) {
                                if (bar.leftBar == ChordProGridTokenKind::BarDouble) barCls += " left-double";
                                else if (bar.leftBar == ChordProGridTokenKind::BarRepeatStart ||
                                         bar.leftBar == ChordProGridTokenKind::BarRepeatBoth) barCls += " left-repeat";
                            }
                            if (bar.rightBar == ChordProGridTokenKind::BarDouble) barCls += " right-double";
                            else if (bar.rightBar == ChordProGridTokenKind::BarRepeatEnd ||
                                     bar.rightBar == ChordProGridTokenKind::BarRepeatBoth) barCls += " right-repeat";
                            if (bi + 1 < pg.bars.size() &&
                                (pg.bars[bi + 1].leftBar == ChordProGridTokenKind::BarRepeatStart ||
                                 pg.bars[bi + 1].leftBar == ChordProGridTokenKind::BarRepeatBoth)) {
                                barCls += " right-repeat";
                            }
                            sectionsHtml << "<div class=\"" << barCls << "\">";
                            for (const auto& bt : bar.beats) {
                                if (bt.kind == ChordProGridTokenKind::Chord) {
                                    const std::string tr = (opts.transposeSemitones != 0)
                                        ? ChordProParser::transposeChord(bt.text, opts.transposeSemitones, opts.preferFlats)
                                        : bt.text;
                                    sectionsHtml << "<span class=\"cp-gb chord\">" << htmlEscape(tr) << "</span>";
                                } else if (bt.kind == ChordProGridTokenKind::BeatSlash) {
                                    sectionsHtml << "<span class=\"cp-gb slash\">/</span>";
                                } else if (bt.kind == ChordProGridTokenKind::BeatDot) {
                                    sectionsHtml << "<span class=\"cp-gb dot\">&bull;</span>";
                                } else if (bt.kind == ChordProGridTokenKind::RepeatBar) {
                                    sectionsHtml << "<span class=\"cp-gb rbar\">%</span>";
                                } else {
                                    sectionsHtml << "<span class=\"cp-gb note\">" << htmlEscape(bt.text) << "</span>";
                                }
                            }
                            sectionsHtml << "</div>";
                        }
                        sectionsHtml << "</div>";
                        if (!pg.trailingAnnotations.empty()) {
                            sectionsHtml << "<span class=\"cp-grid-note\">";
                            for (size_t ni = 0; ni < pg.trailingAnnotations.size(); ++ni) {
                                if (ni > 0) sectionsHtml << " ";
                                sectionsHtml << htmlEscape(pg.trailingAnnotations[ni]);
                            }
                            sectionsHtml << "</span>";
                        }
                        sectionsHtml << "</div>\n";
                        break;
                    }
                    case ChordProLineKind::LyricWithChords: {
                        ensureBodyOpen();
                        const bool hasChords = ln->hasAnyChord();
                        const bool hasLyrics = ln->hasAnyLyric();
                        sectionsHtml << "    <div class=\"cp-line"
                                     << (hasChords && !hasLyrics ? " chord-only" : "") << "\">";
                        for (const auto& seg : ln->segments) {
                            const std::string ch = seg.chord.empty()
                                ? std::string{}
                                : ((opts.transposeSemitones != 0)
                                       ? ChordProParser::transposeChord(seg.chord, opts.transposeSemitones, opts.preferFlats)
                                       : seg.chord);
                            sectionsHtml << "<span class=\"cp-seg\">";
                            if (hasChords) {
                                sectionsHtml << "<span class=\"cp-chord\">"
                                             << (ch.empty() ? "&nbsp;" : htmlEscape(ch))
                                             << "</span>";
                            }
                            if (hasLyrics) {
                                sectionsHtml << "<span class=\"cp-lyric\">"
                                             << (seg.lyric.empty() ? "&nbsp;" : htmlEscape(seg.lyric))
                                             << "</span>";
                            }
                            sectionsHtml << "</span>";
                        }
                        sectionsHtml << "</div>\n";
                        break;
                    }
                }
            }
            if (bodyOpened) {
                sectionsHtml << "  </div>\n";
            }
            sectionsHtml << "</section>\n";
        }

        // Metadata badges for print header
        std::ostringstream metaHtml;
        if (!dispKey.empty()) {
            std::string keyTxt = "Key: " + dispKey;
            if (opts.transposeSemitones != 0 && !opts.baseKey.empty() && opts.baseKey != dispKey) {
                keyTxt += " (orig. " + opts.baseKey + ")";
            }
            metaHtml << "<span class=\"meta-pill meta-key\">" << htmlEscape(keyTxt) << "</span>";
        }
        if (!tempoStr.empty()) {
            std::string t = tempoStr;
            if (ChordProParser::toLower(t).find("bpm") == std::string::npos) t += " BPM";
            metaHtml << "<span class=\"meta-pill\">" << htmlEscape(t) << "</span>";
        }
        if (!timeStr.empty()) {
            metaHtml << "<span class=\"meta-pill\">" << htmlEscape(timeStr) << "</span>";
        }
        if (!capoStr.empty()) {
            metaHtml << "<span class=\"meta-pill meta-capo\">Capo " << htmlEscape(capoStr) << "</span>";
        }

        std::ostringstream html;
        html << std::fixed << std::setprecision(2);
        html << "<!DOCTYPE html>\n<html lang=\"en\">\n<head>\n<meta charset=\"utf-8\">\n"
             << "<title>" << htmlEscape(title) << " - Printable Chord Sheet</title>\n"
             << "<style>\n"
             << "  @page { size: A4 portrait; margin: 12mm 14mm; }\n"
             << "  * { box-sizing: border-box; margin: 0; padding: 0; }\n"
             << "  :root {\n"
             << "    --pt: " << printFontPt << "pt;\n"
             << "    --chord-pt: " << (printFontPt * 0.96f) << "pt;\n"
             << "    --hdr-pt: " << std::max(8.0f, printFontPt * 0.80f) << "pt;\n"
             << "  }\n"
             << "  body {\n"
             << "    font-family: -apple-system, BlinkMacSystemFont, 'SF Pro Text', 'Helvetica Neue', Arial, sans-serif;\n"
             << "    background: #1c202b; color: #111827;\n"
             << "    padding: 64px 20px 36px;\n"
             << "    -webkit-print-color-adjust: exact; print-color-adjust: exact;\n"
             << "  }\n"
             << "  .toolbar {\n"
             << "    position: fixed; top: 0; left: 0; right: 0; z-index: 20;\n"
             << "    height: 50px; background: #131620; border-bottom: 1px solid #2b3142;\n"
             << "    display: flex; align-items: center; justify-content: space-between;\n"
             << "    padding: 0 18px; gap: 10px; color: #e2e8f0; font-size: 13px;\n"
             << "  }\n"
             << "  .tb-group { display: flex; align-items: center; gap: 6px; }\n"
             << "  .tb-title { font-weight: 700; color: #f8fafc; margin-right: 6px; }\n"
             << "  .tb-btn {\n"
             << "    background: #232838; color: #e2e8f0; border: 1px solid #353d54;\n"
             << "    border-radius: 6px; padding: 5px 11px; font-size: 12.5px; font-weight: 600;\n"
             << "    cursor: pointer;\n"
             << "  }\n"
             << "  .tb-btn:hover { border-color: #60a5fa; }\n"
             << "  .tb-btn.active { background: #2563eb; border-color: #3b82f6; color: #ffffff; }\n"
             << "  .tb-btn.primary { background: #10b981; border-color: #34d399; color: #052e16; font-weight: 800; }\n"
             << "  .tb-btn.primary:hover { background: #34d399; }\n"
             << "  .page-badge {\n"
             << "    padding: 4px 10px; border-radius: 999px; font-size: 11.5px; font-weight: 700;\n"
             << "    background: rgba(16, 185, 129, 0.16); border: 1px solid rgba(16, 185, 129, 0.55); color: #6ee7b7;\n"
             << "  }\n"
             << "  .page-badge.multi {\n"
             << "    background: rgba(245, 158, 11, 0.18); border-color: rgba(245, 158, 11, 0.60); color: #fcd34d;\n"
             << "  }\n"
             << "  .auto-hint { font-size: 11.5px; color: #94a3b8; }\n"
             << "  /* A4 Portrait Sheet (210mm x 297mm) */\n"
             << "  .sheet {\n"
             << "    width: 210mm; min-height: 297mm;\n"
             << "    margin: 0 auto; background: #ffffff;\n"
             << "    padding: 12mm 14mm;\n"
             << "    box-shadow: 0 18px 50px rgba(0, 0, 0, 0.55);\n"
             << "    border-radius: 2px;\n"
             << "    position: relative;\n"
             << "  }\n"
             << "  .page-break-guide {\n"
             << "    display: none; position: absolute; left: 0; right: 0; top: 297mm;\n"
             << "    border-top: 1.5px dashed rgba(239, 68, 68, 0.45); pointer-events: none;\n"
             << "  }\n"
             << "  .page-break-guide span {\n"
             << "    position: absolute; right: 8px; top: -16px; font-size: 9.5px; font-weight: 700;\n"
             << "    color: #ef4444; background: #fff; padding: 0 5px;\n"
             << "  }\n"
             << "  .sheet-header {\n"
             << "    display: flex; align-items: flex-start; justify-content: space-between; gap: 12px;\n"
             << "    padding-bottom: 8pt; margin-bottom: 11pt;\n"
             << "    border-bottom: 1.5pt solid #1e293b;\n"
             << "  }\n"
             << "  .song-title { font-size: 18pt; font-weight: 800; color: #0f172a; line-height: 1.15; }\n"
             << "  .song-artist { font-size: 10pt; font-weight: 500; color: #475569; margin-top: 2pt; }\n"
             << "  .meta-pills { display: flex; flex-wrap: wrap; justify-content: flex-end; gap: 5pt; flex-shrink: 0; }\n"
             << "  .meta-pill {\n"
             << "    font-size: 9pt; font-weight: 700; padding: 2.5pt 7pt; border-radius: 4pt;\n"
             << "    background: #f1f5f9; border: 0.75pt solid #cbd5e1; color: #334155; white-space: nowrap;\n"
             << "  }\n"
             << "  .meta-key { background: #eff6ff; border-color: #93c5fd; color: #1d4ed8; }\n"
             << "  .meta-capo { background: #fffbeb; border-color: #fcd34d; color: #b45309; }\n"
             << "  .chart-body.cols-1 { display: block; }\n"
             << "  .chart-body.cols-2 {\n"
             << "    display: grid; grid-template-columns: minmax(0, 1fr) minmax(0, 1fr);\n"
             << "    column-gap: 10mm; align-items: start;\n"
             << "  }\n"
             << "  .col-right { border-left: 0.75pt solid #e2e8f0; padding-left: 6mm; margin-left: -4mm; }\n"
             << "  .cp-section { break-inside: avoid; page-break-inside: avoid; margin-bottom: calc(var(--pt) * 0.95); }\n"
             << "  .cp-section:last-child { margin-bottom: 0; }\n"
             << "  .cp-hdr {\n"
             << "    display: inline-block; font-size: var(--hdr-pt); font-weight: 800;\n"
             << "    text-transform: uppercase; letter-spacing: 0.04em;\n"
             << "    padding: 1.8pt 6.5pt; border-radius: 3.5pt; margin-bottom: 4.5pt;\n"
             << "  }\n"
             << "  .hdr-verse { background: #eff6ff; border: 0.75pt solid #bfdbfe; color: #1d4ed8; }\n"
             << "  .hdr-chorus { background: #f5f3ff; border: 0.75pt solid #ddd6fe; color: #6d28d9; }\n"
             << "  .hdr-bridge { background: #fffbeb; border: 0.75pt solid #fde68a; color: #b45309; }\n"
             << "  .hdr-accent { background: #ecfdf5; border: 0.75pt solid #a7f3d0; color: #047857; }\n"
             << "  .hdr-neutral { background: #f1f5f9; border: 0.75pt solid #cbd5e1; color: #334155; }\n"
             << "  .cp-body.indent-chorus { border-left: 2.2pt solid #8b5cf6; padding-left: 7pt; }\n"
             << "  .cp-body.indent-bridge { border-left: 2.2pt solid #f59e0b; padding-left: 7pt; }\n"
             << "  .cp-line {\n"
             << "    display: flex; flex-wrap: wrap; align-items: flex-end;\n"
             << "    margin-bottom: 3.5pt; line-height: 1.18;\n"
             << "  }\n"
             << "  .cp-line.chord-only { column-gap: 7pt; }\n"
             << "  .cp-seg { display: inline-flex; flex-direction: column; align-items: flex-start; white-space: pre; }\n"
             << "  .cp-chord {\n"
             << "    font-size: var(--chord-pt); font-weight: 800; color: #1d4ed8;\n"
             << "    line-height: 1.08; padding-right: 4pt; min-height: 1.08em;\n"
             << "  }\n"
             << "  .cp-lyric {\n"
             << "    font-size: var(--pt); font-weight: 400; color: #111827;\n"
             << "    line-height: 1.22; white-space: pre-wrap;\n"
             << "  }\n"
             << "  .cp-comment { font-size: calc(var(--pt) * 0.88); font-style: italic; color: #475569; margin: 2pt 0 4pt; }\n"
             << "  .cp-tab {\n"
             << "    font-family: ui-monospace, SFMono-Regular, Menlo, monospace;\n"
             << "    font-size: calc(var(--pt) * 0.80); color: #1e3a8a; background: #f8fafc;\n"
             << "    padding: 1pt 4pt; white-space: pre;\n"
             << "  }\n"
             << "  .cp-blank { height: calc(var(--pt) * 0.55); }\n"
             << "  .cp-grid-row { display: flex; align-items: stretch; margin-bottom: 4pt; }\n"
             << "  .cp-grid-bars {\n"
             << "    display: grid; flex: 1 1 auto; background: #f8fafc;\n"
             << "    border-top: 0.75pt solid #cbd5e1; border-bottom: 0.75pt solid #cbd5e1;\n"
             << "    border-radius: 2.5pt; overflow: hidden;\n"
             << "  }\n"
             << "  .cp-grid-bar {\n"
             << "    display: flex; align-items: center; padding: 2.5pt 5pt; min-height: 17pt;\n"
             << "    border-right: 1.25pt solid #334155; position: relative; gap: 3pt;\n"
             << "  }\n"
             << "  .cp-grid-bar:first-child { border-left: 1.25pt solid #334155; }\n"
             << "  .cp-grid-bar.left-double { border-left: 3pt double #0f172a; }\n"
             << "  .cp-grid-bar.right-double { border-right: 3pt double #0f172a; }\n"
             << "  .cp-grid-bar.left-repeat { border-left: 2.4pt solid #0f172a; padding-left: 8pt; }\n"
             << "  .cp-grid-bar.left-repeat::before {\n"
             << "    content: ':'; position: absolute; left: 2pt; top: 50%; transform: translateY(-54%);\n"
             << "    color: #0f172a; font-weight: 900; font-size: var(--chord-pt);\n"
             << "  }\n"
             << "  .cp-grid-bar.right-repeat { border-right: 2.4pt solid #0f172a; padding-right: 8pt; }\n"
             << "  .cp-grid-bar.right-repeat::after {\n"
             << "    content: ':'; position: absolute; right: 2pt; top: 50%; transform: translateY(-54%);\n"
             << "    color: #0f172a; font-weight: 900; font-size: var(--chord-pt);\n"
             << "  }\n"
             << "  .cp-gb { flex: 1 1 0; font-size: var(--chord-pt); font-weight: 800; line-height: 1.1; white-space: nowrap; }\n"
             << "  .cp-gb.chord { color: #1d4ed8; }\n"
             << "  .cp-gb.slash, .cp-gb.dot { color: #64748b; font-weight: 600; }\n"
             << "  .cp-gb.rbar { color: #334155; text-align: center; }\n"
             << "  .cp-gb.note { color: #b45309; font-size: calc(var(--chord-pt) * 0.82); }\n"
             << "  .cp-grid-note {\n"
             << "    align-self: center; margin-left: 5pt; padding: 1.5pt 5pt; border-radius: 3pt;\n"
             << "    background: #fffbeb; border: 0.75pt solid #fcd34d; color: #b45309;\n"
             << "    font-size: calc(var(--chord-pt) * 0.76); font-weight: 800; white-space: nowrap;\n"
             << "  }\n"
             << "  @media print {\n"
             << "    body { background: #ffffff; padding: 0; }\n"
             << "    .toolbar, .page-break-guide { display: none !important; }\n"
             << "    .sheet { width: auto; min-height: auto; margin: 0; padding: 0; box-shadow: none; border-radius: 0; }\n"
             << "  }\n"
             << "</style>\n"
             << "</head>\n"
             << "<body data-initial-cols=\"" << (useTwoCols ? "2" : "1") << "\" data-auto-two-cols=\""
             << (autoSelectedTwoCols ? "1" : "0") << "\">\n"
             << "<div class=\"toolbar\">\n"
             << "  <div class=\"tb-group\">\n"
             << "    <span class=\"tb-title\">A4 Portrait Preview</span>\n"
             << "    <button id=\"col1Btn\" class=\"tb-btn" << (useTwoCols ? "" : " active") << "\">1 Column</button>\n"
             << "    <button id=\"col2Btn\" class=\"tb-btn" << (useTwoCols ? " active" : "") << "\">2 Columns</button>\n"
             << "    <button id=\"fontDownBtn\" class=\"tb-btn\">A-</button>\n"
             << "    <button id=\"fontUpBtn\" class=\"tb-btn\">A+</button>\n"
             << "    <button id=\"fitBtn\" class=\"tb-btn\" title=\"Adjust font size slightly to fit onto a single A4 page\">Fit 1 Page</button>\n"
             << "  </div>\n"
             << "  <div class=\"tb-group\">\n"
             << (autoSelectedTwoCols ? "<span class=\"auto-hint\">Auto-selected 2 columns to fit 1 sheet</span>\n" : "")
             << "    <span id=\"pageBadge\" class=\"page-badge\">1 A4 Page</span>\n"
             << "    <button id=\"printBtn\" class=\"tb-btn primary\">Print / Save PDF</button>\n"
             << "  </div>\n"
             << "</div>\n"
             << "<div id=\"sheet\" class=\"sheet\">\n"
             << "  <div id=\"pageGuide\" class=\"page-break-guide\"><span>End of A4 Page 1</span></div>\n"
             << "  <header class=\"sheet-header\">\n"
             << "    <div>\n"
             << "      <div class=\"song-title\">" << htmlEscape(title) << "</div>\n"
             << (artist.empty() ? "" : ("      <div class=\"song-artist\">" + htmlEscape(artist) + "</div>\n"))
             << "    </div>\n"
             << "    <div class=\"meta-pills\">" << metaHtml.str() << "</div>\n"
             << "  </header>\n"
             << "  <div id=\"chartBody\" class=\"chart-body\"></div>\n"
             << "  <template id=\"sectionsTemplate\">\n"
             << sectionsHtml.str()
             << "  </template>\n"
             << "</div>\n"
             << "<script>\n"
             << "(() => {\n"
             << "  let useTwoCols = " << (useTwoCols ? "true" : "false") << ";\n"
             << "  let fontPt = " << printFontPt << ";\n"
             << "  const bodyEl = document.getElementById('chartBody');\n"
             << "  const tmpl = document.getElementById('sectionsTemplate');\n"
             << "  const sheetEl = document.getElementById('sheet');\n"
             << "  const badgeEl = document.getElementById('pageBadge');\n"
             << "  const guideEl = document.getElementById('pageGuide');\n"
             << "  const col1Btn = document.getElementById('col1Btn');\n"
             << "  const col2Btn = document.getElementById('col2Btn');\n"
             << "  const a4PagePx = () => { const d = document.createElement('div'); d.style.height = '297mm'; d.style.position = 'absolute'; document.body.appendChild(d); const h = d.getBoundingClientRect().height; d.remove(); return h || 1122; };\n"
             << "  function applyFont() {\n"
             << "    document.documentElement.style.setProperty('--pt', fontPt.toFixed(2) + 'pt');\n"
             << "    document.documentElement.style.setProperty('--chord-pt', (fontPt * 0.96).toFixed(2) + 'pt');\n"
             << "    document.documentElement.style.setProperty('--hdr-pt', Math.max(8, fontPt * 0.80).toFixed(2) + 'pt');\n"
             << "  }\n"
             << "  function layoutChart() {\n"
             << "    applyFont();\n"
             << "    col1Btn.classList.toggle('active', !useTwoCols);\n"
             << "    col2Btn.classList.toggle('active', useTwoCols);\n"
             << "    bodyEl.innerHTML = '';\n"
             << "    const rawSections = Array.from(tmpl.content.children).map(el => el.cloneNode(true));\n"
             << "    if (!useTwoCols || rawSections.length <= 1) {\n"
             << "      bodyEl.className = 'chart-body cols-1';\n"
             << "      for (const s of rawSections) bodyEl.appendChild(s);\n"
             << "    } else {\n"
             << "      // Measure section heights at 2-col width and split evenly without breaking a section\n"
             << "      bodyEl.className = 'chart-body cols-2';\n"
             << "      const leftCol = document.createElement('div'); leftCol.className = 'col-left';\n"
             << "      const rightCol = document.createElement('div'); rightCol.className = 'col-right';\n"
             << "      bodyEl.appendChild(leftCol); bodyEl.appendChild(rightCol);\n"
             << "      for (const s of rawSections) leftCol.appendChild(s);\n"
             << "      const heights = rawSections.map(s => s.getBoundingClientRect().height);\n"
             << "      const totalH = heights.reduce((a, b) => a + b, 0);\n"
             << "      let bestSplit = rawSections.length, bestDiff = totalH, running = 0;\n"
             << "      for (let i = 0; i < heights.length; i++) {\n"
             << "        running += heights[i];\n"
             << "        const diff = Math.abs(running - (totalH - running));\n"
             << "        if (diff <= bestDiff) { bestDiff = diff; bestSplit = i + 1; }\n"
             << "      }\n"
             << "      leftCol.innerHTML = ''; rightCol.innerHTML = '';\n"
             << "      rawSections.forEach((s, idx) => (idx < bestSplit ? leftCol : rightCol).appendChild(s));\n"
             << "    }\n"
             << "    updatePageCount();\n"
             << "  }\n"
             << "  function updatePageCount() {\n"
             << "    const pageH = a4PagePx();\n"
             << "    const contentH = sheetEl.scrollHeight;\n"
             << "    const pages = Math.max(1, Math.ceil((contentH - 6) / pageH));\n"
             << "    badgeEl.textContent = pages === 1 ? 'Fits on 1 A4 Page' : (pages + ' A4 Pages');\n"
             << "    badgeEl.classList.toggle('multi', pages > 1);\n"
             << "    guideEl.style.display = pages > 1 ? 'block' : 'none';\n"
             << "    return pages;\n"
             << "  }\n"
             << "  col1Btn.onclick = () => { useTwoCols = false; layoutChart(); };\n"
             << "  col2Btn.onclick = () => { useTwoCols = true; layoutChart(); };\n"
             << "  document.getElementById('fontDownBtn').onclick = () => { fontPt = Math.max(7.0, fontPt - 0.6); layoutChart(); };\n"
             << "  document.getElementById('fontUpBtn').onclick = () => { fontPt = Math.min(15.0, fontPt + 0.6); layoutChart(); };\n"
             << "  document.getElementById('fitBtn').onclick = () => {\n"
             << "    let guard = 0;\n"
             << "    while (updatePageCount() > 1 && fontPt > 7.0 && guard++ < 16) {\n"
             << "      fontPt = Math.max(7.0, fontPt - 0.5);\n"
             << "      layoutChart();\n"
             << "    }\n"
             << "  };\n"
             << "  document.getElementById('printBtn').onclick = () => window.print();\n"
             << "  layoutChart();\n"
             << "})();\n"
             << "</script>\n"
             << "</body>\n"
             << "</html>\n";
        return html.str();
    }

    static juce::File writePrintableHtmlToTempFile(const ChordProPrintOptions& opts,
                                                   bool* usedTwoColumnsOut = nullptr,
                                                   std::string* errorOut = nullptr) {
        const std::string title = !opts.document.title.empty()
            ? opts.document.title
            : (!opts.fallbackTitle.empty() ? opts.fallbackTitle : "Chord Sheet");
        const std::string html = generatePrintableHtml(opts, usedTwoColumnsOut);

        auto printDir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                            .getChildFile("tracks_printable_charts");
        printDir.createDirectory();
        auto outFile = printDir.getChildFile(juce::String(sanitizeFilename(title) + "_A4.html"));
        if (!outFile.replaceWithText(juce::String::fromUTF8(html.c_str()), false, false, "\n")) {
            if (errorOut) *errorOut = "Could not write printable chord sheet file.";
            return {};
        }
        return outFile;
    }
};

} // namespace tracks
