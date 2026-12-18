#pragma once

#include <string>
#include <optional>

namespace tracks {

struct SongTrack {
    std::optional<int64_t> id;
    std::string name;
    std::string filePath;
    int outputChannel = 1; // 0-indexed (default Ch 2 / Right; Click & Guide default to Ch 1 / Left)
    bool stereoOutput = false; // default mono sum on Ch 2 (Right) until changed; true = stereo pair [ch, ch+1]
    float gain = 1.0f;
    bool muted = false;
    std::string trackKey;
    int numChannels = 0; // 1 = Mono, 2 = Stereo, 0 = Unknown
};

} // namespace tracks
