#pragma once
#include "dict_format.hpp"
#include "kenlm4_format.hpp"
#include "mapped_file.hpp"
#include <marisa.h>
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

namespace hp_ime {

struct ExactTokenEntry {
    std::string surface;
    int16_t     cost;
    uint16_t    left_pos_id;
    uint16_t    right_pos_id;
};

struct PredictiveEntry {
    std::string yomi;
    std::string surface;
    int32_t     score;
};

struct WordSegment {
    std::string yomi;
    std::string surface;
    int start_char;
    int char_length;
    uint16_t left_pos_id;
    uint16_t right_pos_id;
    int32_t cost;
};

struct alignas(32) BeamNode {
    uint32_t token_idx;      // WordToken index (UINT32_MAX = BOS or OOV)
    int32_t  prev_node_idx;  // Arena 内の親ノードインデックス
    int32_t  cum_cost;       // 累積合成コスト
    uint32_t w_hash[3];      // 直近3単語のFNV-1aハッシュ [w_{t-2}, w_{t-1}, w_t]
    uint16_t right_pos_id;   // 右文脈POS ID
    uint8_t  start_char;     // 開始文字インデックス
    uint8_t  end_char;       // 終了文字インデックス
    uint8_t  depth;          // BOSからの単語ステップ数
    uint8_t  pad[3];
};
static_assert(sizeof(BeamNode) == 32, "BeamNode must be 32 bytes for cache efficiency");

// スレッド毎（または呼び出し毎）にヒープ確保して再利用する探索ワークスペース。
// 旧来スタック上に確保されていた buckets[121][96] (約 363 KiB) と
// メンバ変数の arena_[8192] (256 KiB) をここへ分離することで、
// スタックオーバーフロー防止と Stage1Engine の完全な const / スレッド安全化を実現する。
struct Stage1Workspace {
    static constexpr size_t kMaxChars      = 120;
    static constexpr size_t kMaxArenaNodes = 8192;
    static constexpr size_t kBucketCap     = 96;

    alignas(64) BeamNode arena[kMaxArenaNodes];
    alignas(64) BeamNode buckets[kMaxChars + 1][kBucketCap];
    size_t arena_size = 0;
};

class Stage1Engine {
public:
    static inline bool isDigitChar(std::string_view s) noexcept {
        if (s.size() == 1 && s[0] >= '0' && s[0] <= '9') return true;
        if (s.size() == 3 && static_cast<unsigned char>(s[0]) == 0xEF &&
            static_cast<unsigned char>(s[1]) == 0xBC &&
            static_cast<unsigned char>(s[2]) >= 0x90 && static_cast<unsigned char>(s[2]) <= 0x99) {
            return true;
        }
        return false;
    }

    static inline bool isPureKatakana(std::string_view s) noexcept {
        if (s.empty()) return false;
        size_t i = 0;
        while (i < s.size()) {
            const unsigned char c0 = static_cast<unsigned char>(s[i]);
            if (c0 != 0xE3 || i + 2 >= s.size()) return false;
            const unsigned char c1 = static_cast<unsigned char>(s[i + 1]);
            const unsigned char c2 = static_cast<unsigned char>(s[i + 2]);
            const uint32_t cp = ((static_cast<uint32_t>(c0) & 0x0F) << 12) |
                                ((static_cast<uint32_t>(c1) & 0x3F) << 6) |
                                (static_cast<uint32_t>(c2) & 0x3F);
            if (!((cp >= 0x30A1 && cp <= 0x30F6) || cp == 0x30FB || cp == 0x30FC)) {
                return false;
            }
            i += 3;
        }
        return true;
    }

    static inline int32_t shortTokenPenalty(std::string_view surface, int char_len, int16_t tok_cost) noexcept {
        if (char_len < 2 || char_len > 4) return 0;
        if (isPureKatakana(surface)) {
            if (tok_cost >= 8500) return 4500;
            if (tok_cost >= 6500) return 2800;
            return 600;
        }
        if (tok_cost >= 8000) {
            return 2500;
        }
        return 0;
    }

    static constexpr size_t  kMaxChars          = Stage1Workspace::kMaxChars;
    static constexpr size_t  kMaxArenaNodes     = Stage1Workspace::kMaxArenaNodes;
    static constexpr size_t  kBucketCap         = Stage1Workspace::kBucketCap;
    static constexpr size_t  kPrePruneWidth     = 36;   // Stage 1a: POS粗削り幅
    static constexpr size_t  kBeamWidth         = 20;   // Stage 1b: 4-gram確定ビーム幅
    static constexpr size_t  kMaxTokensPerSlice = 24;   // 同一読みスライスあたり最大展開語数
    static constexpr int32_t kMarginCutoff      = 5500; // 相対マージン足切り閾値
    static constexpr int32_t kInfCost           = 1000000000;

    Stage1Engine() = default;
    ~Stage1Engine() = default;

    Stage1Engine(const Stage1Engine&) = delete;
    Stage1Engine& operator=(const Stage1Engine&) = delete;

    bool init(const std::filesystem::path& dict_path, const std::filesystem::path& kenlm_path) {
        resetState();
        if (!dict_file_.open(dict_path, true)) return false;
        if (!lm_file_.open(kenlm_path, true)) {
            dict_file_.close();
            return false;
        }
        if (!initFromMemory(dict_file_.data(), dict_file_.size(), lm_file_.data(), lm_file_.size())) {
            resetState();
            return false;
        }
        return true;
    }

    bool init(const char* dict_path_utf8, const char* kenlm_path_utf8) {
        resetState();
        if (!dict_path_utf8 || !*dict_path_utf8 || !kenlm_path_utf8 || !*kenlm_path_utf8) {
            return false;
        }
        if (!dict_file_.openUtf8(dict_path_utf8, true)) return false;
        if (!lm_file_.openUtf8(kenlm_path_utf8, true)) {
            dict_file_.close();
            return false;
        }
        if (!initFromMemory(dict_file_.data(), dict_file_.size(), lm_file_.data(), lm_file_.size())) {
            resetState();
            return false;
        }
        return true;
    }

    bool initFromMemory(const void* dict_data, size_t dict_size, const void* lm_data, size_t lm_size) {
        resetPointers();
        if (!dict_data || dict_size < sizeof(DictHeader)) return false;
        if (!lm_data || lm_size < sizeof(KenLM4Header) + sizeof(QuantCodebook)) return false;

        // 1. dict.bin のゼロコピーマッピング＋境界検証
        const char* d_ptr = static_cast<const char*>(dict_data);
        const auto* d_hdr = reinterpret_cast<const DictHeader*>(d_ptr);
        if (std::memcmp(d_hdr->magic, "MYIMEDIC", 8) != 0) return false;
        if (d_hdr->token_stride != sizeof(WordToken)) return false;

        auto inBounds = [](uint64_t off, uint64_t len, size_t total) noexcept -> bool {
            return off <= total && len <= static_cast<uint64_t>(total) - off;
        };

        if (!inBounds(d_hdr->marisa_offset, d_hdr->marisa_size, dict_size)) return false;
        const uint64_t offsets_off = align64(d_hdr->marisa_offset + d_hdr->marisa_size);
        if (!inBounds(d_hdr->token_table_offset,
                      static_cast<uint64_t>(d_hdr->token_count) * sizeof(WordToken),
                      dict_size)) {
            return false;
        }
        if (!inBounds(d_hdr->string_pool_offset, d_hdr->string_pool_size, dict_size)) return false;
        const uint64_t pos_bytes =
            static_cast<uint64_t>(d_hdr->pos_count) * static_cast<uint64_t>(d_hdr->pos_count) * sizeof(int16_t);
        if (!inBounds(d_hdr->pos_matrix_offset, pos_bytes, dict_size)) return false;

        try {
            trie_.map(d_ptr + d_hdr->marisa_offset, d_hdr->marisa_size);
        } catch (...) {
            resetPointers();
            return false;
        }

        const uint64_t token_offsets_bytes = (static_cast<uint64_t>(trie_.size()) + 1ULL) * sizeof(uint32_t);
        if (!inBounds(offsets_off, token_offsets_bytes, dict_size)) {
            resetPointers();
            return false;
        }

        // 2. kenlm.binary のゼロコピーマッピング＋境界検証
        const char* l_ptr = static_cast<const char*>(lm_data);
        const auto* l_hdr = reinterpret_cast<const KenLM4Header*>(l_ptr);
        if (std::memcmp(l_hdr->magic, "MYKENLM4", 8) != 0) {
            resetPointers();
            return false;
        }

        if (!inBounds(l_hdr->offsets[0], static_cast<uint64_t>(l_hdr->counts[0]) * sizeof(UnigramEntry), lm_size) ||
            !inBounds(l_hdr->offsets[1], static_cast<uint64_t>(l_hdr->counts[1]) * sizeof(BigramEntry), lm_size) ||
            !inBounds(l_hdr->offsets[2], static_cast<uint64_t>(l_hdr->counts[2]) * sizeof(TrigramEntry), lm_size) ||
            !inBounds(l_hdr->offsets[3], static_cast<uint64_t>(l_hdr->counts[3]) * sizeof(FourgramEntry), lm_size)) {
            resetPointers();
            return false;
        }

        dict_hdr_      = d_hdr;
        token_offsets_ = reinterpret_cast<const uint32_t*>(d_ptr + offsets_off);
        tokens_        = reinterpret_cast<const WordToken*>(d_ptr + d_hdr->token_table_offset);
        str_pool_      = d_ptr + d_hdr->string_pool_offset;
        pos_matrix_    = reinterpret_cast<const int16_t*>(d_ptr + d_hdr->pos_matrix_offset);
        pos_dim_       = d_hdr->pos_count;

        lm_hdr_   = l_hdr;
        codebook_ = reinterpret_cast<const QuantCodebook*>(l_ptr + sizeof(KenLM4Header));
        u_table_  = reinterpret_cast<const UnigramEntry*>(l_ptr + l_hdr->offsets[0]);
        b_table_  = reinterpret_cast<const BigramEntry*>(l_ptr + l_hdr->offsets[1]);
        t_table_  = reinterpret_cast<const TrigramEntry*>(l_ptr + l_hdr->offsets[2]);
        f_table_  = reinterpret_cast<const FourgramEntry*>(l_ptr + l_hdr->offsets[3]);

        bos_hash_ = hashWord("<s>");
        return true;
    }

    bool isInitialized() const noexcept {
        return dict_hdr_ != nullptr && lm_hdr_ != nullptr;
    }

    inline int32_t getPosCost(uint16_t rid, uint16_t lid) const noexcept {
        if (rid >= pos_dim_ || lid >= pos_dim_) return 3000;
        return pos_matrix_[static_cast<size_t>(rid) * pos_dim_ + lid];
    }

    // ハイブリッド 4-gram 評価（ヒット次数判定 ＋ バックオフ階層ペナルティ算出）
    inline HybridLMScore evaluateHybrid4Gram(
        uint32_t w1, uint32_t w2, uint32_t w3, uint32_t w4, uint8_t depth
    ) const noexcept {
        // 1. 4-gram 検索 (文頭から3語以上進んでいる場合のみ)
        if (depth >= 3) {
            const uint64_t hi = (static_cast<uint64_t>(w1) << 32) | w2;
            const uint64_t lo = (static_cast<uint64_t>(w3) << 32) | w4;
            const auto* end4 = f_table_ + lm_hdr_->counts[3];
            const auto it4 = std::lower_bound(f_table_, end4, std::pair<uint64_t, uint64_t>{hi, lo},
                [](const FourgramEntry& e, const std::pair<uint64_t, uint64_t>& k) {
                    return (e.key_hi != k.first) ? (e.key_hi < k.first) : (e.key_lo < k.second);
                });
            if (it4 != end4 && it4->key_hi == hi && it4->key_lo == lo) {
                const float lp = codebook_->prob_table[3][it4->prob_q8];
                const int32_t adj = static_cast<int32_t>(-380.0f * lp) - 450;
                return {lp, 4, adj};
            }
        }

        // 2. 3-gram 検索 (文頭から2語以上進んでいる場合のみ)
        if (depth >= 2) {
            const uint64_t hi = (static_cast<uint64_t>(w2) << 32) | w3;
            const auto* end3 = t_table_ + lm_hdr_->counts[2];
            const auto it3 = std::lower_bound(t_table_, end3, std::pair<uint64_t, uint32_t>{hi, w4},
                [](const TrigramEntry& e, const std::pair<uint64_t, uint32_t>& k) {
                    return (e.key_hi != k.first) ? (e.key_hi < k.first) : (e.w3 < k.second);
                });
            if (it3 != end3 && it3->key_hi == hi && it3->w3 == w4) {
                const float lp = codebook_->prob_table[2][it3->prob_q8];
                const int32_t adj = static_cast<int32_t>(-340.0f * lp) - 200;
                return {lp, 3, adj};
            }
        }

        // 3. 2-gram 検索
        {
            const uint64_t key2 = (static_cast<uint64_t>(w3) << 32) | w4;
            const auto* end2 = b_table_ + lm_hdr_->counts[1];
            const auto it2 = std::lower_bound(b_table_, end2, key2,
                [](const BigramEntry& e, uint64_t k) { return e.key < k; });
            if (it2 != end2 && it2->key == key2) {
                const float lp = codebook_->prob_table[1][it2->prob_q8];
                const int32_t bo_pen = (depth >= 2) ? 120 : 0;
                const int32_t adj = static_cast<int32_t>(-300.0f * lp) + bo_pen;
                return {lp, 2, adj};
            }
        }

        // 4. 1-gram 検索 (文脈断絶バックオフペナルティ加算)
        {
            const auto* end1 = u_table_ + lm_hdr_->counts[0];
            const auto it1 = std::lower_bound(u_table_, end1, w4,
                [](const UnigramEntry& e, uint32_t k) { return e.w1 < k; });
            if (it1 != end1 && it1->w1 == w4) {
                const float lp = codebook_->prob_table[0][it1->prob_q8];
                const int32_t bo_pen = (depth >= 2) ? 450 : 200;
                const int32_t adj = static_cast<int32_t>(-250.0f * lp) + bo_pen;
                return {lp, 1, adj};
            }
        }

        // 5. UNK (コーパス未観測遷移)
        const int32_t unk_pen = (depth >= 2) ? 850 : 400;
        return {-6.5f, 0, unk_pen};
    }

    // Top-N 変換候補を返す（完全 const・スレッド安全・巨大スタック不使用）
    void decodeTopN(
        Stage1Workspace& ws,
        std::string_view yomi,
        size_t top_n,
        std::vector<std::string>& out_candidates,
        std::vector<int32_t>* out_costs = nullptr,
        const std::vector<int>* forced_boundaries = nullptr,
        std::vector<std::vector<WordSegment>>* out_segments = nullptr
    ) const {
        if (out_segments) out_segments->clear();
        if (out_costs) out_costs->clear();
        out_candidates.clear();
        if (yomi.empty() || !isInitialized()) return;

        // 1. UTF-8文字境界の抽出
        size_t char_offsets[kMaxChars + 1];
        int n_chars = 0;
        for (size_t i = 0; i < yomi.size() && n_chars < static_cast<int>(kMaxChars);) {
            char_offsets[n_chars++] = i;
            const unsigned char c = static_cast<unsigned char>(yomi[i]);
            const size_t step = ((c & 0x80) == 0) ? 1
                              : ((c & 0xE0) == 0xC0) ? 2
                              : ((c & 0xF0) == 0xE0) ? 3 : 4;
            i += std::min(step, yomi.size() - i);
        }
        char_offsets[n_chars] = yomi.size();
        if (n_chars == 0) return;

        // 2. Arena と各文字位置の仮説リングバッファ初期化（ヒープ確保済み ws を利用）
        ws.arena_size = 0;
        uint16_t active_start[kMaxChars + 1] = {0};
        uint16_t active_count[kMaxChars + 1] = {0};
        uint16_t bucket_sz[kMaxChars + 1]    = {0};

        // BOS ノード配置
        ws.arena[ws.arena_size++] = BeamNode{
            UINT32_MAX, -1, 0, {bos_hash_, bos_hash_, bos_hash_}, 0, 0, 0, 0, {0, 0, 0}
        };
        active_start[0] = 0;
        active_count[0] = 1;

        marisa::Agent agent;

        // 3. Time-Synchronous Beam Search ループ
        for (int pos = 0; pos < n_chars; ++pos) {
            if (pos > 0 && bucket_sz[pos] > 0) {
                finalizePositionBeam(ws, ws.buckets[pos], bucket_sz[pos], pos, active_start[pos], active_count[pos]);
            }

            const uint16_t b_start = active_start[pos];
            const uint16_t b_cnt   = active_count[pos];
            if (b_cnt == 0) continue;

            const char* prefix_ptr = yomi.data() + char_offsets[pos];
            const size_t prefix_len = yomi.size() - char_offsets[pos];

            // --- [A. 任意桁数字の動的注入 (POS: 2044)] ---
            int dig_end = pos;
            while (dig_end < n_chars) {
                const std::string_view ch_view(
                    yomi.data() + char_offsets[dig_end],
                    char_offsets[dig_end + 1] - char_offsets[dig_end]);
                if (!isDigitChar(ch_view)) break;
                ++dig_end;
            }
            if (dig_end > pos) {
                const int end_char = dig_end;
                bool cross = false;
                if (forced_boundaries) {
                    for (int fb : *forced_boundaries) {
                        if (pos < fb && end_char > fb) { cross = true; break; }
                    }
                }
                if (!cross) {
                    int32_t best_c = kInfCost;
                    int32_t best_p = -1;
                    for (uint16_t bi = 0; bi < b_cnt; ++bi) {
                        const int32_t p_idx = static_cast<int32_t>(b_start + bi);
                        const int32_t c = ws.arena[p_idx].cum_cost +
                                          getPosCost(ws.arena[p_idx].right_pos_id, 2044) +
                                          (3500 + (end_char - pos) * 200);
                        if (c < best_c) { best_c = c; best_p = p_idx; }
                    }
                    if (best_p >= 0) {
                        uint16_t& sz = bucket_sz[end_char];
                        if (sz < kBucketCap) {
                            ws.buckets[end_char][sz++] = BeamNode{
                                UINT32_MAX, best_p, best_c, {0, 0, 0},
                                2044, static_cast<uint8_t>(pos), static_cast<uint8_t>(end_char),
                                static_cast<uint8_t>(ws.arena[best_p].depth < 254 ? ws.arena[best_p].depth + 1 : 254),
                                {0, 0, 0}
                            };
                        }
                    }
                }
            }

            agent.set_query(prefix_ptr, prefix_len);
            bool matched_any = (dig_end > pos);
            while (trie_.common_prefix_search(agent)) {
                const size_t match_bytes = agent.key().length();
                int end_char = pos + 1;
                while (end_char <= n_chars && char_offsets[end_char] < char_offsets[pos] + match_bytes) {
                    ++end_char;
                }
                if (end_char > n_chars || char_offsets[end_char] != char_offsets[pos] + match_bytes) continue;
                if (forced_boundaries) {
                    bool cross = false;
                    for (int fb : *forced_boundaries) {
                        if (pos < fb && end_char > fb) { cross = true; break; }
                    }
                    if (cross) continue;
                }
                matched_any = true;

                const size_t kid = agent.key().id();
                const uint32_t t_start = token_offsets_[kid];
                const uint32_t t_total = token_offsets_[kid + 1] - t_start;
                const uint32_t t_limit = std::min<uint32_t>(t_total, static_cast<uint32_t>(kMaxTokensPerSlice));

                for (uint32_t ti = 0; ti < t_limit; ++ti) {
                    const uint32_t tok_idx = t_start + ti;
                    const WordToken& tok = tokens_[tok_idx];
                    const int char_len = end_char - pos;
                    const std::string_view surf(str_pool_ + tok.string_offset);
                    const int32_t tok_eff_cost = static_cast<int32_t>(tok.cost) +
                                                 shortTokenPenalty(surf, char_len, tok.cost);

                    int32_t best_c1 = kInfCost, best_c2 = kInfCost;
                    int32_t best_p1 = -1,       best_p2 = -1;

                    for (uint16_t bi = 0; bi < b_cnt; ++bi) {
                        const int32_t p_idx = static_cast<int32_t>(b_start + bi);
                        const BeamNode& prev = ws.arena[p_idx];
                        const int32_t c = prev.cum_cost + getPosCost(prev.right_pos_id, tok.left_pos_id) + tok_eff_cost;
                        if (c < best_c1) {
                            best_c2 = best_c1; best_p2 = best_p1;
                            best_c1 = c;       best_p1 = p_idx;
                        } else if (c < best_c2) {
                            best_c2 = c;       best_p2 = p_idx;
                        }
                    }

                    auto push_candidate = [&](int32_t p_idx, int32_t base_cost) {
                        if (p_idx < 0) return;
                        const uint8_t next_depth = static_cast<uint8_t>(
                            ws.arena[p_idx].depth < 254 ? ws.arena[p_idx].depth + 1 : 254);
                        uint16_t& sz = bucket_sz[end_char];
                        if (sz < kBucketCap) {
                            ws.buckets[end_char][sz++] = BeamNode{
                                tok_idx, p_idx, base_cost, {0, 0, 0},
                                tok.right_pos_id, static_cast<uint8_t>(pos), static_cast<uint8_t>(end_char),
                                next_depth, {0, 0, 0}
                            };
                        } else {
                            uint16_t worst_i = 0;
                            for (uint16_t k = 1; k < kBucketCap; ++k) {
                                if (ws.buckets[end_char][k].cum_cost > ws.buckets[end_char][worst_i].cum_cost) {
                                    worst_i = k;
                                }
                            }
                            if (base_cost < ws.buckets[end_char][worst_i].cum_cost) {
                                ws.buckets[end_char][worst_i] = BeamNode{
                                    tok_idx, p_idx, base_cost, {0, 0, 0},
                                    tok.right_pos_id, static_cast<uint8_t>(pos), static_cast<uint8_t>(end_char),
                                    next_depth, {0, 0, 0}
                                };
                            }
                        }
                    };

                    push_candidate(best_p1, best_c1);
                    if (ti < 3 && best_p2 >= 0 && best_c2 < best_c1 + 1200) {
                        push_candidate(best_p2, best_c2);
                    }
                }
            }

            // OOV フォールバック (未知文字でも探索が途切れない保証)
            if (!matched_any && bucket_sz[pos + 1] == 0) {
                const int32_t p_idx = static_cast<int32_t>(b_start);
                const uint8_t next_depth = static_cast<uint8_t>(
                    ws.arena[p_idx].depth < 254 ? ws.arena[p_idx].depth + 1 : 254);
                bucket_sz[pos + 1] = 1;
                ws.buckets[pos + 1][0] = BeamNode{
                    UINT32_MAX, p_idx, ws.arena[p_idx].cum_cost + 18000, {0, 0, 0},
                    0, static_cast<uint8_t>(pos), static_cast<uint8_t>(pos + 1),
                    next_depth, {0, 0, 0}
                };
            }
        }

        // 最終文字位置 (n_chars) のビーム確定
        if (bucket_sz[n_chars] > 0) {
            finalizePositionBeam(ws, ws.buckets[n_chars], bucket_sz[n_chars], n_chars,
                                 active_start[n_chars], active_count[n_chars]);
        }

        // 4. EOS 連接評価 ＆ Top-N 文字列パス復元 (重複表記排除つき)
        const uint16_t f_start = active_start[n_chars];
        const uint16_t f_cnt   = active_count[n_chars];
        if (f_cnt == 0) return;

        struct ScoredPath {
            int32_t total_cost;
            int32_t node_idx;
        };
        ScoredPath finals[kBeamWidth];
        for (uint16_t i = 0; i < f_cnt; ++i) {
            const int32_t idx = static_cast<int32_t>(f_start + i);
            const int32_t eos_cost = getPosCost(ws.arena[idx].right_pos_id, 0);
            finals[i] = {ws.arena[idx].cum_cost + eos_cost, idx};
        }
        std::sort(finals, finals + f_cnt, [](const ScoredPath& a, const ScoredPath& b) {
            return a.total_cost < b.total_cost;
        });

        std::unordered_set<std::string> seen_candidates;
        seen_candidates.reserve(top_n * 2);
        std::string_view piece_buf[kMaxChars];
        for (uint16_t i = 0; i < f_cnt && out_candidates.size() < top_n; ++i) {
            int p_len = 0;
            int32_t cur = finals[i].node_idx;
            while (cur > 0 && p_len < static_cast<int>(kMaxChars)) {
                const BeamNode& n = ws.arena[cur];
                if (n.token_idx == UINT32_MAX) {
                    piece_buf[p_len++] = yomi.substr(
                        char_offsets[n.start_char],
                        char_offsets[n.end_char] - char_offsets[n.start_char]);
                } else {
                    piece_buf[p_len++] = std::string_view(str_pool_ + tokens_[n.token_idx].string_offset);
                }
                cur = n.prev_node_idx;
            }
            std::string candidate;
            candidate.reserve(yomi.size() * 2);
            for (int k = p_len - 1; k >= 0; --k) {
                candidate.append(piece_buf[k]);
            }
            if (seen_candidates.insert(candidate).second) {
                out_candidates.push_back(std::move(candidate));
                if (out_costs) out_costs->push_back(finals[i].total_cost);
                if (out_segments) {
                    std::vector<WordSegment> segs;
                    int32_t c_node = finals[i].node_idx;
                    while (c_node > 0) {
                        const BeamNode& bn = ws.arena[c_node];
                        WordSegment seg;
                        seg.start_char  = bn.start_char;
                        seg.char_length = bn.end_char - bn.start_char;
                        seg.yomi = std::string(yomi.substr(
                            char_offsets[bn.start_char],
                            char_offsets[bn.end_char] - char_offsets[bn.start_char]));
                        if (bn.token_idx == UINT32_MAX) {
                            seg.surface      = seg.yomi;
                            seg.left_pos_id  = bn.right_pos_id;
                            seg.right_pos_id = bn.right_pos_id;
                            seg.cost         = 3500;
                        } else {
                            const WordToken& tok = tokens_[bn.token_idx];
                            seg.surface      = std::string(str_pool_ + tok.string_offset);
                            seg.left_pos_id  = tok.left_pos_id;
                            seg.right_pos_id = tok.right_pos_id;
                            seg.cost         = tok.cost;
                        }
                        segs.push_back(std::move(seg));
                        c_node = bn.prev_node_idx;
                    }
                    std::reverse(segs.begin(), segs.end());
                    out_segments->push_back(std::move(segs));
                }
            }
        }
    }

    // 後方互換オーバーロード（ヒープ上に一時ワークスペースを確保して実行）
    void decodeTopN(
        std::string_view yomi,
        size_t top_n,
        std::vector<std::string>& out_candidates,
        std::vector<int32_t>* out_costs = nullptr,
        const std::vector<int>* forced_boundaries = nullptr,
        std::vector<std::vector<WordSegment>>* out_segments = nullptr
    ) const {
        auto ws = std::make_unique<Stage1Workspace>();
        decodeTopN(*ws, yomi, top_n, out_candidates, out_costs, forced_boundaries, out_segments);
    }

    inline void decodeTopNSegments(
        Stage1Workspace& ws,
        std::string_view yomi,
        size_t top_n,
        std::vector<std::vector<WordSegment>>& out_segments_list,
        const std::vector<int>* forced_boundaries = nullptr
    ) const {
        std::vector<std::string> dummy_cands;
        decodeTopN(ws, yomi, top_n, dummy_cands, nullptr, forced_boundaries, &out_segments_list);
    }

    inline void decodeTopN(
        Stage1Workspace& ws,
        std::string_view yomi,
        size_t top_n,
        std::vector<std::string>& out_candidates,
        std::vector<int32_t>& out_costs
    ) const {
        decodeTopN(ws, yomi, top_n, out_candidates, &out_costs);
    }

    // MARISA-Trie 完全一致の全該当エントリを単体コスト昇順・重複排除して返す（単漢字・単語大放出用）
    void exactLookupTokens(
        std::string_view yomi,
        size_t max_tokens,
        std::vector<ExactTokenEntry>& out_entries
    ) const {
        out_entries.clear();
        if (yomi.empty() || !isInitialized() || max_tokens == 0) return;

        marisa::Agent agent;
        agent.set_query(yomi.data(), yomi.size());
        if (!trie_.lookup(agent)) return;

        const size_t kid = agent.key().id();
        const uint32_t t_start = token_offsets_[kid];
        const uint32_t t_end   = token_offsets_[kid + 1];
        if (t_end <= t_start) return;

        std::vector<ExactTokenEntry> raw;
        raw.reserve(t_end - t_start);
        for (uint32_t ti = t_start; ti < t_end; ++ti) {
            const WordToken& tok = tokens_[ti];
            const char* surf = str_pool_ + tok.string_offset;
            if (!surf || !*surf) continue;
            raw.push_back(ExactTokenEntry{
                std::string(surf),
                tok.cost,
                tok.left_pos_id,
                tok.right_pos_id
            });
        }

        std::stable_sort(raw.begin(), raw.end(), [](const ExactTokenEntry& a, const ExactTokenEntry& b) {
            return a.cost < b.cost;
        });

        std::unordered_set<std::string> seen;
        seen.reserve(std::min(max_tokens, raw.size()) * 2);
        for (auto& e : raw) {
            if (seen.insert(e.surface).second) {
                out_entries.push_back(std::move(e));
                if (out_entries.size() >= max_tokens) break;
            }
        }
    }

    // 複数プレフィックスに対する MARISA-Trie 前方一致予測検索（未確定子音からのリアルタイム予測用）
    void predictiveSearch(
        const std::vector<std::string>& prefixes,
        size_t max_results,
        std::vector<PredictiveEntry>& out_entries
    ) const {
        out_entries.clear();
        if (prefixes.empty() || !isInitialized() || max_results == 0) return;

        std::vector<PredictiveEntry> collected;
        collected.reserve(max_results * 4);

        const size_t budget_per_prefix = std::max<size_t>(400, 3000 / prefixes.size());
        std::vector<ExactTokenEntry> exact_buf;
        marisa::Agent agent;

        for (const std::string& prefix : prefixes) {
            if (prefix.empty()) continue;

            // 1. プレフィックス完全一致を優先収集
            exactLookupTokens(prefix, 8, exact_buf);
            for (const auto& e : exact_buf) {
                const int32_t pen = isPureKatakana(e.surface) && e.cost >= 8000 ? 4500 : 0;
                collected.push_back(PredictiveEntry{prefix, e.surface, static_cast<int32_t>(e.cost) + pen});
            }

            // 2. 前方一致探索
            agent.set_query(prefix.data(), prefix.size());
            size_t scanned_keys = 0;
            while (scanned_keys < budget_per_prefix && trie_.predictive_search(agent)) {
                ++scanned_keys;
                const std::string_view key_sv(agent.key().ptr(), agent.key().length());
                if (key_sv.size() > prefix.size() + 18) continue;

                const size_t kid = agent.key().id();
                const uint32_t t_start = token_offsets_[kid];
                const uint32_t t_end   = token_offsets_[kid + 1];
                const uint32_t t_limit = std::min<uint32_t>(t_end - t_start, 3u);
                const int32_t len_pen  = static_cast<int32_t>(key_sv.size() - prefix.size()) * 220;

                for (uint32_t ti = 0; ti < t_limit; ++ti) {
                    const WordToken& tok = tokens_[t_start + ti];
                    const std::string_view surf(str_pool_ + tok.string_offset);
                    if (surf.empty()) continue;
                    const int32_t kata_pen = (isPureKatakana(surf) && tok.cost >= 8000) ? 4500 : 0;
                    const int32_t score = static_cast<int32_t>(tok.cost) + len_pen + kata_pen;
                    collected.push_back(PredictiveEntry{std::string(key_sv), std::string(surf), score});
                }
            }
        }

        std::stable_sort(collected.begin(), collected.end(),
                         [](const PredictiveEntry& a, const PredictiveEntry& b) {
                             return a.score < b.score;
                         });

        std::unordered_set<std::string> seen;
        seen.reserve(max_results * 2);
        for (auto& item : collected) {
            if (seen.insert(item.surface).second) {
                out_entries.push_back(std::move(item));
                if (out_entries.size() >= max_results) break;
            }
        }
    }

private:
    inline void finalizePositionBeam(
        Stage1Workspace& ws,
        BeamNode* buf,
        uint16_t sz,
        int /*pos*/,
        uint16_t& out_start,
        uint16_t& out_cnt
    ) const noexcept {
        const uint16_t pre_k = std::min<uint16_t>(sz, static_cast<uint16_t>(kPrePruneWidth));
        if (sz > pre_k) {
            std::nth_element(buf, buf + pre_k, buf + sz,
                [](const BeamNode& a, const BeamNode& b) { return a.cum_cost < b.cum_cost; });
        }

        int32_t best_step_cost = kInfCost;
        for (uint16_t i = 0; i < pre_k; ++i) {
            BeamNode& node = buf[i];
            const BeamNode& prev = ws.arena[node.prev_node_idx];

            uint32_t w4 = 1;
            if (node.token_idx != UINT32_MAX) {
                const std::string_view sv(str_pool_ + tokens_[node.token_idx].string_offset);
                w4 = hashWord(sv);
            }

            node.w_hash[0] = prev.w_hash[1];
            node.w_hash[1] = prev.w_hash[2];
            node.w_hash[2] = w4;

            const HybridLMScore lm = evaluateHybrid4Gram(
                prev.w_hash[0], prev.w_hash[1], prev.w_hash[2], w4, node.depth);
            node.cum_cost += lm.cost_adjustment;

            if (node.token_idx != UINT32_MAX && lm.matched_order == 0) {
                const int char_len = static_cast<int>(node.end_char) - static_cast<int>(node.start_char);
                if (char_len >= 2 && char_len <= 4) {
                    const WordToken& tok = tokens_[node.token_idx];
                    const std::string_view surf(str_pool_ + tok.string_offset);
                    if (isPureKatakana(surf) || tok.cost >= 7000) {
                        node.cum_cost += 2000;
                    }
                }
            }

            if (node.cum_cost < best_step_cost) {
                best_step_cost = node.cum_cost;
            }
        }

        std::sort(buf, buf + pre_k, [](const BeamNode& a, const BeamNode& b) {
            return a.cum_cost < b.cum_cost;
        });

        out_start = static_cast<uint16_t>(ws.arena_size);
        out_cnt   = 0;
        for (uint16_t i = 0; i < pre_k && out_cnt < kBeamWidth; ++i) {
            if (i > 0 && (buf[i].cum_cost - best_step_cost) > kMarginCutoff) {
                break;
            }
            if (ws.arena_size < kMaxArenaNodes) {
                ws.arena[ws.arena_size++] = buf[i];
                ++out_cnt;
            }
        }
    }

    void resetPointers() noexcept {
        trie_.clear();
        dict_hdr_      = nullptr;
        token_offsets_ = nullptr;
        tokens_        = nullptr;
        str_pool_      = nullptr;
        pos_matrix_    = nullptr;
        pos_dim_       = 0;
        lm_hdr_        = nullptr;
        codebook_      = nullptr;
        u_table_       = nullptr;
        b_table_       = nullptr;
        t_table_       = nullptr;
        f_table_       = nullptr;
        bos_hash_      = 0;
    }

    void resetState() noexcept {
        resetPointers();
        dict_file_.close();
        lm_file_.close();
    }

    MappedFile dict_file_;
    MappedFile lm_file_;

    const DictHeader*     dict_hdr_      = nullptr;
    marisa::Trie          trie_;
    const uint32_t*       token_offsets_ = nullptr;
    const WordToken*      tokens_        = nullptr;
    const char*           str_pool_      = nullptr;
    const int16_t*        pos_matrix_    = nullptr;
    uint32_t              pos_dim_       = 0;

    const KenLM4Header*   lm_hdr_        = nullptr;
    const QuantCodebook*  codebook_      = nullptr;
    const UnigramEntry*   u_table_       = nullptr;
    const BigramEntry*    b_table_       = nullptr;
    const TrigramEntry*   t_table_       = nullptr;
    const FourgramEntry*  f_table_       = nullptr;
    uint32_t              bos_hash_      = 0;
};

} // namespace hp_ime
