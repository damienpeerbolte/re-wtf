#include "discovery.h"

#include "text.h"

#include <windows.h>

#include <windns.h>
#include <winhttp.h>

#include <winrt/Windows.Data.Xml.Dom.h>
#include <winrt/Windows.Foundation.Collections.h>

#include <map>
#include <memory>

namespace {
    struct Preset {
        const char *provider;
        const char *imap;
        const char *smtp;
        int smtpPort;
    };

    const Preset kGoogle{"google", "imap.gmail.com", "smtp.gmail.com", 465};
    const Preset kMicrosoft{"microsoft", "outlook.office365.com", "smtp.office365.com", 587};
    const Preset kICloud{"icloud", "imap.mail.me.com", "smtp.mail.me.com", 587};
    const Preset kYahoo{"yahoo", "imap.mail.yahoo.com", "smtp.mail.yahoo.com", 465};
    const Preset kFastmail{"fastmail", "imap.fastmail.com", "smtp.fastmail.com", 465};

    const std::map<std::string, Preset> kPresets = {
        {"gmail.com", kGoogle}, {"googlemail.com", kGoogle},
        {"outlook.com", kMicrosoft}, {"hotmail.com", kMicrosoft}, {"hotmail.nl", kMicrosoft}, {"live.com", kMicrosoft},
        {"live.nl", kMicrosoft}, {"msn.com", kMicrosoft}, {"outlook.nl", kMicrosoft},
        {"icloud.com", kICloud}, {"me.com", kICloud}, {"mac.com", kICloud},
        {"yahoo.com", kYahoo}, {"yahoo.nl", kYahoo}, {"ymail.com", kYahoo},
        {"fastmail.com", kFastmail}, {"fastmail.fm", kFastmail},
    };

    Security usual(int port) { return port == 993 || port == 465 ? Security::Tls : Security::StartTls; }

    void apply(Discovered &result, const Preset &preset) {
        result.provider = preset.provider;
        result.imap = {preset.imap, 993, Security::Tls, {}};
        result.smtp = {preset.smtp, preset.smtpPort, usual(preset.smtpPort), {}};
        result.found = true;
    }

    // Host and port of the best record, or an empty host.
    std::pair<std::string, int> lookup(const std::string &name, WORD type) {
        DNS_RECORDW *records = nullptr;
        if (DnsQuery_W(text::wide(name).c_str(), type, DNS_QUERY_STANDARD, nullptr, &records, nullptr) != 0) return {};
        std::pair<std::string, int> best;
        int priority = 1 << 20;
        for (const DNS_RECORDW *r = records; r; r = r->pNext) {
            if (r->wType != type) continue;
            const int value = type == DNS_TYPE_SRV ? r->Data.SRV.wPriority : r->Data.MX.wPreference;
            if (value >= priority) continue;
            priority = value;
            best = type == DNS_TYPE_SRV
                       ? std::pair(text::lower(text::narrow(r->Data.SRV.pNameTarget)), int(r->Data.SRV.wPort))
                       : std::pair(text::lower(text::narrow(r->Data.MX.pNameExchange)), 25);
        }
        DnsRecordListFree(records, DnsFreeRecordList);
        if (best.first == "." || best.first.find('.') == std::string::npos) return {};
        return best;
    }

    struct CloseHttp {
        void operator()(void *handle) const { WinHttpCloseHandle(handle); }
    };

    using Http = std::unique_ptr<void, CloseHttp>;

    // An https page, or empty. Follows no redirect to plain http.
    std::string page(const std::string &host, const std::string &path) {
        constexpr size_t kMax = 256 << 10;
        const Http session(WinHttpOpen(L"rewtf", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0));
        if (!session) return {};
        WinHttpSetTimeouts(session.get(), 4000, 4000, 4000, 4000);
        const Http connection(WinHttpConnect(session.get(), text::wide(host).c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0));
        if (!connection) return {};
        const Http request(WinHttpOpenRequest(connection.get(), L"GET", text::wide(path).c_str(), nullptr, nullptr,
                                              nullptr, WINHTTP_FLAG_SECURE));
        if (!request || !WinHttpSendRequest(request.get(), nullptr, 0, nullptr, 0, 0, 0) ||
            !WinHttpReceiveResponse(request.get(), nullptr)) return {};
        DWORD status = 0, size = sizeof status;
        WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status,
                            &size, nullptr);
        if (status != 200) return {};
        std::string body;
        char chunk[8192];
        for (DWORD got = 0; body.size() < kMax && WinHttpReadData(request.get(), chunk, sizeof chunk, &got) && got;) {
            body.append(chunk, got);
        }
        return body;
    }

    std::string filled(std::string value, const std::string &address) {
        const size_t at = address.find('@');
        const std::pair<const char *, std::string> names[] = {
            {"%EMAILADDRESS%", address}, {"%EMAILLOCALPART%", address.substr(0, at)}, {"%EMAILDOMAIN%", address.substr(at + 1)}};
        for (const auto &[name, with]: names) {
            for (size_t i; (i = value.find(name)) != std::string::npos;) value.replace(i, std::string_view(name).size(), with);
        }
        return value;
    }

    // The settings file many providers publish for mail programs.
    bool readConfig(const std::string &xml, const std::string &address, Discovered &result) try {
        using namespace winrt::Windows::Data::Xml::Dom;
        if (xml.empty()) return false;
        XmlDocument document;
        document.LoadXml(text::wide(xml)); // refuses DTDs, so no outside entities
        const auto read = [&](const wchar_t *path, Server &server, std::string &user) {
            for (const auto &node: document.SelectNodes(path)) {
                const auto value = [&](const wchar_t *name) {
                    const auto child = node.SelectSingleNode(name);
                    return child ? text::trim(winrt::to_string(child.InnerText())) : std::string();
                };
                const std::string kind = value(L"socketType");
                if (kind != "SSL" && kind != "STARTTLS") continue; // never unencrypted
                server = {filled(value(L"hostname"), address), std::atoi(value(L"port").c_str()),
                          kind == "SSL" ? Security::Tls : Security::StartTls, {}};
                user = filled(value(L"username"), address);
                if (!server.host.empty() && server.port > 0) return true;
            }
            return false;
        };
        const bool imap = read(L"//incomingServer[@type='imap']", result.imap, result.imapUser);
        read(L"//outgoingServer[@type='smtp']", result.smtp, result.smtpUser);
        return imap;
    } catch (const winrt::hresult_error &) {
        return false;
    }

    bool answers(HANDLE stop, const Server &server) try {
        Stream stream(stop);
        stream.connect(server);
        return !stream.line().empty();
    } catch (const NetError &) {
        return false;
    }
}

Discovered discover(HANDLE stop, const std::string &address) {
    Discovered result;
    const std::string domain = text::lower(address.substr(address.find('@') + 1));
    result.imapUser = result.smtpUser = address;
    if (const auto preset = kPresets.find(domain); preset != kPresets.end()) {
        apply(result, preset->second);
        return result;
    }

    // Company domains are often hosted by one of the big two.
    const std::string mx = lookup(domain, DNS_TYPE_MX).first;
    if (mx.ends_with(".google.com") || mx.ends_with(".googlemail.com")) {
        apply(result, kGoogle);
        return result;
    }
    if (mx.ends_with(".mail.protection.outlook.com") || mx.ends_with(".mx.microsoft")) {
        apply(result, kMicrosoft);
        return result;
    }

    if (readConfig(page("autoconfig." + domain, "/mail/config-v1.1.xml"), address, result) ||
        readConfig(page(domain, "/.well-known/autoconfig/mail/config-v1.1.xml"), address, result)) {
        result.found = true;
    } else if (const auto [host, port] = lookup("_imaps._tcp." + domain, DNS_TYPE_SRV); !host.empty()) {
        result.imap = {host, port, Security::Tls, {}};
        result.found = true;
    } else {
        for (const char *prefix: {"imap.", "mail."}) {
            const Server guess{prefix + domain, 993, Security::Tls, {}};
            if (!answers(stop, guess)) continue;
            result.imap = guess;
            result.found = true;
            break;
        }
    }
    if (result.smtp.host.empty()) {
        if (const auto [host, port] = lookup("_submissions._tcp." + domain, DNS_TYPE_SRV); !host.empty()) {
            result.smtp = {host, port, Security::Tls, {}};
        } else if (const auto [other, otherPort] = lookup("_submission._tcp." + domain, DNS_TYPE_SRV); !other.empty()) {
            result.smtp = {other, otherPort, usual(otherPort), {}};
        } else if (result.found) {
            for (const std::string &name: {"smtp." + domain, "mail." + domain, result.imap.host}) {
                for (const int number: {465, 587}) {
                    const Server guess{name, number, usual(number), {}};
                    if (!answers(stop, guess)) continue;
                    result.smtp = guess;
                    return result;
                }
            }
        }
    }
    return result;
}

std::pair<std::string, int> findService(const std::string &name) { return lookup(name, DNS_TYPE_SRV); }

Discovered serversOf(const std::string &provider, const std::string &address) {
    Discovered result;
    result.imapUser = result.smtpUser = address;
    apply(result, provider == "microsoft" ? kMicrosoft : kGoogle);
    return result;
}
