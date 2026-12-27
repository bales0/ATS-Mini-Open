#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace ats::localfm {

bool validStreamUrl(std::string_view url);

struct StreamRange {
    std::uint64_t offset = 0;
    std::uint32_t length = 0;
    bool operator==(const StreamRange& other) const { return offset == other.offset && length == other.length; }
};

struct FrameAudioConfig {
    unsigned channels = 0, skip = 0;
    unsigned coreRate = 0, coreChannels = 0, outputRate = 0;
};

struct StreamHeaders {
    static constexpr std::size_t maxUrl = 512;
    enum class Content { Mp3, Aac, Ogg, Flac, FlacFrames, OpusFrames, Ts, Playlist, AacFrames, Wave, L16, Unsupported };

    bool add(std::string_view key, std::string_view value);
    bool matchesRange(StreamRange range) const;
    Content content(std::string_view url = {}) const;

    std::array<char, maxUrl + 1> location{};
    std::array<char, 97> station{};
    std::array<char, 81> mime{};
    std::uint32_t interval = 0;
    unsigned pcmRate = 0, pcmChannels = 0;
    std::uint32_t retryAfter = 0;
    std::size_t bytes = 0;
    std::uint64_t rangeFirst = 0, rangeLast = 0, contentLength = 0;
    bool hasInterval = false;
    bool hasRange = false, hasLength = false;
};

using StreamUrl = std::array<char, StreamHeaders::maxUrl + 1>;
bool resolveStreamUrl(std::string_view origin, std::string_view target, StreamUrl& url);
bool playlistStreamUrl(std::string_view origin, std::string_view playlist, StreamUrl& url);

} // namespace ats::localfm
