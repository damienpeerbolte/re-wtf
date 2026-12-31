#pragma once

#include "stream.h"

#include <map>
#include <memory>
#include <string>

struct Url {
    bool secure = true;
    std::string host;
    int port = 443;
    std::string path = "/"; // with the query

    // Throws when it is not an http(s) address, or holds a name or password.
    static Url parse(const std::string &text);
    std::string text() const;
    std::string origin() const;
    // What a link on this page points to.
    Url resolve(const std::string &link) const;
};

namespace http {
    std::string escape(std::string_view value); // for in a query or form
    std::string unescape(std::string_view value);
}

struct HttpReply {
    int status = 0;
    std::map<std::string, std::string> headers; // names in lower case
    std::string body;
};

// Requests over the same connection as mail: TLS with the same certificate rules, and unencrypted
// only to this computer itself. Redirects are not followed; the caller decides who gets a password.
class Http {
public:
    explicit Http(HANDLE stop, std::string trustedCertificate = {});

    using Headers = std::map<std::string, std::string>;
    HttpReply send(const std::string &method, const Url &url, const Headers &headers = {}, const std::string &body = {});

private:
    HttpReply receive(const std::string &method);

    HANDLE stop_;
    std::string certificate_;
    std::unique_ptr<Stream> stream_;
    std::string origin_; // where stream_ is connected to
};
