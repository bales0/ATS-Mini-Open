#include "station_playlist.h"
#include "catalog_json.h"
#include "hls_playlist.h"
#include "network_pcm.h"

#include <cstring>
#include <iostream>
#include <vector>

namespace {
bool checkPcm(std::string_view input, unsigned block, unsigned rate, unsigned channels,
              bool raw, std::initializer_list<std::int16_t> expected, bool valid = true) {
    using namespace ats::localfm;
    struct Output {
        std::vector<std::int16_t> samples;
        unsigned rate, channels;
        bool matches = true;
    } output{{}, rate, channels};
    const auto sink = [](void* context, const std::int16_t* samples, std::size_t frames,
                         unsigned sampleRate, unsigned channelCount) -> std::size_t {
        auto& dst = *static_cast<Output*>(context);
        dst.matches &= sampleRate == dst.rate && channelCount == dst.channels;
        // Consume a frame at a time to exercise parser backpressure.
        dst.samples.insert(dst.samples.end(), samples, samples + channelCount);
        return std::min<std::size_t>(frames, 1);
    };
    NetworkPcm parser;
    parser.start(raw ? rate : 0, raw ? channels : 0);
    bool ended = false;
    for (unsigned i = 0; i < 2048; ++i) {
        switch (parser.step(sink, &output)) {
            case NetworkPcm::Step::End:
                return valid && ended && output.matches && output.samples == std::vector<std::int16_t>(expected);
            case NetworkPcm::Step::Invalid: return !valid;
            case NetworkPcm::Step::Input:
                if (ended) return false;
                if (input.empty()) {
                    parser.finish();
                    ended = true;
                } else {
                    const auto used = parser.push(reinterpret_cast<const std::uint8_t*>(input.data()),
                                                  std::min<std::size_t>(block, input.size()));
                    if (!used) return false;
                    input.remove_prefix(used);
                }
                break;
            default: break;
        }
    }
    return false;
}
}

int main()
{
    using namespace ats::localfm;
    constexpr char wave[] =
        "RIFF\x36\0\0\0WAVEJUNK\x01\0\0\0x\0"
        "fmt \x10\0\0\0\x01\0\x02\0\x80\xbb\0\0\0\xee\x02\0\x04\0\x10\0"
        "data\x08\0\0\0\x34\x12\0\x80\xff\x7f\xfe\xff";
    const std::string_view wav(wave, sizeof(wave) - 1);
    if (!checkPcm(wav, 1, 48000, 2, false, {4660, -32768, 32767, -2}) ||
        !checkPcm(wav, 1024, 48000, 2, false, {4660, -32768, 32767, -2}) ||
        !checkPcm(wav.substr(0, wav.size() - 1), 3, 48000, 2, false, {}, false) ||
        !checkPcm({ "\x12\x34\x80\0\x7f\xff\xff\xfe", 8 }, 1, 8000, 1, true, {4660, -32768, 32767, -2}) ||
        !checkPcm({ "\x12", 1 }, 1, 8000, 1, true, {}, false)) return 1;
    auto liveWave = std::string(wav);
    liveWave.replace(4, 4, 4, '\xff');
    liveWave.replace(50, 4, 4, '\xff');
    if (!checkPcm(liveWave, 5, 48000, 2, false, {4660, -32768, 32767, -2})) return 1;
    auto invalidWave = std::string(wav);
    invalidWave[4] = 4;
    if (!checkPcm(invalidWave, 2, 48000, 2, false, {}, false)) return 1;
    invalidWave = wav;
    invalidWave[42] = 2; // The declared block alignment disagrees with stereo.
    if (!checkPcm(invalidWave, 7, 48000, 2, false, {}, false)) return 1;
    StreamHeaders l16, monoL16, ambiguous;
    if (!l16.add("Content-Type", "audio/L16;channels=2;rate=\"44100\"") ||
        l16.content() != StreamHeaders::Content::L16 || l16.pcmRate != 44100 || l16.pcmChannels != 2 ||
        !monoL16.add("Content-Type", "audio/L16; rate=8000") || monoL16.pcmChannels != 1 ||
        ambiguous.add("Content-Type", "audio/L16; channels=2") ||
        ambiguous.content() != StreamHeaders::Content::Unsupported) return 1;
    PlaylistStation stations[stationPlaylistCapacity]{};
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
    HlsPlaylist playlist;
    using HlsResult = HlsPlaylist::Result;
    if (playlist.parse("#EXTM3U\n#EXT-X-TARGETDURATION:2\n#EXTINF:2,\na.aac\n") != HlsResult::Media ||
        playlist.parse("bad\n") != HlsResult::Invalid ||
        playlist.parse("#EXTM3U\n#EXT-X-TARGETDURATION:21\n") != HlsResult::Limit ||
        playlist.parse(std::string(HlsPlaylist::bodyLimit + 1, 'x')) != HlsResult::Limit ||
        playlist.parse("#EXTM3U\n#EXT-X-BYTERANGE:20@5\n") != HlsResult::Range ||
        playlist.parse("#EXTM3U\n#EXT-X-MAP:URI=\"i.mp4\",BYTERANGE=\"8@0\"\n") != HlsResult::Invalid ||
        playlist.parse("#EXTM3U\n#EXT-X-DISCONTINUITY\n") != HlsResult::Invalid ||
        playlist.parse("#EXTM3U\n#EXT-X-GAP\n") != HlsResult::Unsupported ||
        playlist.parse("#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=20000,CODECS=\"ac-3\"\na.m3u8\n") != HlsResult::Codec ||
        playlist.parse("#EXTM3U\n#EXT-X-KEY:METHOD=AES-128,URI=\"key\",IV=0x14gg\n") != HlsResult::Encrypted ||
        playlist.parse("#EXTM3U\n#EXT-X-KEY:METHOD=SAMPLE-AES\n") != HlsResult::Drm ||
        playlist.parse("#EXTM3U\n#EXT-X-TARGETDURATION:2\n#EXT-X-MAP:URI=\"a.mp4\"\n#EXTINF:2,\na.m4s\n"
                       "#EXT-X-MAP:URI=\"b.mp4\"\n#EXTINF:2,\nb.m4s\n") != HlsResult::Media ||
        playlist.segments[0].map != 1 || playlist.segments[1].map != 2 ||
        playlist.parse("#EXTM3U\n#EXT-X-MAP:OTHER=\"i.mp4\"\n") != HlsResult::Invalid) {
        std::cerr << "HLS diagnostics validation failed\n";
        return 1;
    }
    if (playlist.parse("#EXTM3U\n#EXT-X-TARGETDURATION:2\n#EXT-X-MEDIA-SEQUENCE:41\n"
                       "#EXT-X-DISCONTINUITY-SEQUENCE:7\n#EXT-X-MAP:URI=\"a.mp4\",BYTERANGE=\"128@0\"\n"
                       "#EXTINF:2,\n#EXT-X-BYTERANGE:1024@128\na.mp4\n#EXT-X-DISCONTINUITY\n"
                       "#EXTINF:2,\n#EXT-X-BYTERANGE:512\na.mp4\n") != HlsResult::Media ||
        playlist.sequence != 41 || playlist.maps[0].range.length != 128 ||
        playlist.segments[0].discontinuity != 7 || playlist.segments[1].discontinuity != 8 ||
        playlist.segments[1].media.range.offset != 1152 ||
        playlist.parse("#EXTM3U\n#EXT-X-TARGETDURATION:2\n#EXTINF:2,\n#EXT-X-BYTERANGE:16@0\na\n"
                       "#EXTINF:2,\n#EXT-X-BYTERANGE:16\nb\n") != HlsResult::Range ||
        playlist.parse("#EXTM3U\n#EXTINF:2,\n#EXT-X-BYTERANGE:2@18446744073709551615\na\n") != HlsResult::Range ||
        playlist.parse("#EXTM3U\n#EXT-X-DISCONTINUITY\n#EXT-X-DISCONTINUITY-SEQUENCE:2\n") != HlsResult::Discontinuity ||
        playlist.parse("#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=40000,CODECS=\"mp3\"\na\n") != HlsResult::Master ||
        playlist.parse("#EXTM3U\n#EXT-X-TARGETDURATION:2\n#EXT-X-KEY:METHOD=AES-128,URI=\"k1\",IV=0xabc\n"
                       "#EXT-X-MAP:URI=\"init\"\n#EXTINF:2,\na\n#EXT-X-KEY:METHOD=AES-128,URI=\"k2\"\n"
                       "#EXTINF:2,\nb\n#EXT-X-KEY:METHOD=NONE\n#EXTINF:2,\nc\n") != HlsResult::Media ||
        playlist.maps[0].key != 1 || playlist.segments[0].media.key != 1 ||
        playlist.segments[1].media.key != 2 || playlist.segments[2].media.key ||
        playlist.keys[0].iv[14] != 10 || playlist.keys[0].iv[15] != 188 || playlist.keys[1].explicitIv ||
        playlist.parse("#EXTM3U\n#EXT-X-KEY:METHOD=AES-128,URI=\"key\"\n#EXT-X-MAP:URI=\"init\"\n") != HlsResult::Encrypted)
        return 1;
    StreamHeaders partial;
    if (!partial.add("Content-Range", "bytes 128-1151/4096") || !partial.add("Content-Length", "1024") ||
        !partial.matchesRange({128, 1024}) || partial.matchesRange({0, 1024}) || partial.matchesRange({128, 1023}))
        return 1;
    StreamHeaders malformed;
    if (malformed.add("Content-Range", "bytes 10-19/19") || !malformed.add("Content-Range", "bytes */32"))
        return 1;
    constexpr std::string_view master =
        "#EXTM3U\n#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"music\",DEFAULT=YES,URI=\"audio-hi.m3u8\"\n"
        "#EXT-X-STREAM-INF:BANDWIDTH=192000,CODECS=\"avc1.4d401f,mp4a.40.2\",AUDIO=\"music\"\nvideo.m3u8\n"
        "#EXT-X-STREAM-INF:BANDWIDTH=64000,CODECS=\"mp4a.40.5\"\nlow.m3u8\n"
        "#EXT-X-STREAM-INF:BANDWIDTH=96000,CODECS=\"mp4a.40.29\"\nmid.m3u8\n"
        "#EXT-X-STREAM-INF:BANDWIDTH=32000,CODECS=\"mp4a.40.42\"\nunsupported.m3u8\n";
    if (playlist.parse(master) != HlsResult::Master || playlist.variantCount != 3 ||
        playlist.variants[playlist.select(HlsQuality::Auto)].uri != "low.m3u8" ||
        playlist.variants[playlist.select(HlsQuality::Standard)].uri != "mid.m3u8" ||
        playlist.variants[playlist.select(HlsQuality::High)].uri != "audio-hi.m3u8") return 1;
    constexpr std::string_view live =
        "#EXTM3U\n#EXT-X-TARGETDURATION:2\n#EXT-X-MEDIA-SEQUENCE:41\n"
        "#EXT-X-PROGRAM-DATE-TIME:2026-12-27T09:00:00.500+01:00\n#EXTINF:2.000,\na\n#EXTINF:1.75,\nb\n";
    constexpr std::string_view other =
        "#EXTM3U\n#EXT-X-TARGETDURATION:2\n#EXT-X-MEDIA-SEQUENCE:85\n"
        "#EXT-X-PROGRAM-DATE-TIME:2026-12-27T09:00:00.500+01:00\n#EXTINF:2.000,\nc\n#EXTINF:1.75,\nd\n";
    if (playlist.parse(live) != HlsResult::Media || playlist.segments[1].offsetMs != 2000 ||
        playlist.segments[1].durationMs != 1750) return 1;
    auto reference = playlist.segments[1];
    if (playlist.parse(other) != HlsResult::Media || playlist.sequence != 85 || playlist.match(reference) != 1)
        return 1;
    ++reference.discontinuity;
    if (playlist.match(reference) != playlist.count) return 1;
    reference.anchor = {};
    if (playlist.match(reference) != playlist.count) return 1;
    if (!response.add("Retry-After", " 12 ") || response.retryAfter != 12 ||
        !response.add("Retry-After", "Wed, 21 Oct 2015 07:28:00 GMT") || response.retryAfter <= 30 ||
        !response.add("Retry-After", "18446744073709551616") || response.retryAfter <= 30) return 1;
    if (!split("[{\"name\":\"Rádio } Ελληνικά\",\"meta\":{\"x\":[1]}},{}]", 2) ||
        !split("[]", 0) || split("[{},]", 2) || split("[{}", 2) || split("[{},{}]", 1) ||
        split("[{\"x\":[[[[1]]]]}]", 1) || split("[{\"url\":\"https://a\\u0000evil\"}]", 1) ||
        split("[{\"name\":\"\xed\xa0\x80\"}]", 1)) return 1;
    char line[640];
    formatPlsFooter(line, 0);
    if(!test(std::string(plsHeader) + line, {}, PlaylistResult::Empty, 0)) return 1;
    const auto longUrl = std::string("https://host.example/") + std::string(491, 'x');
    std::string exported = plsHeader;
    formatPlsEntry(line, 1, "Rádio Ελληνικά\r\nŽivě", longUrl.c_str());
    exported += line;
    formatPlsFooter(line, 1);
    exported += line;
    if(!test(exported, {}, PlaylistResult::Ok, 1) || stations[0].url.data() != longUrl ||
       std::strcmp(stations[0].name, "Rádio ΕλληνικάŽivě")) return 1;
    exported = plsHeader;
    auto url = longUrl;
    const auto fullName = std::string(56, 'x') + "#EXT-X-!";
    for(unsigned i = 0; i < 16; ++i) {
        url.back() = 'a' + i;
        formatPlsEntry(line, i + 1, fullName.c_str(), url.c_str());
        exported += line;
    }
    formatPlsFooter(line, 16);
    exported += line;
    if(!test(exported, {}, PlaylistResult::Ok, 16) || stations[15].url.data() != url ||
       stations[15].name != fullName) return 1;
    for(bool pls : {false, true}) {
        exported = pls ? plsHeader : "#EXTM3U\r\n";
        for(unsigned i = 0; i < stationPlaylistCapacity; ++i) {
            url.replace(url.size() - 3, 3, std::to_string(i + 100));
            if(pls) formatPlsEntry(line, i + 1, fullName.c_str(), url.c_str());
            else formatM3uEntry(line, fullName.c_str(), url.c_str());
            exported += line;
        }
        if(pls) {
            formatPlsFooter(line, stationPlaylistCapacity);
            exported += line;
        }
        std::fill(std::begin(stations), std::end(stations), PlaylistStation{});
        if(parseStationPlaylist(exported, {}, stations, stationPlaylistCapacity, count) != PlaylistResult::Ok ||
           count != stationPlaylistCapacity || stations[count - 1].url.data() != url ||
           stations[count - 1].name != fullName) return 1;
    }
    if (!test("\xef\xbb\xbf#EXTM3U\r\n#EXTINF:-1,Rádio\r\n/stream\r\nhttps://host.example/stream\r\n",
              "https://host.example/list", PlaylistResult::Ok, 1) ||
        std::strcmp(stations[0].name, "Rádio") ||
        !test("[playlist]\nTitle2=Example\nFile2=https://host.example/live\n", {}, PlaylistResult::Ok, 1) ||
        !test("#EXTM3U\n#EXT-X-TARGETDURATION:5\nhttps://host.example/segment\n", {}, PlaylistResult::Hls, 0) ||
        !test("file:///private", {}, PlaylistResult::Invalid, 0) ||
        !test("[Playlist]\nFile999=https://host.example/live", {}, PlaylistResult::Full, 0) ||
        !test("#EXTM3U", {}, PlaylistResult::Empty, 0) ||
        !test(std::string(stationPlaylistLimit + 1, 'x'), {}, PlaylistResult::Invalid, 0)) {
        std::cerr << "Station playlist validation failed\n";
        return 1;
    }
}
