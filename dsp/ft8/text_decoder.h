#pragma once

#include <cstddef>
#include <cstdint>
#include <array>
#include <limits>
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
};

// Analyze the full overlap, but emit only characters resolved in this sample range.
struct TextRange {
    std::size_t begin = 0;
    std::size_t end = std::numeric_limits<std::size_t>::max();
    bool includes(std::size_t sample) const { return sample >= begin && sample < end; }
};

TextDecode decodeCw(AudioView audio, double toneHz, double wpm, TextRange range = {});
TextDecode decodeRtty(AudioView audio, double markHz, double spaceHz, double baud, double afcHz,
                      TextRange range = {}, bool* inFigures = nullptr);
TextDecode decodeNavtex(AudioView audio, double markHz, double spaceHz);
TextDecode decodeNavtexBlock(AudioView audio, double markHz, double spaceHz, TextRange range, bool& inFigures);
TextDecode decodePsk(AudioView audio, double toneHz, double baud, TextRange range = {});
class DtmfDecoder {
public:
    explicit DtmfDecoder(int rate);
    std::string push(AudioView audio);
    void reset();

private:
    char detect() const;
    int rate_;
    std::vector<std::int16_t> window_;
    std::array<double, 8> coefficients_{};
    std::size_t filled_ = 0;
    char previous_ = 0, emitted_ = 0;
    unsigned stable_ = 0, quiet_ = 0;
};

std::string decodeDtmf(AudioView audio);

} // namespace ats
