#pragma once

#include <cstddef>
#include <random>
#include <vector>

namespace figgie::rl {

// Fully connected ReLU network with a linear output layer and hand-written
// backprop. Parameters live in one flat vector (per layer: weights stored
// input-major, then biases) so optimisers, checkpoints and gradient checks can
// treat them as a plain array.
class Mlp {
public:
    // Scratch space for one thread. forward() fills it; backward() reads the
    // activations of the immediately preceding forward().
    struct Workspace {
        std::vector<std::vector<float>> activations;  // [layer][row * width]
        std::vector<float> delta;
        std::vector<float> next_delta;
        std::vector<float> transposed;
    };

    // sizes = {inputs, hidden..., outputs}; at least two entries.
    explicit Mlp(std::vector<int> sizes);

    // He-initialise hidden layers; scale the output layer by `output_gain`
    // (small values start a policy near uniform).
    void init(std::mt19937_64& rng, float output_gain);

    // Evaluate `rows` inputs. The result points into `ws` and holds
    // rows * outputs() floats.
    const float* forward(const float* x, int rows, Workspace& ws) const;

    // Accumulate dLoss/dParams into `grad` (size params().size()), given
    // dLoss/dOutput for every row of the preceding forward().
    void backward(const float* output_grad, int rows, Workspace& ws,
                  float* grad) const;

    int inputs() const noexcept { return sizes_.front(); }
    int outputs() const noexcept { return sizes_.back(); }
    const std::vector<int>& sizes() const noexcept { return sizes_; }
    std::vector<float>& params() noexcept { return params_; }
    const std::vector<float>& params() const noexcept { return params_; }

private:
    std::vector<int> sizes_;
    std::vector<std::size_t> offsets_;  // start of each layer in params_
    std::vector<float> params_;
};

// Adam with global-norm gradient clipping.
class Adam {
public:
    explicit Adam(std::size_t n) : m_(n, 0.0f), v_(n, 0.0f) {}

    // Returns the gradient norm before clipping.
    float step(std::vector<float>& params, std::vector<float>& grad, float lr,
               float max_norm);

    // Exposed for checkpointing.
    std::vector<float>& m() noexcept { return m_; }
    std::vector<float>& v() noexcept { return v_; }
    long long& t() noexcept { return t_; }

private:
    std::vector<float> m_, v_;
    long long t_ = 0;
};

}  // namespace figgie::rl
