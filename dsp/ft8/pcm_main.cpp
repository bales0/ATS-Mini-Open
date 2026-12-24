#include "ft8_decoder.h"
#include "framed_fsk.h"
#include "keyboard_fsk.h"
#include "mt63_decoder.h"
#include "pcm_history.h"
#include "image_decoder.h"
#include "packet_decoder.h"
#include "pcm_decimator.h"
#include "text_decoder.h"
#include "wspr_decoder.h"

#include <algorithm>
#include <bitset>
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
    bool finish = false;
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
    const auto search = [&](bool finish) {
        const auto originSample = received - decoder.bufferedSamples();
        const double origin = epochStart + double(originSample) / rateHz;
        const auto emit = [&](const ats::Ft8Message& message) {
            std::cout << epoch << '\t' << origin + message.offsetSeconds - symbol << '\t'
                      << message.audioHz << '\t' << message.syncScore << '\t'
                      << message.snrDb << '\t' << message.text << '\n';
        };
        ats::FtDriftRetries retries;
        auto* jobs = replay.autoDeep ? &retries : nullptr;
        auto messages = finish ? decoder.finish(replay.depth, jobs) : decoder.search(replay.depth, true, jobs);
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
    };
    const auto append = [&](const std::int16_t* pcm, std::size_t size) {
        while (size) {
            const auto count = std::min(size, decoder.samplesUntilSearch());
            if (replay.autoDeep) history.append(received, epoch, pcm, count);
            decoder.append(pcm, count, replay.autoDeep);
            pcm += count;
            size -= count;
            received += count;
            if (!decoder.samplesUntilSearch()) search(false);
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
    if (replay.finish) search(true);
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

void acquireCw(float tone, float wpm, float upper, bool multiple) {
    constexpr unsigned rate = 12000;
    constexpr std::uint64_t begin = 8 * rate - 1200, end = begin + ats::CwAcquisition::windowSamples;
    const auto pcm = readAudio(rate, 4);
    if (pcm.size() != ats::CwAcquisition::windowSamples)
        throw std::invalid_argument("cw-acquire needs four seconds of mono PCM16 at 12 kHz");
    std::vector<std::int16_t> storage(8 * rate);
    ats::PcmHistory history(storage.data(), storage.size());
    history.append(begin, 1, pcm.data(), pcm.size());
    ats::CwAcquisition decoder(tone, wpm, upper, multiple);
    decoder.start(1, end);
    const auto read = [](void* context, std::uint64_t first, std::uint64_t last, std::uint32_t epoch,
                         std::uint64_t offset, std::size_t count, std::int16_t* out) {
        const auto& pcm = *static_cast<const ats::PcmHistory*>(context);
        const auto status = pcm.status(first, last, epoch);
        return status == ats::PcmRangeStatus::Ready && count ? pcm.copy(offset, count, epoch, out) : status;
    };
    const auto write = [](void* context, const ats::CwEvent& e) {
        std::cout << e.begin - begin << '\t' << e.end - begin << '\t' << e.toneHz << '\t'
                  << e.wpm << '\t' << int(e.character);
        if (*static_cast<bool*>(context)) std::cout << '\t' << unsigned(e.channel + 1) << '\t' << e.channelGeneration;
        std::cout << '\n';
    };
    unsigned slices = 0;
    while (decoder.pending() && slices++ < 1200) decoder.work(read, &history, write, &multiple);
    if (decoder.pending()) throw std::runtime_error("CW acquisition did not finish in the replay budget");
    const auto& stats = decoder.stats();
    std::cerr << "cw_acquire slices=" << slices << " workspace_bytes=" << decoder.workspaceBytes()
              << " recovered=" << stats.recovered << " rejected=" << stats.rejected << " lost=" << stats.lost
              << " fft=" << stats.spectra << " reused_fft=" << stats.reusedSpectra
              << " reused_envelope=" << stats.reusedFrames << " candidates=" << stats.candidates
              << " tracked=" << stats.tracked << '\n';
}

void writeRaster(const ats::Raster& raster) {
    std::cout << (raster.channels == 3 ? "P6\n" : "P5\n") << raster.width << ' ' << raster.height << "\n255\n";
    std::cout.write(reinterpret_cast<const char*>(raster.pixels.data()), raster.pixels.size());
}

struct ReplayImage {
    ats::Raster raster;
    unsigned vis = 0, limit = 0, missing = 0, repaired = 0;
    bool partial = false, ended = false, cropped = false, aptStop = false;
    unsigned enhanced = 0, grayscale = 0;
    std::bitset<616> uncertainRows;
    std::bitset<616> sstvMissingRows;

    void row(unsigned y, const std::uint8_t* pixels, bool close = true) {
        if (ended || y != raster.height || y >= limit) return;
        const auto size = raster.width * raster.channels;
        if (pixels) raster.pixels.insert(raster.pixels.end(), pixels, pixels + size);
        else {
            raster.pixels.resize(raster.pixels.size() + size, 0);
            ++missing;
        }
        ++raster.height;
        ended = close && raster.height == limit;
    }
};

struct ImageReplayPcm {
    std::vector<std::int16_t> retained, scratch;
    ats::PcmHistory history;
    std::uint64_t position = 0;
    unsigned epoch = 0;

    ImageReplayPcm(int rate, bool repair, std::size_t workingSamples)
        : retained(repair ? 8 * rate : 0), scratch(repair ? workingSamples : 0),
          history(retained.empty() ? nullptr : retained.data(), retained.size()) {}

    static bool read(void* user, std::uint64_t at, std::size_t count, std::int16_t* output) {
        const auto& input = *static_cast<const ImageReplayPcm*>(user);
        return input.history.copy(at, count, input.epoch, output) == ats::PcmRangeStatus::Ready;
    }

    template<class Stream>
    void push(Stream& stream, const std::int16_t* pcm, std::size_t count, std::size_t step, const ReplayImage& image) {
        while (count && !image.ended) {
            const auto block = std::min(count, step);
            if (!scratch.empty()) history.append(position, epoch, pcm, block);
            stream.push(pcm, block);
            stream.runRepair(scratch.data(), scratch.size(), read, nullptr, this);
            position += block;
            pcm += block;
            count -= block;
        }
    }
};

void replayImage(int argc, char** argv, const Replay& replay) {
    const bool sstv = std::string_view(argv[1]) == "sstv";
    if ((sstv && (argc < 3 || argc > 5)) || (!sstv && argc != 9))
        throw std::invalid_argument("invalid image replay arguments");
    const int rate = std::stoi(argv[2]);
    const bool repair = replay.autoDeep && rate == 12000;
    ImageReplayPcm input(rate, repair, sstv ? ats::SstvRepairSamples : ats::WefaxRepairSamples);
    ReplayImage image{{sstv ? ats::SstvWidth : ats::WefaxWidth, 0, sstv ? 3U : 1U, {}}};
    ats::SstvSyncStats sstvSync;
    int sstvAfc = 0;
    if (sstv) {
        const std::string_view selection = argc >= 4 ? argv[3] : "off";
        const bool afc = argc != 5 || std::string_view(argv[4]) != "off";
        if (argc == 5 && afc) throw std::invalid_argument("expected off for optional SSTV AFC argument");
        const int vis = selection == "off" ? ats::SstvNoMidFrame :
                        selection == "auto" ? ats::SstvAutoMidFrame : std::stoi(argv[3]);
        if (vis >= 0 && !ats::sstvHeight(vis)) throw std::invalid_argument("unsupported SSTV replay VIS");
        ats::SstvStream stream(rate, [](void* context, ats::SstvEvent event, unsigned mode, unsigned row,
                                       const std::uint8_t* pixels, const ats::SstvBlockMask* blocks, const ats::SstvRowUpdate* next) {
            auto& out = *static_cast<ReplayImage*>(context);
            if (out.ended) return;
            const auto update = [&](ats::SstvEvent event, unsigned row, const std::uint8_t* pixels,
                                    const ats::SstvBlockMask* blocks) {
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
                    case ats::SstvEvent::Finished:
                        out.ended = true;
                        return;
                    case ats::SstvEvent::RepairedRow:
                    case ats::SstvEvent::RefinedRow:
                    case ats::SstvEvent::EnhancedRow:
                    case ats::SstvEvent::GrayscaleRow: {
                        const auto stride = out.raster.width * out.raster.channels;
                        auto* destination = out.raster.pixels.data() + row * stride;
                        if (blocks) {
                            for (unsigned x = 0; x < out.raster.width; x += ats::SstvQualityBlock)
                                if (blocks->test(x / ats::SstvQualityBlock))
                                    std::copy_n(pixels + x * 3, 3 * std::min(ats::SstvQualityBlock, out.raster.width - x),
                                                destination + x * 3);
                        } else std::copy_n(pixels, stride, destination);
                        if (event == ats::SstvEvent::EnhancedRow || event == ats::SstvEvent::GrayscaleRow) {
                            if (out.sstvMissingRows.test(row)) {
                                --out.missing;
                                out.sstvMissingRows.reset(row);
                                out.uncertainRows.set(row);
                            }
                            ++out.enhanced;
                            if (event == ats::SstvEvent::GrayscaleRow) ++out.grayscale;
                            return;
                        }
                        if (event == ats::SstvEvent::RefinedRow) return;
                        if (out.uncertainRows.test(row)) out.uncertainRows.reset(row);
                        else --out.missing;
                        ++out.repaired;
                        return;
                    }
                    case ats::SstvEvent::Row:
                    case ats::SstvEvent::UncertainRow:
                    case ats::SstvEvent::MissingRow:
                        out.row(row, pixels, false);
                        if (event == ats::SstvEvent::UncertainRow) out.uncertainRows.set(row);
                        if (event == ats::SstvEvent::MissingRow) out.sstvMissingRows.set(row);
                        return;
                }
            };
            update(event, row, pixels, blocks);
            if (next) update(next->event, row + 1, next->rgb, next->blocks);
        }, &image, vis, afc, repair);
        replayPcm(replay, [&](const auto* pcm, auto size, auto, bool gap) {
            if (gap) {
                stream.reset();
                ++input.epoch;
                input.position = 0;
            }
            input.push(stream, pcm, size, rate / 8, image);
        });
        for (unsigned i = 0; repair && !image.ended && i < 54; ++i)
            stream.runRepair(input.scratch.data(), input.scratch.size(), ImageReplayPcm::read, nullptr, &input);
        sstvSync = stream.syncStats();
        sstvAfc = stream.afcHz();
    } else {
        if (std::stoul(argv[4]) != ats::WefaxWidth) throw std::invalid_argument("live WEFAX requires width 576");
        const auto lpm = std::stoul(argv[3]);
        if (lpm > 240) throw std::invalid_argument("invalid live WEFAX line rate");
        const auto lines = std::stoul(argv[8]);
        image.limit = lines ? std::min<unsigned long>(lines, ats::WefaxMaxRows) : ats::WefaxMaxRows;
        const bool manual = std::string_view(argv[7]) != "1";
        image.partial = manual;
        ats::WefaxStream stream(rate, static_cast<unsigned>(lpm), std::stod(argv[5]),
                                std::string_view(argv[6]) == "1", !manual,
                                [](void* context, ats::WefaxEvent event, unsigned row, const std::uint8_t* pixels) {
            auto& out = *static_cast<ReplayImage*>(context);
            if (event == ats::WefaxEvent::Started) out.partial |= row != 0;
            else if (event == ats::WefaxEvent::Row || event == ats::WefaxEvent::MissingRow) {
                out.row(row, pixels, false);
                if (out.limit < ats::WefaxMaxRows && out.raster.height == out.limit) out.cropped = out.ended = true;
            } else if (event == ats::WefaxEvent::RepairedRow && !out.ended && row < out.raster.height) {
                std::copy_n(pixels, out.raster.width, out.raster.pixels.data() + row * out.raster.width);
                --out.missing;
                ++out.repaired;
            } else if (event == ats::WefaxEvent::RefinedBlock && !out.ended) {
                constexpr unsigned width = ats::WefaxRepairBlock, blocks = ats::WefaxWidth / width;
                if (row / blocks < out.raster.height) {
                    auto *target = out.raster.pixels.data() + row / blocks * out.raster.width + row % blocks * width;
                    for (unsigned i = 0; i < width; ++i) if (pixels[width + i]) target[i] = pixels[i];
                }
            } else if (event == ats::WefaxEvent::Finished || event == ats::WefaxEvent::Cropped) {
                out.raster.height = std::min(out.raster.height, row);
                out.raster.pixels.resize(out.raster.width * out.raster.height);
                out.ended = true;
                out.cropped = event == ats::WefaxEvent::Cropped;
                out.aptStop = event == ats::WefaxEvent::Finished;
            }
        }, &image, repair);
        replayPcm(replay, [&](const auto* pcm, auto size, auto, bool gap) {
            if (gap) {
                stream.reset();
                if (image.raster.height && !image.ended) image.partial = image.ended = true;
                ++input.epoch;
                input.position = 0;
            }
            input.push(stream, pcm, size, rate / 8, image);
        });
        for (unsigned i = 0; repair && !image.ended && i < 4; ++i)
            stream.runRepair(input.scratch.data(), input.scratch.size(), ImageReplayPcm::read, nullptr, &input);
        if (replay.autoDeep) {
            const auto fax = stream.status();
            std::cerr << "fax_lock=" << int(fax.lock) << " lpm=" << fax.lpm << " afc_hz=" << fax.afcHz
                      << " confidence=" << fax.confidence << " mid_frame=" << fax.midFrame
                      << " iq=" << fax.iq << " line_us=" << fax.lineUs << " integrated=" << fax.integratedPixels
                      << " refined_blocks=" << fax.repairedBlocks << '\n';
        }
    }
    if (!image.raster.height) throw std::runtime_error("live replay produced no image rows");
    std::cerr << "vis=" << image.vis << " rows=" << image.raster.height << " missing=" << image.missing
              << " partial=" << (image.partial || !image.ended || image.cropped || image.missing != 0 ||
                                   image.uncertainRows.any() || image.grayscale);
    if (sstv && image.uncertainRows.any()) std::cerr << " uncertain=" << image.uncertainRows.count();
    if (replay.autoDeep) std::cerr << " repaired=" << image.repaired;
    if (image.enhanced) std::cerr << " enhanced=" << image.enhanced << " grayscale=" << image.grayscale;
    if (sstv && replay.autoDeep && sstvSync.pcmRows)
        std::cerr << " pcm_sync=" << sstvSync.pcmRows << " afc_hz=" << sstvAfc
                  << " period_ms=" << sstvSync.periodMs << " acquired_s=" << sstvSync.acquisitionSeconds
                  << " sync_confidence=" << sstvSync.confidence;
    if (!sstv) std::cerr << " cropped=" << image.cropped << " apt_stop=" << image.aptStop;
    std::cerr << '\n';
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
    std::string_view mode = argv[1];
    const bool cwEvents = mode == "cw-events";
    const bool cwMultiple = mode == "cw-wide-x3";
    const bool cwWide = mode == "cw-wide" || cwMultiple;
    const bool cwStream = mode == "cw" || cwEvents || cwWide;
    const bool historyTrial = cwEvents && replay && replay->autoDeep && argc == 6;
    if (cwEvents || cwWide || mode == "cw-window") mode = "cw";
    const double pskBaud = mode == "psk31" ? 31.25 : mode == "psk63" ? 62.5 :
                           mode == "psk125" ? 125 : mode == "psk250" ? 250 : 0;
    const bool psk = pskBaud != 0;
    if ((mode == "cw" && argc != (cwWide ? 6 : 5) && !historyTrial) || (psk && argc != 4) || (mode == "dtmf" && argc != 3) ||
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
    if (cwStream) {
        const bool events = cwEvents || cwWide;
        const bool deep = replay && replay->autoDeep;
        if (deep && rate != 12000) throw std::invalid_argument("CW AUTO DEEP requires 12 kHz PCM");
        ats::CwStream decoder(rate, tone, std::stod(argv[4]), cwMultiple, cwWide, cwWide ? std::stof(argv[5]) : 0);
        struct Format { bool events, deep, wide; } format{events, deep, cwWide};
        const auto output = [](void* context, const ats::CwEvent& event) {
            const auto& format = *static_cast<const Format*>(context);
            if (format.events) {
                std::cout << event.begin << '\t' << event.end << '\t' << event.ready << '\t'
                          << int(event.character) << '\t' << event.toneHz << '\t' << event.wpm
                          << '\t' << event.quality << '\t' << event.uncertain;
                if (format.deep) std::cout << '\t' << event.repaired;
                if (format.wide) std::cout << '\t' << unsigned(event.channel);
                std::cout << '\n';
            } else std::cout << event.character;
        };
        const auto blocks = replay ? *replay : Replay{1200, std::nullopt, ats::FtDepth::Normal};
        if (!deep) {
            replayPcm(blocks, [&](const auto* pcm, auto size, auto index, bool gap) {
                if (gap) decoder.reset(index);
                decoder.push({pcm, size, rate}, output, &format);
            });
            decoder.finish(output, &format);
        } else {
            const std::string_view trial = historyTrial ? argv[5] : "";
            if (historyTrial && trial != "missing" && trial != "gap" && trial != "stale" &&
                trial != "deadline" && trial != "overwrite" && trial != "cancel" && trial != "backlog")
                throw std::invalid_argument("invalid CW history trial");
            std::vector<std::int16_t> pcmHistory(trial == "missing" ? 0 : 8 * rate);
            ats::PcmHistory history(pcmHistory.data(), pcmHistory.size());
            auto scratch = std::make_unique<ats::CwRepairWorkspace>();
            ats::CwRepair repair(*scratch, tone != 0);
            struct Output {
                ats::CwRepair& repair;
                ats::CwStream::Sink sink;
                Format& format;
            } dispatch{repair, output, format};
            const auto sink = [](void* context, const ats::CwEvent& event) {
                auto& d = *static_cast<Output*>(context);
                d.repair.submit(event, d.sink, &d.format);
            };
            struct Input { ats::PcmHistory& history; bool cancel; } input{history, trial == "cancel"};
            const auto read = [](void* context, std::uint64_t begin, std::uint64_t end, std::uint32_t epoch,
                                 std::uint64_t pos, std::size_t count, std::int16_t* out) {
                auto& source = *static_cast<Input*>(context);
                if (source.cancel && count && pos > begin) return ats::PcmRangeStatus::Cancelled;
                auto& ring = source.history;
                const auto status = ring.status(begin, end, epoch);
                return status == ats::PcmRangeStatus::Ready && count ? ring.copy(pos, count, epoch, out) : status;
            };
            std::uint32_t epoch = 0;
            std::uint64_t position = 0;
            std::size_t filled = 0;
            bool overwritten = false;
            const auto work = [&] {
                if (trial == "backlog") return;
                if (trial == "overwrite" && repair.pending() && !overwritten) {
                    std::array<std::int16_t, 60> zeros{};
                    history.append(position + 8 * rate, epoch, zeros.data(), zeros.size());
                    overwritten = true;
                }
                const auto now = position + (trial == "deadline" ? 3601 : 0);
                for (unsigned i = 0; i < 24 && repair.pending(); ++i)
                    if (!repair.work(now, read, &input, output, &format)) break;
            };
            replayPcm(blocks, [&](const auto* pcm, auto size, auto index, bool gap) {
                if (gap) {
                    repair.reset(++epoch, index);
                    decoder.reset(index);
                    filled = 0;
                }
                while (size) {
                    const auto count = std::min<std::size_t>(size, 1200 - filled);
                    if (trial != "gap" || index / 1200 % 2 == 0)
                        history.append(index, epoch + (trial == "stale"), pcm, count);
                    decoder.push({pcm, count, rate}, sink, &dispatch);
                    index += count;
                    pcm += count;
                    size -= count;
                    position = index;
                    if ((filled += count) == 1200) {
                        filled = 0;
                        work();
                    }
                }
            });
            decoder.finish(sink, &dispatch);
            work();
            repair.finish(position, output, &format);
            const auto& stats = repair.stats();
            std::cerr << "cw_deep queued=" << stats.queued << " attempts=" << stats.attempts
                      << " completed=" << stats.completed << " accepted=" << stats.accepted
                      << " rejected=" << stats.rejected << " expired=" << stats.expired
                      << " overloaded=" << stats.overloaded << " unavailable=" << stats.unavailable
                      << " gaps=" << stats.gaps << " overwritten=" << stats.overwritten
                      << " cancelled=" << stats.cancelled << " samples_read=" << stats.samplesRead
                      << " merged=" << stats.merged
                      << " peak_hold_samples=" << stats.peakHoldSamples
                      << " history_bytes=" << pcmHistory.size() * sizeof(std::int16_t)
                      << " scratch_bytes=" << sizeof(ats::CwRepairWorkspace)
                      << " repair_state_bytes=" << sizeof(ats::CwRepair) << '\n';
        }
        const auto status = decoder.status();
        std::cerr << "tone_hz=" << status.toneHz << " wpm=" << status.wpm
                  << " workspace_bytes=" << decoder.workspaceBytes() << '\n';
        return;
    }
    if (replay) {
        if (rate < 8000 || rate > 48000) throw std::invalid_argument("unsupported sample rate");
        if (mode == "rtty") {
            ats::RttyStream decoder(rate, tone, std::stod(argv[4]), std::stod(argv[5]), std::stod(argv[6]));
            replayPcm(*replay, [&](const auto* pcm, auto size, auto, bool gap) {
                if (gap) {
                    std::cout << decoder.finish().text;
                    decoder.reset();
                }
                std::cout << decoder.push({pcm, size, rate}).text;
            });
            std::cout << decoder.finish().text;
            return;
        }
        std::vector<std::int16_t> window;
        const auto plan = ats::textWindowPlan(rate, psk);
        window.reserve(plan.capacity());
        std::size_t begin = 0;
        bool figures = false;
        const double second = psk ? 0 : std::stod(argv[4]);
        const auto decode = [&](std::size_t end) {
            const ats::AudioView audio{window.data(), window.size(), rate};
            const ats::TextRange range{begin, end};
            const auto result = mode == "cw" ? ats::decodeCw(audio, tone, second, range) :
                                psk ? ats::decodePsk(audio, tone, pskBaud, range) :
                                ats::decodeNavtexBlock(audio, tone, second, range, figures);
            std::cout << result.text;
        };
        replayPcm(*replay, [&](const auto* pcm, auto size, auto, bool gap) {
            if (gap) {
                window.clear();
                begin = 0;
                figures = false;
            }
            while (size) {
                const auto limit = plan.capacity() - (begin ? 0 : plan.before);
                const auto count = std::min(size, limit - window.size());
                window.insert(window.end(), pcm, pcm + count);
                pcm += count;
                size -= count;
                if (window.size() != limit) continue;
                decode(begin + plan.step);
                window.erase(window.begin(), window.end() - plan.overlap());
                begin = plan.before;
            }
        });
        if (window.size() > begin) decode(window.size() + 1);
        return;
    }
    const auto pcm = readAudio(rate, 120);
    const ats::AudioView audio{pcm.data(), pcm.size(), rate};
    const auto result = mode == "cw" ? ats::decodeCw(audio, tone, std::stod(argv[4])) :
                        psk ? ats::decodePsk(audio, tone, pskBaud) :
                        mode == "navtex" ? ats::decodeNavtex(audio, tone, std::stod(argv[4])) :
                        ats::decodeRtty(audio, tone, std::stod(argv[4]), std::stod(argv[5]), std::stod(argv[6]));
    std::cout << result.text;
    std::cerr << std::fixed << std::setprecision(2) << "tone_hz=" << result.toneHz
              << (mode == "cw" ? " wpm=" : " baud=") << result.speed << '\n';
}

void decodeHell(int rate, float toneHz, const Replay& replay) {
    struct Reception {
        std::vector<ats::HellColumn> columns;
        std::size_t active = 0;
    } reception;
    ats::HellStream decoder(rate, toneHz, [](void* data, const ats::HellColumn& pixels, bool active) {
        auto& rx = *static_cast<Reception*>(data);
        if (rx.columns.size() >= 16000) throw std::invalid_argument("Feld Hell raster exceeds the replay limit");
        rx.columns.push_back(pixels);
        rx.active += active;
    }, &reception);
    replayPcm(replay, [&](const auto* pcm, auto size, auto, bool gap) {
        if (gap) {
            decoder.reset();
            if (!reception.columns.empty() && reception.columns.size() < 16000) {
                ats::HellColumn blank;
                blank.fill(255);
                reception.columns.push_back(blank);
            }
        }
        decoder.push({pcm, size, rate});
    });
    const auto width = static_cast<unsigned>(reception.columns.size());
    if (!width) throw std::invalid_argument("Feld Hell replay needs at least one complete column");
    ats::Raster raster{width, 2 * ats::HellRows, 1, {}};
    raster.pixels.reserve(raster.width * raster.height);
    for (unsigned y = 0; y < raster.height; ++y)
        for (const auto& column : reception.columns)
            raster.pixels.push_back(column[y % ats::HellRows]);
    std::cerr << "columns=" << width << " active=" << reception.active << '\n';
    writeRaster(raster);
}

void decodePacket(int rate, const Replay& replay) {
    struct Reception { unsigned epoch = 0; double offset = 0; int rate; } reception{0, 0, rate};
    std::cout << "epoch\tstream_end_s\tbytes\tframe\n" << std::fixed << std::setprecision(6);
    ats::PacketStream decoder(rate, [](void* data, const ats::PacketFrame& frame) {
        const auto& rx = *static_cast<const Reception*>(data);
        std::cout << rx.epoch << '\t' << rx.offset + double(frame.endSample) / rx.rate << '\t'
                  << frame.size << '\t' << ats::formatPacket(frame) << '\n';
    }, &reception);
    replayPcm(replay, [&](const auto* pcm, auto size, auto offset, bool gap) {
        if (gap) {
            decoder.reset();
            ++reception.epoch;
            reception.offset = double(offset) / rate;
        }
        decoder.push({pcm, size, rate});
    });
    const auto stats = decoder.stats();
    std::cerr << "frames=" << stats.frames << " bad_fcs_candidates=" << stats.badFcs
              << " malformed_candidates=" << stats.malformed << '\n';
}

void decodeFramedFsk(std::string_view mode, int rate, float center, bool expandJs8, const Replay& replay) {
    if (rate != ats::FramedFskStream::sampleRate) throw std::invalid_argument("framed FSK requires 12 kHz PCM");
    using Mode = ats::FramedFskMode;
    const auto selected = mode == "js8" ? Mode::Js8Normal :
                          mode == "js8-slow" ? Mode::Js8Slow :
                          mode == "js8-fast" ? Mode::Js8Fast :
                          mode == "js8-40" ? Mode::Js8_40 :
                          mode == "jtty" ? Mode::Jtty :
                          mode == "jt9" ? Mode::Jt9 :
                          mode == "jt65a" ? Mode::Jt65A :
                          mode == "jt65b" ? Mode::Jt65B :
                          mode == "fst4" ? Mode::Fst4_60 : Mode::Fst4w_120;
    struct Reception { unsigned epoch = 0; double offset = 0; } reception;
    std::cout << "epoch\tstream_start_s\taudio_hz\tsync_score\tmessage\n" << std::fixed << std::setprecision(3);
    ats::FramedFskStream decoder(selected, [](void* data, const ats::FramedFskMessage& result) {
        const auto& rx = *static_cast<const Reception*>(data);
        std::cout << rx.epoch << '\t' << rx.offset + double(result.startSample) / ats::FramedFskStream::sampleRate
                  << '\t' << result.audioHz << '\t' << result.syncScore << '\t' << result.text << '\n';
    }, &reception, center, expandJs8);
    replayPcm(replay, [&](const auto* pcm, auto size, auto offset, bool gap) {
        if (gap) {
            decoder.reset();
            ++reception.epoch;
            reception.offset = double(offset) / rate;
        }
        decoder.push({pcm, size, rate});
    });
}

void decodeKeyboardFsk(std::string_view mode, int rate, float center, bool reverse, const Replay& replay) {
    if (rate != ats::KeyboardFskStream::sampleRate) throw std::invalid_argument("keyboard FSK requires 12 kHz PCM");
    using Mode = ats::KeyboardFskMode;
    const auto selected = mode == "mfsk16" ? Mode::Mfsk16 :
                          mode == "olivia" ? Mode::Olivia32_1000 :
                          mode == "domino11" ? Mode::Domino11 : Mode::Domino16;
    ats::KeyboardFskStream decoder(selected, center, [](void*, char value) { std::cout << value; }, nullptr, reverse);
    replayPcm(replay, [&](const auto* pcm, auto size, auto, bool gap) {
        if (gap) decoder.reset();
        decoder.push({pcm, size, rate});
    });
}

void decodeMt63(std::string_view mode, int rate, float center, const Replay& replay) {
    if (rate != ats::Mt63Stream::sampleRate) throw std::invalid_argument("MT63 needs 12 kHz PCM");
    ats::Mt63Stream decoder(center, mode == "mt63-1000l", [](void*, char value) { std::cout << value; }, nullptr);
    replayPcm(replay, [&](const auto* pcm, auto size, auto, bool gap) {
        if (gap) decoder.reset();
        decoder.push({pcm, size, rate});
    });
}

void decodeWspr(int rate, const Replay& replay) {
    if (rate != ats::WsprStream::sampleRate && rate != 24000 && rate != 48000)
        throw std::invalid_argument("WSPR needs 12000, 24000 or 48000 Hz PCM");
    struct Context { unsigned epoch = 0; double offset = 0; } context;
    std::cout << "epoch\tstream_offset_s\taudio_hz\tdrift_hz\tsync_score\tconfidence\tmessage\n"
              << std::fixed << std::setprecision(3);
    ats::WsprStream decoder([](void* data, const ats::WsprMessage& message) {
        const auto& ctx = *static_cast<const Context*>(data);
        std::cout << ctx.epoch << '\t' << ctx.offset + message.startSeconds << '\t' << message.audioHz << '\t'
                  << message.driftHz << '\t' << message.sync << '\t' << message.confidence << '\t'
                  << message.text << '\n';
    }, &context);
    std::optional<ats::PcmDecimator> decimator;
    if (rate != ats::WsprStream::sampleRate) decimator.emplace(rate);
    std::vector<std::int16_t> downsampled;
    if (decimator) downsampled.resize(replay.block);
    replayPcm(replay, [&](const auto* pcm, auto size, auto offset, bool gap) {
        if (gap) {
            while (decoder.work(true)) {}
            decoder.reset();
            if (decimator) decimator->reset();
            ++context.epoch;
            context.offset = double(offset) / rate;
        }
        if (decimator) {
            std::size_t written = 0;
            for (std::size_t i = 0; i < size; ++i) {
                if (auto sample = decimator->push(pcm[i])) downsampled[written++] = *sample;
            }
            size = written;
            pcm = downsampled.data();
        }
        decoder.push({pcm, size, ats::WsprStream::sampleRate});
        while (decoder.work()) {}
    });
    while (decoder.work(true)) {}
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
        if (mode == "ft8" || mode == "ft4" || mode == "ft2") {
            if (argc > 3 && (!replay || argc != 4 || std::string_view(argv[3]) != "eof"))
                throw std::invalid_argument("invalid FT mode arguments");
            if (replay) replay->finish = argc == 4;
            const auto protocol = mode == "ft8" ? ats::FtProtocol::Ft8 :
                                  (mode == "ft4" ? ats::FtProtocol::Ft4 : ats::FtProtocol::Ft2);
            const int rate = argc >= 3 ? std::stoi(argv[2]) : ats::Ft8Decoder::sampleRate;
            if (replay) replayFt(protocol, rate, *replay);
            else decodeFt(protocol, rate);
        }
        else if (mode == "cw-acquire" || mode == "cw-acquire-x3") {
            if (replay || (argc != 4 && argc != 5))
                throw std::invalid_argument("usage: cw-acquire TONE_HZ WPM [UPPER_HZ] (0 = automatic)");
            acquireCw(std::stof(argv[2]), std::stof(argv[3]), argc == 5 ? std::stof(argv[4]) : ats::CwAcquisition::maxTone,
                      mode == "cw-acquire-x3");
        }
        else if (mode == "mt63-1000s" || mode == "mt63-1000l") {
            if (argc != 4) throw std::invalid_argument("usage: mt63-1000s|mt63-1000l RATE CENTER_HZ");
            decodeMt63(mode, std::stoi(argv[2]), std::stof(argv[3]),
                       replay.value_or(Replay{1500, std::nullopt, ats::FtDepth::Normal}));
        }
        else if (mode == "mfsk16" || mode == "olivia" || mode == "domino11" || mode == "domino16") {
            if (argc != 4 && argc != 5) throw std::invalid_argument("usage: keyboard mode requires RATE CENTER_HZ [REVERSE]");
            decodeKeyboardFsk(mode, std::stoi(argv[2]), std::stof(argv[3]), argc == 5 && std::stoi(argv[4]) != 0,
                              replay.value_or(Replay{1500, std::nullopt, ats::FtDepth::Normal}));
        }
        else if (mode == "js8" || mode == "js8-slow" || mode == "js8-fast" || mode == "js8-40" ||
                 mode == "fst4" || mode == "fst4w" ||
                 mode == "jt9" || mode == "jt65a" || mode == "jt65b" || mode == "jtty") {
            if (argc != 4 && argc != 5) throw std::invalid_argument("usage: framed mode requires RATE CENTER_HZ [RAW_JS8]");
            decodeFramedFsk(mode, std::stoi(argv[2]), std::stof(argv[3]), argc != 5 || std::stoi(argv[4]) == 0,
                            replay.value_or(Replay{1500, std::nullopt, ats::FtDepth::Normal}));
        }
        else if (mode == "packet1200") {
            if (argc != 3) throw std::invalid_argument("usage: packet1200 RATE");
            decodePacket(std::stoi(argv[2]), replay.value_or(Replay{1500, std::nullopt, ats::FtDepth::Normal}));
        } else if (mode == "feld-hell") {
            if (argc != 4) throw std::invalid_argument("usage: feld-hell RATE TONE");
            decodeHell(std::stoi(argv[2]), std::stof(argv[3]), replay.value_or(Replay{1500, std::nullopt, ats::FtDepth::Normal}));
        } else if (mode == "wspr") {
            if (argc != 3) throw std::invalid_argument("usage: wspr RATE");
            decodeWspr(std::stoi(argv[2]), replay.value_or(Replay{3840, std::nullopt, ats::FtDepth::Normal, false}));
        } else if (mode == "sstv" || mode == "wefax") {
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
