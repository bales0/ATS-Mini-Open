#pragma once

#include "text_decoder.h"
#include "station_fields.h"

#include <array>
#include <memory>

namespace ats {

// Two endpoint addresses, up to eight repeaters, control, PID and information.
constexpr std::size_t PacketMaxBytes = 328;

struct PacketFrame {
    std::array<std::uint8_t, PacketMaxBytes> bytes;
    std::uint64_t endSample;
    unsigned size;
    unsigned addresses;

    bool ui() const { return (bytes[7 * addresses] & 0xef) == 0x03; }
    bool unnumberedText() const { return ui() && bytes[7 * addresses + 1] == 0xf0; }
};

struct PacketStats {
    unsigned frames = 0;
    unsigned badFcs = 0;
    unsigned malformed = 0;
};

// Printable TNC2 for UI/F0. Other frames include link-layer metadata and escaped bytes.
std::string formatPacket(const PacketFrame& frame, StationFields* station = nullptr);

class PacketStream {
public:
    static constexpr int baud = 1200;
    using Sink = void (*)(void*, const PacketFrame&);

    PacketStream(int rate, Sink sink, void* context);
    ~PacketStream();
    void push(AudioView audio);
    void reset();
    PacketStats stats() const;
    bool syncing() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace ats
