#include "figgie/order_book.hpp"

namespace figgie {

using detail::QuoteNode;

namespace {

// Time-priority tie-break: true when `a` should rank *behind* `b` at the same
// price (later timestamp, then higher sequence number). This mirrors the
// secondary keys of the old comparator.
bool ranks_after(const Quote& a, const Quote& b) noexcept {
    if (a.submitted_at_ms != b.submitted_at_ms) return a.submitted_at_ms > b.submitted_at_ms;
    return a.sequence_number > b.sequence_number;
}

}  // namespace

// ---------------------------------------------------------------------------
// QuoteSideList
// ---------------------------------------------------------------------------

void QuoteSideList::insert(QuoteNode* node) {
    const int price = node->quote.price;

    if (!head_) {  // first quote on this side
        node->prev = node->next = nullptr;
        head_ = tail_ = node;
        level_tail_[price] = node;
        ++size_;
        return;
    }

    auto level_it = level_tail_.find(price);
    if (level_it == level_tail_.end()) {
        // Brand-new price level: walk level-by-level (not node-by-node) to find
        // the first level that this price outranks, and splice in just before
        // it. `level_tail_[p]->next` jumps straight past an entire level.
        QuoteNode* cur = head_;
        while (cur && better_(cur->quote.price, price)) {
            cur = level_tail_[cur->quote.price]->next;
        }
        if (!cur) {  // worst price on the book: append at the tail
            node->prev = tail_;
            node->next = nullptr;
            tail_->next = node;
            tail_ = node;
        } else {  // splice immediately before `cur`
            node->next = cur;
            node->prev = cur->prev;
            if (cur->prev) cur->prev->next = node;
            else head_ = node;
            cur->prev = node;
        }
        level_tail_[price] = node;
        ++size_;
        return;
    }

    QuoteNode* level_back = level_it->second;  // current FIFO tail at this price
    if (ranks_after(node->quote, level_back->quote)) {
        // Common path: the new quote is the newest at its price, so it becomes
        // the level's tail. O(1).
        node->prev = level_back;
        node->next = level_back->next;
        if (level_back->next) level_back->next->prev = node;
        else tail_ = node;
        level_back->next = node;
        level_it->second = node;
        ++size_;
        return;
    }

    // Rare out-of-order arrival: scan back within this price level to keep the
    // level sorted ascending by (time, seq). `level_tail_` does not move.
    QuoteNode* pos = level_back;
    while (pos && pos->quote.price == price && !ranks_after(node->quote, pos->quote)) {
        pos = pos->prev;
    }
    if (!pos || pos->quote.price != price) {  // earliest in its level
        QuoteNode* first_in_level = pos ? pos->next : head_;
        node->next = first_in_level;
        node->prev = first_in_level->prev;
        if (first_in_level->prev) first_in_level->prev->next = node;
        else head_ = node;
        first_in_level->prev = node;
    } else {  // splice after `pos`
        node->prev = pos;
        node->next = pos->next;
        if (pos->next) pos->next->prev = node;
        else tail_ = node;
        pos->next = node;
    }
    ++size_;
}

void QuoteSideList::unlink(QuoteNode* node) {
    const int price = node->quote.price;

    // Keep the level index honest if we are removing a level's FIFO tail.
    auto level_it = level_tail_.find(price);
    if (level_it != level_tail_.end() && level_it->second == node) {
        if (node->prev && node->prev->quote.price == price) {
            level_it->second = node->prev;
        } else {
            level_tail_.erase(level_it);
        }
    }

    if (node->prev) node->prev->next = node->next;
    else head_ = node->next;
    if (node->next) node->next->prev = node->prev;
    else tail_ = node->prev;

    node->prev = node->next = nullptr;
    --size_;
}

void QuoteSideList::collect(std::vector<Quote>& out) const {
    for (const QuoteNode* n = head_; n; n = n->next) {
        out.push_back(n->quote);
    }
}

void QuoteSideList::reset() noexcept {
    head_ = tail_ = nullptr;
    size_ = 0;
    level_tail_.clear();
}

// ---------------------------------------------------------------------------
// OrderBook
// ---------------------------------------------------------------------------

OrderBook::OrderBook() {
    for (auto& side : bids_) {
        side.set_better([](int a, int b) noexcept { return a > b; });  // higher bid wins
    }
    for (auto& side : offers_) {
        side.set_better([](int a, int b) noexcept { return a < b; });  // lower offer wins
    }
}

QuoteSideList& OrderBook::side_list(Suit s, QuoteSide side) {
    auto idx = static_cast<std::size_t>(suit_to_index(s));
    return side == QuoteSide::Bid ? bids_[idx] : offers_[idx];
}

const QuoteSideList& OrderBook::side_list(Suit s, QuoteSide side) const {
    auto idx = static_cast<std::size_t>(suit_to_index(s));
    return side == QuoteSide::Bid ? bids_[idx] : offers_[idx];
}

QuoteNode* OrderBook::acquire_node(const Quote& q) {
    QuoteNode* node;
    if (free_list_) {
        node = free_list_;
        free_list_ = free_list_->pool_next;
    } else {
        arena_.push_back(std::make_unique<QuoteNode>());
        node = arena_.back().get();
    }
    node->quote = q;
    node->prev = node->next = node->pool_next = nullptr;
    return node;
}

void OrderBook::release_node(QuoteNode* node) noexcept {
    node->pool_next = free_list_;
    free_list_ = node;
}

void OrderBook::add_quote(const Quote& q) {
    QuoteNode* node = acquire_node(q);
    by_id_[q.id] = node;
    side_list(q.suit, q.side).insert(node);
}

bool OrderBook::cancel_quote(QuoteId id, PlayerId player_id) {
    auto it = by_id_.find(id);
    if (it == by_id_.end()) return false;
    QuoteNode* node = it->second;
    if (node->quote.player_id != player_id) return false;
    side_list(node->quote.suit, node->quote.side).unlink(node);
    by_id_.erase(it);
    release_node(node);
    return true;
}

const Quote* OrderBook::find_quote(QuoteId id) const {
    auto it = by_id_.find(id);
    return it == by_id_.end() ? nullptr : &it->second->quote;
}

Quote* OrderBook::find_quote(QuoteId id) {
    auto it = by_id_.find(id);
    return it == by_id_.end() ? nullptr : &it->second->quote;
}

bool OrderBook::remove_quote(QuoteId id) {
    auto it = by_id_.find(id);
    if (it == by_id_.end()) return false;
    QuoteNode* node = it->second;
    side_list(node->quote.suit, node->quote.side).unlink(node);
    by_id_.erase(it);
    release_node(node);
    return true;
}

void OrderBook::clear_all() {
    for (auto& side : bids_) side.reset();
    for (auto& side : offers_) side.reset();
    // Recycle every live node in one sweep; storage stays in the arena.
    for (auto& [id, node] : by_id_) {
        (void)id;
        release_node(node);
    }
    by_id_.clear();
}

std::optional<Quote> OrderBook::best_bid(Suit s) const {
    const Quote* q = side_list(s, QuoteSide::Bid).best();
    return q ? std::optional<Quote>(*q) : std::nullopt;
}

std::optional<Quote> OrderBook::best_offer(Suit s) const {
    const Quote* q = side_list(s, QuoteSide::Offer).best();
    return q ? std::optional<Quote>(*q) : std::nullopt;
}

std::vector<Quote> OrderBook::bids_for_suit(Suit s) const {
    std::vector<Quote> out;
    side_list(s, QuoteSide::Bid).collect(out);
    return out;
}

std::vector<Quote> OrderBook::offers_for_suit(Suit s) const {
    std::vector<Quote> out;
    side_list(s, QuoteSide::Offer).collect(out);
    return out;
}

std::vector<Quote> OrderBook::all_bids() const {
    std::vector<Quote> out;
    for (const auto& side : bids_) side.collect(out);
    return out;
}

std::vector<Quote> OrderBook::all_offers() const {
    std::vector<Quote> out;
    for (const auto& side : offers_) side.collect(out);
    return out;
}

std::vector<Quote> OrderBook::all_quotes() const {
    std::vector<Quote> out;
    for (int i = 0; i < kNumSuits; ++i) {
        auto idx = static_cast<std::size_t>(i);
        bids_[idx].collect(out);
        offers_[idx].collect(out);
    }
    return out;
}

}  // namespace figgie
