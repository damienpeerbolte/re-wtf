#pragma once

#include "stream.h"

#include <string>
#include <utility>

struct Discovered {
    std::string provider; // google, microsoft, icloud, yahoo, proton or empty
    Server imap, smtp;
    std::string imapUser, smtpUser;
    bool found = false;
};

// Finds the servers of a mail address. Only asks the domain itself, never an outside directory.
Discovered discover(HANDLE stop, const std::string &address);

// The mail servers of microsoft or google.
Discovered serversOf(const std::string &provider, const std::string &address);

// Where DNS says a service of a domain runs, such as _caldavs._tcp.example.com. The host is empty when it does not.
std::pair<std::string, int> findService(const std::string &name);
