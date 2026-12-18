#include "nanobook/order_book.hpp"

#include <cassert>
#include <stdexcept>
#include <utility>

namespace nanobook {

OrderBook::OrderBook(size_t lookup_capacity, size_t pool_capacity)
    : bid_levels_(num_levels), ask_levels_(num_levels),
      best_bid_idx_(-1), best_ask_idx_(-1),
      order_lookup_(lookup_capacity), pool_(pool_capacity) {
    if (lookup_capacity < 2 * pool_capacity) {
        throw std::invalid_argument(
            "OrderBook: lookup_capacity must be at least 2 * pool_capacity");
    }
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
        level_orders.reduce_volume(exec_qty);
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
    const bool inserted = order_lookup_.insert(node->order.order_id, node);
    assert(inserted);
    (void)inserted;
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

auto OrderBook::has_sufficient_liquidity(Side side, Price limit_price,
                                         Quantity required_qty) const -> bool {
    uint64_t available = 0;
    if (side == Side::Buy) {
        if (best_ask_idx_ == -1) return false;
        const auto limit_idx = price_to_index(limit_price);
        for (size_t idx = static_cast<size_t>(best_ask_idx_);
             idx <= limit_idx && idx < ask_levels_.size(); ++idx) {
            available += ask_levels_[idx].total_volume();
            if (available >= required_qty) {
                return true;
            }
        }
    } else {
        if (best_bid_idx_ == -1) return false;
        const int limit_idx = static_cast<int>(price_to_index(limit_price));
        for (int idx = best_bid_idx_; idx >= limit_idx && idx >= 0; --idx) {
            available += bid_levels_[static_cast<size_t>(idx)].total_volume();
            if (available >= required_qty) {
                return true;
            }
        }
    }
    return false;
}

auto OrderBook::add_order(Order order) -> std::span<const Trade> {
    if (order.quantity == 0) {
        throw std::runtime_error("add_order: zero quantity is not allowed");
    }
    if (order_lookup_.find(order.order_id) != nullptr) {
        throw std::runtime_error("add_order: duplicate OrderId");
    }
    if (order.type != OrderType::Market &&
        (order.price < min_price || order.price > max_price)) {
        throw std::out_of_range("add_order: price out of range");
    }
    if (order.type == OrderType::Limit && pool_.free_count() == 0) {
        throw std::runtime_error("add_order: memory pool exhausted");
    }

    scratch_trades_.clear();

    if (order.type == OrderType::FOK &&
        !has_sufficient_liquidity(order.side, order.price, order.quantity)) {
        return std::span<const Trade>{};
    }

    order.timestamp = next_timestamp_++;
    Quantity remaining = order.quantity;
    const bool is_market = (order.type == OrderType::Market);

    if (order.side == Side::Buy) {
        while (remaining > 0 && best_ask_idx_ != -1) {
            const auto ask_idx = static_cast<size_t>(best_ask_idx_);
            const Price ask_price = index_to_price(ask_idx);
            if (!is_market && order.price < ask_price) {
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
            if (!is_market && order.price > bid_price) {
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
        ++total_trades_;
        if (trades_.size() < trades_.capacity()) {
            trades_.push_back(trade);
        }
    }

    if (remaining > 0 && order.type == OrderType::Limit) {
        order.quantity = remaining;
        OrderNode* node = pool_.allocate();
        assert(node != nullptr);
        node->order = order;
        node->prev = nullptr;
        node->next = nullptr;
        insert_resting(node);
    }

    return std::span<const Trade>(scratch_trades_);
}

auto OrderBook::modify_order(OrderId order_id, Price new_price,
                             Quantity new_quantity) -> bool {
    OrderNode* node = order_lookup_.find(order_id);
    if (node == nullptr) {
        return false;
    }

    if (new_quantity == 0) {
        return cancel_order(order_id);
    }

    if (new_price < min_price || new_price > max_price) {
        throw std::out_of_range("modify_order: price out of range");
    }

    if (new_price == node->order.price && new_quantity <= node->order.quantity) {
        const Quantity delta = node->order.quantity - new_quantity;
        if (delta > 0) {
            const auto idx = price_to_index(node->order.price);
            auto& levels = (node->order.side == Side::Buy) ? bid_levels_ : ask_levels_;
            levels[idx].reduce_volume(delta);
            node->order.quantity = new_quantity;
        }
        return true;
    }

    const Side side = node->order.side;
    erase_order(node);
    order_lookup_.erase(order_id);
    pool_.deallocate(node);

    add_order(Order{order_id, side, OrderType::Limit, new_price, new_quantity, 0});
    return true;
}

auto OrderBook::get_depth(Side side, std::size_t max_levels,
                          std::vector<LevelInfo>& out_levels) const -> void {
    out_levels.clear();
    if (max_levels == 0) {
        return;
    }

    if (side == Side::Buy) {
        if (best_bid_idx_ == -1) return;
        for (int idx = best_bid_idx_;
             idx >= 0 && out_levels.size() < max_levels; --idx) {
            const auto& level = bid_levels_[static_cast<size_t>(idx)];
            if (!level.empty()) {
                out_levels.push_back(LevelInfo{
                    .price        = index_to_price(static_cast<size_t>(idx)),
                    .total_volume = level.total_volume(),
                    .order_count  = level.size(),
                });
            }
        }
    } else {
        if (best_ask_idx_ == -1) return;
        for (size_t idx = static_cast<size_t>(best_ask_idx_);
             idx < ask_levels_.size() && out_levels.size() < max_levels; ++idx) {
            const auto& level = ask_levels_[idx];
            if (!level.empty()) {
                out_levels.push_back(LevelInfo{
                    .price        = index_to_price(idx),
                    .total_volume = level.total_volume(),
                    .order_count  = level.size(),
                });
            }
        }
    }
}

auto OrderBook::get_depth(Side side, std::size_t max_levels) const
    -> std::vector<LevelInfo> {
    std::vector<LevelInfo> result;
    result.reserve(max_levels);
    get_depth(side, max_levels, result);
    return result;
}

}  // namespace nanobook
