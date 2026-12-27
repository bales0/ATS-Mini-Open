#include "container_stream.h"

#ifdef ATS_INET_AAC
#include "../../third_party/espressif-aac/esp_aac_dec.h"
#include "../../third_party/espressif-aac/esp_audio_simple_dec.h"
#include "../../third_party/espressif-aac/esp_audio_dec_reg.h"
#include "../../third_party/espressif-aac/esp_flac_dec.h"
#include "../../third_party/espressif-aac/esp_ogg_dec.h"
#include "../../third_party/espressif-aac/esp_opus_dec.h"
#include "../../third_party/espressif-aac/esp_ts_dec.h"
#include "../../third_party/espressif-aac/esp_vorbis_dec.h"

#include <algorithm>
#include <cstring>
#include <esp_heap_caps.h>
#include <new>

namespace ats::localfm {
namespace {

constexpr std::size_t inputCapacity = 16384, initialOutput = 24576, maxOutput = 131072;
constexpr auto memoryCaps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;

bool registered(esp_audio_err_t status) {
    return status == ESP_AUDIO_ERR_OK || status == ESP_AUDIO_ERR_ALREADY_EXIST;
}

const esp_audio_dec_ops_t tsMp3Ops{
    [](void*, uint32_t, void** handle) {
        if (!handle) return ESP_AUDIO_ERR_INVALID_PARAMETER;
        auto* memory = heap_caps_malloc(sizeof(mp3dec_t), memoryCaps);
        if (!memory) return ESP_AUDIO_ERR_MEM_LACK;
        *handle = new(memory) mp3dec_t{};
        return ESP_AUDIO_ERR_OK;
    },
    [](void* handle, esp_audio_dec_in_raw_t* raw, esp_audio_dec_out_frame_t* frame, esp_audio_dec_info_t* info) {
        if (!handle || !raw || !raw->buffer || !frame || !frame->buffer || !info)
            return ESP_AUDIO_ERR_INVALID_PARAMETER;
        raw->consumed = frame->decoded_size = frame->needed_size = 0;
        if (raw->len < 4) return ESP_AUDIO_ERR_DATA_LACK;
        const auto bytes = mp3FrameSize(raw->buffer);
        if (!bytes) return ESP_AUDIO_ERR_FAIL;
        if (raw->len < bytes) return ESP_AUDIO_ERR_DATA_LACK;
        constexpr unsigned maximum = MINIMP3_MAX_SAMPLES_PER_FRAME * sizeof(mp3d_sample_t);
        if (frame->len < maximum) {
            frame->needed_size = maximum;
            return ESP_AUDIO_ERR_BUFF_NOT_ENOUGH;
        }
        mp3dec_frame_info_t decoded{};
        const int frames = mp3dec_decode_frame(static_cast<mp3dec_t*>(handle), raw->buffer, bytes,
                                               reinterpret_cast<mp3d_sample_t*>(frame->buffer), &decoded);
        if (decoded.frame_bytes != int(bytes)) return ESP_AUDIO_ERR_FAIL;
        raw->consumed = bytes;
        if (!frames) return ESP_AUDIO_ERR_CONTINUE;
        info->sample_rate = decoded.hz;
        info->channel = decoded.channels;
        info->bits_per_sample = 16;
        info->bitrate = decoded.bitrate_kbps * 1000;
        frame->decoded_size = frames * decoded.channels * sizeof(mp3d_sample_t);
        return ESP_AUDIO_ERR_OK;
    },
    [](void* handle) {
        if (!handle) return ESP_AUDIO_ERR_INVALID_PARAMETER;
        mp3dec_init(static_cast<mp3dec_t*>(handle));
        return ESP_AUDIO_ERR_OK;
    },
    [](void* handle) {
        heap_caps_free(handle);
        return ESP_AUDIO_ERR_OK;
    }
};

} // namespace

bool ContainerStream::start(StreamHeaders::Content kind, FrameAudioConfig frameConfig) {
    stop();
    framedFlac_ = kind == StreamHeaders::Content::FlacFrames;
    framedOpus_ = kind == StreamHeaders::Content::OpusFrames;
    skip_ = frameConfig.skip;
    static bool flacRegistered = false, oggRegistered = false, tsRegistered = false;
    const bool ogg = kind == StreamHeaders::Content::Ogg;
    const bool ts = kind == StreamHeaders::Content::Ts;
    if (ts) {
        if (!tsRegistered) tsRegistered = registered(esp_aac_dec_register()) &&
            registered(esp_audio_dec_register(ESP_AUDIO_TYPE_MP3, &tsMp3Ops)) && registered(esp_ts_dec_register());
        if (!tsRegistered) return false;
    } else if (!framedFlac_ && !framedOpus_) {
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
    if (input_ && output_) {
        esp_opus_dec_cfg_t opus = ESP_OPUS_DEC_CONFIG_DEFAULT();
        opus.sample_rate = 48000;
        opus.channel = frameConfig.channels;
        opus.enable_plc = false;
        const auto opened = framedOpus_ ? esp_opus_dec_open(&opus, sizeof(opus), &decoder_) :
                            framedFlac_ ? esp_flac_dec_open(nullptr, 0, &decoder_) :
                            esp_audio_simple_dec_open(&config, &decoder_);
        if (opened == ESP_AUDIO_ERR_OK && decoder_) return true;
    }
    stop();
    return false;
}

void ContainerStream::stop() {
    if (decoder_) {
        if (framedOpus_) esp_opus_dec_close(decoder_);
        else if (framedFlac_) esp_flac_dec_close(decoder_);
        else esp_audio_simple_dec_close(decoder_);
    }
    decoder_ = nullptr;
    heap_caps_free(input_);
    heap_caps_free(output_);
    input_ = output_ = nullptr;
    begin_ = end_ = capacity_ = pending_ = cursor_ = 0;
    rate_ = channels_ = bits_ = bitrate_ = 0;
    rateBytes_ = rateFrames_ = 0;
    eof_ = produced_ = framedFlac_ = framedOpus_ = false;
    skip_ = 0;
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
    if (bytes <= 1 && !eof_) return Step::Input;
    auto* input = input_ + begin_;
    esp_audio_err_t result;
    std::size_t consumed = 0, needed = 0, decoded = 0;
    unsigned rate = 0, channels = 0, bits = 0, bitrate = 0;
    const bool framed = framedFlac_ || framedOpus_;
    if (framed) {
        if (bytes < 2) return Step::Invalid;
        const unsigned length = unsigned(input[0]) * 256 + input[1];
        if (length < (framedFlac_ ? 6u : 1u) || length > inputCapacity - 2) return Step::Invalid;
        if (bytes < length + 2) return eof_ ? Step::Invalid : Step::Input;
        if (framedFlac_ && (input[2] != 0xff || (input[3] & 0xfe) != 0xf8)) return Step::Invalid;
        esp_audio_dec_in_raw_t raw{};
        raw.buffer = input + 2;
        raw.len = length;
        esp_audio_dec_out_frame_t frame{};
        frame.buffer = output_;
        frame.len = capacity_;
        esp_audio_dec_info_t info{};
        result = framedOpus_ ? esp_opus_dec_decode(decoder_, &raw, &frame, &info) :
                               esp_flac_dec_decode(decoder_, &raw, &frame, &info);
        if (result == ESP_AUDIO_ERR_OK && (raw.consumed > length || !frame.decoded_size)) return Step::Invalid;
        consumed = length + 2;
        needed = frame.needed_size;
        decoded = frame.decoded_size;
        rate = info.sample_rate ? info.sample_rate : rate_;
        channels = info.channel ? info.channel : channels_;
        bits = info.bits_per_sample ? info.bits_per_sample : bits_;
        bitrate = info.bitrate;
    } else {
        // Keep an input byte available to signal the end of a chunked HTTP stream.
        esp_audio_simple_dec_raw_t raw{};
        raw.buffer = input;
        raw.len = bytes - !eof_;
        raw.eos = eof_;
        esp_audio_simple_dec_out_t frame{};
        frame.buffer = output_;
        frame.len = capacity_;
        result = esp_audio_simple_dec_process(decoder_, &raw, &frame);
        if (raw.consumed > bytes - !eof_) return Step::Invalid;
        consumed = raw.consumed;
        needed = frame.needed_size;
        decoded = frame.decoded_size;
        if (decoded && result != ESP_AUDIO_ERR_BUFF_NOT_ENOUGH) {
            esp_audio_simple_dec_info_t info{};
            if (esp_audio_simple_dec_get_info(decoder_, &info) != ESP_AUDIO_ERR_OK) return Step::Invalid;
            rate = info.sample_rate;
            channels = info.channel;
            bits = info.bits_per_sample;
            bitrate = info.bitrate;
        }
    }
    if (result == ESP_AUDIO_ERR_BUFF_NOT_ENOUGH) {
        if (needed <= capacity_ || needed > maxOutput) return Step::Invalid;
        auto* bigger = static_cast<std::uint8_t*>(heap_caps_realloc(output_, needed, memoryCaps));
        if (!bigger) return Step::Invalid;
        output_ = bigger;
        capacity_ = needed;
        return Step::Progress;
    }
    if (decoded > capacity_ || (result != ESP_AUDIO_ERR_OK &&
        (framed || (result != ESP_AUDIO_ERR_CONTINUE && result != ESP_AUDIO_ERR_DATA_LACK)))) return Step::Invalid;
    begin_ += consumed;
    rateBytes_ += consumed - (framed ? 2 : 0);
    if (!decoded) {
        if (consumed) return Step::Progress;
        return eof_ || bytes == inputCapacity ? Step::Invalid : Step::Input;
    }
    if ((channels != 1 && channels != 2) || rate < 8000 || rate > 48000 || (bits != 16 && bits != 24 && bits != 32))
        return Step::Invalid;
    const unsigned stride = bits / 8;
    if (decoded % (stride * channels)) return Step::Invalid;
    const auto count = decoded / stride;
    if (stride > 2) {
        for (std::size_t i = 0; i < count; ++i) {
            const auto* sample = output_ + i * stride;
            samples[i] = std::uint16_t(sample[stride - 2]) | (std::uint16_t(sample[stride - 1]) << 8);
        }
    }
    if (rate_ && rate_ != rate) {
        rateBytes_ = consumed - (framed ? 2 : 0);
        rateFrames_ = 0;
    }
    rate_ = rate;
    channels_ = channels;
    bits_ = bits;
    pending_ = count / channels_;
    rateFrames_ += pending_;
    if (bitrate) bitrate_ = (bitrate + 500) / 1000;
    if (rateFrames_ >= rate_) {
        if (!bitrate) bitrate_ = (std::uint64_t(rateBytes_) * 8 * rate_ / rateFrames_ + 500) / 1000;
        rateBytes_ = rateFrames_ = 0;
    }
    cursor_ = std::min<std::size_t>(skip_, pending_);
    skip_ -= cursor_;
    produced_ = true;
    return Step::Progress;
}

} // namespace ats::localfm
#endif
