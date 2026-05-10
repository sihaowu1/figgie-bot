#pragma once

#include <array>
#include <cstdint>
#include <string>

#include "figgie/agent.hpp"

namespace figgie {

// SellBot just tries to sell its own inventory. It maintains a per-suit
// asking price that starts at `initial_price` and adjusts after fills:
//   * if its offer trades, raise the asking price by `step_up`;
//   * if a tick passes without activity, lower it by `step_down`
//     (clamped to `min_price`).
//
// It tracks its own outstanding offer per suit and avoids re-quoting when
// one is already on the book.
class SellBot final : public Agent {
public:
    struct Config {
        int initial_price = 6;
        int min_price = 1;
        int max_price = 12;
        int step_up = 1;
        int step_down = 1;
        // Number of polls without a fill before lowering the price.
        int patience_ticks = 10;
    };

    SellBot(PlayerId id, Config cfg);

    PlayerId player_id() const override { return id_; }
    std::string name() const override { return name_; }

    std::optional<Command> choose_next_command(
        const PlayerView& view,
        const std::vector<Event>& recent_events) override;

private:
    PlayerId id_;
    Config cfg_;
    std::string name_;
    std::array<int, kNumSuits> ask_price_{};
    std::array<int, kNumSuits> ticks_since_activity_{};
};

}  // namespace figgie
