#pragma once

#include <cstdint>
#include <queue>
#include <vector>

#include "figgie/command.hpp"
#include "figgie/config.hpp"
#include "figgie/engine.hpp"
#include "figgie/event.hpp"
#include "figgie/player_view.hpp"
#include "figgie/settlement.hpp"
#include "figgie/state.hpp"

namespace figgie {

// GameServer owns the authoritative GameState and a deterministic
// priority queue of pending commands ordered by (submitted_at_ms, sequence).
class GameServer {
public:
    explicit GameServer(GameConfig config);

    // Initialise the round: deal cards, set goal_suit, mark round_started,
    // emit RoundStarted + per-player PrivateHandDealt events, set now_ms = 0.
    void start_round();

    bool is_round_over() const noexcept { return state_.round_ended; }
    std::int64_t now_ms() const noexcept { return state_.now_ms; }
    bool has_pending_commands() const noexcept { return !queue_.empty(); }

    // Schedule a command. The command's submitted_at_ms and sequence_number
    // are used for deterministic ordering. If sequence_number is 0 (default)
    // the server assigns one.
    void schedule_command(Command command);

    // Pop the next command, advance time, and dispatch it through the engine.
    // Returns the emitted events. Returns an empty vector when there is no
    // pending command (the round may then be ended via run_until_end()).
    std::vector<Event> process_next_command();

    // Cross any resting bid/offer where bid_price >= offer_price for the same
    // suit. Intended to be called at tick boundaries, after all commands
    // queued for the current tick have been processed.
    std::vector<Event> match_crossing_quotes();

    // Drain all scheduled commands respecting timestamps; then end the round
    // and apply settlement.
    void run_until_end();

    // PlayerView for a single player. The view is private and filtered.
    PlayerView view_for(PlayerId player_id) const;

    // Settle the round (idempotent — calling twice has no effect after the
    // first settlement). Returns the RoundResult.
    RoundResult settle_round();

    // Read-only access to the underlying state. The spectator transport
    // also relies on this to expose private information (goal suit, all
    // hands) to test viewers.
    const GameState& current_state() const noexcept { return state_; }
    const GameState& state_for_testing() const noexcept { return state_; }

    // Goal suit for the current round. Valid after start_round().
    Suit goal_suit() const noexcept { return state_.goal_suit; }

private:
    struct PendingCommand {
        Command cmd;
        // For priority queue: smaller (submitted_at_ms, sequence_number) wins.
        bool operator<(const PendingCommand& other) const noexcept {
            if (cmd.submitted_at_ms != other.cmd.submitted_at_ms) {
                // std::priority_queue is a max-heap; reverse so smaller time
                // pops first.
                return cmd.submitted_at_ms > other.cmd.submitted_at_ms;
            }
            return cmd.sequence_number > other.cmd.sequence_number;
        }
    };

    GameState state_;
    Engine engine_;
    std::priority_queue<PendingCommand> queue_;
    bool settled_ = false;
};

}  // namespace figgie
