#include "figgie/server.hpp"
#include "test_util.hpp"

using namespace figgie;

namespace {

GameConfig cfg(std::uint64_t seed = 7) {
    GameConfig c;
    c.num_players = 4;
    c.starting_cash = 350;
    c.pot_size = 200;
    c.round_length_ms = 30000;
    c.seed = seed;
    return c;
}

PlayerId find_with_suit(const GameServer& s, Suit suit) {
    for (const auto& p : s.state_for_testing().players)
        if (p.inventory[suit_to_index(suit)] > 0) return p.id;
    return -1;
}

PlayerId find_without_suit(const GameServer& s, Suit suit) {
    for (const auto& p : s.state_for_testing().players)
        if (p.inventory[suit_to_index(suit)] == 0) return p.id;
    return -1;
}

Command place_offer(PlayerId p, Suit s, int price, std::int64_t t) {
    Command c; c.player_id = p; c.type = CommandType::PlaceOffer;
    c.suit = s; c.price = price; c.submitted_at_ms = t; return c;
}
Command place_bid(PlayerId p, Suit s, int price, std::int64_t t) {
    Command c; c.player_id = p; c.type = CommandType::PlaceBid;
    c.suit = s; c.price = price; c.submitted_at_ms = t; return c;
}
Command accept_offer(PlayerId p, QuoteId q, std::int64_t t) {
    Command c; c.player_id = p; c.type = CommandType::AcceptOffer;
    c.quote_id = q; c.submitted_at_ms = t; return c;
}
Command accept_bid(PlayerId p, QuoteId q, std::int64_t t) {
    Command c; c.player_id = p; c.type = CommandType::AcceptBid;
    c.quote_id = q; c.submitted_at_ms = t; return c;
}

}  // namespace

FIGGIE_TEST_CASE("AcceptOffer transfers card and cash") {
    GameServer server(cfg());
    server.start_round();
    PlayerId seller = find_with_suit(server, Suit::Hearts);
    FIGGIE_REQUIRE(seller >= 0);
    PlayerId buyer = (seller + 1) % 4;

    int seller_cash_before = server.state_for_testing().players[seller].cash;
    int buyer_cash_before  = server.state_for_testing().players[buyer].cash;
    int seller_h_before    = server.state_for_testing().players[seller].inventory[suit_to_index(Suit::Hearts)];
    int buyer_h_before     = server.state_for_testing().players[buyer ].inventory[suit_to_index(Suit::Hearts)];

    server.schedule_command(place_offer(seller, Suit::Hearts, 5, 100));
    server.process_next_command();
    QuoteId qid = server.state_for_testing().book.all_offers().front().id;

    server.schedule_command(accept_offer(buyer, qid, 110));
    server.process_next_command();

    const auto& s = server.state_for_testing();
    FIGGIE_REQUIRE_EQ(s.players[seller].cash, seller_cash_before + 5);
    FIGGIE_REQUIRE_EQ(s.players[buyer ].cash, buyer_cash_before  - 5);
    FIGGIE_REQUIRE_EQ(s.players[seller].inventory[suit_to_index(Suit::Hearts)], seller_h_before - 1);
    FIGGIE_REQUIRE_EQ(s.players[buyer ].inventory[suit_to_index(Suit::Hearts)], buyer_h_before  + 1);
    FIGGIE_REQUIRE_EQ(static_cast<int>(s.trade_history.size()), 1);
    FIGGIE_REQUIRE_EQ(s.trade_history[0].buyer, buyer);
    FIGGIE_REQUIRE_EQ(s.trade_history[0].seller, seller);
}

FIGGIE_TEST_CASE("AcceptBid transfers card and cash") {
    GameServer server(cfg(11));
    server.start_round();
    PlayerId buyer  = 0;
    PlayerId seller = find_with_suit(server, Suit::Diamonds);
    FIGGIE_REQUIRE(seller >= 0);
    if (seller == buyer) buyer = (buyer + 1) % 4;
    if (seller == buyer) buyer = (buyer + 1) % 4;

    server.schedule_command(place_bid(buyer, Suit::Diamonds, 4, 100));
    server.process_next_command();
    QuoteId qid = server.state_for_testing().book.all_bids().front().id;

    int seller_cash_before = server.state_for_testing().players[seller].cash;
    int buyer_cash_before  = server.state_for_testing().players[buyer].cash;

    server.schedule_command(accept_bid(seller, qid, 110));
    server.process_next_command();
    const auto& s = server.state_for_testing();
    FIGGIE_REQUIRE_EQ(s.players[buyer ].cash, buyer_cash_before  - 4);
    FIGGIE_REQUIRE_EQ(s.players[seller].cash, seller_cash_before + 4);
    FIGGIE_REQUIRE_EQ(static_cast<int>(s.trade_history.size()), 1);
}

FIGGIE_TEST_CASE("Seller without the card is rejected on AcceptBid") {
    // Search across seeds for one where some player owns 0 cards of a
    // specific suit (this happens in the vast majority of seeds).
    Suit chosen = Suit::Hearts;
    PlayerId no_card_player = -1;
    PlayerId card_holder = -1;
    std::uint64_t use_seed = 0;
    for (std::uint64_t seed = 1; seed < 200 && no_card_player < 0; ++seed) {
        GameServer probe(cfg(seed));
        probe.start_round();
        for (int s = 0; s < kNumSuits && no_card_player < 0; ++s) {
            Suit suit = static_cast<Suit>(s);
            PlayerId nc = find_without_suit(probe, suit);
            PlayerId wc = find_with_suit(probe, suit);
            if (nc >= 0 && wc >= 0 && nc != wc) {
                chosen = suit;
                no_card_player = nc;
                card_holder = wc;
                use_seed = seed;
            }
        }
    }
    FIGGIE_REQUIRE(no_card_player >= 0);
    FIGGIE_REQUIRE(card_holder >= 0);

    GameServer server(cfg(use_seed));
    server.start_round();
    PlayerId buyer = card_holder;
    server.schedule_command(place_bid(buyer, chosen, 3, 100));
    server.process_next_command();
    QuoteId qid = server.state_for_testing().book.all_bids().front().id;

    server.schedule_command(accept_bid(no_card_player, qid, 110));
    auto evs = server.process_next_command();
    FIGGIE_REQUIRE_EQ(evs[0].type, EventType::CommandRejected);
}

FIGGIE_TEST_CASE("Buyer without cash is rejected on AcceptOffer") {
    GameConfig c = cfg(17);
    c.starting_cash = 2;  // very poor players
    GameServer server(c);
    server.start_round();
    PlayerId seller = find_with_suit(server, Suit::Spades);
    FIGGIE_REQUIRE(seller >= 0);
    PlayerId buyer = (seller + 1) % 4;

    server.schedule_command(place_offer(seller, Suit::Spades, 100, 100));
    server.process_next_command();
    QuoteId qid = server.state_for_testing().book.all_offers().front().id;

    server.schedule_command(accept_offer(buyer, qid, 110));
    auto evs = server.process_next_command();
    FIGGIE_REQUIRE_EQ(evs[0].type, EventType::CommandRejected);
}

FIGGIE_TEST_CASE("Self-trade is rejected") {
    GameServer server(cfg(19));
    server.start_round();
    PlayerId seller = find_with_suit(server, Suit::Hearts);
    FIGGIE_REQUIRE(seller >= 0);
    server.schedule_command(place_offer(seller, Suit::Hearts, 4, 100));
    server.process_next_command();
    QuoteId qid = server.state_for_testing().book.all_offers().front().id;

    server.schedule_command(accept_offer(seller, qid, 110));
    auto evs = server.process_next_command();
    FIGGIE_REQUIRE_EQ(evs[0].type, EventType::CommandRejected);
}

FIGGIE_TEST_CASE("Negative price is rejected on PlaceBid and PlaceOffer") {
    GameServer server(cfg(23));
    server.start_round();
    Command b; b.player_id = 0; b.type = CommandType::PlaceBid;
    b.suit = Suit::Hearts; b.price = -1; b.submitted_at_ms = 100;
    server.schedule_command(b);
    auto evs = server.process_next_command();
    FIGGIE_REQUIRE_EQ(evs[0].type, EventType::CommandRejected);

    Command o; o.player_id = 0; o.type = CommandType::PlaceOffer;
    o.suit = Suit::Hearts; o.price = -5; o.submitted_at_ms = 110;
    server.schedule_command(o);
    auto evs2 = server.process_next_command();
    FIGGIE_REQUIRE_EQ(evs2[0].type, EventType::CommandRejected);
}

FIGGIE_TEST_MAIN()
