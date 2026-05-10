#include "figgie/round_runner.hpp"

#include <algorithm>
#include <stdexcept>

#include "figgie/server.hpp"

namespace figgie {

RoundResult run_scripted_round(const GameConfig& config,
                               const std::vector<Command>& commands) {
    GameServer server(config);
    server.start_round();
    for (const auto& cmd : commands) {
        server.schedule_command(cmd);
    }
    server.run_until_end();
    return server.settle_round();
}

RoundResult run_round(const GameConfig& config,
                      std::vector<std::unique_ptr<Agent>>& agents,
                      std::int64_t tick_ms) {
    if (static_cast<int>(agents.size()) != config.num_players) {
        throw std::invalid_argument("run_round: number of agents must equal config.num_players");
    }
    for (std::size_t i = 0; i < agents.size(); ++i) {
        if (agents[i]->player_id() != static_cast<PlayerId>(i)) {
            throw std::invalid_argument("run_round: agent[i].player_id() must equal i");
        }
    }
    if (tick_ms <= 0) {
        throw std::invalid_argument("run_round: tick_ms must be positive");
    }

    GameServer server(config);
    server.start_round();

    // Track how many of each agent's recent_public_events we have already
    // delivered, so we can hand them only the new ones each tick.
    std::vector<std::size_t> last_seen(agents.size(), 0);

    for (std::int64_t t = 0; t <= config.round_length_ms; t += tick_ms) {
        // Poll each agent in deterministic order. Their commands are
        // scheduled at (submitted_at_ms = t) with auto-assigned, monotonic
        // sequence numbers — this gives a stable agent-order tie-break.
        for (std::size_t i = 0; i < agents.size(); ++i) {
            Agent& agent = *agents[i];
            PlayerView view = server.view_for(agent.player_id());

            std::vector<Event> recent;
            if (last_seen[i] < view.recent_public_events.size()) {
                recent.assign(view.recent_public_events.begin() + static_cast<std::ptrdiff_t>(last_seen[i]),
                              view.recent_public_events.end());
            }
            last_seen[i] = view.recent_public_events.size();

            auto maybe = agent.choose_next_command(view, recent);
            if (!maybe) continue;
            Command c = *maybe;
            c.player_id = agent.player_id();
            c.submitted_at_ms = std::max(c.submitted_at_ms, t);
            c.sequence_number = 0;  // let the server assign
            server.schedule_command(c);
        }

        // Process every command that has accumulated up through time t.
        while (server.has_pending_commands() && !server.is_round_over()) {
            server.process_next_command();
        }
        // Tick-boundary matching: cross any resting bid >= offer.
        server.match_crossing_quotes();
        if (server.is_round_over()) break;
    }

    server.run_until_end();
    return server.settle_round();
}

}  // namespace figgie
