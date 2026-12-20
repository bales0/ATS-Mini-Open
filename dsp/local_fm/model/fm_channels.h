#pragma once

#include "fm_waveform.h"
#include <array>
#include <initializer_list>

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

constexpr bool canModulateChannel(std::uint32_t hz, unsigned deviation) {
    const auto carrier = channelCarrier(hz).hz;
    return carrier > deviation && carrier + deviation < FmWaveform::serialRate / 2;
}

enum class FmChannelOrder { Spectrum, CcirFirst, OirtFirst };

// Relative voltage of the fundamental image for the 1-bit I2S output with a
// rectangular bit pulse. This ranks the ideal signal before the board's RF coupling.
constexpr double imageStrength(std::uint32_t hz) {
    if (!hz) return 0;
    constexpr double pi = 3.141592653589793;
    const auto phase = hz % FmWaveform::serialRate;
    const auto folded = phase <= FmWaveform::serialRate / 2 ? phase : FmWaveform::serialRate - phase;
    const double x = pi * folded / FmWaveform::serialRate;
    const double xx = x * x;
    return x * (1 - xx * (1.0 / 6 - xx * (1.0 / 120 - xx * (1.0 / 5040 - xx / 362880)))) /
           (pi * hz / FmWaveform::serialRate);
}

inline constexpr unsigned rankedChannelCount = [] {
    unsigned count = 0;
    for (bool oirt : {false, true}) {
        const auto grid = channelGrid(oirt);
        for (auto hz = grid.first; hz <= grid.last; hz += grid.step)
            if (canModulateChannel(hz, 45000)) ++count;
    }
    return count;
}();

inline constexpr auto spectrumChannels = [] {
    std::array<std::uint32_t, rankedChannelCount> result{};
    unsigned count = 0;
    for (bool oirt : {false, true}) {
        const auto grid = channelGrid(oirt);
        for (auto hz = grid.first; hz <= grid.last; hz += grid.step) {
            if (!canModulateChannel(hz, 45000)) continue;
            const auto strength = imageStrength(hz);
            unsigned index = count++;
            while (index && strength > imageStrength(result[index - 1])) {
                result[index] = result[index - 1];
                --index;
            }
            result[index] = hz;
        }
    }
    return result;
}();

constexpr std::uint32_t rankedChannel(unsigned index, FmChannelOrder order = FmChannelOrder::Spectrum) {
    if (index >= spectrumChannels.size()) return 0;
    if (order == FmChannelOrder::Spectrum) return spectrumChannels[index];
    bool oirt = order == FmChannelOrder::OirtFirst;
    for (unsigned pass = 0; pass < 2; ++pass, oirt = !oirt)
        for (auto hz : spectrumChannels) {
            if (!channelGrid(oirt).contains(hz)) continue;
            if (!index) return hz;
            --index;
        }
    return 0;
}

} // namespace ats::localfm
