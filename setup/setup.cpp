// The setup program, and with UNINSTALLER defined the program that removes it again.
#include "install.h"
#include "texts.h"

#include <windows.h>
#include <windowsx.h>
#include <d2d1.h>
#include <dwmapi.h>
#include <dwrite.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <cstdlib>
#include <functional>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using Microsoft::WRL::ComPtr;

namespace {
#ifdef UNINSTALLER
    constexpr bool kUninstaller = true;
#else
    constexpr bool kUninstaller = false;
#endif
    constexpr float kWidth = 860, kHeight = 520, kBar = 56, kLeft = 40;
    constexpr UINT kFinished = WM_APP + 1;
    constexpr float kArtSpeed = 0.022f; // of the art per frame, so a fast disk still shows something

    // Theme "acid" in ui/src/themes.ts.
    constexpr UINT32 kBg = 0x08080a, kRaise = 0x1b1b20, kLine = 0x34343c, kText = 0xf3f3ea, kDim = 0x9a9a94, kMain = 0xe1ff00, kHot = 0xff1f7a, kCool = 0x19e3ff;

    // The letters of ui/src/components/Logo.tsx and the shapes of assets/banner.svg.
    constexpr char kLogo[] =
        "M119 96H313A97 97 0 0 1 351 282L425 416H301L237 290H223V416H119ZM223 172V222H281A25 25 0 0 0 281 172ZM439 96H701V172H543V222H683V290H543V340H707V416H439Z"
        "M731 136H847V252H731ZM731 300H847V416H731Z"
        "M861 96H971L1007 292L1047 96H1171L1211 292L1247 96H1357L1273 416H1147L1109 228L1071 416H945ZM1371 96H1661V176H1570V416H1462V176H1371ZM1675 96H1929V172H1779V222H1907V290H1779V416H1675Z";
    constexpr char kArt[] = "M792 248H912V368H792ZM792 464H912V584H792ZM1008 56H1248L1320 128V248L1200 368H1080V248H1200V176H1008ZM1080 464H1200V584H1080Z";
    constexpr char kStripes[] = "M440 0H590L390 200H240ZM250 470H346L176 640H80Z";

    enum class Page { Start, Busy, Done, Failed };
    enum class Look { Plain, Main, Hot, Check, Bare };

    struct Button {
        D2D1_RECT_F box;
        std::wstring label;
        Look look;
        std::function<void()> action;
        bool on = false;
    };

    HWND window;
    ComPtr<ID2D1Factory> factory;
    ComPtr<IDWriteFactory> writer;
    ComPtr<ID2D1HwndRenderTarget> target;
    ComPtr<ID2D1SolidColorBrush> brush;
    ComPtr<ID2D1PathGeometry> logo, art, stripes, logoTile;
    ComPtr<IDWriteTextFormat> titleFont, textFont, boldFont, monoFont;

    const Texts *t = &kEnglish;
    Page page = Page::Start;
    install::Result result = install::Result::Done;
    install::Options options;
    std::wstring installed; // the version that is on this computer already
    int age = 0;            // that version compared with this setup: below 0 when it is older
    bool update = false, erase = false, webView = true;
    std::atomic<float> progress = 0;
    float shown = 0;    // how far the art is filled
    bool ready = false; // the work is done, the art may still be filling
    std::vector<Button> buttons;
    int focus = -1, hover = -1, pressed = -1;

    ComPtr<ID2D1PathGeometry> shape(const char *path) {
        ComPtr<ID2D1PathGeometry> geometry;
        ComPtr<ID2D1GeometrySink> sink;
        factory->CreatePathGeometry(&geometry);
        geometry->Open(&sink);
        sink->SetFillMode(D2D1_FILL_MODE_WINDING);
        D2D1_POINT_2F at{};
        const auto number = [&path] { char *end; const float value = strtof(path, &end); path = end; return value; };
        while (*path) {
            switch (*path++) {
                case 'M': at.x = number(); at.y = number(); sink->BeginFigure(at, D2D1_FIGURE_BEGIN_FILLED); break;
                case 'H': at.x = number(); sink->AddLine(at); break;
                case 'V': at.y = number(); sink->AddLine(at); break;
                case 'L': at.x = number(); at.y = number(); sink->AddLine(at); break;
                case 'A': {
                    const float width = number(), height = number(), angle = number();
                    const bool large = number() != 0, clockwise = number() != 0;
                    at.x = number(); at.y = number();
                    sink->AddArc({at, {width, height}, angle, clockwise ? D2D1_SWEEP_DIRECTION_CLOCKWISE : D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE,
                                  large ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL});
                    break;
                }
                case 'Z': sink->EndFigure(D2D1_FIGURE_END_CLOSED); break;
                default: break; // white space
            }
        }
        sink->Close();
        return geometry;
    }

    ComPtr<IDWriteTextFormat> font(const wchar_t *name, float size, DWRITE_FONT_WEIGHT weight) {
        ComPtr<IDWriteTextFormat> format;
        writer->CreateTextFormat(name, nullptr, weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"en", &format);
        return format;
    }

    ID2D1SolidColorBrush *color(UINT32 rgb) {
        brush->SetColor(D2D1::ColorF(rgb));
        return brush.Get();
    }

    // Returns the height, so what follows can move along with a longer translation.
    float text(const std::wstring &value, IDWriteTextFormat *format, D2D1_RECT_F box, UINT32 rgb, bool centered = false, bool oneLine = false) {
        ComPtr<IDWriteTextLayout> layout;
        writer->CreateTextLayout(value.c_str(), UINT32(value.size()), format, box.right - box.left, box.bottom - box.top, &layout);
        if (centered) layout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        if (centered || oneLine) layout->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        if (oneLine) {
            ComPtr<IDWriteInlineObject> dots;
            const DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            writer->CreateEllipsisTrimmingSign(format, &dots);
            layout->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            layout->SetTrimming(&trimming, dots.Get());
        }
        target->DrawTextLayout({box.left, box.top}, layout.Get(), color(rgb), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        DWRITE_TEXT_METRICS size{};
        layout->GetMetrics(&size);
        return size.height;
    }

    float widthOf(const std::wstring &value, IDWriteTextFormat *format) {
        ComPtr<IDWriteTextLayout> layout;
        writer->CreateTextLayout(value.c_str(), UINT32(value.size()), format, 2000, 100, &layout);
        DWRITE_TEXT_METRICS size{};
        layout->GetMetrics(&size);
        return size.width;
    }

    void run() {
        page = Page::Busy;
        progress = shown = 0;
        ready = false;
        focus = -1;
        std::thread([] {
            const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
#ifdef UNINSTALLER
            const auto outcome = install::remove(options.folder, erase, progress);
#else
            const auto outcome = install::add(options, progress);
#endif
            if (SUCCEEDED(com)) CoUninitialize();
            PostMessageW(window, kFinished, WPARAM(outcome), 0);
        }).detach();
    }

#ifndef UNINSTALLER
    void chooseFolder() {
        ComPtr<IFileOpenDialog> dialog;
        ComPtr<IShellItem> item;
        PWSTR path = nullptr;
        if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) return;
        dialog->SetOptions(FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
        if (FAILED(dialog->Show(window)) || FAILED(dialog->GetResult(&item)) || FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) return;
        // Always a folder of its own, so the files never mix with someone else's.
        const fs::path chosen = path;
        options.folder = _wcsicmp(chosen.filename().c_str(), L"" INSTALL_NAME) == 0 ? chosen : chosen / L"" INSTALL_NAME;
        CoTaskMemFree(path);
    }
#endif

    void removeInstalled() {
        if (install::startUninstaller(options.folder)) DestroyWindow(window);
        else { result = install::Result::Failed; page = Page::Failed; }
    }

    void startProgram() {
        ShellExecuteW(nullptr, L"open", (options.folder / L"rewtf.exe").c_str(), nullptr, options.folder.c_str(), SW_SHOWNORMAL);
        DestroyWindow(window);
    }

    const wchar_t *explanation() {
        switch (result) {
            case install::Result::Running: return t->running;
            case install::Result::Denied: return kUninstaller ? t->deniedRemove : t->denied;
            case install::Result::DiskFull: return t->diskFull;
            case install::Result::Damaged: return kUninstaller ? t->notOurs : t->damaged;
            default: return t->other;
        }
    }

    // Draws the page and lists its buttons; drawing the buttons comes after.
    void drawPage() {
        const float right = 490;
        const auto line = [&](const std::wstring &value, float top, UINT32 rgb = kText) { return top + text(value, textFont.Get(), {kLeft, top, right, top + 200}, rgb); };
        const auto title = [&](const wchar_t *value) { return 100 + text(value, titleFont.Get(), {kLeft, 100, 700, 220}, kText) + 6; };
        const auto row = [&](std::initializer_list<Button> list) {
            float left = kLeft;
            for (Button button: list) {
                const float width = widthOf(button.label, boldFont.Get()) + 44;
                button.box = {left, kHeight - 84, left + width, kHeight - 40};
                left += width + 12;
                buttons.push_back(std::move(button));
            }
        };
        const auto quit = [] { DestroyWindow(window); };

        if (page == Page::Start && kUninstaller) {
            float top = line(t->leavingIntro, title(t->leaving)) + 26;
            buttons.push_back({{kLeft, top, right, top + 26}, t->erase, Look::Check, [] { erase = !erase; }, erase});
            if (erase) line(t->eraseWarning, top + 38, kHot);
            row({{{}, erase ? t->removeAll : t->remove, Look::Hot, run}, {{}, t->close, Look::Plain, quit}});
        } else if (page == Page::Start) {
            float top = line(!update ? t->intro : age < 0 ? t->updateIntro : age ? t->newerIntro : t->sameIntro,
                             title(!update ? t->title : age < 0 ? t->update : age ? t->newer : t->same)) + 24;
            text(t->folder, boldFont.Get(), {kLeft, top, right, top + 20}, kDim);
            top += 24;
            const float change = update ? 0 : widthOf(t->change, boldFont.Get()) + 28;
            const D2D1_RECT_F field{kLeft, top, right - (change ? change + 8 : 0), top + 36};
            target->FillRectangle(field, color(0x101013));
            target->DrawRectangle({field.left + 1, field.top + 1, field.right - 1, field.bottom - 1}, color(kLine), 2);
            text(options.folder.wstring(), monoFont.Get(), {field.left + 12, field.top, field.right - 10, field.bottom}, kText, false, true);
#ifndef UNINSTALLER
            if (change) buttons.push_back({{right - change, top, right, top + 36}, t->change, Look::Plain, chooseFolder});
#endif
            top += 52;
            if (!update) {
                buttons.push_back({{kLeft, top, right, top + 26}, t->desktop, Look::Check, [] { options.desktop = !options.desktop; }, options.desktop});
                top += 42;
            } else {
                text(t->onComputer, boldFont.Get(), {kLeft, top, 230, top + 20}, kDim);
                text(installed.empty() ? L"?" : installed, monoFont.Get(), {240, top, right, top + 20}, age > 0 ? kMain : kText, false, true);
                top += 24;
                text(t->inSetup, boldFont.Get(), {kLeft, top, 230, top + 20}, kDim);
                text(L"" APP_VERSION, monoFont.Get(), {240, top, right, top + 20}, age < 0 ? kMain : kText, false, true);
                top += 34;
            }
            if (!update || age <= 0) {
                top = line(t->facts, top, kDim) + 2;
                line(t->licence, top, kDim);
            }
            const Button remove{{}, t->remove, Look::Hot, removeInstalled};
            // An older program can't be trusted with the mail database of a newer one.
            if (!update) row({{{}, t->install, Look::Main, run}});
            else if (age > 0) row({remove, {{}, t->close, Look::Plain, quit}});
            else row({{{}, age ? t->updateNow : t->reinstall, Look::Main, run}, remove});
        } else if (page == Page::Busy) {
            const float top = title(kUninstaller ? t->removing : t->busy);
            text(std::to_wstring(int(shown * 100)) + L"%", monoFont.Get(), {kLeft, top + 4, right, top + 40}, kMain);
        } else if (page == Page::Done) {
            const float top = title(kUninstaller ? t->removed : t->done);
            if (kUninstaller) {
                line(erase ? t->erasedIntro : t->removedIntro, top);
                row({{{}, t->close, Look::Main, quit}});
            } else if (webView) {
                line(t->doneIntro, top);
                row({{{}, t->start, Look::Main, startProgram}, {{}, t->close, Look::Plain, quit}});
            } else {
                line(t->noWebView, line(t->doneIntro, top) + 14, kHot);
                row({{{}, t->getWebView, Look::Main, [] { ShellExecuteW(nullptr, L"open", L"https://developer.microsoft.com/microsoft-edge/webview2/", nullptr, nullptr, SW_SHOWNORMAL); }},
                     {{}, t->start, Look::Plain, startProgram}, {{}, t->close, Look::Plain, quit}});
            }
        } else {
            line(explanation(), title(t->failed));
            row({{{}, t->again, Look::Main, [] { page = Page::Start; shown = 0; focus = -1; }}, {{}, t->close, Look::Plain, quit}});
        }
    }

    void drawButton(const Button &button, bool hovered, bool focused) {
        const D2D1_RECT_F &box = button.box;
        const D2D1_RECT_F edge{box.left + 1, box.top + 1, box.right - 1, box.bottom - 1};
        if (button.look == Look::Check) {
            const D2D1_RECT_F tick{box.left, box.top + 2, box.left + 22, box.top + 24};
            target->DrawRectangle({tick.left + 1, tick.top + 1, tick.right - 1, tick.bottom - 1}, color(button.on || hovered ? kMain : kDim), 2);
            if (button.on) target->FillRectangle({tick.left + 6, tick.top + 6, tick.right - 6, tick.bottom - 6}, color(kMain));
            text(button.label, textFont.Get(), {box.left + 34, box.top, box.right, box.bottom}, kText, false, true);
        } else {
            const UINT32 own = button.look == Look::Main ? kMain : button.look == Look::Hot ? kHot : kLine;
            const bool filled = hovered || button.look == Look::Main;
            const UINT32 fill = button.look == Look::Hot ? kHot : button.look == Look::Bare ? kMain : hovered ? kText : own;
            if (filled) target->FillRectangle(box, color(fill));
            else if (button.look != Look::Bare) target->DrawRectangle(edge, color(own), 2);
            text(button.label, boldFont.Get(), box, filled ? kBg : button.look == Look::Hot ? kHot : kText, true);
        }
        if (focused) target->DrawRectangle({box.left - 4, box.top - 4, box.right + 4, box.bottom + 4}, color(kCool), 2);
    }

    void draw() {
        if (!target) {
            RECT size;
            GetClientRect(window, &size);
            const float dpi = float(GetDpiForWindow(window));
            if (FAILED(factory->CreateHwndRenderTarget(D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT, D2D1::PixelFormat(), dpi, dpi),
                                                       D2D1::HwndRenderTargetProperties(window, D2D1::SizeU(size.right, size.bottom)), &target))) return;
            target->CreateSolidColorBrush(D2D1::ColorF(kText), &brush);
        }
        buttons.clear();
        target->BeginDraw();
        target->Clear(D2D1::ColorF(kBg));

        // The question mark fills up while the work is going on.
        const float scale = 0.8f, left = 520 - 792 * scale, top = 40;
        const auto place = D2D1::Matrix3x2F::Scale(scale, scale) * D2D1::Matrix3x2F::Translation(left, top);
        target->SetTransform(D2D1::Matrix3x2F::Scale(scale, scale) * D2D1::Matrix3x2F::Translation(150, top));
        target->FillGeometry(stripes.Get(), color(0x101013));
        target->SetTransform(place);
        target->FillGeometry(art.Get(), color(kRaise));
        const float level = page == Page::Done ? 1.0f : page == Page::Busy ? shown : 0.0f;
        const float bottom = 584, high = 56, edge = bottom - (bottom - high) * (kUninstaller ? 1 - level : level);
        const bool alarm = page == Page::Failed || (kUninstaller && erase);
        target->PushAxisAlignedClip({700, edge, 1400, bottom}, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        target->FillGeometry(art.Get(), color(alarm ? kHot : kMain));
        target->PopAxisAlignedClip();
        const float glitch = page == Page::Busy ? edge : 322;
        target->FillRectangle({736, glitch, 1256, glitch + 5}, color(kHot));
        target->FillRectangle({760, glitch + 5, 1400, glitch + 10}, color(kCool));
        target->SetTransform(D2D1::Matrix3x2F::Identity());

        target->FillRectangle({0, 0, kWidth, kBar}, color(kBg));
        target->FillRectangle({0, kBar - 2, kWidth, kBar}, color(kLine));
        target->FillGeometry(logoTile.Get(), color(kMain));
        target->SetTransform(D2D1::Matrix3x2F::Translation(-119, -96) * D2D1::Matrix3x2F::Scale(29.0f / 320, 29.0f / 320) * D2D1::Matrix3x2F::Translation(18, 13));
        target->FillGeometry(logo.Get(), color(kBg));
        target->SetTransform(D2D1::Matrix3x2F::Identity());

        drawPage();
        buttons.push_back({{kWidth - 160, 0, kWidth - 104, kBar - 2}, t == &kEnglish ? L"NL" : L"EN", Look::Bare, [] { t = t == &kEnglish ? &kDutch : &kEnglish; }});
        buttons.push_back({{kWidth - 104, 0, kWidth - 54, kBar - 2}, L"–", Look::Bare, [] { ShowWindow(window, SW_MINIMIZE); }});
        if (page != Page::Busy) buttons.push_back({{kWidth - 54, 0, kWidth - 2, kBar - 2}, L"✕", Look::Bare, [] { DestroyWindow(window); }});
        for (int i = 0; i < int(buttons.size()); ++i) drawButton(buttons[i], i == hover, i == focus);
        target->DrawRectangle({1, 1, kWidth - 1, kHeight - 1}, color(kLine), 2);
        if (target->EndDraw() == D2DERR_RECREATE_TARGET) { brush.Reset(); target.Reset(); InvalidateRect(window, nullptr, FALSE); }
    }

    int buttonAt(LPARAM position) {
        const float scale = float(GetDpiForWindow(window)) / 96, x = float(GET_X_LPARAM(position)) / scale, y = float(GET_Y_LPARAM(position)) / scale;
        for (int i = 0; i < int(buttons.size()); ++i) {
            const D2D1_RECT_F &box = buttons[i].box;
            if (x >= box.left && x < box.right && y >= box.top && y < box.bottom) return i;
        }
        return -1;
    }

    void press(int index) {
        if (index < 0 || index >= int(buttons.size())) return;
        const auto action = buttons[index].action; // the action may redraw, which refills the list
        action();
        InvalidateRect(window, nullptr, FALSE);
    }

    LRESULT CALLBACK handle(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
        switch (message) {
            case WM_PAINT: draw(); ValidateRect(hwnd, nullptr); return 0;
            case WM_ERASEBKGND: return 1;
            case WM_NCCALCSIZE: if (wParam) return 0; break;
            case WM_NCACTIVATE: return DefWindowProcW(hwnd, message, wParam, -1); // or Windows draws its own frame
            case WM_NCHITTEST: {
                POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
                ScreenToClient(hwnd, &point);
                const bool bar = point.y < kBar * float(GetDpiForWindow(hwnd)) / 96;
                return bar && buttonAt(MAKELPARAM(point.x, point.y)) < 0 ? HTCAPTION : HTCLIENT;
            }
            case WM_MOUSEMOVE: {
                const int now = buttonAt(lParam);
                TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd, 0};
                TrackMouseEvent(&track);
                if (now != hover) { hover = now; InvalidateRect(hwnd, nullptr, FALSE); }
                return 0;
            }
            case WM_MOUSELEAVE: hover = -1; InvalidateRect(hwnd, nullptr, FALSE); return 0;
            case WM_SETCURSOR:
                if (LOWORD(lParam) != HTCLIENT) break;
                SetCursor(LoadCursorW(nullptr, hover >= 0 ? IDC_HAND : IDC_ARROW));
                return TRUE;
            case WM_LBUTTONDOWN: pressed = buttonAt(lParam); focus = -1; SetCapture(hwnd); return 0;
            case WM_LBUTTONUP: {
                ReleaseCapture();
                const int now = buttonAt(lParam), before = pressed;
                pressed = -1;
                if (now >= 0 && now == before) press(now);
                return 0;
            }
            case WM_KEYDOWN: {
                const int count = int(buttons.size());
                if (wParam == VK_TAB && count) focus = focus < 0 ? (GetKeyState(VK_SHIFT) < 0 ? count - 1 : 0) : (focus + (GetKeyState(VK_SHIFT) < 0 ? count - 1 : 1)) % count;
                else if (wParam == VK_SPACE) press(focus);
                else if (wParam == VK_RETURN && !(lParam & (1 << 30))) {
                    int chosen = focus; // without one: the main button, which never erases anything
                    for (int i = 0; chosen < 0 && i < count; ++i) if (buttons[i].look == Look::Main) chosen = i;
                    press(chosen);
                } else if (wParam == VK_ESCAPE && page != Page::Busy) DestroyWindow(hwnd);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            case WM_TIMER:
                if (page != Page::Busy) return 0;
                shown = std::min(shown + kArtSpeed, progress.load());
                if (ready && (result != install::Result::Done || shown >= 1)) {
                    page = result == install::Result::Done ? Page::Done : Page::Failed;
                    webView = install::hasWebView();
                }
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            case kFinished: result = install::Result(wParam); ready = true; return 0;
            case WM_CLOSE: if (page != Page::Busy) DestroyWindow(hwnd); return 0;
            case WM_QUERYENDSESSION: return page != Page::Busy;
            case WM_DPICHANGED: {
                const RECT &box = *reinterpret_cast<RECT *>(lParam);
                brush.Reset();
                target.Reset();
                SetWindowPos(hwnd, nullptr, box.left, box.top, box.right - box.left, box.bottom - box.top, SWP_NOZORDER | SWP_NOACTIVATE);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            case WM_DESTROY: PostQuitMessage(0); return 0;
            default: break;
        }
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }

    int show(HINSTANCE instance) {
        if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory.GetAddressOf())) ||
            FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), &writer))) return 1;
        logo = shape(kLogo);
        art = shape(kArt);
        stripes = shape(kStripes);
        logoTile = shape("M0 0H234L206 56H0Z");
        titleFont = font(L"Arial Black", 46, DWRITE_FONT_WEIGHT_BLACK);
        textFont = font(L"Bahnschrift", 15, DWRITE_FONT_WEIGHT_NORMAL);
        boldFont = font(L"Bahnschrift", 15, DWRITE_FONT_WEIGHT_BOLD);
        monoFont = font(L"Consolas", 13, DWRITE_FONT_WEIGHT_NORMAL);

        const wchar_t *name = kUninstaller ? L"RE:WTF uninstall" : L"RE:WTF setup";
        WNDCLASSW type{};
        type.lpfnWndProc = handle;
        type.hInstance = instance;
        type.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
        type.lpszClassName = L"rewtf-setup";
        RegisterClassW(&type);
        POINT mouse{};
        GetCursorPos(&mouse);
        MONITORINFO screen{sizeof(screen)};
        GetMonitorInfoW(MonitorFromPoint(mouse, MONITOR_DEFAULTTONEAREST), &screen);
        const RECT &area = screen.rcWork;
        window = CreateWindowExW(0, type.lpszClassName, name, WS_POPUP | WS_SYSMENU | WS_MINIMIZEBOX | WS_CAPTION, area.left, area.top, 100, 100, nullptr, nullptr, instance, nullptr);
        if (!window) return 1;
        const DWM_WINDOW_CORNER_PREFERENCE corners = DWMWCP_DONOTROUND;
        DwmSetWindowAttribute(window, DWMWA_WINDOW_CORNER_PREFERENCE, &corners, sizeof(corners));
        const UINT dpi = GetDpiForWindow(window);
        const int width = MulDiv(int(kWidth), dpi, 96), height = MulDiv(int(kHeight), dpi, 96);
        SetWindowPos(window, nullptr, (area.left + area.right - width) / 2, (area.top + area.bottom - height) / 2, width, height, SWP_NOZORDER | SWP_FRAMECHANGED);
        ShowWindow(window, SW_SHOWNORMAL);
        SetForegroundWindow(window);
        SetTimer(window, 1, 16, nullptr);
        MSG message;
        while (GetMessageW(&message, nullptr, 0, 0) > 0) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        return result == install::Result::Done ? 0 : 1;
    }

    fs::path ownPath() {
        std::wstring path(32768, L'\0');
        path.resize(GetModuleFileNameW(nullptr, path.data(), DWORD(path.size())));
        return path;
    }

#ifdef UNINSTALLER
    // A program can't delete itself, so a copy in the temporary folder does the work.
    bool continueFromCopy(const fs::path &folder, bool silent) {
        GUID id;
        wchar_t name[40];
        std::error_code failed;
        const fs::path temporary = fs::temp_directory_path(failed);
        if (failed || FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id, name, int(std::size(name)))) return false;
        const fs::path place = temporary / (std::wstring(L"rewtf-") + name), copy = place / L"uninstall.exe";
        if (!fs::create_directory(place, failed) || !CopyFileW(ownPath().c_str(), copy.c_str(), TRUE)) return false;
        std::wstring command = L"\"" + copy.wstring() + L"\" /from \"" + folder.wstring() + L"\"" + (silent ? L" /silent" : L"");
        STARTUPINFOW start{sizeof(start)};
        PROCESS_INFORMATION process{};
        if (!CreateProcessW(copy.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, place.c_str(), &start, &process)) return false;
        AllowSetForegroundWindow(process.dwProcessId);
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
        return true;
    }
#endif
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32); // never a DLL that lies next to this file in Downloads
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 1;

    // /silent: no window. /folder <path>: where to install. /from <path>: what to remove.
    bool silent = false;
    fs::path folder;
    int count = 0;
    wchar_t **arguments = CommandLineToArgvW(GetCommandLineW(), &count);
    for (int i = 1; arguments && i < count; ++i) {
        const std::wstring argument = arguments[i];
        if (argument == L"/silent") silent = true;
        else if (argument == (kUninstaller ? L"/from" : L"/folder") && i + 1 < count) folder = arguments[++i];
    }
    LocalFree(arguments);

#ifdef UNINSTALLER
    if (folder.empty()) return continueFromCopy(ownPath().parent_path(), silent) ? 0 : 1;
    options.folder = folder;
    if (silent) return install::remove(folder, false, progress) == install::Result::Done ? 0 : 1;
#else
    const fs::path found = install::installedFolder();
    update = folder.empty() && !found.empty();
    options.folder = !folder.empty() ? folder : update ? found : install::defaultFolder();
    installed = install::versionIn(options.folder);
    age = install::compareVersions(installed, L"" APP_VERSION);
    if (silent && age > 0) return 1;
    if (silent) return install::add(options, progress) == install::Result::Done ? 0 : 1;
#endif
    return show(instance);
}
