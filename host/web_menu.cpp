#include "web_menu.h"

#include "mail/text.h"

#include <spellcheck.h>

#include <algorithm>
#include <array>
#include <string>
#include <string_view>
#include <utility>

using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;

namespace {
    // Everything else WebView2 offers (save as, print, search the web, share) goes around our own checks.
    constexpr std::array<std::wstring_view, 7> kAllowed = {L"undo", L"redo", L"cut", L"copy", L"paste", L"pasteAndMatchStyle", L"selectAll"};

    std::vector<std::wstring> writingLanguages() {
        std::vector<std::wstring> languages;
        const auto add = [&](std::wstring name) {
            if (!name.empty() && std::ranges::find(languages, name) == languages.end()) languages.push_back(std::move(name));
        };
        HKL layouts[16];
        const int count = GetKeyboardLayoutList(int(std::size(layouts)), layouts);
        for (int i = 0; i < count; ++i) {
            wchar_t name[LOCALE_NAME_MAX_LENGTH]{};
            if (LCIDToLocaleName(MAKELCID(LOWORD(layouts[i]), SORT_DEFAULT), name, LOCALE_NAME_MAX_LENGTH, 0)) add(name);
        }
        ULONG found = 0, size = 0;
        if (GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &found, nullptr, &size) && size) {
            std::wstring names(size, L'\0');
            if (GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &found, names.data(), &size)) {
                for (const wchar_t *name = names.c_str(); *name; name += wcslen(name) + 1) add(name);
            }
        }
        return languages;
    }

    // WebView2 names its suggestions but leaves their text empty, so ask the spelling checker of Windows. It works offline.
    std::vector<std::string> suggestionsFor(const std::wstring &word) {
        constexpr size_t kMost = 5;
        std::vector<std::string> result;
        ComPtr<ISpellCheckerFactory> factory;
        if (word.empty() || word.size() > 64 || word.find_first_of(L" \t\r\n") != std::wstring::npos ||
            FAILED(CoCreateInstance(__uuidof(SpellCheckerFactory), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)))) {
            return result;
        }
        for (const std::wstring &language: writingLanguages()) {
            BOOL supported = FALSE;
            ComPtr<ISpellChecker> checker;
            ComPtr<IEnumString> words;
            if (FAILED(factory->IsSupported(language.c_str(), &supported)) || !supported ||
                FAILED(factory->CreateSpellChecker(language.c_str(), &checker)) || checker->Suggest(word.c_str(), &words) != S_OK) {
                continue;
            }
            for (int taken = 0; taken < 3 && result.size() < kMost; ++taken) {
                web::TaskString next;
                if (words->Next(1, &next.raw, nullptr) != S_OK) break;
                std::string text = text::narrow(std::wstring(next.view()));
                if (std::ranges::find(result, text) == result.end()) result.push_back(std::move(text));
            }
        }
        return result;
    }
}

namespace web {
    HRESULT ContextMenu::attach(ICoreWebView2 *page, ICoreWebView2Controller *controller, HWND container, std::function<void(MenuRequest)> show) {
        controller_ = controller;
        container_ = container;
        show_ = std::move(show);

        ComPtr<ICoreWebView2Settings> settings;
        HRESULT hr = page->get_Settings(&settings);
        if (FAILED(hr)) return hr;
        ComPtr<ICoreWebView2_11> page11;
        if (!show_ || FAILED(page->QueryInterface(IID_PPV_ARGS(&page11)))) return settings->put_AreDefaultContextMenusEnabled(FALSE);

        // The owner closes the controller before this object goes away.
        EventRegistrationToken token{};
        hr = page11->add_ContextMenuRequested(
            Callback<ICoreWebView2ContextMenuRequestedEventHandler>(
                [this](ICoreWebView2 *, ICoreWebView2ContextMenuRequestedEventArgs *args) -> HRESULT { return requested(args); })
                .Get(),
            &token);
        return settings->put_AreDefaultContextMenusEnabled(SUCCEEDED(hr)); // requested() always handles it, so theirs never shows
    }

    HRESULT ContextMenu::requested(ICoreWebView2ContextMenuRequestedEventArgs *args) {
        close();
        const HRESULT handled = args->put_Handled(TRUE);
        if (FAILED(handled)) return handled;

        ComPtr<ICoreWebView2ContextMenuTarget> target;
        ComPtr<ICoreWebView2ContextMenuItemCollection> items;
        UINT32 count = 0;
        if (FAILED(args->get_ContextMenuTarget(&target)) || FAILED(args->get_MenuItems(&items)) || FAILED(items->get_Count(&count))) return S_OK;

        MenuRequest request;
        BOOL yes = FALSE;
        if (SUCCEEDED(target->get_IsEditable(&yes))) request.editable = yes;
        if (SUCCEEDED(target->get_HasSelection(&yes))) request.selection = yes;
        if (SUCCEEDED(target->get_HasLinkUri(&yes)) && yes) {
            TaskString link;
            if (SUCCEEDED(target->get_LinkUri(&link.raw))) request.link = text::narrow(std::wstring(link.view()));
        }

        offered_.clear();
        bool misspelled = false;
        for (UINT32 i = 0; i < count; ++i) {
            ComPtr<ICoreWebView2ContextMenuItem> item;
            TaskString name;
            INT32 id = -1;
            BOOL enabled = FALSE;
            if (FAILED(items->GetValueAtIndex(i, &item)) || FAILED(item->get_Name(&name.raw)) || FAILED(item->get_CommandId(&id)) ||
                FAILED(item->get_IsEnabled(&enabled)) || id < 0) {
                continue;
            }
            if (name.view() == L"spellcheck") misspelled = true;
            if (std::ranges::find(kAllowed, name.view()) == kAllowed.end()) continue;
            if (enabled) offered_.push_back(id);
            request.items.push_back({id, text::narrow(std::wstring(name.view())), enabled != FALSE});
        }

        TaskString word;
        if (misspelled && request.editable && SUCCEEDED(target->get_SelectionText(&word.raw)) && word.raw) {
            request.suggestions = suggestionsFor(std::wstring(word.view()));
        }

        const HWND parent = GetParent(container_);
        POINT in{};
        args->get_Location(&in);
        request.at = in;
        MapWindowPoints(container_, parent, &request.at, 1);

        if (FAILED(args->GetDeferral(&deferral_))) return S_OK;
        args_ = args;
        request.token = ++token_;
        SetFocus(parent); // the arrow keys and Escape belong to the menu now
        show_(std::move(request));
        return S_OK;
    }

    void ContextMenu::answer(int token, int id) {
        if (token != token_ || !deferral_) return;
        if (std::ranges::find(offered_, id) != offered_.end()) {
            controller_->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
            args_->put_SelectedCommandId(id);
        }
        close();
    }

    void ContextMenu::close() {
        args_.Reset();
        if (const auto deferral = std::exchange(deferral_, nullptr)) deferral->Complete();
    }
}
