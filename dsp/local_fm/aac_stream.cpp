#include "aac_stream.h"

#ifdef ATS_INET_AAC
#include "../../third_party/espressif-aac/esp_aac_dec.h"

#include <algorithm>
#include <cstring>
#include <esp_heap_caps.h>
#include <new>

namespace ats::localfm {

struct AacStream::Buffers {
    std::uint8_t input[8192];
    std::int16_t output[4096];
};

bool AacStream::start(FrameAudioConfig frameConfig) {
    stop();
    auto* memory = heap_caps_malloc(sizeof(Buffers), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!memory) return false;
    buffers_ = new(memory) Buffers;
    esp_aac_dec_cfg_t config = ESP_AAC_DEC_CONFIG_DEFAULT();
    config.aac_plus_enable = true;
    config_ = frameConfig;
    if (frameConfig.coreRate) {
        config.no_adts_header = true;
        config.sample_rate = frameConfig.coreRate;
        config.channel = frameConfig.coreChannels;
    }
    if (esp_aac_dec_open(&config, sizeof(config), &decoder_) == ESP_AUDIO_ERR_OK && decoder_) return true;
    stop();
    return false;
}

void AacStream::stop() {
    if (decoder_) esp_aac_dec_close(decoder_);
    decoder_ = nullptr;
    heap_caps_free(buffers_);
    buffers_ = nullptr;
    begin_ = end_ = pending_ = cursor_ = 0;
    bitrate_ = 0;
    eof_ = false;
}

std::size_t AacStream::push(const std::uint8_t* input, std::size_t size) {
    if (!buffers_ || eof_) return 0;
    if (begin_ && size > sizeof(buffers_->input) - end_) {
        std::memmove(buffers_->input, buffers_->input + begin_, end_ - begin_);
        end_ -= begin_;
        begin_ = 0;
    }
    const auto accepted = std::min(size, sizeof(buffers_->input) - end_);
    std::memcpy(buffers_->input + end_, input, accepted);
    end_ += accepted;
    return accepted;
}

Mp3Stream::Step AacStream::step(Mp3Stream::Sink sink, void* context) {
    using Step = Mp3Stream::Step;
    if (!decoder_) return Step::Invalid;
    if (cursor_ < pending_) {
        cursor_ += sink(context, buffers_->output + cursor_ * channels_, pending_ - cursor_, rate_, channels_);
        return cursor_ < pending_ ? Step::Backpressure : Step::Progress;
    }
    const auto size = end_ - begin_;
    if (!size && eof_) return Step::End;
    const unsigned prefix = config_.coreRate ? 2 : 0;
    if (size < (prefix ? 2 : 7)) return eof_ ? Step::Invalid : Step::Input;
    auto* header = buffers_->input + begin_;
    unsigned frameSize;
    if (prefix) {
        frameSize = unsigned(header[0]) * 256 + header[1];
        if (!frameSize || frameSize > sizeof(buffers_->input) - prefix) return Step::Invalid;
    } else {
        if (header[0] != 0xff || (header[1] & 0xf6) != 0xf0 || (header[2] & 0x3c) >= 0x34)
            return Step::Invalid;
        frameSize = (unsigned(header[3] & 3) << 11) | (unsigned(header[4]) << 3) | (header[5] >> 5);
        if (frameSize <= ((header[1] & 1) ? 7u : 9u) || (header[6] & 3)) return Step::Invalid;
    }
    if (frameSize + prefix > size) return eof_ ? Step::Invalid : Step::Input;

    esp_audio_dec_in_raw_t raw{};
    raw.buffer = header + prefix;
    raw.len = frameSize;
    esp_audio_dec_out_frame_t frame{};
    frame.buffer = reinterpret_cast<std::uint8_t*>(buffers_->output);
    frame.len = sizeof(buffers_->output);
    esp_audio_dec_info_t info{};
    if (esp_aac_dec_decode(decoder_, &raw, &frame, &info) != ESP_AUDIO_ERR_OK ||
        raw.consumed != frameSize || frame.decoded_size > sizeof(buffers_->output))
        return Step::Invalid;
    begin_ += frameSize + prefix;
    if (!frame.decoded_size) return Step::Progress;
    if (info.bits_per_sample != 16 || (info.channel != 1 && info.channel != 2) ||
        info.sample_rate < 8000 || info.sample_rate > 48000 || frame.decoded_size % (2 * info.channel))
        return Step::Invalid;
    if (prefix && (info.sample_rate != config_.outputRate || info.channel != config_.channels)) return Step::Invalid;
    rate_ = info.sample_rate;
    channels_ = info.channel;
    pending_ = frame.decoded_size / (2 * channels_);
    cursor_ = 0;
    bitrate_ = (frameSize * 8 * rate_ / pending_ + 500) / 1000;
    return Step::Progress;
}

} // namespace ats::localfm
#endif
