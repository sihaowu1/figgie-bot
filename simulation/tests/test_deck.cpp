#include <algorithm>
#include <random>
#include <set>
#include <vector>

#include "figgie/deck.hpp"
#include "test_util.hpp"

using namespace figgie;

FIGGIE_TEST_CASE("deck has 40 cards and valid distribution") {
    for (const auto& cfg : all_valid_deck_configs()) {
        FIGGIE_REQUIRE_EQ(cfg.total(), 40);
        FIGGIE_REQUIRE(is_valid_deck_config(cfg));
        SuitArray sorted = cfg.counts;
        std::sort(sorted.begin(), sorted.end());
        FIGGIE_REQUIRE_EQ(sorted[0], 8);
        FIGGIE_REQUIRE_EQ(sorted[1], 10);
        FIGGIE_REQUIRE_EQ(sorted[2], 10);
        FIGGIE_REQUIRE_EQ(sorted[3], 12);
    }
    FIGGIE_REQUIRE_EQ(static_cast<int>(all_valid_deck_configs().size()), 12);
}

FIGGIE_TEST_CASE("goal suit is the same-color partner of the 12-count suit") {
    for (const auto& cfg : all_valid_deck_configs()) {
        Suit goal = goal_suit_for(cfg);
        int twelve_idx = -1;
        for (int i = 0; i < kNumSuits; ++i) {
            if (cfg.counts[i] == 12) { twelve_idx = i; break; }
        }
        Suit twelve = static_cast<Suit>(twelve_idx);
        FIGGIE_REQUIRE_EQ(suit_color(goal), suit_color(twelve));
        FIGGIE_REQUIRE(goal != twelve);
        FIGGIE_REQUIRE_EQ(goal, same_color_partner(twelve));
    }
}

FIGGIE_TEST_CASE("hearts-12 -> diamonds, clubs-12 -> spades") {
    for (const auto& cfg : all_valid_deck_configs()) {
        if (cfg.counts[suit_to_index(Suit::Hearts)] == 12) {
            FIGGIE_REQUIRE_EQ(goal_suit_for(cfg), Suit::Diamonds);
        }
        if (cfg.counts[suit_to_index(Suit::Diamonds)] == 12) {
            FIGGIE_REQUIRE_EQ(goal_suit_for(cfg), Suit::Hearts);
        }
        if (cfg.counts[suit_to_index(Suit::Clubs)] == 12) {
            FIGGIE_REQUIRE_EQ(goal_suit_for(cfg), Suit::Spades);
        }
        if (cfg.counts[suit_to_index(Suit::Spades)] == 12) {
            FIGGIE_REQUIRE_EQ(goal_suit_for(cfg), Suit::Clubs);
        }
    }
}

FIGGIE_TEST_CASE("random_deck_config is deterministic with the same seed") {
    std::mt19937_64 a(123);
    std::mt19937_64 b(123);
    auto da = random_deck_config(a);
    auto db = random_deck_config(b);
    FIGGIE_REQUIRE(da.counts == db.counts);
}

FIGGIE_TEST_CASE("dealing preserves total per-suit counts") {
    std::mt19937_64 rng(42);
    DeckConfig cfg = random_deck_config(rng);
    auto hands = deal(cfg, 4, rng);
    SuitArray totals{};
    for (const auto& h : hands) {
        for (int s = 0; s < kNumSuits; ++s) {
            totals[s] += h[s];
            FIGGIE_REQUIRE(h[s] >= 0);
        }
    }
    for (int s = 0; s < kNumSuits; ++s) {
        FIGGIE_REQUIRE_EQ(totals[s], cfg.counts[s]);
    }
}

FIGGIE_TEST_CASE("hands are as even as possible (max-min <= 1)") {
    std::mt19937_64 rng(7);
    for (int n : {3, 4, 5, 8}) {
        DeckConfig cfg = random_deck_config(rng);
        auto hands = deal(cfg, n, rng);
        int min_size = 1000, max_size = 0;
        for (const auto& h : hands) {
            int total = 0;
            for (int s = 0; s < kNumSuits; ++s) total += h[s];
            min_size = std::min(min_size, total);
            max_size = std::max(max_size, total);
        }
        FIGGIE_REQUIRE(max_size - min_size <= 1);
    }
}

FIGGIE_TEST_CASE("deal is deterministic with the same seed") {
    std::mt19937_64 a(99), b(99);
    auto cfg_a = random_deck_config(a);
    auto cfg_b = random_deck_config(b);
    auto hands_a = deal(cfg_a, 4, a);
    auto hands_b = deal(cfg_b, 4, b);
    FIGGIE_REQUIRE_EQ(hands_a.size(), hands_b.size());
    for (std::size_t i = 0; i < hands_a.size(); ++i) {
        FIGGIE_REQUIRE(hands_a[i] == hands_b[i]);
    }
}

FIGGIE_TEST_MAIN()
