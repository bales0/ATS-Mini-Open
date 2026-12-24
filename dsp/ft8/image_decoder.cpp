#include "image_decoder.h"

#include <algorithm>
#include <array>
#include <bitset>
#include <cmath>
#include <complex>
#include <cstdlib>
#include <new>
#include <optional>
#ifdef ARDUINO_ARCH_ESP32
#include <esp_heap_caps.h>
#endif
#include <stdexcept>
#include <utility>

namespace ats {

HellStream::HellStream(int rate, float toneHz, Sink sink, void* context)
    : rate_(rate), sink_(sink), context_(context) {
    if (rate < 8000 || rate > 48000 || !std::isfinite(toneHz) || toneHz < 300 || toneHz > 2900 || !sink)
        throw std::invalid_argument("invalid Feld Hell rate, tone or sink");
    constexpr float tau = 6.28318530718f;
    rotationI_ = std::cos(tau * toneHz / rate);
    rotationQ_ = std::sin(tau * toneHz / rate);
    filterGain_ = 1 - std::exp(-tau * 230 / rate);
    peakDecay_ = std::exp(-4.f / (.45f * rate));
    noiseGain_ = 1 - std::exp(-4.f / (.12f * rate));
}

void HellStream::reset() {
    oscillatorI_ = 1;
    oscillatorQ_ = filterI_ = filterQ_ = basebandI_ = basebandQ_ = 0;
    peak_ = broadband_ = phase_ = 0;
    floor_ = 1;
    row_ = tick_ = sinceEdge_ = goodEdges_ = 0;
    ink_ = centered_ = false;
}

void HellStream::observe(float level) {
    constexpr float pixelsPerSecond = 245;
    const float step = 4 * pixelsPerSecond / rate_;
    phase_ += step;
    if (phase_ >= 1) {
        phase_ -= 1;
        centered_ = false;
    }

    peak_ = std::max(level, peak_ * peakDecay_);
    if (!ink_ || level < floor_) floor_ += (level - floor_) * noiseGain_;
    const float threshold = std::max({8.f, 2.7f * floor_, peak_ * (ink_ ? .28f : .45f),
                                      std::sqrt(.14f * broadband_)});
    const bool ink = level > threshold;
    ++sinceEdge_;
    if (sinceEdge_ > unsigned(rate_ / 8)) goodEdges_ = 0;
    if (ink != ink_ && sinceEdge_ * step >= .70f) {
        const float error = phase_ < .5f ? phase_ : phase_ - 1;
        const bool finishedPulse = ink_ && sinceEdge_ * step >= 1.4f && sinceEdge_ * step <= 16;
        if (std::abs(error) < .32f) {
            if (finishedPulse) goodEdges_ = std::min(goodEdges_ + 1, 8U);
            phase_ -= .22f * error;
        } else if (goodEdges_) {
            if (finishedPulse) --goodEdges_;
        } else {
            phase_ -= .35f * error;
        }
        ink_ = ink;
        sinceEdge_ = 0;
    }
    if (!centered_ && phase_ >= .5f) {
        const bool pulsed = ink_ && sinceEdge_ * step <= 2 * HellRows;
        const float black = pulsed ? std::clamp((level / std::max(peak_, 1.f) - .22f) / .55f, 0.f, 1.f) : 0.f;
        column_[HellRows - 1 - row_] = 255 - std::lround(255 * black);
        centered_ = true;
        if (++row_ == HellRows) {
            sink_(context_, column_, goodEdges_ >= 3);
            row_ = 0;
        }
    }
}

void HellStream::push(AudioView audio) {
    if (audio.rate != rate_ || (audio.count && !audio.samples)) throw std::invalid_argument("invalid Feld Hell PCM");
    for (std::size_t n = 0; n < audio.count; ++n) {
        const float input = audio.samples[n];
        broadband_ += .25f * filterGain_ * (input * input - broadband_);
        filterI_ += filterGain_ * (input * oscillatorI_ - filterI_);
        filterQ_ += filterGain_ * (input * oscillatorQ_ - filterQ_);
        basebandI_ += filterGain_ * (filterI_ - basebandI_);
        basebandQ_ += filterGain_ * (filterQ_ - basebandQ_);
        const float nextI = rotationI_ * oscillatorI_ - rotationQ_ * oscillatorQ_;
        oscillatorQ_ = rotationI_ * oscillatorQ_ + rotationQ_ * oscillatorI_;
        oscillatorI_ = nextI;
        ++tick_;
        if (tick_ % 4 == 0) observe(std::sqrt(basebandI_ * basebandI_ + basebandQ_ * basebandQ_));
        if (tick_ % 256 == 0) {
            const float scale = 1 / std::sqrt(oscillatorI_ * oscillatorI_ + oscillatorQ_ * oscillatorQ_);
            oscillatorI_ *= scale;
            oscillatorQ_ *= scale;
        }
    }
}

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

    void skip(std::size_t count) {
        samples_ += count;
        dc_ = prev_ = 0;
        last_ = static_cast<double>(samples_) - rate_;
    }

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

// Centered FIR Hilbert approximation over the image audio band at 12 kHz.
// Both quadratures refer to the same sample. The phase difference between
// consecutive samples refers to the midpoint, so pixel positions stay aligned.
class PhaseTrace {
public:
    PhaseTrace(const std::int16_t* pcm, std::size_t size, double start)
        : pcm_(pcm), size_(size), start_(start) {
        std::int64_t sum = 0;
        for (std::size_t i = 0; i < size; ++i) sum += pcm[i];
        dc_ = float(sum) / size;
    }

    double hz(double seconds) const {
        const double at = (seconds - start_) * 12000 - .5;
        if (at < 7 || at + 9 >= size_) return 0;
        const auto n = static_cast<std::size_t>(at);
        const auto a = phase(n), b = phase(n + 1);
        const float fraction = at - n;
        return a && b ? a + (b - a) * fraction : 0;
    }

private:
    float quadrature(std::size_t at) const {
        return .615f * (pcm_[at - 1] - pcm_[at + 1]) +
               .152f * (pcm_[at - 3] - pcm_[at + 3]) +
               .047f * (pcm_[at - 5] - pcm_[at + 5]) +
               .010f * (pcm_[at - 7] - pcm_[at + 7]);
    }

    float phase(std::size_t at) const {
        const float a = pcm_[at] - dc_, b = pcm_[at + 1] - dc_;
        const float qa = quadrature(at), qb = quadrature(at + 1);
        if (std::min(a * a + qa * qa, b * b + qb * qb) < 400) return 0;
        const float hz = std::atan2(a * qb - b * qa, a * b + qa * qb) * (12000.f / 6.28318530718f);
        return hz >= 900 && hz <= 2850 ? hz : 0;
    }

    const std::int16_t* pcm_;
    const std::size_t size_;
    const double start_;
    float dc_;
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

// Fraction of window power explained by one sinusoid, with DC removed.
float visEnergy(const std::int16_t* pcm, unsigned size, float hz, float minPower = 100.f) {
    const float coefficient = 2 * std::cos(hz * (6.28318530718f / 12000));
    float mean = 0;
    for (unsigned i = 0; i < size; ++i) mean += pcm[i];
    mean /= size;
    float power = 0, last = 0, previous = 0;
    for (unsigned i = 0; i < size; ++i) {
        const float sample = pcm[i] - mean;
        const float next = sample + coefficient * last - previous;
        previous = last;
        last = next;
        power += sample * sample;
    }
    if (power < size * minPower) return 0;
    return 2 * (last * last + previous * previous - coefficient * last * previous) / (size * power);
}

int integratedVis(const std::int16_t* start, bool useAfc, float& offset) {
    // Test the end of the second leader and the center of the start symbol.
    // These disjoint windows permit up to 2.5 ms of coarse start error.
    float best = 0;
    const int span = useAfc ? 180 : 0;
    for (int shift = -span; shift <= span; shift += 45) {
        const float leader = visEnergy(start - 156, 108, 1900 + shift);
        if (leader < .16f) continue;
        const float sync = visEnergy(start + 120, 120, 1200 + shift);
        const float evidence = std::min(leader, sync);
        if (evidence > best) {
            best = evidence;
            offset = shift;
        }
    }
    if (best < .20f) return -1;
    const float coarse = offset;
    best = 0;
    for (int delta = useAfc ? -20 : 0; delta <= (useAfc ? 20 : 0); delta += 10) {
        const float shift = std::clamp(coarse + delta, -180.f, 180.f);
        const float score = visEnergy(start - 288, 240, 1900 + shift) +
                            visEnergy(start + 60, 240, 1200 + shift);
        if (score > best) {
            best = score;
            offset = shift;
        }
    }
    if (visEnergy(start - 1620, 240, 1900 + offset) < .24f ||
        visEnergy(start + 3300, 240, 1200 + offset) < .24f) return -1;
    const bool standardBreak = visEnergy(start - 3660, 72, 1200 + offset) > .25f &&
                               visEnergy(start - 3960, 192, 1900 + offset) > .20f;
    // Some encoders omit the break. Require stronger evidence for those headers.
    if (!standardBreak && best < .95f) return -1;
    int code = 0, parity = 0;
    for (unsigned bit = 0; bit < 8; ++bit) {
        const auto* symbol = start + 420 + 360 * bit;
        const float zero = visEnergy(symbol, 240, 1300 + offset);
        const float one = visEnergy(symbol, 240, 1100 + offset);
        const float sync = visEnergy(symbol, 240, 1200 + offset);
        if (std::max(zero, one) < .24f || std::max(zero, one) < 1.8f * std::max(std::min(zero, one), sync))
            return -1;
        if (one > zero) {
            code |= 1 << bit;
            parity ^= 1;
        }
    }
    return parity ? -1 : code & 127;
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

std::optional<double> findSyncEnd(const FmTrace& trace, double predicted, int radius = 14) {
    for (int step = -radius; step <= radius; ++step) {
        const double t = predicted + step * 0.00025;
        const double after = trace.hz(t + 0.0004);
        if (near(trace.hz(t - 0.0012), 1200) && after && !near(after, 1200)) return t;
    }
    return {};
}

enum class ColorScan { Rgb, Robot36, Robot72, Pd };

struct SstvFormat {
    unsigned vis, height;
    const char* name;
    double scan, separator, sync, line;
    ColorScan color;
    bool scottie;
    unsigned width = SstvWidth;

    double firstSync(double start) const {
        return start + sync + (scottie ? sync + 2 * (scan + separator) : 0);
    }
    double pixelsAfterSync() const {
        if (color != ColorScan::Rgb) return line - sync;
        return scottie ? separator + scan : 3 * scan + 3 * separator;
    }
    unsigned rowsPerSync() const { return color == ColorScan::Pd ? 2 : 1; }
};

constexpr SstvFormat rgbFormat(unsigned vis, const char* name, double scan, bool scottie) {
    const double separator = scottie ? 0.0015 : 0.000572;
    const double sync = scottie ? 0.009 : 0.004862;
    return {vis, 256, name, scan, separator, sync, sync + 3 * scan + (scottie ? 3 : 4) * separator,
            ColorScan::Rgb, scottie};
}

constexpr SstvFormat pdFormat(unsigned vis, unsigned width, unsigned height, const char* name, double scan) {
    return {vis, height, name, scan, .002080, .020, .022080 + 4 * scan, ColorScan::Pd, false, width};
}

constexpr SstvFormat formats[] = {
    {8, 240, "Robot 36", 0, 0, 0.009, 0.150, ColorScan::Robot36, false},
    {12, 240, "Robot 72", 0, 0, 0.009, 0.300, ColorScan::Robot72, false},
    rgbFormat(44, "Martin M1", 0.146432, false),
    rgbFormat(40, "Martin M2", 0.073216, false),
    rgbFormat(60, "Scottie S1", 0.138240, true),
    rgbFormat(56, "Scottie S2", 0.088064, true),
    pdFormat(95, 640, 496, "PD120", .121600),
    pdFormat(96, 640, 496, "PD180", .183040),
    pdFormat(94, 800, 616, "PD290", .228800),
};

const SstvFormat* findFormat(unsigned vis) {
    for (const auto& format : formats) if (format.vis == vis) return &format;
    return nullptr;
}

// A sync pulse must rise above the same tone on both sides of the burst.
struct SstvPcmSync {
    static constexpr int Rate = 12000;
    struct Pulse { float offset = 0, score = 0; };
    static float energy(const std::int16_t* data, int first, int size, float hz) {
        return visEnergy(data + first, size, hz, 4.f);
    }

    static Pulse pulse(const std::int16_t* data, int edge, int length, float offset) {
        const auto tone = 1200 + offset;
        const int guard = std::min(9, length / 6);
        const float core = energy(data, edge - length + guard, length - 2 * guard, tone);
        if (core < .25f) return {};
        const float before = energy(data, edge - length - 57, 48, tone);
        const float after = energy(data, edge + 9, 48, tone);
        const float context = std::max(before, after);
        if (core < context + .12f) return {};
        return {offset, core - .65f * context};
    }

    static int parity(const std::int16_t* data, int edge, float offset) {
        const auto red = energy(data, edge + 1099, 46, 1500 + offset);
        const auto blue = energy(data, edge + 1099, 46, 2300 + offset);
        if (std::max(red, blue) < .27f || std::max(red, blue) < 1.6f * std::min(red, blue)) return -1;
        return red > blue ? 0 : 1;
    }

    static bool hasVideo(const std::int16_t* data, int edge, float offset) {
        unsigned supporting = 0;
        for (int delay : {230, 571, 961}) {
            float peak = 0;
            for (float nominal : {1500, 1700, 1900, 2100, 2300})
                peak = std::max(peak, energy(data, edge + delay, 40, nominal + offset));
            const float sync = energy(data, edge + delay, 40, 1200 + offset);
            supporting += peak >= .23f && peak > sync + .12f;
        }
        return supporting >= 2;
    }

    struct Track {
        double last = 0, period = 0;
        std::array<float, 5> offsets{};
        unsigned hits = 0;
        float score = 0;
        int lastParity = -1;

        float offset() const {
            auto sorted = offsets;
            const auto used = std::min<unsigned>(hits, sorted.size());
            if (!used) return 0;
            std::sort(sorted.begin(), sorted.begin() + used);
            return sorted[used / 2];
        }

        void add(double edge, double nominal, Pulse p, int parity) {
            if (!hits) {
                period = nominal;
                score = p.score;
            } else {
                period += .18 * (std::clamp(edge - last, nominal * .99, nominal * 1.01) - period);
                score += .22f * (p.score - score);
            }
            offsets[hits++ % offsets.size()] = p.offset;
            last = edge;
            lastParity = parity;
        }
    };

    struct Peaks {
        double at = 0;
        Pulse best;
        int parity = -1;
        std::array<Track, 3> tracks{};

        void flush(double now, double period) {
            if (!best.score || now - at < .011) return;
            auto* oldest = &*std::min_element(tracks.begin(), tracks.end(), [](const Track& a, const Track& b) {
                return a.last < b.last;
            });
            Track* match = nullptr;
            double error = .009;
            for (auto& trial : tracks) {
                if (!trial.hits || (parity >= 0 && trial.lastParity == parity)) continue;
                const double distance = std::abs(at - trial.last - trial.period);
                if (distance >= error || std::abs(best.offset - trial.offset()) > 75) continue;
                error = distance;
                match = &trial;
            }
            if (match) match->add(at, period, best, parity);
            else if (!oldest->hits || at - oldest->last > period * 1.35) {
                *oldest = {};
                oldest->add(at, period, best, parity);
            }
            best = {};
        }
    };

    std::array<Peaks, sizeof(formats) / sizeof(formats[0])> modes{};
    std::uint64_t cursor = 320;
};

// A centered analytic FIR leaves video time stamps unchanged. Demodulate in
// baseband, retaining phase changes across a block rather than taking one
// crossing or one phase difference per pixel.
struct SstvCoherentVideo {
    using Complex = std::complex<float>;
    static constexpr int Radius = 15, Rate = 12000;
    static constexpr float Center = 1900, Tau = 6.28318530718f;
    std::array<Complex, 2 * Radius + 1> taps{};
    const Complex unrotate = std::polar(1.f, -2 * Tau * Center / Rate);
    struct Estimate { float hz = 0, power = 0, fastPower = 0; };
    using Scan = std::array<Estimate, SstvMaxWidth / SstvQualityBlock>;
    std::array<Scan, 4> scans{};

    SstvCoherentVideo() {
        constexpr float bandwidth = 760;
        for (int d = -Radius; d <= Radius; ++d) {
            const float sinc = d ? std::sin(Tau * bandwidth * d / Rate) / (.5f * Tau * d) : 2 * bandwidth / Rate;
            const float taper = .54f + .46f * std::cos(.5f * Tau * d / Radius);
            taps[d + Radius] = std::polar(1.f, Tau * Center * d / Rate) * (sinc * taper);
        }
    }

    Complex filter(const std::int16_t* pcm) const {
        Complex result{};
        for (int d = -Radius; d <= Radius; ++d)
            result += taps[d + Radius] * float(pcm[-d]);
        return result;
    }

    Estimate estimate(const std::int16_t* pcm, int center, int first, int last,
                      float offset, int half) const {
        const int lo = std::max(first + Radius, center - half);
        const int hi = std::min(last - Radius - 1, center + half);
        if (hi - lo < 4) return {};
        auto prior = filter(pcm + lo);
        Complex phase{};
        float weight = 0;
        for (int i = lo + 2; i <= hi; i += 2) {
            const auto next = filter(pcm + i);
            const auto product = next * std::conj(prior);
            phase += product;
            weight += std::abs(product);
            prior = next;
        }
        if (weight < 500 || std::abs(phase) < .76f * weight) return {};
        const float hz = Center + std::arg(phase * unrotate) * (Rate / (2 * Tau));
        if (hz < 1400 + offset || hz > 2400 + offset) return {};
        const int begin = std::max(first, center - 16), end = std::min(last, center + 16);
        return {hz, visEnergy(pcm + begin, end - begin, hz)};
    }

    bool scan(const std::int16_t* pcm, std::size_t count, Scan& out, unsigned width, const FmTrace& trace,
              double origin, double start, double span, float offset, bool pcmTimed,
              bool (*cancel)(void*), void* user) const {
        const int first = std::max(0, int(std::ceil(start)));
        const int last = std::min(int(count), int(std::floor(start + span)));
        const unsigned blocks = width / SstvQualityBlock;
        for (unsigned block = 0; block < blocks; ++block) {
            if (cancel && block % 8 == 0 && cancel(user)) return false;
            const int center = std::lround(start + (block + .5) * (span / blocks));
            if (pcmTimed) {
                for (int pixels : {1, 2, 4, 8}) {
                    const int half = std::max(3, int(std::ceil(pixels * span / (2 * width))));
                    const auto candidate = estimate(pcm, center, first, last, offset, half);
                    if (candidate.power >= .67f || pixels == 8) {
                        out[block] = candidate;
                        break;
                    }
                }
            } else {
                const auto sharp = estimate(pcm, center, first, last, offset, 6);
                out[block] = sharp.power >= .67f ? sharp : estimate(pcm, center, first, last, offset, 14);
            }
            const auto pitch = trace.hz(origin + center / double(Rate));
            const int begin = std::max(first, center - 16), end = std::min(last, center + 16);
            if (pitch && end > begin) out[block].fastPower = visEnergy(pcm + begin, end - begin, pitch);
        }
        return true;
    }
};

struct SstvRows {
    std::array<std::uint8_t, SstvMaxWidth * 3> current{}, previous{};
    std::array<std::uint8_t, SstvWidth> chroma{};
    unsigned invalidCurrent = 0, invalidPrevious = 0, invalidRobotChroma = 0;
    SstvBlockMask badCurrent, badPrevious, badRobotChroma;

    template<class Trace>
    bool decode(const Trace& trace, const SstvFormat& format, unsigned y, double edge,
                double scale = 1, double offset = 0, bool (*cancel)(void*) = nullptr, void* context = nullptr) {
        invalidCurrent = 0;
        badCurrent.reset();
        if (format.color != ColorScan::Robot36 || !(y % 2)) {
            invalidPrevious = invalidRobotChroma = 0;
            badPrevious.reset();
            badRobotChroma.reset();
        }
        const auto pixel = [&](double t, unsigned& invalid) {
            const auto pitch = trace.hz(edge + t * scale);
            if (!pitch || pitch < 1300 + offset || pitch > 2500 + offset) ++invalid;
            return byte((pitch - offset - 1500) * (255.0 / 800));
        };
        const double red = format.separator + (format.scottie ? 0 : 2 * (format.separator + format.scan));
        const double green = format.scottie ? -format.sync - 2 * format.scan - format.separator : format.separator;
        for (unsigned x = 0; x < format.width; ++x) {
            if (cancel && x % 16 == 0 && cancel(context)) return false;
            const double fraction = (x + 0.5) / format.width;
            const auto pos = x * 3;
            const auto block = x / SstvQualityBlock;
            const auto beforeCurrent = invalidCurrent, beforePrevious = invalidPrevious;
            const auto beforeRobotChroma = invalidRobotChroma;
            const auto convert = [&](std::uint8_t* rgb, double value, double cr, double cb) {
                rgb[0] = byte(value + 1.402 * cr);
                rgb[1] = byte(value - 0.344136 * cb - 0.714136 * cr);
                rgb[2] = byte(value + 1.772 * cb);
            };
            if (format.color == ColorScan::Robot36) {
                auto& invalid = y % 2 ? invalidCurrent : invalidPrevious;
                const auto luma = pixel(0.003 + fraction * 0.088, invalid);
                const auto color = pixel(0.097 + fraction * 0.044, invalidRobotChroma);
                if (y % 2 == 0) {
                    chroma[x] = color;
                    previous[pos] = luma;
                } else {
                    const double cr = chroma[x] - 128.0;
                    const double cb = color - 128.0;
                    convert(previous.data() + pos, previous[pos], cr, cb);
                    convert(current.data() + pos, luma, cr, cb);
                }
            } else if (format.color == ColorScan::Robot72) {
                convert(current.data() + pos, pixel(.003 + fraction * .138, invalidCurrent),
                        pixel(.147 + fraction * .069, invalidCurrent) - 128.,
                        pixel(.222 + fraction * .069, invalidCurrent) - 128.);
            } else if (format.color == ColorScan::Pd) {
                const double at = format.separator + fraction * format.scan;
                unsigned invalidChroma = 0;
                const double cr = pixel(at + format.scan, invalidChroma) - 128.;
                const double cb = pixel(at + 2 * format.scan, invalidChroma) - 128.;
                invalidCurrent += invalidChroma;
                invalidPrevious += invalidChroma;
                convert(current.data() + pos, pixel(at, invalidCurrent), cr, cb);
                convert(previous.data() + pos, pixel(at + 3 * format.scan, invalidPrevious), cr, cb);
            } else {
                current[pos] = pixel(red + fraction * format.scan, invalidCurrent);
                current[pos + 1] = pixel(green + fraction * format.scan, invalidCurrent);
                current[pos + 2] = pixel(green + format.scan + format.separator + fraction * format.scan, invalidCurrent);
            }
            if (invalidCurrent != beforeCurrent) badCurrent.set(block);
            if (invalidPrevious != beforePrevious) badPrevious.set(block);
            if (invalidRobotChroma != beforeRobotChroma) badRobotChroma.set(block);
        }
        if (format.color == ColorScan::Robot36 && y % 2) {
            invalidCurrent += invalidRobotChroma;
            invalidPrevious += invalidRobotChroma;
            badCurrent |= badRobotChroma;
            badPrevious |= badRobotChroma;
        }
        return true;
    }
};

double faxLeading(const FmTrace& trace, double t, double offset = 0) {
    const double before = trace.hz(t - 0.004) - offset, after = trace.hz(t + 0.004) - offset;
    if (near(before, 1500, 170) && after >= 1810 && after <= 2750) return 2300;
    if (near(before, 2300, 240) && after >= 1120 && after <= 1790) return 1500;
    return 0;
}

bool faxPulse(const FmTrace& trace, double at, double line, double pulse, bool tracking = false, double afc = 0) {
    if (!tracking && faxLeading(trace, at, afc) != pulse) return false;
    if (tracking && !near(trace.hz(at - .035 * line) - afc, 3800 - pulse, pulse == 2300 ? 190 : 255))
        return false;
    unsigned foreground = 0, background = 0;
    for (double offset : {.010, .020, .030, .040, .046}) {
        const double hz = trace.hz(at + offset * line) - afc;
        foreground += pulse == 2300 ? hz >= 1810 && hz <= 2750 : hz >= 1120 && hz <= 1790;
    }
    for (double offset : {.085, .20, .34, .48, .62, .76, .9})
        background += near(trace.hz(at + offset * line) - afc, 3800 - pulse, pulse == 2300 ? 175 : 235);
    return foreground >= 3 && background >= (tracking ? 5 : 6);
}

bool faxAptPattern(const FmTrace& trace, double start, double duration, double rate, double offset = 0) {
    constexpr double step = .000125;
    const double halfCycle = .5 / rate;
    int level = 0;
    unsigned transitions = 0, onTime = 0, occupied = 0, checked = 0;
    double last = 0;
    for (double t = step; t + step < duration; t += step) {
        const double hz = trace.hz(start + t) - offset;
        const int next = hz >= 2070 && hz <= 2550 ? 1 : hz >= 1250 && hz <= 1730 ? -1 : 0;
        ++checked;
        occupied += next != 0;
        if (!next || next == level) continue;
        if (level) {
            ++transitions;
            const double interval = t - last;
            if (interval >= halfCycle * .57 && interval <= halfCycle * 1.43) ++onTime;
        }
        level = next;
        last = t;
    }
    return std::abs(transitions - 2 * rate * duration) <= 3 + 0.03 * transitions &&
           onTime >= .88 * transitions && occupied >= .60 * checked;
}

bool faxRapidContrast(const FmTrace& trace, double start, double offset) {
    unsigned transitions = 0;
    int last = 0;
    for (unsigned index = 0; index < 12; ++index) {
        const double hz = trace.hz(start + index * .000375) - offset;
        const int level = hz >= 2070 && hz <= 2550 ? 1 : hz >= 1250 && hz <= 1730 ? -1 : 0;
        if (!level) continue;
        transitions += last && last != level;
        last = level;
    }
    return transitions >= 2;
}

struct FaxPhase {
    double nominal;
    double line = nominal, start = 0;
    double search = .003, first = 0, last = 0, pulse = 0, offset = 0;
    unsigned matched = 0, intervals = 0, misses = 0;

    bool find(const FmTrace& trace, double duration, WefaxSink sink = nullptr, void* context = nullptr, double afc = 0) {
        while (true) {
            if (!matched) {
                if (search + .90 * nominal >= duration) return false;
                const double candidate = search;
                search += .001;
                pulse = faxLeading(trace, candidate, afc);
                if (pulse && faxPulse(trace, candidate, nominal, pulse, false, afc)) {
                    matched = 1;
                    intervals = misses = 0;
                    first = last = candidate;
                }
                continue;
            }

            const double expected = last + (misses + 1) * line;
            if (expected + .02 + .90 * nominal >= duration) return false;
            double edge = 0;
            for (int step = 0; step <= 20 && !edge; ++step) {
                for (int direction : {-1, 1}) {
                    const double candidate = expected + direction * step * .001;
                    if (faxPulse(trace, candidate, nominal, pulse, true, afc)) { edge = candidate; break; }
                }
            }
            if (edge) {
                last = edge;
                intervals += misses + 1;
                misses = 0;
                line = std::clamp((last - first) / intervals, nominal * .994, nominal * 1.006);
                const double foreground = trace.hz(edge + .026 * line) - pulse - afc;
                const double background = trace.hz(edge + .52 * line) - (3800 - pulse) - afc;
                if (near(foreground, background, 65) && std::abs(foreground) < 200)
                    offset += .20 * ((foreground + background) * .5 - offset);
                ++matched;
                if (sink) sink(context, WefaxEvent::Phasing, matched, nullptr);
            } else if (!misses && matched >= 3) {
                ++misses;
            } else if (matched >= 12) {
                start = last + line;
                return true;
            } else {
                search = std::max(last + .001, expected + .90 * nominal - .60);
                matched = 0;
                line = nominal;
                offset = 0;
            }
        }
    }
};

std::pair<double, double> faxPhasing(const FmTrace& trace, double line, double duration) {
    FaxPhase phasing{line};
    if (phasing.find(trace, std::min(duration, 70.0))) return {phasing.start, phasing.line};
    throw std::invalid_argument("WEFAX phasing not found, specify the first image line manually");
}

double faxColumn(double start, double line, unsigned x, unsigned width, unsigned row, double slant) {
    double column = std::fmod(x + 0.5 + row * slant, width);
    if (column < 0) column += width;
    return start + column * line / width;
}

std::uint8_t faxGray(double hz, bool reversed) {
    const auto pixel = byte((hz - 1500) * (255.0 / 800));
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

unsigned sstvWidth(unsigned vis) {
    const auto* format = findFormat(vis);
    return format ? format->width : 0;
}

struct SstvStream::Impl {
    // At most 5600 crossings per second. Keep more than one longest line and
    // service the trace at most every 1/8 s, including when a caller pushes a large buffer.
    static constexpr std::size_t ToneCapacity = 6656;
    FmTrace trace;
    SstvSink sink;
    void* context;
    const SstvFormat* format = nullptr;
    const SstvFormat* const midFrameFormat;
    const bool autoMidFrame, useAfc;
    SstvRows rows;
    double search = 0.025, expected = 0;
    std::uint64_t visCursor = 3960;
    double period = 0, lastEdge = 0, pitchOffset = 0;
    std::array<double, 5> observedPeriods{};
    unsigned periodsSeen = 0;
    struct Probe {
        double edge = 0;
        unsigned matches = 0;
    };
    std::array<Probe, sizeof(formats) / sizeof(formats[0])> probes{};
    double probe = 0.025;
    const unsigned serviceInterval;
    unsigned row = 0, published = 0, missed = 0, samplesUntilService;
    bool robotEven = false;
    double gapStart = 0, gapEnd = 0;
    struct Repair {
        unsigned row;
        double edge, period, offset;
        SstvBlockMask first, second;
        bool pcmTimed = false;
    };
    static constexpr double HistorySeconds = 8;
    // Robot 36 has the shortest line period. Keep at most one job per group in the PCM window.
    struct RepairWorkspace {
        std::array<Repair, 54> queue{};
        SstvRows corrected;
        SstvCoherentVideo coherent;
        SstvPcmSync sync;
    };
    std::unique_ptr<RepairWorkspace, decltype(&std::free)> repairWorkspace{nullptr, &std::free};
    bool repairEnabled() const { return bool(repairWorkspace); }
    unsigned queued = 0;
    bool finishing = false;
    bool pcmLocked = false, pcmPending = false;
    SstvPcmSync::Track pcmAfc;
    SstvSyncStats syncStats;
    std::bitset<616> missingRows, uncertainRows;

    void emit(SstvEvent event, unsigned y, const std::uint8_t* rgb = nullptr,
              const SstvBlockMask* blocks = nullptr, const SstvRowUpdate* next = nullptr) const {
        sink(context, event, format->vis, y, rgb, blocks, next);
    }

    Impl(int rate, SstvSink callback, void* user, int midFrameVis, bool afc, bool repair)
        : trace(rate, ToneCapacity), sink(callback), context(user),
          midFrameFormat(midFrameVis < 0 ? nullptr : findFormat(midFrameVis)),
          autoMidFrame(midFrameVis == SstvAutoMidFrame), useAfc(afc),
          serviceInterval(rate / 8), samplesUntilService(serviceInterval) {
        if (!repair || rate != 12000) return;
#ifdef ARDUINO_ARCH_ESP32
        auto* storage = heap_caps_malloc(sizeof(RepairWorkspace), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
        auto* storage = std::malloc(sizeof(RepairWorkspace));
#endif
        if (storage) repairWorkspace.reset(new (storage) RepairWorkspace);
    }

    bool syncEdge(double at, const SstvFormat& mode, double pitch) const {
        const double after = trace.hz(at + 0.0005);
        unsigned supporting = 0;
        for (double fraction : {0.27, 0.52, 0.77})
            supporting += near(trace.hz(at - mode.sync * fraction), pitch, 100);
        return supporting >= 2 &&
               near(trace.hz(at - 0.0012), pitch, 90) && after && !near(after, pitch, 105);
    }

    template<class Trace>
    static int robotParity(const Trace& audio, double edge, double scale, double offset) {
        unsigned even = 0, odd = 0;
        for (double t : {.092, .0926, .0932, .0938, .0944}) {
            const auto pitch = audio.hz(edge + t * scale) - offset;
            even += near(pitch, 1500, 145);
            odd += near(pitch, 2300, 145);
        }
        if (even >= 3) return 0;
        if (odd >= 3) return 1;
        return -1;
    }

    void startImage(const SstvFormat& mode, double edge, bool partial) {
        format = &mode;
        expected = edge;
        period = format->line;
        lastEdge = pitchOffset = 0;
        periodsSeen = 0;
        pcmLocked = pcmPending = false;
        pcmAfc = {};
        syncStats = {};
        row = published = missed = 0;
        robotEven = false;
        finishing = false;
        queued = 0;
        missingRows.reset();
        uncertainRows.reset();
        emit(partial ? SstvEvent::StartedPartial : SstvEvent::Started, 0);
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
                    (mode.color == ColorScan::Robot36 && robotParity(trace, probe, 1, 0) != 0)) continue;
                detected = &mode;
                ++matches;
            }
            if (matches == 1) {
                startImage(*detected, probe, true);
                return;
            }
        }
    }

    void probePcm(std::int16_t* scratch, std::size_t capacity, ImageReadPcm read,
                  bool (*cancel)(void*), void* user) {
        if ((!autoMidFrame && !midFrameFormat) || !scratch || !read) return;
        constexpr unsigned before = 320, after = 1150, stride = 24, batch = 1500;
        auto& evidence = repairWorkspace->sync;
        const auto now = static_cast<std::uint64_t>(trace.duration() * SstvPcmSync::Rate);
        if (now < before + after) return;
        const auto latest = now - after;
        if (latest > evidence.cursor + 6000) {
            evidence.modes = {};
            evidence.cursor = latest - 1500;
        }
        const auto first = evidence.cursor;
        if (first > latest) return;
        const auto last = std::min(latest, first + batch - stride);
        const auto size = last - first + before + after;
        if (size > capacity) return;
        if (!read(user, first - before, size, scratch)) {
            if (!cancel || !cancel(user)) evidence.cursor = last + stride;
            return;
        }
        for (; evidence.cursor <= last; evidence.cursor += stride) {
            if (cancel && cancel(user)) return;
            const int pos = evidence.cursor - first + before;
            const double time = evidence.cursor / double(SstvPcmSync::Rate);
            std::array<SstvPcmSync::Pulse, 3> lengths{};
            for (unsigned l = 0; l < lengths.size(); ++l) {
                constexpr int pulseSamples[] = {58, 108, 240};
                for (int offset = useAfc ? -180 : 0; offset <= (useAfc ? 180 : 0); offset += 60) {
                    const auto p = SstvPcmSync::pulse(scratch, pos, pulseSamples[l], offset);
                    if (p.score > lengths[l].score) lengths[l] = p;
                }
            }
            for (std::size_t m = 0; m < evidence.modes.size(); ++m) {
                const auto& mode = formats[m];
                if (!autoMidFrame && &mode != midFrameFormat) continue;
                auto& track = evidence.modes[m];
                track.flush(time, mode.line);
                const auto p = lengths[mode.sync < .006 ? 0 : mode.sync < .015 ? 1 : 2];
                if (p.score < .27f || p.score <= track.best.score || !SstvPcmSync::hasVideo(scratch, pos, p.offset))
                    continue;
                const int parity = mode.color == ColorScan::Robot36 ? SstvPcmSync::parity(scratch, pos, p.offset) : -1;
                if (mode.color == ColorScan::Robot36 && parity < 0) continue;
                track.at = time;
                track.best = p;
                track.parity = parity;
            }
        }
        const double time = evidence.cursor / double(SstvPcmSync::Rate);
        const SstvFormat* winner = nullptr;
        const SstvPcmSync::Track* selected = nullptr;
        float score = 0, alternative = 0;
        for (std::size_t m = 0; m < evidence.modes.size(); ++m) {
            const auto& mode = formats[m];
            for (const auto& track : evidence.modes[m].tracks) {
                if (track.hits < 5 || track.score < .59f || time - track.last > mode.line * 1.15) continue;
                const float rank = track.score * std::min(track.hits, 8u);
                if (rank > score) {
                    alternative = score;
                    score = rank;
                    winner = &mode;
                    selected = &track;
                } else alternative = std::max(alternative, rank);
            }
        }
        if (!selected || score < 1.75f || score < 1.16f * alternative ||
            (winner->color == ColorScan::Robot36 && selected->lastParity != 0)) return;
        unsigned rewind = std::min(selected->hits - 1, 4u);
        if (winner->color == ColorScan::Robot36) rewind &= ~1u;
        startImage(*winner, selected->last - rewind * selected->period, true);
        pcmLocked = true;
        period = selected->period;
        pitchOffset = selected->offset();
        pcmAfc = *selected;
        syncStats.acquisitionSeconds = time;
        syncStats.confidence = selected->score;
    }

    double trackPcm(std::int16_t* scratch, std::size_t capacity, ImageReadPcm read,
                    bool (*cancel)(void*), void* user, double radius, float& offset) {
        constexpr int Rate = SstvPcmSync::Rate;
        const int length = std::lround(format->sync * period / format->line * Rate);
        const auto middle = std::llround(expected * Rate);
        const int range = std::lround(radius * Rate);
        const auto start = std::max(0LL, middle - range - length - 58);
        const auto end = middle + range + 58;
        if (end <= start || std::size_t(end - start) > capacity || !read(user, start, end - start, scratch)) return 0;
        int best = 0;
        SstvPcmSync::Pulse chosen{};
        const int first = std::max(length + 57, int(middle - range - start));
        const int last = middle + range - start;
        for (int edge = first; edge <= last; edge += 6) {
            if (cancel && edge % 24 == first % 24 && cancel(user)) return 0;
            const float guess = useAfc ? pitchOffset : 0;
            const int spread = useAfc ? 60 : 0;
            for (int shift = -spread; shift <= spread; shift += 30) {
                const auto candidate = SstvPcmSync::pulse(scratch, edge, length, std::clamp(guess + shift, -180.f, 180.f));
                const float distance = std::abs(start + edge - middle) * .00012f;
                if (candidate.score <= 0 || candidate.score - distance <= chosen.score) continue;
                chosen = {candidate.offset, candidate.score - distance};
                best = edge;
            }
        }
        if (chosen.score >= .30f && useAfc) {
            // Choose timing with the edges, then estimate pitch from the
            // interior so audio immediately before or after cannot pull AFC.
            const int guard = std::min(9, length / 6);
            float peak = 0;
            const float guess = pitchOffset;
            for (int step = -4; step <= 4; ++step) {
                const float trial = std::clamp(guess + 15 * step, -180.f, 180.f);
                const float strength = SstvPcmSync::energy(scratch, best - length + guard, length - 2 * guard, 1200 + trial);
                if (strength > peak) {
                    peak = strength;
                    chosen.offset = trial;
                }
            }
        } else if (chosen.score < .30f) {
            if (!pcmLocked || missed > 2 || chosen.score < .18f || std::abs(start + best - middle) > 30) return 0;
            // Confirm the phase with earlier rows before promoting a weak pulse.
            constexpr int flank = 18, neighborhood = 58;
            unsigned support = 0;
            for (int prior : {1, 2, 3}) {
                if (cancel && cancel(user)) return 0;
                const auto edge = start + best - std::llround(prior * period * Rate);
                const int lead = length + neighborhood + flank;
                const int size = lead + neighborhood + flank;
                if (edge < lead || std::size_t(size) > capacity || !read(user, edge - lead, size, scratch)) continue;
                float strongest = 0;
                for (int shift : {-flank, 0, flank})
                    strongest = std::max(strongest, SstvPcmSync::pulse(scratch, lead + shift, length, pitchOffset).score);
                support += strongest >= .30f;
            }
            if (support < 2) return 0;
            chosen.offset = pitchOffset;
        }
        offset = chosen.offset;
        return (start + best) / double(Rate);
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
                emit(SstvEvent::Interrupted, published);
            startImage(*detected, detected->firstSync(search), false);
            return;
        }
    }

    void detectVisFromPcm(std::int16_t* scratch, std::size_t capacity, ImageReadPcm read,
                          bool (*cancel)(void*), void* user) {
        constexpr unsigned lookback = 3960, lookahead = 3540, step = 60, batch = 1500;
        const auto now = static_cast<std::uint64_t>(std::llround(trace.duration() * 12000));
        if (now < lookback + lookahead || !scratch || !read) return;
        const auto latest = now - lookahead;
        if (format && missed < 2) {
            // After loss of sync, cover recent input around the gap before falling back to cadence.
            if (latest > 3 * batch) visCursor = std::max(visCursor, latest - 3 * batch);
            return;
        }
        if (latest > 6 * batch) visCursor = std::max(visCursor, latest - 6 * batch);
        if (visCursor > latest) return;
        const auto first = visCursor;
        const auto last = std::min(latest, first + batch - step);
        const auto size = last - first + lookahead + lookback;
        if (size > capacity) return;
        if (!read(user, first - lookback, size, scratch)) {
            if (!cancel || !cancel(user)) visCursor = last + step;
            return;
        }
        while (visCursor <= last && (!cancel || !cancel(user))) {
            const auto candidate = visCursor;
            visCursor += step;
            float offset = 0;
            const auto* mode = findFormat(integratedVis(scratch + lookback + candidate - first, useAfc, offset));
            if (!mode) continue;
            if (format) emit(SstvEvent::Interrupted, published);
            const double start = candidate / 12000.0 + .300;
            search = std::max(search, start);
            startImage(*mode, mode->firstSync(start), false);
            pitchOffset = offset;
            return;
        }
    }

    SstvEvent rowEvent(unsigned y, unsigned invalid) {
        if (invalid <= format->width / 16) return SstvEvent::Row;
        uncertainRows.set(y);
        return SstvEvent::UncertainRow;
    }

    void publishRow(unsigned y, const std::uint8_t* pixels, unsigned invalid,
                    const std::uint8_t* nextPixels = nullptr, unsigned nextInvalid = 0) {
        while (published < y) {
            missingRows.set(published);
            emit(SstvEvent::MissingRow, published++);
        }
        const auto first = rowEvent(y, invalid);
        if (nextPixels) {
            const SstvRowUpdate next{rowEvent(y + 1, nextInvalid), nextPixels};
            emit(first, y, pixels, nullptr, &next);
            published += 2;
        } else emit(first, published++, pixels);
    }

    void endImage(bool complete) {
        emit(complete ? SstvEvent::Finished : SstvEvent::Interrupted, published);
        search = std::max(search, expected - period + format->pixelsAfterSync());
        probe = std::max(probe, search);
        probes = {};
        format = nullptr;
        queued = 0;
        finishing = false;
        pcmLocked = pcmPending = false;
        if (repairWorkspace) {
            repairWorkspace->sync.modes = {};
            repairWorkspace->sync.cursor = std::max<std::uint64_t>(320, std::llround(search * SstvPcmSync::Rate));
        }
    }

    void queueRepairs(double edge, double measured) {
        if (!repairEnabled() || !missed || !lastEdge ||
            !near(measured, period, .003)) return;
        const auto step = format->rowsPerSync();
        const bool robot = format->color == ColorScan::Robot36;
        const auto recoverable = std::min(missed, unsigned(HistorySeconds / measured));
        for (auto y = row - recoverable * step; y < row; y += step) {
            const auto group = robot ? y & ~1u : y;
            queueRepair(group, edge - ((row - group) / step) * measured, measured);
        }
    }

    void queueRepair(unsigned y, double edge, double scalePeriod,
                     const SstvBlockMask& first = {}, const SstvBlockMask& second = {}, bool pcmTimed = false) {
        if (!repairEnabled() || edge < trace.duration() - HistorySeconds) return;
        auto& repairs = repairWorkspace->queue;
        const auto end = repairs.begin() + queued;
        const auto existing = std::find_if(repairs.begin(), end, [y](const auto& job) { return job.row == y; });
        if (existing != end) {
            existing->first |= first;
            existing->second |= second;
            existing->pcmTimed |= pcmTimed;
        } else if (queued < repairs.size()) {
            repairs[queued++] = {y, edge, scalePeriod, pitchOffset, first, second, pcmTimed};
        }
    }

    bool improveVideo(const Repair& job, const std::int16_t* pcm, std::size_t count, double origin,
                      bool (*cancel)(void*), void* user) {
        const auto color = format->color;
        const bool robot = color == ColorScan::Robot36;
        const bool pd = color == ColorScan::Pd;
        const bool pair = robot || pd;
        const bool firstMissing = missingRows.test(job.row);
        const bool secondMissing = pair && missingRows.test(job.row + 1);
        if ((firstMissing || secondMissing) && !robot) return false;
        auto& work = *repairWorkspace;
        const auto width = format->width;
        const double scale = job.period / format->line;
        using Bands = std::array<double, 4>;
        Bands starts{}, spans{};
        if (robot) {
            starts = {.003, .097, job.period / scale + .097, job.period / scale + .003};
            spans = {.088, .044, .044, .088};
        } else if (color == ColorScan::Robot72) {
            starts = {.003, .147, .222, 0};
            spans = {.138, .069, .069, 0};
        } else if (pd) {
            const auto s = format->separator, n = format->scan;
            starts = {s, s + n, s + 2 * n, s + 3 * n};
            spans.fill(n);
        } else {
            const double s = format->separator, n = format->scan;
            const double green = format->scottie ? -format->sync - 2 * n - s : s;
            starts = {format->scottie ? s : s + 2 * (s + n), green, green + n + s, 0};
            spans.fill(n);
        }
        const auto sample = [&](float t) { return (job.edge - origin + t * scale) * 12000; };
        const auto verifiedSync = [&](double line) {
            const int center = std::lround(sample(line - format->sync * .55));
            const int half = std::lround(format->sync * scale * 12000 * .33);
            return center >= half && center + half <= int(count) &&
                   visEnergy(pcm + center - half, 2 * half, 1200 + job.offset) > .48f;
        };
        const bool firstSync = !firstMissing || verifiedSync(0);
        const bool secondSync = !secondMissing || verifiedSync(job.period / scale);
        if (!firstSync && !secondSync) return false;
        // Check a few disjoint interior windows first. Clean video retains the
        // live raster at full resolution and avoids the expensive FIR.
        unsigned weakChannels = 0;
        bool lostChroma = false;
        const unsigned channels = pair ? 4 : 3;
        for (unsigned c = 0; c < channels; ++c) {
            unsigned weak = 0, silent = 0;
            for (float f : {.13f, .29f, .47f, .66f, .84f}) {
                const int center = std::lround(sample(starts[c] + f * spans[c]));
                if (center < 16 || center + 16 > int(count)) continue;
                const auto pitch = trace.hz(origin + center / 12000.0);
                const float score = pitch ? visEnergy(pcm + center - 16, 32, pitch) : 0;
                weak += score < .57f;
                silent += score < .10f;
            }
            weakChannels += weak >= 4;
            lostChroma |= color != ColorScan::Rgb && (c == 1 || c == 2) && silent >= 4;
        }
        if (weakChannels < 2 && !lostChroma && !firstMissing && !secondMissing && !job.pcmTimed) return false;
        if (robot) {
            // Cadence identifies row positions, but only measured separators
            // justify applying chroma to either row.
            const auto separator = [&](double elapsed, float hz) {
                const int center = std::lround(sample(elapsed + .09325));
                if (center < 19 || center + 19 > int(count)) return false;
                const auto* signal = pcm + center - 19;
                const auto power = visEnergy(signal, 38, hz + job.offset);
                return power > .35f && power > 1.8f * visEnergy(signal, 38, 3800 - hz + job.offset);
            };
            const bool pairedColor = separator(0, 1500) && separator(job.period / scale, 2300);
            if (!pairedColor) spans[1] = spans[2] = 0;
        }
        const auto& gains = work.coherent.scans;
        for (unsigned c = 0; c < channels; ++c) {
            auto& target = work.coherent.scans[c];
            if (!spans[c]) target.fill({});
            else if (!work.coherent.scan(pcm, count, target, width, trace, origin, sample(starts[c]),
                                         spans[c] * scale * 12000, job.offset, job.pcmTimed, cancel, user)) return false;
        }
        SstvBlockMask first, second;
        bool grayFirst = false, graySecond = false;
        for (unsigned block = 0; block < width / SstvQualityBlock; ++block) {
            const auto better = [&](unsigned c) {
                const auto& e = gains[c][block];
                return e.power >= .15f && (e.fastPower < .60f || e.power > e.fastPower + .10f);
            };
            const auto value = [&](unsigned c, unsigned x) {
                if (better(c)) return double(byte((gains[c][block].hz - job.offset - 1500) * (255.0 / 800)));
                const double t = starts[c] + (x + .5) * spans[c] / width;
                return double(byte((trace.hz(job.edge + t * scale) - job.offset - 1500) * (255.0 / 800)));
            };
            const auto makeRow = [&](unsigned luma, bool missing, SstvBlockMask& mask, auto& rgb, bool& usedGray) {
                const bool rgbMode = color == ColorScan::Rgb;
                const bool weakColor = missing || (!rgbMode &&
                    (gains[1][block].power < .62f || gains[2][block].power < .62f));
                const auto& light = gains[luma][block];
                if (missing) {
                    if (light.power < .32f) return;
                } else if (rgbMode) {
                    if (!(better(0) || better(1) || better(2))) return;
                    unsigned trustworthy = 0;
                    for (unsigned c = 0; c < 3; ++c)
                        trustworthy += better(c) || gains[c][block].fastPower >= .40f;
                    if (trustworthy < (job.pcmTimed ? 2u : 3u)) return;
                } else if (!(better(luma) || (light.power > .30f && (weakColor || better(1) || better(2))))) {
                    return;
                }
                mask.set(block);
                usedGray |= weakColor;
                for (unsigned x = block * SstvQualityBlock; x < (block + 1) * SstvQualityBlock; ++x) {
                    auto* pixel = rgb.data() + 3 * x;
                    if (rgbMode) {
                        for (unsigned channel = 0; channel < 3; ++channel)
                            pixel[channel] = better(channel) || gains[channel][block].fastPower >= .40f ?
                                             byte(value(channel, x)) : 0;
                        continue;
                    }
                    const double lightValue = missing ? byte((light.hz - job.offset - 1500) * (255.0 / 800)) : value(luma, x);
                    const double cr = weakColor ? 0 : value(1, x) - 128;
                    const double cb = weakColor ? 0 : value(2, x) - 128;
                    pixel[0] = byte(lightValue + 1.402 * cr);
                    pixel[1] = byte(lightValue - .344136 * cb - .714136 * cr);
                    pixel[2] = byte(lightValue + 1.772 * cb);
                }
            };
            if (firstSync) makeRow(0, firstMissing, first, work.corrected.current, grayFirst);
            if (pair && secondSync) makeRow(3, secondMissing, second, work.corrected.previous, graySecond);
        }
        if (cancel && cancel(user)) return false;
        const auto commitMissing = [&](unsigned y, SstvBlockMask& mask) {
            if (mask.count() < width / (2 * SstvQualityBlock)) mask.reset();
            if (mask.none()) return;
            missingRows.reset(y);
            uncertainRows.set(y);
        };
        if (firstMissing) commitMissing(job.row, first);
        if (secondMissing) commitMissing(job.row + 1, second);
        const auto event = [](bool gray) { return gray ? SstvEvent::GrayscaleRow : SstvEvent::EnhancedRow; };
        const SstvRowUpdate next{event(graySecond), work.corrected.previous.data(), &second};
        if (first.any()) emit(event(grayFirst), job.row, work.corrected.current.data(), &first, second.any() ? &next : nullptr);
        else if (second.any()) emit(next.event, job.row + 1, next.rgb, next.blocks);
        return first.any() || second.any();
    }

    void runRepair(std::int16_t* scratch, std::size_t capacity, ImageReadPcm read,
                   bool (*cancel)(void*), void* user) {
        if (!repairEnabled()) return;
        detectVisFromPcm(scratch, capacity, read, cancel, user);
        if (!format) probePcm(scratch, capacity, read, cancel, user);
        if (format && (pcmLocked || pcmPending) && scratch && read && (!cancel || !cancel(user)))
            service(scratch, capacity, read, cancel, user);
        if (!format || !queued) return;
        auto& repairs = repairWorkspace->queue;
        const bool robot = format->color == ColorScan::Robot36;
        const unsigned count = robot ? 2 : format->rowsPerSync();
        const auto endQueue = repairs.begin() + queued;
        auto oldest = endQueue;
        for (auto it = repairs.begin(); it != endQueue; ++it)
            if ((finishing || it->row + count <= published) && (oldest == endQueue || it->edge < oldest->edge)) oldest = it;
        if (oldest == endQueue || (cancel && cancel(user))) return;
        const auto job = *oldest;
        std::move(oldest + 1, endQueue, oldest);
        --queued;
        const auto attempt = [&] {
            if (job.row + count > published || !scratch || !read || (cancel && cancel(user))) return;
            const auto needsRepair = [&](unsigned y) { return missingRows.test(y) || uncertainRows.test(y); };
            constexpr double rate = 12000;
            const double scale = job.period / format->line;
            const double before = format->scottie ? format->sync + 2 * format->scan + format->separator :
                                  robot ? format->sync : 0;
            const auto start = static_cast<std::int64_t>(std::floor((job.edge - before * scale) * rate)) - 12;
            const auto end = static_cast<std::int64_t>(std::ceil((job.edge + (robot ? job.period : 0) +
                                                       format->pixelsAfterSync() * scale) * rate)) + 12;
            if (start < 0 || end <= start || std::size_t(end - start) > capacity ||
                !read(user, start, end - start, scratch)) return;
            const auto enhance = [&] { return improveVideo(job, scratch, end - start, start / rate, cancel, user); };
            const bool missing = missingRows.test(job.row) || (count == 2 && missingRows.test(job.row + 1));
            if (!missing && enhance()) return;
            if (!needsRepair(job.row) && (count == 1 || !needsRepair(job.row + 1))) return;
            const PhaseTrace audio(scratch, end - start, start / rate);
            if (robot && (robotParity(audio, job.edge, scale, job.offset) != 0 ||
                          robotParity(audio, job.edge + job.period, scale, job.offset) != 1)) {
                if (missing) enhance();
                return;
            }
            auto& corrected = repairWorkspace->corrected;
            if (!corrected.decode(audio, *format, job.row, job.edge, scale, job.offset, cancel, user)) return;
            if (robot && !corrected.decode(audio, *format, job.row + 1, job.edge + job.period,
                                           scale, job.offset, cancel, user)) return;
            if (cancel && cancel(user)) return;
            const auto correction = [&](unsigned y, unsigned invalid, const auto& pixels,
                                        const SstvBlockMask& originalBad, const SstvBlockMask& repairBad,
                                        SstvBlockMask& replace) -> std::optional<SstvRowUpdate> {
                if (!needsRepair(y)) return {};
                if (missingRows.test(y)) {
                    if (invalid > format->width / 16) return {};
                    missingRows.reset(y);
                    return SstvRowUpdate{SstvEvent::RepairedRow, pixels.data()};
                }
                replace = originalBad & ~repairBad;
                if (replace.none()) return {};
                const bool complete = (originalBad & repairBad).none();
                if (complete) uncertainRows.reset(y);
                return SstvRowUpdate{complete ? SstvEvent::RepairedRow : SstvEvent::RefinedRow, pixels.data(), &replace};
            };
            SstvBlockMask replaceFirst, replaceSecond;
            const auto first = correction(job.row, robot ? corrected.invalidPrevious : corrected.invalidCurrent,
                                          robot ? corrected.previous : corrected.current, job.first,
                                          robot ? corrected.badPrevious : corrected.badCurrent, replaceFirst);
            std::optional<SstvRowUpdate> second;
            if (count == 2)
                second = correction(job.row + 1, robot ? corrected.invalidCurrent : corrected.invalidPrevious,
                                    robot ? corrected.current : corrected.previous, job.second,
                                    robot ? corrected.badCurrent : corrected.badPrevious, replaceSecond);
            if (first) emit(first->event, job.row, first->rgb, first->blocks, second ? &*second : nullptr);
            else if (second) emit(second->event, job.row + 1, second->rgb, second->blocks);
            else if (missing) enhance();
        };
        attempt();
        if (!queued && finishing) endImage(true);
    }

    void service(std::int16_t* scratch = nullptr, std::size_t capacity = 0, ImageReadPcm read = nullptr,
                 bool (*cancel)(void*) = nullptr, void* user = nullptr) {
        if (finishing) return;
        const double duration = trace.duration();
        if (!format || missed >= 2) detectVis(duration);
        while (true) {
            if (!format) {
                probeMidFrame(duration);
                if (!format) return;
            }
            // Some encoders share the VIS stop with the first line sync or
            // omit Scottie's extra starting pulse. Later searches follow cadence.
            const int radius = !row && !lastEdge ? 120 : 16 + 8 * std::min(missed, 8U);
            if (duration < expected + format->pixelsAfterSync() * (period / format->line) + radius * 0.00025) return;
            double edge = 0;
            if (pcmLocked && !scratch) return;
            for (int step = 0; !pcmLocked && step <= radius && !edge; ++step) {
                for (int direction : {-1, 1}) {
                    const double candidate = expected + direction * step * 0.00025;
                    if (syncEdge(candidate, *format, 1200 + pitchOffset)) {
                        edge = candidate;
                        break;
                    }
                }
            }
            float pcmOffset = pitchOffset;
            bool rawEdge = false;
            if (!edge && repairEnabled() && (pcmLocked || lastEdge)) {
                if (!scratch && duration < expected + format->pixelsAfterSync() + .35) {
                    pcmPending = true;
                    return;
                }
                if (scratch) {
                    if (cancel && cancel(user)) return;
                    edge = trackPcm(scratch, capacity, read, cancel, user, std::min(.020, radius * .00025), pcmOffset);
                    if (cancel && cancel(user)) return;
                    rawEdge = edge != 0;
                }
            }
            pcmPending = false;
            if (edge) {
                if (rawEdge) ++syncStats.pcmRows;
                if (lastEdge) {
                    const double measured = (edge - lastEdge) / (missed + 1);
                    queueRepairs(edge, measured);
                    if (near(measured, format->line, format->line * .012)) {
                        observedPeriods[periodsSeen++ % observedPeriods.size()] = measured;
                        const auto size = std::min<std::size_t>(periodsSeen, observedPeriods.size());
                        auto sorted = observedPeriods;
                        std::sort(sorted.begin(), sorted.begin() + size);
                        const auto median = sorted[size / 2];
                        const auto interval = near(measured, median, .0015) ? measured : median;
                        period += 0.12 * (std::clamp(interval, format->line * .99, format->line * 1.01) - period);
                    }
                }
                if (useAfc && rawEdge) {
                    pcmAfc.offsets[pcmAfc.hits++ % pcmAfc.offsets.size()] = pcmOffset;
                    pitchOffset += std::clamp(.24 * (pcmAfc.offset() - pitchOffset), -12.0, 12.0);
                } else if (useAfc) {
                    const double pitch = trace.hz(edge - format->sync * 0.55);
                    pitchOffset += 0.2 * (std::clamp(pitch - 1200, -180.0, 180.0) - pitchOffset);
                }
                const bool continuousParity = !missed;
                lastEdge = edge;
                missed = 0;
                const double scale = period / format->line;
                const double lead = format->scottie ? format->sync + 2 * format->scan + format->separator : 0;
                const bool validVideo = !(gapEnd > edge - lead * scale &&
                                          gapStart < edge + format->pixelsAfterSync() * scale);
                const bool robot = format->color == ColorScan::Robot36;
                int parity = robot ? robotParity(trace, edge, scale, pitchOffset) : -1;
                if (robot && parity < 0 && continuousParity) parity = row % 2;
                if (!validVideo) {
                    const bool second = robot && row % 2;
                    queueRepair(row - unsigned(second), edge - (second ? period : 0), period);
                }
                const bool usable = validVideo && (!robot || parity == int(row % 2));
                if (robot && (!usable || (parity == 1 && !robotEven))) {
                    const bool second = row % 2;
                    queueRepair(row - unsigned(second), edge - (second ? period : 0), period);
                }
                if (usable && (!robot || parity == 0 || robotEven)) {
                    rows.decode(trace, *format, row, edge, scale, pitchOffset);
                    // A recovered timing edge establishes cadence, not pixel quality.
                    // Phase-based block improvements keep this provisional status.
                    const auto quality = [&](unsigned invalid) {
                        return rawEdge ? std::max(invalid, format->width / 16 + 1) : invalid;
                    };
                    if (format->color == ColorScan::Pd) {
                        publishRow(row, rows.current.data(), quality(rows.invalidCurrent),
                                   rows.previous.data(), quality(rows.invalidPrevious));
                    } else if (!robot) publishRow(row, rows.current.data(), quality(rows.invalidCurrent));
                    else if (parity == 1) {
                        publishRow(row - 1, rows.previous.data(), quality(rows.invalidPrevious),
                                   rows.current.data(), quality(rows.invalidCurrent));
                    }
                    if (!robot || parity == 1) {
                        const bool second = robot && parity == 1;
                        queueRepair(row - unsigned(second), edge - (second ? period : 0), period,
                                    second ? rows.badPrevious : rows.badCurrent,
                                    second ? rows.badCurrent : rows.badPrevious, rawEdge);
                    }
                }
                robotEven = usable && parity == 0;
                expected = edge + period;
            } else {
                ++missed;
                robotEven = false;
                expected += period;
            }
            row += format->rowsPerSync();
            if (missed * period >= 15) {
                endImage(false);
            } else if (row >= format->height) {
                while (published < format->height) {
                    missingRows.set(published);
                    emit(SstvEvent::MissingRow, published++);
                }
                if (queued) {
                    finishing = true;
                    return;
                }
                endImage(true);
            }
        }
    }
};

SstvStream::SstvStream(int rate, SstvSink sink, void* context, int midFrameVis, bool afc, bool repair) {
    if (!sink) throw std::invalid_argument("expected an SSTV output callback");
    impl_ = std::make_unique<Impl>(rate, sink, context, midFrameVis, afc, repair);
}

SstvStream::~SstvStream() = default;

bool SstvStream::repairActive() const { return impl_->repairEnabled(); }
int SstvStream::afcHz() const { return std::lround(impl_->pitchOffset); }
SstvSyncStats SstvStream::syncStats() const {
    auto stats = impl_->syncStats;
    stats.periodMs = impl_->period * 1000;
    return stats;
}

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
    if (decoder.format) decoder.emit(SstvEvent::Interrupted, decoder.published);
    decoder.trace.reset();
    decoder.format = nullptr;
    decoder.search = 0.025;
    decoder.visCursor = 3960;
    decoder.probe = 0.025;
    decoder.probes = {};
    decoder.pitchOffset = 0;
    decoder.gapStart = decoder.gapEnd = 0;
    decoder.queued = 0;
    decoder.finishing = false;
    decoder.samplesUntilService = decoder.serviceInterval;
    decoder.pcmLocked = decoder.pcmPending = false;
    if (decoder.repairWorkspace) decoder.repairWorkspace->sync = {};
}

void SstvStream::skip(std::size_t count) {
    auto& decoder = *impl_;
    const auto now = decoder.trace.duration();
    if (now - decoder.gapEnd > 1 || decoder.gapEnd == 0) decoder.gapStart = now;
    decoder.trace.skip(count);
    decoder.gapEnd = decoder.trace.duration();
    if (decoder.repairWorkspace) {
        decoder.repairWorkspace->sync.modes = {};
        decoder.repairWorkspace->sync.cursor =
            std::llround(decoder.gapEnd * SstvPcmSync::Rate) + 320;
    }
}

void SstvStream::runRepair(std::int16_t* scratch, std::size_t capacity, ImageReadPcm read,
                           bool (*cancel)(void*), void* context) {
    impl_->runRepair(scratch, capacity, read, cancel, context);
}

Raster decodeSstv(AudioView input) {
    const FmTrace trace(input);
    const auto [vis, start] = readVis(trace);
    const auto* format = findFormat(vis);
    if (!format) throw std::invalid_argument("unsupported SSTV VIS code");

    double expected = format->firstSync(start);
    if (trace.duration() + 0.005 < expected +
        (format->height / format->rowsPerSync() - 1) * format->line + format->pixelsAfterSync()) {
        throw std::invalid_argument("SSTV recording ended before the complete image");
    }
    Raster result{format->width, format->height, 3, {}};
    result.pixels.resize(result.width * result.height * 3);
    SstvRows rows;
    const auto stride = result.width * result.channels;
    for (unsigned y = 0; y < result.height; y += format->rowsPerSync()) {
        const int radius = !y && format->color == ColorScan::Pd ? 120 : 14;
        const double edge = findSyncEnd(trace, expected, radius).value_or(expected);
        expected = edge + format->line;
        rows.decode(trace, *format, y, edge);
        const auto pos = y * stride;
        if (format->color == ColorScan::Robot36 && y % 2) {
            std::copy_n(rows.previous.data(), stride, result.pixels.data() + pos - stride);
        }
        if (format->color == ColorScan::Pd) {
            std::copy_n(rows.previous.data(), stride, result.pixels.data() + pos + stride);
        }
        if (format->color != ColorScan::Robot36 || y % 2) {
            std::copy_n(rows.current.data(), stride, result.pixels.data() + pos);
        }
    }
    return result;
}

struct FaxAcquisition {
    static constexpr unsigned Steps = 480;
    static constexpr unsigned PerSecond = 100;
    static constexpr std::array<unsigned, 6> Rates{60, 90, 100, 120, 180, 240};
    std::array<uint16_t, Steps> tones{};
    std::array<FaxPhase, Rates.size()> phases{{{1.}, {60. / 90}, {.6}, {.5}, {60. / 180}, {.25}}};
    unsigned tick = 0, count = 0, candidate = 0, repeats = 0, confidence = 0;
    double offset = 0;
    bool paired = false;

    unsigned tone(unsigned age) const { return tones[(tick - age + Steps - 1) % Steps]; }

    double at(double time) const {
        const auto index = static_cast<int64_t>(std::floor(time * PerSecond));
        if (index < int64_t(tick - count) || index >= tick) return 0;
        return tones[unsigned(index) % Steps];
    }

    double trackPeriod(double line) const {
        if (count < 450 || !paired) return line;
        const double current = line * PerSecond;
        const auto scoreAt = [&](double lag) { return std::min(similarity(lag), similarity(2 * lag)); };
        double best = scoreAt(current) + .002, target = current;
        for (int step = -4; step <= 4; ++step) {
            if (!step) continue;
            const double lag = current * (1 + step * .001);
            const double score = scoreAt(lag);
            if (score > .94 && score > best) { best = score; target = lag; }
        }
        return line + std::clamp((target / PerSecond - line) * .2, -.00025 * line, .00025 * line);
    }

    void append(double hz) {
        tones[tick++ % Steps] = hz >= 900 && hz <= 2910 ? std::lround(hz) : 0;
        count = std::min(count + 1, Steps);
    }

    void sample(const FmTrace &trace, double time) {
        const auto limit = unsigned(time * PerSecond);
        while (tick < limit) {
            append(trace.hz((tick + .5) / PerSecond));
        }
    }

    bool findOffset() {
        constexpr unsigned bins = 81;
        std::array<unsigned, bins> histogram{};
        for (unsigned i = 0; i < count; ++i) {
            const unsigned hz = tone(i);
            if (hz >= 900 && hz < 2925) ++histogram[(hz - 900) / 25];
        }
        const auto support = [&](unsigned bin) {
            return histogram[bin - 1] + histogram[bin] + histogram[bin + 1];
        };
        unsigned best = 0, pick = 0;
        for (unsigned i = 4; i <= 44; ++i) {
            const unsigned weight = std::min(support(i), support(i + 32));
            if (weight > best) { best = weight; pick = i; }
        }
        if (best < std::max(5u, count / 28)) return false;
        double sum[2]{};
        unsigned hits[2]{};
        for (unsigned i = 0; i < count; ++i) {
            const unsigned hz = tone(i);
            for (int end = 0; end < 2; ++end) {
                const double center = 912.5 + 25 * pick + 800 * end;
                if (std::abs(hz - center) < 38) { sum[end] += hz; ++hits[end]; }
            }
        }
        if (!hits[0] || !hits[1]) return false;
        const double low = sum[0] / hits[0], high = sum[1] / hits[1];
        if (std::abs(high - low - 800) > 38) return false;
        const double estimate = std::clamp((high + low) / 2 - 1900, -500.0, 500.0);
        offset = paired ? offset + std::clamp((estimate - offset) * .2, -8.0, 8.0) : estimate;
        paired = true;
        return true;
    }

    double similarity(double lag) const {
        const auto whole = unsigned(lag);
        const double fraction = lag - whole;
        unsigned overlap = 0, middle = 0, edges = 0;
        std::array<unsigned, 7> levels{};
        double error = 0, energy = 0;
        for (unsigned i = 1; i + whole + 1 < count; ++i) {
            const auto one = tone(i), two = tone(i + whole), three = tone(i + whole + 1), prior = tone(i - 1);
            if (!two || (fraction && !three)) continue;
            const double a = one - offset, b = two + fraction * (int(three) - int(two)) - offset;
            if (a < 1430 || a > 2370 || b < 1430 || b > 2370) continue;
            ++overlap;
            if (a >= 1620 && a < 2180) {
                ++middle;
                ++levels[unsigned(a - 1620) / 80];
            }
            edges += prior && std::abs(int(one) - int(prior)) >= 90;
            error += (a - b) * (a - b);
            energy += (a - 1900) * (a - 1900) + (b - 1900) * (b - 1900);
        }
        const auto contrastLevels = std::count_if(levels.begin(), levels.end(), [overlap](unsigned samples) {
            return samples >= std::max(3u, overlap / 60);
        });
        if (overlap < (count - lag) * .80 || middle < overlap / 10 || contrastLevels < 4 ||
            edges < 6 || energy < overlap * 15000.) return 0;
        return std::max(0.0, 1 - error / energy);
    }

    unsigned acquire(unsigned fixedLpm) {
        if (count < 450 || !paired) return 0;
        constexpr double minimum = .89;
        double best = minimum;
        unsigned rate = 0;
        for (unsigned lpm : Rates) {
            if (fixedLpm && fixedLpm != lpm) continue;
            const double lag = 6000.0 / lpm;
            const double score = std::min(similarity(lag), similarity(2 * lag));
            const bool harmonic = rate && lpm % rate == 0;
            if (score >= minimum && score >= best - (harmonic ? .055 : .015)) { best = score; rate = lpm; }
        }
        confidence = rate ? unsigned(best * 100) : 0;
        repeats = rate && rate == candidate ? repeats + 1 : unsigned(rate != 0);
        candidate = rate;
        return repeats >= 3 ? rate : 0;
    }

    double boundary(double line) const {
        const unsigned lag = std::lround(line * PerSecond);
        double best = 0;
        unsigned phase = 0;
        for (unsigned i = 0; i < lag; ++i) {
            double edge = 0;
            for (unsigned age = i; age + 1 < count; age += lag) {
                const auto a = tone(age), b = tone(age + 1);
                if (a && b) edge += int(a) - int(b);
            }
            if (std::abs(edge) > best) { best = std::abs(edge); phase = i; }
        }
        return (tick - phase - 1.) / PerSecond;
    }
};

// Analytic baseband, 12 kHz in / 3 kHz discriminator. The symmetric FIR
// delay is 12 input samples; the lag-four product is centered two samples later.
struct FaxIq {
    using Complex = std::complex<float>;
    static constexpr unsigned Taps = 25, Block = 120;
    static constexpr float Tau = 6.28318530718f;
    static const std::array<float, Taps>& filter() {
        static const auto taps = [] {
            std::array<float, Taps> result{};
            float sum = 0;
            for (int i = 0; i < int(Taps); ++i) {
                const int lag = i - 12;
                constexpr float cutoff = 1220.f / 12000;
                const float ideal = lag ? std::sin(Tau * cutoff * lag) / (Tau * .5f * lag) : 2 * cutoff;
                result[i] = ideal * (.54f - .46f * std::cos(Tau * i / (Taps - 1)));
                sum += result[i];
            }
            for (auto &tap : result) tap /= sum;
            return result;
        }();
        return taps;
    }

    std::array<Complex, Taps> delay{};
    Complex oscillator{1, 0}, previous{}, cross{};
    Complex rotation;
    float center, power = 0, rawPower = 0;
    unsigned index = 0, samples = 0, products = 0, clipped = 0;

    explicit FaxIq(float hz = 1900) : rotation(std::polar(1.f, -Tau * hz / 12000)), center(hz) {}

    void push(int16_t input) {
        const auto mixed = oscillator * float(input);
        delay[index] = mixed;
        index = (index + 1 == Taps) ? 0 : index + 1;
        oscillator *= rotation;
        rawPower += float(input) * input;
        clipped += std::abs(int(input)) >= 32765;
        if (++samples % 4) return;
        Complex filtered{};
        const auto &coefficients = filter();
        for (unsigned tap = 0; tap < Taps; ++tap) {
            const auto at = index + tap;
            filtered += delay[at < Taps ? at : at - Taps] * coefficients[tap];
        }
        if (previous != Complex{}) {
            cross += filtered * std::conj(previous);
            power += (std::norm(filtered) + std::norm(previous)) * .5f;
            ++products;
        }
        previous = filtered;
    }

    struct Estimate { float hz, coherence; };
    Estimate estimate() const {
        if (products < 3 || !samples || clipped * 8 > samples || power < 4 * products ||
            power * samples < rawPower * products * .12f) return {};
        const float coherence = std::abs(cross) / power;
        return {center + std::arg(cross) * (3000.f / Tau), coherence};
    }
    void clearWindow() {
        oscillator /= std::abs(oscillator);
        cross = {};
        power = rawPower = 0;
        samples = products = clipped = 0;
    }
};

struct FaxIqSearch {
    FaxIq detector{1900};
    FaxAcquisition tones;
    unsigned position = 0;

    static FaxIqSearch* create() {
#ifdef ARDUINO_ARCH_ESP32
        auto *memory = heap_caps_malloc(sizeof(FaxIqSearch), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
        auto *memory = std::malloc(sizeof(FaxIqSearch));
#endif
        return memory ? new(memory) FaxIqSearch : nullptr;
    }

    static void release(FaxIqSearch *search) {
        if (!search) return;
        search->~FaxIqSearch();
        std::free(search);
    }

    void centerOn(float hz) {
        if (std::abs(detector.center - hz) < 70) return;
        const auto phase = detector.oscillator;
        detector = FaxIq(hz);
        detector.oscillator = phase;
    }

    void resetAt(unsigned sample) {
        *this = FaxIqSearch{};
        position = sample;
        tones.tick = sample / FaxIq::Block;
    }

    void push(const int16_t *pcm, unsigned count) {
        for (unsigned i = 0; i < count; ++i) {
            detector.push(pcm[i]);
            // The first complete window starts 14 samples after the PCM origin.
            if (++position % FaxIq::Block != 14) continue;
            const auto estimate = detector.estimate();
            if (position > FaxIq::Block) {
                const auto tick = position / FaxIq::Block - 1;
                if (tones.tick <= tick) {
                    while (tones.tick < tick) tones.append(0);
                    tones.append(estimate.coherence >= .82f ? estimate.hz : 0);
                }
            }
            detector.clearWindow();
        }
    }
};

struct WefaxStream::Impl {
    // Even a 60 LPM line and a 125 ms service interval fit at the maximum crossing rate.
    static constexpr std::size_t ToneCapacity = 8192;
    FmTrace trace;
    const double slant;
    const unsigned horizontal;
    const bool reversed, autoPhase, repairEnabled;
    WefaxSink sink;
    void* context;
    const unsigned serviceInterval;
    unsigned samplesUntilService;
    std::array<std::uint8_t, WefaxWidth> pixels{};
    FaxPhase phasing;
    std::unique_ptr<FaxAcquisition> deep;
    std::unique_ptr<FaxIqSearch, decltype(&FaxIqSearch::release)> iq;
    const unsigned selectedLpm;
    unsigned detectedLpm = 0, batches = 0, weakRows = 0;
    unsigned integratedPixels = 0, refinedBlocks = 0;
    bool midFrame = false, iqLock = false;
    double phaseAfc = 0;
    double next = 0, gapStart = 0, gapEnd = 0;
    unsigned rows = 0, videoRows = 0, aptFirstRow = 0;
    double aptSeconds = 0, blackSeconds = 0;
    unsigned aptProfile = 0, aptMatches = 0;
    bool receiving = false, finished = false, seenVideo = false;
    static constexpr unsigned BlockWidth = WefaxRepairBlock, Blocks = WefaxWidth / BlockWidth;
    struct Repair {
        unsigned row;
        double start, line, offset;
        std::array<uint16_t, Blocks> weak{};
        bool partial = false;
        unsigned attempts = 0;
    };
    std::array<Repair, 4> repairs{};
    unsigned queued = 0;
    std::optional<WefaxEvent> ending;
    unsigned finalRows = 0;

    Impl(int rate, unsigned lpm, double drift, bool reverse, bool phased, WefaxSink callback, void* user, bool repair, int shift)
        : trace(rate, lpm == 60 ? 12288 : ToneCapacity), slant(drift),
          horizontal((shift % int(WefaxWidth) + int(WefaxWidth)) % int(WefaxWidth)), reversed(reverse), autoPhase(phased),
          repairEnabled(repair && rate == 12000),
          sink(callback), context(user), serviceInterval(rate / 8), samplesUntilService(serviceInterval),
          phasing{60.0 / (lpm ? lpm : 120)},
          deep(repairEnabled && phased ? new(std::nothrow) FaxAcquisition : nullptr),
          iq(deep ? FaxIqSearch::create() : nullptr, FaxIqSearch::release), selectedLpm(lpm) {}

    const FaxAcquisition &lockedEvidence() const { return iqLock ? iq->tones : *deep; }

    void startEvidence(double duration) {
        constexpr double span = .075;
        if (duration < span || phasing.matched || aptMatches == 5) return;
        unsigned profile = 0;
        if (faxAptPattern(trace, duration - span, span, 300, phaseAfc)) profile = 576;
        else if (faxAptPattern(trace, duration - span, span, 675, phaseAfc)) profile = 288;
        aptMatches = profile && profile == aptProfile ? aptMatches + 1 : unsigned(profile != 0);
        aptProfile = profile;
        if (aptMatches == 5) sink(context, WefaxEvent::AptStart, profile, nullptr);
    }

    void finish(WefaxEvent event, unsigned row) {
        finished = true;
        finalRows = row;
        if (queued) ending = event;
        else sink(context, event, row, nullptr);
    }

    double calibration() const {
        if (deep && midFrame) return lockedEvidence().offset;
        if (deep && phasing.matched) return phaseAfc + phasing.offset;
        return std::abs(phasing.offset) >= 30 ? phasing.offset : 0;
    }

    bool stopEvidence(double line, double offset, bool gap) {
        if (gap || rows < 4 || !seenVideo) {
            aptSeconds = blackSeconds = 0;
            return false;
        }
        const unsigned steps = std::ceil(line / .125);
        const double span = line / steps;
        for (unsigned i = 0; i < steps; ++i) {
            const double at = next + i * span;
            const bool alternating = faxRapidContrast(trace, at, offset) &&
                                     faxAptPattern(trace, at, span, 450, offset);
            if (alternating) {
                if (!aptSeconds || blackSeconds) {
                    aptFirstRow = rows + (2 * i >= steps ? 1 : 0);
                    aptSeconds = blackSeconds = 0;
                }
                aptSeconds += span;
                if (aptSeconds >= 4.5) return true;
                continue;
            }
            if (aptSeconds >= 2.5) {
                unsigned black = 0;
                for (unsigned sample = 1; sample <= 5; ++sample)
                    black += near(trace.hz(at + sample * span / 6) - offset, reversed ? 2300 : 1500, 130);
                if (black >= 4) {
                    blackSeconds += span;
                    if (blackSeconds >= .28) return true;
                    continue;
                }
            }
            aptSeconds = blackSeconds = 0;
        }
        return false;
    }

    void runRepair(std::int16_t* scratch, std::size_t capacity, ImageReadPcm read,
                   bool (*cancel)(void*), void* user) {
        if (!queued) return;
        auto job = repairs[0];
        std::move(repairs.begin() + 1, repairs.begin() + queued, repairs.begin());
        --queued;
        const auto attempt = [&] {
            if (!scratch || !read || (ending && job.row >= finalRows) || (cancel && cancel(user))) return;
            constexpr double rate = 12000;
            if (job.partial) {
                const auto weak = std::find_if(job.weak.begin(), job.weak.end(), [](unsigned mask) { return mask != 0; });
                if (weak == job.weak.end()) return;
                const unsigned block = weak - job.weak.begin();
                const auto mask = std::exchange(*weak, uint16_t(0));
                if (++job.attempts < 4 && std::any_of(job.weak.begin(), job.weak.end(), [](unsigned m) { return m != 0; }))
                    repairs[queued++] = job;
                const auto timeAt = [&](unsigned pixel) {
                    return faxColumn(job.start, job.line, (block * BlockWidth + pixel + horizontal) % WefaxWidth,
                                     WefaxWidth, job.row, slant);
                };
                const auto start = int64_t(std::floor(timeAt(0) * rate)) - 28;
                const auto end = int64_t(std::ceil(timeAt(BlockWidth - 1) * rate)) + 16;
                if (start < 0 || end <= start || size_t(end - start) > capacity ||
                    !read(user, start, end - start, scratch)) return;
                FaxIq check(1900 + job.offset);
                for (int64_t i = 0; i < end - start; ++i) {
                    check.push(scratch[i]);
                    if (i == 27) check.clearWindow();
                }
                const auto estimate = check.estimate();
                if (estimate.coherence < .96f || estimate.hz - job.offset < 1480 || estimate.hz - job.offset > 2320)
                    return;
                const PhaseTrace phase(scratch, end - start, start / rate);
                std::array<uint8_t, 2 * BlockWidth> update{};
                unsigned accepted = 0;
                for (unsigned x = 0; x < BlockWidth; ++x) {
                    const double hz = phase.hz(timeAt(x));
                    if (!(mask & (1u << x)) || !near(hz, estimate.hz, 65)) continue;
                    update[x] = faxGray(hz - job.offset, reversed);
                    update[BlockWidth + x] = true;
                    ++accepted;
                }
                if (accepted && (!cancel || !cancel(user))) {
                    sink(context, WefaxEvent::RefinedBlock, job.row * Blocks + block, update.data());
                    ++refinedBlocks;
                }
                return;
            }
            const auto start = static_cast<std::int64_t>(std::floor(job.start * rate)) - 12;
            const auto end = static_cast<std::int64_t>(std::ceil((job.start + job.line) * rate)) + 12;
            if (start < 0 || end <= start || std::size_t(end - start) > capacity ||
                !read(user, start, end - start, scratch)) return;
            const PhaseTrace audio(scratch, end - start, start / rate);
            unsigned observed = 0;
            for (unsigned x = 0; x < WefaxWidth; ++x) {
                if (cancel && x % 16 == 0 && cancel(user)) return;
                const double hz = audio.hz(faxColumn(job.start, job.line, (x + horizontal) % WefaxWidth,
                                                      WefaxWidth, job.row, slant)) - job.offset;
                observed += hz >= 1300 && hz <= 2500;
                pixels[x] = faxGray(hz, reversed);
            }
            if (observed >= WefaxWidth * .95 && (!cancel || !cancel(user)))
                sink(context, WefaxEvent::RepairedRow, job.row, pixels.data());
        };
        attempt();
        if (!queued && ending) {
            sink(context, *ending, finalRows, nullptr);
            ending.reset();
        }
    }

    void service() {
        if (finished) return;
        const double duration = trace.duration();
        const bool analyse = deep && (++batches % 4 == 0);
        if (deep && (!receiving || midFrame)) deep->sample(trace, duration);
        if (analyse && (!receiving || midFrame)) deep->findOffset();
        if (analyse && iq && (!receiving || iqLock) && iq->tones.findOffset() && iqLock)
            iq->centerOn(1900 + iq->tones.offset);
        if (analyse && midFrame && !weakRows && rows >= 6) {
            const double nominal = 60.0 / detectedLpm;
            phasing.line = std::clamp(lockedEvidence().trackPeriod(phasing.line), nominal * .994, nominal * 1.006);
        }
        if (!receiving) {
            if (autoPhase) {
                if (deep && !phasing.matched) phaseAfc = deep->offset;
                startEvidence(duration);
                bool phased = false;
                if (deep && !selectedLpm) {
                    unsigned best = 0, supported = 0;
                    for (unsigned i = 0; i < deep->phases.size(); ++i) {
                        auto &candidate = deep->phases[i];
                        if (candidate.find(trace, duration, nullptr, nullptr, phaseAfc) && candidate.matched > best) {
                            best = candidate.matched;
                            detectedLpm = FaxAcquisition::Rates[i];
                            phasing = candidate;
                            phased = true;
                        }
                        supported = std::max(supported, candidate.matched);
                    }
                    if (!phased) phasing.matched = supported;
                    else sink(context, WefaxEvent::Phasing, best, nullptr);
                } else phased = phasing.find(trace, duration, sink, context, phaseAfc);
                if (!phased) {
                    if (!analyse || phasing.matched >= 3 || aptMatches == 5) return;
                    detectedLpm = deep->acquire(selectedLpm);
                    if (!detectedLpm && iq) {
                        detectedLpm = iq->tones.acquire(selectedLpm);
                        iqLock = detectedLpm != 0;
                    }
                    if (!detectedLpm) return;
                    phasing.line = 60.0 / detectedLpm;
                    phasing.start = lockedEvidence().boundary(phasing.line);
                    midFrame = true;
                }
            }
            if (!detectedLpm) detectedLpm = selectedLpm ? selectedLpm : 120;
            next = phasing.start;
            receiving = true;
            sink(context, WefaxEvent::Started, unsigned(midFrame), nullptr);
            if (midFrame) {
                const double line = phasing.line;
                while (next < duration - .015) next += line;
                for (unsigned i = 3; i; --i) {
                    const double at = next - (i + 1) * line;
                    if (at < .01) continue;
                    sink(context, WefaxEvent::MissingRow, rows, nullptr);
                    repairs[queued++] = {rows++, at, line, calibration()};
                }
                next -= line;
            }
        }
        const double line = phasing.line;
        while (duration >= next + line + .003) {
            const double offset = calibration();
            const bool gap = gapEnd > next && gapStart < next + line;
            unsigned observed = 0, usable = 0;
            double low = 2400, high = 1400;
            for (int probe = 1; probe <= 8; ++probe) {
                const double at = next + probe * line / 9;
                const double hz = (iqLock ? iq->tones.at(at) : trace.hz(at)) - offset;
                usable += hz >= 1150 && hz <= 2720;
                if (hz < 1400 || hz > 2400) continue;
                ++observed;
                low = std::min(low, hz);
                high = std::max(high, hz);
            }
            if (stopEvidence(line, offset, gap)) {
                finish(WefaxEvent::Finished, aptFirstRow);
                return;
            }
            videoRows = observed >= 6 && (autoPhase || high - low >= 180) ? std::min(2U, videoRows + 1) : 0;
            if (videoRows >= 2 && !gap) {
                seenVideo = true;
                sink(context, WefaxEvent::Video, rows, nullptr);
            }
            if (gap || usable < 4) {
                ++weakRows;
                sink(context, WefaxEvent::MissingRow, rows, nullptr);
                if (repairEnabled && queued < repairs.size()) repairs[queued++] = {rows, next, line, offset};
            } else {
                weakRows = 0;
                Repair partial{rows, next, line, offset};
                partial.partial = true;
                for (unsigned x = 0; x < WefaxWidth; ++x) {
                    const double at = faxColumn(next, line, (x + horizontal) % WefaxWidth, WefaxWidth, rows, slant);
                    double hz = trace.hz(at) - offset;
                    if (iqLock) {
                        const double bandLimited = iq->tones.at(at) - offset;
                        if (bandLimited >= 1430 && bandLimited <= 2370 && !near(hz, bandLimited, 65)) {
                            hz = bandLimited;
                            ++integratedPixels;
                        }
                    }
                    if (deep && (hz < 1400 || hz > 2400)) partial.weak[x / BlockWidth] |= 1u << (x % BlockWidth);
                    pixels[x] = faxGray(hz, reversed);
                }
                sink(context, WefaxEvent::Row, rows, pixels.data());
                if (deep && queued < repairs.size() &&
                    std::any_of(partial.weak.begin(), partial.weak.end(), [](unsigned m) { return m != 0; }))
                    repairs[queued++] = partial;
            }
            next += line;
            if (++rows == WefaxMaxRows) {
                finish(WefaxEvent::Cropped, rows);
                return;
            }
        }
    }
};

WefaxStream::WefaxStream(int rate, unsigned lpm, double slant, bool reversed, bool autoPhase,
                         WefaxSink sink, void* context, bool repair, int horizontal) {
    if (!sink || (lpm != 0 && lpm < 60) || lpm > 240 || !std::isfinite(slant) || std::abs(slant) > 4)
        throw std::invalid_argument("invalid streaming WEFAX settings");
    impl_ = std::make_unique<Impl>(rate, lpm, slant, reversed, autoPhase, sink, context, repair, horizontal);
}

WefaxStream::~WefaxStream() = default;

WefaxStatus WefaxStream::status() const {
    const auto &d = *impl_;
    const auto lock = d.finished ? WefaxLock::End : d.receiving ? (d.weakRows ? WefaxLock::Holdover : WefaxLock::Lock) :
                      (d.deep && d.deep->candidate) || (d.iq && d.iq->tones.candidate) || d.phasing.matched ?
                      WefaxLock::Candidate : WefaxLock::Search;
    return {lock, d.detectedLpm, int(std::lround(d.calibration())), d.deep ? d.lockedEvidence().confidence : 0,
            d.midFrame, bool(d.deep), d.iqLock, d.detectedLpm ? unsigned(std::lround(d.phasing.line * 1000000)) : 0,
            d.integratedPixels, d.refinedBlocks};
}

void WefaxStream::push(const std::int16_t* samples, std::size_t count) {
    auto& decoder = *impl_;
    while (count && !decoder.finished) {
        const unsigned block = std::min<std::size_t>(count, decoder.samplesUntilService);
        decoder.trace.push(samples, block);
        if (decoder.iq && (!decoder.receiving || decoder.iqLock)) decoder.iq->push(samples, block);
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
    decoder.trace.reset();
    decoder.receiving = false;
    decoder.samplesUntilService = decoder.serviceInterval;
    decoder.phasing = FaxPhase{60.0 / (decoder.selectedLpm ? decoder.selectedLpm : 120)};
    if (decoder.deep) *decoder.deep = {};
    if (decoder.iq) decoder.iq->resetAt(0);
    decoder.detectedLpm = decoder.batches = decoder.weakRows = 0;
    decoder.phaseAfc = 0;
    decoder.midFrame = false;
    decoder.iqLock = false;
    decoder.integratedPixels = decoder.refinedBlocks = 0;
    decoder.next = 0;
    decoder.rows = decoder.videoRows = 0;
    decoder.aptSeconds = decoder.blackSeconds = 0;
    decoder.aptMatches = decoder.aptProfile = decoder.queued = 0;
    decoder.gapStart = decoder.gapEnd = 0;
    decoder.finished = decoder.seenVideo = false;
    decoder.ending.reset();
}

void WefaxStream::skip(std::size_t samples) {
    auto& decoder = *impl_;
    const auto now = decoder.trace.duration();
    if (decoder.gapEnd == 0 || now - decoder.gapEnd > decoder.phasing.line) decoder.gapStart = now;
    decoder.trace.skip(samples);
    if (decoder.iq) {
        const double lastOffset = decoder.iq->tones.offset;
        decoder.iq->resetAt(unsigned(std::lround(decoder.trace.duration() * 12000)));
        decoder.iq->tones.offset = lastOffset;
    }
    if (decoder.deep) {
        const auto limit = unsigned(decoder.trace.duration() * FaxAcquisition::PerSecond);
        if (limit - decoder.deep->tick >= FaxAcquisition::Steps) decoder.deep->tones.fill(0);
        else while (decoder.deep->tick < limit) decoder.deep->tones[decoder.deep->tick++ % FaxAcquisition::Steps] = 0;
        decoder.deep->tick = limit;
        decoder.deep->count = decoder.deep->candidate = decoder.deep->repeats = 0;
    }
    decoder.gapEnd = decoder.trace.duration();
}

void WefaxStream::runRepair(std::int16_t* scratch, std::size_t capacity, ImageReadPcm read,
                            bool (*cancel)(void*), void* context) {
    impl_->runRepair(scratch, capacity, read, cancel, context);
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
            image.pixels.push_back(faxGray(trace.hz(faxColumn(start + y * line, line, x, width, y, slant)), reversed));
        }
    }
    return image;
}

} // namespace ats
