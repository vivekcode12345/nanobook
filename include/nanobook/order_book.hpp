#ifndef NANOBOOK_ORDER_BOOK_HPP
#define NANOBOOK_ORDER_BOOK_HPP

#include "intrusive_list.hpp"
#include "memory_pool.hpp"
#include "types.hpp"

#include <optional>
#include <span>
#include <vector>

namespace nanobook {

// ============================================================================
// DenseOrderLookup: zero-allocation open-addressing hash map for OrderId -> OrderNode*
// ============================================================================

/// Zero-allocation hash map for OrderId -> OrderNode* lookups.
///
/// Uses open addressing with linear probing. All storage is pre-allocated in
/// the constructor (one heap allocation); steady-state insert/find/erase
/// perform zero heap allocations.
class DenseOrderLookup {
public:
    struct Slot {
        OrderId key = 0;
        OrderNode* value = nullptr;
        bool occupied = false;
    };

    explicit DenseOrderLookup(size_t capacity)
        : capacity_(capacity), count_(0) {
        slots_.resize(capacity);
    }

    ~DenseOrderLookup() = default;

    DenseOrderLookup(const DenseOrderLookup&) = delete;
    DenseOrderLookup& operator=(const DenseOrderLookup&) = delete;
    DenseOrderLookup(DenseOrderLookup&&) = delete;
    DenseOrderLookup& operator=(DenseOrderLookup&&) = delete;

    [[nodiscard]] auto find(OrderId key) -> OrderNode* {
        size_t i = hash_index(key);
        while (slots_[i].occupied) {
            if (slots_[i].key == key) {
                return slots_[i].value;
            }
            i = (i + 1) % capacity_;
        }
        return nullptr;
    }

    [[nodiscard]] auto find(OrderId key) const -> const OrderNode* {
        size_t i = hash_index(key);
        while (slots_[i].occupied) {
            if (slots_[i].key == key) {
                return slots_[i].value;
            }
            i = (i + 1) % capacity_;
        }
        return nullptr;
    }

    /// Insert a key-value pair. Returns false if key already exists or table is full.
    auto insert(OrderId key, OrderNode* value) -> bool {
        if (count_ * 2 >= capacity_) {
            return false;
        }
        size_t i = hash_index(key);
        while (slots_[i].occupied) {
            if (slots_[i].key == key) {
                return false;
            }
            i = (i + 1) % capacity_;
        }
        slots_[i] = {key, value, true};
        ++count_;
        return true;
    }

    /// Erase a key using backward-shift deletion. Returns false if not found.
    auto erase(OrderId key) -> bool {
        size_t i = hash_index(key);
        while (slots_[i].occupied) {
            if (slots_[i].key == key) {
                size_t j = i;
                while (true) {
                    j = (j + 1) % capacity_;
                    if (!slots_[j].occupied) {
                        slots_[i].occupied = false;
                        --count_;
                        return true;
                    }
                    const size_t k = hash_index(slots_[j].key);
                    const bool should_shift = (i <= j)
                        ? (k <= i || k > j)
                        : (k <= i && k > j);
                    if (should_shift) {
                        slots_[i] = slots_[j];
                        i = j;
                    }
                }
            }
            i = (i + 1) % capacity_;
        }
        return false;
    }

    [[nodiscard]] auto size() const -> size_t { return count_; }
    [[nodiscard]] auto capacity() const -> size_t { return capacity_; }

private:
    static auto hash_id(OrderId key) -> size_t {
        size_t x = key;
        x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
        x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
        x = x ^ (x >> 31);
        return x;
    }

    auto hash_index(OrderId key) const -> size_t {
        return hash_id(key) % capacity_;
    }

    std::vector<Slot> slots_;
    size_t capacity_;
    size_t count_;
};

/// OrderBook: STL baseline implementation of a limit order book with
/// deterministic price-time priority matching.
///
/// Phase 2 replaces std::list with a pre-allocated MemoryPool<OrderNode> and
/// IntrusiveOrderList per price level, eliminating all dynamic heap
/// allocations from the hot path (add_order / cancel_order / matching).
class OrderBook {
public:
    /// Constructs an OrderBook with pre-reserved lookup capacity and a
    /// memory pool of @p pool_capacity OrderNodes.
    /// One-time heap allocations occur in the constructor; none afterwards
    /// during steady-state order processing.
    OrderBook(size_t lookup_capacity = 200'000, size_t pool_capacity = 100'000);

    ~OrderBook();

    OrderBook(const OrderBook&) = delete;
    OrderBook& operator=(const OrderBook&) = delete;
    OrderBook(OrderBook&&) = delete;
    OrderBook& operator=(OrderBook&&) = delete;

    // ---- Order entry -------------------------------------------------------

    /// Add a new order to the book. Executes immediately against resting
    /// orders when possible; any unfilled Limit remainder rests.
    ///
    /// @returns Non-owning view of trades generated by this order (valid until next add_order).
    /// @throws std::runtime_error if quantity is zero or order_id is a duplicate.
    auto add_order(Order order) -> std::span<const Trade>;

    // ---- Order cancellation ------------------------------------------------

    /// Cancel a resting order by its ID. O(1) average time.
    ///
    /// @returns true if the order was found and removed, false otherwise.
    auto cancel_order(OrderId order_id) -> bool;

    // ---- Order modification ------------------------------------------------

    /// Modify an existing resting order's price and/or quantity.
    /// - Returns false if the order does not exist.
    /// - If new_quantity == 0, cancels the order and returns true.
    /// - If new_price == old_price and new_quantity <= old_quantity, reduces
    ///   quantity in-place while preserving FIFO time priority.
    /// - Otherwise, cancels and re-inserts the order (loses FIFO time priority).
    /// @throws std::out_of_range if new_price is outside [min_price, max_price].
    auto modify_order(OrderId order_id, Price new_price, Quantity new_quantity) -> bool;

    // ---- Top-of-book & L2 market depth queries -----------------------------

    /// Best bid price, or std::nullopt if the bid side is empty.
    [[nodiscard]] auto best_bid() const -> std::optional<Price>;

    /// Best ask price, or std::nullopt if the ask side is empty.
    [[nodiscard]] auto best_ask() const -> std::optional<Price>;

    /// L2 market depth snapshot: up to @p max_levels active price levels
    /// sorted best-to-worst for @p side.
    [[nodiscard]] auto get_depth(Side side, std::size_t max_levels) const
        -> std::vector<LevelInfo>;

    /// Zero-allocation L2 market depth overload populating a caller-provided buffer.
    auto get_depth(Side side, std::size_t max_levels,
                   std::vector<LevelInfo>& out_levels) const -> void;

    /// Number of orders currently resting in the book.
    [[nodiscard]] auto active_order_count() const -> size_t;

    /// Total number of trades executed so far (may exceed trades().size()
    /// because the execution log is bounded by its reserved capacity).
    [[nodiscard]] auto total_trades() const -> size_t { return total_trades_; }

    /// Number of trades omitted from the bounded execution log after
    /// reaching its reserved capacity.
    [[nodiscard]] auto dropped_trade_log_count() const -> size_t {
        return total_trades_ - trades_.size();
    }

    /// Pre-reserve capacity for the bounded execution log.
    /// If the log is empty and @p capacity differs from current capacity,
    /// replaces the buffer so the log is bounded to @p capacity.
    auto reserve_trades(size_t capacity) -> void {
        if (trades_.empty() && capacity < trades_.capacity()) {
            std::vector<Trade> bounded;
            bounded.reserve(capacity);
            trades_.swap(bounded);
        } else {
            trades_.reserve(capacity);
        }
    }

    /// Read-only access to the bounded execution log (up to its reserved capacity).
    [[nodiscard]] auto trades() const -> const std::vector<Trade>& {
        return trades_;
    }

private:
    static constexpr Price min_price{0};
    static constexpr Price max_price{1'000'000};
    static constexpr Price tick_size{1};
    static constexpr size_t num_levels{static_cast<size_t>((max_price - min_price) / tick_size) + 1};

    static constexpr auto price_to_index(Price price) -> size_t {
        return static_cast<size_t>((price - min_price) / tick_size);
    }

    static constexpr auto index_to_price(size_t idx) -> Price {
        return min_price + static_cast<Price>(idx) * tick_size;
    }

    auto advance_best_bid(int from_idx) -> void;
    auto advance_best_ask(int from_idx) -> void;

    [[nodiscard]] auto has_sufficient_liquidity(Side side, Price limit_price,
                                                Quantity required_qty) const -> bool;

    // Bids: stored at price-to-index; highest price = largest index
    // bid_levels_[i] holds orders at price = min_price + i * tick_size
    std::vector<IntrusiveOrderList> bid_levels_;
    std::vector<IntrusiveOrderList> ask_levels_;

    // Cached indices for O(1) top-of-book queries
    // best_bid_idx_: index of highest non-empty bid level, or -1 if bid side empty
    // best_ask_idx_: index of lowest non-empty ask level, or -1 if ask side empty
    int best_bid_idx_{-1};
    int best_ask_idx_{-1};

    // O(1) lookup: order_id -> node pointer in the book
    DenseOrderLookup order_lookup_;

    // Pre-allocated node pool (zero-allocation during steady state)
    MemoryPool<OrderNode> pool_;

    // Bounded execution log (never reallocates past its reserved capacity)
    std::vector<Trade> trades_;
    size_t total_trades_{0};
    // Scratch buffer for per-order trades (pre-reserved, reused each call)
    std::vector<Trade> scratch_trades_;

    Timestamp next_timestamp_{0};

    // ---- Internal helpers --------------------------------------------------

    /// Execute a taker order against resting orders at a single price level.
    /// @returns remaining quantity of the taker after this level.
    auto execute_at_level(Side /*taker_side*/, Price price, OrderId taker_order_id,
                          Timestamp taker_ts, Quantity taker_qty,
                          IntrusiveOrderList& level_orders,
                          std::vector<Trade>& out_trades) -> Quantity;

    /// Insert a resting limit order node into the appropriate side of the book.
    auto insert_resting(OrderNode* node) -> void;

    /// Remove a resting order given its node pointer and update best-level index.
    auto erase_order(OrderNode* node) -> void;
};

}  // namespace nanobook

#endif  // NANOBOOK_ORDER_BOOK_HPP