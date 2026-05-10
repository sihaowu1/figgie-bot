#include <vector>

#include "figgie/server.hpp"
#include "test_util.hpp"

using namespace figgie;

namespace {

GameConfig small_cfg() {
    GameConfig c;
    c.num_players = 4;
    c.starting_cash = 350;
    c.pot_size = 200;
    c.round_length_ms = 30000;
    c.seed = 12345;
    return c;
}

// Find a player who has at least one card of the given suit, by querying
// the server's PlayerView for each player. Returns -1 if none.
PlayerId player_with_suit(const GameServer& server, Suit s) {
    const auto& state = server.state_for_testing();
    for (const auto& p : state.players) {
        if (p.inventory[suit_to_index(s)] > 0) return p.id;
    }
    return -1;
}

Command bid(PlayerId p, Suit s, int price, std::int64_t t) {
    Command c; c.player_id = p; c.type = CommandType::PlaceBid;
    c.suit = s; c.price = price; c.submitted_at_ms = t;
    return c;
}
Command offer(PlayerId p, Suit s, int price, std::int64_t t) {
    Command c; c.player_id = p; c.type = CommandType::PlaceOffer;
    c.suit = s; c.price = price; c.submitted_at_ms = t;
    return c;
}
Command accept_offer(PlayerId p, QuoteId q, std::int64_t t) {
    Command c; c.player_id = p; c.type = CommandType::AcceptOffer;
    c.quote_id = q; c.submitted_at_ms = t;
    return c;
}
Command cancel(PlayerId p, QuoteId q, std::int64_t t) {
    Command c; c.player_id = p; c.type = CommandType::CancelQuote;
    c.quote_id = q; c.submitted_at_ms = t;
    return c;
}

}  // namespace

FIGGIE_TEST_CASE("PlaceBid creates an active bid in the correct suit book") {
    GameServer server(small_cfg());
    server.start_round();
    server.schedule_command(bid(0, Suit::Hearts, 5, 100));
    server.process_next_command();
    auto bids = server.state_for_testing().book.bids_for_suit(Suit::Hearts);
    FIGGIE_REQUIRE_EQ(static_cast<int>(bids.size()), 1);
    FIGGIE_REQUIRE_EQ(bids[0].player_id, 0);
    FIGGIE_REQUIRE_EQ(bids[0].price, 5);
    FIGGIE_REQUIRE(bids[0].active);
}

FIGGIE_TEST_CASE("PlaceOffer requires owning a card of that suit") {
    GameServer server(small_cfg());
    server.start_round();
    PlayerId owner = player_with_suit(server, Suit::Hearts);
    FIGGIE_REQUIRE(owner >= 0);
    // Find a player who does not own hearts.
    PlayerId non_owner = -1;
    for (const auto& p : server.state_for_testing().players) {
        if (p.inventory[suit_to_index(Suit::Hearts)] == 0) { non_owner = p.id; break; }
    }
    if (non_owner >= 0) {
        server.schedule_command(offer(non_owner, Suit::Hearts, 5, 100));
        auto evs = server.process_next_command();
        FIGGIE_REQUIRE_EQ(static_cast<int>(evs.size()), 1);
        FIGGIE_REQUIRE_EQ(evs[0].type, EventType::CommandRejected);
    }
    server.schedule_command(offer(owner, Suit::Hearts, 5, 200));
    auto evs2 = server.process_next_command();
    FIGGIE_REQUIRE_EQ(static_cast<int>(evs2.size()), 1);
    FIGGIE_REQUIRE_EQ(evs2[0].type, EventType::OfferPlaced);
}

FIGGIE_TEST_CASE("CancelQuote only works for the quote owner") {
    GameServer server(small_cfg());
    server.start_round();
    PlayerId owner = player_with_suit(server, Suit::Hearts);
    FIGGIE_REQUIRE(owner >= 0);
    server.schedule_command(offer(owner, Suit::Hearts, 5, 100));
    server.process_next_command();

    QuoteId qid = server.state_for_testing().book.all_offers().front().id;
    PlayerId other = (owner + 1) % server.state_for_testing().config.num_players;

    server.schedule_command(cancel(other, qid, 200));
    auto rej = server.process_next_command();
    FIGGIE_REQUIRE_EQ(rej[0].type, EventType::CommandRejected);

    server.schedule_command(cancel(owner, qid, 300));
    auto ok = server.process_next_command();
    FIGGIE_REQUIRE_EQ(ok[0].type, EventType::QuoteCancelled);
    FIGGIE_REQUIRE_EQ(static_cast<int>(server.state_for_testing().book.all_offers().size()), 0);
}

FIGGIE_TEST_CASE("Quotes are cleared after a trade and accepting cleared is rejected") {
    GameServer server(small_cfg());
    server.start_round();
    PlayerId seller = player_with_suit(server, Suit::Hearts);
    FIGGIE_REQUIRE(seller >= 0);
    PlayerId buyer = (seller + 1) % server.state_for_testing().config.num_players;

    // Seller offers a heart for $5.
    server.schedule_command(offer(seller, Suit::Hearts, 5, 100));
    server.process_next_command();
    QuoteId offer_qid = server.state_for_testing().book.all_offers().front().id;

    // Add an unrelated bid that should be cleared by the trade.
    server.schedule_command(bid(buyer, Suit::Spades, 3, 110));
    server.process_next_command();
    FIGGIE_REQUIRE_EQ(static_cast<int>(server.state_for_testing().book.all_quotes().size()), 2);

    // Buyer accepts the offer; books should clear.
    server.schedule_command(accept_offer(buyer, offer_qid, 120));
    auto evs = server.process_next_command();
    bool saw_trade = false, saw_clear = false;
    for (const auto& e : evs) {
        if (e.type == EventType::TradeExecuted)  saw_trade = true;
        if (e.type == EventType::QuotesCleared)  saw_clear = true;
    }
    FIGGIE_REQUIRE(saw_trade);
    FIGGIE_REQUIRE(saw_clear);
    FIGGIE_REQUIRE_EQ(static_cast<int>(server.state_for_testing().book.all_quotes().size()), 0);

    // Accepting the cleared offer must be rejected.
    server.schedule_command(accept_offer(buyer, offer_qid, 130));
    auto rej = server.process_next_command();
    FIGGIE_REQUIRE_EQ(rej[0].type, EventType::CommandRejected);
}

FIGGIE_TEST_CASE("Crossing quotes auto-match at tick boundary at maker price") {
    GameServer server(small_cfg());
    server.start_round();
    PlayerId seller = player_with_suit(server, Suit::Hearts);
    FIGGIE_REQUIRE(seller >= 0);
    PlayerId buyer = -1;
    for (const auto& p : server.state_for_testing().players) {
        if (p.id != seller) { buyer = p.id; break; }
    }
    FIGGIE_REQUIRE(buyer >= 0);

    // Maker offers at 4; taker bids at 9 — crosses, but no auto-match yet
    // because matching is deferred to the tick boundary.
    server.schedule_command(offer(seller, Suit::Hearts, 4, 100));
    server.process_next_command();
    server.schedule_command(bid(buyer, Suit::Hearts, 9, 110));
    server.process_next_command();
    FIGGIE_REQUIRE_EQ(static_cast<int>(server.state_for_testing().trade_history.size()), 0);

    // Tick boundary: matching engine runs.
    auto evs = server.match_crossing_quotes();
    bool saw_trade = false, saw_clear = false;
    for (const auto& e : evs) {
        if (e.type == EventType::TradeExecuted)  saw_trade = true;
        if (e.type == EventType::QuotesCleared)  saw_clear = true;
    }
    FIGGIE_REQUIRE(saw_trade);
    FIGGIE_REQUIRE(saw_clear);
    FIGGIE_REQUIRE_EQ(static_cast<int>(server.state_for_testing().trade_history.size()), 1);
    // Maker (offer @4) sets the price.
    FIGGIE_REQUIRE_EQ(server.state_for_testing().trade_history[0].price, 4);
    FIGGIE_REQUIRE_EQ(server.state_for_testing().trade_history[0].buyer, buyer);
    FIGGIE_REQUIRE_EQ(server.state_for_testing().trade_history[0].seller, seller);
    FIGGIE_REQUIRE_EQ(static_cast<int>(server.state_for_testing().book.all_quotes().size()), 0);
}

FIGGIE_TEST_CASE("Maker price wins when bid is older than offer") {
    GameServer server(small_cfg());
    server.start_round();
    PlayerId seller = player_with_suit(server, Suit::Hearts);
    FIGGIE_REQUIRE(seller >= 0);
    PlayerId buyer = -1;
    for (const auto& p : server.state_for_testing().players) {
        if (p.id != seller) { buyer = p.id; break; }
    }
    FIGGIE_REQUIRE(buyer >= 0);

    // Bid @9 placed first (maker), then offer @4 (taker) — trade @9.
    server.schedule_command(bid(buyer, Suit::Hearts, 9, 100));
    server.process_next_command();
    server.schedule_command(offer(seller, Suit::Hearts, 4, 110));
    server.process_next_command();

    server.match_crossing_quotes();
    FIGGIE_REQUIRE_EQ(static_cast<int>(server.state_for_testing().trade_history.size()), 1);
    FIGGIE_REQUIRE_EQ(server.state_for_testing().trade_history[0].price, 9);
}

FIGGIE_TEST_CASE("Self-trade is not auto-matched") {
    GameServer server(small_cfg());
    server.start_round();
    PlayerId p0 = player_with_suit(server, Suit::Hearts);
    FIGGIE_REQUIRE(p0 >= 0);

    server.schedule_command(offer(p0, Suit::Hearts, 4, 100));
    server.process_next_command();
    server.schedule_command(bid(p0, Suit::Hearts, 9, 110));
    server.process_next_command();

    auto evs = server.match_crossing_quotes();
    FIGGIE_REQUIRE_EQ(static_cast<int>(evs.size()), 0);
    FIGGIE_REQUIRE_EQ(static_cast<int>(server.state_for_testing().trade_history.size()), 0);
}

FIGGIE_TEST_MAIN()
