#include "hls_playlist.h"

#include <charconv>
#include <algorithm>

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

bool byteRange(std::string_view text, StreamRange& range, bool& implicit) {
    const auto mark = text.find('@');
    implicit = mark == text.npos;
    range = {};
    return number(text.substr(0, mark), range.length) && range.length && range.length <= HlsPlaylist::segmentLimit &&
           (implicit || number(text.substr(mark + 1), range.offset)) && range.offset <= UINT64_MAX - range.length;
}

bool inheritRange(StreamRange& range, StreamRange previous) {
    if (!previous.length) return false;
    range.offset = previous.offset + previous.length;
    return range.offset <= UINT64_MAX - range.length;
}

unsigned durationMs(std::string_view text) {
    text = text.substr(0, text.find(','));
    const auto dot = text.find('.');
    unsigned seconds;
    if (!number(text.substr(0, dot), seconds) || seconds > 20) return 0;
    if (dot == text.npos) return seconds * 1000;
    const auto fraction = text.substr(dot + 1);
    if (fraction.empty() || fraction.find_first_not_of("0123456789") != fraction.npos) return 0;
    unsigned ms = 0;
    for (unsigned i = 0; i < 3; ++i) ms = ms * 10 + (i < fraction.size() ? fraction[i] - '0' : 0);
    return seconds * 1000 + ms;
}

bool validAnchor(std::string_view time) {
    if (time.size() < 20 || time.size() > 35 || time[4] != '-' || time[7] != '-' || time[10] != 'T' ||
        time[13] != ':' || time[16] != ':') return false;
    unsigned year, month, day, hour, minute, seconds;
    if (!number(time.substr(0, 4), year) || !year ||
        !number(time.substr(5, 2), month) || !month || month > 12 ||
        !number(time.substr(8, 2), day) || !day || day > 31 ||
        !number(time.substr(11, 2), hour) || hour > 23 ||
        !number(time.substr(14, 2), minute) || minute > 59 ||
        !number(time.substr(17, 2), seconds) || seconds > 59) return false;
    time.remove_prefix(19);
    if (time.front() == '.') {
        time.remove_prefix(1);
        const auto zone = time.find_first_not_of("0123456789");
        if (zone == time.npos || !zone) return false;
        time.remove_prefix(zone);
    }
    return time == "Z" || (time.size() == 6 && (time[0] == '+' || time[0] == '-') && time[3] == ':' &&
                           number(time.substr(1, 2), hour) && hour <= 23 &&
                           number(time.substr(4, 2), minute) && minute <= 59);
}

bool supportedCodecs(std::string_view codecs) {
    if (codecs.empty()) return true;
    while (!codecs.empty()) {
        const auto comma = codecs.find(',');
        const auto codec = trimLine(codecs.substr(0, comma));
        unsigned profile = 0;
        if (starts(codec, "mp4a.40.") && number(codec.substr(8), profile) &&
            (profile == 2 || profile == 5 || profile == 29)) return true;
        if (codec == "fLaC" || codec == "flac" || codec == "opus" || codec == "mp3" ||
            codec == "mp4a.6B" || codec == "mp4a.6b" || codec == "mp4a.69") return true;
        if (comma == codecs.npos) break;
        codecs.remove_prefix(comma + 1);
    }
    return false;
}

bool parseIv(std::string_view text, std::array<std::uint8_t, 16>& iv) {
    if (text.size() < 3 || text.size() > 34 || (text.substr(0, 2) != "0x" && text.substr(0, 2) != "0X")) return false;
    text.remove_prefix(2);
    for (unsigned i = 0; i < text.size(); ++i) {
        const char c = text[text.size() - 1 - i];
        unsigned value;
        if (c >= '0' && c <= '9') value = c - '0';
        else if (c >= 'a' && c <= 'f') value = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') value = c - 'A' + 10;
        else return false;
        iv[15 - i / 2] |= value << (4 * (i % 2));
    }
    return true;
}

} // namespace

HlsPlaylist::Result HlsPlaylist::parse(std::string_view body) {
    variant = {};
    sequence = count = targetSeconds = variantCount = 0;
    ended = false;
    if (body.size() > bodyLimit) return Result::Limit;
    if (body.empty() || body.find('\0') != std::string_view::npos) return Result::Invalid;
    bool first = true, segment = false, master = false, variantNext = false;
    bool implicit = false, seenBoundary = false, seenDiscontinuitySequence = false;
    StreamRange range;
    unsigned mapsUsed = 0, keysUsed = 0, activeKey = 0;
    std::uint32_t discontinuity = 0;
    unsigned duration = 0, timeOffset = 0;
    std::string_view anchor;
    const auto playlist = body;
    Variant candidate;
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
                if (candidate.bandwidth) {
                    candidate.uri = line;
                    if (variantCount < variants.size()) variants[variantCount++] = candidate;
                    else {
                        const auto order = [](const Variant& a, const Variant& b) { return a.bandwidth < b.bandwidth; };
                        const auto highest = std::max_element(variants.begin(), variants.end(), order);
                        if (candidate.bandwidth > highest->bandwidth) *highest = candidate;
                        else {
                            std::iter_swap(highest, variants.end() - 1);
                            const auto spill = std::max_element(variants.begin(), variants.end() - 1, order);
                            if (candidate.bandwidth < spill->bandwidth) *spill = candidate;
                        }
                    }
                }
                variantNext = false;
            } else {
                if (!segment) return Result::Invalid;
                if (count == segments.size()) return Result::Limit;
                if (implicit && (!count || segments[count - 1].media.uri != line ||
                                 !inheritRange(range, segments[count - 1].media.range))) return Result::Range;
                segments[count++] = {{line, range, activeKey}, discontinuity, mapsUsed, anchor, timeOffset, duration};
                timeOffset += duration;
                range = {};
                implicit = false;
                segment = false;
            }
        } else if (starts(line, "#EXTINF:")) {
            if (segment) return Result::Invalid;
            segment = true;
            duration = durationMs(line.substr(8));
            if (!duration) return Result::Invalid;
        } else if (starts(line, "#EXT-X-PROGRAM-DATE-TIME:")) {
            const auto time = line.substr(25);
            anchor = validAnchor(time) ? time : std::string_view{};
            timeOffset = 0;
        } else if (starts(line, "#EXT-X-STREAM-INF:")) {
            if (variantNext) return Result::Invalid;
            master = variantNext = true;
            const auto attrs = line.substr(18);
            const auto codecs = attribute(attrs, "CODECS");
            candidate = {};
            candidate.group = attribute(attrs, "AUDIO");
            candidate.codecs = codecs;
            if (supportedCodecs(codecs) && !number(attribute(attrs, "BANDWIDTH"), candidate.bandwidth))
                candidate.bandwidth = 0;
        } else if (starts(line, "#EXT-X-TARGETDURATION:")) {
            if (!number(line.substr(22), targetSeconds) || !targetSeconds) return Result::Invalid;
            if (targetSeconds > 20) return Result::Limit;
        } else if (starts(line, "#EXT-X-MEDIA-SEQUENCE:")) {
            if (!number(line.substr(22), sequence)) return Result::Invalid;
        } else if (starts(line, "#EXT-X-KEY:") || starts(line, "#EXT-X-SESSION-KEY:")) {
            const auto attrs = line.substr(line.find(':') + 1);
            const auto method = attribute(attrs, "METHOD"), format = attribute(attrs, "KEYFORMAT");
            if (method.empty()) return Result::Invalid;
            if (method == "SAMPLE-AES" || method == "SAMPLE-AES-CTR" || (!format.empty() && format != "identity"))
                return Result::Drm;
            if (starts(line, "#EXT-X-SESSION-KEY:")) {
                if (method != "AES-128") return Result::Encrypted;
                continue;
            }
            if (method == "NONE") { activeKey = 0; continue; }
            if (method != "AES-128") return Result::Encrypted;
            const auto version = attribute(attrs, "KEYFORMATVERSIONS");
            if (!version.empty() && version != "1") return Result::Encrypted;
            if (keysUsed == keys.size()) return Result::Limit;
            Key key;
            key.uri = attribute(attrs, "URI");
            const auto iv = attribute(attrs, "IV");
            key.explicitIv = !iv.empty();
            if (key.uri.empty() || (key.explicitIv && !parseIv(iv, key.iv))) return Result::Encrypted;
            keys[keysUsed++] = key;
            activeKey = keysUsed;
        } else if (starts(line, "#EXT-X-MAP:")) {
            const auto attrs = line.substr(11);
            const auto uri = attribute(attrs, "URI");
            if (uri.empty()) return Result::Invalid;
            Resource map{uri, {}, activeKey};
            if (activeKey && !keys[activeKey - 1].explicitIv) return Result::Encrypted;
            const auto bytes = attribute(attrs, "BYTERANGE");
            bool implicitMap = false;
            if (!bytes.empty() && (!byteRange(bytes, map.range, implicitMap) ||
                (implicitMap && (!mapsUsed || maps[mapsUsed - 1].uri != uri ||
                                 !inheritRange(map.range, maps[mapsUsed - 1].range))))) return Result::Range;
            if (mapsUsed && maps[mapsUsed - 1].uri == uri && maps[mapsUsed - 1].range == map.range &&
                maps[mapsUsed - 1].key == map.key) continue;
            if (mapsUsed == maps.size()) return Result::Limit;
            maps[mapsUsed++] = map;
        } else if (starts(line, "#EXT-X-BYTERANGE:")) {
            if (range.length || !byteRange(line.substr(17), range, implicit)) return Result::Range;
        } else if (starts(line, "#EXT-X-DISCONTINUITY-SEQUENCE:")) {
            if (seenDiscontinuitySequence || seenBoundary || count || !number(line.substr(30), discontinuity))
                return Result::Discontinuity;
            seenDiscontinuitySequence = true;
        } else if (line == "#EXT-X-DISCONTINUITY") {
            if (discontinuity == UINT32_MAX) return Result::Discontinuity;
            ++discontinuity;
            seenBoundary = true;
            anchor = {};
            timeOffset = 0;
        }
        else if (starts(line, "#EXT-X-SKIP:") || line == "#EXT-X-GAP" || line == "#EXT-X-I-FRAMES-ONLY") {
            return Result::Unsupported;
        } else if (line == "#EXT-X-ENDLIST") {
            ended = true;
        }
    }
    if (range.length) return Result::Range;
    if (first || segment || variantNext || (master && (count || mapsUsed || seenBoundary))) return Result::Invalid;
    if (master) {
        if (!variantCount) return Result::Codec;
        std::sort(variants.begin(), variants.begin() + variantCount,
                  [](const Variant& a, const Variant& b) { return a.bandwidth < b.bandwidth; });
        for (unsigned i = 0; i < variantCount; ++i) {
            auto& item = variants[i];
            if (item.group.empty()) continue;
            std::string_view audio;
            unsigned priority = 0;
            body = playlist;
            while (!body.empty()) {
                const auto newline = body.find('\n');
                const auto line = trimLine(body.substr(0, newline));
                body = newline == std::string_view::npos ? std::string_view{} : body.substr(newline + 1);
                if (!starts(line, "#EXT-X-MEDIA:")) continue;
                const auto attrs = line.substr(13);
                if (attribute(attrs, "TYPE") != "AUDIO" || attribute(attrs, "GROUP-ID") != item.group) continue;
                const auto uri = attribute(attrs, "URI");
                const unsigned rank = attribute(attrs, "DEFAULT") == "YES" ? 3 :
                                      attribute(attrs, "AUTOSELECT") == "YES" ? 2 : 1;
                // A rendition without a URI is carried inside the selected variant.
                if (rank > priority) {
                    audio = uri;
                    priority = rank;
                }
            }
            if (!audio.empty()) item.uri = audio;
        }
        variant = variants[0].uri;
        return Result::Master;
    }
    return count && targetSeconds && count <= UINT32_MAX - sequence ? Result::Media : Result::Invalid;
}

unsigned HlsPlaylist::select(HlsQuality quality) const {
    if (!variantCount) return 0;
    if (quality == HlsQuality::High) return variantCount - 1;
    if (quality == HlsQuality::Standard) return variantCount / 2;
    return 0;
}

unsigned HlsPlaylist::match(const Segment& reference) const {
    if (reference.anchor.empty()) return count;
    unsigned found = count;
    for (unsigned i = 0; i < count; ++i) {
        const auto& segment = segments[i];
        if (segment.anchor != reference.anchor || segment.offsetMs != reference.offsetMs ||
            segment.discontinuity != reference.discontinuity || segment.durationMs != reference.durationMs) continue;
        if (found != count) return count;
        found = i;
    }
    return found;
}

} // namespace ats::localfm
