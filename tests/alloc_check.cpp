#include <atomic>
#include <cstdlib>
#include <cstdio>
#include <new>

#include "nanobook/order_book.hpp"
#include "nanobook/types.hpp"

using namespace nanobook;

static std::atomic<size_t> g_alloc_count{0};
static std::atomic<bool> g_tracking{false};

void* operator new(std::size_t sz) {
    if (g_tracking.load(std::memory_order_relaxed)) {
        g_alloc_count.fetch_add(1, std::memory_order_relaxed);
    }
    void* p = std::malloc(sz);
    if (!p) throw std::bad_alloc();
    return p;
}

void* operator new(std::size_t sz, std::align_val_t al) {
    if (g_tracking.load(std::memory_order_relaxed)) {
        g_alloc_count.fetch_add(1, std::memory_order_relaxed);
    }
    void* p = std::aligned_alloc(static_cast<std::size_t>(al), sz);
    if (!p) throw std::bad_alloc();
    return p;
}

void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete(void* p, std::align_val_t) noexcept { std::free(p); }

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
static auto buy_ioc(OrderId id, Price px, Quantity qty) -> Order {
    return Order{id, Side::Buy, OrderType::IOC, px, qty, 0};
}
static auto sell_ioc(OrderId id, Price px, Quantity qty) -> Order {
    return Order{id, Side::Sell, OrderType::IOC, px, qty, 0};
}
static auto buy_fok(OrderId id, Price px, Quantity qty) -> Order {
    return Order{id, Side::Buy, OrderType::FOK, px, qty, 0};
}
static auto sell_fok(OrderId id, Price px, Quantity qty) -> Order {
    return Order{id, Side::Sell, OrderType::FOK, px, qty, 0};
}

static auto reset_tracking() -> void {
    g_alloc_count.store(0, std::memory_order_relaxed);
    g_tracking.store(true, std::memory_order_release);
}

static auto check_zero_allocs(const char* scenario_name) -> bool {
    g_tracking.store(false, std::memory_order_release);
    size_t count = g_alloc_count.load(std::memory_order_relaxed);
    if (count != 0) {
        std::printf("alloc_check: FAIL '%s' - %zu heap allocations during steady-state\n",
                    scenario_name, count);
        return false;
    }
    std::printf("alloc_check: OK '%s' - 0 heap allocations\n", scenario_name);
    return true;
}

int main() {
    int failures = 0;

    // ========================================================================
    // Negative control: verify the allocation counter actually counts
    // ========================================================================
    {
        g_alloc_count.store(0, std::memory_order_relaxed);
        g_tracking.store(true, std::memory_order_release);
        int* p = new int(42);
        volatile int* vp = p;
        *vp = 42;
        char* q = new (std::align_val_t{64}) char[64];
        volatile char* vq = q;
        *vq = 'x';
        // Observable side effect: volatile reads prevent -O3 elision of allocations
        std::fprintf(stderr, "control probe: %d %c\n", *vp, *vq);
        delete p;
        operator delete(q, std::align_val_t{64});
        g_tracking.store(false, std::memory_order_release);
        size_t control_count = g_alloc_count.load(std::memory_order_relaxed);
        if (control_count < 2) {
            std::printf("alloc_check: CONTROL FAIL - expected >= 2 allocations, got %zu\n",
                        control_count);
            return 1;
        }
        g_alloc_count.store(0, std::memory_order_relaxed);
        std::printf("alloc_check: control OK\n");
    }

    // ========================================================================
    // Scenario (a): limit adds on existing and new price levels, cancels, modifies
    // ========================================================================
    {
        OrderBook book(200'000, 100'000);
        book.reserve_trades(1024);
        // Warm-up (tracking off): seed resting orders on existing price levels
        book.add_order(sell_limit(1, 10100, 10));
        book.add_order(sell_limit(2, 10150, 10));
        book.add_order(buy_limit(3, 10000, 10));
        book.add_order(buy_limit(4, 9950, 10));

        reset_tracking();
        // New price levels
        book.add_order(sell_limit(10, 10300, 5));
        book.add_order(buy_limit(11, 9800, 5));
        // Existing price levels
        book.add_order(sell_limit(12, 10100, 5));
        book.add_order(buy_limit(13, 10000, 5));
        // Cancel
        book.cancel_order(10);
        // Modify qty in-place (same price, lower qty) -> preserves FIFO
        book.modify_order(11, 9800, 3);
        // Modify price (cancel + re-insert at different level)
        book.modify_order(12, 10200, 5);
        if (!check_zero_allocs("scenario_a_limit_adds_cancels_modifies")) ++failures;
    }

    // ========================================================================
    // Scenario (b): market sweeps, FOK, IOC
    // ========================================================================
    {
        OrderBook book(200'000, 100'000);
        book.reserve_trades(1024);
        // Warm-up (tracking off)
        book.add_order(sell_limit(1, 10100, 10));
        book.add_order(sell_limit(2, 10150, 10));
        book.add_order(buy_limit(3, 10000, 10));
        book.add_order(buy_limit(4, 9950, 10));

        reset_tracking();
        // Market buy sweeps ask levels
        (void)book.add_order(buy_market(10, 5));
        // Market sell sweeps bid levels
        (void)book.add_order(sell_market(11, 5));
        // FOK filled completely
        (void)book.add_order(buy_fok(12, 10200, 3));
        // FOK rejected (insufficient liquidity)
        (void)book.add_order(buy_fok(13, 10100, 1000));
        // IOC partial fill
        (void)book.add_order(buy_ioc(14, 10150, 20));
        // IOC with no matching liquidity (price above all bids)
        (void)book.add_order(sell_ioc(15, 10050, 5));
        if (!check_zero_allocs("scenario_b_market_fok_ioc")) ++failures;
    }

    // ========================================================================
    // Scenario (c): more trades than reserve_trades capacity (trade log overflow)
    // ========================================================================
    {
        OrderBook book(200, 100);
        book.reserve_trades(4);
        // Warm-up (tracking off): seed 6 resting sell orders at different prices
        for (OrderId id = 1; id <= 6; ++id) {
            book.add_order(sell_limit(id, 10100 + static_cast<Price>(id), 5));
        }

        reset_tracking();
        // Sweep all 6 -> 6 trades (> reserved capacity 4), log overflow must not allocate
        auto trades = book.add_order(buy_market(7, 30));
        (void)trades;
        if (!check_zero_allocs("scenario_c_trade_log_overflow")) ++failures;
    }

    // ========================================================================
    // Result
    // ========================================================================
    if (failures == 0) {
        std::printf("alloc_check: OK\n");
        return 0;
    }
    std::printf("alloc_check: FAIL (%d scenario(s) had allocations)\n", failures);
    return 1;
}
