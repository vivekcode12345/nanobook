#ifndef NANOBOOK_INTRUSIVE_LIST_HPP
#define NANOBOOK_INTRUSIVE_LIST_HPP

#include <cstddef>

#include "types.hpp"

namespace nanobook {

/// Doubly-linked list node that embeds an Order plus intrusive prev/next links.
struct OrderNode {
    Order order{}; alignas(64) OrderNode* prev = nullptr; alignas(64) OrderNode* next = nullptr; int64_t total_volume{0};
};

/// Zero-allocation intrusive doubly-linked list of OrderNodes.
///
/// The list does not own its nodes; nodes are allocated externally (via
/// MemoryPool) and linked/unlinked here. All operations are O(1).
class IntrusiveOrderList {
public:
    IntrusiveOrderList() = default;

    /// Appends @p node to the tail of the list. O(1).
    auto push_back(OrderNode* node) -> void {
        node->prev = tail_;
        node->next = nullptr;
        if (tail_) {
            tail_->next = node;
        } else {
            head_ = node;  // list was empty
        }
        tail_ = node;
        ++size_;
    }

    /// Removes and returns the head node. O(1).
    /// Returns nullptr if the list is empty.
    auto pop_front() -> OrderNode* {
        if (!head_) {
            return nullptr;
        }
        OrderNode* node = head_;
        head_ = head_->next;
        if (head_) {
            head_->prev = nullptr;
        } else {
            tail_ = nullptr;  // list is now empty
        }
        node->prev = nullptr;
        node->next = nullptr;
        --size_;
        return node;
    }

    /// Removes @p node from wherever it sits in the list. O(1).
    /// The node must be currently linked in this list.
    auto erase(OrderNode* node) -> void {
        if (node->prev) {
            node->prev->next = node->next;
        } else {
            head_ = node->next;  // erasing head
        }
        if (node->next) {
            node->next->prev = node->prev;
        } else {
            tail_ = node->prev;  // erasing tail
        }
        node->prev = nullptr;
        node->next = nullptr;
        --size_;
    }

    /// Returns the head node without removing it.
    [[nodiscard]] auto front() -> OrderNode* { return head_; }
    [[nodiscard]] auto front() const -> const OrderNode* { return head_; }

    [[nodiscard]] auto empty() const -> bool { return size_ == 0; }
    [[nodiscard]] auto size() const -> size_t { return size_; }

private:
    OrderNode* head_{nullptr};
    OrderNode* tail_{nullptr};
    size_t size_{0};
};

}  // namespace nanobook

#endif  // NANOBOOK_INTRUSIVE_LIST_HPP