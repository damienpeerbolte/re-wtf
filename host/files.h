#pragma once

#include <windows.h>

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

// Files that the user picks on this computer.
namespace files {
    // Asks which files to open; empty when the user cancels.
    std::vector<std::filesystem::path> choose(HWND owner, bool many, const wchar_t *pattern = nullptr); // pattern: such as *.pst
    // Asks where to save. The extension comes from the name.
    std::optional<std::filesystem::path> chooseTarget(HWND owner, const std::string &name);

    // These throw std::exception.
    std::string read(const std::filesystem::path &path);
    void write(const std::filesystem::path &path, const std::string &data);
}
