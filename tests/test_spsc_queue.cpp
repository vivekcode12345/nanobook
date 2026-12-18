#include <catch2/catch_all.hpp>

#include "nanobook/matching_engine.hpp"
#include "nanobook/spsc_queue.hpp"
#include "nanobook/types.hpp"

#include <cstdint>
#include <thread>
#include <vector>

using namespace nanobook;

// ============================================================================
// SPSCQueue single-threaded unit tests
// ============================================================================

TEST_CASE("SPSCQueue: FIFO ordering, full rejection, empty handling, wrap-around",
          "[spsc_queue]") {
    SPSCQueue<int, 4> q;
    REQUIRE(q.empty());
    REQUIRE(q.size() == 0);
    REQUIRE(q.capacity() == 4);

    int out = -1;
    REQUIRE(q.try_pop(out) == false);

    REQUIRE(q.try_push(10) == true);
    REQUIRE(q.try_push(20) == true);
    REQUIRE(q.try_push(30) == true);
    REQUIRE(q.try_push(40) == true);
    REQUIRE(q.size() == 4);
    REQUIRE(!q.empty());

    // Queue is full
    REQUIRE(q.try_push(50) == false);

    // Pop two and push two more to exercise wrap-around
    REQUIRE(q.try_pop(out) == true);
    REQUIRE(out == 10);
    REQUIRE(q.try_pop(out) == true);
    REQUIRE(out == 20);
    REQUIRE(q.size() == 2);

    REQUIRE(q.try_push(50) == true);
    REQUIRE(q.try_push(60) == true);
    REQUIRE(q.size() == 4);
    REQUIRE(q.try_push(70) == false);

    // Drain remaining in FIFO order
    REQUIRE(q.try_pop(out) == true);
    REQUIRE(out == 30);
    REQUIRE(q.try_pop(out) == true);
    REQUIRE(out == 40);
    REQUIRE(q.try_pop(out) == true);
    REQUIRE(out == 50);
    REQUIRE(q.try_pop(out) == true);
    REQUIRE(out == 60);
    REQUIRE(q.empty());
    REQUIRE(q.try_pop(out) == false);
}

// ============================================================================
// SPSCQueue multi-threaded stress test
// ============================================================================

TEST_CASE("SPSCQueue: multi-threaded 200,000 sequential items with zero drops",
          "[spsc_queue][mt]") {
    constexpr std::size_t kTotalItems = 200'000;
    SPSCQueue<std::uint64_t, 1024> q;

    std::thread producer([&]() {
        for (std::uint64_t i = 0; i < kTotalItems; ++i) {
            while (!q.try_push(i)) {
                std::this_thread::yield();
            }
        }
    });

    std::uint64_t expected = 0;
    std::thread consumer([&]() {
        std::uint64_t val = 0;
        while (expected < kTotalItems) {
            if (q.try_pop(val)) {
                REQUIRE(val == expected);
                ++expected;
            } else {
                std::this_thread::yield();
            }
        }
    });

    producer.join();
    consumer.join();

    REQUIRE(expected == kTotalItems);
    REQUIRE(q.empty());
}

// ============================================================================
// MatchingEngine multi-threaded integration test
// ============================================================================

TEST_CASE("MatchingEngine: multi-threaded Limit, Cancel, Modify, IOC, FOK burst",
          "[matching_engine][mt]") {
    MatchingEngine<4096> engine(200'000, 100'000);
    engine.start();

    auto submit_blocking = [&](const EngineCommand& cmd) {
        while (!engine.submit(cmd)) {
            std::this_thread::yield();
        }
    };

    std::size_t submitted = 0;

    // 1. Seed resting ask and bid levels
    submit_blocking(EngineCommand::add(Order{1, Side::Sell, OrderType::Limit, 10100, 10, 0}));
    submit_blocking(EngineCommand::add(Order{2, Side::Sell, OrderType::Limit, 10150, 10, 0}));
    submit_blocking(EngineCommand::add(Order{3, Side::Sell, OrderType::Limit, 10200, 10, 0}));
    submit_blocking(EngineCommand::add(Order{4, Side::Buy,  OrderType::Limit, 10000, 10, 0}));
    submit_blocking(EngineCommand::add(Order{5, Side::Buy,  OrderType::Limit,  9950, 10, 0}));
    submitted += 5;

    // 2. Cancel order 5, then modify order 4 down to qty 6
    submit_blocking(EngineCommand::cancel(5));
    submit_blocking(EngineCommand::modify(4, 10000, 6));
    submitted += 2;

    // 3. IOC buy at 10100 for qty 15 -> fills 10 from order 1, discards 5
    submit_blocking(EngineCommand::add(Order{6, Side::Buy, OrderType::IOC, 10100, 15, 0}));
    submitted += 1;

    // 4. FOK buy at 10150 for qty 15 -> only 10 available at 10150, rejected
    submit_blocking(EngineCommand::add(Order{7, Side::Buy, OrderType::FOK, 10150, 15, 0}));
    submitted += 1;

    // 5. FOK buy at 10200 for qty 15 -> fills 10 @ 10150 (order 2) + 5 @ 10200 (order 3)
    submit_blocking(EngineCommand::add(Order{8, Side::Buy, OrderType::FOK, 10200, 15, 0}));
    submitted += 1;

    // Graceful shutdown drains all pending commands before joining
    engine.stop();

    REQUIRE(engine.processed_count() == submitted);
    // Trades: 1 from IOC (order 1), 2 from FOK (orders 2 & 3) = 3 trades
    REQUIRE(engine.trade_count() == 3);

    const auto& book = engine.book();
    REQUIRE(book.active_order_count() == 2);  // order 4 (bid 10000, qty 6) & order 3 (ask 10200, qty 5)
    REQUIRE(book.best_bid() == 10000);
    REQUIRE(book.best_ask() == 10200);

    const auto bids = book.get_depth(Side::Buy, 5);
    REQUIRE(bids.size() == 1);
    REQUIRE(bids[0].price == 10000);
    REQUIRE(bids[0].total_volume == 6);

    const auto asks = book.get_depth(Side::Sell, 5);
    REQUIRE(asks.size() == 1);
    REQUIRE(asks[0].price == 10200);
    REQUIRE(asks[0].total_volume == 5);
}

TEST_CASE("MatchingEngine: survives invalid commands and tracks rejected_count",
          "[matching_engine][mt]") {
    MatchingEngine<256> engine(200, 100);
    engine.start();

    auto submit_blocking = [&](const EngineCommand& cmd) {
        while (!engine.submit(cmd)) {
            std::this_thread::yield();
        }
    };

    // Valid Add
    submit_blocking(EngineCommand::add(Order{1, Side::Buy, OrderType::Limit, 10000, 10, 0}));
    // Duplicate OrderId -> throws std::runtime_error inside worker
    submit_blocking(EngineCommand::add(Order{1, Side::Buy, OrderType::Limit, 10050, 5, 0}));
    // Zero quantity -> throws std::runtime_error inside worker
    submit_blocking(EngineCommand::add(Order{2, Side::Sell, OrderType::Limit, 10100, 0, 0}));
    // Another valid Add -> proves engine survived and continues processing
    submit_blocking(EngineCommand::add(Order{3, Side::Sell, OrderType::Limit, 10100, 5, 0}));

    engine.stop();

    REQUIRE(engine.rejected_count() == 2);
    REQUIRE(engine.processed_count() == 2);
    REQUIRE(engine.book().active_order_count() == 2);
}
