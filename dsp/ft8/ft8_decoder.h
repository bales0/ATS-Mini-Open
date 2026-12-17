#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace ats {

enum class FtProtocol { Ft8, Ft4, Ft2 };
enum class FtDepth { Fast, Normal, Deep };
constexpr float ftRetryFrequencyTolerance(FtProtocol protocol) {
    // One tone spacing for the shorter symbols, otherwise keep the live tolerance.
    return protocol == FtProtocol::Ft2 ? 42.0f : protocol == FtProtocol::Ft4 ? 21.0f : 18.0f;
}

struct Ft8Message {
    float audioHz;
    float offsetSeconds;
    int syncScore;
    std::string text;
    float snrDb; // Estimated in a 2500 Hz reference bandwidth, NaN if unavailable.
    std::array<char, 12> sender{};
    std::array<char, 5> grid{};
    std::array<char, 8> report{};
};

struct FtDriftRetry {
    std::array<float, 174> likelihood;
    std::size_t endSample;
    float audioHz;
    float offsetSeconds;
    float snrDb;
    int syncScore;
    bool ft8;

    std::optional<Ft8Message> decode(bool (*cancel)(void*) = nullptr, void* context = nullptr);
};

struct FtDriftRetries {
    static constexpr std::size_t driftJobs = 2;
    std::array<FtDriftRetry, driftJobs + 1> jobs;
    std::size_t count = 0;
};

struct FtSyncTail {
    std::size_t beforeEnd;
    std::size_t samples;
};

FtSyncTail ftSyncTail(FtProtocol protocol);
// Re-estimate the audio frequency from the final sync tones of a CRC-valid retry.
std::optional<float> refineFtSyncTail(FtProtocol protocol, const std::int16_t* pcm, std::size_t count,
                                     float audioHz, bool (*cancel)(void*) = nullptr, void* context = nullptr);

// One contiguous receive window at 12 kHz. Reset at the next slot or after a gap.
class Ft8Decoder {
public:
    static constexpr int sampleRate = 12000;
    static constexpr std::size_t maxSamples = 15 * sampleRate;
    static constexpr std::size_t minSamples = 151680; // 79 symbols of 160 ms

    explicit Ft8Decoder(FtProtocol protocol = FtProtocol::Ft8);
    ~Ft8Decoder();

    void reset();
    void append(const std::int16_t* samples, std::size_t count, bool observeSync = false);
    std::optional<float> takeSync();
    // Analyze complete symbols. The offset is relative to the window, without UTC.
    std::vector<Ft8Message> decode(bool estimateSnr = false) const;
    // Streaming callers append at most this many samples before searching again.
    std::size_t samplesUntilSearch() const;
    std::size_t bufferedSamples() const;
    std::vector<Ft8Message> search(FtDepth depth, bool enabled, FtDriftRetries* retries = nullptr);
    // Explicit end of a finite input, with no synthetic samples or live-state advance.
    std::vector<Ft8Message> finish(FtDepth depth, FtDriftRetries* retries = nullptr) const;

private:
    std::vector<Ft8Message> analyze(bool estimateSnr, FtDepth depth, bool completeFramesOnly,
                                    FtDriftRetries* retries = nullptr, bool endOfInput = false) const;
    struct State;
    std::unique_ptr<State> state_;
};

} // namespace ats
