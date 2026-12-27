#pragma once

#include "../../third_party/minimp3/minimp3.h"

#include <array>
#include <cstddef>
#include <cstdint>

namespace ats::localfm {

std::size_t mp3FrameSize(const std::uint8_t* header);

class Mp3Stream {
public:
    using Sink = std::size_t (*)(void*, const std::int16_t*, std::size_t frames, unsigned rate, unsigned channels);
    enum class Step { Input, Progress, Backpressure, End, Invalid };

    void reset();
    std::size_t push(const std::uint8_t* input, std::size_t bytes);
    void finish() { eof_ = true; }
    Step step(Sink sink, void* context);
    std::uint64_t frames() const { return frames_; }
    unsigned bitrate() const { return bitrate_; }

private:
    mp3dec_t decoder_{};
    std::array<std::uint8_t, 8192> input_{};
    std::array<std::int16_t, MINIMP3_MAX_SAMPLES_PER_FRAME> output_{};
    std::size_t begin_ = 0, end_ = 0, pending_ = 0, cursor_ = 0, tagLeft_ = 0;
    std::size_t skipped_ = 0;
    std::uint64_t frames_ = 0;
    unsigned rate_ = 0, channels_ = 0, bitrate_ = 0;
    bool eof_ = false, synchronized_ = false, invalid_ = false;
};

} // namespace ats::localfm
