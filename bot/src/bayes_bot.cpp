#include "figgie/agents/bayes_bot.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace figgie {

namespace {

constexpr double kNegInf = -std::numeric_limits<double>::infinity();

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

double sigmoid(double x) {
    return 1.0 / (1.0 + std::exp(-x));
}

}  // namespace

BayesBot::BayesBot(PlayerId id, Config cfg)
    : id_(id),
      cfg_(cfg),
      rng_(cfg.seed),
      name_("bayes:" + std::to_string(id)),
      configs_(all_valid_deck_configs()) {
    reset_beliefs();
}

void BayesBot::reset_beliefs() {
    log_hand_.fill(0.0);
    log_price_.fill(0.0);
    log_constraint_.fill(0.0);
    weights_.fill(1.0 / static_cast<double>(weights_.size()));
    hand_initialized_ = false;
    num_players_ = 0;
    cards_per_player_ = 0;
    tracks_.clear();
    last_quote_price_.clear();
    quote_sides_.clear();
    constraints_dirty_ = false;
}

void BayesBot::ensure_tracking(const PlayerView& view) {
    if (num_players_ > 0) return;
    num_players_ = std::max(2, view.public_config.num_players);
    const int total_cards = 40;
    cards_per_player_ =
        (total_cards % num_players_ == 0) ? total_cards / num_players_ : 0;
    tracks_.assign(static_cast<std::size_t>(num_players_), PlayerTrack{});
    std::array<std::array<int, 2>, kNumSuits> unseen_prices;
    for (auto& side : unseen_prices) side.fill(-1);
    last_quote_price_.assign(static_cast<std::size_t>(num_players_),
                             unseen_prices);
}

void BayesBot::seed_from_hand(const SuitArray& hand) {
    for (std::size_t i = 0; i < configs_.size(); ++i) {
        double w = 1.0;
        for (int s = 0; s < kNumSuits; ++s) {
            w *= binom(configs_[i].counts[s], hand[s]);
        }
        log_hand_[i] = (w > 0.0) ? std::log(w) : kNegInf;
    }
    hand0_ = hand;
    hand_initialized_ = true;
}

void BayesBot::apply_price_evidence(int suit_idx, double beta, double anchor,
                                    double z_floor, int price) {
    if (beta == 0.0) return;
    const double z = std::clamp(
        (static_cast<double>(price) - anchor) / cfg_.price_scale,
        std::max(z_floor, -cfg_.price_clip), cfg_.price_clip);
    const double delta = beta * z;
    const double cap = std::max(0.0, cfg_.price_total_clip);
    for (std::size_t i = 0; i < configs_.size(); ++i) {
        if (suit_to_index(goal_suit_for(configs_[i])) == suit_idx) {
            log_price_[i] = std::clamp(log_price_[i] + delta, -cap, cap);
        }
    }
}

void BayesBot::process_events(const PlayerView& view,
                              const std::vector<Event>& recent_events) {
    auto valid_player = [&](PlayerId p) {
        return p >= 0 && p < num_players_;
    };

    for (const auto& ev : recent_events) {
        switch (ev.type) {
            case EventType::OfferPlaced: {
                if (ev.quote_id) quote_sides_[*ev.quote_id] = QuoteSide::Offer;
                if (!ev.suit || !ev.player_id) break;
                const PlayerId p = *ev.player_id;
                if (p == view.self || !valid_player(p)) break;
                const int s = suit_to_index(*ev.suit);
                auto& t = tracks_[static_cast<std::size_t>(p)];
                // The engine rejects offers from non-owners, so p provably
                // holds >= 1 card of s right now.
                const int bound =
                    std::min(cards_per_player_ > 0 ? cards_per_player_ : 40,
                             t.sold[s] - t.bought[s] + 1);
                if (bound > t.min_initial[s]) {
                    t.min_initial[s] = bound;
                    constraints_dirty_ = true;
                }
                if (ev.price &&
                    last_quote_price_[static_cast<std::size_t>(p)][s][1] !=
                        *ev.price) {
                    last_quote_price_[static_cast<std::size_t>(p)][s][1] =
                        *ev.price;
                    apply_price_evidence(s, cfg_.offer_evidence,
                                         cfg_.offer_anchor,
                                         -cfg_.price_clip, *ev.price);
                }
                break;
            }
            case EventType::BidPlaced: {
                if (ev.quote_id) quote_sides_[*ev.quote_id] = QuoteSide::Bid;
                if (!ev.suit || !ev.player_id) break;
                const PlayerId p = *ev.player_id;
                if (p == view.self || !valid_player(p)) break;
                const int s = suit_to_index(*ev.suit);
                if (ev.price &&
                    last_quote_price_[static_cast<std::size_t>(p)][s][0] !=
                        *ev.price) {
                    last_quote_price_[static_cast<std::size_t>(p)][s][0] =
                        *ev.price;
                    // Floored at 0: bidding on a suit is voluntary demand,
                    // so even a cheap bid is never evidence against it.
                    apply_price_evidence(s, cfg_.bid_evidence,
                                         cfg_.bid_anchor, 0.0, *ev.price);
                }
                break;
            }
            case EventType::TradeExecuted: {
                if (!ev.suit) break;
                const int s = suit_to_index(*ev.suit);
                if (ev.seller && *ev.seller != view.self &&
                    valid_player(*ev.seller)) {
                    auto& t = tracks_[static_cast<std::size_t>(*ev.seller)];
                    t.sold[s] += 1;
                    // A player can never have sold more of a suit than it
                    // was dealt plus what it bought.
                    const int bound = std::min(
                        cards_per_player_ > 0 ? cards_per_player_ : 40,
                        t.sold[s] - t.bought[s]);
                    if (bound > t.min_initial[s]) {
                        t.min_initial[s] = bound;
                        constraints_dirty_ = true;
                    }
                }
                if (ev.buyer && *ev.buyer != view.self &&
                    valid_player(*ev.buyer)) {
                    tracks_[static_cast<std::size_t>(*ev.buyer)].bought[s] += 1;
                }
                const bool self_involved =
                    (ev.buyer && *ev.buyer == view.self) ||
                    (ev.seller && *ev.seller == view.self);
                if (!self_involved && ev.price) {
                    // Classify by the maker quote's side: a lift is buyer
                    // conviction (never bearish), a hit is seller conviction
                    // (never bullish).
                    const QuoteSide* maker = nullptr;
                    if (ev.quote_id) {
                        auto it = quote_sides_.find(*ev.quote_id);
                        if (it != quote_sides_.end()) maker = &it->second;
                    }
                    if (maker && *maker == QuoteSide::Offer) {
                        apply_price_evidence(s, cfg_.trade_evidence,
                                             cfg_.lift_anchor, 0.0,
                                             *ev.price);
                    } else if (maker && *maker == QuoteSide::Bid) {
                        const double z =
                            (static_cast<double>(*ev.price) - cfg_.hit_anchor) /
                            cfg_.price_scale;
                        if (z < 0.0) {
                            apply_price_evidence(s, cfg_.trade_evidence,
                                                 cfg_.hit_anchor,
                                                 -cfg_.price_clip, *ev.price);
                        }
                    } else {
                        apply_price_evidence(s, cfg_.trade_evidence,
                                             cfg_.trade_anchor,
                                             -cfg_.price_clip, *ev.price);
                    }
                }
                break;
            }
            default:
                break;
        }
    }
}

double BayesBot::deal_constraint_probability(
    const DeckConfig& config,
    const SuitArray& own_hand,
    const std::vector<SuitArray>& opponent_min_initial,
    int cards_per_player) {
    const int k = static_cast<int>(opponent_min_initial.size());
    // The DP state grows exponentially in the opponent count; beyond 4
    // opponents (5+ player games) the inference is disabled rather than
    // risking a pathological blow-up.
    if (k <= 0 || k > 4 || cards_per_player <= 0) return 1.0;

    std::array<int, kNumSuits> unseen{};
    int total_unseen = 0;
    for (int s = 0; s < kNumSuits; ++s) {
        unseen[s] = config.counts[s] - own_hand[s];
        if (unseen[s] < 0) return 0.0;  // hand impossible under this config
        total_unseen += unseen[s];
    }
    if (total_unseen != k * cards_per_player) return 1.0;  // uneven deal

    // Quick infeasibility checks.
    for (int s = 0; s < kNumSuits; ++s) {
        int need = 0;
        for (int p = 0; p < k; ++p) need += opponent_min_initial[p][s];
        if (need > unseen[s]) return 0.0;
    }
    for (int p = 0; p < k; ++p) {
        int need = 0;
        for (int s = 0; s < kNumSuits; ++s) need += opponent_min_initial[p][s];
        if (need > cards_per_player) return 0.0;
    }

    // DP across suits. State: cards already dealt to opponents 0..k-2 (the
    // last opponent's count is implied by the running total). Value: number
    // of card-level deals reaching that state, where each suit contributes a
    // multinomial factor for splitting its unseen cards.
    const int dim = cards_per_player + 1;
    int nstates = 1;
    for (int p = 0; p < k - 1; ++p) nstates *= dim;

    std::vector<double> f(static_cast<std::size_t>(nstates), 0.0);
    std::vector<double> g(static_cast<std::size_t>(nstates), 0.0);
    f[0] = 1.0;
    int assigned_total = 0;

    std::array<int, 4> alloc{};  // composition being enumerated (k <= 4)

    // Decode a state into the cards each opponent holds so far.
    auto decode = [&](int idx) {
        std::array<int, 4> used{};
        int used_sum = 0;
        for (int p = 0; p < k - 1; ++p) {
            used[static_cast<std::size_t>(p)] = idx % dim;
            used_sum += used[static_cast<std::size_t>(p)];
            idx /= dim;
        }
        used[static_cast<std::size_t>(k - 1)] = assigned_total - used_sum;
        return used;
    };

    constexpr int kLastSuit = kNumSuits - 1;
    for (int s = 0; s < kLastSuit; ++s) {
        const int u = unseen[s];
        std::fill(g.begin(), g.end(), 0.0);

        // Enumerate compositions of u into k parts meeting the per-player
        // minimums, with the multinomial weight folded in.
        struct Comp {
            std::array<int, 4> a;
            double weight;
        };
        std::vector<Comp> comps;
        auto gen = [&](auto&& self, int p, int remaining, double weight) -> void {
            if (p == k - 1) {
                if (remaining < opponent_min_initial[p][s]) return;
                alloc[static_cast<std::size_t>(p)] = remaining;
                comps.push_back({alloc, weight * binom(remaining, remaining)});
                return;
            }
            int rest_min = 0;
            for (int q = p + 1; q < k; ++q) rest_min += opponent_min_initial[q][s];
            for (int a = opponent_min_initial[p][s];
                 a <= remaining - rest_min; ++a) {
                alloc[static_cast<std::size_t>(p)] = a;
                self(self, p + 1, remaining - a, weight * binom(remaining, a));
            }
        };
        gen(gen, 0, u, 1.0);

        for (int idx = 0; idx < nstates; ++idx) {
            const double base = f[static_cast<std::size_t>(idx)];
            if (base <= 0.0) continue;
            const std::array<int, 4> used = decode(idx);

            for (const auto& comp : comps) {
                bool fits = true;
                for (int p = 0; p < k; ++p) {
                    if (used[static_cast<std::size_t>(p)] +
                            comp.a[static_cast<std::size_t>(p)] >
                        cards_per_player) {
                        fits = false;
                        break;
                    }
                }
                if (!fits) continue;
                int nidx = 0, mul = 1;
                for (int p = 0; p < k - 1; ++p) {
                    nidx += (used[static_cast<std::size_t>(p)] +
                             comp.a[static_cast<std::size_t>(p)]) *
                            mul;
                    mul *= dim;
                }
                g[static_cast<std::size_t>(nidx)] += base * comp.weight;
            }
        }
        f.swap(g);
        assigned_total += u;
    }

    // Last suit: every opponent must end with exactly cards_per_player, so
    // each state has a single possible completion — fill up every hand.
    double satisfying = 0.0;
    for (int idx = 0; idx < nstates; ++idx) {
        const double base = f[static_cast<std::size_t>(idx)];
        if (base <= 0.0) continue;
        const std::array<int, 4> used = decode(idx);
        double weight = 1.0;
        int remaining = unseen[kLastSuit];
        bool fits = true;
        for (int p = 0; p < k && fits; ++p) {
            const int need = cards_per_player - used[static_cast<std::size_t>(p)];
            fits = need >= opponent_min_initial[p][kLastSuit] && need <= remaining;
            weight *= binom(remaining, need);
            remaining -= need;
        }
        if (fits) satisfying += base * weight;
    }

    double total_deals = 1.0;
    int remaining = total_unseen;
    for (int p = 0; p < k; ++p) {
        total_deals *= binom(remaining, cards_per_player);
        remaining -= cards_per_player;
    }
    if (total_deals <= 0.0) return 1.0;
    return satisfying / total_deals;
}

void BayesBot::recompute_constraints() {
    if (!cfg_.ownership_inference || cards_per_player_ <= 0) {
        log_constraint_.fill(0.0);
        return;
    }
    std::vector<SuitArray> minima;
    minima.reserve(static_cast<std::size_t>(num_players_ - 1));
    for (int p = 0; p < num_players_; ++p) {
        if (p == id_) continue;
        minima.push_back(tracks_[static_cast<std::size_t>(p)].min_initial);
    }
    for (std::size_t i = 0; i < configs_.size(); ++i) {
        const double pr = deal_constraint_probability(
            configs_[i], hand0_, minima, cards_per_player_);
        log_constraint_[i] = (pr > 0.0) ? std::log(pr) : kNegInf;
    }
}

void BayesBot::compose_weights() {
    std::array<double, 12> logw{};
    double max_log = kNegInf;
    for (std::size_t i = 0; i < weights_.size(); ++i) {
        logw[i] = log_hand_[i] + log_price_[i] + log_constraint_[i];
        max_log = std::max(max_log, logw[i]);
    }
    if (!(max_log > kNegInf)) {
        // Every config eliminated (cannot happen with consistent evidence) —
        // fall back to uniform rather than NaN propagation.
        weights_.fill(1.0 / static_cast<double>(weights_.size()));
        return;
    }
    double total = 0.0;
    for (std::size_t i = 0; i < weights_.size(); ++i) {
        weights_[i] = (logw[i] > kNegInf) ? std::exp(logw[i] - max_log) : 0.0;
        total += weights_[i];
    }
    for (double& w : weights_) w /= total;
}

std::array<double, kNumSuits> BayesBot::goal_posterior() const {
    std::array<double, kNumSuits> out{};
    out.fill(0.0);
    double total = 0.0;
    for (std::size_t i = 0; i < configs_.size(); ++i) {
        out[suit_to_index(goal_suit_for(configs_[i]))] += weights_[i];
        total += weights_[i];
    }
    if (total > 0.0) {
        for (auto& v : out) v /= total;
    } else {
        out.fill(0.25);
    }
    return out;
}

Suit BayesBot::map_goal_suit() const {
    auto p = goal_posterior();
    int best = 0;
    for (int s = 1; s < kNumSuits; ++s) {
        if (p[s] > p[best]) best = s;
    }
    return index_to_suit(best);
}

BayesBot::SuitValues BayesBot::compute_values(const PlayerView& view) const {
    SuitValues v;
    v.post = goal_posterior();
    const int opponents = std::max(1, num_players_ - 1);

    for (int s = 0; s < kNumSuits; ++s) {
        const double pg = v.post[s];
        v.buy[s] = 10.0 * pg;
        v.sell[s] = 10.0 * pg;
        if (!cfg_.pot_aware || pg <= 1e-9) continue;

        // Expected goal-suit count and remaining pot conditional on s being
        // the goal.
        double num = 0.0, den = 0.0;
        for (std::size_t i = 0; i < configs_.size(); ++i) {
            if (suit_to_index(goal_suit_for(configs_[i])) != s) continue;
            num += weights_[i] * configs_[i].counts[s];
            den += weights_[i];
        }
        if (den <= 0.0) continue;
        const double e_count = num / den;
        const double rem_pot = std::max(
            0.0, static_cast<double>(view.public_config.pot_size) -
                     10.0 * e_count);
        if (rem_pot <= 0.0) continue;

        // Estimate the strongest opponent's current goal-suit holding from
        // the public lower bounds, splitting the unaccounted-for cards
        // evenly.
        const int inv = view.own_inventory[s];
        double sum_lower = 0.0, max_lower = 0.0;
        for (int p = 0; p < num_players_; ++p) {
            if (p == id_) continue;
            const auto& t = tracks_[static_cast<std::size_t>(p)];
            const double cur = std::max(
                0, t.min_initial[s] + t.bought[s] - t.sold[s]);
            sum_lower += cur;
            max_lower = std::max(max_lower, cur);
        }
        const double opp_total =
            std::max(0.0, e_count - static_cast<double>(inv));
        const double slack =
            std::max(0.0, opp_total - sum_lower) / static_cast<double>(opponents);
        const double m_hat = max_lower + slack;

        const double tau = std::max(0.05, cfg_.majority_temperature);
        auto p_win = [&](double held) {
            return sigmoid((held - m_hat) / tau);
        };
        v.buy[s] += cfg_.pot_weight * pg * rem_pot *
                    (p_win(inv + 1.0) - p_win(inv));
        v.sell[s] += cfg_.pot_weight * pg * rem_pot *
                     (p_win(inv) - p_win(inv - 1.0));
    }
    return v;
}

void BayesBot::observe(const PlayerView& view,
                       const std::vector<Event>& recent_events) {
    ensure_tracking(view);

    // One-shot fold of the dealt hand into the prior on first tick. Own
    // inventory cannot have changed before our first wake-up (we have placed
    // no quotes for anyone to trade against).
    if (!hand_initialized_) {
        seed_from_hand(view.own_inventory);
        constraints_dirty_ = true;
    }

    process_events(view, recent_events);

    if (constraints_dirty_) {
        recompute_constraints();
        constraints_dirty_ = false;
    }
    compose_weights();
}

std::optional<Command> BayesBot::choose_next_command(
    const PlayerView& view,
    const std::vector<Event>& recent_events) {
    if (view.time_remaining_ms <= 0) return std::nullopt;

    observe(view, recent_events);
    const SuitValues values = compute_values(view);

    // 1) Lift the most underpriced offer (price <= buy value - edge) we can
    //    afford.
    {
        const Quote* best = nullptr;
        double best_edge = 0.0;
        for (const auto& q : view.active_offers) {
            if (q.player_id == view.self) continue;
            if (view.cash < q.price) continue;
            const double edge =
                values.buy[suit_to_index(q.suit)] - static_cast<double>(q.price);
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

    // 2) Hit the richest bid (price >= sell value + edge) on a suit we own.
    {
        const Quote* best = nullptr;
        double best_edge = 0.0;
        for (const auto& q : view.active_bids) {
            if (q.player_id == view.self) continue;
            if (view.own_inventory[suit_to_index(q.suit)] <= 0) continue;
            const double edge =
                static_cast<double>(q.price) - values.sell[suit_to_index(q.suit)];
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

    // 3) Otherwise place a passive quote near fair value: bid for the suit
    //    with the highest buy value, offer the owned suit with the lowest
    //    sell value. Skip a side whose quote is already working at an
    //    equal-or-better price.
    if (uniform01(rng_) < cfg_.quote_probability) {
        int best_buy = 0, best_sell = -1;
        for (int s = 0; s < kNumSuits; ++s) {
            if (values.buy[s] > values.buy[best_buy]) best_buy = s;
            if (view.own_inventory[s] > 0 &&
                (best_sell < 0 || values.sell[s] < values.sell[best_sell])) {
                best_sell = s;
            }
        }

        int bid_price = static_cast<int>(
            std::floor(values.buy[best_buy] - cfg_.accept_edge));
        bid_price = std::min(bid_price, view.cash);
        bool can_bid = bid_price >= 1;
        if (can_bid) {
            for (const auto& q : view.active_bids) {
                if (q.player_id == view.self &&
                    q.suit == static_cast<Suit>(best_buy) &&
                    q.price >= bid_price) {
                    can_bid = false;
                    break;
                }
            }
        }

        int offer_price = 0;
        bool can_offer = best_sell >= 0;
        if (can_offer) {
            offer_price = std::max(1, static_cast<int>(std::ceil(
                                          values.sell[best_sell] +
                                          cfg_.accept_edge)));
            for (const auto& q : view.active_offers) {
                if (q.player_id == view.self &&
                    q.suit == static_cast<Suit>(best_sell) &&
                    q.price <= offer_price) {
                    can_offer = false;
                    break;
                }
            }
        }

        if (can_bid || can_offer) {
            const bool place_bid =
                can_bid && (!can_offer || uniform01(rng_) < 0.5);
            Command c;
            c.player_id = view.self;
            c.submitted_at_ms = view.now_ms;
            if (place_bid) {
                c.type = CommandType::PlaceBid;
                c.suit = static_cast<Suit>(best_buy);
                c.price = bid_price;
            } else {
                c.type = CommandType::PlaceOffer;
                c.suit = static_cast<Suit>(best_sell);
                c.price = offer_price;
            }
            return c;
        }
    }

    return std::nullopt;
}

}  // namespace figgie
