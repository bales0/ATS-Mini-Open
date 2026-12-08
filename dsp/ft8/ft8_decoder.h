#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace ats {

enum class FtProtocol { Ft8, Ft4, Ft2 };

struct Ft8Message {
    float audioHz;
    float offsetSeconds;
    int syncScore;
    std::string text;
    float snrDb; // Estimated in a 2500 Hz reference bandwidth, NaN if unavailable.
};

// One contiguous receive window at 12 kHz. Reset at the next slot or after a gap.
class Ft8Decoder {
public:
    static constexpr int sampleRate = 12000;
    static constexpr std::size_t maxSamples = 15 * sampleRate;
    static constexpr std::size_t minSamples = 151680; // 79 symbols of 160 ms

    explicit Ft8Decoder(FtProtocol protocol = FtProtocol::Ft8);
    ~Ft8Decoder();

    void reset();
    void append(const std::int16_t* samples, std::size_t count);
    // Analyze complete symbols. The offset is relative to the window, without UTC.
    std::vector<Ft8Message> decode(bool estimateSnr = false) const;

private:
    struct State;
    std::unique_ptr<State> state_;
};

} // namespace ats
