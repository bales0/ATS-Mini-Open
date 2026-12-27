#include "esp_stream.h"
#include "fmp4_audio.h"
#include "hls_playlist.h"
#include "mp3_stream.h"

#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <esp_crt_bundle.h>
#include <esp_heap_caps.h>
#include <esp_timer.h>
#include <esp_tls_errors.h>
#include <lwip/sockets.h>
#include <lwip/netdb.h>
#include <mbedtls/aes.h>
#include <mbedtls/platform_util.h>
#include <mbedtls/x509.h>
#include <new>

namespace ats::localfm {
namespace {

constexpr int connectTimeoutMs = 5000;
constexpr int ioTimeoutMs = 500;
constexpr std::int64_t openTimeoutUs = 10 * 1000 * 1000;
constexpr unsigned maxHops = 5;
constexpr std::size_t maxSegmentBytes = HlsPlaylist::segmentLimit;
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
    struct Rendition { StreamUrl url{}; unsigned bandwidth = 0; };
    std::array<Rendition, 8> renditions{};
    StreamUrl playlistUrl{};
    StreamUrl initUrl{};
    StreamUrl initKeyUrl{};
    std::array<std::uint8_t, 16> initIv{};
    StreamRange initRange;
    HlsPlaylist playlist;
    char body[HlsPlaylist::bodyLimit + 1]{};
    std::size_t bodySize = 0, prefixOffset = 0, segmentBytes = 0;
    std::array<std::uint8_t, 10> prefix{};
    std::uint32_t next = 0;
    std::uint32_t lastSequence = 0, lastDiscontinuity = 0;
    bool started = false, boundary = false;
    bool measuring = false, switched = false;
    unsigned renditionCount = 0, selected = 0, bandwidth = 0, samples = 0;
    unsigned wireBytes = 0;
    std::int64_t wireUs = 0, adaptAfter = 0;
    std::int64_t refreshAt = 0;
    Content kind = Content::Unsupported;
    Fmp4Audio* mp4 = nullptr;
    std::size_t fragmentEnd = 0, sampleLeft = 0, headerOffset = 0, headerSize = 0;
    unsigned sample = 0;
    std::array<std::uint8_t, 7> sampleHeader{};
    mbedtls_aes_context aes;
    std::array<std::uint8_t, 16> iv, ciphertext, lookahead, plaintext;
    std::array<std::uint8_t, 256> wire;
    std::size_t wirePos = 0, wireSize = 0;
    unsigned loadedKey = 0, pending = 0, ahead = 0, plainPos = 0, plainSize = 0;
    bool encrypted = false, cipherEnd = false;

    HlsSession() { mbedtls_aes_init(&aes); }
    ~HlsSession() {
        mbedtls_aes_free(&aes);
        mbedtls_platform_zeroize(plaintext.data(), plaintext.size());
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

EspStream::Error EspStream::connect(bool secure, bool metadata, StreamRange range) {
    headers_ = {};
    invalidHeaders_ = false;
    failure_ = ESP_OK;
    status_ = 0;
    esp_http_client_config_t config{};
    config.url = url_.data();
    char host[254], authority[256], pinned[StreamHeaders::maxUrl + 32];
    if (publicOnly_) {
        const auto started = esp_timer_get_time();
        const bool pinnedOk = pinPublicStreamUrl(url_.data(), host, authority, pinned, sizeof(pinned));
        diagnostic_.dnsUs = std::max(diagnostic_.dnsUs, unsigned(esp_timer_get_time() - started));
        if (cancel_.requested()) return Error::Canceled;
        if (!pinnedOk) return Error::InvalidUrl;
        config.url = pinned;
        if (secure) config.common_name = host;
    }
    config.user_agent = "ATS-Mini-Open";
    config.method = HTTP_METHOD_GET;
    config.timeout_ms = probing_ ? 900 : connectTimeoutMs;
    config.disable_auto_redirect = true;
    config.max_authorization_retries = -1;
    config.event_handler = event;
    config.user_data = this;
    if (secure) config.crt_bundle_attach = esp_crt_bundle_attach;
    client_ = esp_http_client_init(&config);
    if (!client_) return Error::OutOfMemory;

    if (range.length) {
        char value[48];
        snprintf(value, sizeof(value), "bytes=%" PRIu64 "-%" PRIu64, range.offset, range.offset + range.length - 1);
        if (esp_http_client_set_header(client_, "Range", value) != ESP_OK) return Error::OutOfMemory;
    }
    if ((publicOnly_ && esp_http_client_set_header(client_, "Host", authority) != ESP_OK) ||
        esp_http_client_set_header(client_, "Accept-Encoding", "identity") != ESP_OK ||
        (metadata && esp_http_client_set_header(client_, "Icy-MetaData", "1") != ESP_OK))
        return Error::OutOfMemory;
    const auto connectStart = esp_timer_get_time();
    failure_ = esp_http_client_open(client_, 0);
    diagnostic_.connectUs = std::max(diagnostic_.connectUs, unsigned(esp_timer_get_time() - connectStart));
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
    esp_http_client_set_timeout_ms(client_, probing_ ? 250 : ioTimeoutMs);

    const auto headersStart = esp_timer_get_time();
    const auto deadline = headersStart + (probing_ ? 750000 : openTimeoutUs);
    do {
        auto length = esp_http_client_fetch_headers(client_);
        diagnostic_.headersUs = std::max(diagnostic_.headersUs, unsigned(esp_timer_get_time() - headersStart));
        if (cancel_.requested()) return Error::Canceled;
        if (invalidHeaders_) return Error::Headers;
        if (length >= 0) {
            status_ = esp_http_client_get_status_code(client_);
            return Error::None;
        }
        failure_ = static_cast<esp_err_t>(length);
        if (length != -ESP_ERR_HTTP_EAGAIN) return Error::Connection;
    } while (esp_timer_get_time() < deadline);
    return Error::Timeout;
}

EspStream::Error EspStream::openResource(StreamUrl next, bool metadata, StreamRange range) {
    closeSocket();
    if (hls_) hls_->encrypted = false;
    ranged_ = false;
    rangeLeft_ = 0;
    for (unsigned hop = 0; hop <= maxHops; ++hop) {
        if (cancel_.requested()) return Error::Canceled;
        url_ = next;
        const auto error = connect(std::string_view(url_.data()).substr(0, 8) == "https://", metadata, range);
        if (error != Error::None) return error;
        if (range.length) {
            if (status_ == 200 || status_ == 416) return Error::HlsRange;
            if (status_ == 206) {
                if (!headers_.matchesRange(range)) return Error::HlsRange;
                ranged_ = true;
                rangeLeft_ = range.length;
                return Error::None;
            }
        } else if (status_ == 200) return headers_.hasRange ? Error::Headers : Error::None;
        if (!redirect(status_) || hop == maxHops) return Error::Status;
        if (!resolveStreamUrl(url_.data(), headers_.location.data(), next)) return Error::InvalidUrl;
        closeSocket();
    }
    return Error::Status;
}

EspStream::Error EspStream::open(std::string_view url) {
    close();
    diagnostic_ = {};
    if (!validStreamUrl(url)) return Error::InvalidUrl;
    StreamUrl next{};
    std::copy(url.begin(), url.end(), next.begin());
    for (unsigned hop = 0; hop < 3; ++hop) {
        const auto error = openResource(next, true);
        if (error != Error::None) return error;
        const auto kind = content();
        if ((kind == Content::Wave || kind == Content::L16) && headers_.hasInterval) return Error::Content;
        if (kind == Content::Mp3 || kind == Content::Wave || kind == Content::L16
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
    const auto failed = [&](Error error) {
        diagnostic_.error = error;
        return error == Error::Canceled ? Read::Canceled : Read::Failed;
    };
    if (!client_) {
        if (hls.next >= hls.playlist.sequence + hls.playlist.count) {
            if (hls.playlist.ended) return Read::End;
            if (esp_timer_get_time() < hls.refreshAt) return Read::Waiting;
            diagnostic_.phase = Phase::Playlist;
            const auto response = openResource(hls.playlistUrl, false);
            if (response != Error::None) return failed(response);
            const auto loaded = loadPlaylist();
            if (loaded != Error::None) return failed(loaded);
            closeSocket();
            hls.next = std::max(hls.next, hls.playlist.sequence);
            if (hls.next >= hls.playlist.sequence + hls.playlist.count)
                return hls.playlist.ended ? Read::End : Read::Waiting;
        }
        adaptHls();
        if (!client_) {
            const auto response = openSegment();
            if (response != Error::None) return failed(response);
        }
        if (hls.boundary) return Read::Boundary;
    }
    if (!hls.mp4 && hls.prefixOffset < hls.prefix.size()) {
        size = std::min(capacity, hls.prefix.size() - hls.prefixOffset);
        std::copy_n(hls.prefix.data() + hls.prefixOffset, size, data);
        hls.prefixOffset += size;
        return Read::Data;
    }
    const auto result = hls.mp4 ? readFragment(data, capacity, size) : readHttp(data, capacity, size);
    if (result == Read::End) {
        hls.measuring = false;
        if (hls.wireUs >= 8000 && hls.wireBytes >= 1024) {
            const auto speed = unsigned(std::min<std::int64_t>(100000000,
                std::int64_t(hls.wireBytes) * 8000000 / hls.wireUs));
            hls.bandwidth = hls.bandwidth ? (3 * hls.bandwidth + speed) / 4 : speed;
            if (hls.samples < 3) ++hls.samples;
        }
        closeSocket();
        ++hls.next;
        return Read::Waiting;
    }
    if (!hls.mp4) {
        if (size > maxSegmentBytes - hls.segmentBytes) return failed(Error::HlsLimit);
        hls.segmentBytes += size;
    }
    if (result == Read::Failed && hls.mp4 && diagnostic_.error == Error::None && failure_ == ESP_OK)
        return failed(Error::HlsSegment);
    return result;
}

StreamHeaders::Content EspStream::content() const {
    if (!hls_) return headers_.content(url_.data());
    return hls_->mp4 && hls_->kind == Content::Flac ? Content::FlacFrames : hls_->kind;
}

FrameAudioConfig EspStream::frameConfig() const {
    if (!hls_ && headers_.pcmRate) {
        FrameAudioConfig config;
        config.channels = headers_.pcmChannels;
        config.coreRate = headers_.pcmRate;
        return config;
    }
    if (!hls_ || !hls_->mp4) return {};
    auto config = hls_->mp4->config;
    if (!hls_->mp4->startsAtZero) config.skip = 0;
    return config;
}

std::int64_t EspStream::idleTimeoutUs() const {
    return hls_ ? std::max(15u, hls_->playlist.targetSeconds * 3u) * 1000000LL : 8000000LL;
}

EspStream::Read EspStream::readWire(std::uint8_t* data, std::size_t capacity, std::size_t& size) {
    size = 0;
    if (cancel_.requested()) return Read::Canceled;
    if (!client_ || !data || !capacity) return Read::Failed;
    std::uint8_t extra;
    if (ranged_) {
        if (!rangeLeft_) {
            if (esp_http_client_is_complete_data_received(client_)) return Read::End;
            data = &extra;
            capacity = 1;
        } else capacity = std::min<std::size_t>(capacity, rangeLeft_);
    }
    const auto started = esp_timer_get_time();
    const auto result = esp_http_client_read(client_, reinterpret_cast<char*>(data),
                                             static_cast<int>(std::min<std::size_t>(capacity, 4096)));
    if (hls_ && hls_->measuring) {
        hls_->wireUs += esp_timer_get_time() - started;
        if (result > 0) hls_->wireBytes += result;
    }
    if (cancel_.requested()) return Read::Canceled;
    if (invalidHeaders_) return Read::Failed;
    if (result > 0) {
        if (ranged_) {
            if (!rangeLeft_) {
                diagnostic_.error = Error::HlsRange;
                return Read::Failed;
            }
            rangeLeft_ -= result;
        }
        size = result;
        return Read::Data;
    }
    if (result == -ESP_ERR_HTTP_EAGAIN) return Read::Waiting;
    if (!result && esp_http_client_is_complete_data_received(client_)) {
        if (!ranged_ || !rangeLeft_) return Read::End;
        diagnostic_.error = Error::HlsRange;
        return Read::Failed;
    }
    failure_ = result ? result : ESP_FAIL;
    return Read::Failed;
}

EspStream::Read EspStream::readHttp(std::uint8_t* data, std::size_t capacity, std::size_t& size) {
    if (!hls_ || !hls_->encrypted) return readWire(data, capacity, size);
    auto& hls = *hls_;
    size = 0;
    if (!data || !capacity) return Read::Failed;
    const auto fail = [&] {
        diagnostic_.error = Error::HlsEncrypted;
        return Read::Failed;
    };
    while (size < capacity) {
        if (cancel_.requested()) return Read::Canceled;
        if (hls.plainPos < hls.plainSize) {
            const auto used = std::min<std::size_t>(capacity - size, hls.plainSize - hls.plainPos);
            std::copy_n(hls.plaintext.data() + hls.plainPos, used, data + size);
            hls.plainPos += used;
            size += used;
            continue;
        }
        if (hls.cipherEnd) return size ? Read::Data : Read::End;
        auto& next = hls.pending < 16 ? hls.ciphertext : hls.lookahead;
        auto& used = hls.pending < 16 ? hls.pending : hls.ahead;
        auto result = Read::Data;
        if (hls.wirePos == hls.wireSize) {
            hls.wirePos = 0;
            result = readWire(hls.wire.data(), hls.wire.size(), hls.wireSize);
        }
        if (result == Read::Waiting) return size ? Read::Data : result;
        if (result == Read::Failed || result == Read::Canceled) return result;
        const auto copied = std::min<std::size_t>(16 - used, hls.wireSize - hls.wirePos);
        std::copy_n(hls.wire.data() + hls.wirePos, copied, next.data() + used);
        used += copied;
        hls.wirePos += copied;
        if (result == Read::End && (hls.pending != 16 || hls.ahead)) return fail();
        if (result != Read::End && hls.ahead != 16) continue;

        if (mbedtls_aes_crypt_cbc(&hls.aes, MBEDTLS_AES_DECRYPT, 16, hls.iv.data(),
                                  hls.ciphertext.data(), hls.plaintext.data()) != 0) return fail();
        hls.plainPos = 0;
        hls.plainSize = 16;
        if (result == Read::End) {
            const unsigned padding = hls.plaintext.back();
            unsigned mismatch = 0;
            for (unsigned i = 0; i < 16; ++i)
                mismatch |= unsigned(-int(i < padding)) & (hls.plaintext[15 - i] ^ padding);
            if (!padding || padding > 16 || mismatch) return fail();
            hls.plainSize -= padding;
            hls.cipherEnd = true;
        } else {
            hls.ciphertext = hls.lookahead;
            hls.ahead = 0;
        }
    }
    return Read::Data;
}

EspStream::Error EspStream::openHlsResource(const StreamUrl& url, StreamRange range, unsigned key, std::uint32_t sequence) {
    auto& hls = *hls_;
    if (!key) return openResource(url, false, range);
    if (range.length % 16) return Error::HlsRange;
    const auto& encryption = hls.playlist.keys[key - 1];
    if (hls.loadedKey != key) {
        StreamUrl keyUrl{};
        if (!resolveStreamUrl(hls.playlistUrl.data(), encryption.uri, keyUrl)) return Error::InvalidUrl;
        const auto opened = openResource(keyUrl, false);
        if (opened != Error::None) return opened;
        if (headers_.hasInterval || (headers_.hasLength && headers_.contentLength != 16)) return Error::HlsEncrypted;
        std::array<std::uint8_t, 16> keyBytes{};
        const auto deadline = esp_timer_get_time() + openTimeoutUs;
        auto result = Error::HlsEncrypted;
        if (readExact(keyBytes.data(), keyBytes.size(), deadline)) {
            while (esp_timer_get_time() < deadline) {
                std::size_t got;
                std::uint8_t extra;
                const auto read = readWire(&extra, 1, got);
                if (read == Read::Waiting) continue;
                if (read == Read::End && !mbedtls_aes_setkey_dec(&hls.aes, keyBytes.data(), 128)) {
                    hls.loadedKey = key;
                    result = Error::None;
                }
                break;
            }
        }
        mbedtls_platform_zeroize(keyBytes.data(), keyBytes.size());
        if (cancel_.requested()) return Error::Canceled;
        if (result != Error::None) return result;
    }
    const auto opened = openResource(url, false, range);
    if (opened != Error::None) return opened;
    hls.iv = encryption.iv;
    if (!encryption.explicitIv) {
        for (unsigned i = 0; i < 4; ++i) hls.iv[15 - i] = sequence >> (i * 8);
    }
    hls.pending = hls.ahead = hls.plainPos = hls.plainSize = 0;
    hls.wirePos = hls.wireSize = 0;
    hls.cipherEnd = false;
    hls.encrypted = true;
    return Error::None;
}

EspStream::Error EspStream::readPlaylistBody(char* body, std::size_t capacity, std::size_t& size) {
    diagnostic_.phase = Phase::Playlist;
    size = 0;
    const auto deadline = esp_timer_get_time() + (probing_ ? 750000 : openTimeoutUs);
    while (size < capacity && esp_timer_get_time() < deadline) {
        std::size_t received;
        switch (readHttp(reinterpret_cast<std::uint8_t*>(body + size), capacity - size, received)) {
            case Read::Data: size += received; break;
            case Read::Waiting: break;
            case Read::Canceled: return Error::Canceled;
            case Read::Failed: return Error::Connection;
            case Read::Boundary: return Error::Playlist;
            case Read::End: return Error::None;
        }
    }
    return size >= capacity ? Error::HlsLimit : Error::Timeout;
}

EspStream::Error EspStream::loadPlaylist() {
    auto& hls = *hls_;
    hls.loadedKey = 0;
    const auto loaded = readPlaylistBody(hls.body, sizeof(hls.body), hls.bodySize);
    if (loaded != Error::None) return loaded;
    const std::string_view body(hls.body, hls.bodySize);
    if (hls.kind == Content::Unsupported && body.find("#EXT-X-") == std::string_view::npos) {
        hls.playlist.count = hls.playlist.variantCount = 0;
        return Error::None;
    }
    const auto parsed = hls.playlist.parse(body);
    if (parsed == HlsPlaylist::Result::InitSegment) return Error::HlsInit;
    if (parsed == HlsPlaylist::Result::Encrypted) return Error::HlsEncrypted;
    if (parsed == HlsPlaylist::Result::Range) return Error::HlsRange;
    if (parsed == HlsPlaylist::Result::Discontinuity) return Error::HlsDiscontinuity;
    if (parsed == HlsPlaylist::Result::Limit) return Error::HlsLimit;
    if (parsed == HlsPlaylist::Result::Codec) return Error::HlsCodec;
    if (parsed == HlsPlaylist::Result::Drm) return Error::HlsDrm;
    if (parsed == HlsPlaylist::Result::Unsupported) return Error::HlsFormat;
    if (parsed == HlsPlaylist::Result::Invalid ||
        (hls.started && parsed != HlsPlaylist::Result::Media)) return Error::Playlist;
    hls.playlistUrl = url_;
    hls.refreshAt = esp_timer_get_time() + hls.playlist.targetSeconds * 500000LL;
    return Error::None;
}

EspStream::Error EspStream::readPlaylist(StreamUrl& next) {
    auto* memory = heap_caps_malloc(sizeof(HlsSession), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!memory) return Error::OutOfMemory;
    hls_ = new(memory) HlsSession;
    for (unsigned depth = 0; depth < 3; ++depth) {
        const auto result = loadPlaylist();
        if (result != Error::None) return result;
        auto& hls = *hls_;
        if (hls.playlist.variantCount) {
            StreamUrl variant{};
            const auto& chosen = hls.playlist.variants[hls.playlist.select(quality_)];
            if (!resolveStreamUrl(url_.data(), chosen.uri, variant)) return Error::InvalidUrl;
            hls.renditionCount = 0;
            if (!depth && quality_ == HlsQuality::Auto && !chosen.codecs.empty()) {
                for (unsigned i = 0; i < hls.playlist.variantCount; ++i) {
                    const auto& item = hls.playlist.variants[i];
                    StreamUrl resolved{};
                    if (item.group != chosen.group || item.codecs != chosen.codecs ||
                        !resolveStreamUrl(url_.data(), item.uri, resolved)) continue;
                    if (i && resolved == variant) continue;
                    if (&item == &chosen) hls.selected = hls.renditionCount;
                    hls.renditions[hls.renditionCount++] = {resolved, item.bandwidth};
                }
                hls.adaptAfter = esp_timer_get_time() + 15000000;
            }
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

void EspStream::adaptHls() {
    auto& hls = *hls_;
    const auto now = esp_timer_get_time();
    if (hls.renditionCount < 2 || hls.samples < 3 || bufferedMs_ < 750 || now < hls.adaptAfter) return;
    const auto position = hls.next - hls.playlist.sequence;
    if (position >= hls.playlist.count) return;
    const auto& reference = hls.playlist.segments[position];
    if (reference.anchor.empty()) return;
    unsigned target = hls.selected;
    const auto current = std::uint64_t(hls.renditions[target].bandwidth);
    if (target && (bufferedMs_ < 1200 || hls.bandwidth * 4ULL < current * 5)) --target;
    else if (target + 1 < hls.renditionCount && bufferedMs_ >= 2200 &&
             hls.bandwidth * 5ULL > std::uint64_t(hls.renditions[target + 1].bandwidth) * 9) ++target;
    if (target == hls.selected) return;
    hls.adaptAfter = now + 20000000;
    struct Probe {
        HlsPlaylist playlist;
        char body[HlsPlaylist::bodyLimit + 1]{};
    };
    auto* memory = heap_caps_malloc(sizeof(Probe), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!memory) return;
    auto* probe = new(memory) Probe;
    std::size_t size = 0;
    probing_ = true;
    if (openResource(hls.renditions[target].url, false) == Error::None &&
        readPlaylistBody(probe->body, sizeof(probe->body), size) == Error::None &&
        probe->playlist.parse({probe->body, size}) == HlsPlaylist::Result::Media) {
        const auto match = probe->playlist.match(reference);
        if (match < probe->playlist.count &&
            bool(probe->playlist.segments[match].map) == bool(reference.map)) {
            const auto originalSize = hls.bodySize;
            const auto originalNext = hls.next;
            const auto originalUrl = hls.playlistUrl;
            const auto originalKind = hls.kind;
            const auto originalRefresh = hls.refreshAt;
            const auto originalSequence = hls.lastSequence;
            const auto originalDiscontinuity = hls.lastDiscontinuity;
            const auto candidateNext = probe->playlist.sequence + match;
            std::swap_ranges(hls.body, hls.body + std::max(size, originalSize), probe->body);
            hls.bodySize = size;
            hls.playlist.parse({hls.body, size});
            hls.next = candidateNext;
            hls.playlistUrl = url_;
            hls.refreshAt = esp_timer_get_time() + hls.playlist.targetSeconds * 500000LL;
            hls.loadedKey = 0;
            hls.switched = true;
            if (openSegment() == Error::None && hls.kind == originalKind) {
                hls.selected = target;
                probing_ = false;
                esp_http_client_set_timeout_ms(client_, ioTimeoutMs);
                probe->~Probe();
                heap_caps_free(probe);
                return;
            }
            std::memcpy(hls.body, probe->body, originalSize);
            hls.bodySize = originalSize;
            hls.playlist.parse({hls.body, originalSize});
            hls.next = originalNext;
            hls.playlistUrl = originalUrl;
            hls.kind = originalKind;
            hls.refreshAt = originalRefresh;
            hls.lastSequence = originalSequence;
            hls.lastDiscontinuity = originalDiscontinuity;
            hls.loadedKey = 0;
            hls.switched = true; // Reload the original init after a partially opened candidate.
            hls.measuring = false;
            diagnostic_.error = Error::None;
        }
    }
    probing_ = false;
    closeSocket();
    probe->~Probe();
    heap_caps_free(probe);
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

EspStream::Error EspStream::openInitialization(const StreamUrl& url, StreamRange range, unsigned key) {
    diagnostic_.phase = Phase::Init;
    auto& hls = *hls_;
    if (!hls.mp4) {
        auto* memory = heap_caps_malloc(sizeof(Fmp4Audio), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!memory) return Error::OutOfMemory;
        hls.mp4 = new(memory) Fmp4Audio;
    }
    hls.initUrl = url;
    hls.initRange = range;
    const auto response = openHlsResource(url, range, key, hls.next);
    if (response != Error::None) return response;
    if (headers_.hasInterval) return Error::HlsInit;
    const auto deadline = esp_timer_get_time() + (probing_ ? 750000 : openTimeoutUs);
    auto& mp4 = *hls.mp4;
    std::size_t used = 0;
    std::uint8_t extra;
    while (esp_timer_get_time() < deadline) {
        std::size_t got;
        const auto result = used < mp4.metadata.size() ?
            readHttp(mp4.metadata.data() + used, mp4.metadata.size() - used, got) : readHttp(&extra, 1, got);
        if (result == Read::Canceled) return Error::Canceled;
        if (result == Read::Failed) return diagnostic_.error == Error::None ? Error::Connection : diagnostic_.error;
        if (result == Read::End) {
            if (!mp4.init(mp4.metadata.data(), used)) return Error::HlsInit;
            hls.kind = mp4.kind;
            return Error::None;
        }
        if (got > mp4.metadata.size() - used) return Error::HlsLimit;
        used += got;
    }
    return Error::Timeout;
}

EspStream::Read EspStream::nextFragment() {
    auto& hls = *hls_;
    auto& mp4 = *hls.mp4;
    const auto deadline = esp_timer_get_time() + (probing_ ? 750000 : openTimeoutUs);
    const auto failed = [&] {
        if (cancel_.requested()) return Read::Canceled;
        if (esp_timer_get_time() >= deadline) diagnostic_.error = Error::Timeout;
        return Read::Failed;
    };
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
        if (length > maxSegmentBytes - hls.segmentBytes) {
            diagnostic_.error = Error::HlsLimit;
            return Read::Failed;
        }
        if (length < headerSize) return Read::Failed;
        const auto start = hls.segmentBytes;
        const auto end = start + length;
        hls.segmentBytes += headerSize;
        if (std::memcmp(header + 4, "moof", 4) == 0) {
            const auto bytes = length - headerSize;
            if (bytes > mp4.metadata.size()) {
                diagnostic_.error = Error::HlsLimit;
                return Read::Failed;
            }
            if (haveMoof || !readExact(mp4.metadata.data(), bytes, deadline) ||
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
    diagnostic_.phase = Phase::Segment;
    auto& hls = *hls_;
    StreamUrl url{};
    const auto index = hls.next - hls.playlist.sequence;
    if (index >= hls.playlist.count) return Error::InvalidUrl;
    const auto& segment = hls.playlist.segments[index];
    if (!resolveStreamUrl(hls.playlistUrl.data(), segment.media.uri, url)) return Error::InvalidUrl;
    if (hls.started && segment.discontinuity < hls.lastDiscontinuity) return Error::HlsDiscontinuity;
    const bool restart = !hls.started || hls.switched || hls.next != hls.lastSequence + 1 ||
                         segment.discontinuity != hls.lastDiscontinuity;
    hls.switched = false;
    hls.boundary = hls.started && restart;
    if (segment.map) {
        const auto& map = hls.playlist.maps[segment.map - 1];
        StreamUrl init{};
        if (!resolveStreamUrl(hls.playlistUrl.data(), map.uri, init)) return Error::InvalidUrl;
        StreamUrl keyUrl{};
        std::array<std::uint8_t, 16> iv{};
        if (map.key) {
            const auto& key = hls.playlist.keys[map.key - 1];
            if (!resolveStreamUrl(hls.playlistUrl.data(), key.uri, keyUrl)) return Error::InvalidUrl;
            iv = key.iv;
        }
        if (restart || init != hls.initUrl || !(map.range == hls.initRange) ||
            keyUrl != hls.initKeyUrl || iv != hls.initIv) {
            const auto response = openInitialization(init, map.range, map.key);
            if (response != Error::None) return response;
            hls.initKeyUrl = keyUrl;
            hls.initIv = iv;
            hls.boundary = hls.started;
        }
    } else if (hls.mp4) {
        if (!restart) return Error::HlsDiscontinuity;
        hls.mp4->~Fmp4Audio();
        heap_caps_free(hls.mp4);
        hls.mp4 = nullptr;
        hls.initUrl = {};
    }
    diagnostic_.phase = Phase::Segment;
    const auto response = openHlsResource(url, segment.media.range, segment.media.key, hls.next);
    if (response != Error::None) return response;
    if (headers_.hasInterval) return Error::HlsFormat;
    hls.measuring = hls.renditionCount > 1;
    hls.wireBytes = 0;
    hls.wireUs = 0;
    hls.started = true;
    hls.lastSequence = hls.next;
    hls.lastDiscontinuity = segment.discontinuity;
    if (hls.mp4) {
        diagnostic_.kind = content();
        hls.segmentBytes = hls.fragmentEnd = 0;
        const auto result = nextFragment();
        if (result == Read::Canceled) return Error::Canceled;
        if (diagnostic_.error != Error::None) return diagnostic_.error;
        if (result != Read::Data) return failure_ == ESP_OK ? Error::HlsSegment : Error::Connection;
        return Error::None;
    }
    const auto deadline = esp_timer_get_time() + (probing_ ? 750000 : openTimeoutUs);
    auto& prefix = hls.prefix;
    auto readPrefix = [&] { return readExact(prefix.data(), prefix.size(), deadline); };
    auto failed = [&] {
        if (cancel_.requested()) return Error::Canceled;
        if (diagnostic_.error != Error::None) return diagnostic_.error;
        if (esp_timer_get_time() >= deadline) return Error::Timeout;
        return failure_ == ESP_OK ? Error::HlsSegment : Error::Connection;
    };
    if (!readPrefix()) return failed();
    hls.segmentBytes = prefix.size();
    if (prefix[0] == 'I' && prefix[1] == 'D' && prefix[2] == '3') {
        if ((prefix[3] != 3 && prefix[3] != 4) || (prefix[6] | prefix[7] | prefix[8] | prefix[9]) >= 128)
            return Error::HlsFormat;
        std::size_t tag = (std::size_t(prefix[6]) << 21) | (std::size_t(prefix[7]) << 14) |
                          (std::size_t(prefix[8]) << 7) | prefix[9];
        if (prefix[3] == 4 && (prefix[5] & 16)) tag += 10;
        if (tag > 65536) return Error::HlsLimit;
        hls.segmentBytes += tag + prefix.size();
        if (!skipBytes(tag, deadline)) return failed();
        if (!readPrefix()) return failed();
    }
    const auto kind = prefix[0] == 0x47 ? Content::Ts :
                      prefix[0] == 0xff && (prefix[1] & 0xf6) == 0xf0 ? Content::Aac :
                      mp3FrameSize(prefix.data()) ? Content::Mp3 : Content::Unsupported;
    if (kind == Content::Unsupported || (!restart && hls.kind != kind)) return Error::HlsFormat;
    hls.kind = kind;
    diagnostic_.kind = kind;
    hls.prefixOffset = 0;
    return Error::None;
}

} // namespace ats::localfm
