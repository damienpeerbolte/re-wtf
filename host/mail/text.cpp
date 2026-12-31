#include "text.h"

#include <windows.h>

#include <cstdio>

namespace text {
    std::wstring wide(std::string_view utf8) {
        const int size = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), int(utf8.size()), nullptr, 0);
        std::wstring result(size_t(size), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, utf8.data(), int(utf8.size()), result.data(), size);
        return result;
    }

    std::string narrow(std::wstring_view wide) {
        const int size = WideCharToMultiByte(CP_UTF8, 0, wide.data(), int(wide.size()), nullptr, 0, nullptr, nullptr);
        std::string result(size_t(size), '\0');
        WideCharToMultiByte(CP_UTF8, 0, wide.data(), int(wide.size()), result.data(), size, nullptr, nullptr);
        return result;
    }

    std::string lower(std::string_view ascii) {
        std::string result(ascii);
        for (char &c: result) {
            if (c >= 'A' && c <= 'Z') c = char(c + 32);
        }
        return result;
    }

    std::string trim(std::string_view value) {
        const auto first = value.find_first_not_of(" \t\r\n");
        if (first == std::string_view::npos) return {};
        return std::string(value.substr(first, value.find_last_not_of(" \t\r\n") - first + 1));
    }

    bool startsWithNoCase(std::string_view value, std::string_view prefix) {
        return value.size() >= prefix.size() && lower(value.substr(0, prefix.size())) == lower(prefix);
    }

    std::string clean(std::string_view value) {
        std::string result = narrow(wide(value)); // invalid bytes become U+FFFD
        std::erase_if(result, [](char c) { return (static_cast<unsigned char>(c) < 32 && c != '\t' && c != '\n') || c == 127; });
        return result;
    }

    std::string json(std::string_view value) {
        std::string out;
        out.reserve(value.size() + 2);
        out += '"';
        for (const char c: value) {
            switch (c) {
                case '"': out += "\\\""; break;
                case '\\': out += "\\\\"; break;
                case '\n': out += "\\n"; break;
                case '\r': out += "\\r"; break;
                case '\t': out += "\\t"; break;
                default:
                    if (static_cast<unsigned char>(c) < 32) {
                        char escaped[8];
                        std::snprintf(escaped, sizeof escaped, "\\u%04x", unsigned(c));
                        out += escaped;
                    } else {
                        out += c;
                    }
            }
        }
        return out += '"';
    }

    std::string json(bool value) { return value ? "true" : "false"; }
}
