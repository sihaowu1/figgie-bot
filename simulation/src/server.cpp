#include "figgie/server.hpp"

#include <algorithm>

#include "figgie/deck.hpp"

namespace figgie {

GameServer::GameServer(GameConfig config) {
    state_.config = config;
    state_.rng.seed(config.seed);
    state_.players.resize(static_cast<std::size_t>(config.num_players));
    for (int i = 0; i < config.num_players; ++i) {
        auto& p = state_.players[static_cast<std::size_t>(i)];
        p.id = i;
        p.cash = config.starting_cash;
        p.inventory.fill(0);
        p.active = true;
    }
}

void GameServer::start_round() {
    if (state_.round_started) return;

    state_.deck_config = random_deck_config(state_.rng);
    state_.goal_suit = goal_suit_for(state_.deck_config);

    auto hands = deal(state_.deck_config, state_.config.num_players, state_.rng);
    for (std::size_t i = 0; i < hands.size(); ++i) {
        state_.players[i].inventory = hands[i];
    }

    state_.round_started = true;
    state_.round_ended = false;
    state_.now_ms = 0;

    // RoundStarted event (public).
    {
        Event ev;
        ev.id = state_.next_event_id++;
        ev.time_ms = 0;
        ev.type = EventType::RoundStarted;
        ev.is_public = true;
        state_.event_log.push_back(ev);
    }
    // PrivateHandDealt events, one per player.
    for (const auto& p : state_.players) {
        Event ev;
        ev.id = state_.next_event_id++;
        ev.time_ms = 0;
        ev.type = EventType::PrivateHandDealt;
        ev.is_public = false;
        ev.player_id = p.id;
        ev.dealt_hand = p.inventory;
        state_.event_log.push_back(ev);
    }
}

void GameServer::schedule_command(Command command) {
    if (command.sequence_number == 0) {
        command.sequence_number = state_.next_sequence_number++;
    } else {
        state_.next_sequence_number =
            std::max(state_.next_sequence_number, command.sequence_number + 1);
    }
    queue_.push(PendingCommand{command});
}

std::vector<Event> GameServer::process_next_command() {
    if (queue_.empty()) return {};
    if (state_.round_ended) return {};

    PendingCommand pending = queue_.top();
    queue_.pop();
    Command cmd = pending.cmd;

    // If the command was submitted past the round length, reject it
    // (and advance time to round_length_ms). The server preserves the
    // invariant that now_ms is monotonically nondecreasing.
    if (cmd.submitted_at_ms > state_.config.round_length_ms) {
        state_.now_ms = state_.config.round_length_ms;
        Event ev;
        ev.id = state_.next_event_id++;
        ev.time_ms = state_.now_ms;
        ev.type = EventType::CommandRejected;
        ev.player_id = cmd.player_id;
        ev.reason = "command submitted after round end";
        state_.event_log.push_back(ev);
        return {ev};
    }

    state_.now_ms = std::max(state_.now_ms, cmd.submitted_at_ms);

    auto events = engine_.apply_command(state_, cmd);
    for (const auto& ev : events) {
        state_.event_log.push_back(ev);
    }
    return events;
}

std::vector<Event> GameServer::match_crossing_quotes() {
    if (state_.round_ended) return {};
    auto events = engine_.match_crossing_quotes(state_);
    for (const auto& ev : events) {
        state_.event_log.push_back(ev);
    }
    return events;
}

void GameServer::run_until_end() {
    while (!queue_.empty() && !state_.round_ended) {
        auto next_time = queue_.top().cmd.submitted_at_ms;
        if (next_time > state_.config.round_length_ms) {
            // No more in-window commands. Drain remaining commands as
            // rejections so they appear in the log, then end the round.
            while (!queue_.empty()) {
                process_next_command();
            }
            break;
        }
        process_next_command();
    }

    if (!state_.round_ended) {
        state_.now_ms = state_.config.round_length_ms;
        Event ev;
        ev.id = state_.next_event_id++;
        ev.time_ms = state_.now_ms;
        ev.type = EventType::RoundEnded;
        ev.is_public = true;
        state_.event_log.push_back(ev);
        state_.round_ended = true;
    }
}

PlayerView GameServer::view_for(PlayerId player_id) const {
    PlayerView v;
    v.self = player_id;
    v.now_ms = state_.now_ms;
    v.round_length_ms = state_.config.round_length_ms;
    v.time_remaining_ms = std::max<std::int64_t>(0, state_.config.round_length_ms - state_.now_ms);
    v.public_config = state_.config;

    for (const auto& p : state_.players) {
        if (p.id == player_id) {
            v.cash = p.cash;
            v.own_inventory = p.inventory;
            break;
        }
    }

    v.active_bids = state_.book.all_bids();
    v.active_offers = state_.book.all_offers();
    v.public_trade_history = state_.trade_history;

    v.recent_public_events.reserve(state_.event_log.size());
    for (const auto& ev : state_.event_log) {
        if (ev.is_public) {
            v.recent_public_events.push_back(ev);
        } else if (ev.type == EventType::PrivateHandDealt &&
                   ev.player_id.has_value() && *ev.player_id == player_id) {
            v.recent_public_events.push_back(ev);
        }
    }
    return v;
}

RoundResult GameServer::settle_round() {
    if (!state_.round_ended) {
        // Auto-end the round if not already done.
        state_.now_ms = state_.config.round_length_ms;
        Event ev;
        ev.id = state_.next_event_id++;
        ev.time_ms = state_.now_ms;
        ev.type = EventType::RoundEnded;
        ev.is_public = true;
        state_.event_log.push_back(ev);
        state_.round_ended = true;
    }
    if (settled_) {
        // Build a fresh result snapshot from current state without re-paying.
        RoundResult result;
        for (const auto& p : state_.players) {
            result.final_cash.push_back(p.cash);
            result.profit.push_back(p.cash - state_.config.starting_cash);
            result.final_inventory.push_back(p.inventory);
        }
        result.goal_suit = state_.goal_suit;
        result.deck_config = state_.deck_config;
        result.trade_history = state_.trade_history;
        result.event_log = state_.event_log;
        return result;
    }
    settled_ = true;
    return settle(state_);
}

}  // namespace figgie
