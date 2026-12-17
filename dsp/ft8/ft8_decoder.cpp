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

struct FtSyncTrack {
    int startTick = -1;
    int frequencyTick = 0;
    int driftTick = 0;
    int score = 0;
};

namespace {

constexpr int maxCandidates = 200;
constexpr int minSyncScore = 10;
constexpr std::size_t symbolSamples = Ft8Decoder::sampleRate * 160 / 1000;
static_assert(Ft8Decoder::minSamples == FT8_NN * symbolSamples);
static_assert(FtDriftRetry{}.likelihood.size() == FTX_LDPC_N);

struct TailLayout {
    std::size_t symbolSize, prefix, symbols;
    const std::uint8_t* tones;
};

TailLayout tailLayout(FtProtocol protocol) {
    if (protocol == FtProtocol::Ft8) return {symbolSamples, 7, 5, kFT8_Costas_pattern + 1};
    return {protocol == FtProtocol::Ft4 ? 576u : 288u, 6, 4, kFT4_Costas_pattern[FT4_NUM_SYNC - 1]};
}

float syncTailTonePower(const std::int16_t* samples, std::size_t count, float hz) {
    constexpr float radiansPerHz = 6.28318530718f / Ft8Decoder::sampleRate;
    const float coefficient = 2 * std::cos(hz * radiansPerHz);
    float previous = 0, older = 0;
    for (std::size_t i = 0; i < count; ++i) {
        const float value = samples[i] + coefficient * previous - older;
        older = previous;
        previous = value;
    }
    return std::max(0.0f, previous * previous + older * older - coefficient * previous * older);
}

std::optional<float> latestSync(const monitor_t& monitor, FtSyncTrack& track) {
    const auto& wf = monitor.wf;
    const bool ft8 = wf.protocol == FTX_PROTOCOL_FT8;
    const int tones = ft8 ? 8 : 4;
    const int length = ft8 ? FT8_LENGTH_SYNC : FT4_LENGTH_SYNC;
    const int first = wf.num_blocks - length;
    if (first < 1) return {};
    int best = 0;
    float hz = 0;
    int bestPhase = 0, bestBin = 0, bestGroup = 0;
    const auto groupScore = [&](const WF_ELEM_T* start, const std::uint8_t* pattern, int allowedMisses) {
        int score = 0;
        for (int i = 0; i < length; ++i) {
            const auto* row = start + i * wf.block_stride;
            const int expected = WF_ELEM_MAG_INT(row[pattern[i]]);
            int competing = 0;
            for (int t = 0; t < tones; ++t) {
                if (t != pattern[i]) competing = std::max(competing, WF_ELEM_MAG_INT(row[t]));
            }
            if (expected < 92 || expected - competing < 4) {
                if (!allowedMisses--) return 0;
                continue;
            }
            score += expected - competing;
        }
        return score;
    };
    for (int phase = 0; phase < wf.time_osr * wf.freq_osr; ++phase) {
        const auto* start = wf.mag + first * wf.block_stride + phase * wf.num_bins;
        for (int bin = 0; bin <= wf.num_bins - tones; ++bin) {
            for (int group = ft8 ? 0 : 1; group < (ft8 ? 1 : FT4_NUM_SYNC); ++group) {
                if (!ft8 && first < 1 + group * FT4_SYNC_OFFSET) break;
                const auto* pattern = ft8 ? kFT8_Costas_pattern : kFT4_Costas_pattern[group];
                const int score = groupScore(start + bin, pattern, 0);
                if (score < length * (ft8 ? 12 : 18) || score <= best) continue;
                // One four-tone group can also occur in noise. Require the previous
                // group at the same frequency and at the protocol's symbol spacing.
                if (!ft8 && groupScore(start + bin - FT4_SYNC_OFFSET * wf.block_stride,
                                       kFT4_Costas_pattern[group - 1], 1) < length * 10) continue;
                best = score;
                bestPhase = phase;
                bestBin = bin;
                bestGroup = group;
                hz = (monitor.min_bin + bin + float(phase % wf.freq_osr) / wf.freq_osr) / monitor.symbol_period;
            }
        }
    }
    if (!best) return {};
    const int timeSub = bestPhase / wf.freq_osr;
    const int freqTick = bestBin * wf.freq_osr + bestPhase % wf.freq_osr;
    if (!ft8) {
        track = {(first - 1 - bestGroup * FT4_SYNC_OFFSET) * wf.time_osr + timeSub, freqTick, 0, best};
        return hz;
    }
    // A single strong group gives an immediate indication. Verify its earlier
    // counterpart before using it as a timing and frequency hint for AUTO DEEP.
    for (int groupsBack = 2; groupsBack >= 1; --groupsBack) {
        const int earlier = first - groupsBack * FT8_SYNC_OFFSET;
        if (earlier < 0) continue;
        int bestEarlier = length * 7;
        for (int shift = -2; shift <= 2; ++shift) {
            const int tick = freqTick + shift;
            if (tick < 0 || tick / wf.freq_osr + tones > wf.num_bins) continue;
            const auto* row = wf.mag + earlier * wf.block_stride +
                              (timeSub * wf.freq_osr + tick % wf.freq_osr) * wf.num_bins + tick / wf.freq_osr;
            const int score = groupScore(row, kFT8_Costas_pattern, 2);
            if (score <= bestEarlier) continue;
            bestEarlier = score;
            track = {earlier * wf.time_osr + timeSub, tick, (freqTick - tick) / groupsBack, best + score};
        }
        if (track.startTick >= 0) break;
    }
    return hz;
}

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

FtSyncTail ftSyncTail(FtProtocol protocol) {
    // The waterfall reports one symbol of analysis delay and FT4/FT2 have a ramp at each end.
    const auto layout = tailLayout(protocol);
    return {layout.prefix * layout.symbolSize, layout.symbols * layout.symbolSize};
}

std::optional<float> refineFtSyncTail(FtProtocol protocol, const std::int16_t* pcm, std::size_t count,
                                     float audioHz, bool (*cancel)(void*), void* context) {
    const auto layout = tailLayout(protocol);
    if (!pcm || count != layout.symbolSize * layout.symbols || !(audioHz >= 180 && audioHz <= 3050)) return {};
    const float spacing = float(Ft8Decoder::sampleRate) / layout.symbolSize;
    std::array<float, 3> shape{};
    unsigned supported = 0;
    for (std::size_t i = 0; i < layout.symbols; ++i) {
        const auto* middle = pcm + i * layout.symbolSize + layout.symbolSize / 8;
        const auto length = layout.symbolSize * 3 / 4;
        const auto measure = [&](float offset) {
            return syncTailTonePower(middle, length, audioHz + (layout.tones[i] + offset) * spacing);
        };
        if (cancel && cancel(context)) return {};
        const float left = measure(-0.5f), center = measure(0), right = measure(0.5f);
        const float reference = std::max(measure(-2.5f), measure(2.5f));
        if (!(center > 4 * reference && center > 0)) continue;
        ++supported;
        shape[0] += left / center;
        shape[1] += 1;
        shape[2] += right / center;
    }
    if (supported < layout.symbols - 1 || (cancel && cancel(context))) return {};
    const float curve = 2 * shape[1] - shape[0] - shape[2];
    if (!(curve > 0.2f * supported)) return {};
    const float shift = (shape[2] - shape[0]) / (2 * curve);
    if (!(std::abs(shift) <= 1)) return {};
    return audioHz + shift * spacing * 0.5f;
}

struct Ft8Decoder::State {
    monitor_t monitor{};
    std::array<float, symbolSamples> symbol{};
    std::size_t samples = 0;
    std::optional<float> syncHz;
    std::array<FtSyncTrack, 4> syncTracks{};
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
    state_->syncHz.reset();
    state_->syncTracks = {};
}

void Ft8Decoder::append(const std::int16_t* samples, std::size_t count, bool observeSync) {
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
            if (observeSync) {
                // Scan at most one new symbol at a time, keeping the FFT history shared with LIVE.
                FtSyncTrack track;
                if (auto hz = latestSync(state.monitor, track)) state.syncHz = hz;
                if (track.startTick >= 0) {
                    auto existing = std::find_if(state.syncTracks.begin(), state.syncTracks.end(), [&](const auto& other) {
                        return other.startTick >= 0 && std::abs(other.startTick - track.startTick) <= 1 &&
                               std::abs(other.frequencyTick - track.frequencyTick) <= 2;
                    });
                    if (existing == state.syncTracks.end())
                        existing = std::min_element(state.syncTracks.begin(), state.syncTracks.end(),
                            [](const auto& a, const auto& b) { return a.score < b.score; });
                    if (track.score > existing->score) *existing = track;
                }
            }
            offset = 0;
        }
    }
    state.samples += count;
}

std::optional<float> Ft8Decoder::takeSync() {
    const auto result = state_->syncHz;
    state_->syncHz.reset();
    return result;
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

static Ft8Message receivedMessage(float hz, float dt, int score, const char* text,
                                 float snr, const ftx_message_offsets_t& fields) {
    Ft8Message message{hz, dt, score, text, snr};
    auto copy = [](auto& out, const char* field) {
        const auto count = std::strcspn(field, " ");
        if (count < out.size()) std::memcpy(out.data(), field, count);
    };
    if (fields.offsets[1] >= 0 && fields.types[1] == FTX_FIELD_CALL) {
        const char* sender = text + fields.offsets[1];
        if (*sender != '<') copy(message.sender, sender);
    }
    if (fields.offsets[2] >= 0) {
        const char* extra = text + fields.offsets[2];
        if (fields.types[2] == FTX_FIELD_GRID)
            copy(message.grid, std::strncmp(extra, "R ", 2) == 0 ? extra + 2 : extra);
        else if (fields.types[2] == FTX_FIELD_RST) copy(message.report, extra);
    }
    return message;
}

std::optional<Ft8Message> FtDriftRetry::decode(bool (*cancel)(void*), void* context) {
    ftx_message_t payload{};
    ftx_decode_status_t status{};
    if (!ftx_decode_likelihood(ft8 ? FTX_PROTOCOL_FT8 : FTX_PROTOCOL_FT4,
                               likelihood.data(), 32, &payload, &status, cancel, context)) return std::nullopt;
    char text[FTX_MAX_MESSAGE_LENGTH]{};
    ftx_message_offsets_t offsets{};
    if (ftx_message_decode(&payload, nullptr, text, &offsets) != FTX_MESSAGE_RC_OK) return std::nullopt;
    return receivedMessage(audioHz, offsetSeconds, syncScore, text, snrDb, offsets);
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
    for (auto& track : state_->syncTracks) {
        track.startTick -= advance * wf.time_osr;
        if (track.startTick < 0) track = {};
    }
    state_->samples = static_cast<std::size_t>(retained) * monitor.block_size;
    return messages;
}

std::vector<Ft8Message> Ft8Decoder::finish(FtDepth depth, FtDriftRetries* retries) const {
    if (retries) retries->count = 0;
    return analyze(true, depth, true, retries, true);
}

std::vector<Ft8Message> Ft8Decoder::analyze(bool estimateSnr, FtDepth depth, bool completeFramesOnly,
                                           FtDriftRetries* retries, bool endOfInput) const {
    const auto& monitor = state_->monitor;
    const auto& waterfall = monitor.wf;
    const int candidateLimit = depth == FtDepth::Fast ? 64 : depth == FtDepth::Deep ? maxCandidates : 140;
    const int iterations = depth == FtDepth::Fast ? 15 : depth == FtDepth::Deep ? 40 : 25;
    const int score = depth == FtDepth::Deep ? 8 : minSyncScore;
    std::array<ftx_candidate_t, maxCandidates> candidates;
    // At EOF there is no next live window. Search the remaining starts for
    // which all frame rows exist, using only magnitudes made from real input.
    const int lastComplete = waterfall.num_blocks - static_cast<int>(state_->requiredSamples / monitor.block_size) -
        (endOfInput ? 0 : 2);
    if (completeFramesOnly && lastComplete < 0) return {};
    const int count = completeFramesOnly ?
        ftx_find_candidates_range(&waterfall, candidateLimit, candidates.data(), score, 0, lastComplete) :
        ftx_find_candidates(&waterfall, candidateLimit, candidates.data(), score);

    std::array<ftx_message_t, maxCandidates> decoded;
    auto decodedEnd = decoded.begin();
    std::vector<Ft8Message> messages;
    int driftRetries = depth == FtDepth::Deep ? 8 : 0;
    int preparationBudget = retries ? 4 : 0;
    std::array<int, 5> refineCandidates;
    std::size_t refineCount = 0;
    int trackedCandidate = -1;
    int trackedScore = 0;
    const float identityHz = monitor.symbol_period < 0.035f ? ftRetryFrequencyTolerance(FtProtocol::Ft2) :
                             waterfall.protocol == FTX_PROTOCOL_FT4 ? ftRetryFrequencyTolerance(FtProtocol::Ft4) :
                             ftRetryFrequencyTolerance(FtProtocol::Ft8);
    const auto prepareJob = [&](FtDriftRetry& job, const ftx_candidate_t& candidate, float freqShift, int timeShift) {
        const int time = candidate.time_offset * waterfall.time_osr + candidate.time_sub + timeShift;
        job.endSample = state_->requiredSamples + time * monitor.block_size / waterfall.time_osr;
        job.audioHz = (monitor.min_bin + candidate.freq_offset +
                       (candidate.freq_sub + freqShift) / waterfall.freq_osr) / monitor.symbol_period;
        job.offsetSeconds = static_cast<float>(time) / waterfall.time_osr * monitor.symbol_period;
        job.syncScore = candidate.score;
        job.snrDb = snrIn2500Hz(monitor, candidate);
        job.ft8 = waterfall.protocol == FTX_PROTOCOL_FT8;
    };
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
            if (retries && candidate.score >= minSyncScore && status.ldpc_errors > 0 && status.ldpc_errors <= 32) {
                if (refineCount < refineCandidates.size()) refineCandidates[refineCount++] = i;
                const int start = candidate.time_offset * waterfall.time_osr + candidate.time_sub;
                const int frequency = candidate.freq_offset * waterfall.freq_osr + candidate.freq_sub;
                for (const auto& track : state_->syncTracks) {
                    if (track.startTick >= 0 && std::abs(start - track.startTick) <= 1 &&
                        std::abs(frequency - (track.frequencyTick + track.driftTick)) <= 2 && track.score > trackedScore) {
                        trackedCandidate = i;
                        trackedScore = track.score;
                    }
                }
            }
            if (preparationBudget && retries->count < FtDriftRetries::driftJobs &&
                candidate.score >= minSyncScore + 2 && status.ldpc_errors <= 24) {
                --preparationBudget;
                auto& job = retries->jobs[retries->count];
                float centerShift = 0;
                if (ftx_prepare_drift(&waterfall, &candidate, job.likelihood.data(), &centerShift)) {
                    prepareJob(job, candidate, centerShift, 0);
                    ++retries->count;
                }
            }
            if (!driftRetries || candidate.score < minSyncScore) continue;
            --driftRetries;
            if (!ftx_decode_with_drift(&waterfall, &candidate, iterations, &payload, &status)) continue;
        }
        const auto samePayload = [&](const ftx_message_t& other) {
            const auto& previous = messages[&other - decoded.data()];
            return std::memcmp(payload.payload, other.payload, sizeof(payload.payload)) == 0 &&
                   std::abs(previous.offsetSeconds - seconds) < 0.4f &&
                   std::abs(previous.audioHz - hz) < identityHz;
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
        messages.push_back(receivedMessage(hz, seconds, candidate.score, text, snr, offsets));
    }
    if (retries) {
        auto& job = retries->jobs[retries->count];
        const auto tryRefined = [&](int index) {
            const auto& candidate = candidates[index];
            float centerShift;
            int timeShift;
            if (ftx_prepare_refined(&waterfall, &candidate, job.likelihood.data(), &centerShift, &timeShift)) {
                prepareJob(job, candidate, centerShift, timeShift);
                return true;
            }
            return false;
        };
        bool prepared = false;
        for (std::size_t i = 0; !prepared && i < refineCount; ++i) {
            prepared = tryRefined(refineCandidates[i]);
        }
        const auto end = refineCandidates.begin() + refineCount;
        if (!prepared && trackedCandidate >= 0 && std::find(refineCandidates.begin(), end, trackedCandidate) == end)
            prepared = tryRefined(trackedCandidate);
        if (prepared) ++retries->count;
    }
    return messages;
}

} // namespace ats
