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
    for (int wpm = 6; wpm <= 60; ++wpm) {
        const double dot = ticksPerSecond * 1.2 / wpm;
        double score = 0;
        for (std::size_t i = 1; i + 1 < runs.size(); ++i) {
            const auto& run = runs[i];
            const double n = run.ticks / dot;
            if (n < 0.3 || (!run.on && n > 10)) continue;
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
    if (!std::isfinite(wpm) || wpm < 0 || (wpm != 0 && (wpm < 6 || wpm > 60))) {
        throw std::invalid_argument("CW speed must be 0 (auto) or 6 to 60 WPM");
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
    for (std::size_t pos = 0; pos + 2 * hop <= audio.count; pos += hop) {
        power.push_back(tonePower(audio.samples + pos, 2 * hop, c));
    }
    auto sorted = power;
    std::sort(sorted.begin(), sorted.end());
    const double threshold = std::max(sorted[sorted.size() / 8] * 4, sorted[sorted.size() * 9 / 10] * 0.16);
    std::vector<Run> runs;
    for (const double level : power) {
        const bool on = level > threshold;
        if (runs.empty() || runs.back().on != on) runs.push_back({on, 1});
        else ++runs.back().ticks;
    }
    const double ticksPerSecond = static_cast<double>(audio.rate) / hop;
    const double dot = wpm == 0 ? dotTicks(runs, ticksPerSecond) : ticksPerSecond * 1.2 / wpm;
    TextDecode result{{}, toneHz, ticksPerSecond * 1.2 / dot};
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
            symbol += run.ticks < 2 * dot ? '.' : '-';
        } else if (!run.on && run.ticks >= 2.2 * dot) {
            const bool afterSymbol = !symbol.empty();
            flush(sample + static_cast<std::size_t>(2.2 * dot * hop));
            if (afterSymbol && run.ticks >= 5 * dot && range.includes(sample + static_cast<std::size_t>(5 * dot * hop)) &&
                (!result.text.empty() ? result.text.back() != ' ' : range.begin != 0)) result.text += ' ';
        }
        sample += run.ticks * hop;
    }
    flush(audio.count);
    if (range.end > audio.count && !result.text.empty() && result.text.back() == ' ') result.text.pop_back();
    return result;
}

TextDecode decodeRtty(AudioView audio, double markHz, double spaceHz, double baud, double afcHz,
                      TextRange range, bool* inFigures) {
    checkAudio(audio);
    checkTone(markHz, audio.rate);
    checkTone(spaceHz, audio.rate);
    if (!std::isfinite(baud) || baud < 30 || baud > 150 || !std::isfinite(afcHz) || afcHz < 0 || afcHz > 100 ||
        std::abs(markHz - spaceHz) < 70) throw std::invalid_argument("invalid RTTY baud, shift or AFC range");
    const double bitSamples = audio.rate / baud;
    const auto width = static_cast<std::size_t>(bitSamples * 0.8);
    const auto hop = static_cast<std::size_t>(bitSamples / 16);
    TextDecode result{{}, markHz, baud};
    if (audio.count < bitSamples * 7) return result;

    double offset = 0, best = 0;
    if (afcHz > 0) {
        // Search both tone energies on moderately spaced windows once per recording.
        for (double delta = -afcHz; delta <= afcHz; delta += 5) {
#if defined(ARDUINO) && defined(ARDUINO_ARCH_ESP32)
            vTaskDelay(1);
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
            if (em * es > best) {
                best = em * es;
                offset = delta;
            }
        }
    }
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

TextDecode decodePsk(AudioView audio, double toneHz, double baud, TextRange range) {
    checkAudio(audio);
    checkTone(toneHz, audio.rate);
    if (baud != 31.25 && baud != 62.5 && baud != 125) throw std::invalid_argument("invalid BPSK symbol rate");
    const double symbolSamples = audio.rate / baud;
    constexpr int phases = 16;
    const double slice = symbolSamples / phases;
    TextDecode result{{}, toneHz, baud};
    if (audio.count < 4 * symbolSamples) return result;

    using Iq = std::complex<DspReal>;
    std::vector<Iq> integral(1);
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
    double bestEye = 0;
    for (std::size_t start = 0; start < phases; ++start) {
        Iq total{}, prev{};
        for (auto k = start; k + phases < integral.size(); k += phases) {
            const Iq current = integral[k + phases] - integral[k];
            const Iq product = current * std::conj(prev);
            const auto weight = std::abs(product);
            if (weight > 0) total += product * product / weight;
            prev = current;
        }
        if (std::abs(total) > bestEye) {
            phase = start;
            bestCorrelation = total;
            bestEye = std::abs(total);
        }
    }
    if (bestEye == 0) return result;
    const auto phaseError = std::arg(bestCorrelation) / 2;
    const Iq correct = std::polar(DspReal{1}, -phaseError);
    result.toneHz += phaseError * baud / tau;
    DspReal peak = 0;
    for (auto k = phase; k + phases < integral.size(); k += phases) {
        peak = std::max(peak, std::abs(integral[k + phases] - integral[k]));
    }
    Iq prev{};
    std::string code;
    int zeros = 0;
    bool synced = false;
    for (auto k = phase; k + phases < integral.size(); k += phases) {
        const Iq current = integral[k + phases] - integral[k];
        const Iq diff = correct * current * std::conj(prev);
        const bool present = std::min(std::abs(current), std::abs(prev)) >= peak * 0.12;
        prev = current;
        if (!present) {
            code.clear(); zeros = 0; synced = false;
            continue;
        }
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
    std::vector<std::int8_t> bits;
    bits.reserve(audio.count / bitSamples + 1);
    std::vector<int> codes;
    codes.reserve(bits.capacity() / 7);
    for (int phase = 0; phase < phases; ++phase) {
        bits.clear();
        double quality = 0;
        for (std::size_t n = 0;; ++n) {
            const auto start = static_cast<std::size_t>(std::lround((n + static_cast<double>(phase) / phases) * bitSamples));
            if (start + width > audio.count) break;
            const double m = tonePower(audio.samples + start, width, mark);
            const double s = tonePower(audio.samples + start, width, space);
            quality += std::abs(m - s) / (m + s + 1);
            bits.push_back(std::abs(m - s) <= 0.12 * (m + s) ? -1 : (m > s ? 1 : 0));
        }
        if (bits.empty()) continue;
        quality /= bits.size();
        for (std::size_t alignment = 0; alignment < 7; ++alignment) {
            codes.clear();
            for (std::size_t k = alignment; k + 7 <= bits.size(); k += 7) {
                int code = 0;
                bool valid = true;
                for (int b = 0; b < 7; ++b) {
                    if (bits[k + b] < 0) { valid = false; break; }
                    code |= bits[k + b] << b;
                }
                codes.push_back(valid ? code : -1);
            }
            for (std::size_t parity = 0; parity < 2; ++parity) {
                std::string text, selected;
                bool figures = false, selectedFigures = initialFigures;
                unsigned repeats = 0, corrected = 0;
                for (std::size_t k = parity; k < codes.size(); k += 2) {
                    const int dx = codes[k];
                    const int rx = k < distance ? -1 : codes[k - distance];
                    const int primary = navtexIndex(dx), copy = navtexIndex(rx);
                    if (primary >= 0 && dx == rx && !navtexIdle(dx)) ++repeats;
                    if (navtexIdle(dx)) continue;
                    const int idx = primary >= 0 ? primary : copy;
                    if (primary < 0 && copy > 0) ++corrected;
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
                const double score = (framed ? 100000 : 0) + repeats * 20 + corrected + quality;
                if (score <= best) continue;
                best = score;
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
    for (std::size_t i = 0; i < tones.size(); ++i) coefficients_[i] = coefficient(tones[i], rate);
}

char DtmfDecoder::detect() const {
    constexpr std::string_view keys = "123A456B789C*0#D";
    std::array<double, 8> energies{};
    for (std::size_t k = 0; k < energies.size(); ++k)
        energies[k] = tonePower(window_.data(), window_.size(), coefficients_[k]);
    const auto row = std::max_element(energies.begin(), energies.begin() + 4);
    const auto col = std::max_element(energies.begin() + 4, energies.end());
    const double low = *row, high = *col;
    const char candidate = keys[(row - energies.begin()) * 4 + (col - energies.begin() - 4)];
    *row = *col = 0;
    double inputPower = 0;
    for (const double sample : window_) inputPower += sample * sample;
    const bool valid = std::min(low, high) > 0 && low < 6.3 * high && high < 6.3 * low &&
        low > 4 * *std::max_element(energies.begin(), energies.begin() + 4) &&
        high > 4 * *std::max_element(energies.begin() + 4, energies.end()) &&
        2 * (low + high) > 0.72 * inputPower * window_.size();
    return valid ? candidate : 0;
}

void DtmfDecoder::reset() {
    filled_ = stable_ = quiet_ = 0;
    previous_ = emitted_ = 0;
}

std::string DtmfDecoder::push(AudioView audio) {
    checkAudio(audio);
    if (audio.rate != rate_) throw std::invalid_argument("DTMF sample rate changed");
    std::string result;
    const auto half = window_.size() / 2;
    for (std::size_t i = 0; i < audio.count;) {
        const auto count = std::min(audio.count - i, window_.size() - filled_);
        std::copy_n(audio.samples + i, count, window_.begin() + filled_);
        i += count;
        filled_ += count;
        if (filled_ != window_.size()) continue;
        const char candidate = detect();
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
        if (stable_ >= 3 && candidate != emitted_) {
            result += candidate;
            emitted_ = candidate;
        }
    }
    return result;
}

std::string decodeDtmf(AudioView audio) {
    return DtmfDecoder(audio.rate).push(audio);
}

} // namespace ats
