#include "framed_fsk.h"
#include "js8_compression.h"

#include "../../third_party/ft8_lib/fft/kiss_fftr.h"
#include "../../third_party/ft8_lib/ft8/message.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <vector>
#ifdef ARDUINO_ARCH_ESP32
#include <esp_heap_caps.h>
#endif

namespace ats {
namespace framed_detail {

#include "framed_fsk_codes.inc"

constexpr int timeSteps = 4;
constexpr int frequencySteps = 2;
constexpr int maxBits = 240;
constexpr int maxSymbols = 160;
constexpr int noSync = -1;
constexpr int skipBit = 255;
using BitBlock = std::array<std::uint8_t, maxBits>;
using Likelihood = std::array<float, maxBits>;

template<typename T>
struct Free {
    void operator()(T* ptr) const { std::free(ptr); }
};

template<typename T>
std::unique_ptr<T[], Free<T>> allocate(std::size_t count) {
#ifdef ARDUINO_ARCH_ESP32
    auto* ptr = heap_caps_malloc(count * sizeof(T), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
    auto* ptr = std::malloc(count * sizeof(T));
#endif
    if (!ptr) throw std::bad_alloc();
    return std::unique_ptr<T[], Free<T>>(static_cast<T*>(ptr));
}

struct Plan {
    std::array<int, maxSymbols> sync{};
    int samples, symbols, tones, bitsPerTone;
    int preamble, preambleTones;
    bool gray;
    int rate = 12000;
    int toneBins = frequencySteps;
    bool lowToneSync = false;
};

bool isJs8(FramedFskMode mode) { return mode >= FramedFskMode::Js8Normal && mode <= FramedFskMode::Js8_40; }

Plan makePlan(FramedFskMode mode) {
    Plan plan{};
    plan.sync.fill(noSync);
    if (isJs8(mode)) {
        constexpr int rates[] = {1920, 3840, 1200, 600};
        plan.samples = rates[int(mode)];
        plan.symbols = 79;
        plan.tones = 8;
        plan.bitsPerTone = 3;
        plan.preamble = plan.preambleTones = 7;
        constexpr int original[] = {4, 2, 5, 6, 1, 3, 0};
        constexpr int modified[][7] = {{0, 6, 2, 3, 5, 4, 1}, {1, 5, 0, 2, 3, 6, 4}, {2, 5, 0, 6, 4, 1, 3}};
        for (int group = 0; group < 3; ++group)
            std::copy_n(mode == FramedFskMode::Js8Normal ? original : modified[group], 7, plan.sync.begin() + group * 36);
    } else if (mode == FramedFskMode::Jtty) {
        plan.samples = 384;
        plan.symbols = 59;
        plan.tones = 4;
        plan.bitsPerTone = 2;
        plan.preamble = plan.preambleTones = 13;
        plan.gray = true;
        constexpr int sequence[] = {0, 2, 2, 3, 0, 0, 3, 2, 1, 3, 1, 2, 0};
        std::copy(std::begin(sequence), std::end(sequence), plan.sync.begin());
    } else if (mode == FramedFskMode::Jt9) {
        plan.samples = 6912;
        plan.symbols = 85;
        plan.tones = 9;
        plan.bitsPerTone = 3;
        plan.preamble = 16;
        plan.preambleTones = 5;
        plan.gray = true;
        plan.lowToneSync = true;
        for (const int symbol : jt9Sync) plan.sync[symbol - 1] = 0;
    } else if (mode == FramedFskMode::Jt65A || mode == FramedFskMode::Jt65B) {
        plan.samples = 4096;
        plan.symbols = 126;
        plan.tones = 66;
        plan.preamble = 14;
        plan.preambleTones = 9;
        plan.rate = 11025;
        plan.toneBins = mode == FramedFskMode::Jt65A ? 2 : 4;
        plan.lowToneSync = true;
        for (int i = 0; i < plan.symbols; ++i) {
            if (jt65Sync[i]) plan.sync[i] = 0;
        }
    } else {
        plan.samples = mode == FramedFskMode::Fst4_60 ? 3888 : 8200;
        plan.symbols = 160;
        plan.tones = 4;
        plan.bitsPerTone = 2;
        plan.preamble = plan.preambleTones = 8;
        plan.gray = true;
        constexpr int a[] = {0, 1, 3, 2, 1, 0, 2, 3}, b[] = {2, 3, 1, 0, 3, 2, 0, 1};
        for (int group = 0; group < 5; ++group)
            std::copy_n(group % 2 ? b : a, 8, plan.sync.begin() + group * 38);
    }
    return plan;
}

unsigned readBits(const BitBlock& bits, unsigned start, unsigned count) {
    unsigned value = 0;
    for (unsigned i = start; i < start + count; ++i) value = value * 2 + bits[i];
    return value;
}

unsigned divide(const BitBlock& bits, int count, unsigned width, unsigned polynomial) {
    const unsigned highBit = 1U << width;
    unsigned reg = 0;
    for (int i = 0; i < count; ++i) {
        reg = (reg << 1) | bits[i];
        if (reg & highBit) reg ^= highBit | polynomial;
    }
    return reg;
}

template<std::size_t Rows, std::size_t Columns>
bool correct(const std::uint8_t (&checks)[Rows][Columns], const Likelihood& input, BitBlock& bits) {
    auto messages = allocate<std::array<float, Columns>>(Rows);
    std::fill_n(messages.get(), Rows, std::array<float, Columns>{});
    auto belief = input;
    for (unsigned iteration = 0; iteration < 22; ++iteration) {
        unsigned failed = 0;
        for (std::size_t v = 0; v < bits.size(); ++v) bits[v] = belief[v] < 0;
        for (const auto& check : checks) {
            unsigned parity = 0;
            for (const auto bit : check) {
                if (bit != skipBit) parity ^= bits[bit];
            }
            failed += parity;
        }
        if (!failed) return true;

        for (std::size_t r = 0; r < Rows; ++r) {
            std::array<float, Columns> extrinsic{};
            float first = std::numeric_limits<float>::max(), second = first;
            std::size_t weakest = 0, count = 0;
            bool negative = false;
            for (; count < Columns && checks[r][count] != skipBit; ++count) {
                const float incoming = belief[checks[r][count]] - messages[r][count];
                extrinsic[count] = incoming;
                negative ^= incoming < 0;
                const float magnitude = std::abs(incoming);
                if (magnitude < first) {
                    second = first;
                    first = magnitude;
                    weakest = count;
                } else second = std::min(second, magnitude);
            }
            for (std::size_t j = 0; j < count; ++j) {
                const float magnitude = .76f * (j == weakest ? second : first);
                const float updated = (negative != (extrinsic[j] < 0)) ? -magnitude : magnitude;
                messages[r][j] = updated;
                belief[checks[r][j]] = std::clamp(extrinsic[j] + updated, -45.f, 45.f);
            }
        }
    }
    return false;
}

std::string baseCall(unsigned value, bool js8 = false) {
    constexpr unsigned maxCall = 37 * 36 * 10 * 27 * 27 * 27;
    if (value >= maxCall) return {};
    char name[6];
    for (int i = 5; i >= 3; --i) {
        const auto digit = value % 27;
        name[i] = js8 ? "ABCDEFGHIJKLMNOPQRSTUVWXYZ "[digit] : " ABCDEFGHIJKLMNOPQRSTUVWXYZ"[digit];
        value /= 27;
    }
    name[2] = char('0' + value % 10);
    value /= 10;
    constexpr char alphabet[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ ";
    name[1] = alphabet[value % 36];
    name[0] = js8 ? alphabet[value / 36] : " 0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ"[value / 36];
    std::string_view result(name, sizeof(name));
    if (result.front() == ' ') result.remove_prefix(1);
    while (result.back() == ' ') result.remove_suffix(1);
    return std::string(result);
}

std::string grid4(unsigned value) {
    if (value >= 32400) return {};
    char grid[] = {char('A' + value / 1800), char('A' + value / 100 % 18),
                   char('0' + value / 10 % 10), char('0' + value % 10)};
    return {grid, 4};
}

std::string legacyGrid(unsigned value) {
    if (value >= 32400) return {};
    const unsigned longitude = 179 - value / 180, latitude = value % 180;
    return grid4((longitude / 10 * 18 + latitude / 10) * 100 + (longitude % 10) * 10 + latitude % 10);
}

std::string js8Call(unsigned value) {
    constexpr unsigned maxCall = 37 * 36 * 10 * 27 * 27 * 27;
    constexpr std::string_view names[] = {
        "<....>", "@ALLCALL", "@JS8NET", "@DX/NA", "@DX/SA", "@DX/EU", "@DX/AS", "@DX/AF",
        "@DX/OC", "@DX/AN", "@REGION/1", "@REGION/2", "@REGION/3",
    };
    if (value < maxCall) return baseCall(value, true);
    if (value > maxCall && value <= maxCall + std::size(names)) return std::string(names[value - maxCall - 1]);
    return {};
}

std::string compoundJs8Call(const BitBlock& bits) {
    auto encoded = (std::uint64_t(readBits(bits, 3, 25)) << 25) | readBits(bits, 28, 25);
    constexpr std::string_view alphabet = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ /@";
    std::string result(11, ' ');
    for (int i = 10; i >= 0; --i) {
        if (i == 3 || i == 7) {
            if (encoded & 1) result[i] = '/';
            encoded >>= 1;
            continue;
        }
        const unsigned base = i == 0 ? 39 : 38;
        result[i] = alphabet[encoded % base];
        encoded /= base;
    }
    if (encoded) return {};
    result.erase(std::remove(result.begin(), result.end(), ' '), result.end());
    return result;
}

std::string js8Text(const BitBlock& bits, StationFields& station) {
    if (bits[0] && !bits[1]) {
        struct Code { char plain; std::string_view wire; };
        constexpr Code alphabet[] = {
            {' ', "01"}, {'E', "100"}, {'T', "1101"}, {'A', "0011"}, {'O', "11111"},
            {'I', "11100"}, {'N', "10111"}, {'S', "10100"}, {'H', "00011"}, {'R', "00000"},
            {'D', "111011"}, {'L', "110011"}, {'C', "110001"}, {'U', "101101"}, {'M', "101011"},
            {'W', "001011"}, {'F', "001001"}, {'G', "000101"}, {'Y', "000011"}, {'P', "1111011"},
            {'B', "1111001"}, {'.', "1110100"}, {'V', "1100101"}, {'K', "1100100"},
            {'-', "1100001"}, {'+', "1100000"}, {'?', "1011001"}, {'!', "1011000"},
            {'"', "1010101"}, {'X', "1010100"}, {'0', "0010101"}, {'J', "0010100"}, {'1', "0010001"},
            {'Q', "0010000"}, {'2', "0001001"}, {'Z', "0001000"}, {'3', "0000101"}, {'5', "0000100"},
            {'4', "11110101"}, {'9', "11110100"}, {'8', "11110001"}, {'6', "11110000"},
            {'7', "11101011"}, {'/', "11101010"},
        };
        unsigned end = 71;
        while (end > 1 && bits[end]) --end;
        std::string message;
        for (unsigned next = 2; next < end;) {
            const auto code = std::find_if(std::begin(alphabet), std::end(alphabet), [&](const Code& word) {
                if (next + word.wire.size() > end) return false;
                for (std::size_t i = 0; i < word.wire.size(); ++i) {
                    if (word.wire[i] - '0' != bits[next + i]) return false;
                }
                return true;
            });
            if (code == std::end(alphabet)) return {};
            message += code->plain;
            next += code->wire.size();
        }
        return message;
    }

    const auto type = readBits(bits, 0, 3);
    if (type <= 1) {
        const auto call = compoundJs8Call(bits);
        if (call.empty()) return {};
        const auto extra = readBits(bits, 53, 16);
        const auto grid = legacyGrid(extra & 32767);
        if (stationCall(call)) {
            stationField(station.sender, call);
            stationField(station.grid, grid);
        }
        auto text = type == 1 ? call : call + (extra & 32768 ? " CQ" : " HB");
        if (!grid.empty()) text += " " + grid;
        return text;
    }
    if (type == 3) {
        constexpr std::string_view commands[] = {
            "SNR?", "DIT DIT", "NACK", "HEARING?", "GRID?", ">", "STATUS?", "STATUS",
            "HEARING", "MSG", "MSG TO:", "QUERY", "QUERY MSGS", "QUERY CALL", "ACK", "GRID",
            "INFO?", "INFO", "FB", "HW CPY?", "SK", "RR", "QSL?", "QSL",
            "CMD", "SNR", "NO", "YES", "73", "HEARTBEAT SNR", "AGN?", "",
        };
        auto source = js8Call(readBits(bits, 3, 28));
        auto destination = js8Call(readBits(bits, 31, 28));
        if (source.empty() || destination.empty()) return {};
        if (bits[64]) source += "/P";
        if (bits[65]) destination += "/P";
        if (stationCall(source)) stationField(station.sender, source);
        const auto cmd = commands[readBits(bits, 59, 5)];
        std::string message = source + ">" + destination;
        if (!cmd.empty()) { message += ' '; message += cmd; }
        const auto extra = readBits(bits, 66, 6);
        if (extra) message += " " + std::to_string(int(extra) - 31);
        return message;
    }
    return {};
}

std::string js8Message(const Likelihood& input, bool expand, StationFields& station) {
    BitBlock encoded{}, payload{};
    if (!correct(js8Checks, input, encoded)) return {};
    for (int bit = 0; bit < 87; ++bit) payload[bit] = encoded[js8Order[87 + bit]];
    const unsigned expectedCrc = readBits(payload, 75, 12);
    std::fill(payload.begin() + 75, payload.end(), 0);
    if ((divide(payload, 88, 12, 0xc06) ^ 42) != expectedCrc) return {};
    const unsigned flags = readBits(payload, 72, 3);
    const bool headerless = flags & 4;
    const bool compressed = headerless || (payload[0] && payload[1]);
    std::string text;
    if (compressed && expand) {
        const unsigned start = headerless ? 0 : 2;
        unsigned end = 71;
        while (end > start && payload[end]) --end;
        text = decompressJs8(payload.data() + start, end - start);
    } else if (!compressed) text = js8Text(payload, station);
    if (!text.empty()) return text;
    constexpr char alphabet[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz-+";
    std::string raw;
    for (unsigned i = 0; i < 72; i += 6) raw += alphabet[readBits(payload, i, 6)];
    return "JS8[" + std::to_string(flags) + "] " + raw;
}

std::string fst4Message(const Likelihood& input, bool wspr, StationFields& station) {
    BitBlock payload{};
    if (wspr) {
        if (!correct(fst4wChecks, input, payload) || divide(payload, 74, 24, 0x65b)) return {};
        if ((readBits(payload, 47, 3) & 3) != 0) return {};
        constexpr unsigned standardCall = 2063592 + 4194304;
        const auto packed = readBits(payload, 0, 28);
        const auto name = packed >= standardCall ? baseCall(packed - standardCall) : std::string{};
        const auto grid = grid4(readBits(payload, 28, 15));
        const auto power = static_cast<unsigned>(std::lround(10.f * readBits(payload, 43, 5) / 3));
        if (name.empty() || grid.empty() || power > 60) return {};
        if (stationCall(name)) stationField(station.sender, name);
        stationField(station.grid, grid);
        return name + " " + grid + " " + std::to_string(power);
    }

    if (!correct(fst4Checks, input, payload) || divide(payload, 101, 24, 0x65b) ||
        std::none_of(payload.begin(), payload.begin() + 101, [](auto bit) { return bit != 0; })) return {};
    ftx_message_t message{};
    for (std::size_t i = 0; i < std::size(fst4Scramble); ++i)
        message.payload[i / 8] |= (payload[i] ^ fst4Scramble[i]) << (7 - i % 8);
    char text[FTX_MAX_MESSAGE_LENGTH]{};
    ftx_message_offsets_t offsets{};
    if (ftx_message_decode(&message, nullptr, text, &offsets) != FTX_MESSAGE_RC_OK) return {};
    ftxStationFields(station, text, offsets);
    return text;
}

std::string legacyMessage(const BitBlock& bits, StationFields& station) {
    constexpr unsigned seek = 37 * 36 * 10 * 27 * 27 * 27;
    const unsigned first = readBits(bits, 0, 28), second = readBits(bits, 28, 28), extra = readBits(bits, 56, 16);
    if (extra & 32768) {
        std::string result(13, ' ');
        constexpr char alphabet[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ +-./?";
        const auto group = [&](unsigned value, unsigned left, unsigned right) {
            while (right > left) {
                result[--right] = alphabet[value % 42];
                value /= 42;
            }
            return value == 0;
        };
        if (!group(first >> 1, 0, 5) || !group(second >> 1, 5, 10) ||
            !group((extra & 32767) + (first & 1) * 32768 + (second & 1) * 65536, 10, 13)) return {};
        const auto last = result.find_last_not_of(' ');
        return last == std::string::npos ? std::string{} : result.substr(0, last + 1);
    }

    auto from = baseCall(first, true);
    if (first == seek + 1) from = "CQ";
    if (first == seek + 2) from = "QRZ";
    if (first >= seek + 3 && first < seek + 1003) {
        char number[8];
        std::snprintf(number, sizeof(number), "CQ %03u", first - seek - 3);
        from = number;
    }
    const auto to = baseCall(second, true);
    if (from.empty() || to.empty()) return {};

    std::string tail;
    if (extra < 32400) {
        tail = legacyGrid(extra);
        if (tail.substr(0, 2) == "KA" || tail.substr(0, 2) == "LA") {
            const int report = (tail[2] - '0') * 10 + tail[3] - '0' - 50;
            char text[8];
            std::snprintf(text, sizeof(text), "%s%+03d", tail.front() == 'L' ? "R" : "", report);
            tail = text;
        }
    }
    else if (extra >= 32402 && extra <= 32461) {
        char report[8];
        if (extra <= 32431) std::snprintf(report, sizeof(report), "-%02u", extra - 32401);
        else std::snprintf(report, sizeof(report), "R-%02u", extra - 32431);
        tail = report;
    } else if (extra >= 32462 && extra <= 32464) {
        constexpr std::string_view reports[] = {"RO", "RRR", "73"};
        tail = reports[extra - 32462];
    } else if (extra != 32401) return {};
    if (stationCall(to)) stationField(station.sender, to);
    if (tail == "RR73" && stationCall(from)) stationField(station.report, tail);
    else if (tail.size() == 4 && tail[0] >= 'A' && tail[0] <= 'R' &&
        tail[1] >= 'A' && tail[1] <= 'R') stationField(station.grid, tail);
    return from + " " + to + (tail.empty() ? "" : " " + tail);
}

unsigned parity32(std::uint32_t x) {
    x ^= x >> 16;
    x ^= x >> 8;
    x ^= x >> 4;
    return (0x6996 >> (x & 15)) & 1;
}

std::string jttySource(std::uint32_t word, StationFields& station) {
    if (!word) return {};
    switch (word & 3) {
    case 0:
    case 1: {
        constexpr unsigned standardCall = 2063592 + 4194304;
        const auto call = word >> 4;
        if (call < standardCall) return {};
        const auto text = baseCall(call - standardCall);
        if (text.empty()) return {};
        const auto action = word & 15;
        if ((action == 0 || action == 4 || action == 8 || action == 12 || action == 1 || action == 5) &&
            stationCall(text)) stationField(station.sender, text);
        switch (action) {
        case 0: return "CQ " + text + " CQ";
        case 4: return text;
        case 8: return "TU " + text + " CQ";
        case 12: return text + " TU";
        case 1: return text + " AGN?";
        case 5: return "TU NOW " + text;
        default: return {};
        }
    }
    case 2: {
        const auto family = (word >> 2) & 7;
        const auto value = word >> 5;
        if (family == 0 && !(value & 31)) {
            const auto payload = (value >> 5) & 0x1ffff;
            const auto type = (value >> 22) & 15;
            if (type <= 7) {
                char text[20];
                const int digits = type == 0 ? 3 : type == 6 ? 4 : type == 7 ? 1 : 2;
                std::snprintf(text, sizeof(text), "%s%0*u", value >> 26 ? "599 " : "", digits, payload);
                return text;
            }
        } else if (family == 4 && !(value >> 23)) {
            constexpr std::string_view phrases[] = {
                "AGN?", "CALL?", "AGN CALL", "NR?", "AGN NR", "EXCH?", "STATE?", "SECTION?", "ZONE?",
                "GRID?", "RPRT?", "QSL TU", "TU", "QRZ?", "QSO B4", "WAIT", "NIL?", "OK?",
            };
            const auto index = value >> 16;
            if (!(value & 0xffff) && index < std::size(phrases)) return std::string(phrases[index]);
        } else if (family == 4 && value >> 23 == 1 && !(value & 127)) {
            const auto grid = grid4((value >> 7) & 32767);
            if (!grid.empty()) {
                stationField(station.grid, grid);
                return (value & (1U << 22) ? "599 " : "") + grid;
            }
        }
        return {};
    }
    default: {
        constexpr std::string_view alphabet = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ +-./?!\"#$%,&*()_'=[]{}<>|:;";
        static_assert(alphabet.size() == 64);
        std::string text;
        for (int shift = 26; shift >= 2; shift -= 6) text += alphabet[(word >> shift) & 63];
        return text;
    }
    }
}

std::string jttyMessage(const Likelihood& soft, StationFields& station) {
    constexpr unsigned states = 512, size = 46, mask = states - 1;
    constexpr unsigned generator[] = {01167, 01545};
    struct Path { std::uint64_t bits = 0; float metric = 0; };
    auto active = allocate<Path>(states), next = allocate<Path>(states);
    std::fill_n(active.get(), states, Path{});
    for (unsigned repeat = 0; repeat < 3; ++repeat) {
        for (unsigned t = 0; t < size; ++t) {
            const auto measure = [&](unsigned state, unsigned input) {
                const auto reg = (state << 1) | input;
                const auto& prior = active[state];
                return Path{(prior.bits << 1) | input,
                            prior.metric + (parity32(reg & generator[0]) ? -soft[2 * t] : soft[2 * t]) +
                            (parity32(reg & generator[1]) ? -soft[2 * t + 1] : soft[2 * t + 1])};
            };
            for (unsigned state = 0; state < states; ++state) {
                const auto a = measure(state >> 1, state & 1);
                const auto b = measure((state >> 1) + states / 2, state & 1);
                next[state] = a.metric >= b.metric ? a : b;
            }
            active.swap(next);
        }
    }
    const auto best = std::max_element(active.get(), active.get() + states,
                                       [](const Path& a, const Path& b) { return a.metric < b.metric; });
    const auto bits = best->bits;
    if ((bits >> 13) & 1) return {};
    BitBlock expanded{};
    for (unsigned i = 0; i < size; ++i) expanded[i] = (bits >> (size - 1 - i)) & 1;
    if (divide(expanded, size, 12, 0x80f)) return {};

    unsigned state = bits & mask;
    float score = 0, ideal = 0;
    for (unsigned t = 0; t < size; ++t) {
        const auto reg = (state << 1) | expanded[t];
        for (int k = 0; k < 2; ++k) {
            const float bit = soft[2 * t + k];
            score += parity32(reg & generator[k]) ? -bit : bit;
            ideal += std::abs(bit);
        }
        state = reg & mask;
    }
    if (!(score > .65f * ideal) || score < 46) return {};
    return jttySource(readBits(expanded, 0, 32), station);
}

std::string jt9Message(const Likelihood& input, StationFields& station) {
    constexpr int width = 128, steps = 103;
    constexpr std::uint32_t polynomial[] = {0xf2d05351, 0xe4613c47};
    std::array<float, 2 * steps> linear{};
    int read = 0;
    for (unsigned i = 0; i < 256; ++i) {
        unsigned value = i, reversed = 0;
        for (int n = 0; n < 8; ++n) {
            reversed = (reversed << 1) | (value & 1);
            value >>= 1;
        }
        if (reversed < linear.size()) linear[read++] = input[reversed];
    }

    struct Path { std::uint32_t state; float metric; std::array<std::uint8_t, 9> packed; };
    auto paths = allocate<Path>(2 * width), extended = allocate<Path>(2 * width);
    paths[0] = {};
    unsigned size = 1;
    float possible = 0;
    for (int i = 0; i < steps; ++i) {
        const unsigned branches = i < 72 ? 2 : 1;
        for (unsigned p = 0; p < size; ++p) {
            for (unsigned bit = 0; bit < branches; ++bit) {
                auto& node = extended[p * branches + bit];
                node = paths[p];
                node.state = (node.state << 1) | bit;
                for (int k = 0; k < 2; ++k)
                    node.metric += parity32(node.state & polynomial[k]) ? -linear[2 * i + k] : linear[2 * i + k];
                if (bit) node.packed[i / 8] |= 1U << (7 - i % 8);
            }
        }
        size *= branches;
        if (size > width) {
            std::nth_element(extended.get(), extended.get() + width, extended.get() + size,
                             [](const Path& a, const Path& b) { return a.metric > b.metric; });
            size = width;
        }
        paths.swap(extended);
        possible += std::abs(linear[2 * i]) + std::abs(linear[2 * i + 1]);
    }
    const auto* best = std::max_element(paths.get(), paths.get() + size,
                                        [](const Path& a, const Path& b) { return a.metric < b.metric; });
    if (!(best->metric > .82f * possible) || best->metric < 72) return {};
    BitBlock bits{};
    for (unsigned i = 0; i < 72; ++i) bits[i] = (best->packed[i / 8] >> (7 - i % 8)) & 1;
    if (std::none_of(bits.begin(), bits.begin() + 72, [](auto bit) { return bit != 0; })) return {};
    return legacyMessage(bits, station);
}

struct Jt65Field {
    std::array<std::uint8_t, 126> powers{};
    std::array<std::uint8_t, 64> exponents{};

    constexpr Jt65Field() {
        unsigned value = 1;
        for (int i = 0; i < 63; ++i) {
            powers[i] = powers[i + 63] = value;
            exponents[value] = i;
            value <<= 1;
            if (value & 64) value ^= 0x43;
        }
    }
    unsigned multiply(unsigned a, unsigned b) const { return a && b ? powers[exponents[a] + exponents[b]] : 0; }
    unsigned inverse(unsigned a) const { return powers[63 - exponents[a]]; }
};

std::string jt65Message(const std::array<std::uint8_t, 63>& tones, StationFields& station) {
    constexpr Jt65Field field;
    std::array<std::uint8_t, 63> word{};
    for (unsigned i = 0; i < word.size(); ++i) {
        auto value = unsigned(tones[(i % 7) * 9 + i / 7]);
        value ^= value >> 1;
        value ^= value >> 2;
        value ^= value >> 4;
        word[62 - i] = value;
    }
    const auto syndromes = [&]() {
        std::array<unsigned, 51> result{};
        for (unsigned s = 0; s < result.size(); ++s) {
            for (const auto value : word) result[s] = field.multiply(result[s], field.powers[s + 3]) ^ value;
        }
        return result;
    };
    const auto initial = syndromes();
    if (std::any_of(initial.begin(), initial.end(), [](auto s) { return s != 0; })) {
        std::array<unsigned, 52> locator{}, backup{};
        locator[0] = backup[0] = 1;
        unsigned degree = 0, lag = 1, scale = 1;
        for (unsigned i = 0; i < initial.size(); ++i) {
            auto mismatch = initial[i];
            for (unsigned k = 1; k <= degree; ++k) mismatch ^= field.multiply(locator[k], initial[i - k]);
            if (!mismatch) { ++lag; continue; }
            const auto prior = locator;
            const auto factor = field.multiply(mismatch, field.inverse(scale));
            for (unsigned k = 0; k + lag < locator.size(); ++k)
                locator[k + lag] ^= field.multiply(factor, backup[k]);
            if (2 * degree <= i) {
                degree = i + 1 - degree;
                backup = prior;
                scale = mismatch;
                lag = 1;
            } else ++lag;
        }
        if (degree > 25) return {};
        std::array<unsigned, 25> positions{};
        unsigned found = 0;
        for (unsigned power = 0; power < word.size(); ++power) {
            const auto inverse = field.powers[63 - power];
            unsigned result = locator[degree];
            for (unsigned j = degree; j; --j) result = field.multiply(result, inverse) ^ locator[j - 1];
            if (!result) {
                if (found == positions.size()) return {};
                positions[found++] = power;
            }
        }
        if (degree != found) return {};
        // Solve the first degree syndromes for the field-valued error magnitudes.
        std::array<std::array<std::uint8_t, 26>, 25> matrix{};
        for (unsigned i = 0; i < degree; ++i) {
            for (unsigned j = 0; j < degree; ++j) matrix[i][j] = field.powers[((i + 3) * positions[j]) % 63];
            matrix[i][degree] = initial[i];
        }
        for (unsigned k = 0; k < degree; ++k) {
            auto r = k;
            while (r < degree && !matrix[r][k]) ++r;
            if (r == degree) return {};
            std::swap(matrix[k], matrix[r]);
            const auto divisor = field.inverse(matrix[k][k]);
            for (unsigned j = k; j <= degree; ++j) matrix[k][j] = field.multiply(matrix[k][j], divisor);
            for (unsigned i = 0; i < degree; ++i) {
                if (i == k) continue;
                const auto factor = matrix[i][k];
                for (unsigned j = k; j <= degree; ++j) matrix[i][j] ^= field.multiply(factor, matrix[k][j]);
            }
        }
        for (unsigned i = 0; i < degree; ++i) word[62 - positions[i]] ^= matrix[i][degree];
        const auto checked = syndromes();
        if (std::any_of(checked.begin(), checked.end(), [](auto s) { return s != 0; })) return {};
    }
    BitBlock bits{};
    for (unsigned i = 0; i < 72; ++i) bits[i] = (word[11 - i / 6] >> (5 - i % 6)) & 1;
    if (std::none_of(bits.begin(), bits.begin() + 72, [](auto bit) { return bit != 0; })) return {};
    return legacyMessage(bits, station);
}

struct Ranked {
    int frequency = -1;
    float score = 0;
};

} // namespace framed_detail

struct FramedFskStream::Impl {
    using Storage = std::unique_ptr<float[], framed_detail::Free<float>>;
    const FramedFskMode mode;
    const Sink sink;
    void* const context;
    const bool expandJs8;
    const framed_detail::Plan plan;
    const int fftSize, step, firstBin, bins, rowCount;
    Storage pcm, fft, window;
    std::unique_ptr<kiss_fft_cpx[], framed_detail::Free<kiss_fft_cpx>> transformed;
    std::unique_ptr<std::uint8_t[], framed_detail::Free<std::uint8_t>> spectra;
    std::unique_ptr<std::uint8_t[], framed_detail::Free<std::uint8_t>> fftStorage;
    kiss_fftr_cfg transform;
    int head = 0;
    std::uint64_t clock = 0, rows = 0, syncUntil = 0;
    int interpolation = 0;
    std::int16_t previous = 0;
    struct Reception { std::uint64_t sample = 0; int frequency = -1; };
    std::array<Reception, 16> recent{};
    unsigned next = 0;

    Impl(FramedFskMode selected, Sink cb, void* user, float center, bool expand) :
        mode(selected), sink(cb), context(user), expandJs8(expand), plan(framed_detail::makePlan(mode)),
        fftSize(plan.samples * framed_detail::frequencySteps), step(plan.samples / framed_detail::timeSteps),
        firstBin(std::lround((framed_detail::isJs8(mode) ? 260 : std::max(80.f, center - 190)) *
                            fftSize / plan.rate)),
        bins(std::min(fftSize / 2 - firstBin,
                      int(std::lround((framed_detail::isJs8(mode) ? 2760 : center + 190) *
                                      fftSize / plan.rate)) - firstBin + (plan.tones - 1) * plan.toneBins)),
        rowCount(plan.symbols * framed_detail::timeSteps),
        pcm(framed_detail::allocate<float>(plan.samples)), fft(framed_detail::allocate<float>(fftSize)),
        window(framed_detail::allocate<float>(plan.samples)),
        transformed(framed_detail::allocate<kiss_fft_cpx>(fftSize / 2 + 1)),
        spectra(framed_detail::allocate<std::uint8_t>(std::size_t(bins) * rowCount)),
        fftStorage(framed_detail::allocate<std::uint8_t>(fftBytes(fftSize))), transform(makeFft(fftSize, fftStorage.get())) {
        if (!transform) throw std::bad_alloc();
        constexpr double pi = 3.14159265358979323846;
        for (int i = 0; i < plan.samples; ++i)
            window[i] = float(.5 - .5 * std::cos(2 * pi * i / plan.samples)) / plan.samples;
        std::fill_n(fft.get() + plan.samples, fftSize - plan.samples, 0.f);
    }

    static std::size_t fftBytes(int size) {
        std::size_t bytes = 0;
        kiss_fftr_alloc(size, 0, nullptr, &bytes);
        return bytes;
    }

    static kiss_fftr_cfg makeFft(int size, void* storage) {
        auto bytes = fftBytes(size);
        return kiss_fftr_alloc(size, 0, storage, &bytes);
    }

    const std::uint8_t* row(std::uint64_t index) const {
        return spectra.get() + (index % rowCount) * bins;
    }

    void transformWindow() {
        for (int i = 0; i < plan.samples; ++i)
            fft[i] = pcm[(head + i) % plan.samples] * window[i];
        kiss_fftr(transform, fft.get(), transformed.get());
        auto* result = spectra.get() + (rows % rowCount) * bins;
        for (int i = 0; i < bins; ++i) {
            const auto v = transformed[firstBin + i];
            const float power = v.r * v.r + v.i * v.i;
            result[i] = std::clamp(int(240 + 10 * std::log2(std::max(power, 1.e-10f))), 0, 255);
        }
        ++rows;
    }

    float score(std::uint64_t start, int frequency, int symbols, int* matches = nullptr) const {
        float result = 0;
        for (int s = 0; s < symbols; ++s) {
            const auto expected = plan.sync[s];
            const auto* spectrum = row(start + s * framed_detail::timeSteps) + frequency;
            if (plan.lowToneSync) {
                const int floor = (int(spectrum[-2]) + spectrum[3] + spectrum[5]) / 3;
                const auto contrast = std::clamp(int(spectrum[0]) - floor, 0, 30);
                const float penalty = plan.tones == 66 ? .85f : .45f;
                result += expected == framed_detail::noSync ? -penalty * contrast : contrast;
                continue;
            }
            if (expected == framed_detail::noSync) continue;
            int other = 0;
            for (int t = 0; t < plan.tones; ++t) {
                if (t != expected) other = std::max(other, int(spectrum[t * framed_detail::frequencySteps]));
            }
            const auto contrast = int(spectrum[expected * framed_detail::frequencySteps]) - other;
            if (matches && contrast > 1) ++*matches;
            result += std::clamp(contrast, -30, 30);
        }
        return result;
    }

    void observe() {
        const auto span = (plan.preamble - 1) * framed_detail::timeSteps + 1;
        if (rows < unsigned(span)) return;
        for (int f = 2; f + (plan.tones - 1) * plan.toneBins < bins - 2; ++f) {
            int matches = 0;
            const auto evidence = score(rows - span, f, plan.preamble, &matches);
            if (plan.lowToneSync) {
                if (evidence < plan.preambleTones * 16) continue;
            } else {
                const bool jtty = mode == FramedFskMode::Jtty;
                if (evidence < plan.preambleTones * (jtty ? 10 : 8) ||
                    matches + (jtty ? 0 : 1) < plan.preambleTones) continue;
            }
            syncUntil = clock + plan.rate * 2;
            break;
        }
    }

    std::string decode(std::uint64_t start, int frequency, StationFields& station) const {
        using namespace framed_detail;
        if (plan.tones == 66) {
            std::array<std::uint8_t, 63> tones{};
            unsigned index = 0;
            for (int s = 0; s < plan.symbols; ++s) {
                if (plan.sync[s] != noSync) continue;
                const auto* spectrum = row(start + s * timeSteps) + frequency;
                unsigned best = 2;
                for (unsigned tone = 3; tone < 66; ++tone) {
                    if (spectrum[tone * plan.toneBins] > spectrum[best * plan.toneBins]) best = tone;
                }
                tones[index++] = best - 2;
            }
            return jt65Message(tones, station);
        }
        Likelihood soft{};
        unsigned used = 0;
        for (int s = 0; s < plan.symbols; ++s) {
            if (plan.sync[s] != noSync) continue;
            const auto* spectrum = row(start + s * timeSteps) + frequency;
            for (int b = plan.bitsPerTone - 1; b >= 0; --b) {
                std::array<int, 2> high{};
                for (int t = plan.lowToneSync ? 1 : 0; t < plan.tones; ++t) {
                    const int channel = plan.lowToneSync ? t - 1 : t;
                    auto value = channel;
                    if (plan.gray) {
                        value ^= value >> 1;
                        value ^= value >> 2;
                    }
                    auto& peak = high[(value >> b) & 1];
                    peak = std::max(peak, int(spectrum[t * frequencySteps]));
                }
                soft[used++] = (high[0] - high[1]) * .125f;
            }
        }
        if (mode == FramedFskMode::Jt9) return jt9Message(soft, station);
        if (mode == FramedFskMode::Jtty) return jttyMessage(soft, station);
        return isJs8(mode) ? js8Message(soft, expandJs8, station) :
               fst4Message(soft, mode == FramedFskMode::Fst4w_120, station);
    }

    void complete() {
        using namespace framed_detail;
        const auto span = (plan.symbols - 1) * timeSteps + 1;
        if (rows < unsigned(span + 1)) return;
        const auto start = rows - span - 1;
        const auto sample = start * step;
        std::array<Ranked, 4> selected{};
        const float minimum = isJs8(mode) || mode == FramedFskMode::Jtty ? 115 : 170;
        float priorScore = 0, currentScore = score(start, 2, plan.symbols);
        for (int f = 2; f + (plan.tones - 1) * plan.toneBins < bins - 2; ++f) {
            const auto followingScore = score(start, f + 1, plan.symbols);
            if (currentScore >= minimum && currentScore > priorScore && currentScore >= followingScore) {
                const auto keep = std::find_if(selected.begin(), selected.end(),
                                               [&](const Ranked& lead) { return currentScore > lead.score; });
                if (keep != selected.end()) {
                    std::move_backward(keep, selected.end() - 1, selected.end());
                    *keep = {f, currentScore};
                }
            }
            priorScore = currentScore;
            currentScore = followingScore;
        }
        for (const auto& candidate : selected) {
            if (candidate.frequency < 0) break;
            if (plan.lowToneSync && ((start && score(start - 1, candidate.frequency, plan.symbols) > candidate.score) ||
                                    score(start + 1, candidate.frequency, plan.symbols) > candidate.score)) continue;
            const auto duplicate = std::any_of(recent.begin(), recent.end(), [&](const Reception& output) {
                return output.frequency >= 0 && sample - output.sample < unsigned(plan.samples * 2) &&
                       std::abs(candidate.frequency - output.frequency) <= 2;
            });
            if (duplicate) continue;
            StationFields station{};
            auto payload = decode(start, candidate.frequency, station);
            int decodedBin = candidate.frequency;
            if (plan.tones == 66 && payload.empty()) {
                for (const int offset : {-1, 1}) {
                    if (candidate.frequency + offset < 2) continue;
                    station = {};
                    payload = decode(start, candidate.frequency + offset, station);
                    if (!payload.empty()) {
                        decodedBin += offset;
                        break;
                    }
                }
            }
            if (payload.empty()) continue;
            recent[next++ % recent.size()] = {sample, decodedBin};
            const float hz = float((firstBin + decodedBin) * plan.rate) / fftSize;
            sink(context, {sample * sampleRate / plan.rate, hz, candidate.score, payload, station});
        }
    }

    void sample(std::int16_t value) {
        pcm[head] = value / 32768.f;
        if (++head == plan.samples) head = 0;
        if (++clock < unsigned(plan.samples) || (clock - plan.samples) % step) return;
        transformWindow();
        observe();
        complete();
    }

    void input(std::int16_t value) {
        if (plan.rate == sampleRate) {
            sample(value);
            return;
        }
        interpolation += plan.rate;
        if (interpolation >= sampleRate) {
            interpolation -= sampleRate;
            const float after = float(interpolation) / plan.rate;
            sample(std::lround(after * previous + (1 - after) * value));
        }
        previous = value;
    }
};

FramedFskStream::FramedFskStream(FramedFskMode mode, Sink sink, void* context, float centerHz, bool expandJs8) {
    if (!sink || !(centerHz >= 250 && centerHz <= 5000)) throw std::invalid_argument("invalid framed FSK settings");
    impl_ = std::make_unique<Impl>(mode, sink, context, centerHz, expandJs8);
}

FramedFskStream::~FramedFskStream() = default;

void FramedFskStream::push(AudioView audio) {
    if (audio.rate != sampleRate || (!audio.samples && audio.count))
        throw std::invalid_argument("framed FSK requires 12 kHz PCM");
    for (std::size_t i = 0; i < audio.count; ++i) impl_->input(audio.samples[i]);
}

void FramedFskStream::reset() {
    impl_->head = 0;
    impl_->clock = impl_->rows = impl_->syncUntil = 0;
    impl_->recent = {};
    impl_->next = 0;
    impl_->interpolation = 0;
    impl_->previous = 0;
}

bool FramedFskStream::syncing() const { return impl_->clock < impl_->syncUntil; }

} // namespace ats
