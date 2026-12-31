#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include "figgie/agent.hpp"
#include "figgie/rl/features.hpp"
#include "figgie/rl/suit_net.hpp"
#include "figgie/rl/trajectory.hpp"

namespace figgie {

// RlBot plays a neural policy trained with PPO (see bot/tools/train_rl.cpp).
// BayesBot's belief engine supplies the card-counting features; the network
// decides what to do with them. It sees nothing beyond PlayerView. Create a new
// instance for each round.
class RlBot final : public Agent {
public:
    struct Config {
        // Policy to play. Null uses the weights compiled into the binary.
        std::shared_ptr<const rl::SuitNet> policy;
        // 0 plays the most likely action; 1 samples the policy as trained.
        float temperature = 0.0f;
        std::uint64_t seed = 0;
        // When set, every decision is appended here (used by the trainer).
        std::vector<rl::Step>* record = nullptr;
    };

    RlBot(PlayerId id, Config cfg);

    // The policy compiled in from src/rl/rl_weights.inc. Throws
    // std::runtime_error if those weights do not fit the current network.
    static std::shared_ptr<const rl::SuitNet> embedded_policy();

    PlayerId player_id() const override { return id_; }
    std::string name() const override { return name_; }

    std::optional<Command> choose_next_command(
        const PlayerView& view,
        const std::vector<Event>& recent_events) override;

    // The network's own goal-suit prediction as of the last decision.
    const std::array<float, kNumSuits>& goal_posterior() const { return goal_; }

private:
    PlayerId id_;
    Config cfg_;
    std::mt19937_64 rng_;
    std::string name_;
    rl::FeatureEncoder encoder_;
    rl::SuitNet::Workspace ws_;
    std::array<float, kNumSuits> goal_{0.25f, 0.25f, 0.25f, 0.25f};
};

}  // namespace figgie
