// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

#include "app/window.h"

#include <commctrl.h>
#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>
#include <cstring>
#include <cwchar>
#include <iterator>
#include <utility>

#include "about.h"
#include "app/autostart.h"
#include "core/clock.h"
#include "core/drivers.h"
#include "core/json.h"
#include "core/text.h"

namespace app {

namespace {

constexpr wchar_t kClass[] = APP_SHORT_NAME_W L".Window";
constexpr wchar_t kLicenceClass[] = APP_SHORT_NAME_W L".Licence";

constexpr UINT kServerChanged = WM_APP + 1;
constexpr UINT kIcon = WM_APP + 2;

constexpr UINT_PTR kLevelTimer = 1;
constexpr UINT_PTR kAloneTimer = 2;
constexpr UINT kLevelTime = 33;    // milliseconds
constexpr UINT kAloneTime = 1000;
constexpr int64_t kStayAlone = 30 * core::kSecond;  // written in FORMAT.md

enum Id : int {
    kDrivers = 100,
    kOpen,
    kPanel,
    kStartTick,
    kLevels,
    kLicence,
    kOpenLog,
    kCopyLog,
    kMenuShow,
    kMenuQuit,
};

// Sizes for 96 dots per inch.
constexpr int kWidth = 800;
constexpr int kHeight = 620;
constexpr int kLeastWidth = 660;
constexpr int kLeastHeight = 520;
constexpr int kEdge = 14;
constexpr int kLeftWidth = 250;
constexpr int kAboutHeight = 128;
constexpr int kLogoWidth = 112;

// Another copy of the program sends this. 1 is the answer when the window shows itself.
UINT showMessage() {
    static const UINT message = RegisterWindowMessageW(APP_SHORT_NAME_W L".Show");
    return message;
}

// The notification area was made anew, and the icon is gone from it.
UINT taskbarMessage() {
    static const UINT message = RegisterWindowMessageW(L"TaskbarCreated");
    return message;
}

std::wstring textOf(HWND window) {
    std::wstring text(static_cast<size_t>(GetWindowTextLengthW(window)) + 1, L'\0');
    text.resize(static_cast<size_t>(GetWindowTextW(window, text.data(), static_cast<int>(text.size()))));
    return text;
}

// Only when it is another one, so that nothing flickers and a screen reader stays quiet.
void setText(HWND window, const std::wstring& text) {
    if (textOf(window) != text) SetWindowTextW(window, text.c_str());
}

std::wstring withMilliseconds(uint32_t frames, double rate) {
    wchar_t text[80] = {};
    std::swprintf(text, std::size(text), L"%u frames (%.1f ms)", static_cast<unsigned>(frames), frames * 1000.0 / rate);
    return text;
}

}  // namespace

Window::Window(HINSTANCE instance, Start start, std::shared_ptr<core::Log> log)
    : instance_(instance), start_(start), log_(std::move(log)) {}

Window::~Window() {
    if (licence_) DestroyWindow(licence_);
    if (window_) DestroyWindow(window_);
    if (font_) DeleteObject(font_);
    if (titleFont_) DeleteObject(titleFont_);
}

HWND Window::control(const wchar_t* type, const wchar_t* text, DWORD style, int id) {
    return CreateWindowExW(0, type, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 0, 0, window_,
                           reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), instance_, nullptr);
}

bool Window::create() {
    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof windowClass;
    windowClass.lpfnWndProc = procedure;
    windowClass.hInstance = instance_;
    windowClass.hIcon = static_cast<HICON>(LoadImageW(instance_, MAKEINTRESOURCEW(1), IMAGE_ICON, 0, 0,
                                                      LR_DEFAULTSIZE | LR_SHARED));
    windowClass.hIconSm = static_cast<HICON>(LoadImageW(instance_, MAKEINTRESOURCEW(1), IMAGE_ICON,
                                                        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON),
                                                        LR_SHARED));
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
    windowClass.lpszClassName = kClass;
    if (!RegisterClassExW(&windowClass)) return false;

    window_ = CreateWindowExW(0, kClass, APP_NAME_W L" " APP_VERSION_W L" " APP_STAGE_W,
                              WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT, 100, 100, nullptr,
                              nullptr, instance_, this);
    if (!window_) return false;
    // Whoever starts the program may ask Windows to hide its first window. The first call of
    // ShowWindow pays for that, so that the window comes when it is wanted.
    ShowWindow(window_, SW_HIDE);

    // When this program runs as administrator, these must still come through from others.
    for (const UINT message : {showMessage(), taskbarMessage(), kIcon}) {
        ChangeWindowMessageFilterEx(window_, message, MSGFLT_ALLOW, nullptr);
    }

    title_ = control(L"STATIC", APP_NAME_W L" " APP_VERSION_W L" " APP_STAGE_W, SS_NOPREFIX, -1);
    purpose_ = control(L"STATIC", APP_PURPOSE_W, SS_NOPREFIX, -1);
    driversLabel_ = control(L"STATIC", L"&Drivers", 0, -1);
    drivers_ = control(L"LISTBOX", L"", WS_BORDER | WS_TABSTOP | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT,
                       kDrivers);
    open_ = control(L"BUTTON", L"&Open", WS_TABSTOP | BS_DEFPUSHBUTTON, kOpen);
    panel_ = control(L"BUTTON", L"Driver &settings", WS_TABSTOP | BS_PUSHBUTTON, kPanel);
    startTick_ = control(L"BUTTON", L"Start with &Windows", WS_TABSTOP | BS_AUTOCHECKBOX, kStartTick);
    statusLine_ = control(L"STATIC", L"", SS_NOPREFIX, -1);
    if (!bars_.create(window_, kLevels, instance_)) return false;
    about_ = control(L"STATIC",
                     APP_NAME_W L" by " APP_PUBLISHER_W L", version " APP_VERSION_W L" " APP_STAGE_W L"\r\n"
                     APP_COPYRIGHT_W L"\r\n"
                     L"Free software under the GNU General Public License, version 3: you may use it, change it and "
                     L"pass it on under this licence. It comes without any warranty.\r\n"
                     APP_TRADEMARK_W,
                     SS_NOPREFIX, -1);
    licenceButton_ = control(L"BUTTON", L"&Licence", WS_TABSTOP | BS_PUSHBUTTON, kLicence);
    openLog_ = control(L"BUTTON", L"Open lo&g", WS_TABSTOP | BS_PUSHBUTTON, kOpenLog);
    copyLog_ = control(L"BUTTON", L"&Copy log", WS_TABSTOP | BS_PUSHBUTTON, kCopyLog);

    dpi_ = static_cast<int>(GetDpiForWindow(window_));
    RECT size{0, 0, px(kWidth), px(kHeight)};
    AdjustWindowRectExForDpi(&size, WS_OVERLAPPEDWINDOW, FALSE, 0, static_cast<UINT>(dpi_));
    SetWindowPos(window_, nullptr, 0, 0, size.right - size.left, size.bottom - size.top,
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    setLook();
    return true;
}

void Window::begin(core::Server& server, const std::wstring& notice) {
    server_ = &server;
    notice_ = notice;
    refresh();
    if (start_ == Start::Serve) {
        SetTimer(window_, kAloneTimer, kAloneTime, nullptr);
    } else {
        setIcon(true);
    }
    if (start_ == Start::ByHand) showWindow();
}

void Window::loop() {
    MSG message;
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        if (licence_ && IsDialogMessageW(licence_, &message)) continue;
        if (window_ && IsDialogMessageW(window_, &message)) continue;
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
}

void Window::serverChanged() const {
    if (const HWND window = window_) PostMessageW(window, kServerChanged, 0, 0);
}

bool Window::findOther(bool show) {
    HWND window = nullptr;
    while ((window = FindWindowExW(nullptr, window, kClass, nullptr)) != nullptr) {
        DWORD process = 0;
        GetWindowThreadProcessId(window, &process);
        if (process == GetCurrentProcessId()) continue;
        if (!show) return true;
        // The user has just started this one, so it may choose who comes to the front.
        AllowSetForegroundWindow(process);
        DWORD_PTR answer = 0;
        if (SendMessageTimeoutW(window, showMessage(), 0, 0, SMTO_ABORTIFHUNG, 3000, &answer) && answer == 1) {
            return true;
        }
    }
    return false;
}

// --- how it looks -------------------------------------------------------------------

void Window::setLook() {
    if (font_) DeleteObject(font_);
    if (titleFont_) DeleteObject(titleFont_);
    NONCLIENTMETRICSW metrics{};
    metrics.cbSize = sizeof metrics;
    SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof metrics, &metrics, 0, static_cast<UINT>(dpi_));
    font_ = CreateFontIndirectW(&metrics.lfMessageFont);
    LOGFONTW title = metrics.lfMessageFont;
    title.lfHeight = MulDiv(title.lfHeight, 3, 2);
    title.lfWeight = FW_SEMIBOLD;
    titleFont_ = CreateFontIndirectW(&title);
    for (const HWND child : {purpose_, driversLabel_, drivers_, open_, panel_, startTick_, statusLine_, about_,
                             licenceButton_, openLog_, copyLog_}) {
        SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(font_), TRUE);
    }
    SendMessageW(title_, WM_SETFONT, reinterpret_cast<WPARAM>(titleFont_), TRUE);
    bars_.setLook(font_, dpi_);
    logo_.load(px(kLogoWidth));
    layOut();
    InvalidateRect(window_, nullptr, TRUE);
}

void Window::layOut() {
    RECT client{};
    GetClientRect(window_, &client);
    const int width = client.right;
    const int height = client.bottom;
    const int edge = px(kEdge);
    const int line = px(19);
    const int button = px(28);

    const auto place = [](HWND child, int x, int y, int w, int h) {
        SetWindowPos(child, nullptr, x, y, std::max(w, 0), std::max(h, 0), SWP_NOZORDER | SWP_NOACTIVATE);
    };
    place(title_, edge, px(10), width - 2 * edge, px(28));
    place(purpose_, edge, px(38), width - 2 * edge, line);

    const int top = px(68);
    const int bottom = height - px(kAboutHeight);  // the About part begins here
    const int left = px(kLeftWidth);
    const int tickTop = bottom - px(8) - line;
    const int buttonTop = tickTop - px(8) - button;
    place(driversLabel_, edge, top, left, line);
    place(drivers_, edge, top + line, left, buttonTop - px(8) - top - line);
    const int half = (left - px(8)) / 2;
    place(open_, edge, buttonTop, half, button);
    place(panel_, edge + half + px(8), buttonTop, half, button);
    place(startTick_, edge, tickTop, left, line);

    const int right = edge + left + px(16);
    const int statusHeight = 5 * line;
    place(statusLine_, right, top, width - right - edge, statusHeight);
    place(bars_.window(), right, top + statusHeight + px(4), width - right - edge,
          bottom - px(8) - top - statusHeight - px(4));

    const int aboutLeft = edge + px(kLogoWidth) + px(16);
    const int buttons = px(100);
    const int aboutTop = bottom + px(12);
    place(about_, aboutLeft, aboutTop, width - aboutLeft - buttons - edge - px(16), px(kAboutHeight) - px(18));
    const int buttonsLeft = width - edge - buttons;
    place(licenceButton_, buttonsLeft, aboutTop, buttons, button);
    place(openLog_, buttonsLeft, aboutTop + button + px(8), buttons, button);
    place(copyLog_, buttonsLeft, aboutTop + 2 * (button + px(8)), buttons, button);
}

void Window::paint() {
    PAINTSTRUCT paint{};
    const HDC to = BeginPaint(window_, &paint);
    RECT client{};
    GetClientRect(window_, &client);
    RECT rule{0, client.bottom - px(kAboutHeight), client.right, client.bottom};
    DrawEdge(to, &rule, EDGE_ETCHED, BF_TOP);
    logo_.draw(to, px(kEdge), client.bottom - px(kAboutHeight) + px(12));
    EndPaint(window_, &paint);
}

// --- what it shows ------------------------------------------------------------------

void Window::showWindow() {
    fillDrivers();
    SendMessageW(startTick_, BM_SETCHECK, autostart::isOn() ? BST_CHECKED : BST_UNCHECKED, 0);
    setIcon(true);
    ShowWindow(window_, IsIconic(window_) ? SW_RESTORE : SW_SHOW);
    SetForegroundWindow(window_);
    if (!GetFocus()) SetFocus(drivers_);
    SetTimer(window_, kLevelTimer, kLevelTime, nullptr);
    refresh();
}

// The program stays, but its window no longer keeps a driver open.
void Window::hideWindow() {
    KillTimer(window_, kLevelTimer);
    ShowWindow(window_, SW_HIDE);
    dismissed_.clear();
    server_->unshow();
    if (icon_ && !told_) {
        told_ = true;
        NOTIFYICONDATAW data{};
        data.cbSize = sizeof data;
        data.hWnd = window_;
        data.uID = 1;
        data.uFlags = NIF_INFO;
        data.dwInfoFlags = NIIF_INFO;
        lstrcpynW(data.szInfoTitle, APP_NAME_W, static_cast<int>(std::size(data.szInfoTitle)));
        lstrcpynW(data.szInfo, APP_NAME_W L" keeps running here for the programs that use it.",
                  static_cast<int>(std::size(data.szInfo)));
        Shell_NotifyIconW(NIM_MODIFY, &data);
    }
}

void Window::fillDrivers() {
    const std::wstring before = selected();
    std::vector<std::wstring> names;
    for (const std::string& name : core::RegistryDrivers().list().names) names.push_back(core::wide(name));

    // Only when something has changed: filling it anew would move the list under the user's hand.
    const auto count = static_cast<size_t>(std::max<LRESULT>(SendMessageW(drivers_, LB_GETCOUNT, 0, 0), 0));
    bool same = count == names.size();
    for (size_t i = 0; same && i < count; ++i) {
        std::wstring text(core::kLongestName + 1, L'\0');
        const LRESULT length = SendMessageW(drivers_, LB_GETTEXTLEN, i, 0);
        if (length < 0 || length > static_cast<LRESULT>(core::kLongestName)) return;
        SendMessageW(drivers_, LB_GETTEXT, i, reinterpret_cast<LPARAM>(text.data()));
        text.resize(static_cast<size_t>(length));
        same = text == names[i];
    }
    if (same) return;
    SendMessageW(drivers_, LB_RESETCONTENT, 0, 0);
    for (const std::wstring& name : names) {
        SendMessageW(drivers_, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name.c_str()));
    }
    const auto kept = std::find(names.begin(), names.end(), before);
    if (!names.empty()) {
        SendMessageW(drivers_, LB_SETCURSEL, kept == names.end() ? 0 : static_cast<WPARAM>(kept - names.begin()), 0);
    }
}

std::wstring Window::selected() const {
    const LRESULT index = SendMessageW(drivers_, LB_GETCURSEL, 0, 0);
    if (index == LB_ERR) return {};
    const LRESULT length = SendMessageW(drivers_, LB_GETTEXTLEN, static_cast<WPARAM>(index), 0);
    if (length <= 0) return {};
    std::wstring text(static_cast<size_t>(length) + 1, L'\0');
    SendMessageW(drivers_, LB_GETTEXT, static_cast<WPARAM>(index), reinterpret_cast<LPARAM>(text.data()));
    text.resize(static_cast<size_t>(length));
    return text;
}

void Window::refresh() {
    if (!server_) return;
    using Driver = core::Status::Driver;
    status_ = server_->status();
    const std::wstring name = core::wide(status_.name);
    const bool open = status_.driver == Driver::Open;
    if (status_.name.empty()) dismissed_.clear();

    // What another program has opened is shown too, unless the user has closed it here.
    if (IsWindowVisible(window_) && open && !status_.shown && name != dismissed_) {
        server_->show(status_.name);
    }

    if (open && status_.shown) {
        if (levels_ != status_.levels) {
            levels_ = status_.levels;
            if (status_.info.channels.empty()) {
                bars_.showNothing(L"This card has no inputs, so there is no level to show.");
            } else {
                bars_.show(status_.info, levels_);
            }
            const LRESULT index = SendMessageW(drivers_, LB_FINDSTRINGEXACT, static_cast<WPARAM>(-1),
                                               reinterpret_cast<LPARAM>(name.c_str()));
            if (index != LB_ERR) SendMessageW(drivers_, LB_SETCURSEL, static_cast<WPARAM>(index), 0);
        }
        notice_.clear();
    } else {
        levels_.reset();
        const bool none = SendMessageW(drivers_, LB_GETCOUNT, 0, 0) == 0;
        bars_.showNothing(
            open            ? L"The driver is open for other programs. Press Open to see its levels."
            : status_.shown ? L"The levels appear here as soon as the driver runs."
            : none          ? L"No driver is installed. The maker of a sound card offers its driver for download."
                            : L"Choose a driver and press Open. The levels of its inputs appear here.");
    }

    // The button closes what the window holds, unless another driver is chosen in the list.
    const std::wstring choice = selected();
    const bool closes = status_.shown && (choice.empty() || choice == name);
    setText(open_, closes ? L"&Close" : L"&Open");
    EnableWindow(open_, closes || !choice.empty());
    EnableWindow(panel_, open && status_.shown);
    setText(statusLine_, statusText());

    std::wstring tip = APP_NAME_W;
    if (open) tip += L": " + name;
    if (icon_ && tip != iconText_) {
        iconText_ = tip;
        setIcon(true);
    }
}

std::wstring Window::errorText() const {
    const std::wstring words = core::wide(status_.errorText);
    if (status_.errorCode == "other-driver") {
        return L"Other programs use \"" + core::wide(status_.errorDriver) + L"\". Only one driver can be open.";
    }
    if (status_.errorCode == "in-use") {
        return L"The driver does not start. Mostly another program has the sound card.\r\n" + words;
    }
    if (status_.errorCode == "unknown-driver") return L"This driver is no longer installed.";
    if (status_.errorCode == "no-panel") return L"This driver has no settings window.";
    if (status_.errorCode == "not-open") return {};
    return L"The driver could not be opened.\r\n" + words;
}

std::wstring Window::statusText() const {
    using Driver = core::Status::Driver;
    const std::wstring name = core::wide(status_.name);
    std::wstring text;
    if (!status_.errorCode.empty()) {
        text = errorText();
    } else if (!notice_.empty()) {
        text = notice_;
    }
    if (status_.driver == Driver::Open) {
        const core::DriverInfo& info = status_.info;
        // An error of the settings window stays above what is known of the driver.
        text += text.empty() ? L"" : L"\r\n";
        text += name + L": " + core::wide(core::json::number(info.rate)) + L" Hz\r\nBuffer " +
                withMilliseconds(info.frames, info.rate) + L", latency " + withMilliseconds(info.latency, info.rate);
    } else if (text.empty()) {
        switch (status_.driver) {
            case Driver::Opening: text = L"Opening " + name + L" ..."; break;
            case Driver::Closing: text = L"Closing the driver ..."; break;
            case Driver::Waiting:
                text = name + L" does not run at the moment.\r\nIt is tried again every three seconds.";
                break;
            default: text = L"No driver is open."; break;
        }
    }
    if (status_.driver == Driver::Open && status_.info.playable) {
        text += L"\r\nThe outputs are open. Programs that play: " + std::to_wstring(status_.playing);
    }
    text += L"\r\nPrograms connected: " + std::to_wstring(status_.readers);
    if (status_.readers > 0) text += L", using the driver: " + std::to_wstring(status_.using_);
    return text;
}

// --- what the user does -------------------------------------------------------------

void Window::pressOpen(bool onlyOpen) {
    const std::wstring choice = selected();
    const std::wstring name = core::wide(status_.name);
    if (status_.shown && (choice.empty() || choice == name)) {
        if (onlyOpen) return;
        dismissed_ = name;  // it may stay open for others
        server_->unshow();
        return;
    }
    if (choice.empty()) return;
    notice_.clear();
    dismissed_.clear();
    server_->show(core::narrow(choice));
}

void Window::pressStart() {
    const bool on = SendMessageW(startTick_, BM_GETCHECK, 0, 0) == BST_CHECKED;
    if (!autostart::set(on)) {
        MessageBoxW(window_, L"Windows did not take this setting.", APP_NAME_W, MB_OK | MB_ICONWARNING);
    }
    SendMessageW(startTick_, BM_SETCHECK, autostart::isOn() ? BST_CHECKED : BST_UNCHECKED, 0);
}

void Window::setIcon(bool there) {
    NOTIFYICONDATAW data{};
    data.cbSize = sizeof data;
    data.hWnd = window_;
    data.uID = 1;
    if (!there) {
        if (iconThere_) Shell_NotifyIconW(NIM_DELETE, &data);
        icon_ = false;
        iconThere_ = false;
        return;
    }
    icon_ = true;
    if (iconText_.empty()) iconText_ = APP_NAME_W;
    data.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    data.uCallbackMessage = kIcon;
    data.hIcon = static_cast<HICON>(LoadImageW(instance_, MAKEINTRESOURCEW(1), IMAGE_ICON,
                                               GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED));
    lstrcpynW(data.szTip, iconText_.c_str(), static_cast<int>(std::size(data.szTip)));
    if (iconThere_ && Shell_NotifyIconW(NIM_MODIFY, &data)) return;
    // Right after the user has logged on there may be no notification area yet. When there is
    // one, taskbarMessage() comes and it is tried again.
    iconThere_ = Shell_NotifyIconW(NIM_ADD, &data) != FALSE;
    data.uVersion = NOTIFYICON_VERSION_4;
    Shell_NotifyIconW(NIM_SETVERSION, &data);
}

void Window::iconMenu(int x, int y) {
    const HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, kMenuShow, L"&Open " APP_NAME_W);
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kMenuQuit, L"&Quit");
    SetMenuDefaultItem(menu, kMenuShow, FALSE);
    // Without these two a menu of the notification area does not close when it should.
    SetForegroundWindow(window_);
    const UINT flags = TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON |
                       (GetSystemMetrics(SM_MENUDROPALIGNMENT) ? TPM_RIGHTALIGN : TPM_LEFTALIGN);
    const int choice = TrackPopupMenuEx(menu, flags, x, y, window_, nullptr);
    PostMessageW(window_, WM_NULL, 0, 0);
    DestroyMenu(menu);
    if (choice == kMenuShow) showWindow();
    if (choice == kMenuQuit) quitByHand();
}

void Window::quitByHand() {
    const uint32_t users = server_->status().using_;
    if (users > 0) {
        const std::wstring question =
            (users == 1 ? std::wstring(L"A program is using the sound card.")
                        : std::to_wstring(users) + L" programs are using the sound card.") +
            L" The sound stops when " APP_NAME_W L" ends.\r\n\r\nQuit?";
        const int answer = MessageBoxW(IsWindowVisible(window_) ? window_.load() : nullptr, question.c_str(), APP_NAME_W,
                                       MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2 | MB_SETFOREGROUND);
        if (answer != IDYES) return;
    }
    DestroyWindow(window_);
}

void Window::openLog() {
    log_->flush(1000);
    const auto result = reinterpret_cast<INT_PTR>(
        ShellExecuteW(window_, L"open", log_->file().c_str(), nullptr, nullptr, SW_SHOWNORMAL));
    if (result <= 32) {
        MessageBoxW(window_, L"The log could not be opened.", APP_NAME_W, MB_OK | MB_ICONWARNING);
    }
}

void Window::copyLog() {
    const std::wstring text = core::wide(log_->text());
    const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    bool good = false;
    if (OpenClipboard(window_)) {
        EmptyClipboard();
        if (const HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes)) {
            if (void* to = GlobalLock(memory)) {
                std::memcpy(to, text.c_str(), bytes);
                GlobalUnlock(memory);
                good = SetClipboardData(CF_UNICODETEXT, memory) != nullptr;
            }
            if (!good) GlobalFree(memory);
        }
        CloseClipboard();
    }
    if (!good) MessageBoxW(window_, L"The log could not be copied.", APP_NAME_W, MB_OK | MB_ICONWARNING);
}

void Window::showLicence() {
    if (licence_) {
        SetForegroundWindow(licence_);
        return;
    }
    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof windowClass;
    windowClass.lpfnWndProc = licenceProcedure;
    windowClass.hInstance = instance_;
    windowClass.hIcon = reinterpret_cast<HICON>(GetClassLongPtrW(window_, GCLP_HICON));
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
    windowClass.lpszClassName = kLicenceClass;
    RegisterClassExW(&windowClass);

    std::string text;
    const HRSRC found = FindResourceW(nullptr, L"LICENCE", RT_RCDATA);
    const void* data = found ? LockResource(LoadResource(nullptr, found)) : nullptr;
    if (data) text.assign(static_cast<const char*>(data), SizeofResource(nullptr, found));
    std::string lines;
    for (const char c : text) {
        if (c == '\r') continue;
        if (c == '\n') lines += '\r';
        lines += c;
    }

    RECT place{};
    GetWindowRect(window_, &place);
    licence_ = CreateWindowExW(0, kLicenceClass, L"GNU General Public License, version 3",
                               WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME, place.left + px(40),
                               place.top + px(40), px(660), px(560), window_, nullptr, instance_, this);
    if (!licence_) return;
    const HWND words = CreateWindowExW(0, L"EDIT", nullptr,
                                       WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_TABSTOP | ES_MULTILINE | ES_READONLY,
                                       0, 0, 0, 0, licence_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(1)), instance_, nullptr);
    SendMessageW(words, EM_SETLIMITTEXT, 0, 0);
    SendMessageW(words, WM_SETFONT, reinterpret_cast<WPARAM>(font_), FALSE);
    SetWindowTextW(words, core::wide(lines).c_str());
    RECT client{};
    GetClientRect(licence_, &client);
    SendMessageW(licence_, WM_SIZE, SIZE_RESTORED, MAKELPARAM(client.right, client.bottom));
    ShowWindow(licence_, SW_SHOW);
    SetFocus(words);
}

LRESULT CALLBACK Window::licenceProcedure(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_NCCREATE) {
        SetWindowLongPtrW(window, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams));
    }
    auto* owner = reinterpret_cast<Window*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    switch (message) {
        case WM_SIZE: {
            const int edge = owner ? owner->px(8) : 8;
            SetWindowPos(GetDlgItem(window, 1), nullptr, edge, edge, std::max(LOWORD(l) - edge, 0),
                         std::max(HIWORD(l) - 2 * edge, 0), SWP_NOZORDER | SWP_NOACTIVATE);
            return 0;
        }
        case WM_COMMAND:
            if (LOWORD(w) == IDCANCEL) DestroyWindow(window);  // the Escape key
            return 0;
        case WM_CTLCOLORSTATIC:  // a read-only text is grey otherwise
            SetBkColor(reinterpret_cast<HDC>(w), GetSysColor(COLOR_WINDOW));
            SetTextColor(reinterpret_cast<HDC>(w), GetSysColor(COLOR_WINDOWTEXT));
            return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_WINDOW));
        case WM_DESTROY:
            if (owner) owner->licence_ = nullptr;
            return 0;
        default:
            return DefWindowProcW(window, message, w, l);
    }
}

// --- messages -----------------------------------------------------------------------

LRESULT CALLBACK Window::procedure(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_NCCREATE) {
        auto* self = static_cast<Window*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
        self->window_ = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    auto* self = reinterpret_cast<Window*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    return self ? self->handle(message, w, l) : DefWindowProcW(window, message, w, l);
}

LRESULT Window::handle(UINT message, WPARAM w, LPARAM l) {
    const HWND window = window_;
    if (message == showMessage()) {
        if (!server_) return 0;  // not running yet, or never: the other one goes on looking
        showWindow();
        return 1;
    }
    if (message == taskbarMessage()) {
        iconThere_ = false;
        if (icon_) setIcon(true);
        return 0;
    }
    switch (message) {
        case kServerChanged:
            refresh();
            return 0;
        case kIcon:
            switch (LOWORD(l)) {
                case NIN_SELECT:
                case NIN_KEYSELECT: showWindow(); break;
                case WM_CONTEXTMENU: iconMenu(GET_X_LPARAM(w), GET_Y_LPARAM(w)); break;
                default: break;
            }
            return 0;
        case WM_TIMER:
            if (w == kLevelTimer) bars_.update();
            if (w == kAloneTimer && server_ && !IsWindowVisible(window) && !autostart::isOn() &&
                server_->status().aloneFor(kStayAlone)) {
                DestroyWindow(window);
            }
            return 0;
        case WM_COMMAND:
            switch (LOWORD(w)) {
                case kDrivers:
                    if (HIWORD(w) == LBN_SELCHANGE) refresh();
                    if (HIWORD(w) == LBN_DBLCLK) pressOpen(true);
                    break;
                case kOpen: pressOpen(false); break;
                case kPanel: server_->panel(); break;
                case kStartTick: pressStart(); break;
                case kLicence: showLicence(); break;
                case kOpenLog: openLog(); break;
                case kCopyLog: copyLog(); break;
                default: break;
            }
            return 0;
        case DM_GETDEFID:  // the Enter key presses Open
            return MAKELRESULT(kOpen, DC_HASDEFID);
        case WM_ACTIVATE:
            // A driver may have been installed meanwhile.
            if (LOWORD(w) != WA_INACTIVE && server_ && IsWindowVisible(window)) {
                fillDrivers();
                refresh();
            }
            break;
        case WM_MOUSEWHEEL:
            return SendMessageW(bars_.window(), message, w, l);
        case WM_SIZE:
            if (w != SIZE_MINIMIZED) {
                layOut();
                InvalidateRect(window, nullptr, TRUE);
            }
            return 0;
        case WM_GETMINMAXINFO: {
            auto* info = reinterpret_cast<MINMAXINFO*>(l);
            RECT least{0, 0, px(kLeastWidth), px(kLeastHeight)};
            AdjustWindowRectExForDpi(&least, WS_OVERLAPPEDWINDOW, FALSE, 0, static_cast<UINT>(dpi_));
            info->ptMinTrackSize.x = least.right - least.left;
            info->ptMinTrackSize.y = least.bottom - least.top;
            return 0;
        }
        case WM_DPICHANGED: {
            dpi_ = HIWORD(w);
            const auto* place = reinterpret_cast<const RECT*>(l);
            SetWindowPos(window, nullptr, place->left, place->top, place->right - place->left,
                         place->bottom - place->top, SWP_NOZORDER | SWP_NOACTIVATE);
            setLook();
            return 0;
        }
        case WM_PAINT:
            paint();
            return 0;
        case WM_CLOSE: {
            const bool stays = start_ == Start::Serve || autostart::isOn() || server_->status().readers > 0;
            if (stays) {
                hideWindow();
            } else {
                DestroyWindow(window);
            }
            return 0;
        }
        case WM_ENDSESSION:
            if (w && server_) server_->stop();  // after this message Windows may end the process
            return 0;
        case WM_DESTROY:
            setIcon(false);
            window_ = nullptr;
            PostQuitMessage(0);
            return 0;
        default:
            break;
    }
    return DefWindowProcW(window, message, w, l);
}

}  // namespace app
