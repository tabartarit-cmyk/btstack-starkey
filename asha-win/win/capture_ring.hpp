#pragma once
// File d'attente sans verrou, un producteur (thread de capture) et un
// consommateur (minuterie BTstack).
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace asha::win
{
template <class T, size_t N>
class SpscRing
{
    static_assert((N & (N - 1)) == 0, "N doit etre une puissance de 2");

public:
    bool push(T const& v)
    {
        const uint64_t w = write_.load(std::memory_order_relaxed);
        if (w - read_.load(std::memory_order_acquire) >= N) return false;
        data_[w & (N - 1)] = v;
        write_.store(w + 1, std::memory_order_release);
        return true;
    }
    bool pop(T& v)
    {
        const uint64_t r = read_.load(std::memory_order_relaxed);
        if (write_.load(std::memory_order_acquire) == r) return false;
        v = data_[r & (N - 1)];
        read_.store(r + 1, std::memory_order_release);
        return true;
    }
    size_t size() const
    {
        return (size_t)(write_.load(std::memory_order_acquire) - read_.load(std::memory_order_acquire));
    }
    // Consommateur uniquement : jette n elements parmi les plus anciens.
    void discard(size_t n)
    {
        T tmp;
        while (n-- > 0 && pop(tmp)) {}
    }

private:
    std::array<T, N> data_{};
    std::atomic<uint64_t> write_{0};
    std::atomic<uint64_t> read_{0};
};
} // namespace asha::win
