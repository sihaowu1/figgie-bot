#include "figgie/rl/trajectory.hpp"

#include <algorithm>
#include <stdexcept>

namespace figgie::rl {

int settlement_value(const std::vector<SuitArray>& holdings, int seat, int cash,
                     int goal, int pot_size) {
    int total = 0, most = 0;
    for (const auto& h : holdings) {
        total += h[goal];
        most = std::max(most, h[goal]);
    }
    const int held = holdings[static_cast<std::size_t>(seat)][goal];
    int value = cash + 10 * held;
    if (most > 0 && held == most) {
        int winners = 0, rank = 0;
        for (std::size_t p = 0; p < holdings.size(); ++p) {
            if (holdings[p][goal] != most) continue;
            if (static_cast<int>(p) < seat) ++rank;
            ++winners;
        }
        const int rest = std::max(0, pot_size - 10 * total);
        value += rest / winners + (rank < rest % winners ? 1 : 0);
    }
    return value;
}

std::vector<Sample> label_round(const std::vector<Step>& steps,
                                const RoundResult& result, int seat,
                                const GameConfig& config) {
    std::vector<SuitArray> holdings(static_cast<std::size_t>(config.num_players));
    for (const auto& ev : result.event_log) {
        if (ev.type == EventType::PrivateHandDealt) {
            holdings[static_cast<std::size_t>(*ev.player_id)] = *ev.dealt_hand;
        }
    }
    const int goal = suit_to_index(result.goal_suit);
    int cash = config.starting_cash;
    std::size_t applied = 0;
    auto advance_to = [&](std::size_t n) {
        if (n > result.trade_history.size() || n < applied) {
            throw std::logic_error("label_round: trajectory does not match round");
        }
        for (; applied < n; ++applied) {
            const Trade& t = result.trade_history[applied];
            const int s = suit_to_index(t.suit);
            ++holdings[static_cast<std::size_t>(t.buyer)][s];
            --holdings[static_cast<std::size_t>(t.seller)][s];
            if (t.buyer == seat) cash -= t.price;
            if (t.seller == seat) cash += t.price;
        }
    };

    std::vector<Sample> samples(steps.size());
    int previous_value = 0;
    for (std::size_t i = 0; i < steps.size(); ++i) {
        const Step& step = steps[i];
        advance_to(static_cast<std::size_t>(step.trades_before));
        const int value = settlement_value(holdings, seat, cash, goal, config.pot_size);
        if (i > 0) samples[i - 1].reward = float(value - previous_value) / kRewardScale;
        previous_value = value;

        Sample& out = samples[i];
        out.obs = step.obs;
        out.action = step.action;
        out.log_prob = step.log_prob;
        out.goal = goal;

        float* c = out.critic_obs.data();
        const float* x = step.obs.x.data();
        for (int s = 0; s < kNumSuits; ++s) {
            int most = 0, second = 0;
            for (int p = 0; p < config.num_players; ++p) {
                if (p == seat) continue;
                const int h = holdings[static_cast<std::size_t>(p)][s];
                if (h > most) { second = most; most = h; }
                else second = std::max(second, h);
            }
            const int own = holdings[static_cast<std::size_t>(seat)][s];
            c = std::copy_n(x + s * kSuitFeatures, kSuitFeatures, c);
            *c++ = s == goal ? 1.0f : 0.0f;
            *c++ = float(result.deck_config.counts[s] - 10) * 0.5f;
            *c++ = float(most) * 0.1f;
            *c++ = float(second) * 0.1f;
            // Only the goal suit's race for the majority matters.
            *c++ = s == goal ? float(own - most) * 0.2f : 0.0f;
        }
        c = std::copy_n(x + kNumSuits * kSuitFeatures, kGlobalFeatures, c);
        *c++ = float(value - cash) / 100.0f;
    }
    if (!samples.empty()) {
        const int final_cash = result.final_cash[static_cast<std::size_t>(seat)];
        samples.back().reward = float(final_cash - previous_value) / kRewardScale;
        samples.back().last = true;
    }
    return samples;
}

}  // namespace figgie::rl
