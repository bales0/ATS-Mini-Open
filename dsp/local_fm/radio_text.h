#pragma once

#include <cstdint>
#include <string_view>

namespace ats::localfm {

// ICY metadata has no mandatory encoding. Preserve UTF-8 and accept Windows-1252.
inline void copyRadioText(char* output, std::size_t capacity, std::string_view input) {
    static constexpr std::uint16_t Windows1252[] = {
        0x20ac, '?', 0x201a, 0x0192, 0x201e, 0x2026, 0x2020, 0x2021,
        0x02c6, 0x2030, 0x0160, 0x2039, 0x0152, '?', 0x017d, '?',
        '?', 0x2018, 0x2019, 0x201c, 0x201d, 0x2022, 0x2013, 0x2014,
        0x02dc, 0x2122, 0x0161, 0x203a, 0x0153, '?', 0x017e, 0x0178
    };
    if (!capacity) return;
    std::size_t used = 0;
    while (!input.empty() && used + 1 < capacity) {
        const auto first = static_cast<unsigned char>(input.front());
        const unsigned width = first >= 0xc2 && first <= 0xdf ? 2 :
                               first >= 0xe0 && first <= 0xef ? 3 :
                               first >= 0xf0 && first <= 0xf4 ? 4 : 0;
        bool valid = width && input.size() >= width;
        for (unsigned i = 1; valid && i < width; ++i)
            valid = (static_cast<unsigned char>(input[i]) & 0xc0) == 0x80;
        if (valid) {
            const auto next = static_cast<unsigned char>(input[1]);
            valid = (first != 0xe0 || next >= 0xa0) && (first != 0xed || next < 0xa0) &&
                    (first != 0xf0 || next >= 0x90) && (first != 0xf4 || next < 0x90);
        }
        if (valid) {
            if (width >= capacity - used) break;
            for (unsigned i = 0; i < width; ++i) output[used++] = input[i];
            input.remove_prefix(width);
        } else {
            const auto code = first >= 0x80 && first < 0xa0 ? Windows1252[first - 0x80] :
                              first < 32 || first == 127 ? '?' : first;
            const unsigned size = code < 128 ? 1 : code < 2048 ? 2 : 3;
            if (size >= capacity - used) break;
            if (size == 3) {
                output[used++] = static_cast<char>(0xe0 | (code >> 12));
                output[used++] = static_cast<char>(0x80 | ((code >> 6) & 63));
            } else if (size == 2) output[used++] = static_cast<char>(0xc0 | (code >> 6));
            output[used++] = static_cast<char>(size == 1 ? code : 0x80 | (code & 63));
            input.remove_prefix(1);
        }
    }
    output[used] = '\0';
}

}
