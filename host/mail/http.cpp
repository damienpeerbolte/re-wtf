#include "http.h"

#include "text.h"

#include <charconv>

namespace {
    constexpr size_t kMaxBody = 64 << 20;
    constexpr int kMaxHeaders = 200;

    size_t number(std::string_view value, int base) {
        size_t result = 0;
        const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), result, base);
        if (error != std::errc() || end == value.data()) throw NetError("protocol", "the server sent a wrong length");
        return result;
    }
}

Url Url::parse(const std::string &text) {
    const std::string value = text::trim(text);
    Url url;
    size_t start;
    if (text::startsWithNoCase(value, "https://")) {
        start = 8;
    } else if (text::startsWithNoCase(value, "http://")) {
        start = 7;
        url.secure = false;
        url.port = 80;
    } else {
        throw NetError("host", "not a web address: " + text::clean(value));
    }
    for (const char c: value) if (static_cast<unsigned char>(c) <= ' ') throw NetError("host", "not a web address");
    const size_t end = std::min(value.find_first_of("/?#", start), value.size());
    std::string host = value.substr(start, end - start);
    if (host.find('@') != std::string::npos) throw NetError("host", "a web address cannot hold a password");
    if (const size_t colon = host.rfind(':'); colon != std::string::npos) {
        const size_t port = number(host.substr(colon + 1), 10);
        if (port == 0 || port > 65535) throw NetError("host", "wrong port");
        url.port = int(port);
        host.resize(colon);
    }
    if (host.empty()) throw NetError("host", "not a web address");
    url.host = text::lower(host);
    url.path = value.substr(end, value.find('#', end) - end);
    if (url.path.empty() || url.path[0] != '/') url.path = "/" + url.path;
    return url;
}

std::string Url::origin() const {
    const bool usual = port == (secure ? 443 : 80);
    return (secure ? "https://" : "http://") + host + (usual ? "" : ":" + std::to_string(port));
}

std::string Url::text() const { return origin() + path; }

Url Url::resolve(const std::string &link) const {
    if (text::startsWithNoCase(link, "https://") || text::startsWithNoCase(link, "http://")) return parse(link);
    if (link.starts_with("//")) return parse((secure ? "https:" : "http:") + link);
    if (link.starts_with("/")) return parse(origin() + link);
    const std::string page = path.substr(0, path.find('?'));
    return parse(origin() + page.substr(0, page.rfind('/') + 1) + link);
}

std::string http::escape(std::string_view value) {
    std::string result;
    for (const char c: value) {
        const auto byte = static_cast<unsigned char>(c);
        if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c && strchr("-._~", c))) {
            result += c;
        } else {
            result += '%';
            result += "0123456789ABCDEF"[byte >> 4];
            result += "0123456789ABCDEF"[byte & 15];
        }
    }
    return result;
}

std::string http::unescape(std::string_view value) {
    std::string result;
    for (size_t i = 0; i < value.size(); ++i) {
        unsigned byte = 0;
        if (value[i] == '%' && i + 2 < value.size() &&
            std::from_chars(value.data() + i + 1, value.data() + i + 3, byte, 16).ptr == value.data() + i + 3) {
            result += char(byte);
            i += 2;
        } else {
            result += value[i] == '+' ? ' ' : value[i];
        }
    }
    return result;
}

Http::Http(HANDLE stop, std::string trustedCertificate) : stop_(stop), certificate_(std::move(trustedCertificate)) {}

HttpReply Http::send(const std::string &method, const Url &url, const Headers &headers, const std::string &body) {
    std::string request = method + " " + url.path + " HTTP/1.1\r\nHost: " + url.origin().substr(url.secure ? 8 : 7) +
                          "\r\nUser-Agent: rewtf\r\nAccept-Encoding: identity\r\n";
    for (const auto &[name, value]: headers) {
        if (value.find_first_of("\r\n") != std::string::npos) throw NetError("protocol", "a header cannot hold a line end");
        request += name + ": " + value + "\r\n";
    }
    if (!body.empty() || method == "POST") request += "Content-Length: " + std::to_string(body.size()) + "\r\n";
    request += "\r\n" + body;

    const bool reused = stream_ && origin_ == url.origin();
    for (int attempt = reused ? 0 : 1;; ++attempt) {
        if (attempt == 1) {
            stream_ = std::make_unique<Stream>(stop_);
            stream_->connect({url.host, url.port, url.secure ? Security::Tls : Security::None, certificate_});
            origin_ = url.origin();
        }
        try {
            stream_->write(request);
            return receive(method);
        } catch (const NetError &) {
            stream_.reset();
            if (attempt > 0) throw; // the first time the server had only hung up in the meantime
        }
    }
}

HttpReply Http::receive(const std::string &method) {
    HttpReply reply;
    do {
        const std::string line = stream_->line();
        if (!line.starts_with("HTTP/1.") || line.size() < 12) throw NetError("protocol", text::clean(line.substr(0, 200)));
        reply.status = int(number(std::string_view(line).substr(9, 3), 10));
        reply.headers.clear();
        for (int count = 0;; ++count) {
            const std::string header = stream_->line();
            if (header.empty()) break;
            if (count > kMaxHeaders) throw NetError("protocol", "too many headers");
            const size_t colon = header.find(':');
            if (colon == std::string::npos) continue;
            std::string &value = reply.headers[text::lower(header.substr(0, colon))];
            value += (value.empty() ? "" : ", ") + text::trim(header.substr(colon + 1));
        }
    } while (reply.status / 100 == 1);

    const auto tooLarge = [] { return NetError("protocol", "the answer is too large"); };
    bool ends = true; // whether the server says where the answer ends
    if (method == "HEAD" || reply.status == 204 || reply.status == 304) {
    } else if (text::lower(reply.headers["transfer-encoding"]).find("chunked") != std::string::npos) {
        for (;;) {
            const std::string line = stream_->line();
            const size_t size = number(text::trim(line.substr(0, line.find(';'))), 16);
            if (size > kMaxBody || reply.body.size() + size > kMaxBody) throw tooLarge();
            if (size == 0) break;
            reply.body += stream_->bytes(size);
            stream_->line();
        }
        while (!stream_->line().empty()) {}
    } else if (!reply.headers["content-length"].empty()) {
        const size_t size = number(reply.headers["content-length"], 10);
        if (size > kMaxBody) throw tooLarge();
        if (size) reply.body = stream_->bytes(size);
    } else {
        ends = false;
        try {
            for (;;) {
                reply.body += stream_->bytes(1);
                if (reply.body.size() > kMaxBody) throw tooLarge();
            }
        } catch (const NetError &error) {
            if (error.code != "closed") throw;
        }
    }
    if (!ends || text::lower(reply.headers["connection"]).find("close") != std::string::npos) stream_.reset();
    return reply;
}
