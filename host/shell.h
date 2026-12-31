#pragma once

#include <windows.h>

#include <winrt/Windows.Data.Json.h>

#include <functional>
#include <memory>
#include <string>

// What Windows shows outside the window: notifications, the icon near the clock and the counter on the taskbar.
// Use from the main thread only.
class Shell {
public:
    // `push` gets events for the UI, on the main thread; `post` runs work there.
    Shell(HWND window, const std::wstring &name, std::function<void(std::string)> push, std::function<void(std::function<void()>)> post);
    ~Shell();

    Shell(const Shell &) = delete;
    Shell &operator=(const Shell &) = delete;

    void setTray(bool on, const std::wstring &open, const std::wstring &write, const std::wstring &quit);
    void setCounter(int count);
    void notify(const winrt::Windows::Data::Json::JsonObject &message);
    // Closing the window hides it while the icon is there, until the user quits from the icon.
    bool staysOnClose() const;
    void showWindow();

    // Hands an address (or nothing) to a copy that already runs. False when there is none.
    static bool handOver(const std::wstring &name, const std::wstring &mailto);
    // Lets Windows offer this app for mail, and opens its settings; only the user can make the choice there.
    static bool offerForMail(const std::wstring &name);

private:
    struct Impl;
    std::shared_ptr<Impl> impl_; // shared: notifications can outlive this object
};
