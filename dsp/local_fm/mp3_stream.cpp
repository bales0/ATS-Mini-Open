#define MINIMP3_ONLY_MP3
#define MINIMP3_NO_SIMD
#define MINIMP3_IMPLEMENTATION
#include "mp3_stream.h"

#include <algorithm>
#include <cstring>

namespace ats::localfm {
namespace {

constexpr std::size_t maxSkipped = 16384;
constexpr std::size_t maxTag = 256 * 1024;
} // namespace

std::size_t mp3FrameSize(const std::uint8_t* data) {
    if (!hdr_valid(data) || HDR_GET_LAYER(data) != 1 || HDR_IS_FREE_FORMAT(data)) return 0;
    return hdr_frame_bytes(data, 0) + hdr_padding(data);
}

void Mp3Stream::reset() {
    mp3dec_init(&decoder_);
    begin_ = end_ = pending_ = cursor_ = tagLeft_ = skipped_ = 0;
    frames_ = 0;
    rate_ = channels_ = bitrate_ = 0;
    eof_ = synchronized_ = invalid_ = false;
}

std::size_t Mp3Stream::push(const std::uint8_t* input, std::size_t bytes) {
    if (!input || eof_ || invalid_) return 0;
    if (bytes > input_.size() - end_ && begin_) {
        std::memmove(input_.data(), input_.data() + begin_, end_ - begin_);
        end_ -= begin_;
        begin_ = 0;
    }
    const auto accepted = std::min(bytes, input_.size() - end_);
    std::memcpy(input_.data() + end_, input, accepted);
    end_ += accepted;
    return accepted;
}

Mp3Stream::Step Mp3Stream::step(Sink sink, void* context) {
    if (invalid_ || !sink) return Step::Invalid;
    if (pending_) {
        const auto written = std::min(pending_, sink(context, output_.data() + cursor_ * channels_,
                                                    pending_, rate_, channels_));
        pending_ -= written;
        cursor_ += written;
        return pending_ ? Step::Backpressure : Step::Progress;
    }

    while (end_ - begin_ >= 4 || tagLeft_) {
        const auto size = end_ - begin_;
        const auto* data = input_.data() + begin_;
        if (tagLeft_) {
            const auto part = std::min(tagLeft_, size);
            tagLeft_ -= part;
            begin_ += part;
            if (tagLeft_) break;
            continue;
        }
        if (frames_ && std::memcmp(data, "TAG", 3) == 0 && size <= 128) {
            if (!eof_) return Step::Input;
            if (size == 128) return Step::End;
        }
        if (!synchronized_ && std::memcmp(data, "ID3", 3) == 0) {
            if (size < 10) break;
            if (!((data[6] | data[7] | data[8] | data[9]) & 128)) {
                tagLeft_ = 10 + (std::size_t(data[6]) << 21) + (std::size_t(data[7]) << 14) +
                           (std::size_t(data[8]) << 7) + data[9] + ((data[5] & 16) ? 10 : 0);
                if (tagLeft_ <= maxTag) continue;
                invalid_ = true;
                return Step::Invalid;
            }
        }

        const auto frame = mp3FrameSize(data);
        if (frame) {
            if (size < frame || (!synchronized_ && size < frame + 4 && !eof_)) break;
            if (synchronized_ || (size >= frame + 4 && mp3FrameSize(data + frame)) ||
                (eof_ && size == frame && frames_)) {
                mp3dec_frame_info_t info{};
                const int samples = mp3dec_decode_frame(&decoder_, data, static_cast<int>(frame), output_.data(), &info);
                begin_ += frame;
                synchronized_ = info.frame_bytes == static_cast<int>(frame);
                if (samples > 0) {
                    rate_ = info.hz;
                    channels_ = info.channels;
                    bitrate_ = info.bitrate_kbps;
                    pending_ = samples;
                    cursor_ = skipped_ = 0;
                    frames_ += samples;
                } else {
                    skipped_ += frame;
                }
                if (skipped_ <= maxSkipped) return Step::Progress;
            }
        }
        if (skipped_ >= maxSkipped) {
            invalid_ = true;
            return Step::Invalid;
        }
        synchronized_ = false;
        mp3dec_init(&decoder_);
        ++begin_;
        ++skipped_;
    }

    if (!eof_) return Step::Input;
    if (frames_ && !tagLeft_ && begin_ == end_) return Step::End;
    invalid_ = true;
    return Step::Invalid;
}

} // namespace ats::localfm
