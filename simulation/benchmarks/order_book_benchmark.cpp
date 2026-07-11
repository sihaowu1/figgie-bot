// Order-book and matching-engine benchmark.
//
// Three layers, from micro to end-to-end:
//   1. Raw OrderBook add/cancel (intrusive-list hot path, no engine).
//   2. GameServer resting-quote workload: PlaceBid then CancelQuote, each
//      command going through schedule -> priority queue -> engine dispatch ->
//      match_crossing_quotes, exactly like the WebSocket transport does.
//   3. GameServer crossing workload: alternating bid/offer pairs that cross,
//      so every second command executes a trade and clears the book.
//
// Latency percentiles come from per-command steady_clock stamps; throughput
// comes from a separate untimed pass over the identical workload so the
// clock calls do not pollute the ops/sec number.

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <random>
#include <vector>

#include "figgie/command.hpp"
#include "figgie/config.hpp"
#include "figgie/event.hpp"
#include "figgie/order_book.hpp"
#include "figgie/quote.hpp"
#include "figgie/server.hpp"
#include "figgie/types.hpp"

#include "bench_util.hpp"

using namespace figgie;
using bench::Clock;

namespace {

constexpr std::uint64_t kSeedMixer = 0x9E3779B97F4A7C15ULL;

// ---------------------------------------------------------------------------
// Layer 1: raw OrderBook.
// ---------------------------------------------------------------------------

Quote make_quote(QuoteId id, PlayerId player, Suit suit, QuoteSide side,
                 int price, std::int64_t ts) {
    Quote q;
    q.id = id;
    q.player_id = player;
    q.suit = suit;
    q.side = side;
    q.price = price;
    q.submitted_at_ms = ts;
    q.sequence_number = static_cast<std::uint64_t>(id);
    q.active = true;
    return q;
}

void bench_raw_order_book(std::size_t ops) {
    std::mt19937_64 rng(1 * kSeedMixer);
    std::uniform_int_distribution<int> price_dist(1, 12);
    std::uniform_int_distribution<int> suit_dist(0, kNumSuits - 1);
    std::uniform_int_distribution<int> player_dist(0, 3);

    // Steady-state book: 32 resting quotes (typical Figgie books hold a
    // handful; 32 exercises several price levels per side).
    const auto preload = [&](OrderBook& book, QuoteId& next_id) {
        for (int i = 0; i < 32; ++i) {
            const Suit s = static_cast<Suit>(suit_dist(rng));
            const QuoteSide side = (i % 2 == 0) ? QuoteSide::Bid : QuoteSide::Offer;
            const int price = (side == QuoteSide::Bid) ? price_dist(rng)
                                                       : price_dist(rng) + 12;
            book.add_quote(make_quote(next_id, player_dist(rng), s, side, price,
                                      static_cast<std::int64_t>(next_id)));
            ++next_id;
        }
    };

    {
        OrderBook book;
        QuoteId next_id = 1;
        preload(book, next_id);
        std::vector<std::int64_t> add_ns, cancel_ns;
        add_ns.reserve(ops);
        cancel_ns.reserve(ops);
        for (std::size_t i = 0; i < ops; ++i) {
            const Suit s = static_cast<Suit>(suit_dist(rng));
            const PlayerId p = player_dist(rng);
            const Quote q = make_quote(next_id, p, s, QuoteSide::Bid,
                                       price_dist(rng),
                                       static_cast<std::int64_t>(next_id));
            ++next_id;

            const auto t0 = Clock::now();
            book.add_quote(q);
            const auto t1 = Clock::now();
            add_ns.push_back(bench::elapsed_ns(t0, t1));

            const auto t2 = Clock::now();
            book.cancel_quote(q.id, p);
            const auto t3 = Clock::now();
            cancel_ns.push_back(bench::elapsed_ns(t2, t3));
        }
        bench::report("OrderBook::add_quote (32-deep book)", add_ns);
        bench::report("OrderBook::cancel_quote (32-deep book)", cancel_ns);
    }

    {
        OrderBook book;
        QuoteId next_id = 1;
        preload(book, next_id);
        const auto t0 = Clock::now();
        for (std::size_t i = 0; i < ops; ++i) {
            const Suit s = static_cast<Suit>(suit_dist(rng));
            const PlayerId p = player_dist(rng);
            const QuoteId id = next_id++;
            book.add_quote(make_quote(id, p, s, QuoteSide::Bid, price_dist(rng),
                                      static_cast<std::int64_t>(id)));
            book.cancel_quote(id, p);
        }
        const auto t1 = Clock::now();
        bench::report_throughput("OrderBook add+cancel pairs (untimed loop)",
                                 ops, bench::elapsed_ns(t0, t1));
    }
}

// ---------------------------------------------------------------------------
// Layers 2 and 3: full GameServer path.
// ---------------------------------------------------------------------------

struct CommandOutcome {
    std::optional<QuoteId> posted_quote;
    bool rejected = false;
    bool traded = false;
};

// Mirrors StreamCoordinator::handle_command: schedule, drain the queue,
// then match crossing quotes at the tick boundary.
CommandOutcome run_command(GameServer& server, Command cmd) {
    CommandOutcome out;
    server.schedule_command(cmd);
    while (server.has_pending_commands() && !server.is_round_over()) {
        for (const Event& ev : server.process_next_command()) {
            if (ev.type == EventType::CommandRejected) out.rejected = true;
            if ((ev.type == EventType::BidPlaced ||
                 ev.type == EventType::OfferPlaced) &&
                ev.quote_id) {
                out.posted_quote = ev.quote_id;
            }
        }
    }
    for (const Event& ev : server.match_crossing_quotes()) {
        if (ev.type == EventType::TradeExecuted) out.traded = true;
    }
    return out;
}

Command make_command(PlayerId player, CommandType type, Suit suit, int price,
                     std::optional<QuoteId> quote_id = std::nullopt) {
    Command cmd;
    cmd.player_id = player;
    cmd.type = type;
    cmd.suit = suit;
    cmd.price = price;
    cmd.quote_id = quote_id;
    cmd.submitted_at_ms = 0;
    cmd.sequence_number = 0;
    return cmd;
}

// Pick a suit and two players who both hold at least one card of it, so a
// crossing ping-pong can run indefinitely (the card ping-pongs back).
struct CrossingSetup {
    Suit suit = Suit::Spades;
    PlayerId a = 0;
    PlayerId b = 1;
};

std::optional<CrossingSetup> find_crossing_setup(const GameServer& server) {
    const GameState& state = server.current_state();
    for (int s = 0; s < kNumSuits; ++s) {
        for (std::size_t i = 0; i < state.players.size(); ++i) {
            for (std::size_t j = i + 1; j < state.players.size(); ++j) {
                if (state.players[i].inventory[static_cast<std::size_t>(s)] > 0 &&
                    state.players[j].inventory[static_cast<std::size_t>(s)] > 0) {
                    return CrossingSetup{static_cast<Suit>(s),
                                         static_cast<PlayerId>(i),
                                         static_cast<PlayerId>(j)};
                }
            }
        }
    }
    return std::nullopt;
}

// One resting-workload chunk on a fresh server; returns commands executed.
// Timed mode appends per-command latencies to the sample vectors.
std::size_t run_resting_chunk(std::uint64_t seed, std::size_t pairs,
                              std::vector<std::int64_t>* place_ns,
                              std::vector<std::int64_t>* cancel_ns,
                              std::size_t& rejections) {
    GameConfig config;
    config.seed = seed;
    GameServer server(config);
    server.start_round();

    for (std::size_t i = 0; i < pairs; ++i) {
        const Suit suit = static_cast<Suit>(i % kNumSuits);
        const Command bid = make_command(0, CommandType::PlaceBid, suit, 1);

        CommandOutcome placed;
        if (place_ns) {
            const auto t0 = Clock::now();
            placed = run_command(server, bid);
            const auto t1 = Clock::now();
            place_ns->push_back(bench::elapsed_ns(t0, t1));
        } else {
            placed = run_command(server, bid);
        }
        if (placed.rejected || !placed.posted_quote) {
            ++rejections;
            continue;
        }

        const Command cancel = make_command(0, CommandType::CancelQuote, suit, 0,
                                            placed.posted_quote);
        if (cancel_ns) {
            const auto t0 = Clock::now();
            const CommandOutcome c = run_command(server, cancel);
            const auto t1 = Clock::now();
            cancel_ns->push_back(bench::elapsed_ns(t0, t1));
            if (c.rejected) ++rejections;
        } else {
            if (run_command(server, cancel).rejected) ++rejections;
        }
    }
    return pairs * 2;
}

// One crossing-workload chunk: alternating buyer/seller so cash and the
// traded card ping-pong and the workload can run forever. Every cycle is
// two commands; the second (the offer) crosses and executes a trade.
std::size_t run_crossing_chunk(std::uint64_t seed, std::size_t cycles,
                               std::vector<std::int64_t>* quote_ns,
                               std::vector<std::int64_t>* match_ns,
                               std::size_t& rejections, std::size_t& trades) {
    GameConfig config;
    config.seed = seed;
    GameServer server(config);
    server.start_round();

    const auto setup = find_crossing_setup(server);
    if (!setup) {
        std::fprintf(stderr, "no crossing setup for seed %llu\n",
                     static_cast<unsigned long long>(seed));
        std::exit(1);
    }

    for (std::size_t i = 0; i < cycles; ++i) {
        const PlayerId buyer = (i % 2 == 0) ? setup->a : setup->b;
        const PlayerId seller = (i % 2 == 0) ? setup->b : setup->a;
        const Command bid = make_command(buyer, CommandType::PlaceBid,
                                         setup->suit, 5);
        const Command offer = make_command(seller, CommandType::PlaceOffer,
                                           setup->suit, 5);
        if (quote_ns) {
            const auto t0 = Clock::now();
            const CommandOutcome b = run_command(server, bid);
            const auto t1 = Clock::now();
            quote_ns->push_back(bench::elapsed_ns(t0, t1));

            const auto t2 = Clock::now();
            const CommandOutcome o = run_command(server, offer);
            const auto t3 = Clock::now();
            match_ns->push_back(bench::elapsed_ns(t2, t3));
            if (b.rejected || o.rejected) ++rejections;
            if (o.traded) ++trades;
        } else {
            const CommandOutcome b = run_command(server, bid);
            const CommandOutcome o = run_command(server, offer);
            if (b.rejected || o.rejected) ++rejections;
            if (o.traded) ++trades;
        }
    }
    return cycles * 2;
}

void bench_game_server() {
    // Chunk across fresh rounds so the event log stays a realistic length
    // instead of growing into hundreds of megabytes.
    constexpr std::size_t kChunks = 8;
    constexpr std::size_t kRestingPairsPerChunk = 25'000;
    constexpr std::size_t kCrossingCyclesPerChunk = 12'500;

    {
        std::vector<std::int64_t> place_ns, cancel_ns;
        place_ns.reserve(kChunks * kRestingPairsPerChunk);
        cancel_ns.reserve(kChunks * kRestingPairsPerChunk);
        std::size_t rejections = 0;
        for (std::size_t c = 0; c < kChunks; ++c) {
            run_resting_chunk((c + 1) * kSeedMixer, kRestingPairsPerChunk,
                              &place_ns, &cancel_ns, rejections);
        }
        std::printf("\n-- GameServer end-to-end: resting quotes "
                    "(schedule -> engine -> match) --\n");
        bench::report("PlaceBid command", place_ns);
        bench::report("CancelQuote command", cancel_ns);
        if (rejections != 0) {
            std::fprintf(stderr, "UNEXPECTED: %zu rejections\n", rejections);
            std::exit(1);
        }

        std::size_t total = 0;
        rejections = 0;
        const auto t0 = Clock::now();
        for (std::size_t c = 0; c < kChunks; ++c) {
            total += run_resting_chunk((c + 1) * kSeedMixer,
                                       kRestingPairsPerChunk, nullptr, nullptr,
                                       rejections);
        }
        const auto t1 = Clock::now();
        bench::report_throughput("resting-quote commands (untimed loop)", total,
                                 bench::elapsed_ns(t0, t1));
    }

    {
        std::vector<std::int64_t> quote_ns, match_ns;
        quote_ns.reserve(kChunks * kCrossingCyclesPerChunk);
        match_ns.reserve(kChunks * kCrossingCyclesPerChunk);
        std::size_t rejections = 0, trades = 0;
        for (std::size_t c = 0; c < kChunks; ++c) {
            run_crossing_chunk((c + 1) * kSeedMixer, kCrossingCyclesPerChunk,
                               &quote_ns, &match_ns, rejections, trades);
        }
        std::printf("\n-- GameServer end-to-end: crossing orders "
                    "(every offer executes a trade) --\n");
        bench::report("PlaceBid (rests on book)", quote_ns);
        bench::report("PlaceOffer (crosses: trade + book clear)", match_ns);
        std::printf("    trades executed: %zu, rejections: %zu\n", trades,
                    rejections);
        if (rejections != 0 || trades != match_ns.size()) {
            std::fprintf(stderr, "UNEXPECTED: trades=%zu rejections=%zu\n",
                         trades, rejections);
            std::exit(1);
        }

        std::size_t total = 0;
        rejections = 0;
        trades = 0;
        const auto t0 = Clock::now();
        for (std::size_t c = 0; c < kChunks; ++c) {
            total += run_crossing_chunk((c + 1) * kSeedMixer,
                                        kCrossingCyclesPerChunk, nullptr,
                                        nullptr, rejections, trades);
        }
        const auto t1 = Clock::now();
        bench::report_throughput("crossing-order commands (untimed loop)",
                                 total, bench::elapsed_ns(t0, t1));
        std::printf("    (one trade per two commands: %.2f M trades/s)\n",
                    static_cast<double>(trades) /
                        (static_cast<double>(bench::elapsed_ns(t0, t1)) / 1e9) /
                        1e6);
    }
}

}  // namespace

int main() {
    std::printf("== Figgie order book / matching benchmark ==\n\n");
    std::printf("-- Raw OrderBook (no engine) --\n");
    bench_raw_order_book(1'000'000);
    bench_game_server();
    return 0;
}
