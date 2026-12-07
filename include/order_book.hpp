// Limit order book with price-time priority matching.
// Design goals: no heap allocation on the hot path, O(1) cancel,
// cache-friendly flat arrays instead of node-based containers.
#pragma once

#include <cstdint>
#include <limits>
#include <stdexcept>
#include <vector>

namespace lob {

using OrderId = uint32_t;
using Price = int32_t;   // price in ticks
using Qty = uint32_t;

enum class Side : uint8_t { Buy, Sell };

inline constexpr uint32_t kNil = std::numeric_limits<uint32_t>::max();

struct Order {
    OrderId id;
    Price price;
    Qty qty;
    Side side;
    uint32_t prev;  // index into the order pool (intrusive FIFO list per level)
    uint32_t next;
};

struct Level {
    uint32_t head = kNil;  // oldest order (matched first)
    uint32_t tail = kNil;  // newest order
    uint64_t totalQty = 0;
};

// Listener receives fills. Templated (not virtual) so calls inline.
struct NullListener {
    void onTrade(OrderId /*aggressor*/, OrderId /*resting*/, Price, Qty) {}
};

template <typename Listener = NullListener>
class OrderBook {
public:
    // Prices must lie in [minPrice, maxPrice]; order ids in [0, maxOrders).
    OrderBook(Price minPrice, Price maxPrice, uint32_t maxOrders, Listener listener = {})
        : minPrice_(minPrice),
          levels_(static_cast<size_t>(maxPrice - minPrice + 1)),
          pool_(maxOrders),
          idToSlot_(maxOrders, kNil),
          listener_(listener) {
        // Build the free list once; the hot path never allocates.
        for (uint32_t i = 0; i < maxOrders; ++i) pool_[i].next = (i + 1 < maxOrders) ? i + 1 : kNil;
        freeHead_ = maxOrders ? 0 : kNil;
    }

    // Adds a limit order. Matches against the opposite side first; any remainder rests.
    // Returns the quantity filled immediately.
    Qty addLimit(OrderId id, Side side, Price price, Qty qty) {
        if (qty == 0 || price < minPrice_ || idx(price) >= levels_.size() || id >= idToSlot_.size())
            throw std::invalid_argument("bad order");
        Qty filled = (side == Side::Buy) ? matchBuy(id, price, qty) : matchSell(id, price, qty);
        Qty remaining = qty - filled;
        if (remaining > 0) rest(id, side, price, remaining);
        return filled;
    }

    // O(1) cancel. Returns false if the order is not resting.
    bool cancel(OrderId id) {
        if (id >= idToSlot_.size()) return false;
        uint32_t slot = idToSlot_[id];
        if (slot == kNil) return false;
        Order& o = pool_[slot];
        Level& lvl = levels_[idx(o.price)];
        lvl.totalQty -= o.qty;
        unlink(lvl, slot);
        Side side = o.side;
        Price price = o.price;
        release(slot);
        if (lvl.head == kNil) refreshBest(side, price);
        return true;
    }

    bool hasBid() const { return bestBid_ != kNoBid; }
    bool hasAsk() const { return bestAsk_ != kNoAsk; }
    Price bestBid() const { return bestBid_; }
    Price bestAsk() const { return bestAsk_; }
    uint64_t depthAt(Price p) const { return levels_[idx(p)].totalQty; }
    size_t restingOrders() const { return resting_; }

private:
    static constexpr Price kNoBid = std::numeric_limits<Price>::min();
    static constexpr Price kNoAsk = std::numeric_limits<Price>::max();

    size_t idx(Price p) const { return static_cast<size_t>(p - minPrice_); }

    Qty matchBuy(OrderId id, Price limit, Qty qty) {
        Qty filled = 0;
        while (filled < qty && bestAsk_ != kNoAsk && bestAsk_ <= limit) {
            filled += matchLevel(id, levels_[idx(bestAsk_)], bestAsk_, qty - filled);
            if (levels_[idx(bestAsk_)].head == kNil) refreshBest(Side::Sell, bestAsk_);
        }
        return filled;
    }

    Qty matchSell(OrderId id, Price limit, Qty qty) {
        Qty filled = 0;
        while (filled < qty && bestBid_ != kNoBid && bestBid_ >= limit) {
            filled += matchLevel(id, levels_[idx(bestBid_)], bestBid_, qty - filled);
            if (levels_[idx(bestBid_)].head == kNil) refreshBest(Side::Buy, bestBid_);
        }
        return filled;
    }

    // Fills against one price level in FIFO order (time priority).
    Qty matchLevel(OrderId aggressor, Level& lvl, Price price, Qty want) {
        Qty filled = 0;
        while (want > 0 && lvl.head != kNil) {
            uint32_t slot = lvl.head;
            Order& resting = pool_[slot];
            Qty traded = resting.qty < want ? resting.qty : want;
            listener_.onTrade(aggressor, resting.id, price, traded);
            resting.qty -= traded;
            lvl.totalQty -= traded;
            want -= traded;
            filled += traded;
            if (resting.qty == 0) {
                unlink(lvl, slot);
                release(slot);
            }
        }
        return filled;
    }

    void rest(OrderId id, Side side, Price price, Qty qty) {
        if (idToSlot_[id] != kNil) throw std::invalid_argument("duplicate order id");
        if (freeHead_ == kNil) throw std::runtime_error("order pool exhausted");
        uint32_t slot = freeHead_;
        freeHead_ = pool_[slot].next;
        pool_[slot] = Order{id, price, qty, side, kNil, kNil};
        idToSlot_[id] = slot;
        ++resting_;

        Level& lvl = levels_[idx(price)];
        if (lvl.tail == kNil) {
            lvl.head = lvl.tail = slot;
        } else {
            pool_[lvl.tail].next = slot;
            pool_[slot].prev = lvl.tail;
            lvl.tail = slot;
        }
        lvl.totalQty += qty;

        if (side == Side::Buy) {
            if (bestBid_ == kNoBid || price > bestBid_) bestBid_ = price;
        } else {
            if (bestAsk_ == kNoAsk || price < bestAsk_) bestAsk_ = price;
        }
    }

    void unlink(Level& lvl, uint32_t slot) {
        Order& o = pool_[slot];
        if (o.prev != kNil) pool_[o.prev].next = o.next; else lvl.head = o.next;
        if (o.next != kNil) pool_[o.next].prev = o.prev; else lvl.tail = o.prev;
    }

    void release(uint32_t slot) {
        idToSlot_[pool_[slot].id] = kNil;
        pool_[slot].next = freeHead_;
        freeHead_ = slot;
        --resting_;
    }

    // When the best level empties, walk outward to the next non-empty level.
    void refreshBest(Side side, Price emptied) {
        if (side == Side::Buy) {
            if (emptied != bestBid_) return;
            Price p = emptied;
            while (p > minPrice_ && levels_[idx(p)].head == kNil) --p;
            bestBid_ = (levels_[idx(p)].head != kNil) ? p : kNoBid;
        } else {
            if (emptied != bestAsk_) return;
            Price maxP = minPrice_ + static_cast<Price>(levels_.size()) - 1;
            Price p = emptied;
            while (p < maxP && levels_[idx(p)].head == kNil) ++p;
            bestAsk_ = (levels_[idx(p)].head != kNil) ? p : kNoAsk;
        }
    }

    Price minPrice_;
    std::vector<Level> levels_;
    std::vector<Order> pool_;
    std::vector<uint32_t> idToSlot_;
    uint32_t freeHead_ = kNil;
    size_t resting_ = 0;
    Price bestBid_ = kNoBid;
    Price bestAsk_ = kNoAsk;
    Listener listener_;
};

}  // namespace lob
