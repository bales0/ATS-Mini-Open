#pragma once

#ifdef ATS_INET_AAC
#include "mp3_stream.h"
#include "stream_headers.h"

namespace ats::localfm {

class ContainerStream {
public:
    ~ContainerStream() { stop(); }
    bool start(StreamHeaders::Content kind, FrameAudioConfig frameConfig);
    void stop();
    void finish() { eof_ = true; }
    std::size_t push(const std::uint8_t* input, std::size_t size);
    Mp3Stream::Step step(Mp3Stream::Sink sink, void* context);
    unsigned bitrate() const { return bitrate_; }

private:
    std::uint8_t* input_ = nullptr;
    std::uint8_t* output_ = nullptr;
    void* decoder_ = nullptr;
    std::size_t begin_ = 0, end_ = 0, capacity_ = 0, pending_ = 0, cursor_ = 0;
    unsigned rate_ = 0, channels_ = 0, bits_ = 0, bitrate_ = 0;
    std::uint32_t rateBytes_ = 0, rateFrames_ = 0;
    bool eof_ = false, produced_ = false, framedFlac_ = false, framedOpus_ = false;
    unsigned skip_ = 0;
};

} // namespace ats::localfm
#endif
