#pragma once

#include <cstdint>
#include <string>
#include <vector>

// Reads and writes calendar items (iCalendar) and contacts (vCard).
// Everything in the local calendar is kept in these formats, whoever it came from.
// Times are ms since 1970; a whole day starts at midnight on this computer.
namespace ics {
    struct Person {
        std::string address, name;
        std::string status; // accepted, declined, tentative or needs-action
    };

    struct Event {
        std::string title, place, text;
        int64_t start = 0, end = 0;
        bool allDay = false;
        std::string uid;
        std::string zone; // the clock it follows; empty for the one of this computer
        std::string rule; // how it repeats, as RRULE has it
        std::string series; // how the server knows the series this is one of
        int64_t at = 0; // when this one of a repeating event was planned at first
        Person organizer;
        std::vector<Person> people;
        int alarm = -1; // minutes before the start
        bool free = false, secret = false, cancelled = false;
        std::string link; // of the online meeting
        bool online = false; // asks the server for an online meeting
    };

    struct Task {
        std::string title, text;
        int64_t due = 0; // 0: none
        bool done = false;
        bool starred = false;
        std::string rule;
    };

    struct Contact {
        std::string name, company;
        std::vector<std::string> emails, phones;
        std::string job, address, birthday, note, photo; // birthday: 1990-12-28, photo: a data address
        std::vector<std::string> groups;
    };

    enum class Scope { one, all };

    // When an item takes place. An item that repeats has no end.
    struct Span {
        int64_t start = 0, end = 0;
    };

    std::string kind(const std::string &data); // event, task, contact or empty
    Span span(const std::string &data);
    // Every time the event takes place between from and to.
    std::vector<Event> events(const std::string &data, int64_t from, int64_t to);
    Task task(const std::string &data);
    Contact contact(const std::string &data);

    // The first event in it: the series itself when it repeats.
    Event event(const std::string &data);

    std::string write(const Event &event);
    std::string write(const Task &task);
    std::string write(const Contact &contact);

    // Changes an item and leaves everything alone that this app does not know. For one of a repeating
    // event, at says which.
    std::string change(const std::string &data, const Event &event, Scope scope);
    std::string change(const std::string &data, const Task &task);
    std::string change(const std::string &data, const Contact &contact);
    std::string without(const std::string &data, int64_t at); // leaves out one of a repeating event
    // Someone's answer to an invitation; at 0 for the whole series.
    std::string answered(const std::string &data, const std::string &address, const std::string &status, int64_t at);
    // The next date of a repeating task that is done; 0 when there is none.
    int64_t nextDue(const Task &task);

    // What goes by mail: method REQUEST or CANCEL for guests; REPLY or COUNTER from one guest.
    std::string message(const std::string &data, const std::string &method, int64_t at, const Person &from = {},
                        const Event &proposed = {});
    std::string method(const std::string &data);
    int sequence(const std::string &data);

    // Every item of a file by itself, and the other way around.
    std::vector<std::string> items(const std::string &data);
    std::string join(const std::vector<std::string> &items, bool contacts);

    int64_t real(const std::string &wall, const std::string &zone); // "2026-12-28T10:00"
    std::string wall(int64_t time, const std::string &zone);
    std::string localZone(); // Europe/Amsterdam
    std::string windowsZone(const std::string &zone); // W. Europe Standard Time
    std::vector<std::string> zones();

    int64_t utc(const std::string &iso); // "2026-12-28T10:00:00Z", also with an offset
    int64_t midnight(const std::string &isoDate); // "2026-12-28"
}
