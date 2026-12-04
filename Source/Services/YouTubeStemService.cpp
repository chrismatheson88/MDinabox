#include "YouTubeStemService.h"
#include "AudioAttachmentService.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>

#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

namespace fs = std::filesystem;

namespace tracks {

namespace {

std::string trimWhitespace(const std::string& s) {
    size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) ++start;
    size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) --end;
    return s.substr(start, end - start);
}

std::string toLowerCopy(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

} // namespace

YouTubeStemService::~YouTubeStemService() {
    cancel();
    if (workerThread_.joinable()) {
        // Give SIGTERM a brief chance, then force-kill if still alive so destructor never stalls.
        for (int i = 0; i < 15 && running_.load(std::memory_order_acquire); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        if (running_.load(std::memory_order_acquire)) {
            terminateChildProcess(true);
        }
        workerThread_.join();
    }
}

bool YouTubeStemService::isValidYouTubeUrl(const std::string& rawUrl) {
    std::string url = trimWhitespace(rawUrl);
    if (url.empty()) return false;

    std::string lower = toLowerCopy(url);
    size_t schemeEnd = 0;
    if (lower.rfind("https://", 0) == 0) {
        schemeEnd = 8;
    } else if (lower.rfind("http://", 0) == 0) {
        schemeEnd = 7;
    } else {
        return false;
    }

    size_t pathStart = lower.find('/', schemeEnd);
    std::string hostPort = (pathStart == std::string::npos)
                               ? lower.substr(schemeEnd)
                               : lower.substr(schemeEnd, pathStart - schemeEnd);
    size_t colonPos = hostPort.find(':');
    std::string host = (colonPos == std::string::npos) ? hostPort : hostPort.substr(0, colonPos);

    const bool isYoutuBe = (host == "youtu.be" || host == "www.youtu.be");
    const bool isYouTube = (host == "youtube.com" || host == "www.youtube.com" ||
                            host == "m.youtube.com" || host == "music.youtube.com");
    if (!isYoutuBe && !isYouTube) {
        return false;
    }

    if (pathStart == std::string::npos) {
        return false;
    }
    std::string rest = url.substr(pathStart);
    if (isYoutuBe) {
        // Need "/<video_id>"
        size_t qPos = rest.find_first_of("?#");
        std::string pathOnly = (qPos == std::string::npos) ? rest : rest.substr(0, qPos);
        return pathOnly.size() > 1 && pathOnly[0] == '/';
    }

    std::string lowerRest = toLowerCopy(rest);
    if (lowerRest.rfind("/watch", 0) == 0) {
        return lowerRest.find("?v=") != std::string::npos ||
               lowerRest.find("&v=") != std::string::npos;
    }
    if (lowerRest.rfind("/shorts/", 0) == 0 && rest.size() > 8) return true;
    if (lowerRest.rfind("/live/", 0) == 0 && rest.size() > 6) return true;
    if (lowerRest.rfind("/embed/", 0) == 0 && rest.size() > 7) return true;
    return false;
}

bool YouTubeStemService::isExtractorAvailable() {
    const auto root = AudioAttachmentService::getProjectRoot();
    std::error_code ec;
    return fs::exists(root / ".venv" / "bin" / "python3", ec) &&
           fs::exists(root / "scripts" / "youtube_stem_extractor.py", ec);
}

std::vector<std::string> YouTubeStemService::getExpectedStemFilenames(StemSplitMode mode) {
    if (mode == StemSplitMode::SixStems) {
        return { "Drums.flac", "Bass.flac", "Guitar.flac", "Piano.flac", "Other.flac", "Vocals.flac" };
    }
    return { "Drums.flac", "Bass.flac", "Other.flac", "Vocals.flac" };
}

StemProtocolEvent YouTubeStemService::parseProtocolLine(const std::string& rawLine) {
    StemProtocolEvent ev;
    std::string line = trimWhitespace(rawLine);
    if (line.empty()) return ev;

    if (line.rfind("TITLE ", 0) == 0) {
        ev.type = StemProtocolEvent::Type::Title;
        ev.text = trimWhitespace(line.substr(6));
        return ev;
    }
    if (line.rfind("DONE ", 0) == 0) {
        ev.type = StemProtocolEvent::Type::Done;
        ev.text = trimWhitespace(line.substr(5));
        return ev;
    }
    if (line.rfind("ERR ", 0) == 0) {
        ev.type = StemProtocolEvent::Type::Error;
        ev.text = trimWhitespace(line.substr(4));
        return ev;
    }
    if (line.rfind("PROGRESS ", 0) == 0) {
        std::string rest = trimWhitespace(line.substr(9));
        size_t sp = rest.find(' ');
        std::string pctStr = (sp == std::string::npos) ? rest : rest.substr(0, sp);
        std::string msg = (sp == std::string::npos) ? "" : trimWhitespace(rest.substr(sp + 1));
        try {
            int pct = std::stoi(pctStr);
            ev.type = StemProtocolEvent::Type::Progress;
            ev.percent = std::clamp(pct, 0, 100);
            ev.text = msg;
        } catch (...) {
            ev.type = StemProtocolEvent::Type::Unknown;
        }
        return ev;
    }
    return ev;
}

std::string YouTubeStemService::createStagingDirectory() {
    std::error_code ec;
    fs::path base = fs::temp_directory_path(ec) / "tracks_youtube_stems";
    fs::create_directories(base, ec);

    std::random_device rd;
    std::mt19937_64 gen(rd());
    std::uniform_int_distribution<uint64_t> dist;
    auto nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                     std::chrono::system_clock::now().time_since_epoch())
                     .count();

    std::ostringstream oss;
    oss << "stems_" << nowMs << "_" << std::hex << (dist(gen) & 0xFFFFFFFFULL);
    fs::path dir = base / oss.str();
    fs::create_directories(dir, ec);
    return dir.string();
}

void YouTubeStemService::cleanupStagingDirectory(const std::string& dirPath) {
    if (dirPath.empty()) return;
    std::error_code ec;
    fs::path p(dirPath);
    fs::path base = fs::temp_directory_path(ec) / "tracks_youtube_stems";
    // Safety guard: only recursively remove directories inside tracks_youtube_stems temp root
    auto normP = fs::weakly_canonical(p, ec);
    auto normBase = fs::weakly_canonical(base, ec);
    if (!ec && !normP.empty() && !normBase.empty()) {
        std::string ps = normP.string();
        std::string bs = normBase.string();
        if (ps.size() > bs.size() && ps.rfind(bs, 0) == 0) {
            fs::remove_all(normP, ec);
        }
    }
}

bool YouTubeStemService::startUrlExtraction(const std::string& url,
                                            const std::string& outputDir,
                                            std::function<void(const StemExtractionProgress&)> onProgress,
                                            std::function<void(const std::string&)> onTitle,
                                            std::function<void(const StemExtractionResult&)> onComplete,
                                            StemSplitMode mode) {
    std::string trimmed = trimWhitespace(url);
    if (!isValidYouTubeUrl(trimmed)) {
        if (onComplete) {
            StemExtractionResult res;
            res.error = "Please enter a valid YouTube link (youtube.com or youtu.be).";
            onComplete(res);
        }
        return false;
    }
    const std::string stemCountStr = (mode == StemSplitMode::SixStems) ? "6" : "4";
    return startWorker({"--url", trimmed, "--stems", stemCountStr},
                       outputDir, mode, std::move(onProgress), std::move(onTitle), std::move(onComplete));
}

bool YouTubeStemService::startFileExtraction(const std::string& inputFilePath,
                                             const std::string& outputDir,
                                             std::function<void(const StemExtractionProgress&)> onProgress,
                                             std::function<void(const std::string&)> onTitle,
                                             std::function<void(const StemExtractionResult&)> onComplete,
                                             StemSplitMode mode) {
    std::error_code ec;
    if (inputFilePath.empty() || !fs::exists(inputFilePath, ec)) {
        if (onComplete) {
            StemExtractionResult res;
            res.error = "Input audio file not found.";
            onComplete(res);
        }
        return false;
    }
    const std::string stemCountStr = (mode == StemSplitMode::SixStems) ? "6" : "4";
    return startWorker({"--input-file", inputFilePath, "--stems", stemCountStr},
                       outputDir, mode, std::move(onProgress), std::move(onTitle), std::move(onComplete));
}

void YouTubeStemService::terminateChildProcess(bool forceKill) {
    std::lock_guard<std::mutex> lock(pidMutex_);
    if (childPid_ > 0) {
        int sig = forceKill ? SIGKILL : SIGTERM;
        ::kill(-childPid_, sig);
        ::kill(childPid_, sig);
    }
}

void YouTubeStemService::cancel() {
    cancelRequested_.store(true, std::memory_order_release);
    terminateChildProcess(false);
}

bool YouTubeStemService::startWorker(const std::vector<std::string>& extraArgs,
                                     const std::string& outputDir,
                                     StemSplitMode mode,
                                     std::function<void(const StemExtractionProgress&)> onProgress,
                                     std::function<void(const std::string&)> onTitle,
                                     std::function<void(const StemExtractionResult&)> onComplete) {
    if (running_.load(std::memory_order_acquire)) {
        return false;
    }
    if (workerThread_.joinable()) {
        workerThread_.join();
    }

    const auto root = AudioAttachmentService::getProjectRoot();
    const fs::path pythonPath = root / ".venv" / "bin" / "python3";
    const fs::path scriptPath = root / "scripts" / "youtube_stem_extractor.py";
    std::error_code ec;
    if (!fs::exists(pythonPath, ec) || !fs::exists(scriptPath, ec)) {
        if (onComplete) {
            StemExtractionResult res;
            res.error = "Stem extractor environment not found (.venv/bin/python3 or scripts/youtube_stem_extractor.py).";
            onComplete(res);
        }
        return false;
    }

    running_.store(true, std::memory_order_release);
    cancelRequested_.store(false, std::memory_order_release);

    workerThread_ = std::thread([this,
                                 pythonStr = pythonPath.string(),
                                 scriptStr = scriptPath.string(),
                                 extraArgs,
                                 outputDir,
                                 mode,
                                 onProgress = std::move(onProgress),
                                 onTitle = std::move(onTitle),
                                 onComplete = std::move(onComplete)]() {
        StemExtractionResult result;
        result.outputDir = outputDir;

        int pipeFds[2] = {-1, -1};
        if (::pipe(pipeFds) != 0) {
            result.error = "Failed to create worker pipe.";
            running_.store(false, std::memory_order_release);
            if (onComplete) onComplete(result);
            return;
        }

        // Mark pipe ends close-on-exec so no unrelated descriptors leak into the child
        ::fcntl(pipeFds[0], F_SETFD, FD_CLOEXEC);
        ::fcntl(pipeFds[1], F_SETFD, FD_CLOEXEC);

        std::vector<std::string> argStorage;
        argStorage.push_back(pythonStr);
        argStorage.push_back("-u");
        argStorage.push_back(scriptStr);
        for (const auto& a : extraArgs) {
            argStorage.push_back(a);
        }
        argStorage.push_back("--output-dir");
        argStorage.push_back(outputDir);

        std::vector<char*> argv;
        argv.reserve(argStorage.size() + 1);
        for (auto& s : argStorage) {
            argv.push_back(s.data());
        }
        argv.push_back(nullptr);

        // Capture stderr to a temp file outside outputDir so crashes surface real diagnostics
        // without polluting outputDir (which must contain only Drums.wav and Instruments.wav).
        std::string stderrLogPath = outputDir + ".stderr.log";

        // Use posix_spawn (safe in multi-threaded macOS JUCE apps, unlike fork())
        posix_spawn_file_actions_t fileActions;
        ::posix_spawn_file_actions_init(&fileActions);
        ::posix_spawn_file_actions_addopen(&fileActions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
        ::posix_spawn_file_actions_adddup2(&fileActions, pipeFds[1], STDOUT_FILENO);
        ::posix_spawn_file_actions_addopen(&fileActions, STDERR_FILENO, stderrLogPath.c_str(),
                                           O_WRONLY | O_CREAT | O_TRUNC, 0600);
        ::posix_spawn_file_actions_addclose(&fileActions, pipeFds[0]);
        ::posix_spawn_file_actions_addclose(&fileActions, pipeFds[1]);

        posix_spawnattr_t spawnAttr;
        ::posix_spawnattr_init(&spawnAttr);
        ::posix_spawnattr_setflags(&spawnAttr, POSIX_SPAWN_SETPGROUP);
        ::posix_spawnattr_setpgroup(&spawnAttr, 0);

        pid_t pid = -1;
        int spawnErr = ::posix_spawn(&pid, pythonStr.c_str(), &fileActions, &spawnAttr, argv.data(), environ);
        ::posix_spawn_file_actions_destroy(&fileActions);
        ::posix_spawnattr_destroy(&spawnAttr);

        if (spawnErr != 0 || pid <= 0) {
            ::close(pipeFds[0]);
            ::close(pipeFds[1]);
            result.error = "Failed to spawn stem extractor process.";
            running_.store(false, std::memory_order_release);
            if (onComplete) onComplete(result);
            return;
        }

        // Parent process
        ::close(pipeFds[1]);
        {
            std::lock_guard<std::mutex> lock(pidMutex_);
            childPid_ = static_cast<int>(pid);
        }

        if (cancelRequested_.load(std::memory_order_acquire)) {
            terminateChildProcess(false);
        }

        FILE* fp = ::fdopen(pipeFds[0], "r");
        std::string doneDir;
        std::string lastError;
        if (fp != nullptr) {
            char buf[2048];
            while (std::fgets(buf, sizeof(buf), fp) != nullptr) {
                auto ev = parseProtocolLine(buf);
                switch (ev.type) {
                    case StemProtocolEvent::Type::Title:
                        result.title = ev.text;
                        if (onTitle) onTitle(ev.text);
                        break;
                    case StemProtocolEvent::Type::Progress:
                        if (onProgress) onProgress({ev.percent, ev.text});
                        break;
                    case StemProtocolEvent::Type::Done:
                        doneDir = ev.text;
                        break;
                    case StemProtocolEvent::Type::Error:
                        lastError = ev.text;
                        break;
                    case StemProtocolEvent::Type::Unknown:
                        break;
                }
            }
            std::fclose(fp);
        } else {
            ::close(pipeFds[0]);
        }

        int waitStatus = 0;
        ::waitpid(pid, &waitStatus, 0);
        {
            std::lock_guard<std::mutex> lock(pidMutex_);
            childPid_ = -1;
        }

        const bool wasCancelled = cancelRequested_.load(std::memory_order_acquire);
        if (wasCancelled) {
            result.cancelled = true;
            result.success = false;
            result.error = "Stem extraction cancelled.";
        } else {
            const bool exitedZero = WIFEXITED(waitStatus) && WEXITSTATUS(waitStatus) == 0;
            const fs::path outPath = doneDir.empty() ? fs::path(outputDir) : fs::path(doneDir);
            std::error_code fileEc;
            const auto expectedFiles = getExpectedStemFilenames(mode);
            bool allExpectedExist = true;
            for (const auto& fname : expectedFiles) {
                if (!fs::exists(outPath / fname, fileEc)) {
                    allExpectedExist = false;
                    break;
                }
            }
            if (exitedZero && allExpectedExist) {
                result.success = true;
                result.outputDir = outPath.string();
            } else {
                result.success = false;
                if (!lastError.empty()) {
                    result.error = lastError;
                } else {
                    std::string stderrSnippet;
                    std::ifstream errIn(stderrLogPath);
                    std::string errLine;
                    while (std::getline(errIn, errLine)) {
                        std::string trimmed = trimWhitespace(errLine);
                        if (!trimmed.empty() && trimmed.rfind("Warning:", 0) != 0) {
                            stderrSnippet = trimmed;
                        }
                    }
                    if (WIFSIGNALED(waitStatus)) {
                        result.error = "Stem extractor terminated by signal " +
                                       std::to_string(WTERMSIG(waitStatus)) +
                                       (stderrSnippet.empty() ? "." : (": " + stderrSnippet));
                    } else if (!stderrSnippet.empty()) {
                        result.error = "Stem extraction failed: " + stderrSnippet;
                    } else {
                        result.error = "Stem extraction failed before generating all expected FLAC stems.";
                    }
                }
            }
        }

        std::error_code logEc;
        fs::remove(stderrLogPath, logEc);

        running_.store(false, std::memory_order_release);
        if (onComplete) {
            onComplete(result);
        }
    });

    return true;
}

} // namespace tracks
