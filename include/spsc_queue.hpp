// Bounded lock-free single-producer / single-consumer ring buffer.
// One thread pushes, one thread pops; no mutexes, only acquire/release atomics.
// Head and tail sit on separate cache lines to avoid false sharing.
#pragma once

#include <atomic>
#include <cstddef>
#include <new>
#include <optional>
#include <vector>

namespace lob {

inline constexpr size_t kCacheLine = 64;

template <typename T>
class SpscQueue {
public:
    // capacity is rounded up to a power of two so the index wrap is a bit mask.
    explicit SpscQueue(size_t capacity) {
        size_t cap = 1;
        while (cap < capacity + 1) cap <<= 1;
        buf_.resize(cap);
        mask_ = cap - 1;
    }

    bool tryPush(const T& v) {
        size_t tail = tail_.load(std::memory_order_relaxed);
        size_t next = (tail + 1) & mask_;
        if (next == cachedHead_) {  // looks full: refresh our view of the consumer
            cachedHead_ = head_.load(std::memory_order_acquire);
            if (next == cachedHead_) return false;
        }
        buf_[tail] = v;
        tail_.store(next, std::memory_order_release);
        return true;
    }

    bool tryPop(T& out) {
        size_t head = head_.load(std::memory_order_relaxed);
        if (head == cachedTail_) {  // looks empty: refresh our view of the producer
            cachedTail_ = tail_.load(std::memory_order_acquire);
            if (head == cachedTail_) return false;
        }
        out = buf_[head];
        head_.store((head + 1) & mask_, std::memory_order_release);
        return true;
    }

private:
    std::vector<T> buf_;
    size_t mask_ = 0;
    alignas(kCacheLine) std::atomic<size_t> head_{0};  // written by consumer
    alignas(kCacheLine) size_t cachedTail_ = 0;        // consumer-local
    alignas(kCacheLine) std::atomic<size_t> tail_{0};  // written by producer
    alignas(kCacheLine) size_t cachedHead_ = 0;        // producer-local
};

}  // namespace lob
