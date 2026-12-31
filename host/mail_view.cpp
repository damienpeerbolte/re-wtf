#include "mail_view.h"
#include "web_menu.h"

#include <windows.h>

#include <ole2.h>
#include <WebView2.h>
#include <WebView2EnvironmentOptions.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <wrl.h>

#include <winrt/base.h>

#include <algorithm>
#include <array>
#include <format>

using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;
using web::isRemote;
using web::keyName;
using web::startsWithNoCase;
using web::TaskString;

namespace {
    constexpr int kHttpForbidden = 403;
    // The mail is served from memory under this address; ".invalid" can never exist on a network.
    constexpr wchar_t kMailUrl[] = L"https://mail.invalid/";

    // Goes before the mail, so nothing in the mail can loosen it.
    std::wstring securityHead(bool allowRemoteImages) {
        return std::format(L"<!doctype html><meta charset=\"utf-8\">"
                           L"<meta http-equiv=\"Content-Security-Policy\" content=\"default-src 'none'; "
                           L"img-src data:{}; style-src 'unsafe-inline'; font-src data:; form-action 'none'\">"
                           L"<meta name=\"referrer\" content=\"no-referrer\">",
                           allowRemoteImages ? L" https: http:" : L"");
    }

    int countRemoteImages(std::wstring_view html) {
        int count = 0;
        for (size_t at = html.find(L"<img"); at != std::wstring_view::npos; at = html.find(L"<img", at + 1)) {
            const std::wstring_view tag = html.substr(at, html.find(L'>', at) - at);
            if (tag.find(L"http://") != std::wstring_view::npos || tag.find(L"https://") != std::wstring_view::npos) {
                ++count;
            }
        }
        return count;
    }

    // Copy, select all and similar stay with the mail itself.
    bool belongsToMail(UINT key, bool ctrl) {
        constexpr std::array kOwn{UINT('A'), UINT('C'), UINT('V'), UINT('X')};
        return ctrl && std::ranges::find(kOwn, key) != kOwn.end();
    }
}

bool openExternal(std::wstring_view url) {
    if (!isRemote(url) && !startsWithNoCase(url, L"mailto:")) return false;
    const std::wstring target(url);
    return reinterpret_cast<INT_PTR>(
               ShellExecuteW(nullptr, L"open", target.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) > 32;
}

struct MailView::Impl : std::enable_shared_from_this<MailView::Impl> {
    HWND parent = nullptr;
    HWND container = nullptr;
    Events events;
    ComPtr<ICoreWebView2Environment> environment;
    ComPtr<ICoreWebView2Controller> controller;
    ComPtr<ICoreWebView2> page;
    web::ContextMenu menu;
    std::wstring html;
    bool wantsVisible = false;
    bool allowRemoteImages = false;
    bool askLinks = false;
    std::wstring mailUrl; // of the mail now shown
    int shown = 0;
    bool ownNavigation = false;
    bool closed = false;

    void start(const std::wstring &dataDir) {
        auto self = shared_from_this();
        const HRESULT hr = CreateCoreWebView2EnvironmentWithOptions(
            nullptr, dataDir.c_str(), nullptr,
            Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
                [self](HRESULT result, ICoreWebView2Environment *env) -> HRESULT {
                    if (self->closed) return S_OK;
                    if (FAILED(result) || !env) return self->fail(result);
                    self->environment = env;
                    return self->createController();
                })
                .Get());
        if (FAILED(hr)) fail(hr);
    }

    HRESULT fail(HRESULT hr) {
        events.ready(false, std::format("WebView2 0x{:08X}", static_cast<unsigned>(hr)));
        return S_OK;
    }

    HRESULT createController() {
        ComPtr<ICoreWebView2Environment10> env10;
        ComPtr<ICoreWebView2ControllerOptions> options;
        HRESULT hr = environment.As(&env10);
        if (SUCCEEDED(hr)) hr = env10->CreateCoreWebView2ControllerOptions(&options);
        if (FAILED(hr)) return fail(hr);
        options->put_IsInPrivateModeEnabled(TRUE); // mail leaves no cache or cookies behind

        auto self = shared_from_this();
        hr = env10->CreateCoreWebView2ControllerWithOptions(
            container, options.Get(),
            Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
                [self](HRESULT result, ICoreWebView2Controller *created) -> HRESULT {
                    if (self->closed) {
                        if (created) created->Close();
                        return S_OK;
                    }
                    if (FAILED(result) || !created) return self->fail(result);
                    self->controller = created;
                    created->get_CoreWebView2(&self->page);
                    const HRESULT locked = self->lockDown();
                    if (FAILED(locked)) {
                        // Never show mail in a view that is not fully locked down.
                        created->Close();
                        self->controller.Reset();
                        self->page.Reset();
                        return self->fail(locked);
                    }
                    self->fit();
                    self->events.ready(true, {});
                    self->load();
                    return S_OK;
                })
                .Get());
        return FAILED(hr) ? fail(hr) : S_OK;
    }

    HRESULT lockDown() {
        ComPtr<ICoreWebView2Settings> settings;
        HRESULT hr = page->get_Settings(&settings);
        if (FAILED(hr)) return hr;

        for (const HRESULT step: {settings->put_IsScriptEnabled(FALSE), settings->put_IsWebMessageEnabled(FALSE),
                                  settings->put_AreHostObjectsAllowed(FALSE), settings->put_AreDevToolsEnabled(FALSE),
                                  settings->put_AreDefaultScriptDialogsEnabled(FALSE),
                                  menu.attach(page.Get(), controller.Get(), container, events.menu),
                                  settings->put_IsBuiltInErrorPageEnabled(FALSE),
                                  page->AddWebResourceRequestedFilter(L"*", COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL)}) {
            if (FAILED(step)) return step;
        }

        // Handlers hold a raw pointer: close() removes the controller before Impl dies.
        Impl *self = this;
        EventRegistrationToken token{};

        hr = page->add_NavigationStarting(
            Callback<ICoreWebView2NavigationStartingEventHandler>(
                [self](ICoreWebView2 *, ICoreWebView2NavigationStartingEventArgs *args) -> HRESULT {
                    if (std::exchange(self->ownNavigation, false)) return S_OK;
                    args->put_Cancel(TRUE);
                    BOOL byUser = FALSE;
                    TaskString uri;
                    args->get_IsUserInitiated(&byUser);
                    args->get_Uri(&uri.raw);
                    if (byUser) self->clicked(uri.view());
                    return S_OK;
                })
                .Get(),
            &token);
        if (FAILED(hr)) return hr;

        hr = page->add_FrameNavigationStarting(
            Callback<ICoreWebView2NavigationStartingEventHandler>(
                [](ICoreWebView2 *, ICoreWebView2NavigationStartingEventArgs *args) -> HRESULT {
                    return args->put_Cancel(TRUE);
                })
                .Get(),
            &token);
        if (FAILED(hr)) return hr;

        hr = page->add_NewWindowRequested(
            Callback<ICoreWebView2NewWindowRequestedEventHandler>(
                [self](ICoreWebView2 *, ICoreWebView2NewWindowRequestedEventArgs *args) -> HRESULT {
                    args->put_Handled(TRUE);
                    BOOL byUser = FALSE;
                    TaskString uri;
                    args->get_IsUserInitiated(&byUser);
                    args->get_Uri(&uri.raw);
                    if (byUser) self->clicked(uri.view());
                    return S_OK;
                })
                .Get(),
            &token);
        if (FAILED(hr)) return hr;

        hr = page->add_PermissionRequested(
            Callback<ICoreWebView2PermissionRequestedEventHandler>(
                [](ICoreWebView2 *, ICoreWebView2PermissionRequestedEventArgs *args) -> HRESULT {
                    return args->put_State(COREWEBVIEW2_PERMISSION_STATE_DENY);
                })
                .Get(),
            &token);
        if (FAILED(hr)) return hr;

        hr = page->add_WebResourceRequested(
            Callback<ICoreWebView2WebResourceRequestedEventHandler>(
                [self](ICoreWebView2 *, ICoreWebView2WebResourceRequestedEventArgs *args) -> HRESULT {
                    return self->filterRequest(args);
                })
                .Get(),
            &token);
        if (FAILED(hr)) return hr;

        ComPtr<ICoreWebView2_4> web4;
        hr = page.As(&web4);
        if (FAILED(hr)) return hr;
        hr = web4->add_DownloadStarting(
            Callback<ICoreWebView2DownloadStartingEventHandler>(
                [](ICoreWebView2 *, ICoreWebView2DownloadStartingEventArgs *args) -> HRESULT {
                    return args->put_Cancel(TRUE);
                })
                .Get(),
            &token);
        if (FAILED(hr)) return hr;

        hr = controller->add_GotFocus(
            Callback<ICoreWebView2FocusChangedEventHandler>([self](ICoreWebView2Controller *, IUnknown *) -> HRESULT {
                self->events.focused();
                return S_OK;
            }).Get(),
            &token);
        if (FAILED(hr)) return hr;

        return controller->add_AcceleratorKeyPressed(
            Callback<ICoreWebView2AcceleratorKeyPressedEventHandler>(
                [self](ICoreWebView2Controller *, ICoreWebView2AcceleratorKeyPressedEventArgs *args) -> HRESULT {
                    return self->forwardKey(args);
                })
                .Get(),
            &token);
    }

    void clicked(std::wstring_view url) {
        if (startsWithNoCase(url, kMailUrl)) return; // a relative link leads nowhere
        if (askLinks) events.link(winrt::to_string(url));
        else openExternal(url);
    }

    HRESULT serveMail(ICoreWebView2WebResourceRequestedEventArgs *args) {
        const std::string text = winrt::to_string(securityHead(allowRemoteImages) + html);
        ComPtr<IStream> stream;
        stream.Attach(SHCreateMemStream(reinterpret_cast<const BYTE *>(text.data()), UINT(text.size())));
        if (!stream) return E_OUTOFMEMORY;
        ComPtr<ICoreWebView2WebResourceResponse> response;
        const HRESULT hr = environment->CreateWebResourceResponse(
            stream.Get(), 200, L"OK", L"Content-Type: text/html; charset=utf-8\r\nCache-Control: no-store", &response);
        return FAILED(hr) ? hr : args->put_Response(response.Get());
    }

    // Second lock next to the content security policy.
    HRESULT filterRequest(ICoreWebView2WebResourceRequestedEventArgs *args) {
        ComPtr<ICoreWebView2WebResourceRequest> request;
        TaskString uri;
        COREWEBVIEW2_WEB_RESOURCE_CONTEXT context{};
        args->get_Request(&request);
        args->get_ResourceContext(&context);
        if (request) request->get_Uri(&uri.raw);
        if (!isRemote(uri.view())) return S_OK;
        if (context == COREWEBVIEW2_WEB_RESOURCE_CONTEXT_DOCUMENT && uri.view() == mailUrl) return serveMail(args);
        if (allowRemoteImages && context == COREWEBVIEW2_WEB_RESOURCE_CONTEXT_IMAGE) return S_OK;

        ComPtr<ICoreWebView2WebResourceResponse> refusal;
        const HRESULT hr =
            environment->CreateWebResourceResponse(nullptr, kHttpForbidden, L"Blocked", L"", &refusal);
        return FAILED(hr) ? hr : args->put_Response(refusal.Get());
    }

    HRESULT forwardKey(ICoreWebView2AcceleratorKeyPressedEventArgs *args) {
        COREWEBVIEW2_KEY_EVENT_KIND kind{};
        UINT key = 0;
        args->get_KeyEventKind(&kind);
        args->get_VirtualKey(&key);
        if (kind != COREWEBVIEW2_KEY_EVENT_KIND_KEY_DOWN) return S_OK;

        const bool ctrl = GetKeyState(VK_CONTROL) < 0;
        const std::string name = keyName(key);
        if (name.empty() || belongsToMail(key, ctrl)) return S_OK;

        args->put_Handled(TRUE);
        SetFocus(parent);
        events.key({name, ctrl, GetKeyState(VK_SHIFT) < 0});
        return S_OK;
    }

    void fit() {
        if (!controller) return;
        RECT area{};
        GetClientRect(container, &area);
        controller->put_Bounds(area);
        const bool visible = wantsVisible && area.right > 0 && area.bottom > 0;
        controller->put_IsVisible(visible);
        ShowWindow(container, visible ? SW_SHOWNA : SW_HIDE);
    }

    void load() {
        if (!page || html.empty()) return;
        ownNavigation = true;
        mailUrl = kMailUrl + std::to_wstring(++shown);
        if (FAILED(page->Navigate(mailUrl.c_str()))) ownNavigation = false;
    }

    void close() {
        closed = true;
        menu.close();
        if (controller) controller->Close();
        page.Reset();
        controller.Reset();
        environment.Reset();
        if (container) DestroyWindow(container);
        container = nullptr;
    }
};

MailView::MailView(HWND__ *parent, std::string_view dataDir, Events events) : impl_(std::make_shared<Impl>()) {
    impl_->parent = parent;
    impl_->events = std::move(events);
    impl_->container = web::createContainer(parent);
    impl_->start(std::wstring(winrt::to_hstring(dataDir)));
}

MailView::~MailView() { impl_->close(); }

void MailView::answerMenu(int token, int item) { impl_->menu.answer(token, item); }

void MailView::place(const Rect &area, const std::vector<Rect> &holes) {
    web::place(impl_->container, area, holes);
    impl_->fit();
}

void MailView::setVisible(bool visible) {
    if (impl_->wantsVisible == visible) return;
    impl_->wantsVisible = visible;
    if (!visible && IsChild(impl_->container, GetFocus())) SetFocus(impl_->parent);
    impl_->fit();
}

void MailView::show(std::string_view html, bool allowRemoteImages, bool askLinks) {
    impl_->html = std::wstring(winrt::to_hstring(html));
    impl_->allowRemoteImages = allowRemoteImages;
    impl_->askLinks = askLinks;
    impl_->events.blockedImages(allowRemoteImages ? 0 : countRemoteImages(impl_->html));
    impl_->load();
}

void MailView::selectAll() {
    if (!impl_->page || !impl_->controller) return;
    // Our own line of script; scripts in the mail itself stay switched off.
    impl_->page->ExecuteScript(L"getSelection().selectAllChildren(document.body)", nullptr);
    impl_->controller->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC); // so that Ctrl+C copies
}

void MailView::print() {
    ComPtr<ICoreWebView2_16> page;
    if (impl_->page && SUCCEEDED(impl_->page.As(&page))) page->ShowPrintUI(COREWEBVIEW2_PRINT_DIALOG_KIND_SYSTEM);
}
