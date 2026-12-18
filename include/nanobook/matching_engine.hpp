#ifndef NANOBOOK_MATCHING_ENGINE_HPP
#define NANOBOOK_MATCHING_ENGINE_HPP

#include "order_book.hpp"
#include "spsc_queue.hpp"
#include "types.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <thread>

namespace nanobook {

/// Command type submitted from ingestion thread to the matching engine thread.
enum class CommandType : uint8_t { Add, Cancel, Modify, Shutdown };

/// Compact fixed-size command passed over the lock-free SPSC ring buffer.
struct EngineCommand {
    CommandType type{CommandType::Add};
    Order order{};
    OrderId order_id{0};
    Price new_price{0};
    Quantity new_quantity{0};

    static constexpr auto add(Order o) -> EngineCommand {
        return EngineCommand{CommandType::Add, o, o.order_id, o.price, o.quantity};
    }

    static constexpr auto cancel(OrderId id) -> EngineCommand {
        return EngineCommand{CommandType::Cancel, {}, id, 0, 0};
    }

    static constexpr auto modify(OrderId id, Price px, Quantity qty) -> EngineCommand {
        return EngineCommand{CommandType::Modify, {}, id, px, qty};
    }

    static constexpr auto shutdown() -> EngineCommand {
        return EngineCommand{CommandType::Shutdown, {}, 0, 0, 0};
    }
};

/// Single-threaded matching engine decoupled from order ingestion via a lock-free
/// SPSCQueue<EngineCommand, QueueCapacity>.
template <std::size_t QueueCapacity = 65536>
class MatchingEngine {
public:
    explicit MatchingEngine(std::size_t lookup_capacity = 200'000,
                            std::size_t pool_capacity = 100'000)
        : book_(lookup_capacity, pool_capacity) {}

    ~MatchingEngine() {
        stop();
    }

    MatchingEngine(const MatchingEngine&) = delete;
    MatchingEngine& operator=(const MatchingEngine&) = delete;
    MatchingEngine(MatchingEngine&&) = delete;
    MatchingEngine& operator=(MatchingEngine&&) = delete;

    /// Spawn the dedicated matching engine consumer thread.
    auto start() -> void {
        if (running_.load(std::memory_order_acquire)) {
            return;
        }
        running_.store(true, std::memory_order_release);
        worker_ = std::thread([this]() { run_loop(); });
    }

    /// Signal shutdown, drain remaining commands, and join the consumer thread.
    auto stop() -> void {
        if (!running_.load(std::memory_order_acquire)) {
            return;
        }
        while (!queue_.try_push(EngineCommand::shutdown())) {
            std::this_thread::yield();
        }
        if (worker_.joinable()) {
            worker_.join();
        }
        running_.store(false, std::memory_order_release);
    }

    /// Producer-only: enqueue a command. Returns false if the ring buffer is full.
    auto submit(const EngineCommand& cmd) -> bool {
        return queue_.try_push(cmd);
    }

    [[nodiscard]] auto processed_count() const -> std::size_t {
        return processed_count_.load(std::memory_order_acquire);
    }

    [[nodiscard]] auto trade_count() const -> std::size_t {
        return trade_count_.load(std::memory_order_acquire);
    }

    [[nodiscard]] auto rejected_count() const -> std::size_t {
        return rejected_count_.load(std::memory_order_acquire);
    }

    /// Read-only access to the underlying OrderBook (call after stop()).
    [[nodiscard]] auto book() const -> const OrderBook& { return book_; }

    /// Pre-reserve trade log capacity before calling start().
    auto reserve_trades(std::size_t capacity) -> void { book_.reserve_trades(capacity); }

private:
    auto run_loop() -> void {
        EngineCommand cmd;
        while (true) {
            if (queue_.try_pop(cmd)) {
                if (cmd.type == CommandType::Shutdown) {
                    break;
                }
                if (execute_command(cmd)) {
                    processed_count_.fetch_add(1, std::memory_order_release);
                } else {
                    rejected_count_.fetch_add(1, std::memory_order_release);
                }
            } else {
                std::this_thread::yield();
            }
        }
    }

    auto execute_command(const EngineCommand& cmd) -> bool {
        try {
            switch (cmd.type) {
                case CommandType::Add:
                    book_.add_order(cmd.order);
                    trade_count_.store(book_.total_trades(), std::memory_order_release);
                    break;
                case CommandType::Cancel:
                    book_.cancel_order(cmd.order_id);
                    break;
                case CommandType::Modify:
                    book_.modify_order(cmd.order_id, cmd.new_price, cmd.new_quantity);
                    trade_count_.store(book_.total_trades(), std::memory_order_release);
                    break;
                case CommandType::Shutdown:
                    break;
            }
            return true;
        } catch (const std::exception&) {
            return false;
        }
    }

    OrderBook book_;
    SPSCQueue<EngineCommand, QueueCapacity> queue_;
    std::thread worker_;
    std::atomic<bool> running_{false};
    std::atomic<std::size_t> processed_count_{0};
    std::atomic<std::size_t> trade_count_{0};
    std::atomic<std::size_t> rejected_count_{0};
};

}  // namespace nanobook

#endif  // NANOBOOK_MATCHING_ENGINE_HPP
