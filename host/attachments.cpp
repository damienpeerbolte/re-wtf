#include "attachments.h"

#include "mail/text.h"

#include <windows.h>

#include <objbase.h>
#include <shellapi.h>
#include <shlobj_core.h>
#include <shlwapi.h>

#include <algorithm>
#include <cwctype>
#include <set>
#include <stdexcept>
#include <string_view>

namespace fs = std::filesystem;

namespace {
    constexpr size_t kMaxName = 120;

    // The sender picks the name, so only keep what is harmless in a file name.
    std::wstring safeName(const std::string &name) {
        std::wstring result;
        for (const wchar_t c: text::wide(name)) {
            // Turning the reading direction around makes "gpj.exe" look like "exe.jpg".
            const bool invisible = (c >= 0x200B && c <= 0x200F) || (c >= 0x202A && c <= 0x202E) ||
                                   (c >= 0x2066 && c <= 0x2069) || c == 0xFEFF;
            if (c < 32 || c == 127 || invisible) continue;
            result += std::wstring_view(L"<>:\"/\\|?*").find(c) != std::wstring_view::npos ? L'_' : c;
        }
        const auto trim = [&] {
            while (!result.empty() && (result.back() == L'.' || result.back() == L' ')) result.pop_back();
            while (!result.empty() && result.front() == L' ') result.erase(0, 1);
        };
        trim();
        if (result.size() > kMaxName) {
            const std::wstring extension = fs::path(result).extension().wstring().substr(0, 20);
            result = result.substr(0, kMaxName - extension.size()) + extension;
            trim();
        }
        // Names like "con.txt" mean a device to Windows.
        std::wstring stem = result.substr(0, result.find(L'.'));
        std::ranges::transform(stem, stem.begin(), [](wchar_t c) { return wchar_t(std::towlower(c)); });
        static const std::set<std::wstring> devices = {L"con", L"prn", L"aux", L"nul"};
        const bool numbered = stem.size() == 4 && (stem.starts_with(L"com") || stem.starts_with(L"lpt"));
        if (result.empty() || devices.contains(stem) || numbered) result = L"_" + result;
        return result;
    }

    // False when the file exists. Marked before the content goes in, so there is no moment without the mark.
    bool writeMarked(const fs::path &path, const std::string &data) {
        // CREATE_NEW never follows or replaces something that is already there.
        const HANDLE created = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (created == INVALID_HANDLE_VALUE) {
            if (GetLastError() == ERROR_FILE_EXISTS) return false;
            throw std::runtime_error("the file could not be written");
        }
        CloseHandle(created);
        const std::string_view zone = "[ZoneTransfer]\r\nZoneId=3\r\n";
        DWORD written = 0;
        const HANDLE mark = CreateFileW((path.wstring() + L":Zone.Identifier").c_str(), GENERIC_WRITE, 0, nullptr,
                                        CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        const bool marked = mark != INVALID_HANDLE_VALUE && WriteFile(mark, zone.data(), DWORD(zone.size()), &written, nullptr);
        if (mark != INVALID_HANDLE_VALUE) CloseHandle(mark);

        const HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        bool ok = marked && file != INVALID_HANDLE_VALUE;
        std::string_view rest = data;
        while (ok && !rest.empty()) {
            ok = WriteFile(file, rest.data(), DWORD(std::min<size_t>(rest.size(), 1 << 20)), &written, nullptr) && written > 0;
            rest.remove_prefix(written);
        }
        if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
        if (!ok) {
            DeleteFileW(path.c_str());
            throw std::runtime_error("the file could not be written");
        }
        return true;
    }
}

bool attachments::isDangerous(const std::string &name) {
    std::wstring extension = fs::path(safeName(name)).extension().wstring();
    std::ranges::transform(extension, extension.begin(), [](wchar_t c) { return wchar_t(std::towlower(c)); });
    // Windows keeps its own list; these are the ones attackers like that it misses.
    static const std::set<std::wstring> more = {
        L".appinstaller", L".appx", L".appxbundle", L".appref-ms", L".application", L".chm", L".dll", L".hta", L".htm",
        L".html", L".img", L".iso", L".jar", L".js", L".jse", L".library-ms", L".lnk", L".mht", L".mhtml", L".msix",
        L".msixbundle", L".one", L".ps1", L".psm1", L".py", L".pyw", L".rdp", L".scf", L".search-ms", L".settingcontent-ms",
        L".svg", L".url", L".vbe", L".vbs", L".vhd", L".vhdx", L".website", L".wsf", L".wsh", L".xht", L".xhtml", L".xll",
    };
    return extension.empty() || more.contains(extension) || AssocIsDangerous(extension.c_str());
}

fs::path attachments::saveToDownloads(const std::string &name, const std::string &data) {
    PWSTR folder = nullptr;
    const HRESULT found = SHGetKnownFolderPath(FOLDERID_Downloads, KF_FLAG_CREATE, nullptr, &folder);
    const fs::path downloads = SUCCEEDED(found) ? fs::path(folder) : fs::path();
    CoTaskMemFree(folder);
    if (downloads.empty()) throw std::runtime_error("there is no Downloads folder");

    const fs::path wanted = safeName(name);
    for (int i = 1; i < 1000; ++i) {
        const std::wstring number = i == 1 ? L"" : L" (" + std::to_wstring(i) + L")";
        const fs::path path = downloads / (wanted.stem().wstring() + number + wanted.extension().wstring());
        if (writeMarked(path, data)) return path;
    }
    throw std::runtime_error("too many files with this name");
}

bool attachments::open(const fs::path &folder, const std::string &name, const std::string &data) {
    if (isDangerous(name)) return false;
    GUID id{};
    wchar_t unique[40]{};
    if (FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id, unique, 40)) return false;
    const fs::path place = folder / unique;
    fs::create_directories(place);
    const fs::path path = place / safeName(name);
    if (!writeMarked(path, data)) return false;
    return reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) > 32;
}

void attachments::clear(const fs::path &folder) {
    std::error_code ignored; // a file that is still open stays until next time
    fs::remove_all(folder, ignored);
}
