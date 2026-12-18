#pragma once

#include "text_decoder.h"
#include "station_fields.h"

#include <cstddef>
#include <cstdint>
#include <memory>

namespace ats {

struct WsprMessage {
    char text[32]{};
    double startSeconds = 0;
    float audioHz = 0;
    float driftHz = 0;
    float sync = 0;
    float confidence = 0;
    StationFields station{};
};

class WsprStream {
public:
    static constexpr int sampleRate = 12000;
    static constexpr unsigned frameSeconds = 111;
    using Sink = void (*)(void*, const WsprMessage&);

    explicit WsprStream(Sink sink, void* context);
    ~WsprStream();
    void push(AudioView audio);
    void reset();
    // Process a bounded slice. Return false when waiting for input.
    bool work(bool endOfInput = false);
    unsigned collectedSeconds() const;
    bool searching() const;
    float syncEvidence() const;
    unsigned expiredStarts() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace ats
