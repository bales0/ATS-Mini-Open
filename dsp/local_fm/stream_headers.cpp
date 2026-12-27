#include "stream_headers.h"
#include "radio_text.h"

#include <algorithm>
#include <charconv>

namespace ats::localfm {
namespace {

char lower(char c) {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

bool equal(std::string_view a, std::string_view b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
        return lower(x) == lower(y);
    });
}

std::string_view trim(std::string_view value) {
    const auto first = value.find_first_not_of(" \t");
    if (first == std::string_view::npos) return {};
    return value.substr(first, value.find_last_not_of(" \t") - first + 1);
}

bool decimal(std::string_view text, std::uint64_t& value) {
    if (text.empty()) return false;
    const auto end = text.data() + text.size();
    const auto result = std::from_chars(text.data(), end, value);
    return result.ec == std::errc{} && result.ptr == end;
}

bool linearPcm(std::string_view params, unsigned& rate, unsigned& channels) {
    while (!params.empty()) {
        params.remove_prefix(1);
        const auto next = params.find(';');
        const auto pair = trim(params.substr(0, next));
        params = next == params.npos ? std::string_view{} : params.substr(next);
        const auto equals = pair.find('=');
        if (equals == pair.npos) return false;
        const auto key = trim(pair.substr(0, equals));
        auto value = trim(pair.substr(equals + 1));
        if (value.size() >= 2 && value.front() == '"' && value.back() == '"')
            value = value.substr(1, value.size() - 2);
        std::uint64_t number;
        if (!decimal(value, number)) return false;
        if (equal(key, "rate") && !rate && number >= 8000 && number <= 48000) rate = number;
        else if (equal(key, "channels") && !channels && (number == 1 || number == 2)) channels = number;
        else return false;
    }
    if (!channels) channels = 1;
    return rate != 0;
}

template <std::size_t N>
bool store(std::array<char, N>& field, std::string_view value) {
    if (value.empty() || value.size() >= N || field.front()) return false;
    std::copy(value.begin(), value.end(), field.begin());
    field[value.size()] = '\0';
    return true;
}

} // namespace

bool validStreamUrl(std::string_view url) {
    if (url.size() > StreamHeaders::maxUrl || url.find_first_of("\\#") != std::string_view::npos) return false;
    for (const unsigned char c : url) {
        if (c <= 32 || c >= 127) return false;
    }
    if (url.substr(0, 8) == "https://") url.remove_prefix(8);
    else if (url.substr(0, 7) == "http://") url.remove_prefix(7);
    else return false;
    const auto host = url.substr(0, url.find_first_of("/?"));
    return !host.empty() && host.find('@') == std::string_view::npos;
}

bool StreamHeaders::add(std::string_view key, std::string_view value) {
    if (key.empty() || key.size() > 128 || value.size() > 1024) return false;
    bytes += key.size() + value.size() + 4;
    if (bytes > 8192) return false;
    value = trim(value);
    if (equal(key, "Location")) return store(location, value);
    if (equal(key, "Content-Type")) {
        const auto divider = value.find(';');
        if (!store(mime, trim(value.substr(0, divider)))) return false;
        return !equal(mime.data(), "audio/L16") ||
               (divider != value.npos && linearPcm(value.substr(divider), pcmRate, pcmChannels));
    }
    if (equal(key, "Content-Encoding")) return equal(value, "identity");
    if (equal(key, "Content-Length")) {
        if (hasLength || !decimal(value, contentLength)) return false;
        hasLength = true;
        return true;
    }
    if (equal(key, "Content-Range")) {
        if (hasRange || value.substr(0, 6) != "bytes ") return false;
        value.remove_prefix(6);
        if (value.substr(0, 2) == "*/") {
            std::uint64_t size = 0;
            return decimal(value.substr(2), size);
        }
        const auto dash = value.find('-'), slash = value.find('/');
        if (slash == value.npos || dash >= slash) return false;
        const auto total = value.substr(slash + 1);
        std::uint64_t size = 0;
        if (!decimal(value.substr(0, dash), rangeFirst) || !decimal(value.substr(dash + 1, slash - dash - 1), rangeLast) ||
            rangeLast < rangeFirst || (total != "*" && (!decimal(total, size) || size <= rangeLast))) return false;
        hasRange = true;
        return true;
    }
    if (equal(key, "Retry-After")) {
        std::uint32_t seconds = 0;
        const auto end = value.data() + value.size();
        const auto result = std::from_chars(value.data(), end, seconds);
        if (result.ec == std::errc{} && result.ptr == end) retryAfter = seconds;
        else retryAfter = 0xffffffffu; // Leave dates and invalid delays to the operator.
        return true;
    }
    if (equal(key, "icy-name")) {
        copyRadioText(station.data(), station.size(), value);
    } else if (equal(key, "icy-metaint")) {
        if (hasInterval || value.empty()) return false;
        const auto end = value.data() + value.size();
        const auto result = std::from_chars(value.data(), end, interval);
        if (result.ec != std::errc{} || result.ptr != end || interval == 0 || interval > 16 * 1024 * 1024) return false;
        hasInterval = true;
    }
    return true;
}

bool StreamHeaders::matchesRange(StreamRange range) const {
    return range.length && hasRange && rangeFirst == range.offset && rangeLast - rangeFirst == range.length - 1 &&
           (!hasLength || contentLength == range.length);
}

StreamHeaders::Content StreamHeaders::content(std::string_view url) const {
    const std::string_view value(mime.data());
    if (equal(value, "text/plain")) {
        const auto path = url.substr(0, url.find('?'));
        if (path.size() >= 5 && equal(path.substr(path.size() - 5), ".m3u8")) return Content::Playlist;
    }
    if (value.empty() || equal(value, "application/octet-stream") || equal(value, "binary/octet-stream")) {
        url = url.substr(0, url.find('?'));
        const auto dot = url.rfind('.');
        const auto suffix = dot == std::string_view::npos ? std::string_view{} : url.substr(dot);
        if (equal(suffix, ".ogg") || equal(suffix, ".oga") || equal(suffix, ".opus")) return Content::Ogg;
        if (equal(suffix, ".flac")) return Content::Flac;
        if (equal(suffix, ".aac")) return Content::Aac;
        if (equal(suffix, ".wav") || equal(suffix, ".wave")) return Content::Wave;
        if (equal(suffix, ".m3u8") || equal(suffix, ".m3u") || equal(suffix, ".pls")) return Content::Playlist;
        return Content::Mp3;
    }
    if (equal(value, "audio/mpeg") || equal(value, "audio/mp3") ||
        equal(value, "audio/x-mpeg") || equal(value, "audio/x-mp3")) return Content::Mp3;
    if (equal(value, "audio/wav") || equal(value, "audio/wave") ||
        equal(value, "audio/x-wav") || equal(value, "audio/vnd.wave")) return Content::Wave;
    if (equal(value, "audio/L16") && pcmRate) return Content::L16;
    if (equal(value, "audio/aac") || equal(value, "audio/aacp") || equal(value, "audio/x-aac") ||
        equal(value, "audio/aac-adts") || equal(value, "audio/vnd.dlna.adts")) return Content::Aac;
    if (equal(value, "audio/ogg") || equal(value, "application/ogg") || equal(value, "audio/x-ogg") ||
        equal(value, "audio/opus") || equal(value, "audio/vorbis") || equal(value, "audio/x-vorbis+ogg"))
        return Content::Ogg;
    if (equal(value, "audio/flac") || equal(value, "audio/x-flac") || equal(value, "application/flac"))
        return Content::Flac;
    if (equal(value, "audio/x-mpegurl") || equal(value, "audio/mpegurl") ||
        equal(value, "application/x-mpegurl") || equal(value, "application/mpegurl") ||
        equal(value, "application/vnd.apple.mpegurl") || equal(value, "audio/vnd.apple.mpegurl") ||
        equal(value, "audio/x-scpls") || equal(value, "application/x-scpls")) return Content::Playlist;
    return Content::Unsupported;
}

bool resolveStreamUrl(std::string_view origin, std::string_view target, StreamUrl& url) {
    if (!validStreamUrl(origin) || target.empty()) return false;
    StreamUrl resolved{};
    std::string_view base;
    const auto scheme = origin.find(':');
    const auto authority = origin.substr(0, origin.find_first_of("/?", scheme + 3));
    const auto path = origin.substr(0, origin.find('?'));
    bool slash = false;
    if (target.substr(0, 2) == "//") base = origin.substr(0, scheme + 1);
    else if (target.front() == '/') base = authority;
    else if (target.front() == '?') base = path;
    else if (target.find(':') >= target.find_first_of("/?")) {
        base = path == authority ? authority : path.substr(0, path.rfind('/') + 1);
        slash = path == authority;
    }
    const auto offset = base.size() + slash;
    if (offset >= resolved.size() || target.size() >= resolved.size() - offset) return false;
    std::copy(base.begin(), base.end(), resolved.begin());
    if (slash) resolved[base.size()] = '/';
    std::copy(target.begin(), target.end(), resolved.begin() + offset);
    const std::string_view value(resolved.data());
    if (!validStreamUrl(value) || (origin.substr(0, 8) == "https://" && value.substr(0, 8) != "https://")) {
        return false;
    }
    url = resolved;
    return true;
}

bool playlistStreamUrl(std::string_view origin, std::string_view playlist, StreamUrl& url) {
    if (playlist.empty() || playlist.size() > 4096 || playlist.find('\0') != std::string_view::npos ||
        playlist.find("#EXT-X-") != std::string_view::npos) return false;
    while (!playlist.empty()) {
        const auto end = playlist.find_first_of("\r\n");
        auto line = trim(playlist.substr(0, end));
        if (line.substr(0, 5) == "File1" && line.substr(5, 1) == "=") line.remove_prefix(6);
        if ((line.substr(0, 7) == "http://" || line.substr(0, 8) == "https://" || line.substr(0, 1) == "/") &&
            resolveStreamUrl(origin, line, url)) return true;
        if (end == std::string_view::npos) break;
        playlist.remove_prefix(end + 1);
    }
    return false;
}

} // namespace ats::localfm
