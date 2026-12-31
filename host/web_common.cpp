#include "web_common.h"

#include <algorithm>
#include <format>

namespace {
    constexpr wchar_t kWindowClass[] = L"mailcreact.WebView";
}

namespace web {
    bool startsWithNoCase(std::wstring_view text, std::wstring_view prefix) {
        return text.size() >= prefix.size() &&
               CompareStringOrdinal(text.data(), int(prefix.size()), prefix.data(), int(prefix.size()), TRUE) ==
                   CSTR_EQUAL;
    }

    bool isRemote(std::wstring_view url) {
        return startsWithNoCase(url, L"http://") || startsWithNoCase(url, L"https://");
    }

    std::string keyName(UINT key) {
        if ((key >= 'A' && key <= 'Z') || (key >= '0' && key <= '9')) {
            return std::string(1, char(key >= 'A' ? key + ('a' - 'A') : key));
        }
        if (key >= VK_F1 && key <= VK_F12) return std::format("F{}", key - VK_F1 + 1);
        switch (key) {
            case VK_ESCAPE: return "Escape";
            case VK_DELETE: return "Delete";
            case VK_INSERT: return "Insert";
            case VK_OEM_COMMA: return ",";
            default: return {};
        }
    }

    HWND createContainer(HWND parent) {
        WNDCLASSW cls{};
        cls.lpfnWndProc = DefWindowProcW;
        cls.hInstance = GetModuleHandleW(nullptr);
        cls.lpszClassName = kWindowClass;
        cls.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
        RegisterClassW(&cls); // fails harmlessly when already registered
        return CreateWindowExW(0, kWindowClass, L"", WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS, 0, 0, 0, 0, parent,
                               nullptr, cls.hInstance, nullptr);
    }

    void place(HWND container, const Rect &area, const std::vector<Rect> &holes) {
        const int width = std::max(area.width, 0);
        const int height = std::max(area.height, 0);
        SetWindowPos(container, HWND_TOP, area.x, area.y, width, height, SWP_NOACTIVATE);

        HRGN region = nullptr; // null shows the whole window
        if (!holes.empty()) {
            region = CreateRectRgn(0, 0, width, height);
            for (const Rect &hole: holes) {
                const int left = hole.x - area.x;
                const int top = hole.y - area.y;
                HRGN cut = CreateRectRgn(left, top, left + hole.width, top + hole.height);
                CombineRgn(region, region, cut, RGN_DIFF);
                DeleteObject(cut);
            }
        }
        SetWindowRgn(container, region, TRUE); // takes ownership of the region
    }
}
