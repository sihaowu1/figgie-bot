#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <unordered_map>
#include <vector>

#include "figgie/quote.hpp"
#include "figgie/types.hpp"

namespace figgie {

namespace detail {

// Intrusive list node. The forward/backward links live *inside* the element
// record itself (hence "intrusive"), so adding or removing a quote is a couple
// of pointer assignments — no element copying, array shifting, or reallocation.
// `pool_next` threads the node onto the OrderBook's free list while it is idle.
struct QuoteNode {
    Quote quote;
    QuoteNode* prev = nullptr;       // toward better priority (head)
    QuoteNode* next = nullptr;       // toward worse priority (tail)
    QuoteNode* pool_next = nullptr;  // free-list link when recycled
};

}  // namespace detail

// One side (all bids, or all offers) of a single suit, stored as an intrusive
// doubly-linked list kept in strict price-time priority order: head() is the
// best quote, and walking `next` yields strictly worsening priority.
//
// The exchange feeds quotes in strictly increasing (submitted_at_ms,
// sequence_number) order, so a newly arriving quote is normally the lowest
// time-priority at its price and is simply spliced onto the tail of its price
// level — O(1). A per-price "level tail" index supplies that splice point in
// O(1); only the first quote at a brand-new price walks the (handful of)
// existing price levels to find its slot, and a rare out-of-order arrival walks
// back within its own level. The list never owns its nodes: the parent
// OrderBook allocates and recycles them.
class QuoteSideList {
public:
    // Returns true if price `a` outranks price `b` on this side (bids: higher
    // price wins; offers: lower price wins).
    using PriceBetter = bool (*)(int a, int b);

    void set_better(PriceBetter better) noexcept { better_ = better; }

    bool empty() const noexcept { return head_ == nullptr; }
    std::size_t size() const noexcept { return size_; }
    const detail::QuoteNode* head() const noexcept { return head_; }
    const Quote* best() const noexcept { return head_ ? &head_->quote : nullptr; }

    // Splice a pre-filled node into priority order. O(1) on the common path
    // (append to an existing price level's tail).
    void insert(detail::QuoteNode* node);

    // Unlink a node known to belong to this list. O(1).
    void unlink(detail::QuoteNode* node);

    // Append every quote, best-first, onto `out`.
    void collect(std::vector<Quote>& out) const;

    // Drop all links without freeing nodes (the OrderBook recycles them).
    void reset() noexcept;

private:
    PriceBetter better_ = nullptr;
    detail::QuoteNode* head_ = nullptr;
    detail::QuoteNode* tail_ = nullptr;
    std::size_t size_ = 0;
    // price -> last node currently at that price level (its FIFO tail).
    std::unordered_map<int, detail::QuoteNode*> level_tail_;
};

// Aggregate book covering all four suits. Move-only: it owns its node storage.
class OrderBook {
public:
    OrderBook();

    // Adds an active quote. The caller is responsible for ensuring the quote
    // has a valid id and side; this function does not validate price or
    // ownership rules — it only maintains book ordering. O(1) on the common
    // insertion path.
    void add_quote(const Quote& quote);

    // Cancel a quote owned by `player_id`. Returns true if the quote was found
    // and removed; false if not found or owned by someone else. O(1).
    bool cancel_quote(QuoteId id, PlayerId player_id);

    // Find a quote by id across all suits and sides. O(1).
    const Quote* find_quote(QuoteId id) const;
    Quote* find_quote(QuoteId id);

    // Remove a quote unconditionally. Returns true if removed. O(1).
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

private:
    QuoteSideList& side_list(Suit s, QuoteSide side);
    const QuoteSideList& side_list(Suit s, QuoteSide side) const;

    // Pull a node from the free list (or grow the arena), copy `q` into it.
    detail::QuoteNode* acquire_node(const Quote& q);
    // Return a node to the free list for reuse.
    void release_node(detail::QuoteNode* node) noexcept;

    std::array<QuoteSideList, kNumSuits> bids_;
    std::array<QuoteSideList, kNumSuits> offers_;

    // Id -> node index gives O(1) find / cancel / remove.
    std::unordered_map<QuoteId, detail::QuoteNode*> by_id_;

    // Node storage. unique_ptr keeps the OrderBook leak-free and move-only;
    // freed nodes are recycled through `free_list_` rather than deallocated.
    std::vector<std::unique_ptr<detail::QuoteNode>> arena_;
    detail::QuoteNode* free_list_ = nullptr;
};

}  // namespace figgie
