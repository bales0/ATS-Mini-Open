#include "text_decoder.h"
#include "../../third_party/ft8_lib/fft/kiss_fftr.h"

#include <algorithm>
#include <array>
#include <bitset>
#include <cmath>
#include <complex>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>
#if defined(ARDUINO) && defined(ARDUINO_ARCH_ESP32)
#include <esp_heap_caps.h>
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
        for (int hz = CwMinTone; hz <= CwMaxTone; hz += 20) {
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

struct CwStream::Impl {
    static constexpr unsigned fftSize = 512;
    struct Edge { std::uint64_t at; bool on; bool uncertain = false; };

    struct Text {
        float dot = 0, charGap = 0;
        std::array<char, 7> symbol{};
        unsigned symbols = 0;
        bool uncertain = false, receiving = false, haveOutput = false, haveGap = false, speedKnown = false;
        bool newWord = false;
        bool emitted = false;
        std::uint64_t rise = 0, fall = 0, begin = 0;
    };

    struct Tone {
        Text text{};
        bool locked = false;
        std::array<Edge, 20> edges{};
        unsigned count = 0, validMarks = 0, pending = 0, spectralHits = 0;
        std::uint32_t keyHistory = 0;
        unsigned historyFrames = 0;
        std::uint64_t seen = 0, pendingAt = 0, markedAt = 0, lastMark = 0;
        float anchor = 0, hz = 0, peak = 0, floor = 0, quality = 0, markCoherence = 0;
        float lowLimit = CwMinTone, highLimit = CwMaxTone;
        int companionBin = 0;
        unsigned pairFrames = 0;
        std::uint32_t pairActivity = 0;
        float pairPeak = 0, pairA = 0, pairB = 0, pairAA = 0, pairBB = 0, pairAB = 0;
        std::complex<float> phase{1, 0}, rotation{1, 0}, sum{}, filtered{}, narrow{}, previous{};
        bool on = false;

        void frequency(float value, int rate) {
            hz = value;
            rotation = std::polar(1.0f, float(-tau * hz / rate));
        }

        void mix(float value) {
            sum += phase * value;
            phase *= rotation;
        }

        bool frame(unsigned samples, std::uint64_t end, float alpha, float broad, bool afc, int rate) {
            const auto iq = sum / float(samples);
            sum = {};
            phase /= std::abs(phase);
            filtered += alpha * (iq - filtered);
            narrow += std::max(alpha, .44f) * (filtered - narrow);
            const float level = std::norm(narrow);
            peak = std::max(level, peak * (on ? .998f : .985f));
            const float threshold = std::max({2e-8f, floor * (on ? 4.0f : 7.0f),
                                              peak * (on ? .20f : .28f)});
            const bool detected = level > threshold;
            if (on && detected) markCoherence = std::max(markCoherence, 2 * level / std::max(broad, 1e-10f));
            keyHistory = (keyHistory << 1) | unsigned(detected);
            historyFrames = std::min(historyFrames + 1, 32u);
            if (!detected && !on) floor += .06f * (level - floor);
            quality = std::clamp(1.0f - threshold / std::max(peak, threshold), 0.0f, 1.0f);
            // Correct only during an established mark and keep the original candidate as an anchor.
            if (afc && on && detected && end > markedAt + 3 * samples &&
                std::norm(previous) > threshold && level > 2 * threshold) {
                const float error = std::arg(narrow * std::conj(previous)) * rate / float(tau * samples);
                if (std::abs(error) < 38) {
                    frequency(std::clamp(hz + std::clamp(.17f * error, -1.5f, 1.5f),
                                         std::max(lowLimit, anchor - 38), std::min(highLimit, anchor + 38)), rate);
                }
            }
            previous = narrow;
            if (detected == on) {
                pending = 0;
                return false;
            }
            if (!pending++) {
                pendingAt = end > samples ? end - samples : 0;
                return false;
            }
            pending = 0;
            on = detected;
            if (on) {
                markedAt = pendingAt;
                markCoherence = 2 * level / std::max(broad, 1e-10f);
            }
            else {
                const auto length = pendingAt - markedAt;
                if (length >= unsigned(rate * .013f) && length <= unsigned(rate * .86f)) {
                    if (markCoherence >= .085f) {
                        ++validMarks;
                        lastMark = pendingAt;
                    }
                } else if (length > unsigned(rate * .86f)) {
                    validMarks = 0;
                    count = 0;
                }
            }
            if (count == edges.size()) {
                std::move(edges.begin() + 1, edges.end(), edges.begin());
                --count;
            }
            edges[count++] = {pendingAt, on};
            return true;
        }
    };

    const int rate;
    const unsigned hop;
    const float manualTone, manualWpm;
    float upperTone;
    const bool multiple;
    std::array<float, fftSize> ring{}, window{}, taper{};
    std::array<kiss_fft_cpx, fftSize / 2 + 1> bins{};
    std::array<float, fftSize / 2 + 1> powers{}, background{};
    std::array<Tone, channels> tones{};
    std::unique_ptr<kiss_fftr_state, decltype(&std::free)> fft{nullptr, &std::free};
    std::size_t fftBytes = 0;
    std::uint64_t origin = 0, position = 0;
    int selected = -1;
    unsigned filled = 0;
    float dc = 0, blockPower = 0;
    bool carryWord = false;
    bool directKeying = false, haveKeyUp = false;
    float markConfidence = 0;

    Impl(int fs, float toneHz, float wpm, bool multi, float upper)
        : rate(fs), hop(fs / 200), manualTone(toneHz), manualWpm(wpm), upperTone(upper), multiple(multi && !toneHz) {
        if (!manualTone) {
            kiss_fftr_alloc(fftSize, 0, nullptr, &fftBytes);
            fft.reset(kiss_fftr_alloc(fftSize, 0, nullptr, nullptr));
            if (!fft) throw std::bad_alloc();
            for (unsigned i = 0; i < fftSize; ++i)
                taper[i] = .5f - .5f * std::cos(float(tau / fftSize) * i);
        }
        reset(0);
    }

    float defaultDot() const { return rate * 1.2f / (manualWpm ? manualWpm : 20.0f); }
    float filterAlpha(const Tone& tone) const {
        const float dot = tone.text.dot;
        const float filterDot = tone.locked || manualWpm ? dot : std::min(dot, .038f * rate);
        return std::clamp(float(hop) / (.21f * filterDot), .27f, .93f);
    }

    void resetTone(Tone& tone, float hz) {
        tone = {};
        tone.text.dot = defaultDot();
        tone.text.speedKnown = manualWpm != 0;
        tone.anchor = hz;
        if (upperTone && (hz < CwMinTone || hz > CwMaxTone || upperTone < CwMaxTone)) {
            tone.lowLimit = CwAcquisition::minTone;
            tone.highLimit = upperTone;
        }
        tone.frequency(hz, rate);
    }

    void reset(std::uint64_t start) {
        origin = start;
        position = 0;
        filled = 0;
        dc = 0;
        blockPower = 0;
        selected = -1;
        carryWord = false;
        directKeying = false;
        tones = {};
        if (manualTone) resetTone(tones[0], manualTone);
    }

    void observePair(Tone& tone, int low, int high, float binHz) {
        const int center = std::clamp(int(std::lround(tone.anchor / binHz)), low, high);
        const auto energy = [&](int bin) { return bins[bin].r * bins[bin].r + bins[bin].i * bins[bin].i; };
        const float a = energy(center);
        if (!tone.companionBin) {
            float peak = a * .32f;
            for (int i = low; i <= high; ++i) {
                const float distance = std::abs(i - center) * binHz;
                if (distance < 60 || distance > 500) continue;
                const float b = energy(i);
                if (b > peak && b >= energy(i - 1) && b >= energy(i + 1)) {
                    tone.companionBin = i;
                    peak = b;
                }
            }
        }
        if (!tone.companionBin) return;
        const float b = energy(tone.companionBin);
        tone.pairPeak = std::max(a + b, .96f * tone.pairPeak);
        tone.pairActivity = (tone.pairActivity << 1) | unsigned(a + b > .24f * tone.pairPeak);
        tone.pairA = .91f * tone.pairA + .09f * a;
        tone.pairB = .91f * tone.pairB + .09f * b;
        tone.pairAA = .91f * tone.pairAA + .09f * a * a;
        tone.pairBB = .91f * tone.pairBB + .09f * b * b;
        tone.pairAB = .91f * tone.pairAB + .09f * a * b;
        tone.pairFrames = std::min(tone.pairFrames + 1, 32u);
    }

    static bool alternatingPair(const Tone& tone) {
        if (tone.pairFrames < 12 || std::bitset<32>(tone.pairActivity).count() < .80f * tone.pairFrames) return false;
        const float a = tone.pairAA - tone.pairA * tone.pairA;
        const float b = tone.pairBB - tone.pairB * tone.pairB;
        return a > 0 && b > 0 && tone.pairAB - tone.pairA * tone.pairB < -.43f * std::sqrt(a) * std::sqrt(b);
    }

    void search() {
        if (filled < fftSize / 2) return;
        const auto first = position - filled;
        const unsigned missing = fftSize - filled;
        std::fill_n(window.begin(), missing, 0.0f);
        for (unsigned i = missing; i < fftSize; ++i)
            window[i] = ring[(first + i - missing) % fftSize] * taper[i];
        kiss_fftr(fft.get(), window.data(), bins.data());
        const float binHz = float(rate) / fftSize;
        const float minimumHz = upperTone ? CwAcquisition::minTone : CwMinTone;
        const float maximumHz = upperTone ? upperTone : CwMaxTone;
        const int low = std::max(1, int(minimumHz / binHz));
        const int high = std::min<int>(bins.size() - 2, int(std::ceil(maximumHz / binHz)));
        const int baseLow = std::min(high, std::max(low, int(CwMinTone / binHz)));
        const int baseHigh = std::min(high, int(std::ceil(CwMaxTone / binHz)));
        for (int i = low - 1; i <= high + 1; ++i)
            powers[i] = bins[i].r * bins[i].r + bins[i].i * bins[i].i;
        if (upperTone) for (auto& tone : tones)
            if (!tone.locked && tone.anchor && (tone.anchor < CwMinTone || tone.anchor > CwMaxTone))
                observePair(tone, low, high, binHz);
        std::copy(powers.begin() + baseLow, powers.begin() + baseHigh + 1, background.begin());
        auto middle = background.begin() + (baseHigh - baseLow + 1) / 2;
        std::nth_element(background.begin(), middle, background.begin() + baseHigh - baseLow + 1);
        const float minimum = std::max(.00025f, *middle * 13);
        for (int candidate = 0; candidate < 3; ++candidate) {
            int peakBin = 0;
            for (int i = baseLow; i <= baseHigh; ++i)
                if (powers[i] > minimum && powers[i] >= powers[i - 1] && powers[i] >= powers[i + 1] &&
                    (!peakBin || powers[i] > powers[peakBin])) peakBin = i;
            if (!peakBin && upperTone) for (int i = low; i <= high; ++i) {
                if (i >= baseLow && i <= baseHigh) continue;
                if (powers[i] <= minimum || powers[i] < powers[i - 1] || powers[i] < powers[i + 1] ||
                    (peakBin && powers[i] <= powers[peakBin])) continue;
                std::array<float, 16> noise{};
                unsigned count = 0;
                for (int j = std::max(1, i - 9); j <= std::min(int(bins.size()) - 1, i + 9); ++j) {
                    if (std::abs(i - j) < 2) continue;
                    noise[count++] = bins[j].r * bins[j].r + bins[j].i * bins[j].i;
                }
                auto median = noise.begin() + count / 2;
                std::nth_element(noise.begin(), median, noise.begin() + count);
                if (powers[i] > 13 * *median) peakBin = i;
            }
            if (!peakBin) break;
            const float left = std::sqrt(powers[peakBin - 1]);
            const float mid = std::sqrt(powers[peakBin]);
            const float right = std::sqrt(powers[peakBin + 1]);
            const float curve = 2 * mid - left - right;
            const float offset = curve > 0 ? std::clamp(.5f * (right - left) / curve, -.5f, .5f) : 0;
            const bool base = peakBin >= baseLow && peakBin <= baseHigh && maximumHz >= CwMinTone;
            const float hz = std::clamp((peakBin + offset) * binHz, base ? float(CwMinTone) : minimumHz,
                                        base ? std::min(float(CwMaxTone), maximumHz) : maximumHz);
            powers[peakBin] = 0;
            auto tone = std::find_if(tones.begin(), tones.end(), [&](const Tone& t) {
                return t.anchor && std::abs(t.anchor - hz) <= 23.0f;
            });
            if (tone == tones.end()) {
                // A second peak within the same filter can be a keying sideband.
                if (multiple && std::any_of(tones.begin(), tones.end(), [&](const Tone& t) {
                    if (!t.anchor) return false;
                    const bool extended = upperTone && (hz < CwMinTone || hz > CwMaxTone ||
                                                        t.anchor < CwMinTone || t.anchor > CwMaxTone);
                    const float speed = t.text.speedKnown ? 1.2f * rate / t.text.dot : 20.f;
                    const float spacing = extended ? std::clamp(speed * 2.6f, 55.f, 145.f) : 70.f;
                    return std::abs(t.anchor - hz) < std::max(spacing, 2.5f * binHz);
                })) continue;
                tone = std::find_if(tones.begin(), tones.end(), [&](const Tone& t) {
                    return !t.anchor || (!t.locked && !t.on && position - t.seen > unsigned(rate));
                });
                if (tone == tones.end()) continue;
                resetTone(*tone, hz);
                // Replay up to one FFT frame so a new candidate keeps its first mark.
                const auto aligned = ((first + hop - 1) / hop) * hop;
                float power = 0;
                for (auto index = aligned; index < position; ++index) {
                    const auto value = ring[index % fftSize];
                    tone->mix(value);
                    power += value * value;
                    if ((index + 1) % hop == 0) {
                        tone->frame(hop, index + 1, filterAlpha(*tone), power / hop, false, rate);
                        power = 0;
                    }
                }
            }
            if (tone->seen != position) {
                tone->seen = position;
                ++tone->spectralHits;
            }
        }
    }

    void acquireSpeed(Tone& tone) {
        if (manualWpm) return;
        float best = std::numeric_limits<float>::max();
        for (unsigned wpm = 5; wpm <= 60; ++wpm) {
            const float unit = 1.2f * rate / wpm;
            float cost = 0;
            for (unsigned i = 1; i < tone.count; ++i) {
                const float ratio = (tone.edges[i].at - tone.edges[i - 1].at) / unit;
                const float error = std::min(std::abs(ratio - 1), std::abs(ratio - 3));
                cost += tone.edges[i].on ? .8f * std::min(error, std::max(0.0f, 3 - ratio)) :
                                          std::min(3.0f, error);
            }
            if (cost < best) {
                best = cost;
                tone.text.dot = unit;
            }
        }
        tone.text.speedKnown = true;
    }

    bool complementaryTone(const Tone& tone) const {
        for (const auto& other : tones) {
            const auto separation = std::abs(tone.anchor - other.anchor);
            const auto frames = std::min(tone.historyFrames, other.historyFrames);
            if (!other.anchor || separation < 45 || separation > 500 || frames < 16) continue;
            const auto mask = UINT32_MAX >> (32 - frames);
            const std::bitset<32> a(tone.keyHistory & mask), b(other.keyHistory & mask);
            // Alternating mark/space FSK has little simultaneous energy and few quiet gaps.
            if (a.count() >= 4 && b.count() >= 4 && (a | b).count() >= (multiple ? .76f : .87f) * frames &&
                (a & b).count() <= (multiple ? .25f : .20f) * frames) return true;
        }
        return false;
    }

    void emit(Tone& tone, Sink sink, void* context, char value, std::uint64_t start, std::uint64_t end, bool doubt) {
        if (!sink) return;
        const auto current = status(tone);
        const auto alpha = filterAlpha(tone);
        const auto beta = std::max(alpha, .44f);
        // The edge already accounts for one hop. Subtract the remaining mixer/low-pass delay.
        const auto delay = directKeying ? 0 : std::uint64_t(std::max(0.0f, hop * (1 / alpha + 1 / beta - 2.5f)));
        sink(context, {origin + start - std::min(start, delay), origin + end - std::min(end, delay),
                       origin + position, current.toneHz, current.wpm,
                       current.quality, value, doubt, false, std::uint8_t(&tone - tones.data()), !tone.text.emitted,
                       std::uint8_t(directKeying && value != ' ' ? tone.text.symbols : 0)});
        tone.text.emitted = true;
    }

    void finishCharacter(Tone& tone, std::uint64_t now, Sink sink, void* context) {
        auto& text = tone.text;
        if (!text.symbols || now - text.fall < 2.12f * text.dot) return;
        const std::string_view code(text.symbol.data(), std::min<unsigned>(text.symbols, text.symbol.size()));
        const auto found = std::find(morse.begin(), morse.end(), code);
        const bool unknown = text.symbols > text.symbol.size() || found == morse.end();
        if (text.newWord) {
            emit(tone, sink, context, ' ', text.begin, text.begin, false);
            text.newWord = false;
        }
        emit(tone, sink, context, unknown ? '?' : morseChars[found - morse.begin()], text.begin, text.fall, text.uncertain || unknown);
        text.symbols = 0;
        text.uncertain = false;
        text.haveOutput = text.haveGap = true;
    }

    void edge(Tone& tone, Edge event, Sink sink, void* context) {
        auto& text = tone.text;
        if (event.on) {
            finishCharacter(tone, event.at, sink, context);
            if (text.haveOutput && text.haveGap) {
                const auto gap = event.at - text.fall;
                // Farnsworth stretches the character and word gaps independently of the marks.
                // A first long gap supplies only a provisional character-gap estimate.
                if (!text.charGap && gap > 2.1f * text.dot)
                    text.charGap = (gap > 4.7f * text.dot && (gap < 7.6f * text.dot || gap > 13 * text.dot))
                            ? gap * (3.0f / 7.0f) : gap;
                const float word = std::max(4.7f * text.dot, text.charGap * 1.58f);
                if (gap > word)
                    emit(tone, sink, context, ' ', text.fall, event.at, false);
                else if (gap > 2.1f * text.dot)
                    text.charGap = text.charGap ? text.charGap + .18f * (gap - text.charGap) : gap;
                text.haveGap = false;
            }
            text.rise = event.at;
            text.receiving = true;
            return;
        }
        if (!text.receiving) return;
        text.receiving = false;
        const auto length = event.at - text.rise;
        if (length < .47f * text.dot || length > 4.6f * text.dot) {
            if (length > 4.6f * text.dot) text.symbols = 0;
            return;
        }
        const float ratio = length / text.dot;
        const bool dash = ratio >= 1.95f;
        if (!text.symbols) text.begin = text.rise;
        if (text.symbols < text.symbol.size()) text.symbol[text.symbols] = dash ? '-' : '.';
        text.symbols = std::min<unsigned>(text.symbol.size() + 1, text.symbols + 1);
        text.uncertain |= event.uncertain || std::abs(ratio - (dash ? 3 : 1)) > (dash ? .85f : .36f);
        if (!manualWpm && !text.uncertain)
            text.dot = std::clamp(text.dot + .13f * (length / (dash ? 3.0f : 1.0f) - text.dot), rate * .02f, rate * .24f);
        text.fall = event.at;
    }

    void keying(float confidence, Sink sink, void* context) {
        auto& tone = tones[0];
        position += hop;
        const bool detected = confidence > (tone.on ? .30f : .38f);
        if (!haveKeyUp) {
            haveKeyUp = !detected;
            return;
        }
        if (detected) markConfidence = std::max(markConfidence, confidence);
        if (detected == tone.on) {
            if (!detected && tone.pending) markConfidence = 0;
            tone.pending = 0;
        }
        else if (!tone.pending++) tone.pendingAt = position - hop;
        else {
            tone.pending = 0;
            tone.on = detected;
            const Edge change{tone.pendingAt, detected, !detected && markConfidence < .57f};
            if (tone.locked) edge(tone, change, sink, context);
            else {
                if (tone.count == tone.edges.size()) tone.count = tone.validMarks = 0;
                tone.edges[tone.count++] = change;
                if (!detected && tone.count >= 2 && !change.uncertain) {
                    const auto length = change.at - tone.edges[tone.count - 2].at;
                    if (length >= unsigned(rate * .013f) && length <= unsigned(rate * .86f)) ++tone.validMarks;
                    if (tone.validMarks >= (manualWpm ? 1u : 2u)) {
                        acquireSpeed(tone);
                        selected = 0;
                        tone.locked = true;
                        for (unsigned i = 0; i < tone.count; ++i) edge(tone, tone.edges[i], sink, context);
                    }
                }
            }
            if (!detected) markConfidence = 0;
        }
        if (tone.locked && !tone.text.receiving && !tone.pending)
            finishCharacter(tone, position, sink, context);
    }

    void push(AudioView audio, Sink sink, void* context) {
        if (upperTone && manualTone > upperTone) return;
        for (std::size_t i = 0; i < audio.count; ++i) {
            float value = audio.samples[i] * (1.0f / 32768);
            dc += .008f * (value - dc);
            value -= dc;
            blockPower += value * value;
            if (fft && (multiple || selected < 0)) {
                ring[position % fftSize] = value;
                filled = std::min(fftSize, filled + 1);
            }
            for (auto& tone : tones) if (tone.anchor) tone.mix(value);
            if (++position % hop) continue;
            const auto broad = blockPower / hop;
            blockPower = 0;
            for (unsigned j = 0; j < tones.size(); ++j) {
                auto& tone = tones[j];
                if (!tone.anchor) continue;
                const bool changed = tone.frame(hop, position, filterAlpha(tone), broad,
                                                tone.locked && !manualTone, rate);
                if (tone.locked && changed) edge(tone, tone.edges[tone.count - 1], sink, context);
            }
            if (multiple || selected < 0) {
                if (fft && position % (4 * hop) == 0 &&
                    (!multiple || std::any_of(tones.begin(), tones.end(), [](const Tone& tone) { return !tone.locked; })))
                    search();
                for (unsigned j = 0; j < tones.size(); ++j) {
                    auto& tone = tones[j];
                    const bool outside = !manualTone && upperTone && (tone.anchor < CwMinTone || tone.anchor > CwMaxTone);
                    if (!tone.anchor || tone.locked ||
                        (outside && (tone.spectralHits < 15 || alternatingPair(tone))) ||
                        tone.validMarks < (manualTone && manualWpm ? 1u : outside ? 3u : 2u) ||
                        (fft && (tone.spectralHits < 4 || tone.historyFrames < (multiple ? 32u : 20u) || tone.quality < .57f ||
                                 position - tone.seen > unsigned(rate / 4) || complementaryTone(tone))) ||
                        position - tone.lastMark > unsigned(rate / 3)) continue;
                    acquireSpeed(tone);
                    tone.locked = true;
                    if (!multiple) {
                        selected = j;
                        tone.text.newWord = carryWord;
                        carryWord = false;
                    }
                    for (unsigned k = 0; k < tone.count; ++k) edge(tone, tone.edges[k], sink, context);
                    if (!multiple) {
                        for (unsigned k = 0; k < tones.size(); ++k) if (k != j) tones[k] = {};
                        break;
                    }
                }
            }
            for (auto& tone : tones) {
                if (!tone.locked) continue;
                auto& text = tone.text;
                if (!text.receiving && !tone.pending) finishCharacter(tone, position, sink, context);
                const auto quietLimit = text.charGap ? std::max({.55f * rate, 7.8f * text.dot, 2.75f * text.charGap}) : 4.0f * rate;
                if ((!tone.on && position - tone.lastMark > quietLimit) ||
                    position - tone.lastMark > std::max(4.0f * rate, 18 * text.dot)) {
                    if (multiple) tone = {};
                    else {
                        carryWord |= text.haveOutput || text.newWord;
                        selected = -1;
                        filled = 0;
                        tones = {};
                        if (manualTone) resetTone(tones[0], manualTone);
                        break;
                    }
                }
            }
        }
    }

    CwStatus status(const Tone& tone) const {
        if (!tone.anchor || (!tone.locked && !tone.on && !tone.validMarks))
            return {manualTone, manualWpm, 0, CwSync::Searching, false};
        const auto sync = !tone.locked ? CwSync::Acquiring :
                          !tone.on && position - tone.lastMark > 4 * tone.text.dot ? CwSync::Holdover : CwSync::Locked;
        return {tone.hz, tone.text.speedKnown ? 1.2f * rate / tone.text.dot : 0, tone.quality, sync, tone.on};
    }

    CwStatus status() const {
        if (selected >= 0) return status(tones[selected]);
        const Tone* strongest = nullptr;
        for (const auto& tone : tones) {
            if (tone.anchor && (tone.locked || tone.on || tone.validMarks) &&
                (!strongest || (tone.locked != strongest->locked ? tone.locked : tone.validMarks > strongest->validMarks)))
                strongest = &tone;
        }
        return strongest ? status(*strongest) : CwStatus{manualTone, manualWpm, 0, CwSync::Searching, false};
    }
};

CwStream::CwStream(int rate, float toneHz, float wpm, bool multiple, bool extendedManual, float upperTone) {
    checkAudio({nullptr, 0, rate});
    const int low = extendedManual ? CwAcquisition::minTone : CwMinTone;
    const int high = extendedManual ? CwAcquisition::maxTone : CwMaxTone;
    if (!std::isfinite(toneHz) || (toneHz != 0 && (toneHz < low || toneHz > high)) ||
        !std::isfinite(wpm) || (wpm != 0 && (wpm < 5 || wpm > 60)))
        throw std::invalid_argument("invalid CW stream tone or speed");
    if (!std::isfinite(upperTone) || (upperTone != 0 &&
        (upperTone < CwAcquisition::minTone || upperTone > CwAcquisition::maxTone)))
        throw std::invalid_argument("invalid CW upper tone");
    if (upperTone && toneHz > upperTone) toneHz = 0;
    impl_ = std::make_unique<Impl>(rate, toneHz, wpm, multiple, upperTone);
}
CwStream::~CwStream() = default;
void CwStream::reset(std::uint64_t firstSample) { impl_->reset(firstSample); }
void CwStream::setUpperTone(float upperTone) {
    if (upperTone >= CwAcquisition::minTone && upperTone <= CwAcquisition::maxTone) impl_->upperTone = upperTone;
}
void CwStream::startKeying(std::uint64_t firstSample, float toneHz) {
    impl_->reset(firstSample);
    impl_->resetTone(impl_->tones[0], toneHz);
    impl_->directKeying = true;
    impl_->haveKeyUp = false;
    impl_->markConfidence = 0;
}
void CwStream::pushKeying(float confidence, Sink sink, void* context) { impl_->keying(confidence, sink, context); }
void CwStream::push(AudioView audio, Sink sink, void* context) {
    checkAudio(audio);
    if (audio.rate != impl_->rate) throw std::invalid_argument("CW stream sample rate changed");
    impl_->push(audio, sink, context);
}
void CwStream::finish(Sink sink, void* context) {
    for (auto& tone : impl_->tones)
        if (tone.locked && !tone.text.receiving && !tone.pending)
            impl_->finishCharacter(tone, impl_->position, sink, context);
}
CwStatus CwStream::status() const { return impl_->status(); }
CwStatus CwStream::channelStatus(unsigned channel) const {
    return channel < channels ? impl_->status(impl_->tones[channel]) : CwStatus{};
}
std::size_t CwStream::workspaceBytes() const { return sizeof(Impl) + impl_->fftBytes; }

CwRepair::CwRepair(CwRepairWorkspace& workspace, bool manualTone)
    : workspace_(workspace), manualTone_(manualTone) {}

void CwRepair::reset(std::uint32_t epoch, std::uint64_t firstSample, bool manualTone) {
    manualTone_ = manualTone;
    reset(epoch, firstSample);
}

void CwRepair::reset(std::uint32_t epoch, std::uint64_t firstSample) {
    for (unsigned i = 0; i < count_; ++i) if (jobs_[i].repair) ++stats_.cancelled;
    epoch_ = epoch;
    firstSample_ = firstSample;
    count_ = 0;
    active_ = reusable_ = false;
}

void CwRepair::emit(std::uint64_t now, CwStream::Sink sink, void* context) {
    auto event = jobs_[0].event;
    const auto held = now > event.ready ? now - event.ready : 0;
    stats_.peakHoldSamples = std::max(stats_.peakHoldSamples, static_cast<std::uint32_t>(
        std::min<std::uint64_t>(held, std::numeric_limits<std::uint32_t>::max())));
    event.ready = std::max(now, event.ready);
    if (sink) sink(context, event);
    std::move(jobs_.begin() + 1, jobs_.begin() + count_, jobs_.begin());
    --count_;
    active_ = false;
}

void CwRepair::drain(std::uint64_t now, CwStream::Sink sink, void* context) {
    while (count_ && !jobs_[0].repair) emit(now, sink, context);
}

void CwRepair::submit(const CwEvent& event, CwStream::Sink sink, void* context) {
    const int low = manualTone_ ? CwAcquisition::minTone : CwMinTone;
    const int high = manualTone_ ? CwAcquisition::maxTone : CwMaxTone;
    const bool suspect = event.character != ' ' && event.uncertain && event.wpm >= 5 &&
                         event.wpm <= 60 && event.toneHz >= low && event.toneHz <= high;
    if (!pending() && !suspect) {
        if (sink) sink(context, event);
        return;
    }
    if (count_ == jobs_.size()) {
        if (jobs_[0].repair) ++stats_.overloaded;
        emit(event.ready, sink, context);
        drain(event.ready, sink, context);
    }
    const auto waiting = std::count_if(jobs_.begin(), jobs_.begin() + count_, [](const Job& job) {
        return job.repair;
    });
    bool repair = suspect && waiting < 4;
    if (suspect && !repair && event.character == '?') {
        // A missing character has higher priority than replacing an uncertain
        // decoded character. Keep the displaced result in its original order.
        auto candidate = std::find_if(jobs_.begin() + 1, jobs_.begin() + count_, [](const Job& job) {
            return job.repair && job.event.character != '?';
        });
        if (candidate != jobs_.begin() + count_) {
            candidate->repair = false;
            ++stats_.overloaded;
            repair = true;
        }
    }
    if (repair) ++stats_.queued;
    else if (suspect) ++stats_.overloaded;
    jobs_[count_++] = {event, repair};
    drain(event.ready, sink, context);
}

bool CwRepair::failed(PcmRangeStatus result) {
    switch (result) {
        case PcmRangeStatus::Ready:
        case PcmRangeStatus::Pending: return false;
        case PcmRangeStatus::Gap: ++stats_.gaps; break;
        case PcmRangeStatus::Overwritten: ++stats_.overwritten; break;
        case PcmRangeStatus::Cancelled:
        case PcmRangeStatus::StaleEpoch: ++stats_.cancelled; break;
        default: ++stats_.unavailable; break;
    }
    return true;
}

CwRepair::Hypothesis CwRepair::inspect(unsigned freq, bool wide) const {
    const auto& envelope = workspace_.envelope[freq];
    const auto& event = jobs_[0].event;
    const float dot = 240.0f / event.wpm;
    const auto contextBegin = std::max(begin_, event.begin - std::min<std::uint64_t>(event.begin, 600));
    const auto contextEnd = std::min(end_, std::min(event.ready, event.end + 600));
    const int first = std::max(0, int((event.begin - begin_) / CwRepairWorkspace::frameSamples) - 2);
    const int last = std::min<int>(frames_, (event.end - begin_) / CwRepairWorkspace::frameSamples + 3);
    if (last - first < 3) return {};
    // Measure the independent key-up context rather than normalizing the mark alone.
    unsigned floorSum = 0, floorCount = 0;
    unsigned peak = 0;
    for (int i = first; i < last; ++i) peak = std::max(peak, unsigned(envelope[i]));
    for (unsigned i = (contextBegin - begin_) / CwRepairWorkspace::frameSamples;
         i < std::min<std::uint64_t>(frames_, (contextEnd - begin_) / CwRepairWorkspace::frameSamples); ++i) {
        if (int(i) >= first && int(i) < last) continue;
        floorSum += envelope[i];
        ++floorCount;
    }
    if (!floorCount || peak < 24) return {};
    const float floor = float(floorSum) / floorCount;
    if (peak < std::max(32.0f, floor * 3.1f)) return {};
    const auto threshold = std::max(floor * (wide ? 2.15f : 2.55f), peak * (wide ? .35f : .45f));
    const auto smooth = [&](int i) {
        if (i <= 0 || i + 1 >= int(frames_) || dot < 5) return float(envelope[i]);
        return (envelope[i - 1] + envelope[i] * 2 + envelope[i + 1]) * .25f;
    };
    std::array<int, 7> starts{}, stops{};
    unsigned marks = 0;
    for (int i = first; i < last;) {
        if (smooth(i) < threshold) { ++i; continue; }
        const auto start = i;
        while (i < last && smooth(i) >= threshold) ++i;
        if (i - start < .26f * dot) continue;
        if (marks && wide && start - stops[marks - 1] <= .28f * dot) {
            // A short dip may belong to a mark only if the dip itself contains tone evidence.
            float dip = 0;
            for (int j = stops[marks - 1]; j < start; ++j) dip += smooth(j);
            if (dip >= (start - stops[marks - 1]) * std::max(floor * 1.35f, peak * .16f)) {
                stops[marks - 1] = i;
                continue;
            }
        }
        if (marks == starts.size()) return {};
        starts[marks] = start;
        stops[marks++] = i;
    }
    if (!marks || starts[0] - first > .66f * dot + 2 || last - stops[marks - 1] > .75f * dot + 2) return {};
    std::array<char, 7> code{};
    float error = 0;
    for (unsigned i = 0; i < marks; ++i) {
        const auto duration = (stops[i] - starts[i]) / dot;
        const bool dash = duration > 1.95f;
        const auto residual = std::abs(duration - (dash ? 3.0f : 1.0f));
        if (residual > (dash ? .85f : .48f)) return {};
        code[i] = dash ? '-' : '.';
        error += residual / (dash ? 1.5f : 1.0f);
        if (i) {
            const auto gap = (starts[i] - stops[i - 1]) / dot;
            if (gap < .40f || gap > 1.66f) return {};
            error += .6f * std::abs(gap - 1);
        }
    }
    const auto found = std::find(morse.begin(), morse.end(), std::string_view(code.data(), marks));
    if (found == morse.end()) return {};
    const float score = (1 - error / (2 * marks - 1)) * (1 - floor / peak);
    return {morseChars[found - morse.begin()], score};
}

bool CwRepair::expire(std::uint64_t now, CwStream::Sink sink, void* context) {
    bool expired = false;
    while (pending() && now > jobs_[0].event.ready + 3600) {
        expired = true;
        ++stats_.expired;
        emit(now, sink, context);
        drain(now, sink, context);
    }
    return expired;
}

bool CwRepair::work(std::uint64_t now, Reader reader, void* input, CwStream::Sink sink, void* output) {
    if (expire(now, sink, output)) return true;
    if (!pending()) return false;
    auto& event = jobs_[0].event;
    if (!active_) {
        const auto start = std::max(firstSample_, event.begin - std::min<std::uint64_t>(event.begin, 600));
        const auto available = std::min(event.ready, event.end + 600);
        const auto limit = start + CwRepairWorkspace::frameSamples * CwRepairWorkspace::maxFrames;
        if (available < event.end || available <= start || event.end > limit) {
            ++stats_.unavailable;
            emit(now, sink, output);
            drain(now, sink, output);
            return true;
        }
        active_ = true;
        ++stats_.attempts;
        variant_ = 0;
        hypotheses_ = {};
        const unsigned width = event.wpm < 32 ? 5 : 3;
        if (reusable_ && start >= begin_ && available <= end_ && filterFrames_ == width &&
            std::abs(event.toneHz - analysedTone_) <= 8) ++stats_.merged;
        else {
            reusable_ = false;
            begin_ = next_ = start;
            end_ = std::min(available, limit);
            for (unsigned i = 1; i < count_; ++i) {
                const auto& following = jobs_[i].event;
                if (!jobs_[i].repair) continue;
                const auto nextStart = following.begin - std::min<std::uint64_t>(following.begin, 600);
                if (nextStart > end_ || (following.wpm < 32 ? 5u : 3u) != width ||
                    std::abs(following.toneHz - event.toneHz) > 8) break;
                end_ = std::max(end_, std::min({following.ready, following.end + 600, limit}));
            }
            frames_ = 0;
            filterFrames_ = width;
            analysedTone_ = event.toneHz;
            recent_ = {};
            for (unsigned i = 0; i < phase_.size(); ++i) {
                const bool extended = manualTone_ && (event.toneHz < CwMinTone || event.toneHz > CwMaxTone);
                const float low = extended ? CwAcquisition::minTone : CwMinTone;
                const float high = extended ? CwAcquisition::maxTone : CwMaxTone;
                const float hz = std::clamp(event.toneHz + (int(i) - 1) * 18.0f, low, high);
                phase_[i] = {1, 0};
                rotation_[i] = std::polar(1.0f, float(-tau * hz / 12000));
            }
        }
    }
    const auto count = std::min<std::uint64_t>(end_ - next_, workspace_.pcm.size());
    const auto status = reader(input, begin_, end_, epoch_, next_, count, workspace_.pcm.data());
    if (status == PcmRangeStatus::Pending) return false;
    if (failed(status)) {
        reusable_ = false;
        emit(now, sink, output);
        drain(now, sink, output);
        return true;
    }
    if (count) {
        stats_.samplesRead += count;
        for (unsigned pos = 0; pos + CwRepairWorkspace::frameSamples <= count;
             pos += CwRepairWorkspace::frameSamples, ++frames_) {
            for (unsigned channel = 0; channel < phase_.size(); ++channel) {
                if (manualTone_ && channel != 1) continue;
                std::complex<float> iq{};
                for (unsigned i = 0; i < CwRepairWorkspace::frameSamples; ++i) {
                    iq += phase_[channel] * float(workspace_.pcm[pos + i]);
                    phase_[channel] *= rotation_[channel];
                }
                phase_[channel] /= std::abs(phase_[channel]);
                auto& recent = recent_[channel];
                recent[frames_ % filterFrames_] = iq;
                std::complex<float> coherent{};
                for (unsigned i = 0; i < filterFrames_; ++i) coherent += recent[i];
                const auto lag = filterFrames_ / 2;
                workspace_.envelope[channel][frames_] = 0;
                if (frames_ >= lag)
                    workspace_.envelope[channel][frames_ - lag] =
                        std::abs(coherent) / (filterFrames_ * CwRepairWorkspace::frameSamples);
            }
        }
        next_ += count;
        return true;
    }
    reusable_ = true;
    const unsigned freq = manualTone_ ? 1 : variant_ / 2;
    hypotheses_[variant_] = inspect(freq, variant_ % 2 == 0);
    if (++variant_ != (manualTone_ ? 2u : hypotheses_.size())) return true;
    ++stats_.completed;
    Hypothesis best{};
    float oldScore = 0;
    for (const auto& candidate : hypotheses_) {
        if (candidate.letter == event.character) oldScore = std::max(oldScore, candidate.score);
        else if (candidate.letter && candidate.score > best.score) best = candidate;
    }
    const auto agree = std::count_if(hypotheses_.begin(), hypotheses_.end(), [&](auto other) {
        return other.letter == best.letter && other.score >= .67f;
    });
    float rival = oldScore;
    for (const auto& candidate : hypotheses_) {
        if (candidate.letter != best.letter) rival = std::max(rival, candidate.score);
    }
    if (best.score >= .76f && best.score - rival >= .12f &&
        agree >= (manualTone_ || event.character == '?' ? 2 : 3)) {
        event.character = best.letter;
        event.quality = best.score;
        event.repaired = true;
        ++stats_.accepted;
    } else ++stats_.rejected;
    emit(now, sink, output);
    drain(now, sink, output);
    return true;
}

void CwRepair::finish(std::uint64_t now, CwStream::Sink sink, void* context) {
    while (pending()) {
        if (jobs_[0].repair) ++stats_.cancelled;
        emit(now, sink, context);
    }
}

static void* cwAcquisitionMemory(std::size_t bytes) {
#if defined(ARDUINO) && defined(ARDUINO_ARCH_ESP32)
    if (void* memory = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)) return memory;
#else
    if (void* memory = std::malloc(bytes)) return memory;
#endif
    throw std::bad_alloc();
}

struct CwAcquisition::Impl {
    static constexpr unsigned rate = 12000, fftSize = 1024, frameSize = 60;
    static constexpr unsigned maxHalfWidth = 300, spectrumSamples = 36000;
    static constexpr unsigned spectralHop = fftSize / 2;
    static constexpr float binHz = float(rate) / fftSize;
    static constexpr unsigned firstBin = unsigned(minTone / binHz), lastBin = unsigned(maxTone / binHz + .5f);
    static constexpr unsigned noiseBins = 12, storedFirst = firstBin - noiseBins, storedLast = lastBin + noiseBins;
    static constexpr unsigned frames = windowSamples / frameSize;
    static_assert(storedFirst > 0 && storedLast < fftSize / 2);
    enum class Phase { Idle, Spectrum, Envelope, Decode };
    struct SpectrumFrame {
        std::uint64_t sample = 0;
        float scale = 0;
        std::array<std::uint16_t, storedLast - storedFirst + 1> power{};
    };
    struct Candidate { float hz = 0, score = 0, prominence = 0; };
    struct Track {
        float hz = 0, wpm = 0, slope = 0;
        std::uint64_t last = 0, healthyUntil = 0, clock = 0;
        std::uint32_t generation = 0;
    };
    struct TrackTail {
        std::uint64_t first = 0;
        std::uint32_t generation = 0;
        unsigned count = 0, narrow = 0, wide = 0;
        float tone = 0;
        std::array<std::array<float, frames / 2>, 3> values{};
    };
    using TrackTails = std::array<TrackTail, CwStream::channels>;

    const float manualTone, manualWpm;
    const bool multiple;
    float upperTone;
    CwStream decoder;
    std::unique_ptr<void, decltype(&std::free)> fftMemory{nullptr, &std::free};
    kiss_fftr_cfg fft = nullptr;
    std::size_t fftBytes = 0;
    std::array<std::int16_t, fftSize> pcm{};
    std::array<float, fftSize> taper{}, workBuffer{};
    std::array<kiss_fft_cpx, fftSize / 2 + 1> bins{};
    std::array<SpectrumFrame, 32> spectra{}; // Retain the nominal one-second spectral overlap.
    std::array<float, storedLast + 1> power{}, squared{};
    std::array<std::array<float, storedLast + 1>, 3> segments{};
    std::array<Candidate, 5> candidates{};
    std::array<float, 5> earlyTones{};
    std::array<Track, CwStream::channels> tracks{};
    std::unique_ptr<TrackTails, decltype(&std::free)> tails{nullptr, &std::free};
    std::array<std::array<float, frames>, 2> levels{};
    std::array<float, frames> pilot{};
    std::array<float, 2> strongLevel{};
    std::array<std::complex<float>, 2 * maxHalfWidth + 1> prefix{};
    std::array<std::array<CwEvent, 96>, 2> text{};
    std::array<unsigned, 2> counts{};
    std::complex<float> oscillator{1, 0}, rotation{}, rateStep{1, 0};
    Phase phase = Phase::Idle;
    Stats stats;
    std::uint64_t begin = 0, end = 0;
    std::uint32_t epoch = 0;
    unsigned offset = 0, variant = 0, spectrumCount = 0, candidateIndex = 0;
    unsigned scanLimit = spectrumSamples, nextSpectrum = 0;
    unsigned workSlices = 0, completed = 0;
    std::uint8_t completedLanes = 0;
    std::uint32_t trackGeneration = 0;
    unsigned narrow = 168, wide = 216, cachedNarrow = 0, cachedWide = 0, envelopeOrigin = 0, reusedFrames = 0;
    std::uint64_t holdUntil = 0, heldAt = 0, cachedBegin = 0;
    float tone = 0, anchor = 0, slope = 0, heldTone = 0, heldWpm = 0, heldSlope = 0, cachedTone = 0, low = 0, span = 0;
    bool overflow = false, cleanTone = false, strongEnvelope = false, estimatedWidth = false, useEstimatedWidth = false;

    Impl(float requested, float wpm, float upper, bool multi)
        : manualTone(requested), manualWpm(wpm), multiple(multi && !requested), upperTone(upper),
          decoder(rate, CwMinTone, wpm) {
        kiss_fftr_alloc(fftSize, 0, nullptr, &fftBytes);
        fftMemory.reset(cwAcquisitionMemory(fftBytes));
        fft = kiss_fftr_alloc(fftSize, 0, fftMemory.get(), &fftBytes);
        if (!fft) throw std::bad_alloc();
        if (multiple) {
            try { tails.reset(new(cwAcquisitionMemory(sizeof(TrackTails))) TrackTails{}); }
            catch (const std::bad_alloc&) { /* Continue with the shared envelope scratch. */ }
        }
        for (unsigned i = 0; i < fftSize; ++i) taper[i] = .5f - .5f * std::cos(float(tau / fftSize) * i);
    }

    bool read(CwRepair::Reader reader, void* input, unsigned samples) {
        const auto status = reader(input, begin, end, epoch, begin + offset, samples, pcm.data());
        if (status == PcmRangeStatus::Ready) return true;
        if (status != PcmRangeStatus::Pending) {
            ++stats.lost;
            phase = Phase::Idle;
        }
        return false;
    }

    void reject() {
        if (scanLimit != windowSamples) {
            scanLimit = windowSamples;
            offset = nextSpectrum;
            candidates = {};
            candidateIndex = 0;
            spectrumCount = 0;
            power.fill(0);
            squared.fill(0);
            phase = Phase::Spectrum;
            return;
        }
        if (!completed) ++stats.rejected;
        phase = Phase::Idle;
    }

    static float predict(const Track& track, std::uint64_t sample) {
        const auto offset = std::int64_t(sample) - std::int64_t(track.clock);
        return track.hz + std::clamp(float(offset) / rate, -3.f, 3.f) * track.slope;
    }

    Track* match(float hz, std::uint64_t sample, bool assign) {
        Track* nearest = nullptr;
        Track* available = nullptr;
        float best = 30;
        float second = std::numeric_limits<float>::infinity();
        for (auto& track : tracks) {
            if (!track.generation || sample > track.last + 6 * rate) {
                if (!available || track.last < available->last) available = &track;
                continue;
            }
            const float distance = std::abs(hz - predict(track, sample));
            if (distance < best) {
                if (nearest) second = best;
                best = distance;
                nearest = &track;
            }
            else if (distance < second) second = distance;
        }
        if (nearest) return second - best >= 7 ? nearest : nullptr;
        if (!assign || !available) return nullptr;
        *available = {};
        available->generation = ++trackGeneration;
        available->hz = hz;
        available->clock = available->last = sample;
        return available;
    }

    float prominence(const std::array<float, storedLast + 1>& spectrum, unsigned peak) const {
        std::array<float, 18> noise;
        std::copy_n(spectrum.begin() + peak - 12, 9, noise.begin());
        std::copy_n(spectrum.begin() + peak + 4, 9, noise.begin() + 9);
        std::nth_element(noise.begin(), noise.begin() + 9, noise.end());
        return spectrum[peak] / std::max(noise[9], 1.f);
    }

    float interpolate(const std::array<float, storedLast + 1>& spectrum, unsigned peak) const {
        const float left = std::sqrt(spectrum[peak - 1]), right = std::sqrt(spectrum[peak + 1]);
        const float curve = 2 * std::sqrt(spectrum[peak]) - left - right;
        const float delta = curve > 0 ? std::clamp(.5f * (right - left) / curve, -.5f, .5f) : 0;
        return std::clamp((peak + delta) * binHz, float(minTone), upperTone);
    }

    bool complementary(unsigned a, unsigned b) const {
        std::array<float, std::tuple_size<decltype(spectra)>::value> combined;
        unsigned count = 0;
        float sx = 0, sy = 0, xx = 0, yy = 0, xy = 0;
        for (const auto& frame : spectra) {
            if (frame.sample <= begin || frame.sample > begin + scanLimit - fftSize + 1) continue;
            const float x = frame.power[a - storedFirst] * frame.scale;
            const float y = frame.power[b - storedFirst] * frame.scale;
            combined[count++] = x + y;
            sx += x; sy += y;
            xx += x * x; yy += y * y; xy += x * y;
        }
        if (count < 12) return false;
        const float vx = count * xx - sx * sx, vy = count * yy - sy * sy;
        if (vx <= 0 || vy <= 0 || count * xy - sx * sy >= -.60f * std::sqrt(vx) * std::sqrt(vy)) return false;
        const auto quiet = combined.begin() + count / 10;
        std::nth_element(combined.begin(), quiet, combined.begin() + count);
        return *quiet >= .32f * (sx + sy) / count;
    }

    void chooseCandidates() {
        const unsigned high = unsigned(upperTone / binHz + .5f);
        const float prediction = heldTone + heldSlope * (end >= heldAt ? float(end - heldAt) / rate : 0.f);
        const auto evidenceAt = begin + (scanLimit == windowSamples ? 7 * rate / 2 : 3 * rate / 2);
        if (manualTone) {
            const float snr = prominence(power, unsigned(std::lround(manualTone / binHz)));
            if (manualTone <= upperTone && snr >= 8 && (scanLimit != windowSamples || !earlyTones[0]))
                candidates[0] = {manualTone, 1, snr};
        } else for (auto& candidate : candidates) {
            if (!multiple && &candidate == candidates.data() + 3) break;
            for (unsigned bin = firstBin; bin <= high; ++bin) {
                if (power[bin] <= power[bin-1] || power[bin] < power[bin+1]) continue;
                const float snr = prominence(power, bin);
                if (snr < 8) continue;
                const float hz = interpolate(power, bin);
                if (scanLimit == windowSamples && std::any_of(earlyTones.begin(), earlyTones.end(), [hz](float prior) {
                    return prior > 0 && std::abs(prior - hz) < 32;
                })) continue;
                if (!multiple && holdUntil > end && std::abs(hz - prediction) > 45) continue;
                const auto* lane = multiple ? match(hz, evidenceAt, false) : nullptr;
                if (lane && lane->healthyUntil > end) continue;
                bool fsk = false;
                const unsigned lowNeighbor = std::max(firstBin, bin > 43 ? bin - 43 : 0u);
                for (unsigned other = lowNeighbor; other <= std::min(high, bin + 43); ++other) {
                    if (std::abs(int(other) - int(bin)) < 5 || power[other] < .24f * power[bin] ||
                        power[other] <= power[other - 1] || power[other] < power[other + 1]) continue;
                    if (complementary(bin, other)) { fsk = true; break; }
                }
                if (fsk) continue;
                const float speed = manualWpm ? manualWpm : lane ? lane->wpm : 20.f;
                const float spacing = multiple ? std::max(4.5f * binHz, 2.4f * speed) : 70.f;
                if (std::any_of(candidates.begin(), &candidate, [hz, spacing](const Candidate& prior) {
                    return std::abs(prior.hz - hz) < spacing;
                })) continue;
                const float variation = std::max(0.f, spectrumCount * squared[bin] / (power[bin] * power[bin]) - 1);
                if (variation < .08f) continue;
                const float score = std::min(snr, 100.f) * std::min(variation, 1.5f);
                if (score > candidate.score) candidate = {hz, score, snr};
            }
            if (!candidate.hz) break;
        }
        chooseNext();
    }

    void estimateDrift(unsigned center, bool record = true) {
        if (manualTone) return;
        const unsigned first = std::max(firstBin, center - 5);
        const unsigned last = std::min(unsigned(upperTone / binHz + .5f), center + 5);
        std::array<float, 3> estimates{};
        for (unsigned i = 0; i < segments.size(); ++i) {
            const auto& segment = segments[i];
            const auto peak = unsigned(std::max_element(segment.begin() + first, segment.begin() + last + 1) - segment.begin());
            if (prominence(segment, peak) < 10) return;
            estimates[i] = interpolate(segment, peak);
        }
        const float middle = (estimates.front() + estimates.back()) / 2;
        const float change = (estimates.back() - estimates.front()) / 2;
        const float start = middle - 1.5f * change, stop = middle + 2.5f * change;
        if (std::abs(change) < 5 || std::abs(change) > 30 || std::abs(estimates[1] - middle) > 7 ||
            std::min(start, stop) < minTone || std::max(start, stop) > upperTone) return;
        tone = middle;
        slope = change;
        if (record) ++stats.tracked;
    }

    bool crossingPath() {
        if (!multiple || !slope) return false;
        const float ownTone = tone, ownSlope = slope;
        bool ambiguous = false;
        for (const auto& candidate : candidates) {
            const float distance = std::abs(candidate.hz - anchor);
            if (!candidate.hz || distance < 45 || distance > 220) continue;
            tone = candidate.hz;
            slope = 0;
            estimateDrift(unsigned(std::lround(tone / binHz)), false);
            if (slope * ownSlope >= 0) continue;
            const float change = ownSlope - slope;
            const float first = ownTone - tone - 1.5f * change;
            const float last = ownTone - tone + 2.5f * change;
            if (std::abs(first) > 40 && (first * last <= 0 || std::abs(last) < 24)) {
                ambiguous = true;
                break;
            }
        }
        tone = ownTone;
        slope = ownSlope;
        return ambiguous;
    }

    void chooseNext() {
        if (candidateIndex == candidates.size() || !candidates[candidateIndex].hz) { reject(); return; }
        anchor = tone = candidates[candidateIndex++].hz;
        if (scanLimit != windowSamples) earlyTones[candidateIndex - 1] = anchor;
        slope = 0;
        estimatedWidth = useEstimatedWidth = false;
        const auto center = unsigned(std::lround(tone / binHz));
        cleanTone = candidates[candidateIndex - 1].prominence >= 45;
        // A second strong nearby carrier may be the other side of a keyed FSK signal.
        for (unsigned bin = firstBin; cleanTone && bin <= unsigned(upperTone / binHz + .5f); ++bin) {
            const unsigned distance = bin > center ? bin - center : center - bin;
            if (distance * binHz >= 60 && distance * binHz <= 500 && power[bin] >= .30f * power[center] &&
                power[bin] > power[bin - 1] && power[bin] >= power[bin + 1]) cleanTone = false;
        }
        ++stats.candidates;
        const auto* lane = multiple ? match(tone, begin + 3 * rate / 2, false) : nullptr;
        const float wpm = manualWpm ? manualWpm : multiple ? (lane ? lane->wpm : 0.f) : holdUntil > end ? heldWpm : 0;
        if (wpm > 0 && (wpm < 15 || wpm > 29)) {
            // Use 46% and 60% of a dot, with bounds for noise and 5 ms edge timing.
            const float bucket = std::round(wpm / 5) * 5;
            narrow = std::clamp(unsigned(3312 / bucket), 55u, 240u);
            wide = std::clamp(unsigned(4320 / bucket), 72u, maxHalfWidth);
        } else {
            narrow = 168;
            wide = 216;
        }
        estimateDrift(center);
        if (crossingPath()) { chooseNext(); return; }
        beginEnvelope();
    }

    void retryCandidate() {
        if (useEstimatedWidth) {
            useEstimatedWidth = false;
            narrow = 168;
            wide = 216;
            beginEnvelope();
            return;
        }
        if (slope == 0) { chooseNext(); return; }
        tone = anchor;
        slope = 0;
        beginEnvelope();
    }

    void beginEnvelope() {
        strongEnvelope = cleanTone && slope == 0;
        counts = {};
        variant = 0;
        overflow = false;
        reusedFrames = 0;
        const auto* lane = tails && !slope ? match(tone, begin + 3 * rate / 2, false) : nullptr;
        if (lane) {
            const auto& tail = (*tails)[lane - tracks.data()];
            if (tail.generation == lane->generation && tail.narrow == narrow && tail.wide == wide &&
                std::abs(tail.tone - tone) <= .35f && begin >= tail.first &&
                (begin - tail.first) % frameSize == 0) {
                const auto shift = (begin - tail.first) / frameSize;
                if (shift < tail.count) {
                    reusedFrames = tail.count - shift;
                    for (unsigned i = 0; i < levels.size(); ++i)
                        std::copy_n(tail.values[i].begin() + shift, reusedFrames, levels[i].begin());
                    std::copy_n(tail.values.back().begin() + shift, reusedFrames, pilot.begin());
                    tone = tail.tone;
                    stats.reusedFrames += reusedFrames;
                }
            }
        }
        if (!reusedFrames && !slope && cachedTone && cachedNarrow == narrow && cachedWide == wide && std::abs(tone - cachedTone) <= .35f &&
            begin >= cachedBegin && begin - cachedBegin < windowSamples && (begin - cachedBegin) % frameSize == 0) {
            const unsigned shift = (begin - cachedBegin) / frameSize;
            const unsigned validFrames = (windowSamples - wide + frameSize / 2) / frameSize;
            if (shift < validFrames) {
                reusedFrames = validFrames - shift;
                for (auto& envelope : levels) std::memmove(envelope.data(), envelope.data() + shift, reusedFrames * sizeof(float));
                std::memmove(pilot.data(), pilot.data() + shift, reusedFrames * sizeof(float));
                tone = cachedTone;
                stats.reusedFrames += reusedFrames;
            }
        }
        cachedTone = 0;
        rotation = std::polar(1.f, float(-tau * (tone - 1.5f * slope) / rate));
        rateStep = std::polar(1.f, float(-tau * slope / (rate * rate)));
        oscillator = {1, 0};
        offset = reusedFrames ? std::max(int(reusedFrames * frameSize + frameSize / 2) - int(wide), 0) : 0;
        envelopeOrigin = offset;
        phase = Phase::Envelope;
    }

    void rememberTail(const Track& track) {
        if (!tails || slope) return;
        auto& tail = (*tails)[&track - tracks.data()];
        const unsigned first = frames / 2;
        tail.count = (windowSamples - wide + frameSize / 2) / frameSize - first;
        tail.first = begin + first * frameSize;
        tail.generation = track.generation;
        tail.tone = tone;
        tail.narrow = narrow;
        tail.wide = wide;
        for (unsigned i = 0; i < levels.size(); ++i)
            std::copy_n(levels[i].begin() + first, tail.count, tail.values[i].begin());
        std::copy_n(pilot.begin() + first, tail.count, tail.values.back().begin());
    }

    void spectrum(CwRepair::Reader reader, void* input) {
        const auto sample = begin + offset;
        auto& frame = spectra[(sample / spectralHop) % spectra.size()];
        const bool hit = frame.sample == sample + 1;
        if (!read(reader, input, hit ? 0 : fftSize)) return;
        if (!hit) {
            for (unsigned i = 0; i < fftSize; ++i) workBuffer[i] = pcm[i] * taper[i];
            kiss_fftr(fft, workBuffer.data(), bins.data());
            float peak = 1;
            for (unsigned i = storedFirst; i <= storedLast; ++i) {
                workBuffer[i] = bins[i].r * bins[i].r + bins[i].i * bins[i].i;
                peak = std::max(peak, workBuffer[i]);
            }
            frame.scale = peak / 65535.f;
            for (unsigned i = storedFirst; i <= storedLast; ++i)
                frame.power[i - storedFirst] = std::min(65535l, std::lround(workBuffer[i] / frame.scale));
            frame.sample = sample + 1;
            ++stats.spectra;
        } else ++stats.reusedSpectra;
        auto& segment = segments[std::min(unsigned(segments.size() - 1), (offset + fftSize / 2) / rate)];
        for (unsigned i = storedFirst; i <= storedLast; ++i) {
            const float p = frame.power[i - storedFirst] * frame.scale;
            power[i] += p;
            squared[i] += p * p;
            if (offset + fftSize <= spectrumSamples) segment[i] += p;
        }
        ++spectrumCount;
        offset += spectralHop;
        if (offset + fftSize > scanLimit) {
            nextSpectrum = offset;
            chooseCandidates();
        }
    }

    void envelope(unsigned count, bool padding) {
        const auto sum = [&](int n) {
            return n > int(envelopeOrigin) ? prefix[unsigned(n) % prefix.size()] : std::complex<float>{};
        };
        for (unsigned i = 0; i < count; ++i) {
            const int n = int(offset + i + 1);
            const auto next = sum(n - 1) + oscillator * (padding ? 0.f : float(pcm[i]) / 32768);
            const int center = n - wide;
            if (center >= int(reusedFrames * frameSize + frameSize / 2) && center % frameSize == frameSize / 2) {
                const unsigned frame = center / frameSize;
                levels[0][frame] = std::abs(sum(center + narrow) - sum(center - narrow)) / (2 * narrow);
                levels[1][frame] = std::abs(next - sum(center - wide)) / (2 * wide);
                pilot[frame] = std::abs(sum(center + 48) - sum(center - 48)) / 96;
            }
            prefix[unsigned(n) % prefix.size()] = next;
            oscillator *= rotation;
            if (slope) rotation *= rateStep;
        }
        oscillator /= std::abs(oscillator);
        if (slope) rotation /= std::abs(rotation);
        offset += count;
    }

    bool adaptWidth() {
        if (estimatedWidth || manualWpm || narrow != 168 || wide != 216) return false;
        estimatedWidth = true;
        std::copy(pilot.begin(), pilot.end(), workBuffer.begin());
        const auto floor = workBuffer.begin() + frames / 4;
        auto ceiling = workBuffer.begin() + frames * 9 / 10;
        std::nth_element(workBuffer.begin(), floor, workBuffer.begin() + frames);
        std::nth_element(floor + 1, ceiling, workBuffer.begin() + frames);
        if (cleanTone && *ceiling <= std::max(*floor * 6, 1e-7f)) {
            ceiling = workBuffer.begin() + frames * 24 / 25;
            std::nth_element(floor + 1, ceiling, workBuffer.begin() + frames);
        }
        if (*ceiling <= std::max(*floor * 6, 1e-7f)) return false;
        const float span = *ceiling - *floor;
        std::array<unsigned, 64> marks{}, gaps{};
        unsigned markCount = 0, gapCount = 0, edge = 0;
        bool on = false;
        for (unsigned i = 0; i < frames; ++i) {
            const bool detected = pilot[i] > *floor + (on ? .34f : .45f) * span;
            if (detected == on) continue;
            const unsigned length = i - edge;
            if (on && length >= 2 && markCount < marks.size()) marks[markCount++] = length;
            if (!on && edge && length >= 2 && gapCount < gaps.size()) gaps[gapCount++] = length;
            on = detected;
            edge = i;
        }
        if (markCount < 5 || gapCount < 4) return false;
        float best = 1e9f;
        unsigned wpm = 0;
        for (unsigned speed = 5; speed <= 60; ++speed) {
            const float dot = 240.f / speed;
            float cost = 0;
            for (unsigned i = 0; i < markCount; ++i) {
                const float duration = marks[i] / dot;
                cost += std::min({1.5f, std::abs(duration - 1), std::abs(duration - 3)});
            }
            cost /= markCount;
            // Only short gaps calibrate the element rate; longer Farnsworth gaps may stretch.
            const auto shortest = *std::min_element(gaps.begin(), gaps.begin() + gapCount);
            cost += .30f * std::min(1.5f, std::abs(shortest / dot - 1));
            if (cost < best) { best = cost; wpm = speed; }
        }
        if (best > .32f || (wpm >= 15 && wpm <= 29)) return false;
        const float bucket = std::round(wpm / 5.f) * 5;
        narrow = std::clamp(unsigned(3312 / bucket), 55u, 240u);
        wide = std::clamp(unsigned(4320 / bucket), 72u, maxHalfWidth);
        useEstimatedWidth = true;
        beginEnvelope();
        return true;
    }

    bool prepareVariant() {
        auto middle = workBuffer.begin() + frames / 4;
        auto upper = workBuffer.begin() + frames * 4 / 5;
        std::copy(levels[variant].begin(), levels[variant].end(), workBuffer.begin());
        std::nth_element(workBuffer.begin(), middle, workBuffer.begin() + frames);
        std::nth_element(middle + 1, upper, workBuffer.begin() + frames);
        low = *middle;
        if (cleanTone && *upper <= std::max(low * 6, 1e-7f)) {
            upper = workBuffer.begin() + frames * 24 / 25;
            std::nth_element(middle + 1, upper, workBuffer.begin() + frames);
        }
        span = *upper - low;
        if (*upper <= std::max(low * 2.7f, 1e-7f)) return false;
        strongEnvelope &= *upper >= std::max(low * 8, 1e-7f);
        strongLevel[variant] = low + .55f * span;
        offset = 0;
        decoder.startKeying(begin, tone);
        return true;
    }

    static void collect(void* context, const CwEvent& event) {
        auto& self = *static_cast<Impl*>(context);
        auto& count = self.counts[self.variant];
        if (count < self.text[self.variant].size()) self.text[self.variant][count++] = event;
        else self.overflow = true;
    }

    void decode() {
        const unsigned stop = std::min(frames, offset + 16);
        for (; offset < stop; ++offset)
            decoder.pushKeying((levels[variant][offset] - low) / span, collect, this);
    }

    bool isolated(std::uint64_t first, std::uint64_t last) const {
        if (first < begin + 720 || last + 1440 > end) return false;
        const unsigned guardedFirst = (first - begin - 480) / frameSize;
        const unsigned guardedLast = (last - begin + 480) / frameSize;
        for (unsigned side = 0; side < levels.size(); ++side) {
            unsigned active = 0;
            for (unsigned i = 0; i < frames; ++i) {
                if ((i < guardedFirst || i > guardedLast) && levels[side][i] > strongLevel[side]) {
                    if (++active >= 2) return false;
                } else active = 0;
            }
        }
        return true;
    }

    void emit(CwStream::Sink sink, void* output) {
        // A disagreement splits the run. Never fill gaps from likely text.
        unsigned matched = 0, run = 0, letters = 0, bestBegin = 0, bestEnd = 0, bestLetters = 0;
        unsigned marks = 0, bestMarks = 0;
        for (unsigned i = 0; i < counts[0]; ++i) {
            const auto& a = text[0][i];
            while (matched < counts[1] && text[1][matched].end + 240 < a.end) ++matched;
            auto j = matched;
            for (; j < counts[1] && text[1][j].end <= a.end + 240; ++j) {
                const auto& b = text[1][j];
                if (!a.uncertain && !b.uncertain && a.character != '?' && a.character == b.character &&
                    a.begin <= b.begin + 240 && b.begin <= a.begin + 240) break;
            }
            if (j == counts[1] || text[1][j].end > a.end + 240) {
                run = i + 1;
                letters = marks = 0;
            } else {
                matched = j + 1;
                if (a.character != ' ') {
                    marks += a.marks;
                    if (++letters > bestLetters) {
                        bestBegin = run;
                        bestEnd = i + 1;
                        bestLetters = letters;
                        bestMarks = marks;
                    }
                }
            }
        }
        const auto letterCount = [&](unsigned side) {
            return std::count_if(text[side].begin(), text[side].begin() + counts[side],
                                 [](const CwEvent& e) { return e.character != ' '; });
        };
        const bool strongShort = strongEnvelope && bestMarks >= 3 && bestLetters == letterCount(0) &&
                                 bestLetters == letterCount(1) &&
                                 isolated(text[0][bestBegin].begin, text[0][bestEnd - 1].end);
        if (overflow || (bestLetters < 4 && !strongShort)) { retryCandidate(); return; }
        while (bestBegin < bestEnd && text[0][bestBegin].character == ' ') ++bestBegin;
        auto* lane = multiple ? match(tone + 2.5f * slope, end, true) : nullptr;
        if (multiple && !lane) { chooseNext(); return; }
        if (lane) {
            const auto bit = std::uint8_t(1u << (lane - tracks.data()));
            if (completedLanes & bit) { chooseNext(); return; }
            completedLanes |= bit;
            lane->hz = tone + 2.5f * slope;
            lane->clock = end;
            lane->last = std::max(lane->last, text[0][bestEnd - 1].end);
            lane->slope = slope;
            lane->wpm = text[0][bestEnd - 1].wpm;
            rememberTail(*lane);
        }
        for (unsigned i = bestBegin; i < bestEnd; ++i) {
            auto event = text[0][i];
            event.toneHz = tone;
            event.ready = end;
            event.quality = NAN; // The timing decoder saw reconstructed keying, not the RF noise.
            event.repaired = true;
            if (lane) {
                event.channel = lane - tracks.data();
                event.channelGeneration = lane->generation;
            }
            sink(output, event);
        }
        stats.recovered += bestLetters;
        if (multiple && ++completed < tracks.size()) { chooseNext(); return; }
        heldTone = tone;
        heldWpm = text[0][bestEnd - 1].wpm;
        heldSlope = slope;
        heldAt = end;
        holdUntil = end + 4 * rate;
        phase = Phase::Idle;
    }
};

CwAcquisition::CwAcquisition(float tone, float wpm, float upperTone, bool multiple) {
    if (!std::isfinite(tone) || (tone != 0 && (tone < minTone || tone > maxTone)) ||
        !std::isfinite(upperTone) || upperTone < minTone || upperTone > maxTone)
        throw std::invalid_argument("invalid CW acquisition tone");
    void* memory = cwAcquisitionMemory(sizeof(Impl));
    try { impl_ = new(memory) Impl(tone, wpm, upperTone, multiple); }
    catch (...) { std::free(memory); throw; }
}
CwAcquisition::~CwAcquisition() { impl_->~Impl(); std::free(impl_); }
void CwAcquisition::start(std::uint32_t epoch, std::uint64_t end) {
    if (end < windowSamples || pending()) return;
    auto& d = *impl_;
    if (d.manualTone > d.upperTone) return;
    resetTracks(epoch);
    d.begin = end - windowSamples;
    d.end = end;
    d.offset = (Impl::spectralHop - d.begin % Impl::spectralHop) % Impl::spectralHop;
    d.spectrumCount = d.candidateIndex = 0;
    d.scanLimit = Impl::spectrumSamples;
    d.workSlices = 0;
    d.completed = 0;
    d.completedLanes = 0;
    d.candidates = {};
    d.earlyTones = {};
    d.power.fill(0);
    d.squared.fill(0);
    for (auto& segment : d.segments) segment.fill(0);
    ++d.stats.attempts;
    d.phase = Impl::Phase::Spectrum;
}
void CwAcquisition::resetTracks(std::uint32_t epoch) {
    auto& d = *impl_;
    if (d.epoch == epoch) return;
    cancel();
    d.epoch = epoch;
    for (auto& frame : d.spectra) frame.sample = 0;
    d.holdUntil = 0;
    d.cachedTone = 0;
    d.tracks = {};
}
bool CwAcquisition::assignLive(std::uint32_t epoch, CwEvent& event) {
    resetTracks(epoch);
    auto& d = *impl_;
    auto* track = d.match(event.toneHz, event.ready, event.character != ' ' && !event.uncertain);
    if (!track) return false;
    event.channel = track - d.tracks.data();
    event.channelGeneration = track->generation;
    if (event.character != ' ' && event.ready >= track->clock) {
        track->hz = event.toneHz;
        track->clock = event.ready;
        track->last = std::max(track->last, event.end);
        if (event.wpm > 0) track->wpm = event.wpm;
        if (!event.uncertain && event.quality >= .58f) track->healthyUntil = event.ready + 2 * Impl::rate;
    }
    return true;
}
void CwAcquisition::setUpperTone(float upperTone) {
    if (upperTone < minTone || upperTone > maxTone || !std::isfinite(upperTone)) return;
    if (impl_->upperTone == upperTone) return;
    cancel();
    impl_->upperTone = upperTone;
    impl_->holdUntil = 0;
    impl_->cachedTone = 0;
}
void CwAcquisition::cancel(bool expired) {
    if (!pending()) return;
    if (expired) ++impl_->stats.expired;
    impl_->phase = Impl::Phase::Idle;
}
bool CwAcquisition::pending() const { return impl_->phase != Impl::Phase::Idle; }
const CwAcquisition::Stats& CwAcquisition::stats() const { return impl_->stats; }
std::size_t CwAcquisition::workspaceBytes() const {
    return sizeof(Impl) + impl_->fftBytes + impl_->decoder.workspaceBytes() + (impl_->tails ? sizeof(Impl::TrackTails) : 0);
}
void CwAcquisition::work(CwRepair::Reader reader, void* input, CwStream::Sink sink, void* output) {
    auto& d = *impl_;
    if (pending() && d.workSlices++ >= 1000) { cancel(true); return; }
    switch (d.phase) {
        case Impl::Phase::Idle: return;
        case Impl::Phase::Spectrum:
            d.spectrum(reader, input);
            return;
        case Impl::Phase::Envelope:
            if (d.offset < windowSamples) {
                const unsigned count = std::min(480u, windowSamples - d.offset);
                if (d.read(reader, input, count)) d.envelope(count, false);
            } else {
                if (!d.read(reader, input, 0)) return;
                d.envelope(d.wide, true);
                d.cachedBegin = d.begin;
                d.cachedTone = d.slope == 0 ? d.tone : 0;
                d.cachedNarrow = d.narrow;
                d.cachedWide = d.wide;
                if (d.adaptWidth()) return;
                if (d.prepareVariant()) d.phase = Impl::Phase::Decode;
                else d.retryCandidate();
            }
            return;
        case Impl::Phase::Decode:
            if (!d.read(reader, input, 0)) return;
            d.decode();
            if (d.offset < Impl::frames) return;
            d.decoder.finish(Impl::collect, &d);
            if (d.variant == 0) {
                ++d.variant;
                if (!d.prepareVariant()) d.retryCandidate();
            } else d.emit(sink, output);
    }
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
