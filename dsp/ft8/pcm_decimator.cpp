#include "pcm_decimator.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace ats {

PcmDecimator::PcmDecimator(int inputRate) : factor_(inputRate / 12000) {
    if (inputRate != 24000 && inputRate != 48000) throw std::invalid_argument("expected 24 or 48 kHz PCM for decimation");
    constexpr double pi = 3.141592653589793;
    constexpr double cutoffHz = 4500;
    const double cutoff = 2 * cutoffHz / inputRate;
    float sum = 0;
    for (std::size_t i = 0; i < taps; ++i) {
        const double n = static_cast<double>(i) - delay;
        const double sinc = n == 0 ? cutoff : std::sin(pi * cutoff * n) / (pi * n);
        const double window = 0.54 - 0.46 * std::cos(2 * pi * i / (taps - 1));
        coefficients_[i] = static_cast<float>(sinc * window);
        sum += coefficients_[i];
    }
    for (auto& coefficient : coefficients_) coefficient /= sum;
}

void PcmDecimator::reset() {
    history_.fill(0);
    pos_ = phase_ = 0;
    warmup_ = delay;
}

std::optional<std::int16_t> PcmDecimator::push(std::int16_t sample) {
    history_[pos_] = sample;
    if (++pos_ == taps) pos_ = 0;
    if (warmup_) {
        --warmup_;
        return std::nullopt;
    }
    const bool ready = phase_ == 0;
    if (++phase_ == factor_) phase_ = 0;
    if (!ready) return std::nullopt;
    float total = 0;
    auto next = pos_;
    for (const auto coefficient : coefficients_) {
        total += coefficient * history_[next];
        if (++next == taps) next = 0;
    }
    return static_cast<std::int16_t>(std::lround(std::clamp(total, -32768.0f, 32767.0f)));
}

} // namespace ats
