#pragma once

#include "text_decoder.h"
#include "station_fields.h"

#include <cstdint>
#include <memory>

namespace ats {

enum class FramedFskMode { Js8Normal, Js8Slow, Js8Fast, Js8_40, Fst4_60, Fst4w_120, Jt9, Jt65A, Jt65B, Jtty };

struct FramedFskMessage {
    std::uint64_t startSample;
    float audioHz;
    float syncScore;
    std::string text;
    StationFields station{};
};

// Fixed-rate receive stream. PCM must be contiguous 12 kHz audio.
class FramedFskStream {
public:
    static constexpr int sampleRate = 12000;
    using Sink = void (*)(void*, const FramedFskMessage&);

    FramedFskStream(FramedFskMode mode, Sink sink, void* context, float centerHz = 1500,
                    bool expandJs8 = true);
    ~FramedFskStream();
    void push(AudioView audio);
    void reset();
    bool syncing() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace ats
