#pragma once

#include <vector>

#include "figgie/command.hpp"
#include "figgie/config.hpp"
#include "figgie/player_profile.hpp"
#include "figgie/settlement.hpp"

namespace figgie {

// Run a deterministic scripted round: schedule the provided commands and
// process them in (submitted_at_ms, sequence_number) order, then settle.
RoundResult run_scripted_round(const GameConfig& config,
                               const std::vector<Command>& commands);

// Run one agent-driven round as a discrete event simulation. Each profile
// pairs an Agent with a LatencyModel that samples the agent's next wake-up
// delay in milliseconds. The runner owns one RNG (seeded from
// config.seed) and threads it through every latency sample, so a fixed
// seed yields a fully reproducible schedule. Commands are processed and
// crossing quotes matched per-event — there are no ticks.
//
// Agent player_ids must match their position in `profiles` (profiles[0]
// -> 0, profiles[1] -> 1, ...). The number of profiles must equal
// config.num_players.
RoundResult run_round(const GameConfig& config,
                      std::vector<PlayerProfile>& profiles);

}  // namespace figgie
