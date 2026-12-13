#include "mt63_decoder.h"

#include "../../third_party/ft8_lib/fft/kiss_fftr.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstdlib>
#include <stdexcept>
#ifdef ARDUINO_ARCH_ESP32
#include <esp_heap_caps.h>
#endif

namespace ats {
namespace mt63_detail {

constexpr int tones = 64;
constexpr int fftSize = 3072;
constexpr int symbol = 1200;
constexpr int phases = 4;
constexpr int step = symbol / phases;
constexpr double tau = 6.283185307179586;
using Phase = std::complex<float>;
using Carriers = std::array<Phase, tones>;
using Chips = std::array<float, tones>;

template<typename T>
struct Free {
    void operator()(T* ptr) const { std::free(ptr); }
};

template<typename T>
std::unique_ptr<T[], Free<T>> allocate(std::size_t count) {
#ifdef ARDUINO_ARCH_ESP32
    auto* memory = heap_caps_malloc(count * sizeof(T), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
    auto* memory = std::malloc(count * sizeof(T));
#endif
    if (!memory) throw std::bad_alloc();
    return std::unique_ptr<T[], Free<T>>(static_cast<T*>(memory));
}

void walsh(Chips& chips) {
    for (unsigned span = 1; span < chips.size(); span *= 2) {
        for (unsigned group = 0; group < chips.size(); group += 2 * span) {
            for (unsigned i = group; i < group + span; ++i) {
                const float a = chips[i], b = chips[i + span];
                chips[i] = a + b;
                chips[i + span] = b - a;
            }
        }
    }
}

} // namespace mt63_detail

struct Mt63Stream::Impl {
    using Tones = mt63_detail::Carriers;
    using Chips = mt63_detail::Chips;
    const Sink sink;
    void* const context;
    const int firstBin, depth, historySize;
    std::unique_ptr<float[], mt63_detail::Free<float>> pcm, scratch, taper;
    std::unique_ptr<kiss_fft_cpx[], mt63_detail::Free<kiss_fft_cpx>> fft;
    std::unique_ptr<std::uint8_t[], mt63_detail::Free<std::uint8_t>> fftStorage;
    std::unique_ptr<Chips[], mt63_detail::Free<Chips>> history;
    kiss_fftr_cfg transform = nullptr;
    std::array<Tones, mt63_detail::phases * 2 + 1> vectors{};
    Tones rotate{};
    std::array<unsigned, mt63_detail::tones> delays{};
    std::size_t head = 0;
    std::uint64_t cursor = 0, rows = 0, lastOutput = 0, syncUntil = 0;
    std::array<unsigned, mt63_detail::phases> consistent{};
    int lock = -1;

    Impl(float center, bool extended, Sink callback, void* user) :
        sink(callback), context(user), firstBin(std::lround((center - 500) * mt63_detail::fftSize / sampleRate)),
        depth(extended ? 64 : 32), historySize((depth + 1) * mt63_detail::phases),
        pcm(mt63_detail::allocate<float>(mt63_detail::fftSize)), scratch(mt63_detail::allocate<float>(mt63_detail::fftSize)),
        taper(mt63_detail::allocate<float>(mt63_detail::fftSize)),
        fft(mt63_detail::allocate<kiss_fft_cpx>(mt63_detail::fftSize / 2 + 1)),
        history(mt63_detail::allocate<Chips>(historySize)) {
        using namespace mt63_detail;
        std::size_t bytes = 0;
        kiss_fftr_alloc(fftSize, 0, nullptr, &bytes);
        fftStorage = allocate<std::uint8_t>(bytes);
        transform = kiss_fftr_alloc(fftSize, 0, fftStorage.get(), &bytes);
        if (!transform) throw std::bad_alloc();
        std::fill_n(history.get(), historySize, Chips{});
        unsigned delay = 0;
        for (int i = 0; i < tones; ++i) {
            const auto angle = -mt63_detail::tau * ((firstBin + i * 4) * symbol % fftSize) / fftSize;
            rotate[i] = std::polar(1.f, float(angle));
            delays[i] = delay;
            delay = (delay + (extended ? i + 1 : 4 + i % 4)) % depth;
        }
        for (int i = 0; i < fftSize; ++i) {
            const float distance = (i - fftSize / 2.f) / 370.f;
            taper[i] = std::exp(-.5f * distance * distance);
        }
    }

    void observe() {
        using namespace mt63_detail;
        const auto write = rows % vectors.size();
        for (int i = 0; i < fftSize; ++i) {
            const auto idx = head + i < fftSize ? head + i : head + i - fftSize;
            scratch[i] = pcm[idx] * taper[i];
        }
        kiss_fftr(transform, scratch.get(), fft.get());
        for (int i = 0; i < tones; ++i) {
            const auto at = fft[firstBin + i * 4];
            vectors[write][i] = {at.r, at.i};
        }
        if (rows < phases * 3 / 2) return;

        Tones differential;
        Phase common{};
        for (int i = 0; i < tones; ++i) {
            const auto index = (rows - (i & 1 ? 0 : phases / 2)) % vectors.size();
            const auto prior = (index + vectors.size() - phases) % vectors.size();
            auto d = vectors[index][i] * std::conj(vectors[prior][i]) * rotate[i];
            const auto magnitude = std::abs(d);
            if (magnitude > .1f) d /= magnitude;
            else d = {};
            differential[i] = d;
            common += d * d;
        }
        const auto correction = std::polar(1.f, -.5f * std::arg(common));
        auto& evidence = consistent[rows % phases];
        evidence = std::abs(common) >= 29 ? std::min(evidence + 1, 4U) : 0;
        if (evidence == 4) syncUntil = rows + phases * 8;
        auto& current = history[rows % historySize];
        for (int i = 0; i < tones; ++i) current[i] = std::real(differential[i] * correction);
        if (rows < unsigned(depth * phases)) return;
        if (lock >= 0 && rows % phases != unsigned(lock) && rows - lastOutput < 8 * phases) return;

        Chips word;
        for (int i = 0; i < tones; ++i)
            word[i] = history[(rows - delays[i] * phases) % historySize][i];
        walsh(word);
        const auto peak = std::max_element(word.begin(), word.end(),
            [](float a, float b) { return std::abs(a) < std::abs(b); });
        if (std::abs(*peak) < 33 || std::abs(common) < 12) return;
        unsigned code = (peak - word.begin()) + (*peak > 0 ? 64 : 0);
        if (!(code == 0 || code == 10 || code == 13 || (code >= 32 && code < 127))) return;
        lock = rows % phases;
        lastOutput = rows;
        if (code) sink(context, code == 13 ? '\n' : char(code));
    }
};

Mt63Stream::Mt63Stream(float centerHz, bool longInterleave, Sink sink, void* context) {
    if (!sink || !(centerHz >= 600 && centerHz <= 4500)) throw std::invalid_argument("invalid MT63 audio center");
    impl_ = std::make_unique<Impl>(centerHz, longInterleave, sink, context);
}

Mt63Stream::~Mt63Stream() = default;

void Mt63Stream::push(AudioView audio) {
    using namespace mt63_detail;
    if (audio.rate != sampleRate || (!audio.samples && audio.count)) throw std::invalid_argument("MT63 needs 12 kHz PCM");
    auto& receiver = *impl_;
    for (std::size_t i = 0; i < audio.count; ++i) {
        receiver.pcm[receiver.head] = audio.samples[i] / 32768.f;
        if (++receiver.head == fftSize) receiver.head = 0;
        if (++receiver.cursor >= fftSize && (receiver.cursor - fftSize) % step == 0) {
            receiver.observe();
            ++receiver.rows;
        }
    }
}

void Mt63Stream::reset() {
    impl_->head = impl_->cursor = impl_->rows = impl_->lastOutput = 0;
    impl_->syncUntil = 0;
    impl_->consistent = {};
    impl_->lock = -1;
    std::fill_n(impl_->history.get(), impl_->historySize, mt63_detail::Chips{});
}

bool Mt63Stream::syncing() const {
    return impl_->rows < impl_->syncUntil ||
           (impl_->lock >= 0 && impl_->rows - impl_->lastOutput < mt63_detail::phases * 8);
}

} // namespace ats
