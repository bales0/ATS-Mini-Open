#include "fm_channels.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <vector>

using namespace ats::localfm;

namespace {

constexpr double tau = 6.283185307179586;

void require(bool condition, const char* message) {
    if (condition) return;
    std::cerr << message << '\n';
    std::exit(1);
}

std::vector<std::uint32_t> encode(std::uint32_t hz, const std::vector<std::int16_t>& pcm,
                                  std::size_t block, std::size_t capacity) {
    std::vector<std::uint32_t> table(FmWaveform::tableWords), data(capacity), output;
    FmWaveform waveform;
    const auto carrier = channelCarrier(hz);
    require(waveform.configure(table.data(), table.size(), carrier.hz, 25000, carrier.inverted), "configure channel");
    for (std::size_t offset = 0; offset < pcm.size();) {
        const auto result = waveform.pack(pcm.data() + offset, std::min(block, pcm.size() - offset),
                                          data.data(), data.size());
        require(result.pcm > 0, "pack must advance with one frame of output space");
        offset += result.pcm;
        output.insert(output.end(), data.begin(), data.begin() + result.words);
    }
    require(output.size() == pcm.size() * FmWaveform::wordsPerSecond / FmWaveform::pcmRate, "packed word count");
    return output;
}

std::uint64_t fingerprint(const std::vector<std::uint32_t>& words) {
    std::uint64_t hash = 14695981039346656037ull;
    for (auto word : words) {
        for (unsigned byte = 0; byte < 4; ++byte) {
            hash = (hash ^ (word & 255)) * 1099511628211ull;
            word >>= 8;
        }
    }
    return hash;
}

// Mix the packed bit stream at the requested RF image. Ideal sample-and-hold
// contributes a fixed complex response at that frequency and cancels in the phase difference.
std::vector<double> demodulate(const std::vector<std::uint32_t>& words, std::uint32_t rf, unsigned period = 1600) {
    const double rate = double(FmWaveform::serialRate) / period;
    const auto rotation = std::polar(1.0, -tau * rf / FmWaveform::serialRate);
    std::complex<double> oscillator{1, 0}, sum{}, previous{};
    std::vector<double> output;
    unsigned n = 0;
    for (auto word : words) {
        for (unsigned bit = 0; bit < 32; ++bit) {
            sum += (word & (0x80000000u >> bit)) ? oscillator : -oscillator;
            oscillator *= rotation;
            if (++n % period == 0) {
                if (n > period) output.push_back(std::arg(sum * std::conj(previous)) * rate / tau);
                previous = sum;
                sum = {};
            }
        }
    }
    return output;
}

void checkChannels() {
    for (bool oirt : {false, true}) {
        const auto grid = channelGrid(oirt);
        require(grid.contains(defaultChannel(oirt)), "default stored channel");
        unsigned channels = 0;
        for (auto hz = grid.first; hz <= grid.last; hz += grid.step) {
            const auto carrier = channelCarrier(hz);
            require(carrier.hz > 25000 && carrier.hz + 25000 < FmWaveform::serialRate / 2, "DDS Nyquist bounds");
            require(carrier.inverted == oirt, "image polarity");
            require(2 * FmWaveform::serialRate + (oirt ? -std::int64_t(carrier.hz) : carrier.hz) == hz, "RF image");
            require(!channelCarrier(hz - 1).hz && !channelCarrier(hz + 1).hz, "off-grid frequencies");
            ++channels;
        }
        require(channels == (oirt ? 42u : 63u), "grid channel count");
    }
    require(!channelCarrier(0).hz && !channelCarrier(std::numeric_limits<std::uint32_t>::max()).hz, "extreme Hz inputs");
    for (std::uint32_t hz = 74000001; hz < 87500000; ++hz)
        require(!channelCarrier(hz).hz, "disallowed gap");
}

std::vector<std::int16_t> fixture(unsigned phase) {
    constexpr std::array<std::int16_t, 48> tone{
        0, 428, 848, 1254, 1638, 1995, 2317, 2600, 2838, 3028, 3165, 3249,
        3277, 3249, 3165, 3028, 2838, 2600, 2317, 1995, 1638, 1254, 848, 428,
        0, -428, -848, -1254, -1638, -1995, -2317, -2600, -2838, -3028, -3165, -3249,
        -3277, -3249, -3165, -3028, -2838, -2600, -2317, -1995, -1639, -1254, -848, -428
    };
    std::vector<std::int16_t> pcm(1920);
    for (unsigned i = 0; i < pcm.size(); ++i)
        pcm[i] = tone[(i + phase) % tone.size()];
    return pcm;
}

void checkSpectrum(std::uint32_t hz, unsigned phase) {
    const auto pcm = fixture(phase);
    const auto expected = encode(hz, pcm, pcm.size(), 50000);
    // Frozen from the same fixtures on the CCIR generator at 28190070.
    if (hz == 99100000)
        require(fingerprint(expected) == (phase == 0 ? 14608221009210617593ull : 16924939212467141851ull),
                "CCIR packed words differ from the reference");
    for (unsigned block : {1u, 48u, 383u})
        require(expected == encode(hz, pcm, block, 131), "phase across input and output boundaries");
    for (int level : {-32768, 0, 32767}) {
        const auto bits = encode(hz, std::vector<std::int16_t>(480, level), 48, 1250);
        // A shorter phase step keeps even a 50 kHz polarity error unambiguous.
        const auto expectedRf = std::lround(hz + 25000.0 * level / 32768);
        const auto samples = demodulate(bits, expectedRf, 200);
        double mean = 0;
        for (const auto sample : samples) mean += sample / samples.size();
        require(std::abs(mean) < 100, "constant PCM RF frequency and deviation polarity");
    }
    const auto samples = demodulate(expected, hz);
    // Drop the final incomplete audio period so the DFT bins are orthogonal.
    constexpr unsigned period = 25;
    const auto count = samples.size() / period * period;
    double fundamental = 0, harmonics = 0, noise = 0;
    for (unsigned bin = 1; bin <= 5; ++bin) {
        std::complex<double> sum{};
        for (std::size_t i = 0; i < count; ++i)
            sum += samples[i] * std::polar(1.0, -tau * bin * i / period);
        const auto amplitude = 2 * std::abs(sum) / count;
        if (bin == 1) fundamental = amplitude;
        else harmonics += amplitude * amplitude;
    }
    for (std::size_t i = 0; i < count; ++i) noise += samples[i] * samples[i] / count;
    const auto thd = std::sqrt(harmonics) / fundamental;
    const auto residual = std::sqrt(std::max(0.0, noise - (fundamental * fundamental + harmonics) / 2));
    std::cout << hz << " phase=" << phase << " deviation=" << fundamental << " thd=" << thd
              << " residual_hz=" << residual << " fingerprint=" << fingerprint(expected) << '\n';
    // At 70 MHz the nominal DDS frequency is exactly one quarter of the bit
    // clock. The aliased quantization products coincide with the selected image.
    if (hz != 70000000)
        require(std::abs(fundamental - 2500) < 150 && thd < .10 && residual < 250, "model audio spectrum");
}

} // namespace

int main() {
    checkChannels();
    FmWaveform waveform;
    std::vector<std::uint32_t> table(FmWaveform::tableWords);
    require(!waveform.configure(table.data(), table.size(), 25000, 25000), "carrier below deviation");
    require(!waveform.configure(table.data(), table.size(), FmWaveform::serialRate / 2 - 25000, 25000), "Nyquist guard");
    for (const auto hz : {65800000u, 70000000u, 70200000u, 74000000u, 99100000u})
        for (unsigned phase : {0u, 13u}) checkSpectrum(hz, phase);
}
