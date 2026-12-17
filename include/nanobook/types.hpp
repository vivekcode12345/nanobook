#ifndef NANOBOOK_TYPES_HPP
#define NANOBOOK_TYPES_HPP

#include <cstddef>
#include <cstdint>

namespace nanobook {

// Fixed-point financial types (no floating-point anywhere)
using OrderId   = uint64_t;  // Unique order identifier
using Price     = int64_t;   // Price in tick units (fixed-point integer)
using Quantity  = uint32_t;  // Order quantity
using Timestamp = uint64_t;  // Nanosecond-precision timestamp

/// Side of the order book
enum class Side : uint8_t { Buy, Sell };

/// Order type
enum class OrderType : uint8_t { Limit, Market, IOC, FOK };

/// A single order resting in (or entering) the book
struct Order {
    OrderId    order_id;
    Side       side;
    OrderType  type;
    Price      price;      // Meaningful for Limit orders; ignored for Market
    Quantity   quantity;   // Remaining quantity
    Timestamp  timestamp;  // Time of entry (for FIFO priority)
};

/// Result of a trade (execution)
struct Trade {
    OrderId maker_order_id;  // Order that was resting in the book
    OrderId taker_order_id;  // Order that initiated the trade
    Price   price;           // Execution price (maker's price)
    Quantity quantity;       // Executed quantity
    Timestamp timestamp;     // Time of execution
};

/// L2 market data snapshot for a single price level
struct LevelInfo {
    Price       price;
    Quantity    total_volume;
    std::size_t order_count;
};

}  // namespace nanobook

#endif  // NANOBOOK_TYPES_HPP