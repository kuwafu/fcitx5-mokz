#pragma once

// Win32 仮想キー / ToUnicodeEx 出力 → mokz::ipc::KeyEvent 変換および
// TSF OnTestKeyDown 用のローカルミラーキャッシュによる高速フィルタ（OS 非依存純粋 C++20）。
//
// 設計方針 (docs/WINDOWS_PORT.md §1.4 / §4 Phase 2):
// - ASCII モード（!imeOpen）および未変換中の非対象キー（矢印・Enter・Space・Ctrl ショートカット等）は
//   IPC 往復なしで即座に PassThrough (pfEaten = FALSE) とする。
// - 未変換中の印字可能 ASCII はローカル判定のみで即 Eat (IPC 0 回) し、OnKeyDown で 1 往復 KEY_EVENT を送る。
// - 変換・入力中（hasComposition == true）のみサーバーへ TEST_KEY_EVENT / KEY_EVENT を問い合わせる。

#include "mokz/ipc/messages.hpp"

#include <cstdint>

namespace mokz::tsf {

// Win32 仮想キー定数（Linux 単体テストと Windows ビルド双方で同一値を使用）
inline constexpr std::uint16_t kVkBack             = 0x08;
inline constexpr std::uint16_t kVkTab              = 0x09;
inline constexpr std::uint16_t kVkReturn           = 0x0D;
inline constexpr std::uint16_t kVkShift            = 0x10;
inline constexpr std::uint16_t kVkControl          = 0x11;
inline constexpr std::uint16_t kVkMenu             = 0x12; // Alt
inline constexpr std::uint16_t kVkCapital          = 0x14;
inline constexpr std::uint16_t kVkKanji            = 0x19;
inline constexpr std::uint16_t kVkEscape           = 0x1B;
inline constexpr std::uint16_t kVkConvert          = 0x1C;
inline constexpr std::uint16_t kVkNonConvert       = 0x1D;
inline constexpr std::uint16_t kVkSpace            = 0x20;
inline constexpr std::uint16_t kVkPrior            = 0x21; // PageUp
inline constexpr std::uint16_t kVkNext             = 0x22; // PageDown
inline constexpr std::uint16_t kVkLeft             = 0x25;
inline constexpr std::uint16_t kVkUp               = 0x26;
inline constexpr std::uint16_t kVkRight            = 0x27;
inline constexpr std::uint16_t kVkDown             = 0x28;
inline constexpr std::uint16_t kVkDelete           = 0x2E;
inline constexpr std::uint16_t kVkLWin             = 0x5B;
inline constexpr std::uint16_t kVkRWin             = 0x5C;
inline constexpr std::uint16_t kVkNumpad1          = 0x61;
inline constexpr std::uint16_t kVkNumpad9          = 0x69;
inline constexpr std::uint16_t kVkF6               = 0x75;
inline constexpr std::uint16_t kVkF7               = 0x76;
inline constexpr std::uint16_t kVkF8               = 0x77;
inline constexpr std::uint16_t kVkF9               = 0x78;
inline constexpr std::uint16_t kVkF10              = 0x79;
inline constexpr std::uint16_t kVkNumLock          = 0x90;
inline constexpr std::uint16_t kVkScroll           = 0x91;
inline constexpr std::uint16_t kVkLShift           = 0xA0;
inline constexpr std::uint16_t kVkRShift           = 0xA1;
inline constexpr std::uint16_t kVkLControl         = 0xA2;
inline constexpr std::uint16_t kVkRControl         = 0xA3;
inline constexpr std::uint16_t kVkLMenu            = 0xA4;
inline constexpr std::uint16_t kVkRMenu            = 0xA5;
inline constexpr std::uint16_t kVkOem3             = 0xC0; // ` / ~ (US) or 半角/全角スキャン代替
inline constexpr std::uint16_t kVkDbeAlphanumeric  = 0xF0;
inline constexpr std::uint16_t kVkDbeKatakana      = 0xF1;
inline constexpr std::uint16_t kVkDbeHiragana      = 0xF2;
inline constexpr std::uint16_t kVkDbeSbcsChar      = 0xF3; // 半角/全角 (VK_OEM_AUTO)
inline constexpr std::uint16_t kVkDbeDbcsChar      = 0xF4; // 半角/全角 (VK_OEM_ENLW)
inline constexpr std::uint16_t kVkProcessKey       = 0xE5; // VK_PROCESSKEY

inline constexpr std::uint32_t kConvModeNative     = 0x0001u; // TF_CONVERSIONMODE_NATIVE

// DLL 側にキャッシュする最小ミラー状態（OnTestKeyDown の IPC 省略用）
struct LocalMirrorState {
    bool          imeOpen          = false;
    bool          hasComposition   = false;
    ipc::ImeMode  mode             = ipc::ImeMode::Inputting;
    bool          candidateVisible = false;
    bool          tempAsciiMode    = false;
    std::uint32_t charPos          = 0;

    void updateFromSnapshot(const ipc::SessionSnapshot& snap) noexcept {
        hasComposition   = snap.hasComposition;
        mode             = snap.mode;
        candidateVisible = snap.candidates.visible;
        tempAsciiMode    = snap.tempAsciiMode;
        charPos          = snap.charPos;
    }

    void clearComposition() noexcept {
        hasComposition   = false;
        mode             = ipc::ImeMode::Inputting;
        candidateVisible = false;
        tempAsciiMode    = false;
        charPos          = 0;
    }
};

struct RawKeyInput {
    std::uint16_t vk          = 0;
    bool          shiftDown   = false;
    bool          ctrlDown    = false;
    bool          altDown     = false;
    bool          winDown     = false;
    std::uint32_t unicodeChar = 0; // ToUnicodeEx で解決された文字（非印字時は 0）
};

enum class KeyDecision : std::uint8_t {
    PassThrough = 0,     // pfEaten = FALSE（IPC なし即通過）
    ToggleImeOpenClose,  // 半角/全角・Alt+` による ON/OFF トグル（DLL ローカル処理）
    EatLocallyThenKey,   // 未変換中の印字文字: OnTestKeyDown は IPC なしで TRUE、OnKeyDown で KEY_EVENT
    QueryServerTestKey,  // 変換中: OnTestKeyDown で TEST_KEY_EVENT、OnKeyDown で KEY_EVENT
};

// 純粋修飾キー・ロックキーか
bool isPureModifierKey(std::uint16_t vk) noexcept;

// 半角/全角・Kanji・Alt+` 等の IME ON/OFF トグルキーか
bool isImeToggleKey(const RawKeyInput& raw) noexcept;

// RawKeyInput を mokz::ipc::KeyEvent へ変換する。非対象キーは false を返す。
bool translateRawKeyToIpc(const LocalMirrorState& mirror,
                          const RawKeyInput& raw,
                          ipc::KeyEvent& outKey) noexcept;

// OnTestKeyDown / OnKeyDown 共通の一次振り分け判定
KeyDecision classifyKeyEvent(const LocalMirrorState& mirror,
                             const RawKeyInput& raw,
                             ipc::KeyEvent& outKey) noexcept;

// TSF コンパートメント (OPENCLOSE / INPUTMODE_CONVERSION) から有効な日本語入力 ON/OFF 状態を算出する
bool computeEffectiveImeOpen(bool hasOpen,
                             bool openVal,
                             bool hasConv,
                             std::uint32_t convVal,
                             bool fallbackOpen) noexcept;

// SessionSnapshot の preeditCursorByte から UTF-16 キャレット位置（コードユニット単位）を算出する
std::uint32_t computePreeditCaretUtf16Offset(const ipc::SessionSnapshot& snap) noexcept;

} // namespace mokz::tsf
