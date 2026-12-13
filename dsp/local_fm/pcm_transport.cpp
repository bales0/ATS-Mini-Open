#include "pcm_transport.h"

#include <algorithm>
#include <cmath>

namespace ats::localfm {

PcmTransport::PcmTransport(std::int16_t* ring, std::size_t capacity) : ring_(ring), capacity_(capacity) {}

bool PcmTransport::start(unsigned rate, unsigned channels, std::size_t prefill, PreEmphasis emphasis) {
    if (state_ != PcmState::Stopped && state_ != PcmState::Finished && state_ != PcmState::Underrun) return false;
    if (!ring_ || rate < 8000 || rate > outputRate || (channels != 1 && channels != 2)) return false;
    const auto reserve = std::max(3u, (outputRate + rate - 1) / rate);
    if (capacity_ <= reserve || !prefill || prefill > capacity_ - reserve) return false;

    rate_ = rate;
    channels_ = channels;
    prefill_ = prefill;
    head_ = count_ = phase_ = 0;
    state_ = PcmState::Buffering;
    stats_ = {};
    previous_ = delay_[0] = delay_[1] = 0;
    std::fill_n(filtered_, 4, 0.f);
    gain_ = 1;
    primed_ = produced_ = false;
    emphasis_ = emphasis == PreEmphasis::Off ? 0.f :
                (emphasis == PreEmphasis::Us50 ? 50.e-6f : 75.e-6f) * outputRate;

    // Keep interpolation images and out-of-channel audio below the PCM passband.
    const float cutoff = std::min(14000.f, rate * .42f);
    const float angle = 6.28318530718f * cutoff / outputRate;
    const float cosine = std::cos(angle), alpha = .70710678118f * std::sin(angle);
    const float scale = 1 / (1 + alpha);
    feed_[0] = feed_[2] = .5f * (1 - cosine) * scale;
    feed_[1] = 2 * feed_[0];
    feedback_[0] = -2 * cosine * scale;
    feedback_[1] = (1 - alpha) * scale;
    return true;
}

void PcmTransport::discard() {
    stats_.discarded += count_;
    head_ = count_ = 0;
}

void PcmTransport::stop() {
    if (state_ == PcmState::Stopped) return;
    discard();
    state_ = PcmState::Stopped;
}

void PcmTransport::append(float sample) {
    const float low = feed_[0] * sample + delay_[0];
    delay_[0] = feed_[1] * sample - feedback_[0] * low + delay_[1];
    delay_[1] = feed_[2] * sample - feedback_[1] * low;
    // Symmetric derivative at the delayed sample keeps the emphasis gain
    // close to the analog time constant without a pole at Nyquist.
    const float derivative = (filtered_[3] - 8 * filtered_[2] + 8 * filtered_[0] - low) / 12;
    const float shaped = filtered_[1] + emphasis_ * derivative;
    std::copy_backward(filtered_, filtered_ + 3, filtered_ + 4);
    filtered_[0] = low;
    constexpr float ceiling = .9f;
    constexpr float release = 1.f / (0.06f * outputRate);
    gain_ += (1 - gain_) * release;
    if (std::abs(shaped) * gain_ > ceiling) {
        gain_ = ceiling / std::abs(shaped);
        ++stats_.limited;
    }

    ring_[(head_ + count_) % capacity_] = std::lround(32767 * std::clamp(shaped * gain_, -ceiling, ceiling));
    stats_.highWater = std::max(stats_.highWater, ++count_);
    produced_ = true;
}

std::size_t PcmTransport::push(const std::int16_t* pcm, std::size_t frames) {
    if (!pcm || (state_ != PcmState::Buffering && state_ != PcmState::Running)) return 0;
    std::size_t accepted = 0;
    while (accepted < frames) {
        const auto output = !primed_ || phase_ > outputRate ? 0 : (outputRate - phase_) / rate_ + 1;
        if (output > capacity_ - count_) {
            ++stats_.backpressure;
            break;
        }
        const float next = channels_ == 1 ? pcm[0] / 32768.f : (int(pcm[0]) + int(pcm[1])) / 65536.f;
        if (primed_) {
            for (unsigned i = 0; i < output; ++i) {
                append(previous_ + (next - previous_) * (float(phase_) / outputRate));
                phase_ += rate_;
            }
            phase_ -= outputRate;
        }
        previous_ = next;
        primed_ = true;
        ++accepted;
        pcm += channels_;
    }
    stats_.accepted += accepted;
    return accepted;
}

void PcmTransport::finish() {
    if (state_ != PcmState::Buffering && state_ != PcmState::Running) return;
    if (primed_ && !produced_) append(previous_);
    state_ = count_ ? PcmState::Draining : PcmState::Finished;
}

std::size_t PcmTransport::read(std::int16_t* mono, std::size_t frames) {
    if (!mono || !frames || capacity_ < 4 || frames > capacity_ - 3) return 0;
    if (state_ == PcmState::Buffering) {
        if (count_ < std::max(prefill_, frames)) return 0;
        state_ = PcmState::Running;
    }
    if (state_ != PcmState::Running && state_ != PcmState::Draining) return 0;
    if (state_ == PcmState::Running && frames > count_) {
        ++stats_.underruns;
        discard();
        state_ = PcmState::Underrun;
        return 0;
    }
    const auto size = std::min(frames, count_);
    const auto contiguous = std::min(size, capacity_ - head_);
    std::copy_n(ring_ + head_, contiguous, mono);
    std::copy_n(ring_, size - contiguous, mono + contiguous);
    head_ = (head_ + size) % capacity_;
    count_ -= size;
    stats_.delivered += size;
    if (!count_ && state_ == PcmState::Draining) state_ = PcmState::Finished;
    return size;
}

} // namespace ats::localfm
