#ifndef NANOBOOK_SPSC_QUEUE_HPP
#define NANOBOOK_SPSC_QUEUE_HPP

#include <array>
#include <atomic>
#include <cstddef>
#include <type_traits>

namespace nanobook {

/// Lock-free, cache-line-aligned Single-Producer Single-Consumer (SPSC) ring buffer.
///
/// Fixed power-of-two capacity with zero heap allocations after construction.
/// Uses acquire/release memory ordering (no seq_cst, no mutexes) and separates
/// producer/consumer state onto distinct 64-byte cache lines to avoid false sharing.
template <typename T, std::size_t Capacity>
class SPSCQueue {
    static_assert(Capacity >= 2 && (Capacity & (Capacity - 1)) == 0,
                  "SPSCQueue Capacity must be a power of 2 and >= 2");
    static_assert(std::is_default_constructible_v<T>,
                  "SPSCQueue element type must be default-constructible");

public:
    SPSCQueue() = default;
    ~SPSCQueue() = default;

    SPSCQueue(const SPSCQueue&) = delete;
    SPSCQueue& operator=(const SPSCQueue&) = delete;
    SPSCQueue(SPSCQueue&&) = delete;
    SPSCQueue& operator=(SPSCQueue&&) = delete;

    /// Producer-only: attempt to enqueue @p item. Returns false if queue is full.
    auto try_push(const T& item) -> bool {
        const std::size_t head = head_.load(std::memory_order_relaxed);
        if (head - cached_tail_ == Capacity) {
            cached_tail_ = tail_.load(std::memory_order_acquire);
            if (head - cached_tail_ == Capacity) {
                return false;
            }
        }
        buffer_[head & kMask] = item;
        head_.store(head + 1, std::memory_order_release);
        return true;
    }

    /// Consumer-only: attempt to dequeue into @p out_item. Returns false if empty.
    auto try_pop(T& out_item) -> bool {
        const std::size_t tail = tail_.load(std::memory_order_relaxed);
        if (tail == cached_head_) {
            cached_head_ = head_.load(std::memory_order_acquire);
            if (tail == cached_head_) {
                return false;
            }
        }
        out_item = buffer_[tail & kMask];
        tail_.store(tail + 1, std::memory_order_release);
        return true;
    }

    [[nodiscard]] auto empty() const -> bool {
        const std::size_t tail = tail_.load(std::memory_order_acquire);
        const std::size_t head = head_.load(std::memory_order_acquire);
        return head == tail;
    }

    [[nodiscard]] auto size() const -> std::size_t {
        const std::size_t tail = tail_.load(std::memory_order_acquire);
        const std::size_t head = head_.load(std::memory_order_acquire);
        return head - tail;
    }

    [[nodiscard]] static constexpr auto capacity() -> std::size_t {
        return Capacity;
    }

private:
    static constexpr std::size_t kMask = Capacity - 1;

    // Producer-owned cache line
    alignas(64) std::atomic<std::size_t> head_{0};
    std::size_t cached_tail_{0};

    // Consumer-owned cache line
    alignas(64) std::atomic<std::size_t> tail_{0};
    std::size_t cached_head_{0};

    // Ring buffer storage on separate cache line(s)
    alignas(64) std::array<T, Capacity> buffer_{};
};

}  // namespace nanobook

#endif  // NANOBOOK_SPSC_QUEUE_HPP
