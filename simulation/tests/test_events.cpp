#include "figgie/server.hpp"
#include "test_util.hpp"

using namespace figgie;

namespace {

GameConfig cfg(std::uint64_t seed = 31) {
    GameConfig c;
    c.num_players = 4;
    c.starting_cash = 350;
    c.pot_size = 200;
    c.round_length_ms = 30000;
    c.seed = seed;
    return c;
}

PlayerId with_suit(const GameServer& s, Suit suit) {
    for (const auto& p : s.state_for_testing().players)
        if (p.inventory[suit_to_index(suit)] > 0) return p.id;
    return -1;
}

}  // namespace

FIGGIE_TEST_CASE("BidPlaced is emitted on a valid bid") {
    GameServer s(cfg());
    s.start_round();
    Command b; b.player_id = 0; b.type = CommandType::PlaceBid;
    b.suit = Suit::Hearts; b.price = 5; b.submitted_at_ms = 100;
    s.schedule_command(b);
    auto evs = s.process_next_command();
    FIGGIE_REQUIRE_EQ(evs[0].type, EventType::BidPlaced);
    FIGGIE_REQUIRE(evs[0].quote_id.has_value());
}

FIGGIE_TEST_CASE("OfferPlaced is emitted on a valid offer") {
    GameServer s(cfg(2));
    s.start_round();
    PlayerId seller = with_suit(s, Suit::Diamonds);
    FIGGIE_REQUIRE(seller >= 0);
    Command o; o.player_id = seller; o.type = CommandType::PlaceOffer;
    o.suit = Suit::Diamonds; o.price = 4; o.submitted_at_ms = 100;
    s.schedule_command(o);
    auto evs = s.process_next_command();
    FIGGIE_REQUIRE_EQ(evs[0].type, EventType::OfferPlaced);
}

FIGGIE_TEST_CASE("TradeExecuted and QuotesCleared are emitted together") {
    GameServer s(cfg(3));
    s.start_round();
    PlayerId seller = with_suit(s, Suit::Hearts);
    FIGGIE_REQUIRE(seller >= 0);
    PlayerId buyer = (seller + 1) % 4;

    Command o; o.player_id = seller; o.type = CommandType::PlaceOffer;
    o.suit = Suit::Hearts; o.price = 3; o.submitted_at_ms = 100;
    s.schedule_command(o);
    s.process_next_command();
    QuoteId qid = s.state_for_testing().book.all_offers().front().id;

    Command a; a.player_id = buyer; a.type = CommandType::AcceptOffer;
    a.quote_id = qid; a.submitted_at_ms = 110;
    s.schedule_command(a);
    auto evs = s.process_next_command();
    bool trade = false, clear = false;
    for (const auto& e : evs) {
        if (e.type == EventType::TradeExecuted) trade = true;
        if (e.type == EventType::QuotesCleared) clear = true;
    }
    FIGGIE_REQUIRE(trade);
    FIGGIE_REQUIRE(clear);
}

FIGGIE_TEST_CASE("CommandRejected is emitted on invalid command") {
    GameServer s(cfg(4));
    s.start_round();
    Command bad; bad.player_id = 999;  // unknown player
    bad.type = CommandType::PlaceBid; bad.suit = Suit::Hearts;
    bad.price = 5; bad.submitted_at_ms = 100;
    s.schedule_command(bad);
    auto evs = s.process_next_command();
    FIGGIE_REQUIRE_EQ(evs[0].type, EventType::CommandRejected);
    FIGGIE_REQUIRE(!evs[0].reason.empty());
}

FIGGIE_TEST_CASE("Event timestamps are nondecreasing") {
    GameServer s(cfg(5));
    s.start_round();

    Command a; a.player_id = 0; a.type = CommandType::PlaceBid;
    a.suit = Suit::Hearts; a.price = 1; a.submitted_at_ms = 50;
    s.schedule_command(a);
    Command b; b.player_id = 1; b.type = CommandType::PlaceBid;
    b.suit = Suit::Spades; b.price = 2; b.submitted_at_ms = 100;
    s.schedule_command(b);
    Command c; c.player_id = 2; c.type = CommandType::PlaceBid;
    c.suit = Suit::Clubs; c.price = 3; c.submitted_at_ms = 200;
    s.schedule_command(c);

    s.run_until_end();
    s.settle_round();

    std::int64_t prev = -1;
    for (const auto& e : s.state_for_testing().event_log) {
        FIGGIE_REQUIRE(e.time_ms >= prev);
        prev = e.time_ms;
    }
}

FIGGIE_TEST_MAIN()
