#include "fm_waveform.h"

namespace ats::localfm {
namespace {

constexpr unsigned phaseBits = 10;
static_assert(FmWaveform::phaseCount == 1u << phaseBits);

std::uint32_t advance(unsigned hz) {
    return static_cast<std::uint32_t>(((std::uint64_t(hz) << 32) + FmWaveform::serialRate / 2) /
                                      FmWaveform::serialRate);
}

} // namespace

bool FmWaveform::configure(std::uint32_t* table, std::size_t capacity, unsigned carrier, unsigned deviation,
                           bool inverted) {
    table_ = nullptr;
    if (!table || capacity < tableWords || carrier >= serialRate / 2 || deviation >= carrier ||
        deviation >= serialRate / 2 - carrier) return false;
    centerAdvance_ = advance(carrier);
    const auto deviationStep = static_cast<std::int32_t>(advance(deviation));
    deviationAdvance_ = inverted ? -deviationStep : deviationStep;
    phase_ = remainder_ = 0;
    constexpr int half = (deviationBins - 1) / 2;
    for (int bin = -half; bin <= half; ++bin) {
        const auto step = static_cast<std::uint32_t>(centerAdvance_ + std::int64_t(deviationAdvance_) * bin / half);
        for (unsigned index = 0; index < phaseCount; ++index) {
            std::uint32_t phase = index << (32 - phaseBits);
            phase += 1u << (31 - phaseBits);
            std::uint32_t word = 0;
            for (unsigned bit = 0; bit < 32; ++bit) {
                word = (word << 1) | (phase >> 31);
                phase += step;
            }
            table[(bin + half) * phaseCount + index] = word;
        }
    }
    table_ = table;
    return true;
}

FmWaveform::Packed FmWaveform::pack(const std::int16_t* pcm, std::size_t frames,
                                  std::uint32_t* output, std::size_t capacity) {
    Packed result{0, 0};
    if (!table_ || !pcm || !output) return result;
    while (result.pcm < frames) {
        const unsigned clocks = remainder_ + wordsPerSecond;
        const unsigned words = clocks / pcmRate;
        if (words > capacity - result.words) break;
        const auto sample = pcm[result.pcm++];
        const unsigned bin = ((static_cast<int>(sample) + 32768) * (deviationBins - 1) + 32768) / 65536;
        const auto* patterns = table_ + bin * phaseCount;
        const auto step = static_cast<std::uint32_t>(centerAdvance_ + std::int64_t(deviationAdvance_) * sample / 32768);
        const auto wordAdvance = step << 5;
        for (unsigned i = 0; i < words; ++i) {
            output[result.words++] = patterns[phase_ >> (32 - phaseBits)];
            phase_ += wordAdvance;
        }
        remainder_ = clocks % pcmRate;
    }
    return result;
}

} // namespace ats::localfm
