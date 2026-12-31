#pragma once

#include "store.h"

#include <windows.h>

#include <wincrypt.h>

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Signed and encrypted mail (S/MIME) with the certificates that Windows keeps. Private keys never leave Windows.
namespace smime {
    struct Certificates {
        HCERTSTORE own = nullptr; // with a private key
        HCERTSTORE others = nullptr;
        HCERTSTORE roots = nullptr; // who may vouch for a certificate; null: whoever Windows trusts
    };

    const Certificates &certificates();
    void use(const Certificates &certificates); // other stores than those of Windows, for the tests

    struct Signer {
        // good, other (not the address the mail comes from), untrusted, weak (outdated method) or changed
        std::string status;
        std::string name, address, issuer;
        std::string certificate; // as DER
    };

    struct Opened {
        bool encrypted = false;
        std::optional<Signer> signer;
        std::string content; // headers and body of what was inside
    };

    // Takes off the signature and the encryption. Throws NetError "noKey" when it is meant for another key.
    Opened open(std::string raw, const std::string &from, int64_t date);

    // Both take a part from its Content-Type on, and give one back. Throw NetError "noCertificate" with the address.
    std::string sign(const std::string &part, const std::string &from);
    std::string encrypt(const std::string &part, const std::vector<std::string> &addresses);

    bool canSign(const std::string &address);
    bool canEncrypt(const std::string &address);
    // "valid", "revoked" or "unknown". Asks the issuer over the internet, so only when the user wants that.
    std::string revocation(const std::string &certificate);
    void keep(const std::string &certificate); // of somebody else, to encrypt mail to them
}

// A whole mail that is here already, taken apart the way an IMAP server does it.
namespace local {
    std::vector<Part> parts(std::string_view raw, std::map<std::string, std::string_view> &sections);
    std::vector<std::string_view> children(std::string_view raw); // of a multipart
    std::string_view head(std::string_view raw);
    std::string_view body(std::string_view raw);
}
