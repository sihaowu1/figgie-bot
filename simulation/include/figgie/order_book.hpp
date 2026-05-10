#pragma once

#include <array>
#include <optional>
#include <vector>

#include "figgie/quote.hpp"
#include "figgie/types.hpp"

namespace figgie {

// Per-suit bid/offer book. Stores active quotes for a single suit.
struct SuitOrderBook {
    Suit suit = Suit::Hearts;
    std::vector<Quote> bids;
    std::vector<Quote> offers;
};

// Aggregate book covering all four suits.
class OrderBook {
public:
    OrderBook();

    // Adds an active quote. The caller is responsible for ensuring the quote
    // has a valid id and side; this function does not validate price or
    // ownership rules — it only maintains book ordering.
    void add_quote(const Quote& quote);

    // Cancel a quote owned by `player_id`. Returns true if the quote was found
    // and removed; false if not found or owned by someone else.
    bool cancel_quote(QuoteId id, PlayerId player_id);

    // Find a quote by id across all suits and sides.
    const Quote* find_quote(QuoteId id) const;
    Quote* find_quote(QuoteId id);

    // Remove a quote unconditionally. Returns true if removed.
    bool remove_quote(QuoteId id);

    // Remove every quote from every suit (used after a trade executes).
    void clear_all();

    // Best-bid: highest price, then earliest time, then lowest sequence.
    std::optional<Quote> best_bid(Suit s) const;
    // Best-offer: lowest price, then earliest time, then lowest sequence.
    std::optional<Quote> best_offer(Suit s) const;

    // All bids/offers for a single suit, ordered best-first.
    std::vector<Quote> bids_for_suit(Suit s) const;
    std::vector<Quote> offers_for_suit(Suit s) const;

    // All bids/offers across every suit, ordered best-first within each suit.
    std::vector<Quote> all_bids() const;
    std::vector<Quote> all_offers() const;
    std::vector<Quote> all_quotes() const;

    // Direct access to the per-suit book (read-only).
    const SuitOrderBook& book_for(Suit s) const { return books_[suit_to_index(s)]; }

private:
    static bool bid_better(const Quote& a, const Quote& b);
    static bool offer_better(const Quote& a, const Quote& b);

    // Reorder a side after insertion to maintain best-first ordering.
    void resort_bids(Suit s);
    void resort_offers(Suit s);

    std::array<SuitOrderBook, kNumSuits> books_;
};

}  // namespace figgie
