#pragma once

#include <array>
#include <bitset>
#include <optional>
#include <vector>

#include "figgie/agents/bayes_bot.hpp"
#include "figgie/command.hpp"
#include "figgie/player_view.hpp"
#include "figgie/types.hpp"

namespace figgie::rl {

// ---------------------------------------------------------------------------
// Observation layout: kNumSuits blocks of kSuitFeatures, then kGlobalFeatures.
// Everything is derived from PlayerView, i.e. only what a real player sees.
// ---------------------------------------------------------------------------
inline constexpr int kSuitFeatures = 30;
inline constexpr int kGlobalFeatures = 14;
inline constexpr int kObsSize = kNumSuits * kSuitFeatures + kGlobalFeatures;

// ---------------------------------------------------------------------------
// Action layout: action 0 is "wait"; then kSuitActions per suit.
// ---------------------------------------------------------------------------
inline constexpr std::array<int, 16> kPriceLadder = {
    1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 12, 14, 17, 20, 25, 30};
inline constexpr int kPrices = static_cast<int>(kPriceLadder.size());

inline constexpr int kLiftOffer = 0;    // accept the best opposing offer
inline constexpr int kHitBid = 1;       // accept the best opposing bid
inline constexpr int kCancelBid = 2;    // pull own best bid
inline constexpr int kCancelOffer = 3;  // pull own best offer
inline constexpr int kFirstBid = 4;     // place a bid at kPriceLadder[i]
inline constexpr int kFirstOffer = kFirstBid + kPrices;
inline constexpr int kSuitActions = kFirstOffer + kPrices;
inline constexpr int kNumActions = 1 + kNumSuits * kSuitActions;

using ActionMask = std::bitset<kNumActions>;

constexpr int action_index(int suit, int local) {
    return 1 + suit * kSuitActions + local;
}

struct Observation {
    std::array<float, kObsSize> x{};
    ActionMask legal;
};

// Turns the stream of (view, events) an agent receives into observations, and
// chosen action indices back into engine commands. Holds the running round
// statistics plus a BayesBot used purely as a belief tracker. One instance per
// round.
class FeatureEncoder {
public:
    explicit FeatureEncoder(PlayerId self);

    // Call exactly once per wake-up.
    Observation encode(const PlayerView& view,
                       const std::vector<Event>& recent_events);

    // Translate an action that was legal for `view`. nullopt means wait.
    static std::optional<Command> decode(int action, const PlayerView& view);

    const BayesBot& belief() const noexcept { return belief_; }

private:
    struct SuitFlow {
        int trades = 0;
        int last_trade_price = 0;
        double trade_price_sum = 0.0;
        int opp_bids = 0;
        double opp_bid_sum = 0.0;
        int opp_offers = 0;
        double opp_offer_sum = 0.0;
        int opp_max_bid = 0;
    };

    void record(const std::vector<Event>& recent_events);

    PlayerId self_;
    BayesBot belief_;
    std::vector<DeckConfig> configs_;
    std::array<SuitFlow, kNumSuits> flow_{};
    SuitArray dealt_{};
    bool dealt_known_ = false;
    int wakes_ = 0;
    int trades_ = 0;
    int own_trades_ = 0;
    int opp_bids_ = 0;
    int opp_offers_ = 0;
    int opp_cancels_ = 0;
};

}  // namespace figgie::rl
