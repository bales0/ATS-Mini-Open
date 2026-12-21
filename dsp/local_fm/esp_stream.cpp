#include "esp_stream.h"
#include "fmp4_audio.h"
#include "hls_playlist.h"

#include <algorithm>
#include <cstring>
#include <esp_crt_bundle.h>
#include <esp_heap_caps.h>
#include <esp_timer.h>
#include <esp_tls_errors.h>
#include <lwip/sockets.h>
#include <lwip/netdb.h>
#include <mbedtls/x509.h>
#include <new>

namespace ats::localfm {
namespace {

constexpr int connectTimeoutMs = 5000;
constexpr int ioTimeoutMs = 500;
constexpr std::int64_t openTimeoutUs = 10 * 1000 * 1000;
constexpr unsigned maxHops = 5;
constexpr std::size_t maxSegmentBytes = 8 * 1024 * 1024;
using Content = StreamHeaders::Content;

bool pinPublicUrl(std::string_view url, char *host, char *authority, char *pinned, size_t capacity) {
    const auto scheme = url.find("://") + 3;
    const auto end = url.find_first_of("/?#", scheme);
    auto address = url.substr(scheme, end == url.npos ? url.size() - scheme : end - scheme);
    const auto colon = address.find(':');
    const auto name = address.substr(0, colon);
    if (name.empty() || address.size() >= 256 || name.size() >= 254 ||
        name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-") != url.npos)
        return false;
    const auto port = colon == address.npos ? std::string_view{} : address.substr(colon);
    if (!port.empty() && (port.size() < 2 || port.size() > 6 ||
        port.substr(1).find_first_not_of("0123456789") != url.npos)) return false;
    memcpy(host, name.data(), name.size());
    host[name.size()] = 0;
    memcpy(authority, address.data(), address.size());
    authority[address.size()] = 0;
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo *resolved = nullptr;
    if (getaddrinfo(host, nullptr, &hints, &resolved) != 0) return false;
    char ipv4[INET_ADDRSTRLEN]{};
    for (auto *peer = resolved; peer; peer = peer->ai_next) {
        const auto ip = reinterpret_cast<const sockaddr_in *>(peer->ai_addr)->sin_addr;
        const auto value = ntohl(ip.s_addr);
        const auto a = value >> 24, b = (value >> 16) & 255, c = (value >> 8) & 255;
        if (a == 0 || a == 10 || a == 127 || a >= 224 || (a == 100 && b >= 64 && b < 128) ||
            (a == 169 && b == 254) || (a == 172 && b >= 16 && b < 32) ||
            (a == 192 && (b == 168 || (b == 0 && (c == 0 || c == 2)) || (b == 88 && c == 99))) ||
            (a == 198 && (b == 18 || b == 19 || (b == 51 && c == 100))) ||
            (a == 203 && b == 0 && c == 113)) continue;
        if (inet_ntop(AF_INET, &ip, ipv4, sizeof(ipv4))) break;
    }
    freeaddrinfo(resolved);
    if (!*ipv4) return false;
    const auto path = end == url.npos ? std::string_view("/") : url.substr(end);
    const int size = snprintf(pinned, capacity, "%.*s%s%.*s%.*s", int(scheme), url.data(), ipv4,
                              int(port.size()), port.empty() ? "" : port.data(), int(path.size()), path.data());
    return size > 0 && size_t(size) < capacity;
}

bool redirect(int status) {
    return status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
}

std::uint32_t boxWord(const std::uint8_t* bytes) {
    return std::uint32_t(bytes[0]) << 24 | std::uint32_t(bytes[1]) << 16 | std::uint32_t(bytes[2]) << 8 | bytes[3];
}

} // namespace

bool pinPublicStreamUrl(std::string_view url, char *host, char *authority, char *pinned, size_t capacity) {
    return validStreamUrl(url) && pinPublicUrl(url, host, authority, pinned, capacity);
}

struct EspStream::HlsSession {
    StreamUrl playlistUrl{};
    StreamUrl initUrl{};
    HlsPlaylist playlist;
    char body[HlsPlaylist::bodyLimit + 1];
    std::size_t bodySize = 0, prefixOffset = 0, segmentBytes = 0;
    std::array<std::uint8_t, 10> prefix{};
    std::uint32_t next = 0;
    std::int64_t refreshAt = 0;
    Content kind = Content::Unsupported;
    Fmp4Audio* mp4 = nullptr;
    std::size_t fragmentEnd = 0, sampleLeft = 0, headerOffset = 0, headerSize = 0;
    unsigned sample = 0;
    std::array<std::uint8_t, 7> sampleHeader{};

    ~HlsSession() {
        if (mp4) {
            mp4->~Fmp4Audio();
            heap_caps_free(mp4);
        }
    }
};

EspStream::~EspStream() { close(); }

void EspStreamStop::request() {
    if (canceled_.exchange(true)) return;
    std::lock_guard<std::mutex> lock(mutex_);
    if (socket_ >= 0) lwip_shutdown(socket_, SHUT_RDWR);
}

void EspStreamStop::setSocket(int socket) {
    std::lock_guard<std::mutex> lock(mutex_);
    socket_ = socket;
    if (socket_ >= 0 && requested()) lwip_shutdown(socket_, SHUT_RDWR);
}

esp_err_t EspStream::event(esp_http_client_event_t* event) {
    auto& self = *static_cast<EspStream*>(event->user_data);
    if (event->event_id == HTTP_EVENT_ON_HEADER &&
        (!event->header_key || !event->header_value || !self.headers_.add(event->header_key, event->header_value))) {
        self.invalidHeaders_ = true;
    }
    return self.invalidHeaders_ || self.cancel_.requested() ? ESP_FAIL : ESP_OK;
}

void EspStream::close() {
    closeSocket();
    if (hls_) {
        hls_->~HlsSession();
        heap_caps_free(hls_);
        hls_ = nullptr;
    }
}

void EspStream::closeSocket() {
    if (client_) {
        cancel_.setSocket(-1);
        esp_http_client_cleanup(client_);
    }
    client_ = nullptr;
}

EspStream::Error EspStream::connect(bool secure, bool metadata) {
    headers_ = {};
    invalidHeaders_ = false;
    failure_ = ESP_OK;
    status_ = 0;
    esp_http_client_config_t config{};
    config.url = url_.data();
    char host[254], authority[256], pinned[StreamHeaders::maxUrl + 32];
    if (publicOnly_) {
        if (!pinPublicStreamUrl(url_.data(), host, authority, pinned, sizeof(pinned))) return Error::InvalidUrl;
        config.url = pinned;
        if (secure) config.common_name = host;
    }
    config.user_agent = "ATS-Mini-Open";
    config.method = HTTP_METHOD_GET;
    config.timeout_ms = connectTimeoutMs;
    config.disable_auto_redirect = true;
    config.max_authorization_retries = -1;
    config.event_handler = event;
    config.user_data = this;
    if (secure) config.crt_bundle_attach = esp_crt_bundle_attach;
    client_ = esp_http_client_init(&config);
    if (!client_) return Error::OutOfMemory;

    if ((publicOnly_ && esp_http_client_set_header(client_, "Host", authority) != ESP_OK) ||
        esp_http_client_set_header(client_, "Accept-Encoding", "identity") != ESP_OK ||
        (metadata && esp_http_client_set_header(client_, "Icy-MetaData", "1") != ESP_OK))
        return Error::OutOfMemory;
    failure_ = esp_http_client_open(client_, 0);
    if (cancel_.requested()) return Error::Canceled;
    if (failure_ != ESP_OK) {
        if (secure) {
            int tlsCode = 0, verifyFlags = 0;
            const auto tlsError = esp_http_client_get_and_clear_last_tls_error(client_, &tlsCode, &verifyFlags);
            if (verifyFlags || tlsCode == MBEDTLS_ERR_X509_CERT_VERIFY_FAILED) return Error::Certificate;
            if (tlsError == ESP_ERR_MBEDTLS_SSL_HANDSHAKE_FAILED && tlsCode) return Error::Tls;
        }
        return Error::Connection;
    }
    cancel_.setSocket(esp_http_client_get_socket(client_));
    esp_http_client_set_timeout_ms(client_, ioTimeoutMs);

    const auto deadline = esp_timer_get_time() + openTimeoutUs;
    do {
        auto length = esp_http_client_fetch_headers(client_);
        if (cancel_.requested()) return Error::Canceled;
        if (invalidHeaders_) return Error::Headers;
        if (length >= 0) {
            status_ = esp_http_client_get_status_code(client_);
            return Error::None;
        }
        failure_ = static_cast<esp_err_t>(length);
        if (length != -ESP_ERR_HTTP_EAGAIN) return Error::Connection;
    } while (esp_timer_get_time() < deadline);
    return Error::Connection;
}

EspStream::Error EspStream::openResource(StreamUrl next, bool metadata) {
    closeSocket();
    for (unsigned hop = 0; hop <= maxHops; ++hop) {
        if (cancel_.requested()) return Error::Canceled;
        url_ = next;
        const auto error = connect(std::string_view(url_.data()).substr(0, 8) == "https://", metadata);
        if (error != Error::None || status_ == 200) return error;
        if (!redirect(status_) || hop == maxHops) return Error::Status;
        if (!resolveStreamUrl(url_.data(), headers_.location.data(), next)) return Error::InvalidUrl;
        closeSocket();
    }
    return Error::Status;
}

EspStream::Error EspStream::open(std::string_view url) {
    close();
    if (!validStreamUrl(url)) return Error::InvalidUrl;
    StreamUrl next{};
    std::copy(url.begin(), url.end(), next.begin());
    for (unsigned hop = 0; hop < 3; ++hop) {
        const auto error = openResource(next, true);
        if (error != Error::None) return error;
        const auto kind = content();
        if (kind == Content::Mp3
#ifdef ATS_INET_AAC
            || kind == Content::Aac || kind == Content::Ogg || kind == Content::Flac
#endif
        ) return Error::None;
        if (kind != Content::Playlist) return Error::Content;
        const auto playlist = readPlaylist(next);
        if (playlist != Error::None || hls_) return playlist;
    }
    return Error::Playlist;
}

EspStream::Read EspStream::read(std::uint8_t* data, std::size_t capacity, std::size_t& size) {
    if (!hls_) return readHttp(data, capacity, size);
    size = 0;
    if (cancel_.requested()) return Read::Canceled;
    if (!data || !capacity) return Read::Failed;
    auto& hls = *hls_;
    if (!client_) {
        if (hls.next >= hls.playlist.sequence + hls.playlist.count) {
            if (hls.playlist.ended) return Read::End;
            if (esp_timer_get_time() < hls.refreshAt) return Read::Waiting;
            const auto response = openResource(hls.playlistUrl, false);
            if (response != Error::None) return response == Error::Canceled ? Read::Canceled : Read::Failed;
            const auto loaded = loadPlaylist();
            if (loaded != Error::None) return loaded == Error::Canceled ? Read::Canceled : Read::Failed;
            closeSocket();
            hls.next = std::max(hls.next, hls.playlist.sequence);
            if (hls.next >= hls.playlist.sequence + hls.playlist.count)
                return hls.playlist.ended ? Read::End : Read::Waiting;
        }
        const auto response = openSegment();
        if (response != Error::None) return response == Error::Canceled ? Read::Canceled : Read::Failed;
    }
    if (!hls.mp4 && hls.prefixOffset < hls.prefix.size()) {
        size = std::min(capacity, hls.prefix.size() - hls.prefixOffset);
        std::copy_n(hls.prefix.data() + hls.prefixOffset, size, data);
        hls.prefixOffset += size;
        return Read::Data;
    }
    const auto result = hls.mp4 ? readFragment(data, capacity, size) : readHttp(data, capacity, size);
    if (result == Read::End) {
        closeSocket();
        ++hls.next;
        return Read::Waiting;
    }
    if (!hls.mp4) {
        if (size > maxSegmentBytes - hls.segmentBytes) return Read::Failed;
        hls.segmentBytes += size;
    }
    return result;
}

StreamHeaders::Content EspStream::content() const {
    if (!hls_) return headers_.content(url_.data());
    return hls_->mp4 && hls_->kind == Content::Flac ? Content::FlacFrames : hls_->kind;
}

std::int64_t EspStream::idleTimeoutUs() const {
    return hls_ ? std::max(15u, hls_->playlist.targetSeconds * 3u) * 1000000LL : 8000000LL;
}

EspStream::Read EspStream::readHttp(std::uint8_t* data, std::size_t capacity, std::size_t& size) {
    size = 0;
    if (cancel_.requested()) return Read::Canceled;
    if (!client_ || !data || !capacity) return Read::Failed;
    const auto result = esp_http_client_read(client_, reinterpret_cast<char*>(data),
                                             static_cast<int>(std::min<std::size_t>(capacity, 4096)));
    if (cancel_.requested()) return Read::Canceled;
    if (invalidHeaders_) return Read::Failed;
    if (result > 0) {
        size = result;
        return Read::Data;
    }
    if (result == -ESP_ERR_HTTP_EAGAIN) return Read::Waiting;
    failure_ = result;
    if (!result && esp_http_client_is_complete_data_received(client_)) return Read::End;
    return Read::Failed;
}

EspStream::Error EspStream::loadPlaylist() {
    auto& hls = *hls_;
    hls.bodySize = 0;
    const auto deadline = esp_timer_get_time() + openTimeoutUs;
    while (hls.bodySize < sizeof(hls.body) && esp_timer_get_time() < deadline) {
        std::size_t received;
        auto* body = reinterpret_cast<std::uint8_t*>(hls.body);
        switch (readHttp(body + hls.bodySize, sizeof(hls.body) - hls.bodySize, received)) {
            case Read::Data: hls.bodySize += received; break;
            case Read::Waiting: break;
            case Read::Canceled: return Error::Canceled;
            case Read::Failed: return Error::Playlist;
            case Read::End: {
                const std::string_view content(hls.body, hls.bodySize);
                if (hls.kind == Content::Unsupported && content.find("#EXT-X-") == std::string_view::npos) {
                    hls.playlist.count = 0;
                    hls.playlist.variant = {};
                    return Error::None;
                }
                const auto parsed = hls.playlist.parse(content);
                if (parsed == HlsPlaylist::Result::InitSegment) return Error::HlsInit;
                if (parsed == HlsPlaylist::Result::Encrypted) return Error::HlsEncrypted;
                if (parsed == HlsPlaylist::Result::Unsupported) return Error::HlsFormat;
                if (parsed == HlsPlaylist::Result::Invalid ||
                    (hls.kind != Content::Unsupported && parsed != HlsPlaylist::Result::Media)) return Error::Playlist;
                hls.playlistUrl = url_;
                if (hls.kind != Content::Unsupported) {
                    if (hls.playlist.init.empty() != (hls.mp4 == nullptr)) return Error::HlsInit;
                    if (hls.mp4) {
                        StreamUrl current{};
                        if (!resolveStreamUrl(url_.data(), hls.playlist.init, current) || current != hls.initUrl)
                            return Error::HlsInit;
                    }
                }
                hls.refreshAt = esp_timer_get_time() + hls.playlist.targetSeconds * 500000LL;
                return Error::None;
            }
        }
    }
    return Error::Playlist;
}

EspStream::Error EspStream::readPlaylist(StreamUrl& next) {
    auto* memory = heap_caps_malloc(sizeof(HlsSession), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!memory) return Error::OutOfMemory;
    hls_ = new(memory) HlsSession;
    for (unsigned depth = 0; depth < 3; ++depth) {
        const auto result = loadPlaylist();
        if (result != Error::None) return result;
        auto& hls = *hls_;
        if (!hls.playlist.variant.empty()) {
            StreamUrl variant{};
            if (!resolveStreamUrl(url_.data(), hls.playlist.variant, variant)) return Error::InvalidUrl;
            const auto response = openResource(variant, false);
            if (response != Error::None) return response;
            continue;
        }
        if (!hls.playlist.count) {
            const bool found = !depth && playlistStreamUrl(url_.data(), {hls.body, hls.bodySize}, next);
            close();
            return found ? Error::None : Error::Playlist;
        }
        hls.next = hls.playlist.sequence + (hls.playlist.ended || hls.playlist.count <= 3 ? 0 : hls.playlist.count - 3);
        if (!hls.playlist.init.empty()) {
            const auto response = openInitialization();
            if (response != Error::None) return response;
        }
        const auto response = openSegment();
        if (response == Error::None) headers_ = {};
        return response;
    }
    return Error::Playlist;
}

bool EspStream::readExact(std::uint8_t* data, std::size_t size, std::int64_t deadline) {
    while (size && esp_timer_get_time() < deadline) {
        std::size_t got;
        const auto result = readHttp(data, size, got);
        if (result == Read::Waiting) continue;
        if (result != Read::Data) return false;
        data += got;
        size -= got;
    }
    return size == 0;
}

bool EspStream::skipBytes(std::size_t size, std::int64_t deadline) {
    std::uint8_t buffer[512];
    while (size) {
        const auto count = std::min(size, sizeof(buffer));
        if (!readExact(buffer, count, deadline)) return false;
        size -= count;
    }
    return true;
}

EspStream::Error EspStream::openInitialization() {
    auto& hls = *hls_;
    if (!resolveStreamUrl(hls.playlistUrl.data(), hls.playlist.init, hls.initUrl)) return Error::InvalidUrl;
    auto* memory = heap_caps_malloc(sizeof(Fmp4Audio), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!memory) return Error::OutOfMemory;
    hls.mp4 = new(memory) Fmp4Audio;
    const auto response = openResource(hls.initUrl, false);
    if (response != Error::None) return response;
    if (headers_.hasInterval) return Error::HlsInit;
    const auto deadline = esp_timer_get_time() + openTimeoutUs;
    auto& mp4 = *hls.mp4;
    std::size_t used = 0;
    std::uint8_t extra;
    while (esp_timer_get_time() < deadline) {
        std::size_t got;
        const auto result = used < mp4.metadata.size() ?
            readHttp(mp4.metadata.data() + used, mp4.metadata.size() - used, got) : readHttp(&extra, 1, got);
        if (result == Read::Canceled) return Error::Canceled;
        if (result == Read::Failed) return Error::Connection;
        if (result == Read::End) {
            if (!mp4.init(mp4.metadata.data(), used)) return Error::HlsInit;
            hls.kind = mp4.kind;
            return Error::None;
        }
        if (got > mp4.metadata.size() - used) return Error::HlsInit;
        used += got;
    }
    return Error::Connection;
}

EspStream::Read EspStream::nextFragment() {
    auto& hls = *hls_;
    auto& mp4 = *hls.mp4;
    const auto deadline = esp_timer_get_time() + openTimeoutUs;
    const auto failed = [&] { return cancel_.requested() ? Read::Canceled : Read::Failed; };
    if (hls.segmentBytes < hls.fragmentEnd) {
        if (!skipBytes(hls.fragmentEnd - hls.segmentBytes, deadline)) return failed();
        hls.segmentBytes = hls.fragmentEnd;
    }
    bool haveMoof = false;
    std::size_t moof = 0;
    while (esp_timer_get_time() < deadline) {
        std::uint8_t header[16];
        std::size_t got;
        const auto read = readHttp(header, 8, got);
        if (read == Read::Waiting) continue;
        if (read == Read::End) return haveMoof ? Read::Failed : Read::End;
        if (read != Read::Data || !readExact(header + got, 8 - got, deadline)) return failed();
        std::size_t length = boxWord(header), headerSize = 8;
        if (length == 1) {
            if (!readExact(header + 8, 8, deadline) || boxWord(header + 8)) return failed();
            length = boxWord(header + 12);
            headerSize = 16;
        }
        if (length < headerSize || length > maxSegmentBytes - hls.segmentBytes) return Read::Failed;
        const auto start = hls.segmentBytes;
        const auto end = start + length;
        hls.segmentBytes += headerSize;
        if (std::memcmp(header + 4, "moof", 4) == 0) {
            const auto bytes = length - headerSize;
            if (haveMoof || bytes > mp4.metadata.size() || !readExact(mp4.metadata.data(), bytes, deadline) ||
                !mp4.fragment(mp4.metadata.data(), bytes)) return failed();
            haveMoof = true;
            moof = start;
        } else if (std::memcmp(header + 4, "mdat", 4) == 0) {
            if (!haveMoof || mp4.dataOffset > end - moof) return Read::Failed;
            const auto audioStart = moof + mp4.dataOffset;
            if (audioStart < hls.segmentBytes || mp4.dataSize > end - audioStart) return Read::Failed;
            if (!skipBytes(audioStart - hls.segmentBytes, deadline)) return failed();
            hls.segmentBytes = audioStart;
            hls.fragmentEnd = end;
            hls.sample = 0;
            hls.sampleLeft = 0;
            return Read::Data;
        } else if (!skipBytes(length - headerSize, deadline)) return failed();
        hls.segmentBytes = end;
    }
    return failed();
}

EspStream::Read EspStream::readFragment(std::uint8_t* data, std::size_t capacity, std::size_t& size) {
    auto& hls = *hls_;
    auto& mp4 = *hls.mp4;
    if (!hls.sampleLeft && hls.sample == mp4.sampleCount) {
        const auto result = nextFragment();
        if (result != Read::Data) return result;
    }
    if (!hls.sampleLeft) {
        hls.sampleLeft = mp4.sampleSize(hls.sample++);
        hls.headerOffset = 0;
        if (mp4.kind == Content::Aac) {
            hls.sampleHeader = mp4.adts(hls.sampleLeft);
            hls.headerSize = hls.sampleHeader.size();
        } else {
            // Preserve MP4 sample boundaries for the frame-based FLAC decoder.
            hls.sampleHeader[0] = hls.sampleLeft >> 8;
            hls.sampleHeader[1] = hls.sampleLeft & 255;
            hls.headerSize = 2;
        }
    }
    if (hls.headerOffset < hls.headerSize) {
        size = std::min(capacity, hls.headerSize - hls.headerOffset);
        std::copy_n(hls.sampleHeader.data() + hls.headerOffset, size, data);
        hls.headerOffset += size;
        if (size == capacity) return Read::Data;
    }
    std::size_t got;
    const auto result = readHttp(data + size, std::min(capacity - size, hls.sampleLeft), got);
    hls.segmentBytes += got;
    hls.sampleLeft -= got;
    size += got;
    if (result == Read::End) return Read::Failed;
    if (result == Read::Waiting && size) return Read::Data;
    return result;
}

EspStream::Error EspStream::openSegment() {
    auto& hls = *hls_;
    StreamUrl url{};
    const auto index = hls.next - hls.playlist.sequence;
    if (index >= hls.playlist.count ||
        !resolveStreamUrl(hls.playlistUrl.data(), hls.playlist.segments[index], url)) return Error::InvalidUrl;
    const auto response = openResource(url, false);
    if (response != Error::None) return response;
    if (headers_.hasInterval) return Error::HlsFormat;
    if (hls.mp4) {
        hls.segmentBytes = hls.fragmentEnd = 0;
        const auto result = nextFragment();
        if (result == Read::Canceled) return Error::Canceled;
        if (result != Read::Data) return Error::HlsFormat;
        return Error::None;
    }
    const auto deadline = esp_timer_get_time() + openTimeoutUs;
    auto& prefix = hls.prefix;
    auto readPrefix = [&] { return readExact(prefix.data(), prefix.size(), deadline); };
    auto failed = [&] { return cancel_.requested() ? Error::Canceled : Error::Connection; };
    if (!readPrefix()) return failed();
    hls.segmentBytes = prefix.size();
    if (prefix[0] == 'I' && prefix[1] == 'D' && prefix[2] == '3') {
        if ((prefix[3] != 3 && prefix[3] != 4) || (prefix[6] | prefix[7] | prefix[8] | prefix[9]) >= 128)
            return Error::HlsFormat;
        std::size_t tag = (std::size_t(prefix[6]) << 21) | (std::size_t(prefix[7]) << 14) |
                          (std::size_t(prefix[8]) << 7) | prefix[9];
        if (prefix[3] == 4 && (prefix[5] & 16)) tag += 10;
        if (tag > 65536) return Error::HlsFormat;
        hls.segmentBytes += tag + prefix.size();
        if (!skipBytes(tag, deadline)) return failed();
        if (!readPrefix()) return failed();
    }
    const auto kind = prefix[0] == 0x47 ? Content::Ts :
                      prefix[0] == 0xff && (prefix[1] & 0xf6) == 0xf0 ? Content::Aac : Content::Unsupported;
    if (kind == Content::Unsupported || (hls.kind != Content::Unsupported && hls.kind != kind)) return Error::HlsFormat;
    hls.kind = kind;
    hls.prefixOffset = 0;
    return Error::None;
}

} // namespace ats::localfm
