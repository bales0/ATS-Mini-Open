#pragma once

#include "mp3_stream.h"
#include <algorithm>
#include <cstring>

namespace ats::localfm {

class NetworkPcm {
public:
    using Step = Mp3Stream::Step;

    void start(unsigned rate = 0, unsigned channels = 0) {
        *this = {};
        if (rate) {
            rate_ = rate;
            channels_ = channels;
            state_ = State::Audio;
            raw_ = true;
            audioLeft_ = unknown;
        }
    }

    void finish() { eof_ = true; }
    unsigned bitrate() const { return (rate_ * channels_ * 16 + 500) / 1000; }

    std::size_t push(const std::uint8_t* bytes, std::size_t size) {
        if (eof_ || !size) return 0;
        if (begin_ && size > input_.size() - end_) {
            std::memmove(input_.data(), input_.data() + begin_, end_ - begin_);
            end_ -= begin_;
            begin_ = 0;
        }
        const auto count = std::min(size, input_.size() - end_);
        std::memcpy(input_.data() + end_, bytes, count);
        end_ += count;
        return count;
    }

    Step step(Mp3Stream::Sink sink, void* context) {
        const auto wait = eof_ ? Step::Invalid : Step::Input;
        const auto* p = input_.data() + begin_;
        const auto available = end_ - begin_;
        switch (state_) {
            case State::Riff: {
                if (available < 12) return wait;
                if (std::memcmp(p, "RIFF", 4) || std::memcmp(p + 8, "WAVE", 4)) return Step::Invalid;
                riffLeft_ = le32(p + 4);
                if (riffLeft_ != unknown) {
                    if (riffLeft_ < 4) return Step::Invalid;
                    riffLeft_ -= 4;
                }
                begin_ += 12;
                state_ = State::Chunk;
                return Step::Progress;
            }
            case State::Chunk: {
                if (!riffLeft_)
                    return !audioSeen_ || available ? Step::Invalid : eof_ ? Step::End : Step::Input;
                if (!available && eof_ && riffLeft_ == unknown)
                    return audioSeen_ ? Step::End : Step::Invalid;
                if (riffLeft_ < 8) return Step::Invalid;
                if (available < 8) return wait;
                const auto size = le32(p + 4);
                const auto padded = std::uint64_t(size) + (size & 1);
                if (riffLeft_ != unknown) {
                    if (padded > riffLeft_ - 8) return Step::Invalid;
                    riffLeft_ -= 8 + padded;
                }
                begin_ += 8;
                if (!std::memcmp(p, "data", 4)) {
                    if (!rate_ || audioSeen_ || !size ||
                        (size != unknown && size % (2 * channels_))) return Step::Invalid;
                    audioSeen_ = true;
                    audioLeft_ = size;
                    state_ = State::Audio;
                } else {
                    if (padded + 8 > skipBudget_) return Step::Invalid;
                    skipBudget_ -= padded + 8;
                    skipLeft_ = padded;
                    if (!std::memcmp(p, "fmt ", 4)) {
                        if (rate_ || size < 16) return Step::Invalid;
                        formatSize_ = size;
                        state_ = State::Format;
                    } else state_ = State::Skip;
                }
                return Step::Progress;
            }
            case State::Format: {
                if (available < 16) return wait;
                const auto type = le16(p);
                unsigned length = 16;
                if (type == 0xfffe) {
                    length = 40;
                    if (formatSize_ < length) return Step::Invalid;
                    if (available < length) return wait;
                    static constexpr std::uint8_t pcmGuid[] = {
                        1, 0, 0, 0, 0, 0, 0x10, 0, 0x80, 0, 0, 0xaa, 0, 0x38, 0x9b, 0x71
                    };
                    const auto extension = le16(p + 16);
                    if (extension < 22 || unsigned(extension) + 18 > formatSize_ || le16(p + 18) != 16 ||
                        std::memcmp(p + 24, pcmGuid, sizeof(pcmGuid))) return Step::Invalid;
                } else if (type != 1) return Step::Invalid;
                channels_ = le16(p + 2);
                rate_ = le32(p + 4);
                if (!validFormat(rate_, channels_) || le16(p + 14) != 16 ||
                    le16(p + 12) != 2 * channels_ || le32(p + 8) != rate_ * 2 * channels_) return Step::Invalid;
                begin_ += length;
                skipLeft_ -= length;
                state_ = State::Skip;
                return Step::Progress;
            }
            case State::Skip: {
                if (!skipLeft_) {
                    state_ = State::Chunk;
                    return Step::Progress;
                }
                if (!available) return wait;
                const auto skip = std::min<std::size_t>(skipLeft_, available);
                begin_ += skip;
                skipLeft_ -= skip;
                return Step::Progress;
            }
            case State::Audio: {
                if (!audioLeft_) {
                    state_ = State::Chunk;
                    return Step::Progress;
                }
                const auto width = 2 * channels_;
                const auto frames = std::min<std::size_t>(64, std::min<std::size_t>(available, audioLeft_) / width);
                if (!frames)
                    return eof_ && audioLeft_ == unknown && !available && produced_ ? Step::End : wait;
                std::int16_t pcm[128];
                for (std::size_t i = 0; i < frames * channels_; ++i) {
                    const auto* sample = p + i * 2;
                    const auto bits = raw_ ? (unsigned(sample[0]) << 8) | sample[1] : le16(sample);
                    pcm[i] = static_cast<std::int16_t>(int(bits ^ 0x8000) - 0x8000);
                }
                const auto used = sink(context, pcm, frames, rate_, channels_);
                begin_ += used * width;
                if (audioLeft_ != unknown) audioLeft_ -= used * width;
                produced_ |= used != 0;
                return used < frames ? Step::Backpressure : Step::Progress;
            }
        }
        return Step::Invalid;
    }

    static bool validFormat(unsigned rate, unsigned channels) {
        return rate >= 8000 && rate <= 48000 && (channels == 1 || channels == 2);
    }

private:
    static constexpr std::uint32_t unknown = UINT32_MAX;
    static unsigned le16(const std::uint8_t* p) { return p[0] | (unsigned(p[1]) << 8); }
    static std::uint32_t le32(const std::uint8_t* p) { return le16(p) | (std::uint32_t(le16(p + 2)) << 16); }
    enum class State { Riff, Chunk, Format, Skip, Audio };
    State state_ = State::Riff;
    std::array<std::uint8_t, 1024> input_{};
    std::size_t begin_ = 0, end_ = 0;
    std::uint32_t riffLeft_ = 0, audioLeft_ = 0, formatSize_ = 0, skipLeft_ = 0, skipBudget_ = 65536;
    unsigned rate_ = 0, channels_ = 0;
    bool raw_ = false, eof_ = false, audioSeen_ = false, produced_ = false;
};

} // namespace ats::localfm
