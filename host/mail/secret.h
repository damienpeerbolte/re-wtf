#pragma once

#include <string>
#include <string_view>

// Passwords on disk. Windows encrypts them so that only this Windows user can read them.
namespace secret {
    std::string protect(std::string_view plain);
    std::string reveal(std::string_view stored);
}
