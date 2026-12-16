#include "nanobook/order_book.hpp"

#include <optional>
#include <stdexcept>
#include <utility>

namespace nanobook {

auto OrderBook::add_order(Order order) -> std::vector<Trade> {
    // Reject zero quantity
    if (order.quantity == 0) {
        throw std::runtime_error("add_order: zero quantity is not allowed");
    }

    // Reject duplicate order IDs
    if (order_locations_.find(order.order_id) != order_locations_.end()) {
        throw std::runtime_error("add_order: duplicate OrderId");
    }

    order.timestamp = next_timestamp_++;

    std::vector<Trade> trades;
    trades.reserve(4);

    if (order.type == OrderType::Market) {
        // Market order: sweep through the opposite side until filled or exhausted
        if (order.side == Side::Buy) {
            // Buying: sweep asks from best (lowest) up
            auto it = asks_.begin();
            while (it != asks_.end() && order.quantity > 0) {
                Price level_price = it->first;
                auto& level_orders = it->second;
                order.quantity = execute_at_level(Side::Buy, level_price,
                                                  order.quantity, order.order_id,
                                                  order.timestamp, level_orders, trades);
                if (level_orders.empty()) {
                    it = asks_.erase(it);
                } else {
                    ++it;
                }
            }
        } else {  // Side::Sell
            // Selling: sweep bids from best (highest) down
            auto it = bids_.begin();
            while (it != bids_.end() && order.quantity > 0) {
                Price level_price = it->first;
                auto& level_orders = it->second;
                order.quantity = execute_at_level(Side::Sell, level_price,
                                                  order.quantity, order.order_id,
                                                  order.timestamp, level_orders, trades);
                if (level_orders.empty()) {
                    it = bids_.erase(it);
                } else {
                    ++it;
                }
            }
        }
    } else {  // OrderType::Limit
        if (order.side == Side::Buy) {
            // Buy limit: can execute against asks at or below our price
            auto it = asks_.begin();
            while (it != asks_.end() && it->first <= order.price && order.quantity > 0) {
                Price level_price = it->first;
                auto& level_orders = it->second;
                order.quantity = execute_at_level(Side::Buy, level_price,
                                                  order.quantity, order.order_id,
                                                  order.timestamp, level_orders, trades);
                if (level_orders.empty()) {
                    it = asks_.erase(it);
                } else {
                    ++it;
                }
            }
            // Rest any unfilled quantity as a limit order
            if (order.quantity > 0) {
                insert_resting(order);
            }
        } else {  // Side::Sell
            // Sell limit: can execute against bids at or above our price
            auto it = bids_.begin();
            while (it != bids_.end() && it->first >= order.price && order.quantity > 0) {
                Price level_price = it->first;
                auto& level_orders = it->second;
                order.quantity = execute_at_level(Side::Sell, level_price,
                                                  order.quantity, order.order_id,
                                                  order.timestamp, level_orders, trades);
                if (level_orders.empty()) {
                    it = bids_.erase(it);
                } else {
                    ++it;
                }
            }
            // Rest any unfilled quantity as a limit order
            if (order.quantity > 0) {
                insert_resting(order);
            }
        }
    }

    trades_.insert(trades_.end(), trades.begin(), trades.end());
    return trades;
}
auto OrderBook::execute_at_level(Side /*taker_side*/, Price price,
                                  Quantity taker_qty, OrderId taker_order_id,
                                  Timestamp taker_ts,
                                  std::list<Order>& level_orders,
                                  std::vector<Trade>& out_trades) -> Quantity {
    auto qty = taker_qty;
    auto lit = level_orders.begin();
    while (lit != level_orders.end() && qty > 0) {
        Quantity resting_qty = lit->quantity;
        Quantity exec_qty = (qty < resting_qty) ? qty : resting_qty;

        // Trade at the maker's (resting) price
        out_trades.push_back(Trade{
            .maker_order_id   = lit->order_id,
            .taker_order_id   = taker_order_id,
            .price            = price,
            .quantity         = exec_qty,
            .timestamp        = taker_ts,
        });

        lit->quantity -= exec_qty;
        qty -= exec_qty;

        if (lit->quantity == 0) {
            // Fully filled resting order: erase from book and location map
            order_locations_.erase(lit->order_id);
            lit = level_orders.erase(lit);
        } else {
            ++lit;
        }
    }
    return qty;
}

void OrderBook::insert_resting(Order order) {
    if (order.side == Side::Buy) {
        auto& level = bids_[order.price];
        level.push_back(order);
        order_locations_.emplace(order.order_id,
                                 OrderLocation{order.price, std::prev(level.end())});
    } else {
        auto& level = asks_[order.price];
        level.push_back(order);
        order_locations_.emplace(order.order_id,
                                 OrderLocation{order.price, std::prev(level.end())});
    }
}

void OrderBook::erase_order(const OrderLocation& loc) {
    // Determine which side the order is on by checking both maps
    auto bid_it = bids_.find(loc.price);
    if (bid_it != bids_.end()) {
        bid_it->second.erase(loc.it);
        if (bid_it->second.empty()) {
            bids_.erase(bid_it);
        }
        return;
    }
    auto ask_it = asks_.find(loc.price);
    if (ask_it != asks_.end()) {
        ask_it->second.erase(loc.it);
        if (ask_it->second.empty()) {
            asks_.erase(ask_it);
        }
    }
}

auto OrderBook::cancel_order(OrderId order_id) -> bool {
    auto loc_it = order_locations_.find(order_id);
    if (loc_it == order_locations_.end()) {
        return false;
    }
    erase_order(loc_it->second);
    order_locations_.erase(loc_it);
    return true;
}

auto OrderBook::best_bid() const -> std::optional<Price> {
    if (bids_.empty()) return std::nullopt;
    return bids_.begin()->first;
}

auto OrderBook::best_ask() const -> std::optional<Price> {
    if (asks_.empty()) return std::nullopt;
    return asks_.begin()->first;
}

auto OrderBook::active_order_count() const -> size_t {
    return order_locations_.size();
}

}  // namespace nanobook