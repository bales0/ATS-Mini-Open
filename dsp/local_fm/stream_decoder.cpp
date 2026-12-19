#include "stream_decoder.h"

namespace ats::localfm {

using Content = StreamHeaders::Content;

StreamDecoder::StreamDecoder(std::int16_t* ring, std::size_t capacity, std::size_t prefill, PreEmphasis emphasis)
    : pcm_(ring, capacity), prefill_(prefill), emphasis_(emphasis) {}

bool StreamDecoder::start(std::uint32_t interval, Content kind) {
    stop();
    icy_.reset(interval);
#ifdef ATS_INET_AAC
    kind_ = kind;
    if (kind == Content::Aac && !aac_.start()) return false;
    if ((kind == Content::Ogg || kind == Content::Flac || kind == Content::FlacFrames || kind == Content::Ts) &&
        !container_.start(kind)) return false;
#else
    if (kind != Content::Mp3) return false;
#endif
    if (kind == Content::Mp3) mp3_.reset();
    fault_ = false;
    active_ = true;
    return true;
}

void StreamDecoder::stop() {
#ifdef ATS_INET_AAC
    aac_.stop();
    container_.stop();
#endif
    pcm_.stop();
    rate_ = channels_ = 0;
    active_ = false;
}

std::size_t StreamDecoder::push(const std::uint8_t* input, std::size_t bytes) {
    if (!active_ || fault_) return 0;
#ifdef ATS_INET_AAC
    if (kind_ == Content::Aac) return icy_.push(input, bytes, [](void* decoder, const std::uint8_t* data, std::size_t count) {
        return static_cast<AacStream*>(decoder)->push(data, count);
    }, &aac_);
    if (kind_ != Content::Mp3) return icy_.push(input, bytes, [](void* decoder, const std::uint8_t* data, std::size_t count) {
        return static_cast<ContainerStream*>(decoder)->push(data, count);
    }, &container_);
#endif
    return icy_.push(input, bytes, [](void* decoder, const std::uint8_t* data, std::size_t count) {
        return static_cast<Mp3Stream*>(decoder)->push(data, count);
    }, &mp3_);
}

bool StreamDecoder::finish() {
    if (!active_ || !icy_.complete()) {
        fault_ = true;
        return false;
    }
#ifdef ATS_INET_AAC
    if (kind_ == Content::Aac) aac_.finish();
    else if (kind_ != Content::Mp3) container_.finish();
    else
#endif
        mp3_.finish();
    return true;
}

StreamDecoder::Step StreamDecoder::step() {
    if (!active_ || fault_ || pcm_.state() == PcmState::Underrun) return Step::Invalid;
    const auto sink = [](void* decoder, const std::int16_t* samples, std::size_t frames,
                                    unsigned rate, unsigned channels) {
        return static_cast<StreamDecoder*>(decoder)->accept(samples, frames, rate, channels);
    };
#ifdef ATS_INET_AAC
    const auto result = kind_ == Content::Mp3 ? mp3_.step(sink, this) :
                        kind_ == Content::Aac ? aac_.step(sink, this) : container_.step(sink, this);
#else
    const auto result = mp3_.step(sink, this);
#endif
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

unsigned StreamDecoder::bitrate() const {
#ifdef ATS_INET_AAC
    if (kind_ == Content::Aac) return aac_.bitrate();
    if (kind_ != Content::Mp3) return container_.bitrate();
#endif
    return mp3_.bitrate();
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
