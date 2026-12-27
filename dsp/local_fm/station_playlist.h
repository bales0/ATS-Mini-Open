#pragma once
#include "stream_headers.h"
#include "radio_text.h"
#include <algorithm>
#include <cstdio>

namespace ats::localfm {
struct PlaylistStation { char name[65]{}; StreamUrl url{}; };
enum class PlaylistResult { Ok, Empty, Invalid, Hls, Full };
inline constexpr unsigned stationPlaylistCapacity = 250;
inline constexpr unsigned stationPlaylistLimit = 160000;

inline constexpr char plsHeader[] = "[playlist]\r\n";

inline void copyPlaylistTitle(char (&title)[65], const char *name)
{
    unsigned size = 0;
    for(unsigned char c : std::string_view(name)) {
        if(size == sizeof(title) - 1) break;
        if(c >= 32 && c != 127) title[size++] = c;
    }
    title[size] = 0;
}

inline int formatM3uEntry(char (&line)[640], const char *name, const char *url)
{
    char title[65];
    copyPlaylistTitle(title, name);
    return snprintf(line, sizeof(line), "#EXTINF:-1,%s\r\n%s\r\n", title, url);
}

inline int formatPlsEntry(char (&line)[640], unsigned index, const char *name, const char *url)
{
    char title[65];
    copyPlaylistTitle(title, name);
    return snprintf(line, sizeof(line), "File%u=%s\r\nTitle%u=%s\r\nLength%u=-1\r\n",
                    index, url, index, title, index);
}

inline int formatPlsFooter(char (&line)[640], unsigned count)
{
    return snprintf(line, sizeof(line), "NumberOfEntries=%u\r\nVersion=2\r\n", count);
}

inline PlaylistResult parseStationPlaylist(std::string_view input, std::string_view origin,
                                           PlaylistStation *output, unsigned capacity, unsigned &count)
{
    count = 0;
    if (input.size() > stationPlaylistLimit || input.find('\0') != input.npos || !capacity || capacity > stationPlaylistCapacity)
        return PlaylistResult::Invalid;
    if (input.substr(0, 3) == "\xef\xbb\xbf") input.remove_prefix(3);
    const auto trim = [](std::string_view line) {
        const auto first = line.find_first_not_of(" \t\r");
        return first == line.npos ? std::string_view{} : line.substr(first, line.find_last_not_of(" \t\r") - first + 1);
    };
    const auto setUrl = [&](PlaylistStation &item, std::string_view value) {
        if (validStreamUrl(value)) {
            std::copy(value.begin(), value.end(), item.url.begin());
            item.url[value.size()] = 0;
            return true;
        }
        return !origin.empty() && resolveStreamUrl(origin, value, item.url);
    };
    input = trim(input);
    const bool pls = input.substr(0, 10) == "[playlist]" || input.substr(0, 10) == "[Playlist]";
    unsigned used = 0;
    std::string_view title;
    while(!input.empty()) {
        const auto end = input.find('\n');
        const auto line = trim(input.substr(0, end));
        input.remove_prefix(end == input.npos ? input.size() : end + 1);
        if (line.empty()) continue;
        if (pls) {
            const auto eq = line.find('=');
            if (eq == line.npos) continue;
            const auto key = line.substr(0, eq);
            const bool file = key.substr(0, 4) == "File";
            if (!file && key.substr(0, 5) != "Title") continue;
            unsigned index = 0;
            for(char c : key.substr(file ? 4 : 5)) {
                if(c < '0' || c > '9') return PlaylistResult::Invalid;
                if(index > capacity) return PlaylistResult::Full;
                index = index * 10 + c - '0';
            }
            if(!index || index > capacity) return PlaylistResult::Full;
            auto &item = output[index - 1];
            const auto value = trim(line.substr(eq + 1));
            if (file && !setUrl(item, value)) return PlaylistResult::Invalid;
            if (!file) copyRadioText(item.name, sizeof(item.name), value);
            used = std::max(used, index);
        } else if (line.substr(0, 7) == "#EXT-X-") {
            return PlaylistResult::Hls;
        } else if (line.substr(0, 8) == "#EXTINF:") {
            const auto comma = line.find(',');
            title = comma == line.npos ? std::string_view{} : trim(line.substr(comma + 1));
        } else if (line.front() != '#') {
            if (used == capacity) return PlaylistResult::Full;
            auto &item = output[used++];
            if(!setUrl(item, line)) return PlaylistResult::Invalid;
            copyRadioText(item.name, sizeof(item.name), title);
            title = {};
        }
    }
    for(unsigned i = 0; i < used; ++i) {
        if(!output[i].url[0]) continue;
        bool duplicate = false;
        for(unsigned j = 0; j < count; ++j) duplicate |= output[j].url == output[i].url;
        if (duplicate) continue;
        if(!output[i].name[0]) copyRadioText(output[i].name, sizeof(output[i].name), output[i].url.data());
        output[count++] = output[i];
    }
    return count ? PlaylistResult::Ok : PlaylistResult::Empty;
}
}
