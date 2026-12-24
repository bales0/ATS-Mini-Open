#pragma once

#include "text_decoder.h"

#include <array>
#include <bitset>
#include <memory>
#include <vector>

namespace ats {

struct Raster {
    unsigned width;
    unsigned height;
    unsigned channels;
    std::vector<std::uint8_t> pixels;
};

constexpr unsigned HellRows = 14;
using HellColumn = std::array<std::uint8_t, HellRows>;

class HellStream {
public:
    using Sink = void (*)(void*, const HellColumn&, bool);

    HellStream(int rate, float toneHz, Sink sink, void* context);
    void push(AudioView audio);
    void reset();

private:
    void observe(float level);

    const int rate_;
    const Sink sink_;
    void* const context_;
    float rotationI_, rotationQ_, filterGain_, peakDecay_, noiseGain_;
    float oscillatorI_ = 1, oscillatorQ_ = 0;
    float filterI_ = 0, filterQ_ = 0, basebandI_ = 0, basebandQ_ = 0;
    float peak_ = 0, floor_ = 1, broadband_ = 0, phase_ = 0;
    unsigned tick_ = 0, sinceEdge_ = 0, goodEdges_ = 0, row_ = 0;
    bool ink_ = false, centered_ = false;
    HellColumn column_{};
};

constexpr unsigned SstvWidth = 320;
const char* sstvName(unsigned vis);
unsigned sstvWidth(unsigned vis);
unsigned sstvHeight(unsigned vis);

constexpr unsigned SstvMaxWidth = 800;
constexpr unsigned SstvQualityBlock = 8;
using SstvBlockMask = std::bitset<SstvMaxWidth / SstvQualityBlock>;
enum class SstvEvent {
    Started, StartedPartial, Row, UncertainRow, MissingRow, RepairedRow, RefinedRow, EnhancedRow, GrayscaleRow,
    Finished, Interrupted
};
constexpr int SstvNoMidFrame = -1;
constexpr int SstvAutoMidFrame = -2;
constexpr std::size_t SstvRepairSamples = 12000; // One line or paired rows at 12 kHz.
// A correction with a mask replaces only the marked RGB blocks. Callback data is borrowed.
struct SstvRowUpdate {
    SstvEvent event;
    const std::uint8_t* rgb;
    const SstvBlockMask* blocks = nullptr;
};
using SstvSink = void (*)(void* context, SstvEvent event, unsigned vis, unsigned row,
                          const std::uint8_t* rgb, const SstvBlockMask* blocks, const SstvRowUpdate* next);
using ImageReadPcm = bool (*)(void* context, std::uint64_t start, std::size_t count, std::int16_t* pcm);

struct SstvSyncStats {
    unsigned pcmRows = 0;
    float acquisitionSeconds = 0, periodMs = 0, confidence = 0;
};

class SstvStream {
public:
    SstvStream(int rate, SstvSink sink, void* context, int midFrameVis = SstvNoMidFrame, bool afc = true,
               bool repair = false);
    ~SstvStream();
    void push(const std::int16_t* samples, std::size_t count);
    void skip(std::size_t samples);
    void runRepair(std::int16_t* scratch, std::size_t capacity, ImageReadPcm read,
                   bool (*cancel)(void*), void* context);
    void reset();
    bool repairActive() const;
    int afcHz() const;
    SstvSyncStats syncStats() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

constexpr unsigned WefaxWidth = 576;
constexpr unsigned WefaxMaxRows = 1200;
constexpr std::size_t WefaxRepairSamples = 12288;
constexpr unsigned WefaxRepairBlock = 16;
enum class WefaxEvent { AptStart, Started, Row, MissingRow, RepairedRow, Finished, Cropped, Phasing, Video, RefinedBlock };
enum class WefaxLock : uint8_t { Search, Candidate, Lock, Holdover, End };
struct WefaxStatus {
    WefaxLock lock = WefaxLock::Search;
    unsigned lpm = 0;
    int afcHz = 0;
    unsigned confidence = 0;
    bool midFrame = false;
    bool deepAvailable = false;
    bool iq = false;
    unsigned lineUs = 0;
    unsigned integratedPixels = 0;
    unsigned repairedBlocks = 0;
};
// Row events borrow WefaxWidth grayscale pixels until the callback returns.
// RefinedBlock uses row * blocksPerRow + block, followed by 16 pixels and 16 validity bytes.
using WefaxSink = void (*)(void* context, WefaxEvent event, unsigned row, const std::uint8_t* pixels);

class WefaxStream {
public:
    WefaxStream(int rate, unsigned lpm, double slant, bool reversed, bool autoPhase,
                WefaxSink sink, void* context, bool repair = false, int horizontal = 0);
    ~WefaxStream();
    WefaxStatus status() const;
    void push(const std::int16_t* samples, std::size_t count);
    void skip(std::size_t samples);
    void runRepair(std::int16_t* scratch, std::size_t capacity, ImageReadPcm read,
                   bool (*cancel)(void*), void* context);
    void reset();
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

Raster decodeSstv(AudioView input);
Raster decodeWefax(AudioView input, double lpm, unsigned width, double slant, bool reversed,
                   bool findPhasing, unsigned lineLimit);

} // namespace ats
