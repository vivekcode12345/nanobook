#include "nanobook/matching_engine.hpp"
#include "nanobook/order_book.hpp"
#include "nanobook/types.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <new>
#include <random>
#include <thread>
#include <vector>

using namespace nanobook;

// ============================================================================
// Allocation tracker to verify 0 hot-path heap allocations during benchmark
// ============================================================================

static std::atomic<std::size_t> g_alloc_count{0};
static std::atomic<bool> g_track_allocs{false};

void* operator new(std::size_t sz) {
    if (g_track_allocs.load(std::memory_order_relaxed)) {
        g_alloc_count.fetch_add(1, std::memory_order_relaxed);
    }
    void* p = std::malloc(sz);
    if (!p) throw std::bad_alloc();
    return p;
}

void operator delete(void* p) noexcept {
    std::free(p);
}

void operator delete(void* p, std::size_t) noexcept {
    std::free(p);
}

namespace {

constexpr std::size_t kWarmupEvents = 50'000;
constexpr std::size_t kBenchEvents  = 1'000'000;

auto generate_workload(std::size_t count, std::uint64_t seed)
    -> std::vector<EngineCommand> {
    std::mt19937_64 rng(seed);
    std::uniform_int_distribution<int> op_dist(0, 99);
    std::uniform_int_distribution<int> side_dist(0, 1);
    std::uniform_int_distribution<int> drift_dist(-2, 2);
    std::uniform_int_distribution<int> offset_dist(-3, 25);
    std::uniform_int_distribution<Quantity> qty_dist(1, 20);
    std::uniform_int_distribution<int> sweep_type_dist(0, 2);

    std::vector<EngineCommand> cmds;
    cmds.reserve(count);

    std::vector<OrderId> active_ids;
    active_ids.reserve(count);

    Price mid_price = 100'000;
    OrderId next_id = 1;

    for (std::size_t i = 0; i < count; ++i) {
        if ((i & 63U) == 0) {
            mid_price = std::clamp<Price>(mid_price + drift_dist(rng), 10'000, 990'000);
        }

        const int op = op_dist(rng);
        const Side side = (side_dist(rng) == 0) ? Side::Buy : Side::Sell;

        if (op < 60 || active_ids.empty()) {
            // ~60% Limit adds around drifting mid-price
            const int offset = offset_dist(rng);
            const Price px = (side == Side::Buy)
                ? std::clamp<Price>(mid_price - offset, 1, 999'999)
                : std::clamp<Price>(mid_price + offset, 1, 999'999);
            const OrderId id = next_id++;
            active_ids.push_back(id);
            cmds.push_back(EngineCommand::add(
                Order{id, side, OrderType::Limit, px, qty_dist(rng), 0}));
        } else if (op < 85) {
            // ~25% Cancels
            std::uniform_int_distribution<std::size_t> idx_dist(0, active_ids.size() - 1);
            const std::size_t idx = idx_dist(rng);
            const OrderId id = active_ids[idx];
            active_ids[idx] = active_ids.back();
            active_ids.pop_back();
            cmds.push_back(EngineCommand::cancel(id));
        } else if (op < 95) {
            // ~10% Modifies
            std::uniform_int_distribution<std::size_t> idx_dist(0, active_ids.size() - 1);
            const OrderId id = active_ids[idx_dist(rng)];
            const Price px = std::clamp<Price>(mid_price + offset_dist(rng), 1, 999'999);
            cmds.push_back(EngineCommand::modify(id, px, qty_dist(rng)));
        } else {
            // ~5% Market / IOC / FOK sweeps
            const OrderId id = next_id++;
            const int st = sweep_type_dist(rng);
            const OrderType type = (st == 0) ? OrderType::Market
                                 : (st == 1) ? OrderType::IOC
                                             : OrderType::FOK;
            const Price px = (type == OrderType::Market) ? 0
                : (side == Side::Buy ? mid_price + 10 : mid_price - 10);
            cmds.push_back(EngineCommand::add(
                Order{id, side, type, px, qty_dist(rng), 0}));
        }
    }

    return cmds;
}

auto execute_cmd(OrderBook& book, const EngineCommand& cmd) -> void {
    switch (cmd.type) {
        case CommandType::Add:
            (void)book.add_order(cmd.order);
            break;
        case CommandType::Cancel:
            (void)book.cancel_order(cmd.order_id);
            break;
        case CommandType::Modify:
            (void)book.modify_order(cmd.order_id, cmd.new_price, cmd.new_quantity);
            break;
        case CommandType::Shutdown:
            break;
    }
}

auto percentile(const std::vector<std::int64_t>& sorted, double p) -> std::int64_t {
    const auto idx = static_cast<std::size_t>(
        p * static_cast<double>(sorted.size() - 1));
    return sorted[idx];
}

}  // namespace

int main() {
    std::cout << "Generating deterministic workload (" << kBenchEvents
              << " events, seed=42)...\n";
    const auto warmup_cmds = generate_workload(kWarmupEvents, 123);
    const auto bench_cmds  = generate_workload(kBenchEvents, 42);

    // ---- Warm-up pass ------------------------------------------------------
    {
        OrderBook warmup_book(200'000, 100'000);
        warmup_book.reserve_trades(100'000);
        for (const auto& cmd : warmup_cmds) {
            execute_cmd(warmup_book, cmd);
        }
    }

    // ---- Single-threaded OrderBook benchmark -------------------------------
    std::vector<std::int64_t> latencies_ns(kBenchEvents);
    OrderBook book(2'000'000, 1'000'000);
    book.reserve_trades(1'000'000);

    g_alloc_count.store(0, std::memory_order_relaxed);
    g_track_allocs.store(true, std::memory_order_release);

    const auto st_start = std::chrono::steady_clock::now();
    for (std::size_t i = 0; i < kBenchEvents; ++i) {
        const auto t0 = std::chrono::steady_clock::now();
        execute_cmd(book, bench_cmds[i]);
        const auto t1 = std::chrono::steady_clock::now();
        latencies_ns[i] =
            std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count();
    }
    const auto st_end = std::chrono::steady_clock::now();

    g_track_allocs.store(false, std::memory_order_release);
    const std::size_t st_allocs = g_alloc_count.load(std::memory_order_relaxed);

    const double st_secs =
        std::chrono::duration<double>(st_end - st_start).count();
    const double st_throughput = static_cast<double>(kBenchEvents) / st_secs;

    std::sort(latencies_ns.begin(), latencies_ns.end());
    const auto p50  = percentile(latencies_ns, 0.50);
    const auto p99  = percentile(latencies_ns, 0.99);
    const auto p999 = percentile(latencies_ns, 0.999);
    const auto pmax = latencies_ns.back();

    // ---- Multi-threaded MatchingEngine benchmark ---------------------------
    MatchingEngine<65536> engine(2'000'000, 1'000'000);
    engine.reserve_trades(1'000'000);
    engine.start();

    const auto mt_start = std::chrono::steady_clock::now();
    for (const auto& cmd : bench_cmds) {
        while (!engine.submit(cmd)) {
            std::this_thread::yield();
        }
    }
    engine.stop();
    const auto mt_end = std::chrono::steady_clock::now();

    const double mt_secs =
        std::chrono::duration<double>(mt_end - mt_start).count();
    const double mt_throughput = static_cast<double>(kBenchEvents) / mt_secs;

    // ---- Print results -----------------------------------------------------
    std::cout << std::fixed << std::setprecision(2);
    std::cout << "\n=== NanoBook Phase 6 Benchmark Results ===\n";
    std::cout << "Events:                     " << kBenchEvents << "\n";
    std::cout << "Single-threaded throughput: " << st_throughput << " orders/sec\n";
    std::cout << "Single-threaded elapsed:    " << st_secs << " s\n";
    std::cout << "Latency p50:                " << p50  << " ns\n";
    std::cout << "Latency p99:                " << p99  << " ns\n";
    std::cout << "Latency p99.9:              " << p999 << " ns\n";
    std::cout << "Latency max:                " << pmax << " ns\n";
    std::cout << "Trades executed (ST):       " << book.total_trades() << "\n";
    std::cout << "Hot-path heap allocations:  " << st_allocs << "\n";
    std::cout << "Multi-threaded throughput:  " << mt_throughput << " orders/sec\n";
    std::cout << "Multi-threaded elapsed:     " << mt_secs << " s\n";
    std::cout << "Trades executed (MT):       " << engine.trade_count() << "\n";

    return 0;
}
