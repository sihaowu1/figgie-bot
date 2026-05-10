#pragma once

#include <random>
#include <vector>

#include "figgie/types.hpp"

namespace figgie {

// DeckConfig stores the per-suit count for the 40-card Figgie deck.
// counts[i] is the number of cards of suit index i.
// Must be a permutation of {12, 10, 10, 8} when valid.
struct DeckConfig {
    SuitArray counts{};

    int total() const noexcept {
        int sum = 0;
        for (int v : counts) sum += v;
        return sum;
    }

    int count(Suit s) const noexcept { return counts[suit_to_index(s)]; }
};

// All 12 valid permutations of suit counts (one per choice of 12-suit and 8-suit).
std::vector<DeckConfig> all_valid_deck_configs();

// Choose a random valid deck configuration deterministically from rng.
DeckConfig random_deck_config(std::mt19937_64& rng);

// Determine the goal suit: same-color partner of the 12-count suit.
Suit goal_suit_for(const DeckConfig& cfg);

// Deal cards to players as evenly as possible, preserving exact suit counts.
// Returns a vector of length num_players, where each entry is a SuitArray of
// per-suit card counts for that player.
std::vector<SuitArray> deal(const DeckConfig& cfg,
                            int num_players,
                            std::mt19937_64& rng);

// Validate that counts are a permutation of {12, 10, 10, 8}.
bool is_valid_deck_config(const DeckConfig& cfg) noexcept;

}  // namespace figgie
