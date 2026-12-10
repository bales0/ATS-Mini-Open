#include "image_decoder.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <new>
#include <optional>
#ifdef ARDUINO_ARCH_ESP32
#include <esp_heap_caps.h>
#endif
#include <stdexcept>
#include <utility>

namespace ats {
namespace image_detail {

class FmTrace {
public:
    explicit FmTrace(AudioView audio) : FmTrace(audio.rate, 0) {
        if (!audio.count || !audio.samples) throw std::invalid_argument("expected nonempty mono PCM16");
        push(audio.samples, audio.count);
    }

    FmTrace(int rate, std::size_t capacity)
        : rate_(rate), capacity_(capacity), last_(-static_cast<double>(rate)) {
        if (rate < 8000 || rate > 48000) throw std::invalid_argument("expected audio at 8000 to 48000 Hz");
        if (!capacity) return;
#ifdef ARDUINO_ARCH_ESP32
        ring_.reset(static_cast<Tone*>(heap_caps_malloc(capacity * sizeof(Tone), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)));
#else
        ring_.reset(static_cast<Tone*>(std::malloc(capacity * sizeof(Tone))));
#endif
        if (!ring_) throw std::bad_alloc();
    }

    void reset() {
        written_ = samples_ = 0;
        dc_ = prev_ = 0;
        last_ = -static_cast<double>(rate_);
        tones_.clear();
    }

    void push(const std::int16_t* samples, std::size_t count) {
        for (std::size_t i = 0; i < count; ++i, ++samples_) {
            dc_ += (samples[i] - dc_) * 0.006;
            const double current = samples[i] - dc_;
            if ((current >= 0) != (prev_ >= 0)) {
                const double crossing = static_cast<double>(samples_) - current / (current - prev_);
                const double period = crossing - last_;
                if (period >= rate_ / 5600.0 && period <= rate_ / 1800.0) {
                    const Tone tone{(last_ + crossing) * 0.5, static_cast<float>(rate_ * 0.5 / period)};
                    if (capacity_) {
                        new (&ring_.get()[written_++ % capacity_]) Tone(tone);
                    } else {
                        tones_.push_back(tone);
                    }
                }
                last_ = crossing;
            }
            prev_ = current;
        }
    }

    double duration() const { return static_cast<double>(samples_) / rate_; }

    double hz(double seconds) const {
        const double sample = seconds * rate_;
        const auto end = capacity_ ? written_ : tones_.size();
        const auto begin = capacity_ && end > capacity_ ? end - capacity_ : 0;
        auto at = [this](std::size_t i) -> const Tone& {
            return capacity_ ? ring_.get()[i % capacity_] : tones_[i];
        };
        auto low = begin, high = end;
        while (low < high) {
            const auto middle = low + (high - low) / 2;
            if (at(middle).sample < sample) low = middle + 1;
            else high = middle;
        }
        if (low == begin || low == end) return 0;
        const auto& left = at(low - 1);
        const auto& right = at(low);
        if (right.sample - left.sample > rate_ / 500.0) return 0;
        const double mix = (sample - left.sample) / (right.sample - left.sample);
        return left.hz + (right.hz - left.hz) * mix;
    }

private:
    struct Tone { double sample; float hz; };
    const int rate_;
    const std::size_t capacity_;
    std::size_t written_ = 0;
    std::uint64_t samples_ = 0;
    double dc_ = 0, prev_ = 0, last_;
    std::vector<Tone> tones_;
    std::unique_ptr<Tone, decltype(&std::free)> ring_{nullptr, &std::free};
};

bool near(double y, double x, double tolerance = 65) { return std::abs(y - x) <= tolerance; }

int visAt(const FmTrace& trace, double t) {
    if (!near(trace.hz(t - 0.004), 1900) || !near(trace.hz(t + 0.003), 1200) ||
        !near(trace.hz(t + 0.018), 1200) || !near(trace.hz(t + 0.285), 1200)) return -1;
    int code = 0, parity = 0;
    for (int bit = 0; bit < 8; ++bit) {
        const auto pitch = trace.hz(t + 0.045 + 0.030 * bit);
        if (!near(pitch, 1300) && !near(pitch, 1100)) return -1;
        if (near(pitch, 1100)) { code |= 1 << bit; parity ^= 1; }
    }
    return parity == 0 ? code & 127 : -1;
}

std::pair<int, double> readVis(const FmTrace& trace) {
    for (double t = 0.025; t + 0.30 < trace.duration(); t += 0.001) {
        if (const int code = visAt(trace, t); code >= 0) return {code, t + 0.3};
    }
    throw std::invalid_argument("SSTV VIS header not found");
}

std::uint8_t byte(double level) {
    return static_cast<std::uint8_t>(std::lround(std::clamp(level, 0.0, 255.0)));
}

std::uint8_t shade(const FmTrace& trace, double at, double offset = 0) {
    return byte((trace.hz(at) - offset - 1500) * (255.0 / 800));
}

std::optional<double> findSyncEnd(const FmTrace& trace, double predicted) {
    for (int step = -14; step <= 14; ++step) {
        const double t = predicted + step * 0.00025;
        const double after = trace.hz(t + 0.0004);
        if (near(trace.hz(t - 0.0012), 1200) && after && !near(after, 1200)) return t;
    }
    return {};
}

struct SstvFormat {
    unsigned vis, height;
    const char* name;
    double scan, separator, sync, line;
    bool robot, scottie;

    double firstSync(double start) const {
        return start + sync + (scottie ? sync + 2 * (scan + separator) : 0);
    }
    double pixelsAfterSync() const {
        return robot ? 0.141 : (scottie ? separator + scan : 3 * scan + 3 * separator);
    }
};

constexpr SstvFormat rgbFormat(unsigned vis, const char* name, double scan, bool scottie) {
    const double separator = scottie ? 0.0015 : 0.000572;
    const double sync = scottie ? 0.009 : 0.004862;
    return {vis, 256, name, scan, separator, sync, sync + 3 * scan + (scottie ? 3 : 4) * separator, false, scottie};
}

constexpr SstvFormat formats[] = {
    {8, 240, "Robot 36", 0, 0, 0.009, 0.150, true, false},
    rgbFormat(44, "Martin M1", 0.146432, false),
    rgbFormat(40, "Martin M2", 0.073216, false),
    rgbFormat(60, "Scottie S1", 0.138240, true),
    rgbFormat(56, "Scottie S2", 0.088064, true)
};

const SstvFormat* findFormat(unsigned vis) {
    for (const auto& format : formats) if (format.vis == vis) return &format;
    return nullptr;
}

struct SstvRows {
    std::array<std::uint8_t, SstvWidth * 3> current{}, previous{};
    std::array<std::uint8_t, SstvWidth> chroma{};

    void decode(const FmTrace& trace, const SstvFormat& format, unsigned y, double edge,
                double scale = 1, double offset = 0) {
        const auto pixel = [&](double t) { return shade(trace, edge + t * scale, offset); };
        const double red = format.separator + (format.scottie ? 0 : 2 * (format.separator + format.scan));
        const double green = format.scottie ? -format.sync - 2 * format.scan - format.separator : format.separator;
        for (unsigned x = 0; x < SstvWidth; ++x) {
            const double fraction = (x + 0.5) / SstvWidth;
            const auto pos = x * 3;
            if (format.robot) {
                const auto luma = pixel(0.003 + fraction * 0.088);
                const auto color = pixel(0.097 + fraction * 0.044);
                if (y % 2 == 0) {
                    chroma[x] = color;
                    previous[pos] = luma;
                } else {
                    const double cr = chroma[x] - 128.0;
                    const double cb = color - 128.0;
                    const auto convert = [&](std::uint8_t* rgb, double value) {
                        rgb[0] = byte(value + 1.402 * cr);
                        rgb[1] = byte(value - 0.344136 * cb - 0.714136 * cr);
                        rgb[2] = byte(value + 1.772 * cb);
                    };
                    convert(previous.data() + pos, previous[pos]);
                    convert(current.data() + pos, luma);
                }
            } else {
                current[pos] = pixel(red + fraction * format.scan);
                current[pos + 1] = pixel(green + fraction * format.scan);
                current[pos + 2] = pixel(green + format.scan + format.separator + fraction * format.scan);
            }
        }
    }
};

double faxLeading(const FmTrace& trace, double t) {
    const double before = trace.hz(t - 0.002), after = trace.hz(t + 0.002);
    if (near(before, 1500, 100) && near(after, 2300, 100)) return 2300;
    if (near(before, 2300, 100) && near(after, 1500, 100)) return 1500;
    return 0;
}

bool faxPulse(const FmTrace& trace, double at, double line, double pulse) {
    return faxLeading(trace, at) == pulse && near(trace.hz(at + 0.025 * line), pulse, 120) &&
           near(trace.hz(at + 0.085 * line), 3800 - pulse, 120) &&
           near(trace.hz(at + 0.45 * line), 3800 - pulse, 120);
}

std::pair<double, double> faxPhasing(const FmTrace& trace, double line, double duration) {
    // Locate repeated short black/white transitions once per nominal image line.
    constexpr double coarse = 0.001;
    for (double t = 0.003; t + 3 * line < std::min(duration, 70.0); t += coarse) {
        const double pulse = faxLeading(trace, t);
        if (!pulse || !faxPulse(trace, t, line, pulse)) continue;
        double last = t;
        unsigned matched = 1;
        for (double next = t + line; next + 0.5 * line < duration; next += line) {
            double found = 0;
            for (int step = -10; step <= 10; ++step) {
                const double mark = next + step * coarse;
                if (faxPulse(trace, mark, line, pulse)) { found = mark; break; }
            }
            if (found == 0) {
                if (matched >= 3) {
                    const double measured = (last - t) / (matched - 1);
                    return {last + measured, measured};
                }
                break;
            }
            last = found;
            ++matched;
        }
    }
    throw std::invalid_argument("WEFAX phasing not found, specify the first image line manually");
}

std::uint8_t faxPixel(const FmTrace& trace, double start, double line, unsigned x, unsigned width,
                      unsigned row, double slant, bool reversed) {
    double column = std::fmod(x + 0.5 + row * slant, width);
    if (column < 0) column += width;
    const auto pixel = shade(trace, start + column * line / width);
    return reversed ? 255 - pixel : pixel;
}

} // namespace image_detail

using namespace image_detail;

const char* sstvName(unsigned vis) {
    const auto* format = findFormat(vis);
    return format ? format->name : "";
}

unsigned sstvHeight(unsigned vis) {
    const auto* format = findFormat(vis);
    return format ? format->height : 0;
}

struct SstvStream::Impl {
    // At most 5600 crossings per second. Keep more than one longest line and
    // service the trace at most every 1/8 s, including when a caller pushes a large buffer.
    static constexpr std::size_t ToneCapacity = 4096;
    FmTrace trace;
    SstvSink sink;
    void* context;
    const SstvFormat* format = nullptr;
    const SstvFormat* const midFrameFormat;
    const bool autoMidFrame, useAfc;
    SstvRows rows;
    double search = 0.025, expected = 0;
    double period = 0, lastEdge = 0, pitchOffset = 0;
    struct Probe {
        double edge = 0;
        unsigned matches = 0;
    };
    std::array<Probe, sizeof(formats) / sizeof(formats[0])> probes{};
    double probe = 0.025;
    const unsigned serviceInterval;
    unsigned row = 0, published = 0, missed = 0, samplesUntilService;
    bool robotEven = false;

    Impl(int rate, SstvSink callback, void* user, int midFrameVis, bool afc)
        : trace(rate, ToneCapacity), sink(callback), context(user),
          midFrameFormat(midFrameVis < 0 ? nullptr : findFormat(midFrameVis)),
          autoMidFrame(midFrameVis == SstvAutoMidFrame), useAfc(afc),
          serviceInterval(rate / 8), samplesUntilService(serviceInterval) {}

    bool syncEdge(double at, const SstvFormat& mode, double pitch) const {
        const double after = trace.hz(at + 0.0005);
        return near(trace.hz(at - mode.sync * 0.55), pitch, 100) &&
               near(trace.hz(at - 0.0012), pitch, 90) && after && !near(after, pitch, 105);
    }

    void startImage(const SstvFormat& mode, double edge, bool partial) {
        format = &mode;
        expected = edge;
        period = format->line;
        lastEdge = pitchOffset = 0;
        row = published = missed = 0;
        robotEven = false;
        sink(context, partial ? SstvEvent::StartedPartial : SstvEvent::Started, format->vis, 0, nullptr);
    }

    void probeMidFrame(double duration) {
        if (!midFrameFormat && !autoMidFrame) return;
        probe = std::max(probe, duration - 0.55);
        for (; probe + 0.095 < duration; probe += 0.0005) {
            const double after = trace.hz(probe + 0.0005);
            if (!after || near(after, 1200, 105) || !near(trace.hz(probe - 0.0012), 1200, 90)) continue;
            const SstvFormat* detected = nullptr;
            unsigned matches = 0;
            for (std::size_t i = 0; i < probes.size(); ++i) {
                const auto& mode = formats[i];
                if (!autoMidFrame && &mode != midFrameFormat) continue;
                if (!near(trace.hz(probe - mode.sync * 0.55), 1200, 100)) continue;
                auto& track = probes[i];
                if (track.edge && probe - track.edge < mode.line * 0.5) continue;
                track.matches = track.edge && std::abs(probe - track.edge - mode.line) < 0.008 ? track.matches + 1 : 1;
                track.edge = probe;
                if (track.matches < (autoMidFrame ? 4U : 3U) ||
                    (mode.robot && !near(trace.hz(probe + 0.093), 1500, 100))) continue;
                detected = &mode;
                ++matches;
            }
            if (matches == 1) {
                startImage(*detected, probe, true);
                return;
            }
        }
    }

    void detectVis(double duration) {
        search = std::max(search, duration - 0.55);
        while (search + 0.302 < duration) {
            const double candidate = search;
            search += 0.001;
            const int vis = visAt(trace, candidate);
            if (vis < 0) continue;
            search = candidate + 0.300;
            const auto* detected = findFormat(vis);
            if (!detected) continue;
            if (format && published != format->height)
                sink(context, SstvEvent::Interrupted, format->vis, published, nullptr);
            startImage(*detected, detected->firstSync(search), false);
            return;
        }
    }

    void publishRow(unsigned y, const std::uint8_t* pixels) {
        while (published < y)
            sink(context, SstvEvent::MissingRow, format->vis, published++, nullptr);
        sink(context, SstvEvent::Row, format->vis, published++, pixels);
    }

    void service() {
        const double duration = trace.duration();
        if (!format || missed >= 2) detectVis(duration);
        while (true) {
            if (!format) {
                probeMidFrame(duration);
                if (!format) return;
            }
            const int radius = missed ? 48 : 16;
            if (duration < expected + format->pixelsAfterSync() * (period / format->line) + radius * 0.00025) return;
            double edge = 0;
            for (int step = 0; step <= radius && !edge; ++step) {
                for (int direction : {-1, 1}) {
                    const double candidate = expected + direction * step * 0.00025;
                    if (syncEdge(candidate, *format, 1200 + pitchOffset)) {
                        edge = candidate;
                        break;
                    }
                }
            }
            if (edge) {
                if (lastEdge) {
                    const double measured = (edge - lastEdge) / (missed + 1);
                    period += 0.12 * (std::clamp(measured, format->line * 0.99, format->line * 1.01) - period);
                }
                if (useAfc) {
                    const double pitch = trace.hz(edge - format->sync * 0.55);
                    pitchOffset += 0.2 * (std::clamp(pitch - 1200, -180.0, 180.0) - pitchOffset);
                }
                lastEdge = edge;
                missed = 0;
                if (!format->robot || row % 2 == 0 || robotEven)
                    rows.decode(trace, *format, row, edge, period / format->line, pitchOffset);
                if (!format->robot) publishRow(row, rows.current.data());
                else if (row % 2 && robotEven) {
                    publishRow(row - 1, rows.previous.data());
                    publishRow(row, rows.current.data());
                }
                robotEven = row % 2 == 0;
                expected = edge + period;
            } else {
                ++missed;
                robotEven = false;
                expected += period;
            }
            if (++row == format->height || missed * period >= 15) {
                if (published != format->height)
                    sink(context, SstvEvent::Interrupted, format->vis, published, nullptr);
                search = std::max(search, expected - period + format->pixelsAfterSync());
                probe = std::max(probe, search);
                probes = {};
                format = nullptr;
            }
        }
    }
};

SstvStream::SstvStream(int rate, SstvSink sink, void* context, int midFrameVis, bool afc) {
    if (!sink) throw std::invalid_argument("expected an SSTV output callback");
    impl_ = std::make_unique<Impl>(rate, sink, context, midFrameVis, afc);
}

SstvStream::~SstvStream() = default;

void SstvStream::push(const std::int16_t* samples, std::size_t count) {
    // Keep service intervals bounded so VIS and line data are still in the ring.
    auto& decoder = *impl_;
    while (count) {
        const unsigned block = std::min<std::size_t>(count, decoder.samplesUntilService);
        decoder.trace.push(samples, block);
        decoder.samplesUntilService -= block;
        if (!decoder.samplesUntilService) {
            decoder.service();
            decoder.samplesUntilService = decoder.serviceInterval;
        }
        samples += block;
        count -= block;
    }
}

void SstvStream::reset() {
    auto& decoder = *impl_;
    if (decoder.format) decoder.sink(decoder.context, SstvEvent::Interrupted, decoder.format->vis, decoder.row, nullptr);
    decoder.trace.reset();
    decoder.format = nullptr;
    decoder.search = 0.025;
    decoder.probe = 0.025;
    decoder.probes = {};
    decoder.samplesUntilService = decoder.serviceInterval;
}

Raster decodeSstv(AudioView input) {
    const FmTrace trace(input);
    const auto [vis, start] = readVis(trace);
    const auto* format = findFormat(vis);
    if (!format) throw std::invalid_argument("unsupported SSTV VIS code");

    double expected = format->firstSync(start);
    if (trace.duration() + 0.005 < expected + (format->height - 1) * format->line + format->pixelsAfterSync()) {
        throw std::invalid_argument("SSTV recording ended before the complete image");
    }
    Raster result{SstvWidth, format->height, 3, {}};
    result.pixels.resize(result.width * result.height * 3);
    SstvRows rows;
    for (unsigned y = 0; y < result.height; ++y) {
        const double edge = findSyncEnd(trace, expected).value_or(expected);
        expected = edge + format->line;
        rows.decode(trace, *format, y, edge);
        const auto pos = y * rows.current.size();
        if (format->robot && y % 2) {
            std::copy(rows.previous.begin(), rows.previous.end(), result.pixels.begin() + pos - rows.previous.size());
        }
        if (!format->robot || y % 2) {
            std::copy(rows.current.begin(), rows.current.end(), result.pixels.begin() + pos);
        }
    }
    return result;
}

struct WefaxStream::Impl {
    // Even a 60 LPM line and a 125 ms service interval fit at the maximum crossing rate.
    static constexpr std::size_t ToneCapacity = 8192;
    FmTrace trace;
    const double nominal, slant;
    const bool reversed, autoPhase;
    WefaxSink sink;
    void* context;
    const unsigned serviceInterval;
    unsigned samplesUntilService;
    std::array<std::uint8_t, WefaxWidth> pixels{};
    double line, search = .003, first = 0, last = 0, pulse = 0, next = 0;
    unsigned matched = 0, rows = 0;
    bool receiving = false, finished = false;

    Impl(int rate, unsigned lpm, double drift, bool reverse, bool phased, WefaxSink callback, void* user)
        : trace(rate, ToneCapacity), nominal(60.0 / lpm), slant(drift), reversed(reverse), autoPhase(phased),
          sink(callback), context(user), serviceInterval(rate / 8), samplesUntilService(serviceInterval), line(nominal) {}

    bool phase(double duration) {
        while (true) {
            if (!matched) {
                if (search + .45 * nominal >= duration) return false;
                const double candidate = search;
                search += .001;
                pulse = faxLeading(trace, candidate);
                if (pulse && faxPulse(trace, candidate, nominal, pulse)) {
                    matched = 1;
                    first = last = candidate;
                }
                continue;
            }

            const double expected = last + line;
            if (expected + .01 + .45 * nominal >= duration) return false;
            double edge = 0;
            for (int step = -10; step <= 10; ++step) {
                const double candidate = expected + step * .001;
                if (faxPulse(trace, candidate, nominal, pulse)) { edge = candidate; break; }
            }
            if (edge) {
                last = edge;
                line = (last - first) / matched;
                ++matched;
            } else if (matched >= 4) {
                next = expected;
                return true;
            } else {
                // Earlier candidates may already have left the bounded trace.
                search = std::max(last + .001, duration - .60);
                matched = 0;
                line = nominal;
            }
        }
    }

    void service() {
        if (finished) return;
        const double duration = trace.duration();
        if (!receiving) {
            if (autoPhase && !phase(duration)) return;
            receiving = true;
            sink(context, WefaxEvent::Started, 0, nullptr);
        }
        while (duration >= next + line + .003) {
            for (unsigned x = 0; x < WefaxWidth; ++x) {
                pixels[x] = faxPixel(trace, next, line, x, WefaxWidth, rows, slant, reversed);
            }
            sink(context, WefaxEvent::Row, rows, pixels.data());
            next += line;
            if (++rows == WefaxMaxRows) {
                finished = true;
                sink(context, WefaxEvent::Finished, rows, nullptr);
                return;
            }
        }
    }
};

WefaxStream::WefaxStream(int rate, unsigned lpm, double slant, bool reversed, bool autoPhase,
                         WefaxSink sink, void* context) {
    if (!sink || lpm < 60 || lpm > 240 || !std::isfinite(slant) || std::abs(slant) > 4)
        throw std::invalid_argument("invalid streaming WEFAX settings");
    impl_ = std::make_unique<Impl>(rate, lpm, slant, reversed, autoPhase, sink, context);
}

WefaxStream::~WefaxStream() = default;

void WefaxStream::push(const std::int16_t* samples, std::size_t count) {
    auto& decoder = *impl_;
    while (count && !decoder.finished) {
        const unsigned block = std::min<std::size_t>(count, decoder.samplesUntilService);
        decoder.trace.push(samples, block);
        decoder.samplesUntilService -= block;
        if (!decoder.samplesUntilService) {
            decoder.service();
            decoder.samplesUntilService = decoder.serviceInterval;
        }
        samples += block;
        count -= block;
    }
}

void WefaxStream::reset() {
    auto& decoder = *impl_;
    if (decoder.finished) return;
    decoder.trace.reset();
    decoder.receiving = false;
    decoder.finished = !decoder.autoPhase;
    decoder.samplesUntilService = decoder.serviceInterval;
    decoder.search = .003;
    decoder.line = decoder.nominal;
    decoder.matched = decoder.rows = 0;
}

Raster decodeWefax(AudioView input, double lpm, unsigned width, double slant, bool reversed,
                   bool findPhasing, unsigned lineLimit) {
    if (!std::isfinite(lpm) || lpm < 60 || lpm > 240 || width < 128 || width > 2048 ||
        !std::isfinite(slant) || std::abs(slant) > 4) throw std::invalid_argument("invalid WEFAX line rate, width or slant");
    const FmTrace trace(input);
    const double duration = static_cast<double>(input.count) / input.rate;
    const auto [start, line] = findPhasing ? faxPhasing(trace, 60 / lpm, duration) : std::make_pair(0.0, 60 / lpm);
    unsigned height = duration > start ? static_cast<unsigned>((duration - start) / line) : 0;
    if (lineLimit) height = std::min(height, lineLimit);
    if (!height || height > 3600) throw std::invalid_argument("invalid or excessively long WEFAX raster");
    Raster image{width, height, 1, {}};
    image.pixels.reserve(width * height);
    for (unsigned y = 0; y < height; ++y) {
        for (unsigned x = 0; x < width; ++x) {
            image.pixels.push_back(faxPixel(trace, start + y * line, line, x, width, y, slant, reversed));
        }
    }
    return image;
}

} // namespace ats
