#include "figgie/round_runner.hpp"

#include <algorithm>
#include <cstdint>
#include <queue>
#include <random>
#include <stdexcept>
#include <vector>

#include "figgie/server.hpp"

namespace figgie {

namespace {

// Seed mixer for the scheduler RNG. Derived from GameConfig::seed so the
// same seed reproduces the same wake schedule.
constexpr std::uint64_t kSchedulerSeedMixer = 0x9E3779B97F4A7C15ULL;

struct WakeEvent {
    std::int64_t  time_ms;
    std::uint64_t tiebreaker;   // random; kills agent-index bias on co-time wakes
    std::size_t   agent_index;

    // std::priority_queue is a max-heap; reverse so the smallest time pops first.
    bool operator<(const WakeEvent& other) const noexcept {
        if (time_ms != other.time_ms) return time_ms > other.time_ms;
        return tiebreaker > other.tiebreaker;
    }
};

}  // namespace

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
                      std::vector<PlayerProfile>& profiles) {
    if (static_cast<int>(profiles.size()) != config.num_players) {
        throw std::invalid_argument(
            "run_round: number of profiles must equal config.num_players");
    }
    for (std::size_t i = 0; i < profiles.size(); ++i) {
        if (!profiles[i].agent) {
            throw std::invalid_argument("run_round: profile has null agent");
        }
        if (!profiles[i].latency) {
            throw std::invalid_argument("run_round: profile has null latency model");
        }
        if (profiles[i].agent->player_id() != static_cast<PlayerId>(i)) {
            throw std::invalid_argument(
                "run_round: profile[i].agent.player_id() must equal i");
        }
    }

    GameServer server(config);
    server.start_round();

    std::mt19937_64 rng(config.seed ^ kSchedulerSeedMixer);
    std::priority_queue<WakeEvent> wakes;
    std::vector<std::size_t> last_seen(profiles.size(), 0);

    // Seed each agent's first wake.
    for (std::size_t i = 0; i < profiles.size(); ++i) {
        std::int64_t delay = std::max<std::int64_t>(1, profiles[i].latency(rng));
        wakes.push({delay, rng(), i});
    }

    while (!wakes.empty() && !server.is_round_over()) {
        WakeEvent w = wakes.top();
        wakes.pop();
        if (w.time_ms > config.round_length_ms) break;

        PlayerProfile& p = profiles[w.agent_index];
        PlayerView view = server.view_for(p.agent->player_id());
        // The agent's effective decision time is the wake time, even if no
        // command has yet advanced the server's now_ms to here.
        view.now_ms = w.time_ms;
        view.time_remaining_ms =
            std::max<std::int64_t>(0, config.round_length_ms - w.time_ms);

        std::vector<Event> recent;
        if (last_seen[w.agent_index] < view.recent_public_events.size()) {
            recent.assign(view.recent_public_events.begin() +
                          static_cast<std::ptrdiff_t>(last_seen[w.agent_index]),
                          view.recent_public_events.end());
        }
        last_seen[w.agent_index] = view.recent_public_events.size();

        auto maybe = p.agent->choose_next_command(view, recent);
        if (maybe) {
            Command c = *maybe;
            c.player_id       = p.agent->player_id();
            c.submitted_at_ms = std::max(c.submitted_at_ms, w.time_ms);
            c.sequence_number = 0;  // let the server assign
            server.schedule_command(c);
        }

        // Process every command that has accumulated up through this event.
        // In practice that is just the one we may have queued above, since
        // every agent's commands are produced at their own wake time.
        while (server.has_pending_commands() && !server.is_round_over()) {
            server.process_next_command();
        }
        server.match_crossing_quotes();

        // Schedule this agent's next wake.
        std::int64_t next =
            w.time_ms + std::max<std::int64_t>(1, p.latency(rng));
        if (next <= config.round_length_ms) {
            wakes.push({next, rng(), w.agent_index});
        }
    }

    server.run_until_end();
    return server.settle_round();
}

}  // namespace figgie
