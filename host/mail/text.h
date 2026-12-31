#pragma once

#include <string>
#include <string_view>
#include <vector>

// Small text helpers. Everything inside the app is UTF-8.
namespace text {
    std::wstring wide(std::string_view utf8);
    std::string narrow(std::wstring_view wide);
    std::string lower(std::string_view ascii);
    std::string trim(std::string_view value);
    bool startsWithNoCase(std::string_view value, std::string_view prefix);

    // Replaces invalid UTF-8 and drops control characters except tab and newline.
    std::string clean(std::string_view value);

    // A JSON string literal, quotes included. The value must be valid UTF-8.
    std::string json(std::string_view value);
    inline std::string json(const char *value) { return json(std::string_view(value)); } // or it would become true or false
    std::string json(bool value);
}
