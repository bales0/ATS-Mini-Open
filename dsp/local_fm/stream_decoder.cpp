#include "stream_decoder.h"

namespace ats::localfm {

using Content = StreamHeaders::Content;

static bool usesPcm(Content kind) { return kind == Content::Wave || kind == Content::L16; }

#ifdef ATS_INET_AAC
static bool usesAac(Content kind) { return kind == Content::Aac || kind == Content::AacFrames; }
#endif

StreamDecoder::StreamDecoder(std::int16_t* ring, std::size_t capacity, std::size_t prefill, PreEmphasis emphasis)
    : pcm_(ring, capacity), prefill_(prefill), emphasis_(emphasis) {}

bool StreamDecoder::start(std::uint32_t interval, Content kind, FrameAudioConfig config) {
    stop();
    icy_.reset(interval);
    kind_ = kind;
    if (usesPcm(kind)) {
        if (interval || (kind == Content::L16 && !NetworkPcm::validFormat(config.coreRate, config.channels)))
            return false;
        networkPcm_.start(kind == Content::L16 ? config.coreRate : 0, config.channels);
    }
#ifdef ATS_INET_AAC
    if (usesAac(kind) && !aac_.start(config)) return false;
    if ((kind == Content::Ogg || kind == Content::Flac || kind == Content::FlacFrames ||
         kind == Content::OpusFrames || kind == Content::Ts) && !container_.start(kind, config)) return false;
#else
    if (kind != Content::Mp3 && !usesPcm(kind)) return false;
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
    if (usesPcm(kind_)) return networkPcm_.push(input, bytes);
#ifdef ATS_INET_AAC
    if (usesAac(kind_)) return icy_.push(input, bytes, [](void* decoder, const std::uint8_t* data, std::size_t count) {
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
    if (usesPcm(kind_)) {
        networkPcm_.finish();
        return true;
    }
#ifdef ATS_INET_AAC
    if (usesAac(kind_)) aac_.finish();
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
    const auto result = usesPcm(kind_) ? networkPcm_.step(sink, this) :
                        kind_ == Content::Mp3 ? mp3_.step(sink, this) :
                        usesAac(kind_) ? aac_.step(sink, this) : container_.step(sink, this);
#else
    const auto result = usesPcm(kind_) ? networkPcm_.step(sink, this) : mp3_.step(sink, this);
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
    if (usesPcm(kind_)) return networkPcm_.bitrate();
#ifdef ATS_INET_AAC
    if (usesAac(kind_)) return aac_.bitrate();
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
