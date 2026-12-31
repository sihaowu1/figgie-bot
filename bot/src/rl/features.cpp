#include "figgie/rl/features.hpp"

#include <algorithm>
#include <cmath>

#include "figgie/deck.hpp"

namespace figgie::rl {

namespace {

constexpr float kPriceScale = 1.0f / 20.0f;
constexpr float kCardScale = 1.0f / 10.0f;

float price_feature(double price) {
    return std::clamp(static_cast<float>(price) * kPriceScale, -3.0f, 3.0f);
}

float mean_price(double sum, int n) {
    return n > 0 ? price_feature(sum / n) : 0.0f;
}

float log_count(int n) { return 0.3f * std::log1p(static_cast<float>(n)); }

// Best resting quotes per suit, split into ours and theirs.
struct Book {
    std::array<const Quote*, kNumSuits> opp_bid{}, opp_offer{}, own_bid{}, own_offer{};

    explicit Book(const PlayerView& view) {
        for (const auto& q : view.active_bids) {
            auto& slot = (q.player_id == view.self ? own_bid
                                                   : opp_bid)[suit_to_index(q.suit)];
            if (!slot || q.price > slot->price) slot = &q;
        }
        for (const auto& q : view.active_offers) {
            auto& slot = (q.player_id == view.self ? own_offer
                                                   : opp_offer)[suit_to_index(q.suit)];
            if (!slot || q.price < slot->price) slot = &q;
        }
    }
};

ActionMask legal_actions(const PlayerView& view, const Book& book) {
    ActionMask legal;
    legal.set(0);
    for (int s = 0; s < kNumSuits; ++s) {
        const bool own_card = view.own_inventory[s] > 0;
        const Quote* opp_bid = book.opp_bid[s];
        const Quote* opp_offer = book.opp_offer[s];
        const Quote* own_bid = book.own_bid[s];
        const Quote* own_offer = book.own_offer[s];

        if (opp_offer && view.cash >= opp_offer->price)
            legal.set(action_index(s, kLiftOffer));
        if (opp_bid && own_card) legal.set(action_index(s, kHitBid));
        if (own_bid) legal.set(action_index(s, kCancelBid));
        if (own_offer) legal.set(action_index(s, kCancelOffer));

        for (int i = 0; i < kPrices; ++i) {
            const int price = kPriceLadder[i];
            // Besides the engine's own rules, drop quotes that are pointless:
            // no improvement on our working quote, crossing ourselves, or
            // crossing the market (that is what lift/hit are for).
            if (view.cash >= price && !(own_bid && own_bid->price >= price) &&
                !(own_offer && own_offer->price <= price) &&
                !(opp_offer && opp_offer->price <= price)) {
                legal.set(action_index(s, kFirstBid + i));
            }
            if (own_card && !(own_offer && own_offer->price <= price) &&
                !(own_bid && own_bid->price >= price) &&
                !(opp_bid && opp_bid->price >= price)) {
                legal.set(action_index(s, kFirstOffer + i));
            }
        }
    }
    return legal;
}

}  // namespace

FeatureEncoder::FeatureEncoder(PlayerId self)
    : self_(self), belief_(self, BayesBot::Config{}),
      configs_(all_valid_deck_configs()) {}

void FeatureEncoder::record(const std::vector<Event>& recent_events) {
    for (const auto& ev : recent_events) {
        const bool own = ev.player_id && *ev.player_id == self_;
        switch (ev.type) {
            case EventType::BidPlaced: {
                if (own || !ev.suit || !ev.price) break;
                auto& f = flow_[suit_to_index(*ev.suit)];
                ++f.opp_bids;
                f.opp_bid_sum += *ev.price;
                f.opp_max_bid = std::max(f.opp_max_bid, *ev.price);
                ++opp_bids_;
                break;
            }
            case EventType::OfferPlaced: {
                if (own || !ev.suit || !ev.price) break;
                auto& f = flow_[suit_to_index(*ev.suit)];
                ++f.opp_offers;
                f.opp_offer_sum += *ev.price;
                ++opp_offers_;
                break;
            }
            case EventType::QuoteCancelled:
                if (!own) ++opp_cancels_;
                break;
            case EventType::TradeExecuted: {
                if (!ev.suit || !ev.price) break;
                auto& f = flow_[suit_to_index(*ev.suit)];
                ++f.trades;
                f.last_trade_price = *ev.price;
                f.trade_price_sum += *ev.price;
                ++trades_;
                if ((ev.buyer && *ev.buyer == self_) ||
                    (ev.seller && *ev.seller == self_)) {
                    ++own_trades_;
                }
                break;
            }
            default:
                break;
        }
    }
}

Observation FeatureEncoder::encode(const PlayerView& view,
                                   const std::vector<Event>& recent_events) {
    belief_.observe(view, recent_events);
    record(recent_events);
    ++wakes_;
    if (!dealt_known_) {
        dealt_ = view.own_inventory;
        dealt_known_ = true;
    }

    const auto values = belief_.compute_values(view);
    const auto& tracks = belief_.tracks();
    const auto& post = belief_.config_posterior();
    const Book book(view);

    Observation obs;
    obs.legal = legal_actions(view, book);

    int own_cards = 0;
    for (int s = 0; s < kNumSuits; ++s) {
        own_cards += view.own_inventory[s];

        double p_short = 0.0;  // P(this is the 8-card suit)
        for (std::size_t i = 0; i < configs_.size(); ++i) {
            if (configs_[i].counts[s] == 8) p_short += post[i];
        }
        int max_lower = 0, sum_lower = 0, max_net = 0;
        for (std::size_t p = 0; p < tracks.size(); ++p) {
            if (static_cast<PlayerId>(p) == view.self) continue;
            const auto& t = tracks[p];
            const int held = std::max(0, t.min_initial[s] + t.bought[s] - t.sold[s]);
            max_lower = std::max(max_lower, held);
            sum_lower += held;
            max_net = std::max(max_net, t.bought[s] - t.sold[s]);
        }

        const SuitFlow& f = flow_[s];
        const Quote* ob = book.opp_bid[s];
        const Quote* oo = book.opp_offer[s];
        const Quote* mb = book.own_bid[s];
        const Quote* mo = book.own_offer[s];

        float* x = obs.x.data() + s * kSuitFeatures;
        int k = 0;
        x[k++] = view.own_inventory[s] * kCardScale;
        x[k++] = view.own_inventory[s] > 0 ? 1.0f : 0.0f;
        x[k++] = dealt_[s] * kCardScale;
        x[k++] = static_cast<float>(values.post[s]);
        x[k++] = static_cast<float>(p_short);
        x[k++] = price_feature(values.buy[s]);
        x[k++] = price_feature(values.sell[s]);
        x[k++] = ob ? 1.0f : 0.0f;
        x[k++] = ob ? price_feature(ob->price) : 0.0f;
        x[k++] = ob ? price_feature(2.0 * (ob->price - values.sell[s])) : 0.0f;
        x[k++] = oo ? 1.0f : 0.0f;
        x[k++] = oo ? price_feature(oo->price) : 0.0f;
        x[k++] = oo ? price_feature(2.0 * (values.buy[s] - oo->price)) : 0.0f;
        x[k++] = mb ? 1.0f : 0.0f;
        x[k++] = mb ? price_feature(mb->price) : 0.0f;
        x[k++] = mo ? 1.0f : 0.0f;
        x[k++] = mo ? price_feature(mo->price) : 0.0f;
        x[k++] = max_lower * kCardScale;
        x[k++] = sum_lower * kCardScale;
        x[k++] = max_net * kCardScale;
        x[k++] = (view.own_inventory[s] - max_lower) * kCardScale;
        x[k++] = log_count(f.trades);
        x[k++] = price_feature(f.last_trade_price);
        x[k++] = mean_price(f.trade_price_sum, f.trades);
        x[k++] = log_count(f.opp_bids);
        x[k++] = mean_price(f.opp_bid_sum, f.opp_bids);
        x[k++] = price_feature(f.opp_max_bid);
        x[k++] = log_count(f.opp_offers);
        x[k++] = mean_price(f.opp_offer_sum, f.opp_offers);
        x[k++] = oo && ob ? price_feature(oo->price - ob->price) : 0.0f;
        static_assert(kSuitFeatures == 30);
    }

    const float elapsed_s = static_cast<float>(view.now_ms) / 1000.0f;
    const float left_s = static_cast<float>(view.time_remaining_ms) / 1000.0f;
    // Own wake-ups still to come, extrapolated from the pace so far.
    const float wakes_left = elapsed_s > 0.0f ? wakes_ * left_s / elapsed_s : 0.0f;
    const float opp_wakes =
        static_cast<float>(wakes_) * std::max(1, view.public_config.num_players - 1);

    float* g = obs.x.data() + kNumSuits * kSuitFeatures;
    int k = 0;
    g[k++] = static_cast<float>(view.cash) / 350.0f;
    g[k++] = left_s / std::max(1e-3f, static_cast<float>(view.round_length_ms) / 1000.0f);
    g[k++] = 0.25f * std::log1p(wakes_left);
    g[k++] = 1.0f / (1.0f + wakes_left);
    g[k++] = static_cast<float>(view.public_config.num_players - 4);
    g[k++] = static_cast<float>(view.public_config.pot_size) / 200.0f;
    g[k++] = own_cards * kCardScale;
    g[k++] = log_count(trades_);
    g[k++] = log_count(own_trades_);
    // Per-wake activity rates: how opponents behave, whatever the round length.
    g[k++] = static_cast<float>(opp_bids_) / opp_wakes;
    g[k++] = static_cast<float>(opp_offers_) / opp_wakes;
    g[k++] = static_cast<float>(opp_cancels_) / opp_wakes;
    g[k++] = static_cast<float>(trades_) / opp_wakes;
    g[k++] = log_count(static_cast<int>(view.active_bids.size() +
                                        view.active_offers.size()));
    static_assert(kGlobalFeatures == 14);
    return obs;
}

std::optional<Command> FeatureEncoder::decode(int action, const PlayerView& view) {
    if (action <= 0 || action >= kNumActions) return std::nullopt;
    const int s = (action - 1) / kSuitActions;
    const int local = (action - 1) % kSuitActions;
    const Book book(view);

    Command c;
    c.player_id = view.self;
    c.submitted_at_ms = view.now_ms;
    c.suit = index_to_suit(s);

    const Quote* target = nullptr;
    switch (local) {
        case kLiftOffer:   c.type = CommandType::AcceptOffer; target = book.opp_offer[s]; break;
        case kHitBid:      c.type = CommandType::AcceptBid;   target = book.opp_bid[s];   break;
        case kCancelBid:   c.type = CommandType::CancelQuote; target = book.own_bid[s];   break;
        case kCancelOffer: c.type = CommandType::CancelQuote; target = book.own_offer[s]; break;
        default: {
            const bool bid = local < kFirstOffer;
            c.type = bid ? CommandType::PlaceBid : CommandType::PlaceOffer;
            c.price = kPriceLadder[static_cast<std::size_t>(
                local - (bid ? kFirstBid : kFirstOffer))];
            return c;
        }
    }
    if (!target) return std::nullopt;
    c.quote_id = target->id;
    return c;
}

}  // namespace figgie::rl
