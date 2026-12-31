#define CERT_CHAIN_PARA_HAS_EXTRA_FIELDS // the time limit
#include "smime.h"

#include "compose.h"
#include "mime.h"
#include "stream.h"
#include "text.h"

#include <algorithm>
#include <memory>

namespace smime {
    namespace {
        constexpr DWORD kEncoding = X509_ASN_ENCODING | PKCS_7_ASN_ENCODING;
        Certificates stores;

        struct FreeCertificate { void operator()(const CERT_CONTEXT *it) const { CertFreeCertificateContext(it); } };
        using Certificate = std::unique_ptr<const CERT_CONTEXT, FreeCertificate>;

        const BYTE *bytes(std::string_view data) { return reinterpret_cast<const BYTE *>(data.data()); }

        [[noreturn]] void failed(const char *what) {
            throw NetError("failed", std::string(what) + " (" + std::to_string(GetLastError()) + ")");
        }

        std::vector<std::string> addressesOf(const CERT_CONTEXT *certificate) {
            std::vector<std::string> result;
            const CERT_INFO &info = *certificate->pCertInfo;
            const CERT_EXTENSION *names = CertFindExtension(szOID_SUBJECT_ALT_NAME2, info.cExtension, info.rgExtension);
            CERT_ALT_NAME_INFO *list = nullptr;
            DWORD size = 0;
            if (names && CryptDecodeObjectEx(X509_ASN_ENCODING, X509_ALTERNATE_NAME, names->Value.pbData, names->Value.cbData, CRYPT_DECODE_ALLOC_FLAG,
                                             nullptr, &list, &size)) {
                for (DWORD i = 0; i < list->cAltEntry; ++i) {
                    if (list->rgAltEntry[i].dwAltNameChoice == CERT_ALT_NAME_RFC822_NAME) result.push_back(text::lower(text::narrow(list->rgAltEntry[i].pwszRfc822Name)));
                }
                LocalFree(list);
            }
            // Older certificates have it in the name of the owner.
            wchar_t address[320]{};
            if (result.empty() && CertGetNameStringW(certificate, CERT_NAME_EMAIL_TYPE, 0, nullptr, address, 320) > 1) result.push_back(text::lower(text::narrow(address)));
            return result;
        }

        std::string nameOf(const CERT_CONTEXT *certificate, DWORD flags) {
            wchar_t name[256]{};
            CertGetNameStringW(certificate, CERT_NAME_SIMPLE_DISPLAY_TYPE, flags, nullptr, name, 256);
            return text::clean(text::narrow(name));
        }

        bool hasKey(const CERT_CONTEXT *certificate) {
            DWORD size = 0;
            return CertGetCertificateContextProperty(certificate, CERT_KEY_PROV_INFO_PROP_ID, nullptr, &size) ||
                   CertGetCertificateContextProperty(certificate, CERT_NCRYPT_KEY_HANDLE_PROP_ID, nullptr, &size);
        }

        // Meant for mail and for this use, as far as the certificate says anything about it.
        bool fits(const CERT_CONTEXT *certificate, BYTE use) {
            BYTE allowed[2]{};
            if (CertGetIntendedKeyUsage(kEncoding, certificate->pCertInfo, allowed, 2) && !(allowed[0] & use)) return false;
            DWORD size = 0;
            if (!CertGetEnhancedKeyUsage(certificate, 0, nullptr, &size) || size == 0) return true;
            std::string buffer(size, '\0');
            auto *usage = reinterpret_cast<CERT_ENHKEY_USAGE *>(buffer.data());
            if (!CertGetEnhancedKeyUsage(certificate, 0, usage, &size)) return true;
            if (usage->cUsageIdentifier == 0) return GetLastError() == DWORD(CRYPT_E_NOT_FOUND); // else it is good for nothing
            for (DWORD i = 0; i < usage->cUsageIdentifier; ++i) {
                const std::string_view id = usage->rgpszUsageIdentifier[i];
                if (id == szOID_PKIX_KP_EMAIL_PROTECTION || id == szOID_ANY_ENHANCED_KEY_USAGE) return true;
            }
            return false;
        }

        // The one that lasts longest.
        Certificate find(HCERTSTORE store, const std::string &address, BYTE use, bool withKey) {
            Certificate best;
            const std::string wanted = text::lower(address);
            for (const CERT_CONTEXT *one = nullptr; store && (one = CertEnumCertificatesInStore(store, one)) != nullptr;) {
                if (CertVerifyTimeValidity(nullptr, one->pCertInfo) != 0 || (withKey && !hasKey(one)) || !fits(one, use)) continue;
                if (std::ranges::count(addressesOf(one), wanted) == 0) continue;
                if (!best || CompareFileTime(&one->pCertInfo->NotAfter, &best->pCertInfo->NotAfter) > 0) best.reset(CertDuplicateCertificateContext(one));
            }
            return best;
        }

        Certificate forSigning(const std::string &address) {
            return find(certificates().own, address, CERT_DIGITAL_SIGNATURE_KEY_USAGE, true);
        }

        Certificate forEncryption(const std::string &address) {
            constexpr BYTE use = CERT_KEY_ENCIPHERMENT_KEY_USAGE | CERT_KEY_AGREEMENT_KEY_USAGE;
            Certificate found = find(certificates().own, address, use, true);
            return found ? std::move(found) : find(certificates().others, address, use, false);
        }

        // Only looks at what is on this computer: asking the issuer would tell it which mail is being read.
        bool trusted(const CERT_CONTEXT *certificate, HCERTSTORE sent, int64_t date) {
            HCERTCHAINENGINE engine = nullptr;
            if (certificates().roots) {
                CERT_CHAIN_ENGINE_CONFIG config{sizeof(config)};
                config.hExclusiveRoot = certificates().roots;
                if (!CertCreateCertificateChainEngine(&config, &engine)) return false;
            }
            LPSTR usage[] = {const_cast<char *>(szOID_PKIX_KP_EMAIL_PROTECTION)};
            CERT_CHAIN_PARA wanted{sizeof(wanted)};
            wanted.RequestedUsage.dwType = USAGE_MATCH_TYPE_AND;
            wanted.RequestedUsage.Usage = {1, usage};
            const uint64_t ticks = (uint64_t(date) + 11'644'473'600'000ull) * 10'000;
            FILETIME moment{DWORD(ticks), DWORD(ticks >> 32)};
            const CERT_CHAIN_CONTEXT *chain = nullptr;
            constexpr DWORD flags = CERT_CHAIN_CACHE_ONLY_URL_RETRIEVAL | CERT_CHAIN_DISABLE_AIA | CERT_CHAIN_DISABLE_AUTH_ROOT_AUTO_UPDATE;
            bool ok = CertGetCertificateChain(engine, certificate, date > 0 ? &moment : nullptr, sent, &wanted, flags, nullptr, &chain) != 0;
            if (ok) {
                ok = chain->TrustStatus.dwErrorStatus == CERT_TRUST_NO_ERROR;
                CertFreeCertificateChain(chain);
            }
            if (engine) CertFreeCertificateChainEngine(engine);
            return ok;
        }

        struct Kind {
            DWORD type = 0; // CMSG_SIGNED, CMSG_ENVELOPED
            bool weak = false;
        };

        Kind look(const std::string &data, bool detached) {
            Kind result;
            const HCRYPTMSG message = CryptMsgOpenToDecode(kEncoding, detached ? CMSG_DETACHED_FLAG : 0, 0, 0, nullptr, nullptr);
            if (!message) return result;
            DWORD size = sizeof(result.type);
            if (CryptMsgUpdate(message, bytes(data), DWORD(data.size()), TRUE) && CryptMsgGetParam(message, CMSG_TYPE_PARAM, 0, &result.type, &size) &&
                result.type == CMSG_SIGNED && CryptMsgGetParam(message, CMSG_SIGNER_HASH_ALGORITHM_PARAM, 0, nullptr, &size)) {
                std::string buffer(size, '\0');
                if (CryptMsgGetParam(message, CMSG_SIGNER_HASH_ALGORITHM_PARAM, 0, buffer.data(), &size)) {
                    const std::string_view hash = reinterpret_cast<CRYPT_ALGORITHM_IDENTIFIER *>(buffer.data())->pszObjId;
                    result.weak = hash == szOID_OIWSEC_sha1 || hash == szOID_RSA_MD5 || hash == szOID_RSA_MD4 || hash == szOID_RSA_MD2;
                }
            }
            CryptMsgClose(message);
            return result;
        }

        // content: what the signature is about; when it is inside the signature it is put there.
        Signer verify(const std::string &signature, std::string &content, bool detached, const std::string &from, int64_t date) {
            const Kind kind = look(signature, detached);
            CRYPT_VERIFY_MESSAGE_PARA how{sizeof(how)};
            how.dwMsgAndCertEncodingType = kEncoding;
            const CERT_CONTEXT *found = nullptr;
            bool ok;
            if (detached) {
                const BYTE *parts[] = {bytes(content)};
                DWORD sizes[] = {DWORD(content.size())};
                ok = CryptVerifyDetachedMessageSignature(&how, 0, bytes(signature), DWORD(signature.size()), 1, parts, sizes, &found) != 0;
            } else {
                DWORD size = DWORD(signature.size());
                content.resize(size);
                ok = CryptVerifyMessageSignature(&how, 0, bytes(signature), DWORD(signature.size()), reinterpret_cast<BYTE *>(content.data()), &size, &found) != 0;
                content.resize(ok ? size : 0);
            }
            const Certificate certificate(found);
            Signer signer{"changed"};
            if (!ok || !certificate) return signer;
            signer.name = nameOf(found, 0);
            signer.issuer = nameOf(found, CERT_NAME_ISSUER_FLAG);
            const std::vector<std::string> addresses = addressesOf(found);
            const bool same = std::ranges::count(addresses, text::lower(from)) > 0;
            signer.address = same ? text::lower(from) : addresses.empty() ? "" : text::clean(addresses.front());
            signer.certificate.assign(reinterpret_cast<const char *>(found->pbCertEncoded), found->cbCertEncoded);
            const HCERTSTORE sent = CryptGetMessageCertificates(kEncoding, 0, 0, bytes(signature), DWORD(signature.size()));
            signer.status = kind.weak ? "weak" : !trusted(found, sent, date) ? "untrusted" : same ? "good" : "other";
            if (sent) CertCloseStore(sent, 0);
            return signer;
        }

        std::string decrypt(const std::string &data) {
            HCERTSTORE own = certificates().own;
            CRYPT_DECRYPT_MESSAGE_PARA how{sizeof(how)};
            how.dwMsgAndCertEncodingType = kEncoding;
            how.cCertStore = 1;
            how.rghCertStore = &own;
            DWORD size = DWORD(data.size());
            std::string result(size, '\0');
            if (!CryptDecryptMessage(&how, bytes(data), DWORD(data.size()), reinterpret_cast<BYTE *>(result.data()), &size, nullptr)) {
                throw NetError("noKey", std::to_string(GetLastError()));
            }
            result.resize(size);
            return result;
        }

        std::string lines(const std::string &data) {
            const std::string encoded = mime::toBase64(data);
            std::string result;
            for (size_t at = 0; at < encoded.size(); at += 76) result += encoded.substr(at, 76) + "\r\n";
            return result;
        }

        // Some programs write what is inside with bare line feeds.
        std::string withReturns(std::string content) {
            if (content.find("\r\n") != std::string::npos) return content;
            std::string result;
            for (const char c: content) result += c == '\n' ? "\r\n" : std::string(1, c);
            return result;
        }

        std::string field(std::string_view raw, const char *name) {
            const auto all = mime::headers(local::head(raw));
            const auto found = all.find(name);
            return found == all.end() ? "" : text::lower(text::trim(found->second));
        }
    }

    const Certificates &certificates() {
        static const Certificates windows = [] {
            const auto open = [](const wchar_t *name) {
                return CertOpenStore(CERT_STORE_PROV_SYSTEM_W, 0, 0, CERT_SYSTEM_STORE_CURRENT_USER | CERT_STORE_MAXIMUM_ALLOWED_FLAG, name);
            };
            return Certificates{open(L"MY"), open(L"AddressBook"), nullptr};
        }();
        return stores.own ? stores : windows;
    }

    void use(const Certificates &certificates) { stores = certificates; }

    Opened open(std::string raw, const std::string &from, int64_t date) {
        Opened result;
        for (int depth = 0; depth < 6; ++depth) {
            const std::string type = field(raw, "content-type");
            const std::string kind = text::trim(type.substr(0, type.find(';')));
            if (kind == "multipart/signed") {
                const auto parts = local::children(raw);
                if (parts.size() < 2 || field(parts[1], "content-type").find("pkcs7-signature") == std::string::npos) break; // PGP
                const std::string signature = mime::decode(field(parts[1], "content-transfer-encoding"), local::body(parts[1]));
                std::string content(parts[0]);
                // The outermost signature is the one that counts.
                Signer signer = verify(signature, content, true, from, date);
                if (!result.signer) result.signer = std::move(signer);
                raw = std::move(content);
            } else if (kind == "application/pkcs7-mime" || kind == "application/x-pkcs7-mime") {
                const std::string data = mime::decode(field(raw, "content-transfer-encoding"), local::body(raw));
                const DWORD sort = look(data, false).type;
                if (sort == CMSG_ENVELOPED) {
                    raw = withReturns(decrypt(data));
                    result.encrypted = true;
                } else if (sort == CMSG_SIGNED) {
                    std::string content;
                    Signer signer = verify(data, content, false, from, date);
                    if (!result.signer) result.signer = std::move(signer);
                    raw = withReturns(std::move(content));
                } else {
                    throw NetError("format", "this is not a mail that Windows can open");
                }
            } else {
                break;
            }
        }
        result.content = std::move(raw);
        return result;
    }

    std::string sign(const std::string &part, const std::string &from) {
        const Certificate certificate = forSigning(from);
        if (!certificate) throw NetError("noCertificate", from);
        const CERT_CONTEXT *own = certificate.get();
        CRYPT_SIGN_MESSAGE_PARA how{sizeof(how)};
        how.dwMsgEncodingType = kEncoding;
        how.pSigningCert = own;
        how.HashAlgorithm.pszObjId = const_cast<char *>(szOID_NIST_sha256);
        how.cMsgCert = 1;
        how.rgpMsgCert = &own;
        const BYTE *parts[] = {bytes(part)};
        DWORD sizes[] = {DWORD(part.size())}, size = 0;
        if (!CryptSignMessage(&how, TRUE, 1, parts, sizes, nullptr, &size)) failed("the mail could not be signed");
        std::string signature(size, '\0');
        if (!CryptSignMessage(&how, TRUE, 1, parts, sizes, reinterpret_cast<BYTE *>(signature.data()), &size)) failed("the mail could not be signed");
        signature.resize(size);
        const std::string boundary = "signed-" + mime::random(16);
        return "Content-Type: multipart/signed; protocol=\"application/pkcs7-signature\";\r\n micalg=sha-256; boundary=\"" + boundary + "\"\r\n\r\n--" +
               boundary + "\r\n" + part + "\r\n--" + boundary +
               "\r\nContent-Type: application/pkcs7-signature; name=\"smime.p7s\"\r\nContent-Transfer-Encoding: base64\r\n"
               "Content-Disposition: attachment; filename=\"smime.p7s\"\r\n\r\n" + lines(signature) + "--" + boundary + "--\r\n";
    }

    std::string encrypt(const std::string &part, const std::vector<std::string> &addresses) {
        std::vector<Certificate> held;
        std::vector<const CERT_CONTEXT *> to;
        for (const std::string &address: addresses) {
            held.push_back(forEncryption(address));
            if (!held.back()) throw NetError("noCertificate", address);
            to.push_back(held.back().get());
        }
        CRYPT_ENCRYPT_MESSAGE_PARA how{sizeof(how)};
        how.dwMsgEncodingType = kEncoding;
        how.ContentEncryptionAlgorithm.pszObjId = const_cast<char *>(szOID_NIST_AES256_CBC);
        DWORD size = 0;
        if (!CryptEncryptMessage(&how, DWORD(to.size()), to.data(), bytes(part), DWORD(part.size()), nullptr, &size)) failed("the mail could not be encrypted");
        std::string data(size, '\0');
        if (!CryptEncryptMessage(&how, DWORD(to.size()), to.data(), bytes(part), DWORD(part.size()), reinterpret_cast<BYTE *>(data.data()), &size)) {
            failed("the mail could not be encrypted");
        }
        data.resize(size);
        return "Content-Type: application/pkcs7-mime; smime-type=enveloped-data; name=\"smime.p7m\"\r\nContent-Transfer-Encoding: base64\r\n"
               "Content-Disposition: attachment; filename=\"smime.p7m\"\r\n\r\n" + lines(data);
    }

    bool canSign(const std::string &address) { return forSigning(address) != nullptr; }
    bool canEncrypt(const std::string &address) { return forEncryption(address) != nullptr; }

    std::string revocation(const std::string &certificate) {
        const Certificate found(CertCreateCertificateContext(kEncoding, bytes(certificate), DWORD(certificate.size())));
        if (!found) return "unknown";
        HCERTCHAINENGINE engine = nullptr;
        if (certificates().roots) {
            CERT_CHAIN_ENGINE_CONFIG config{sizeof(config)};
            config.hExclusiveRoot = certificates().roots;
            if (!CertCreateCertificateChainEngine(&config, &engine)) return "unknown";
        }
        CERT_CHAIN_PARA wanted{sizeof(wanted)};
        wanted.dwUrlRetrievalTimeout = 20'000; // for all of them together
        constexpr DWORD flags = CERT_CHAIN_REVOCATION_CHECK_CHAIN_EXCLUDE_ROOT | CERT_CHAIN_REVOCATION_ACCUMULATIVE_TIMEOUT;
        const CERT_CHAIN_CONTEXT *chain = nullptr;
        std::string state = "unknown";
        if (CertGetCertificateChain(engine, found.get(), nullptr, nullptr, &wanted, flags, nullptr, &chain)) {
            const DWORD errors = chain->TrustStatus.dwErrorStatus;
            if (errors & CERT_TRUST_IS_REVOKED) state = "revoked";
            else if (errors == CERT_TRUST_NO_ERROR && chain->rgpChain[0]->cElement > 1) state = "valid"; // one that vouches for itself was not asked about
            CertFreeCertificateChain(chain);
        }
        if (engine) CertFreeCertificateChainEngine(engine);
        return state;
    }

    void keep(const std::string &certificate) {
        if (!CertAddEncodedCertificateToStore(certificates().others, X509_ASN_ENCODING, bytes(certificate), DWORD(certificate.size()),
                                              CERT_STORE_ADD_REPLACE_EXISTING, nullptr)) {
            failed("Windows did not keep the certificate");
        }
    }
}
