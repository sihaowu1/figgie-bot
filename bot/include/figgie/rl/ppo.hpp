#pragma once

#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "figgie/rl/suit_net.hpp"
#include "figgie/rl/trajectory.hpp"

namespace figgie::rl {

// Fixed set of workers; run() executes fn(worker_index) on each and waits.
class WorkerPool {
public:
    explicit WorkerPool(int workers);
    ~WorkerPool();
    WorkerPool(const WorkerPool&) = delete;
    WorkerPool& operator=(const WorkerPool&) = delete;

    void run(const std::function<void(int)>& fn);
    int size() const noexcept { return static_cast<int>(threads_.size()); }

private:
    void loop(int index);

    std::vector<std::thread> threads_;
    std::mutex mutex_;
    std::condition_variable start_, done_;
    const std::function<void(int)>* job_ = nullptr;
    std::exception_ptr error_;
    std::uint64_t generation_ = 0;
    int running_ = 0;
    bool stop_ = false;
};

struct PpoConfig {
    float gae_lambda = 0.95f;  // rounds are short, so there is no discounting
    float clip = 0.2f;
    float goal_coef = 0.1f;    // auxiliary goal-suit prediction
    float max_grad_norm = 0.5f;
    float target_kl = 0.03f;   // stop the policy epochs early beyond this
    int epochs = 3;
    int minibatch = 2048;
};

struct UpdateStats {
    double kl = 0.0;
    double clip_fraction = 0.0;
    double entropy = 0.0;
    double goal_loss = 0.0;
    double explained_variance = 0.0;
    int minibatches = 0;
};

// Loss and gradient for a batch of samples, exposed for the gradient check.
// Both accumulate dLoss/dParams of the *sum* over samples into `grad` and
// return the summed loss.
struct PolicyLossTerms {
    double loss = 0.0, kl = 0.0, clipped = 0.0, entropy = 0.0, goal = 0.0;
};
PolicyLossTerms policy_loss(const SuitNet& net, const Sample* const* batch, int n,
                            const PpoConfig& cfg, float entropy_coef,
                            SuitNet::Workspace& ws, float* grad);
double value_loss(const SuitNet& net, const Sample* const* batch, int n,
                  SuitNet::Workspace& ws, float* grad);

class PpoLearner {
public:
    PpoLearner(int policy_hidden, int critic_hidden, PpoConfig cfg, std::uint64_t seed);

    // One PPO update. `samples` holds whole rounds back to back, each ending
    // with last == true.
    UpdateStats update(std::vector<Sample>& samples, float lr, float entropy_coef,
                       WorkerPool& pool);

    SuitNet& policy() noexcept { return policy_; }
    const SuitNet& policy() const noexcept { return policy_; }

    // Full training state, so an interrupted run can resume.
    void save(const std::string& path, int iteration);
    int load(const std::string& path);  // returns the stored iteration

private:
    PpoConfig cfg_;
    std::mt19937_64 rng_;
    SuitNet policy_;
    SuitNet critic_;
    Adam policy_opt_;
    Adam critic_opt_;
};

}  // namespace figgie::rl
