#include "StageDisplayServer.h"
#include "../Models/ChordProParser.h"
#include <juce_core/juce_core.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <iomanip>
#include <sstream>

#if defined(__APPLE__) || defined(__linux__)
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sys/socket.h>
#endif

namespace tracks {

namespace {

void configureClientSocket(juce::StreamingSocket& sock) {
#if defined(__APPLE__)
    const int fd = sock.getRawSocketHandle();
    if (fd >= 0) {
        int one = 1;
        setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
    }
#else
    (void)sock;
#endif
}

std::string blockTypeToString(ChordProBlockType t) {
    switch (t) {
        case ChordProBlockType::Verse:  return "verse";
        case ChordProBlockType::Chorus: return "chorus";
        case ChordProBlockType::Bridge: return "bridge";
        case ChordProBlockType::Tab:    return "tab";
        default:                        return "normal";
    }
}

std::string nextKindToString(NowNextBannerInfo::NextKind k) {
    switch (k) {
        case NowNextBannerInfo::NextKind::Repeat:  return "repeat";
        case NowNextBannerInfo::NextKind::Jump:    return "jump";
        case NowNextBannerInfo::NextKind::Ending:  return "ending";
        case NowNextBannerInfo::NextKind::Warning: return "warning";
        case NowNextBannerInfo::NextKind::Normal:  return "normal";
        case NowNextBannerInfo::NextKind::Idle:
        default:                                   return "idle";
    }
}

std::string extractHttpMethod(const std::string& requestHead) {
    const size_t firstSp = requestHead.find(' ');
    if (firstSp == std::string::npos) return "GET";
    return requestHead.substr(0, firstSp);
}

std::string extractHttpPath(const std::string& requestHead) {
    const size_t firstSp = requestHead.find(' ');
    if (firstSp == std::string::npos) return "/";
    const size_t secondSp = requestHead.find(' ', firstSp + 1);
    if (secondSp == std::string::npos) return "/";
    std::string raw = requestHead.substr(firstSp + 1, secondSp - firstSp - 1);
    const size_t q = raw.find('?');
    if (q != std::string::npos) raw = raw.substr(0, q);
    return raw.empty() ? "/" : raw;
}

size_t extractContentLength(const std::string& headerBlock) {
    std::istringstream iss(headerBlock);
    std::string line;
    while (std::getline(iss, line)) {
        std::string lower = line;
        std::transform(lower.begin(), lower.end(), lower.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (lower.rfind("content-length:", 0) == 0) {
            std::string val = line.substr(15);
            try {
                const long n = std::stol(val);
                if (n > 0) return static_cast<size_t>(std::min<long>(n, 4096));
            } catch (...) {}
            return 0;
        }
    }
    return 0;
}

bool constantTimeEquals(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    unsigned char diff = 0;
    for (size_t i = 0; i < a.size(); ++i) {
        diff |= static_cast<unsigned char>(a[i] ^ b[i]);
    }
    return diff == 0;
}

bool isAllowedRemoteAction(const std::string& action) {
    return action == "play_pause" ||
           action == "stop" ||
           action == "fade_out" ||
           action == "repeat" ||
           action == "go_to_click" ||
           action == "back_to_start" ||
           action == "prev_song" ||
           action == "next_song" ||
           action == "select_song" ||
           action == "skip_section" ||
           action == "select_section" ||
           action == "nudge_tempo" ||
           action == "nudge_key" ||
           action == "set_master_vol" ||
           action == "set_click_vol" ||
           action == "set_guide_vol" ||
           action == "toggle_click_mute" ||
           action == "toggle_guide_mute";
}

const char* httpStatusText(int code) {
    switch (code) {
        case 200: return "OK";
        case 204: return "No Content";
        case 400: return "Bad Request";
        case 401: return "Unauthorized";
        case 403: return "Forbidden";
        case 405: return "Method Not Allowed";
        default:  return "Error";
    }
}

} // namespace

StageDisplayServer::StageDisplayServer() {
    presets_ = getDefaultStageViewPresets();
    cachedSongJson_ = buildSongJsonLocked();
    cachedTickJson_ = buildTickJson(StagePlaybackTick{});
}

StageDisplayServer::~StageDisplayServer() {
    stop();
}

void StageDisplayServer::setHtmlDocument(std::string html) {
    std::lock_guard<std::mutex> lock(stateMutex_);
    htmlDocument_ = std::move(html);
}

void StageDisplayServer::setHelpHtmlDocument(std::string html) {
    std::lock_guard<std::mutex> lock(stateMutex_);
    helpHtmlDocument_ = std::move(html);
}

std::string StageDisplayServer::detectLocalLanIpAddress() {
#if defined(__APPLE__) || defined(__linux__)
    struct ifaddrs* ifaddr = nullptr;
    if (getifaddrs(&ifaddr) == -1 || ifaddr == nullptr) {
        return "127.0.0.1";
    }

    std::string preferred;
    std::string fallback;
    for (struct ifaddrs* ifa = ifaddr; ifa != nullptr; ifa = ifa->ifa_next) {
        if (!ifa->ifa_addr || ifa->ifa_addr->sa_family != AF_INET) continue;
        if ((ifa->ifa_flags & IFF_UP) == 0 || (ifa->ifa_flags & IFF_LOOPBACK) != 0) continue;

        char buf[INET_ADDRSTRLEN] = {};
        auto* sa = reinterpret_cast<struct sockaddr_in*>(ifa->ifa_addr);
        if (!inet_ntop(AF_INET, &sa->sin_addr, buf, sizeof(buf))) continue;

        std::string ip(buf);
        if (ip.rfind("169.254.", 0) == 0 || ip == "127.0.0.1") continue;

        std::string ifName = ifa->ifa_name ? std::string(ifa->ifa_name) : std::string{};
        if (ifName == "en0" || ifName == "en1" || ifName.rfind("wlan", 0) == 0 || ifName.rfind("eth", 0) == 0) {
            if (preferred.empty()) preferred = ip;
        } else if (fallback.empty()) {
            fallback = ip;
        }
    }
    freeifaddrs(ifaddr);
    if (!preferred.empty()) return preferred;
    if (!fallback.empty()) return fallback;
#endif
    return "127.0.0.1";
}

std::string StageDisplayServer::getLanIpAddress() const {
    return detectLocalLanIpAddress();
}

std::string StageDisplayServer::getBaseUrl() const {
    return "http://" + detectLocalLanIpAddress() + ":" + std::to_string(activePort_.load(std::memory_order_relaxed));
}

std::string StageDisplayServer::getViewsLandingUrl() const {
    return getBaseUrl() + "/views";
}

std::string StageDisplayServer::getHelpUrl() const {
    return getBaseUrl() + "/help";
}

std::string StageDisplayServer::getPresetUrl(const std::string& slug) const {
    return getBaseUrl() + "/view/" + StageViewPreset::sanitizeSlug(slug);
}

std::vector<StageViewPreset> StageDisplayServer::parsePresetsFromJson(const std::string& jsonText) {
    if (jsonText.empty()) return getDefaultStageViewPresets();
    juce::var parsed = juce::JSON::parse(juce::String::fromUTF8(jsonText.c_str()));
    auto* arr = parsed.getArray();
    if (!arr || arr->isEmpty()) {
        return getDefaultStageViewPresets();
    }

    std::vector<StageViewPreset> result;
    result.reserve(static_cast<size_t>(arr->size()));
    for (const auto& item : *arr) {
        auto* obj = item.getDynamicObject();
        if (!obj) continue;
        StageViewPreset p;
        p.id = StageViewPreset::sanitizeSlug(obj->getProperty("id").toString().toStdString());
        p.name = obj->getProperty("name").toString().toStdString();
        if (p.name.empty()) p.name = p.id;
        p.showSongHeader = obj->hasProperty("showSongHeader") ? static_cast<bool>(obj->getProperty("showSongHeader")) : true;
        p.showNowNextBanner = obj->hasProperty("showNowNextBanner") ? static_cast<bool>(obj->getProperty("showNowNextBanner")) : true;
        p.showBeatPulse = obj->hasProperty("showBeatPulse") ? static_cast<bool>(obj->getProperty("showBeatPulse")) : true;
        p.showWaveformTimeline = obj->hasProperty("showWaveformTimeline") ? static_cast<bool>(obj->getProperty("showWaveformTimeline")) : false;
        p.showLyricsChords = obj->hasProperty("showLyricsChords") ? static_cast<bool>(obj->getProperty("showLyricsChords")) : true;
        p.sheetMode = obj->hasProperty("sheetMode") ? static_cast<bool>(obj->getProperty("sheetMode")) : false;
        std::string cm = obj->getProperty("chordMode").toString().toStdString();
        p.chordMode = (cm == "lyrics" || cm == "chords" || cm == "both") ? cm : "both";
        p.showMdNotes = obj->hasProperty("showMdNotes")
                            ? static_cast<bool>(obj->getProperty("showMdNotes"))
                            : true;
        p.showSetlistSidebar = obj->hasProperty("showSetlistSidebar") ? static_cast<bool>(obj->getProperty("showSetlistSidebar")) : false;
        std::string th = obj->getProperty("theme").toString().toStdString();
        p.theme = (th == "black" || th == "dark") ? th : "dark";
        std::string fs = obj->getProperty("fontSize").toString().toStdString();
        p.fontSize = (fs == "small" || fs == "medium" || fs == "large" || fs == "xl") ? fs : "large";
        p.lockViewerControls = obj->hasProperty("lockViewerControls") ? static_cast<bool>(obj->getProperty("lockViewerControls")) : false;
        p.allowRemoteControl = obj->hasProperty("allowRemoteControl") ? static_cast<bool>(obj->getProperty("allowRemoteControl")) : false;
        result.push_back(std::move(p));
    }

    return result.empty() ? getDefaultStageViewPresets() : result;
}

int StageDisplayServer::parseScrollDurationSeconds(const std::string& text, int fallback) {
    const std::string t = ChordProParser::trim(text);
    if (t.empty()) return std::clamp(fallback, 15, 1800);
    try {
        const size_t colon = t.find(':');
        int secs = fallback;
        if (colon != std::string::npos) {
            const int mins = std::stoi(ChordProParser::trim(t.substr(0, colon)));
            const int rem = std::stoi(ChordProParser::trim(t.substr(colon + 1)));
            secs = mins * 60 + std::max(0, rem);
        } else {
            secs = std::stoi(t);
        }
        return std::clamp(secs, 15, 1800);
    } catch (...) {
        return std::clamp(fallback, 15, 1800);
    }
}

std::string StageDisplayServer::formatScrollDurationMmSs(int seconds) {
    const int clamped = std::clamp(seconds, 15, 1800);
    const int mins = clamped / 60;
    const int rem = clamped % 60;
    std::ostringstream oss;
    oss << mins << ":" << std::setw(2) << std::setfill('0') << rem;
    return oss.str();
}

std::string StageDisplayServer::sanitizeRemotePin(const std::string& raw) {
    std::string digits;
    digits.reserve(std::min<size_t>(raw.size(), 8));
    for (unsigned char c : raw) {
        if (c >= '0' && c <= '9') {
            digits.push_back(static_cast<char>(c));
            if (digits.size() >= 8) break;
        }
    }
    return digits;
}

bool StageDisplayServer::start(int port, std::string* errorOut) {
    stop();

    const int clampedPort = std::clamp(port, 1024, 65535);
    auto listener = std::make_unique<juce::StreamingSocket>();
    if (!listener->createListener(clampedPort, "")) {
        if (errorOut) {
            *errorOut = "Could not bind Stage Display server to port " + std::to_string(clampedPort) +
                        " (port may already be in use).";
        }
        return false;
    }

    listener_ = std::move(listener);
    activePort_.store(clampedPort, std::memory_order_relaxed);
    stopRequested_.store(false, std::memory_order_release);
    running_.store(true, std::memory_order_release);

    acceptThread_ = std::thread([this]() { acceptLoop(); });
    broadcastThread_ = std::thread([this]() { broadcastLoop(); });
    return true;
}

void StageDisplayServer::stop() {
    stopRequested_.store(true, std::memory_order_release);
    running_.store(false, std::memory_order_release);

    if (listener_) {
        listener_->close();
    }
    broadcastCv_.notify_all();

    if (acceptThread_.joinable()) {
        acceptThread_.join();
    }
    if (broadcastThread_.joinable()) {
        broadcastThread_.join();
    }

    {
        std::lock_guard<std::mutex> lock(clientsMutex_);
        for (auto& c : sseClients_) {
            if (c.socket) c.socket->close();
        }
        sseClients_.clear();
        connectedClients_.store(0, std::memory_order_relaxed);
    }

    listener_.reset();
}

void StageDisplayServer::setPresets(const std::vector<StageViewPreset>& presets) {
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        presets_ = presets.empty() ? getDefaultStageViewPresets() : presets;
        cachedSongJson_ = buildSongJsonLocked();
        ++songVersion_;
    }
    broadcastCv_.notify_one();
}

std::vector<StageViewPreset> StageDisplayServer::getPresets() const {
    std::lock_guard<std::mutex> lock(stateMutex_);
    return presets_;
}

void StageDisplayServer::setRemoteControlConfig(bool enabled, const std::string& pin) {
    const std::string cleanPin = sanitizeRemotePin(pin);
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        if (remoteEnabled_ == enabled && remotePin_ == cleanPin) return;
        remoteEnabled_ = enabled;
        remotePin_ = cleanPin;
        cachedSongJson_ = buildSongJsonLocked();
        ++songVersion_;
    }
    broadcastCv_.notify_one();
}

bool StageDisplayServer::isRemoteControlEnabled() const {
    std::lock_guard<std::mutex> lock(stateMutex_);
    return remoteEnabled_;
}

bool StageDisplayServer::isRemotePinRequired() const {
    std::lock_guard<std::mutex> lock(stateMutex_);
    return !remotePin_.empty();
}

std::string StageDisplayServer::getRemotePin() const {
    std::lock_guard<std::mutex> lock(stateMutex_);
    return remotePin_;
}

std::pair<int, std::string> StageDisplayServer::processRemoteControlJson(const std::string& path,
                                                                         const std::string& jsonBody) {
    juce::var parsed = juce::JSON::parse(juce::String::fromUTF8(jsonBody.c_str()));
    auto* obj = parsed.getDynamicObject();
    if (!obj) {
        return { 400, "{\"ok\":false,\"error\":\"invalid_json\"}" };
    }

    const std::string presetId = StageViewPreset::sanitizeSlug(obj->getProperty("presetId").toString().toStdString());
    const std::string suppliedPin = sanitizeRemotePin(obj->getProperty("pin").toString().toStdString());

    std::function<void(const StageRemoteCommand&)> handlerCopy;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        if (!remoteEnabled_) {
            return { 403, "{\"ok\":false,\"error\":\"remote_disabled\"}" };
        }
        bool presetAllowsRemote = false;
        for (const auto& p : presets_) {
            if (p.id == presetId && p.allowRemoteControl) {
                presetAllowsRemote = true;
                break;
            }
        }
        if (!presetAllowsRemote) {
            return { 403, "{\"ok\":false,\"error\":\"preset_read_only\"}" };
        }
        if (!remotePin_.empty() && !constantTimeEquals(suppliedPin, remotePin_)) {
            return { 401, "{\"ok\":false,\"error\":\"invalid_pin\"}" };
        }
        handlerCopy = onRemoteCommand;
    }

    if (path == "/api/remote/verify") {
        return { 200, "{\"ok\":true}" };
    }

    const std::string action = obj->getProperty("action").toString().toStdString();
    if (!isAllowedRemoteAction(action)) {
        return { 400, "{\"ok\":false,\"error\":\"unknown_action\"}" };
    }

    StageRemoteCommand cmd;
    cmd.action = action;
    if (obj->hasProperty("index")) cmd.index = static_cast<int>(obj->getProperty("index"));
    if (obj->hasProperty("delta")) cmd.delta = static_cast<int>(obj->getProperty("delta"));
    if (obj->hasProperty("value")) cmd.value = std::clamp(static_cast<float>(static_cast<double>(obj->getProperty("value"))), 0.0f, 1.0f);

    if (handlerCopy) {
        handlerCopy(cmd);
    }
    return { 200, "{\"ok\":true}" };
}

void StageDisplayServer::publishSongSnapshot(const StageSongSnapshot& snapshot) {
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        currentSong_ = snapshot;
        cachedSongJson_ = buildSongJsonLocked();
        ++songVersion_;
    }
    broadcastCv_.notify_one();
}

void StageDisplayServer::publishPlaybackTick(const StagePlaybackTick& tick) {
    std::string newTickJson = buildTickJson(tick);
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        if (newTickJson != cachedTickJson_) {
            cachedTickJson_ = std::move(newTickJson);
            ++tickVersion_;
            changed = true;
        }
    }
    if (changed) {
        broadcastCv_.notify_one();
    }
}

std::string StageDisplayServer::buildFullStateJson() const {
    std::lock_guard<std::mutex> lock(stateMutex_);
    return "{\"song\":" + cachedSongJson_ + ",\"tick\":" + cachedTickJson_ + "}";
}

std::string StageDisplayServer::buildSongJsonLocked() const {
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(4);
    oss << "{"
        << "\"title\":\"" << StageViewPreset::jsonEscape(currentSong_.title) << "\","
        << "\"artist\":\"" << StageViewPreset::jsonEscape(currentSong_.artist) << "\","
        << "\"key\":\"" << StageViewPreset::jsonEscape(currentSong_.key) << "\","
        << "\"timeSignature\":\"" << StageViewPreset::jsonEscape(currentSong_.timeSignature) << "\","
        << "\"tempo\":" << currentSong_.tempo << ","
        << "\"notes\":\"" << StageViewPreset::jsonEscape(currentSong_.notes) << "\","
        << "\"setlistName\":\"" << StageViewPreset::jsonEscape(currentSong_.setlistName) << "\","
        << "\"activeSetlistIndex\":" << currentSong_.activeSetlistIndex << ","
        << "\"hasStructuredTimeline\":" << (currentSong_.hasStructuredTimeline ? "true" : "false") << ","
        << "\"clickLoopMode\":" << (currentSong_.clickLoopMode ? "true" : "false") << ","
        << "\"totalTimelineBars\":" << currentSong_.totalTimelineBars << ","
        << "\"waveformStartFraction\":" << currentSong_.waveformStartFraction << ","
        << "\"waveformDurationFraction\":" << currentSong_.waveformDurationFraction << ","
        << "\"remoteEnabled\":" << (remoteEnabled_ ? "true" : "false") << ","
        << "\"remotePinRequired\":" << (!remotePin_.empty() ? "true" : "false") << ",";

    // Presets
    oss << "\"presets\":" << serializeStageViewPresetsToJson(presets_) << ",";

    auto writeSectionLines = [&](const ChordProSection& sec) {
        oss << "[";
        for (size_t li = 0; li < sec.lines.size(); ++li) {
            if (li > 0) oss << ",";
            const auto& ln = sec.lines[li];
            if (ln.kind == ChordProLineKind::Blank) {
                oss << "{\"kind\":\"blank\"}";
            } else if (ln.kind == ChordProLineKind::Comment) {
                oss << "{\"kind\":\"comment\",\"text\":\"" << StageViewPreset::jsonEscape(ln.text) << "\"}";
            } else if (ln.kind == ChordProLineKind::TabLine) {
                oss << "{\"kind\":\"tab\",\"text\":\"" << StageViewPreset::jsonEscape(ln.text) << "\"}";
            } else if (ln.kind == ChordProLineKind::ChordGrid) {
                auto barKindToStr = [](ChordProGridTokenKind k) -> const char* {
                    switch (k) {
                        case ChordProGridTokenKind::BarDouble:      return "double";
                        case ChordProGridTokenKind::BarRepeatStart: return "repeat_start";
                        case ChordProGridTokenKind::BarRepeatEnd:   return "repeat_end";
                        case ChordProGridTokenKind::BarRepeatBoth:  return "repeat_both";
                        default:                                    return "single";
                    }
                };
                auto beatKindToStr = [](ChordProGridTokenKind k) -> const char* {
                    switch (k) {
                        case ChordProGridTokenKind::Chord:      return "chord";
                        case ChordProGridTokenKind::BeatSlash:  return "slash";
                        case ChordProGridTokenKind::BeatDot:    return "dot";
                        case ChordProGridTokenKind::RepeatBar:  return "repeat_bar";
                        default:                                return "note";
                    }
                };
                const auto parsedGrid = ChordProParser::groupGridTokensIntoMeasures(ln.gridTokens);
                oss << "{\"kind\":\"grid\",\"bars\":[";
                for (size_t bi = 0; bi < parsedGrid.bars.size(); ++bi) {
                    if (bi > 0) oss << ",";
                    const auto& bar = parsedGrid.bars[bi];
                    oss << "{\"left\":\"" << barKindToStr(bar.hasLeftBar ? bar.leftBar : ChordProGridTokenKind::BarSingle) << "\","
                        << "\"right\":\"" << barKindToStr(bar.hasRightBar ? bar.rightBar : ChordProGridTokenKind::BarSingle) << "\","
                        << "\"beats\":[";
                    for (size_t ti = 0; ti < bar.beats.size(); ++ti) {
                        if (ti > 0) oss << ",";
                        oss << "{\"kind\":\"" << beatKindToStr(bar.beats[ti].kind) << "\","
                            << "\"text\":\"" << StageViewPreset::jsonEscape(bar.beats[ti].text) << "\"}";
                    }
                    oss << "]}";
                }
                oss << "],\"notes\":[";
                for (size_t ni = 0; ni < parsedGrid.trailingAnnotations.size(); ++ni) {
                    if (ni > 0) oss << ",";
                    oss << "\"" << StageViewPreset::jsonEscape(parsedGrid.trailingAnnotations[ni]) << "\"";
                }
                oss << "]}";
            } else {
                oss << "{\"kind\":\"lyric\",\"segments\":[";
                for (size_t si = 0; si < ln.segments.size(); ++si) {
                    if (si > 0) oss << ",";
                    oss << "{\"chord\":\"" << StageViewPreset::jsonEscape(ln.segments[si].chord) << "\","
                        << "\"lyric\":\"" << StageViewPreset::jsonEscape(ln.segments[si].lyric) << "\"}";
                }
                oss << "]}";
            }
        }
        oss << "]";
    };

    auto writePrintableSheetFields = [&](const std::string& rawText,
                                         const std::string& fallbackKey,
                                         const std::string& flowStr) {
        const ChordProDocument rawDoc = ChordProParser::parse(rawText);
        const std::string baseKey = !rawDoc.key.empty() ? rawDoc.key : fallbackKey;
        const ChordProDocument sheetDoc = flowStr.empty()
            ? rawDoc
            : ChordProParser::applyFlow(rawDoc, flowStr, false);
        const auto sheetSecs = ChordProParser::extractSections(sheetDoc);
        const auto flowSteps = flowStr.empty()
            ? std::vector<std::string>{}
            : ChordProParser::parseFlowTokens(sheetDoc.flow.empty() ? flowStr : sheetDoc.flow);

        oss << "\"chordBaseKey\":\"" << StageViewPreset::jsonEscape(baseKey) << "\","
            << "\"flowSteps\":[";
        for (size_t fi = 0; fi < flowSteps.size(); ++fi) {
            if (fi > 0) oss << ",";
            oss << "\"" << StageViewPreset::jsonEscape(flowSteps[fi]) << "\"";
        }
        oss << "],\"sheetSections\":[";
        for (size_t si = 0; si < sheetSecs.size(); ++si) {
            if (si > 0) oss << ",";
            const auto& sec = sheetSecs[si];
            oss << "{\"header\":\"" << StageViewPreset::jsonEscape(sec.header) << "\","
                << "\"blockType\":\"" << blockTypeToString(sec.blockType) << "\","
                << "\"lines\":";
            writeSectionLines(sec);
            oss << "}";
        }
        oss << "]";
    };

    // Setlist entries (including unique-section chord sheets for one-screen Chord Sheets view)
    oss << "\"setlist\":[";
    for (size_t i = 0; i < currentSong_.setlist.size(); ++i) {
        if (i > 0) oss << ",";
        const auto& it = currentSong_.setlist[i];
        oss << "{\"title\":\"" << StageViewPreset::jsonEscape(it.title) << "\","
            << "\"artist\":\"" << StageViewPreset::jsonEscape(it.artist) << "\","
            << "\"tempo\":" << it.tempo << ","
            << "\"key\":\"" << StageViewPreset::jsonEscape(it.key) << "\","
            << "\"timeSignature\":\"" << StageViewPreset::jsonEscape(it.timeSignature) << "\","
            << "\"notes\":\"" << StageViewPreset::jsonEscape(it.notes) << "\","
            << "\"printColumns\":" << it.printColumns << ","
            << "\"printCapoFret\":" << it.printCapoFret << ",";
        writePrintableSheetFields(it.rawChordProText, it.key, it.chordFlow);
        oss << "}";
    }
    oss << "],";

    // Section spans
    oss << "\"sectionSpans\":[";
    for (size_t i = 0; i < currentSong_.sectionSpans.size(); ++i) {
        if (i > 0) oss << ",";
        const auto& sp = currentSong_.sectionSpans[i];
        oss << "{\"name\":\"" << StageViewPreset::jsonEscape(sp.name) << "\","
            << "\"isCount\":" << (sp.isCount ? "true" : "false") << ","
            << "\"isPreSong\":" << (sp.isPreSong ? "true" : "false") << ","
            << "\"startBar\":" << sp.startBar << ","
            << "\"endBar\":" << sp.endBar << "}";
    }
    oss << "],";

    // Downsampled waveform peaks (<= 300 points so payload stays tiny)
    oss << "\"waveformPeaks\":[";
    const size_t peakCount = currentSong_.waveformPeaks.size();
    const size_t maxOutPeaks = 300;
    if (peakCount > 0) {
        const size_t outN = std::min(peakCount, maxOutPeaks);
        for (size_t i = 0; i < outN; ++i) {
            if (i > 0) oss << ",";
            const size_t idx0 = (i * peakCount) / outN;
            const size_t idx1 = std::max(idx0 + 1, ((i + 1) * peakCount) / outN);
            float peak = 0.0f;
            for (size_t j = idx0; j < idx1 && j < peakCount; ++j) {
                peak = std::max(peak, currentSong_.waveformPeaks[j]);
            }
            oss << std::setprecision(3) << std::clamp(peak, 0.0f, 1.0f);
        }
    }
    oss << std::setprecision(4) << "],";

    // Pre-parsed & timeline-matched ChordPro blocks for the teleprompter + standalone sheet fallback
    const ChordProDocument doc = ChordProParser::parse(currentSong_.rawChordProText);
    const auto sections = ChordProParser::extractSections(doc);
    std::string effectiveSheetFlow = currentSong_.chordFlow;
    if (effectiveSheetFlow.empty() && currentSong_.hasStructuredTimeline && !currentSong_.sectionSpans.empty()) {
        for (const auto& sp : currentSong_.sectionSpans) {
            if (sp.isPreSong || sp.isCount || sp.name.empty()) continue;
            if (!effectiveSheetFlow.empty()) effectiveSheetFlow += ", ";
            effectiveSheetFlow += sp.name;
        }
    }
    writePrintableSheetFields(currentSong_.rawChordProText, currentSong_.key, effectiveSheetFlow);
    oss << ",\"clickScrollSeconds\":" << std::clamp(currentSong_.clickScrollSeconds, 15, 1800) << ",";

    oss << "\"chordBlocks\":[";
    if (!sections.empty()) {
        if (currentSong_.hasStructuredTimeline && !currentSong_.sectionSpans.empty()) {
            for (size_t i = 0; i < currentSong_.sectionSpans.size(); ++i) {
                if (i > 0) oss << ",";
                const auto& sp = currentSong_.sectionSpans[i];
                const int matchIdx = sp.isPreSong ? -1 : ChordProParser::matchSectionIndex(sections, sp.name);
                oss << "{\"header\":\"" << StageViewPreset::jsonEscape(sp.name) << "\","
                    << "\"startBar\":" << sp.startBar << ","
                    << "\"endBar\":" << sp.endBar << ","
                    << "\"isCount\":" << (sp.isCount ? "true" : "false") << ","
                    << "\"isPreSong\":" << (sp.isPreSong ? "true" : "false") << ",";
                if (matchIdx >= 0 && matchIdx < static_cast<int>(sections.size())) {
                    const auto& sec = sections[static_cast<size_t>(matchIdx)];
                    oss << "\"matched\":true,"
                        << "\"blockType\":\"" << blockTypeToString(sec.blockType) << "\","
                        << "\"lines\":";
                    writeSectionLines(sec);
                } else {
                    oss << "\"matched\":false,\"blockType\":\"normal\",\"lines\":[]";
                }
                oss << "}";
            }
        } else {
            // Click-loop / unsectioned mode: if arrangement defines a Chord Flow, expand EVERY repeat in full!
            std::vector<int> expandedIndices;
            const auto flowTokens = ChordProParser::parseFlowTokens(currentSong_.chordFlow);
            if (!flowTokens.empty()) {
                expandedIndices.reserve(flowTokens.size());
                for (const auto& tok : flowTokens) {
                    const int matchIdx = ChordProParser::matchSectionIndex(sections, tok);
                    if (matchIdx >= 0 && matchIdx < static_cast<int>(sections.size())) {
                        expandedIndices.push_back(matchIdx);
                    }
                }
            }
            if (expandedIndices.empty()) {
                expandedIndices.reserve(sections.size());
                for (size_t i = 0; i < sections.size(); ++i) {
                    expandedIndices.push_back(static_cast<int>(i));
                }
            }
            for (size_t i = 0; i < expandedIndices.size(); ++i) {
                if (i > 0) oss << ",";
                const auto& sec = sections[static_cast<size_t>(expandedIndices[i])];
                oss << "{\"header\":\"" << StageViewPreset::jsonEscape(sec.header) << "\","
                    << "\"startBar\":" << i << ","
                    << "\"endBar\":" << (i + 1) << ","
                    << "\"isCount\":false,"
                    << "\"matched\":true,"
                    << "\"blockType\":\"" << blockTypeToString(sec.blockType) << "\","
                    << "\"lines\":";
                writeSectionLines(sec);
                oss << "}";
            }
        }
    }
    oss << "]}";
    return oss.str();
}

std::string StageDisplayServer::buildTickJson(const StagePlaybackTick& tick) {
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(4);
    oss << "{"
        << "\"playing\":" << (tick.playing ? "true" : "false") << ","
        << "\"paused\":" << (tick.paused ? "true" : "false") << ","
        << "\"totalBarsElapsed\":" << tick.totalBarsElapsed << ","
        << "\"currentBar\":" << tick.currentBar << ","
        << "\"currentBeat\":" << tick.currentBeat << ","
        << "\"beatsPerBar\":" << tick.beatsPerBar << ","
        << "\"compoundMeter\":" << (tick.compoundMeter ? "true" : "false") << ","
        << "\"tempo\":" << tick.tempo << ","
        << "\"key\":\"" << StageViewPreset::jsonEscape(tick.key) << "\","
        << "\"timeSignature\":\"" << StageViewPreset::jsonEscape(tick.timeSignature) << "\","
        << "\"selectedStartSection\":" << tick.selectedStartSection << ","
        << "\"queuedSection\":" << tick.queuedSection << ","
        << "\"inSectionStartCountIn\":" << (tick.inSectionStartCountIn ? "true" : "false") << ","
        << "\"isCountIn\":" << (tick.isCountIn ? "true" : "false") << ","
        << "\"isFadingOut\":" << (tick.isFadingOut ? "true" : "false") << ","
        << "\"goToClickPending\":" << (tick.goToClickPending ? "true" : "false") << ","
        << "\"clickLoopEnabled\":" << (tick.clickLoopEnabled ? "true" : "false") << ","
        << "\"clickRestartQueued\":" << (tick.clickRestartQueued ? "true" : "false") << ","
        << "\"preSongLoopActive\":" << (tick.preSongLoopActive ? "true" : "false") << ","
        << "\"clickMuted\":" << (tick.clickMuted ? "true" : "false") << ","
        << "\"guideMuted\":" << (tick.guideMuted ? "true" : "false") << ","
        << "\"masterVol\":" << std::clamp(tick.masterVol, 0.0f, 1.0f) << ","
        << "\"clickVol\":" << std::clamp(tick.clickVol, 0.0f, 1.0f) << ","
        << "\"guideVol\":" << std::clamp(tick.guideVol, 0.0f, 1.0f) << ","
        << "\"canPrevSong\":" << (tick.canPrevSong ? "true" : "false") << ","
        << "\"canNextSong\":" << (tick.canNextSong ? "true" : "false") << ","
        << "\"banner\":{"
        << "\"nowLabel\":\"" << StageViewPreset::jsonEscape(tick.banner.nowLabel) << "\","
        << "\"nowSubtext\":\"" << StageViewPreset::jsonEscape(tick.banner.nowSubtext) << "\","
        << "\"nextLabel\":\"" << StageViewPreset::jsonEscape(tick.banner.nextLabel) << "\","
        << "\"nextCountdown\":\"" << StageViewPreset::jsonEscape(tick.banner.nextCountdown) << "\","
        << "\"nextSectionBars\":" << tick.banner.nextSectionBars << ","
        << "\"nextKind\":\"" << nextKindToString(tick.banner.nextKind) << "\","
        << "\"isCountIn\":" << (tick.banner.isCountIn ? "true" : "false") << ","
        << "\"isUrgent\":" << (tick.banner.isUrgent ? "true" : "false")
        << "}}";
    return oss.str();
}

bool StageDisplayServer::writeAll(juce::StreamingSocket& sock, const std::string& data) {
    size_t sent = 0;
    while (sent < data.size()) {
        if (sock.waitUntilReady(false, 1000) <= 0) {
            return false;
        }
        const int n = sock.write(data.data() + sent, static_cast<int>(data.size() - sent));
        if (n <= 0) {
            return false;
        }
        sent += static_cast<size_t>(n);
    }
    return true;
}

void StageDisplayServer::acceptLoop() {
    while (!stopRequested_.load(std::memory_order_acquire) && listener_ != nullptr) {
        const int ready = listener_->waitUntilReady(true, 150);
        if (ready <= 0) continue;
        if (stopRequested_.load(std::memory_order_acquire)) break;

        std::unique_ptr<juce::StreamingSocket> client(listener_->waitForNextConnection());
        if (!client) continue;
        configureClientSocket(*client);
        handleConnection(std::move(client));
    }
}

void StageDisplayServer::handleConnection(std::unique_ptr<juce::StreamingSocket> client) {
    if (!client) return;

    // Read HTTP request headers (up to 8 KB, short timeout so stalled connections never block accept)
    std::string req;
    req.reserve(1024);
    char buf[1024];
    while (req.size() < 8192) {
        if (client->waitUntilReady(true, 1200) <= 0) break;
        const int n = client->read(buf, sizeof(buf), false);
        if (n <= 0) break;
        req.append(buf, static_cast<size_t>(n));
        if (req.find("\r\n\r\n") != std::string::npos) break;
    }

    if (req.empty()) {
        client->close();
        return;
    }

    const std::string method = extractHttpMethod(req);
    const std::string path = extractHttpPath(req);

    if (method == "OPTIONS" && (path == "/api/control" || path == "/api/remote/verify")) {
        const std::string optResp =
            "HTTP/1.1 204 No Content\r\n"
            "Access-Control-Allow-Origin: *\r\n"
            "Access-Control-Allow-Methods: POST, OPTIONS\r\n"
            "Access-Control-Allow-Headers: Content-Type\r\n"
            "Connection: close\r\n\r\n";
        writeAll(*client, optResp);
        client->close();
        return;
    }

    if (path == "/api/control" || path == "/api/remote/verify") {
        if (method != "POST") {
            const std::string errBody = "{\"ok\":false,\"error\":\"method_not_allowed\"}";
            std::ostringstream resp;
            resp << "HTTP/1.1 405 Method Not Allowed\r\n"
                 << "Content-Type: application/json; charset=utf-8\r\n"
                 << "Access-Control-Allow-Origin: *\r\n"
                 << "Content-Length: " << errBody.size() << "\r\n"
                 << "Connection: close\r\n\r\n"
                 << errBody;
            writeAll(*client, resp.str());
            client->close();
            return;
        }

        const size_t headerEnd = req.find("\r\n\r\n");
        std::string body;
        if (headerEnd != std::string::npos) {
            const std::string headerBlock = req.substr(0, headerEnd);
            const size_t expectedLen = extractContentLength(headerBlock);
            body = req.substr(headerEnd + 4);
            while (body.size() < expectedLen && body.size() < 4096) {
                if (client->waitUntilReady(true, 1000) <= 0) break;
                const int n = client->read(buf, sizeof(buf), false);
                if (n <= 0) break;
                body.append(buf, static_cast<size_t>(n));
            }
            if (expectedLen > 0 && body.size() > expectedLen) {
                body.resize(expectedLen);
            }
        }

        const auto [statusCode, respBody] = processRemoteControlJson(path, body);
        std::ostringstream resp;
        resp << "HTTP/1.1 " << statusCode << " " << httpStatusText(statusCode) << "\r\n"
             << "Content-Type: application/json; charset=utf-8\r\n"
             << "Cache-Control: no-store\r\n"
             << "Access-Control-Allow-Origin: *\r\n"
             << "Content-Length: " << respBody.size() << "\r\n"
             << "Connection: close\r\n\r\n"
             << respBody;
        writeAll(*client, resp.str());
        client->close();
        return;
    }

    if (path == "/events") {
        const std::string sseHeader =
            "HTTP/1.1 200 OK\r\n"
            "Content-Type: text/event-stream; charset=utf-8\r\n"
            "Cache-Control: no-cache, no-store\r\n"
            "Connection: keep-alive\r\n"
            "Access-Control-Allow-Origin: *\r\n"
            "\r\n";
        if (!writeAll(*client, sseHeader)) {
            client->close();
            return;
        }

        std::string initSong;
        std::string initTick;
        uint64_t sVer = 0;
        uint64_t tVer = 0;
        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            initSong = cachedSongJson_;
            initTick = cachedTickJson_;
            sVer = songVersion_;
            tVer = tickVersion_;
        }

        const std::string initFrames =
            "event: song\ndata: " + initSong + "\n\n" +
            "event: tick\ndata: " + initTick + "\n\n";
        if (!writeAll(*client, initFrames)) {
            client->close();
            return;
        }

        {
            std::lock_guard<std::mutex> lock(clientsMutex_);
            sseClients_.push_back({ std::move(client), sVer, tVer });
            connectedClients_.store(static_cast<int>(sseClients_.size()), std::memory_order_relaxed);
        }
        return;
    }

    if (path == "/api/state") {
        const std::string body = buildFullStateJson();
        std::ostringstream resp;
        resp << "HTTP/1.1 200 OK\r\n"
             << "Content-Type: application/json; charset=utf-8\r\n"
             << "Cache-Control: no-store\r\n"
             << "Access-Control-Allow-Origin: *\r\n"
             << "Content-Length: " << body.size() << "\r\n"
             << "Connection: close\r\n\r\n"
             << body;
        writeAll(*client, resp.str());
        client->close();
        return;
    }

    if (path == "/help" || path == "/help/" || path == "/guide") {
        std::string body;
        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            body = helpHtmlDocument_.empty()
                ? std::string("<!doctype html><html><body><h1>MDinabox User Guide</h1></body></html>")
                : helpHtmlDocument_;
        }
        std::ostringstream resp;
        resp << "HTTP/1.1 200 OK\r\n"
             << "Content-Type: text/html; charset=utf-8\r\n"
             << "Cache-Control: no-store\r\n"
             << "Content-Length: " << body.size() << "\r\n"
             << "Connection: close\r\n\r\n"
             << body;
        writeAll(*client, resp.str());
        client->close();
        return;
    }

    const bool isViewRoute = (path == "/" || path == "/index.html" ||
                              path == "/views" || path == "/views/" ||
                              path == "/lyrics" || path == "/chords" ||
                              path == "/sheets" ||
                              path == "/cues" || path == "/live" ||
                              path == "/remote" ||
                              path.rfind("/view/", 0) == 0);
    if (isViewRoute) {
        std::string body;
        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            body = htmlDocument_.empty()
                ? std::string("<!doctype html><html><body><h1>MDinabox Stage Display</h1></body></html>")
                : htmlDocument_;
        }
        std::ostringstream resp;
        resp << "HTTP/1.1 200 OK\r\n"
             << "Content-Type: text/html; charset=utf-8\r\n"
             << "Cache-Control: no-store\r\n"
             << "Content-Length: " << body.size() << "\r\n"
             << "Connection: close\r\n\r\n"
             << body;
        writeAll(*client, resp.str());
        client->close();
        return;
    }

    const std::string notFound =
        "HTTP/1.1 404 Not Found\r\n"
        "Content-Type: text/plain\r\n"
        "Content-Length: 9\r\n"
        "Connection: close\r\n\r\n"
        "Not Found";
    writeAll(*client, notFound);
    client->close();
}

void StageDisplayServer::broadcastLoop() {
    auto lastHeartbeat = std::chrono::steady_clock::now();
    uint64_t seenSongVer = 0;
    uint64_t seenTickVer = 0;

    while (!stopRequested_.load(std::memory_order_acquire)) {
        std::string songJson;
        std::string tickJson;
        uint64_t curSongVer = 0;
        uint64_t curTickVer = 0;

        {
            std::unique_lock<std::mutex> lock(stateMutex_);
            broadcastCv_.wait_for(lock, std::chrono::milliseconds(500), [&]() {
                return stopRequested_.load(std::memory_order_acquire) ||
                       songVersion_ != seenSongVer ||
                       tickVersion_ != seenTickVer;
            });
            if (stopRequested_.load(std::memory_order_acquire)) break;

            curSongVer = songVersion_;
            curTickVer = tickVersion_;
            songJson = cachedSongJson_;
            tickJson = cachedTickJson_;
        }

        const auto now = std::chrono::steady_clock::now();
        const bool sendHeartbeat =
            std::chrono::duration_cast<std::chrono::seconds>(now - lastHeartbeat).count() >= 15;
        if (sendHeartbeat) {
            lastHeartbeat = now;
        }

        seenSongVer = curSongVer;
        seenTickVer = curTickVer;

        std::lock_guard<std::mutex> cLock(clientsMutex_);
        if (sseClients_.empty()) continue;

        auto it = sseClients_.begin();
        while (it != sseClients_.end()) {
            if (!it->socket || !it->socket->isConnected()) {
                it = sseClients_.erase(it);
                continue;
            }

            std::string frame;
            if (it->lastSongVersion != curSongVer) {
                frame += "event: song\ndata: " + songJson + "\n\n";
            }
            if (it->lastTickVersion != curTickVer) {
                frame += "event: tick\ndata: " + tickJson + "\n\n";
            }
            if (frame.empty() && sendHeartbeat) {
                frame = ": keepalive\n\n";
            }

            if (!frame.empty()) {
                if (!writeAll(*it->socket, frame)) {
                    it->socket->close();
                    it = sseClients_.erase(it);
                    continue;
                }
                it->lastSongVersion = curSongVer;
                it->lastTickVersion = curTickVer;
            }
            ++it;
        }
        connectedClients_.store(static_cast<int>(sseClients_.size()), std::memory_order_relaxed);
    }
}

} // namespace tracks
