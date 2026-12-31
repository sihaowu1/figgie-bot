#include "figgie/rl/suit_net.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace figgie::rl {

const float* SuitNet::forward(const float* obs, int n, Workspace& ws) const {
    // Suit indices pair up by colour: {0,1} red, {2,3} black.
    static_assert(same_color_partner(Suit::Hearts) == Suit::Diamonds &&
                  same_color_partner(Suit::Clubs) == Suit::Spades);
    const int f = suit_features_;
    const int obs_size = kNumSuits * f + global_features_;
    const int row_size = mlp_.inputs();
    ws.rows.resize(static_cast<std::size_t>(n) * kNumSuits * row_size);

    float* out = ws.rows.data();
    for (int i = 0; i < n; ++i) {
        const float* x = obs + static_cast<std::ptrdiff_t>(i) * obs_size;
        const float* globals = x + kNumSuits * f;
        for (int s = 0; s < kNumSuits; ++s) {
            const float* a = x + (s ^ 2) * f;
            const float* b = x + (s ^ 3) * f;
            out = std::copy_n(x + s * f, f, out);
            out = std::copy_n(x + (s ^ 1) * f, f, out);
            for (int j = 0; j < f; ++j) *out++ = a[j] + b[j];
            for (int j = 0; j < f; ++j) *out++ = std::fabs(a[j] - b[j]);
            out = std::copy_n(globals, global_features_, out);
        }
    }
    return mlp_.forward(ws.rows.data(), n * kNumSuits, ws.mlp);
}

void action_log_probs(const float* rows, const ActionMask& legal,
                      float temperature, std::array<float, kNumActions>& log_probs) {
    constexpr float kNegInf = -std::numeric_limits<float>::infinity();
    const float inv_t = 1.0f / temperature;

    float wait = 0.0f;
    for (int s = 0; s < kNumSuits; ++s) wait += rows[s * kPolicyOutputs + kWaitOutput];
    log_probs[0] = inv_t * wait / kNumSuits;  // waiting is always legal
    float top = log_probs[0];
    for (int s = 0; s < kNumSuits; ++s) {
        for (int a = 0; a < kSuitActions; ++a) {
            const int idx = action_index(s, a);
            const bool ok = legal[static_cast<std::size_t>(idx)];
            log_probs[idx] = ok ? inv_t * rows[s * kPolicyOutputs + a] : kNegInf;
            if (ok) top = std::max(top, log_probs[idx]);
        }
    }
    double total = 0.0;
    for (int i = 0; i < kNumActions; ++i) {
        if (legal[static_cast<std::size_t>(i)]) total += std::exp(double(log_probs[i] - top));
    }
    const float log_z = top + static_cast<float>(std::log(total));
    for (int i = 0; i < kNumActions; ++i) {
        if (legal[static_cast<std::size_t>(i)]) log_probs[i] -= log_z;
    }
}

std::array<float, kNumSuits> goal_probs(const float* rows) {
    std::array<float, kNumSuits> p{};
    float top = rows[kGoalOutput];
    for (int s = 1; s < kNumSuits; ++s) top = std::max(top, rows[s * kPolicyOutputs + kGoalOutput]);
    float total = 0.0f;
    for (int s = 0; s < kNumSuits; ++s) {
        p[s] = std::exp(rows[s * kPolicyOutputs + kGoalOutput] - top);
        total += p[s];
    }
    for (float& v : p) v /= total;
    return p;
}

}  // namespace figgie::rl
