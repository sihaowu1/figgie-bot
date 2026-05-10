#pragma once

#include <cstdint>

#include "figgie/types.hpp"

namespace figgie {

struct Quote {
    QuoteId id = 0;
    PlayerId player_id = 0;
    Suit suit = Suit::Hearts;
    QuoteSide side = QuoteSide::Bid;
    int price = 0;
    std::int64_t submitted_at_ms = 0;
    std::uint64_t sequence_number = 0;
    bool active = false;
};

}  // namespace figgie
