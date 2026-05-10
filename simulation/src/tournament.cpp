#include "figgie/tournament.hpp"

#include <algorithm>
#include <cmath>

#include "figgie/event.hpp"
#include "figgie/round_runner.hpp"

namespace figgie {

namespace {

void aggregate(const RoundResult& r, TournamentResult& out) {
    if (out.average_profit_by_player.empty()) {
        out.average_profit_by_player.assign(r.profit.size(), 0.0);
        out.stddev_profit_by_player.assign(r.profit.size(), 0.0);
    }
    out.total_trades += static_cast<std::int64_t>(r.trade_history.size());
    for (const auto& ev : r.event_log) {
        if (ev.type == EventType::CommandRejected) ++out.total_rejections;
    }
    out.rounds.push_back(r);
}

void finalise(TournamentResult& out) {
    if (out.rounds.empty()) return;
    const std::size_t n = out.average_profit_by_player.size();

    // Mean.
    for (std::size_t p = 0; p < n; ++p) {
        double sum = 0.0;
        for (const auto& r : out.rounds) sum += static_cast<double>(r.profit[p]);
        out.average_profit_by_player[p] = sum / static_cast<double>(out.rounds.size());
    }
    // Sample stddev.
    if (out.rounds.size() < 2) {
        std::fill(out.stddev_profit_by_player.begin(),
                  out.stddev_profit_by_player.end(), 0.0);
        return;
    }
    for (std::size_t p = 0; p < n; ++p) {
        double mean = out.average_profit_by_player[p];
        double sq = 0.0;
        for (const auto& r : out.rounds) {
            double d = static_cast<double>(r.profit[p]) - mean;
            sq += d * d;
        }
        out.stddev_profit_by_player[p] =
            std::sqrt(sq / static_cast<double>(out.rounds.size() - 1));
    }
}

}  // namespace

TournamentResult run_tournament(const GameConfig& config, int num_rounds) {
    TournamentResult out;
    out.num_rounds = num_rounds;
    for (int i = 0; i < num_rounds; ++i) {
        GameConfig per_round = config;
        per_round.seed = config.seed + static_cast<std::uint64_t>(i);
        auto r = run_scripted_round(per_round, {});
        aggregate(r, out);
    }
    finalise(out);
    return out;
}

TournamentResult run_scripted_tournament(const GameConfig& config,
                                         int num_rounds,
                                         const std::vector<Command>& script) {
    TournamentResult out;
    out.num_rounds = num_rounds;
    for (int i = 0; i < num_rounds; ++i) {
        GameConfig per_round = config;
        per_round.seed = config.seed + static_cast<std::uint64_t>(i);
        auto r = run_scripted_round(per_round, script);
        aggregate(r, out);
    }
    finalise(out);
    return out;
}

}  // namespace figgie
