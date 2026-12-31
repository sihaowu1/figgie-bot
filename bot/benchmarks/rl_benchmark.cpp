// RlBot vs BayesBot: each plays the same seat, in the same rounds, against the
// same opponents. Seeds come from a stream the trainer never touches (it uses
// Train for learning and Validation for picking a checkpoint).
//
// Usage: rl_benchmark [--rounds N] [--threads N] [--ckpt FILE [--hidden N]]
//                     [--temperature T] [--only core|extra] [--validation]
//
// "gain" is RlBot profit minus BayesBot profit per round, with a 95% interval
// computed from the paired differences.

#include <chrono>
#include <cstdio>
#include <stdexcept>
#include <string>

#include "../tools/arena.hpp"
#include "figgie/agents/rl_bot.hpp"

using namespace figgie;

namespace {

std::vector<arena::Scenario> extra_scenarios() {
    return {
        {"3 rl", {"rl", "rl", "rl"}},
        {"2 bayes + rl", {"bayes", "bayes", "rl"}},
        {"bayes+naive+chaos, rand. latency", {"bayes", "naive", "chaos"}, 5000, true, 100.0},
        {"5p: bayes+naive+sell+chaos", {"bayes", "naive", "sell", "chaos"}},
        {"30 s: bayes+naive+sell", {"bayes", "naive", "sell"}, 30000},
    };
}

}  // namespace

int main(int argc, char** argv) {
    int rounds = 5000, threads = 4, hidden = 96;
    std::string ckpt, only;
    float temperature = RlBot::Config{}.temperature;
    auto stream = arena::SeedStream::Test;
    for (int i = 1; i < argc; ++i) {
        const std::string key = argv[i];
        if (key == "--validation") { stream = arena::SeedStream::Validation; continue; }
        if (i + 1 >= argc) { std::fprintf(stderr, "missing value for %s\n", key.c_str()); return 2; }
        const std::string v = argv[++i];
        if (key == "--rounds") rounds = std::stoi(v);
        else if (key == "--threads") threads = std::stoi(v);
        else if (key == "--ckpt") ckpt = v;
        else if (key == "--hidden") hidden = std::stoi(v);
        else if (key == "--temperature") temperature = std::stof(v);
        else if (key == "--only") only = v;
        else { std::fprintf(stderr, "unknown option %s\n", key.c_str()); return 2; }
    }
    if (rounds < 2) rounds = 2;

    try {
        std::shared_ptr<const rl::SuitNet> policy;
        if (ckpt.empty()) {
            policy = RlBot::embedded_policy();
        } else {
            rl::PpoLearner learner(hidden, hidden, rl::PpoConfig{}, 0);
            learner.load(ckpt);
            policy = std::make_shared<const rl::SuitNet>(learner.policy());
        }
        const arena::HeroFactory rl_hero = [&](PlayerId seat, std::uint64_t seed) -> std::unique_ptr<Agent> {
            RlBot::Config c;
            c.policy = policy;
            c.temperature = temperature;
            c.seed = seed ^ 0x7211ULL;
            return std::make_unique<RlBot>(seat, c);
        };
        const arena::HeroFactory bayes_hero = [](PlayerId seat, std::uint64_t seed) {
            return make_agent("bayes", seat, seed);
        };

        std::vector<arena::Scenario> scenarios;
        if (only != "extra") scenarios = arena::core_scenarios();
        if (only != "core") {
            for (auto& s : extra_scenarios()) scenarios.push_back(std::move(s));
        }

        rl::WorkerPool pool(threads);
        const auto start = std::chrono::steady_clock::now();
        std::printf("%d rounds per lineup, temperature %.2f; fair share is pot / players\n\n", rounds, temperature);
        std::printf("%-34s %10s %10s %18s %9s %9s\n", "opponents", "bayes pnl", "rl pnl",
                    "gain (95% CI)", "bayes win", "rl win");
        for (const auto& sc : scenarios) {
            const auto b = arena::evaluate(sc, bayes_hero, stream, rounds, pool);
            const auto r = arena::evaluate(sc, rl_hero, stream, rounds, pool);
            std::vector<double> bp, rp, gain;
            double bw = 0.0, rw = 0.0;
            int rejected = 0;
            for (std::size_t i = 0; i < r.size(); ++i) {
                bp.push_back(b[i].profit);
                rp.push_back(r[i].profit);
                gain.push_back(r[i].profit - b[i].profit);
                bw += b[i].win;
                rw += r[i].win;
                rejected += r[i].rejected;
            }
            const auto g = arena::estimate(gain);
            std::printf("%-34s %10.1f %10.1f %+10.1f +/- %-4.1f %8.1f%% %8.1f%%", sc.name.c_str(),
                        arena::estimate(bp).mean, arena::estimate(rp).mean, g.mean, g.half_width,
                        100.0 * bw / rounds, 100.0 * rw / rounds);
            if (rejected) std::printf("  (%d rejected commands)", rejected);
            std::printf("\n");
            std::fflush(stdout);
        }
        std::printf("\ntotal time: %.1fs\n",
                    std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
    } catch (const std::exception& ex) {
        std::fprintf(stderr, "rl_benchmark: %s\n", ex.what());
        return 1;
    }
    return 0;
}
