#include "figgie/settlement.hpp"

#include <algorithm>
#include <string>

namespace figgie {

namespace {

constexpr int kPerCardPayout = 10;

}  // namespace

RoundResult settle(GameState& state) {
    const Suit goal = state.goal_suit;
    const int goal_idx = suit_to_index(goal);
    const int n = static_cast<int>(state.players.size());

    // Phase 1: pay $10 per goal-suit card to its holder.
    int total_paid_per_card = 0;
    for (auto& p : state.players) {
        const int held = p.inventory[goal_idx];
        const int payout = held * kPerCardPayout;
        if (payout > 0) {
            p.cash += payout;
            total_paid_per_card += payout;

            Event ev;
            ev.id = state.next_event_id++;
            ev.time_ms = state.now_ms;
            ev.type = EventType::SettlementPaid;
            ev.player_id = p.id;
            ev.suit = goal;
            ev.cash_delta = payout;
            ev.is_public = true;
            ev.reason = "per-card payout";
            state.event_log.push_back(ev);
        }
    }

    // Phase 2: award the remaining pot to the player(s) holding the most
    // goal-suit cards. The pot is what remains after per-card payouts.
    int max_held = -1;
    for (const auto& p : state.players) {
        max_held = std::max(max_held, p.inventory[goal_idx]);
    }

    std::vector<int> winners;
    if (max_held > 0) {
        for (const auto& p : state.players) {
            if (p.inventory[goal_idx] == max_held) winners.push_back(p.id);
        }
    }

    const int remaining_pot = std::max(0, state.config.pot_size - total_paid_per_card);
    if (!winners.empty() && remaining_pot > 0) {
        // Split as evenly as possible. Any integer remainder is awarded to
        // the lowest-id winners deterministically.
        const int base_share = remaining_pot / static_cast<int>(winners.size());
        const int remainder  = remaining_pot % static_cast<int>(winners.size());
        for (std::size_t i = 0; i < winners.size(); ++i) {
            int share = base_share + (static_cast<int>(i) < remainder ? 1 : 0);
            if (share <= 0) continue;
            auto it = std::find_if(state.players.begin(), state.players.end(),
                                   [&](const PlayerState& p) { return p.id == winners[i]; });
            if (it == state.players.end()) continue;
            it->cash += share;

            Event ev;
            ev.id = state.next_event_id++;
            ev.time_ms = state.now_ms;
            ev.type = EventType::SettlementPaid;
            ev.player_id = winners[i];
            ev.cash_delta = share;
            ev.is_public = true;
            ev.reason = "pot share";
            state.event_log.push_back(ev);
        }
    }

    // Build RoundResult.
    RoundResult result;
    result.final_cash.reserve(static_cast<std::size_t>(n));
    result.profit.reserve(static_cast<std::size_t>(n));
    result.final_inventory.reserve(static_cast<std::size_t>(n));
    for (const auto& p : state.players) {
        result.final_cash.push_back(p.cash);
        result.profit.push_back(p.cash - state.config.starting_cash);
        result.final_inventory.push_back(p.inventory);
    }
    result.goal_suit = goal;
    result.deck_config = state.deck_config;
    result.trade_history = state.trade_history;
    result.event_log = state.event_log;
    return result;
}

}  // namespace figgie
