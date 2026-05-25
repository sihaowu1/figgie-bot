#include "figgie/engine.hpp"

#include <algorithm>
#include <string>

namespace figgie {

namespace {

PlayerState* find_player(GameState& state, PlayerId id) {
    for (auto& p : state.players) {
        if (p.id == id) return &p;
    }
    return nullptr;
}

}  // namespace

Event Engine::make_event(GameState& state, EventType type) const {
    Event ev;
    ev.id = state.next_event_id++;
    ev.time_ms = state.now_ms;
    ev.type = type;
    ev.is_public = true;
    return ev;
}

Event Engine::make_rejection(GameState& state,
                             const Command& cmd,
                             std::string reason) const {
    Event ev = make_event(state, EventType::CommandRejected);
    ev.player_id = cmd.player_id;
    ev.reason = std::move(reason);
    return ev;
}

std::vector<Event> Engine::apply_command(GameState& state, const Command& cmd) {
    // Reject after round end. The server is responsible for the time-limit
    // check, but we validate again here as a safety net.
    if (state.round_ended) {
        return {make_rejection(state, cmd, "round already ended")};
    }
    if (!state.round_started) {
        return {make_rejection(state, cmd, "round not started")};
    }

    PlayerState* player = find_player(state, cmd.player_id);
    if (!player) {
        return {make_rejection(state, cmd, "unknown player")};
    }
    if (!player->active) {
        return {make_rejection(state, cmd, "player not active")};
    }

    switch (cmd.type) {
        case CommandType::PlaceBid:    return on_place_bid(state, cmd);
        case CommandType::PlaceOffer:  return on_place_offer(state, cmd);
        case CommandType::AcceptBid:   return on_accept_bid(state, cmd);
        case CommandType::AcceptOffer: return on_accept_offer(state, cmd);
        case CommandType::CancelQuote: return on_cancel_quote(state, cmd);
        case CommandType::Wait:        return {};
    }
    return {make_rejection(state, cmd, "unknown command type")};
}

std::vector<Event> Engine::on_place_bid(GameState& state, const Command& cmd) {
    if (!cmd.suit.has_value()) {
        return {make_rejection(state, cmd, "PlaceBid: missing suit")};
    }
    if (cmd.price < 0) {
        return {make_rejection(state, cmd, "PlaceBid: negative price")};
    }
    PlayerState* player = find_player(state, cmd.player_id);
    if (!player) {
        return {make_rejection(state, cmd, "PlaceBid: unknown player")};
    }
    if (player->cash < cmd.price) {
        return {make_rejection(state, cmd, "PlaceBid: insufficient cash to honour bid")};
    }

    Quote q;
    q.id = state.next_quote_id++;
    q.player_id = cmd.player_id;
    q.suit = *cmd.suit;
    q.side = QuoteSide::Bid;
    q.price = cmd.price;
    q.submitted_at_ms = state.now_ms;
    q.sequence_number = cmd.sequence_number;
    q.active = true;
    state.book.add_quote(q);

    Event ev = make_event(state, EventType::BidPlaced);
    ev.player_id = cmd.player_id;
    ev.suit = q.suit;
    ev.price = q.price;
    ev.quote_id = q.id;
    return {ev};
}

std::vector<Event> Engine::on_place_offer(GameState& state, const Command& cmd) {
    if (!cmd.suit.has_value()) {
        return {make_rejection(state, cmd, "PlaceOffer: missing suit")};
    }
    if (cmd.price < 0) {
        return {make_rejection(state, cmd, "PlaceOffer: negative price")};
    }
    PlayerState* player = find_player(state, cmd.player_id);
    if (!player) {
        return {make_rejection(state, cmd, "PlaceOffer: unknown player")};
    }
    const int idx = suit_to_index(*cmd.suit);
    if (player->inventory[idx] <= 0) {
        return {make_rejection(state, cmd, "PlaceOffer: seller does not own a card of that suit")};
    }

    Quote q;
    q.id = state.next_quote_id++;
    q.player_id = cmd.player_id;
    q.suit = *cmd.suit;
    q.side = QuoteSide::Offer;
    q.price = cmd.price;
    q.submitted_at_ms = state.now_ms;
    q.sequence_number = cmd.sequence_number;
    q.active = true;
    state.book.add_quote(q);

    Event ev = make_event(state, EventType::OfferPlaced);
    ev.player_id = cmd.player_id;
    ev.suit = q.suit;
    ev.price = q.price;
    ev.quote_id = q.id;
    return {ev};
}

std::vector<Event> Engine::on_accept_bid(GameState& state, const Command& cmd) {
    if (!cmd.quote_id.has_value()) {
        return {make_rejection(state, cmd, "AcceptBid: missing quote_id")};
    }
    const Quote* quote = state.book.find_quote(*cmd.quote_id);
    if (!quote || !quote->active) {
        return {make_rejection(state, cmd, "AcceptBid: quote not found or inactive")};
    }
    if (quote->side != QuoteSide::Bid) {
        return {make_rejection(state, cmd, "AcceptBid: quote is not a bid")};
    }
    // Bid owner is the buyer; accepting player is the seller.
    const PlayerId buyer_id  = quote->player_id;
    const PlayerId seller_id = cmd.player_id;
    if (buyer_id == seller_id) {
        return {make_rejection(state, cmd, "AcceptBid: self-trade is illegal")};
    }
    PlayerState* buyer  = find_player(state, buyer_id);
    PlayerState* seller = find_player(state, seller_id);
    if (!buyer || !seller) {
        return {make_rejection(state, cmd, "AcceptBid: unknown buyer or seller")};
    }
    const int suit_idx = suit_to_index(quote->suit);
    if (seller->inventory[suit_idx] <= 0) {
        return {make_rejection(state, cmd, "AcceptBid: seller does not own a card of that suit")};
    }
    if (buyer->cash < quote->price) {
        return {make_rejection(state, cmd, "AcceptBid: buyer has insufficient cash")};
    }

    // Snapshot the trade fields before mutating state / clearing books.
    Trade trade;
    trade.quote_id = quote->id;
    trade.suit = quote->suit;
    trade.price = quote->price;
    trade.buyer = buyer_id;
    trade.seller = seller_id;
    trade.time_ms = state.now_ms;

    // Mutate cash and inventory.
    buyer->cash -= trade.price;
    seller->cash += trade.price;
    seller->inventory[suit_idx] -= 1;
    buyer->inventory[suit_idx]  += 1;

    state.trade_history.push_back(trade);
    state.book.clear_all();

    std::vector<Event> events;

    Event te = make_event(state, EventType::TradeExecuted);
    te.suit = trade.suit;
    te.price = trade.price;
    te.quote_id = trade.quote_id;
    te.buyer = trade.buyer;
    te.seller = trade.seller;
    events.push_back(te);

    Event qc = make_event(state, EventType::QuotesCleared);
    events.push_back(qc);
    return events;
}

std::vector<Event> Engine::on_accept_offer(GameState& state, const Command& cmd) {
    if (!cmd.quote_id.has_value()) {
        return {make_rejection(state, cmd, "AcceptOffer: missing quote_id")};
    }
    const Quote* quote = state.book.find_quote(*cmd.quote_id);
    if (!quote || !quote->active) {
        return {make_rejection(state, cmd, "AcceptOffer: quote not found or inactive")};
    }
    if (quote->side != QuoteSide::Offer) {
        return {make_rejection(state, cmd, "AcceptOffer: quote is not an offer")};
    }
    // Offer owner is the seller; accepting player is the buyer.
    const PlayerId seller_id = quote->player_id;
    const PlayerId buyer_id  = cmd.player_id;
    if (buyer_id == seller_id) {
        return {make_rejection(state, cmd, "AcceptOffer: self-trade is illegal")};
    }
    PlayerState* buyer  = find_player(state, buyer_id);
    PlayerState* seller = find_player(state, seller_id);
    if (!buyer || !seller) {
        return {make_rejection(state, cmd, "AcceptOffer: unknown buyer or seller")};
    }
    const int suit_idx = suit_to_index(quote->suit);
    if (seller->inventory[suit_idx] <= 0) {
        return {make_rejection(state, cmd, "AcceptOffer: seller does not own a card of that suit")};
    }
    if (buyer->cash < quote->price) {
        return {make_rejection(state, cmd, "AcceptOffer: buyer has insufficient cash")};
    }

    Trade trade;
    trade.quote_id = quote->id;
    trade.suit = quote->suit;
    trade.price = quote->price;
    trade.buyer = buyer_id;
    trade.seller = seller_id;
    trade.time_ms = state.now_ms;

    buyer->cash -= trade.price;
    seller->cash += trade.price;
    seller->inventory[suit_idx] -= 1;
    buyer->inventory[suit_idx]  += 1;

    state.trade_history.push_back(trade);
    state.book.clear_all();

    std::vector<Event> events;

    Event te = make_event(state, EventType::TradeExecuted);
    te.suit = trade.suit;
    te.price = trade.price;
    te.quote_id = trade.quote_id;
    te.buyer = trade.buyer;
    te.seller = trade.seller;
    events.push_back(te);

    Event qc = make_event(state, EventType::QuotesCleared);
    events.push_back(qc);
    return events;
}

std::vector<Event> Engine::match_crossing_quotes(GameState& state) {
    std::vector<Event> events;
    if (state.round_ended) return events;

    for (int s = 0; s < kNumSuits; ++s) {
        Suit suit = static_cast<Suit>(s);
        auto best_bid_opt = state.book.best_bid(suit);
        auto best_offer_opt = state.book.best_offer(suit);
        if (!best_bid_opt || !best_offer_opt) continue;

        const Quote best_bid = *best_bid_opt;
        const Quote best_offer = *best_offer_opt;

        if (best_bid.price < best_offer.price) continue;        // no cross
        if (best_bid.player_id == best_offer.player_id) continue;  // self-trade

        // Maker is the older quote (earliest submitted_at_ms, then lowest
        // sequence_number). Trade executes at the maker's price.
        const bool bid_is_maker =
            (best_bid.submitted_at_ms < best_offer.submitted_at_ms) ||
            (best_bid.submitted_at_ms == best_offer.submitted_at_ms &&
             best_bid.sequence_number < best_offer.sequence_number);
        const int trade_price = bid_is_maker ? best_bid.price : best_offer.price;
        const QuoteId match_quote_id = bid_is_maker ? best_bid.id : best_offer.id;

        const PlayerId buyer_id  = best_bid.player_id;
        const PlayerId seller_id = best_offer.player_id;
        PlayerState* buyer  = find_player(state, buyer_id);
        PlayerState* seller = find_player(state, seller_id);
        if (!buyer || !seller) continue;
        const int suit_idx = suit_to_index(suit);
        if (seller->inventory[suit_idx] <= 0) continue;
        if (buyer->cash < trade_price) continue;

        Trade trade;
        trade.quote_id = match_quote_id;
        trade.suit = suit;
        trade.price = trade_price;
        trade.buyer = buyer_id;
        trade.seller = seller_id;
        trade.time_ms = state.now_ms;

        buyer->cash  -= trade.price;
        seller->cash += trade.price;
        seller->inventory[suit_idx] -= 1;
        buyer->inventory[suit_idx]  += 1;

        state.trade_history.push_back(trade);
        state.book.clear_all();

        Event te = make_event(state, EventType::TradeExecuted);
        te.suit = trade.suit;
        te.price = trade.price;
        te.quote_id = trade.quote_id;
        te.buyer = trade.buyer;
        te.seller = trade.seller;
        events.push_back(te);

        Event qc = make_event(state, EventType::QuotesCleared);
        events.push_back(qc);
        return events;  // one trade per pass (clear_all wipes the rest)
    }
    return events;
}

std::vector<Event> Engine::on_cancel_quote(GameState& state, const Command& cmd) {
    if (!cmd.quote_id.has_value()) {
        return {make_rejection(state, cmd, "CancelQuote: missing quote_id")};
    }
    const Quote* quote = state.book.find_quote(*cmd.quote_id);
    if (!quote) {
        return {make_rejection(state, cmd, "CancelQuote: quote not found")};
    }
    if (quote->player_id != cmd.player_id) {
        return {make_rejection(state, cmd, "CancelQuote: cannot cancel another player's quote")};
    }
    QuoteId id = quote->id;
    Suit suit = quote->suit;
    if (!state.book.cancel_quote(id, cmd.player_id)) {
        return {make_rejection(state, cmd, "CancelQuote: cancel failed")};
    }
    Event ev = make_event(state, EventType::QuoteCancelled);
    ev.player_id = cmd.player_id;
    ev.quote_id = id;
    ev.suit = suit;
    return {ev};
}

}  // namespace figgie
