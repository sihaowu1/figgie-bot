#pragma once

#include <cstdint>

#include "figgie/types.hpp"

namespace figgie {

struct Trade {
    QuoteId quote_id = 0;
    Suit suit = Suit::Hearts;
    int price = 0;
    PlayerId buyer = 0;
    PlayerId seller = 0;
    std::int64_t time_ms = 0;
};

}  // namespace figgie
