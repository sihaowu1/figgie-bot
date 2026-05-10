#pragma once

#include <memory>
#include <vector>

#include "figgie/agent.hpp"
#include "figgie/command.hpp"
#include "figgie/config.hpp"
#include "figgie/settlement.hpp"

namespace figgie {

// Run a deterministic scripted round: schedule the provided commands and
// process them in (submitted_at_ms, sequence_number) order, then settle.
RoundResult run_scripted_round(const GameConfig& config,
                               const std::vector<Command>& commands);

// Run one agent-driven round. Each `tick_ms`, the runner polls every agent
// in order and schedules any commands they return. Commands at the same
// tick are processed in agent-order (via increasing sequence_number).
//
// Agent player_ids must match their position in `agents` (agents[0] -> 0,
// agents[1] -> 1, ...). The number of agents must equal config.num_players.
RoundResult run_round(const GameConfig& config,
                      std::vector<std::unique_ptr<Agent>>& agents,
                      std::int64_t tick_ms = 50);

}  // namespace figgie
