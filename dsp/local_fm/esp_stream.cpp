#include "esp_stream.h"
#include "hls_playlist.h"

#include <algorithm>
#include <esp_crt_bundle.h>
#include <esp_heap_caps.h>
#include <esp_timer.h>
#include <esp_tls_errors.h>
#include <lwip/sockets.h>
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

bool redirect(int status) {
    return status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
}

} // namespace

struct EspStream::HlsSession {
    StreamUrl playlistUrl{};
    HlsPlaylist playlist;
    char body[HlsPlaylist::bodyLimit + 1];
    std::size_t bodySize = 0, prefixOffset = 0, segmentBytes = 0;
    std::array<std::uint8_t, 10> prefix{};
    std::uint32_t next = 0;
    std::int64_t refreshAt = 0;
    Content kind = Content::Unsupported;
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

    if (metadata && esp_http_client_set_header(client_, "Icy-MetaData", "1") != ESP_OK)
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
    if (hls.prefixOffset < hls.prefix.size()) {
        size = std::min(capacity, hls.prefix.size() - hls.prefixOffset);
        std::copy_n(hls.prefix.data() + hls.prefixOffset, size, data);
        hls.prefixOffset += size;
        return Read::Data;
    }
    const auto result = readHttp(data, capacity, size);
    if (result == Read::End) {
        closeSocket();
        ++hls.next;
        return Read::Waiting;
    }
    if (size > maxSegmentBytes - hls.segmentBytes) return Read::Failed;
    hls.segmentBytes += size;
    return result;
}

StreamHeaders::Content EspStream::content() const {
    return hls_ ? hls_->kind : headers_.content(url_.data());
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

EspStream::Error EspStream::openSegment() {
    auto& hls = *hls_;
    StreamUrl url{};
    const auto index = hls.next - hls.playlist.sequence;
    if (index >= hls.playlist.count ||
        !resolveStreamUrl(hls.playlistUrl.data(), hls.playlist.segments[index], url)) return Error::InvalidUrl;
    const auto response = openResource(url, false);
    if (response != Error::None) return response;
    if (headers_.hasInterval) return Error::HlsFormat;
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
        std::uint8_t skip[512];
        while (tag) {
            const auto chunk = std::min(tag, sizeof(skip));
            if (!readExact(skip, chunk, deadline)) return failed();
            tag -= chunk;
        }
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
