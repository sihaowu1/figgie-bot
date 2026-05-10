#include "figgie/round_runner.hpp"
#include "figgie/server.hpp"
#include "figgie/wire_json.hpp"
#include "test_util.hpp"

using namespace figgie;

namespace {

GameConfig cfg() {
    GameConfig c;
    c.num_players = 4;
    c.starting_cash = 350;
    c.pot_size = 200;
    c.round_length_ms = 1000;
    c.seed = 123;
    return c;
}

}  // namespace

FIGGIE_TEST_CASE("Command serializes and parses optional order fields") {
    Command original;
    original.player_id = 2;
    original.type = CommandType::PlaceBid;
    original.suit = Suit::Clubs;
    original.price = 7;
    original.submitted_at_ms = 250;
    original.sequence_number = 99;

    nlohmann::json encoded = original;
    Command decoded = encoded.get<Command>();

    FIGGIE_REQUIRE_EQ(decoded.player_id, original.player_id);
    FIGGIE_REQUIRE_EQ(decoded.type, original.type);
    FIGGIE_REQUIRE(decoded.suit.has_value());
    FIGGIE_REQUIRE_EQ(*decoded.suit, Suit::Clubs);
    FIGGIE_REQUIRE_EQ(decoded.price, original.price);
    FIGGIE_REQUIRE_EQ(decoded.submitted_at_ms, original.submitted_at_ms);
    FIGGIE_REQUIRE_EQ(decoded.sequence_number, original.sequence_number);
}

FIGGIE_TEST_CASE("PlayerView round-trips visible state") {
    GameServer server(cfg());
    server.start_round();

    Command bid;
    bid.player_id = 0;
    bid.type = CommandType::PlaceBid;
    bid.suit = Suit::Hearts;
    bid.price = 5;
    bid.submitted_at_ms = 100;
    server.schedule_command(bid);
    server.process_next_command();

    PlayerView original = server.view_for(0);
    nlohmann::json encoded = original;
    PlayerView decoded = encoded.get<PlayerView>();

    FIGGIE_REQUIRE_EQ(decoded.self, original.self);
    FIGGIE_REQUIRE_EQ(decoded.now_ms, original.now_ms);
    FIGGIE_REQUIRE_EQ(decoded.cash, original.cash);
    FIGGIE_REQUIRE_EQ(decoded.own_inventory, original.own_inventory);
    FIGGIE_REQUIRE_EQ(decoded.active_bids.size(), original.active_bids.size());
    FIGGIE_REQUIRE_EQ(decoded.recent_public_events.size(), original.recent_public_events.size());
    FIGGIE_REQUIRE_EQ(decoded.public_config.seed, original.public_config.seed);
}

FIGGIE_TEST_CASE("RoundResult round-trips settlement and event log") {
    GameConfig c = cfg();
    std::vector<Command> commands;
    RoundResult original = run_scripted_round(c, commands);

    nlohmann::json encoded = original;
    RoundResult decoded = encoded.get<RoundResult>();

    FIGGIE_REQUIRE_EQ(decoded.final_cash, original.final_cash);
    FIGGIE_REQUIRE_EQ(decoded.profit, original.profit);
    FIGGIE_REQUIRE_EQ(decoded.final_inventory, original.final_inventory);
    FIGGIE_REQUIRE_EQ(decoded.goal_suit, original.goal_suit);
    FIGGIE_REQUIRE_EQ(decoded.deck_config.counts, original.deck_config.counts);
    FIGGIE_REQUIRE_EQ(decoded.trade_history.size(), original.trade_history.size());
    FIGGIE_REQUIRE_EQ(decoded.event_log.size(), original.event_log.size());
}

FIGGIE_TEST_MAIN()
