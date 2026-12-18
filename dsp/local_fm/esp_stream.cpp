#include "esp_stream.h"

#include <algorithm>
#include <esp_crt_bundle.h>
#include <esp_timer.h>
#include <esp_tls_errors.h>
#include <lwip/sockets.h>
#include <mbedtls/x509.h>

namespace ats::localfm {
namespace {

constexpr int connectTimeoutMs = 5000;
constexpr int ioTimeoutMs = 500;
constexpr std::int64_t openTimeoutUs = 10 * 1000 * 1000;
constexpr unsigned maxHops = 5;

bool redirect(int status) {
    return status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
}

} // namespace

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
    if (client_) {
        cancel_.setSocket(-1);
        esp_http_client_cleanup(client_);
    }
    client_ = nullptr;
}

EspStream::Error EspStream::connect(bool secure) {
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

    failure_ = esp_http_client_set_header(client_, "Icy-MetaData", "1");
    if (failure_ != ESP_OK) return Error::OutOfMemory;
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

EspStream::Error EspStream::open(std::string_view url) {
    close();
    if (!validStreamUrl(url)) return Error::InvalidUrl;
    StreamUrl next{};
    std::copy(url.begin(), url.end(), next.begin());
    bool playlist = false;
    Error error = Error::Status;
    for (unsigned hop = 0; hop <= maxHops; ++hop) {
        if (cancel_.requested()) return Error::Canceled;
        url_ = next;
        error = connect(std::string_view(url_.data()).substr(0, 8) == "https://");
        if (error == Error::None) {
            if (redirect(status_) && hop < maxHops) {
                if (!resolveStreamUrl(url_.data(), headers_.location.data(), next)) error = Error::InvalidUrl;
            } else if (status_ != 200) {
                error = Error::Status;
            } else if (headers_.content() == StreamHeaders::Content::Mp3) {
                return Error::None;
            } else if (headers_.content() == StreamHeaders::Content::Playlist && !playlist && hop < maxHops) {
                error = readPlaylist(next);
                playlist = true;
            } else {
                error = Error::Content;
            }
        }
        close();
        if (error != Error::None) return error;
    }
    return Error::Status;
}

EspStream::Read EspStream::read(std::uint8_t* data, std::size_t capacity, std::size_t& size) {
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

EspStream::Error EspStream::readPlaylist(StreamUrl& next) {
    std::array<std::uint8_t, 4097> body;
    std::size_t used = 0;
    const auto deadline = esp_timer_get_time() + openTimeoutUs;
    while (used < body.size() && esp_timer_get_time() < deadline) {
        std::size_t received;
        switch (read(body.data() + used, body.size() - used, received)) {
            case Read::Data:
                used += received;
                if (std::string_view(reinterpret_cast<const char*>(body.data()), used).find("#EXT-X-") !=
                    std::string_view::npos) return Error::Content;
                break;
            case Read::Waiting: break;
            case Read::Canceled: return Error::Canceled;
            case Read::Failed: return Error::Playlist;
            case Read::End:
                return playlistStreamUrl(url_.data(), {reinterpret_cast<const char*>(body.data()), used}, next)
                     ? Error::None : Error::Playlist;
        }
    }
    return Error::Playlist;
}

} // namespace ats::localfm
