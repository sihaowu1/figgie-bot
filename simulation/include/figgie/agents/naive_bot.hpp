#pragma once

#include <array>
#include <cstdint>
#include <random>
#include <string>

#include "figgie/agent.hpp"

namespace figgie {

// NaiveBot infers the goal-suit posterior from its own hand alone, then
// trades against fair value with a configurable edge.
//
// Procedure:
//   1. Enumerate all valid deck configs (12 of them).
//   2. Likelihood of seeing my hand under each config is the multivariate
//      hypergeometric mass C(c1,h1)*C(c2,h2)*C(c3,h3)*C(c4,h4).
//   3. Posterior P(config | hand) = likelihood * uniform prior, normalized.
//   4. P(suit is goal) = sum of P(config | hand) over configs whose
//      goal_suit_for(...) equals that suit.
//   5. fair[suit] = 10 * P(suit is goal).
//   6. Accept offers where price <= fair - edge.
//   7. Accept bids where price >= fair + edge if it owns >=1 of that suit.
//   8. Otherwise occasionally place a bid or offer near fair value.
class NaiveBot final : public Agent {
public:
    struct Config {
        // Edge in dollars used to decide aggressive accepts.
        double accept_edge = 0.5;
        // Probability of placing a passive quote when there is no aggressive
        // trade to take.
        double quote_probability = 0.20;
        // RNG seed.
        std::uint64_t seed = 0;
    };

    NaiveBot(PlayerId id, Config cfg);

    PlayerId player_id() const override { return id_; }
    std::string name() const override { return name_; }

    std::optional<Command> choose_next_command(
        const PlayerView& view,
        const std::vector<Event>& recent_events) override;

    // Exposed for tests: P(suit is goal) given the bot's own hand.
    std::array<double, kNumSuits> goal_probabilities(const SuitArray& hand) const;
    // Exposed for tests: 10 * P(suit is goal).
    std::array<double, kNumSuits> fair_values(const SuitArray& hand) const;

private:
    PlayerId id_;
    Config cfg_;
    std::mt19937_64 rng_;
    std::string name_;
};

}  // namespace figgie
