// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

#include "app/level_view.h"

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <iterator>
#include <utility>

#include "core/text.h"

namespace app {

namespace {

constexpr float kFloor = -60;         // dB, where a bar begins
constexpr float kSilence = -200;      // below everything a sound card gives
constexpr float kFall = 24;           // dB a second
constexpr ULONGLONG kPeakTime = 1500;  // milliseconds a number stays

constexpr COLORREF kQuiet = RGB(46, 160, 67);
constexpr COLORREF kLoud = RGB(219, 171, 9);
constexpr COLORREF kFull = RGB(207, 34, 46);

float toDecibels(float size) { return size > 0 ? std::max(20.0f * std::log10(size), kSilence) : kSilence; }

void fill(HDC to, const RECT& area, COLORREF color) {
    if (area.right <= area.left) return;
    SetDCBrushColor(to, color);
    FillRect(to, &area, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
}

}  // namespace

bool LevelView::create(HWND parent, int id, HINSTANCE instance) {
    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof windowClass;
    windowClass.style = CS_HREDRAW | CS_VREDRAW;
    windowClass.lpfnWndProc = procedure;
    windowClass.hInstance = instance;
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.lpszClassName = L"app.levels";
    RegisterClassExW(&windowClass);
    window_ = CreateWindowExW(WS_EX_CLIENTEDGE, windowClass.lpszClassName, L"Levels",
                              WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL, 0, 0, 0, 0, parent,
                              reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), instance, this);
    return window_ != nullptr;
}

void LevelView::setLook(HFONT font, int dpi) {
    font_ = font;
    dpi_ = dpi;
    const HDC screen = GetDC(window_);
    const HGDIOBJ before = SelectObject(screen, font_);
    TEXTMETRICW metric{};
    GetTextMetricsW(screen, &metric);
    SelectObject(screen, before);
    ReleaseDC(window_, screen);
    rowHeight_ = std::max<int>(metric.tmHeight, px(14)) + px(8);
    setScroll();
    InvalidateRect(window_, nullptr, FALSE);
}

void LevelView::show(const core::DriverInfo& info, std::shared_ptr<core::Levels> levels) {
    levels_ = std::move(levels);
    words_.clear();
    rows_.clear();
    for (size_t i = 0; i < info.channels.size(); ++i) {
        Row row;
        row.name = std::to_wstring(i + 1) + L"  " + core::wide(info.channels[i].name);
        row.supported = info.channels[i].supported;
        rows_.push_back(std::move(row));
    }
    first_ = 0;
    setScroll();
    InvalidateRect(window_, nullptr, FALSE);
}

void LevelView::showNothing(const std::wstring& words) {
    if (rows_.empty() && !levels_ && words == words_) return;
    levels_.reset();
    rows_.clear();
    words_ = words;
    first_ = 0;
    setScroll();
    InvalidateRect(window_, nullptr, FALSE);
}

void LevelView::update() {
    if (!levels_) return;
    const ULONGLONG time = GetTickCount64();
    const auto passed = static_cast<float>(std::min<ULONGLONG>(time - lastUpdate_, 1000)) / 1000.0f;
    lastUpdate_ = time;
    const size_t count = std::min(rows_.size(), levels_->peaks.size());
    for (size_t i = 0; i < count; ++i) {
        Row& row = rows_[i];
        const float now = toDecibels(levels_->peaks[i].exchange(0.0f));
        const float level = std::max(now, row.level - kFall * passed);
        const bool newPeak = now >= row.peak || time - row.peakSince > kPeakTime;
        const float peak = newPeak ? now : row.peak;
        if (newPeak) row.peakSince = time;
        if (level == row.level && peak == row.peak) continue;
        row.level = level;
        row.peak = peak;
        const int top = (static_cast<int>(i) - first_) * rowHeight_;
        RECT area{};
        GetClientRect(window_, &area);
        if (top + rowHeight_ <= 0 || top >= area.bottom) continue;
        area.top = top;
        area.bottom = top + rowHeight_;
        InvalidateRect(window_, &area, FALSE);
    }
}

LRESULT CALLBACK LevelView::procedure(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_NCCREATE) {
        auto* view = static_cast<LevelView*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
        view->window_ = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(view));
    }
    auto* view = reinterpret_cast<LevelView*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    return view ? view->handle(message, w, l) : DefWindowProcW(window, message, w, l);
}

LRESULT LevelView::handle(UINT message, WPARAM w, LPARAM l) {
    switch (message) {
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT:
            paint();
            return 0;
        case WM_SIZE:
            setScroll();
            return 0;
        case WM_SETFOCUS:
        case WM_KILLFOCUS:
            InvalidateRect(window_, nullptr, FALSE);
            return 0;
        case WM_LBUTTONDOWN:
            SetFocus(window_);
            return 0;
        case WM_GETDLGCODE:
            return DLGC_WANTARROWS;
        case WM_KEYDOWN:
            switch (w) {
                case VK_UP: scrollTo(first_ - 1); return 0;
                case VK_DOWN: scrollTo(first_ + 1); return 0;
                case VK_PRIOR: scrollTo(first_ - visibleRows()); return 0;
                case VK_NEXT: scrollTo(first_ + visibleRows()); return 0;
                case VK_HOME: scrollTo(0); return 0;
                case VK_END: scrollTo(static_cast<int>(rows_.size())); return 0;
                default: break;
            }
            break;
        case WM_MOUSEWHEEL: {
            wheel_ += GET_WHEEL_DELTA_WPARAM(w);
            const int steps = wheel_ / WHEEL_DELTA;
            wheel_ -= steps * WHEEL_DELTA;
            scrollTo(first_ - 3 * steps);
            return 0;
        }
        case WM_VSCROLL: {
            SCROLLINFO info{};
            info.cbSize = sizeof info;
            info.fMask = SIF_TRACKPOS;
            GetScrollInfo(window_, SB_VERT, &info);
            switch (LOWORD(w)) {
                case SB_LINEUP: scrollTo(first_ - 1); break;
                case SB_LINEDOWN: scrollTo(first_ + 1); break;
                case SB_PAGEUP: scrollTo(first_ - visibleRows()); break;
                case SB_PAGEDOWN: scrollTo(first_ + visibleRows()); break;
                case SB_TOP: scrollTo(0); break;
                case SB_BOTTOM: scrollTo(static_cast<int>(rows_.size())); break;
                case SB_THUMBTRACK:
                case SB_THUMBPOSITION: scrollTo(info.nTrackPos); break;
                default: break;
            }
            return 0;
        }
        default:
            break;
    }
    return DefWindowProcW(window_, message, w, l);
}

int LevelView::visibleRows() const {
    RECT area{};
    GetClientRect(window_, &area);
    return std::max<int>(area.bottom / rowHeight_, 1);
}

void LevelView::setScroll() {
    const int rows = static_cast<int>(rows_.size());
    first_ = std::clamp(first_, 0, std::max(rows - visibleRows(), 0));
    SCROLLINFO info{};
    info.cbSize = sizeof info;
    info.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
    info.nMax = std::max(rows - 1, 0);
    info.nPage = static_cast<UINT>(visibleRows());
    info.nPos = first_;
    SetScrollInfo(window_, SB_VERT, &info, TRUE);
}

void LevelView::scrollTo(int row) {
    const int before = first_;
    first_ = row;
    setScroll();
    if (first_ != before) InvalidateRect(window_, nullptr, FALSE);
}

void LevelView::paint() {
    PAINTSTRUCT paint{};
    const HDC screen = BeginPaint(window_, &paint);
    RECT area{};
    GetClientRect(window_, &area);
    // Drawn aside and copied at once, so that nothing flickers.
    const HDC to = CreateCompatibleDC(screen);
    const HBITMAP canvas = CreateCompatibleBitmap(screen, std::max<int>(area.right, 1), std::max<int>(area.bottom, 1));
    const HGDIOBJ oldCanvas = SelectObject(to, canvas);
    const HGDIOBJ oldFont = SelectObject(to, font_);
    SetBkMode(to, TRANSPARENT);
    SetTextColor(to, GetSysColor(COLOR_WINDOWTEXT));
    FillRect(to, &area, GetSysColorBrush(COLOR_WINDOW));

    if (rows_.empty()) {
        RECT text = area;
        InflateRect(&text, -px(12), -px(10));
        DrawTextW(to, words_.c_str(), -1, &text, DT_WORDBREAK | DT_NOPREFIX);
    }
    for (size_t i = static_cast<size_t>(first_); i < rows_.size(); ++i) {
        RECT row = area;
        row.top = (static_cast<int>(i) - first_) * rowHeight_;
        row.bottom = row.top + rowHeight_;
        if (row.top >= area.bottom) break;
        if (row.bottom > paint.rcPaint.top && row.top < paint.rcPaint.bottom) drawRow(to, row, i);
    }
    if (GetFocus() == window_) DrawFocusRect(to, &area);

    BitBlt(screen, paint.rcPaint.left, paint.rcPaint.top, paint.rcPaint.right - paint.rcPaint.left,
           paint.rcPaint.bottom - paint.rcPaint.top, to, paint.rcPaint.left, paint.rcPaint.top, SRCCOPY);
    SelectObject(to, oldFont);
    SelectObject(to, oldCanvas);
    DeleteObject(canvas);
    DeleteDC(to);
    EndPaint(window_, &paint);
}

void LevelView::drawRow(HDC to, const RECT& area, size_t index) const {
    const Row& row = rows_[index];
    constexpr UINT flags = DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS;
    const int width = area.right - area.left;
    RECT name = area;
    name.left += px(8);
    name.right = std::min<int>(area.left + px(170), area.left + width / 2);
    DrawTextW(to, row.name.c_str(), -1, &name, flags);

    RECT number = area;
    number.left = area.right - px(86);
    number.right -= px(8);
    RECT bar = area;
    bar.left = name.right + px(8);
    bar.right = number.left - px(6);
    if (!row.supported) {
        bar.right = number.right;
        DrawTextW(to, L"This program cannot read the sample format. Silent.", -1, &bar, flags);
        return;
    }

    wchar_t text[32] = L"\x2212\x221E";  // minus infinity
    if (row.peak > -120) {
        // Rounded here, and 0 added, so that full scale does not read "-0.0".
        const double rounded = std::round(static_cast<double>(row.peak) * 10) / 10 + 0.0;
        std::swprintf(text, std::size(text), L"%.1f dBFS", rounded);
    }
    if (row.peak >= 0) SetTextColor(to, kFull);
    DrawTextW(to, text, -1, &number, flags | DT_RIGHT);
    SetTextColor(to, GetSysColor(COLOR_WINDOWTEXT));

    if (bar.right <= bar.left) return;
    bar.top += px(6);
    bar.bottom -= px(6);
    const float span = static_cast<float>(bar.right - bar.left);
    const auto at = [&](float decibels) {
        const float part = std::clamp((decibels - kFloor) / -kFloor, 0.0f, 1.0f);
        return bar.left + static_cast<LONG>(std::lround(part * span));
    };
    const LONG end = at(row.level);
    const LONG loud = at(-12);
    const LONG full = at(-3);
    fill(to, {bar.left, bar.top, std::min(end, loud), bar.bottom}, kQuiet);
    fill(to, {loud, bar.top, std::min(end, full), bar.bottom}, kLoud);
    fill(to, {full, bar.top, end, bar.bottom}, kFull);
    fill(to, {end, bar.top, bar.right, bar.bottom}, GetSysColor(COLOR_BTNFACE));
}

}  // namespace app
