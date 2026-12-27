#pragma once

#include "stream_headers.h"
#include "hls_playlist.h"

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
                       Content, Playlist, HlsInit, HlsEncrypted, HlsFormat, HlsRange, HlsDiscontinuity,
                       HlsLimit, HlsCodec, HlsDrm, HlsSegment, Timeout };
    enum class Phase { Stream, Playlist, Init, Segment };
    struct Diagnostics {
        unsigned dnsUs = 0, connectUs = 0, headersUs = 0;
        Phase phase = Phase::Stream;
        Error error = Error::None;
        StreamHeaders::Content kind = StreamHeaders::Content::Unsupported;
    };
    enum class Read { Data, Waiting, Boundary, End, Failed, Canceled };

    explicit EspStream(EspStreamStop& cancel, bool publicOnly = false, HlsQuality quality = HlsQuality::Auto)
        : cancel_(cancel), publicOnly_(publicOnly), quality_(quality) {}
    ~EspStream();
    EspStream(const EspStream&) = delete;
    EspStream& operator=(const EspStream&) = delete;

    Error open(std::string_view url);
    Read read(std::uint8_t* data, std::size_t capacity, std::size_t& size);
    void close();
    const StreamHeaders& headers() const { return headers_; }
    StreamHeaders::Content content() const;
    FrameAudioConfig frameConfig() const;
    void setBufferedMs(unsigned ms) { bufferedMs_ = ms; }
    std::int64_t idleTimeoutUs() const;
    int status() const { return status_; }
    esp_err_t lastError() const { return failure_; }
    Diagnostics diagnostics() const { return diagnostic_; }

private:
    static esp_err_t event(esp_http_client_event_t* event);
    Error connect(bool secure, bool metadata, StreamRange range);
    Error openResource(StreamUrl next, bool metadata, StreamRange range = {});
    void closeSocket();
    Read readWire(std::uint8_t* data, std::size_t capacity, std::size_t& size);
    Read readHttp(std::uint8_t* data, std::size_t capacity, std::size_t& size);
    Error openHlsResource(const StreamUrl& url, StreamRange range, unsigned key, std::uint32_t sequence);
    Error readPlaylist(StreamUrl& url);
    Error loadPlaylist();
    Error readPlaylistBody(char* body, std::size_t capacity, std::size_t& size);
    void adaptHls();
    Error openInitialization(const StreamUrl& url, StreamRange range, unsigned key);
    Error openSegment();
    Read nextFragment();
    Read readFragment(std::uint8_t* data, std::size_t capacity, std::size_t& size);
    bool skipBytes(std::size_t size, std::int64_t deadline);
    bool readExact(std::uint8_t* data, std::size_t size, std::int64_t deadline);

    struct HlsSession;
    EspStreamStop& cancel_;
    const bool publicOnly_;
    const HlsQuality quality_;
    unsigned bufferedMs_ = 0;
    HlsSession* hls_ = nullptr;
    esp_http_client_handle_t client_ = nullptr;
    StreamUrl url_{};
    StreamHeaders headers_{};
    int status_ = 0;
    esp_err_t failure_ = ESP_OK;
    bool invalidHeaders_ = false;
    bool probing_ = false;
    bool ranged_ = false;
    std::uint32_t rangeLeft_ = 0;
    Diagnostics diagnostic_;
};

} // namespace ats::localfm
