#pragma once

#include <cstddef>
#include <cstdint>
#include <array>
#include <limits>
#include <memory>
#include <string>
#include <vector>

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
