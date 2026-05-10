#pragma once

#include <vector>

#include "figgie/command.hpp"
#include "figgie/event.hpp"
#include "figgie/state.hpp"

namespace figgie {

// Engine applies a single Command to GameState and returns the events emitted.
// The engine does not advance time or schedule anything — it is a pure
// validator/executor invoked by GameServer.
class Engine {
public:
    std::vector<Event> apply_command(GameState& state, const Command& command);

    // Cross any resting bid/offer where bid_price >= offer_price for the same
    // suit, executing a single trade at the maker's price. Intended to be
    // called at tick boundaries by the runner / ws server, after all commands
    // for a tick have been processed.
    std::vector<Event> match_crossing_quotes(GameState& state);

private:
    Event make_event(GameState& state, EventType type) const;
    Event make_rejection(GameState& state,
                         const Command& cmd,
                         std::string reason) const;

    std::vector<Event> on_place_bid(GameState& state, const Command& cmd);
    std::vector<Event> on_place_offer(GameState& state, const Command& cmd);
    std::vector<Event> on_accept_bid(GameState& state, const Command& cmd);
    std::vector<Event> on_accept_offer(GameState& state, const Command& cmd);
    std::vector<Event> on_cancel_quote(GameState& state, const Command& cmd);
};

}  // namespace figgie
