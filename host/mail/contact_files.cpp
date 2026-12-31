#include "contact_files.h"

#include "ics.h"
#include "text.h"

#include <algorithm>
#include <map>

namespace {
    using Table = std::vector<std::vector<std::string>>;

    Table table(std::string csv) {
        if (csv.starts_with("\xEF\xBB\xBF")) csv.erase(0, 3);
        const std::string head = csv.substr(0, csv.find('\n'));
        const char between = std::ranges::count(head, ';') > std::ranges::count(head, ',') ? ';' : std::ranges::count(head, '\t') > std::ranges::count(head, ',') ? '\t' : ',';
        Table rows(1);
        std::string cell;
        bool quoted = false;
        for (size_t at = 0; at < csv.size(); ++at) {
            const char c = csv[at];
            if (quoted) {
                if (c != '"') cell += c;
                else if (at + 1 < csv.size() && csv[at + 1] == '"') cell += csv[++at];
                else quoted = false;
            } else if (c == '"' && cell.empty()) {
                quoted = true;
            } else if (c == between || c == '\n') {
                rows.back().push_back(text::trim(cell));
                cell.clear();
                if (c == '\n') rows.emplace_back();
            } else if (c != '\r') {
                cell += c;
            }
        }
        rows.back().push_back(text::trim(cell));
        return rows;
    }

    std::string cell(std::string value) {
        // A sheet would run something that starts like a formula.
        if (!value.empty() && std::string_view("=+-@\t").find(value[0]) != std::string_view::npos && !(value[0] == '+' && value.find_first_not_of("+0123456789 ()-.") == std::string::npos)) value.insert(0, "'");
        std::string out = "\"";
        for (const char c: value) out += c == '"' ? "\"\"" : std::string(1, c);
        return out + "\"";
    }

    std::string birthday(const std::string &value) {
        int a = 0, b = 0, c = 0;
        char out[16];
        if (sscanf_s(value.c_str(), "%4d-%2d-%2d", &a, &b, &c) == 3 && a > 1000) snprintf(out, sizeof out, "%04d-%02d-%02d", a, b, c);
        else if (sscanf_s(value.c_str(), "%2d/%2d/%4d", &a, &b, &c) == 3 && c > 1000 && a <= 12) snprintf(out, sizeof out, "%04d-%02d-%02d", c, a, b);
        else return {};
        return out;
    }
}

std::vector<std::string> contactFiles::read(const std::string &csv) {
    const Table rows = table(csv);
    std::map<std::string, size_t> columns;
    for (size_t i = 0; i < rows[0].size(); ++i) columns.emplace(text::lower(rows[0][i]), i);
    std::vector<std::string> result;
    for (size_t at = 1; at < rows.size(); ++at) {
        const auto first = [&](std::initializer_list<const char *> names) {
            for (const char *name: names) {
                const auto column = columns.find(name);
                if (column != columns.end() && column->second < rows[at].size() && !rows[at][column->second].empty()) return rows[at][column->second];
            }
            return std::string();
        };
        ics::Contact contact;
        contact.name = first({"display name", "name", "full name", "naam", "weergavenaam"});
        if (contact.name.empty()) {
            for (const std::string &part: {first({"first name", "given name", "voornaam"}), first({"middle name", "additional name"}), first({"last name", "family name", "achternaam"})}) {
                if (!part.empty()) contact.name += (contact.name.empty() ? "" : " ") + part;
            }
        }
        contact.company = first({"company", "organization name", "organization 1 - name", "organization", "bedrijf"});
        contact.job = first({"job title", "organization title", "organization 1 - title", "title", "functie"});
        contact.note = first({"notes", "note", "notities"});
        contact.birthday = birthday(first({"birthday", "geboortedatum"}));
        contact.address = first({"address 1 - formatted", "address"});
        if (contact.address.empty()) {
            for (const char *kind: {"business ", "home "}) {
                for (const char *part: {"street", "postal code", "city", "country/region"}) {
                    if (const std::string value = first({(std::string(kind) + part).c_str()}); !value.empty()) contact.address += (contact.address.empty() ? "" : ", ") + value;
                }
                if (!contact.address.empty()) break;
            }
        }
        for (const auto &[name, column]: columns) {
            if (column >= rows[at].size() || rows[at][column].empty()) continue;
            const std::string &value = rows[at][column];
            const bool label = name.ends_with("type") || name.ends_with("label") || name.ends_with("display name");
            if (!label && name.find("mail") != std::string::npos && value.find('@') != std::string::npos) contact.emails.push_back(value);
            else if (!label && (name.find("phone") != std::string::npos || name.find("telefoon") != std::string::npos || name.find("mobiel") != std::string::npos)) contact.phones.push_back(value);
        }
        if (contact.name.empty() && !contact.emails.empty()) contact.name = contact.emails[0];
        if (contact.name.empty()) contact.name = contact.company;
        if (!contact.name.empty()) result.push_back(ics::write(contact));
    }
    return result;
}

std::string contactFiles::write(const std::vector<std::string> &cards) {
    std::string out = "\xEF\xBB\xBF\"Name\",\"Company\",\"Job Title\",\"E-mail Address\",\"E-mail 2 Address\",\"E-mail 3 Address\","
                      "\"Mobile Phone\",\"Business Phone\",\"Home Phone\",\"Address\",\"Birthday\",\"Notes\"\r\n";
    for (const std::string &card: cards) {
        const ics::Contact contact = ics::contact(card);
        const auto nth = [](const std::vector<std::string> &list, size_t at) { return at < list.size() ? list[at] : std::string(); };
        std::string row;
        for (const std::string &value: {contact.name, contact.company, contact.job, nth(contact.emails, 0), nth(contact.emails, 1), nth(contact.emails, 2),
                                        nth(contact.phones, 0), nth(contact.phones, 1), nth(contact.phones, 2), contact.address, contact.birthday, contact.note}) {
            row += (row.empty() ? "" : ",") + cell(value);
        }
        out += row + "\r\n";
    }
    return out;
}
