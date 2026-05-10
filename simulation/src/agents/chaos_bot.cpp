#include "figgie/agents/chaos_bot.hpp"

#include <algorithm>
#include <vector>

namespace figgie {

namespace {

// Pick a random index in [0, n) using rng.
std::size_t pick_index(std::mt19937_64& rng, std::size_t n) {
    std::uniform_int_distribution<std::size_t> dist(0, n - 1);
    return dist(rng);
}

double uniform01(std::mt19937_64& rng) {
    std::uniform_real_distribution<double> dist(0.0, 1.0);
    return dist(rng);
}

}  // namespace

ChaosBot::ChaosBot(PlayerId id, Config cfg)
    : id_(id), cfg_(cfg), rng_(cfg.seed), name_("chaos:" + std::to_string(id)) {}

std::optional<Command> ChaosBot::choose_next_command(
    const PlayerView& view,
    const std::vector<Event>& /*recent_events*/) {
    if (view.time_remaining_ms <= 0) return std::nullopt;
    if (uniform01(rng_) < cfg_.wait_probability) return std::nullopt;

    // Build a list of legal action kinds so we never pick something we know
    // we cannot do.
    enum class Action { PlaceBid, PlaceOffer, AcceptBid, AcceptOffer, CancelOwn };
    std::vector<Action> options;

    // PlaceBid is legal if we have any cash for a $1 bid.
    if (view.cash >= 1) options.push_back(Action::PlaceBid);

    // PlaceOffer requires owning a card of the chosen suit. We know we own
    // something iff inventory has any positive entry.
    bool owns_anything = false;
    for (int s = 0; s < kNumSuits; ++s) if (view.own_inventory[s] > 0) {
        owns_anything = true; break;
    }
    if (owns_anything) options.push_back(Action::PlaceOffer);

    // AcceptBid: there must be a bid not owned by self, on a suit we own.
    bool can_accept_bid = false;
    for (const auto& q : view.active_bids) {
        if (q.player_id == view.self) continue;
        if (view.own_inventory[suit_to_index(q.suit)] > 0) { can_accept_bid = true; break; }
    }
    if (can_accept_bid) options.push_back(Action::AcceptBid);

    // AcceptOffer: there must be an offer not owned by self that we can pay for.
    bool can_accept_offer = false;
    for (const auto& q : view.active_offers) {
        if (q.player_id == view.self) continue;
        if (view.cash >= q.price) { can_accept_offer = true; break; }
    }
    if (can_accept_offer) options.push_back(Action::AcceptOffer);

    // CancelOwn: must have an active quote of our own.
    bool has_own_quote = false;
    for (const auto& q : view.active_bids)   if (q.player_id == view.self) { has_own_quote = true; break; }
    if (!has_own_quote)
        for (const auto& q : view.active_offers) if (q.player_id == view.self) { has_own_quote = true; break; }
    if (has_own_quote) options.push_back(Action::CancelOwn);

    if (options.empty()) return std::nullopt;

    Action choice = options[pick_index(rng_, options.size())];

    Command c;
    c.player_id = view.self;
    c.submitted_at_ms = view.now_ms;

    switch (choice) {
        case Action::PlaceBid: {
            c.type = CommandType::PlaceBid;
            c.suit = static_cast<Suit>(pick_index(rng_, kNumSuits));
            int max = std::min(cfg_.max_price, view.cash);
            std::uniform_int_distribution<int> p(1, std::max(1, max));
            c.price = p(rng_);
            return c;
        }
        case Action::PlaceOffer: {
            c.type = CommandType::PlaceOffer;
            // Pick a suit we own.
            std::vector<int> owned;
            for (int s = 0; s < kNumSuits; ++s)
                if (view.own_inventory[s] > 0) owned.push_back(s);
            int suit_idx = owned[pick_index(rng_, owned.size())];
            c.suit = static_cast<Suit>(suit_idx);
            std::uniform_int_distribution<int> p(1, cfg_.max_price);
            c.price = p(rng_);
            return c;
        }
        case Action::AcceptBid: {
            std::vector<Quote> candidates;
            for (const auto& q : view.active_bids) {
                if (q.player_id == view.self) continue;
                if (view.own_inventory[suit_to_index(q.suit)] > 0) candidates.push_back(q);
            }
            const Quote& q = candidates[pick_index(rng_, candidates.size())];
            c.type = CommandType::AcceptBid;
            c.quote_id = q.id;
            return c;
        }
        case Action::AcceptOffer: {
            std::vector<Quote> candidates;
            for (const auto& q : view.active_offers) {
                if (q.player_id == view.self) continue;
                if (view.cash >= q.price) candidates.push_back(q);
            }
            const Quote& q = candidates[pick_index(rng_, candidates.size())];
            c.type = CommandType::AcceptOffer;
            c.quote_id = q.id;
            return c;
        }
        case Action::CancelOwn: {
            std::vector<Quote> own;
            for (const auto& q : view.active_bids)   if (q.player_id == view.self) own.push_back(q);
            for (const auto& q : view.active_offers) if (q.player_id == view.self) own.push_back(q);
            const Quote& q = own[pick_index(rng_, own.size())];
            c.type = CommandType::CancelQuote;
            c.quote_id = q.id;
            return c;
        }
    }
    return std::nullopt;
}

}  // namespace figgie
