#pragma once

#include <array>
#include <vector>

#include "figgie/config.hpp"
#include "figgie/rl/features.hpp"
#include "figgie/settlement.hpp"

namespace figgie::rl {

// What RlBot records at each of its decisions while a round is being played.
struct Step {
    Observation obs;
    int action = 0;
    float log_prob = 0.0f;
    int trades_before = 0;  // public trades executed before this decision
};

// The critic additionally sees hidden state (true goal, true holdings). It only
// exists during training; nothing here is reachable from RlBot.
inline constexpr int kCriticSuitExtras = 5;
inline constexpr int kCriticGlobalExtras = 1;
inline constexpr int kCriticSuitFeatures = kSuitFeatures + kCriticSuitExtras;
inline constexpr int kCriticGlobalFeatures = kGlobalFeatures + kCriticGlobalExtras;
inline constexpr int kCriticObsSize =
    kNumSuits * kCriticSuitFeatures + kCriticGlobalFeatures;

// Rewards and values are in units of this many dollars.
inline constexpr float kRewardScale = 25.0f;

struct Sample {
    Observation obs;
    std::array<float, kCriticObsSize> critic_obs{};
    int action = 0;
    float log_prob = 0.0f;
    float reward = 0.0f;
    int goal = 0;
    bool last = false;  // final decision of its round

    // Filled in by the learner.
    float value = 0.0f;
    float ret = 0.0f;
    float advantage = 0.0f;
};

// Cash plus everything `seat` would be paid if the round settled right now with
// these holdings. Mirrors settle() exactly, including remainder handling.
int settlement_value(const std::vector<SuitArray>& holdings, int seat, int cash,
                     int goal, int pot_size);

// Turn a finished round into training samples by replaying its public trades
// over the dealt hands. The reward of a step is the change in
// settlement_value() until the next decision, so rewards sum to
// (final cash - settlement value at the first decision): dense feedback whose
// total differs from profit only by a constant fixed before the bot acts.
std::vector<Sample> label_round(const std::vector<Step>& steps,
                                const RoundResult& result, int seat,
                                const GameConfig& config);

}  // namespace figgie::rl
