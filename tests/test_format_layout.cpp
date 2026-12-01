#include "test_framework.hpp"

#include "mokz/platform/mapped_file.hpp"
#include "mokz/storage/decay_history.hpp"
#include <dict_format.hpp>
#include <kenlm4_format.hpp>
#include <reranker_engine.hpp>
#include <reranker_format.hpp>
#include <stage1_engine.hpp>
#include <cstddef>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>

// 内部カーネルの数値一致検証用
#include "../third_party/hp-ime/src/reranker_kernels.hpp"

#if defined(__x86_64__) || defined(_M_X64)
#if defined(_MSC_VER)
#include <intrin.h>
#else
#include <cpuid.h>
#endif
#endif

namespace {

bool cpuHasAvx2Fma() {
#if defined(__x86_64__) || defined(_M_X64)
    auto cpuid = [](int info[4], int leaf, int subleaf) {
#if defined(_MSC_VER)
        __cpuidex(info, leaf, subleaf);
#else
        unsigned int eax = 0, ebx = 0, ecx = 0, edx = 0;
        __cpuid_count(static_cast<unsigned int>(leaf), static_cast<unsigned int>(subleaf),
                      eax, ebx, ecx, edx);
        info[0] = static_cast<int>(eax);
        info[1] = static_cast<int>(ebx);
        info[2] = static_cast<int>(ecx);
        info[3] = static_cast<int>(edx);
#endif
    };
    int info[4] = {};
    cpuid(info, 0, 0);
    if (info[0] < 7) return false;
    cpuid(info, 1, 0);
    if (((info[2] & (1 << 12)) == 0) || ((info[2] & (1 << 27)) == 0) || ((info[2] & (1 << 28)) == 0)) return false;
    uint64_t xcr0 = 0;
#if defined(_MSC_VER)
    xcr0 = _xgetbv(0);
#else
    uint32_t eax = 0, edx = 0;
    __asm__ volatile("xgetbv" : "=a"(eax), "=d"(edx) : "c"(0));
    xcr0 = (static_cast<uint64_t>(edx) << 32) | eax;
#endif
    if ((xcr0 & 0x06ULL) != 0x06ULL) return false;
    cpuid(info, 7, 0);
    return (info[1] & (1 << 5)) != 0;
#else
    return false;
#endif
}

bool cpuHasAvx512() {
#if defined(__x86_64__) || defined(_M_X64)
    if (!cpuHasAvx2Fma()) return false;
    auto cpuid = [](int info[4], int leaf, int subleaf) {
#if defined(_MSC_VER)
        __cpuidex(info, leaf, subleaf);
#else
        unsigned int eax = 0, ebx = 0, ecx = 0, edx = 0;
        __cpuid_count(static_cast<unsigned int>(leaf), static_cast<unsigned int>(subleaf),
                      eax, ebx, ecx, edx);
        info[0] = static_cast<int>(eax);
        info[1] = static_cast<int>(ebx);
        info[2] = static_cast<int>(ecx);
        info[3] = static_cast<int>(edx);
#endif
    };
    uint64_t xcr0 = 0;
#if defined(_MSC_VER)
    xcr0 = _xgetbv(0);
#else
    uint32_t eax = 0, edx = 0;
    __asm__ volatile("xgetbv" : "=a"(eax), "=d"(edx) : "c"(0));
    xcr0 = (static_cast<uint64_t>(edx) << 32) | eax;
#endif
    if ((xcr0 & 0xE6ULL) != 0xE6ULL) return false;
    int info[4] = {};
    cpuid(info, 7, 0);
    return ((info[1] & (1 << 16)) != 0) && ((info[1] & (1 << 30)) != 0);
#else
    return false;
#endif
}

} // namespace

MOKZ_TEST(BinaryFormatLayouts) {
    EXPECT_EQ(sizeof(hp_ime::DictHeader), size_t{64});
    EXPECT_EQ(offsetof(hp_ime::DictHeader, marisa_offset), size_t{16});
    EXPECT_EQ(offsetof(hp_ime::DictHeader, pos_matrix_offset), size_t{56});
    EXPECT_EQ(sizeof(hp_ime::WordToken), size_t{12});

    EXPECT_EQ(sizeof(hp_ime::KenLM4Header), size_t{64});
    EXPECT_EQ(offsetof(hp_ime::KenLM4Header, offsets), size_t{32});
    EXPECT_EQ(sizeof(hp_ime::QuantCodebook), size_t{7168});
    EXPECT_EQ(offsetof(hp_ime::QuantCodebook, bo_table), size_t{4096});
    EXPECT_EQ(sizeof(hp_ime::UnigramEntry), size_t{8});
    EXPECT_EQ(sizeof(hp_ime::BigramEntry), size_t{12});
    EXPECT_EQ(sizeof(hp_ime::TrigramEntry), size_t{16});
    EXPECT_EQ(sizeof(hp_ime::FourgramEntry), size_t{24});

    EXPECT_EQ(sizeof(hp_ime::RerankerHeader), size_t{64});
    EXPECT_EQ(sizeof(hp_ime::CharMapEntry), size_t{8});
    EXPECT_EQ(sizeof(hp_ime::BeamNode), size_t{32});
    EXPECT_EQ(sizeof(mokz::HistoryRecord), size_t{262});
}

MOKZ_TEST(MappedFileLifecycle) {
    mokz::platform::MappedFile mf;
    EXPECT_FALSE(mf.isOpen());
    EXPECT_FALSE(mf.open("/nonexistent/path/mokz_missing_file.bin"));

    const auto tmpFile = std::filesystem::temp_directory_path() / "mokz_test_mapped.bin";
    {
        std::ofstream ofs(tmpFile, std::ios::binary | std::ios::trunc);
        const char payload[] = "MOKZ_MAPPED_FILE_TEST_12345";
        ofs.write(payload, sizeof(payload) - 1);
    }

    EXPECT_TRUE(mf.open(tmpFile, true));
    EXPECT_TRUE(mf.isOpen());
    EXPECT_EQ(mf.size(), size_t{27});
    EXPECT_EQ(std::memcmp(mf.data(), "MOKZ_MAPPED_FILE_TEST_12345", 27), 0);

    mokz::platform::MappedFile moved(std::move(mf));
    EXPECT_FALSE(mf.isOpen());
    EXPECT_TRUE(moved.isOpen());
    EXPECT_EQ(moved.size(), size_t{27});
    moved.close();
    EXPECT_FALSE(moved.isOpen());

    std::error_code ec;
    std::filesystem::remove(tmpFile, ec);
}

MOKZ_TEST(SimdKernelNumericalEquivalence) {
    std::vector<int8_t> w_ih(384 * 64);
    std::vector<int8_t> w_hh(384 * 128);
    std::vector<int8_t> w_proj(64 * 128);
    std::vector<float> s_ih(384), b_ih(384), s_hh(384), b_hh(384);
    std::vector<float> s_proj(64), b_proj(64);
    std::vector<float> x_in(64), h_prev(128);

    for (size_t i = 0; i < w_ih.size(); ++i)   w_ih[i]   = static_cast<int8_t>((static_cast<int>(i * 37) % 127) - 63);
    for (size_t i = 0; i < w_hh.size(); ++i)   w_hh[i]   = static_cast<int8_t>((static_cast<int>(i * 19) % 127) - 63);
    for (size_t i = 0; i < w_proj.size(); ++i) w_proj[i] = static_cast<int8_t>((static_cast<int>(i * 23) % 127) - 63);
    for (size_t i = 0; i < 384; ++i) {
        s_ih[i] = 0.002f + 0.0001f * static_cast<float>(i % 13);
        b_ih[i] = -0.1f + 0.01f * static_cast<float>(i % 21);
        s_hh[i] = 0.0015f + 0.0001f * static_cast<float>(i % 11);
        b_hh[i] = 0.05f - 0.01f * static_cast<float>(i % 17);
    }
    for (size_t i = 0; i < 64; ++i) {
        s_proj[i] = 0.003f;
        b_proj[i] = 0.02f * static_cast<float>(i % 7);
        x_in[i]   = -0.5f + 0.015f * static_cast<float>(i);
    }
    for (size_t i = 0; i < 128; ++i) {
        h_prev[i] = -0.4f + 0.006f * static_cast<float>(i);
    }

    alignas(64) float h_scalar[128] = {};
    alignas(64) float p_scalar[64]  = {};
    hp_ime::detail::gru_step_scalar(
        w_ih.data(), s_ih.data(), b_ih.data(),
        w_hh.data(), s_hh.data(), b_hh.data(),
        x_in.data(), 64, h_prev.data(), h_scalar);
    hp_ime::detail::proj_score_scalar(
        w_proj.data(), s_proj.data(), b_proj.data(), h_scalar, p_scalar);

#if defined(__x86_64__) || defined(_M_X64)
    if (cpuHasAvx2Fma()) {
        alignas(64) float h_avx2[128] = {};
        alignas(64) float p_avx2[64]  = {};
        hp_ime::detail::gru_step_avx2(
            w_ih.data(), s_ih.data(), b_ih.data(),
            w_hh.data(), s_hh.data(), b_hh.data(),
            x_in.data(), 64, h_prev.data(), h_avx2);
        hp_ime::detail::proj_score_avx2(
            w_proj.data(), s_proj.data(), b_proj.data(), h_avx2, p_avx2);
        for (int i = 0; i < 128; ++i) EXPECT_NEAR(h_scalar[i], h_avx2[i], 1e-4f);
        for (int i = 0; i < 64; ++i)  EXPECT_NEAR(p_scalar[i], p_avx2[i], 1e-4f);
    }
    if (cpuHasAvx512()) {
        alignas(64) float h_avx512[128] = {};
        hp_ime::detail::gru_step_avx512(
            w_ih.data(), s_ih.data(), b_ih.data(),
            w_hh.data(), s_hh.data(), b_hh.data(),
            x_in.data(), 64, h_prev.data(), h_avx512);
        for (int i = 0; i < 128; ++i) EXPECT_NEAR(h_scalar[i], h_avx512[i], 1e-4f);
    }
#endif
}

MOKZ_TEST_MAIN()
