#include "hls_playlist.h"

#include <charconv>

namespace ats::localfm {
namespace {

std::string_view trimLine(std::string_view text) {
    const auto first = text.find_first_not_of(" \r\t");
    if (first == std::string_view::npos) return {};
    return text.substr(first, text.find_last_not_of(" \r\t") - first + 1);
}

bool starts(std::string_view text, std::string_view prefix) {
    return text.substr(0, prefix.size()) == prefix;
}

template<typename Unsigned>
bool number(std::string_view text, Unsigned& value) {
    if (text.empty()) return false;
    const auto end = text.data() + text.size();
    const auto result = std::from_chars(text.data(), end, value);
    return result.ec == std::errc{} && result.ptr == end;
}

std::string_view attribute(std::string_view attrs, std::string_view name) {
    while (!attrs.empty()) {
        const auto equals = attrs.find('=');
        if (equals == std::string_view::npos) break;
        const auto key = attrs.substr(0, equals);
        attrs.remove_prefix(equals + 1);
        if (attrs.empty()) break;
        const bool quoted = attrs.front() == '"';
        const auto last = quoted ? attrs.find('"', 1) : attrs.find(',');
        if (quoted && last == std::string_view::npos) break;
        if (key == name) return quoted ? attrs.substr(1, last - 1) : attrs.substr(0, last);
        if (last == std::string_view::npos) break;
        const auto next = last + (quoted ? 1 : 0);
        if (next == attrs.size() || attrs[next] != ',') break;
        attrs.remove_prefix(next + 1);
    }
    return {};
}

} // namespace

HlsPlaylist::Result HlsPlaylist::parse(std::string_view body) {
    variant = {};
    sequence = count = targetSeconds = 0;
    ended = false;
    if (body.empty() || body.size() > bodyLimit || body.find('\0') != std::string_view::npos) return Result::Invalid;
    bool first = true, segment = false, master = false, variantNext = false;
    std::uint32_t nextBandwidth = 0, bestBandwidth = UINT32_MAX;
    std::string_view audio;
    while (!body.empty()) {
        const auto newline = body.find('\n');
        const auto line = trimLine(body.substr(0, newline));
        body = newline == std::string_view::npos ? std::string_view{} : body.substr(newline + 1);
        if (line.empty()) continue;
        if (first) {
            if (line != "#EXTM3U") return Result::Invalid;
            first = false;
        } else if (line.front() != '#') {
            if (variantNext) {
                if (nextBandwidth && nextBandwidth < bestBandwidth) {
                    bestBandwidth = nextBandwidth;
                    variant = line;
                }
                variantNext = false;
            } else {
                if (!segment || count == segments.size()) return Result::Invalid;
                segments[count++] = line;
                segment = false;
            }
        } else if (starts(line, "#EXTINF:")) {
            if (segment) return Result::Invalid;
            segment = true;
        } else if (starts(line, "#EXT-X-STREAM-INF:")) {
            if (variantNext) return Result::Invalid;
            master = variantNext = true;
            const auto attrs = line.substr(18);
            const auto codecs = attribute(attrs, "CODECS");
            nextBandwidth = 0;
            if ((codecs.empty() || codecs.find("mp4a.40.") != std::string_view::npos) &&
                !number(attribute(attrs, "BANDWIDTH"), nextBandwidth))
                nextBandwidth = 0;
        } else if (starts(line, "#EXT-X-MEDIA:")) {
            const auto attrs = line.substr(13);
            if (audio.empty() && attribute(attrs, "TYPE") == "AUDIO") audio = attribute(attrs, "URI");
        } else if (starts(line, "#EXT-X-TARGETDURATION:")) {
            if (!number(line.substr(22), targetSeconds) || !targetSeconds || targetSeconds > 20)
                return Result::Unsupported;
        } else if (starts(line, "#EXT-X-MEDIA-SEQUENCE:")) {
            if (!number(line.substr(22), sequence)) return Result::Invalid;
        } else if (starts(line, "#EXT-X-KEY:") || starts(line, "#EXT-X-SESSION-KEY:")) {
            if (attribute(line.substr(line.find(':') + 1), "METHOD") != "NONE") return Result::Unsupported;
        } else if (starts(line, "#EXT-X-MAP:") || starts(line, "#EXT-X-BYTERANGE:") ||
                   starts(line, "#EXT-X-SKIP:") || line == "#EXT-X-GAP" || line == "#EXT-X-DISCONTINUITY") {
            return Result::Unsupported;
        } else if (line == "#EXT-X-ENDLIST") {
            ended = true;
        }
    }
    if (first || segment || variantNext || (master && count)) return Result::Invalid;
    if (master) {
        if (!audio.empty()) variant = audio;
        return variant.empty() ? Result::Unsupported : Result::Master;
    }
    return count && targetSeconds && count <= UINT32_MAX - sequence ? Result::Media : Result::Invalid;
}

} // namespace ats::localfm
