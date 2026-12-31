#pragma once

// Shared by the trainer, the benchmark and the tests: build a table of agents
// around one seat, play it, and score many rounds in parallel.

#include <atomic>
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "figgie/agent_factory.hpp"
#include "figgie/player_profile.hpp"
#include "figgie/rl/ppo.hpp"
#include "figgie/round_runner.hpp"

namespace figgie::arena {

// Independent seed streams. splitmix64 is a bijection and the streams occupy
// disjoint input ranges, so no round seed is ever shared between them.
enum class SeedStream : std::uint64_t { Train = 1, Validation = 2, Test = 3, UnitTest = 4 };

inline std::uint64_t round_seed(SeedStream stream, std::uint64_t index) {
    std::uint64_t z = (static_cast<std::uint64_t>(stream) << 56) + index;
    z += 0x9E3779B97F4A7C15ULL;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

struct Scenario {
    std::string name;
    std::vector<std::string> opponents;  // agent kinds; table size is this + 1
    std::int64_t round_ms = 5000;
    bool random_latency = false;  // exponential wake-ups (the CLI's behaviour)
    double latency_ms = 100.0;

    GameConfig config(std::uint64_t seed) const {
        GameConfig c;
        c.num_players = static_cast<int>(opponents.size()) + 1;
        c.round_length_ms = round_ms;
        c.seed = seed;
        return c;
    }
    LatencyModel latency() const {
        return random_latency ? exponential_latency(latency_ms)
                              : constant_latency(static_cast<std::int64_t>(latency_ms));
    }
};

// The five lineups of bayes_benchmark, plus a table of BayesBots.
inline std::vector<Scenario> core_scenarios() {
    return {
        {"3 naive", {"naive", "naive", "naive"}},
        {"2 naive + sell", {"naive", "naive", "sell"}},
        {"naive + sell + chaos", {"naive", "sell", "chaos"}},
        {"3 sell", {"sell", "sell", "sell"}},
        {"3 chaos", {"chaos", "chaos", "chaos"}},
        {"3 bayes", {"bayes", "bayes", "bayes"}},
    };
}

using HeroFactory = std::function<std::unique_ptr<Agent>(PlayerId seat, std::uint64_t seed)>;

// Play one round with the hero in seat 0.
inline RoundResult play(const Scenario& sc, const HeroFactory& hero, std::uint64_t seed) {
    std::vector<PlayerProfile> table;
    table.push_back({hero(0, seed), sc.latency()});
    for (std::size_t i = 0; i < sc.opponents.size(); ++i) {
        const auto slot = static_cast<PlayerId>(i + 1);
        table.push_back({make_agent(sc.opponents[i], slot, seed), sc.latency()});
    }
    return run_round(sc.config(seed), table);
}

struct Outcome {
    double profit = 0.0;
    double win = 0.0;  // 1 if the hero had the top profit, split on ties
    int rejected = 0;  // hero commands the engine refused
};

inline Outcome outcome_of(const RoundResult& r) {
    Outcome o;
    o.profit = r.profit[0];
    int top = r.profit[0], ties = 0;
    for (int p : r.profit) top = std::max(top, p);
    for (int p : r.profit) ties += p == top;
    o.win = r.profit[0] == top ? 1.0 / ties : 0.0;
    for (const auto& ev : r.event_log) {
        if (ev.type == EventType::CommandRejected && ev.player_id == 0) ++o.rejected;
    }
    return o;
}

inline std::vector<Outcome> evaluate(const Scenario& sc, const HeroFactory& hero,
                                     SeedStream stream, int rounds, rl::WorkerPool& pool) {
    std::vector<Outcome> out(static_cast<std::size_t>(rounds));
    std::atomic<int> next{0};
    pool.run([&](int) {
        for (int i; (i = next.fetch_add(1)) < rounds;) {
            out[static_cast<std::size_t>(i)] = outcome_of(
                play(sc, hero, round_seed(stream, static_cast<std::uint64_t>(i))));
        }
    });
    return out;
}

struct Estimate {
    double mean = 0.0;
    double half_width = 0.0;  // 95% normal confidence interval
};

inline Estimate estimate(const std::vector<double>& v) {
    double mean = 0.0, sq = 0.0;
    for (double x : v) mean += x;
    mean /= double(v.size());
    for (double x : v) sq += (x - mean) * (x - mean);
    return {mean, 1.96 * std::sqrt(sq / double(v.size() - 1) / double(v.size()))};
}

}  // namespace figgie::arena
