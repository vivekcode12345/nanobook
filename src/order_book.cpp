#include "nanobook/order_book.hpp"

#include <stdexcept>
#include <utility>

namespace nanobook {

OrderBook::OrderBook(size_t lookup_capacity, size_t pool_capacity)
    : bid_levels_(num_levels), ask_levels_(num_levels),
      best_bid_idx_(-1), best_ask_idx_(-1),
      order_lookup_(lookup_capacity), pool_(pool_capacity) {
    trades_.reserve(512);
    scratch_trades_.reserve(64);
}

OrderBook::~OrderBook() = default;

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
    if (best_bid_idx_ == -1) return std::nullopt;
    return index_to_price(static_cast<size_t>(best_bid_idx_));
}

auto OrderBook::best_ask() const -> std::optional<Price> {
    if (best_ask_idx_ == -1) return std::nullopt;
    return index_to_price(static_cast<size_t>(best_ask_idx_));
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
        OrderNode* next = node->next;
        Quantity resting_qty = node->order.quantity;
        Quantity exec_qty = (qty < resting_qty) ? qty : resting_qty;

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
            level_orders.erase(node);
            order_lookup_.erase(node->order.order_id);
            pool_.deallocate(node);
        }
        node = next;
    }
    return qty;
}

auto OrderBook::insert_resting(OrderNode* node) -> void {
    auto idx = price_to_index(node->order.price);
    if (node->order.side == Side::Buy) {
        bid_levels_[idx].push_back(node);
        if (best_bid_idx_ == -1 || static_cast<int>(idx) > best_bid_idx_) {
            best_bid_idx_ = static_cast<int>(idx);
        }
    } else {
        ask_levels_[idx].push_back(node);
        if (best_ask_idx_ == -1 || static_cast<int>(idx) < best_ask_idx_) {
            best_ask_idx_ = static_cast<int>(idx);
        }
    }
    order_lookup_.insert(node->order.order_id, node);
}

auto OrderBook::advance_best_bid(int from_idx) -> void {
    int new_idx = from_idx - 1;
    while (new_idx >= 0 && bid_levels_[static_cast<size_t>(new_idx)].empty()) {
        --new_idx;
    }
    best_bid_idx_ = new_idx;
}

auto OrderBook::advance_best_ask(int from_idx) -> void {
    int new_idx = from_idx + 1;
    const int max_idx = static_cast<int>(ask_levels_.size());
    while (new_idx < max_idx && ask_levels_[static_cast<size_t>(new_idx)].empty()) {
        ++new_idx;
    }
    best_ask_idx_ = (new_idx < max_idx) ? new_idx : -1;
}

auto OrderBook::erase_order(OrderNode* node) -> void {
    auto idx = price_to_index(node->order.price);
    Side side = node->order.side;

    if (side == Side::Buy) {
        bid_levels_[idx].erase(node);
        if (bid_levels_[idx].empty() && static_cast<int>(idx) == best_bid_idx_) {
            advance_best_bid(best_bid_idx_);
        }
    } else {
        ask_levels_[idx].erase(node);
        if (ask_levels_[idx].empty() && static_cast<int>(idx) == best_ask_idx_) {
            advance_best_ask(best_ask_idx_);
        }
    }
}

auto OrderBook::add_order(Order order) -> std::span<const Trade> {
    if (order.quantity == 0) {
        throw std::runtime_error("add_order: zero quantity is not allowed");
    }
    if (order_lookup_.find(order.order_id) != nullptr) {
        throw std::runtime_error("add_order: duplicate OrderId");
    }
    if (order.type == OrderType::Limit &&
        (order.price < min_price || order.price > max_price)) {
        throw std::out_of_range("add_order: price out of range");
    }

    order.timestamp = next_timestamp_++;
    scratch_trades_.clear();

    Quantity remaining = order.quantity;

    if (order.side == Side::Buy) {
        while (remaining > 0 && best_ask_idx_ != -1) {
            const auto ask_idx = static_cast<size_t>(best_ask_idx_);
            const Price ask_price = index_to_price(ask_idx);
            if (order.type == OrderType::Limit && order.price < ask_price) {
                break;
            }

            remaining = execute_at_level(
                Side::Buy, ask_price, order.order_id, order.timestamp,
                remaining, ask_levels_[ask_idx], scratch_trades_);

            if (ask_levels_[ask_idx].empty()) {
                advance_best_ask(best_ask_idx_);
            }
        }
    } else {
        while (remaining > 0 && best_bid_idx_ != -1) {
            const auto bid_idx = static_cast<size_t>(best_bid_idx_);
            const Price bid_price = index_to_price(bid_idx);
            if (order.type == OrderType::Limit && order.price > bid_price) {
                break;
            }

            remaining = execute_at_level(
                Side::Sell, bid_price, order.order_id, order.timestamp,
                remaining, bid_levels_[bid_idx], scratch_trades_);

            if (bid_levels_[bid_idx].empty()) {
                advance_best_bid(best_bid_idx_);
            }
        }
    }

    for (const auto& trade : scratch_trades_) {
        trades_.push_back(trade);
    }

    if (remaining > 0 && order.type == OrderType::Limit) {
        order.quantity = remaining;
        OrderNode* node = pool_.allocate();
        if (node == nullptr) {
            throw std::runtime_error("add_order: memory pool exhausted");
        }
        node->order = order;
        node->prev = nullptr;
        node->next = nullptr;
        insert_resting(node);
    }

    return std::span<const Trade>(scratch_trades_);
}

}  // namespace nanobook
