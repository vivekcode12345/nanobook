#define CATCH_CONFIG_MAIN
#include <catch2/catch_all.hpp>

#include "nanobook/order_book.hpp"
#include "nanobook/types.hpp"

#include <optional>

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
