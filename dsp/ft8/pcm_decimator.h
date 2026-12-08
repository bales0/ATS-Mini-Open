#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace ats {

// Linear-phase anti-alias filter for 24 or 48 kHz mono PCM to 12 kHz.
class PcmDecimator {
public:
    static constexpr std::size_t delay = 48; // input samples

    explicit PcmDecimator(int inputRate);
    void reset();
    std::optional<std::int16_t> push(std::int16_t sample);

private:
    static constexpr std::size_t taps = 2 * delay + 1;
    std::array<float, taps> coefficients_{};
    std::array<std::int16_t, taps> history_{};
    std::size_t pos_ = 0;
    std::size_t warmup_ = delay;
    std::size_t phase_ = 0;
    const std::size_t factor_;
};

} // namespace ats
