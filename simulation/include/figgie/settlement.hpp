#pragma once

#include <vector>

#include "figgie/event.hpp"
#include "figgie/state.hpp"
#include "figgie/types.hpp"

namespace figgie {

struct RoundResult {
    std::vector<int> final_cash;
    std::vector<int> profit;
    std::vector<SuitArray> final_inventory;
    Suit goal_suit = Suit::Hearts;
    DeckConfig deck_config{};
    std::vector<Trade> trade_history;
    std::vector<Event> event_log;
};

// Apply Figgie settlement to `state`:
//   * pay $10 per goal-suit card to its holder
//   * award the remaining pot to the player(s) with the most goal-suit cards
//     (split evenly on ties; remainder cents are intentionally not modeled
//     because Figgie pots are integer multiples of $50 split among <=4 winners
//     in standard play)
// Appends SettlementPaid events to state.event_log. Returns the RoundResult.
RoundResult settle(GameState& state);

}  // namespace figgie
