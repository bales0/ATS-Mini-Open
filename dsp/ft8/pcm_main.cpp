#include "ft8_decoder.h"
#include "pcm_history.h"
#include "image_decoder.h"
#include "pcm_decimator.h"
#include "text_decoder.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <exception>
#include <iomanip>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <vector>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

namespace {

struct Replay {
    std::size_t block;
    std::optional<std::size_t> gap;
    ats::FtDepth depth;
    bool autoDeep = false;
};

std::size_t sampleCount(std::string_view input) {
    std::size_t count = 0;
    const auto end = input.data() + input.size();
    const auto parsed = std::from_chars(input.data(), end, count);
    if (parsed.ec != std::errc{} || parsed.ptr != end || count == 0)
        throw std::invalid_argument("replay sample count must be a positive integer");
    return count;
}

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

template<class Consumer>
void replayPcm(const Replay& replay, Consumer consume) {
    std::vector<std::int16_t> buffer(replay.block);
    std::size_t filled = 0, offset = 0;
    const auto emit = [&] {
        if (!filled) return;
        consume(buffer.data(), filled, offset, replay.gap && offset == *replay.gap);
        offset += filled;
        filled = 0;
    };
    readPcm([&](const auto* pcm, auto size) {
        while (size) {
            std::size_t limit = buffer.size();
            if (replay.gap && offset < *replay.gap)
                limit = std::min(limit, *replay.gap - offset);
            const auto count = std::min(size, limit - filled);
            std::copy_n(pcm, count, buffer.data() + filled);
            pcm += count;
            size -= count;
            filled += count;
            if (filled == limit) emit();
        }
    });
    emit();
    if (replay.gap && *replay.gap >= offset) throw std::invalid_argument("replay gap lies outside the PCM input");
}

void replayFt(ats::FtProtocol protocol, int rate, const Replay& replay) {
    ats::Ft8Decoder decoder(protocol);
    constexpr auto rateHz = ats::Ft8Decoder::sampleRate;
    const auto tail = ats::ftSyncTail(protocol);
    std::vector<std::int16_t> retained(replay.autoDeep ? 8 * rateHz : 0);
    std::vector<std::int16_t> scratch(replay.autoDeep ? tail.samples : 0);
    ats::PcmHistory history(retained.empty() ? nullptr : retained.data(), retained.size());
    std::optional<ats::PcmDecimator> filter;
    if (rate != ats::Ft8Decoder::sampleRate) filter.emplace(rate);
    const double symbol = protocol == ats::FtProtocol::Ft8 ? 0.160 :
                          protocol == ats::FtProtocol::Ft4 ? 0.048 : 0.024;
    unsigned epoch = 0;
    std::size_t received = 0;
    double epochStart = 0;
    std::cout << "epoch\tstream_offset_s\taudio_hz\tsync_score\tsnr_db_2500hz\tmessage\n"
              << std::fixed << std::setprecision(3);
    const auto append = [&](const std::int16_t* pcm, std::size_t size) {
        while (size) {
            const auto count = std::min(size, decoder.samplesUntilSearch());
            if (replay.autoDeep) history.append(received, epoch, pcm, count);
            decoder.append(pcm, count);
            pcm += count;
            size -= count;
            received += count;
            if (decoder.samplesUntilSearch()) continue;
            const auto originSample = received - decoder.bufferedSamples();
            const double origin = epochStart + double(originSample) / rateHz;
            const auto emit = [&](const ats::Ft8Message& message) {
                std::cout << epoch << '\t' << origin + message.offsetSeconds - symbol << '\t'
                          << message.audioHz << '\t' << message.syncScore << '\t'
                          << message.snrDb << '\t' << message.text << '\n';
            };
            ats::FtDriftRetries retries;
            auto messages = decoder.search(replay.depth, true, replay.autoDeep ? &retries : nullptr);
            for (const auto& message : messages) emit(message);
            for (std::size_t i = 0; i < retries.count; ++i) {
                auto& job = retries.jobs[i];
                if (auto result = job.decode()) {
                    if (std::none_of(messages.begin(), messages.end(), [&](const auto& previous) {
                        return previous.text == result->text &&
                               std::abs(previous.offsetSeconds - result->offsetSeconds) < 0.4f &&
                               std::abs(previous.audioHz - result->audioHz) < ats::ftRetryFrequencyTolerance(protocol);
                    })) {
                        auto reported = *result;
                        if (job.endSample >= tail.beforeEnd) {
                            const auto start = originSample + job.endSample - tail.beforeEnd;
                            if (history.copy(start, tail.samples, epoch, scratch.data()) == ats::PcmRangeStatus::Ready) {
                                if (auto hz = ats::refineFtSyncTail(protocol, scratch.data(), tail.samples, result->audioHz))
                                    reported.audioHz = *hz;
                            }
                        }
                        emit(reported);
                        messages.push_back(std::move(*result));
                    }
                }
            }
        }
    };
    replayPcm(replay, [&](const auto* pcm, auto size, auto offset, bool gap) {
        if (gap) {
            decoder.reset();
            if (filter) filter->reset();
            ++epoch;
            received = 0;
            epochStart = double(offset) / rate;
        }
        if (!filter) {
            append(pcm, size);
        } else {
            for (std::size_t i = 0; i < size; ++i)
                if (const auto sample = filter->push(pcm[i])) append(&*sample, 1);
        }
    });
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

void writeRaster(const ats::Raster& raster) {
    std::cout << (raster.channels == 3 ? "P6\n" : "P5\n") << raster.width << ' ' << raster.height << "\n255\n";
    std::cout.write(reinterpret_cast<const char*>(raster.pixels.data()), raster.pixels.size());
}

struct ReplayImage {
    ats::Raster raster;
    unsigned vis = 0, limit = 0, missing = 0;
    bool partial = false, ended = false;

    void row(unsigned y, const std::uint8_t* pixels) {
        if (ended || y != raster.height || y >= limit) return;
        const auto size = raster.width * raster.channels;
        if (pixels) raster.pixels.insert(raster.pixels.end(), pixels, pixels + size);
        else {
            raster.pixels.resize(raster.pixels.size() + size, 0);
            ++missing;
        }
        ended = ++raster.height == limit;
    }
};

void replayImage(int argc, char** argv, const Replay& replay) {
    const bool sstv = std::string_view(argv[1]) == "sstv";
    if ((sstv && argc != 3 && argc != 4) || (!sstv && argc != 9))
        throw std::invalid_argument("invalid image replay arguments");
    const int rate = std::stoi(argv[2]);
    ReplayImage image{{sstv ? ats::SstvWidth : ats::WefaxWidth, 0, sstv ? 3U : 1U, {}}};
    if (sstv) {
        const std::string_view selection = argc == 4 ? argv[3] : "off";
        const int vis = selection == "off" ? ats::SstvNoMidFrame :
                        selection == "auto" ? ats::SstvAutoMidFrame : std::stoi(argv[3]);
        if (vis >= 0 && !ats::sstvHeight(vis)) throw std::invalid_argument("unsupported SSTV replay VIS");
        ats::SstvStream stream(rate, [](void* context, ats::SstvEvent event, unsigned mode, unsigned row, const std::uint8_t* pixels) {
            auto& out = *static_cast<ReplayImage*>(context);
            if (out.ended) return;
            switch (event) {
                case ats::SstvEvent::Started:
                case ats::SstvEvent::StartedPartial:
                    out.vis = mode;
                    out.limit = ats::sstvHeight(mode);
                    out.raster.width = ats::sstvWidth(mode);
                    out.partial = event == ats::SstvEvent::StartedPartial;
                    return;
                case ats::SstvEvent::Interrupted:
                    out.partial = out.ended = out.raster.height != 0;
                    return;
                case ats::SstvEvent::Row:
                case ats::SstvEvent::MissingRow:
                    out.row(row, pixels);
                    return;
            }
        }, &image, vis);
        replayPcm(replay, [&](const auto* pcm, auto size, auto, bool gap) {
            if (gap) stream.reset();
            if (!image.ended) stream.push(pcm, size);
        });
    } else {
        if (std::stoul(argv[4]) != ats::WefaxWidth) throw std::invalid_argument("live WEFAX requires width 576");
        const auto lpm = std::stoul(argv[3]);
        if (lpm > 240) throw std::invalid_argument("invalid live WEFAX line rate");
        const auto lines = std::stoul(argv[8]);
        image.limit = lines ? std::min<unsigned long>(lines, ats::WefaxMaxRows) : ats::WefaxMaxRows;
        ats::WefaxStream stream(rate, static_cast<unsigned>(lpm), std::stod(argv[5]),
                                std::string_view(argv[6]) == "1", std::string_view(argv[7]) == "1",
                                [](void* context, ats::WefaxEvent event, unsigned row, const std::uint8_t* pixels) {
            auto& out = *static_cast<ReplayImage*>(context);
            if (event == ats::WefaxEvent::Row) out.row(row, pixels);
            if (event == ats::WefaxEvent::Finished) {
                out.raster.height = std::min(out.raster.height, row);
                out.raster.pixels.resize(out.raster.width * out.raster.height);
                out.ended = true;
            }
        }, &image);
        replayPcm(replay, [&](const auto* pcm, auto size, auto, bool gap) {
            if (gap) {
                stream.reset();
                if (image.raster.height && !image.ended) image.partial = image.ended = true;
            }
            if (!image.ended) stream.push(pcm, size);
        });
    }
    if (!image.raster.height) throw std::runtime_error("live replay produced no image rows");
    std::cerr << "vis=" << image.vis << " rows=" << image.raster.height << " missing=" << image.missing
              << " partial=" << (image.partial || !image.ended || image.missing != 0) << '\n';
    writeRaster(image.raster);
}

void decodeImage(int argc, char** argv) {
    const bool sstv = std::string_view(argv[1]) == "sstv";
    if ((sstv && argc != 3) || (!sstv && argc != 9)) throw std::invalid_argument("invalid image decoder arguments");
    const int rate = std::stoi(argv[2]);
    const auto pcm = readAudio(rate, sstv ? 310 : 900);
    const ats::AudioView audio{pcm.data(), pcm.size(), rate};
    const auto raster = sstv ? ats::decodeSstv(audio) : ats::decodeWefax(audio, std::stod(argv[3]),
                        std::stoul(argv[4]), std::stod(argv[5]), std::string_view(argv[6]) == "1",
                        std::string_view(argv[7]) == "1", std::stoul(argv[8]));
    writeRaster(raster);
}

void decodeText(int argc, char** argv, const Replay* replay) {
    const std::string_view mode = argv[1];
    const bool psk = mode == "psk31" || mode == "psk63" || mode == "psk125";
    if ((mode == "cw" && argc != 5) || (psk && argc != 4) || (mode == "dtmf" && argc != 3) ||
        (mode == "rtty" && argc != 7) || (mode == "navtex" && argc != 5) ||
        (mode != "cw" && !psk && mode != "rtty" && mode != "navtex" && mode != "dtmf")) {
        throw std::invalid_argument("unknown decoder mode or invalid arguments");
    }
    const int rate = std::stoi(argv[2]);
    if (mode == "dtmf") {
        if (replay) {
            ats::DtmfDecoder decoder(rate);
            replayPcm(*replay, [&](const auto* pcm, auto size, auto, bool gap) {
                if (gap) decoder.reset();
                std::cout << decoder.push({pcm, size, rate});
            });
        } else {
            const auto pcm = readAudio(rate, 120);
            std::cout << ats::decodeDtmf({pcm.data(), pcm.size(), rate});
        }
        return;
    }
    const double tone = std::stod(argv[3]);
    if (replay) {
        if (rate < 8000 || rate > 48000) throw std::invalid_argument("unsupported sample rate");
        std::vector<std::int16_t> window;
        const std::size_t hop = 4 * rate, overlap = 3 * rate, behind = 2 * rate;
        std::size_t begin = 0;
        bool figures = false;
        const double second = psk ? 0 : std::stod(argv[4]);
        const double baud = mode == "rtty" ? std::stod(argv[5]) : 0;
        const double afc = mode == "rtty" ? std::stod(argv[6]) : 0;
        replayPcm(*replay, [&](const auto* pcm, auto size, auto, bool gap) {
            if (gap) {
                window.clear();
                begin = 0;
                figures = false;
            }
            while (size) {
                const auto limit = hop + overlap - (begin ? 0 : behind);
                const auto count = std::min(size, limit - window.size());
                window.insert(window.end(), pcm, pcm + count);
                pcm += count;
                size -= count;
                if (window.size() != limit) continue;
                const ats::AudioView audio{window.data(), window.size(), rate};
                const ats::TextRange range{begin, begin + hop};
                const auto result = mode == "cw" ? ats::decodeCw(audio, tone, second, range) :
                                    psk ? ats::decodePsk(audio, tone, mode == "psk31" ? 31.25 : (mode == "psk63" ? 62.5 : 125), range) :
                                    mode == "navtex" ? ats::decodeNavtexBlock(audio, tone, second, range, figures) :
                                    ats::decodeRtty(audio, tone, second, baud, afc, range, &figures);
                if (mode == "navtex" && result.text.empty()) figures = false;
                std::cout << result.text;
                window.erase(window.begin(), window.end() - overlap);
                begin = behind;
            }
        });
        return;
    }
    const auto pcm = readAudio(rate, 120);
    const ats::AudioView audio{pcm.data(), pcm.size(), rate};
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
        std::optional<Replay> replay;
        if (argc > 1 && std::string_view(argv[1]) == "replay") {
            if (argc < 7) throw std::invalid_argument("usage: replay BLOCK GAP|- fast|normal|auto-deep|deep MODE RATE [MODE ARGS]");
            const auto block = sampleCount(argv[2]);
            if (block > 65536) throw std::invalid_argument("invalid replay block length");
            const std::string_view depth = argv[4];
            if (depth != "fast" && depth != "normal" && depth != "auto-deep" && depth != "deep")
                throw std::invalid_argument("invalid replay depth");
            replay = Replay{block, std::nullopt, depth == "fast" ? ats::FtDepth::Fast :
                                               depth == "deep" ? ats::FtDepth::Deep : ats::FtDepth::Normal,
                            depth == "auto-deep"};
            if (std::string_view(argv[3]) != "-") replay->gap = sampleCount(argv[3]);
            argc -= 4;
            argv += 4;
        }
        const std::string_view mode = argc > 1 ? argv[1] : "ft8";
        if ((mode == "ft8" || mode == "ft4" || mode == "ft2") && argc <= 3) {
            const auto protocol = mode == "ft8" ? ats::FtProtocol::Ft8 :
                                  (mode == "ft4" ? ats::FtProtocol::Ft4 : ats::FtProtocol::Ft2);
            const int rate = argc == 3 ? std::stoi(argv[2]) : ats::Ft8Decoder::sampleRate;
            if (replay) replayFt(protocol, rate, *replay);
            else decodeFt(protocol, rate);
        }
        else if (mode == "sstv" || mode == "wefax") {
            if (replay) replayImage(argc, argv, *replay);
            else decodeImage(argc, argv);
        }
        else decodeText(argc, argv, replay ? &*replay : nullptr);
        return std::cout ? 0 : 2;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 2;
    }
}
