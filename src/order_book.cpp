#include "nanobook/order_book.hpp"

#include <stdexcept>
#include <utility>

namespace nanobook {

OrderBook::OrderBook(size_t lookup_capacity, size_t pool_capacity)
    : order_lookup_(lookup_capacity), pool_(pool_capacity) {
    trades_.reserve(512);
    scratch_trades_.reserve(64);
}

OrderBook::~OrderBook() = default;

auto OrderBook::add_order(Order order) -> std::vector<Trade> {
    // Reject zero quantity
    if (order.quantity == 0) {
        throw std::runtime_error("add_order: zero quantity is not allowed");
    }

    // Reject duplicate order IDs
    if (order_lookup_.find(order.order_id) != nullptr) {
        throw std::runtime_error("add_order: duplicate OrderId");
    }

    order.timestamp = next_timestamp_++;

    // Allocate a node from the pool (zero-allocation hot path)
    OrderNode* node = pool_.allocate();
    if (!node) {
        throw std::runtime_error("add_order: memory pool exhausted");
    }
    node->order = order;

    // Use pre-reserved scratch buffer (no per-call allocation)
    scratch_trades_.clear();

    if (order.type == OrderType::Market) {
        if (order.side == Side::Buy) {
            // Buying: sweep asks from best (lowest) up
            auto it = asks_.begin();
            while (it != asks_.end() && order.quantity > 0) {
                Price level_price = it->first;
                IntrusiveOrderList& level = it->second;
                order.quantity = execute_at_level(Side::Buy, level_price,
                                                  order.order_id, order.timestamp,
                                                  order.quantity, level, scratch_trades_);
                if (level.empty()) {
                    it = asks_.erase(it);
                } else {
                    ++it;
                }
            }
            // Market orders do NOT rest; unfilled quantity is dropped
            pool_.deallocate(node);
        } else {  // Side::Sell
            // Selling: sweep bids from best (highest) down
            auto it = bids_.begin();
            while (it != bids_.end() && order.quantity > 0) {
                Price level_price = it->first;
                IntrusiveOrderList& level = it->second;
                order.quantity = execute_at_level(Side::Sell, level_price,
                                                  order.order_id, order.timestamp,
                                                  order.quantity, level, scratch_trades_);
                if (level.empty()) {
                    it = bids_.erase(it);
                } else {
                    ++it;
                }
            }
            pool_.deallocate(node);
        }
    } else {  // OrderType::Limit
        if (order.side == Side::Buy) {
            // Buy limit: can execute against asks at or below our price
            auto it = asks_.begin();
            while (it != asks_.end() && it->first <= order.price && order.quantity > 0) {
                Price level_price = it->first;
                IntrusiveOrderList& level = it->second;
                order.quantity = execute_at_level(Side::Buy, level_price,
                                                  order.order_id, order.timestamp,
                                                  order.quantity, level, scratch_trades_);
                if (level.empty()) {
                    it = asks_.erase(it);
                } else {
                    ++it;
                }
            }
            // Rest any unfilled quantity as a limit order
            if (order.quantity > 0) {
                node->order.quantity = order.quantity;
                insert_resting(node);
            } else {
                pool_.deallocate(node);
            }
        } else {  // Side::Sell
            // Sell limit: can execute against bids at or above our price
            auto it = bids_.begin();
            while (it != bids_.end() && it->first >= order.price && order.quantity > 0) {
                Price level_price = it->first;
                IntrusiveOrderList& level = it->second;
                order.quantity = execute_at_level(Side::Sell, level_price,
                                                  order.order_id, order.timestamp,
                                                  order.quantity, level, scratch_trades_);
                if (level.empty()) {
                    it = bids_.erase(it);
                } else {
                    ++it;
                }
            }
            // Rest any unfilled quantity as a limit order
            if (order.quantity > 0) {
                node->order.quantity = order.quantity;
                insert_resting(node);
            } else {
                pool_.deallocate(node);
            }
        }
    }

    trades_.insert(trades_.end(), scratch_trades_.begin(), scratch_trades_.end());

    // Move scratch contents out to return (no allocation via swap)
    std::vector<Trade> result;
    result.swap(scratch_trades_);
    return result;
}

auto OrderBook::cancel_order(OrderId order_id) -> bool {
    OrderNode* node = order_lookup_.find(order_id);
    if (node == nullptr) {
        return false;
    }

    erase_order(node);
    order_lookup_.erase(order_id);
    pool_.deallocate(node);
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
    return order_lookup_.size();
}

auto OrderBook::execute_at_level(Side /*taker_side*/, Price price,
                                  OrderId taker_order_id, Timestamp taker_ts,
                                  Quantity taker_qty,
                                  IntrusiveOrderList& level_orders,
                                  std::vector<Trade>& out_trades) -> Quantity {
    auto qty = taker_qty;
    OrderNode* node = level_orders.front();
    while (node && qty > 0) {
        OrderNode* next = node->next;  // save next before we potentially unlink
        Quantity resting_qty = node->order.quantity;
        Quantity exec_qty = (qty < resting_qty) ? qty : resting_qty;

        // Trade at the maker's (resting) price
        out_trades.push_back(Trade{
            .maker_order_id   = node->order.order_id,
            .taker_order_id   = taker_order_id,
            .price            = price,
            .quantity         = exec_qty,
            .timestamp        = taker_ts,
        });

        node->order.quantity -= exec_qty;
        qty -= exec_qty;

        if (node->order.quantity == 0) {
            // Fully filled resting order: unlink and return to pool
            level_orders.erase(node);
            order_lookup_.erase(node->order.order_id);
            pool_.deallocate(node);
        }
        node = next;
    }
    return qty;
}

auto OrderBook::insert_resting(OrderNode* node) -> void {
    if (node->order.side == Side::Buy) {
        bids_[node->order.price].push_back(node);
    } else {
        asks_[node->order.price].push_back(node);
    }
    order_lookup_.insert(node->order.order_id, node);
}

auto OrderBook::erase_order(OrderNode* node) -> void {
    Price price = node->order.price;
    Side side = node->order.side;

    if (side == Side::Buy) {
        auto map_it = bids_.find(price);
        if (map_it != bids_.end()) {
            map_it->second.erase(node);
            if (map_it->second.empty()) {
                bids_.erase(map_it);
            }
        }
    } else {
        auto map_it = asks_.find(price);
        if (map_it != asks_.end()) {
            map_it->second.erase(node);
            if (map_it->second.empty()) {
                asks_.erase(map_it);
            }
        }
    }
}

}  // namespace nanobook
