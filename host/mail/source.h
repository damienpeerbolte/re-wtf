#pragma once

#include "stream.h"
#include "store.h"

#include <functional>

// Where calendars, contacts and tasks come from. Throws NetError with extra codes. denied: the
// account works, but not for this. changed: someone else was first; fetch it again before changing it.
class Source {
public:
    struct Update {
        std::vector<PlanItem> changed; // without id and collection
        std::vector<std::string> gone;
    };

    struct Busy {
        std::string address;
        bool known = false; // the server may say when this person is busy
        std::vector<std::pair<int64_t, int64_t>> times;
    };

    struct Found {
        std::string name, address, job, phone;
    };

    struct Absence {
        std::string text; // empty: not away
        int64_t from = 0, until = 0;
    };

    virtual ~Source() = default;
    // All lists of a kind (calendar, contacts, tasks); empty when the account has none.
    virtual std::vector<Collection> collections(const std::string &kind) = 0;
    // What differs from the known items (remote to etag).
    virtual Update items(const Collection &collection, const std::map<std::string, std::string> &known) = 0;

    // The three below write an item; data is the whole item as ics.h writes it. With all, the item is
    // one of a series that the server keeps apart, and the change is for the series.
    virtual PlanItem create(const Collection &collection, const std::string &data) = 0;
    virtual PlanItem change(const Collection &collection, const PlanItem &old, const std::string &data, bool all) = 0;
    virtual void remove(const Collection &collection, const PlanItem &old, bool all) = 0;
    virtual void createCollection(const std::string &kind, const std::string &name) = 0;

    // Whether the server tells the guests itself. If not, the app does that by mail.
    virtual bool tellsGuests(const Collection &collection) = 0;
    // Answers an invitation where the server has its own way for that. False: change the item instead.
    virtual bool respond(const Collection &, const PlanItem &, const std::string &, const std::string &, bool) { return false; }

    virtual std::vector<Busy> busy(const std::vector<std::string> &addresses, int64_t, int64_t) {
        std::vector<Busy> result;
        for (const std::string &address: addresses) result.push_back({address, false, {}});
        return result;
    }
    // People in the address book of the organisation.
    virtual std::vector<Found> search(const std::string &) { return {}; }
    // False when the server cannot answer by itself for someone who is away.
    virtual bool setAbsence(const Absence &) { return false; }

    // A rule Gmail follows by itself.
    struct Filter {
        std::string id, from, to, subject, words, forward;
        bool attachment = false;
        std::vector<std::string> add, remove; // labels
    };
    struct Named {
        std::string id, name;
    };
    struct Room {
        std::string name, address, building;
        int seats = 0;
    };
    virtual std::vector<Filter> filters() { throw NetError("denied", "this service has no filters"); }
    virtual std::vector<Named> labels() { return {}; }
    virtual void addFilter(const Filter &) { throw NetError("denied", "this service has no filters"); }
    virtual void removeFilter(const std::string &) { throw NetError("denied", "this service has no filters"); }
    // The addresses the service lets this account send from, besides its own. The id is the address.
    virtual std::vector<Named> senders() { return {}; }
    // Asks the service to take back a sent mail.
    virtual void recall(const std::string &) { throw NetError("denied", "this service cannot recall mail"); }
    virtual std::vector<Room> rooms() { return {}; }

    // Tells page by page what the server put in Focused and Other since link, with the link to go on from.
    using SortedPage = std::function<void(const std::vector<Sorted> &, const std::string &)>;
    virtual void sorting(const std::string &, const SortedPage &) {}
};
