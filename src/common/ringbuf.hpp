// ringbuf.hpp – Ringpuffer mit fester Kapazität (kein Heap-Wachstum, Speicher konstant).
// Nur für einen Thread gedacht (PROTOCOL.md 11.2: alles läuft in einem Thread).
// Eigentümer: Lead.
#pragma once
#include <array>
#include <cstddef>

template <typename T, std::size_t N>
class RingBuf {
public:
    bool empty() const { return count_ == 0; }
    bool full() const { return count_ == N; }
    std::size_t size() const { return count_; }
    std::size_t free() const { return N - count_; }
    static constexpr std::size_t capacity() { return N; }

    bool push(const T& v) {
        if (full()) return false;
        buf_[(head_ + count_) % N] = v;
        ++count_;
        return true;
    }
    bool pop(T& out) {
        if (empty()) return false;
        out = buf_[head_];
        head_ = (head_ + 1) % N;
        --count_;
        return true;
    }
    void clear() { head_ = count_ = 0; }

private:
    std::array<T, N> buf_{};
    std::size_t head_ = 0;
    std::size_t count_ = 0;
};
