#pragma once

#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace tracks {

enum class StemSplitMode {
    FourStems = 4, // Drums, Bass, Other, Vocals (htdemucs)
    SixStems = 6   // Drums, Bass, Guitar, Piano, Other, Vocals (htdemucs_6s)
};

struct StemExtractionProgress {
    int percent = 0; // 0..100
    std::string message;
};

struct StemExtractionResult {
    bool success = false;
    bool cancelled = false;
    std::string outputDir;
    std::string title;
    std::string error;
};

struct StemProtocolEvent {
    enum class Type { Unknown, Title, Progress, Done, Error };
    Type type = Type::Unknown;
    int percent = 0;
    std::string text;
};

class YouTubeStemService {
public:
    YouTubeStemService() = default;
    ~YouTubeStemService();

    YouTubeStemService(const YouTubeStemService&) = delete;
    YouTubeStemService& operator=(const YouTubeStemService&) = delete;

    static bool isValidYouTubeUrl(const std::string& rawUrl);
    static bool isExtractorAvailable();
    static std::vector<std::string> getExpectedStemFilenames(StemSplitMode mode);
    static StemProtocolEvent parseProtocolLine(const std::string& line);
    static std::string createStagingDirectory();
    static void cleanupStagingDirectory(const std::string& dirPath);

    bool isRunning() const { return running_.load(std::memory_order_acquire); }

    bool startUrlExtraction(const std::string& url,
                            const std::string& outputDir,
                            std::function<void(const StemExtractionProgress&)> onProgress,
                            std::function<void(const std::string&)> onTitle,
                            std::function<void(const StemExtractionResult&)> onComplete,
                            StemSplitMode mode = StemSplitMode::FourStems);

    bool startFileExtraction(const std::string& inputFilePath,
                             const std::string& outputDir,
                             std::function<void(const StemExtractionProgress&)> onProgress,
                             std::function<void(const std::string&)> onTitle,
                             std::function<void(const StemExtractionResult&)> onComplete,
                             StemSplitMode mode = StemSplitMode::FourStems);

    void cancel();

private:
    bool startWorker(const std::vector<std::string>& extraArgs,
                     const std::string& outputDir,
                     StemSplitMode mode,
                     std::function<void(const StemExtractionProgress&)> onProgress,
                     std::function<void(const std::string&)> onTitle,
                     std::function<void(const StemExtractionResult&)> onComplete);

    void terminateChildProcess(bool forceKill);

    std::atomic<bool> running_{false};
    std::atomic<bool> cancelRequested_{false};
    std::mutex pidMutex_;
    int childPid_ = -1;
    std::thread workerThread_;
};

} // namespace tracks
