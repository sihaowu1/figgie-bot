#include <algorithm>
#include <memory>
#include <numeric>

#include "figgie/agents/chaos_bot.hpp"
#include "figgie/agents/naive_bot.hpp"
#include "figgie/agents/sell_bot.hpp"
#include "figgie/player_profile.hpp"
#include "figgie/round_runner.hpp"
#include "figgie/server.hpp"
#include "test_util.hpp"

using namespace figgie;

namespace {

GameConfig cfg(std::uint64_t seed = 7, std::int64_t round_ms = 5000) {
    GameConfig c;
    c.num_players = 4;
    c.starting_cash = 350;
    c.pot_size = 200;
    c.round_length_ms = round_ms;
    c.seed = seed;
    return c;
}

std::vector<PlayerProfile> make_chaos_profiles(std::uint64_t base_seed) {
    std::vector<PlayerProfile> v;
    for (int i = 0; i < 4; ++i) {
        ChaosBot::Config cc;
        cc.seed = base_seed + static_cast<std::uint64_t>(i);
        v.push_back(PlayerProfile{
            std::make_unique<ChaosBot>(i, cc),
            constant_latency(50),
        });
    }
    return v;
}

}  // namespace

FIGGIE_TEST_CASE("ChaosBot: round runs without illegal-state crashes") {
    GameConfig c = cfg(1, 2000);
    auto profiles = make_chaos_profiles(1234);
    auto result = run_round(c, profiles);
    // Total cash injection equals pot size.
    int total = std::accumulate(result.final_cash.begin(), result.final_cash.end(), 0);
    FIGGIE_REQUIRE_EQ(total, 4 * 350 + 200);
}

FIGGIE_TEST_CASE("Bots demo: deterministic given the same seed") {
    auto run = []() {
        GameConfig c = cfg(99, 3000);
        std::vector<PlayerProfile> v;
        ChaosBot::Config cc; cc.seed = 1;
        v.push_back(PlayerProfile{std::make_unique<ChaosBot>(0, cc), constant_latency(100)});
        NaiveBot::Config nc; nc.seed = 2;
        v.push_back(PlayerProfile{std::make_unique<NaiveBot>(1, nc), constant_latency(100)});
        SellBot::Config sc;
        v.push_back(PlayerProfile{std::make_unique<SellBot>(2, sc), constant_latency(100)});
        ChaosBot::Config cc2; cc2.seed = 3;
        v.push_back(PlayerProfile{std::make_unique<ChaosBot>(3, cc2), constant_latency(100)});
        return run_round(c, v);
    };
    auto a = run();
    auto b = run();
    FIGGIE_REQUIRE_EQ(a.final_cash, b.final_cash);
    FIGGIE_REQUIRE_EQ(a.trade_history.size(), b.trade_history.size());
    for (std::size_t i = 0; i < a.trade_history.size(); ++i) {
        FIGGIE_REQUIRE_EQ(a.trade_history[i].quote_id, b.trade_history[i].quote_id);
        FIGGIE_REQUIRE_EQ(a.trade_history[i].price,    b.trade_history[i].price);
        FIGGIE_REQUIRE_EQ(a.trade_history[i].buyer,    b.trade_history[i].buyer);
        FIGGIE_REQUIRE_EQ(a.trade_history[i].seller,   b.trade_history[i].seller);
    }
}

FIGGIE_TEST_CASE("NaiveBot: posterior over goal suits sums to 1") {
    NaiveBot::Config c; c.seed = 0;
    NaiveBot bot(0, c);
    SuitArray hand = {3, 2, 3, 2};   // 10 cards
    auto p = bot.goal_probabilities(hand);
    double sum = 0.0;
    for (double v : p) {
        FIGGIE_REQUIRE(v >= 0.0);
        FIGGIE_REQUIRE(v <= 1.0 + 1e-9);
        sum += v;
    }
    FIGGIE_REQUIRE(std::abs(sum - 1.0) < 1e-9);
}

FIGGIE_TEST_CASE("NaiveBot: holding the partner of an 8-suit boosts that goal") {
    // If our hand is 0,0,0,10 (only spades), under each config the likelihood
    // is C(spades_count, 10). Spades=12 gives the largest C value, so the
    // most likely 12-suit is spades, hence goal = clubs (its same-color
    // partner).
    NaiveBot::Config c; c.seed = 0;
    NaiveBot bot(0, c);
    SuitArray hand{};
    hand[suit_to_index(Suit::Spades)] = 10;
    auto p = bot.goal_probabilities(hand);
    double clubs_p   = p[suit_to_index(Suit::Clubs)];
    double hearts_p  = p[suit_to_index(Suit::Hearts)];
    double diamonds_p= p[suit_to_index(Suit::Diamonds)];
    double spades_p  = p[suit_to_index(Suit::Spades)];
    FIGGIE_REQUIRE(clubs_p > hearts_p);
    FIGGIE_REQUIRE(clubs_p > diamonds_p);
    FIGGIE_REQUIRE(clubs_p > spades_p);
}

FIGGIE_TEST_CASE("NaiveBot: fair value is goal probability times $10") {
    NaiveBot::Config c; c.seed = 0;
    NaiveBot bot(0, c);
    SuitArray hand = {3, 3, 2, 2};
    auto p = bot.goal_probabilities(hand);
    auto fv = bot.fair_values(hand);
    for (int s = 0; s < kNumSuits; ++s) {
        FIGGIE_REQUIRE(std::abs(fv[s] - 10.0 * p[s]) < 1e-9);
    }
}

FIGGIE_TEST_CASE("SellBot: places offers on suits it owns") {
    GameConfig c = cfg(31, 1000);
    std::vector<PlayerProfile> profiles;
    SellBot::Config sc;
    profiles.push_back(PlayerProfile{std::make_unique<SellBot>(0, sc), constant_latency(100)});
    for (int i = 1; i < 4; ++i) {
        ChaosBot::Config cci; cci.seed = static_cast<std::uint64_t>(i + 1);
        profiles.push_back(PlayerProfile{
            std::make_unique<ChaosBot>(i, cci), constant_latency(100)});
    }
    auto result = run_round(c, profiles);
    // SellBot must have placed at least one offer event.
    int sell_offers = 0;
    for (const auto& ev : result.event_log) {
        if (ev.type == EventType::OfferPlaced && ev.player_id && *ev.player_id == 0) {
            ++sell_offers;
        }
    }
    FIGGIE_REQUIRE(sell_offers >= 1);
}

FIGGIE_TEST_MAIN()
