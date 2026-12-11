#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace ats {

enum class PcmRangeStatus { Ready, NoMemory, Invalid, StaleEpoch, Pending, Gap, Overwritten, Cancelled };

// Externally synchronized. Sample indices increase monotonically within an epoch.
class PcmHistory {
public:
    PcmHistory(std::int16_t* storage, std::size_t capacity) : pcm_(storage), capacity_(capacity) {}

    void append(std::uint64_t start, std::uint32_t epoch, const std::int16_t* samples, std::size_t count) {
        if (!pcm_ || !capacity_ || !count) return;
        if (!runs_ || epoch != epoch_) {
            runs_ = 0;
            epoch_ = epoch;
            epochStart_ = start;
        } else if (start < end_) {
            return;
        }
        if (count > capacity_) {
            samples += count - capacity_;
            start += count - capacity_;
            count = capacity_;
        }
        if (!runs_ || start != end_) {
            if (runs_ == starts_.size()) {
                std::move(starts_.begin() + 1, starts_.end(), starts_.begin());
                std::move(ends_.begin() + 1, ends_.end(), ends_.begin());
                --runs_;
            }
            starts_[runs_++] = start;
        }
        const auto offset = static_cast<std::size_t>(start % capacity_);
        const auto first = std::min(count, capacity_ - offset);
        std::memcpy(pcm_ + offset, samples, first * sizeof(*samples));
        if (first < count) std::memcpy(pcm_, samples + first, (count - first) * sizeof(*samples));
        ends_[runs_ - 1] = end_ = start + count;
    }

    PcmRangeStatus status(std::uint64_t start, std::uint64_t end, std::uint32_t epoch) const {
        if (!pcm_ || !capacity_) return PcmRangeStatus::NoMemory;
        if (end <= start || end - start > capacity_) return PcmRangeStatus::Invalid;
        if (!runs_) return PcmRangeStatus::Pending;
        if (epoch != epoch_) return PcmRangeStatus::StaleEpoch;
        if (start < epochStart_) return PcmRangeStatus::Gap;
        if (end_ > capacity_ && start < end_ - capacity_) return PcmRangeStatus::Overwritten;
        for (std::size_t i = runs_; i-- > 0;) {
            if (start < starts_[i]) continue;
            if (end <= ends_[i]) return PcmRangeStatus::Ready;
            break;
        }
        if (end > end_ && start >= starts_[runs_ - 1]) return PcmRangeStatus::Pending;
        return PcmRangeStatus::Gap;
    }

    PcmRangeStatus copy(std::uint64_t start, std::size_t count, std::uint32_t epoch, std::int16_t* dst) const {
        const auto available = status(start, start + count, epoch);
        if (available != PcmRangeStatus::Ready) return available;
        const auto offset = static_cast<std::size_t>(start % capacity_);
        const auto first = std::min(count, capacity_ - offset);
        std::memcpy(dst, pcm_ + offset, first * sizeof(*dst));
        if (first < count) std::memcpy(dst + first, pcm_, (count - first) * sizeof(*dst));
        return PcmRangeStatus::Ready;
    }

private:
    std::int16_t* pcm_;
    std::size_t capacity_;
    std::array<std::uint64_t, 8> starts_{}, ends_{};
    std::size_t runs_ = 0;
    std::uint64_t epochStart_ = 0, end_ = 0;
    std::uint32_t epoch_ = 0;
};

} // namespace ats
