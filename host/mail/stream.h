#pragma once

#include <winsock2.h>
#include <windows.h>

#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>

enum class Security { Tls, StartTls, None };

struct Server {
    std::string host;
    int port = 0;
    Security security = Security::Tls;
    // SHA-256 of a certificate the user chose to trust although Windows does not.
    std::string trustedCertificate;
};

// Why a connection failed, as a code the UI can translate.
class NetError : public std::runtime_error {
public:
    NetError(std::string code, const std::string &detail, std::string certificate = {})
        : std::runtime_error(detail), code(std::move(code)), certificate(std::move(certificate)) {}

    std::string code; // offline, host, refused, timeout, certificate, insecure, closed, protocol, login, server
    std::string certificate;
};

// What a Windows error code means.
std::string describe(DWORD error);

// The app is closing or the account changed; not an error to show.
struct Stopped {};

// A blocking connection for a background thread. Passwords are never sent over it unencrypted:
// Security::None only connects to this computer itself. TLS is Windows' own (Schannel), 1.2 or newer.
class Stream {
public:
    // stop: a manual reset event that makes every call throw Stopped.
    explicit Stream(HANDLE stop);
    ~Stream();
    Stream(const Stream &) = delete;
    Stream &operator=(const Stream &) = delete;

    void connect(const Server &server);
    // Switches to TLS after STARTTLS. Whatever arrived unencrypted before is thrown away.
    void upgrade();
    void close();

    std::string line(); // without the line end
    std::string bytes(size_t count);
    void write(std::string_view data);
    // Waits for data. False when it took too long or wake was set.
    bool waitForData(HANDLE wake, DWORD milliseconds);

private:
    struct Tls;

    void dial();
    void handshake(bool first);
    void checkCertificate();
    void more(); // at least one byte more in buffer_
    bool pump(); // takes in what there is; false when that is nothing readable yet
    bool receive(std::string &into); // false when nothing has arrived
    void sendAll(std::string_view data);
    // Waits until something happens on the socket. False when it took too long or wake was set.
    bool wait(DWORD milliseconds, HANDLE wake = nullptr);

    HANDLE stop_;
    HANDLE changed_;
    Server server_;
    SOCKET socket_ = INVALID_SOCKET;
    std::unique_ptr<Tls> tls_;
    std::string encrypted_; // received, not decrypted yet
    std::string buffer_;
    size_t start_ = 0;
};
