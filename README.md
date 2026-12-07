# Low-Latency Limit Order Book (C++17)

A price-time priority matching engine for limit orders, built for low latency, plus a lock-free single-producer/single-consumer (SPSC) queue that feeds orders to the engine from a separate thread.

## Results

Measured on a 2-vCPU Linux cloud VM, GCC 13, `-O3 -march=native`. The workload is 10M synthetic operations: about 70% limit orders clustered around the mid price (many cross the spread and trade) and about 30% cancels.

| Metric | Result |
| --- | --- |
| Single-thread throughput | ~20M operations/sec |
| Latency per operation | p50 ~65–75 ns, p99 ~290–370 ns, p99.9 ~470–560 ns |
| Feed thread → SPSC queue → matching thread | ~9–13M operations/sec |

Latency includes about 20 ns of `steady_clock` overhead per measurement. Re-run `./build/bench` on your own machine and quote those numbers.

## Design

- **No heap allocation on the hot path.** Orders live in a preallocated pool with a free list. Price levels are a flat array indexed by tick, not a `std::map`, so lookups are O(1) and cache-friendly.
- **O(1) cancel.** An id-to-slot table finds the order, and an intrusive doubly linked list per price level unlinks it without searching.
- **Price-time priority.** Best price first, then oldest order first (FIFO within a level).
- **Best bid/ask tracking.** When the best level empties, the book walks outward to the next non-empty level.
- **Static dispatch for fills.** The trade listener is a template parameter rather than a virtual call, so the compiler can inline it.
- **Lock-free SPSC queue.** Uses only acquire/release atomics, with no mutex. Capacity is a power of two, so wrapping is a bit mask. Head and tail sit on separate 64-byte cache lines to avoid false sharing, and each side caches the other's index to cut cross-core traffic.

## Build and run

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
./build/tests    # unit tests, built with AddressSanitizer + UBSan
./build/bench     # throughput and latency benchmark
```

## Layout

```
include/order_book.hpp   matching engine
include/spsc_queue.hpp   lock-free SPSC ring buffer
src/bench.cpp            benchmark harness
tests/test_order_book.cpp unit tests (matching, priority, partial fills, cancels, queue)
```

## Possible next steps

- Market data feed handler that receives UDP multicast packets and decodes them into book updates
- Pin threads to cores and measure with `perf stat` for cache misses
- Replace `steady_clock` with `rdtsc` for lower-overhead timing
