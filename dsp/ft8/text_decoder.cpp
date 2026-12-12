#include "text_decoder.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>
#if defined(ARDUINO) && defined(ARDUINO_ARCH_ESP32)
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#endif

namespace ats {
namespace {

constexpr double tau = 6.283185307179586;
#ifdef ARDUINO_ARCH_ESP32
using DspReal = float;
#else
using DspReal = double;
#endif

void checkAudio(AudioView audio) {
    if (audio.rate < 8000 || audio.rate > 48000 || (audio.count && !audio.samples)) {
        throw std::invalid_argument("expected mono PCM16 at 8000 to 48000 Hz");
    }
}

void checkTone(double hz, int rate) {
    if (!std::isfinite(hz) || hz < 100 || hz > rate / 2.0 - 100) {
        throw std::invalid_argument("audio tone is outside the usable Nyquist range");
    }
}

DspReal tonePower(const std::int16_t* samples, std::size_t count, DspReal coefficient) {
    DspReal prev = 0, prev2 = 0;
    for (std::size_t i = 0; i < count; ++i) {
        const DspReal current = samples[i] + coefficient * prev - prev2;
        prev2 = prev;
        prev = current;
    }
    return std::max(DspReal{0}, prev * prev + prev2 * prev2 - coefficient * prev * prev2);
}

DspReal coefficient(double hz, int rate) {
    return 2 * std::cos(tau * hz / rate);
}

struct Run { bool on; std::size_t ticks; };

constexpr std::array<std::string_view, 43> morse{{
    ".-", "-...", "-.-.", "-..", ".", "..-.", "--.", "....", "..", ".---", "-.-", ".-..", "--", "-.",
    "---", ".--.", "--.-", ".-.", "...", "-", "..-", "...-", ".--", "-..-", "-.--", "--..",
    "-----", ".----", "..---", "...--", "....-", ".....", "-....", "--...", "---..", "----.",
    ".-.-.-", "--..--", "..--..", "-..-.", "-....-", "-...-", ".--.-."
}};
constexpr std::string_view morseChars = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.,?/-=@";
static_assert(morseChars.size() == morse.size());

double dotTicks(const std::vector<Run>& runs, double ticksPerSecond) {
    double best = ticksPerSecond * 1.2 / 20;
    double bestScore = std::numeric_limits<double>::infinity();
    for (int wpm = 5; wpm <= 60; ++wpm) {
        const double dot = ticksPerSecond * 1.2 / wpm;
        double score = 0;
        for (std::size_t i = 1; i + 1 < runs.size(); ++i) {
            const auto& run = runs[i];
            const double n = run.ticks / dot;
            if (run.ticks <= 2 || (!run.on && n > 10)) continue;
            double error = std::min(std::abs(n - 1), std::abs(n - 3));
            if (!run.on) error = std::min(error, std::abs(n - 7));
            score += std::min(3.0, error) * (run.on ? 1 : 0.65);
        }
        if (score < bestScore) {
            bestScore = score;
            best = dot;
        }
    }
    return best;
}

constexpr char ttyLetters[33] = "\0E\nA SIU\rDRJNFCKTZLWHYPQOBG\0MXV\0";
constexpr char ttyFigures[33] = "\x00" "3\n- '87\r$4\x07,!:(5\")2#6019?&\0./;\0";
constexpr char navtexFigures[33] = "\x00" "3\n- \x07" "87\r$4',!:(5\")2#6019?&\0./;\0";

constexpr std::array<int, 32> ccir476{{
    0x6A,0x56,0x6C,0x47,0x5C,0x4B,0x4D,0x4E,0x78,0x53,0x55,0x17,0x59,0x1B,0x1D,0x1E,
    0x74,0x63,0x65,0x27,0x69,0x2B,0x2D,0x2E,0x71,0x72,0x35,0x36,0x39,0x3A,0x3C,0x5A
}};

int navtexIndex(int code) {
    const auto found = std::find(ccir476.begin(), ccir476.end(), code);
    return found == ccir476.end() ? -1 : static_cast<int>(found - ccir476.begin());
}

bool navtexIdle(int code) {
    return code == 0x0F || code == 0x33 || code == 0x66 || code == 0x6A;
}

void appendNavtexSymbol(std::string& text, int index, bool& figures) {
    if (index == 27 || index == 31) {
        figures = index == 27;
    } else if (index > 0) {
        const char ch = figures ? navtexFigures[index] : ttyLetters[index];
        if (ch >= ' ' || ch == '\r' || ch == '\n') text += ch;
    } else if (index < 0) {
        text += '*';
    }
}

// Published G3PLX ASCII Varicode assignments, indexed by character.
constexpr std::array<std::string_view, 128> varicode{{
    "1010101011","1011011011","1011101101","1101110111","1011101011","1101011111","1011101111","1011111101",
    "1011111111","11101111","11101","1101101111","1011011101","11111","1101110101","1110101011",
    "1011110111","1011110101","1110101101","1110101111","1101011011","1101101011","1101101101","1101010111",
    "1101111011","1101111101","1110110111","1101010101","1101011101","1110111011","1011111011","1101111111",
    "1","111111111","101011111","111110101","111011011","1011010101","1010111011","101111111",
    "11111011","11110111","101101111","111011111","1110101","110101","1010111","110101111",
    "10110111","10111101","11101101","11111111","101110111","101011011","101101011","110101101",
    "110101011","110110111","11110101","110111101","111101101","1010101","111010111","1010101111",
    "1010111101","1111101","11101011","10101101","10110101","1110111","11011011","11111101",
    "101010101","1111111","111111101","101111101","11010111","10111011","11011101","10101011",
    "11010101","111011101","10101111","1101111","1101101","101010111","110110101","101011101",
    "101110101","101111011","1010101101","111110111","111101111","111111011","1010111111","101101101",
    "1011011111","1011","1011111","101111","101101","11","111101","1011011",
    "101011","1101","111101011","10111111","11011","111011","1111","111",
    "111111","110111111","10101","10111","101","110111","1111011","1101011",
    "11011111","1011101","111010101","1010110111","110111011","1010110101","1011010111","1110110101"
}};

} // namespace

TextDecode decodeCw(AudioView audio, double toneHz, double wpm, TextRange range) {
    checkAudio(audio);
    if (!std::isfinite(wpm) || wpm < 0 || (wpm != 0 && (wpm < 5 || wpm > 60))) {
        throw std::invalid_argument("CW speed must be 0 (auto) or 5 to 60 WPM");
    }
    if (toneHz != 0) checkTone(toneHz, audio.rate);
    const auto hop = static_cast<std::size_t>(audio.rate / 200);
    if (audio.count < 2 * hop) return {{}, toneHz, wpm};
    if (toneHz == 0) {
        double best = 0;
        const auto size = 8 * hop;
        for (int hz = 300; hz <= 1200; hz += 20) {
#if defined(ARDUINO) && defined(ARDUINO_ARCH_ESP32)
            vTaskDelay(1);
#endif
            double strength = 0;
            const auto c = coefficient(hz, audio.rate);
            for (std::size_t pos = 0; pos + size <= audio.count; pos += size) {
                strength += tonePower(audio.samples + pos, size, c);
            }
            if (strength > best) {
                best = strength;
                toneHz = hz;
            }
        }
        if (toneHz == 0) return {{}, 0, wpm};
    }

    std::vector<double> power;
    const auto c = coefficient(toneHz, audio.rate);
    double coherent = 0, broadband = 0;
    for (std::size_t i = 0; i < audio.count; ++i) broadband += double(audio.samples[i]) * audio.samples[i];
    for (std::size_t pos = 0; pos + 2 * hop <= audio.count; pos += hop) {
        const auto energy = tonePower(audio.samples + pos, 2 * hop, c);
        coherent += energy;
        power.push_back(energy);
    }
    if (coherent <= .025 * 4 * hop * broadband) return {{}, toneHz, wpm};
    auto sorted = power;
    std::sort(sorted.begin(), sorted.end());
    const double floor = sorted[sorted.size() / 8];
    const double peak = sorted[sorted.size() * 9 / 10];
    const double rise = std::max(floor * 4, peak * 0.16);
    const double fall = std::max(floor * 2.5, peak * 0.10);
    std::vector<Run> runs;
    bool on = false;
    for (const double level : power) {
        on = level > (on ? fall : rise);
        if (runs.empty() || runs.back().on != on) runs.push_back({on, 1});
        else ++runs.back().ticks;
    }
    const double ticksPerSecond = static_cast<double>(audio.rate) / hop;
    const double acquiredDot = wpm == 0 ? dotTicks(runs, ticksPerSecond) : ticksPerSecond * 1.2 / wpm;
    std::vector<std::size_t> spacing;
    for (std::size_t i = 1; i + 1 < runs.size(); ++i) {
        if (!runs[i].on && runs[i].ticks >= 2.3 * acquiredDot) spacing.push_back(runs[i].ticks);
    }
    double wordGap = 5 * acquiredDot;
    if (spacing.size() >= 2) {
        const auto characterGap = spacing.begin() + spacing.size() / 4;
        std::nth_element(spacing.begin(), characterGap, spacing.end());
        wordGap = std::max(wordGap, 1.6 * *characterGap);
    }
    double dot = acquiredDot;
    TextDecode result{{}, toneHz, 0, peak > 0 ? 1 - floor / peak : 0};
    std::string symbol;
    const auto flush = [&](std::size_t sample) {
        if (symbol.empty()) return;
        if (range.includes(sample)) {
            const auto found = std::find(morse.begin(), morse.end(), symbol);
            result.text += found == morse.end() ? '?' : morseChars[found - morse.begin()];
        }
        symbol.clear();
    };
    std::size_t sample = 0;
    for (const auto& run : runs) {
        if (run.on && run.ticks >= dot * 0.4) {
            const bool dah = run.ticks >= 2 * dot;
            symbol += dah ? '-' : '.';
            if (wpm == 0) {
                const double measuredDot = run.ticks / (dah ? 3.0 : 1.0);
                if (std::abs(measuredDot - dot) < .35 * dot)
                    dot = std::clamp(dot + .12 * (measuredDot - dot), .82 * acquiredDot, 1.18 * acquiredDot);
            }
        } else if (!run.on && run.ticks >= 2.2 * dot) {
            const bool afterSymbol = !symbol.empty();
            flush(sample + static_cast<std::size_t>(2.2 * dot * hop));
            if (afterSymbol && run.ticks >= wordGap && range.includes(sample + static_cast<std::size_t>(wordGap * hop)) &&
                (!result.text.empty() ? result.text.back() != ' ' : range.begin != 0)) result.text += ' ';
        }
        sample += run.ticks * hop;
    }
    flush(audio.count);
    if (range.end > audio.count && !result.text.empty() && result.text.back() == ' ') result.text.pop_back();
    result.speed = ticksPerSecond * 1.2 / dot;
    return result;
}

static void checkRtty(int rate, double markHz, double spaceHz, double baud, double afcHz) {
    checkTone(markHz, rate);
    checkTone(spaceHz, rate);
    if (!std::isfinite(baud) || baud < 30 || baud > 150 || !std::isfinite(afcHz) || afcHz < 0 || afcHz > 100 ||
        std::abs(markHz - spaceHz) < 70) throw std::invalid_argument("invalid RTTY baud, shift or AFC range");
}

static double rttyOffset(AudioView audio, double markHz, double spaceHz, double afcHz,
                         std::size_t width, double previous, bool yield) {
    double offset = previous, best = 0;
    (void)yield;
    if (afcHz > 0) {
        // Search both tone energies on moderately spaced windows once per recording.
        for (double delta = -afcHz; delta <= afcHz; delta += 5) {
#if defined(ARDUINO) && defined(ARDUINO_ARCH_ESP32)
            if (yield) vTaskDelay(1);
#endif
            if (std::min(markHz, spaceHz) + delta < 100 || std::max(markHz, spaceHz) + delta > audio.rate / 2.0 - 100) continue;
            const auto mark = coefficient(markHz + delta, audio.rate);
            const auto space = coefficient(spaceHz + delta, audio.rate);
            double em = 0, es = 0;
            for (std::size_t pos = 0; pos + width <= audio.count; pos += width) {
                const double m = tonePower(audio.samples + pos, width, mark);
                const double s = tonePower(audio.samples + pos, width, space);
                em += std::max(0.0, m - s);
                es += std::max(0.0, s - m);
            }
            const double score = em * es / (yield ? 1 : 1 + .0025 * std::abs(delta - previous));
            if (score > best) {
                best = score;
                offset = delta;
            }
        }
    }
    return offset;
}

TextDecode decodeRtty(AudioView audio, double markHz, double spaceHz, double baud, double afcHz,
                      TextRange range, bool* inFigures) {
    checkAudio(audio);
    checkRtty(audio.rate, markHz, spaceHz, baud, afcHz);
    const double bitSamples = audio.rate / baud;
    const auto width = static_cast<std::size_t>(bitSamples * 0.8);
    const auto hop = static_cast<std::size_t>(bitSamples / 16);
    TextDecode result{{}, markHz, baud};
    if (audio.count < bitSamples * 7) return result;

    const double offset = rttyOffset(audio, markHz, spaceHz, afcHz, width, 0, true);
    result.toneHz += offset;
    const auto mark = coefficient(markHz + offset, audio.rate);
    const auto space = coefficient(spaceHz + offset, audio.rate);
    std::vector<double> discriminator;
    double peak = 0;
    for (std::size_t pos = 0; pos + width <= audio.count; pos += hop) {
#if defined(ARDUINO) && defined(ARDUINO_ARCH_ESP32)
        if ((pos / hop) % 512 == 0) vTaskDelay(1);
#endif
        const double value = tonePower(audio.samples + pos, width, mark) -
                             tonePower(audio.samples + pos, width, space);
        peak = std::max(peak, std::abs(value));
        discriminator.push_back(value);
    }
    const auto bit = [&](std::size_t tick) {
        const auto value = discriminator[tick];
        return std::abs(value) <= peak * 0.025 ? -1 : (value > 0 ? 1 : 0);
    };
    const double ticks = bitSamples / hop;
    bool figures = inFigures && *inFigures;
    for (std::size_t edge = 1; edge + std::ceil(6.6 * ticks) < discriminator.size(); ++edge) {
        if (discriminator[edge - 1] <= 0 || discriminator[edge] > 0) continue;
        const auto at = [&](double position) { return bit(edge + static_cast<std::size_t>(std::lround(position * ticks))); };
        if (at(0.5) != 0 || at(6.5) != 1) continue;
        unsigned value = 0;
        bool complete = true;
        for (int i = 0; i < 5; ++i) {
            const int symbol = at(1.5 + i);
            if (symbol < 0) { complete = false; break; }
            value |= static_cast<unsigned>(symbol) << i;
        }
        if (!complete) continue;
        const auto end = edge * hop + static_cast<std::size_t>(6.5 * bitSamples);
        if (range.includes(end)) {
            if (value == 27 || value == 31) figures = value == 27;
            else {
                const char ch = figures ? ttyFigures[value] : ttyLetters[value];
                if (ch >= ' ' || ch == '\r' || ch == '\n') result.text += ch;
            }
        }
        edge += static_cast<std::size_t>(6.6 * ticks);
    }
    if (inFigures) *inFigures = figures;
    return result;
}

struct RttyStream::Impl {
    int rate;
    double markHz, spaceHz, baud, afcHz;
    std::size_t width, hop, block;
    std::vector<std::int16_t> pcm;
    std::array<float, 128> soft{};
    std::uint64_t ticks = 0, edge = 0, lockedUntil = 0;
    double ticksPerBit, offset = 0;
    double confidenceSum = 0;
    std::size_t confidenceCount = 0;
    bool figures = false, tracking = false;

    Impl(int sampleRate, double mark, double space, double speed, double afc)
        : rate(sampleRate), markHz(mark), spaceHz(space), baud(speed), afcHz(afc),
          width(static_cast<std::size_t>(rate / baud * .8)),
          hop(static_cast<std::size_t>(rate / baud / 8)),
          block((rate / 4 / hop) * hop), ticksPerBit(rate / baud / hop) {
        pcm.reserve(block + width - hop);
    }

    float at(std::uint64_t position) const { return soft[position % soft.size()]; }

    float vote(double fromEdge) const {
        const auto center = static_cast<std::uint64_t>(std::llround(edge + fromEdge * ticksPerBit));
        return (at(center - 1) + 2 * at(center) + at(center + 1)) * .25f;
    }

    void sample(float likelihood, std::string& text) {
        constexpr float threshold = .035f;
        const auto tick = ticks++;
        soft[tick % soft.size()] = likelihood;
        if (!tracking && tick >= lockedUntil && tick >= 4 && likelihood < 0 && at(tick - 1) >= 0 &&
            (at(tick - 2) > threshold || at(tick - 3) > threshold || at(tick - 4) > threshold)) {
            edge = tick;
            tracking = true;
        }
        if (!tracking || tick < edge + static_cast<std::uint64_t>(std::llround(6.5 * ticksPerBit)) + 1) return;
        tracking = false;
        const auto start = vote(.5);
        const auto stop = vote(6.5);
        if (start >= -threshold || stop <= threshold) return;
        auto confidence = std::min(-start, stop);
        unsigned value = 0;
        for (int bit = 0; bit < 5; ++bit) {
            const auto symbol = vote(1.5 + bit);
            if (std::abs(symbol) <= threshold) return;
            confidence = std::min(confidence, std::abs(symbol));
            if (symbol > 0) value |= 1U << bit;
        }
        lockedUntil = tick + 1;
        if (value == 27 || value == 31) figures = value == 27;
        else {
            const char ch = figures ? ttyFigures[value] : ttyLetters[value];
            if (ch >= ' ' || ch == '\r' || ch == '\n') {
                text += ch;
                confidenceSum += confidence;
                ++confidenceCount;
            }
        }
    }

    void analyze(std::string& text) {
        if (pcm.size() < width) return;
        if (pcm.size() >= 5 * width) {
            const auto estimated = rttyOffset({pcm.data(), pcm.size(), rate}, markHz, spaceHz, afcHz, width, offset, false);
            offset += .25 * (estimated - offset);
        }
        const auto mark = coefficient(markHz + offset, rate);
        const auto space = coefficient(spaceHz + offset, rate);
        std::size_t pos = 0;
        for (; pos + width <= pcm.size(); pos += hop) {
            const auto* input = pcm.data() + pos;
            const auto m = tonePower(input, width, mark);
            const auto s = tonePower(input, width, space);
            DspReal total = 0;
            for (std::size_t i = 0; i < width; ++i) total += DspReal(input[i]) * input[i];
            const auto likelihood = m + s > total * width * .02 ? (m - s) / (m + s) : 0;
            sample(likelihood, text);
        }
        pcm.erase(pcm.begin(), pcm.begin() + pos);
    }

    void describe(TextDecode& result) {
        result.toneHz += offset;
        if (confidenceCount) result.quality = confidenceSum / confidenceCount;
        confidenceCount = 0;
        confidenceSum = 0;
    }
};

RttyStream::RttyStream(int rate, double markHz, double spaceHz, double baud, double afcHz) {
    checkAudio({nullptr, 0, rate});
    checkRtty(rate, markHz, spaceHz, baud, afcHz);
    impl_ = std::make_unique<Impl>(rate, markHz, spaceHz, baud, afcHz);
}

RttyStream::~RttyStream() = default;

TextDecode RttyStream::push(AudioView audio) {
    checkAudio(audio);
    auto& decoder = *impl_;
    if (audio.rate != decoder.rate) throw std::invalid_argument("RTTY sample rate changed");
    TextDecode result{{}, decoder.markHz, decoder.baud};
    const auto limit = decoder.block + decoder.width - decoder.hop;
    for (std::size_t pos = 0; pos < audio.count;) {
        const auto count = std::min(audio.count - pos, limit - decoder.pcm.size());
        decoder.pcm.insert(decoder.pcm.end(), audio.samples + pos, audio.samples + pos + count);
        pos += count;
        if (decoder.pcm.size() == limit) decoder.analyze(result.text);
    }
    decoder.describe(result);
    return result;
}

TextDecode RttyStream::finish() {
    auto& decoder = *impl_;
    TextDecode result{{}, decoder.markHz, decoder.baud};
    decoder.analyze(result.text);
    decoder.pcm.clear();
    decoder.describe(result);
    return result;
}

void RttyStream::reset() {
    auto& decoder = *impl_;
    decoder.pcm.clear();
    decoder.offset = 0;
    decoder.ticks = decoder.lockedUntil = 0;
    decoder.tracking = decoder.figures = false;
    decoder.confidenceCount = 0;
    decoder.confidenceSum = 0;
}

static double psk250Carrier(AudioView audio, double tone) {
    // Squaring removes the BPSK sign flips, exposing twice the carrier even
    // when the differential demodulator's quarter-symbol-rate range is exceeded.
    constexpr int steps = 33;
    constexpr double spacing = 12.5;
    constexpr double spread = (steps / 2) * spacing;
    constexpr unsigned blocks = 6;
    const auto width = static_cast<std::size_t>(audio.rate / 25);
    if (audio.count < width || std::abs(2 * tone - audio.rate / 2.0) <= spread) return tone;
    std::array<DspReal, steps> coeff{};
    std::array<double, steps> energies{};
    for (int k = 0; k < steps; ++k)
        coeff[k] = coefficient(2 * tone - spread + k * spacing, audio.rate);
    double inputEnergy = 0;
    const auto count = std::min<std::size_t>(blocks, audio.count / width);
    for (std::size_t block = 0; block < count; ++block) {
        const auto start = count == 1 ? 0 : block * (audio.count - width) / (count - 1);
        std::array<DspReal, steps> past{}, older{};
        double mean = 0, power = 0;
        for (std::size_t i = 0; i < width; ++i) {
            const auto sample = DspReal(audio.samples[start + i]) / 32768;
            const auto square = sample * sample;
            mean += square;
            power += square * square;
            for (int k = 0; k < steps; ++k) {
                const auto next = square + coeff[k] * past[k] - older[k];
                older[k] = past[k];
                past[k] = next;
            }
        }
        for (int k = 0; k < steps; ++k)
            energies[k] += past[k] * past[k] + older[k] * older[k] - coeff[k] * past[k] * older[k];
        inputEnergy += power - mean * mean / width;
    }
    const auto best = std::max_element(energies.begin(), energies.end());
    if (best == energies.begin() || best == energies.end() - 1 || *best <= .10 * inputEnergy * width) return tone;
    const auto k = best - energies.begin();
    const auto shape = energies[k - 1] + energies[k + 1] - 2 * *best;
    const auto fraction = shape < 0 ? .5 * (energies[k - 1] - energies[k + 1]) / shape : 0;
    return tone + .5 * (spacing * (k + fraction) - spread);
}

TextDecode decodePsk(AudioView audio, double toneHz, double baud, TextRange range) {
    checkAudio(audio);
    checkTone(toneHz, audio.rate);
    if (baud != 31.25 && baud != 62.5 && baud != 125 && baud != 250)
        throw std::invalid_argument("invalid BPSK symbol rate");
    if (baud == 250) toneHz = psk250Carrier(audio, toneHz);
    const double symbolSamples = audio.rate / baud;
    const int phases = baud == 250 ? 8 : 16;
    const double slice = symbolSamples / phases;
    TextDecode result{{}, toneHz, baud};
    if (audio.count < 4 * symbolSamples) return result;

    using Iq = std::complex<DspReal>;
    std::vector<Iq> integral;
    integral.reserve(static_cast<std::size_t>(audio.count / slice) + 2);
    integral.emplace_back();
    const Iq rotation = std::polar(DspReal{1}, static_cast<DspReal>(-tau * toneHz / audio.rate));
    Iq mixer{1, 0}, sum{};
    for (std::size_t block = 1, pos = 0;; ++block) {
        const auto end = static_cast<std::size_t>(std::lround(block * slice));
        if (end > audio.count) break;
        for (; pos < end; ++pos) {
            sum += mixer * static_cast<DspReal>(audio.samples[pos]);
            mixer *= rotation;
        }
        integral.push_back(sum);
    }

    std::size_t phase = 0;
    Iq bestCorrelation{};
    double bestEye = 0, eyeEnergy = 0;
    for (std::size_t start = 0; start < phases; ++start) {
        Iq total{}, prev{};
        double energy = 0;
        for (auto k = start; k + phases < integral.size(); k += phases) {
            const Iq current = integral[k + phases] - integral[k];
            const Iq product = current * std::conj(prev);
            const auto weight = std::abs(product);
            if (weight > 0) total += product * product / weight;
            energy += weight;
            prev = current;
        }
        if (std::abs(total) > bestEye) {
            phase = start;
            bestCorrelation = total;
            bestEye = std::abs(total);
            eyeEnergy = energy;
        }
    }
    if (bestEye == 0 || (integral.size() > 32 * phases && bestEye < .36 * eyeEnergy)) return result;
    result.quality = bestEye / eyeEnergy;
    const auto phaseError = std::arg(bestCorrelation) / 2;
    result.toneHz += phaseError * baud / tau;
    DspReal peak = 0;
    for (auto k = phase; k + phases < integral.size(); k += phases) {
        peak = std::max(peak, std::abs(integral[k + phases] - integral[k]));
    }
    Iq prev{};
    std::string code;
    int zeros = 0;
    bool synced = false;
    DspReal trackedPhase = phaseError;
    Iq correct = std::polar(DspReal{1}, -trackedPhase);
    for (auto k = phase; k + phases < integral.size(); k += phases) {
        const Iq current = integral[k + phases] - integral[k];
        const Iq diff = correct * current * std::conj(prev);
        const bool present = std::min(std::abs(current), std::abs(prev)) >= peak * 0.12;
        prev = current;
        const auto magnitude = std::abs(diff);
        if (!present || magnitude == 0 || std::abs(diff.real()) < .40 * magnitude) {
            code.clear(); zeros = 0; synced = false;
            continue;
        }
        // The data polarity is irrelevant to the residual phase error.
        const DspReal error = (diff.real() > 0 ? diff.imag() : -diff.imag()) / magnitude;
        trackedPhase = std::clamp(trackedPhase + DspReal(.06) * error,
                                  DspReal(phaseError - .40), DspReal(phaseError + .40));
        correct = std::polar(DspReal{1}, -trackedPhase);
        if (diff.real() < 0) {
            if (++zeros == 2) {
                if (synced && !code.empty() && range.includes(static_cast<std::size_t>(std::lround((k + phases) * slice)))) {
                    const auto found = std::find(varicode.begin(), varicode.end(), code);
                    const auto ch = found - varicode.begin();
                    if ((ch >= 32 && ch <= 126) || ch == 10 || ch == 13 || ch == 9) result.text += static_cast<char>(ch);
                }
                synced = true;
                code.clear();
            }
        } else {
            if (synced && zeros == 1) code += '0';
            if (synced) code += '1';
            zeros = 0;
            if (code.size() > 10) { code.clear(); synced = false; }
        }
    }
    return result;
}

static TextDecode analyzeNavtex(AudioView audio, double markHz, double spaceHz, TextRange range, bool* inFigures) {
    checkAudio(audio);
    checkTone(markHz, audio.rate);
    checkTone(spaceHz, audio.rate);
    if (std::abs(markHz - spaceHz) < 70) throw std::invalid_argument("invalid NAVTEX shift");
    constexpr int phases = 16;
    constexpr int distance = 5;
    constexpr double baud = 100;
    const double bitSamples = audio.rate / baud;
    const std::size_t width = static_cast<std::size_t>(bitSamples * 0.88);
    const auto mark = coefficient(markHz, audio.rate);
    const auto space = coefficient(spaceHz, audio.rate);
    TextDecode result{{}, markHz, baud};
    double best = 0;
    const bool initialFigures = inFigures && *inFigures;
    bool bestFigures = initialFigures;
    std::vector<std::int8_t> soft;
    soft.reserve(audio.count / bitSamples + 1);
    std::vector<int> codes;
    codes.reserve(soft.capacity() / 7);
    constexpr int bitThreshold = 15;
    for (int phase = 0; phase < phases; ++phase) {
        soft.clear();
        double quality = 0;
        for (std::size_t n = 0;; ++n) {
            const auto start = static_cast<std::size_t>(std::lround((n + static_cast<double>(phase) / phases) * bitSamples));
            if (start + width > audio.count) break;
            const double m = tonePower(audio.samples + start, width, mark);
            const double s = tonePower(audio.samples + start, width, space);
            const double metric = (m - s) / (m + s + 1);
            quality += std::abs(metric);
            soft.push_back(std::lround(127 * metric));
        }
        if (soft.empty()) continue;
        quality /= soft.size();
        for (std::size_t alignment = 0; alignment < 7; ++alignment) {
            codes.clear();
            for (std::size_t k = alignment; k + 7 <= soft.size(); k += 7) {
                int code = 0;
                bool valid = true;
                for (int b = 0; b < 7; ++b) {
                    if (std::abs(soft[k + b]) <= bitThreshold) { valid = false; break; }
                    if (soft[k + b] > 0) code |= 1 << b;
                }
                codes.push_back(valid ? code : -1);
            }
            for (std::size_t parity = 0; parity < 2; ++parity) {
                std::string text, selected;
                bool figures = false, selectedFigures = initialFigures;
                unsigned repeats = 0, corrected = 0, conflicts = 0;
                for (std::size_t k = parity; k < codes.size(); k += 2) {
                    const int dx = codes[k];
                    const int rx = k < distance ? -1 : codes[k - distance];
                    const int primary = navtexIndex(dx), copy = navtexIndex(rx);
                    if (primary >= 0 && dx == rx && !navtexIdle(dx)) ++repeats;
                    if (navtexIdle(dx)) continue;
                    int idx = primary >= 0 ? primary : copy;
                    if (k >= distance && !navtexIdle(rx) && (dx != rx || primary < 0)) {
                        const auto later = alignment + 7 * k;
                        const auto earlier = later - 7 * distance;
                        if (primary >= 0 && copy >= 0) {
                            int margin = 0;
                            for (int b = 0; b < 7; ++b) {
                                if (((dx ^ rx) & (1 << b)) != 0)
                                    margin += std::abs(soft[later + b]) - std::abs(soft[earlier + b]);
                            }
                            idx = margin >= 48 ? primary : margin <= -48 ? copy : -1;
                            ++conflicts;
                        } else if (idx < 0) {
                            int combined = 0, strong = 0, evidenceLater = 0, evidenceEarlier = 0;
                            for (int b = 0; b < 7; ++b) {
                                const int a = soft[later + b], c = soft[earlier + b];
                                evidenceLater += std::abs(a) > bitThreshold && a * (a + c) > 0;
                                evidenceEarlier += std::abs(c) > bitThreshold && c * (a + c) > 0;
                                if (std::abs(a + c) <= 2 * bitThreshold) continue;
                                if (a + c > 0) combined |= 1 << b;
                                ++strong;
                            }
                            if (strong == 7 && evidenceLater >= 5 && evidenceEarlier >= 5) idx = navtexIndex(combined);
                        }
                        if (primary < 0 && idx > 0) ++corrected;
                    }
                    appendNavtexSymbol(text, idx, figures);
                    if (inFigures) {
                        // Own a symbol by its center, independently of timing phase.
                        const auto centerBit = alignment + 7 * k + 3.5 + static_cast<double>(phase) / phases;
                        if (range.includes(static_cast<std::size_t>(centerBit * bitSamples))) {
                            appendNavtexSymbol(selected, idx, selectedFigures);
                        }
                    }
                }
                const auto header = text.find("ZCZC ");
                const bool framed = header != std::string::npos;
                if (repeats < (inFigures ? 3u : 1u) && !framed) continue;
                const double score = (framed ? 100000 : 0) + repeats * 20 + corrected + quality - conflicts * 0.25;
                if (score <= best) continue;
                best = score;
                result.quality = quality;
                if (inFigures) {
                    bestFigures = selectedFigures;
                    result.text = std::move(selected);
                } else {
                    if (framed) text.erase(0, header);
                    else while (!text.empty() && text.front() == '*') text.erase(0, 1);
                    if (const auto end = text.rfind("NNNN"); end != std::string::npos) text.resize(end + 4);
                    result.text = std::move(text);
                }
            }
        }
        // On the receiver, let capture and the idle task run between timing hypotheses.
#if defined(ARDUINO) && defined(ARDUINO_ARCH_ESP32)
        vTaskDelay(1);
#endif
    }
    if (inFigures) *inFigures = bestFigures;
    return result;
}

TextDecode decodeNavtex(AudioView audio, double markHz, double spaceHz) {
    return analyzeNavtex(audio, markHz, spaceHz, {}, nullptr);
}

TextDecode decodeNavtexBlock(AudioView audio, double markHz, double spaceHz, TextRange range, bool& inFigures) {
    return analyzeNavtex(audio, markHz, spaceHz, range, &inFigures);
}

DtmfDecoder::DtmfDecoder(int rate) : rate_(rate) {
    checkAudio({nullptr, 0, rate});
    constexpr std::array<double, 8> tones{{697, 770, 852, 941, 1209, 1336, 1477, 1633}};
    window_.resize(2 * (rate / 100));
    for (std::size_t i = 0; i < tones.size(); ++i) {
        coefficients_[i] = coefficient(tones[i], rate);
        harmonics_[i] = coefficient(2 * tones[i], rate);
    }
}

char DtmfDecoder::detect(double& quality) const {
    constexpr std::string_view keys = "123A456B789C*0#D";
    std::array<double, 8> energies{};
    for (std::size_t k = 0; k < energies.size(); ++k)
        energies[k] = tonePower(window_.data(), window_.size(), coefficients_[k]);
    const auto row = std::max_element(energies.begin(), energies.begin() + 4);
    const auto col = std::max_element(energies.begin() + 4, energies.end());
    const double low = *row, high = *col;
    const auto rowIndex = row - energies.begin();
    const auto colIndex = col - energies.begin();
    *row = *col = 0;
    double inputPower = 0;
    for (const double sample : window_) inputPower += sample * sample;
    const bool valid = std::min(low, high) > 0 && low < 6.3 * high && high < 6.3 * low &&
        low > 4 * *std::max_element(energies.begin(), energies.begin() + 4) &&
        high > 4 * *std::max_element(energies.begin() + 4, energies.end()) &&
        2 * (low + high) > 0.72 * inputPower * window_.size();
    if (!valid) return 0;
    const double lowHarmonic = tonePower(window_.data(), window_.size(), harmonics_[rowIndex]);
    const double highHarmonic = tonePower(window_.data(), window_.size(), harmonics_[colIndex]);
    if (lowHarmonic > .28 * low || highHarmonic > .28 * high) return 0;
    quality = std::min(1.0, 2 * (low + high) / (inputPower * window_.size()));
    return keys[rowIndex * 4 + colIndex - 4];
}

void DtmfDecoder::reset() {
    filled_ = stable_ = quiet_ = 0;
    previous_ = emitted_ = 0;
    quality_ = std::numeric_limits<double>::quiet_NaN();
}

std::string DtmfDecoder::push(AudioView audio) {
    checkAudio(audio);
    if (audio.rate != rate_) throw std::invalid_argument("DTMF sample rate changed");
    std::string result;
    quality_ = std::numeric_limits<double>::quiet_NaN();
    const auto half = window_.size() / 2;
    for (std::size_t i = 0; i < audio.count;) {
        const auto count = std::min(audio.count - i, window_.size() - filled_);
        std::copy_n(audio.samples + i, count, window_.begin() + filled_);
        i += count;
        filled_ += count;
        if (filled_ != window_.size()) continue;
        double quality = 0;
        const char candidate = detect(quality);
        std::copy(window_.begin() + half, window_.end(), window_.begin());
        filled_ = half;
        if (!candidate) {
            previous_ = 0;
            stable_ = 0;
            if (quiet_ < 2 && ++quiet_ == 2) emitted_ = 0;
            continue;
        }
        quiet_ = 0;
        stable_ = candidate == previous_ ? std::min(stable_ + 1, 3U) : 1;
        previous_ = candidate;
        if (stable_ >= 3 && !emitted_) {
            result += candidate;
            emitted_ = candidate;
            quality_ = quality;
        }
    }
    return result;
}

std::string decodeDtmf(AudioView audio) {
    return DtmfDecoder(audio.rate).push(audio);
}

} // namespace ats
