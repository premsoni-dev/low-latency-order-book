// Minimal self-checking tests (no framework needed): build and run, exit code 0 = pass.
#include <cassert>
#include <cstdio>
#include <thread>
#include <vector>

#include "order_book.hpp"
#include "spsc_queue.hpp"

using namespace lob;

struct Fill { OrderId aggressor, resting; Price price; Qty qty; };
struct Recorder {
    std::vector<Fill>* fills;
    void onTrade(OrderId a, OrderId r, Price p, Qty q) { fills->push_back({a, r, p, q}); }
};

static void testRestsWithoutCross() {
    OrderBook<> b(0, 1000, 100);
    assert(b.addLimit(1, Side::Buy, 100, 10) == 0);
    assert(b.addLimit(2, Side::Sell, 101, 5) == 0);
    assert(b.bestBid() == 100 && b.bestAsk() == 101);
    assert(b.restingOrders() == 2);
}

static void testPriceTimePriority() {
    std::vector<Fill> fills;
    OrderBook<Recorder> b(0, 1000, 100, Recorder{&fills});
    b.addLimit(1, Side::Sell, 101, 5);
    b.addLimit(2, Side::Sell, 100, 5);  // better price
    b.addLimit(3, Side::Sell, 100, 5);  // same price, later
    assert(b.addLimit(4, Side::Buy, 101, 12) == 12);
    assert(fills.size() == 3);
    assert(fills[0].resting == 2 && fills[0].price == 100);  // best price first
    assert(fills[1].resting == 3);                            // then time priority
    assert(fills[2].resting == 1 && fills[2].qty == 2);      // partial fill at 101
    assert(b.bestAsk() == 101 && b.depthAt(101) == 3);
}

static void testPartialFillRests() {
    OrderBook<> b(0, 1000, 100);
    b.addLimit(1, Side::Buy, 100, 4);
    assert(b.addLimit(2, Side::Sell, 99, 10) == 4);  // fills 4, rests 6 at 99
    assert(!b.hasBid());
    assert(b.bestAsk() == 99 && b.depthAt(99) == 6);
}

static void testCancel() {
    OrderBook<> b(0, 1000, 100);
    b.addLimit(1, Side::Buy, 100, 5);
    b.addLimit(2, Side::Buy, 98, 5);
    assert(b.cancel(1));
    assert(b.bestBid() == 98);  // best moves down after cancel
    assert(!b.cancel(1));       // already gone
    assert(b.cancel(2) && !b.hasBid());
}

static void testSpscQueue() {
    SpscQueue<int> q(1024);
    constexpr int kN = 1'000'000;
    long long sum = 0;
    std::thread consumer([&] {
        int v, got = 0;
        while (got < kN) if (q.tryPop(v)) { sum += v; ++got; }
    });
    for (int i = 1; i <= kN; ++i) while (!q.tryPush(i)) {}
    consumer.join();
    assert(sum == 1LL * kN * (kN + 1) / 2);  // every item arrived exactly once
}

int main() {
    testRestsWithoutCross();
    testPriceTimePriority();
    testPartialFillRests();
    testCancel();
    testSpscQueue();
    std::puts("All tests passed");
}
