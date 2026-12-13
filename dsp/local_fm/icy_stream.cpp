#include "icy_stream.h"

#include <algorithm>
#include <cstring>

namespace ats::localfm {

void IcyStream::reset(std::uint32_t interval) {
    interval_ = audioLeft_ = interval;
    metadataLeft_ = stored_ = 0;
    title_.front() = '\0';
}

std::size_t IcyStream::push(const std::uint8_t* data, std::size_t size, AudioSink sink, void* context) {
    if (!data || !sink) return 0;
    if (!interval_) return std::min(size, sink(context, data, size));
    std::size_t consumed = 0;
    while (consumed < size) {
        if (metadataLeft_) {
            const auto part = std::min(metadataLeft_, size - consumed);
            std::memcpy(metadata_.data() + stored_, data + consumed, part);
            stored_ += part;
            consumed += part;
            metadataLeft_ -= part;
            if (!metadataLeft_) {
                updateTitle();
                audioLeft_ = interval_;
            }
        } else if (audioLeft_) {
            const auto part = std::min<std::size_t>(audioLeft_, size - consumed);
            const auto accepted = std::min(part, sink(context, data + consumed, part));
            consumed += accepted;
            audioLeft_ -= accepted;
            if (accepted != part) break;
        } else {
            metadataLeft_ = 16u * data[consumed++];
            stored_ = 0;
            if (!metadataLeft_) audioLeft_ = interval_;
        }
    }
    return consumed;
}

void IcyStream::updateTitle() {
    constexpr std::string_view field = "StreamTitle='";
    const std::string_view metadata(metadata_.data(), stored_);
    std::size_t start = metadata.find(field);
    if (start == std::string_view::npos || (start && metadata[start - 1] != ';')) return;
    start += field.size();
    const auto end = metadata.find("';", start);
    if (end == std::string_view::npos) return;
    const auto size = std::min(title_.size() - 1, end - start);
    for (std::size_t i = 0; i < size; ++i) {
        const auto c = static_cast<unsigned char>(metadata[start + i]);
        title_[i] = c >= 32 && c < 127 ? static_cast<char>(c) : '?';
    }
    title_[size] = '\0';
}

} // namespace ats::localfm
