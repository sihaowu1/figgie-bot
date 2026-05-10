#pragma once

#include <optional>
#include <string>
#include <vector>

#include "figgie/command.hpp"
#include "figgie/event.hpp"
#include "figgie/player_view.hpp"
#include "figgie/types.hpp"

namespace figgie {

// Abstract agent interface. Concrete strategies will be implemented later.
// Agents produce zero or one Command per call to choose_next_command. They
// see only the PlayerView and the events emitted since the last call.
class Agent {
public:
    virtual ~Agent() = default;
    virtual PlayerId player_id() const = 0;
    virtual std::optional<Command> choose_next_command(
        const PlayerView& view,
        const std::vector<Event>& recent_events) = 0;
    virtual std::string name() const = 0;
};

}  // namespace figgie
