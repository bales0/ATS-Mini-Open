#pragma once

#include "fm_waveform.h"

namespace ats::localfm {

struct FmChannelGrid {
    std::uint32_t first, last;
    static constexpr std::uint32_t step = 200000;

    constexpr bool contains(std::uint32_t hz) const {
        return hz >= first && hz <= last && (hz - first) % step == 0;
    }
};

constexpr FmChannelGrid channelGrid(bool oirt) {
    return oirt ? FmChannelGrid{65800000, 74000000} : FmChannelGrid{87500000, 99900000};
}

constexpr std::uint32_t defaultChannel(bool oirt) {
    return oirt ? channelGrid(true).first : 99100000;
}

struct FmCarrier {
    std::uint32_t hz;
    bool inverted;
};

constexpr FmCarrier channelCarrier(std::uint32_t hz) {
    const bool oirt = channelGrid(true).contains(hz);
    if (!oirt && !channelGrid(false).contains(hz)) return {};
    constexpr std::int64_t image = 2 * FmWaveform::serialRate;
    const auto offset = std::int64_t(hz) - image;
    return {static_cast<std::uint32_t>(oirt ? -offset : offset), oirt};
}

} // namespace ats::localfm
