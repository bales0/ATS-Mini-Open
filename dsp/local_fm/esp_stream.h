#pragma once

#include "stream_headers.h"

#include <atomic>
#include <esp_http_client.h>
#include <mutex>

namespace ats::localfm {

// Buffers must hold 254, 256 and StreamHeaders::maxUrl + 32 bytes respectively.
bool pinPublicStreamUrl(std::string_view url, char *host, char *authority, char *pinned, size_t capacity);

class EspStreamStop {
public:
    void reset() { canceled_ = false; }
    void request();
    bool requested() const { return canceled_.load(); }

private:
    friend class EspStream;
    void setSocket(int socket);
    std::mutex mutex_;
    std::atomic<bool> canceled_{false};
    int socket_ = -1;
};

// Keep the HTTP handle on the worker. Stop can signal its connected socket.
class EspStream {
public:
    enum class Error { None, InvalidUrl, OutOfMemory, Canceled, Connection, Certificate, Tls, Headers, Status,
                       Content, Playlist, HlsInit, HlsEncrypted, HlsFormat };
    enum class Read { Data, Waiting, End, Failed, Canceled };

    explicit EspStream(EspStreamStop& cancel, bool publicOnly = false) : cancel_(cancel), publicOnly_(publicOnly) {}
    ~EspStream();
    EspStream(const EspStream&) = delete;
    EspStream& operator=(const EspStream&) = delete;

    Error open(std::string_view url);
    Read read(std::uint8_t* data, std::size_t capacity, std::size_t& size);
    void close();
    const StreamHeaders& headers() const { return headers_; }
    StreamHeaders::Content content() const;
    std::int64_t idleTimeoutUs() const;
    int status() const { return status_; }
    esp_err_t lastError() const { return failure_; }

private:
    static esp_err_t event(esp_http_client_event_t* event);
    Error connect(bool secure, bool metadata);
    Error openResource(StreamUrl next, bool metadata);
    void closeSocket();
    Read readHttp(std::uint8_t* data, std::size_t capacity, std::size_t& size);
    Error readPlaylist(StreamUrl& url);
    Error loadPlaylist();
    Error openInitialization();
    Error openSegment();
    Read nextFragment();
    Read readFragment(std::uint8_t* data, std::size_t capacity, std::size_t& size);
    bool skipBytes(std::size_t size, std::int64_t deadline);
    bool readExact(std::uint8_t* data, std::size_t size, std::int64_t deadline);

    struct HlsSession;
    EspStreamStop& cancel_;
    const bool publicOnly_;
    HlsSession* hls_ = nullptr;
    esp_http_client_handle_t client_ = nullptr;
    StreamUrl url_{};
    StreamHeaders headers_{};
    int status_ = 0;
    esp_err_t failure_ = ESP_OK;
    bool invalidHeaders_ = false;
};

} // namespace ats::localfm
