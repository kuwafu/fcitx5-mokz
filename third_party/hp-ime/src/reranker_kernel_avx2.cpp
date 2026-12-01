#include "reranker_kernels.hpp"
#include <cstddef>

#if defined(__x86_64__) || defined(_M_X64)
#include <immintrin.h>

namespace hp_ime::detail {

namespace {

inline __m256 avx2_tanh(__m256 x) noexcept {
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

inline __m256 avx2_sigmoid(__m256 x) noexcept {
    const __m256 half = _mm256_set1_ps(0.5f);
    return _mm256_fmadd_ps(half, avx2_tanh(_mm256_mul_ps(half, x)), half);
}

inline float hsum256_ps(__m256 v) noexcept {
    __m128 lo = _mm256_castps256_ps128(v);
    const __m128 hi = _mm256_extractf128_ps(v, 1);
    lo = _mm_add_ps(lo, hi);
    __m128 shuf = _mm_movehdup_ps(lo);
    __m128 sums = _mm_add_ps(lo, shuf);
    shuf = _mm_movehl_ps(shuf, sums);
    sums = _mm_add_ss(sums, shuf);
    return _mm_cvtss_f32(sums);
}

} // namespace

void gru_step_avx2(
    const int8_t* w_ih, const float* s_ih, const float* b_ih,
    const int8_t* w_hh, const float* s_hh, const float* b_hh,
    const float* x_in, int in_dim, const float* h_prev, float* h_out
) {
    alignas(64) float g_ih[384];
    alignas(64) float g_hh[384];

    for (int r = 0; r < 384; ++r) {
        const int8_t* row_ih = w_ih + static_cast<size_t>(r) * static_cast<size_t>(in_dim);
        __m256 acc0 = _mm256_setzero_ps();
        __m256 acc1 = _mm256_setzero_ps();
        for (int c = 0; c < in_dim; c += 16) {
            const __m128i qi  = _mm_loadu_si128(reinterpret_cast<const __m128i*>(row_ih + c));
            const __m256i wi0 = _mm256_cvtepi8_epi32(qi);
            const __m256i wi1 = _mm256_cvtepi8_epi32(_mm_srli_si128(qi, 8));
            acc0 = _mm256_fmadd_ps(_mm256_cvtepi32_ps(wi0), _mm256_loadu_ps(x_in + c), acc0);
            acc1 = _mm256_fmadd_ps(_mm256_cvtepi32_ps(wi1), _mm256_loadu_ps(x_in + c + 8), acc1);
        }
        g_ih[r] = hsum256_ps(_mm256_add_ps(acc0, acc1)) * s_ih[r] + b_ih[r];

        const int8_t* row_hh = w_hh + static_cast<size_t>(r) * 128;
        __m256 hacc0 = _mm256_setzero_ps();
        __m256 hacc1 = _mm256_setzero_ps();
        for (int c = 0; c < 128; c += 16) {
            const __m128i qi  = _mm_loadu_si128(reinterpret_cast<const __m128i*>(row_hh + c));
            const __m256i wi0 = _mm256_cvtepi8_epi32(qi);
            const __m256i wi1 = _mm256_cvtepi8_epi32(_mm_srli_si128(qi, 8));
            hacc0 = _mm256_fmadd_ps(_mm256_cvtepi32_ps(wi0), _mm256_loadu_ps(h_prev + c), hacc0);
            hacc1 = _mm256_fmadd_ps(_mm256_cvtepi32_ps(wi1), _mm256_loadu_ps(h_prev + c + 8), hacc1);
        }
        g_hh[r] = hsum256_ps(_mm256_add_ps(hacc0, hacc1)) * s_hh[r] + b_hh[r];
    }

    const __m256 one = _mm256_set1_ps(1.0f);
    for (int i = 0; i < 128; i += 8) {
        const __m256 ih_r   = _mm256_load_ps(g_ih + i);
        const __m256 hh_r   = _mm256_load_ps(g_hh + i);
        const __m256 r_gate = avx2_sigmoid(_mm256_add_ps(ih_r, hh_r));

        const __m256 ih_z   = _mm256_load_ps(g_ih + 128 + i);
        const __m256 hh_z   = _mm256_load_ps(g_hh + 128 + i);
        const __m256 z_gate = avx2_sigmoid(_mm256_add_ps(ih_z, hh_z));

        const __m256 ih_n   = _mm256_load_ps(g_ih + 256 + i);
        const __m256 hh_n   = _mm256_load_ps(g_hh + 256 + i);
        const __m256 n_gate = avx2_tanh(_mm256_fmadd_ps(r_gate, hh_n, ih_n));

        const __m256 hp  = _mm256_loadu_ps(h_prev + i);
        const __m256 out = _mm256_fmadd_ps(_mm256_sub_ps(one, z_gate), n_gate, _mm256_mul_ps(z_gate, hp));
        _mm256_storeu_ps(h_out + i, out);
    }
}

void proj_score_avx2(
    const int8_t* w_proj, const float* s_proj, const float* b_proj,
    const float* h_in, float* p_out
) {
    alignas(64) float tmp[64];
    for (int r = 0; r < 64; ++r) {
        const int8_t* row = w_proj + static_cast<size_t>(r) * 128;
        __m256 acc0 = _mm256_setzero_ps();
        __m256 acc1 = _mm256_setzero_ps();
        for (int c = 0; c < 128; c += 16) {
            const __m128i qi  = _mm_loadu_si128(reinterpret_cast<const __m128i*>(row + c));
            const __m256i wi0 = _mm256_cvtepi8_epi32(qi);
            const __m256i wi1 = _mm256_cvtepi8_epi32(_mm_srli_si128(qi, 8));
            acc0 = _mm256_fmadd_ps(_mm256_cvtepi32_ps(wi0), _mm256_loadu_ps(h_in + c), acc0);
            acc1 = _mm256_fmadd_ps(_mm256_cvtepi32_ps(wi1), _mm256_loadu_ps(h_in + c + 8), acc1);
        }
        tmp[r] = hsum256_ps(_mm256_add_ps(acc0, acc1)) * s_proj[r] + b_proj[r];
    }
    for (int i = 0; i < 64; i += 8) {
        _mm256_storeu_ps(p_out + i, avx2_tanh(_mm256_load_ps(tmp + i)));
    }
}

} // namespace hp_ime::detail
#endif
