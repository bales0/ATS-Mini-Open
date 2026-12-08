#include "ft8_decoder.h"
#include "image_decoder.h"
#include "pcm_decimator.h"
#include "text_decoder.h"

#include <array>
#include <cstdio>
#include <exception>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <string_view>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

namespace {

template<class Consumer>
void readPcm(Consumer consume) {
    std::array<unsigned char, 4096> bytes;
    std::array<std::int16_t, bytes.size() / 2> pcm;
    while (const auto count = std::fread(bytes.data(), 1, bytes.size(), stdin)) {
        if (count % 2 != 0) throw std::invalid_argument("truncated PCM sample");
        for (std::size_t i = 0; i < count / 2; ++i) {
            const int raw = bytes[i * 2] | (bytes[i * 2 + 1] << 8);
            pcm[i] = static_cast<std::int16_t>(raw < 32768 ? raw : raw - 65536);
        }
        consume(pcm.data(), count / 2);
    }
    if (std::ferror(stdin)) throw std::runtime_error("could not read PCM from stdin");
}

void decodeFt(ats::FtProtocol protocol, int rate) {
    ats::Ft8Decoder decoder(protocol);
    if (rate == ats::Ft8Decoder::sampleRate) {
        readPcm([&](const auto* pcm, auto size) { decoder.append(pcm, size); });
    } else {
        ats::PcmDecimator filter(rate);
        const auto appendFiltered = [&](const auto* pcm, auto size) {
            for (std::size_t i = 0; i < size; ++i) {
                if (const auto output = filter.push(pcm[i])) decoder.append(&*output, 1);
            }
        };
        readPcm(appendFiltered);
        const std::array<std::int16_t, ats::PcmDecimator::delay> padding{};
        appendFiltered(padding.data(), padding.size());
    }
    const auto messages = decoder.decode();
    std::cout << "audio_hz\twindow_offset_s\tsync_score\tmessage\n" << std::fixed << std::setprecision(3);
    for (const auto& message : messages) {
        std::cout << message.audioHz << '\t' << message.offsetSeconds << '\t'
                  << message.syncScore << '\t' << message.text << '\n';
    }
}

std::vector<std::int16_t> readAudio(int rate, unsigned seconds) {
    if (rate < 8000 || rate > 48000) throw std::invalid_argument("unsupported sample rate");
    std::vector<std::int16_t> pcm;
    readPcm([&](const auto* data, auto size) {
        if (pcm.size() + size > static_cast<std::size_t>(rate) * seconds) throw std::invalid_argument("PCM is too long");
        pcm.insert(pcm.end(), data, data + size);
    });
    return pcm;
}

void decodeImage(int argc, char** argv) {
    const bool sstv = std::string_view(argv[1]) == "sstv";
    if ((sstv && argc != 3) || (!sstv && argc != 9)) throw std::invalid_argument("invalid image decoder arguments");
    const int rate = std::stoi(argv[2]);
    const auto pcm = readAudio(rate, sstv ? 150 : 900);
    const ats::AudioView audio{pcm.data(), pcm.size(), rate};
    const auto raster = sstv ? ats::decodeSstv(audio) : ats::decodeWefax(audio, std::stod(argv[3]),
                        std::stoul(argv[4]), std::stod(argv[5]), std::string_view(argv[6]) == "1",
                        std::string_view(argv[7]) == "1", std::stoul(argv[8]));
    std::cout << (raster.channels == 3 ? "P6\n" : "P5\n") << raster.width << ' ' << raster.height << "\n255\n";
    std::cout.write(reinterpret_cast<const char*>(raster.pixels.data()), raster.pixels.size());
}

void decodeText(int argc, char** argv) {
    const std::string_view mode = argv[1];
    const bool psk = mode == "psk31" || mode == "psk63" || mode == "psk125";
    if ((mode == "cw" && argc != 5) || (psk && argc != 4) || (mode == "dtmf" && argc != 3) ||
        (mode == "rtty" && argc != 7) || (mode == "navtex" && argc != 5) ||
        (mode != "cw" && !psk && mode != "rtty" && mode != "navtex" && mode != "dtmf")) {
        throw std::invalid_argument("unknown decoder mode or invalid arguments");
    }
    const int rate = std::stoi(argv[2]);
    const auto pcm = readAudio(rate, 120);
    const ats::AudioView audio{pcm.data(), pcm.size(), rate};
    if (mode == "dtmf") {
        std::cout << ats::decodeDtmf(audio);
        return;
    }
    const double tone = std::stod(argv[3]);
    const auto result = mode == "cw" ? ats::decodeCw(audio, tone, std::stod(argv[4])) :
                        psk ? ats::decodePsk(audio, tone, mode == "psk31" ? 31.25 : (mode == "psk63" ? 62.5 : 125)) :
                        mode == "navtex" ? ats::decodeNavtex(audio, tone, std::stod(argv[4])) :
                        ats::decodeRtty(audio, tone, std::stod(argv[4]), std::stod(argv[5]), std::stod(argv[6]));
    std::cout << result.text;
    std::cerr << std::fixed << std::setprecision(2) << "tone_hz=" << result.toneHz
              << (mode == "cw" ? " wpm=" : " baud=") << result.speed << '\n';
}

} // namespace

int main(int argc, char** argv) {
#ifdef _WIN32
    if (_setmode(_fileno(stdin), _O_BINARY) == -1 || _setmode(_fileno(stdout), _O_BINARY) == -1) {
        std::cerr << "Could not set PCM I/O to binary mode\n";
        return 2;
    }
#endif

    try {
        const std::string_view mode = argc > 1 ? argv[1] : "ft8";
        if ((mode == "ft8" || mode == "ft4" || mode == "ft2") && argc <= 3) {
            const auto protocol = mode == "ft8" ? ats::FtProtocol::Ft8 :
                                  (mode == "ft4" ? ats::FtProtocol::Ft4 : ats::FtProtocol::Ft2);
            decodeFt(protocol, argc == 3 ? std::stoi(argv[2]) : ats::Ft8Decoder::sampleRate);
        }
        else if (mode == "sstv" || mode == "wefax") decodeImage(argc, argv);
        else decodeText(argc, argv);
        return std::cout ? 0 : 2;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 2;
    }
}
