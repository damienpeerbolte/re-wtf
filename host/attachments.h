#pragma once

#include <filesystem>
#include <string>

// Files that came with a mail. Everything written here is marked as "from the internet",
// so Windows and Office treat it with care.
namespace attachments {
    // Programs, scripts, shortcuts and the like.
    bool isDangerous(const std::string &name);

    // Writes to the user's Downloads folder without overwriting anything. Throws std::exception.
    std::filesystem::path saveToDownloads(const std::string &name, const std::string &data);

    // Opens a temporary copy in the program the user has for it. False when nothing opens it.
    bool open(const std::filesystem::path &folder, const std::string &name, const std::string &data);

    // Removes the temporary copies of the last time.
    void clear(const std::filesystem::path &folder);
}
