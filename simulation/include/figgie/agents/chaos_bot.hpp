#pragma once

#include <cstdint>
#include <random>
#include <string>

#include "figgie/agent.hpp"

namespace figgie {

// ChaosBot is a randomized agent that picks legal-when-possible actions
// uniformly at random: wait, place a bid, place an offer, accept an active
// quote, or cancel one of its own quotes. It only consults PlayerView and
// is fully deterministic given its seed.
class ChaosBot final : public Agent {
public:
    struct Config {
        // Probability of returning std::nullopt (no command) on each call.
        double wait_probability = 0.30;
        // Maximum price ChaosBot will quote on either side.
        int max_price = 12;
        // RNG seed.
        std::uint64_t seed = 0;
    };

    ChaosBot(PlayerId id, Config cfg);

    PlayerId player_id() const override { return id_; }
    std::string name() const override { return name_; }

    std::optional<Command> choose_next_command(
        const PlayerView& view,
        const std::vector<Event>& recent_events) override;

private:
    PlayerId id_;
    Config cfg_;
    std::mt19937_64 rng_;
    std::string name_;
};

}  // namespace figgie
