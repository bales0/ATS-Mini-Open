#include "fmp4_audio.h"

#include <string_view>

namespace ats::localfm {
namespace {

using Bytes = std::basic_string_view<std::uint8_t>;
using Content = StreamHeaders::Content;

std::uint32_t word(const std::uint8_t* p) {
    return std::uint32_t(p[0]) << 24 | std::uint32_t(p[1]) << 16 | std::uint32_t(p[2]) << 8 | p[3];
}

bool nextBox(Bytes& input, std::uint32_t& type, Bytes& payload) {
    if (input.size() < 8) return false;
    auto length = word(input.data());
    unsigned header = 8;
    if (length == 1) {
        if (input.size() < 16 || word(input.data() + 8)) return false;
        length = word(input.data() + 12);
        header = 16;
    }
    if (length < header || length > input.size()) return false;
    type = word(input.data() + 4);
    payload = input.substr(header, length - header);
    input.remove_prefix(length);
    return true;
}

constexpr std::uint32_t tag(const char (&value)[5]) {
    return std::uint32_t(value[0]) << 24 | std::uint32_t(value[1]) << 16 | std::uint32_t(value[2]) << 8 | value[3];
}

Bytes child(Bytes input, std::uint32_t wanted) {
    Bytes match;
    while (!input.empty()) {
        std::uint32_t type;
        Bytes payload;
        if (!nextBox(input, type, payload)) return {};
        if (type == wanted) {
            if (match.data()) return {};
            match = payload;
        }
    }
    return match;
}

Bytes descriptor(Bytes& input, unsigned tag) {
    if (input.empty() || input.front() != tag) return {};
    input.remove_prefix(1);
    unsigned length = 0;
    for (unsigned i = 0; i < 4 && !input.empty(); ++i) {
        const auto byte = input.front();
        input.remove_prefix(1);
        length = length * 128 + (byte & 127);
        if (!(byte & 128)) {
            if (length > input.size()) return {};
            const auto body = input.substr(0, length);
            input.remove_prefix(length);
            return body;
        }
    }
    return {};
}

Bytes aacConfig(Bytes esds) {
    if (esds.size() < 4 || word(esds.data())) return {};
    esds.remove_prefix(4);
    auto stream = descriptor(esds, 3);
    if (stream.size() < 3) return {};
    const auto flags = stream[2];
    stream.remove_prefix(3);
    if (flags & 128) {
        if (stream.size() < 2) return {};
        stream.remove_prefix(2);
    }
    if (flags & 64) {
        if (stream.empty() || stream.size() <= stream.front()) return {};
        stream.remove_prefix(1 + stream.front());
    }
    if (flags & 32) {
        if (stream.size() < 2) return {};
        stream.remove_prefix(2);
    }
    auto decoder = descriptor(stream, 4);
    if (decoder.size() < 13 || decoder[0] != 0x40 || (decoder[1] >> 2) != 5) return {};
    decoder.remove_prefix(13);
    return descriptor(decoder, 5);
}

} // namespace

bool Fmp4Audio::init(const std::uint8_t* bytes, std::size_t length) {
    kind = Content::Unsupported;
    if (!bytes || length > metadataLimit) return false;
    const Bytes data(bytes, length);
    if (child(data, tag("ftyp")).size() < 8) return false;
    const auto moov = child(data, tag("moov"));
    const auto track = child(moov, tag("trak"));
    const auto tkhd = child(track, tag("tkhd"));
    if (tkhd.empty() || tkhd[0] > 1) return false;
    const unsigned trackOffset = tkhd[0] ? 20 : 12;
    if (tkhd.size() < trackOffset + 4) return false;
    track_ = word(tkhd.data() + trackOffset);
    const auto trex = child(child(moov, tag("mvex")), tag("trex"));
    if (!track_ || trex.size() != 24 || word(trex.data()) ||
        word(trex.data() + 4) != track_ || word(trex.data() + 8) != 1) return false;
    defaultSize_ = word(trex.data() + 16);
    const auto media = child(track, tag("mdia"));
    const auto handler = child(media, tag("hdlr"));
    if (handler.size() < 12 || word(handler.data() + 8) != tag("soun")) return false;
    auto descriptions = child(child(child(media, tag("minf")), tag("stbl")), tag("stsd"));
    if (descriptions.size() < 8 || word(descriptions.data()) || word(descriptions.data() + 4) != 1)
        return false;
    descriptions.remove_prefix(8);
    std::uint32_t codec;
    Bytes sample;
    if (!nextBox(descriptions, codec, sample) || !descriptions.empty() || sample.size() < 28 ||
        sample[8] || sample[9] || sample[6] || sample[7] != 1) return false;
    sample.remove_prefix(28);
    if (codec == tag("mp4a")) {
        const auto config = aacConfig(child(sample, tag("esds")));
        if (config.size() < 2 || config[0] >> 3 != 2 || (config[1] & 7)) return false;
        aacRate_ = (config[0] & 7) * 2 + (config[1] >> 7);
        aacChannels_ = (config[1] >> 3) & 15;
        if (aacRate_ < 3 || aacRate_ > 11 || !aacChannels_ || aacChannels_ > 2) return false;
        kind = Content::Aac;
    } else if (codec == tag("fLaC")) {
        const auto info = child(sample, tag("dfLa"));
        if (info.size() < 42 || word(info.data()) || (word(info.data() + 4) & 0x7fffffff) != 34) return false;
        const auto format = word(info.data() + 18);
        const auto rate = format >> 12;
        const auto channels = ((format >> 9) & 7) + 1;
        const auto bits = ((format >> 4) & 31) + 1;
        if (rate < 8000 || rate > 48000 || channels > 2 || (bits != 16 && bits != 24 && bits != 32)) return false;
        kind = Content::Flac;
    }
    return kind != Content::Unsupported;
}

bool Fmp4Audio::fragment(const std::uint8_t* payload, std::size_t length) {
    if (kind == Content::Unsupported || !payload || length > metadataLimit) return false;
    const auto traf = child({payload, length}, tag("traf"));
    const auto header = child(traf, tag("tfhd"));
    auto run = child(traf, tag("trun"));
    if (header.size() < 8 || run.size() < 12 || word(header.data() + 4) != track_) return false;
    const auto flags = word(header.data());
    // Absolute base offsets and alternate descriptions are outside this HLS profile.
    if (flags & ~0x020038u) return false;
    const unsigned sizeOffset = 8 + ((flags & 8) ? 4 : 0);
    if (header.size() != sizeOffset + ((flags & 16) ? 4 : 0) + ((flags & 32) ? 4 : 0)) return false;
    fragmentSize_ = flags & 16 ? word(header.data() + sizeOffset) : defaultSize_;
    const auto runFlags = word(run.data());
    if ((runFlags & ~0x01000f05u) || !(runFlags & 1)) return false;
    sampleCount = word(run.data() + 4);
    dataOffset = word(run.data() + 8);
    if (!sampleCount || sampleCount > 4096 || !dataOffset || dataOffset > INT32_MAX) return false;
    const unsigned table = 12 + ((runFlags & 4) ? 4 : 0);
    stride_ = 4 * (bool(runFlags & 0x100) + bool(runFlags & 0x200) +
                   bool(runFlags & 0x400) + bool(runFlags & 0x800));
    if (run.size() != table + sampleCount * stride_) return false;
    samples_ = runFlags & 0x200 ? run.data() + table + ((runFlags & 0x100) ? 4 : 0) : nullptr;
    dataSize = 0;
    const unsigned limit = kind == Content::Aac ? 8184 : 16382;
    for (unsigned i = 0; i < sampleCount; ++i) {
        const auto size = sampleSize(i);
        if (!size || size > limit || size > UINT32_MAX - dataSize) return false;
        dataSize += size;
    }
    return true;
}

unsigned Fmp4Audio::sampleSize(unsigned index) const {
    return samples_ ? word(samples_ + index * stride_) : fragmentSize_;
}

std::array<std::uint8_t, 7> Fmp4Audio::adts(unsigned size) const {
    const auto length = size + 7;
    return {0xff, 0xf1, std::uint8_t(0x40 | (aacRate_ << 2) | (aacChannels_ >> 2)),
            std::uint8_t((aacChannels_ << 6) | (length >> 11)), std::uint8_t(length >> 3),
            std::uint8_t((length << 5) | 31), 0xfc};
}

} // namespace ats::localfm
