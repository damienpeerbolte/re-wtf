#pragma once

#include <functional>
#include <vector>

struct HWND__;

// Removes the Windows title bar so the UI can draw its own, and keeps what Windows
// does with one: dragging, snapping, double-click, the system menu and snap layouts.
// Use from the main thread only.
class TitleBar {
public:
    struct Rect {
        int x = 0, y = 0, width = 0, height = 0;

        bool contains(int px, int py) const { return px >= x && py >= y && px < x + width && py < y + height; }
    };

    // Physical pixels, relative to the client area.
    struct Areas {
        Rect bar; // drags the window
        std::vector<Rect> controls; // parts of the bar that are normal UI
        Rect maximize; // Windows shows its snap layouts over this button
    };

    // Windows keeps the mouse over the maximize button to itself, so it is passed on here.
    struct Events {
        std::function<void(int x, int y)> move;
        std::function<void(int x, int y, bool down)> button;
        std::function<void()> leave;
    };

    TitleBar(HWND__ *window, Events events);
    ~TitleBar();

    TitleBar(const TitleBar &) = delete;
    TitleBar &operator=(const TitleBar &) = delete;

    void setAreas(Areas areas) { areas_ = std::move(areas); }

private:
    struct Proc;

    HWND__ *window_;
    Events events_;
    Areas areas_;
    bool tracking_ = false;
};
