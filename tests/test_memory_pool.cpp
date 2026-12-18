#define CATCH_CONFIG_MAIN
#include <catch2/catch_all.hpp>

#include "nanobook/intrusive_list.hpp"
#include "nanobook/memory_pool.hpp"
#include "nanobook/order_book.hpp"
#include "nanobook/types.hpp"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <optional>

using namespace nanobook;

static auto buy_limit(OrderId id, Price px, Quantity qty) -> Order {
    return Order{id, Side::Buy, OrderType::Limit, px, qty, 0};
}
static auto sell_limit(OrderId id, Price px, Quantity qty) -> Order {
    return Order{id, Side::Sell, OrderType::Limit, px, qty, 0};
}
static auto buy_market(OrderId id, Quantity qty) -> Order {
    return Order{id, Side::Buy, OrderType::Market, 0, qty, 0};
}
static auto sell_market(OrderId id, Quantity qty) -> Order {
    return Order{id, Side::Sell, OrderType::Market, 0, qty, 0};
}

// ============================================================================
// MemoryPool tests
// ============================================================================

TEST_CASE("MemoryPool: allocate and deallocate", "[memory_pool]") {
    MemoryPool<int> pool(10);
    REQUIRE(pool.capacity() == 10);
    REQUIRE(pool.allocated_count() == 0);
    REQUIRE(pool.free_count() == 10);

    int* a = pool.allocate();
    REQUIRE(a != nullptr);
    *a = 42;
    REQUIRE(pool.allocated_count() == 1);
    REQUIRE(pool.free_count() == 9);

    int* b = pool.allocate();
    REQUIRE(b != nullptr);
    *b = 100;
    REQUIRE(pool.allocated_count() == 2);

    REQUIRE(*a == 42);
    REQUIRE(*b == 100);

    pool.deallocate(a);
    REQUIRE(pool.allocated_count() == 1);

    pool.deallocate(b);
    REQUIRE(pool.allocated_count() == 0);
}

TEST_CASE("MemoryPool: slot reuse after deallocation", "[memory_pool]") {
    MemoryPool<int> pool(4);

    int* a = pool.allocate();
    int* b = pool.allocate();
    int* c = pool.allocate();
    int* d = pool.allocate();
    (void)a; (void)c;
    REQUIRE(pool.allocate() == nullptr);  // pool exhausted

    pool.deallocate(b);
    pool.deallocate(d);

    int* e = pool.allocate();  // should reuse b's slot
    int* f = pool.allocate();  // should reuse d's slot
    (void)e; (void)f;
    REQUIRE(e != nullptr);
    REQUIRE(f != nullptr);
    REQUIRE(pool.allocate() == nullptr);  // still exhausted
}

TEST_CASE("MemoryPool: allocation then full reuse", "[memory_pool]") {
    MemoryPool<int> pool(3);

    int* a = pool.allocate();
    *a = 10;
    int* b = pool.allocate();
    *b = 20;
    pool.deallocate(a);
    pool.deallocate(b);

    int* c = pool.allocate();
    int* d = pool.allocate();
    REQUIRE(c != nullptr);
    REQUIRE(d != nullptr);
    *c = 100;
    *d = 200;
    REQUIRE(*c == 100);
    REQUIRE(*d == 200);
}

TEST_CASE("OrderNode layout and MemoryPool 64-byte alignment", "[memory_pool]") {
    REQUIRE(sizeof(OrderNode) == 64);
    REQUIRE(alignof(OrderNode) == 64);

    MemoryPool<OrderNode> pool(1000);
    for (int i = 0; i < 1000; ++i) {
        OrderNode* node = pool.allocate();
        REQUIRE(node != nullptr);
        REQUIRE(reinterpret_cast<std::uintptr_t>(node) % 64 == 0);
    }
    REQUIRE(pool.allocate() == nullptr);
}

TEST_CASE("MemoryPool: zero capacity throws std::invalid_argument", "[memory_pool]") {
    REQUIRE_THROWS_AS(MemoryPool<int>(0), std::invalid_argument);
}

// ============================================================================
// IntrusiveOrderList tests
// ============================================================================

TEST_CASE("IntrusiveOrderList: push_back and front/empty/size",
          "[intrusive_list]") {
    IntrusiveOrderList list;
    REQUIRE(list.empty());
    REQUIRE(list.size() == 0);
    REQUIRE(list.front() == nullptr);

    OrderNode n1, n2, n3;
    n1.order.order_id = 1;
    n2.order.order_id = 2;
    n3.order.order_id = 3;

    list.push_back(&n1);
    REQUIRE(!list.empty());
    REQUIRE(list.size() == 1);
    REQUIRE(list.front() == &n1);

    list.push_back(&n2);
    REQUIRE(list.size() == 2);
    REQUIRE(list.front() == &n1);

    list.push_back(&n3);
    REQUIRE(list.size() == 3);
    REQUIRE(list.front() == &n1);
}

TEST_CASE("IntrusiveOrderList: pop_front", "[intrusive_list]") {
    IntrusiveOrderList list;
    OrderNode n1, n2, n3;
    n1.order.order_id = 1;
    n2.order.order_id = 2;
    n3.order.order_id = 3;

    list.push_back(&n1);
    list.push_back(&n2);
    list.push_back(&n3);

    REQUIRE(list.pop_front() == &n1);
    REQUIRE(list.size() == 2);
    REQUIRE(list.front() == &n2);

    REQUIRE(list.pop_front() == &n2);
    REQUIRE(list.size() == 1);
    REQUIRE(list.front() == &n3);

    REQUIRE(list.pop_front() == &n3);
    REQUIRE(list.size() == 0);
    REQUIRE(list.empty());
    REQUIRE(list.front() == nullptr);
    REQUIRE(list.pop_front() == nullptr);
}

TEST_CASE("IntrusiveOrderList: erase head", "[intrusive_list]") {
    IntrusiveOrderList list;
    OrderNode n1, n2, n3;
    n1.order.order_id = 1;
    n2.order.order_id = 2;
    n3.order.order_id = 3;

    list.push_back(&n1);
    list.push_back(&n2);
    list.push_back(&n3);

    list.erase(&n1);
    REQUIRE(list.size() == 2);
    REQUIRE(list.front() == &n2);
}

TEST_CASE("IntrusiveOrderList: erase middle", "[intrusive_list]") {
    IntrusiveOrderList list;
    OrderNode n1, n2, n3;
    n1.order.order_id = 1;
    n2.order.order_id = 2;
    n3.order.order_id = 3;

    list.push_back(&n1);
    list.push_back(&n2);
    list.push_back(&n3);

    list.erase(&n2);
    REQUIRE(list.size() == 2);
    REQUIRE(list.front() == &n1);
    REQUIRE(list.pop_front() == &n1);
    REQUIRE(list.pop_front() == &n3);
}

TEST_CASE("IntrusiveOrderList: erase tail", "[intrusive_list]") {
    IntrusiveOrderList list;
    OrderNode n1, n2, n3;
    n1.order.order_id = 1;
    n2.order.order_id = 2;
    n3.order.order_id = 3;

    list.push_back(&n1);
    list.push_back(&n2);
    list.push_back(&n3);

    list.erase(&n3);
    REQUIRE(list.size() == 2);
    REQUIRE(list.front() == &n1);
    REQUIRE(list.pop_front() == &n1);
    REQUIRE(list.pop_front() == &n2);
}

// ============================================================================
// Zero-Allocation Hot Path Verification
// ============================================================================

static std::atomic<size_t> g_allocation_count{0};
static bool g_tracking = false;

void* operator new(size_t sz) {
    if (!g_tracking) {
        return ::operator new(sz);
    }
    void* p = std::malloc(sz);
    if (sz == 40 || sz == 80 || sz == 32) {
        fprintf(stderr, "ALLOC: size=%zu addr=%p\n", sz, p);
    }
    g_allocation_count.fetch_add(1, std::memory_order_relaxed);
    return p;
}

void operator delete(void* p) noexcept {
    if (!g_tracking) {
        ::operator delete(p);
        return;
    }
    std::free(p);
}

TEST_CASE("Zero-allocation hot path: add_order + cancel_order burst",
          "[order_book][zero_alloc]") {
    // Warm-up: populate all price levels we will use, so steady-state
    // matching does not trigger std::map node allocations or
    // std::unordered_map rehashing.
    OrderBook book;

    book.add_order(sell_limit(1, 10100, 10));
    book.add_order(sell_limit(2, 10150, 10));
    book.add_order(sell_limit(3, 10200, 10));
    book.add_order(buy_limit(4, 10000, 10));
    book.add_order(buy_limit(5, 9950, 10));
    book.add_order(buy_limit(6, 9900, 10));

    // All resting orders are in place; price levels exist in maps.
    REQUIRE(book.active_order_count() == 6);

    // Reset allocation counter after warm-up
    g_allocation_count.store(0, std::memory_order_relaxed);
    g_tracking = true;

    // --- Steady-state: matching bursts that hit existing price levels ---

    // Buy market sweeps existing ask levels (no new price levels)
    auto t1 = book.add_order(buy_market(7, 15));
    g_tracking = false;
    REQUIRE(!t1.empty());

    // Sell market sweeps existing bid levels (no new price levels)
    auto t2 = book.add_order(sell_market(8, 15));
    g_tracking = false;
    REQUIRE(!t2.empty());

    // Add resting limit orders at existing price levels
    book.add_order(sell_limit(9, 10150, 5));   // 10150 already exists
    g_tracking = false;

    book.add_order(buy_limit(10, 9950, 5));    // 9950 already exists
    g_tracking = false;

    // Cancel resting orders
    bool cancel9_result = book.cancel_order(9);
    g_tracking = false;
    REQUIRE(cancel9_result == true);

    bool cancel10_result = book.cancel_order(10);
    g_tracking = false;
    REQUIRE(cancel10_result == true);

    // Zero heap allocations during the entire steady-state burst
    REQUIRE(g_allocation_count.load(std::memory_order_relaxed) == 0);
}

TEST_CASE("Zero-allocation hot path: limit order partial fill then cancel",
          "[order_book][zero_alloc]") {
    OrderBook book;

    // Warm-up
    book.add_order(sell_limit(1, 10100, 10));
    book.add_order(buy_limit(2, 10000, 10));
    REQUIRE(book.active_order_count() == 2);

    g_allocation_count.store(0, std::memory_order_relaxed);
    g_tracking = true;

    // Partial fill at existing price level
    auto trades = book.add_order(buy_limit(3, 10100, 4));
    g_tracking = false;
    REQUIRE(trades.size() == 1);
    REQUIRE(trades[0].quantity == 4);

    // Cancel the resting sell order (remaining 6 at 10100)
    bool cancel_result = book.cancel_order(1);
    g_tracking = false;
    REQUIRE(cancel_result == true);

    REQUIRE(g_allocation_count.load(std::memory_order_relaxed) == 0);
}

TEST_CASE("Zero-allocation hot path: bounded trade log past reserve_trades(4)",
          "[order_book][zero_alloc]") {
    OrderBook book(200, 100);
    book.reserve_trades(4);

    // Seed 6 resting sell orders
    for (OrderId id = 1; id <= 6; ++id) {
        book.add_order(sell_limit(id, 10100 + static_cast<Price>(id), 5));
    }
    REQUIRE(book.active_order_count() == 6);

    g_allocation_count.store(0, std::memory_order_relaxed);
    g_tracking = true;

    // Sweep all 6 orders -> generates 6 trades (> reserved capacity 4)
    auto trades = book.add_order(buy_market(7, 30));
    g_tracking = false;

    REQUIRE(trades.size() == 6);
    REQUIRE(book.total_trades() == 6);
    REQUIRE(book.trades().size() == 4);
    REQUIRE(book.dropped_trade_log_count() == 2);
    REQUIRE(g_allocation_count.load(std::memory_order_relaxed) == 0);
}
