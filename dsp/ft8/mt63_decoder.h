#pragma once

#include "text_decoder.h"

#include <memory>

namespace ats {

class Mt63Stream {
public:
    static constexpr int sampleRate = 12000;
    using Sink = void (*)(void*, char);

    Mt63Stream(float centerHz, bool longInterleave, Sink sink, void* context);
    ~Mt63Stream();
    void push(AudioView audio);
    void reset();
    bool syncing() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace ats
