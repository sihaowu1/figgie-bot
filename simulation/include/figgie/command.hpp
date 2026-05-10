#pragma once

#include <cstdint>
#include <optional>

#include "figgie/types.hpp"

namespace figgie {

struct Command {
    PlayerId player_id = 0;
    CommandType type = CommandType::Wait;
    std::optional<Suit> suit;
    int price = 0;
    std::optional<QuoteId> quote_id;
    std::int64_t submitted_at_ms = 0;
    std::uint64_t sequence_number = 0;
};

}  // namespace figgie
