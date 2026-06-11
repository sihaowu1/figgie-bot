#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include "figgie/agents/bayes_bot.hpp"
#include "figgie/agents/chaos_bot.hpp"
#include "figgie/agents/naive_bot.hpp"
#include "figgie/agents/sell_bot.hpp"
#include "figgie/player_profile.hpp"
#include "figgie/round_runner.hpp"
#include "test_util.hpp"

using namespace figgie;

namespace {

GameConfig make_config(std::uint64_t seed) {
    GameConfig c;
    c.num_players = 4;
    c.starting_cash = 350;
    c.pot_size = 200;
    c.round_length_ms = 5000;
    c.seed = seed;
    return c;
}

std::unique_ptr<Agent> make_opponent(const std::string& kind, PlayerId slot,
                                     std::uint64_t seed) {
    if (kind == "naive") {
        NaiveBot::Config c;
        c.seed = seed ^ (0x517Cu + static_cast<std::uint64_t>(slot));
        return std::make_unique<NaiveBot>(slot, c);
    }
    if (kind == "sell") {
        SellBot::Config c;
        return std::make_unique<SellBot>(slot, c);
    }
    ChaosBot::Config c;
    c.seed = seed ^ (0xABCDu + static_cast<std::uint64_t>(slot));
    return std::make_unique<ChaosBot>(slot, c);
}

struct LineupStats {
    double map_accuracy = 0.0;
    double avg_pnl = 0.0;
    double avg_opp_pnl = 0.0;
};

LineupStats run_lineup(const std::vector<std::string>& kinds,
                       const BayesBot::Config& bot_cfg, int rounds,
                       std::uint64_t seed_base) {
    LineupStats st;
    for (int r = 0; r < rounds; ++r) {
        // Golden-ratio mix: sequential seeds produce correlated deals.
        const std::uint64_t seed =
            (seed_base + static_cast<std::uint64_t>(r)) * 0x9E3779B97F4A7C15ULL;
        GameConfig cfg = make_config(seed);
        BayesBot::Config bcfg = bot_cfg;
        bcfg.seed = seed;
        auto bayes = std::make_unique<BayesBot>(0, bcfg);
        BayesBot* bayes_ptr = bayes.get();
        std::vector<PlayerProfile> profiles;
        profiles.push_back(PlayerProfile{std::move(bayes), constant_latency(100)});
        for (std::size_t i = 0; i < kinds.size(); ++i) {
            profiles.push_back(PlayerProfile{
                make_opponent(kinds[i], static_cast<PlayerId>(i + 1), seed),
                constant_latency(100)});
        }
        RoundResult result = run_round(cfg, profiles);
        if (bayes_ptr->map_goal_suit() == result.goal_suit) {
            st.map_accuracy += 1.0;
        }
        st.avg_pnl += result.profit[0];
        double opp = 0.0;
        for (std::size_t i = 1; i < result.profit.size(); ++i) {
            opp += result.profit[i];
        }
        st.avg_opp_pnl += opp / double(result.profit.size() - 1);
    }
    st.map_accuracy /= rounds;
    st.avg_pnl /= rounds;
    st.avg_opp_pnl /= rounds;
    return st;
}

// --- helpers for synthetic-event tests -------------------------------------

PlayerView make_view(const SuitArray& inventory) {
    PlayerView v;
    v.self = 0;
    v.now_ms = 100;
    v.round_length_ms = 5000;
    v.time_remaining_ms = 4900;
    v.cash = 350;
    v.own_inventory = inventory;
    v.public_config.num_players = 4;
    v.public_config.starting_cash = 350;
    v.public_config.pot_size = 200;
    return v;
}

Event trade_event(Suit s, int price, PlayerId seller, PlayerId buyer) {
    Event ev;
    ev.type = EventType::TradeExecuted;
    ev.suit = s;
    ev.price = price;
    ev.seller = seller;
    ev.buyer = buyer;
    return ev;
}

Event offer_event(Suit s, int price, PlayerId player) {
    Event ev;
    ev.type = EventType::OfferPlaced;
    ev.suit = s;
    ev.price = price;
    ev.player_id = player;
    return ev;
}

Event bid_event(Suit s, int price, PlayerId player) {
    Event ev;
    ev.type = EventType::BidPlaced;
    ev.suit = s;
    ev.price = price;
    ev.player_id = player;
    return ev;
}

}  // namespace

FIGGIE_TEST_CASE("BayesBot: posterior is a valid probability distribution") {
    BayesBot::Config c;
    BayesBot bot(0, c);
    auto p = bot.goal_posterior();
    double sum = 0.0;
    for (double v : p) {
        FIGGIE_REQUIRE(v >= 0.0);
        FIGGIE_REQUIRE(v <= 1.0 + 1e-9);
        sum += v;
    }
    FIGGIE_REQUIRE(std::abs(sum - 1.0) < 1e-9);
}

FIGGIE_TEST_CASE("BayesBot: deal_constraint_probability edge cases") {
    auto configs = all_valid_deck_configs();
    const DeckConfig& cfg = configs[0];
    SuitArray hand{};
    // Own hand consistent with any config: spread 10 cards 3/3/2/2 only if
    // counts allow; use 2/3/3/2 which fits every permutation of {12,10,10,8}.
    hand = {2, 3, 3, 2};

    // No constraints -> probability 1.
    std::vector<SuitArray> none(3, SuitArray{});
    FIGGIE_REQUIRE(std::abs(BayesBot::deal_constraint_probability(
                       cfg, hand, none, 10) - 1.0) < 1e-12);

    // Demanding more cards of a suit than exist unseen -> probability 0.
    std::vector<SuitArray> infeasible(3, SuitArray{});
    infeasible[0][0] = cfg.counts[0];  // hand holds 2, so this overshoots
    FIGGIE_REQUIRE(BayesBot::deal_constraint_probability(
                       cfg, hand, infeasible, 10) == 0.0);

    // One opponent demanding more than a full hand -> probability 0.
    std::vector<SuitArray> overfull(3, SuitArray{});
    overfull[1] = {4, 4, 2, 2};  // 12 > 10 cards
    FIGGIE_REQUIRE(BayesBot::deal_constraint_probability(
                       cfg, hand, overfull, 10) == 0.0);
}

FIGGIE_TEST_CASE("BayesBot: deal_constraint_probability matches Monte Carlo") {
    auto configs = all_valid_deck_configs();
    std::mt19937_64 rng(12345);

    // A few (config, constraint) scenarios, validated against simulation of
    // uniform deals.
    struct Scenario {
        std::size_t config_index;
        SuitArray hand;
        std::vector<SuitArray> minima;
    };
    const std::vector<Scenario> scenarios = {
        {0, {2, 3, 3, 2}, {{2, 0, 0, 0}, {0, 3, 0, 1}, {1, 1, 1, 1}}},
        {5, {4, 2, 2, 2}, {{0, 0, 0, 0}, {3, 0, 2, 0}, {0, 2, 0, 2}}},
        {11, {1, 3, 3, 3}, {{2, 2, 0, 0}, {0, 0, 0, 3}, {1, 0, 2, 0}}},
    };

    for (const auto& sc : scenarios) {
        const DeckConfig& cfg = configs[sc.config_index];
        const double dp = BayesBot::deal_constraint_probability(
            cfg, sc.hand, sc.minima, 10);

        // Monte Carlo: deal the 30 unseen cards uniformly into 3 hands of 10
        // and count how often all minima are met.
        std::vector<int> pool;
        for (int s = 0; s < kNumSuits; ++s) {
            const int unseen = cfg.counts[s] - sc.hand[s];
            FIGGIE_REQUIRE(unseen >= 0);
            for (int i = 0; i < unseen; ++i) pool.push_back(s);
        }
        FIGGIE_REQUIRE(pool.size() == 30);

        const int kSamples = 200000;
        int hits = 0;
        for (int it = 0; it < kSamples; ++it) {
            std::shuffle(pool.begin(), pool.end(), rng);
            bool ok = true;
            for (int p = 0; p < 3 && ok; ++p) {
                SuitArray got{};
                for (int c = 0; c < 10; ++c) ++got[pool[p * 10 + c]];
                for (int s = 0; s < kNumSuits; ++s) {
                    if (got[s] < sc.minima[p][s]) {
                        ok = false;
                        break;
                    }
                }
            }
            if (ok) ++hits;
        }
        const double mc = double(hits) / kSamples;
        std::cout << "  deal-constraint DP=" << dp << "  MC=" << mc << "\n";
        // 200k samples -> standard error <= ~0.0011; 5 sigma tolerance.
        FIGGIE_REQUIRE(std::abs(dp - mc) < 0.006);
    }
}

FIGGIE_TEST_CASE("BayesBot: ownership evidence pins the goal suit exactly") {
    // Public trades prove lower bounds on opponents' dealt hands. Here the
    // bounds force hearts to be the 12-count suit, so the goal must be
    // diamonds with certainty — regardless of prices (price evidence is
    // disabled to isolate the ownership channel).
    BayesBot::Config cfg;
    cfg.offer_evidence = 0.0;
    cfg.bid_evidence = 0.0;
    cfg.trade_evidence = 0.0;
    cfg.ownership_inference = true;
    BayesBot bot(0, cfg);

    PlayerView view = make_view({2, 3, 3, 2});  // we hold 2 hearts
    std::vector<Event> events;
    // Opponent 1 sells 5 hearts (dealt >= 5).
    for (int i = 0; i < 5; ++i) {
        events.push_back(trade_event(Suit::Hearts, 5, /*seller=*/1, /*buyer=*/2));
    }
    // Opponent 2 then sells 9 hearts having bought 5 (dealt >= 4).
    for (int i = 0; i < 9; ++i) {
        events.push_back(trade_event(Suit::Hearts, 5, /*seller=*/2, /*buyer=*/3));
    }
    // Total hearts: 2 (ours) + 5 + 4 >= 11  =>  hearts is the 12-suit and
    // the goal is its color partner, diamonds.
    bot.choose_next_command(view, events);

    auto post = bot.goal_posterior();
    std::cout << "  ownership-pinned posterior: H=" << post[0]
              << " D=" << post[1] << " C=" << post[2] << " S=" << post[3]
              << "\n";
    FIGGIE_REQUIRE(bot.map_goal_suit() == Suit::Diamonds);
    FIGGIE_REQUIRE(post[suit_to_index(Suit::Diamonds)] > 0.999);
}

FIGGIE_TEST_CASE("BayesBot: price evidence moves the posterior the right way") {
    const SuitArray hand = {2, 3, 3, 2};

    BayesBot::Config base_cfg;
    base_cfg.ownership_inference = false;  // isolate the price channel
    base_cfg.offer_evidence = 0.0;
    base_cfg.bid_evidence = 0.0;
    base_cfg.trade_evidence = 0.0;

    BayesBot baseline(0, base_cfg);
    baseline.choose_next_command(make_view(hand), {});
    const double base_h = baseline.goal_posterior()[suit_to_index(Suit::Hearts)];

    // Rich bids on hearts -> hearts more likely the goal.
    {
        BayesBot::Config cfg = base_cfg;
        cfg.bid_evidence = 0.35;
        BayesBot bot(0, cfg);
        std::vector<Event> events = {
            bid_event(Suit::Hearts, 8, 1),
            bid_event(Suit::Hearts, 9, 2),
            bid_event(Suit::Hearts, 10, 3),
        };
        bot.choose_next_command(make_view(hand), events);
        const double h = bot.goal_posterior()[suit_to_index(Suit::Hearts)];
        std::cout << "  rich-bid posterior on hearts: " << h
                  << " (baseline " << base_h << ")\n";
        FIGGIE_REQUIRE(h > base_h + 0.05);
    }

    // Cheap offers on hearts -> hearts less likely the goal.
    {
        BayesBot::Config cfg = base_cfg;
        cfg.offer_evidence = 0.35;
        BayesBot bot(0, cfg);
        std::vector<Event> events = {
            offer_event(Suit::Hearts, 1, 1),
            offer_event(Suit::Hearts, 2, 2),
            offer_event(Suit::Hearts, 1, 3),
        };
        bot.choose_next_command(make_view(hand), events);
        const double h = bot.goal_posterior()[suit_to_index(Suit::Hearts)];
        std::cout << "  cheap-offer posterior on hearts: " << h
                  << " (baseline " << base_h << ")\n";
        FIGGIE_REQUIRE(h < base_h - 0.05);
    }

    // Repeated quotes at an unchanged price are counted once.
    {
        BayesBot::Config cfg = base_cfg;
        cfg.bid_evidence = 0.35;
        BayesBot once(0, cfg), spam(0, cfg);
        once.choose_next_command(make_view(hand),
                                 {bid_event(Suit::Hearts, 9, 1)});
        std::vector<Event> repeated(10, bid_event(Suit::Hearts, 9, 1));
        spam.choose_next_command(make_view(hand), repeated);
        const double a = once.goal_posterior()[0];
        const double b = spam.goal_posterior()[0];
        FIGGIE_REQUIRE(std::abs(a - b) < 1e-12);
    }
}

FIGGIE_TEST_CASE("BayesBot: improved inference beats hand-only across lineups") {
    constexpr int kRounds = 100;
    struct Spec {
        const char* name;
        std::vector<std::string> kinds;
        double min_accuracy;  // bar for the improved configuration
    };
    // Bars are set ~8pts under the values measured with bayes_benchmark
    // (hand-only baseline: ~0.36; improved: ~0.54 vs naive, ~0.47 vs chaos,
    // ~0.39 vs sell-only — sell bots never bid and only trade with us, so
    // that lineup leaks almost no information) to absorb seed noise while
    // still proving a clear gap over hand-only inference.
    const std::vector<Spec> specs = {
        {"vs 3 naive",          {"naive", "naive", "naive"}, 0.45},
        {"vs 2 sell + 1 chaos", {"sell", "sell", "chaos"},   0.35},
        {"vs 3 sell",           {"sell", "sell", "sell"},    0.30},
        {"vs 3 chaos",          {"chaos", "chaos", "chaos"}, 0.38},
    };

    std::cout << "\nBayesBot MAP-accuracy sweep (" << kRounds
              << " rounds per lineup):\n";
    bool all_passed = true;
    for (const auto& spec : specs) {
        LineupStats legacy =
            run_lineup(spec.kinds, BayesBot::Config::legacy(), kRounds, 1000);
        LineupStats improved =
            run_lineup(spec.kinds, BayesBot::Config{}, kRounds, 1000);
        std::cout << "  " << spec.name
                  << "  legacy=" << legacy.map_accuracy
                  << "  improved=" << improved.map_accuracy
                  << "  (require improved >= " << spec.min_accuracy << ")\n";
        if (improved.map_accuracy < spec.min_accuracy) all_passed = false;
        if (improved.map_accuracy + 0.05 < legacy.map_accuracy) all_passed = false;
    }
    FIGGIE_REQUIRE(all_passed);
}

FIGGIE_TEST_CASE("BayesBot: out-earns NaiveBot opponents") {
    constexpr int kRounds = 200;
    LineupStats legacy = run_lineup({"naive", "naive", "naive"},
                                    BayesBot::Config::legacy(), kRounds, 5000);
    LineupStats improved = run_lineup({"naive", "naive", "naive"},
                                      BayesBot::Config{}, kRounds, 5000);
    std::cout << "\nBayesBot vs 3 NaiveBots (" << kRounds << " rounds):\n"
              << "  legacy:   pnl=" << legacy.avg_pnl
              << "  opp_pnl=" << legacy.avg_opp_pnl << "\n"
              << "  improved: pnl=" << improved.avg_pnl
              << "  opp_pnl=" << improved.avg_opp_pnl << "\n";
    // The improved bot must take money from the table: clearly above the
    // average opponent and above the fair share (pot / players = 50).
    FIGGIE_REQUIRE(improved.avg_pnl > improved.avg_opp_pnl);
    FIGGIE_REQUIRE(improved.avg_pnl > 50.0);
    FIGGIE_REQUIRE(improved.avg_pnl > legacy.avg_pnl);
}

FIGGIE_TEST_MAIN()
