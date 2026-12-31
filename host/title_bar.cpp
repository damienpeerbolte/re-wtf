#include "title_bar.h"

#include <windows.h>
#include <windowsx.h>

#include <commctrl.h>

#include <algorithm>
#include <utility>

namespace {
    constexpr UINT_PTR kSubclassId = 1;

    // Thickness of the invisible edge that resizes a window.
    int resizeBorder(HWND window) {
        const UINT dpi = GetDpiForWindow(window);
        return GetSystemMetricsForDpi(SM_CYSIZEFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
    }

    POINT clientPoint(HWND window, LPARAM screen) {
        POINT point{GET_X_LPARAM(screen), GET_Y_LPARAM(screen)};
        ScreenToClient(window, &point);
        return point;
    }

    void reframe(HWND window) {
        SetWindowPos(window, nullptr, 0, 0, 0, 0,
                     SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
}

struct TitleBar::Proc {
    static LRESULT CALLBACK handle(HWND window, UINT message, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR self) {
        TitleBar &bar = *reinterpret_cast<TitleBar *>(self);
        switch (message) {
            case WM_NCCALCSIZE:
                if (wp) return removeCaption(window, wp, lp);
                break;
            case WM_NCHITTEST: return hitTest(bar, wp, lp);
            case WM_NCMOUSEMOVE:
                if (wp == HTMAXBUTTON) {
                    trackLeave(bar);
                    const POINT point = clientPoint(window, lp);
                    bar.events_.move(point.x, point.y);
                    return 0;
                }
                leave(bar);
                break;
            case WM_NCMOUSELEAVE: leave(bar); break;
            case WM_NCLBUTTONDOWN:
            case WM_NCLBUTTONDBLCLK:
            case WM_NCLBUTTONUP:
                if (wp == HTMAXBUTTON) {
                    const POINT point = clientPoint(window, lp);
                    bar.events_.button(point.x, point.y, message != WM_NCLBUTTONUP);
                    return 0;
                }
                break;
            default: break;
        }
        return DefSubclassProc(window, message, wp, lp);
    }

    // Keeps the other edges, so Windows still resizes there and draws the shadow.
    static LRESULT removeCaption(HWND window, WPARAM wp, LPARAM lp) {
        RECT &client = reinterpret_cast<NCCALCSIZE_PARAMS *>(lp)->rgrc[0];
        const LONG top = client.top;
        const LRESULT result = DefSubclassProc(window, WM_NCCALCSIZE, wp, lp);
        // A maximized window sticks out of the screen by its resize border.
        client.top = top + (IsZoomed(window) ? resizeBorder(window) : 0);
        return result;
    }

    static LRESULT hitTest(const TitleBar &bar, WPARAM wp, LPARAM lp) {
        const HWND window = bar.window_;
        const LRESULT result = DefSubclassProc(window, WM_NCHITTEST, wp, lp);
        if (result != HTCLIENT) return result;

        const POINT point = clientPoint(window, lp);
        if (!IsZoomed(window) && point.y < resizeBorder(window)) return HTTOP;
        const auto hit = [&](const Rect &rect) { return rect.contains(point.x, point.y); };
        if (hit(bar.areas_.maximize)) return HTMAXBUTTON;
        if (hit(bar.areas_.bar) && std::ranges::none_of(bar.areas_.controls, hit)) return HTCAPTION;
        return HTCLIENT;
    }

    static void trackLeave(TitleBar &bar) {
        if (bar.tracking_) return;
        TRACKMOUSEEVENT track{sizeof track, TME_LEAVE | TME_NONCLIENT, bar.window_, 0};
        bar.tracking_ = TrackMouseEvent(&track);
    }

    static void leave(TitleBar &bar) {
        if (!std::exchange(bar.tracking_, false)) return;
        bar.events_.leave();
    }
};

TitleBar::TitleBar(HWND window, Events events) : window_(window), events_(std::move(events)) {
    SetWindowSubclass(window_, Proc::handle, kSubclassId, reinterpret_cast<DWORD_PTR>(this));
    reframe(window_);
}

TitleBar::~TitleBar() {
    RemoveWindowSubclass(window_, Proc::handle, kSubclassId);
}
