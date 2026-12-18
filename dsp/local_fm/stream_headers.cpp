#include "stream_headers.h"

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
    if (equal(key, "Content-Type")) return store(mime, trim(value.substr(0, value.find(';'))));
    if (equal(key, "Content-Encoding")) return equal(value, "identity");
    if (equal(key, "icy-name")) {
        const auto count = std::min(station.size() - 1, value.size());
        for (std::size_t i = 0; i < count; ++i) {
            const auto c = static_cast<unsigned char>(value[i]);
            station[i] = c >= 32 && c < 127 ? static_cast<char>(c) : '?';
        }
        station[count] = '\0';
    } else if (equal(key, "icy-metaint")) {
        if (hasInterval || value.empty()) return false;
        const auto end = value.data() + value.size();
        const auto result = std::from_chars(value.data(), end, interval);
        if (result.ec != std::errc{} || result.ptr != end || interval == 0 || interval > 16 * 1024 * 1024) return false;
        hasInterval = true;
    }
    return true;
}

StreamHeaders::Content StreamHeaders::content() const {
    const std::string_view value(mime.data());
    if (value.empty() || equal(value, "audio/mpeg") || equal(value, "audio/mp3") ||
        equal(value, "audio/x-mpeg") || equal(value, "audio/x-mp3") ||
        equal(value, "application/octet-stream")) return Content::Mp3;
    if (equal(value, "audio/x-mpegurl") || equal(value, "audio/mpegurl") ||
        equal(value, "application/x-mpegurl") || equal(value, "application/vnd.apple.mpegurl") ||
        equal(value, "audio/x-scpls") || equal(value, "application/x-scpls")) return Content::Playlist;
    return Content::Unsupported;
}

bool resolveStreamUrl(std::string_view origin, std::string_view target, StreamUrl& url) {
    if (!validStreamUrl(origin) || target.empty()) return false;
    StreamUrl resolved{};
    if (target.front() == '/' && target.substr(0, 2) != "//") {
        const auto schemeEnd = origin.find("://") + 3;
        const auto authority = origin.substr(0, origin.find_first_of("/?", schemeEnd));
        if (authority.size() + target.size() >= resolved.size()) return false;
        std::copy(authority.begin(), authority.end(), resolved.begin());
        std::copy(target.begin(), target.end(), resolved.begin() + authority.size());
    } else {
        if (!store(resolved, target)) return false;
    }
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
