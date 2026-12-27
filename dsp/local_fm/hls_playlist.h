#pragma once
#include "stream_headers.h"

#include <array>
#include <cstdint>
#include <string_view>

namespace ats::localfm {

enum class HlsQuality : std::uint8_t { Auto, Low, Standard, High };

struct HlsPlaylist {
    enum class Result { Media, Master, Invalid, Unsupported, InitSegment, Encrypted, Range,
                        Discontinuity, Limit, Codec, Drm };
    static constexpr unsigned bodyLimit = 16384;
    static constexpr unsigned segmentLimit = 8 * 1024 * 1024;
    struct Resource { std::string_view uri; StreamRange range; unsigned key = 0; };
    struct Key {
        std::string_view uri;
        std::array<std::uint8_t, 16> iv{};
        bool explicitIv = false;
    };
    struct Segment {
        Resource media;
        std::uint32_t discontinuity;
        unsigned map;
        std::string_view anchor;
        unsigned offsetMs, durationMs;
    };
    struct Variant {
        std::string_view uri, group, codecs;
        unsigned bandwidth = 0;
    };
    std::array<Segment, 64> segments{};
    std::array<Resource, 16> maps{};
    std::array<Key, 16> keys{};
    std::array<Variant, 8> variants{};
    std::string_view variant;
    std::uint32_t sequence = 0;
    unsigned count = 0, targetSeconds = 0, variantCount = 0;
    bool ended = false;

    // The returned views refer to the playlist body.
    Result parse(std::string_view body);
    unsigned select(HlsQuality quality) const;
    unsigned match(const Segment& reference) const;
};

} // namespace ats::localfm
