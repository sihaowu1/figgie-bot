#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <random>
#include <set>
#include <string>
#include <vector>

#include "../tools/arena.hpp"
#include "figgie/agents/naive_bot.hpp"
#include "figgie/agents/rl_bot.hpp"
#include "figgie/server.hpp"
#include "test_util.hpp"

using namespace figgie;
using arena::SeedStream;

namespace {

std::shared_ptr<rl::SuitNet> random_policy(std::uint64_t seed, float gain = 1.0f) {
    auto net = std::make_shared<rl::SuitNet>(rl::make_policy_net(16));
    std::mt19937_64 rng(seed);
    net->mlp().init(rng, gain);
    return net;
}

struct Played {
    RoundResult result;
    GameConfig config;
    std::vector<rl::Step> steps;
};

// One round of a sampling RlBot with random weights: it does a bit of
// everything, which is what the legality and bookkeeping tests need.
Played play_random_policy(const arena::Scenario& sc, std::uint64_t index) {
    Played p;
    const auto policy = random_policy(index, 0.1f);
    const std::uint64_t seed = arena::round_seed(SeedStream::UnitTest, index);
    p.config = sc.config(seed);
    p.result = arena::play(
        sc,
        [&](PlayerId seat, std::uint64_t s) -> std::unique_ptr<Agent> {
            RlBot::Config c;
            c.policy = policy;
            c.temperature = 1.0f;
            c.seed = s;
            c.record = &p.steps;
            return std::make_unique<RlBot>(seat, c);
        },
        seed);
    return p;
}

std::vector<rl::Sample> some_samples(int rounds) {
    std::vector<rl::Sample> all;
    const auto scenarios = arena::core_scenarios();
    for (int i = 0; i < rounds; ++i) {
        auto p = play_random_policy(scenarios[static_cast<std::size_t>(i) % scenarios.size()],
                                    static_cast<std::uint64_t>(i));
        auto s = rl::label_round(p.steps, p.result, 0, p.config);
        all.insert(all.end(), s.begin(), s.end());
    }
    return all;
}

// Compare an analytic gradient with central differences on the parameters that
// carry the most gradient (where float noise is smallest).
template <typename LossFn>
void check_gradient(rl::SuitNet& net, const std::vector<float>& grad, LossFn loss) {
    std::vector<std::size_t> idx(grad.size());
    for (std::size_t i = 0; i < idx.size(); ++i) idx[i] = i;
    std::partial_sort(idx.begin(), idx.begin() + 60, idx.end(), [&](auto a, auto b) {
        return std::fabs(grad[a]) > std::fabs(grad[b]);
    });
    FIGGIE_REQUIRE(std::fabs(grad[idx[0]]) > 1e-3f);
    int good = 0;
    for (int k = 0; k < 60; ++k) {
        float& w = net.mlp().params()[idx[static_cast<std::size_t>(k)]];
        const float saved = w, h = 2e-3f;
        w = saved + h;
        const double up = loss();
        w = saved - h;
        const double down = loss();
        w = saved;
        const double numeric = (up - down) / (2.0 * h);
        const double analytic = grad[idx[static_cast<std::size_t>(k)]];
        if (std::fabs(numeric - analytic) < 0.03 * std::fabs(analytic) + 1e-3) ++good;
    }
    // A perturbation can step across a ReLU or clip kink; allow a few.
    FIGGIE_REQUIRE(good >= 54);
}

}  // namespace

FIGGIE_TEST_CASE("policy loss gradient matches finite differences") {
    auto samples = some_samples(2);
    samples.resize(32);
    std::mt19937_64 rng(5);
    std::normal_distribution<float> normal;
    for (auto& s : samples) {
        s.advantage = normal(rng);
        s.log_prob += 0.1f * normal(rng);  // ratios on both sides of 1
    }
    std::vector<const rl::Sample*> batch;
    for (const auto& s : samples) batch.push_back(&s);
    const int n = static_cast<int>(batch.size());

    auto net = random_policy(11, 0.1f);
    rl::PpoConfig cfg;
    cfg.goal_coef = 0.5f;
    cfg.clip = 10.0f;  // the clip kink is checked separately below
    rl::SuitNet::Workspace ws;
    std::vector<float> grad(net->mlp().params().size(), 0.0f), unused(grad.size());
    rl::policy_loss(*net, batch.data(), n, cfg, 0.05f, ws, grad.data());
    check_gradient(*net, grad, [&] {
        return rl::policy_loss(*net, batch.data(), n, cfg, 0.05f, ws, unused.data()).loss;
    });
}

FIGGIE_TEST_CASE("clipped surrogate stops the gradient once the ratio is far enough") {
    auto samples = some_samples(1);
    samples.resize(1);
    auto& s = samples[0];
    auto net = random_policy(12, 0.1f);
    rl::PpoConfig cfg;
    cfg.goal_coef = 0.0f;
    rl::SuitNet::Workspace ws;
    std::array<float, rl::kNumActions> logp;
    rl::action_log_probs(net->forward(s.obs.x.data(), 1, ws), s.obs.legal, 1.0f, logp);
    s.log_prob = logp[s.action] - 1.0f;  // ratio e, far above 1.2
    const rl::Sample* batch[] = {&s};
    auto grad_norm = [&](float advantage) {
        s.advantage = advantage;
        std::vector<float> g(net->mlp().params().size(), 0.0f);
        rl::policy_loss(*net, batch, 1, cfg, 0.0f, ws, g.data());
        double sq = 0.0;
        for (float v : g) sq += double(v) * v;
        return std::sqrt(sq);
    };
    FIGGIE_REQUIRE(grad_norm(1.0f) == 0.0);   // already moved enough: stop
    FIGGIE_REQUIRE(grad_norm(-1.0f) > 1e-4);  // moved the wrong way: push back
}

FIGGIE_TEST_CASE("value loss gradient matches finite differences") {
    auto samples = some_samples(1);
    samples.resize(32);
    std::vector<const rl::Sample*> batch;
    for (auto& s : samples) {
        s.ret = 2.0f * s.reward + 1.0f;
        batch.push_back(&s);
    }
    const int n = static_cast<int>(batch.size());
    rl::SuitNet net(rl::kCriticSuitFeatures, rl::kCriticGlobalFeatures, 16, 1);
    std::mt19937_64 rng(3);
    net.mlp().init(rng, 1.0f);
    rl::SuitNet::Workspace ws;
    std::vector<float> grad(net.mlp().params().size(), 0.0f), unused(grad.size());
    rl::value_loss(net, batch.data(), n, ws, grad.data());
    check_gradient(net, grad, [&] {
        return rl::value_loss(net, batch.data(), n, ws, unused.data());
    });
}

FIGGIE_TEST_CASE("relabelling suits relabels the policy") {
    const auto samples = some_samples(1);
    const auto net = random_policy(21);
    rl::SuitNet::Workspace ws;
    // Generators of the symmetry group: swap within red, swap the colours.
    const std::array<std::array<int, 4>, 2> perms = {{{1, 0, 2, 3}, {2, 3, 0, 1}}};
    for (const auto& perm : perms) {
        for (std::size_t i = 0; i < samples.size(); i += 7) {
            const auto& obs = samples[i].obs;
            rl::Observation moved = obs;
            for (int s = 0; s < kNumSuits; ++s) {
                std::copy_n(obs.x.data() + s * rl::kSuitFeatures, rl::kSuitFeatures,
                            moved.x.data() + perm[static_cast<std::size_t>(s)] * rl::kSuitFeatures);
                for (int a = 0; a < rl::kSuitActions; ++a) {
                    moved.legal[static_cast<std::size_t>(rl::action_index(perm[static_cast<std::size_t>(s)], a))] =
                        obs.legal[static_cast<std::size_t>(rl::action_index(s, a))];
                }
            }
            std::array<float, rl::kNumActions> p, q;
            rl::action_log_probs(net->forward(obs.x.data(), 1, ws), obs.legal, 1.0f, p);
            rl::action_log_probs(net->forward(moved.x.data(), 1, ws), moved.legal, 1.0f, q);
            FIGGIE_REQUIRE(std::fabs(p[0] - q[0]) < 1e-3f);
            for (int s = 0; s < kNumSuits; ++s) {
                for (int a = 0; a < rl::kSuitActions; ++a) {
                    const float x = p[rl::action_index(s, a)];
                    const float y = q[rl::action_index(perm[static_cast<std::size_t>(s)], a)];
                    FIGGIE_REQUIRE(x == y || std::fabs(x - y) < 1e-3f);
                }
            }
        }
    }
}

FIGGIE_TEST_CASE("no RlBot command is ever rejected, and every action type occurs") {
    auto scenarios = arena::core_scenarios();
    scenarios.push_back({"random latency", {"chaos", "bayes", "naive"}, 5000, true, 100.0});
    std::set<int> kinds;
    for (int i = 0; i < 84; ++i) {
        const auto p = play_random_policy(scenarios[static_cast<std::size_t>(i) % scenarios.size()],
                                          static_cast<std::uint64_t>(1000 + i));
        FIGGIE_REQUIRE(arena::outcome_of(p.result).rejected == 0);
        for (const auto& step : p.steps) {
            FIGGIE_REQUIRE(step.obs.legal[static_cast<std::size_t>(step.action)]);
            for (float v : step.obs.x) FIGGIE_REQUIRE(std::isfinite(v));
            kinds.insert(step.action == 0 ? -1
                                          : std::min((step.action - 1) % rl::kSuitActions,
                                                     (step.action - 1) % rl::kSuitActions >= rl::kFirstOffer
                                                         ? rl::kFirstOffer : rl::kFirstBid));
        }
    }
    FIGGIE_REQUIRE(kinds.size() == 7);  // wait, lift, hit, 2 cancels, bid, offer
}

FIGGIE_TEST_CASE("rewards sum to profit minus the initial settlement value") {
    const auto scenarios = arena::core_scenarios();
    for (int i = 0; i < 60; ++i) {
        const auto p = play_random_policy(scenarios[static_cast<std::size_t>(i) % scenarios.size()],
                                          static_cast<std::uint64_t>(2000 + i));
        const auto samples = rl::label_round(p.steps, p.result, 0, p.config);
        FIGGIE_REQUIRE(samples.size() == p.steps.size());
        double total = 0.0;
        for (const auto& s : samples) total += double(s.reward) * rl::kRewardScale;

        // Rebuild the starting point independently of label_round.
        std::vector<SuitArray> hands(4);
        for (const auto& ev : p.result.event_log) {
            if (ev.type == EventType::PrivateHandDealt) hands[static_cast<std::size_t>(*ev.player_id)] = *ev.dealt_hand;
        }
        int cash = 350;
        for (int t = 0; t < p.steps[0].trades_before; ++t) {
            const auto& tr = p.result.trade_history[static_cast<std::size_t>(t)];
            ++hands[static_cast<std::size_t>(tr.buyer)][suit_to_index(tr.suit)];
            --hands[static_cast<std::size_t>(tr.seller)][suit_to_index(tr.suit)];
            if (tr.buyer == 0) cash -= tr.price;
            if (tr.seller == 0) cash += tr.price;
        }
        const int start = rl::settlement_value(hands, 0, cash, suit_to_index(p.result.goal_suit), 200);
        FIGGIE_REQUIRE(std::fabs(total - (p.result.final_cash[0] - start)) < 1e-2);
        FIGGIE_REQUIRE(samples.back().last);
    }
}

FIGGIE_TEST_CASE("settlement_value reproduces the engine's payout for every seat") {
    const auto scenarios = arena::core_scenarios();
    for (int i = 0; i < 60; ++i) {
        const auto p = play_random_policy(scenarios[static_cast<std::size_t>(i) % scenarios.size()],
                                          static_cast<std::uint64_t>(3000 + i));
        for (int seat = 0; seat < 4; ++seat) {
            int cash = 350;
            for (const auto& t : p.result.trade_history) {
                if (t.buyer == seat) cash -= t.price;
                if (t.seller == seat) cash += t.price;
            }
            FIGGIE_REQUIRE(rl::settlement_value(p.result.final_inventory, seat, cash,
                                                suit_to_index(p.result.goal_suit), 200) ==
                           p.result.final_cash[static_cast<std::size_t>(seat)]);
        }
    }
}

FIGGIE_TEST_CASE("observations do not depend on hidden state") {
    // Two servers' worth of truth, one view: the encoder is handed only the
    // view and public events, so feed it a view whose hidden world is
    // undefined and check it still produces a complete, repeatable input.
    PlayerView v;
    v.now_ms = 100;
    v.round_length_ms = 5000;
    v.time_remaining_ms = 4900;
    v.cash = 350;
    v.own_inventory = {4, 3, 2, 1};
    v.public_config.num_players = 4;
    // The view carries GameConfig, whose seed would reveal the deal.
    v.public_config.seed = 1;
    const auto a = rl::FeatureEncoder(0).encode(v, {});
    v.public_config.seed = 2;
    const auto b = rl::FeatureEncoder(0).encode(v, {});
    FIGGIE_REQUIRE(a.x == b.x);
    FIGGIE_REQUIRE(a.legal == b.legal);
}

FIGGIE_TEST_CASE("the same seed replays the same round") {
    const auto sc = arena::core_scenarios()[2];
    const auto a = play_random_policy(sc, 77), b = play_random_policy(sc, 77);
    FIGGIE_REQUIRE(a.result.final_cash == b.result.final_cash);
    FIGGIE_REQUIRE(a.result.event_log.size() == b.result.event_log.size());
    FIGGIE_REQUIRE(a.steps.size() == b.steps.size());
    for (std::size_t i = 0; i < a.steps.size(); ++i) FIGGIE_REQUIRE(a.steps[i].action == b.steps[i].action);
}

FIGGIE_TEST_CASE("PPO learns to prefer the rewarded action") {
    // Bandit check of the whole update path: waiting pays, all else costs.
    rl::WorkerPool pool(2);
    rl::PpoConfig cfg;
    cfg.minibatch = 256;
    rl::PpoLearner learner(16, 16, cfg, 9);
    auto base = some_samples(20);
    std::mt19937_64 rng(4);
    rl::SuitNet::Workspace ws;
    std::array<float, rl::kNumActions> logp;
    auto wait_prob = [&] {
        double p = 0.0;
        for (const auto& s : base) {
            rl::action_log_probs(learner.policy().forward(s.obs.x.data(), 1, ws), s.obs.legal, 1.0f, logp);
            p += std::exp(logp[0]);
        }
        return p / double(base.size());
    };
    const double before = wait_prob();
    for (int it = 0; it < 25; ++it) {
        for (auto& s : base) {
            rl::action_log_probs(learner.policy().forward(s.obs.x.data(), 1, ws), s.obs.legal, 1.0f, logp);
            double u = std::uniform_real_distribution<double>(0.0, 1.0)(rng);
            s.action = 0;
            for (int a = 0; a < rl::kNumActions; ++a) {
                if (!s.obs.legal[static_cast<std::size_t>(a)]) continue;
                s.action = a;
                if ((u -= std::exp(double(logp[a]))) < 0.0) break;
            }
            s.log_prob = logp[s.action];
            s.reward = s.action == 0 ? 1.0f : -0.1f;
        }
        learner.update(base, 3e-3f, 0.0f, pool);
    }
    FIGGIE_REQUIRE(before < 0.05);
    FIGGIE_REQUIRE(wait_prob() > 0.5);
}

FIGGIE_TEST_CASE("before any trading, the goal prediction is no better than exact Bayes") {
    // On its first wake-up in an untouched market the bot knows its hand and
    // nothing else, so beating the exact hand posterior would mean that hidden
    // state is leaking into the observation.
    const auto policy = RlBot::embedded_policy();
    rl::SuitNet::Workspace ws;
    const auto sc = arena::core_scenarios()[0];
    double net_loss = 0.0, bayes_loss = 0.0;
    int n = 0;
    for (std::uint64_t i = 0; i < 1500; ++i) {
        const std::uint64_t seed = arena::round_seed(SeedStream::UnitTest, 10000 + i);
        GameServer server(sc.config(seed));
        server.start_round();
        PlayerView view = server.view_for(0);
        view.now_ms = 100;
        view.time_remaining_ms = 4900;
        const auto obs = rl::FeatureEncoder(0).encode(view, view.recent_public_events);
        const auto p = rl::goal_probs(policy->forward(obs.x.data(), 1, ws));
        const int goal = suit_to_index(server.goal_suit());
        const auto exact = NaiveBot(0, {}).goal_probabilities(view.own_inventory);
        net_loss -= std::log(double(p[static_cast<std::size_t>(goal)]));
        bayes_loss -= std::log(exact[static_cast<std::size_t>(goal)]);
        ++n;
    }
    FIGGIE_REQUIRE(net_loss / n > bayes_loss / n - 0.02);
    FIGGIE_REQUIRE(net_loss / n < bayes_loss / n + 0.10);  // and it did learn it
}

FIGGIE_TEST_CASE("the shipped policy out-earns BayesBot in the same seat") {
    rl::WorkerPool pool(4);
    const auto hero = [](const char* kind) {
        return [=](PlayerId seat, std::uint64_t seed) { return make_agent(kind, seat, seed); };
    };
    const auto scenarios = arena::core_scenarios();
    for (std::size_t i : {std::size_t{0}, std::size_t{3}, std::size_t{5}}) {  // 3 naive, 3 sell, 3 bayes
        const auto rl = arena::evaluate(scenarios[i], hero("rl"), SeedStream::UnitTest, 400, pool);
        const auto bayes = arena::evaluate(scenarios[i], hero("bayes"), SeedStream::UnitTest, 400, pool);
        std::vector<double> gain;
        int rejected = 0;
        for (std::size_t r = 0; r < rl.size(); ++r) {
            gain.push_back(rl[r].profit - bayes[r].profit);
            rejected += rl[r].rejected;
        }
        const auto g = arena::estimate(gain);
        FIGGIE_REQUIRE(g.mean - g.half_width > 0.0);
        FIGGIE_REQUIRE(rejected == 0);
    }
}

int main(int argc, char** argv) { return figgie_test::run_all(argc, argv); }
