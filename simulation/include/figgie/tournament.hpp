#pragma once

#include <cstdint>
#include <vector>

#include "figgie/command.hpp"
#include "figgie/config.hpp"
#include "figgie/settlement.hpp"

namespace figgie {

struct TournamentResult {
    int num_rounds = 0;
    std::vector<double> average_profit_by_player;
    std::vector<double> stddev_profit_by_player;
    std::int64_t total_trades = 0;
    std::int64_t total_rejections = 0;

    // Per-round results, in order. Useful for debugging and tests.
    std::vector<RoundResult> rounds;
};

// Run `num_rounds` rounds. Each round seeds its RNG deterministically from
// `config.seed` plus the round index. Since real agents are not implemented
// yet, each round runs with no scheduled commands.
TournamentResult run_tournament(const GameConfig& config, int num_rounds);

// Run `num_rounds` rounds where each round receives the same scripted
// command list. This is mainly used to demonstrate determinism.
TournamentResult run_scripted_tournament(const GameConfig& config,
                                         int num_rounds,
                                         const std::vector<Command>& script);

}  // namespace figgie
