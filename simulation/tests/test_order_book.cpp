#include "figgie/order_book.hpp"
#include "test_util.hpp"

using namespace figgie;

namespace {

Quote make_quote(QuoteId id, PlayerId pid, Suit s, QuoteSide side, int price,
                 std::int64_t t, std::uint64_t seq) {
    Quote q;
    q.id = id;
    q.player_id = pid;
    q.suit = s;
    q.side = side;
    q.price = price;
    q.submitted_at_ms = t;
    q.sequence_number = seq;
    q.active = true;
    return q;
}

}  // namespace

FIGGIE_TEST_CASE("bids ordered by higher price, then earlier time, then lower seq") {
    OrderBook book;
    book.add_quote(make_quote(1, 0, Suit::Hearts, QuoteSide::Bid, 5, 100, 1));
    book.add_quote(make_quote(2, 1, Suit::Hearts, QuoteSide::Bid, 7, 200, 2));
    book.add_quote(make_quote(3, 2, Suit::Hearts, QuoteSide::Bid, 7, 200, 3));
    book.add_quote(make_quote(4, 3, Suit::Hearts, QuoteSide::Bid, 7, 150, 4));
    auto bids = book.bids_for_suit(Suit::Hearts);
    FIGGIE_REQUIRE_EQ(static_cast<int>(bids.size()), 4);
    // First: price=7, time=150 (quote 4)
    FIGGIE_REQUIRE_EQ(bids[0].id, static_cast<QuoteId>(4));
    // Second: price=7, time=200, seq=2 (quote 2)
    FIGGIE_REQUIRE_EQ(bids[1].id, static_cast<QuoteId>(2));
    // Third: price=7, time=200, seq=3 (quote 3)
    FIGGIE_REQUIRE_EQ(bids[2].id, static_cast<QuoteId>(3));
    // Fourth: price=5 (quote 1)
    FIGGIE_REQUIRE_EQ(bids[3].id, static_cast<QuoteId>(1));
}

FIGGIE_TEST_CASE("offers ordered by lower price, then earlier time, then lower seq") {
    OrderBook book;
    book.add_quote(make_quote(1, 0, Suit::Spades, QuoteSide::Offer, 9, 100, 1));
    book.add_quote(make_quote(2, 1, Suit::Spades, QuoteSide::Offer, 7, 200, 2));
    book.add_quote(make_quote(3, 2, Suit::Spades, QuoteSide::Offer, 7, 100, 3));
    book.add_quote(make_quote(4, 3, Suit::Spades, QuoteSide::Offer, 7, 100, 2));
    auto offers = book.offers_for_suit(Suit::Spades);
    // First: 7,100,seq=2 -> quote 4
    FIGGIE_REQUIRE_EQ(offers[0].id, static_cast<QuoteId>(4));
    // Second: 7,100,seq=3 -> quote 3
    FIGGIE_REQUIRE_EQ(offers[1].id, static_cast<QuoteId>(3));
    // Third: 7,200,seq=2 -> quote 2
    FIGGIE_REQUIRE_EQ(offers[2].id, static_cast<QuoteId>(2));
    // Fourth: 9 -> quote 1
    FIGGIE_REQUIRE_EQ(offers[3].id, static_cast<QuoteId>(1));
}

FIGGIE_TEST_CASE("best_bid and best_offer return the highest priority quote") {
    OrderBook book;
    book.add_quote(make_quote(1, 0, Suit::Hearts, QuoteSide::Bid,    5, 100, 1));
    book.add_quote(make_quote(2, 1, Suit::Hearts, QuoteSide::Bid,    8, 110, 2));
    book.add_quote(make_quote(3, 0, Suit::Hearts, QuoteSide::Offer, 10, 100, 3));
    book.add_quote(make_quote(4, 1, Suit::Hearts, QuoteSide::Offer,  9, 110, 4));
    auto bb = book.best_bid(Suit::Hearts);
    auto bo = book.best_offer(Suit::Hearts);
    FIGGIE_REQUIRE(bb.has_value());
    FIGGIE_REQUIRE(bo.has_value());
    FIGGIE_REQUIRE_EQ(bb->id, static_cast<QuoteId>(2));
    FIGGIE_REQUIRE_EQ(bo->id, static_cast<QuoteId>(4));
}

FIGGIE_TEST_CASE("cancel_quote removes the quote when owner matches") {
    OrderBook book;
    book.add_quote(make_quote(1, 0, Suit::Diamonds, QuoteSide::Bid, 4, 100, 1));
    FIGGIE_REQUIRE(book.cancel_quote(1, 0));
    FIGGIE_REQUIRE(book.find_quote(1) == nullptr);
}

FIGGIE_TEST_CASE("cancel_quote rejects another player's quote") {
    OrderBook book;
    book.add_quote(make_quote(1, 0, Suit::Diamonds, QuoteSide::Bid, 4, 100, 1));
    FIGGIE_REQUIRE(!book.cancel_quote(1, 1));
    FIGGIE_REQUIRE(book.find_quote(1) != nullptr);
}

FIGGIE_TEST_CASE("clear_all removes every quote across suits and sides") {
    OrderBook book;
    book.add_quote(make_quote(1, 0, Suit::Hearts,   QuoteSide::Bid,    5, 100, 1));
    book.add_quote(make_quote(2, 1, Suit::Diamonds, QuoteSide::Offer,  6, 110, 2));
    book.add_quote(make_quote(3, 2, Suit::Clubs,    QuoteSide::Bid,    7, 120, 3));
    book.add_quote(make_quote(4, 3, Suit::Spades,   QuoteSide::Offer,  8, 130, 4));
    FIGGIE_REQUIRE_EQ(static_cast<int>(book.all_quotes().size()), 4);
    book.clear_all();
    FIGGIE_REQUIRE_EQ(static_cast<int>(book.all_quotes().size()), 0);
}

FIGGIE_TEST_CASE("find_quote works across suits and sides") {
    OrderBook book;
    book.add_quote(make_quote(11, 0, Suit::Hearts,   QuoteSide::Bid,    5, 100, 1));
    book.add_quote(make_quote(22, 1, Suit::Diamonds, QuoteSide::Offer,  6, 110, 2));
    book.add_quote(make_quote(33, 2, Suit::Clubs,    QuoteSide::Bid,    7, 120, 3));
    book.add_quote(make_quote(44, 3, Suit::Spades,   QuoteSide::Offer,  8, 130, 4));
    FIGGIE_REQUIRE(book.find_quote(11) != nullptr);
    FIGGIE_REQUIRE(book.find_quote(22) != nullptr);
    FIGGIE_REQUIRE(book.find_quote(33) != nullptr);
    FIGGIE_REQUIRE(book.find_quote(44) != nullptr);
    FIGGIE_REQUIRE(book.find_quote(99) == nullptr);
    FIGGIE_REQUIRE_EQ(book.find_quote(33)->suit, Suit::Clubs);
}

FIGGIE_TEST_CASE("remove_quote removes irrespective of owner") {
    OrderBook book;
    book.add_quote(make_quote(1, 0, Suit::Hearts, QuoteSide::Bid, 5, 100, 1));
    FIGGIE_REQUIRE(book.remove_quote(1));
    FIGGIE_REQUIRE(book.find_quote(1) == nullptr);
    FIGGIE_REQUIRE(!book.remove_quote(1));
}

// ---------------------------------------------------------------------------
// Intrusive-list specifics: FIFO time priority within a level, and the
// per-price "level tail" index staying correct across cancels and re-inserts.
// ---------------------------------------------------------------------------

FIGGIE_TEST_CASE("quotes at the same price keep FIFO (earliest) time priority") {
    OrderBook book;
    // Monotonic arrival, as the live exchange always feeds it: each new quote
    // is the newest at its price and lands on that level's tail in O(1).
    book.add_quote(make_quote(1, 0, Suit::Hearts, QuoteSide::Bid, 5, 100, 1));
    book.add_quote(make_quote(2, 1, Suit::Hearts, QuoteSide::Bid, 5, 200, 2));
    book.add_quote(make_quote(3, 2, Suit::Hearts, QuoteSide::Bid, 5, 300, 3));
    auto bids = book.bids_for_suit(Suit::Hearts);
    FIGGIE_REQUIRE_EQ(static_cast<int>(bids.size()), 3);
    FIGGIE_REQUIRE_EQ(bids[0].id, static_cast<QuoteId>(1));
    FIGGIE_REQUIRE_EQ(bids[1].id, static_cast<QuoteId>(2));
    FIGGIE_REQUIRE_EQ(bids[2].id, static_cast<QuoteId>(3));
}

FIGGIE_TEST_CASE("cancelling a level's tail still appends the next quote in order") {
    OrderBook book;
    book.add_quote(make_quote(1, 0, Suit::Hearts, QuoteSide::Bid, 5, 100, 1));
    book.add_quote(make_quote(2, 1, Suit::Hearts, QuoteSide::Bid, 5, 200, 2));  // level tail
    FIGGIE_REQUIRE(book.cancel_quote(2, 1));  // remove the level tail
    book.add_quote(make_quote(3, 2, Suit::Hearts, QuoteSide::Bid, 5, 300, 3));
    auto bids = book.bids_for_suit(Suit::Hearts);
    FIGGIE_REQUIRE_EQ(static_cast<int>(bids.size()), 2);
    FIGGIE_REQUIRE_EQ(bids[0].id, static_cast<QuoteId>(1));
    FIGGIE_REQUIRE_EQ(bids[1].id, static_cast<QuoteId>(3));
}

FIGGIE_TEST_CASE("cancelling the only quote at a price lets the level be rebuilt") {
    OrderBook book;
    book.add_quote(make_quote(1, 0, Suit::Hearts, QuoteSide::Bid, 7, 100, 1));
    book.add_quote(make_quote(2, 1, Suit::Hearts, QuoteSide::Bid, 5, 200, 2));
    FIGGIE_REQUIRE(book.cancel_quote(1, 0));  // erases the price-7 level entirely
    book.add_quote(make_quote(3, 2, Suit::Hearts, QuoteSide::Bid, 7, 300, 3));  // recreates it
    auto bids = book.bids_for_suit(Suit::Hearts);
    FIGGIE_REQUIRE_EQ(static_cast<int>(bids.size()), 2);
    FIGGIE_REQUIRE_EQ(bids[0].id, static_cast<QuoteId>(3));  // price 7 ranks first
    FIGGIE_REQUIRE_EQ(bids[1].id, static_cast<QuoteId>(2));  // price 5 second
    auto bb = book.best_bid(Suit::Hearts);
    FIGGIE_REQUIRE(bb.has_value());
    FIGGIE_REQUIRE_EQ(bb->id, static_cast<QuoteId>(3));
}

FIGGIE_TEST_CASE("offers across many price levels stay sorted as levels appear") {
    OrderBook book;
    // Insert worst-first so every quote opens a brand-new, better price level
    // (exercises the new-level splice path repeatedly).
    book.add_quote(make_quote(1, 0, Suit::Clubs, QuoteSide::Offer, 9, 100, 1));
    book.add_quote(make_quote(2, 1, Suit::Clubs, QuoteSide::Offer, 8, 200, 2));
    book.add_quote(make_quote(3, 2, Suit::Clubs, QuoteSide::Offer, 6, 300, 3));
    book.add_quote(make_quote(4, 3, Suit::Clubs, QuoteSide::Offer, 7, 400, 4));
    auto offers = book.offers_for_suit(Suit::Clubs);
    FIGGIE_REQUIRE_EQ(static_cast<int>(offers.size()), 4);
    FIGGIE_REQUIRE_EQ(offers[0].id, static_cast<QuoteId>(3));  // 6
    FIGGIE_REQUIRE_EQ(offers[1].id, static_cast<QuoteId>(4));  // 7
    FIGGIE_REQUIRE_EQ(offers[2].id, static_cast<QuoteId>(2));  // 8
    FIGGIE_REQUIRE_EQ(offers[3].id, static_cast<QuoteId>(1));  // 9
}

FIGGIE_TEST_CASE("suits and sides are independent") {
    OrderBook book;
    book.add_quote(make_quote(1, 0, Suit::Hearts,   QuoteSide::Bid,   5, 100, 1));
    book.add_quote(make_quote(2, 1, Suit::Hearts,   QuoteSide::Offer, 9, 110, 2));
    book.add_quote(make_quote(3, 2, Suit::Diamonds, QuoteSide::Bid,   4, 120, 3));
    FIGGIE_REQUIRE_EQ(static_cast<int>(book.bids_for_suit(Suit::Hearts).size()), 1);
    FIGGIE_REQUIRE_EQ(static_cast<int>(book.offers_for_suit(Suit::Hearts).size()), 1);
    FIGGIE_REQUIRE_EQ(static_cast<int>(book.bids_for_suit(Suit::Diamonds).size()), 1);
    FIGGIE_REQUIRE_EQ(static_cast<int>(book.offers_for_suit(Suit::Diamonds).size()), 0);
    FIGGIE_REQUIRE_EQ(static_cast<int>(book.all_quotes().size()), 3);
}

FIGGIE_TEST_CASE("clear_all leaves the book reusable (nodes recycled)") {
    OrderBook book;
    for (QuoteId i = 1; i <= 5; ++i) {
        book.add_quote(make_quote(i, 0, Suit::Spades, QuoteSide::Bid, 5,
                                  100 * static_cast<std::int64_t>(i), i));
    }
    book.clear_all();
    FIGGIE_REQUIRE_EQ(static_cast<int>(book.all_quotes().size()), 0);
    FIGGIE_REQUIRE(book.find_quote(3) == nullptr);
    // Reuse after clearing: ordering must still be correct on recycled storage.
    book.add_quote(make_quote(10, 0, Suit::Spades, QuoteSide::Bid, 6, 100, 10));
    book.add_quote(make_quote(11, 1, Suit::Spades, QuoteSide::Bid, 8, 200, 11));
    auto bids = book.bids_for_suit(Suit::Spades);
    FIGGIE_REQUIRE_EQ(static_cast<int>(bids.size()), 2);
    FIGGIE_REQUIRE_EQ(bids[0].id, static_cast<QuoteId>(11));  // price 8 first
    FIGGIE_REQUIRE_EQ(bids[1].id, static_cast<QuoteId>(10));  // price 6 second
}

FIGGIE_TEST_CASE("cancelling the best bid promotes the next-best") {
    OrderBook book;
    book.add_quote(make_quote(1, 0, Suit::Hearts, QuoteSide::Bid, 5, 100, 1));
    book.add_quote(make_quote(2, 1, Suit::Hearts, QuoteSide::Bid, 8, 110, 2));
    book.add_quote(make_quote(3, 2, Suit::Hearts, QuoteSide::Bid, 6, 120, 3));
    FIGGIE_REQUIRE_EQ(book.best_bid(Suit::Hearts)->id, static_cast<QuoteId>(2));
    FIGGIE_REQUIRE(book.cancel_quote(2, 1));
    FIGGIE_REQUIRE_EQ(book.best_bid(Suit::Hearts)->id, static_cast<QuoteId>(3));
    FIGGIE_REQUIRE(book.cancel_quote(3, 2));
    FIGGIE_REQUIRE_EQ(book.best_bid(Suit::Hearts)->id, static_cast<QuoteId>(1));
    FIGGIE_REQUIRE(book.cancel_quote(1, 0));
    FIGGIE_REQUIRE(!book.best_bid(Suit::Hearts).has_value());
}

FIGGIE_TEST_MAIN()
