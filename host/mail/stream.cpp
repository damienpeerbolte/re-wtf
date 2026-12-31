#define SECURITY_WIN32
#define SCHANNEL_USE_BLACKLISTS
#define CERT_CHAIN_PARA_HAS_EXTRA_FIELDS

#include "stream.h"

#include "text.h"

#include <ws2tcpip.h>
#include <winternl.h>

#include <schannel.h>
#include <security.h>
#include <wincrypt.h>

#include <algorithm>
#include <format>
#include <optional>

// Always in English, like the rest of the app; Windows itself answers in its own language.
std::string describe(DWORD error) {
    switch (error) {
        case DWORD(CERT_E_UNTRUSTEDROOT):
        case DWORD(CERT_E_CHAINING): return "It was not issued by an authority Windows trusts.";
        case DWORD(CERT_E_EXPIRED): return "It has expired or is not valid yet.";
        case DWORD(CERT_E_CN_NO_MATCH): return "It belongs to a different server name.";
        case DWORD(CERT_E_REVOKED):
        case DWORD(CRYPT_E_REVOKED): return "It has been revoked.";
        default: break;
    }
    wchar_t message[512];
    const DWORD size = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, error,
                                      MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US), message, DWORD(std::size(message)), nullptr);
    return size ? text::trim(text::narrow({message, size})) : std::format("Windows error 0x{:08X}", error);
}

namespace {
    constexpr DWORD kTimeout = 30'000;
    constexpr DWORD kConnectTimeout = 10'000; // per address
    constexpr DWORD kRevocationTimeout = 5'000;
    constexpr size_t kMaxLine = 16 << 20;
    constexpr int kChunk = 64 << 10;
    constexpr DWORD kTlsFlags = ISC_REQ_CONFIDENTIALITY | ISC_REQ_INTEGRITY | ISC_REQ_REPLAY_DETECT | ISC_REQ_SEQUENCE_DETECT |
                                ISC_REQ_STREAM | ISC_REQ_ALLOCATE_MEMORY | ISC_REQ_MANUAL_CRED_VALIDATION | ISC_REQ_USE_SUPPLIED_CREDS;

    bool isThisComputer(const std::string &host) {
        const std::string name = text::lower(host);
        return name == "localhost" || name == "127.0.0.1" || name == "::1";
    }

    NetError socketError(int error) {
        switch (error) {
            case WSAHOST_NOT_FOUND:
            case WSANO_DATA: return {"host", describe(error)};
            case WSAECONNREFUSED: return {"refused", describe(error)};
            case WSAETIMEDOUT: return {"timeout", describe(error)};
            case WSATRY_AGAIN:
            case WSAENETDOWN:
            case WSAENETUNREACH:
            case WSAEHOSTUNREACH: return {"offline", describe(error)};
            default: return {"closed", describe(error)};
        }
    }

    struct Winsock {
        Winsock() {
            WSADATA data;
            WSAStartup(MAKEWORD(2, 2), &data);
        }
    };

    struct FreeCertificate {
        void operator()(const CERT_CONTEXT *certificate) const { CertFreeCertificateContext(certificate); }
    };

    struct FreeChain {
        void operator()(const CERT_CHAIN_CONTEXT *chain) const { CertFreeCertificateChain(chain); }
    };

    std::string fingerprint(const CERT_CONTEXT &certificate) {
        BYTE hash[32];
        DWORD size = sizeof hash;
        if (!CryptHashCertificate2(L"SHA256", 0, nullptr, certificate.pbCertEncoded, certificate.cbCertEncoded, hash, &size)) return {};
        std::string hex;
        for (DWORD i = 0; i < size; ++i) {
            hex += "0123456789abcdef"[hash[i] >> 4];
            hex += "0123456789abcdef"[hash[i] & 15];
        }
        return hex;
    }

    // What Windows has against this certificate for this server; 0 when it is fine.
    DWORD problemWith(const CERT_CONTEXT &certificate, const std::string &host) {
        LPSTR usage = const_cast<LPSTR>(szOID_PKIX_KP_SERVER_AUTH);
        CERT_CHAIN_PARA wanted{sizeof wanted};
        wanted.RequestedUsage.dwType = USAGE_MATCH_TYPE_OR;
        wanted.RequestedUsage.Usage = {1, &usage};
        wanted.dwUrlRetrievalTimeout = kRevocationTimeout;
        const CERT_CHAIN_CONTEXT *found = nullptr;
        if (!CertGetCertificateChain(nullptr, &certificate, nullptr, certificate.hCertStore, &wanted,
                                     CERT_CHAIN_REVOCATION_CHECK_CHAIN_EXCLUDE_ROOT | CERT_CHAIN_REVOCATION_ACCUMULATIVE_TIMEOUT,
                                     nullptr, &found)) return GetLastError();
        const std::unique_ptr<const CERT_CHAIN_CONTEXT, FreeChain> chain(found);
        std::wstring name = text::wide(host);
        SSL_EXTRA_CERT_CHAIN_POLICY_PARA server{{sizeof server}};
        server.dwAuthType = AUTHTYPE_SERVER;
        server.pwszServerName = name.data();
        CERT_CHAIN_POLICY_PARA policy{sizeof policy};
        policy.dwFlags = CERT_CHAIN_POLICY_IGNORE_ALL_REV_UNKNOWN_FLAGS; // revoked is refused, unreachable is not
        policy.pvExtraPolicyPara = &server;
        CERT_CHAIN_POLICY_STATUS status{sizeof status};
        if (!CertVerifyCertificateChainPolicy(CERT_CHAIN_POLICY_SSL, chain.get(), &policy, &status)) return GetLastError();
        return status.dwError;
    }
}

struct Stream::Tls {
    CredHandle credentials{};
    CtxtHandle context{};
    bool hasCredentials = false, hasContext = false;
    SecPkgContext_StreamSizes sizes{};

    ~Tls() {
        if (hasContext) DeleteSecurityContext(&context);
        if (hasCredentials) FreeCredentialsHandle(&credentials);
    }
};

Stream::Stream(HANDLE stop) : stop_(stop), changed_(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {
    static const Winsock winsock;
}

Stream::~Stream() {
    close();
    CloseHandle(changed_);
}

void Stream::close() {
    tls_.reset();
    if (socket_ != INVALID_SOCKET) closesocket(std::exchange(socket_, INVALID_SOCKET));
    encrypted_.clear();
    buffer_.clear();
    start_ = 0;
}

bool Stream::wait(DWORD milliseconds, HANDLE wake) {
    const HANDLE handles[] = {stop_, changed_, wake};
    switch (WaitForMultipleObjects(wake ? 3 : 2, handles, FALSE, milliseconds)) {
        case WAIT_OBJECT_0: throw Stopped{};
        case WAIT_OBJECT_0 + 1: return true;
        default: return false;
    }
}

// ---- Connecting ----

void Stream::connect(const Server &server) {
    close();
    server_ = server;
    if (server.security == Security::None && !isThisComputer(server.host)) {
        throw NetError("insecure", "refusing an unencrypted connection to " + server.host);
    }
    dial();
    if (server.security == Security::Tls) upgrade();
}

void Stream::dial() {
    ADDRINFOEXW hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    ADDRINFOEXW *found = nullptr;
    OVERLAPPED looking{};
    ResetEvent(changed_);
    looking.hEvent = changed_;
    HANDLE cancel = nullptr;
    int error = GetAddrInfoExW(text::wide(server_.host).c_str(), std::to_wstring(server_.port).c_str(), NS_DNS, nullptr, &hints,
                               &found, nullptr, &looking, nullptr, &cancel);
    if (error == WSA_IO_PENDING) {
        const HANDLE handles[] = {changed_, stop_};
        const DWORD result = WaitForMultipleObjects(2, handles, FALSE, kTimeout);
        if (result != WAIT_OBJECT_0) {
            GetAddrInfoExCancel(&cancel);
            WaitForSingleObject(changed_, INFINITE); // it still writes to our variables until then
        }
        error = GetAddrInfoExOverlappedResult(&looking);
        if (result == WAIT_OBJECT_0 + 1) {
            if (found) FreeAddrInfoExW(found);
            throw Stopped{};
        }
    }
    const std::unique_ptr<ADDRINFOEXW, void (*)(ADDRINFOEXW *)> addresses(found, [](ADDRINFOEXW *list) {
        if (list) FreeAddrInfoExW(list);
    });
    if (error) throw socketError(error);

    error = WSAHOST_NOT_FOUND;
    for (const ADDRINFOEXW *address = found; address; address = address->ai_next) {
        socket_ = WSASocketW(address->ai_family, SOCK_STREAM, IPPROTO_TCP, nullptr, 0, WSA_FLAG_OVERLAPPED | WSA_FLAG_NO_HANDLE_INHERIT);
        if (socket_ == INVALID_SOCKET) {
            error = WSAGetLastError();
            continue;
        }
        const BOOL on = TRUE;
        setsockopt(socket_, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char *>(&on), sizeof on);
        setsockopt(socket_, SOL_SOCKET, SO_KEEPALIVE, reinterpret_cast<const char *>(&on), sizeof on);
        ResetEvent(changed_);
        WSAEventSelect(socket_, changed_, FD_CONNECT | FD_READ | FD_WRITE | FD_CLOSE);
        error = ::connect(socket_, address->ai_addr, int(address->ai_addrlen)) == 0 ? 0 : WSAGetLastError();
        if (error == WSAEWOULDBLOCK) {
            WSANETWORKEVENTS events{};
            if (!wait(kConnectTimeout)) error = WSAETIMEDOUT;
            else if (WSAEnumNetworkEvents(socket_, changed_, &events) != 0) error = WSAGetLastError();
            else error = events.lNetworkEvents & FD_CONNECT ? events.iErrorCode[FD_CONNECT_BIT] : WSAECONNABORTED;
        }
        if (error == 0) return;
        close();
    }
    throw socketError(error);
}

void Stream::upgrade() {
    encrypted_.clear();
    buffer_.clear();
    start_ = 0;
    tls_ = std::make_unique<Tls>();
    TLS_PARAMETERS parameters{};
    parameters.grbitDisabledProtocols = SP_PROT_SSL2 | SP_PROT_SSL3 | SP_PROT_TLS1_0 | SP_PROT_TLS1_1;
    SCH_CREDENTIALS wanted{};
    wanted.dwVersion = SCH_CREDENTIALS_VERSION;
    // checkCertificate() does the validation, so that it can accept exactly one unknown certificate.
    wanted.dwFlags = SCH_CRED_MANUAL_CRED_VALIDATION | SCH_CRED_NO_DEFAULT_CREDS | SCH_USE_STRONG_CRYPTO;
    wanted.cTlsParameters = 1;
    wanted.pTlsParameters = &parameters;
    const SECURITY_STATUS status = AcquireCredentialsHandleW(nullptr, const_cast<LPWSTR>(UNISP_NAME_W), SECPKG_CRED_OUTBOUND,
                                                             nullptr, &wanted, nullptr, nullptr, &tls_->credentials, nullptr);
    if (status != SEC_E_OK) throw NetError("protocol", describe(DWORD(status)));
    tls_->hasCredentials = true;
    handshake(true);
}

void Stream::handshake(bool first) {
    std::wstring host = text::wide(server_.host);
    for (bool needMore = false;;) {
        if (needMore) {
            const ULONGLONG deadline = GetTickCount64() + kTimeout;
            while (!receive(encrypted_)) {
                const ULONGLONG now = GetTickCount64();
                if (now >= deadline || !wait(DWORD(deadline - now))) throw NetError("timeout", "no answer from " + server_.host);
            }
        }
        SecBuffer in[2] = {{ULONG(encrypted_.size()), SECBUFFER_TOKEN, encrypted_.data()}, {0, SECBUFFER_EMPTY, nullptr}};
        SecBuffer out[1] = {{0, SECBUFFER_TOKEN, nullptr}};
        SecBufferDesc input{SECBUFFER_VERSION, 2, in}, output{SECBUFFER_VERSION, 1, out};
        DWORD flags = 0;
        const SECURITY_STATUS status = InitializeSecurityContextW(
            &tls_->credentials, tls_->hasContext ? &tls_->context : nullptr, host.data(), kTlsFlags, 0, 0,
            tls_->hasContext ? &input : nullptr, 0, tls_->hasContext ? nullptr : &tls_->context, &output, &flags, nullptr);
        if (status == SEC_E_INCOMPLETE_MESSAGE) {
            if (encrypted_.size() > size_t(kMaxLine)) throw NetError("protocol", "handshake too long");
            needMore = true;
            continue;
        }
        const bool hadContext = tls_->hasContext;
        if (!FAILED(status)) tls_->hasContext = true;
        const std::unique_ptr<void, SECURITY_STATUS (WINAPI *)(void *)> token(out[0].pvBuffer, FreeContextBuffer);
        if (out[0].cbBuffer && out[0].pvBuffer) sendAll({static_cast<const char *>(out[0].pvBuffer), out[0].cbBuffer});
        if (FAILED(status)) {
            const bool notTls = status == SEC_E_INVALID_TOKEN || status == SEC_E_ILLEGAL_MESSAGE;
            throw NetError(notTls ? "insecure" : "protocol", describe(DWORD(status)));
        }
        if (status == SEC_I_INCOMPLETE_CREDENTIALS) continue; // it asks for a client certificate; go on without
        if (hadContext) {
            const size_t extra = in[1].BufferType == SECBUFFER_EXTRA ? in[1].cbBuffer : 0;
            encrypted_.erase(0, encrypted_.size() - extra);
        }
        if (status == SEC_E_OK) break;
        needMore = encrypted_.empty();
    }
    if (first) QueryContextAttributesW(&tls_->context, SECPKG_ATTR_STREAM_SIZES, &tls_->sizes);
    checkCertificate();
}

void Stream::checkCertificate() {
    const CERT_CONTEXT *shown = nullptr;
    if (QueryContextAttributesW(&tls_->context, SECPKG_ATTR_REMOTE_CERT_CONTEXT, &shown) != SEC_E_OK || !shown) {
        throw NetError("certificate", server_.host + " shows no certificate");
    }
    const std::unique_ptr<const CERT_CONTEXT, FreeCertificate> certificate(shown);
    const std::string print = fingerprint(*shown);
    if (!server_.trustedCertificate.empty()) {
        if (!print.empty() && print == server_.trustedCertificate) return;
        close();
        throw NetError("certificate", server_.host + " shows a different certificate than before", print);
    }
    if (const DWORD problem = problemWith(*shown, server_.host)) {
        close();
        throw NetError("certificate", describe(problem), print);
    }
}

// ---- Data ----

bool Stream::receive(std::string &into) {
    if (socket_ == INVALID_SOCKET) throw NetError("closed", "not connected");
    const size_t before = into.size();
    into.resize(before + kChunk);
    ResetEvent(changed_);
    const int got = recv(socket_, into.data() + before, kChunk, 0);
    const int error = got < 0 ? WSAGetLastError() : 0;
    into.resize(before + size_t(std::max(got, 0)));
    if (got > 0) return true;
    if (got == 0) throw NetError("closed", server_.host + " closed the connection");
    if (error == WSAEWOULDBLOCK) return false;
    throw socketError(error);
}

bool Stream::pump() {
    if (start_ == buffer_.size()) {
        buffer_.clear();
        start_ = 0;
    } else if (start_ > size_t(kChunk)) {
        buffer_.erase(0, start_);
        start_ = 0;
    }
    if (!tls_) return receive(buffer_);

    const size_t had = buffer_.size();
    size_t used = 0; // of encrypted_
    for (;;) {
        SecBuffer parts[4] = {{ULONG(encrypted_.size() - used), SECBUFFER_DATA, encrypted_.data() + used},
                              {0, SECBUFFER_EMPTY, nullptr}, {0, SECBUFFER_EMPTY, nullptr}, {0, SECBUFFER_EMPTY, nullptr}};
        SecBufferDesc message{SECBUFFER_VERSION, 4, parts};
        const SECURITY_STATUS status =
            used == encrypted_.size() ? SEC_E_INCOMPLETE_MESSAGE : DecryptMessage(&tls_->context, &message, 0, nullptr);
        if (status == SEC_E_INCOMPLETE_MESSAGE) {
            encrypted_.erase(0, std::exchange(used, 0));
            if (buffer_.size() > had) return true;
            if (!receive(encrypted_)) return false;
            continue;
        }
        if (status == SEC_I_CONTEXT_EXPIRED) {
            if (buffer_.size() > had) {
                encrypted_.erase(0, used);
                return true;
            }
            throw NetError("closed", server_.host + " closed the connection");
        }
        if (status != SEC_E_OK && status != SEC_I_RENEGOTIATE) throw NetError("protocol", describe(DWORD(status)));
        size_t extra = 0;
        for (const SecBuffer &part: parts) {
            if (part.BufferType == SECBUFFER_DATA && part.cbBuffer) buffer_.append(static_cast<const char *>(part.pvBuffer), part.cbBuffer);
            if (part.BufferType == SECBUFFER_EXTRA) extra = part.cbBuffer;
        }
        used = encrypted_.size() - extra;
        if (status == SEC_I_RENEGOTIATE) {
            // TLS 1.3 sends new keys and session tickets this way.
            encrypted_.erase(0, std::exchange(used, 0));
            handshake(false);
        }
    }
}

void Stream::more() {
    const ULONGLONG deadline = GetTickCount64() + kTimeout;
    while (!pump()) {
        const ULONGLONG now = GetTickCount64();
        if (now >= deadline || !wait(DWORD(deadline - now))) throw NetError("timeout", "no answer from " + server_.host);
    }
}

bool Stream::waitForData(HANDLE wake, DWORD milliseconds) {
    if (start_ < buffer_.size()) return true;
    const ULONGLONG deadline = GetTickCount64() + milliseconds;
    while (!pump()) {
        const ULONGLONG now = GetTickCount64();
        if (now >= deadline || !wait(DWORD(deadline - now), wake)) return false;
    }
    return true;
}

std::string Stream::line() {
    for (size_t offset = 0;;) {
        const size_t end = buffer_.find('\n', start_ + offset);
        if (end != std::string::npos) {
            std::string result = buffer_.substr(start_, end - start_);
            if (!result.empty() && result.back() == '\r') result.pop_back();
            start_ = end + 1;
            return result;
        }
        offset = buffer_.size() - start_;
        if (offset > kMaxLine) throw NetError("protocol", "line too long");
        more();
    }
}

std::string Stream::bytes(size_t count) {
    while (buffer_.size() - start_ < count) more();
    std::string result = buffer_.substr(start_, count);
    start_ += count;
    return result;
}

void Stream::sendAll(std::string_view data) {
    if (socket_ == INVALID_SOCKET) throw NetError("closed", "not connected");
    const ULONGLONG deadline = GetTickCount64() + kTimeout;
    while (!data.empty()) {
        ResetEvent(changed_);
        const int sent = send(socket_, data.data(), int(std::min<size_t>(data.size(), 1 << 20)), 0);
        if (sent >= 0) {
            data.remove_prefix(size_t(sent));
            continue;
        }
        const int error = WSAGetLastError();
        if (error != WSAEWOULDBLOCK) throw socketError(error);
        // Incoming data also ends the wait early, so look again regularly.
        if (GetTickCount64() >= deadline) throw NetError("timeout", "no answer from " + server_.host);
        wait(100);
    }
}

void Stream::write(std::string_view data) {
    if (!tls_) return sendAll(data);
    const SecPkgContext_StreamSizes &sizes = tls_->sizes;
    std::string packet;
    while (!data.empty()) {
        const std::string_view piece = data.substr(0, sizes.cbMaximumMessage);
        data.remove_prefix(piece.size());
        packet.assign(sizes.cbHeader + piece.size() + sizes.cbTrailer, '\0');
        std::ranges::copy(piece, packet.begin() + sizes.cbHeader);
        SecBuffer parts[4] = {{sizes.cbHeader, SECBUFFER_STREAM_HEADER, packet.data()},
                              {ULONG(piece.size()), SECBUFFER_DATA, packet.data() + sizes.cbHeader},
                              {sizes.cbTrailer, SECBUFFER_STREAM_TRAILER, packet.data() + sizes.cbHeader + piece.size()},
                              {0, SECBUFFER_EMPTY, nullptr}};
        SecBufferDesc message{SECBUFFER_VERSION, 4, parts};
        const SECURITY_STATUS status = EncryptMessage(&tls_->context, 0, &message, 0);
        if (status != SEC_E_OK) throw NetError("protocol", describe(DWORD(status)));
        sendAll({packet.data(), size_t(parts[0].cbBuffer) + parts[1].cbBuffer + parts[2].cbBuffer});
    }
}
