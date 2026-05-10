#include "figgie/agents/naive_bot.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

#include "figgie/deck.hpp"

namespace figgie {

namespace {

// Binomial coefficient C(n, k). Returns 0 when k < 0 or k > n.
double binom(int n, int k) {
    if (k < 0 || k > n) return 0.0;
    if (k == 0 || k == n) return 1.0;
    if (k > n - k) k = n - k;
    double r = 1.0;
    for (int i = 1; i <= k; ++i) {
        r *= static_cast<double>(n - (k - i));
        r /= static_cast<double>(i);
    }
    return r;
}

double uniform01(std::mt19937_64& rng) {
    std::uniform_real_distribution<double> dist(0.0, 1.0);
    return dist(rng);
}

}  // namespace

NaiveBot::NaiveBot(PlayerId id, Config cfg)
    : id_(id), cfg_(cfg), rng_(cfg.seed), name_("naive:" + std::to_string(id)) {}

std::array<double, kNumSuits> NaiveBot::goal_probabilities(const SuitArray& hand) const {
    auto configs = all_valid_deck_configs();
    std::vector<double> weights;
    weights.reserve(configs.size());
    double total = 0.0;
    for (const auto& cfg : configs) {
        double w = 1.0;
        for (int s = 0; s < kNumSuits; ++s) {
            w *= binom(cfg.counts[s], hand[s]);
        }
        weights.push_back(w);
        total += w;
    }
    std::array<double, kNumSuits> out{};
    out.fill(0.0);
    if (total <= 0.0) {
        // Degenerate (impossible hand). Fall back to uniform.
        for (int s = 0; s < kNumSuits; ++s) out[s] = 0.25;
        return out;
    }
    for (std::size_t i = 0; i < configs.size(); ++i) {
        double p = weights[i] / total;
        Suit goal = goal_suit_for(configs[i]);
        out[suit_to_index(goal)] += p;
    }
    return out;
}

std::array<double, kNumSuits> NaiveBot::fair_values(const SuitArray& hand) const {
    auto p = goal_probabilities(hand);
    for (auto& v : p) v *= 10.0;
    return p;
}

std::optional<Command> NaiveBot::choose_next_command(
    const PlayerView& view,
    const std::vector<Event>& /*recent_events*/) {
    if (view.time_remaining_ms <= 0) return std::nullopt;

    auto fair = fair_values(view.own_inventory);

    // 1) Look for an offer to lift (price < fair - edge) on a suit we can
    //    afford. Pick the offer with the largest expected edge.
    {
        const Quote* best = nullptr;
        double best_edge = 0.0;
        for (const auto& q : view.active_offers) {
            if (q.player_id == view.self) continue;
            if (view.cash < q.price) continue;
            double edge = fair[suit_to_index(q.suit)] - static_cast<double>(q.price);
            if (edge >= cfg_.accept_edge && edge > best_edge) {
                best = &q;
                best_edge = edge;
            }
        }
        if (best) {
            Command c;
            c.player_id = view.self;
            c.type = CommandType::AcceptOffer;
            c.quote_id = best->id;
            c.submitted_at_ms = view.now_ms;
            return c;
        }
    }

    // 2) Look for a bid to hit (price > fair + edge) on a suit we own.
    {
        const Quote* best = nullptr;
        double best_edge = 0.0;
        for (const auto& q : view.active_bids) {
            if (q.player_id == view.self) continue;
            if (view.own_inventory[suit_to_index(q.suit)] <= 0) continue;
            double edge = static_cast<double>(q.price) - fair[suit_to_index(q.suit)];
            if (edge >= cfg_.accept_edge && edge > best_edge) {
                best = &q;
                best_edge = edge;
            }
        }
        if (best) {
            Command c;
            c.player_id = view.self;
            c.type = CommandType::AcceptBid;
            c.quote_id = best->id;
            c.submitted_at_ms = view.now_ms;
            return c;
        }
    }

    // 3) Otherwise occasionally place a passive quote near fair value.
    if (uniform01(rng_) < cfg_.quote_probability) {
        // Choose the suit with the highest goal probability for a bid, and
        // the lowest for an offer (sell things we don't think are goal).
        int best_buy = 0, best_sell = 0;
        double best_buy_p = -1.0, best_sell_p = 2.0;
        for (int s = 0; s < kNumSuits; ++s) {
            if (fair[s] / 10.0 > best_buy_p) {
                best_buy_p = fair[s] / 10.0;
                best_buy = s;
            }
            if (view.own_inventory[s] > 0 && fair[s] / 10.0 < best_sell_p) {
                best_sell_p = fair[s] / 10.0;
                best_sell = s;
            }
        }

        // Coin-flip between bid and offer when both are feasible.
        bool can_bid   = view.cash >= 1;
        bool can_offer = best_sell_p < 2.0;  // we own at least one card
        bool place_bid = can_bid && (!can_offer || uniform01(rng_) < 0.5);

        Command c;
        c.player_id = view.self;
        c.submitted_at_ms = view.now_ms;
        if (place_bid) {
            int price = std::max(1, static_cast<int>(std::floor(fair[best_buy] - cfg_.accept_edge)));
            price = std::min(price, view.cash);
            if (price <= 0) return std::nullopt;
            c.type = CommandType::PlaceBid;
            c.suit = static_cast<Suit>(best_buy);
            c.price = price;
            return c;
        }
        if (can_offer) {
            int price = static_cast<int>(std::ceil(fair[best_sell] + cfg_.accept_edge));
            if (price <= 0) price = 1;
            c.type = CommandType::PlaceOffer;
            c.suit = static_cast<Suit>(best_sell);
            c.price = price;
            return c;
        }
    }
    return std::nullopt;
}

}  // namespace figgie
