#pragma once

#include <cstdint>
#include <vector>

#include "figgie/config.hpp"
#include "figgie/event.hpp"
#include "figgie/quote.hpp"
#include "figgie/trade.hpp"
#include "figgie/types.hpp"

namespace figgie {

// Restricted, per-player view of the simulation. Agents/clients should only
// interact with the simulator through this view — never the full GameState.
struct PlayerView {
    PlayerId self = 0;

    std::int64_t now_ms = 0;
    std::int64_t round_length_ms = 0;
    std::int64_t time_remaining_ms = 0;

    int cash = 0;
    SuitArray own_inventory{};

    // Active quotes split by side. These are public on the order book.
    std::vector<Quote> active_bids;
    std::vector<Quote> active_offers;

    // Public trade history (all trades in the round).
    std::vector<Trade> public_trade_history;

    // Public events emitted since round start. Private events (e.g. another
    // player's PrivateHandDealt) are filtered out.
    std::vector<Event> recent_public_events;

    GameConfig public_config{};
};

}  // namespace figgie
