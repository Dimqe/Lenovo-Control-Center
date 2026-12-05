#pragma once

#include <algorithm>
#include <cstddef>
#include <mutex>
#include <optional>
#include <vector>

namespace lcc {

/// Thread-safe bounded circular buffer that overwrites the oldest element when full.
template <typename T>
class RingBuffer {
public:
    explicit RingBuffer(size_t capacity)
        : capacity_(capacity)
        , storage_(capacity) {}

    void push(const T& item) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (capacity_ == 0) {
            return;
        }
        storage_[head_] = item;
        head_ = (head_ + 1) % capacity_;
        if (count_ < capacity_) {
            ++count_;
        }
    }

    void push(T&& item) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (capacity_ == 0) {
            return;
        }
        storage_[head_] = std::move(item);
        head_ = (head_ + 1) % capacity_;
        if (count_ < capacity_) {
            ++count_;
        }
    }

    [[nodiscard]] std::optional<T> latest() const {
        std::lock_guard<std::mutex> lock(mutex_);
        if (count_ == 0 || capacity_ == 0) {
            return std::nullopt;
        }
        const size_t latestIdx = (head_ + capacity_ - 1) % capacity_;
        return storage_[latestIdx];
    }

    /// Returns elements in chronological order (oldest -> newest).
    [[nodiscard]] std::vector<T> snapshot() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return snapshotLocked(count_);
    }

    /// Returns up to `maxCount` most recent elements in chronological order (oldest -> newest).
    [[nodiscard]] std::vector<T> snapshotRecent(size_t maxCount) const {
        std::lock_guard<std::mutex> lock(mutex_);
        const size_t n = std::min(maxCount, count_);
        return snapshotLocked(n);
    }

    [[nodiscard]] size_t size() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return count_;
    }

    [[nodiscard]] size_t capacity() const noexcept {
        return capacity_;
    }

    [[nodiscard]] bool empty() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return count_ == 0;
    }

    void clear() {
        std::lock_guard<std::mutex> lock(mutex_);
        head_ = 0;
        count_ = 0;
    }

private:
    std::vector<T> snapshotLocked(size_t n) const {
        std::vector<T> result;
        if (n == 0 || capacity_ == 0) {
            return result;
        }
        result.reserve(n);
        const size_t startIdx = (head_ + capacity_ - n) % capacity_;
        for (size_t i = 0; i < n; ++i) {
            result.push_back(storage_[(startIdx + i) % capacity_]);
        }
        return result;
    }

    size_t capacity_{0};
    std::vector<T> storage_;
    size_t head_{0};
    size_t count_{0};
    mutable std::mutex mutex_;
};

} // namespace lcc
