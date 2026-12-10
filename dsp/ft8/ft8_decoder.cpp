#include "ft8_decoder.h"

#include "../../third_party/ft8_lib/common/monitor.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>
#ifdef ARDUINO_ARCH_ESP32
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#endif

namespace ats {

namespace {

constexpr int maxCandidates = 200;
constexpr int minSyncScore = 10;
constexpr std::size_t symbolSamples = Ft8Decoder::sampleRate * 160 / 1000;
static_assert(Ft8Decoder::minSamples == FT8_NN * symbolSamples);
static_assert(FtDriftRetry{}.likelihood.size() == FTX_LDPC_N);

float snrIn2500Hz(const monitor_t& monitor, const ftx_candidate_t& candidate) {
    const auto& wf = monitor.wf;
    const bool ft8 = wf.protocol == FTX_PROTOCOL_FT8;
    const int groups = ft8 ? FT8_NUM_SYNC : FT4_NUM_SYNC;
    const int symbols = ft8 ? FT8_LENGTH_SYNC : FT4_LENGTH_SYNC;
    const int spacing = ft8 ? FT8_SYNC_OFFSET : FT4_SYNC_OFFSET;
    float signal = 0, noise = 0;
    int observed = 0;
    for (int group = 0; group < groups; ++group) {
        for (int i = 0; i < symbols; ++i) {
            const int block = candidate.time_offset + group * spacing + i + (ft8 ? 0 : 1);
            if (block < 0 || block >= wf.num_blocks) continue;
            const auto* bins = wf.mag + block * wf.block_stride +
                (candidate.time_sub * wf.freq_osr + candidate.freq_sub) * wf.num_bins;
            const int tone = candidate.freq_offset + (ft8 ? kFT8_Costas_pattern[i] : kFT4_Costas_pattern[group][i]);
            std::array<float, 24> surroundings{};
            int count = 0;
            for (int distance = 10; distance < 22; ++distance) {
                if (tone >= distance) surroundings[count++] = WF_ELEM_MAG(bins[tone - distance]);
                if (tone + distance < wf.num_bins) surroundings[count++] = WF_ELEM_MAG(bins[tone + distance]);
            }
            if (count < 4) continue;
            auto median = surroundings.begin() + count / 2;
            std::nth_element(surroundings.begin(), median, surroundings.begin() + count);
            const float floor = std::pow(10.0f, *median / 10.0f) / std::log(2.0f);
            signal += std::pow(10.0f, WF_ELEM_MAG(bins[tone]) / 10.0f) - floor;
            noise += floor;
            ++observed;
        }
    }
    if (observed < 4 || !(signal > 0) || !(noise > 0)) return std::numeric_limits<float>::quiet_NaN();
    // The Hann window has an equivalent noise bandwidth of 1.5 FFT bins.
    const float enbw = 1.5f * Ft8Decoder::sampleRate / monitor.nfft;
    return 10.0f * std::log10(signal / noise * enbw / 2500.0f);
}

} // namespace

struct Ft8Decoder::State {
    monitor_t monitor{};
    std::array<float, symbolSamples> symbol{};
    std::size_t samples = 0;
    const std::size_t windowSamples;
    const std::size_t requiredSamples;

    explicit State(FtProtocol protocol)
        : windowSamples(protocol == FtProtocol::Ft2 ? 45000 : (protocol == FtProtocol::Ft4 ? 90000 : maxSamples)),
          requiredSamples(protocol == FtProtocol::Ft2 ? FT4_NN * 288 :
                          (protocol == FtProtocol::Ft4 ? FT4_NN * 576 : minSamples)) {
        const auto mode = protocol == FtProtocol::Ft8 ? FTX_PROTOCOL_FT8 : FTX_PROTOCOL_FT4;
        // FT2 (3.75 s variant) uses the FT4 frame with half its symbol and slot duration.
        const auto scale = protocol == FtProtocol::Ft2 ? 0.5f : 1.0f;
        const monitor_config_t config{200.0f, 3000.0f, sampleRate, 2, 2, mode, scale};
        if (!monitor_init(&monitor, &config)) {
            throw std::bad_alloc();
        }
    }

    ~State() { monitor_free(&monitor); }
};

Ft8Decoder::Ft8Decoder(FtProtocol protocol) : state_(std::make_unique<State>(protocol)) {}
Ft8Decoder::~Ft8Decoder() = default;

void Ft8Decoder::reset() {
    monitor_reset(&state_->monitor);
    state_->samples = 0;
}

void Ft8Decoder::append(const std::int16_t* samples, std::size_t count) {
    if ((count != 0 && samples == nullptr) || count > state_->windowSamples - state_->samples) {
        throw std::invalid_argument("PCM exceeds the FT slot or the input pointer is invalid");
    }
    auto& state = *state_;
    const auto block = static_cast<std::size_t>(state.monitor.block_size);
    std::size_t offset = state.samples % block;
    for (std::size_t i = 0; i < count; ++i) {
        state.symbol[offset++] = samples[i] / 32768.0f;
        if (offset == block) {
            monitor_process(&state.monitor, state.symbol.data());
            offset = 0;
        }
    }
    state.samples += count;
}

std::vector<Ft8Message> Ft8Decoder::decode(bool estimateSnr) const {
    if (state_->samples < state_->requiredSamples) {
        throw std::invalid_argument("PCM window is shorter than one complete FT transmission");
    }
    return analyze(estimateSnr, FtDepth::Normal, false);
}

std::size_t Ft8Decoder::samplesUntilSearch() const {
    const auto& monitor = state_->monitor;
    const auto capacity = static_cast<std::size_t>(monitor.wf.max_blocks) * monitor.block_size;
    return capacity - std::min(capacity, state_->samples);
}

std::size_t Ft8Decoder::bufferedSamples() const {
    return state_->samples;
}

std::optional<Ft8Message> FtDriftRetry::decode(bool (*cancel)(void*), void* context) {
    ftx_message_t payload{};
    ftx_decode_status_t status{};
    if (!ftx_decode_likelihood(ft8 ? FTX_PROTOCOL_FT8 : FTX_PROTOCOL_FT4,
                               likelihood.data(), 32, &payload, &status, cancel, context)) return std::nullopt;
    char text[FTX_MAX_MESSAGE_LENGTH]{};
    ftx_message_offsets_t offsets{};
    if (ftx_message_decode(&payload, nullptr, text, &offsets) != FTX_MESSAGE_RC_OK) return std::nullopt;
    return Ft8Message{audioHz, offsetSeconds, syncScore, text, snrDb};
}

std::vector<Ft8Message> Ft8Decoder::search(FtDepth depth, bool enabled, FtDriftRetries* retries) {
    if (retries) retries->count = 0;
    if (samplesUntilSearch()) return {};

    auto messages = enabled ? analyze(true, depth, true, retries) : std::vector<Ft8Message>{};
    auto& monitor = state_->monitor;
    auto& wf = monitor.wf;
    // Keep a complete signal plus the analysis margin for the next group of starts.
    // The FFT's input history stays continuous when the magnitude rows move.
    const int retained = static_cast<int>(state_->requiredSamples / monitor.block_size) + 1;
    const int advance = wf.num_blocks - retained;
    std::memmove(wf.mag, wf.mag + advance * wf.block_stride,
                 retained * wf.block_stride * sizeof(wf.mag[0]));
    wf.num_blocks = retained;
    state_->samples = static_cast<std::size_t>(retained) * monitor.block_size;
    return messages;
}

std::vector<Ft8Message> Ft8Decoder::analyze(bool estimateSnr, FtDepth depth, bool completeFramesOnly,
                                           FtDriftRetries* retries) const {
    const auto& monitor = state_->monitor;
    const auto& waterfall = monitor.wf;
    const int candidateLimit = depth == FtDepth::Fast ? 64 : depth == FtDepth::Deep ? maxCandidates : 140;
    const int iterations = depth == FtDepth::Fast ? 15 : depth == FtDepth::Deep ? 40 : 25;
    const int score = depth == FtDepth::Deep ? 8 : minSyncScore;
    std::array<ftx_candidate_t, maxCandidates> candidates;
    const int lastComplete = waterfall.num_blocks - static_cast<int>(state_->requiredSamples / monitor.block_size) - 2;
    const int count = completeFramesOnly ?
        ftx_find_candidates_range(&waterfall, candidateLimit, candidates.data(), score, 0, lastComplete) :
        ftx_find_candidates(&waterfall, candidateLimit, candidates.data(), score);

    std::array<ftx_message_t, maxCandidates> decoded;
    auto decodedEnd = decoded.begin();
    std::vector<Ft8Message> messages;
    int driftRetries = depth == FtDepth::Deep ? 8 : 0;
    int preparationBudget = retries ? 4 : 0;
    for (int i = 0; i < count; ++i) {
#ifdef ARDUINO_ARCH_ESP32
        if (i % 8 == 0) vTaskDelay(1);
#endif
        const auto& candidate = candidates[i];
        const float hz = (monitor.min_bin + candidate.freq_offset +
                          static_cast<float>(candidate.freq_sub) / waterfall.freq_osr) / monitor.symbol_period;
        const float seconds = (candidate.time_offset +
                               static_cast<float>(candidate.time_sub) / waterfall.time_osr) * monitor.symbol_period;
        ftx_message_t payload{};
        ftx_decode_status_t status{};
        if (!ftx_decode_candidate(&waterfall, &candidate, iterations, &payload, &status)) {
            if (preparationBudget && retries->count < retries->jobs.size() &&
                candidate.score >= minSyncScore + 2 && status.ldpc_errors <= 24) {
                --preparationBudget;
                auto& job = retries->jobs[retries->count];
                float centerShift = 0;
                if (ftx_prepare_drift(&waterfall, &candidate, job.likelihood.data(), &centerShift)) {
                    job.endSample = state_->requiredSamples +
                        candidate.time_offset * monitor.block_size +
                        candidate.time_sub * monitor.block_size / waterfall.time_osr;
                    job.audioHz = hz + centerShift / (waterfall.freq_osr * monitor.symbol_period);
                    job.offsetSeconds = seconds;
                    job.syncScore = candidate.score;
                    job.snrDb = snrIn2500Hz(monitor, candidate);
                    job.ft8 = waterfall.protocol == FTX_PROTOCOL_FT8;
                    ++retries->count;
                }
            }
            if (!driftRetries || candidate.score < minSyncScore) continue;
            --driftRetries;
            if (!ftx_decode_with_drift(&waterfall, &candidate, iterations, &payload, &status)) continue;
        }
        const auto samePayload = [&payload](const ftx_message_t& other) {
            return std::memcmp(payload.payload, other.payload, sizeof(payload.payload)) == 0;
        };
        if (std::any_of(decoded.begin(), decodedEnd, samePayload)) {
            continue;
        }

        char text[FTX_MAX_MESSAGE_LENGTH]{};
        ftx_message_offsets_t offsets{};
        if (ftx_message_decode(&payload, nullptr, text, &offsets) != FTX_MESSAGE_RC_OK) {
            continue;
        }
        *decodedEnd++ = payload;
        const float snr = estimateSnr ? snrIn2500Hz(monitor, candidate) : std::numeric_limits<float>::quiet_NaN();
        messages.push_back({hz, seconds, candidate.score, text, snr});
    }
    return messages;
}

} // namespace ats
