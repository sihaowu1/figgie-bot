#pragma once

#include <array>
#include <cstdint>
#include <random>
#include <string>
#include <unordered_map>
#include <vector>

#include "figgie/agent.hpp"
#include "figgie/deck.hpp"

namespace figgie {

// BayesBot maintains a posterior over the 12 valid deck configurations and
// fuses three independent sources of evidence:
//
//   1. Hand likelihood: the dealt hand scored with a multivariate
//      hypergeometric mass under each config (one-shot, on first tick).
//
//   2. Ownership inference ("card counting"): the engine validates that a
//      player placing an offer or selling a card actually owns one, so every
//      observed OfferPlaced / sale is *hard* proof of ownership at that
//      moment, independent of the opponent's strategy. The bot tracks each
//      opponent's net buys/sells per suit, derives a lower bound on each
//      opponent's dealt holding, and scores each config by the exact
//      probability that a uniform deal satisfies all bounds (computed with a
//      DP over per-suit allocations).
//
//   3. Price evidence: quote and trade prices carry the *opinions* of other
//      players. A cheap ask on suit X says the seller thinks X is junk; a
//      rich bid or a trade at a high price says some buyer thinks X is the
//      goal. Each priced observation applies a log-linear update
//      exp(beta * clamp((price - anchor) / scale)) to configs whose goal is
//      the observed suit. Repeated quotes at an unchanged price are counted
//      once.
//
// Valuation is pot-aware: a card of suit s is worth
//   10 * P(goal = s)  +  P(goal = s) * E[remaining pot | goal = s] *
//                        (marginal change in majority-win probability),
// where the majority-win probability is a logistic in (own count - estimated
// max opponent count), the latter estimated from the ownership lower bounds.
// This makes the bot chase the majority pot (100-120 of the 200 pot) instead
// of capping its valuation at the $10 per-card payout.
//
// Action selection keeps the threshold structure of NaiveBot (lift cheap
// offers, hit rich bids, otherwise quote passively) but evaluates against
// the pot-aware values and avoids stacking duplicate quotes.
class BayesBot final : public Agent {
public:
    struct Config {
        // Edge in dollars required to aggressively lift an offer or hit a bid.
        double accept_edge = 0.5;
        // Probability of placing a passive quote when no aggressive trade is
        // available this tick. High by default: the book clears after every
        // trade, so persistent re-quoting is how passive flow gets done.
        double quote_probability = 0.6;

        // --- Price evidence (log-linear updates on the goal marginal). ---
        // Each priced observation on suit s applies
        //   log-weight += beta * clamp((price - anchor) / scale, lo, hi)
        // to configs whose goal is s. Anchors differ per channel because the
        // channels mean different things: a *bid* is voluntary demand (the
        // suit choice itself is bullish, so the anchor is low and the
        // evidence is floored at zero — a cheap bid is not bearish), an
        // *ask* prices the seller's opinion symmetrically (cheap ask = the
        // seller thinks junk), and a *trade* records what a buyer actually
        // paid. Betas are kept small so random (chaos) flow stays
        // low-variance noise instead of swamping the hand evidence.
        double offer_evidence = 0.25;   // 0 disables
        double bid_evidence = 0.25;     // 0 disables
        double trade_evidence = 0.30;   // 0 disables
        double offer_anchor = 5.0;
        double bid_anchor = 2.5;
        // Trades are classified by the maker quote's side: a *lift* (buyer
        // accepted an ask) is buyer conviction and is never bearish; a *hit*
        // (seller accepted a bid) is seller conviction and is never bullish.
        // trade_anchor is the symmetric fallback when the maker side is
        // unknown.
        double lift_anchor = 3.0;
        double hit_anchor = 6.0;
        double trade_anchor = 4.0;
        // Dollars per unit of evidence (z = (price - anchor) / scale).
        double price_scale = 5.0;
        // |z| is clamped here so one absurd price cannot dominate the
        // posterior. Bids are additionally floored at 0 (never bearish).
        double price_clip = 1.0;
        // Cap on the *accumulated* price evidence per deck config (in log
        // space). Informed flow pushes consistently in one direction and
        // saturates the cap quickly; random flow is a bounded random walk,
        // so noisy markets cannot drown out the hand and ownership
        // evidence.
        double price_total_clip = 1.2;

        // --- Ownership (card-counting) inference. ---
        bool ownership_inference = true;

        // --- Pot-aware valuation. ---
        bool pot_aware = true;
        // Scales the pot term of the fair value (1.0 = full expected value).
        double pot_weight = 1.0;
        // Softness of the logistic majority-win model, in cards.
        double majority_temperature = 0.8;

        // RNG seed for passive-quote coin flips.
        std::uint64_t seed = 0;

        // The pre-price-awareness configuration: hand-only inference and
        // 10 * P(goal) valuation, matching the original BayesBot defaults.
        // Used as the baseline in benchmarks and tests.
        static Config legacy() {
            Config c;
            c.quote_probability = 0.20;
            c.offer_evidence = 0.0;
            c.bid_evidence = 0.0;
            c.trade_evidence = 0.0;
            c.ownership_inference = false;
            c.pot_aware = false;
            return c;
        }
    };

    BayesBot(PlayerId id, Config cfg);

    PlayerId player_id() const override { return id_; }
    std::string name() const override { return name_; }

    std::optional<Command> choose_next_command(
        const PlayerView& view,
        const std::vector<Event>& recent_events) override;

    // Per-player public trading record and the derived lower bound on the
    // player's dealt holding per suit.
    struct PlayerTrack {
        SuitArray bought{};
        SuitArray sold{};
        SuitArray min_initial{};
    };

    // Fold everything seen since the last call into the posterior without
    // choosing an action. choose_next_command() starts with this; agents that
    // want the beliefs but not the strategy (RlBot) call it directly. Must be
    // called once per wake-up with the events emitted since the previous one.
    void observe(const PlayerView& view, const std::vector<Event>& recent_events);

    // Pot-aware marginal values for buying / selling one card of each suit.
    struct SuitValues {
        std::array<double, kNumSuits> buy{};
        std::array<double, kNumSuits> sell{};
        std::array<double, kNumSuits> post{};
    };
    SuitValues compute_values(const PlayerView& view) const;

    // Indexed by player id; empty until the first observe(). The entry for
    // this bot itself is never updated.
    const std::vector<PlayerTrack>& tracks() const { return tracks_; }

    // Posterior over all_valid_deck_configs(), in that order.
    const std::array<double, 12>& config_posterior() const { return weights_; }

    // Inspection helpers for tests/benchmarks.
    std::array<double, kNumSuits> goal_posterior() const;
    Suit map_goal_suit() const;

    // Clear all evidence and return to the uniform prior. Constructor calls
    // this; callers can also invoke it manually if they reuse one instance
    // across rounds.
    void reset_beliefs();

    // Probability that a uniform deal of the cards not in `own_hand` (under
    // `config`) gives every opponent at least `opponent_min_initial[p][s]`
    // cards of each suit s, where every opponent receives exactly
    // `cards_per_player` cards. Returns 1.0 when the inference is not
    // applicable (uneven hand sizes / too many opponents) so it degrades to
    // a no-op likelihood. Exposed for direct testing against Monte Carlo.
    static double deal_constraint_probability(
        const DeckConfig& config,
        const SuitArray& own_hand,
        const std::vector<SuitArray>& opponent_min_initial,
        int cards_per_player);

private:
    void ensure_tracking(const PlayerView& view);
    void seed_from_hand(const SuitArray& hand);
    void process_events(const PlayerView& view,
                        const std::vector<Event>& recent_events);
    void apply_price_evidence(int suit_idx, double beta, double anchor,
                              double z_floor, int price);
    void recompute_constraints();
    void compose_weights();

    PlayerId id_;
    Config cfg_;
    std::mt19937_64 rng_;
    std::string name_;

    std::vector<DeckConfig> configs_;

    // Log-likelihood components per config; weights_ is their normalized
    // composition. Kept separate so the ownership likelihood can be
    // recomputed from scratch when a bound tightens while the accumulated
    // price evidence is preserved.
    std::array<double, 12> log_hand_{};
    std::array<double, 12> log_price_{};
    std::array<double, 12> log_constraint_{};
    std::array<double, 12> weights_{};

    // Dealt hand captured on the first tick (own inventory cannot change
    // before the bot's first wake-up).
    SuitArray hand0_{};
    bool hand_initialized_ = false;

    int num_players_ = 0;
    int cards_per_player_ = 0;  // 0 when ownership inference is inapplicable
    std::vector<PlayerTrack> tracks_;
    // Side of every quote seen this round, so a trade can be classified as a
    // lift (maker was an offer) or a hit (maker was a bid).
    std::unordered_map<QuoteId, QuoteSide> quote_sides_;
    // Last observed quote price per (player, suit, side) for the
    // repeated-quote filter. -1 = never seen.
    std::vector<std::array<std::array<int, 2>, kNumSuits>> last_quote_price_;

    bool constraints_dirty_ = false;
};

}  // namespace figgie
