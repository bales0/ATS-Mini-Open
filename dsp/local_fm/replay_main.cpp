#include "stream_decoder.h"

#include <array>
#include <charconv>
#include <cstdio>
#include <fstream>
#include <string_view>

int main(int argc, char** argv) {
    using namespace ats::localfm;
    if (argc != 3 && argc != 4) {
        std::fputs("usage: ats-local-fm-replay BODY OUT.pcm [ICY_INTERVAL]\n", stderr);
        return 2;
    }
    unsigned interval = 0;
    if (argc == 4) {
        const std::string_view value(argv[3]);
        const auto end = value.data() + value.size();
        const auto parsed = std::from_chars(value.data(), end, interval);
        if (parsed.ec != std::errc{} || parsed.ptr != end || interval > 16 * 1024 * 1024) return 2;
    }
    std::ifstream input(argv[1], std::ios::binary);
    std::ofstream output;
    if (!input) return 2;
    if (std::ifstream(argv[2], std::ios::binary).good()) {
        std::fputs("PCM output already exists\n", stderr);
        return 2;
    }
    output.open(argv[2], std::ios::binary);
    if (!output) return 2;
    std::array<std::int16_t, 8192> ring;
    std::array<std::int16_t, 256> samples;
    std::array<std::uint8_t, 3072> bytes;
    StreamDecoder decoder(ring.data(), ring.size(), 2048, PreEmphasis::Us50);
    decoder.start(interval);
    std::size_t offset = 0, size = 0;
    std::uint64_t delivered = 0;
    while (true) {
        using Step = StreamDecoder::Step;
        const auto step = decoder.step();
        if (step == Step::Invalid) {
            std::fputs("invalid or truncated stream\n", stderr);
            return 1;
        }
        if (step == Step::End) break;
        if (step == Step::Input) {
            if (offset == size) {
                input.read(reinterpret_cast<char*>(bytes.data()), bytes.size());
                if (input.bad()) return 2;
                offset = 0;
                size = static_cast<std::size_t>(input.gcount());
                if (!size) {
                    if (!decoder.finish()) {
                        std::fputs("incomplete ICY metadata\n", stderr);
                        return 1;
                    }
                    continue;
                }
            }
            const auto used = decoder.push(bytes.data() + offset, size - offset);
            if (!used) return 1;
            offset += used;
        }
        if (decoder.pcm().queued() >= samples.size() || decoder.pcm().state() == PcmState::Draining) {
            const auto read = decoder.read(samples.data(), samples.size());
            for (std::size_t i = 0; i < read; ++i) {
                const auto value = static_cast<std::uint16_t>(samples[i]);
                output.put(static_cast<char>(value & 255));
                output.put(static_cast<char>(value >> 8));
            }
            if (!output) return 2;
            delivered += read;
        }
    }
    output.close();
    if (!output) return 2;
    const auto title = decoder.title();
    std::printf("MP3 frames: %llu PCM samples 48000 Hz: %llu ICY title: %.*s\n",
                static_cast<unsigned long long>(decoder.mp3().frames()),
                static_cast<unsigned long long>(delivered), static_cast<int>(title.size()), title.data());
}
