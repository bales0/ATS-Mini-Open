#pragma once

#include <array>
#include <cstdint>
#include <string_view>

namespace ats::localfm {

struct HlsPlaylist {
    enum class Result { Media, Master, Invalid, Unsupported, InitSegment, Encrypted };
    static constexpr unsigned bodyLimit = 16384;
    std::array<std::string_view, 64> segments{};
    std::string_view variant, init;
    std::uint32_t sequence = 0;
    unsigned count = 0, targetSeconds = 0;
    bool ended = false;

    // The returned views refer to the playlist body.
    Result parse(std::string_view body);
};

} // namespace ats::localfm
