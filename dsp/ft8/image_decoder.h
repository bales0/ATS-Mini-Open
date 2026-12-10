#pragma once

#include "text_decoder.h"

#include <memory>
#include <vector>

namespace ats {

struct Raster {
    unsigned width;
    unsigned height;
    unsigned channels;
    std::vector<std::uint8_t> pixels;
};

constexpr unsigned SstvWidth = 320;
const char* sstvName(unsigned vis);
unsigned sstvWidth(unsigned vis);
unsigned sstvHeight(unsigned vis);

enum class SstvEvent { Started, StartedPartial, Row, MissingRow, Interrupted };
constexpr int SstvNoMidFrame = -1;
constexpr int SstvAutoMidFrame = -2;
// Row events borrow one interleaved RGB row for the duration of the callback.
using SstvSink = void (*)(void* context, SstvEvent event, unsigned vis, unsigned row, const std::uint8_t* rgb);

class SstvStream {
public:
    SstvStream(int rate, SstvSink sink, void* context, int midFrameVis = SstvNoMidFrame, bool afc = true);
    ~SstvStream();
    void push(const std::int16_t* samples, std::size_t count);
    void reset();
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

constexpr unsigned WefaxWidth = 576;
constexpr unsigned WefaxMaxRows = 1200;
enum class WefaxEvent { Started, Row, Finished, Phasing, Video };
// Row events borrow WefaxWidth grayscale pixels until the callback returns.
using WefaxSink = void (*)(void* context, WefaxEvent event, unsigned row, const std::uint8_t* pixels);

class WefaxStream {
public:
    WefaxStream(int rate, unsigned lpm, double slant, bool reversed, bool autoPhase,
                WefaxSink sink, void* context);
    ~WefaxStream();
    void push(const std::int16_t* samples, std::size_t count);
    void reset();
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

Raster decodeSstv(AudioView input);
Raster decodeWefax(AudioView input, double lpm, unsigned width, double slant, bool reversed,
                   bool findPhasing, unsigned lineLimit);

} // namespace ats
