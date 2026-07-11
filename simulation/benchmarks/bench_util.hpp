#pragma once

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <numeric>
#include <vector>

namespace figgie::bench {

using Clock = std::chrono::steady_clock;

inline std::int64_t elapsed_ns(Clock::time_point start, Clock::time_point end) {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(end - start).count();
}

// Sorts `samples_ns` in place and prints mean/percentiles plus derived
// throughput. All samples are nanoseconds for one operation.
inline void report(const char* label, std::vector<std::int64_t>& samples_ns) {
    if (samples_ns.empty()) {
        std::printf("%-44s  (no samples)\n", label);
        return;
    }
    std::sort(samples_ns.begin(), samples_ns.end());
    const auto pct = [&](double p) {
        const auto idx = static_cast<std::size_t>(
            p * static_cast<double>(samples_ns.size() - 1));
        return samples_ns[idx];
    };
    const double mean =
        static_cast<double>(std::accumulate(samples_ns.begin(), samples_ns.end(),
                                            std::int64_t{0})) /
        static_cast<double>(samples_ns.size());
    std::printf(
        "%-44s  n=%zu\n"
        "    mean %.0f ns | p50 %lld | p90 %lld | p99 %lld | p99.9 %lld | max %lld ns\n",
        label, samples_ns.size(), mean,
        static_cast<long long>(pct(0.50)), static_cast<long long>(pct(0.90)),
        static_cast<long long>(pct(0.99)), static_cast<long long>(pct(0.999)),
        static_cast<long long>(samples_ns.back()));
}

inline void report_throughput(const char* label, std::size_t ops,
                              std::int64_t wall_ns) {
    const double seconds = static_cast<double>(wall_ns) / 1e9;
    std::printf("%-44s  %zu ops in %.3f s  =>  %.2f M ops/s\n", label, ops,
                seconds, static_cast<double>(ops) / seconds / 1e6);
}

}  // namespace figgie::bench
