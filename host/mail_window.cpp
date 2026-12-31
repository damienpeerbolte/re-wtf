#include "mail_window.h"

#include <dwmapi.h>

#include <map>

namespace {
    constexpr wchar_t kClass[] = L"mailcreact-mail";
    std::map<HWND, std::unique_ptr<MailView>> windows; // main thread only

    void fit(HWND window) {
        const auto found = windows.find(window);
        if (found == windows.end() || !found->second) return;
        RECT area{};
        GetClientRect(window, &area);
        found->second->place({0, 0, area.right, area.bottom}, {});
        found->second->setVisible(!IsIconic(window));
    }

    LRESULT CALLBACK handle(HWND window, UINT message, WPARAM w, LPARAM l) {
        if (message == WM_SIZE) fit(window);
        if (message == WM_CLOSE) {
            windows.erase(window); // the view first: it lives in this window
            DestroyWindow(window);
            return 0;
        }
        return DefWindowProcW(window, message, w, l);
    }
}

void MailWindow::open(std::string_view dataDir, const std::wstring &title, std::string html, bool allowImages) {
    static const ATOM type = [] {
        WNDCLASSEXW info{};
        info.cbSize = sizeof(info);
        info.lpfnWndProc = handle;
        info.hInstance = GetModuleHandleW(nullptr);
        info.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        info.hbrBackground = static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH));
        info.lpszClassName = kClass;
        return RegisterClassExW(&info);
    }();
    if (!type) return;
    const UINT dpi = GetDpiForSystem();
    const HWND window = CreateWindowExW(0, kClass, title.c_str(), WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT,
                                        MulDiv(820, dpi, 96), MulDiv(720, dpi, 96), nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!window) return;
    const BOOL dark = TRUE;
    DwmSetWindowAttribute(window, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    MailView::Events events;
    events.ready = [](bool, const std::string &) {};
    events.key = [window](const web::Key &key) {
        if (key.name == "Escape") PostMessageW(window, WM_CLOSE, 0, 0);
    };
    events.focused = [] {};
    events.blockedImages = [](int) {};
    events.link = [](const std::string &) {};
    auto &view = windows[window] = std::make_unique<MailView>(window, dataDir, std::move(events));
    ShowWindow(window, SW_SHOWNORMAL);
    fit(window);
    // Where a link goes is in its hint; asking first needs the main window.
    view->show(html, allowImages, false);
}

void MailWindow::closeAll() {
    while (!windows.empty()) SendMessageW(windows.begin()->first, WM_CLOSE, 0, 0);
}
