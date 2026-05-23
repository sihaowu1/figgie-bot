#pragma once

#include <algorithm>
#include <cstdint>
#include <functional>
#include <memory>
#include <random>

#include "figgie/agent.hpp"

namespace figgie {

// Samples the number of milliseconds until an agent's next wake-up. The
// runner owns the RNG and passes it in, so all randomness flows from the
// single scheduler RNG seeded from GameConfig::seed.
using LatencyModel = std::function<std::int64_t(std::mt19937_64&)>;

struct PlayerProfile {
    std::unique_ptr<Agent> agent;
    LatencyModel           latency;
};

// Exponential inter-arrival sampler with the given mean (ms). Floored at 1
// to keep the priority queue strictly advancing in integer time.
inline LatencyModel exponential_latency(double mean_ms) {
    return [mean_ms](std::mt19937_64& rng) -> std::int64_t {
        std::exponential_distribution<double> dist(1.0 / mean_ms);
        return std::max<std::int64_t>(1, static_cast<std::int64_t>(dist(rng)));
    };
}

// Constant inter-arrival sampler (deterministic; useful for tests).
inline LatencyModel constant_latency(std::int64_t ms) {
    return [ms](std::mt19937_64&) -> std::int64_t {
        return std::max<std::int64_t>(1, ms);
    };
}

}  // namespace figgie
