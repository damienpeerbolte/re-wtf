#include "files.h"

#include "mail/text.h"

#include <shobjidl.h>
#include <winrt/base.h>

#include <fstream>
#include <stdexcept>

namespace files {
    namespace {
        constexpr uintmax_t kMaxSize = 100u << 20;

        // False when the user cancels.
        bool ask(IFileDialog *dialog, HWND owner) {
            const HRESULT shown = dialog->Show(owner);
            if (shown == HRESULT_FROM_WIN32(ERROR_CANCELLED)) return false;
            winrt::check_hresult(shown);
            return true;
        }

        std::filesystem::path pathOf(IShellItem *item) {
            PWSTR raw = nullptr;
            winrt::check_hresult(item->GetDisplayName(SIGDN_FILESYSPATH, &raw));
            std::filesystem::path path(raw);
            CoTaskMemFree(raw);
            return path;
        }
    }

    std::vector<std::filesystem::path> choose(HWND owner, bool many, const wchar_t *pattern) {
        const auto dialog = winrt::create_instance<IFileOpenDialog>(CLSID_FileOpenDialog);
        FILEOPENDIALOGOPTIONS options{};
        winrt::check_hresult(dialog->GetOptions(&options));
        dialog->SetOptions(options | FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST | (many ? FOS_ALLOWMULTISELECT : 0));
        if (pattern) {
            const COMDLG_FILTERSPEC filter{pattern, pattern};
            dialog->SetFileTypes(1, &filter);
        }
        std::vector<std::filesystem::path> result;
        if (!ask(dialog.get(), owner)) return result;
        winrt::com_ptr<IShellItemArray> items;
        winrt::check_hresult(dialog->GetResults(items.put()));
        DWORD count = 0;
        items->GetCount(&count);
        for (DWORD i = 0; i < count; ++i) {
            winrt::com_ptr<IShellItem> item;
            winrt::check_hresult(items->GetItemAt(i, item.put()));
            result.push_back(pathOf(item.get()));
        }
        return result;
    }

    std::optional<std::filesystem::path> chooseTarget(HWND owner, const std::string &name) {
        const auto dialog = winrt::create_instance<IFileSaveDialog>(CLSID_FileSaveDialog);
        const std::wstring wide = text::wide(name);
        const std::wstring extension = std::filesystem::path(wide).extension().wstring();
        dialog->SetFileName(wide.c_str());
        if (extension.size() > 1) {
            const std::wstring pattern = L"*" + extension;
            const COMDLG_FILTERSPEC filter{pattern.c_str(), pattern.c_str()};
            dialog->SetFileTypes(1, &filter);
            dialog->SetDefaultExtension(extension.c_str() + 1);
        }
        if (!ask(dialog.get(), owner)) return std::nullopt;
        winrt::com_ptr<IShellItem> item;
        winrt::check_hresult(dialog->GetResult(item.put()));
        return pathOf(item.get());
    }

    std::string read(const std::filesystem::path &path) {
        if (!std::filesystem::is_regular_file(path)) throw std::runtime_error("not a file");
        if (std::filesystem::file_size(path) > kMaxSize) throw std::length_error("file too large");
        std::ifstream in(path, std::ios::binary);
        std::string data((std::istreambuf_iterator<char>(in)), {});
        if (!in) throw std::runtime_error("the file could not be read");
        return data;
    }

    void write(const std::filesystem::path &path, const std::string &data) {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out.write(data.data(), std::streamsize(data.size()));
        out.close();
        if (!out) throw std::runtime_error("the file could not be written");
    }
}
