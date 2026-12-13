#pragma once

#include <cstddef>
#include <cstdint>

namespace ats::localfm {

enum class PreEmphasis { Off, Us50, Us75 };
enum class PcmState { Stopped, Buffering, Running, Draining, Finished, Underrun };

struct PcmStats {
    std::uint64_t accepted = 0;
    std::uint64_t delivered = 0;
    std::uint64_t discarded = 0;
    std::uint64_t limited = 0;
    std::uint32_t backpressure = 0;
    std::uint32_t underruns = 0;
    std::size_t highWater = 0;
};

// Host-testable PCM transport. The caller serializes access and owns the ring.
class PcmTransport {
public:
    static constexpr unsigned outputRate = 48000;

    PcmTransport(std::int16_t* ring, std::size_t capacity);
    bool start(unsigned inputRate, unsigned channels, std::size_t prefill, PreEmphasis emphasis = PreEmphasis::Us50);
    void stop();
    // Returns the number of input frames accepted. Retry from that boundary.
    std::size_t push(const std::int16_t* interleaved, std::size_t frames);
    void finish();
    // A live underrun discards the queued tail and returns zero. The sink stops on Underrun.
    std::size_t read(std::int16_t* mono, std::size_t frames);

    PcmState state() const { return state_; }
    const PcmStats& stats() const { return stats_; }
    std::size_t queued() const { return count_; }

private:
    void append(float sample);
    void discard();

    std::int16_t* const ring_;
    const std::size_t capacity_;
    std::size_t head_ = 0, count_ = 0, prefill_ = 0;
    unsigned rate_ = 0, channels_ = 0, phase_ = 0;
    PcmState state_ = PcmState::Stopped;
    PcmStats stats_{};
    float previous_ = 0, emphasis_ = 0, gain_ = 1;
    float feed_[3]{}, feedback_[2]{}, delay_[2]{}, filtered_[4]{};
    bool primed_ = false, produced_ = false;
};

} // namespace ats::localfm
