#pragma once

#include "web_common.h"

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

// The text of a mail being written. Runs only our own script (editor_page.h); whatever is
// pasted or quoted is cleaned by that script and cannot bring its own. Main thread only.
class EditorView {
public:
    struct Events {
        std::function<void(bool ok)> ready;
        std::function<void(std::string json)> message; // from the script
        std::function<void(const web::Key &)> key; // shortcuts that are not about the text
        std::function<void(web::MenuRequest)> menu; // a right click; answer with answerMenu()
        std::function<void()> focused;
    };

    EditorView(HWND parent, std::string_view dataDir, Events events);
    ~EditorView();

    EditorView(const EditorView &) = delete;
    EditorView &operator=(const EditorView &) = delete;

    void place(const web::Rect &area, const std::vector<web::Rect> &holes);
    void setVisible(bool visible);
    void answerMenu(int token, int item); // item -1: closed without a choice
    // Starts a fresh page with this message as its first; html in it may be anything.
    void open(std::string_view json, bool allowRemoteImages);
    void send(std::string_view json);
    void focus();
    void close(); // forgets the text

private:
    struct Impl;
    std::shared_ptr<Impl> impl_; // shared: WebView2 callbacks can outlive this object
};
