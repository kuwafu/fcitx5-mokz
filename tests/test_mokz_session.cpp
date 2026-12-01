#include "test_framework.hpp"

#include "mokz/engine_runtime.hpp"
#include "mokz/platform/storage_paths.hpp"
#include "mokz/session/mokz_session.hpp"
#include <filesystem>
#include <string>

namespace {

mokz::KeyEvent asciiKey(char c, uint8_t mods = mokz::KeyMod_None) {
    return mokz::KeyEvent{mokz::KeyCode::PrintableAscii, mods, c};
}

mokz::KeyEvent specialKey(mokz::KeyCode code, uint8_t mods = mokz::KeyMod_None) {
    return mokz::KeyEvent{code, mods, 0};
}

std::string joinPreedit(const mokz::SessionOutput& out) {
    std::string s;
    for (const auto& seg : out.preeditSegments) s += seg.text;
    return s;
}

} // namespace

MOKZ_TEST(SessionInputtingAndFnAndTabFlow) {
    const auto tmpDir = std::filesystem::temp_directory_path() / "mokz_test_session_nodict";
    std::error_code ec;
    std::filesystem::remove_all(tmpDir, ec);

    mokz::EngineRuntime runtime;
    runtime.initHistoryOnly(tmpDir);
    runtime.history().recordCommit("にほんご", "日本語");

    mokz::MokzSession session(runtime);

    // 1. ローマ字入力 -> ひらがな化 + サジェスト候補表示
    mokz::SessionOutput out;
    for (char c : std::string("nihongo")) {
        out = session.handleKeyEvent(asciiKey(c));
        EXPECT_TRUE(out.consumed);
    }
    EXPECT_TRUE(out.hasComposition);
    EXPECT_EQ(joinPreedit(out), std::string("にほんご"));
    EXPECT_TRUE(out.candidates.visible);
    EXPECT_FALSE(out.candidates.items.empty());
    EXPECT_EQ(out.candidates.items[0], std::string("日本語"));

    // 2. Tab -> CONVERT_STAGE1 -> Enter で確定
    out = session.handleKeyEvent(specialKey(mokz::KeyCode::Tab));
    EXPECT_TRUE(out.consumed);
    EXPECT_EQ(out.mode, mokz::ImeMode::CONVERT_STAGE1);
    EXPECT_EQ(joinPreedit(out), std::string("日本語"));

    out = session.handleKeyEvent(specialKey(mokz::KeyCode::Enter));
    EXPECT_TRUE(out.consumed);
    EXPECT_EQ(out.committedText, std::string("日本語"));
    EXPECT_FALSE(out.hasComposition);

    // 3. F7 (カタカナ) -> F6 (ひらがな) -> Enter 確定
    for (char c : std::string("tesuto")) {
        out = session.handleKeyEvent(asciiKey(c));
    }
    out = session.handleKeyEvent(specialKey(mokz::KeyCode::F7));
    EXPECT_TRUE(out.consumed);
    EXPECT_EQ(out.mode, mokz::ImeMode::CONVERT_STAGE2);
    EXPECT_EQ(joinPreedit(out), std::string("テスト"));
    EXPECT_FALSE(out.candidates.visible);

    out = session.handleKeyEvent(specialKey(mokz::KeyCode::F6));
    EXPECT_TRUE(out.consumed);
    EXPECT_EQ(joinPreedit(out), std::string("てすと"));

    out = session.handleKeyEvent(specialKey(mokz::KeyCode::Enter));
    EXPECT_EQ(out.committedText, std::string("てすと"));

    // 4. Shift + 大文字リテラル入力 + Escape キャンセル
    out = session.handleKeyEvent(asciiKey('A', mokz::KeyMod_Shift));
    EXPECT_TRUE(out.consumed);
    EXPECT_EQ(joinPreedit(out), std::string("A"));

    out = session.handleKeyEvent(specialKey(mokz::KeyCode::Escape));
    EXPECT_TRUE(out.consumed);
    EXPECT_FALSE(out.hasComposition);

    // 5. 空状態での Escape / BackSpace は非消費 (ホストアプリへ通過)
    out = session.handleKeyEvent(specialKey(mokz::KeyCode::Escape));
    EXPECT_FALSE(out.consumed);
    out = session.handleKeyEvent(specialKey(mokz::KeyCode::BackSpace));
    EXPECT_FALSE(out.consumed);

    // 6. Deactivate 時の自動確定
    for (char c : std::string("ai")) session.handleKeyEvent(asciiKey(c));
    out = session.commitOnDeactivate();
    EXPECT_EQ(out.committedText, std::string("あい"));
    EXPECT_FALSE(out.hasComposition);

    std::filesystem::remove_all(tmpDir, ec);
}

MOKZ_TEST(SessionWithRealDictionaryIfAvailable) {
    const auto dataDir = mokz::platform::defaultSystemDataDir();
    std::error_code ec;
    if (!std::filesystem::exists(dataDir / "dict.bin", ec) ||
        !std::filesystem::exists(dataDir / "kenlm.binary", ec) ||
        !std::filesystem::exists(dataDir / "reranker.bin", ec)) {
        return; // モデル未配置環境ではスキップ
    }

    const auto tmpDir = std::filesystem::temp_directory_path() / "mokz_test_session_dict";
    std::filesystem::remove_all(tmpDir, ec);

    mokz::EngineRuntime runtime;
    EXPECT_TRUE(runtime.init(dataDir, tmpDir));

    mokz::MokzSession session(runtime);
    mokz::SessionOutput out;
    for (char c : std::string("kyouhaiitenkidesu")) {
        out = session.handleKeyEvent(asciiKey(c));
        EXPECT_TRUE(out.consumed);
    }

    // Space -> 連文節変換 (CONVERT_STAGE2)
    out = session.handleKeyEvent(specialKey(mokz::KeyCode::Space));
    EXPECT_TRUE(out.consumed);
    EXPECT_EQ(out.mode, mokz::ImeMode::CONVERT_STAGE2);
    EXPECT_FALSE(out.preeditSegments.empty());
    EXPECT_TRUE(out.candidates.visible);

    // Shift + Right で文節伸縮してもクラッシュせず有効な preedit が返る
    out = session.handleKeyEvent(specialKey(mokz::KeyCode::Right, mokz::KeyMod_Shift));
    EXPECT_TRUE(out.consumed);
    EXPECT_FALSE(joinPreedit(out).empty());

    // Enter で確定
    out = session.handleKeyEvent(specialKey(mokz::KeyCode::Enter));
    EXPECT_TRUE(out.consumed);
    EXPECT_FALSE(out.committedText.empty());
    EXPECT_FALSE(out.hasComposition);

    std::filesystem::remove_all(tmpDir, ec);
}

MOKZ_TEST(WouldConsumeMatchesHandleKeyEventAndExternalWorkspace) {
    const auto tmpDir = std::filesystem::temp_directory_path() / "mokz_test_would_consume";
    std::error_code ec;
    std::filesystem::remove_all(tmpDir, ec);

    mokz::EngineRuntime runtime;
    runtime.initHistoryOnly(tmpDir);
    runtime.history().recordCommit("にほんご", "日本語");

    const std::vector<mokz::KeyEvent> probeKeys = {
        specialKey(mokz::KeyCode::Unknown),
        asciiKey('a'),
        asciiKey('A', mokz::KeyMod_Shift),
        asciiKey('1'),
        asciiKey('9'),
        asciiKey('d', mokz::KeyMod_Ctrl),
        asciiKey('a', mokz::KeyMod_Ctrl),
        asciiKey('a', mokz::KeyMod_Alt),
        specialKey(mokz::KeyCode::Space),
        specialKey(mokz::KeyCode::Enter),
        specialKey(mokz::KeyCode::Tab),
        specialKey(mokz::KeyCode::Tab, mokz::KeyMod_Shift),
        specialKey(mokz::KeyCode::Escape),
        specialKey(mokz::KeyCode::BackSpace),
        specialKey(mokz::KeyCode::BackSpace, mokz::KeyMod_Shift),
        specialKey(mokz::KeyCode::Delete),
        specialKey(mokz::KeyCode::Left),
        specialKey(mokz::KeyCode::Right),
        specialKey(mokz::KeyCode::Left, mokz::KeyMod_Shift),
        specialKey(mokz::KeyCode::Right, mokz::KeyMod_Shift),
        specialKey(mokz::KeyCode::Up),
        specialKey(mokz::KeyCode::Down),
        specialKey(mokz::KeyCode::PageUp),
        specialKey(mokz::KeyCode::PageDown),
        specialKey(mokz::KeyCode::F6),
        specialKey(mokz::KeyCode::F7),
    };

    auto verifyState = [&](const std::vector<mokz::KeyEvent>& setup) {
        mokz::EngineWorkspace sharedWs;
        for (const auto& probe : probeKeys) {
            mokz::MokzSession s(runtime, sharedWs);
            for (const auto& ev : setup) (void)s.handleKeyEvent(ev);
            const auto beforeSnap = s.snapshot(false);
            const bool predicted  = s.wouldConsume(probe);
            // wouldConsume は状態を一切変更しない
            const auto afterCheck = s.snapshot(false);
            EXPECT_EQ(beforeSnap.mode, afterCheck.mode);
            EXPECT_EQ(beforeSnap.hasComposition, afterCheck.hasComposition);
            EXPECT_EQ(joinPreedit(beforeSnap), joinPreedit(afterCheck));

            const auto actual = s.handleKeyEvent(probe);
            EXPECT_EQ(predicted, actual.consumed);
        }
    };

    // 1. 空の INPUTTING
    verifyState({});
    // 2. 候補ありの INPUTTING ("にほんご")
    verifyState({asciiKey('n'), asciiKey('i'), asciiKey('h'), asciiKey('o'),
                 asciiKey('n'), asciiKey('g'), asciiKey('o')});
    // 3. CONVERT_STAGE1 (Tab)
    verifyState({asciiKey('n'), asciiKey('i'), asciiKey('h'), asciiKey('o'),
                 asciiKey('n'), asciiKey('g'), asciiKey('o'), specialKey(mokz::KeyCode::Tab)});
    // 4. CONVERT_STAGE2 (F7)
    verifyState({asciiKey('t'), asciiKey('e'), asciiKey('s'), asciiKey('u'),
                 asciiKey('t'), asciiKey('o'), specialKey(mokz::KeyCode::F7)});

    std::filesystem::remove_all(tmpDir, ec);
}

MOKZ_TEST_MAIN()
