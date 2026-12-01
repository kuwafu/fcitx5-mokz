#include "reranker_kernels.hpp"
#include <algorithm>
#include <cstddef>

namespace hp_ime::detail {

namespace {

inline float fast_tanh_scalar(float x) noexcept {
    x = std::clamp(x, -4.97f, 4.97f);
    const float x2  = x * x;
    const float num = x * (135135.0f + x2 * (17325.0f + x2 * (378.0f + x2)));
    const float den = 135135.0f + x2 * (62370.0f + x2 * (3150.0f + 28.0f * x2));
    return num / den;
}

inline float fast_sigmoid_scalar(float x) noexcept {
    return 0.5f + 0.5f * fast_tanh_scalar(0.5f * x);
}

} // namespace

void gru_step_scalar(
    const int8_t* w_ih, const float* s_ih, const float* b_ih,
    const int8_t* w_hh, const float* s_hh, const float* b_hh,
    const float* x_in, int in_dim, const float* h_prev, float* h_out
) {
    alignas(64) float g_ih[384];
    alignas(64) float g_hh[384];

    for (int r = 0; r < 384; ++r) {
        const int8_t* row_ih = w_ih + static_cast<size_t>(r) * static_cast<size_t>(in_dim);
        float acc_ih = 0.0f;
        for (int c = 0; c < in_dim; ++c) {
            acc_ih += static_cast<float>(row_ih[c]) * x_in[c];
        }
        g_ih[r] = acc_ih * s_ih[r] + b_ih[r];

        const int8_t* row_hh = w_hh + static_cast<size_t>(r) * 128;
        float acc_hh = 0.0f;
        for (int c = 0; c < 128; ++c) {
            acc_hh += static_cast<float>(row_hh[c]) * h_prev[c];
        }
        g_hh[r] = acc_hh * s_hh[r] + b_hh[r];
    }

    for (int i = 0; i < 128; ++i) {
        const float r_gate = fast_sigmoid_scalar(g_ih[i] + g_hh[i]);
        const float z_gate = fast_sigmoid_scalar(g_ih[128 + i] + g_hh[128 + i]);
        const float n_gate = fast_tanh_scalar(g_ih[256 + i] + r_gate * g_hh[256 + i]);
        h_out[i] = (1.0f - z_gate) * n_gate + z_gate * h_prev[i];
    }
}

void proj_score_scalar(
    const int8_t* w_proj, const float* s_proj, const float* b_proj,
    const float* h_in, float* p_out
) {
    for (int r = 0; r < 64; ++r) {
        const int8_t* row = w_proj + static_cast<size_t>(r) * 128;
        float acc = 0.0f;
        for (int c = 0; c < 128; ++c) {
            acc += static_cast<float>(row[c]) * h_in[c];
        }
        p_out[r] = fast_tanh_scalar(acc * s_proj[r] + b_proj[r]);
    }
}

} // namespace hp_ime::detail
