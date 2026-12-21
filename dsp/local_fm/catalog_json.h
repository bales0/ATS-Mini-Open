#pragma once
#include <string_view>

namespace ats::localfm {
inline bool catalogUtf8(std::string_view text)
{
    for(size_t i = 0; i < text.size();) {
        const auto first = static_cast<unsigned char>(text[i++]);
        if(first < 0x80) continue;
        const unsigned n = first >= 0xc2 && first <= 0xdf ? 1 :
                           first >= 0xe0 && first <= 0xef ? 2 :
                           first >= 0xf0 && first <= 0xf4 ? 3 : 0;
        if(!n || n > text.size() - i) return false;
        const auto second = static_cast<unsigned char>(text[i]);
        if((first == 0xe0 && second < 0xa0) || (first == 0xed && second >= 0xa0) ||
           (first == 0xf0 && second < 0x90) || (first == 0xf4 && second >= 0x90)) return false;
        for(unsigned j = 0; j < n; ++j)
            if((static_cast<unsigned char>(text[i++]) & 0xc0) != 0x80) return false;
    }
    return true;
}

template<typename Consume>
bool splitCatalogObjects(std::string_view text, unsigned limit, Consume consume)
{
    if(!catalogUtf8(text) || text.find('\0') != text.npos || text.find("\\u0000") != text.npos) return false;
    size_t i = 0;
    const auto blanks = [&] { while(i < text.size() && std::string_view(" \r\n\t").find(text[i]) != text.npos) ++i; };
    blanks();
    if(i == text.size() || text[i++] != '[') return false;
    blanks();
    for(unsigned count = 0; i < text.size() && text[i] != ']'; ++count) {
        if(count == limit || text[i] != '{') return false;
        const auto begin = i;
        unsigned depth = 0;
        bool quoted = false, escaped = false;
        do {
            if(i == text.size() || i - begin == 4096) return false;
            const char byte = text[i++];
            if(quoted) {
                if(escaped) escaped = false;
                else if(byte == '\\') escaped = true;
                else if(byte == '"') quoted = false;
            } else if(byte == '"') quoted = true;
            else if(byte == '{' || byte == '[') {
                if(++depth > 4) return false;
            } else if(byte == '}' || byte == ']') --depth;
        } while(depth);
        if(!consume(text.substr(begin, i - begin))) return false;
        blanks();
        if(i == text.size()) return false;
        if(text[i] == ']') break;
        if(text[i++] != ',') return false;
        blanks();
        if(i == text.size() || text[i] == ']') return false;
    }
    if(i == text.size() || text[i++] != ']') return false;
    blanks();
    return i == text.size();
}
}
