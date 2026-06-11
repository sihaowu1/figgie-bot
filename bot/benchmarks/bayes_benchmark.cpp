// 1000-game benchmark for the price-aware BayesBot.
//
// For each opponent lineup, runs N rounds (default 1000) twice with identical
// seeds: once with the legacy configuration (hand-only inference, 10*P
// valuation — the pre-price-awareness bot) and once with the improved
// price-aware configuration. Reports goal-suit MAP accuracy, the mean
// posterior probability assigned to the true goal suit, average PnL, and win
// rate.
//
// Usage: bayes_benchmark [rounds_per_lineup]

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

#include "figgie/agents/bayes_bot.hpp"
#include "figgie/agents/chaos_bot.hpp"
#include "figgie/agents/naive_bot.hpp"
#include "figgie/agents/sell_bot.hpp"
#include "figgie/player_profile.hpp"
#include "figgie/round_runner.hpp"

using namespace figgie;

namespace {

struct Lineup {
    const char* name;
    std::vector<std::string> kinds;  // opponents in slots 1..3
};

struct Stats {
    int rounds = 0;
    int map_hits = 0;
    double posterior_on_truth = 0.0;
    double bayes_profit = 0.0;
    double opp_profit = 0.0;
    double win_credit = 0.0;

    double map_accuracy() const { return double(map_hits) / rounds; }
    double mean_posterior() const { return posterior_on_truth / rounds; }
    double avg_pnl() const { return bayes_profit / rounds; }
    double avg_opp_pnl() const { return opp_profit / rounds; }
    double win_rate() const { return win_credit / rounds; }
};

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

Stats run_lineup(const Lineup& lineup, const BayesBot::Config& bot_cfg,
                 int rounds) {
    Stats st;
    st.rounds = rounds;
    for (int r = 0; r < rounds; ++r) {
        // Golden-ratio mix to avoid sequential-seed correlation in the
        // engines' RNG streams.
        const std::uint64_t seed =
            (424200u + static_cast<std::uint64_t>(r)) * 0x9E3779B97F4A7C15ULL;
        GameConfig cfg;
        cfg.num_players = 4;
        cfg.starting_cash = 350;
        cfg.pot_size = 200;
        cfg.round_length_ms = 5000;
        cfg.seed = seed;

        BayesBot::Config bcfg = bot_cfg;
        bcfg.seed = seed;
        auto bayes = std::make_unique<BayesBot>(0, bcfg);
        BayesBot* bayes_ptr = bayes.get();

        std::vector<PlayerProfile> profiles;
        profiles.push_back(PlayerProfile{std::move(bayes), constant_latency(100)});
        for (std::size_t i = 0; i < lineup.kinds.size(); ++i) {
            const PlayerId slot = static_cast<PlayerId>(i + 1);
            profiles.push_back(PlayerProfile{
                make_opponent(lineup.kinds[i], slot, seed),
                constant_latency(100)});
        }

        RoundResult result = run_round(cfg, profiles);

        if (bayes_ptr->map_goal_suit() == result.goal_suit) ++st.map_hits;
        st.posterior_on_truth +=
            bayes_ptr->goal_posterior()[suit_to_index(result.goal_suit)];
        st.bayes_profit += result.profit[0];
        double opp_sum = 0.0;
        for (std::size_t i = 1; i < result.profit.size(); ++i) {
            opp_sum += result.profit[i];
        }
        st.opp_profit += opp_sum / double(result.profit.size() - 1);

        int top = result.profit[0];
        int top_count = 1;
        bool bayes_in_top = true;
        for (std::size_t i = 1; i < result.profit.size(); ++i) {
            if (result.profit[i] > top) {
                top = result.profit[i];
                top_count = 1;
                bayes_in_top = false;
            } else if (result.profit[i] == top) {
                ++top_count;
            }
        }
        if (bayes_in_top) st.win_credit += 1.0 / top_count;
    }
    return st;
}

}  // namespace

int main(int argc, char** argv) {
    int rounds = 1000;
    bool ablate = false;
    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "--ablate") {
            ablate = true;
        } else {
            rounds = std::atoi(argv[i]);
        }
    }
    if (rounds <= 0) rounds = 1000;

    std::vector<std::pair<const char*, BayesBot::Config>> variants;
    variants.emplace_back("legacy", BayesBot::Config::legacy());
    if (ablate) {
        BayesBot::Config own_only;
        own_only.offer_evidence = own_only.bid_evidence =
            own_only.trade_evidence = 0.0;
        variants.emplace_back("own_only", own_only);
        BayesBot::Config price_only;
        price_only.ownership_inference = false;
        variants.emplace_back("price", price_only);
        BayesBot::Config no_pot;
        no_pot.pot_aware = false;
        variants.emplace_back("no_pot", no_pot);
        BayesBot::Config strong;
        strong.offer_evidence = 0.35;
        strong.bid_evidence = 0.35;
        strong.trade_evidence = 0.45;
        strong.price_total_clip = 1.5;
        variants.emplace_back("strong", strong);
        BayesBot::Config aggr;
        aggr.quote_probability = 0.85;
        variants.emplace_back("aggr", aggr);
    }
    variants.emplace_back("improved", BayesBot::Config{});

    const std::vector<Lineup> lineups = {
        {"vs 3 naive",                 {"naive", "naive", "naive"}},
        {"vs 2 naive + 1 sell",        {"naive", "naive", "sell"}},
        {"vs 1 naive + 1 sell + 1 chaos", {"naive", "sell", "chaos"}},
        {"vs 3 sell",                  {"sell", "sell", "sell"}},
        {"vs 3 chaos",                 {"chaos", "chaos", "chaos"}},
    };

    std::printf("BayesBot benchmark: %d rounds per lineup, 4 players, "
                "cash=350, pot=200, round=5000ms, latency=100ms\n", rounds);
    std::printf("legacy   = hand-only inference, 10*P valuation (original bot)\n");
    std::printf("improved = ownership + price evidence, pot-aware valuation\n\n");
    std::printf("%-32s %-9s %8s %9s %9s %9s %8s\n",
                "lineup", "variant", "map_acc", "post_tru", "avg_pnl",
                "opp_pnl", "winrate");

    const auto t0 = std::chrono::steady_clock::now();
    for (const auto& lineup : lineups) {
        bool first = true;
        for (const auto& [vname, vcfg] : variants) {
            Stats st = run_lineup(lineup, vcfg, rounds);
            std::printf("%-32s %-9s %8.3f %9.3f %9.2f %9.2f %8.3f\n",
                        first ? lineup.name : "", vname, st.map_accuracy(),
                        st.mean_posterior(), st.avg_pnl(), st.avg_opp_pnl(),
                        st.win_rate());
            first = false;
        }
    }
    const auto t1 = std::chrono::steady_clock::now();
    std::printf("\ntotal time: %.1fs\n",
                std::chrono::duration<double>(t1 - t0).count());
    return 0;
}
