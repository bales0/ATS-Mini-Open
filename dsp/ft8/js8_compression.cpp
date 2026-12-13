#include "js8_compression.h"

#include <algorithm>
#include <iterator>

namespace ats {
namespace js8_dictionary {

struct Model {
    std::uint16_t offset;
    std::uint8_t counts[16];
};

struct Context {
    std::uint16_t pair, model;
};

#include "../../third_party/jsc/dictionary.inc"

constexpr unsigned entryCount = 262144;
static_assert(std::size(wordOffsets) * dictionaryStride == entryCount);
constexpr int terminator = 0;
constexpr int invalid = -1;

int symbol(unsigned before, unsigned previous, std::uint32_t& cursor) {
    const unsigned pair = (before << 8) | previous;
    const auto found = std::lower_bound(std::begin(overrides), std::end(overrides), pair,
                                        [](const Context& model, unsigned value) { return model.pair < value; });
    const auto modelIndex = found != std::end(overrides) && found->pair == pair ? found->model : fallbackModels[previous];
    if (modelIndex >= std::size(models)) return invalid;
    const auto& model = models[modelIndex];
    unsigned first = 0, code = 0, offset = model.offset;
    for (const auto count : model.counts) {
        const auto byte = cursor / 8;
        if (byte >= dictionaryBytes) return invalid;
        const auto data = static_cast<std::uint8_t>(dictionary[byte / dictionaryChunk][byte % dictionaryChunk]);
        code = (code << 1) | ((data >> (7 - (cursor++ % 8))) & 1);
        if (code >= first && code < first + count) return alphabet[offset + code - first];
        first = (first + count) << 1;
        offset += count;
    }
    return invalid;
}

bool append(unsigned index, std::string& result) {
    if (index >= entryCount) return false;
    auto cursor = wordOffsets[index / dictionaryStride];
    const auto delta = index % dictionaryStride;
    for (unsigned word = 0; word <= delta; ++word) {
        unsigned before = 0, previous = 0;
        bool complete = false;
        for (unsigned i = 0; i <= 32; ++i) {
            const auto next = symbol(before, previous, cursor);
            if (next == invalid) return false;
            if (next == terminator) {
                complete = true;
                break;
            }
            if (word == delta) {
                if (next >= 32 && next < 127) result += char(next);
                else {
                    constexpr char hex[] = "0123456789ABCDEF";
                    result += "\\x";
                    result += hex[next >> 4];
                    result += hex[next & 15];
                }
            }
            before = previous;
            previous = next;
        }
        if (!complete) return false;
    }
    return true;
}

} // namespace js8_dictionary

std::string decompressJs8(const std::uint8_t* bits, std::size_t count) {
    if (!bits || count > 72) return {};
    std::string text;
    unsigned prefix = 0;
    for (std::size_t i = 0; i < count;) {
        if (count - i < 4) return {};
        unsigned digit = 0;
        for (unsigned j = 0; j < 4; ++j) digit = (digit << 1) | (bits[i++] & 1);
        if (digit >= 7) {
            prefix = prefix * 9 + digit - 6;
            if (prefix >= js8_dictionary::entryCount / 7 + 1) return {};
            continue;
        }
        if (i == count || !js8_dictionary::append(prefix * 7 + digit, text)) return {};
        if (bits[i++] & 1) text += ' ';
        prefix = 0;
    }
    return prefix ? std::string{} : text;
}

} // namespace ats
