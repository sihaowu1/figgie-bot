#include "figgie/agent_factory.hpp"

#include <stdexcept>
#include <string>

#include "figgie/agents/bayes_bot.hpp"
#include "figgie/agents/chaos_bot.hpp"
#include "figgie/agents/naive_bot.hpp"
#include "figgie/agents/rl_bot.hpp"
#include "figgie/agents/sell_bot.hpp"

namespace figgie {

namespace {

const std::vector<std::string>& kinds_storage() {
    static const std::vector<std::string> kinds = {"chaos", "sell", "naive", "bayes", "rl"};
    return kinds;
}

}  // namespace

std::unique_ptr<Agent> make_agent(std::string_view kind,
                                  PlayerId slot,
                                  std::uint64_t seed_mix) {
    if (kind == "chaos") {
        ChaosBot::Config cfg;
        cfg.seed = seed_mix ^ (0x9E37u + static_cast<std::uint64_t>(slot));
        return std::make_unique<ChaosBot>(slot, cfg);
    }
    if (kind == "sell") {
        SellBot::Config cfg;
        return std::make_unique<SellBot>(slot, cfg);
    }
    if (kind == "naive") {
        NaiveBot::Config cfg;
        cfg.seed = seed_mix ^ (0x517Cu + static_cast<std::uint64_t>(slot));
        return std::make_unique<NaiveBot>(slot, cfg);
    }
    if (kind == "bayes") {
        BayesBot::Config cfg;
        cfg.seed = seed_mix ^ (0xB47Eu + static_cast<std::uint64_t>(slot));
        return std::make_unique<BayesBot>(slot, cfg);
    }
    if (kind == "rl") {
        RlBot::Config cfg;
        cfg.seed = seed_mix ^ (0x7211u + static_cast<std::uint64_t>(slot));
        return std::make_unique<RlBot>(slot, cfg);
    }
    throw std::invalid_argument("make_agent: unknown agent kind '" + std::string(kind) + "'");
}

const std::vector<std::string>& available_agent_kinds() {
    return kinds_storage();
}

}  // namespace figgie
