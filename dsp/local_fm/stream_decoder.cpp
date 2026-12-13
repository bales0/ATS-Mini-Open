#include "stream_decoder.h"

namespace ats::localfm {

StreamDecoder::StreamDecoder(std::int16_t* ring, std::size_t capacity, std::size_t prefill, PreEmphasis emphasis)
    : pcm_(ring, capacity), prefill_(prefill), emphasis_(emphasis) {}

void StreamDecoder::start(std::uint32_t interval) {
    stop();
    icy_.reset(interval);
    mp3_.reset();
    fault_ = false;
    active_ = true;
}

void StreamDecoder::stop() {
    pcm_.stop();
    rate_ = channels_ = 0;
    active_ = false;
}

std::size_t StreamDecoder::push(const std::uint8_t* input, std::size_t bytes) {
    if (!active_ || fault_) return 0;
    return icy_.push(input, bytes, [](void* decoder, const std::uint8_t* data, std::size_t count) {
        return static_cast<Mp3Stream*>(decoder)->push(data, count);
    }, &mp3_);
}

bool StreamDecoder::finish() {
    if (!active_ || !icy_.complete()) {
        fault_ = true;
        return false;
    }
    mp3_.finish();
    return true;
}

StreamDecoder::Step StreamDecoder::step() {
    if (!active_ || fault_ || pcm_.state() == PcmState::Underrun) return Step::Invalid;
    const auto result = mp3_.step([](void* decoder, const std::int16_t* samples, std::size_t frames,
                                    unsigned rate, unsigned channels) {
        return static_cast<StreamDecoder*>(decoder)->accept(samples, frames, rate, channels);
    }, this);
    if (fault_ || result == Step::Invalid) {
        pcm_.stop();
        fault_ = true;
        return Step::Invalid;
    }
    if (result == Step::End) {
        pcm_.finish();
        if (pcm_.queued()) return Step::Backpressure;
    }
    return result;
}

std::size_t StreamDecoder::accept(const std::int16_t* samples, std::size_t frames, unsigned rate, unsigned channels) {
    if (rate != rate_ || channels != channels_) {
        pcm_.finish();
        if (pcm_.queued()) return 0;
        if (!pcm_.start(rate, channels, prefill_, emphasis_)) {
            fault_ = true;
            return 0;
        }
        rate_ = rate;
        channels_ = channels;
    }
    return pcm_.push(samples, frames);
}

} // namespace ats::localfm
