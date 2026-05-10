#include "figgie/round_runner.hpp"
#include "figgie/server.hpp"
#include "figgie/tournament.hpp"
#include "test_util.hpp"

using namespace figgie;

namespace {

GameConfig cfg(std::uint64_t seed = 71, int round_ms = 5000) {
    GameConfig c;
    c.num_players = 4;
    c.starting_cash = 350;
    c.pot_size = 200;
    c.round_length_ms = round_ms;
    c.seed = seed;
    return c;
}

}  // namespace

FIGGIE_TEST_CASE("A scripted round runs to completion") {
    GameConfig c = cfg();
    std::vector<Command> cmds;
    Command b; b.player_id = 0; b.type = CommandType::PlaceBid;
    b.suit = Suit::Hearts; b.price = 5; b.submitted_at_ms = 100;
    cmds.push_back(b);
    auto result = run_scripted_round(c, cmds);
    FIGGIE_REQUIRE(!result.event_log.empty());
}

FIGGIE_TEST_CASE("Tournament determinism: same seed -> identical results") {
    GameConfig c = cfg(2024);
    auto t1 = run_tournament(c, 100);
    auto t2 = run_tournament(c, 100);
    FIGGIE_REQUIRE_EQ(t1.num_rounds, t2.num_rounds);
    FIGGIE_REQUIRE_EQ(t1.total_trades, t2.total_trades);
    FIGGIE_REQUIRE_EQ(t1.total_rejections, t2.total_rejections);
    for (std::size_t i = 0; i < t1.average_profit_by_player.size(); ++i) {
        FIGGIE_REQUIRE_EQ(t1.average_profit_by_player[i], t2.average_profit_by_player[i]);
        FIGGIE_REQUIRE_EQ(t1.stddev_profit_by_player[i], t2.stddev_profit_by_player[i]);
    }
}

FIGGIE_TEST_CASE("Different seeds: state can differ") {
    GameConfig a = cfg(1);
    GameConfig b = cfg(2);
    auto t1 = run_tournament(a, 25);
    auto t2 = run_tournament(b, 25);
    bool any_difference = false;
    for (std::size_t i = 0; i < t1.rounds.size() && i < t2.rounds.size(); ++i) {
        if (t1.rounds[i].deck_config.counts != t2.rounds[i].deck_config.counts ||
            t1.rounds[i].final_cash != t2.rounds[i].final_cash) {
            any_difference = true;
            break;
        }
    }
    FIGGIE_REQUIRE(any_difference);
}

FIGGIE_TEST_CASE("Scripted tournament aggregates trades correctly") {
    GameConfig c = cfg(33);
    // A simple two-bid script — neither auto-matches. Both should be added.
    std::vector<Command> script;
    Command b; b.player_id = 0; b.type = CommandType::PlaceBid;
    b.suit = Suit::Hearts; b.price = 1; b.submitted_at_ms = 50;
    script.push_back(b);
    Command b2; b2.player_id = 1; b2.type = CommandType::PlaceBid;
    b2.suit = Suit::Spades; b2.price = 1; b2.submitted_at_ms = 60;
    script.push_back(b2);

    auto t = run_scripted_tournament(c, 5, script);
    FIGGIE_REQUIRE_EQ(t.num_rounds, 5);
    FIGGIE_REQUIRE_EQ(t.total_trades, 0);
}

FIGGIE_TEST_MAIN()
