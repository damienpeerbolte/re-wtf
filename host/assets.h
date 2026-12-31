#pragma once

#include <creact/assets.hpp>

#include <cstdint>
#include <filesystem>
#include <map>
#include <mutex>
#include <string>
#include <vector>

// The files of the interface, and photos of contacts. Those stay in memory.
class Assets final : public creact::IAssetSource {
public:
    explicit Assets(std::filesystem::path root) : root_(std::move(root)) {}

    bool read(const std::string &relPath, std::vector<uint8_t> &out) const override;
    bool exists(const std::string &relPath) const override;
    bool list(const std::string &relDir, std::vector<std::string> &out) const override;

    // Takes a data: address with a JPEG, PNG or GIF and gives the path of a small square picture; empty when it is none.
    std::string addPhoto(const std::string &data);

private:
    std::filesystem::path find(const std::string &relPath) const; // empty: not below the root

    std::filesystem::path root_;
    mutable std::mutex mutex_; // creact may read from other threads
    std::map<std::string, std::vector<uint8_t>> photos_;
};
