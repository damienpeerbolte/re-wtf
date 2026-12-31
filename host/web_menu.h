#pragma once

#include "web_common.h"

#include <WebView2.h>
#include <wrl.h>

#include <functional>

// The right-click menu of a web view, drawn by the UI instead of by WebView2.
namespace web {
    class ContextMenu {
    public:
        // Without `show` there is no menu at all, and never WebView2's own.
        HRESULT attach(ICoreWebView2 *page, ICoreWebView2Controller *controller, HWND container, std::function<void(MenuRequest)> show);
        // id: one of the items that were shown, or -1 to close. An old token does nothing.
        void answer(int token, int id);
        void close();

    private:
        HRESULT requested(ICoreWebView2ContextMenuRequestedEventArgs *args);

        Microsoft::WRL::ComPtr<ICoreWebView2Controller> controller_;
        Microsoft::WRL::ComPtr<ICoreWebView2ContextMenuRequestedEventArgs> args_;
        Microsoft::WRL::ComPtr<ICoreWebView2Deferral> deferral_;
        std::function<void(MenuRequest)> show_;
        std::vector<int> offered_;
        HWND container_ = nullptr;
        int token_ = 0;
    };
}
