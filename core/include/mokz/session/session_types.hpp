#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace mokz {

enum class ImeMode : uint8_t {
    INPUTTING      = 0,
    CONVERT_STAGE1 = 1,
    CONVERT_STAGE2 = 2
};

enum class PreeditStyle : uint8_t {
    Underline = 0, // 入力中または非フォーカス文節の下線
    Highlight = 1  // フォーカス文節・選択中候補の強調表示
};

struct PreeditSegment {
    std::string  text;
    PreeditStyle style = PreeditStyle::Underline;
};

struct CandidateState {
    bool visible       = false;
    int  selectedIndex = 0;
    int  pageSize      = 9;
    std::vector<std::string> items;
};

// UI フレームワーク非依存のセッション応答スナップショット（Fcitx5 / Windows IPC 共通）
struct SessionOutput {
    bool    consumed       = false;
    ImeMode mode           = ImeMode::INPUTTING;
    bool    hasComposition = false;

    std::string                 committedText;
    std::vector<PreeditSegment> preeditSegments;
    CandidateState              candidates;

    int  charPos            = 0;
    int  preeditCursorByte  = 0;
    int  activeSegmentIndex  = 0;
    bool tempAsciiMode       = false;
    bool singleKanjiExpanded = false;
};

} // namespace mokz
