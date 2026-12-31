#include "install.h"

#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <fstream>
#include <iterator>
#include <vector>

#ifndef UNINSTALLER
#include "payload.h" // made by payload.cmake: kPayload, the files inside this program
#endif

namespace fs = std::filesystem;
using Microsoft::WRL::ComPtr;

namespace {
    constexpr wchar_t kProgram[] = L"rewtf.exe", kUninstaller[] = L"uninstall.exe", kList[] = L"install.txt", kNew[] = L".new";
    constexpr wchar_t kUninstallKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\" INSTALL_NAME;
    constexpr wchar_t kShortcut[] = L"" INSTALL_NAME ".lnk"; // a file name can't hold a colon
    constexpr wchar_t kApp[] = L"" APP_DATA_FOLDER; // kAppFolder in host/main.cpp

    fs::path known(REFKNOWNFOLDERID id) {
        PWSTR path = nullptr;
        const HRESULT found = SHGetKnownFolderPath(id, 0, nullptr, &path);
        fs::path result = SUCCEEDED(found) ? fs::path(path) : fs::path();
        CoTaskMemFree(path);
        return result;
    }

    std::wstring readValue(const std::wstring &key, const wchar_t *name) {
        DWORD size = 0;
        if (RegGetValueW(HKEY_CURRENT_USER, key.c_str(), name, RRF_RT_REG_SZ, nullptr, nullptr, &size)) return {};
        std::wstring value(size / sizeof(wchar_t), L'\0');
        if (RegGetValueW(HKEY_CURRENT_USER, key.c_str(), name, RRF_RT_REG_SZ, nullptr, value.data(), &size)) return {};
        return value.c_str();
    }

    install::Result reason(DWORD error) {
        switch (error) {
            case ERROR_SHARING_VIOLATION: case ERROR_LOCK_VIOLATION: case ERROR_USER_MAPPED_FILE: return install::Result::Running;
            case ERROR_ACCESS_DENIED: case ERROR_WRITE_PROTECT: return install::Result::Denied;
            case ERROR_DISK_FULL: case ERROR_HANDLE_DISK_FULL: return install::Result::DiskFull;
            default: return install::Result::Failed;
        }
    }

    // Windows refuses to open a program for writing while it runs.
    bool isRunning(const fs::path &folder) {
        const HANDLE file = CreateFileW((folder / kProgram).c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        if (file == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_SHARING_VIOLATION;
        CloseHandle(file);
        return false;
    }

    // The list decides what gets deleted, so a line that points outside the folder is skipped.
    std::vector<fs::path> readList(const fs::path &folder) {
        std::vector<fs::path> files;
        std::ifstream in(folder / kList);
        for (std::string line; std::getline(in, line);) {
            const fs::path file(std::u8string(line.begin(), line.end()));
            const bool inside = !file.empty() && !file.has_root_path() && std::none_of(file.begin(), file.end(), [](const fs::path &part) { return part == L".."; });
            if (inside) files.push_back(file);
        }
        return files;
    }

    // Removes the folders of these files as far as they are empty.
    void removeFolders(const fs::path &folder, const std::vector<fs::path> &files) {
        for (const fs::path &file: files)
            for (fs::path sub = file.parent_path(); !sub.empty(); sub = sub.parent_path()) RemoveDirectoryW((folder / sub).c_str());
    }

#ifndef UNINSTALLER
    bool setValue(const wchar_t *name, const std::wstring &value) {
        return !RegSetKeyValueW(HKEY_CURRENT_USER, kUninstallKey, name, REG_SZ, value.c_str(), DWORD((value.size() + 1) * sizeof(wchar_t)));
    }

    bool setNumber(const wchar_t *name, DWORD value) {
        return !RegSetKeyValueW(HKEY_CURRENT_USER, kUninstallKey, name, REG_DWORD, &value, sizeof(value));
    }

    bool addShortcut(const fs::path &place, const fs::path &folder) {
        ComPtr<IShellLinkW> link;
        ComPtr<IPersistFile> file;
        return !place.empty() && SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) &&
               SUCCEEDED(link->SetPath((folder / kProgram).c_str())) && SUCCEEDED(link->SetWorkingDirectory(folder.c_str())) &&
               SUCCEEDED(link->SetDescription(L"RE:WTF")) && SUCCEEDED(link.As(&file)) && SUCCEEDED(file->Save((place / kShortcut).c_str(), TRUE));
    }

    DWORD writeFile(const fs::path &path, const void *data, DWORD size) {
        const HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) return GetLastError();
        DWORD written = 0;
        const DWORD error = WriteFile(file, data, size, &written, nullptr) ? (written == size ? ERROR_SUCCESS : ERROR_DISK_FULL) : GetLastError();
        CloseHandle(file);
        return error;
    }
#endif
}

fs::path install::installedFolder() {
    // The usual folder as well, for when only the registration got lost.
    for (const fs::path &folder: {fs::path(readValue(kUninstallKey, L"InstallLocation")), defaultFolder()}) {
        std::error_code failed;
        if (isOurs(folder) && fs::exists(folder / kProgram, failed)) return folder;
    }
    return {};
}

fs::path install::defaultFolder() {
    const fs::path programs = known(FOLDERID_UserProgramFiles);
    return programs.empty() ? programs : programs / L"" INSTALL_NAME;
}

std::wstring install::versionIn(const fs::path &folder) {
    const std::wstring file = (folder / kUninstaller).wstring();
    const DWORD size = GetFileVersionInfoSizeW(file.c_str(), nullptr);
    std::vector<std::byte> data(size);
    VS_FIXEDFILEINFO *info = nullptr;
    UINT length = 0;
    if (!size || !GetFileVersionInfoW(file.c_str(), 0, size, data.data()) || !VerQueryValueW(data.data(), L"\\", reinterpret_cast<void **>(&info), &length) ||
        length < sizeof(*info)) return {};
    return std::to_wstring(HIWORD(info->dwFileVersionMS)) + L"." + std::to_wstring(LOWORD(info->dwFileVersionMS)) + L"." + std::to_wstring(HIWORD(info->dwFileVersionLS));
}

int install::compareVersions(const std::wstring &a, const std::wstring &b) {
    const auto parts = [](const std::wstring &version) {
        std::array<int, 3> numbers{};
        swscanf_s(version.c_str(), L"%d.%d.%d", &numbers[0], &numbers[1], &numbers[2]);
        return numbers;
    };
    const auto left = parts(a), right = parts(b);
    return left < right ? -1 : left > right ? 1 : 0;
}

bool install::startUninstaller(const fs::path &folder) {
    return INT_PTR(ShellExecuteW(nullptr, L"open", (folder / kUninstaller).c_str(), nullptr, folder.c_str(), SW_SHOWNORMAL)) > 32;
}

bool install::hasWebView() {
    constexpr wchar_t kClient[] = L"Microsoft\\EdgeUpdate\\Clients\\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}";
    for (const auto &[root, start]: {std::pair{HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\"}, std::pair{HKEY_CURRENT_USER, L"Software\\"}}) {
        wchar_t version[64]{};
        DWORD size = sizeof(version);
        if (!RegGetValueW(root, (std::wstring(start) + kClient).c_str(), L"pv", RRF_RT_REG_SZ, nullptr, version, &size) && *version &&
            wcscmp(version, L"0.0.0.0") != 0) return true;
    }
    return false;
}

bool install::isOurs(const fs::path &folder) {
    std::error_code failed;
    return folder.is_absolute() && fs::exists(folder / kList, failed);
}

#ifndef UNINSTALLER
install::Result install::add(const Options &options, std::atomic<float> &progress) {
    const fs::path &folder = options.folder;
    std::error_code failed;
    if (!folder.is_absolute()) return Result::Failed;
    if (isRunning(folder)) return Result::Running;

    // Everything is written next to the old files first, so a full disk leaves a working program behind.
    DWORD error = ERROR_SUCCESS;
    uint64_t total = 0;
    const auto undo = [&] { for (const File &file: kPayload) DeleteFileW((folder / file.name).concat(kNew).c_str()); };
    for (size_t i = 0; i < std::size(kPayload); ++i) {
        const HRSRC found = FindResourceW(nullptr, MAKEINTRESOURCEW(kPayload[i].id), RT_RCDATA);
        const HGLOBAL loaded = found ? LoadResource(nullptr, found) : nullptr;
        const void *data = loaded ? LockResource(loaded) : nullptr;
        if (!data) { undo(); return Result::Damaged; }
        const DWORD size = SizeofResource(nullptr, found);
        const fs::path path = (folder / kPayload[i].name).concat(kNew);
        fs::create_directories(path.parent_path(), failed);
        error = failed ? DWORD(failed.value()) : writeFile(path, data, size);
        if (error) { undo(); return reason(error); }
        total += size;
        progress = 0.9f * float(i + 1) / float(std::size(kPayload));
    }

    const std::vector<fs::path> before = readList(folder);
    std::string list;
    for (const File &file: kPayload) {
        const fs::path path = folder / file.name;
        if (!MoveFileExW(fs::path(path).concat(kNew).c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            error = GetLastError();
            undo();
            return reason(error);
        }
        const std::u8string name = fs::path(file.name).generic_u8string();
        list.append(name.begin(), name.end()).append("\n");
    }
    if ((error = writeFile(folder / kList, list.data(), DWORD(list.size())))) return reason(error);

    // Files of an older version that this one no longer has.
    std::vector<fs::path> old;
    for (const fs::path &file: before)
        if (std::none_of(std::begin(kPayload), std::end(kPayload), [&](const File &now) { return _wcsicmp(fs::path(now.name).make_preferred().c_str(), fs::path(file).make_preferred().c_str()) == 0; })) {
            DeleteFileW((folder / file).c_str());
            old.push_back(file);
        }
    removeFolders(folder, old);

    const std::wstring uninstaller = L"\"" + (folder / kUninstaller).wstring() + L"\"";
    const bool known_ = setValue(L"DisplayName", L"RE:WTF") && setValue(L"DisplayVersion", L"" APP_VERSION) && setValue(L"Publisher", L"RE:WTF") &&
                        setValue(L"DisplayIcon", (folder / kProgram).wstring()) && setValue(L"InstallLocation", folder.wstring()) &&
                        setValue(L"UninstallString", uninstaller) && setValue(L"QuietUninstallString", uninstaller + L" /silent") &&
                        setNumber(L"EstimatedSize", DWORD(total / 1024)) && setNumber(L"NoModify", 1) && setNumber(L"NoRepair", 1);
    const bool startMenu = addShortcut(known(FOLDERID_Programs), folder);
    if (options.desktop) addShortcut(known(FOLDERID_Desktop), folder);
    progress = 1;
    return known_ && startMenu ? Result::Done : Result::Failed;
}
#endif

install::Result install::remove(const fs::path &folder, bool erase, std::atomic<float> &progress) {
    if (!isOurs(folder)) return Result::Damaged;
    if (isRunning(folder)) return Result::Running;
    if (erase) { // also a copy from another folder uses this mail
        const HANDLE app = OpenMutexW(SYNCHRONIZE, FALSE, (std::wstring(L"Local\\") + kApp).c_str());
        if (app) { CloseHandle(app); return Result::Running; }
    }

    std::vector<fs::path> files = readList(folder);
    Result result = Result::Done;
    for (size_t i = 0; i < files.size(); ++i) {
        const fs::path path = folder / files[i];
        // The uninstaller that started this copy may need a moment to end.
        for (int attempt = 0; !DeleteFileW(path.c_str()); ++attempt) {
            const DWORD error = GetLastError();
            if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) break;
            if (attempt == 30) { result = reason(error); break; }
            Sleep(100);
        }
        progress = 0.8f * float(i + 1) / float(files.size());
    }
    if (result != Result::Done) return result; // the list stays, so it can be tried again
    removeFolders(folder, files);
    DeleteFileW((folder / kList).c_str());
    RemoveDirectoryW(folder.c_str()); // stays when somebody put something else in it

    // What points to another copy of the program stays.
    const std::wstring program = (folder / kProgram).wstring(), name = kApp;
    if (_wcsicmp(readValue(kUninstallKey, L"InstallLocation").c_str(), folder.c_str()) == 0) {
        RegDeleteTreeW(HKEY_CURRENT_USER, kUninstallKey);
        for (const fs::path &place: {known(FOLDERID_Programs), known(FOLDERID_Desktop)})
            if (!place.empty()) DeleteFileW((place / kShortcut).c_str());
    }
    const std::wstring classes = L"Software\\Classes\\", client = L"Software\\Clients\\Mail\\" + name;
    if (readValue(client + L"\\shell\\open\\command", nullptr) == L"\"" + program + L"\"") {
        RegDeleteTreeW(HKEY_CURRENT_USER, client.c_str());
        RegDeleteTreeW(HKEY_CURRENT_USER, (classes + name + L".mailto").c_str());
        RegDeleteKeyValueW(HKEY_CURRENT_USER, L"Software\\RegisteredApplications", name.c_str());
    }
    const std::wstring toasts = classes + L"AppUserModelId\\" + name;
    if (readValue(toasts, L"IconUri") == (folder / L"ui" / L"app-icon.png").wstring()) RegDeleteTreeW(HKEY_CURRENT_USER, toasts.c_str());

    if (erase)
        for (const fs::path &place: {known(FOLDERID_RoamingAppData), known(FOLDERID_LocalAppData)}) {
            if (place.empty()) { result = Result::Failed; continue; }
            std::error_code failed;
            fs::remove_all(place / kApp, failed);
            if (failed) result = reason(DWORD(failed.value()));
        }
    progress = 1;
    return result;
}
