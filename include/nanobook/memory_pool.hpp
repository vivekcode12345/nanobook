#ifndef NANOBOOK_MEMORY_POOL_HPP
#define NANOBOOK_MEMORY_POOL_HPP

#include <cstddef>
#include <cstdint>
#include <new>
#include <stdexcept>
#include <vector>

namespace nanobook {

/// Fixed-capacity, cache-friendly object pool with zero heap allocations
/// during allocate()/deallocate() after construction.
///
/// Pre-allocates a single contiguous buffer and manages free slots via an
/// O(1) intrusive free-list of indices.
template <typename T>
class MemoryPool {
public:
    static constexpr size_t kNullIndex = static_cast<size_t>(-1);

    /// Constructs the pool with space for @p capacity objects.
    /// One heap allocation occurs in the constructor; none afterwards.
    explicit MemoryPool(size_t capacity = 1'000'000)
        : capacity_(capacity),
          raw_storage_(capacity == 0 ? nullptr : static_cast<std::byte*>(
              ::operator new(capacity * sizeof(T), std::align_val_t{alignof(T)}))),
          next_free_(capacity),
          free_head_(0),
          allocated_count_(0) {
        if (capacity == 0) {
            throw std::invalid_argument("MemoryPool: capacity must be > 0");
        }
        // Link all slots into the free list: 0 -> 1 -> 2 -> ... -> Capacity-1 -> null
        for (size_t i = 0; i + 1 < capacity; ++i) {
            next_free_[i] = i + 1;
        }
        next_free_[capacity - 1] = kNullIndex;
    }

    ~MemoryPool() {
        ::operator delete(raw_storage_, std::align_val_t{alignof(T)});
    }

    MemoryPool(const MemoryPool&) = delete;
    MemoryPool& operator=(const MemoryPool&) = delete;
    MemoryPool(MemoryPool&&) = delete;
    MemoryPool& operator=(MemoryPool&&) = delete;

    /// Allocates and default-constructs a T from the pool.
    /// Returns nullptr if the pool is exhausted.
    /// Zero heap allocations on this path.
    auto allocate() -> T* {
        if (free_head_ == kNullIndex) {
            return nullptr;  // pool exhausted
        }
        const size_t idx = free_head_;
        free_head_ = next_free_[idx];
        ++allocated_count_;
        return new (&raw_storage_[idx * sizeof(T)]) T();
    }

    /// Destructs and returns @p ptr to the pool.
    /// Zero heap allocations on this path.
    auto deallocate(T* ptr) -> void {
        ptr->~T();
        const std::byte* byte_ptr = reinterpret_cast<const std::byte*>(ptr);
        const size_t idx = (byte_ptr - raw_storage_) / sizeof(T);
        next_free_[idx] = free_head_;
        free_head_ = idx;
        --allocated_count_;
    }

    /// Total number of slots pre-allocated in the pool.
    [[nodiscard]] auto capacity() const -> size_t { return capacity_; }

    /// Number of slots currently in use.
    [[nodiscard]] auto allocated_count() const -> size_t {
        return allocated_count_;
    }

    /// Number of slots currently free.
    [[nodiscard]] auto free_count() const -> size_t {
        return capacity_ - allocated_count_;
    }

private:
    size_t capacity_{0};
    std::byte* raw_storage_{nullptr};
    std::vector<size_t> next_free_;  // intrusive free-list of slot indices
    size_t free_head_{kNullIndex};   // head index of free list
    size_t allocated_count_{0};      // number of live objects
};

}  // namespace nanobook

#endif  // NANOBOOK_MEMORY_POOL_HPP