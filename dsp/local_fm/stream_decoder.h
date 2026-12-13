#pragma once

#include "icy_stream.h"
#include "mp3_stream.h"
#include "pcm_transport.h"

namespace ats::localfm {

// Each operation runs on the same worker. A reader must service the PCM ring before pumping again.
class StreamDecoder {
public:
    using Step = Mp3Stream::Step;

    StreamDecoder(std::int16_t* ring, std::size_t capacity, std::size_t prefill, PreEmphasis emphasis);
    void start(std::uint32_t interval);
    void stop();
    std::size_t push(const std::uint8_t* input, std::size_t bytes);
    bool finish();
    Step step();
    std::size_t read(std::int16_t* samples, std::size_t frames) { return pcm_.read(samples, frames); }
    const PcmTransport& pcm() const { return pcm_; }
    const Mp3Stream& mp3() const { return mp3_; }
    std::string_view title() const { return icy_.title(); }

private:
    std::size_t accept(const std::int16_t* samples, std::size_t frames, unsigned rate, unsigned channels);

    PcmTransport pcm_;
    const std::size_t prefill_;
    const PreEmphasis emphasis_;
    IcyStream icy_;
    Mp3Stream mp3_;
    unsigned rate_ = 0, channels_ = 0;
    bool active_ = false, fault_ = false;
};

} // namespace ats::localfm
