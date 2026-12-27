#pragma once

#include "stream_headers.h"

#include <array>

namespace ats::localfm {

// One unencrypted audio track with fragment-relative sample offsets.
class Fmp4Audio {
public:
    static constexpr unsigned metadataLimit = 16384;
    std::array<std::uint8_t, metadataLimit> metadata;
    StreamHeaders::Content kind = StreamHeaders::Content::Unsupported;
    unsigned sampleCount = 0;
    std::uint32_t dataOffset = 0, dataSize = 0;
    FrameAudioConfig config;
    bool startsAtZero = false;

    bool init(const std::uint8_t* bytes, std::size_t length);
    bool fragment(const std::uint8_t* payload, std::size_t length);
    unsigned sampleSize(unsigned index) const;
    std::array<std::uint8_t, 7> adts(unsigned size) const;

private:
    std::uint32_t track_ = 0, defaultSize_ = 0, fragmentSize_ = 0;
    const std::uint8_t* samples_ = nullptr;
    unsigned stride_ = 0, aacRate_ = 0, aacChannels_ = 0;
};

} // namespace ats::localfm
