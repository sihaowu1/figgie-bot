#include "figgie/deck.hpp"

#include <algorithm>
#include <array>
#include <stdexcept>

namespace figgie {

namespace {

// In Figgie, the canonical suit-count distribution is {12, 10, 10, 8}.
constexpr std::array<int, 4> kCanonicalCounts = {12, 10, 10, 8};

}  // namespace

bool is_valid_deck_config(const DeckConfig& cfg) noexcept {
    SuitArray sorted = cfg.counts;
    std::sort(sorted.begin(), sorted.end());
    return sorted[0] == 8 && sorted[1] == 10 && sorted[2] == 10 && sorted[3] == 12;
}

std::vector<DeckConfig> all_valid_deck_configs() {
    // The 12-suit and 8-suit are arbitrary, the two 10-suits are determined.
    // For each pair (twelve_suit, eight_suit) with twelve_suit != eight_suit
    // there is exactly one valid configuration. There are 4 choices for the
    // 12-suit and 3 remaining for the 8-suit -> 12 unique configurations.
    std::vector<DeckConfig> out;
    out.reserve(12);
    for (int twelve = 0; twelve < kNumSuits; ++twelve) {
        for (int eight = 0; eight < kNumSuits; ++eight) {
            if (eight == twelve) continue;
            DeckConfig cfg;
            for (int i = 0; i < kNumSuits; ++i) cfg.counts[i] = 10;
            cfg.counts[twelve] = 12;
            cfg.counts[eight] = 8;
            out.push_back(cfg);
        }
    }
    return out;
}

DeckConfig random_deck_config(std::mt19937_64& rng) {
    auto configs = all_valid_deck_configs();
    std::uniform_int_distribution<std::size_t> dist(0, configs.size() - 1);
    return configs[dist(rng)];
}

Suit goal_suit_for(const DeckConfig& cfg) {
    if (!is_valid_deck_config(cfg)) {
        throw std::invalid_argument("goal_suit_for: invalid deck config");
    }
    int twelve_idx = -1;
    for (int i = 0; i < kNumSuits; ++i) {
        if (cfg.counts[i] == 12) { twelve_idx = i; break; }
    }
    if (twelve_idx < 0) {
        throw std::invalid_argument("goal_suit_for: missing 12-count suit");
    }
    return same_color_partner(static_cast<Suit>(twelve_idx));
}

std::vector<SuitArray> deal(const DeckConfig& cfg,
                            int num_players,
                            std::mt19937_64& rng) {
    if (num_players <= 0) {
        throw std::invalid_argument("deal: num_players must be positive");
    }
    if (!is_valid_deck_config(cfg)) {
        throw std::invalid_argument("deal: invalid deck config");
    }

    // Build the 40-card deck as a flat vector of suit indices.
    std::vector<int> deck;
    deck.reserve(40);
    for (int s = 0; s < kNumSuits; ++s) {
        for (int k = 0; k < cfg.counts[s]; ++k) deck.push_back(s);
    }

    // Shuffle deterministically from rng.
    std::shuffle(deck.begin(), deck.end(), rng);

    // Distribute as evenly as possible: round-robin deal preserves
    // |max_hand_size - min_hand_size| <= 1.
    std::vector<SuitArray> hands(static_cast<std::size_t>(num_players));
    for (auto& h : hands) h.fill(0);
    for (std::size_t i = 0; i < deck.size(); ++i) {
        hands[i % static_cast<std::size_t>(num_players)][deck[i]]++;
    }
    return hands;
}

}  // namespace figgie
