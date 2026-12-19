#include "container_stream.h"

#ifdef ATS_INET_AAC
#include "../../third_party/espressif-aac/esp_aac_dec.h"
#include "../../third_party/espressif-aac/esp_audio_simple_dec.h"
#include "../../third_party/espressif-aac/esp_flac_dec.h"
#include "../../third_party/espressif-aac/esp_ogg_dec.h"
#include "../../third_party/espressif-aac/esp_opus_dec.h"
#include "../../third_party/espressif-aac/esp_ts_dec.h"
#include "../../third_party/espressif-aac/esp_vorbis_dec.h"

#include <algorithm>
#include <cstring>
#include <esp_heap_caps.h>

namespace ats::localfm {
namespace {

constexpr std::size_t inputCapacity = 16384, initialOutput = 24576, maxOutput = 131072;
constexpr auto memoryCaps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;

bool registered(esp_audio_err_t status) {
    return status == ESP_AUDIO_ERR_OK || status == ESP_AUDIO_ERR_ALREADY_EXIST;
}

} // namespace

bool ContainerStream::start(StreamHeaders::Content kind) {
    stop();
    static bool flacRegistered = false, oggRegistered = false, tsRegistered = false;
    const bool ogg = kind == StreamHeaders::Content::Ogg;
    const bool ts = kind == StreamHeaders::Content::Ts;
    if (ts) {
        if (!tsRegistered) tsRegistered = registered(esp_aac_dec_register()) && registered(esp_ts_dec_register());
        if (!tsRegistered) return false;
    } else {
        if (!flacRegistered) flacRegistered = registered(esp_flac_dec_register());
        if (ogg && !oggRegistered)
            oggRegistered = registered(esp_opus_dec_register()) && registered(esp_vorbis_dec_register()) &&
                            registered(esp_ogg_dec_register());
        if (!flacRegistered || (ogg && !oggRegistered)) return false;
    }
    esp_audio_simple_dec_cfg_t config{};
    config.dec_type = ts ? ESP_AUDIO_SIMPLE_DEC_TYPE_TS :
                      ogg ? ESP_AUDIO_SIMPLE_DEC_TYPE_OGG : ESP_AUDIO_SIMPLE_DEC_TYPE_FLAC;
    static esp_ts_dec_cfg_t tsConfig{true};
    if (ts) {
        config.dec_cfg = &tsConfig;
        config.cfg_size = sizeof(tsConfig);
    }
    capacity_ = initialOutput;
    input_ = static_cast<std::uint8_t*>(heap_caps_malloc(inputCapacity, memoryCaps));
    output_ = static_cast<std::uint8_t*>(heap_caps_malloc(capacity_, memoryCaps));
    if (input_ && output_ && esp_audio_simple_dec_open(&config, &decoder_) == ESP_AUDIO_ERR_OK && decoder_)
        return true;
    stop();
    return false;
}

void ContainerStream::stop() {
    if (decoder_) esp_audio_simple_dec_close(decoder_);
    decoder_ = nullptr;
    heap_caps_free(input_);
    heap_caps_free(output_);
    input_ = output_ = nullptr;
    begin_ = end_ = capacity_ = pending_ = cursor_ = 0;
    bitrate_ = 0;
    eof_ = produced_ = false;
}

std::size_t ContainerStream::push(const std::uint8_t* input, std::size_t size) {
    if (!input_ || eof_) return 0;
    if (begin_ && size > inputCapacity - end_) {
        std::memmove(input_, input_ + begin_, end_ - begin_);
        end_ -= begin_;
        begin_ = 0;
    }
    const auto accepted = std::min(size, inputCapacity - end_);
    std::memcpy(input_ + end_, input, accepted);
    end_ += accepted;
    return accepted;
}

Mp3Stream::Step ContainerStream::step(Mp3Stream::Sink sink, void* context) {
    using Step = Mp3Stream::Step;
    if (!decoder_) return Step::Invalid;
    auto* samples = reinterpret_cast<std::int16_t*>(output_);
    if (cursor_ < pending_) {
        cursor_ += sink(context, samples + cursor_ * channels_, pending_ - cursor_, rate_, channels_);
        return cursor_ < pending_ ? Step::Backpressure : Step::Progress;
    }
    const auto bytes = end_ - begin_;
    if (!bytes && eof_) return produced_ ? Step::End : Step::Invalid;
    // Keep an input byte available to signal the end of a chunked HTTP stream.
    if (bytes <= 1 && !eof_) return Step::Input;
    esp_audio_simple_dec_raw_t raw{};
    raw.buffer = input_ + begin_;
    raw.len = bytes - !eof_;
    raw.eos = eof_;
    esp_audio_simple_dec_out_t frame{};
    frame.buffer = output_;
    frame.len = capacity_;
    const auto result = esp_audio_simple_dec_process(decoder_, &raw, &frame);
    if (result == ESP_AUDIO_ERR_BUFF_NOT_ENOUGH) {
        if (frame.needed_size <= capacity_ || frame.needed_size > maxOutput) return Step::Invalid;
        auto* bigger = static_cast<std::uint8_t*>(heap_caps_realloc(output_, frame.needed_size, memoryCaps));
        if (!bigger) return Step::Invalid;
        output_ = bigger;
        capacity_ = frame.needed_size;
        return Step::Progress;
    }
    if (raw.consumed > bytes - !eof_ || frame.decoded_size > capacity_ ||
        (result != ESP_AUDIO_ERR_OK && result != ESP_AUDIO_ERR_CONTINUE && result != ESP_AUDIO_ERR_DATA_LACK))
        return Step::Invalid;
    begin_ += raw.consumed;
    if (!frame.decoded_size) {
        if (raw.consumed) return Step::Progress;
        return eof_ || bytes == inputCapacity ? Step::Invalid : Step::Input;
    }

    esp_audio_simple_dec_info_t info{};
    if (esp_audio_simple_dec_get_info(decoder_, &info) != ESP_AUDIO_ERR_OK ||
        (info.channel != 1 && info.channel != 2) || info.sample_rate < 8000 || info.sample_rate > 48000 ||
        (info.bits_per_sample != 16 && info.bits_per_sample != 24 && info.bits_per_sample != 32))
        return Step::Invalid;
    const unsigned stride = info.bits_per_sample / 8;
    if (frame.decoded_size % (stride * info.channel)) return Step::Invalid;
    const auto count = frame.decoded_size / stride;
    if (stride > 2) {
        for (std::size_t i = 0; i < count; ++i) {
            const auto* sample = output_ + i * stride;
            samples[i] = std::uint16_t(sample[stride - 2]) | (std::uint16_t(sample[stride - 1]) << 8);
        }
    }
    rate_ = info.sample_rate;
    channels_ = info.channel;
    bitrate_ = info.bitrate / 1000;
    pending_ = count / channels_;
    cursor_ = 0;
    produced_ = true;
    return Step::Progress;
}

} // namespace ats::localfm
#endif
