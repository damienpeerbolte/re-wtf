#pragma once

#include <windows.h>

#include <objbase.h>

#include <string>
#include <string_view>
#include <vector>

// What the mail view and the editor share. Both are WebView2 windows on top of the UI.
namespace web {
    struct Rect {
        int x = 0, y = 0, width = 0, height = 0;
    };

    struct Key {
        std::string name; // DOM KeyboardEvent.key
        bool ctrl = false;
        bool shift = false;
    };

    struct MenuItem {
        int id = 0;
        std::string name; // "copy", "paste"...
        bool enabled = false;
    };

    struct MenuRequest {
        int token = 0;
        POINT at{}; // physical pixels in the parent's client area
        bool editable = false;
        bool selection = false;
        std::string link;
        std::vector<MenuItem> items;
        std::vector<std::string> suggestions; // for the misspelled word that is selected
    };

    struct TaskString {
        wchar_t *raw = nullptr;
        ~TaskString() { CoTaskMemFree(raw); }
        std::wstring_view view() const { return raw ? std::wstring_view(raw) : std::wstring_view(); }
    };

    bool startsWithNoCase(std::wstring_view text, std::wstring_view prefix);
    bool isRemote(std::wstring_view url); // http or https
    std::string keyName(UINT key); // empty for keys that are not shortcuts
    HWND createContainer(HWND parent);
    // Physical pixels in the parent's client area; the holes stay free for the UI.
    void place(HWND container, const Rect &area, const std::vector<Rect> &holes);
}
