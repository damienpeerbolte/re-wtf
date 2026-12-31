#include "shell.h"

#include "mail/text.h"
#include "resources.h"

#include <propvarutil.h>
#include <shellapi.h>
#include <shobjidl_core.h>

#include <winrt/Windows.Data.Xml.Dom.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.UI.Notifications.h>

#include <algorithm>
#include <deque>
#include <filesystem>

using winrt::Windows::Data::Json::JsonObject;
using winrt::Windows::Data::Json::JsonValue;
namespace toasts = winrt::Windows::UI::Notifications;

namespace {
    constexpr UINT kTrayMessage = WM_APP + 1;
    constexpr ULONG_PTR kMailto = 0x6d61696c;
    constexpr DWORD kLongestAddress = 64 * 1024;
    constexpr size_t kKept = 20; // notifications that can still be clicked
    enum Command { kOpen = 1, kWrite, kQuit };

    constexpr wchar_t kTitle[] = L"RE:WTF"; // what people see; `name` only tells copies of the app apart

    std::wstring className(const std::wstring &name) { return name + L"-shell"; }

    bool setValue(const std::wstring &key, const wchar_t *name, const std::wstring &value) {
        return RegSetKeyValueW(HKEY_CURRENT_USER, key.c_str(), name, REG_SZ, value.c_str(), DWORD((value.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
    }

    // Empty when Windows does not tell.
    std::wstring programPath() {
        wchar_t path[MAX_PATH * 4];
        const DWORD size = GetModuleFileNameW(nullptr, path, DWORD(std::size(path)));
        return size && size < std::size(path) ? std::wstring(path, size) : std::wstring();
    }

    // The white glyph can't be seen on a light taskbar, so that one gets the icon with a tile behind it.
    HICON trayIcon() {
        DWORD light = 0, size = sizeof(light);
        RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"SystemUsesLightTheme",
                     RRF_RT_REG_DWORD, nullptr, &light, &size);
        const UINT dpi = GetDpiForSystem();
        return static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(light ? IDI_APP : IDI_TRAY), IMAGE_ICON,
                                             GetSystemMetricsForDpi(SM_CXSMICON, dpi), GetSystemMetricsForDpi(SM_CYSMICON, dpi), 0));
    }

    // A round badge with the number in it.
    HICON counterIcon(int count) {
        constexpr int kSize = 32;
        BITMAPV5HEADER header{};
        header.bV5Size = sizeof(header);
        header.bV5Width = kSize;
        header.bV5Height = -kSize;
        header.bV5Planes = 1;
        header.bV5BitCount = 32;
        header.bV5Compression = BI_BITFIELDS;
        header.bV5RedMask = 0xff0000;
        header.bV5GreenMask = 0xff00;
        header.bV5BlueMask = 0xff;
        header.bV5AlphaMask = 0xff000000;
        void *bits = nullptr;
        const HDC screen = GetDC(nullptr), dc = CreateCompatibleDC(screen);
        const HBITMAP color = CreateDIBSection(screen, reinterpret_cast<BITMAPINFO *>(&header), DIB_RGB_COLORS, &bits, nullptr, 0);
        const HBITMAP mask = CreateBitmap(kSize, kSize, 1, 1, nullptr);
        HICON icon = nullptr;
        if (color && mask && bits) {
            const HGDIOBJ old = SelectObject(dc, color);
            const std::wstring text = count > 99 ? L"99" : std::to_wstring(count);
            const HFONT font = CreateFontW(text.size() > 1 ? -19 : -23, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, L"Segoe UI");
            const HGDIOBJ oldFont = SelectObject(dc, font);
            RECT area{0, 0, kSize, kSize};
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, RGB(255, 255, 255));
            DrawTextW(dc, text.c_str(), -1, &area, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            GdiFlush();
            // The white text is how much of the pixel is text; the rest becomes the disc.
            auto *pixels = static_cast<DWORD *>(bits);
            for (int y = 0; y < kSize; ++y) {
                for (int x = 0; x < kSize; ++x) {
                    DWORD &pixel = pixels[y * kSize + x];
                    const int dx = 2 * x + 1 - kSize, dy = 2 * y + 1 - kSize;
                    const DWORD ink = pixel & 0xff;
                    const auto mix = [ink](DWORD back) { return (back * (255 - ink)) / 255; }; // black on pink
                    pixel = dx * dx + dy * dy > kSize * kSize ? 0 : 0xff000000 | mix(0xff) << 16 | mix(0x2e) << 8 | mix(0x88);
                }
            }
            SelectObject(dc, oldFont);
            DeleteObject(font);
            SelectObject(dc, old);
            ICONINFO info{TRUE, 0, 0, mask, color};
            icon = CreateIconIndirect(&info);
        }
        DeleteObject(color);
        DeleteObject(mask);
        DeleteDC(dc);
        ReleaseDC(nullptr, screen);
        return icon;
    }
}

struct Shell::Impl {
    HWND window = nullptr, own = nullptr;
    std::wstring name, open, write, quit;
    std::function<void(std::string)> push;
    std::function<void(std::function<void()>)> post;
    bool tray = false, quitting = false;
    UINT taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    winrt::com_ptr<ITaskbarList3> taskbar;
    std::deque<toasts::ToastNotification> shown;

    void send(const wchar_t *type, const wchar_t *field = nullptr, const std::wstring &value = {}) {
        JsonObject message;
        message.SetNamedValue(L"type", JsonValue::CreateStringValue(type));
        if (field) message.SetNamedValue(field, JsonValue::CreateStringValue(value));
        push(winrt::to_string(message.Stringify()));
    }

    void showWindow() {
        ShowWindow(window, IsIconic(window) ? SW_RESTORE : SW_SHOW);
        SetForegroundWindow(window);
    }

    NOTIFYICONDATAW trayData() const {
        NOTIFYICONDATAW data{};
        data.cbSize = sizeof(data);
        data.hWnd = own;
        data.uID = 1;
        return data;
    }

    void addTray() {
        NOTIFYICONDATAW data = trayData();
        data.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP | NIF_SHOWTIP;
        data.uCallbackMessage = kTrayMessage;
        data.hIcon = trayIcon();
        wcsncpy_s(data.szTip, kTitle, _TRUNCATE);
        Shell_NotifyIconW(NIM_ADD, &data);
        DestroyIcon(data.hIcon); // Windows keeps its own copy
        data.uVersion = NOTIFYICON_VERSION_4;
        Shell_NotifyIconW(NIM_SETVERSION, &data);
    }

    void refreshTray() {
        NOTIFYICONDATAW data = trayData();
        data.uFlags = NIF_ICON;
        data.hIcon = trayIcon();
        Shell_NotifyIconW(NIM_MODIFY, &data);
        DestroyIcon(data.hIcon);
    }

    void menu(int x, int y) {
        const HMENU menu = CreatePopupMenu();
        AppendMenuW(menu, MF_STRING, kOpen, open.c_str());
        AppendMenuW(menu, MF_STRING, kWrite, write.c_str());
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, kQuit, quit.c_str());
        SetForegroundWindow(own); // otherwise the menu stays when the user clicks elsewhere
        const int chosen = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, x, y, 0, own, nullptr);
        DestroyMenu(menu);
        if (chosen == kOpen || chosen == kWrite) showWindow();
        if (chosen == kWrite) send(L"shell/write");
        if (chosen == kQuit) {
            quitting = true;
            PostMessageW(window, WM_CLOSE, 0, 0);
        }
    }

    static LRESULT CALLBACK handle(HWND own, UINT message, WPARAM w, LPARAM l) {
        auto *self = reinterpret_cast<Impl *>(GetWindowLongPtrW(own, GWLP_USERDATA));
        if (!self) return DefWindowProcW(own, message, w, l);
        if (message == kTrayMessage) {
            if (LOWORD(l) == NIN_SELECT || LOWORD(l) == NIN_KEYSELECT) self->showWindow();
            if (LOWORD(l) == WM_CONTEXTMENU) self->menu(short(LOWORD(w)), short(HIWORD(w)));
            return 0;
        }
        if (message == self->taskbarCreated && self->tray) self->addTray(); // Explorer was restarted
        if (message == WM_SETTINGCHANGE && self->tray && l && wcscmp(reinterpret_cast<const wchar_t *>(l), L"ImmersiveColorSet") == 0) {
            self->refreshTray(); // the taskbar can have become light or dark
        }
        if (message == WM_COPYDATA) {
            const auto *data = reinterpret_cast<const COPYDATASTRUCT *>(l);
            if (data->dwData != kMailto || data->cbData > kLongestAddress) return FALSE;
            const std::wstring address(static_cast<const wchar_t *>(data->lpData), data->cbData / sizeof(wchar_t));
            self->showWindow();
            // Any program can send this, so it opens a draft at most.
            if (text::startsWithNoCase(text::narrow(address), "mailto:")) self->send(L"shell/mailto", L"url", address);
            return TRUE;
        }
        return DefWindowProcW(own, message, w, l);
    }
};

Shell::Shell(HWND window, const std::wstring &name, std::function<void(std::string)> push, std::function<void(std::function<void()>)> post)
    : impl_(std::make_shared<Impl>()) {
    impl_->window = window;
    impl_->name = name;
    impl_->push = std::move(push);
    impl_->post = std::move(post);
    WNDCLASSEXW type{};
    type.cbSize = sizeof(type);
    type.lpfnWndProc = Impl::handle;
    type.hInstance = GetModuleHandleW(nullptr);
    const std::wstring typeName = className(name);
    type.lpszClassName = typeName.c_str();
    RegisterClassExW(&type);
    impl_->own = CreateWindowExW(WS_EX_TOOLWINDOW, typeName.c_str(), L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, type.hInstance, nullptr);
    SetWindowLongPtrW(impl_->own, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(impl_.get()));
    if (SUCCEEDED(CoCreateInstance(CLSID_TaskbarList, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(impl_->taskbar.put())))) impl_->taskbar->HrInit();
}

Shell::~Shell() {
    if (impl_->tray) {
        NOTIFYICONDATAW data = impl_->trayData();
        Shell_NotifyIconW(NIM_DELETE, &data);
    }
    SetWindowLongPtrW(impl_->own, GWLP_USERDATA, 0);
    DestroyWindow(impl_->own);
}

void Shell::setTray(bool on, const std::wstring &open, const std::wstring &write, const std::wstring &quit) {
    impl_->open = open;
    impl_->write = write;
    impl_->quit = quit;
    if (on == impl_->tray) return;
    impl_->tray = on;
    if (on) return impl_->addTray();
    NOTIFYICONDATAW data = impl_->trayData();
    Shell_NotifyIconW(NIM_DELETE, &data);
    if (!IsWindowVisible(impl_->window)) impl_->showWindow();
}

void Shell::setCounter(int count) {
    if (!impl_->taskbar) return;
    const HICON icon = count > 0 ? counterIcon(count) : nullptr;
    impl_->taskbar->SetOverlayIcon(impl_->window, icon, count > 0 ? std::to_wstring(count).c_str() : L"");
    if (icon) DestroyIcon(icon);
}

void Shell::notify(const JsonObject &message) {
    try {
        const std::wstring key = L"Software\\Classes\\AppUserModelId\\" + impl_->name;
        setValue(key, L"DisplayName", kTitle);
        setValue(key, L"IconUri", (std::filesystem::path(programPath()).parent_path() / L"ui" / L"app-icon.png").wstring());

        winrt::Windows::Data::Xml::Dom::XmlDocument page;
        page.LoadXml(L"<toast><visual><binding template='ToastGeneric'/></visual><actions/></toast>");
        const winrt::hstring id = message.GetNamedString(L"id");
        page.DocumentElement().SetAttribute(L"launch", L"open|" + id);
        const auto binding = page.SelectSingleNode(L"//binding");
        for (const wchar_t *line: {L"title", L"text", L"detail"}) {
            const winrt::hstring value = message.GetNamedString(line, L"");
            if (value.empty()) continue;
            const auto element = page.CreateElement(L"text");
            element.InnerText(value); // escapes; the text comes from a mail
            binding.AppendChild(element);
        }
        for (const auto &item: message.GetNamedArray(L"actions")) {
            const auto element = page.CreateElement(L"action");
            element.SetAttribute(L"content", item.GetObject().GetNamedString(L"label"));
            element.SetAttribute(L"arguments", item.GetObject().GetNamedString(L"id") + L"|" + id);
            element.SetAttribute(L"activationType", L"foreground");
            page.SelectSingleNode(L"//actions").AppendChild(element);
        }
        if (message.GetNamedBoolean(L"silent", false)) {
            const auto audio = page.CreateElement(L"audio");
            audio.SetAttribute(L"silent", L"true");
            page.DocumentElement().AppendChild(audio);
        }
        toasts::ToastNotification toast(page);
        toast.Activated([weak = std::weak_ptr(impl_), post = impl_->post](const auto &, const winrt::Windows::Foundation::IInspectable &detail) {
            const auto clicked = detail.try_as<toasts::ToastActivatedEventArgs>();
            if (!clicked) return;
            post([weak, chosen = std::wstring(clicked.Arguments())] { // this is another thread
                const auto self = weak.lock();
                if (!self) return;
                const size_t split = chosen.find(L'|');
                if (split == std::wstring::npos) return;
                const std::wstring action = chosen.substr(0, split);
                if (action == L"open" || action == L"reply") self->showWindow();
                JsonObject event;
                event.SetNamedValue(L"type", JsonValue::CreateStringValue(L"shell/clicked"));
                event.SetNamedValue(L"action", JsonValue::CreateStringValue(action));
                event.SetNamedValue(L"id", JsonValue::CreateStringValue(chosen.substr(split + 1)));
                self->push(winrt::to_string(event.Stringify()));
            });
        });
        toasts::ToastNotificationManager::CreateToastNotifier(impl_->name).Show(toast);
        impl_->shown.push_back(toast);
        if (impl_->shown.size() > kKept) impl_->shown.pop_front();
    } catch (const winrt::hresult_error &) {} // notifications can be off in Windows
}

bool Shell::staysOnClose() const { return impl_->tray && !impl_->quitting; }

void Shell::showWindow() { impl_->showWindow(); }

bool Shell::handOver(const std::wstring &name, const std::wstring &mailto) {
    const HWND other = FindWindowW(className(name).c_str(), nullptr);
    if (!other) return false;
    DWORD process = 0;
    GetWindowThreadProcessId(other, &process);
    AllowSetForegroundWindow(process);
    COPYDATASTRUCT data{kMailto, DWORD(std::min<size_t>(mailto.size() * sizeof(wchar_t), kLongestAddress)), const_cast<wchar_t *>(mailto.data())};
    DWORD_PTR result = 0;
    return SendMessageTimeoutW(other, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&data), SMTO_ABORTIFHUNG, 5000, &result) != 0;
}

bool Shell::offerForMail(const std::wstring &name) {
    const std::wstring program = programPath();
    if (program.empty()) return false;
    const std::wstring type = name + L".mailto", client = L"Software\\Clients\\Mail\\" + name, able = client + L"\\Capabilities";
    const std::wstring command = L"\"" + program + L"\" \"%1\"";
    const bool written = setValue(L"Software\\Classes\\" + type, nullptr, L"URL:MailTo") && setValue(L"Software\\Classes\\" + type, L"URL Protocol", L"") &&
                         setValue(L"Software\\Classes\\" + type + L"\\shell\\open\\command", nullptr, command) &&
                         setValue(client, nullptr, kTitle) && setValue(client + L"\\shell\\open\\command", nullptr, L"\"" + program + L"\"") &&
                         setValue(able, L"ApplicationName", kTitle) && setValue(able, L"ApplicationDescription", kTitle) &&
                         setValue(able, L"ApplicationIcon", program + L",0") &&
                         setValue(able + L"\\URLAssociations", L"mailto", type) && setValue(L"Software\\RegisteredApplications", name.c_str(), able);
    if (!written) return false;
    ShellExecuteW(nullptr, L"open", (L"ms-settings:defaultapps?registeredAppUser=" + name).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    return true;
}
