#pragma once

#include <atomic>
#include <filesystem>
#include <string>

// Puts the program on this computer and takes it off again. Knows nothing about the window.
namespace install {
    enum class Result { Done, Running, Denied, DiskFull, Damaged, Failed };

    struct Options {
        std::filesystem::path folder;
        bool desktop = false;
    };

    // The folder of the copy that is installed now; empty when there is none.
    std::filesystem::path installedFolder();
    std::filesystem::path defaultFolder();
    // The mail body and the editor need Microsoft's WebView2, which Windows 11 always has.
    bool hasWebView();

    // `progress` runs from 0 to 1.
    Result add(const Options &options, std::atomic<float> &progress);

    // Only a folder this setup filled can be removed.
    bool isOurs(const std::filesystem::path &folder);
    // Removes only what add() has written. `erase` also deletes the mail, accounts and settings on this computer.
    Result remove(const std::filesystem::path &folder, bool erase, std::atomic<float> &progress);
}
