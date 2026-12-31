#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

// Reads the mail in an Outlook data file (.pst). Only reads: the file itself is never changed.
// A file can come from anywhere, so nothing in it is trusted: every size and position is checked.
namespace pst {
    struct Error : std::runtime_error {
        // "format": no data file, "protected": locked by the organisation, "damaged", "disk"
        explicit Error(const std::string &code) : std::runtime_error(code) {}
    };

    struct Folder {
        std::string name;
        int parent = -1; // place in the list; -1 for the ones at the top
        std::vector<uint32_t> items;
    };

    struct Message {
        std::string source; // the mail as text, as a server wants it
        int64_t date = 0;
        bool unread = false;
        bool flagged = false;
    };

    class File {
    public:
        explicit File(const std::filesystem::path &path);
        ~File();

        // Parents come before what is in them.
        std::vector<Folder> folders();
        // Empty for something that is no mail, such as an appointment.
        std::optional<Message> message(uint32_t item);

    private:
        struct Reader;
        std::unique_ptr<Reader> reader_;
    };

    std::string unpackRtf(const std::string &data); // the compressed form that Outlook keeps
    std::string rtfText(const std::string &rtf); // UTF-8
}
