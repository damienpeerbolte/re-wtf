#pragma once

#include "mime.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

// Builds the text of a mail that goes out.
namespace mime {
    struct File {
        std::string name;
        std::string type; // "image/png"
        std::string contentId; // set for a picture inside the text
        std::string data;
    };

    struct Outgoing {
        Address from;
        Address sender; // who really sends it, when that is somebody else
        std::string replyTo;
        std::vector<Address> to, cc, bcc;
        std::string subject;
        std::string messageId; // with < and >
        std::string inReplyTo;
        std::string references;
        int64_t date = 0;
        std::string html; // empty for a mail in plain text
        std::string text;
        std::string priority; // "high", "low" or empty
        std::string sensitivity; // "Personal", "Private", "Company-Confidential" or empty
        bool receipt = false; // asks for a read receipt
        std::vector<std::pair<std::string, std::string>> extra; // other headers
        std::vector<File> files;
        std::string calendar, method; // an invitation, or an answer to one
        std::function<std::string(const std::string &)> seal; // signs or encrypts everything under the headers
    };

    // With showBcc for the copy that the sender keeps, never for what is sent.
    std::string compose(const Outgoing &mail, bool showBcc);
    std::string newMessageId(const std::string &address);
    std::string random(size_t bytes); // hexadecimal
    // The domain in the form that DNS knows; throws std::invalid_argument for something that is no address.
    std::string wireAddress(const std::string &address);
    std::string encodedWords(const std::string &value, size_t used);
    std::string date(int64_t seconds);
}
