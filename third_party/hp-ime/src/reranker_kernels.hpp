#pragma once

#include <cstdint>

namespace hp_ime::detail {

void gru_step_scalar(
    const int8_t* w_ih, const float* s_ih, const float* b_ih,
    const int8_t* w_hh, const float* s_hh, const float* b_hh,
    const float* x_in, int in_dim, const float* h_prev, float* h_out
);

void proj_score_scalar(
    const int8_t* w_proj, const float* s_proj, const float* b_proj,
    const float* h_in, float* p_out
);

#if defined(__x86_64__) || defined(_M_X64)
void gru_step_avx2(
    const int8_t* w_ih, const float* s_ih, const float* b_ih,
    const int8_t* w_hh, const float* s_hh, const float* b_hh,
    const float* x_in, int in_dim, const float* h_prev, float* h_out
);

void proj_score_avx2(
    const int8_t* w_proj, const float* s_proj, const float* b_proj,
    const float* h_in, float* p_out
);

void gru_step_avx512(
    const int8_t* w_ih, const float* s_ih, const float* b_ih,
    const int8_t* w_hh, const float* s_hh, const float* b_hh,
    const float* x_in, int in_dim, const float* h_prev, float* h_out
);
#endif

} // namespace hp_ime::detail
