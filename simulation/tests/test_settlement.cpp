#include <algorithm>
#include <numeric>
#include <vector>

#include "figgie/server.hpp"
#include "test_util.hpp"

using namespace figgie;

namespace {

GameConfig cfg(std::uint64_t seed = 51) {
    GameConfig c;
    c.num_players = 4;
    c.starting_cash = 350;
    c.pot_size = 200;
    c.round_length_ms = 1000;
    c.seed = seed;
    return c;
}

}  // namespace

FIGGIE_TEST_CASE("Per-card payouts are $10 per goal-suit card") {
    GameServer s(cfg());
    s.start_round();
    s.run_until_end();
    auto result = s.settle_round();

    // Validate that each holder of goal-suit cards received exactly $10 per
    // card from the per-card phase by inspecting SettlementPaid events with
    // reason "per-card payout".
    int total_per_card_paid = 0;
    int total_goal_cards = 0;
    const int gi = suit_to_index(result.goal_suit);
    for (const auto& inv : result.final_inventory) total_goal_cards += inv[gi];

    for (const auto& ev : result.event_log) {
        if (ev.type == EventType::SettlementPaid && ev.reason == "per-card payout") {
            FIGGIE_REQUIRE(ev.cash_delta.has_value());
            // payout must be a multiple of $10
            FIGGIE_REQUIRE_EQ(*ev.cash_delta % 10, 0);
            total_per_card_paid += *ev.cash_delta;
        }
    }
    FIGGIE_REQUIRE_EQ(total_per_card_paid, 10 * total_goal_cards);
}

FIGGIE_TEST_CASE("Bonus pot goes to player(s) with most goal cards") {
    GameServer s(cfg(5));
    s.start_round();
    s.run_until_end();
    auto result = s.settle_round();

    const int gi = suit_to_index(result.goal_suit);
    int max_held = 0;
    int total_goal = 0;
    for (const auto& inv : result.final_inventory) {
        max_held = std::max(max_held, inv[gi]);
        total_goal += inv[gi];
    }

    std::vector<int> winners;
    for (std::size_t i = 0; i < result.final_inventory.size(); ++i) {
        if (result.final_inventory[i][gi] == max_held) winners.push_back(static_cast<int>(i));
    }
    if (max_held == 0) return;

    // Remaining pot after per-card payouts.
    const int remaining = std::max(0, 200 - 10 * total_goal);
    const int floor_share = remaining / static_cast<int>(winners.size());

    // Each winner should have at least starting + per-card + their share of
    // the remaining pot (since no trades happened, all cash above 350 is
    // settlement).
    for (int w : winners) {
        int base = 350 + 10 * max_held;
        FIGGIE_REQUIRE(result.final_cash[w] >= base + floor_share);
    }

    // Non-winners holding goal cards still receive $10 per card.
    for (std::size_t i = 0; i < result.final_inventory.size(); ++i) {
        if (std::find(winners.begin(), winners.end(), static_cast<int>(i)) != winners.end())
            continue;
        int held = result.final_inventory[i][gi];
        FIGGIE_REQUIRE_EQ(result.final_cash[i], 350 + 10 * held);
    }
}

FIGGIE_TEST_CASE("Total cash injection equals the pot size") {
    // No trading occurs, so the only cash delta is settlement: per-card
    // payouts + remaining pot bonus = pot_size.
    GameConfig c = cfg();
    GameServer s(c);
    s.start_round();
    s.run_until_end();
    auto result = s.settle_round();
    int total = 0;
    for (auto cash : result.final_cash) total += cash;
    int expected_total = 4 * 350 + 200;
    FIGGIE_REQUIRE_EQ(total, expected_total);
}

FIGGIE_TEST_CASE("Tied winners split the remaining pot evenly") {
    // Search across many seeds to find a round where there is a tie for the
    // most goal-suit cards, then verify the split is even (modulo a 1-unit
    // remainder going to the lowest-id winner).
    bool found_tie = false;
    for (std::uint64_t seed = 1; seed < 200 && !found_tie; ++seed) {
        GameConfig c = cfg(seed);
        GameServer s(c);
        s.start_round();
        s.run_until_end();
        auto result = s.settle_round();
        const int gi = suit_to_index(result.goal_suit);
        int total_goal = 0;
        int max_held = 0;
        for (const auto& inv : result.final_inventory) {
            total_goal += inv[gi];
            max_held = std::max(max_held, inv[gi]);
        }
        int n_winners = 0;
        for (const auto& inv : result.final_inventory) {
            if (inv[gi] == max_held) ++n_winners;
        }
        if (n_winners < 2) continue;
        found_tie = true;
        const int remaining = std::max(0, 200 - 10 * total_goal);
        const int base_share = remaining / n_winners;
        const int rem = remaining % n_winners;
        // For each winner i (among the sorted winners by id), expected pot
        // share = base_share + (rank < rem ? 1 : 0).
        std::vector<int> winners;
        for (std::size_t i = 0; i < result.final_inventory.size(); ++i) {
            if (result.final_inventory[i][gi] == max_held)
                winners.push_back(static_cast<int>(i));
        }
        for (std::size_t i = 0; i < winners.size(); ++i) {
            int expected_pot_share = base_share + (static_cast<int>(i) < rem ? 1 : 0);
            int expected_cash = 350 + 10 * max_held + expected_pot_share;
            FIGGIE_REQUIRE_EQ(result.final_cash[winners[i]], expected_cash);
        }
    }
    FIGGIE_REQUIRE(found_tie);
}

FIGGIE_TEST_CASE("Final profit equals final cash minus starting cash") {
    GameServer s(cfg(99));
    s.start_round();
    s.run_until_end();
    auto result = s.settle_round();
    for (std::size_t i = 0; i < result.final_cash.size(); ++i) {
        FIGGIE_REQUIRE_EQ(result.profit[i], result.final_cash[i] - 350);
    }
}

FIGGIE_TEST_MAIN()
