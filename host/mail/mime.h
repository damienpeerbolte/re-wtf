#pragma once

#include <map>
#include <string>
#include <string_view>
#include <vector>

// Decoding of mail content. All results are clean UTF-8 unless noted.
namespace mime {
    std::string base64(std::string_view encoded);
    std::string toBase64(std::string_view data);
    // Undoes base64 or quoted-printable; the result is raw bytes.
    std::string decode(std::string_view encoding, std::string_view data);
    std::string toUtf8(std::string_view charset, std::string_view data);
    // "=?utf-8?q?caf=C3=A9?=" to "café".
    std::string header(std::string_view value);
    // RFC 2231: "utf-8''caf%C3%A9".
    std::string extended(std::string_view value);

    struct Address {
        std::string name;
        std::string address;
    };

    std::vector<Address> addresses(std::string_view value);
    // Names in lower case; for a repeated header the first one counts.
    std::map<std::string, std::string> headers(std::string_view block);

    std::string htmlToText(std::string_view html);
    std::string preview(std::string_view text);
    // Whether the text calls the owner of the address by name: a link to it that starts with an @.
    bool mentions(std::string_view html, std::string_view text, const std::string &address);
    // True when a link shows one site and goes to another.
    bool hasMisleadingLink(std::string_view html);
}
