#include "oauth.h"

#include "mime.h"
#include "text.h"

#include <ws2tcpip.h>
#include <bcrypt.h>

#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>

#include <algorithm>
#include <sstream>

using winrt::Windows::Data::Json::JsonObject;

namespace {
    constexpr ULONGLONG kPatience = 5 * 60'000;

    std::string string(const JsonObject &json, const wchar_t *name) {
        const auto value = json.TryLookup(name);
        return value && value.ValueType() == winrt::Windows::Data::Json::JsonValueType::String
                   ? winrt::to_string(value.GetString()) : std::string();
    }

    std::string base64Url(std::string_view bytes) {
        std::string result = mime::toBase64(bytes);
        std::erase_if(result, [](char c) { return c == '=' || c == '\r' || c == '\n'; });
        std::ranges::replace(result, '+', '-');
        std::ranges::replace(result, '/', '_');
        return result;
    }

    std::string random() {
        std::string bytes(32, '\0');
        if (BCryptGenRandom(nullptr, reinterpret_cast<PUCHAR>(bytes.data()), ULONG(bytes.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) {
            throw std::runtime_error("no random numbers");
        }
        return base64Url(bytes);
    }

    std::string sha256(std::string value) {
        std::string hash(32, '\0');
        if (BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, reinterpret_cast<PUCHAR>(value.data()), ULONG(value.size()),
                       reinterpret_cast<PUCHAR>(hash.data()), ULONG(hash.size())) != 0) {
            throw std::runtime_error("no SHA-256");
        }
        return hash;
    }

    std::string form(const std::vector<std::pair<std::string, std::string>> &fields) {
        std::string result;
        for (const auto &[name, value]: fields) {
            if (value.empty()) continue;
            if (!result.empty()) result += '&';
            result += name + "=" + http::escape(value);
        }
        return result;
    }

    std::string joined(const std::vector<std::string> &values) {
        std::string result;
        for (const std::string &value: values) result += (result.empty() ? "" : " ") + value;
        return result;
    }

    // Only the chosen parts. Mail needs the full scope: there is no smaller one for IMAP.
    std::vector<std::string> scopes(const oauth::Provider &provider, const std::string &resource) {
        std::vector<std::string> result;
        const bool microsoft = provider.name == "microsoft", all = resource.empty(), mail = all || resource == "mail", data = all || resource == "data";
        const auto wants = [&](const char *part) { return data && std::ranges::find(provider.parts, part) != provider.parts.end(); };
        if (microsoft) {
            if (mail) result = {"https://outlook.office.com/IMAP.AccessAsUser.All", "https://outlook.office.com/SMTP.Send"};
            if (wants("calendar")) result.push_back("https://graph.microsoft.com/Calendars.ReadWrite");
            if (wants("contacts")) result.push_back("https://graph.microsoft.com/Contacts.ReadWrite");
            if (wants("contacts")) result.push_back("https://graph.microsoft.com/People.Read"); // the address book of the organisation
            if (data) result.push_back("https://graph.microsoft.com/MailboxSettings.ReadWrite"); // for automatic replies
            if (wants("tasks")) result.push_back("https://graph.microsoft.com/Tasks.ReadWrite");
            // Asked for apart from the rest, so that everything else works without it.
            if (all || resource == "sorting") result.push_back("https://graph.microsoft.com/Mail.ReadBasic"); // Focused and Other
            // Only for who asks for them: recalling needs more than reading, and an administrator has to approve the rooms.
            const auto chosen = [&](const char *part) { return (all || resource == part) && std::ranges::find(provider.parts, part) != provider.parts.end(); };
            if (chosen("recall")) result.push_back("https://graph.microsoft.com/Mail.ReadWrite");
            if (chosen("rooms")) result.push_back("https://graph.microsoft.com/Place.Read.All");
        } else {
            if (mail) result = {"https://mail.google.com/"};
            if (wants("calendar")) result.push_back("https://www.googleapis.com/auth/calendar");
            if (wants("contacts")) result.push_back("https://www.googleapis.com/auth/contacts");
            if (wants("contacts")) result.push_back("https://www.googleapis.com/auth/directory.readonly");
            if (wants("tasks")) result.push_back("https://www.googleapis.com/auth/tasks");
            if (data) result.push_back("https://www.googleapis.com/auth/gmail.settings.basic"); // for automatic replies
        }
        return result;
    }

    // Waits for the browser on an address only this computer can reach.
    class Listener {
    public:
        Listener() {
            WSADATA data;
            WSAStartup(MAKEWORD(2, 2), &data);
            socket_ = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            const BOOL yes = TRUE;
            setsockopt(socket_, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char *>(&yes), sizeof yes);
            sockaddr_in here{};
            here.sin_family = AF_INET;
            here.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            int size = sizeof here;
            if (bind(socket_, reinterpret_cast<sockaddr *>(&here), size) != 0 || listen(socket_, 8) != 0 ||
                getsockname(socket_, reinterpret_cast<sockaddr *>(&here), &size) != 0) {
                closesocket(socket_);
                WSACleanup();
                throw NetError("failed", "could not wait for the browser");
            }
            port_ = ntohs(here.sin_port);
        }

        ~Listener() {
            closesocket(socket_);
            WSACleanup();
        }

        Listener(const Listener &) = delete;
        Listener &operator=(const Listener &) = delete;

        int port() const { return port_; }

        // The fields the provider sent along; anything without the right state is ignored.
        std::map<std::string, std::string> wait(const std::string &state, const std::function<void()> &check) {
            for (;;) {
                if (!readable(socket_, check)) continue;
                const SOCKET browser = accept(socket_, nullptr, nullptr);
                if (browser == INVALID_SOCKET) continue;
                std::map<std::string, std::string> fields;
                try {
                    fields = query(read(browser, check));
                } catch (...) {
                    closesocket(browser);
                    throw;
                }
                const bool ours = fields["state"] == state;
                const std::string page = !ours ? "" : "<!doctype html><meta charset=utf-8><title>RE:WTF</title>"
                    "<body style=\"background:#0a0a0c;color:#e8ff00;font:600 20px sans-serif;display:grid;place-items:center;height:90vh\">" +
                    std::string(fields.contains("code") ? "Signed in. You can close this tab." : "Not signed in. You can close this tab.");
                const std::string reply = std::string(ours ? "HTTP/1.1 200 OK" : "HTTP/1.1 404 Not Found") +
                    "\r\nContent-Type: text/html; charset=utf-8\r\nCache-Control: no-store\r\nReferrer-Policy: no-referrer\r\n"
                    "Connection: close\r\nContent-Length: " + std::to_string(page.size()) + "\r\n\r\n" + page;
                ::send(browser, reply.data(), int(reply.size()), 0);
                shutdown(browser, SD_SEND);
                closesocket(browser);
                if (ours) return fields;
            }
        }

    private:
        static bool readable(SOCKET socket, const std::function<void()> &check) {
            check();
            fd_set set;
            FD_ZERO(&set);
            FD_SET(socket, &set);
            const timeval time{0, 200'000};
            return select(0, &set, nullptr, nullptr, &time) > 0;
        }

        // The first line of the request. A browser that opens a connection and says nothing gets 2 seconds.
        static std::string read(SOCKET browser, const std::function<void()> &check) {
            std::string all;
            for (int turns = 0; turns < 10 && all.size() < 16'384 && all.find("\r\n\r\n") == std::string::npos;) {
                if (!readable(browser, check)) {
                    ++turns;
                    continue;
                }
                char part[2048];
                const int size = recv(browser, part, sizeof part, 0);
                if (size <= 0) break;
                all.append(part, size_t(size));
            }
            return all.substr(0, all.find("\r\n"));
        }

        static std::map<std::string, std::string> query(const std::string &line) {
            std::map<std::string, std::string> result;
            if (!line.starts_with("GET /?")) return result;
            std::istringstream fields(line.substr(6, line.find(' ', 6) - 6));
            for (std::string field; std::getline(fields, field, '&');) {
                const size_t equals = field.find('=');
                if (equals != std::string::npos) result[field.substr(0, equals)] = http::unescape(field.substr(equals + 1));
            }
            return result;
        }

        SOCKET socket_ = INVALID_SOCKET;
        int port_ = 0;
    };

    JsonObject requestToken(HANDLE stop, const oauth::Provider &provider, std::vector<std::pair<std::string, std::string>> fields) {
        fields.emplace_back("client_id", provider.client);
        if (!provider.secret.empty()) fields.emplace_back("client_secret", provider.secret);
        Http http(stop);
        const HttpReply reply = http.send("POST", Url::parse(provider.address("token")),
                                          {{"Content-Type", "application/x-www-form-urlencoded"}, {"Accept", "application/json"}},
                                          form(fields));
        JsonObject json{nullptr};
        if (!JsonObject::TryParse(winrt::to_hstring(reply.body), json)) {
            throw NetError("server", "the sign-in server answered " + std::to_string(reply.status));
        }
        if (reply.status != 200) {
            const std::string error = string(json, L"error");
            std::string detail = text::clean(string(json, L"error_description"));
            detail = detail.substr(0, detail.find('\n'));
            throw NetError(reply.status >= 500 ? "server" : error == "invalid_client" || error == "unauthorized_client" ? "client" : "login",
                           detail.empty() ? error : detail);
        }
        if (string(json, L"access_token").empty()) throw NetError("server", "the sign-in server sent no token");
        return json;
    }

    // Who signed in. It came straight from the provider over TLS, so the signature adds nothing.
    JsonObject claims(const std::string &idToken) {
        const size_t first = idToken.find('.'), second = idToken.find('.', first + 1);
        JsonObject json;
        if (first == std::string::npos || second == std::string::npos) return json;
        std::string part = idToken.substr(first + 1, second - first - 1);
        std::ranges::replace(part, '-', '+');
        std::ranges::replace(part, '_', '/');
        JsonObject::TryParse(winrt::to_hstring(mime::base64(part)), json);
        return json ? json : JsonObject();
    }
}

std::string oauth::Provider::address(const std::string &what) const {
    if (!test.empty()) {
        const Url url = Url::parse(test);
        if (url.host != "localhost" && url.host != "127.0.0.1") throw NetError("insecure", "tests only run on this computer");
        return url.origin() + "/" + what;
    }
    static const std::map<std::string, std::string> kMicrosoft = {
        {"authorize", "https://login.microsoftonline.com/common/oauth2/v2.0/authorize"},
        {"token", "https://login.microsoftonline.com/common/oauth2/v2.0/token"},
        {"graph", "https://graph.microsoft.com/v1.0"},
        {"beta", "https://graph.microsoft.com/beta"},
    };
    static const std::map<std::string, std::string> kGoogle = {
        {"authorize", "https://accounts.google.com/o/oauth2/v2/auth"},
        {"token", "https://oauth2.googleapis.com/token"},
        {"calendar", "https://www.googleapis.com/calendar/v3"},
        {"gmail", "https://gmail.googleapis.com/gmail/v1"},
        {"people", "https://people.googleapis.com/v1"},
        {"tasks", "https://tasks.googleapis.com/tasks/v1"},
    };
    return (name == "microsoft" ? kMicrosoft : kGoogle).at(what);
}

oauth::SignedIn oauth::signIn(HANDLE stop, HANDLE cancel, const Provider &provider, const std::string &hint,
                              const std::function<void(const std::string &)> &browse) {
    const bool microsoft = provider.name == "microsoft";
    Listener listener;
    const std::string back = std::string(microsoft ? "http://localhost:" : "http://127.0.0.1:") + std::to_string(listener.port());
    const std::string state = random(), verifier = random();
    std::vector<std::string> asked = scopes(provider, "");
    asked.insert(asked.end(), {"openid", "email", "profile"});
    if (microsoft) asked.push_back("offline_access");
    browse(provider.address("authorize") + "?" + form({
        {"client_id", provider.client}, {"response_type", "code"}, {"redirect_uri", back}, {"scope", joined(asked)},
        {"state", state}, {"code_challenge", base64Url(sha256(verifier))}, {"code_challenge_method", "S256"},
        {"login_hint", hint}, {"access_type", microsoft ? "" : "offline"}, {"prompt", microsoft ? "select_account" : "consent"},
    }));
    const ULONGLONG started = GetTickCount64();
    const auto fields = listener.wait(state, [&] {
        if (WaitForSingleObject(stop, 0) == WAIT_OBJECT_0) throw Stopped{};
        if (WaitForSingleObject(cancel, 0) == WAIT_OBJECT_0) throw NetError("cancelled", "the sign-in was cancelled");
        if (GetTickCount64() - started > kPatience) throw NetError("timeout", "nobody signed in");
    });
    const auto code = fields.find("code");
    if (code == fields.end()) {
        const auto error = fields.find("error"), detail = fields.find("error_description");
        const std::string reason = error == fields.end() ? "" : error->second;
        throw NetError(reason == "access_denied" ? "cancelled" : "login",
                       text::clean(detail == fields.end() ? reason : detail->second));
    }
    // Microsoft gives a token for one service at a time; the rest follows with the refresh token.
    const JsonObject json = requestToken(stop, provider, {
        {"grant_type", "authorization_code"}, {"code", code->second}, {"redirect_uri", back}, {"code_verifier", verifier},
        {"scope", microsoft ? joined(scopes(provider, "mail")) + " offline_access openid email profile" : ""},
    });
    SignedIn result;
    const JsonObject who = claims(string(json, L"id_token"));
    result.address = text::clean(string(who, L"email"));
    if (result.address.empty()) result.address = text::clean(string(who, L"preferred_username"));
    result.name = text::clean(string(who, L"name"));
    result.refreshToken = string(json, L"refresh_token");
    std::istringstream allowed(string(json, L"scope"));
    for (std::string scope; allowed >> scope;) result.scopes.push_back(scope);
    if (result.refreshToken.empty() || result.address.empty()) throw NetError("server", "the sign-in server sent too little");
    // Google lets people untick what an app asks for.
    if (!microsoft && !result.scopes.empty() && std::ranges::find(result.scopes, "https://mail.google.com/") == result.scopes.end()) {
        throw NetError("denied", "access to mail was not allowed");
    }
    return result;
}

oauth::Access::Access(Provider provider, std::string refreshToken, std::function<void(const std::string &)> renewed)
    : provider_(std::move(provider)), refreshToken_(std::move(refreshToken)), renewed_(std::move(renewed)) {}

std::string oauth::Access::token(HANDLE stop, const std::string &resource) {
    std::lock_guard lock(mutex_);
    const bool microsoft = provider_.name == "microsoft";
    Token &token = tokens_[microsoft ? resource : ""];
    if (!token.value.empty() && GetTickCount64() < token.until) return token.value;
    if (refreshToken_.empty()) throw NetError("login", "sign in again");
    const JsonObject json = requestToken(stop, provider_, {
        {"grant_type", "refresh_token"}, {"refresh_token", refreshToken_},
        {"scope", microsoft ? joined(scopes(provider_, resource)) + " offline_access" : ""},
    });
    token.value = string(json, L"access_token");
    const double seconds = json.GetNamedNumber(L"expires_in", 3600);
    token.until = GetTickCount64() + ULONGLONG(std::max(seconds - 120, 30.0) * 1000);
    if (const std::string next = string(json, L"refresh_token"); !next.empty() && next != refreshToken_) {
        refreshToken_ = next;
        renewed_(next);
    }
    return token.value;
}

void oauth::Access::forget(const std::string &token) {
    std::lock_guard lock(mutex_);
    std::erase_if(tokens_, [&](const auto &entry) { return entry.second.value == token; });
}

std::string oauth::proof(const std::string &user, const std::string &token) {
    return mime::toBase64("user=" + user + "\x01" "auth=Bearer " + token + "\x01\x01");
}
