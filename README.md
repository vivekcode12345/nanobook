# NanoBook

![CI](https://github.com/vivekcode12345/nanobook/actions/workflows/ci.yml/badge.svg)

Ultra-low-latency C++20 Limit Order Book & lock-free matching engine achieving **~10.1M orders/sec** median single-threaded throughput and **42 ns p50** per-operation order book latency (single thread, in-process) with **zero hot-path heap allocations** after construction.

## Engineering Highlights

- **Zero-Allocation Hot Path:** Pre-allocated `MemoryPool<OrderNode>` free-list, open-addressing `DenseOrderLookup`, and pre-reserved `scratch_trades_` (`std::span<const Trade>`) eliminate all dynamic heap allocations during `add_order`, `cancel_order`, `modify_order`, and matching. The trade log is bounded by the reserved capacity (extra trades are counted via `total_trades()`, not stored).
- **Cache-Line-Aligned Intrusive Lists:** `alignas(64)` `OrderNode` structures linked in `IntrusiveOrderList` with O(1) `total_volume` tracking per price level.
- **Flat Tick-Indexed Price Levels:** O(1) `bid_levels_` / `ask_levels_` arrays with cached `best_bid_idx_` / `best_ask_idx_` for immediate top-of-book read. Worst-case O(levels) scan occurs only when the best level empties.
- **Exchange-Grade Order Types & L2 Depth:** Deterministic price-time (FIFO) matching supporting `Limit`, `Market`, `IOC` (Immediate-or-Cancel), `FOK` (Fill-or-Kill) with zero-mutation liquidity pre-checks, in-place FIFO-preserving `modify_order`, and `get_depth()` L2 market data snapshots.
- **Lock-Free Concurrency:** Cache-line-separated `SPSCQueue<T, Capacity>` ring buffer (`std::memory_order_acquire` / `std::memory_order_release`, bitwise power-of-two masking) decoupling order ingestion from the dedicated `MatchingEngine` thread.
- **Crash-Safe Engine:** `MatchingEngine::execute_command` wraps all book operations in try/catch; rejected commands increment `rejected_count()` and do **not** increment `processed_count()`.

## Roadmap

- [x] **Phase 1:** Deterministic Price-Time (FIFO) Matching Engine & Core Types
- [x] **Phase 2:** Zero-Allocation `MemoryPool<OrderNode>` & Intrusive Doubly-Linked Lists
- [x] **Phase 3:** Flat Tick-Indexed Price Levels & Cached Top-of-Book Indices
- [x] **Phase 4:** Exchange Order Types (`IOC`, `FOK`, `modify_order`) & L2 Market Depth (`get_depth`)
- [x] **Phase 5:** Lock-Free `SPSCQueue` Ring Buffer & Multi-Threaded `MatchingEngine`
- [x] **Phase 6:** Deterministic Tick Replay Latency Benchmark (`nanobook_bench`)

## Benchmark Results (Release `-O3`)

Measured on **Apple M1** (`AppleClang 21.0.0`, `-DCMAKE_BUILD_TYPE=Release -DENABLE_SANITIZERS=OFF`) using `bench/bench_order_book.cpp` (`1,000,000` deterministic mixed events, `seed=42`: ~60% Limit adds around a drifting mid-price, ~25% Cancels, ~10% Modifies, ~5% Market/IOC/FOK sweeps; **434,252** trades executed). Five runs, median with min–max range:

| Metric | Median | Range (min–max) |
| :--- | :--- | :--- |
| **Single-threaded throughput** | **10,149,309 orders/sec** | 8,518,386 – 10,684,350 |
| **Multi-threaded (`MatchingEngine` + `SPSCQueue`) throughput** | **9,476,506 orders/sec** | 7,986,455 – 9,692,959 |
| **Latency p50** | **42 ns** | 42 – 83 ns |
| **Latency p99** | **334 ns** | 292 – 542 ns |
| **Latency p99.9** | **1,292 ns** | 1,291 – 2,167 ns |
| **Latency max** | — | 620,666 – 1,202,459 ns |
| **Hot-path heap allocations** | **0** | — |

**Notes:** p50 is limited by the platform timer resolution (~41.67 ns steps on Apple M1), so p99 and throughput are the meaningful numbers. Variance across runs is typical scheduler/CPU noise.

## Verification

- **ASan + UBSan (Debug):** 502,283 assertions across 42 Catch2 test cases (0 warnings, 0 leaks, 0 hot-path allocations).
- **ThreadSanitizer:** 200,046 assertions across `[spsc_queue],[matching_engine]` (0 data races).
- **Zero-allocation enforcement:** `tests/alloc_check.cpp` runs in CI Release builds (g++ & clang++) to enforce zero hot-path heap allocations during steady-state order processing.

## Fixed Bugs

- Backward-shift deletion for the open-addressing `DenseOrderLookup` (preserves probe chains over 100k cycles).
- Up-front capacity validation in `OrderBook` constructor (`lookup_capacity >= 2 * pool_capacity`).
- 64-byte `OrderNode` and 64-byte-aligned `MemoryPool` storage for cache-line efficiency.

## Limitations

- Single instrument only; fixed price range [0, 1,000,000] with tick size = 1.
- SPSC queue only (single-producer, single-consumer); no MPSC/MPMC.
- No network stack, no persistence, no replay/CSV output.
- ~64 MB per book for the flat price-level arrays (1,000,001 levels × 2 sides × ~32 bytes).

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

### ThreadSanitizer Build (Data Race Detection)

```bash
cmake -B build-tsan -DCMAKE_BUILD_TYPE=Debug -DENABLE_SANITIZERS=OFF
CXXFLAGS="-fsanitize=thread -fno-omit-frame-pointer" LDFLAGS="-fsanitize=thread" cmake --build build-tsan -j
./build-tsan/nanobook_tests "[spsc_queue],[matching_engine]"
```

## CI

GitHub Actions (`.github/workflows/ci.yml`) runs on every push and PR:
- **Debug + ASan/UBSan** (g++ & clang++): full test suite via CTest
- **ThreadSanitizer** (g++ & clang++): `[spsc_queue],[matching_engine]` tests
- **Release** (g++ & clang++): `nanobook_bench` build only (timing too noisy in CI)