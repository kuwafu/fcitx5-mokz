#include "test_framework.hpp"

#include "mokz/engine_runtime.hpp"
#include "mokz/nlp/engine_workspace.hpp"
#include "mokz/nlp/viterbi.hpp"
#include "mokz/platform/storage_paths.hpp"
#include "mokz/session/mokz_session.hpp"
#include <atomic>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <marisa.h>
#include <string>
#include <thread>
#include <vector>

namespace {

// 外部 71.5 MB モデルが無い CI / サンドボックス環境でも
// Stage1Engine + RerankerEngine + ViterbiEngine のフルパイプラインを検証するための最小合成データ生成
bool buildSyntheticModels(const std::filesystem::path& dir) {
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);

    // 1. dict.bin (実 MARISA-trie + WordToken + StringPool + POS Matrix)
    struct Entry {
        std::string yomi;
        std::string surface;
        uint16_t lid;
        uint16_t rid;
        int16_t cost;
    };
    const std::vector<Entry> entries = {
        {"きょう", "今日", 1, 1, 100},
        {"は", "は", 2, 2, 50},
        {"いい", "良い", 3, 3, 120},
        {"てんき", "天気", 1, 1, 110},
        {"です", "です", 4, 4, 60},
        {"にほんご", "日本語", 1, 1, 80},
        {"てすと", "テスト", 1, 1, 90},
    };

    marisa::Keyset keyset;
    for (const auto& e : entries) {
        keyset.push_back(e.yomi.c_str(), e.yomi.size());
    }
    marisa::Trie trie;
    trie.build(keyset);

    const auto tmpMarisa = dir / "_tmp.marisa";
    trie.save(tmpMarisa.string().c_str());
    std::vector<char> marisaBytes;
    {
        std::ifstream ifs(tmpMarisa, std::ios::binary | std::ios::ate);
        if (!ifs) return false;
        const auto sz = ifs.tellg();
        ifs.seekg(0);
        marisaBytes.resize(static_cast<size_t>(sz));
        ifs.read(marisaBytes.data(), sz);
    }
    std::filesystem::remove(tmpMarisa, ec);

    // MARISA key id 順にトークン配列と文字列プールを構築
    std::vector<std::vector<Entry>> byKeyId(trie.size());
    for (const auto& e : entries) {
        marisa::Agent agent;
        agent.set_query(e.yomi.c_str(), e.yomi.size());
        if (!trie.lookup(agent)) return false;
        byKeyId[agent.key().id()].push_back(e);
    }

    std::vector<uint32_t> tokenOffsets;
    std::vector<hp_ime::WordToken> tokens;
    std::vector<char> stringPool;
    tokenOffsets.reserve(trie.size() + 1);
    for (size_t kid = 0; kid < trie.size(); ++kid) {
        tokenOffsets.push_back(static_cast<uint32_t>(tokens.size()));
        for (const auto& e : byKeyId[kid]) {
            hp_ime::WordToken tok{};
            tok.string_offset = static_cast<uint32_t>(stringPool.size());
            tok.left_pos_id   = e.lid;
            tok.right_pos_id  = e.rid;
            tok.cost          = e.cost;
            tok.flags         = 0;
            tokens.push_back(tok);
            stringPool.insert(stringPool.end(), e.surface.begin(), e.surface.end());
            stringPool.push_back('\0');
        }
    }
    tokenOffsets.push_back(static_cast<uint32_t>(tokens.size()));

    constexpr uint32_t kPosCount = 8;
    std::vector<int16_t> posMatrix(kPosCount * kPosCount, 100);

    hp_ime::DictHeader dhdr{};
    std::memcpy(dhdr.magic, "MYIMEDIC", 8);
    dhdr.version            = 1;
    dhdr.marisa_size        = static_cast<uint32_t>(marisaBytes.size());
    dhdr.marisa_offset      = 64;
    const uint64_t tokOffPos = hp_ime::align64(dhdr.marisa_offset + dhdr.marisa_size);
    const uint64_t tokOffLen = tokenOffsets.size() * sizeof(uint32_t);
    dhdr.token_table_offset = hp_ime::align64(tokOffPos + tokOffLen);
    dhdr.token_count        = static_cast<uint32_t>(tokens.size());
    dhdr.token_stride       = sizeof(hp_ime::WordToken);
    dhdr.string_pool_offset = hp_ime::align64(dhdr.token_table_offset + tokens.size() * sizeof(hp_ime::WordToken));
    dhdr.string_pool_size   = static_cast<uint32_t>(stringPool.size());
    dhdr.pos_count          = kPosCount;
    dhdr.pos_matrix_offset  = hp_ime::align64(dhdr.string_pool_offset + dhdr.string_pool_size);
    const uint64_t dictSize = hp_ime::align64(dhdr.pos_matrix_offset + posMatrix.size() * sizeof(int16_t));

    std::vector<char> dictBuf(static_cast<size_t>(dictSize), 0);
    std::memcpy(dictBuf.data(), &dhdr, sizeof(dhdr));
    std::memcpy(dictBuf.data() + dhdr.marisa_offset, marisaBytes.data(), marisaBytes.size());
    std::memcpy(dictBuf.data() + tokOffPos, tokenOffsets.data(), tokOffLen);
    std::memcpy(dictBuf.data() + dhdr.token_table_offset, tokens.data(), tokens.size() * sizeof(hp_ime::WordToken));
    std::memcpy(dictBuf.data() + dhdr.string_pool_offset, stringPool.data(), stringPool.size());
    std::memcpy(dictBuf.data() + dhdr.pos_matrix_offset, posMatrix.data(), posMatrix.size() * sizeof(int16_t));

    {
        std::ofstream ofs(dir / "dict.bin", std::ios::binary | std::ios::trunc);
        ofs.write(dictBuf.data(), static_cast<std::streamsize>(dictBuf.size()));
        if (!ofs) return false;
    }

    // 2. kenlm.binary
    hp_ime::KenLM4Header lhdr{};
    std::memcpy(lhdr.magic, "MYKENLM4", 8);
    lhdr.version   = 1;
    lhdr.max_order = 4;
    const uint64_t tablesStart = sizeof(hp_ime::KenLM4Header) + sizeof(hp_ime::QuantCodebook);
    for (int i = 0; i < 4; ++i) {
        lhdr.counts[i]  = 0;
        lhdr.offsets[i] = tablesStart;
    }
    hp_ime::QuantCodebook cb{};
    {
        std::ofstream ofs(dir / "kenlm.binary", std::ios::binary | std::ios::trunc);
        ofs.write(reinterpret_cast<const char*>(&lhdr), sizeof(lhdr));
        ofs.write(reinterpret_cast<const char*>(&cb), sizeof(cb));
        if (!ofs) return false;
    }

    // 3. reranker.bin
    constexpr uint32_t kVocab = 16;
    auto align64Sz = [](size_t v) { return (v + 63) & ~size_t(63); };

    hp_ime::RerankerHeader rhdr{};
    std::memcpy(rhdr.magic, "MYGRULM1", 8);
    rhdr.version         = 1;
    rhdr.vocab_size      = kVocab;
    rhdr.embed_dim       = 64;
    rhdr.hidden_dim      = 128;
    rhdr.num_layers      = 2;
    rhdr.char_map_count  = 1;
    rhdr.char_map_offset = 64;
    rhdr.weights_offset  = 128;

    size_t off = rhdr.weights_offset;
    auto advance = [&](size_t len) { off = align64Sz(off + len); };
    advance(kVocab * 64);
    advance(kVocab * sizeof(float));
    advance(384 * 64);
    advance(384 * sizeof(float));
    advance(384 * sizeof(float));
    advance(384 * 128);
    advance(384 * sizeof(float));
    advance(384 * sizeof(float));
    advance(384 * 128);
    advance(384 * sizeof(float));
    advance(384 * sizeof(float));
    advance(384 * 128);
    advance(384 * sizeof(float));
    advance(384 * sizeof(float));
    advance(64 * 128);
    advance(64 * sizeof(float));
    advance(64 * sizeof(float));
    advance(kVocab * sizeof(float));

    std::vector<char> rerankBuf(off, 0);
    std::memcpy(rerankBuf.data(), &rhdr, sizeof(rhdr));
    hp_ime::CharMapEntry cme{0x4ECA /* 今 */, 4, 0};
    std::memcpy(rerankBuf.data() + rhdr.char_map_offset, &cme, sizeof(cme));

    {
        std::ofstream ofs(dir / "reranker.bin", std::ios::binary | std::ios::trunc);
        ofs.write(rerankBuf.data(), static_cast<std::streamsize>(rerankBuf.size()));
        if (!ofs) return false;
    }

    return true;
}

void runMultithreadStress(const std::filesystem::path& dataDir, const std::vector<std::string>& queries) {
    mokz::EngineRuntime runtime;
    EXPECT_TRUE(runtime.initEnginesOnly(dataDir));
    EXPECT_TRUE(runtime.enginesReady());

    std::vector<std::string> baseline;
    {
        mokz::EngineWorkspace ws;
        for (const auto& q : queries) {
            auto segs = mokz::ViterbiEngine::convertToSegments(runtime, ws, q);
            EXPECT_FALSE(segs.empty());
            std::string joined;
            for (const auto& s : segs) joined += s.word;
            baseline.push_back(std::move(joined));
        }
    }

    std::atomic<int> mismatches{0};
    constexpr int kNumThreads = 16;
    constexpr int kIterations = 30;
    std::vector<std::thread> workers;
    workers.reserve(kNumThreads);

    for (int t = 0; t < kNumThreads; ++t) {
        workers.emplace_back([&, t]() {
            mokz::EngineWorkspace ws;
            for (int it = 0; it < kIterations; ++it) {
                const size_t qIdx = static_cast<size_t>((t + it) % queries.size());
                auto segs = mokz::ViterbiEngine::convertToSegments(runtime, ws, queries[qIdx]);
                std::string joined;
                for (const auto& s : segs) joined += s.word;
                if (joined != baseline[qIdx]) {
                    mismatches.fetch_add(1, std::memory_order_relaxed);
                }
            }
        });
    }

    for (auto& w : workers) w.join();
    EXPECT_EQ(mismatches.load(), 0);
}

} // namespace

MOKZ_TEST(MultithreadedSyntheticEngineEndToEnd) {
    const auto synthDir = std::filesystem::temp_directory_path() / "mokz_test_synth_models";
    std::error_code ec;
    std::filesystem::remove_all(synthDir, ec);

    EXPECT_TRUE(buildSyntheticModels(synthDir));

    const std::vector<std::string> queries = {
        "きょうはいいてんきです",
        "にほんごてすと",
        "きょうはにほんごです",
        "てすとはいいてんきです"
    };
    runMultithreadStress(synthDir, queries);

    // 合成モデル上で実際の連文節変換・文節伸縮・確定まで検証
    mokz::EngineRuntime runtime;
    EXPECT_TRUE(runtime.init(synthDir, synthDir / "user"));
    mokz::MokzSession session(runtime);
    for (char c : std::string("kyouhaiitenkidesu")) {
        session.handleKeyEvent(mokz::KeyEvent{mokz::KeyCode::PrintableAscii, mokz::KeyMod_None, c});
    }
    auto out = session.handleKeyEvent(mokz::KeyEvent{mokz::KeyCode::Space, mokz::KeyMod_None, 0});
    EXPECT_TRUE(out.consumed);
    EXPECT_EQ(out.mode, mokz::ImeMode::CONVERT_STAGE2);
    EXPECT_FALSE(out.preeditSegments.empty());

    std::string joined;
    for (const auto& seg : out.preeditSegments) joined += seg.text;
    EXPECT_EQ(joined, std::string("今日は良い天気です"));

    // Shift+Right で文節伸縮
    out = session.handleKeyEvent(mokz::KeyEvent{mokz::KeyCode::Right, mokz::KeyMod_Shift, 0});
    EXPECT_TRUE(out.consumed);

    // Enter で確定
    out = session.handleKeyEvent(mokz::KeyEvent{mokz::KeyCode::Enter, mokz::KeyMod_None, 0});
    EXPECT_TRUE(out.consumed);
    EXPECT_FALSE(out.committedText.empty());
    EXPECT_FALSE(out.hasComposition);

    std::filesystem::remove_all(synthDir, ec);
}

MOKZ_TEST(MultithreadedRealModelsIfAvailable) {
    const auto dataDir = mokz::platform::defaultSystemDataDir();
    std::error_code ec;
    if (!std::filesystem::exists(dataDir / "dict.bin", ec) ||
        !std::filesystem::exists(dataDir / "kenlm.binary", ec) ||
        !std::filesystem::exists(dataDir / "reranker.bin", ec)) {
        return;
    }

    const std::vector<std::string> queries = {
        "きょうはいいてんきですね",
        "わたしのなまえはもくずです",
        "にほんごにゅうりょくのてすとをおこないます",
        "こんぴゅーたーのせいのうをひかくする"
    };
    runMultithreadStress(dataDir, queries);
}

MOKZ_TEST_MAIN()
