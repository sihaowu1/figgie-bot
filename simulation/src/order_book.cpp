#include "figgie/order_book.hpp"

#include <algorithm>

namespace figgie {

OrderBook::OrderBook() {
    for (int i = 0; i < kNumSuits; ++i) {
        books_[static_cast<std::size_t>(i)].suit = static_cast<Suit>(i);
    }
}

bool OrderBook::bid_better(const Quote& a, const Quote& b) {
    if (a.price != b.price) return a.price > b.price;                          // higher price first
    if (a.submitted_at_ms != b.submitted_at_ms)
        return a.submitted_at_ms < b.submitted_at_ms;                          // earlier first
    return a.sequence_number < b.sequence_number;                              // lower sequence first
}

bool OrderBook::offer_better(const Quote& a, const Quote& b) {
    if (a.price != b.price) return a.price < b.price;                          // lower price first
    if (a.submitted_at_ms != b.submitted_at_ms)
        return a.submitted_at_ms < b.submitted_at_ms;                          // earlier first
    return a.sequence_number < b.sequence_number;                              // lower sequence first
}

void OrderBook::resort_bids(Suit s) {
    auto& v = books_[static_cast<std::size_t>(suit_to_index(s))].bids;
    std::sort(v.begin(), v.end(), &OrderBook::bid_better);
}

void OrderBook::resort_offers(Suit s) {
    auto& v = books_[static_cast<std::size_t>(suit_to_index(s))].offers;
    std::sort(v.begin(), v.end(), &OrderBook::offer_better);
}

void OrderBook::add_quote(const Quote& q) {
    auto& book = books_[static_cast<std::size_t>(suit_to_index(q.suit))];
    if (q.side == QuoteSide::Bid) {
        book.bids.push_back(q);
        resort_bids(q.suit);
    } else {
        book.offers.push_back(q);
        resort_offers(q.suit);
    }
}

bool OrderBook::cancel_quote(QuoteId id, PlayerId player_id) {
    for (auto& book : books_) {
        for (auto it = book.bids.begin(); it != book.bids.end(); ++it) {
            if (it->id == id) {
                if (it->player_id != player_id) return false;
                book.bids.erase(it);
                return true;
            }
        }
        for (auto it = book.offers.begin(); it != book.offers.end(); ++it) {
            if (it->id == id) {
                if (it->player_id != player_id) return false;
                book.offers.erase(it);
                return true;
            }
        }
    }
    return false;
}

const Quote* OrderBook::find_quote(QuoteId id) const {
    for (const auto& book : books_) {
        for (const auto& q : book.bids)   if (q.id == id) return &q;
        for (const auto& q : book.offers) if (q.id == id) return &q;
    }
    return nullptr;
}

Quote* OrderBook::find_quote(QuoteId id) {
    for (auto& book : books_) {
        for (auto& q : book.bids)   if (q.id == id) return &q;
        for (auto& q : book.offers) if (q.id == id) return &q;
    }
    return nullptr;
}

bool OrderBook::remove_quote(QuoteId id) {
    for (auto& book : books_) {
        for (auto it = book.bids.begin(); it != book.bids.end(); ++it) {
            if (it->id == id) { book.bids.erase(it); return true; }
        }
        for (auto it = book.offers.begin(); it != book.offers.end(); ++it) {
            if (it->id == id) { book.offers.erase(it); return true; }
        }
    }
    return false;
}

void OrderBook::clear_all() {
    for (auto& book : books_) {
        book.bids.clear();
        book.offers.clear();
    }
}

std::optional<Quote> OrderBook::best_bid(Suit s) const {
    const auto& v = books_[static_cast<std::size_t>(suit_to_index(s))].bids;
    if (v.empty()) return std::nullopt;
    return v.front();
}

std::optional<Quote> OrderBook::best_offer(Suit s) const {
    const auto& v = books_[static_cast<std::size_t>(suit_to_index(s))].offers;
    if (v.empty()) return std::nullopt;
    return v.front();
}

std::vector<Quote> OrderBook::bids_for_suit(Suit s) const {
    return books_[static_cast<std::size_t>(suit_to_index(s))].bids;
}

std::vector<Quote> OrderBook::offers_for_suit(Suit s) const {
    return books_[static_cast<std::size_t>(suit_to_index(s))].offers;
}

std::vector<Quote> OrderBook::all_bids() const {
    std::vector<Quote> out;
    for (const auto& book : books_) {
        out.insert(out.end(), book.bids.begin(), book.bids.end());
    }
    return out;
}

std::vector<Quote> OrderBook::all_offers() const {
    std::vector<Quote> out;
    for (const auto& book : books_) {
        out.insert(out.end(), book.offers.begin(), book.offers.end());
    }
    return out;
}

std::vector<Quote> OrderBook::all_quotes() const {
    std::vector<Quote> out;
    for (const auto& book : books_) {
        out.insert(out.end(), book.bids.begin(), book.bids.end());
        out.insert(out.end(), book.offers.begin(), book.offers.end());
    }
    return out;
}

}  // namespace figgie
