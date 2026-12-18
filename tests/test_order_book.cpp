#include <catch2/catch_all.hpp>

#include "nanobook/order_book.hpp"
#include "nanobook/types.hpp"

#include <optional>
#include <random>
#include <vector>

using namespace nanobook;

auto buy_limit(OrderId id, Price px, Quantity qty) -> Order {
    return Order{id, Side::Buy, OrderType::Limit, px, qty, 0};
}
auto sell_limit(OrderId id, Price px, Quantity qty) -> Order {
    return Order{id, Side::Sell, OrderType::Limit, px, qty, 0};
}
auto buy_market(OrderId id, Quantity qty) -> Order {
    return Order{id, Side::Buy, OrderType::Market, 0, qty, 0};
}
auto sell_market(OrderId id, Quantity qty) -> Order {
    return Order{id, Side::Sell, OrderType::Market, 0, qty, 0};
}
auto buy_ioc(OrderId id, Price px, Quantity qty) -> Order {
    return Order{id, Side::Buy, OrderType::IOC, px, qty, 0};
}
auto sell_ioc(OrderId id, Price px, Quantity qty) -> Order {
    return Order{id, Side::Sell, OrderType::IOC, px, qty, 0};
}
auto buy_fok(OrderId id, Price px, Quantity qty) -> Order {
    return Order{id, Side::Buy, OrderType::FOK, px, qty, 0};
}
auto sell_fok(OrderId id, Price px, Quantity qty) -> Order {
    return Order{id, Side::Sell, OrderType::FOK, px, qty, 0};
}

// ---- Resting limit orders & L1 top-of-book updates ------------------------

TEST_CASE("Resting limit orders update L1 top-of-book", "[order_book]") {
    OrderBook book;
    REQUIRE(book.best_bid() == std::nullopt);
    REQUIRE(book.best_ask() == std::nullopt);
    REQUIRE(book.active_order_count() == 0);

    book.add_order(buy_limit(1, 10000, 10));
    REQUIRE(book.best_bid() == 10000);
    REQUIRE(book.best_ask() == std::nullopt);
    REQUIRE(book.active_order_count() == 1);

    book.add_order(buy_limit(2, 10050, 5));
    REQUIRE(book.best_bid() == 10050);
    REQUIRE(book.active_order_count() == 2);

    book.add_order(sell_limit(3, 10100, 8));
    REQUIRE(book.best_ask() == 10100);
    REQUIRE(book.active_order_count() == 3);

    book.add_order(sell_limit(4, 10075, 12));
    REQUIRE(book.best_ask() == 10075);
    REQUIRE(book.active_order_count() == 4);
}

// ---- FIFO price-time priority matching with partial fills ------------------

TEST_CASE("FIFO same-price level matches in entry order", "[order_book]") {
    OrderBook book;
    book.add_order(sell_limit(1, 10100, 5));
    book.add_order(sell_limit(2, 10100, 7));

    auto trades = book.add_order(buy_market(3, 6));
    REQUIRE(trades.size() == 2);
    REQUIRE(trades[0].maker_order_id == 1);
    REQUIRE(trades[0].taker_order_id == 3);
    REQUIRE(trades[0].price == 10100);
    REQUIRE(trades[0].quantity == 5);
    REQUIRE(trades[1].maker_order_id == 2);
    REQUIRE(trades[1].quantity == 1);
    REQUIRE(book.best_ask() == 10100);
    REQUIRE(book.active_order_count() == 1);
}

TEST_CASE("Limit order partial fill: unfilled quantity rests", "[order_book]") {
    OrderBook book;
    book.add_order(sell_limit(1, 10100, 10));

    auto trades = book.add_order(buy_limit(2, 10100, 4));
    REQUIRE(trades.size() == 1);
    REQUIRE(trades[0].quantity == 4);
    REQUIRE(trades[0].price == 10100);
    REQUIRE(book.best_ask() == 10100);
    REQUIRE(book.active_order_count() == 1);

    book.add_order(buy_limit(3, 10000, 10));
    REQUIRE(book.best_bid() == 10000);
    REQUIRE(book.active_order_count() == 2);
}

TEST_CASE("Limit order crosses spread: executes at maker price", "[order_book]") {
    OrderBook book;
    book.add_order(sell_limit(1, 10100, 10));

    auto trades = book.add_order(buy_limit(2, 10200, 5));
    REQUIRE(trades.size() == 1);
    REQUIRE(trades[0].price == 10100);
    REQUIRE(trades[0].quantity == 5);
    REQUIRE(book.active_order_count() == 1);
    REQUIRE(book.best_ask() == 10100);
    REQUIRE(book.best_bid() == std::nullopt);
}

// ---- Order cancellation & empty price-level cleanup ------------------------

TEST_CASE("Cancel order removes it and cleans up empty price levels",
          "[order_book]") {
    OrderBook book;
    book.add_order(buy_limit(1, 10000, 10));
    book.add_order(buy_limit(2, 10050, 5));
    REQUIRE(book.active_order_count() == 2);
    REQUIRE(book.best_bid() == 10050);

    REQUIRE(book.cancel_order(2) == true);
    REQUIRE(book.active_order_count() == 1);
    REQUIRE(book.best_bid() == 10000);

    REQUIRE(book.cancel_order(1) == true);
    REQUIRE(book.active_order_count() == 0);
    REQUIRE(book.best_bid() == std::nullopt);
    REQUIRE(book.best_ask() == std::nullopt);
}

TEST_CASE("Cancel non-existent order returns false", "[order_book]") {
    OrderBook book;
    REQUIRE(book.cancel_order(999) == false);
    REQUIRE(book.active_order_count() == 0);
}

TEST_CASE("Re-add same OrderId after cancel succeeds", "[order_book]") {
    OrderBook book;
    book.add_order(buy_limit(1, 10000, 10));
    REQUIRE(book.cancel_order(1) == true);
    book.add_order(buy_limit(1, 10000, 10));
    REQUIRE(book.active_order_count() == 1);
    REQUIRE(book.best_bid() == 10000);
}

// ---- Market order multi-level sweeps --------------------------------------

TEST_CASE("Market buy sweeps multiple ask levels without resting",
          "[order_book]") {
    OrderBook book;
    book.add_order(sell_limit(1, 10100, 3));
    book.add_order(sell_limit(2, 10150, 4));
    book.add_order(sell_limit(3, 10200, 5));

    auto trades = book.add_order(buy_market(4, 9));
    REQUIRE(trades.size() == 3);
    REQUIRE(trades[0].price == 10100);
    REQUIRE(trades[0].quantity == 3);
    REQUIRE(trades[0].maker_order_id == 1);
    REQUIRE(trades[1].price == 10150);
    REQUIRE(trades[1].quantity == 4);
    REQUIRE(trades[1].maker_order_id == 2);
    REQUIRE(trades[2].price == 10200);
    REQUIRE(trades[2].quantity == 2);
    REQUIRE(trades[2].maker_order_id == 3);
    REQUIRE(book.best_ask() == 10200);
    REQUIRE(book.active_order_count() == 1);
}

TEST_CASE("Market sell sweeps multiple bid levels", "[order_book]") {
    OrderBook book;
    book.add_order(buy_limit(1, 10000, 3));
    book.add_order(buy_limit(2, 9950, 4));
    book.add_order(buy_limit(3, 9900, 5));

    auto trades = book.add_order(sell_market(4, 9));
    REQUIRE(trades.size() == 3);
    REQUIRE(trades[0].price == 10000);
    REQUIRE(trades[0].quantity == 3);
    REQUIRE(trades[1].price == 9950);
    REQUIRE(trades[1].quantity == 4);
    REQUIRE(trades[2].price == 9900);
    REQUIRE(trades[2].quantity == 2);
    REQUIRE(book.best_bid() == 9900);
    REQUIRE(book.active_order_count() == 1);
}

TEST_CASE("Market order larger than liquidity does not rest", "[order_book]") {
    OrderBook book;
    book.add_order(sell_limit(1, 10100, 5));
    auto trades = book.add_order(buy_market(2, 100));
    REQUIRE(trades.size() == 1);
    REQUIRE(trades[0].quantity == 5);
    REQUIRE(book.active_order_count() == 0);
    REQUIRE(book.best_ask() == std::nullopt);
}

// ---- Duplicate / zero-qty edge cases --------------------------------------

TEST_CASE("Zero quantity order is rejected", "[order_book]") {
    OrderBook book;
    REQUIRE_THROWS_AS(book.add_order(buy_limit(1, 10000, 0)), std::runtime_error);
    REQUIRE_THROWS_AS(book.add_order(sell_limit(2, 10100, 0)), std::runtime_error);
    REQUIRE(book.active_order_count() == 0);
}

TEST_CASE("Duplicate OrderId is rejected", "[order_book]") {
    OrderBook book;
    book.add_order(buy_limit(1, 10000, 10));
    REQUIRE_THROWS_AS(book.add_order(buy_limit(1, 10050, 5)), std::runtime_error);
    REQUIRE(book.active_order_count() == 1);
    REQUIRE(book.best_bid() == 10000);
}

TEST_CASE("Empty book top-of-book returns nullopt", "[order_book]") {
    OrderBook book;
    REQUIRE(book.best_bid() == std::nullopt);
    REQUIRE(book.best_ask() == std::nullopt);
    REQUIRE(book.active_order_count() == 0);
}

// ---- IOC (Immediate-or-Cancel) ---------------------------------------------

TEST_CASE("IOC partial fill discards unfilled remainder", "[order_book][ioc]") {
    OrderBook book;
    book.add_order(sell_limit(1, 10100, 5));
    book.add_order(sell_limit(2, 10200, 10));

    // Buy IOC at 10150 for qty 12: fills 5 at 10100, cannot fill 10200, discards 7
    auto trades = book.add_order(buy_ioc(3, 10150, 12));
    REQUIRE(trades.size() == 1);
    REQUIRE(trades[0].maker_order_id == 1);
    REQUIRE(trades[0].price == 10100);
    REQUIRE(trades[0].quantity == 5);
    REQUIRE(book.best_bid() == std::nullopt);
    REQUIRE(book.best_ask() == 10200);
    REQUIRE(book.active_order_count() == 1);
}

TEST_CASE("IOC with no matching liquidity executes zero trades and does not rest",
          "[order_book][ioc]") {
    OrderBook book;
    book.add_order(buy_limit(1, 10000, 10));

    auto trades = book.add_order(sell_ioc(2, 10050, 5));
    REQUIRE(trades.empty());
    REQUIRE(book.best_ask() == std::nullopt);
    REQUIRE(book.best_bid() == 10000);
    REQUIRE(book.active_order_count() == 1);
}

// ---- FOK (Fill-or-Kill) ----------------------------------------------------

TEST_CASE("FOK executes completely across multiple price levels",
          "[order_book][fok]") {
    OrderBook book;
    book.add_order(sell_limit(1, 10100, 4));
    book.add_order(sell_limit(2, 10150, 6));
    book.add_order(sell_limit(3, 10200, 5));

    auto trades = book.add_order(buy_fok(4, 10150, 10));
    REQUIRE(trades.size() == 2);
    REQUIRE(trades[0].maker_order_id == 1);
    REQUIRE(trades[0].price == 10100);
    REQUIRE(trades[0].quantity == 4);
    REQUIRE(trades[1].maker_order_id == 2);
    REQUIRE(trades[1].price == 10150);
    REQUIRE(trades[1].quantity == 6);
    REQUIRE(book.best_ask() == 10200);
    REQUIRE(book.active_order_count() == 1);
}

TEST_CASE("FOK rejects completely when liquidity is insufficient",
          "[order_book][fok]") {
    OrderBook book;
    book.add_order(sell_limit(1, 10100, 4));
    book.add_order(sell_limit(2, 10150, 5));
    book.add_order(sell_limit(3, 10200, 10));

    // Only 9 available <= 10150, but FOK needs 10
    auto trades = book.add_order(buy_fok(4, 10150, 10));
    REQUIRE(trades.empty());
    REQUIRE(book.active_order_count() == 3);
    REQUIRE(book.best_ask() == 10100);
    auto depth = book.get_depth(Side::Sell, 5);
    REQUIRE(depth.size() == 3);
    REQUIRE(depth[0].total_volume == 4);
    REQUIRE(depth[1].total_volume == 5);
    REQUIRE(depth[2].total_volume == 10);
}

// ---- modify_order ----------------------------------------------------------

TEST_CASE("modify_order in-place quantity reduction preserves FIFO priority",
          "[order_book][modify]") {
    OrderBook book;
    book.add_order(buy_limit(1, 10000, 10));
    book.add_order(buy_limit(2, 10000, 10));

    // Reduce order 1 from 10 to 4 at same price -> keeps FIFO head position
    REQUIRE(book.modify_order(1, 10000, 4) == true);

    auto depth = book.get_depth(Side::Buy, 5);
    REQUIRE(depth.size() == 1);
    REQUIRE(depth[0].total_volume == 14);
    REQUIRE(depth[0].order_count == 2);

    // Incoming sell for 6 should hit order 1 (4) first, then order 2 (2)
    auto trades = book.add_order(sell_market(3, 6));
    REQUIRE(trades.size() == 2);
    REQUIRE(trades[0].maker_order_id == 1);
    REQUIRE(trades[0].quantity == 4);
    REQUIRE(trades[1].maker_order_id == 2);
    REQUIRE(trades[1].quantity == 2);
}

TEST_CASE("modify_order quantity increase resets FIFO priority",
          "[order_book][modify]") {
    OrderBook book;
    book.add_order(buy_limit(1, 10000, 5));
    book.add_order(buy_limit(2, 10000, 5));

    // Increase order 1 from 5 to 8 -> loses FIFO priority (moves behind order 2)
    REQUIRE(book.modify_order(1, 10000, 8) == true);

    auto trades = book.add_order(sell_market(3, 6));
    REQUIRE(trades.size() == 2);
    REQUIRE(trades[0].maker_order_id == 2);
    REQUIRE(trades[0].quantity == 5);
    REQUIRE(trades[1].maker_order_id == 1);
    REQUIRE(trades[1].quantity == 1);
}

TEST_CASE("modify_order price change updates level and resets FIFO priority",
          "[order_book][modify]") {
    OrderBook book;
    book.add_order(buy_limit(1, 10000, 5));
    book.add_order(buy_limit(2, 10050, 5));

    // Move order 1 to 10050 -> moves behind order 2 at 10050
    REQUIRE(book.modify_order(1, 10050, 5) == true);
    REQUIRE(book.best_bid() == 10050);

    auto depth = book.get_depth(Side::Buy, 5);
    REQUIRE(depth.size() == 1);
    REQUIRE(depth[0].price == 10050);
    REQUIRE(depth[0].total_volume == 10);
    REQUIRE(depth[0].order_count == 2);

    auto trades = book.add_order(sell_market(3, 5));
    REQUIRE(trades.size() == 1);
    REQUIRE(trades[0].maker_order_id == 2);
}

TEST_CASE("modify_order with zero quantity cancels and missing id returns false",
          "[order_book][modify]") {
    OrderBook book;
    REQUIRE(book.modify_order(999, 10000, 5) == false);

    book.add_order(buy_limit(1, 10000, 10));
    REQUIRE(book.modify_order(1, 10000, 0) == true);
    REQUIRE(book.active_order_count() == 0);
    REQUIRE(book.best_bid() == std::nullopt);
}

// ---- L2 Market Depth -------------------------------------------------------

TEST_CASE("get_depth returns sorted L2 snapshots for Bid and Ask sides",
          "[order_book][depth]") {
    OrderBook book;
    book.add_order(buy_limit(1, 10000, 10));
    book.add_order(buy_limit(2, 10000, 5));
    book.add_order(buy_limit(3, 10050, 8));
    book.add_order(buy_limit(4, 9950, 12));

    book.add_order(sell_limit(5, 10100, 7));
    book.add_order(sell_limit(6, 10150, 3));
    book.add_order(sell_limit(7, 10150, 6));
    book.add_order(sell_limit(8, 10200, 20));

    auto bids = book.get_depth(Side::Buy, 2);
    REQUIRE(bids.size() == 2);
    REQUIRE(bids[0].price == 10050);
    REQUIRE(bids[0].total_volume == 8);
    REQUIRE(bids[0].order_count == 1);
    REQUIRE(bids[1].price == 10000);
    REQUIRE(bids[1].total_volume == 15);
    REQUIRE(bids[1].order_count == 2);

    auto asks = book.get_depth(Side::Sell, 5);
    REQUIRE(asks.size() == 3);
    REQUIRE(asks[0].price == 10100);
    REQUIRE(asks[0].total_volume == 7);
    REQUIRE(asks[0].order_count == 1);
    REQUIRE(asks[1].price == 10150);
    REQUIRE(asks[1].total_volume == 9);
    REQUIRE(asks[1].order_count == 2);
    REQUIRE(asks[2].price == 10200);
    REQUIRE(asks[2].total_volume == 20);
    REQUIRE(asks[2].order_count == 1);
}

TEST_CASE("DenseOrderLookup backward-shift erase preserves probe chains over 100k cycles",
          "[order_book][lookup]") {
    OrderBook book(64, 32);
    constexpr std::size_t kLiveCount = 28;
    constexpr std::size_t kCycles = 100'000;

    std::vector<OrderId> live_ids;
    live_ids.reserve(kLiveCount);
    OrderId next_id = 1;

    for (std::size_t i = 0; i < kLiveCount; ++i) {
        const OrderId id = next_id++;
        book.add_order(buy_limit(id, 10000 + static_cast<Price>(i), 10));
        live_ids.push_back(id);
    }
    REQUIRE(book.active_order_count() == kLiveCount);

    std::mt19937_64 rng(42);
    std::uniform_int_distribution<std::size_t> idx_dist(0, kLiveCount - 1);

    for (std::size_t c = 0; c < kCycles; ++c) {
        const std::size_t idx = idx_dist(rng);
        REQUIRE(book.cancel_order(live_ids[idx]) == true);
        REQUIRE(book.active_order_count() == kLiveCount - 1);

        const OrderId new_id = next_id++;
        book.add_order(buy_limit(new_id, 10000 + static_cast<Price>(new_id % kLiveCount), 10));
        live_ids[idx] = new_id;
        REQUIRE(book.active_order_count() == kLiveCount);
    }
}

TEST_CASE("OrderBook constructor rejects lookup_capacity < 2 * pool_capacity",
          "[order_book][capacity]") {
    REQUIRE_THROWS_AS(OrderBook(199, 100), std::invalid_argument);
    REQUIRE_THROWS_AS(OrderBook(64, 1000), std::invalid_argument);
    REQUIRE_NOTHROW(OrderBook(200, 100));
}

TEST_CASE("OrderBook pool exhaustion throws before mutation and recovers on cancel",
          "[order_book][capacity]") {
    OrderBook book(200, 100);

    for (OrderId id = 1; id <= 100; ++id) {
        book.add_order(buy_limit(id, 10000 + static_cast<Price>(id), 10));
    }
    REQUIRE(book.active_order_count() == 100);
    const auto trades_before = book.total_trades();

    // Even a crossing Limit order must throw before mutating the book
    REQUIRE_THROWS_AS(book.add_order(sell_limit(101, 10000, 5)), std::runtime_error);
    REQUIRE(book.active_order_count() == 100);
    REQUIRE(book.total_trades() == trades_before);

    // Cancelling one frees a slot so adding a new Limit order succeeds
    REQUIRE(book.cancel_order(1) == true);
    REQUIRE(book.active_order_count() == 99);
    REQUIRE_NOTHROW(book.add_order(buy_limit(101, 10001, 10)));
    REQUIRE(book.active_order_count() == 100);
}
