#include "figgie/server.hpp"
#include "test_util.hpp"

using namespace figgie;

namespace {

GameConfig cfg(std::uint64_t seed = 41) {
    GameConfig c;
    c.num_players = 4;
    c.starting_cash = 350;
    c.pot_size = 200;
    c.round_length_ms = 1000;
    c.seed = seed;
    return c;
}

PlayerId with_suit(const GameServer& s, Suit suit) {
    for (const auto& p : s.state_for_testing().players)
        if (p.inventory[suit_to_index(suit)] > 0) return p.id;
    return -1;
}

}  // namespace

FIGGIE_TEST_CASE("Commands process in submitted_at_ms order") {
    GameServer s(cfg());
    s.start_round();

    Command a; a.player_id = 0; a.type = CommandType::PlaceBid;
    a.suit = Suit::Hearts; a.price = 1; a.submitted_at_ms = 300;
    Command b; b.player_id = 1; b.type = CommandType::PlaceBid;
    b.suit = Suit::Spades; b.price = 2; b.submitted_at_ms = 100;
    Command c; c.player_id = 2; c.type = CommandType::PlaceBid;
    c.suit = Suit::Clubs;  c.price = 3; c.submitted_at_ms = 200;

    // Schedule in reverse-time order; process_next_command should still
    // execute by submitted_at_ms.
    s.schedule_command(a);
    s.schedule_command(b);
    s.schedule_command(c);

    auto e1 = s.process_next_command();   // expect t=100, suit=spades, price=2
    auto e2 = s.process_next_command();   // expect t=200, suit=clubs,  price=3
    auto e3 = s.process_next_command();   // expect t=300, suit=hearts, price=1

    FIGGIE_REQUIRE_EQ(e1[0].time_ms, 100);
    FIGGIE_REQUIRE_EQ(e1[0].suit.value(), Suit::Spades);
    FIGGIE_REQUIRE_EQ(e2[0].time_ms, 200);
    FIGGIE_REQUIRE_EQ(e2[0].suit.value(), Suit::Clubs);
    FIGGIE_REQUIRE_EQ(e3[0].time_ms, 300);
    FIGGIE_REQUIRE_EQ(e3[0].suit.value(), Suit::Hearts);
}

FIGGIE_TEST_CASE("Same-time commands process by sequence_number") {
    GameServer s(cfg(2));
    s.start_round();

    Command a; a.player_id = 0; a.type = CommandType::PlaceBid;
    a.suit = Suit::Hearts; a.price = 1; a.submitted_at_ms = 500;
    a.sequence_number = 10;
    Command b; b.player_id = 1; b.type = CommandType::PlaceBid;
    b.suit = Suit::Spades; b.price = 2; b.submitted_at_ms = 500;
    b.sequence_number = 5;

    s.schedule_command(a);
    s.schedule_command(b);

    auto e1 = s.process_next_command();
    auto e2 = s.process_next_command();

    // b has a smaller sequence number, so it should pop first.
    FIGGIE_REQUIRE_EQ(e1[0].suit.value(), Suit::Spades);
    FIGGIE_REQUIRE_EQ(e2[0].suit.value(), Suit::Hearts);
}

FIGGIE_TEST_CASE("Commands after round_length_ms are rejected") {
    GameServer s(cfg(3));   // round_length_ms = 1000
    s.start_round();

    Command a; a.player_id = 0; a.type = CommandType::PlaceBid;
    a.suit = Suit::Hearts; a.price = 1; a.submitted_at_ms = 5000;  // past end

    s.schedule_command(a);
    auto evs = s.process_next_command();
    FIGGIE_REQUIRE_EQ(evs[0].type, EventType::CommandRejected);
}

FIGGIE_TEST_CASE("Same-timestamp accepts: first wins, second is rejected") {
    GameServer s(cfg(7));
    s.start_round();
    PlayerId seller = with_suit(s, Suit::Hearts);
    FIGGIE_REQUIRE(seller >= 0);
    PlayerId buyer1 = -1, buyer2 = -1;
    for (int i = 0; i < 4; ++i) {
        if (i == seller) continue;
        if (buyer1 < 0) buyer1 = i;
        else if (buyer2 < 0) buyer2 = i;
    }
    FIGGIE_REQUIRE(buyer1 >= 0 && buyer2 >= 0);

    Command place; place.player_id = seller; place.type = CommandType::PlaceOffer;
    place.suit = Suit::Hearts; place.price = 5; place.submitted_at_ms = 100;
    s.schedule_command(place);
    s.process_next_command();
    QuoteId qid = s.state_for_testing().book.all_offers().front().id;

    Command a1; a1.player_id = buyer1; a1.type = CommandType::AcceptOffer;
    a1.quote_id = qid; a1.submitted_at_ms = 200; a1.sequence_number = 100;
    Command a2; a2.player_id = buyer2; a2.type = CommandType::AcceptOffer;
    a2.quote_id = qid; a2.submitted_at_ms = 200; a2.sequence_number = 200;
    s.schedule_command(a1);
    s.schedule_command(a2);

    auto first = s.process_next_command();
    auto second = s.process_next_command();

    bool first_traded = false;
    for (const auto& e : first) if (e.type == EventType::TradeExecuted) first_traded = true;
    FIGGIE_REQUIRE(first_traded);
    FIGGIE_REQUIRE_EQ(second[0].type, EventType::CommandRejected);
}

FIGGIE_TEST_CASE("Time advances monotonically") {
    GameServer s(cfg(11));
    s.start_round();
    Command a; a.player_id = 0; a.type = CommandType::PlaceBid;
    a.suit = Suit::Hearts; a.price = 1; a.submitted_at_ms = 100;
    Command b; b.player_id = 1; b.type = CommandType::PlaceBid;
    b.suit = Suit::Spades; b.price = 2; b.submitted_at_ms = 50;  // earlier
    s.schedule_command(a);
    s.schedule_command(b);
    s.process_next_command();
    std::int64_t after_first = s.now_ms();
    s.process_next_command();
    std::int64_t after_second = s.now_ms();
    FIGGIE_REQUIRE(after_second >= after_first);
}

FIGGIE_TEST_MAIN()
