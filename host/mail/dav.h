#pragma once

#include "http.h"
#include "source.h"

// Calendars, tasks (CalDAV) and contacts (CardDAV).
class Dav : public Source {
public:
    struct Login {
        std::string caldav, carddav; // addresses; empty when there is none
        std::string user, password;
        std::string certificate;
    };

    Dav(HANDLE stop, Login login);

    std::vector<Collection> collections(const std::string &kind) override;
    Update items(const Collection &collection, const std::map<std::string, std::string> &known) override;
    PlanItem create(const Collection &collection, const std::string &data) override;
    PlanItem change(const Collection &collection, const PlanItem &old, const std::string &data, bool all) override;
    void remove(const Collection &collection, const PlanItem &old, bool all) override;
    void createCollection(const std::string &kind, const std::string &name) override;
    bool tellsGuests(const Collection &collection) override;

private:
    HttpReply send(const std::string &method, Url url, const std::string &body, int depth);
    HttpReply request(const std::string &method, Url url, const std::string &body, Http::Headers headers);
    PlanItem put(const Collection &collection, const std::string &path, const std::string &data, const std::string &etag);
    void trust(const Collection &collection);
    std::vector<std::string> homes(bool contacts);

    Http http_;
    Login login_;
    std::string base_; // the host that may see the password
};

struct DavAddresses {
    std::string caldav, carddav;
};

// Looks for the calendar and contact servers of a mail address, without signing in.
DavAddresses discoverDav(HANDLE stop, const std::string &address, const std::string &mailHost);
