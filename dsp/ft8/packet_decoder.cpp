#include "packet_decoder.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <stdexcept>

namespace ats {
namespace packet_detail {

constexpr unsigned flag = 0x7e;
constexpr unsigned maxSamples = 40;
constexpr std::uint16_t initialFcs = 0xffff;
constexpr unsigned fcsBytes = 2;

std::uint16_t updateFcs(std::uint16_t fcs, unsigned byte) {
    fcs ^= byte;
    for (unsigned bit = 0; bit < 8; ++bit)
        fcs = (fcs >> 1) ^ ((fcs & 1) ? 0x8408 : 0);
    return fcs;
}

unsigned addresses(const std::uint8_t* data, unsigned size) {
    for (unsigned i = 0; i < 10 && size >= 7 * (i + 1) + 1; ++i) {
        const auto* address = data + 7 * i;
        bool padding = false;
        for (unsigned k = 0; k < 6; ++k) {
            const auto code = address[k] >> 1;
            if (address[k] & 1) return 0;
            if (code == ' ' && k) padding = true;
            else if (padding || !((code >= 'A' && code <= 'Z') || (code >= '0' && code <= '9'))) return 0;
        }
        if (address[6] & 1) return i ? i + 1 : 0;
    }
    return 0;
}

struct Hdlc {
    std::array<std::uint8_t, PacketMaxBytes + fcsBytes> bytes;
    unsigned pending = 0, pendingBits = 0;
    unsigned byte = 0, bits = 0, size = 0, ones = 0, rawOnes = 0;
    std::uint16_t fcs = initialFcs;
    bool open = false;

    void clearFrame() {
        byte = bits = size = ones = 0;
        fcs = initialFcs;
    }

    void reset() {
        clearFrame();
        pending = pendingBits = rawOnes = 0;
        open = false;
    }

    void dataBit(bool bit, PacketStats& stats) {
        if (!open) return;
        if (!bit && ones == 5) { ones = 0; return; }
        ones = bit ? ones + 1 : 0;
        if (ones > 5 || size == bytes.size()) {
            ++stats.malformed;
            open = false;
            return;
        }
        byte |= unsigned(bit) << bits++;
        if (bits == 8) {
            bytes[size++] = byte;
            fcs = updateFcs(fcs, byte);
            byte = bits = 0;
        }
    }

    // Retain eight bits until we know whether they belong to the flag or to the body.
    bool push(bool bit, PacketStats& stats) {
        if (pendingBits == 8) dataBit(pending & 1, stats);
        else ++pendingBits;
        pending = (pending >> 1) | (unsigned(bit) << 7);
        rawOnes = bit ? rawOnes + 1 : 0;
        if (rawOnes >= 7) {
            if (open && size) ++stats.malformed;
            open = false;
        }
        return pendingBits == 8 && pending == flag;
    }

    void newFrame() {
        pendingBits = pending = rawOnes = 0;
        clearFrame();
        open = true;
    }
};

struct Lane {
    Hdlc hdlc;
    float phase = 0;
    bool strobed = false, previous = false, tone = false, haveBit = false, started = false;
    unsigned flags = 0, sinceFlag = 9;
};

using Quadrature = std::array<float, 4>;

std::array<Quadrature, maxSamples> makeFilter(unsigned width, int rate) {
    constexpr double tau = 6.283185307179586;
    std::array<std::array<double, 4>, maxSamples> basis{};
    std::array<double, 4> mean{};
    for (unsigned n = 0; n < width; ++n) {
        const double mark = tau * 1200 * n / rate, space = tau * 2200 * n / rate;
        basis[n] = {std::cos(mark), std::sin(mark), std::cos(space), std::sin(space)};
        for (unsigned k = 0; k < 4; ++k) mean[k] += basis[n][k] / width;
    }
    for (unsigned n = 0; n < width; ++n) {
        for (unsigned k = 0; k < 4; ++k) basis[n][k] -= mean[k];
    }

    // Fit both sinusoidal components together so a strong tone does not leak into
    // the weaker candidate merely because the short bit window is non-orthogonal.
    std::array<std::array<double, 8>, 4> normal{};
    for (unsigned i = 0; i < 4; ++i) {
        for (unsigned j = 0; j < 4; ++j) {
            for (unsigned n = 0; n < width; ++n) normal[i][j] += basis[n][i] * basis[n][j];
        }
        normal[i][4 + i] = 1;
    }
    for (unsigned k = 0; k < 4; ++k) {
        auto pivot = k;
        for (unsigned i = k + 1; i < 4; ++i) {
            if (std::abs(normal[i][k]) > std::abs(normal[pivot][k])) pivot = i;
        }
        std::swap(normal[k], normal[pivot]);
        const auto divisor = normal[k][k];
        if (std::abs(divisor) < 1e-8) throw std::invalid_argument("invalid AFSK correlation window");
        for (auto& coefficient : normal[k]) coefficient /= divisor;
        for (unsigned i = 0; i < 4; ++i) {
            if (i == k) continue;
            const auto factor = normal[i][k];
            for (unsigned j = 0; j < 8; ++j) normal[i][j] -= normal[k][j] * factor;
        }
    }
    std::array<Quadrature, maxSamples> filter{};
    for (unsigned n = 0; n < width; ++n) {
        for (unsigned i = 0; i < 4; ++i) {
            for (unsigned j = 0; j < 4; ++j) filter[n][i] += normal[i][4 + j] * basis[n][j];
        }
    }
    return filter;
}

void appendAddress(std::string& result, const std::uint8_t* address) {
    for (unsigned i = 0; i < 6 && (address[i] >> 1) != ' '; ++i) result += char(address[i] >> 1);
    const unsigned ssid = (address[6] >> 1) & 15;
    if (ssid) {
        result += '-';
        result += std::to_string(ssid);
    }
}

void appendPayload(std::string& result, const std::uint8_t* data, unsigned count) {
    constexpr char hex[] = "0123456789ABCDEF";
    for (unsigned i = 0; i < count; ++i) {
        const auto b = data[i];
        if (b == '\\') result += "\\\\";
        else if (b >= 32 && b <= 126) result += char(b);
        else {
            result += "\\x";
            result += hex[b >> 4];
            result += hex[b & 15];
        }
    }
}

} // namespace packet_detail

struct PacketStream::Impl {
    const int rate;
    const Sink sink;
    void* const context;
    const unsigned width;
    const float increment;
    const std::array<packet_detail::Quadrature, packet_detail::maxSamples> filter;
    std::array<std::int16_t, 2 * packet_detail::maxSamples> samples{};
    std::array<packet_detail::Lane, 3> lanes{};
    PacketStats stats;
    PacketFrame last{};
    unsigned head = 0, silence = 0;
    std::uint64_t clock = 0, syncUntil = 0;
    float peak = 0;

    Impl(int sampleRate, Sink callback, void* user) : rate(sampleRate), sink(callback), context(user),
        width((rate + baud / 2) / baud), increment(float(baud) / rate), filter(packet_detail::makeFilter(width, rate)) {}

    void frame(packet_detail::Hdlc& hdlc) {
        using namespace packet_detail;
        if (!hdlc.open || (!hdlc.size && !hdlc.bits)) return;
        if (hdlc.bits || hdlc.size < 17 || hdlc.ones == 5) {
            ++stats.malformed;
            return;
        }
        if (hdlc.fcs != 0xf0b8) {
            ++stats.badFcs;
            return;
        }
        const unsigned size = hdlc.size - fcsBytes;
        const auto count = addresses(hdlc.bytes.data(), size);
        if (!count || ((hdlc.bytes[7 * count] & 0xef) == 0x03 && size < 7 * count + 2)) {
            ++stats.malformed;
            return;
        }
        if (last.size == size && clock - last.endSample <= unsigned(rate / 100) &&
            std::equal(last.bytes.begin(), last.bytes.begin() + size, hdlc.bytes.begin())) return;
        std::copy_n(hdlc.bytes.begin(), size, last.bytes.begin());
        last.size = size;
        last.addresses = count;
        last.endSample = clock;
        ++stats.frames;
        sink(context, last);
    }

    void symbol(packet_detail::Lane& lane, bool tone) {
        const bool bit = lane.previous == tone;
        lane.previous = tone;
        if (!lane.haveBit) {
            lane.haveBit = true;
            return;
        }
        ++lane.sinceFlag;
        if (!lane.hdlc.push(bit, stats)) return;
        lane.flags = lane.sinceFlag == 8 ? std::min(lane.flags + 1, 3U) : 1;
        lane.sinceFlag = 0;
        if (lane.flags >= 3) syncUntil = clock + rate / 4;
        frame(lane.hdlc);
        lane.hdlc.newFrame();
    }

    void slice(packet_detail::Lane& lane, bool tone) {
        lane.phase += increment;
        if (lane.phase >= 1) {
            lane.phase -= 1;
            lane.strobed = false;
        }
        if (lane.started && tone != lane.tone) {
            const float error = lane.phase < .5f ? lane.phase : lane.phase - 1;
            lane.phase -= error * (lane.hdlc.open ? .28f : .52f);
        }
        lane.tone = tone;
        lane.started = true;
        if (!lane.strobed && lane.phase >= .5f) {
            lane.strobed = true;
            symbol(lane, tone);
        }
    }

    void sample(std::int16_t pcm) {
        ++clock;
        samples[head] = samples[head + width] = pcm;
        if (++head == width) head = 0;
        if (clock < width) return;
        packet_detail::Quadrature tones{};
        for (unsigned i = 0; i < width; ++i) {
            for (unsigned k = 0; k < tones.size(); ++k) tones[k] += samples[head + i] * filter[i][k];
        }
        const float mark = tones[0] * tones[0] + tones[1] * tones[1];
        const float space = tones[2] * tones[2] + tones[3] * tones[3];
        const float energy = mark + space;
        peak = std::max(peak - peak * .001f, energy);
        if (energy < std::max(9.f, peak * .0001f)) {
            if (silence < unsigned(rate / 100) && ++silence == unsigned(rate / 100)) {
                for (auto& lane : lanes) {
                    lane.hdlc.reset();
                    lane.flags = 0;
                    lane.haveBit = lane.started = false;
                }
                syncUntil = 0;
            }
            if (silence == unsigned(rate / 100)) return;
        } else silence = 0;
        constexpr float bias[] = {1, .34f, 2.95f};
        for (unsigned i = 0; i < lanes.size(); ++i) slice(lanes[i], mark >= space * bias[i]);
    }
};

std::string formatPacket(const PacketFrame& frame, StationFields* station) {
    using namespace packet_detail;
    std::string result;
    result.reserve(frame.size + 16);
    appendAddress(result, frame.bytes.data() + 7);
    if (station && stationCall(result)) stationField(station->sender, result);
    result += '>';
    appendAddress(result, frame.bytes.data());
    unsigned repeated = 0;
    for (unsigned i = 2; i < frame.addresses; ++i) {
        if (frame.bytes[7 * i + 6] & 0x80) repeated = i;
    }
    for (unsigned i = 2; i < frame.addresses; ++i) {
        result += ',';
        appendAddress(result, frame.bytes.data() + 7 * i);
        if (i == repeated) result += '*';
    }
    const auto offset = 7 * frame.addresses;
    if (frame.unnumberedText()) {
        result += ':';
        appendPayload(result, frame.bytes.data() + offset + 2, frame.size - offset - 2);
    } else {
        char control[26];
        if (frame.ui()) {
            std::snprintf(control, sizeof(control), " [UI PID=%02X] ", unsigned(frame.bytes[offset + 1]));
            result += control;
            appendPayload(result, frame.bytes.data() + offset + 2, frame.size - offset - 2);
        } else {
            std::snprintf(control, sizeof(control), " [AX.25 C=%02X] ", unsigned(frame.bytes[offset]));
            result += control;
            appendPayload(result, frame.bytes.data() + offset + 1, frame.size - offset - 1);
        }
    }
    return result;
}

PacketStream::PacketStream(int rate, Sink sink, void* context) {
    if (rate < 8000 || rate > 48000 || !sink) throw std::invalid_argument("invalid Bell 202 input");
    impl_ = std::make_unique<Impl>(rate, sink, context);
}

PacketStream::~PacketStream() = default;

void PacketStream::reset() {
    auto& decoder = *impl_;
    for (auto& lane : decoder.lanes) {
        lane.hdlc.reset();
        lane.phase = 0;
        lane.flags = 0;
        lane.sinceFlag = 9;
        lane.strobed = lane.started = lane.haveBit = false;
    }
    decoder.head = decoder.silence = 0;
    decoder.clock = decoder.syncUntil = 0;
    decoder.peak = 0;
    decoder.last.size = 0;
}

void PacketStream::push(AudioView audio) {
    if (audio.rate != impl_->rate || (audio.count && !audio.samples)) throw std::invalid_argument("invalid Bell 202 PCM");
    for (std::size_t i = 0; i < audio.count; ++i) impl_->sample(audio.samples[i]);
}

PacketStats PacketStream::stats() const { return impl_->stats; }
bool PacketStream::syncing() const { return impl_->clock < impl_->syncUntil; }

} // namespace ats
