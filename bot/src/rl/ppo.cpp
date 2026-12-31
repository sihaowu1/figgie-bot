#include "figgie/rl/ppo.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <numeric>
#include <stdexcept>

namespace figgie::rl {

// ---------------------------------------------------------------------------
// WorkerPool
// ---------------------------------------------------------------------------

WorkerPool::WorkerPool(int workers) {
    for (int i = 0; i < std::max(1, workers); ++i) {
        threads_.emplace_back([this, i] { loop(i); });
    }
}

WorkerPool::~WorkerPool() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stop_ = true;
    }
    start_.notify_all();
    for (auto& t : threads_) t.join();
}

void WorkerPool::run(const std::function<void(int)>& fn) {
    std::unique_lock<std::mutex> lock(mutex_);
    job_ = &fn;
    error_ = nullptr;
    running_ = size();
    ++generation_;
    start_.notify_all();
    done_.wait(lock, [this] { return running_ == 0; });
    if (error_) std::rethrow_exception(error_);
}

void WorkerPool::loop(int index) {
    std::uint64_t seen = 0;
    for (;;) {
        const std::function<void(int)>* job = nullptr;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            start_.wait(lock, [&] { return stop_ || generation_ != seen; });
            if (stop_) return;
            seen = generation_;
            job = job_;
        }
        std::exception_ptr error;
        try {
            (*job)(index);
        } catch (...) {
            error = std::current_exception();
        }
        std::lock_guard<std::mutex> lock(mutex_);
        if (error && !error_) error_ = error;
        if (--running_ == 0) done_.notify_all();
    }
}

// ---------------------------------------------------------------------------
// Losses
// ---------------------------------------------------------------------------

PolicyLossTerms policy_loss(const SuitNet& net, const Sample* const* batch, int n,
                            const PpoConfig& cfg, float entropy_coef,
                            SuitNet::Workspace& ws, float* grad) {
    std::vector<float> obs(static_cast<std::size_t>(n) * kObsSize);
    for (int i = 0; i < n; ++i) {
        std::copy_n(batch[i]->obs.x.data(), kObsSize, obs.data() + static_cast<std::ptrdiff_t>(i) * kObsSize);
    }
    const float* out = net.forward(obs.data(), n, ws);
    std::vector<float> dout(static_cast<std::size_t>(n) * kNumSuits * kPolicyOutputs, 0.0f);

    PolicyLossTerms terms;
    std::array<float, kNumActions> logp;
    for (int i = 0; i < n; ++i) {
        const Sample& s = *batch[i];
        const float* rows = out + static_cast<std::ptrdiff_t>(i) * kNumSuits * kPolicyOutputs;
        float* drows = dout.data() + static_cast<std::ptrdiff_t>(i) * kNumSuits * kPolicyOutputs;
        action_log_probs(rows, s.obs.legal, 1.0f, logp);

        double entropy = 0.0;
        for (int a = 0; a < kNumActions; ++a) {
            if (s.obs.legal[static_cast<std::size_t>(a)]) entropy -= std::exp(double(logp[a])) * logp[a];
        }

        // Clipped surrogate: loss = -min(r A, clip(r) A).
        const float log_ratio = logp[s.action] - s.log_prob;
        const float ratio = std::exp(log_ratio);
        const float clipped = std::clamp(ratio, 1.0f - cfg.clip, 1.0f + cfg.clip);
        const float surrogate = std::min(ratio * s.advantage, clipped * s.advantage);
        const bool active = ratio * s.advantage <= clipped * s.advantage;
        const float dlogp = active ? -ratio * s.advantage : 0.0f;

        // d logp[action] / d logit[a] = 1{a == action} - p[a]
        // d entropy      / d logit[a] = -p[a] (logp[a] + entropy)
        for (int a = 0; a < kNumActions; ++a) {
            if (!s.obs.legal[static_cast<std::size_t>(a)]) continue;
            const float p = std::exp(logp[a]);
            float g = dlogp * ((a == s.action ? 1.0f : 0.0f) - p);
            g += entropy_coef * p * (logp[a] + float(entropy));
            if (a == 0) {
                for (int q = 0; q < kNumSuits; ++q) drows[q * kPolicyOutputs + kWaitOutput] += g / kNumSuits;
            } else {
                const int suit = (a - 1) / kSuitActions;
                drows[suit * kPolicyOutputs + (a - 1) % kSuitActions] += g;
            }
        }

        const auto goal = goal_probs(rows);
        for (int q = 0; q < kNumSuits; ++q) {
            drows[q * kPolicyOutputs + kGoalOutput] +=
                cfg.goal_coef * (goal[q] - (q == s.goal ? 1.0f : 0.0f));
        }
        const double goal_loss = -std::log(std::max(1e-12f, goal[s.goal]));

        terms.loss += -surrogate - entropy_coef * entropy + cfg.goal_coef * goal_loss;
        terms.kl += double(ratio) - 1.0 - log_ratio;
        terms.clipped += std::fabs(ratio - 1.0f) > cfg.clip ? 1.0 : 0.0;
        terms.entropy += entropy;
        terms.goal += goal_loss;
    }
    net.backward(dout.data(), n, ws, grad);
    return terms;
}

namespace {

// The critic's value is the mean of its four per-suit outputs.
void critic_values(const SuitNet& net, const Sample* const* batch, int n,
                   SuitNet::Workspace& ws, std::vector<float>& values) {
    std::vector<float> obs(static_cast<std::size_t>(n) * kCriticObsSize);
    for (int i = 0; i < n; ++i) {
        std::copy_n(batch[i]->critic_obs.data(), kCriticObsSize,
                    obs.data() + static_cast<std::ptrdiff_t>(i) * kCriticObsSize);
    }
    const float* out = net.forward(obs.data(), n, ws);
    values.resize(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        float v = 0.0f;
        for (int q = 0; q < kNumSuits; ++q) v += out[i * kNumSuits + q];
        values[static_cast<std::size_t>(i)] = v / kNumSuits;
    }
}

}  // namespace

double value_loss(const SuitNet& net, const Sample* const* batch, int n,
                  SuitNet::Workspace& ws, float* grad) {
    std::vector<float> values;
    critic_values(net, batch, n, ws, values);
    std::vector<float> dout(static_cast<std::size_t>(n) * kNumSuits);
    double loss = 0.0;
    for (int i = 0; i < n; ++i) {
        const float err = values[static_cast<std::size_t>(i)] - batch[i]->ret;
        loss += 0.5 * double(err) * err;
        for (int q = 0; q < kNumSuits; ++q) dout[static_cast<std::size_t>(i * kNumSuits + q)] = err / kNumSuits;
    }
    net.backward(dout.data(), n, ws, grad);
    return loss;
}

// ---------------------------------------------------------------------------
// PpoLearner
// ---------------------------------------------------------------------------

PpoLearner::PpoLearner(int policy_hidden, int critic_hidden, PpoConfig cfg,
                       std::uint64_t seed)
    : cfg_(cfg),
      rng_(seed),
      policy_(make_policy_net(policy_hidden)),
      critic_(kCriticSuitFeatures, kCriticGlobalFeatures, critic_hidden, 1),
      policy_opt_(policy_.mlp().params().size()),
      critic_opt_(critic_.mlp().params().size()) {
    policy_.mlp().init(rng_, 0.01f);
    critic_.mlp().init(rng_, 0.1f);
}

UpdateStats PpoLearner::update(std::vector<Sample>& samples, float lr,
                               float entropy_coef, WorkerPool& pool) {
    constexpr int kChunk = 64;
    const int total = static_cast<int>(samples.size());
    const int workers = pool.size();
    std::vector<const Sample*> order(samples.size());
    for (std::size_t i = 0; i < samples.size(); ++i) order[i] = &samples[i];

    // Split [begin, end) into one contiguous share per worker, in chunks.
    // Shares are fixed, so results do not depend on thread scheduling.
    auto for_chunks = [&](int begin, int end, const std::function<void(int, int, int)>& fn) {
        pool.run([&](int w) {
            const long long span = end - begin;
            const int lo = begin + int(span * w / workers);
            const int hi = begin + int(span * (w + 1) / workers);
            for (int i = lo; i < hi; i += kChunk) fn(w, i, std::min(kChunk, hi - i));
        });
    };

    std::vector<SuitNet::Workspace> ws(static_cast<std::size_t>(workers));
    for_chunks(0, total, [&](int w, int i, int n) {
        std::vector<float> values;
        critic_values(critic_, order.data() + i, n, ws[static_cast<std::size_t>(w)], values);
        for (int k = 0; k < n; ++k) samples[static_cast<std::size_t>(i + k)].value = values[static_cast<std::size_t>(k)];
    });

    // Generalised advantage estimation, undiscounted.
    float next_value = 0.0f, gae = 0.0f;
    for (std::size_t i = samples.size(); i-- > 0;) {
        Sample& s = samples[i];
        if (s.last) next_value = gae = 0.0f;
        gae = s.reward + next_value - s.value + cfg_.gae_lambda * gae;
        s.advantage = gae;
        s.ret = gae + s.value;
        next_value = s.value;
    }

    UpdateStats stats;
    double mean = 0.0, sq = 0.0, ret_mean = 0.0, ret_sq = 0.0, err_sq = 0.0;
    for (const Sample& s : samples) {
        mean += s.advantage;
        sq += double(s.advantage) * s.advantage;
        ret_mean += s.ret;
        ret_sq += double(s.ret) * s.ret;
        err_sq += double(s.ret - s.value) * (s.ret - s.value);
    }
    mean /= total;
    ret_mean /= total;
    const double std_dev = std::sqrt(std::max(1e-12, sq / total - mean * mean));
    stats.explained_variance = 1.0 - err_sq / std::max(1e-9, ret_sq - total * ret_mean * ret_mean);
    for (Sample& s : samples) s.advantage = float((s.advantage - mean) / (std_dev + 1e-8));

    std::vector<std::vector<float>> pgrad(static_cast<std::size_t>(workers)), cgrad(static_cast<std::size_t>(workers));
    for (auto& g : pgrad) g.resize(policy_.mlp().params().size());
    for (auto& g : cgrad) g.resize(critic_.mlp().params().size());
    std::vector<PolicyLossTerms> terms(static_cast<std::size_t>(workers));

    auto reduce = [&](std::vector<std::vector<float>>& grads, int n) {
        auto& sum = grads[0];
        for (std::size_t w = 1; w < grads.size(); ++w) {
            for (std::size_t i = 0; i < sum.size(); ++i) sum[i] += grads[w][i];
        }
        for (float& g : sum) g /= float(n);
    };

    bool train_policy = true;
    long long policy_samples = 0;
    for (int epoch = 0; epoch < cfg_.epochs; ++epoch) {
        std::shuffle(order.begin(), order.end(), rng_);
        for (int begin = 0; begin < total; begin += cfg_.minibatch) {
            const int end = std::min(total, begin + cfg_.minibatch);
            if (end - begin < cfg_.minibatch / 2 && begin > 0) break;  // ragged tail
            const int n = end - begin;
            for (auto& g : pgrad) std::fill(g.begin(), g.end(), 0.0f);
            for (auto& g : cgrad) std::fill(g.begin(), g.end(), 0.0f);
            std::fill(terms.begin(), terms.end(), PolicyLossTerms{});

            for_chunks(begin, end, [&](int w, int i, int count) {
                const auto wi = static_cast<std::size_t>(w);
                if (train_policy) {
                    const auto t = policy_loss(policy_, order.data() + i, count, cfg_,
                                               entropy_coef, ws[wi], pgrad[wi].data());
                    terms[wi].kl += t.kl;
                    terms[wi].clipped += t.clipped;
                    terms[wi].entropy += t.entropy;
                    terms[wi].goal += t.goal;
                }
                value_loss(critic_, order.data() + i, count, ws[wi], cgrad[wi].data());
            });

            reduce(cgrad, n);
            critic_opt_.step(critic_.mlp().params(), cgrad[0], lr, cfg_.max_grad_norm);
            if (train_policy) {
                double kl = 0.0;
                for (const auto& t : terms) {
                    kl += t.kl;
                    stats.clip_fraction += t.clipped;
                    stats.entropy += t.entropy;
                    stats.goal_loss += t.goal;
                }
                stats.kl += kl;
                policy_samples += n;
                ++stats.minibatches;
                if (kl / n > cfg_.target_kl) {
                    train_policy = false;  // keep fitting the critic only
                } else {
                    reduce(pgrad, n);
                    policy_opt_.step(policy_.mlp().params(), pgrad[0], lr, cfg_.max_grad_norm);
                }
            }
        }
    }
    const double denom = double(std::max(1LL, policy_samples));
    stats.kl /= denom;
    stats.clip_fraction /= denom;
    stats.entropy /= denom;
    stats.goal_loss /= denom;
    return stats;
}

namespace {

constexpr std::uint64_t kCheckpointMagic = 0x31304C5245494746ULL;  // "FGIERL01"

template <typename T>
void put(std::ofstream& f, const T& v) { f.write(reinterpret_cast<const char*>(&v), sizeof(T)); }
template <typename T>
T get(std::ifstream& f) {
    T v{};
    f.read(reinterpret_cast<char*>(&v), sizeof(T));
    return v;
}
void put_floats(std::ofstream& f, const std::vector<float>& v) {
    put(f, static_cast<std::uint64_t>(v.size()));
    f.write(reinterpret_cast<const char*>(v.data()), static_cast<std::streamsize>(v.size() * sizeof(float)));
}
void get_floats(std::ifstream& f, std::vector<float>& v) {
    if (get<std::uint64_t>(f) != v.size()) throw std::runtime_error("checkpoint: network shape mismatch");
    f.read(reinterpret_cast<char*>(v.data()), static_cast<std::streamsize>(v.size() * sizeof(float)));
}

}  // namespace

void PpoLearner::save(const std::string& path, int iteration) {
    // Write then rename, so an interrupted save never destroys the last one.
    const std::string tmp = path + ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary);
        put(f, kCheckpointMagic);
        put(f, iteration);
        put_floats(f, policy_.mlp().params());
        put_floats(f, critic_.mlp().params());
        put_floats(f, policy_opt_.m());
        put_floats(f, policy_opt_.v());
        put(f, policy_opt_.t());
        put_floats(f, critic_opt_.m());
        put_floats(f, critic_opt_.v());
        put(f, critic_opt_.t());
        if (!f) throw std::runtime_error("checkpoint: write failed: " + tmp);
    }
    std::filesystem::rename(tmp, path);
}

int PpoLearner::load(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f || get<std::uint64_t>(f) != kCheckpointMagic) {
        throw std::runtime_error("checkpoint: cannot read " + path);
    }
    const int iteration = get<int>(f);
    get_floats(f, policy_.mlp().params());
    get_floats(f, critic_.mlp().params());
    get_floats(f, policy_opt_.m());
    get_floats(f, policy_opt_.v());
    policy_opt_.t() = get<long long>(f);
    get_floats(f, critic_opt_.m());
    get_floats(f, critic_opt_.v());
    critic_opt_.t() = get<long long>(f);
    if (!f) throw std::runtime_error("checkpoint: truncated " + path);
    return iteration;
}

}  // namespace figgie::rl
