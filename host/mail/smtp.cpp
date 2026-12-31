#include "smtp.h"

#include "mime.h"
#include "oauth.h"
#include "text.h"

#include <algorithm>

namespace {
    // All lines of one answer; throws when it is not the expected kind (2 = done, 3 = go on).
    std::string answer(Stream &stream, char expected, const char *failure = "server") {
        std::string all;
        for (;;) {
            const std::string line = stream.line();
            all += line + "\n";
            if (line.size() > 3 && line[3] == '-') continue;
            if (line.starts_with('4') && std::string(failure) != "login") throw NetError("busy", text::clean(all));
            if (line.empty() || line[0] != expected) throw NetError(failure, text::clean(all));
            return all;
        }
    }

    std::string hello(Stream &stream) {
        stream.write("EHLO [127.0.0.1]\r\n");
        return text::lower(answer(stream, '2'));
    }

    // Connects and signs in; gives what the server offers.
    std::string open(Stream &stream, const Server &server, const Login &login) {
        stream.connect(server);
        answer(stream, '2');
        std::string offers = hello(stream);
        if (server.security == Security::StartTls) {
            if (offers.find("starttls") == std::string::npos) {
                throw NetError("insecure", server.host + " does not offer STARTTLS");
            }
            stream.write("STARTTLS\r\n");
            answer(stream, '2');
            stream.upgrade();
            offers = hello(stream);
    }
        const size_t auth = offers.find("auth ");
        const std::string methods = auth == std::string::npos ? "" : offers.substr(auth, offers.find('\n', auth) - auth);
        if (login.token) {
            if (methods.find("xoauth2") == std::string::npos) throw NetError("login", "the server does not accept this kind of sign-in");
            stream.write("AUTH XOAUTH2 " + oauth::proof(login.user, login.password) + "\r\n");
            answer(stream, '2', "login");
        } else if (methods.find("plain") != std::string::npos) {
            stream.write("AUTH PLAIN " + mime::toBase64(std::string(1, '\0') + login.user + std::string(1, '\0') + login.password) + "\r\n");
            answer(stream, '2', "login");
        } else if (methods.find("login") != std::string::npos) {
            stream.write("AUTH LOGIN\r\n");
            answer(stream, '3', "login");
            stream.write(mime::toBase64(login.user) + "\r\n");
            answer(stream, '3', "login");
            stream.write(mime::toBase64(login.password) + "\r\n");
            answer(stream, '2', "login");
        } else {
            throw NetError("login", "the server does not accept passwords");
    }
        return offers;
    }
}

void testSmtp(HANDLE stop, const Server &server, const Login &login) {
    Stream stream(stop);
    open(stream, server, login);
    stream.write("QUIT\r\n");
}

void sendSmtp(HANDLE stop, const Server &server, const Login &login, const Envelope &envelope, const std::string &data) {
    Stream stream(stop);
    const std::string offers = open(stream, server, login);
    const auto offered = [&](const std::string &what) { return offers.find("250-" + what) != std::string::npos || offers.find("250 " + what) != std::string::npos; };
    const auto international = [](const std::string &address) {
        return std::ranges::any_of(address, [](unsigned char c) { return c >= 0x80; });
    };
    const bool utf8 = international(envelope.from) || std::ranges::any_of(envelope.to, international);
    if (utf8 && !offered("smtputf8")) throw NetError("recipient", "this server cannot handle addresses with these characters");
    const size_t size = offers.find("size ");
    const long long limit = size == std::string::npos ? 0 : atoll(offers.c_str() + size + 5);
    if (limit > 0 && int64_t(data.size()) > limit) throw NetError("tooLarge", std::to_string(limit / 1'000'000) + " MB");

    const bool receipt = envelope.receipt && offered("dsn");
    stream.write("MAIL FROM:<" + envelope.from + ">" + (utf8 ? " SMTPUTF8" : "") + (receipt ? " RET=HDRS" : "") + "\r\n");
    answer(stream, '2', "sender");
    for (const std::string &to: envelope.to) {
        stream.write("RCPT TO:<" + to + ">" + (receipt ? " NOTIFY=SUCCESS,FAILURE,DELAY" : "") + "\r\n");
        try {
            answer(stream, '2', "recipient");
        } catch (const NetError &error) {
            if (error.code == "recipient") throw NetError("recipient", to + ": " + std::string(error.what()));
            throw;
        }
    }
    stream.write("DATA\r\n");
    answer(stream, '3');
    // A dot at the start of a line would end the mail.
    std::string out;
    out.reserve(data.size() + data.size() / 100);
    for (size_t i = 0; i < data.size(); ++i) {
        if (data[i] == '.' && (i == 0 || data[i - 1] == '\n')) out += '.';
        out += data[i];
    }
    if (!out.ends_with("\r\n")) out += "\r\n";
    stream.write(out);
    try {
        stream.write(".\r\n");
        answer(stream, '2', "unwanted");
    } catch (const NetError &error) {
        if (error.code == "unwanted") throw;
        throw NetError("unsure", std::string(error.what()));
    } catch (const Stopped &) {
        throw NetError("unsure", "the app was closed");
    }
    try {
        stream.write("QUIT\r\n");
    } catch (const NetError &) {} // it was sent
}
