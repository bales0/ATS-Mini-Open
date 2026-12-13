#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace ats::localfm {

// Receives HTTP entity bytes after transfer decoding. The caller owns the network buffer.
class IcyStream {
public:
    using AudioSink = std::size_t (*)(void*, const std::uint8_t*, std::size_t);

    void reset(std::uint32_t interval);
    std::size_t push(const std::uint8_t* data, std::size_t size, AudioSink sink, void* context);
    bool complete() const { return metadataLeft_ == 0 && (interval_ == 0 || audioLeft_ != 0); }
    std::string_view title() const { return title_.data(); }

private:
    void updateTitle();

    std::uint32_t interval_ = 0, audioLeft_ = 0;
    std::size_t metadataLeft_ = 0, stored_ = 0;
    std::array<char, 255 * 16> metadata_{};
    std::array<char, 129> title_{};
};

} // namespace ats::localfm
