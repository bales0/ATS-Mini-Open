#pragma once

#include <cstddef>
#include <cstdint>

namespace ats::localfm {

// Packs PCM into serial waveform words for host inspection or DMA output.
class FmWaveform {
public:
    static constexpr unsigned serialRate = 40000000;
    static constexpr unsigned pcmRate = 48000;
    static constexpr unsigned wordsPerSecond = serialRate / 32;
    static constexpr unsigned phaseCount = 1024;
    static constexpr unsigned deviationBins = 33;
    static constexpr std::size_t tableWords = phaseCount * deviationBins;

    struct Packed {
        std::size_t pcm;
        std::size_t words;
    };

    bool configure(std::uint32_t* table, std::size_t capacity, unsigned carrierHz, unsigned deviationHz,
                   bool inverted = false);
    // Packs 32 serial bits per word, most significant bit first. A PCM frame is consumed atomically.
    Packed pack(const std::int16_t* pcm, std::size_t frames, std::uint32_t* output, std::size_t capacity);

private:
    const std::uint32_t* table_ = nullptr;
    std::uint32_t centerAdvance_ = 0, phase_ = 0;
    std::int32_t deviationAdvance_ = 0;
    unsigned remainder_ = 0;
};

} // namespace ats::localfm
