#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include "figgie/types.hpp"

namespace figgie {

// Event is the union-like record produced by the engine and emitted by the
// server. Only fields meaningful for the given EventType are populated.
struct Event {
    EventId id = 0;
    std::int64_t time_ms = 0;
    EventType type = EventType::RoundStarted;

    // Optional payload fields, populated based on `type`.
    std::optional<PlayerId> player_id;
    std::optional<Suit>     suit;
    std::optional<int>      price;
    std::optional<QuoteId>  quote_id;
    std::optional<PlayerId> buyer;
    std::optional<PlayerId> seller;

    // Reason text for rejections / settlement detail / etc.
    std::string reason;

    // Whether this event is publicly visible to all players. Private events
    // (PrivateHandDealt) carry hand information and are routed only to the
    // relevant player.
    bool is_public = true;

    // Replay/debug payload.
    // For PrivateHandDealt, `dealt_hand` holds the player's per-suit counts.
    std::optional<SuitArray> dealt_hand;

    // For settlement-related events, the cash delta applied.
    std::optional<int> cash_delta;
};

}  // namespace figgie
