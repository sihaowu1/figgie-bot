#pragma once

#include <cstdint>
#include <random>
#include <vector>

#include "figgie/config.hpp"
#include "figgie/deck.hpp"
#include "figgie/event.hpp"
#include "figgie/order_book.hpp"
#include "figgie/trade.hpp"
#include "figgie/types.hpp"

namespace figgie {

struct PlayerState {
    PlayerId id = 0;
    int cash = 0;
    SuitArray inventory{};  // counts per suit
    bool active = true;
};

struct GameState {
    GameConfig config{};
    DeckConfig deck_config{};
    Suit goal_suit = Suit::Hearts;
    std::vector<PlayerState> players;
    OrderBook book;

    std::vector<Trade> trade_history;
    std::vector<Event> event_log;

    std::int64_t now_ms = 0;
    bool round_started = false;
    bool round_ended = false;

    QuoteId next_quote_id = 1;
    EventId next_event_id = 1;
    std::uint64_t next_sequence_number = 1;

    std::mt19937_64 rng{};
};

}  // namespace figgie
