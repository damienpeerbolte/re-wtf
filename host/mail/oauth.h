#pragma once

#include "http.h"

#include <functional>
#include <mutex>
#include <string>
#include <vector>

// Signing in at Microsoft or Google in the browser of the user. The app never sees the password; it
// gets a token that only allows what was asked for.
namespace oauth {
    struct Provider {
        std::string name; // microsoft, google
        std::string client; // the id of the app registration
        std::string secret; // Google gives desktop apps one; it is no secret between the two of them
        std::string test; // stands in for the provider in tests; only on this computer
        std::vector<std::string> parts; // calendar, contacts, tasks: what to ask for besides mail

        std::string address(const std::string &what) const; // authorize, token, graph, calendar, people, tasks
    };

    struct SignedIn {
        std::string address, name;
        std::string refreshToken;
        std::vector<std::string> scopes; // what the user allowed
    };

    // Opens the browser and waits until the user is done there, 5 minutes at most.
    SignedIn signIn(HANDLE stop, HANDLE cancel, const Provider &provider, const std::string &hint,
                    const std::function<void(const std::string &url)> &browse);

    // Tokens for one account, renewed when they run out. Usable from any thread.
    class Access {
    public:
        // renewed gets every new refresh token, to store it.
        Access(Provider provider, std::string refreshToken, std::function<void(const std::string &)> renewed);

        // resource: mail or data. Throws NetError login when the user has to sign in again.
        std::string token(HANDLE stop, const std::string &resource);
        // The server refused this token.
        void forget(const std::string &token);
        const Provider &provider() const { return provider_; }

    private:
        struct Token {
            std::string value;
            ULONGLONG until = 0;
        };

        std::mutex mutex_;
        const Provider provider_;
        std::string refreshToken_;
        std::function<void(const std::string &)> renewed_;
        std::map<std::string, Token> tokens_;
    };

    // What IMAP and SMTP want to see.
    std::string proof(const std::string &user, const std::string &token);
}
