#include "figgie/rl/mlp.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <utility>

#if defined(__AVX2__)
#include <immintrin.h>
#endif

namespace figgie::rl {

namespace {

// C[m x n] += A * B, where A[i][k] = a[i * row_step + k * col_step] (so either
// orientation of A works without copying) and B[k][j] = b[k * ldb + j].
void multiply_add_scalar(int m, int n, int depth, const float* a, std::ptrdiff_t row_step,
                         std::ptrdiff_t col_step, const float* b, std::ptrdiff_t ldb,
                         float* c, std::ptrdiff_t ldc) {
    for (int i = 0; i < m; ++i) {
        for (int k = 0; k < depth; ++k) {
            const float v = a[i * row_step + k * col_step];
            const float* bk = b + k * ldb;
            float* ci = c + i * ldc;
            for (int j = 0; j < n; ++j) ci[j] += v * bk[j];
        }
    }
}

#if defined(__AVX2__)

// Rows x 16 block with every accumulator held in a register.
template <int Rows>
void kernel16(int depth, const float* a, std::ptrdiff_t row_step, std::ptrdiff_t col_step,
              const float* b, std::ptrdiff_t ldb, float* c, std::ptrdiff_t ldc) {
    __m256 lo[Rows], hi[Rows];
    for (int i = 0; i < Rows; ++i) {
        lo[i] = _mm256_loadu_ps(c + i * ldc);
        hi[i] = _mm256_loadu_ps(c + i * ldc + 8);
    }
    for (int k = 0; k < depth; ++k) {
        const __m256 b0 = _mm256_loadu_ps(b + k * ldb);
        const __m256 b1 = _mm256_loadu_ps(b + k * ldb + 8);
        const float* ak = a + k * col_step;
        for (int i = 0; i < Rows; ++i) {
            const __m256 v = _mm256_broadcast_ss(ak + i * row_step);
            lo[i] = _mm256_fmadd_ps(v, b0, lo[i]);
            hi[i] = _mm256_fmadd_ps(v, b1, hi[i]);
        }
    }
    for (int i = 0; i < Rows; ++i) {
        _mm256_storeu_ps(c + i * ldc, lo[i]);
        _mm256_storeu_ps(c + i * ldc + 8, hi[i]);
    }
}

void multiply_add(int m, int n, int depth, const float* a, std::ptrdiff_t row_step,
                  std::ptrdiff_t col_step, const float* b, std::ptrdiff_t ldb,
                  float* c, std::ptrdiff_t ldc) {
    const int wide = n - n % 16;
    for (int j = 0; j < wide; j += 16) {
        int i = 0;
        for (; i + 4 <= m; i += 4) {
            kernel16<4>(depth, a + i * row_step, row_step, col_step, b + j, ldb, c + i * ldc + j, ldc);
        }
        for (; i < m; ++i) {
            kernel16<1>(depth, a + i * row_step, row_step, col_step, b + j, ldb, c + i * ldc + j, ldc);
        }
    }
    if (wide < n) {
        multiply_add_scalar(m, n - wide, depth, a, row_step, col_step, b + wide, ldb, c + wide, ldc);
    }
}

#else

constexpr auto multiply_add = multiply_add_scalar;

#endif

}  // namespace

Mlp::Mlp(std::vector<int> sizes) : sizes_(std::move(sizes)) {
    if (sizes_.size() < 2) throw std::invalid_argument("Mlp: need >= 2 sizes");
    std::size_t total = 0;
    for (std::size_t l = 0; l + 1 < sizes_.size(); ++l) {
        offsets_.push_back(total);
        total += static_cast<std::size_t>(sizes_[l] + 1) *
                 static_cast<std::size_t>(sizes_[l + 1]);
    }
    params_.assign(total, 0.0f);
}

void Mlp::init(std::mt19937_64& rng, float output_gain) {
    std::normal_distribution<float> normal(0.0f, 1.0f);
    for (std::size_t l = 0; l + 1 < sizes_.size(); ++l) {
        const int in = sizes_[l], out = sizes_[l + 1];
        const bool last = l + 2 == sizes_.size();
        const float scale = last ? output_gain / std::sqrt(float(in))
                                 : std::sqrt(2.0f / float(in));
        float* w = params_.data() + offsets_[l];
        for (int i = 0; i < in * out; ++i) w[i] = scale * normal(rng);
        for (int i = in * out; i < (in + 1) * out; ++i) w[i] = 0.0f;
    }
}

const float* Mlp::forward(const float* x, int rows, Workspace& ws) const {
    const std::size_t layers = offsets_.size();
    ws.activations.resize(layers + 1);
    ws.activations[0].assign(x, x + static_cast<std::ptrdiff_t>(rows) * sizes_[0]);

    for (std::size_t l = 0; l < layers; ++l) {
        const int in = sizes_[l], out = sizes_[l + 1];
        const float* w = params_.data() + offsets_[l];
        const float* bias = w + static_cast<std::ptrdiff_t>(in) * out;
        auto& y = ws.activations[l + 1];
        y.resize(static_cast<std::size_t>(rows) * out);
        for (int r = 0; r < rows; ++r) {
            std::copy_n(bias, out, y.data() + static_cast<std::ptrdiff_t>(r) * out);
        }
        multiply_add(rows, out, in, ws.activations[l].data(), in, 1, w, out, y.data(), out);
        if (l + 1 < layers) {
            for (float& v : y) v = v > 0.0f ? v : 0.0f;
        }
    }
    return ws.activations[layers].data();
}

void Mlp::backward(const float* output_grad, int rows, Workspace& ws,
                   float* grad) const {
    const std::size_t layers = offsets_.size();
    ws.delta.assign(output_grad,
                    output_grad + static_cast<std::ptrdiff_t>(rows) * sizes_.back());

    for (std::size_t l = layers; l-- > 0;) {
        const int in = sizes_[l], out = sizes_[l + 1];
        const float* w = params_.data() + offsets_[l];
        const auto& a = ws.activations[l];
        float* gw = grad + offsets_[l];
        float* gb = gw + static_cast<std::ptrdiff_t>(in) * out;

        // dL/dW += activations^T * delta
        multiply_add(in, out, rows, a.data(), 1, in, ws.delta.data(), out, gw, out);
        for (int r = 0; r < rows; ++r) {
            const float* d = ws.delta.data() + static_cast<std::ptrdiff_t>(r) * out;
            for (int j = 0; j < out; ++j) gb[j] += d[j];
        }
        if (l == 0) break;

        // delta_prev = (delta * W^T), gated by the ReLU below.
        ws.transposed.resize(static_cast<std::size_t>(in) * out);
        for (int i = 0; i < in; ++i) {
            for (int j = 0; j < out; ++j) {
                ws.transposed[static_cast<std::size_t>(j) * in + i] =
                    w[static_cast<std::ptrdiff_t>(i) * out + j];
            }
        }
        ws.next_delta.assign(static_cast<std::size_t>(rows) * in, 0.0f);
        multiply_add(rows, in, out, ws.delta.data(), out, 1, ws.transposed.data(), in,
                     ws.next_delta.data(), in);
        for (std::size_t i = 0; i < ws.next_delta.size(); ++i) {
            ws.next_delta[i] = a[i] > 0.0f ? ws.next_delta[i] : 0.0f;
        }
        ws.delta.swap(ws.next_delta);
    }
}

float Adam::step(std::vector<float>& params, std::vector<float>& grad, float lr,
                 float max_norm) {
    constexpr float kBeta1 = 0.9f, kBeta2 = 0.999f, kEps = 1e-5f;
    double sq = 0.0;
    for (float g : grad) sq += double(g) * g;
    const float norm = float(std::sqrt(sq));
    const float scale = norm > max_norm ? max_norm / norm : 1.0f;

    ++t_;
    const float c1 = 1.0f / float(1.0 - std::pow(double(kBeta1), double(t_)));
    const float c2 = 1.0f / float(1.0 - std::pow(double(kBeta2), double(t_)));
    for (std::size_t i = 0; i < params.size(); ++i) {
        const float g = grad[i] * scale;
        m_[i] = kBeta1 * m_[i] + (1.0f - kBeta1) * g;
        v_[i] = kBeta2 * v_[i] + (1.0f - kBeta2) * g * g;
        params[i] -= lr * m_[i] * c1 / (std::sqrt(v_[i] * c2) + kEps);
    }
    return norm;
}

}  // namespace figgie::rl
