#include "wspr_decoder.h"
#include "../../third_party/ft8_lib/fft/kiss_fft.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <stdexcept>
#include <vector>

#if defined(ARDUINO_ARCH_ESP32)
#include <esp_heap_caps.h>
#endif

namespace ats {
namespace {

constexpr unsigned narrowRate = 375;
constexpr unsigned fftSize = 1024;
constexpr unsigned symbolSamples = 256;
constexpr unsigned hop = 64;
constexpr int firstBin = -275;
constexpr int bins = 550;
constexpr unsigned rowWidth = bins + 15;
constexpr unsigned historyRows = 768;
constexpr unsigned groupSize = 32;
constexpr float binHz = float(narrowRate) / fftSize;
constexpr float tau = 6.283185307179586f;
constexpr unsigned symbols = 162;
constexpr unsigned lastRow = (symbols - 1) * (symbolSamples / hop);
constexpr unsigned earlySymbols = 72;
constexpr unsigned earlyLastRow = 4 * (earlySymbols - 1);
constexpr char syncBits[] =
    "110000001000111000100101111000000010010100"
    "000010110011010001101000011010101010010010"
    "110001101010001000001001001110110011010001"
    "110000010100110000000110101100011000";
static_assert(sizeof(syncBits) == symbols + 1);
constexpr uint32_t polynomials[] = {0xf2d05351, 0xe4613c47};
constexpr int driftBins[] = {0, -8, 8, -16, 16};

void* allocate(std::size_t size) {
#if defined(ARDUINO_ARCH_ESP32)
    return heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
    return std::malloc(size);
#endif
}

constexpr char alphabet[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ ";

bool validPower(int power) {
    return power >= 0 && power <= 60 && (power % 10 == 0 || power % 10 == 3 || power % 10 == 7);
}

bool unpackBase(unsigned call, char (&field)[7]) {
    for (int i = 5; i >= 3; --i) {
        field[i] = alphabet[call % 27 + 10];
        call /= 27;
    }
    field[2] = char('0' + call % 10);
    call /= 10;
    if (call / 36 >= 37) return false;
    field[1] = alphabet[call % 36];
    field[0] = alphabet[call / 36];
    return true;
}

bool compoundCall(unsigned extension, const char* base, char (&call)[12]) {
    if (extension >= 60000) {
        const unsigned code = extension - 60000;
        if (code <= 35) std::snprintf(call, sizeof(call), "%s/%c", base, alphabet[code]);
        else if (code <= 125) std::snprintf(call, sizeof(call), "%s/%u", base, code - 26);
        else return false;
        return true;
    }
    if (extension >= 37 * 37 * 37) return false;
    char field[4]{};
    for (int i = 2; i >= 0; --i) {
        field[i] = alphabet[extension % 37];
        extension /= 37;
    }
    const char* prefix = field + std::strspn(field, " ");
    if (!*prefix || std::strchr(prefix, ' ')) return false;
    std::snprintf(call, sizeof(call), "%s/%s", prefix, base);
    return true;
}

bool unpack(uint64_t payload, WsprMessage& message, float sync) {
    const unsigned field = (payload >> 7) & 32767;
    const int kind = int(payload & 127) - 64;
    char callsign[7]{};
    if (!unpackBase(payload >> 22, callsign)) return false;
    const bool standard = validPower(kind);
    if (!standard && (sync < .29f || message.confidence < .91f)) return false;
    if (kind < 0) {
        const auto power = -kind - 1;
        if (!validPower(power)) return false;
        char locator[] = {callsign[5], callsign[0], callsign[1], callsign[2], callsign[3], callsign[4], 0};
        const auto letter = [](char ch, char last) { return ch >= 'A' && ch <= last; };
        const auto digit = [](char ch) { return ch >= '0' && ch <= '9'; };
        if (!letter(locator[0], 'R') || !letter(locator[1], 'R') || !digit(locator[2]) || !digit(locator[3]))
            return false;
        if (locator[4] == ' ' && locator[5] == ' ') locator[4] = 0;
        else if (!letter(locator[4], 'X') || !letter(locator[5], 'X')) return false;
        stationField(message.station.grid, locator);
        std::snprintf(message.text, sizeof(message.text), "<#%04X> %s %d", field, locator, power);
        return true;
    }
    const char* begin = callsign + (callsign[0] == ' ');
    char* end = callsign + 6;
    while (end > begin && end[-1] == ' ') *--end = 0;
    if (end - begin < 3 || std::find(begin, static_cast<const char*>(end), ' ') != end ||
        std::none_of(begin, static_cast<const char*>(end), [](char c) { return c >= 'A' && c <= 'Z'; }))
        return false;
    if (!standard) {
        const int lowDigit = kind % 10;
        const int extra = lowDigit - (lowDigit > 7 ? 7 : lowDigit > 3 ? 3 : 0);
        const int power = kind - extra;
        char call[12];
        if ((extra != 1 && extra != 2) || !validPower(power) ||
            !compoundCall(field + 32768 * (extra - 1), begin, call)) return false;
        if (stationCall(call)) stationField(message.station.sender, call);
        std::snprintf(message.text, sizeof(message.text), "%s %d", call, power);
        return true;
    }
    if (field >= 32400) return false;
    const int x = 179 - field / 180, y = field % 180;
    const char grid[] = {char('A' + x / 10), char('A' + y / 10), char('0' + x % 10), char('0' + y % 10), 0};
    if (stationCall(begin)) stationField(message.station.sender, begin);
    stationField(message.station.grid, grid);
    std::snprintf(message.text, sizeof(message.text), "%s %s %d", begin, grid, kind);
    return true;
}

} // namespace

struct WsprStream::Impl {
    struct Candidate {
        float rating;
        uint64_t row;
        int bin, drift;
    };
    struct Path {
        uint64_t payload;
        uint32_t state;
        float score;
    };
    static constexpr auto weaker = [](const Candidate& a, const Candidate& b) { return a.rating > b.rating; };
    Sink sink;
    void* context;
    static constexpr unsigned taps = 255;
    static constexpr unsigned decimation = sampleRate / narrowRate;
    std::array<int16_t, taps> pcm{};
    std::array<kiss_fft_cpx, taps> filter{};
    unsigned pcmCount = 0, narrowIndex = 0, untilSpectrum = symbolSamples;
    std::array<kiss_fft_cpx, symbolSamples> narrow{};
    std::array<kiss_fft_cpx, fftSize> fftInput{}, fftOutput;
    std::unique_ptr<void, decltype(&std::free)> fftMemory{nullptr, &std::free};
    kiss_fft_cfg fft;
    std::array<std::array<uint8_t, rowWidth>, historyRows> history;
    std::array<float, 256> amplitude{};
    std::array<std::array<int, symbols>, std::size(driftBins)> driftOffsets{};
    std::array<unsigned, symbols> deinterleave{};
    std::array<Path, 128> paths{}, nextPaths{};
    std::vector<Candidate> steady, drifting, tried;
    std::array<WsprMessage, 24> received{};
    unsigned receivedIndex = 0, receivedCount = 0;
    uint64_t rows = 0, nextStart = 0, groupStart = 0, earlyStart = 0;
    int nextBin = 0;
    bool testing = false;
    unsigned expired = 0;
    float strongest = 0, earlyEvidence = 0;

    static void* operator new(std::size_t size) {
        if (auto* memory = allocate(size)) return memory;
        throw std::bad_alloc();
    }

    static void operator delete(void* memory) noexcept { std::free(memory); }

    Impl(Sink callback, void* user) : sink(callback), context(user) {
        if (!sink) throw std::invalid_argument("missing WSPR result sink");
        std::size_t fftSizeBytes = 0;
        kiss_fft_alloc(fftSize, 0, nullptr, &fftSizeBytes);
        fftMemory.reset(allocate(fftSizeBytes));
        if (!fftMemory) throw std::bad_alloc();
        fft = kiss_fft_alloc(fftSize, 0, fftMemory.get(), &fftSizeBytes);
        if (!fft) throw std::bad_alloc();
        for (unsigned i = 0; i < taps; ++i) {
            const int position = int(i) - int(taps / 2);
            constexpr float cutoff = 284.0f / sampleRate;
            const float x = cutoff * position;
            const float sinc = position ? std::sin(tau * x / 2) / (tau * x / 2) : 1;
            const float magnitude = cutoff * sinc * (.5f + .5f * std::cos(tau * position / (taps + 1)));
            const float phase = -tau * (position % 8) / 8;
            filter[i] = {magnitude * std::cos(phase), magnitude * std::sin(phase)};
        }
        for (unsigned i = 0; i < amplitude.size(); ++i) amplitude[i] = std::exp2(i / 10.0f);
        for (unsigned d = 0; d < std::size(driftBins); ++d) {
            for (unsigned i = 0; i < symbols; ++i)
                driftOffsets[d][i] = std::lround(float(driftBins[d]) * (float(i) / (symbols - 1) - .5f));
        }
        unsigned unpacked = 0;
        for (unsigned i = 0; i < 256; ++i) {
            unsigned reverse = 0;
            for (unsigned b = 0; b < 8; ++b) reverse = (reverse << 1) | ((i >> b) & 1);
            if (reverse < symbols) deinterleave[unpacked++] = reverse;
        }
        steady.reserve(192);
        drifting.reserve(96);
        tried.reserve(steady.capacity() + drifting.capacity());
    }

    void spectrum() {
        for (unsigned i = 0; i < symbolSamples; ++i) fftInput[i] = narrow[(narrowIndex + i) % symbolSamples];
        kiss_fft(fft, fftInput.data(), fftOutput.data());
        auto& row = history[rows++ % historyRows];
        for (unsigned i = 0; i < rowWidth; ++i) {
            const auto v = fftOutput[(fftSize + firstBin + i) % fftSize];
            const float power = v.r * v.r + v.i * v.i;
            row[i] = power <= 1 ? 0 : uint8_t(std::min(255.0f, std::round(5 * std::log2(power))));
        }
    }

    void append(AudioView audio) {
        for (std::size_t pos = 0; pos < audio.count;) {
            const auto count = std::min<std::size_t>(audio.count - pos, taps - pcmCount);
            std::copy_n(audio.samples + pos, count, pcm.begin() + pcmCount);
            pcmCount += count;
            pos += count;
            if (pcmCount != taps) continue;
            kiss_fft_cpx value{};
            for (unsigned i = 0; i < taps; ++i) {
                value.r += pcm[i] * filter[i].r;
                value.i += pcm[i] * filter[i].i;
            }
            narrow[narrowIndex++ % symbolSamples] = value;
            if (--untilSpectrum == 0) {
                spectrum();
                untilSpectrum = hop;
            }
            std::memmove(pcm.data(), pcm.data() + decimation, (taps - decimation) * sizeof(pcm[0]));
            pcmCount -= decimation;
        }
    }

    static unsigned advanceRow(unsigned current, unsigned step) {
        const auto next = current + step;
        return next < historyRows ? next : next - historyRows;
    }

    float contrast(unsigned symbol, unsigned at, int base) const {
        const auto* row = history[at].data() + base;
        const float even = amplitude[row[0]] + amplitude[row[8]];
        const float odd = amplitude[row[4]] + amplitude[row[12]];
        return (syncBits[symbol] == '1' ? odd - even : even - odd) / (even + odd);
    }

    float measure(uint64_t start, int bin, unsigned drift, unsigned stride) const {
        float score = 0;
        unsigned row = start % historyRows;
        for (unsigned i = 0; i < symbols; i += stride) {
            score += contrast(i, row, bin + driftOffsets[drift][i]);
            row = advanceRow(row, 4 * stride);
        }
        return score / ((symbols + stride - 1) / stride);
    }

    void scanEarly() {
        float score = 0;
        const unsigned begin = earlyStart % historyRows;
        for (int bin = 0; bin < bins; bin += 3) {
            float first = 0, second = 0;
            unsigned a = begin, b = advanceRow(a, 4 * (earlySymbols / 2));
            for (unsigned i = 0; i < earlySymbols / 2; ++i) {
                first += contrast(i, a, bin);
                second += contrast(i + earlySymbols / 2, b, bin);
                a = advanceRow(a, 4);
                b = advanceRow(b, 4);
            }
            if (std::min(first, second) >= .31f * (earlySymbols / 2)) {
                const float pair = (first + second) / earlySymbols;
                if (pair >= .43f) score = std::max(score, pair);
            }
        }
        earlyEvidence = std::max(earlyEvidence * .8f, score);
        earlyStart += 2;
    }

    static void retain(std::vector<Candidate>& heap, Candidate candidate) {
        if (heap.size() == heap.capacity()) {
            if (candidate.rating <= heap.front().rating) return;
            std::pop_heap(heap.begin(), heap.end(), weaker);
            heap.back() = candidate;
        } else heap.push_back(candidate);
        std::push_heap(heap.begin(), heap.end(), weaker);
    }

    void scan() {
        const int stop = std::min(bins, nextBin + 24);
        for (int bin = nextBin; bin < stop; ++bin) {
            const float straight = measure(nextStart, bin, 0, 1);
            if (straight >= .23f) {
                retain(steady, {straight, nextStart, bin, 0});
                strongest = std::max(strongest, straight);
            }
            if (bin % 2 || bin < 8 || bin >= bins - 8) continue;
            for (unsigned drift = 1; drift < std::size(driftBins); ++drift) {
                const float coarse = measure(nextStart, bin, drift, 3);
                if (coarse < .32f) continue;
                const float score = measure(nextStart, bin, drift, 1);
                if (score >= .27f) {
                    retain(drifting, {score, nextStart, bin, int(drift)});
                    strongest = std::max(strongest, score);
                }
            }
        }
        nextBin = stop;
        if (nextBin == bins) {
            nextBin = 0;
            ++nextStart;
        }
    }

    float fec(const std::array<float, symbols>& soft, uint64_t& payload) {
        float energy = 0;
        unsigned active = 1;
        paths[0] = {};
        for (unsigned i = 0; i < symbols; i += 2) {
            const float a = soft[deinterleave[i]], b = soft[deinterleave[i + 1]];
            energy += std::abs(a) + std::abs(b);
            unsigned count = 0;
            const unsigned branches = i < 100 ? 2 : 1;
            for (unsigned p = 0; p < active; ++p) {
                const auto parent = paths[p];
                for (unsigned bit = 0; bit < branches; ++bit) {
                    const uint32_t state = (parent.state << 1) | bit;
                    const auto score = parent.score +
                        (__builtin_parity(state & polynomials[0]) ? a : -a) +
                        (__builtin_parity(state & polynomials[1]) ? b : -b);
                    nextPaths[count++] = {i < 100 ? (parent.payload << 1) | bit : parent.payload, state, score};
                }
            }
            active = std::min(64U, count);
            if (active < count) {
                std::nth_element(nextPaths.begin(), nextPaths.begin() + active, nextPaths.begin() + count,
                                 [](const Path& a, const Path& b) { return a.score > b.score; });
            }
            std::copy_n(nextPaths.begin(), active, paths.begin());
        }
        const auto best = std::max_element(paths.begin(), paths.begin() + active,
                                           [](const Path& a, const Path& b) { return a.score < b.score; });
        payload = best->payload;
        return energy > 0 ? best->score / energy : 0;
    }

    void decode(Candidate candidate) {
        if (candidate.row + historyRows < rows ||
            std::any_of(tried.begin(), tried.end(), [&](const Candidate& prior) {
                return prior.drift == candidate.drift && std::abs(prior.bin - candidate.bin) <= 7 &&
                       std::abs(int64_t(prior.row) - int64_t(candidate.row)) <= 5;
            })) return;
        tried.push_back(candidate);
        if (candidate.drift != 0) {
            const int original = candidate.bin;
            for (int shift : {-1, 1}) {
                const float sync = measure(candidate.row, original + shift, candidate.drift, 1);
                if (sync > candidate.rating) {
                    candidate.bin = original + shift;
                    candidate.rating = sync;
                }
            }
        }
        std::array<float, symbols> soft{};
        for (unsigned i = 0; i < symbols; ++i) {
            const auto& row = history[(candidate.row + 4 * i) % historyRows];
            const int base = candidate.bin + driftOffsets[candidate.drift][i] + (syncBits[i] == '1' ? 4 : 0);
            const float a = amplitude[row[base]], b = amplitude[row[base + 8]];
            soft[i] = (b - a) / (b + a);
        }
        uint64_t payload;
        WsprMessage message;
        message.confidence = fec(soft, payload);
        if (message.confidence <= (candidate.drift == 0 ? .82f : .87f) ||
            !unpack(payload, message, candidate.rating)) return;
        message.startSeconds = (double(candidate.row) * hop + double(taps / 2) / decimation) / narrowRate;
        message.audioHz = 1500 + (firstBin + candidate.bin + 6) * binHz;
        message.driftHz = driftBins[candidate.drift] * binHz;
        message.sync = candidate.rating;
        if (std::any_of(received.begin(), received.begin() + receivedCount, [&](const WsprMessage& prior) {
                return std::abs(prior.startSeconds - message.startSeconds) < 12 &&
                       std::abs(prior.audioHz - message.audioHz) < 3 &&
                       std::strcmp(prior.text, message.text) == 0;
            })) return;
        received[receivedIndex++ % received.size()] = message;
        receivedCount = std::min<unsigned>(receivedCount + 1, received.size());
        sink(context, message);
    }

    void clearGroup() {
        steady.clear();
        drifting.clear();
        tried.clear();
        groupStart = nextStart;
        testing = false;
        strongest = 0;
    }

    bool work(bool end) {
        if (testing) {
            if (!steady.empty() || !drifting.empty()) {
                auto& list = drifting.empty() || (!steady.empty() && steady.back().rating >= drifting.back().rating)
                    ? steady : drifting;
                const auto candidate = list.back();
                list.pop_back();
                decode(candidate);
                return true;
            }
            clearGroup();
        }
        if (rows > nextStart + historyRows) {
            const auto start = rows - historyRows;
            expired += start - nextStart;
            nextStart = start;
            nextBin = 0;
            clearGroup();
        }
        if (nextStart - groupStart == groupSize || (end && rows <= nextStart + lastRow && nextStart > groupStart)) {
            std::sort(steady.begin(), steady.end(), [](const Candidate& a, const Candidate& b) { return a.rating < b.rating; });
            std::sort(drifting.begin(), drifting.end(), [](const Candidate& a, const Candidate& b) { return a.rating < b.rating; });
            testing = true;
            return true;
        }
        if (rows > nextStart + lastRow) {
            scan();
            return true;
        }
        if (rows > earlyStart + historyRows) earlyStart = rows - historyRows;
        if (rows <= earlyStart + earlyLastRow) return false;
        scanEarly();
        return true;
    }
};

WsprStream::WsprStream(Sink sink, void* context) : impl_(std::make_unique<Impl>(sink, context)) {}
WsprStream::~WsprStream() = default;

void WsprStream::push(AudioView audio) {
    if (audio.rate != sampleRate || (audio.count && !audio.samples)) throw std::invalid_argument("WSPR needs 12000 Hz PCM");
    impl_->append(audio);
}

void WsprStream::reset() {
    auto& wspr = *impl_;
    wspr.pcmCount = wspr.narrowIndex = wspr.nextBin = wspr.receivedIndex = wspr.receivedCount = 0;
    wspr.untilSpectrum = symbolSamples;
    wspr.rows = wspr.nextStart = wspr.earlyStart = 0;
    wspr.expired = 0;
    wspr.earlyEvidence = 0;
    wspr.clearGroup();
}

bool WsprStream::work(bool endOfInput) { return impl_->work(endOfInput); }
unsigned WsprStream::collectedSeconds() const { return std::min(frameSeconds, unsigned(impl_->rows * hop / narrowRate)); }
bool WsprStream::searching() const {
    return impl_->testing || impl_->nextStart - impl_->groupStart == groupSize ||
           impl_->rows > impl_->nextStart + lastRow || impl_->rows > impl_->earlyStart + earlyLastRow;
}
float WsprStream::syncEvidence() const { return std::max(impl_->strongest, impl_->earlyEvidence); }
unsigned WsprStream::expiredStarts() const { return impl_->expired; }

} // namespace ats
