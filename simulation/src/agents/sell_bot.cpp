#include "figgie/agents/sell_bot.hpp"

#include <algorithm>

namespace figgie {

SellBot::SellBot(PlayerId id, Config cfg)
    : id_(id), cfg_(cfg), name_("sell:" + std::to_string(id)) {
    ask_price_.fill(cfg.initial_price);
    ticks_since_activity_.fill(0);
}

std::optional<Command> SellBot::choose_next_command(
    const PlayerView& view,
    const std::vector<Event>& recent_events) {
    if (view.time_remaining_ms <= 0) return std::nullopt;

    // 1) React to recent events. After we sell a card on a suit, raise the
    //    ask. Use TradeExecuted events where seller == self.
    for (const auto& ev : recent_events) {
        if (ev.type != EventType::TradeExecuted) continue;
        if (!ev.seller || *ev.seller != view.self) continue;
        if (!ev.suit) continue;
        const int idx = suit_to_index(*ev.suit);
        ask_price_[idx] = std::min(cfg_.max_price, ask_price_[idx] + cfg_.step_up);
        ticks_since_activity_[idx] = 0;
    }

    // 2) Per-suit patience decay: if no offer activity in a while, lower ask.
    for (int s = 0; s < kNumSuits; ++s) {
        ticks_since_activity_[s]++;
        if (ticks_since_activity_[s] >= cfg_.patience_ticks) {
            ask_price_[s] = std::max(cfg_.min_price, ask_price_[s] - cfg_.step_down);
            ticks_since_activity_[s] = 0;
        }
    }

    // 3) Find a suit where we own a card and we don't already have an
    //    offer outstanding. Place an offer at the current ask price.
    for (int s = 0; s < kNumSuits; ++s) {
        if (view.own_inventory[s] <= 0) continue;
        bool already_quoting = false;
        for (const auto& q : view.active_offers) {
            if (q.player_id == view.self && q.suit == static_cast<Suit>(s)) {
                already_quoting = true;
                break;
            }
        }
        if (already_quoting) continue;

        Command c;
        c.player_id = view.self;
        c.type = CommandType::PlaceOffer;
        c.suit = static_cast<Suit>(s);
        c.price = ask_price_[s];
        c.submitted_at_ms = view.now_ms;
        return c;
    }
    return std::nullopt;
}

}  // namespace figgie
