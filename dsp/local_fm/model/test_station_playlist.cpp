#include "station_playlist.h"
#include "catalog_json.h"

#include <cstring>
#include <iostream>

int main()
{
    using namespace ats::localfm;
    PlaylistStation stations[16]{};
    unsigned count = 0;
    const auto test = [&](std::string_view input, std::string_view base, PlaylistResult expected, unsigned size) {
        std::fill(std::begin(stations), std::end(stations), PlaylistStation{});
        return parseStationPlaylist(input, base, stations, 16, count) == expected &&
               (expected != PlaylistResult::Ok || count == size);
    };
    const auto split = [](std::string_view text, unsigned limit) {
        return splitCatalogObjects(text, limit, [](std::string_view) { return true; });
    };
    StreamHeaders response;
    if (!response.add("Retry-After", " 12 ") || response.retryAfter != 12 ||
        !response.add("Retry-After", "Wed, 21 Oct 2015 07:28:00 GMT") || response.retryAfter <= 30 ||
        !response.add("Retry-After", "18446744073709551616") || response.retryAfter <= 30) return 1;
    if (!split("[{\"name\":\"Rádio } Ελληνικά\",\"meta\":{\"x\":[1]}},{}]", 2) ||
        !split("[]", 0) || split("[{},]", 2) || split("[{}", 2) || split("[{},{}]", 1) ||
        split("[{\"x\":[[[[1]]]]}]", 1) || split("[{\"url\":\"https://a\\u0000evil\"}]", 1) ||
        split("[{\"name\":\"\xed\xa0\x80\"}]", 1)) return 1;
    if (!test("\xef\xbb\xbf#EXTM3U\r\n#EXTINF:-1,Rádio\r\n/stream\r\nhttps://host.example/stream\r\n",
              "https://host.example/list", PlaylistResult::Ok, 1) ||
        std::strcmp(stations[0].name, "Rádio") ||
        !test("[playlist]\nTitle2=Example\nFile2=https://host.example/live\n", {}, PlaylistResult::Ok, 1) ||
        !test("#EXTM3U\n#EXT-X-TARGETDURATION:5\nhttps://host.example/segment\n", {}, PlaylistResult::Hls, 0) ||
        !test("file:///private", {}, PlaylistResult::Invalid, 0) ||
        !test("[Playlist]\nFile999=https://host.example/live", {}, PlaylistResult::Full, 0) ||
        !test("#EXTM3U", {}, PlaylistResult::Empty, 0) ||
        !test(std::string(8193, 'x'), {}, PlaylistResult::Invalid, 0)) {
        std::cerr << "Station playlist validation failed\n";
        return 1;
    }
}
