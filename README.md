# NanoBook

Ultra-low-latency C++20 Limit Order Book & lock-free matching engine achieving **~9.52M orders/sec** and **42 ns p50** tick-to-trade latency with **zero hot-path heap allocations**.

## Engineering Highlights

- **Zero-Allocation Hot Path:** Pre-allocated `MemoryPool<OrderNode>` free-list, open-addressing `DenseOrderLookup`, and pre-reserved `scratch_trades_` (`std::span<const Trade>`) eliminate all dynamic heap allocations during `add_order`, `cancel_order`, `modify_order`, and matching.
- **Cache-Line-Aligned Intrusive Lists:** `alignas(64)` `OrderNode` structures linked in `IntrusiveOrderList` with O(1) `total_volume` tracking per price level.
- **Flat Tick-Indexed Price Levels:** O(1) `bid_levels_` / `ask_levels_` arrays with cached `best_bid_idx_` / `best_ask_idx_` for immediate top-of-book access and inward index scanning.
- **Exchange-Grade Order Types & L2 Depth:** Deterministic price-time (FIFO) matching supporting `Limit`, `Market`, `IOC` (Immediate-or-Cancel), `FOK` (Fill-or-Kill) with zero-mutation liquidity pre-checks, in-place FIFO-preserving `modify_order`, and `get_depth()` L2 market data snapshots.
- **Lock-Free Concurrency:** Cache-line-separated `SPSCQueue<T, Capacity>` ring buffer (`std::memory_order_acquire` / `std::memory_order_release`, bitwise power-of-two masking) decoupling order ingestion from the dedicated `MatchingEngine` thread.

## Roadmap

- [x] **Phase 1:** Deterministic Price-Time (FIFO) Matching Engine & Core Types
- [x] **Phase 2:** Zero-Allocation `MemoryPool<OrderNode>` & Intrusive Doubly-Linked Lists
- [x] **Phase 3:** Flat Tick-Indexed Price Levels & Cached Top-of-Book Indices
- [x] **Phase 4:** Exchange Order Types (`IOC`, `FOK`, `modify_order`) & L2 Market Depth (`get_depth`)
- [x] **Phase 5:** Lock-Free `SPSCQueue` Ring Buffer & Multi-Threaded `MatchingEngine`
- [x] **Phase 6:** Deterministic Tick Replay Latency Benchmark (`nanobook_bench`)

## Benchmark Results (Release `-O3`)

Measured on **Apple M1** (`AppleClang 21.0.0`, `-DCMAKE_BUILD_TYPE=Release -DENABLE_SANITIZERS=OFF`) using `bench/bench_order_book.cpp` (`1,000,000` deterministic mixed events, `seed=42`: ~60% Limit adds around a drifting mid-price, ~25% Cancels, ~10% Modifies, ~5% Market/IOC/FOK sweeps; `434,351` trades executed):

| Metric | Measured Result |
| :--- | :--- |
| **Single-threaded throughput** | **9,518,793 orders/sec** (`0.11 s`) |
| **Multi-threaded (`MatchingEngine` + `SPSCQueue`) throughput** | **9,359,911 orders/sec** (`0.11 s`) |
| **Latency p50** | **42 ns** |
| **Latency p99** | **833 ns** |
| **Latency p99.9** | **1,667 ns** |
| **Latency max** | **835,375 ns** |
| **Hot-path heap allocations** | **0** |

## Verification

- **ASan + UBSan (Debug):** `200,258` assertions across `35` Catch2 test cases (`0` warnings, `0` leaks, `0` hot-path allocations).
- **ThreadSanitizer:** `200,043` assertions across `[spsc_queue],[matching_engine]` (`0` data races).

## Build, Test & Benchmark

### Debug Build & Test Suite (ASan + UBSan)

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Debug -DENABLE_SANITIZERS=ON
cmake --build build -j
ctest --test-dir build --output-on-failure
./build/nanobook_tests
```

### Release Build & Tick Replay Benchmark

```bash
cmake -B build-release -DCMAKE_BUILD_TYPE=Release -DENABLE_SANITIZERS=OFF
cmake --build build-release --target nanobook_bench -j
./build-release/nanobook_bench
```
