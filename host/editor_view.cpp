#include "editor_view.h"
#include "web_menu.h"
#include "editor_page.h"

#include <windows.h>

#include <objbase.h>
#include <WebView2.h>
#include <shlwapi.h>
#include <wrl.h>

#include <winrt/base.h>

#include <format>

using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;

namespace {
    // Served from memory; ".invalid" can never exist on a network.
    constexpr wchar_t kUrl[] = L"https://editor.invalid/";

    std::wstring randomToken() {
        GUID id{};
        winrt::check_hresult(CoCreateGuid(&id)); // random bits from the system's secure generator
        const auto *part = reinterpret_cast<const uint32_t *>(&id);
        return std::format(L"{:08x}{:08x}{:08x}{:08x}", part[0], part[1], part[2], part[3]);
    }

    std::wstring pageText(bool allowRemoteImages) {
        const std::wstring nonce = randomToken();
        return std::format(L"<!doctype html><meta charset=\"utf-8\">"
                           L"<meta http-equiv=\"Content-Security-Policy\" content=\"default-src 'none'; script-src 'nonce-{}'; "
                           L"img-src data:{}; style-src 'unsafe-inline'; form-action 'none'; base-uri 'none'\">"
                           L"<meta name=\"referrer\" content=\"no-referrer\"><style>{}</style>"
                           L"<body><div id=\"text\"></div><div id=\"people\" hidden></div><script nonce=\"{}\">{}</script>",
                           nonce, allowRemoteImages ? L" https: http:" : L"", kEditorStyle, nonce, kEditorScript);
    }

    // Everything else, such as Ctrl+B and Ctrl+Z, is about the text.
    bool isForApp(UINT key, bool ctrl, bool shift) {
        if (key == VK_ESCAPE) return true;
        if (key >= VK_F1 && key <= VK_F12) return key != VK_F7;
        return ctrl && (key == VK_RETURN || key == 'S' || key == 'K' && shift || key == VK_OEM_COMMA);
    }
}

struct EditorView::Impl : std::enable_shared_from_this<EditorView::Impl> {
    HWND parent = nullptr;
    HWND container = nullptr;
    Events events;
    ComPtr<ICoreWebView2Environment> environment;
    ComPtr<ICoreWebView2Controller> controller;
    ComPtr<ICoreWebView2> page;
    web::ContextMenu menu;
    std::wstring url; // of the page now shown
    std::wstring first; // sent as soon as the page says it is there
    int opened = 0;
    bool wantsVisible = false;
    bool allowRemoteImages = false;
    bool ownNavigation = false;
    bool loaded = false;
    bool closed = false;

    void start(const std::wstring &dataDir) {
        auto self = shared_from_this();
        const HRESULT hr = CreateCoreWebView2EnvironmentWithOptions(
            nullptr, dataDir.c_str(), nullptr,
            Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
                [self](HRESULT result, ICoreWebView2Environment *created) -> HRESULT {
                    if (self->closed) return S_OK;
                    if (FAILED(result) || !created) return self->fail();
                    self->environment = created;
                    return self->createController();
                }).Get());
        if (FAILED(hr)) fail();
    }

    HRESULT fail() {
        events.ready(false);
        return S_OK;
    }

    HRESULT createController() {
        ComPtr<ICoreWebView2Environment10> env10;
        ComPtr<ICoreWebView2ControllerOptions> options;
        HRESULT hr = environment.As(&env10);
        if (SUCCEEDED(hr)) hr = env10->CreateCoreWebView2ControllerOptions(&options);
        if (FAILED(hr)) return fail();
        options->put_IsInPrivateModeEnabled(TRUE);

        auto self = shared_from_this();
        hr = env10->CreateCoreWebView2ControllerWithOptions(
            container, options.Get(),
            Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
                [self](HRESULT result, ICoreWebView2Controller *created) -> HRESULT {
                    if (self->closed) {
                        if (created) created->Close();
                        return S_OK;
                    }
                    if (FAILED(result) || !created) return self->fail();
                    self->controller = created;
                    created->get_CoreWebView2(&self->page);
                    if (FAILED(self->lockDown())) {
                        created->Close();
                        self->controller.Reset();
                        self->page.Reset();
                        return self->fail();
                    }
                    self->fit();
                    self->events.ready(true);
                    self->load();
                    return S_OK;
                }).Get());
        return FAILED(hr) ? fail() : S_OK;
    }

    HRESULT lockDown() {
        ComPtr<ICoreWebView2Settings> settings;
        ComPtr<ICoreWebView2Settings3> settings3;
        ComPtr<ICoreWebView2_4> page4;
        HRESULT hr = page->get_Settings(&settings);
        if (SUCCEEDED(hr)) hr = settings.As(&settings3);
        if (SUCCEEDED(hr)) hr = page.As(&page4);
        if (SUCCEEDED(hr)) hr = menu.attach(page.Get(), controller.Get(), container, events.menu);
        if (FAILED(hr)) return hr;

        // Handlers hold a raw pointer: close() removes the controller before Impl dies.
        Impl *self = this;
        EventRegistrationToken token{};
        const auto refuse = Callback<ICoreWebView2NavigationStartingEventHandler>(
            [self](ICoreWebView2 *, ICoreWebView2NavigationStartingEventArgs *args) -> HRESULT {
                return std::exchange(self->ownNavigation, false) ? S_OK : args->put_Cancel(TRUE);
            });
        const auto refuseFrame = Callback<ICoreWebView2NavigationStartingEventHandler>(
            [](ICoreWebView2 *, ICoreWebView2NavigationStartingEventArgs *args) -> HRESULT { return args->put_Cancel(TRUE); });
        const auto refuseWindow = Callback<ICoreWebView2NewWindowRequestedEventHandler>(
            [](ICoreWebView2 *, ICoreWebView2NewWindowRequestedEventArgs *args) -> HRESULT { return args->put_Handled(TRUE); });
        const auto refuseDownload = Callback<ICoreWebView2DownloadStartingEventHandler>(
            [](ICoreWebView2 *, ICoreWebView2DownloadStartingEventArgs *args) -> HRESULT { return args->put_Cancel(TRUE); });
        const auto refusePermission = Callback<ICoreWebView2PermissionRequestedEventHandler>(
            [](ICoreWebView2 *, ICoreWebView2PermissionRequestedEventArgs *args) -> HRESULT {
                return args->put_State(COREWEBVIEW2_PERMISSION_STATE_DENY);
            });
        const auto request = Callback<ICoreWebView2WebResourceRequestedEventHandler>(
            [self](ICoreWebView2 *, ICoreWebView2WebResourceRequestedEventArgs *args) -> HRESULT { return self->filter(args); });
        const auto message = Callback<ICoreWebView2WebMessageReceivedEventHandler>(
            [self](ICoreWebView2 *, ICoreWebView2WebMessageReceivedEventArgs *args) -> HRESULT { return self->receive(args); });
        const auto focus = Callback<ICoreWebView2FocusChangedEventHandler>([self](ICoreWebView2Controller *, IUnknown *) -> HRESULT {
            self->events.focused();
            return S_OK;
        });
        const auto key = Callback<ICoreWebView2AcceleratorKeyPressedEventHandler>(
            [self](ICoreWebView2Controller *, ICoreWebView2AcceleratorKeyPressedEventArgs *args) -> HRESULT {
                return self->forwardKey(args);
            });

        for (const HRESULT step: {settings->put_AreHostObjectsAllowed(FALSE), settings->put_AreDevToolsEnabled(FALSE),
                                  settings->put_AreDefaultScriptDialogsEnabled(FALSE), settings->put_IsBuiltInErrorPageEnabled(FALSE),
                                  settings3->put_AreBrowserAcceleratorKeysEnabled(FALSE),
                                  page->AddWebResourceRequestedFilter(L"*", COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL),
                                  page->add_NavigationStarting(refuse.Get(), &token),
                                  page->add_FrameNavigationStarting(refuseFrame.Get(), &token),
                                  page->add_NewWindowRequested(refuseWindow.Get(), &token),
                                  page4->add_DownloadStarting(refuseDownload.Get(), &token),
                                  page->add_PermissionRequested(refusePermission.Get(), &token),
                                  page->add_WebResourceRequested(request.Get(), &token),
                                  page->add_WebMessageReceived(message.Get(), &token),
                                  controller->add_GotFocus(focus.Get(), &token),
                                  controller->add_AcceleratorKeyPressed(key.Get(), &token)}) {
            if (FAILED(step)) return step;
        }
        return S_OK;
    }

    HRESULT receive(ICoreWebView2WebMessageReceivedEventArgs *args) {
        web::TaskString source, text;
        args->get_Source(&source.raw);
        if (source.view() != url || FAILED(args->TryGetWebMessageAsString(&text.raw))) return S_OK;
        if (text.view() == L"ready") {
            loaded = true;
            page->PostWebMessageAsJson(first.c_str());
            first.clear();
        } else {
            events.message(winrt::to_string(text.view()));
        }
        return S_OK;
    }

    HRESULT filter(ICoreWebView2WebResourceRequestedEventArgs *args) {
        ComPtr<ICoreWebView2WebResourceRequest> request;
        web::TaskString uri;
        COREWEBVIEW2_WEB_RESOURCE_CONTEXT context{};
        args->get_Request(&request);
        args->get_ResourceContext(&context);
        if (request) request->get_Uri(&uri.raw);
        if (!web::isRemote(uri.view())) return S_OK;
        if (allowRemoteImages && context == COREWEBVIEW2_WEB_RESOURCE_CONTEXT_IMAGE) return S_OK;

        ComPtr<IStream> body;
        const bool own = context == COREWEBVIEW2_WEB_RESOURCE_CONTEXT_DOCUMENT && uri.view() == url;
        if (own) {
            const std::string text = winrt::to_string(pageText(allowRemoteImages));
            body.Attach(SHCreateMemStream(reinterpret_cast<const BYTE *>(text.data()), UINT(text.size())));
            if (!body) return E_OUTOFMEMORY;
        }
        ComPtr<ICoreWebView2WebResourceResponse> response;
        const HRESULT hr = environment->CreateWebResourceResponse(
            body.Get(), own ? 200 : 403, own ? L"OK" : L"Blocked",
            own ? L"Content-Type: text/html; charset=utf-8\r\nCache-Control: no-store" : L"", &response);
        return FAILED(hr) ? hr : args->put_Response(response.Get());
    }

    HRESULT forwardKey(ICoreWebView2AcceleratorKeyPressedEventArgs *args) {
        COREWEBVIEW2_KEY_EVENT_KIND kind{};
        UINT key = 0;
        args->get_KeyEventKind(&kind);
        args->get_VirtualKey(&key);
        const bool ctrl = GetKeyState(VK_CONTROL) < 0, shift = GetKeyState(VK_SHIFT) < 0;
        if (kind != COREWEBVIEW2_KEY_EVENT_KIND_KEY_DOWN || GetKeyState(VK_MENU) < 0 || !isForApp(key, ctrl, shift)) return S_OK;
        args->put_Handled(TRUE);
        events.key({key == VK_RETURN ? "Enter" : web::keyName(key), ctrl, shift});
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
        if (!page || first.empty()) return;
        loaded = false;
        ownNavigation = true;
        url = kUrl + std::to_wstring(++opened);
        if (FAILED(page->Navigate(url.c_str()))) ownNavigation = false;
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

EditorView::EditorView(HWND parent, std::string_view dataDir, Events events) : impl_(std::make_shared<Impl>()) {
    impl_->parent = parent;
    impl_->events = std::move(events);
    impl_->container = web::createContainer(parent);
    impl_->start(std::wstring(winrt::to_hstring(dataDir)));
}

EditorView::~EditorView() { impl_->close(); }

void EditorView::answerMenu(int token, int item) { impl_->menu.answer(token, item); }

void EditorView::place(const web::Rect &area, const std::vector<web::Rect> &holes) {
    web::place(impl_->container, area, holes);
    impl_->fit();
}

void EditorView::setVisible(bool visible) {
    if (impl_->wantsVisible == visible) return;
    impl_->wantsVisible = visible;
    if (!visible && IsChild(impl_->container, GetFocus())) SetFocus(impl_->parent);
    impl_->fit();
}

void EditorView::open(std::string_view json, bool allowRemoteImages) {
    impl_->first = std::wstring(winrt::to_hstring(json));
    impl_->allowRemoteImages = allowRemoteImages;
    impl_->load();
}

void EditorView::send(std::string_view json) {
    if (impl_->page && impl_->loaded) impl_->page->PostWebMessageAsJson(winrt::to_hstring(json).c_str());
}

void EditorView::focus() {
    if (impl_->controller && impl_->wantsVisible) impl_->controller->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
}

void EditorView::close() {
    impl_->first.clear();
    impl_->loaded = false;
    if (!impl_->page) return;
    impl_->ownNavigation = true;
    impl_->url.clear();
    if (FAILED(impl_->page->Navigate(L"about:blank"))) impl_->ownNavigation = false;
}
