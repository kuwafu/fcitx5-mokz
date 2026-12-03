#pragma once

// 候補ウィンドウの表示位置計算およびモニター作業領域クランプ（OS 非依存純粋 C++20）。
// ITfContextView::GetTextExt のターゲット矩形と MONITORINFO::rcWork を受け取り、
// マルチモニタ（負座標含む）・画面端での見切れ・フリップを正確に処理する。

#include <algorithm>
#include <cstdint>

namespace mokz::tsf {

struct ScreenRect {
    std::int32_t left   = 0;
    std::int32_t top    = 0;
    std::int32_t right  = 0;
    std::int32_t bottom = 0;

    constexpr std::int32_t width() const noexcept { return right - left; }
    constexpr std::int32_t height() const noexcept { return bottom - top; }
};

struct PopupPosition {
    std::int32_t x = 0;
    std::int32_t y = 0;
};

struct CandidatePageInfo {
    std::uint32_t pageStart     = 0;
    std::uint32_t pageEnd       = 0;
    std::uint32_t selectedLocal = 0;
    std::uint32_t pageNumber    = 1;
    std::uint32_t totalPages    = 1;
};

inline constexpr CandidatePageInfo computeCandidatePage(
    std::uint32_t totalItems,
    std::uint32_t selectedIndex,
    std::uint32_t pageSize = 9u) noexcept {

    CandidatePageInfo info{};
    if (totalItems == 0) {
        return info;
    }
    const std::uint32_t safePageSize = pageSize > 0 ? pageSize : 9u;
    const std::uint32_t sel          = (std::min)(selectedIndex, totalItems - 1u);

    info.pageStart     = (sel / safePageSize) * safePageSize;
    info.pageEnd       = (std::min)(info.pageStart + safePageSize, totalItems);
    info.selectedLocal = sel - info.pageStart;
    info.pageNumber    = (sel / safePageSize) + 1u;
    info.totalPages    = (totalItems + safePageSize - 1u) / safePageSize;
    return info;
}

// キャレット／変換範囲矩形 targetRect の直下へ (popupWidth x popupHeight) を配置し、
// 下端が workArea.bottom を超える場合は上側へ反転した上で workArea 内へクランプする。
inline constexpr PopupPosition computeCandidatePopupPosition(
    const ScreenRect& targetRect,
    std::int32_t popupWidth,
    std::int32_t popupHeight,
    const ScreenRect& workArea,
    std::int32_t caretGap = 4) noexcept {

    std::int32_t x = targetRect.left;
    std::int32_t y = targetRect.bottom + caretGap;

    // 下方向に収まらない場合、上側へ配置する
    if (y + popupHeight > workArea.bottom) {
        const std::int32_t aboveY = targetRect.top - popupHeight - caretGap;
        if (aboveY >= workArea.top) {
            y = aboveY;
        } else {
            // 上下どちらも狭い場合は作業領域内に収める
            y = workArea.bottom - popupHeight;
        }
    }

    // 水平クランプ（右端優先、左端下限）
    if (x + popupWidth > workArea.right) {
        x = workArea.right - popupWidth;
    }
    if (x < workArea.left) {
        x = workArea.left;
    }

    // 垂直クランプ
    if (y + popupHeight > workArea.bottom) {
        y = workArea.bottom - popupHeight;
    }
    if (y < workArea.top) {
        y = workArea.top;
    }

    return PopupPosition{x, y};
}

} // namespace mokz::tsf
