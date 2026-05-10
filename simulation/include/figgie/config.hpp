#pragma once

#include <cstdint>

namespace figgie {

struct GameConfig {
    int num_players = 4;
    int starting_cash = 350;
    int pot_size = 200;
    std::int64_t round_length_ms = 240000;
    std::uint64_t seed = 42;
};

}  // namespace figgie
