#pragma once

#include <array>
#include <random>

#include "figgie/rl/features.hpp"
#include "figgie/rl/mlp.hpp"
#include "figgie/types.hpp"

namespace figgie::rl {

// One MLP shared by all four suits. For suit s it sees
//     [features(s), features(partner), a + b, |a - b|, globals]
// where a and b are the two opposite-colour suits. Swapping the colours, or the
// suits inside a colour, only permutes its rows, so everything built on it is
// exactly equivariant to the symmetries of the game: the network never has to
// learn the same lesson once per suit.
class SuitNet {
public:
    SuitNet(int suit_features, int global_features, int hidden, int outputs)
        : suit_features_(suit_features),
          global_features_(global_features),
          hidden_(hidden),
          mlp_({4 * suit_features + global_features, hidden, hidden, outputs}) {}

    struct Workspace {
        Mlp::Workspace mlp;
        std::vector<float> rows;
    };

    // `obs` holds n observations of (4 * suit_features + global_features)
    // floats. Returns n * kNumSuits * outputs() floats.
    const float* forward(const float* obs, int n, Workspace& ws) const;
    void backward(const float* output_grad, int n, Workspace& ws, float* grad) const {
        mlp_.backward(output_grad, n * kNumSuits, ws.mlp, grad);
    }

    int hidden() const noexcept { return hidden_; }
    int outputs() const noexcept { return mlp_.outputs(); }
    Mlp& mlp() noexcept { return mlp_; }
    const Mlp& mlp() const noexcept { return mlp_; }

private:
    int suit_features_;
    int global_features_;
    int hidden_;
    Mlp mlp_;
};

// Per-suit policy outputs: the suit's action logits, its vote on "wait", and
// its logit for being the goal suit (an auxiliary prediction target).
inline constexpr int kWaitOutput = kSuitActions;
inline constexpr int kGoalOutput = kSuitActions + 1;
inline constexpr int kPolicyOutputs = kSuitActions + 2;

inline SuitNet make_policy_net(int hidden) {
    return SuitNet(kSuitFeatures, kGlobalFeatures, hidden, kPolicyOutputs);
}

// Log-probabilities of every action (illegal ones get -infinity) from the four
// output rows of a policy net. `temperature` divides the logits.
void action_log_probs(const float* rows, const ActionMask& legal,
                      float temperature, std::array<float, kNumActions>& log_probs);

// Softmax over the four goal logits.
std::array<float, kNumSuits> goal_probs(const float* rows);

}  // namespace figgie::rl
