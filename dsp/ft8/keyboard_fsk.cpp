#include "keyboard_fsk.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <stdexcept>
#ifdef ARDUINO_ARCH_ESP32
#include <esp_heap_caps.h>
#endif

namespace ats {
namespace keyboard_detail {

#include "keyboard_fsk_codes.inc"

constexpr int phases = 8;
constexpr int tonesMax = 32;
constexpr int symbolMax = 1115;
constexpr int historyLength = 31;
constexpr int traceback = 42;
using SoftBits = std::array<float, 4>;

template<typename T>
struct Psram {
#ifdef ARDUINO_ARCH_ESP32
    static void* operator new(std::size_t bytes) {
        if (auto* ptr = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)) return ptr;
        throw std::bad_alloc();
    }
    static void operator delete(void* ptr) { heap_caps_free(ptr); }
#endif
};

unsigned parity(unsigned x) {
    x ^= x >> 4;
    return (0x6996 >> (x & 15)) & 1;
}

int mfskCode(unsigned symbol) {
    const auto it = std::find(std::begin(mfskVaricode), std::end(mfskVaricode), symbol);
    return it != std::end(mfskVaricode) ? it - std::begin(mfskVaricode) : -1;
}

int dominoCode(unsigned symbol) {
    const auto it = std::find(std::begin(dominoVaricode), std::end(dominoVaricode), symbol);
    return it != std::end(dominoVaricode) ? it - std::begin(dominoVaricode) : -1;
}

struct MfskFec {
    struct Path { float score; std::uint64_t history; };
    std::array<SoftBits, historyLength> interleave{};
    std::array<Path, 64> paths{};
    unsigned position = 0, count = 0;
    unsigned pending = 1;
    float confidence = 0;
    unsigned valid = 0;
    unsigned buffered = 0;
    std::array<char, 64> staging{};

    int step(float first, float second) {
        std::array<Path, 64> current;
        const auto candidate = [&](unsigned old, unsigned input) {
            const auto code = (old << 1) | input;
            const float p1 = parity(code & 0x6d) ? -first : first;
            const float p2 = parity(code & 0x4f) ? -second : second;
            return Path{paths[old].score + p1 + p2, (paths[old].history << 1) | input};
        };
        for (unsigned leaf = 0; leaf < current.size(); ++leaf) {
            const unsigned input = leaf & 1, less = leaf >> 1;
            const auto a = candidate(less, input), b = candidate(less + 32, input);
            current[leaf] = a.score >= b.score ? a : b;
        }
        const auto best = std::max_element(current.begin(), current.end(),
                                           [](const Path& a, const Path& b) { return a.score < b.score; });
        const auto value = best->history;
        const auto scale = best->score;
        const auto limit = std::abs(first) + std::abs(second);
        confidence += .025f * ((limit > .1f ? std::max(0.f, scale) / limit : 0) - confidence);
        for (auto& path : current) path.score -= scale;
        paths = current;
        if (count < traceback) { ++count; return -1; }

        pending = (pending << 1) | ((value >> traceback) & 1);
        if ((pending & 7) != 1) return -1;
        const auto letter = mfskCode(pending >> 1);
        pending = 1;
        return letter;
    }

    std::array<int, 2> push(const SoftBits& stripe) {
        interleave[position] = stripe;
        SoftBits delay;
        for (unsigned i = 0; i < delay.size(); ++i)
            delay[i] = interleave[(position + historyLength - (3 - i) * 10) % historyLength][i];
        position = (position + 1) % historyLength;
        return {step(delay[0], delay[1]), step(delay[2], delay[3])};
    }
};

struct OliviaLane {
    std::array<std::array<float, 5>, 64> symbols{};
    unsigned position = 0, filled = 0;

    void add(const std::array<float, 5>& symbol) {
        symbols[position] = symbol;
        position = (position + 1) % symbols.size();
        filled = std::min(filled + 1, 64U);
    }

    float read(std::array<int, 5>& characters) const {
        constexpr std::uint64_t scramble = 0xe257e6d0291574ec;
        if (filled < symbols.size()) return 0;
        float confidence = 1;
        for (unsigned c = 0; c < characters.size(); ++c) {
            std::array<float, 64> walsh;
            float energy = 0;
            for (unsigned t = 0; t < walsh.size(); ++t) {
                const auto chip = symbols[(position + t) & 63][(c + t) % characters.size()];
                walsh[t] = scramble & (1ULL << ((13 * c + t) & 63)) ? -chip : chip;
                energy += std::abs(chip);
            }
            if (energy < 16) return 0;
            for (unsigned span = 1; span < walsh.size(); span *= 2) {
                for (unsigned group = 0; group < walsh.size(); group += 2 * span) {
                    for (unsigned p = group; p < group + span; ++p) {
                        const float a = walsh[p], b = walsh[p + span];
                        walsh[p] = a + b;
                        walsh[p + span] = b - a;
                    }
                }
            }
            const auto peak = std::max_element(walsh.begin(), walsh.end(),
                [](float a, float b) { return std::abs(a) < std::abs(b); });
            characters[c] = (peak - walsh.begin()) + (*peak < 0 ? 64 : 0);
            confidence = std::min(confidence, std::abs(*peak) / energy);
            if (confidence < .66f) break;
        }
        return confidence;
    }
};

template<typename T>
struct Lanes : Psram<Lanes<T>> {
    std::array<T, phases> values{};
};
} // namespace keyboard_detail

struct KeyboardFskStream::Impl : keyboard_detail::Psram<KeyboardFskStream::Impl> {
    const Sink sink;
    void* const context;
    const bool mfsk, olivia;
    const int tones, symbol, width, step;
    std::array<float, keyboard_detail::tonesMax> coefficients{};
    std::array<float, 2 * keyboard_detail::symbolMax> pcm{};
    std::unique_ptr<keyboard_detail::Lanes<keyboard_detail::OliviaLane>> oliviaLanes;
    std::unique_ptr<keyboard_detail::Lanes<keyboard_detail::MfskFec>> mfskLanes;
    int mfskLock = -1;
    unsigned code = 0, nibbles = 0, active = 0;
    int head = 0, tone = -1, last = -1, poor = 0;
    std::uint64_t cursor = 0, rows = 0, next = 0, lastEdge = 0;
    std::uint64_t oliviaOutput = 0;

    Impl(KeyboardFskMode mode, float center, Sink cb, void* user, bool reverse) :
        sink(cb), context(user), mfsk(mode == KeyboardFskMode::Mfsk16),
        olivia(mode == KeyboardFskMode::Olivia32_1000),
        tones(olivia ? 32 : mfsk ? 16 : 18), symbol(olivia ? 384 : mode == KeyboardFskMode::Domino11 ? 1115 : 768),
        width(symbol * 3 / 4), step(symbol / keyboard_detail::phases) {
        const float spacing = olivia ? 31.25f : mode == KeyboardFskMode::Domino11 ? 11025.f / 1024 : 15.625f;
        if (olivia) oliviaLanes = std::make_unique<keyboard_detail::Lanes<keyboard_detail::OliviaLane>>();
        if (mfsk) mfskLanes = std::make_unique<keyboard_detail::Lanes<keyboard_detail::MfskFec>>();
        constexpr float tau = 6.28318530718f;
        for (int i = 0; i < tones; ++i)
            coefficients[i] = 2 * std::cos(tau * (center + (i - .5f * (tones - 1)) *
                                                 (reverse ? -spacing : spacing)) / sampleRate);
    }

    void oliviaSymbol(const std::array<float, keyboard_detail::tonesMax>& energy, bool signal) {
        std::array<float, 5> soft{};
        if (signal) {
            for (unsigned i = 0; i < soft.size(); ++i) {
                std::array<float, 2> highest{};
                for (int bin = 0; bin < tones; ++bin) {
                    auto value = bin ^ (bin >> 1);
                    value ^= value >> 2;
                    value ^= value >> 4;
                    auto& peak = highest[(value >> i) & 1];
                    peak = std::max(peak, energy[bin]);
                }
                soft[i] = std::clamp(std::log((highest[0] + .02f) / (highest[1] + .02f)), -5.f, 5.f);
            }
        }
        auto& lane = oliviaLanes->values[rows % keyboard_detail::phases];
        lane.add(soft);
        if (oliviaOutput && rows - oliviaOutput < 62 * keyboard_detail::phases) return;
        std::array<int, 5> result{};
        if (lane.read(result) < .66f) return;
        oliviaOutput = rows;
        for (const int value : result) emit(value);
    }

    void emit(int value) {
        if (value >= 32 && value < 127) sink(context, char(value));
        else if (value == '\r' || value == '\n') sink(context, '\n');
    }

    void mfskSymbol(const std::array<float, keyboard_detail::tonesMax>& energy, bool signal) {
        using namespace keyboard_detail;
        SoftBits soft{};
        if (signal) {
            for (unsigned i = 0; i < soft.size(); ++i) {
                std::array<float, 2> highest{};
                for (int bin = 0; bin < tones; ++bin) {
                    const auto value = bin ^ (bin >> 1) ^ (bin >> 2) ^ (bin >> 3);
                    auto& peak = highest[(value >> (3 - i)) & 1];
                    peak = std::max(peak, energy[bin]);
                }
                soft[i] = std::clamp(std::log((highest[0] + .1f) / (highest[1] + .1f)), -5.f, 5.f);
            }
        }
        const auto phase = int(rows % phases);
        auto& lane = mfskLanes->values[phase];
        for (const int value : lane.push(soft)) {
            if (mfskLock == phase) emit(value);
            if (mfskLock < 0 && ((value >= 32 && value < 127) || value == 10 || value == 13)) {
                if (lane.buffered < lane.staging.size()) lane.staging[lane.buffered++] = char(value);
                ++lane.valid;
            }
        }
        if (mfskLock < 0 && signal && lane.valid >= 3 && lane.confidence > .86f) {
            mfskLock = phase;
            for (unsigned i = 0; i < lane.buffered; ++i) emit(lane.staging[i]);
        }
    }

    void decodeDomino(int winner) {
        using namespace keyboard_detail;
        if (last >= 0) {
            const auto nibble = (winner - last + tones - 2) % tones;
            if (nibble >= 0 && nibble < 8) {
                if (nibbles && nibbles <= 3 && active >= 3)
                    emit(dominoCode(code << (4 * (3 - nibbles))));
                nibbles = 1;
                code = nibble;
            } else if (nibble >= 8 && nibble < 16 && nibbles && nibbles < 3) {
                ++nibbles;
                code = (code << 4) | nibble;
            } else nibbles = 0;
        }
        last = winner;
    }

    void loseLock() {
        tone = last = -1;
        next = lastEdge = 0;
        active = code = nibbles = 0;
        mfskLock = -1;
        if (mfskLanes) {
            for (auto& lane : mfskLanes->values) lane = {};
        }
    }

    void analyze() {
        ++rows;
        std::array<float, keyboard_detail::tonesMax> energy{};
        int winner = 0;
        float second = 0, total = 0;
        for (int i = 0; i < tones; ++i) {
            float previous = 0, older = 0;
            const float c = coefficients[i];
            for (int k = 0; k < width; ++k) {
                const float value = pcm[head + k] + c * previous - older;
                older = previous;
                previous = value;
            }
            energy[i] = std::max(0.f, previous * previous + older * older - c * previous * older);
            total += energy[i];
            if (energy[i] > energy[winner]) {
                second = energy[winner];
                winner = i;
            } else if (i) second = std::max(second, energy[i]);
        }
        const float peak = energy[winner];
        const bool present = peak > 1 && peak > .30f * total;
        if (olivia) {
            oliviaSymbol(energy, present);
            return;
        }
        if (mfsk) {
            if (present) poor = 0;
            else if (++poor == 18 * keyboard_detail::phases) loseLock();
            mfskSymbol(energy, present);
            return;
        }
        if (!present) {
            if (++poor >= 3 * keyboard_detail::phases && tone >= 0) loseLock();
            return;
        }
        poor = 0;
        if (winner != tone && peak > 1.15f * second) {
            const bool realChange = tone < 0 || std::abs(winner - tone) > 1;
            if (realChange && (!lastEdge || rows - lastEdge >= 4)) {
                tone = winner;
                lastEdge = rows;
                next = rows + (active ? 3 : 1);
                active = std::min(active + 1, 4U);
            }
        }
        if (next && rows >= next) {
            decodeDomino(winner);
            next += keyboard_detail::phases;
        }
    }

    void input(std::int16_t sample) {
        pcm[head] = pcm[head + width] = sample / 32768.f;
        if (++head == width) head = 0;
        if (++cursor >= unsigned(width) && (cursor - width) % step == 0) analyze();
    }
};

KeyboardFskStream::KeyboardFskStream(KeyboardFskMode mode, float centerHz, Sink sink, void* context, bool reverse) {
    if (!sink || !(centerHz >= 250 && centerHz <= 4800)) throw std::invalid_argument("invalid keyboard FSK settings");
    impl_ = std::make_unique<Impl>(mode, centerHz, sink, context, reverse);
}

KeyboardFskStream::~KeyboardFskStream() = default;

void KeyboardFskStream::push(AudioView audio) {
    if (audio.rate != sampleRate || (!audio.samples && audio.count))
        throw std::invalid_argument("keyboard FSK requires 12 kHz PCM");
    for (std::size_t i = 0; i < audio.count; ++i) impl_->input(audio.samples[i]);
}

void KeyboardFskStream::reset() {
    impl_->loseLock();
    impl_->head = impl_->poor = 0;
    impl_->cursor = impl_->rows = 0;
    impl_->oliviaOutput = 0;
    if (impl_->oliviaLanes) {
        for (auto& lane : impl_->oliviaLanes->values) lane = {};
    }
}

bool KeyboardFskStream::syncing() const {
    if (impl_->olivia) return impl_->oliviaOutput && impl_->rows - impl_->oliviaOutput < keyboard_detail::phases * 70;
    if (impl_->mfsk) return impl_->mfskLock >= 0 && impl_->poor < 8 * keyboard_detail::phases;
    return impl_->active >= 3 && impl_->poor < 8;
}

} // namespace ats
