// Benchmark: replays a synthetic order flow through the book.
//  1) single-threaded throughput
//  2) per-operation latency percentiles (steady_clock, includes ~20ns timer overhead)
//  3) two-thread pipeline: feed thread -> lock-free SPSC queue -> matching thread
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <random>
#include <thread>
#include <vector>

#include "order_book.hpp"
#include "spsc_queue.hpp"

using namespace lob;
using Clock = std::chrono::steady_clock;

struct Op {
    enum Type : uint8_t { Add, Cancel } type;
    Side side;
    OrderId id;
    Price price;
    Qty qty;
};

struct CountingListener {
    uint64_t* trades;
    void onTrade(OrderId, OrderId, Price, Qty) { ++*trades; }
};

// ~70% adds clustered around a mid price, ~30% cancels of earlier orders.
static std::vector<Op> makeFlow(size_t n, uint32_t seed) {
    std::mt19937 rng(seed);
    std::normal_distribution<double> offset(0.0, 8.0);
    std::uniform_int_distribution<int> qty(1, 100);
    std::uniform_real_distribution<double> coin(0.0, 1.0);
    std::vector<Op> ops;
    ops.reserve(n);
    std::vector<OrderId> live;
    OrderId next = 0;
    const Price mid = 50'000;
    while (ops.size() < n) {
        if (!live.empty() && coin(rng) < 0.30) {
            size_t k = rng() % live.size();
            ops.push_back({Op::Cancel, Side::Buy, live[k], 0, 0});
            live[k] = live.back();
            live.pop_back();
        } else {
            Side s = coin(rng) < 0.5 ? Side::Buy : Side::Sell;
            int off = static_cast<int>(offset(rng));
            Price p = s == Side::Buy ? mid - 1 + off : mid + 1 + off;  // some cross the spread
            ops.push_back({Op::Add, s, next, p, static_cast<Qty>(qty(rng))});
            live.push_back(next++);
        }
    }
    return ops;
}

template <typename Book>
inline void apply(Book& b, const Op& op) {
    if (op.type == Op::Add) b.addLimit(op.id, op.side, op.price, op.qty);
    else b.cancel(op.id);
}

int main() {
    constexpr size_t kOps = 10'000'000;
    auto flow = makeFlow(kOps, 42);
    const uint32_t maxIds = static_cast<uint32_t>(kOps);

    // 1) Throughput
    {
        uint64_t trades = 0;
        OrderBook<CountingListener> book(0, 100'000, maxIds, CountingListener{&trades});
        auto t0 = Clock::now();
        for (const auto& op : flow) apply(book, op);
        double sec = std::chrono::duration<double>(Clock::now() - t0).count();
        std::printf("Throughput (1 thread): %.2f M ops/sec over %zu ops, %llu trades\n",
                    kOps / sec / 1e6, kOps, static_cast<unsigned long long>(trades));
    }

    // 2) Latency percentiles
    {
        uint64_t trades = 0;
        OrderBook<CountingListener> book(0, 100'000, maxIds, CountingListener{&trades});
        constexpr size_t kSample = 2'000'000;
        std::vector<uint32_t> ns(kSample);
        for (size_t i = 0; i < kSample; ++i) {
            auto t0 = Clock::now();
            apply(book, flow[i]);
            ns[i] = static_cast<uint32_t>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - t0).count());
        }
        std::sort(ns.begin(), ns.end());
        auto pct = [&](double p) { return ns[static_cast<size_t>(p * (kSample - 1))]; };
        std::printf("Latency per op: p50 %u ns, p99 %u ns, p99.9 %u ns\n",
                    pct(0.50), pct(0.99), pct(0.999));
    }

    // 3) Feed thread -> lock-free queue -> matching thread
    {
        uint64_t trades = 0;
        OrderBook<CountingListener> book(0, 100'000, maxIds, CountingListener{&trades});
        SpscQueue<Op> queue(1 << 16);
        auto t0 = Clock::now();
        std::thread matcher([&] {
            Op op;
            for (size_t done = 0; done < kOps;)
                if (queue.tryPop(op)) { apply(book, op); ++done; }
        });
        for (const auto& op : flow) while (!queue.tryPush(op)) {}
        matcher.join();
        double sec = std::chrono::duration<double>(Clock::now() - t0).count();
        std::printf("Throughput (feed + matcher threads via SPSC queue): %.2f M ops/sec\n",
                    kOps / sec / 1e6);
    }
}
