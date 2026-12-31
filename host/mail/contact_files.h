#pragma once

#include <string>
#include <vector>

// Contacts in a table, the way Outlook and Google write them.
namespace contactFiles {
    std::vector<std::string> read(const std::string &csv); // as vCards
    std::string write(const std::vector<std::string> &cards);
}
