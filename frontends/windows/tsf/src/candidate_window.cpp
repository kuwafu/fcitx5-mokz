#include "candidate_window.hpp"
#include "globals.hpp"
#include "mokz/ipc/pipe_security.hpp"

#include <algorithm>

namespace mokz::tsf {

namespace {

constexpr wchar_t kCandidateWndClass[] = L"MokzTsfCandidateWindowV1";

constexpr COLORREF kColorBg          = RGB(250, 250, 252);
constexpr COLORREF kColorBorder      = RGB(180, 184, 192);
constexpr COLORREF kColorText        = RGB(24, 24, 28);
constexpr COLORREF kColorIndexText   = RGB(110, 116, 128);
constexpr COLORREF kColorSelBg       = RGB(0, 103, 192);
constexpr COLORREF kColorSelText     = RGB(255, 255, 255);
constexpr COLORREF kColorSelIndex    = RGB(210, 232, 255);
constexpr COLORREF kColorHoverBg     = RGB(232, 240, 250);
constexpr COLORREF kColorFooterBg    = RGB(241, 243, 247);
constexpr COLORREF kColorFooterText  = RGB(96, 102, 114);
constexpr COLORREF kColorDivider     = RGB(220, 223, 230);

int scaleByDpi(int px96, int dpi) noexcept {
    return (px96 * dpi + 48) / 96;
}

int queryDpiYForRect(const RECT& rc) noexcept {
    HDC hdc = ::GetDC(nullptr);
    int dpiY = 96;
    if (hdc != nullptr) {
        dpiY = ::GetDeviceCaps(hdc, LOGPIXELSY);
        ::ReleaseDC(nullptr, hdc);
    }
    (void)rc;
    return dpiY > 0 ? dpiY : 96;
}

} // namespace

CandidateWindow::~CandidateWindow() noexcept {
    destroy();
}

void CandidateWindow::setSelectCallback(SelectCallback cb) {
    selectCallback_ = std::move(cb);
}

bool CandidateWindow::registerWindowClass() noexcept {
    WNDCLASSEXW existing{};
    if (::GetClassInfoExW(g_hInst, kCandidateWndClass, &existing) != 0) {
        return true;
    }

    WNDCLASSEXW wc{};
    wc.cbSize        = sizeof(wc);
    wc.style         = CS_DROPSHADOW;
    wc.lpfnWndProc   = &CandidateWindow::wndProc;
    wc.hInstance     = g_hInst;
    wc.hCursor       = ::LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr; // 自前ダブルバッファ描画
    wc.lpszClassName = kCandidateWndClass;

    if (::RegisterClassExW(&wc) == 0 && ::GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return false;
    }
    return true;
}

bool CandidateWindow::ensureCreated(HWND ownerHint) noexcept {
    if (hwnd_ != nullptr && ::IsWindow(hwnd_)) {
        return true;
    }
    hwnd_ = nullptr;
    if (!registerWindowClass()) {
        return false;
    }

    // WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST:
    // ホストアプリからキーボードフォーカスを絶対に奪わない候補ポップアップ
    hwnd_ = ::CreateWindowExW(
        WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
        kCandidateWndClass,
        L"",
        WS_POPUP,
        0, 0, 1, 1,
        ownerHint,
        nullptr,
        g_hInst,
        this);
    return hwnd_ != nullptr;
}

void CandidateWindow::ensureFont(int dpiY) noexcept {
    if (font_ != nullptr && smallFont_ != nullptr && fontDpiY_ == dpiY) {
        return;
    }
    if (font_ != nullptr) {
        ::DeleteObject(font_);
        font_ = nullptr;
    }
    if (smallFont_ != nullptr) {
        ::DeleteObject(smallFont_);
        smallFont_ = nullptr;
    }

    fontDpiY_ = dpiY;

    LOGFONTW lf{};
    lf.lfHeight         = -::MulDiv(10, dpiY, 72); // 10pt
    lf.lfWeight         = FW_NORMAL;
    lf.lfCharSet        = DEFAULT_CHARSET;
    lf.lfQuality        = CLEARTYPE_QUALITY;
    ::lstrcpynW(lf.lfFaceName, L"Yu Gothic UI", LF_FACESIZE);
    font_ = ::CreateFontIndirectW(&lf);

    LOGFONTW sf = lf;
    sf.lfHeight = -::MulDiv(8, dpiY, 72); // 8pt
    smallFont_  = ::CreateFontIndirectW(&sf);
}

void CandidateWindow::computeLayoutAndPosition(const RECT& targetRect, int dpiY) noexcept {
    padding_      = scaleByDpi(6, dpiY);
    rowHeight_    = scaleByDpi(26, dpiY);
    footerHeight_ = scaleByDpi(20, dpiY);

    const int minWidth = scaleByDpi(180, dpiY);
    const int maxWidth = scaleByDpi(460, dpiY);
    const int idxColW  = scaleByDpi(26, dpiY);

    int maxTextWidth = scaleByDpi(100, dpiY);
    HDC hdc = ::GetDC(hwnd_);
    if (hdc != nullptr) {
        HGDIOBJ oldFont = font_ ? ::SelectObject(hdc, font_) : nullptr;
        for (const auto& item : pageItems_) {
            SIZE sz{};
            if (!item.empty() &&
                ::GetTextExtentPoint32W(hdc, item.c_str(), static_cast<int>(item.size()), &sz)) {
                if (sz.cx > maxTextWidth) {
                    maxTextWidth = sz.cx;
                }
            }
        }
        if (oldFont != nullptr) ::SelectObject(hdc, oldFont);
        ::ReleaseDC(hwnd_, hdc);
    }

    popupWidth_ = std::clamp(padding_ * 2 + idxColW + maxTextWidth + scaleByDpi(16, dpiY),
                             minWidth, maxWidth);
    popupHeight_ = padding_ * 2 + static_cast<int>(pageItems_.size()) * rowHeight_ + footerHeight_;

    // モニター作業領域へクランプして配置
    RECT workRect{0, 0, ::GetSystemMetrics(SM_CXSCREEN), ::GetSystemMetrics(SM_CYSCREEN)};
    HMONITOR hMon = ::MonitorFromRect(&targetRect, MONITOR_DEFAULTTONEAREST);
    if (hMon != nullptr) {
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        if (::GetMonitorInfoW(hMon, &mi)) {
            workRect = mi.rcWork;
        }
    }

    const ScreenRect tRect{targetRect.left, targetRect.top, targetRect.right, targetRect.bottom};
    const ScreenRect wRect{workRect.left, workRect.top, workRect.right, workRect.bottom};
    const PopupPosition pos = computeCandidatePopupPosition(
        tRect, popupWidth_, popupHeight_, wRect, scaleByDpi(4, dpiY));

    ::SetWindowPos(
        hwnd_,
        HWND_TOPMOST,
        pos.x,
        pos.y,
        popupWidth_,
        popupHeight_,
        SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

void CandidateWindow::show(const ipc::CandidateList& candidates,
                           const RECT& targetRect,
                           HWND ownerHint) {
    if (!candidates.visible || candidates.items.empty()) {
        hide();
        return;
    }

    const std::uint32_t pageSize = candidates.pageSize > 0 ? candidates.pageSize : 9u;
    const std::uint32_t total    = static_cast<std::uint32_t>(candidates.items.size());
    const std::uint32_t sel      = (std::min)(candidates.selectedIndex, total - 1u);

    pageStart_     = (sel / pageSize) * pageSize;
    selectedLocal_ = sel - pageStart_;
    pageNumber_    = (sel / pageSize) + 1u;
    totalPages_    = (total + pageSize - 1u) / pageSize;

    const std::uint32_t pageEnd = (std::min)(pageStart_ + pageSize, total);
    pageItems_.clear();
    pageItems_.reserve(pageEnd - pageStart_);
    for (std::uint32_t i = pageStart_; i < pageEnd; ++i) {
        pageItems_.push_back(ipc::utf8ToWide(candidates.items[i]));
    }
    hoverRow_ = -1;

    if (!ensureCreated(ownerHint)) {
        return;
    }

    const int dpiY = queryDpiYForRect(targetRect);
    ensureFont(dpiY);
    computeLayoutAndPosition(targetRect, dpiY);

    visible_ = true;
    ::InvalidateRect(hwnd_, nullptr, FALSE);
    ::UpdateWindow(hwnd_);
}

void CandidateWindow::hide() noexcept {
    visible_  = false;
    hoverRow_ = -1;
    if (hwnd_ != nullptr && ::IsWindow(hwnd_)) {
        ::ShowWindow(hwnd_, SW_HIDE);
    }
}

void CandidateWindow::destroy() noexcept {
    visible_ = false;
    if (hwnd_ != nullptr && ::IsWindow(hwnd_)) {
        ::DestroyWindow(hwnd_);
    }
    hwnd_ = nullptr;
    if (font_ != nullptr) {
        ::DeleteObject(font_);
        font_ = nullptr;
    }
    if (smallFont_ != nullptr) {
        ::DeleteObject(smallFont_);
        smallFont_ = nullptr;
    }
    fontDpiY_ = 0;
}

int CandidateWindow::hitTestRow(int x, int y) const noexcept {
    if (x < 0 || x >= popupWidth_) return -1;
    const int relY = y - padding_;
    if (relY < 0 || rowHeight_ <= 0) return -1;
    const int row = relY / rowHeight_;
    if (row < 0 || row >= static_cast<int>(pageItems_.size())) return -1;
    return row;
}

void CandidateWindow::paint(HDC hdc) noexcept {
    RECT rc{};
    ::GetClientRect(hwnd_, &rc);
    const int w = rc.right - rc.left;
    const int h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) return;

    // ダブルバッファ描画でフリッカーを防止
    HDC     memDc  = ::CreateCompatibleDC(hdc);
    HBITMAP memBmp = memDc ? ::CreateCompatibleBitmap(hdc, w, h) : nullptr;
    if (memDc == nullptr || memBmp == nullptr) {
        if (memBmp) ::DeleteObject(memBmp);
        if (memDc) ::DeleteDC(memDc);
        return;
    }
    HGDIOBJ oldBmp = ::SelectObject(memDc, memBmp);

    HBRUSH bgBrush = ::CreateSolidBrush(kColorBg);
    ::FillRect(memDc, &rc, bgBrush);
    ::DeleteObject(bgBrush);

    ::SetBkMode(memDc, TRANSPARENT);
    HGDIOBJ oldFont = font_ ? ::SelectObject(memDc, font_) : nullptr;

    const int dpiY   = fontDpiY_ > 0 ? fontDpiY_ : 96;
    const int idxCol = scaleByDpi(24, dpiY);

    for (std::size_t i = 0; i < pageItems_.size(); ++i) {
        const int y0 = padding_ + static_cast<int>(i) * rowHeight_;
        RECT rowRc{padding_, y0, w - padding_, y0 + rowHeight_};

        const bool isSelected = (static_cast<std::uint32_t>(i) == selectedLocal_);
        const bool isHovered  = (static_cast<int>(i) == hoverRow_ && !isSelected);

        if (isSelected || isHovered) {
            HBRUSH hiBrush = ::CreateSolidBrush(isSelected ? kColorSelBg : kColorHoverBg);
            ::FillRect(memDc, &rowRc, hiBrush);
            ::DeleteObject(hiBrush);
        }

        // 番号ラベル (1..9)
        const std::wstring idxLabel = std::to_wstring(i + 1) + L".";
        RECT idxRc{rowRc.left + scaleByDpi(4, dpiY), rowRc.top, rowRc.left + idxCol, rowRc.bottom};
        ::SetTextColor(memDc, isSelected ? kColorSelIndex : kColorIndexText);
        ::DrawTextW(memDc, idxLabel.c_str(), static_cast<int>(idxLabel.size()), &idxRc,
                    DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

        // 候補文字列
        RECT textRc{rowRc.left + idxCol, rowRc.top, rowRc.right - scaleByDpi(6, dpiY), rowRc.bottom};
        ::SetTextColor(memDc, isSelected ? kColorSelText : kColorText);
        ::DrawTextW(memDc, pageItems_[i].c_str(), static_cast<int>(pageItems_[i].size()), &textRc,
                    DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    }

    // フッター（ページインジケータ）
    RECT footerRc{1, h - footerHeight_ - 1, w - 1, h - 1};
    HBRUSH footBrush = ::CreateSolidBrush(kColorFooterBg);
    ::FillRect(memDc, &footerRc, footBrush);
    ::DeleteObject(footBrush);

    HPEN divPen = ::CreatePen(PS_SOLID, 1, kColorDivider);
    HGDIOBJ oldPen = ::SelectObject(memDc, divPen);
    ::MoveToEx(memDc, 1, footerRc.top, nullptr);
    ::LineTo(memDc, w - 1, footerRc.top);
    ::SelectObject(memDc, oldPen);
    ::DeleteObject(divPen);

    if (smallFont_ != nullptr) ::SelectObject(memDc, smallFont_);
    const std::wstring footerText =
        L"Mokz  " + std::to_wstring(pageNumber_) + L"/" + std::to_wstring(totalPages_);
    RECT footerTextRc{footerRc.left + padding_, footerRc.top, footerRc.right - padding_, footerRc.bottom};
    ::SetTextColor(memDc, kColorFooterText);
    ::DrawTextW(memDc, footerText.c_str(), static_cast<int>(footerText.size()), &footerTextRc,
                DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    // 外枠
    HBRUSH borderBrush = ::CreateSolidBrush(kColorBorder);
    ::FrameRect(memDc, &rc, borderBrush);
    ::DeleteObject(borderBrush);

    if (oldFont != nullptr) ::SelectObject(memDc, oldFont);

    ::BitBlt(hdc, 0, 0, w, h, memDc, 0, 0, SRCCOPY);
    ::SelectObject(memDc, oldBmp);
    ::DeleteObject(memBmp);
    ::DeleteDC(memDc);
}

LRESULT CALLBACK CandidateWindow::wndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    CandidateWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<CandidateWindow*>(cs->lpCreateParams);
        ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        if (self) self->hwnd_ = hwnd;
        return TRUE;
    }

    self = reinterpret_cast<CandidateWindow*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self == nullptr) {
        return ::DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    try {
        return self->handleMessage(msg, wParam, lParam);
    } catch (...) {
        return 0;
    }
}

LRESULT CandidateWindow::handleMessage(UINT msg, WPARAM wParam, LPARAM lParam) noexcept {
    switch (msg) {
    case WM_MOUSEACTIVATE:
        // クリック時にホストアプリからフォーカスを奪わない
        return MA_NOACTIVATE;

    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC hdc = ::BeginPaint(hwnd_, &ps);
        if (hdc != nullptr) {
            paint(hdc);
        }
        ::EndPaint(hwnd_, &ps);
        return 0;
    }

    case WM_MOUSEMOVE: {
        const int x   = static_cast<int>(static_cast<short>(LOWORD(lParam)));
        const int y   = static_cast<int>(static_cast<short>(HIWORD(lParam)));
        const int row = hitTestRow(x, y);
        if (row != hoverRow_) {
            hoverRow_ = row;
            ::InvalidateRect(hwnd_, nullptr, FALSE);
        }
        if (!trackingMouse_) {
            TRACKMOUSEEVENT tme{};
            tme.cbSize    = sizeof(tme);
            tme.dwFlags   = TME_LEAVE;
            tme.hwndTrack = hwnd_;
            trackingMouse_ = (::TrackMouseEvent(&tme) != 0);
        }
        return 0;
    }

    case WM_MOUSELEAVE:
        trackingMouse_ = false;
        if (hoverRow_ != -1) {
            hoverRow_ = -1;
            ::InvalidateRect(hwnd_, nullptr, FALSE);
        }
        return 0;

    case WM_LBUTTONDOWN: {
        const int x   = static_cast<int>(static_cast<short>(LOWORD(lParam)));
        const int y   = static_cast<int>(static_cast<short>(HIWORD(lParam)));
        const int row = hitTestRow(x, y);
        if (row >= 0 && selectCallback_) {
            const std::uint32_t globalIdx = pageStart_ + static_cast<std::uint32_t>(row);
            try {
                selectCallback_(globalIdx);
            } catch (...) {}
        }
        return 0;
    }

    default:
        return ::DefWindowProcW(hwnd_, msg, wParam, lParam);
    }
}

} // namespace mokz::tsf
