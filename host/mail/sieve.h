#pragma once

#include "store.h"
#include "stream.h"

#include <windows.h>

#include <winrt/Windows.Data.Json.h>

#include <optional>
#include <string>
#include <vector>

// Filters that run on the mail server itself (RFC 5228), managed over ManageSieve (RFC 5804).
namespace sieve {
    struct Script {
        std::string text;
        std::vector<std::string> needs; // extensions
        int skipped = 0; // rules only this app can carry out
    };

    Script write(const std::vector<winrt::Windows::Data::Json::JsonObject> &rules,
                 const std::optional<winrt::Windows::Data::Json::JsonObject> &vacation,
                 const std::vector<MailFolder> &folders, const std::string &address);

    class Client {
    public:
        explicit Client(HANDLE stop) : stream_(stop) {}
        void connect(const Server &imap, const std::string &user, const std::string &password, int port);
        // Never replaces a script that something else put there: that fails with the code "occupied".
        void install(const Script &script);

    private:
        // Lines before the final OK.
        std::vector<std::string> answer(const char *failure = "server");
        std::vector<std::string> command(const std::string &text, const char *failure = "server");

        Stream stream_;
        std::string extensions_;
    };
}
