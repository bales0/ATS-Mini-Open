#pragma once

#include <cstddef>
#include <cstdint>
#include <array>
#include <complex>
#include <limits>
#include <memory>
#include <string>
#include <vector>
#include "pcm_history.h"

namespace ats {

struct AudioView {
    const std::int16_t* samples;
    std::size_t count;
    int rate;
};

struct TextDecode {
    std::string text;
    double toneHz;
    double speed;
    double quality = std::numeric_limits<double>::quiet_NaN();
};

// Analyze the full overlap, but emit only characters resolved in this sample range.
struct TextRange {
    std::size_t begin = 0;
    std::size_t end = std::numeric_limits<std::size_t>::max();
    bool includes(std::size_t sample) const { return sample >= begin && sample < end; }
};

struct TextWindowPlan {
    std::size_t step, before, after;
    constexpr std::size_t overlap() const { return before + after; }
    constexpr std::size_t capacity() const { return step + overlap(); }
};

constexpr TextWindowPlan textWindowPlan(std::size_t rate, bool psk) {
    // At 12 kHz each PSK interval contains an integer number of symbols at every supported speed.
    return psk ? TextWindowPlan{rate * 24 / 25, rate * 24 / 25, rate * 12 / 25}
               : TextWindowPlan{4 * rate, 2 * rate, rate};
}

TextDecode decodeCw(AudioView audio, double toneHz, double wpm, TextRange range = {});
enum class CwSync : std::uint8_t { Searching, Acquiring, Locked, Holdover };
inline constexpr int CwMinTone = 300, CwMaxTone = 1200;

struct CwStatus {
    float toneHz = 0, wpm = 0, quality = 0;
    CwSync sync = CwSync::Searching;
    bool keyDown = false;
};

struct CwEvent {
    std::uint64_t begin, end, ready;
    float toneHz, wpm, quality;
    char character;
    bool uncertain;
    bool repaired = false;
    std::uint8_t channel = 0;
    bool first = false;
    std::uint8_t marks = 0;
    std::uint32_t channelGeneration = 0;
};

class CwStream {
public:
    static constexpr unsigned channels = 3;
    using Sink = void (*)(void*, const CwEvent&);
    CwStream(int rate, float toneHz, float wpm, bool multiple = false, bool extendedManual = false, float upperTone = 0);
    ~CwStream();
    void reset(std::uint64_t firstSample = 0);
    void setUpperTone(float upperTone);
    void push(AudioView audio, Sink sink, void* context);
    void finish(Sink sink, void* context);
    CwStatus status() const;
    CwStatus channelStatus(unsigned channel) const;
    std::size_t workspaceBytes() const;

private:
    friend class CwAcquisition;
    void startKeying(std::uint64_t firstSample, float toneHz);
    void pushKeying(float confidence, Sink, void* context);
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

struct CwRepairWorkspace {
    static constexpr unsigned frameSamples = 60;
    static constexpr unsigned maxFrames = 960;
    std::array<std::int16_t, 960> pcm;
    std::array<std::array<std::uint16_t, maxFrames>, 3> envelope;
};

struct CwRepairStats {
    unsigned queued = 0, attempts = 0, completed = 0, accepted = 0, rejected = 0;
    unsigned expired = 0, overloaded = 0, unavailable = 0, gaps = 0, overwritten = 0, cancelled = 0;
    unsigned samplesRead = 0, merged = 0;
    std::uint32_t peakHoldSamples = 0;
};

// One decoder-task slice per work() call. The reader validates the full interval
// and copies only the requested part. A zero count revalidates without copying.
class CwRepair {
public:
    using Reader = PcmRangeStatus (*)(void*, std::uint64_t begin, std::uint64_t end, std::uint32_t epoch,
                                    std::uint64_t offset, std::size_t count, std::int16_t*);
    explicit CwRepair(CwRepairWorkspace& workspace, bool manualTone = false);
    void reset(std::uint32_t epoch, std::uint64_t firstSample);
    void reset(std::uint32_t epoch, std::uint64_t firstSample, bool manualTone);
    void submit(const CwEvent&, CwStream::Sink, void* context);
    bool expire(std::uint64_t now, CwStream::Sink, void* context);
    bool work(std::uint64_t now, Reader, void* input, CwStream::Sink, void* output);
    void finish(std::uint64_t now, CwStream::Sink, void* context);
    bool pending() const { return count_ != 0; }
    const CwRepairStats& stats() const { return stats_; }

private:
    struct Job { CwEvent event{}; bool repair = false; };
    struct Hypothesis { char letter = 0; float score = 0; };
    void emit(std::uint64_t now, CwStream::Sink, void* context);
    void drain(std::uint64_t now, CwStream::Sink, void* context);
    Hypothesis inspect(unsigned freq, bool wide) const;
    bool failed(PcmRangeStatus);

    CwRepairWorkspace& workspace_;
    bool manualTone_;
    std::array<Job, 8> jobs_{};
    std::array<Hypothesis, 6> hypotheses_{};
    std::array<std::complex<float>, 3> phase_{}, rotation_{};
    std::array<std::array<std::complex<float>, 5>, 3> recent_{};
    CwRepairStats stats_{};
    std::uint64_t firstSample_ = 0, begin_ = 0, end_ = 0, next_ = 0;
    std::uint32_t epoch_ = 0;
    unsigned count_ = 0, frames_ = 0, variant_ = 0, filterFrames_ = 0;
    float analysedTone_ = 0;
    bool active_ = false, reusable_ = false;
};

// Independent, bounded acquisition from the same 12 kHz PCM history.
class CwAcquisition {
public:
    static constexpr unsigned windowSamples = 48000;
    static constexpr int minTone = 200, maxTone = 2700;
    struct Stats {
        unsigned attempts = 0, rejected = 0, recovered = 0, expired = 0, lost = 0;
        unsigned spectra = 0, reusedSpectra = 0, reusedFrames = 0, candidates = 0, tracked = 0;
    };
    CwAcquisition(float tone, float wpm, float upperTone = maxTone, bool multiple = false);
    ~CwAcquisition();
    CwAcquisition(const CwAcquisition&) = delete;
    CwAcquisition& operator=(const CwAcquisition&) = delete;
    void start(std::uint32_t epoch, std::uint64_t end);
    void resetTracks(std::uint32_t epoch);
    bool assignLive(std::uint32_t epoch, CwEvent& event);
    void setUpperTone(float upperTone);
    void cancel(bool expired = false);
    bool pending() const;
    void work(CwRepair::Reader, void* input, CwStream::Sink, void* output);
    const Stats& stats() const;
    std::size_t workspaceBytes() const;

private:
    struct Impl;
    Impl* impl_;
};

TextDecode decodeRtty(AudioView audio, double markHz, double spaceHz, double baud, double afcHz,
                      TextRange range = {}, bool* inFigures = nullptr);
class RttyStream {
public:
    RttyStream(int rate, double markHz, double spaceHz, double baud, double afcHz);
    ~RttyStream();
    TextDecode push(AudioView audio);
    TextDecode finish();
    void reset();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

TextDecode decodeNavtex(AudioView audio, double markHz, double spaceHz);
TextDecode decodeNavtexBlock(AudioView audio, double markHz, double spaceHz, TextRange range, bool& inFigures);
TextDecode decodePsk(AudioView audio, double toneHz, double baud, TextRange range = {});
class DtmfDecoder {
public:
    explicit DtmfDecoder(int rate);
    std::string push(AudioView audio);
    void reset();
    double quality() const { return quality_; }

private:
    char detect(double& quality) const;
    int rate_;
    std::vector<std::int16_t> window_;
    std::array<double, 8> coefficients_{};
    std::array<double, 8> harmonics_{};
    std::size_t filled_ = 0;
    char previous_ = 0, emitted_ = 0;
    unsigned stable_ = 0, quiet_ = 0;
    double quality_ = std::numeric_limits<double>::quiet_NaN();
};

std::string decodeDtmf(AudioView audio);

} // namespace ats
