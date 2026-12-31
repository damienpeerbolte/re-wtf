#pragma once

#include "web_common.h"

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

// Shows one untrusted HTML mail in WebView2: no scripts, no navigation, and no
// network unless the caller allows remote images. Use from the main thread only.
class MailView {
public:
    using Key = web::Key;
    using Rect = web::Rect;

    struct Events {
        std::function<void(bool ok, std::string error)> ready;
        std::function<void(const Key &)> key; // shortcuts typed while the mail has focus
        std::function<void(web::MenuRequest)> menu; // a right click; answer with answerMenu()
        std::function<void()> focused; // the user clicked in the mail
        std::function<void(int blocked)> blockedImages;
        std::function<void(std::string url)> link; // clicked while askLinks was set
    };

    MailView(HWND__ *parent, std::string_view dataDir, Events events);
    ~MailView();

    MailView(const MailView &) = delete;
    MailView &operator=(const MailView &) = delete;

    // Physical pixels, relative to the parent's client area. The mail is a window on
    // top of the UI, so parts the UI draws over it have to be cut out as holes.
    void place(const Rect &area, const std::vector<Rect> &holes);
    void setVisible(bool visible);
    void answerMenu(int token, int item); // item -1: closed without a choice
    // askLinks: report a clicked link instead of opening it.
    void show(std::string_view html, bool allowRemoteImages, bool askLinks);
    void selectAll();
    void print(); // asks for the printer first

private:
    struct Impl;
    std::shared_ptr<Impl> impl_; // shared: WebView2 callbacks can outlive this object
};

// Opens http, https and mailto links in the default app. Ignores everything else.
bool openExternal(std::wstring_view url);
