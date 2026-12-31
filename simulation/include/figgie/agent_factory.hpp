#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "figgie/agent.hpp"
#include "figgie/types.hpp"

namespace figgie {

// Construct an agent of the given kind ("chaos", "sell", "naive", "bayes",
// "rl") for the
// given player slot. The seed_mix is xor'ed into the agent's RNG seed so
// that callers can derive distinct streams from a single base seed.
//
// Throws std::invalid_argument if the kind is unknown.
std::unique_ptr<Agent> make_agent(std::string_view kind,
                                  PlayerId slot,
                                  std::uint64_t seed_mix);

// Names of every kind accepted by make_agent. Order is stable and used as
// the menu for the spectator UI.
const std::vector<std::string>& available_agent_kinds();

}  // namespace figgie
