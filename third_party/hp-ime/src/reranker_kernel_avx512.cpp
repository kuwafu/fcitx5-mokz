#include "reranker_kernels.hpp"
#include <cstddef>

#if defined(__x86_64__) || defined(_M_X64)
#include <immintrin.h>

namespace hp_ime::detail {

namespace {

inline __m256 avx512_tanh256(__m256 x) noexcept {
    const __m256 vmin = _mm256_set1_ps(-4.97f);
    const __m256 vmax = _mm256_set1_ps(4.97f);
    x = _mm256_max_ps(vmin, _mm256_min_ps(vmax, x));
    const __m256 x2 = _mm256_mul_ps(x, x);

    __m256 num = _mm256_fmadd_ps(x2, _mm256_set1_ps(1.0f), _mm256_set1_ps(378.0f));
    num = _mm256_fmadd_ps(x2, num, _mm256_set1_ps(17325.0f));
    num = _mm256_fmadd_ps(x2, num, _mm256_set1_ps(135135.0f));
    num = _mm256_mul_ps(x, num);

    __m256 den = _mm256_fmadd_ps(x2, _mm256_set1_ps(28.0f), _mm256_set1_ps(3150.0f));
    den = _mm256_fmadd_ps(x2, den, _mm256_set1_ps(62370.0f));
    den = _mm256_fmadd_ps(x2, den, _mm256_set1_ps(135135.0f));

    return _mm256_div_ps(num, den);
}

inline __m256 avx512_sigmoid256(__m256 x) noexcept {
    const __m256 half = _mm256_set1_ps(0.5f);
    return _mm256_fmadd_ps(half, avx512_tanh256(_mm256_mul_ps(half, x)), half);
}

} // namespace

void gru_step_avx512(
    const int8_t* w_ih, const float* s_ih, const float* b_ih,
    const int8_t* w_hh, const float* s_hh, const float* b_hh,
    const float* x_in, int in_dim, const float* h_prev, float* h_out
) {
    alignas(64) float g_ih[384];
    alignas(64) float g_hh[384];

    for (int r = 0; r < 384; ++r) {
        const int8_t* row_ih = w_ih + static_cast<size_t>(r) * static_cast<size_t>(in_dim);
        __m512 acc = _mm512_setzero_ps();
        for (int c = 0; c < in_dim; c += 16) {
            const __m128i qi = _mm_loadu_si128(reinterpret_cast<const __m128i*>(row_ih + c));
            const __m512 wf  = _mm512_cvtepi32_ps(_mm512_cvtepi8_epi32(qi));
            acc = _mm512_fmadd_ps(wf, _mm512_loadu_ps(x_in + c), acc);
        }
        g_ih[r] = _mm512_reduce_add_ps(acc) * s_ih[r] + b_ih[r];

        const int8_t* row_hh = w_hh + static_cast<size_t>(r) * 128;
        __m512 hacc = _mm512_setzero_ps();
        for (int c = 0; c < 128; c += 16) {
            const __m128i qi = _mm_loadu_si128(reinterpret_cast<const __m128i*>(row_hh + c));
            const __m512 wf  = _mm512_cvtepi32_ps(_mm512_cvtepi8_epi32(qi));
            hacc = _mm512_fmadd_ps(wf, _mm512_loadu_ps(h_prev + c), hacc);
        }
        g_hh[r] = _mm512_reduce_add_ps(hacc) * s_hh[r] + b_hh[r];
    }

    const __m256 one = _mm256_set1_ps(1.0f);
    for (int i = 0; i < 128; i += 8) {
        const __m256 ih_r   = _mm256_load_ps(g_ih + i);
        const __m256 hh_r   = _mm256_load_ps(g_hh + i);
        const __m256 r_gate = avx512_sigmoid256(_mm256_add_ps(ih_r, hh_r));

        const __m256 ih_z   = _mm256_load_ps(g_ih + 128 + i);
        const __m256 hh_z   = _mm256_load_ps(g_hh + 128 + i);
        const __m256 z_gate = avx512_sigmoid256(_mm256_add_ps(ih_z, hh_z));

        const __m256 ih_n   = _mm256_load_ps(g_ih + 256 + i);
        const __m256 hh_n   = _mm256_load_ps(g_hh + 256 + i);
        const __m256 n_gate = avx512_tanh256(_mm256_fmadd_ps(r_gate, hh_n, ih_n));

        const __m256 hp  = _mm256_loadu_ps(h_prev + i);
        const __m256 out = _mm256_fmadd_ps(_mm256_sub_ps(one, z_gate), n_gate, _mm256_mul_ps(z_gate, hp));
        _mm256_storeu_ps(h_out + i, out);
    }
}

} // namespace hp_ime::detail
#endif
