#pragma once

#include "text_decoder.h"

#include <memory>

namespace ats {

enum class KeyboardFskMode { Mfsk16, Domino11, Domino16, Olivia32_1000 };

class KeyboardFskStream {
public:
    static constexpr int sampleRate = 12000;
    using Sink = void (*)(void*, char);

    KeyboardFskStream(KeyboardFskMode mode, float centerHz, Sink sink, void* context, bool reverse = false);
    ~KeyboardFskStream();
    void push(AudioView audio);
    void reset();
    bool syncing() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace ats
