#pragma once

#include "stream.h"

#include <vector>

struct Login {
    std::string user;
    std::string password; // or the token
    bool token = false;
};

// Signs in to the outgoing server and leaves again, to check the settings.
void testSmtp(HANDLE stop, const Server &server, const Login &login);

struct Envelope {
    std::string from;
    std::vector<std::string> to;
    bool receipt = false; // tell the sender when it was delivered
};

// Sends one mail, to everyone or to nobody. A NetError with code "unsure" means that the connection
// was lost at the moment when the server may already have accepted it.
void sendSmtp(HANDLE stop, const Server &server, const Login &login, const Envelope &envelope, const std::string &data);
