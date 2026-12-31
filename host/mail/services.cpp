#include "services.h"

#include "compose.h"
#include "ics.h"
#include "text.h"

#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>

#include <algorithm>
#include <chrono>
#include <functional>
#include <set>

using winrt::Windows::Data::Json::JsonArray;
using winrt::Windows::Data::Json::JsonObject;
using winrt::Windows::Data::Json::JsonValue;
using winrt::Windows::Data::Json::JsonValueType;

namespace {
    constexpr int kMonthsBack = 3, kMonthsAhead = 12;
    constexpr int kMostPages = 200;

    // Fields may be missing or null.
    std::string string(const JsonObject &json, const wchar_t *name) {
        const auto value = json ? json.TryLookup(name) : nullptr;
        return value && value.ValueType() == JsonValueType::String ? text::clean(winrt::to_string(value.GetString())) : std::string();
    }

    JsonObject object(const JsonObject &json, const wchar_t *name) {
        const auto value = json ? json.TryLookup(name) : nullptr;
        return value && value.ValueType() == JsonValueType::Object ? value.GetObject() : JsonObject();
    }

    JsonArray array(const JsonObject &json, const wchar_t *name) {
        const auto value = json ? json.TryLookup(name) : nullptr;
        return value && value.ValueType() == JsonValueType::Array ? value.GetArray() : JsonArray();
    }

    bool flag(const JsonObject &json, const wchar_t *name) {
        const auto value = json ? json.TryLookup(name) : nullptr;
        return value && value.ValueType() == JsonValueType::Boolean && value.GetBoolean();
    }

    double number(const JsonObject &json, const wchar_t *name, double without = 0) {
        const auto value = json ? json.TryLookup(name) : nullptr;
        return value && value.ValueType() == JsonValueType::Number ? value.GetNumber() : without;
    }

    void put(const JsonObject &json, const wchar_t *name, const std::string &value) {
        json.SetNamedValue(name, JsonValue::CreateStringValue(winrt::to_hstring(value)));
    }
    void put(const JsonObject &json, const wchar_t *name, const char *value) { put(json, name, std::string(value)); }
    void put(const JsonObject &json, const wchar_t *name, bool value) { json.SetNamedValue(name, JsonValue::CreateBooleanValue(value)); }
    void put(const JsonObject &json, const wchar_t *name, int value) { json.SetNamedValue(name, JsonValue::CreateNumberValue(value)); }
    void put(const JsonObject &json, const wchar_t *name, const JsonObject &value) { json.SetNamedValue(name, value); }
    void put(const JsonObject &json, const wchar_t *name, const JsonArray &value) { json.SetNamedValue(name, value); }
    void putNothing(const JsonObject &json, const wchar_t *name) { json.SetNamedValue(name, JsonValue::CreateNullValue()); }

    template <class List, class Make>
    JsonArray list(const List &values, const Make &make) {
        JsonArray result;
        for (const auto &value: values) result.Append(make(value));
        return result;
    }

    JsonValue word(const std::string &value) { return JsonValue::CreateStringValue(winrt::to_hstring(value)); }

    // The parts of an RRULE.
    std::map<std::string, std::string> ruleParts(const std::string &rule) {
        std::map<std::string, std::string> result;
        std::istringstream in(rule);
        for (std::string part; std::getline(in, part, ';');) {
            if (const size_t is = part.find('='); is != std::string::npos) result[part.substr(0, is)] = part.substr(is + 1);
        }
        return result;
    }

    std::vector<std::string> words(const std::string &value) {
        std::vector<std::string> result;
        std::istringstream in(value);
        for (std::string part; std::getline(in, part, ',');) result.push_back(part);
        return result;
    }

    bool samePeople(const std::vector<ics::Person> &one, const std::vector<ics::Person> &other) {
        return std::ranges::equal(one, other, [](const ics::Person &a, const ics::Person &b) {
            return text::lower(a.address) == text::lower(b.address);
        });
    }

    template <class Work>
    void each(const JsonArray &list, const Work &work) {
        for (const auto &entry: list) if (entry.ValueType() == JsonValueType::Object) work(entry.GetObject());
    }

    std::string month(int offset) {
        using namespace std::chrono;
        const year_month_day today{floor<days>(system_clock::now())};
        const year_month there = today.year() / today.month() + months(offset);
        char result[32];
        snprintf(result, sizeof result, "%04d-%02u-01T00:00:00Z", int(there.year()), unsigned(there.month()));
        return result;
    }

    class Service : public Source {
    public:
        Service(HANDLE stop, std::shared_ptr<oauth::Access> access) : access_(std::move(access)), stop_(stop), http_(stop) {}

    protected:
        std::string at(const char *what) const { return access_->provider().address(what); }

        JsonObject get(const std::string &address, const std::string &prefer = {}, const char *resource = "data") {
            return call("GET", address, nullptr, prefer, {}, resource);
        }

        JsonObject call(const std::string &method, const std::string &address, const JsonObject &body, const std::string &prefer = {},
                        const std::string &match = {}, const char *resource = "data") {
            const Url url = Url::parse(address);
            const std::string data = body ? winrt::to_string(body.Stringify()) : std::string();
            for (bool again = false;; again = true) {
                const std::string token = access_->token(stop_, resource);
                Http::Headers headers{{"Authorization", "Bearer " + token}, {"Accept", "application/json"}};
                if (!prefer.empty()) headers["Prefer"] = prefer;
                if (body) headers["Content-Type"] = "application/json; charset=utf-8";
                if (!match.empty()) headers["If-Match"] = match;
                const HttpReply reply = http_.send(method, url, headers, data);
                if (reply.status == 401 && !again) {
                    access_->forget(token);
                    continue;
                }
                if (reply.status == 401) throw NetError("login", "the server refused the sign-in");
                if (reply.status == 403) throw NetError("denied", "access was not allowed");
                if (reply.status == 404 || reply.status == 410) throw NetError("gone", "it is no longer on the server");
                if (reply.status == 409 || reply.status == 412 || (reply.status == 400 && reply.body.find("FAILED_PRECONDITION") != std::string::npos)) {
                    throw NetError("changed", "it was changed somewhere else in the meantime");
                }
                if (reply.status < 200 || reply.status > 299) throw NetError("server", url.host + " answered " + std::to_string(reply.status));
                if (method != "GET" && text::trim(reply.body).empty()) return JsonObject();
                JsonObject json{nullptr};
                if (!JsonObject::TryParse(winrt::to_hstring(reply.body), json)) throw NetError("protocol", url.host + " sent something unreadable");
                return json;
            }
        }

        // Everything is read again each time, so what is missing now is gone.
        struct Collector {
            const std::map<std::string, std::string> &known;
            Update update;
            std::set<std::string> present;

            template <class Make>
            void add(const std::string &remote, const std::string &etag, const Make &make) {
                if (remote.empty() || !present.insert(remote).second) return;
                const auto old = known.find(remote);
                if (old != known.end() && !etag.empty() && old->second == etag) return;
                PlanItem item;
                item.remote = remote;
                item.etag = etag;
                item.data = ics::write(make());
                update.changed.push_back(std::move(item));
            }

            Update finish() {
                for (const auto &[remote, etag]: known) if (!present.contains(remote)) update.gone.push_back(remote);
                return std::move(update);
            }
        };

        static PlanItem kept(const std::string &remote, const std::string &etag, const std::string &data) {
            PlanItem item;
            item.remote = remote;
            item.etag = etag;
            item.data = data;
            return item;
        }

        // The series after a change that the user made to one in it.
        static std::pair<ics::Event, ics::Event> seriesChange(const ics::Event &series, const ics::Event &shown, ics::Event wanted) {
            wanted.at = shown.start;
            if (wanted.rule.empty()) wanted.rule = series.rule;
            return {series, ics::event(ics::change(ics::write(series), wanted, ics::Scope::all))};
        }

        std::shared_ptr<oauth::Access> access_;

    private:
        HANDLE stop_;
        Http http_;
    };

    class Microsoft : public Service {
    public:
        using Service::Service;

        std::vector<Collection> collections(const std::string &kind) override {
            std::vector<Collection> result;
            if (kind == "calendar") {
                pages(at("graph") + "/me/calendars?$top=100", [&](const JsonObject &entry) {
                    Collection calendar;
                    calendar.remote = string(entry, L"id");
                    calendar.name = string(entry, L"name");
                    calendar.color = string(entry, L"hexColor");
                    result.push_back(std::move(calendar));
                });
            } else if (kind == "tasks") {
                pages(at("graph") + "/me/todo/lists?$top=100", [&](const JsonObject &entry) {
                    Collection list;
                    list.remote = string(entry, L"id");
                    list.name = string(entry, L"displayName");
                    result.push_back(std::move(list));
                });
            } else {
                Collection all;
                all.name = "Contacts";
                all.remote = "/me/contacts";
                result.push_back(std::move(all));
                pages(at("graph") + "/me/contactFolders?$top=100", [&](const JsonObject &entry) {
                    Collection folder;
                    folder.remote = "/me/contactFolders/" + http::escape(string(entry, L"id")) + "/contacts";
                    folder.name = string(entry, L"displayName");
                    result.push_back(std::move(folder));
                });
            }
            return result;
        }

        Update items(const Collection &collection, const std::map<std::string, std::string> &known) override {
            Collector found{known, {}, {}};
            if (collection.kind == "calendar") {
                pages(at("graph") + "/me/calendars/" + http::escape(collection.remote) + "/calendarView?startDateTime=" +
                      http::escape(month(-kMonthsBack)) + "&endDateTime=" + http::escape(month(kMonthsAhead)) +
                      "&$top=200&$select=" + kEventFields, [&](const JsonObject &entry) {
                    if (flag(entry, L"isCancelled") && flag(entry, L"isOrganizer")) return;
                    found.add(string(entry, L"id"), string(entry, L"changeKey"), [&] { return eventOf(entry); });
                });
            } else if (collection.kind == "tasks") {
                pages(at("graph") + "/me/todo/lists/" + http::escape(collection.remote) + "/tasks?$top=200", [&](const JsonObject &entry) {
                    found.add(string(entry, L"id"), taskTag(entry), [&] { return taskOf(entry); });
                });
            } else {
                pages(at("graph") + collection.remote + "?$top=500&$select=id,changeKey,displayName,companyName,jobTitle,emailAddresses,"
                      "businessPhones,homePhones,mobilePhone,businessAddress,homeAddress,birthday,personalNotes,categories", [&](const JsonObject &entry) {
                    found.add(string(entry, L"id"), string(entry, L"changeKey"), [&] { return contactOf(entry); });
                });
            }
            return found.finish();
        }

        PlanItem create(const Collection &collection, const std::string &data) override {
            if (collection.kind == "calendar") {
                const JsonObject made = call("POST", at("graph") + "/me/calendars/" + http::escape(collection.remote) + "/events",
                                             eventJson({}, ics::event(data), true), prefer("UTC"));
                return kept(string(made, L"id"), "", ics::write(eventOf(made)));
            }
            if (collection.kind == "tasks") {
                const JsonObject made = call("POST", tasks(collection), taskJson(ics::task(data)), prefer("UTC"));
                return kept(string(made, L"id"), taskTag(made), ics::write(taskOf(made)));
            }
            const JsonObject made = call("POST", at("graph") + collection.remote, contactJson({}, ics::contact(data)));
            return kept(string(made, L"id"), string(made, L"changeKey"), ics::write(contactOf(made)));
        }

        PlanItem change(const Collection &collection, const PlanItem &old, const std::string &data, bool all) override {
            if (collection.kind == "calendar") {
                const ics::Event before = ics::event(old.data);
                ics::Event wanted = ics::event(data);
                if (all && !before.series.empty()) {
                    const std::string address = event(before.series);
                    const JsonObject series = get(address + "?$select=" + kEventFields, prefer(ics::windowsZone("")));
                    const auto [was, becomes] = seriesChange(eventOf(series, ics::localZone()), before, wanted);
                    call("PATCH", address, eventJson(was, becomes, false));
                    return old; // the whole calendar is read again after this
                }
                const JsonObject made = call("PATCH", event(old.remote), eventJson(before, wanted, false), prefer("UTC"));
                return kept(old.remote, string(made, L"changeKey"), ics::write(eventOf(made)));
            }
            if (collection.kind == "tasks") {
                const JsonObject made = call("PATCH", tasks(collection) + "/" + http::escape(old.remote), taskJson(ics::task(data)), prefer("UTC"));
                return kept(old.remote, taskTag(made), ics::write(taskOf(made)));
            }
            const JsonObject made = call("PATCH", contact(old), contactJson(ics::contact(old.data), ics::contact(data)));
            return kept(old.remote, string(made, L"changeKey"), ics::write(contactOf(made)));
        }

        void remove(const Collection &collection, const PlanItem &old, bool all) override {
            std::string address = contact(old);
            if (collection.kind == "tasks") address = tasks(collection) + "/" + http::escape(old.remote);
            if (collection.kind == "calendar") {
                const std::string series = all ? ics::event(old.data).series : "";
                address = event(series.empty() ? old.remote : series);
            }
            try {
                call("DELETE", address, nullptr);
            } catch (const NetError &error) {
                if (error.code != "gone") throw;
            }
        }

        void createCollection(const std::string &kind, const std::string &name) override {
            JsonObject body;
            put(body, kind == "calendar" ? L"name" : L"displayName", name);
            call("POST", at("graph") + (kind == "calendar" ? "/me/calendars" : kind == "tasks" ? "/me/todo/lists" : "/me/contactFolders"), body);
        }

        bool tellsGuests(const Collection &) override { return true; }

        bool respond(const Collection &, const PlanItem &item, const std::string &status, const std::string &comment, bool all) override {
            const std::string series = all ? ics::event(item.data).series : "";
            JsonObject body;
            put(body, L"sendResponse", true);
            if (!comment.empty()) put(body, L"comment", comment);
            call("POST", event(series.empty() ? item.remote : series) + (status == "accepted" ? "/accept" : status == "declined" ? "/decline" : "/tentativelyAccept"), body);
            return true;
        }

        std::vector<Busy> busy(const std::vector<std::string> &addresses, int64_t from, int64_t to) override {
            JsonObject body;
            put(body, L"schedules", list(addresses, word));
            put(body, L"startTime", moment(from, "UTC"));
            put(body, L"endTime", moment(to, "UTC"));
            put(body, L"availabilityViewInterval", 30);
            std::vector<Busy> result;
            each(array(call("POST", at("graph") + "/me/calendar/getSchedule", body, prefer("UTC")), L"value"), [&](const JsonObject &entry) {
                Busy one{string(entry, L"scheduleId"), !entry.HasKey(L"error"), {}};
                each(array(entry, L"scheduleItems"), [&](const JsonObject &item) {
                    if (string(item, L"status") != "free") one.times.emplace_back(time(object(item, L"start"), false), time(object(item, L"end"), false));
                });
                result.push_back(std::move(one));
            });
            return result;
        }

        std::vector<Found> search(const std::string &what) override {
            std::string plain = what;
            std::erase(plain, '"');
            std::vector<Found> result;
            each(array(get(at("graph") + "/me/people?$top=20&$search=" + http::escape("\"" + plain + "\"")), L"value"), [&](const JsonObject &entry) {
                Found one{string(entry, L"displayName"), "", string(entry, L"jobTitle"), ""};
                each(array(entry, L"scoredEmailAddresses"), [&](const JsonObject &mail) { if (one.address.empty()) one.address = string(mail, L"address"); });
                each(array(entry, L"phones"), [&](const JsonObject &phone) { if (one.phone.empty()) one.phone = string(phone, L"number"); });
                if (!one.address.empty()) result.push_back(std::move(one));
            });
            return result;
        }

        bool setAbsence(const Absence &absence) override {
            JsonObject setting, body;
            put(setting, L"status", absence.text.empty() ? "disabled" : absence.from && absence.until ? "scheduled" : "alwaysEnabled");
            if (!absence.text.empty()) {
                std::string html;
                for (const char c: absence.text) html += c == '<' ? "&lt;" : c == '&' ? "&amp;" : c == '\n' ? "<br>" : std::string(1, c);
                put(setting, L"internalReplyMessage", html);
                put(setting, L"externalReplyMessage", html);
                if (absence.from && absence.until) {
                    put(setting, L"scheduledStartDateTime", moment(absence.from, "UTC"));
                    put(setting, L"scheduledEndDateTime", moment(absence.until, "UTC"));
                }
            }
            put(body, L"automaticRepliesSetting", setting);
            call("PATCH", at("graph") + "/me/mailboxSettings", body);
            return true;
        }

        void recall(const std::string &messageId) override {
            need("recall");
            if (messageId.empty()) throw NetError("gone", "this mail has no number to look for");
            std::string id;
            for (const char c: messageId.front() == '<' ? messageId : "<" + messageId + ">") id += c == '\'' ? "''" : std::string(1, c);
            const std::string sent = "/me/mailFolders/sentitems/messages";
            const JsonObject found = get(at("graph") + sent + "?$select=id&$top=1&$filter=" + http::escape("internetMessageId eq '" + id + "'"), {}, "recall");
            std::string remote;
            each(array(found, L"value"), [&](const JsonObject &entry) { remote = string(entry, L"id"); });
            if (remote.empty()) throw NetError("gone", "it is not among the sent mail");
            call("POST", at("beta") + sent + "/" + http::escape(remote) + "/recall", nullptr, {}, {}, "recall");
        }

        std::vector<Room> rooms() override {
            need("rooms");
            std::vector<Room> result;
            const std::string start = at("graph") + "/places/microsoft.graph.room?$top=100", origin = Url::parse(start).origin();
            std::string address = start;
            for (int count = 0; count < 20 && !address.empty(); ++count) {
                if (Url::parse(address).origin() != origin) throw NetError("protocol", "the next page is somewhere else");
                const JsonObject json = get(address, {}, "rooms");
                each(array(json, L"value"), [&](const JsonObject &entry) {
                    Room room{string(entry, L"displayName"), string(entry, L"emailAddress"), string(entry, L"building"),
                              int(std::clamp(number(entry, L"capacity"), 0.0, 100000.0))};
                    if (!room.address.empty()) result.push_back(std::move(room));
                });
                address = string(json, L"@odata.nextLink");
            }
            std::ranges::sort(result, {}, [](const Room &room) { return text::lower(room.name); });
            return result;
        }

        void sorting(const std::string &link, const SortedPage &page) override {
            const std::string start = at("graph") + "/me/mailFolders/inbox/messages/delta?$select=internetMessageId,inferenceClassification";
            const std::string origin = Url::parse(start).origin();
            std::string address = link.empty() ? start : link;
            for (int count = 0; count < kMostPages; ++count) { // the next round goes on where this one stopped
                // The token does not go anywhere else.
                if (Url::parse(address).origin() != origin) throw NetError("protocol", "the next page is somewhere else");
                const JsonObject json = get(address, "odata.maxpagesize=500", "sorting");
                std::vector<Sorted> places;
                each(array(json, L"value"), [&](const JsonObject &entry) {
                    Sorted one;
                    one.remote = string(entry, L"id");
                    one.messageId = text::clean(string(entry, L"internetMessageId"));
                    const std::string place = string(entry, L"inferenceClassification");
                    one.place = place == "focused" ? 1 : place == "other" ? 2 : 0;
                    one.gone = entry.HasKey(L"@removed");
                    if (!one.remote.empty()) places.push_back(std::move(one));
                });
                const std::string next = string(json, L"@odata.nextLink");
                address = next.empty() ? string(json, L"@odata.deltaLink") : next;
                if (address.empty()) throw NetError("protocol", "the server did not say how to go on");
                page(places, address);
                if (next.empty()) return;
            }
        }

    private:
        // Without this part there is no permission to ask with.
        void need(const char *part) const {
            const std::vector<std::string> &parts = access_->provider().parts;
            if (std::ranges::find(parts, part) == parts.end()) throw NetError("denied", "this is switched off for the account");
        }

        static constexpr const char *kEventFields = "id,changeKey,iCalUId,seriesMasterId,subject,body,location,start,end,isAllDay,isCancelled,isOrganizer,"
            "attendees,organizer,responseStatus,isReminderOn,reminderMinutesBeforeStart,showAs,sensitivity,onlineMeeting,recurrence";

        static std::string prefer(const std::string &zone) { return "outlook.timezone=\"" + zone + "\", outlook.body-content-type=\"text\""; }
        std::string event(const std::string &id) const { return at("graph") + "/me/events/" + http::escape(id); }
        std::string contact(const PlanItem &item) const { return at("graph") + "/me/contacts/" + http::escape(item.remote); }
        std::string tasks(const Collection &list) const { return at("graph") + "/me/todo/lists/" + http::escape(list.remote) + "/tasks"; }

        static std::string statusOf(const std::string &response) {
            if (response == "accepted" || response == "organizer") return "accepted";
            if (response == "declined") return "declined";
            return response == "tentativelyAccepted" ? "tentative" : "needs-action";
        }

        // zone: what the times in the answer are in.
        static ics::Event eventOf(const JsonObject &entry, const std::string &zone = "UTC") {
            ics::Event event;
            event.title = string(entry, L"subject");
            event.text = text::trim(string(object(entry, L"body"), L"content"));
            event.place = string(object(entry, L"location"), L"displayName");
            event.allDay = flag(entry, L"isAllDay");
            const auto when = [&](const wchar_t *name) {
                const std::string value = string(object(entry, name), L"dateTime");
                return event.allDay ? ics::midnight(value.substr(0, 10)) : ics::real(value.substr(0, 16), zone);
            };
            event.start = when(L"start");
            event.end = when(L"end");
            event.uid = string(entry, L"iCalUId");
            event.series = string(entry, L"seriesMasterId");
            event.rule = ruleOf(object(entry, L"recurrence"));
            event.cancelled = flag(entry, L"isCancelled");
            event.free = string(entry, L"showAs") == "free";
            const std::string sensitivity = string(entry, L"sensitivity");
            event.secret = !sensitivity.empty() && sensitivity != "normal";
            if (flag(entry, L"isReminderOn")) event.alarm = int(number(entry, L"reminderMinutesBeforeStart"));
            event.link = string(object(entry, L"onlineMeeting"), L"joinUrl");
            each(array(entry, L"attendees"), [&](const JsonObject &guest) {
                const JsonObject mail = object(guest, L"emailAddress");
                event.people.push_back({string(mail, L"address"), string(mail, L"name"), statusOf(string(object(guest, L"status"), L"response"))});
            });
            const JsonObject host = object(object(entry, L"organizer"), L"emailAddress");
            if (!event.people.empty()) event.organizer = {string(host, L"address"), string(host, L"name"), "accepted"};
            return event;
        }

        static constexpr std::pair<const char *, const char *> kDays[] = {{"MO", "monday"}, {"TU", "tuesday"}, {"WE", "wednesday"},
            {"TH", "thursday"}, {"FR", "friday"}, {"SA", "saturday"}, {"SU", "sunday"}};
        static constexpr const char *kPlaces[] = {"first", "second", "third", "fourth", "last"};

        static std::string ruleOf(const JsonObject &recurrence) {
            const JsonObject pattern = object(recurrence, L"pattern"), range = object(recurrence, L"range");
            const std::string type = string(pattern, L"type");
            if (type.empty()) return {};
            std::string rule = "FREQ=" + std::string(type == "daily" ? "DAILY" : type == "weekly" ? "WEEKLY" : type.ends_with("Monthly") ? "MONTHLY" : "YEARLY");
            if (const int step = int(number(pattern, L"interval", 1)); step > 1) rule += ";INTERVAL=" + std::to_string(step);
            if (type.ends_with("Yearly")) rule += ";BYMONTH=" + std::to_string(int(number(pattern, L"month", 1)));
            if (type.starts_with("absolute")) rule += ";BYMONTHDAY=" + std::to_string(int(number(pattern, L"dayOfMonth", 1)));
            std::string days;
            for (const auto &day: array(pattern, L"daysOfWeek")) {
                for (const auto &[brief, name]: kDays) if (winrt::to_string(day.GetString()) == name) days += (days.empty() ? "" : ",") + std::string(brief);
            }
            if (!days.empty()) rule += ";BYDAY=" + days;
            if (type.starts_with("relative")) {
                const std::string index = string(pattern, L"index");
                for (int i = 0; i < 5; ++i) if (index == kPlaces[i]) rule += ";BYSETPOS=" + std::to_string(i == 4 ? -1 : i + 1);
            }
            if (string(range, L"type") == "numbered") rule += ";COUNT=" + std::to_string(int(number(range, L"numberOfOccurrences")));
            if (string(range, L"type") == "endDate") {
                std::string day = string(range, L"endDate");
                std::erase(day, '-');
                rule += ";UNTIL=" + day.substr(0, 8) + "T235959Z";
            }
            return rule;
        }

        // Graph has its own words for how something repeats.
        static JsonObject recurrence(const std::string &rule, int64_t start, const std::string &zone) {
            auto parts = ruleParts(rule);
            const std::string day = ics::wall(start, zone).substr(0, 10);
            const bool yearly = parts["FREQ"] == "YEARLY", monthly = parts["FREQ"] == "MONTHLY";
            JsonObject pattern, range, result;
            std::string place = parts["BYSETPOS"];
            JsonArray days;
            for (const std::string &item: words(parts["BYDAY"])) {
                if (item.size() < 2) continue;
                if (item.size() > 2) place = item.substr(0, item.size() - 2);
                for (const auto &[brief, name]: kDays) if (item.ends_with(brief)) days.Append(word(name));
            }
            const bool relative = (yearly || monthly) && days.Size() > 0;
            put(pattern, L"type", parts["FREQ"] == "DAILY" ? "daily" : !yearly && !monthly ? "weekly"
                                  : std::string(relative ? "relative" : "absolute") + (yearly ? "Yearly" : "Monthly"));
            put(pattern, L"interval", std::max(1, std::atoi(parts["INTERVAL"].c_str())));
            if (yearly) put(pattern, L"month", parts["BYMONTH"].empty() ? std::atoi(day.substr(5, 2).c_str()) : std::atoi(parts["BYMONTH"].c_str()));
            if ((yearly || monthly) && !relative) {
                put(pattern, L"dayOfMonth", parts["BYMONTHDAY"].empty() ? std::atoi(day.substr(8, 2).c_str()) : std::atoi(parts["BYMONTHDAY"].c_str()));
            }
            if (relative) {
                const int which = std::atoi(place.c_str());
                put(pattern, L"index", kPlaces[which < 0 ? 4 : std::clamp(which, 1, 4) - 1]);
            }
            if (!yearly && !monthly && parts["FREQ"] != "DAILY" && days.Size() == 0) {
                const std::chrono::year_month_day date{std::chrono::year(std::atoi(day.c_str())), std::chrono::month(unsigned(std::atoi(day.substr(5, 2).c_str()))),
                                                       std::chrono::day(unsigned(std::atoi(day.substr(8, 2).c_str())))};
                days.Append(word(kDays[std::chrono::weekday(std::chrono::sys_days(date)).iso_encoding() - 1].second));
            }
            if (days.Size() > 0) put(pattern, L"daysOfWeek", days);
            put(range, L"startDate", day);
            put(range, L"type", !parts["COUNT"].empty() ? "numbered" : !parts["UNTIL"].empty() ? "endDate" : "noEnd");
            if (!parts["COUNT"].empty()) put(range, L"numberOfOccurrences", std::atoi(parts["COUNT"].c_str()));
            else if (const std::string until = parts["UNTIL"]; until.size() >= 8) put(range, L"endDate", until.substr(0, 4) + "-" + until.substr(4, 2) + "-" + until.substr(6, 2));
            put(result, L"pattern", pattern);
            put(result, L"range", range);
            return result;
        }

        static JsonObject moment(int64_t time, const std::string &zone, bool wholeDay = false) {
            JsonObject result;
            const std::string wall = ics::wall(time, wholeDay ? "" : zone);
            put(result, L"dateTime", wholeDay ? wall.substr(0, 10) + "T00:00:00" : wall.substr(0, 16) + ":00");
            put(result, L"timeZone", zone == "UTC" ? "UTC" : ics::windowsZone(zone));
            return result;
        }

        // Only what is different, so that everything this app does not know stays.
        static JsonObject eventJson(const ics::Event &old, const ics::Event &event, bool fresh) {
            JsonObject json;
            if (fresh || old.title != event.title) put(json, L"subject", event.title);
            if (fresh || text::trim(old.text) != text::trim(event.text)) {
                JsonObject body;
                put(body, L"contentType", "text");
                put(body, L"content", event.text);
                put(json, L"body", body);
            }
            if (fresh || old.place != event.place) {
                JsonObject place;
                put(place, L"displayName", event.place);
                put(json, L"location", place);
            }
            const bool moved = fresh || old.start != event.start || old.end != event.end || old.allDay != event.allDay;
            if (moved) {
                const std::string zone = event.zone.empty() || event.allDay ? ics::localZone() : event.zone;
                put(json, L"isAllDay", event.allDay);
                put(json, L"start", moment(event.start, zone, event.allDay));
                put(json, L"end", moment(event.end, zone, event.allDay));
            }
            if (!event.rule.empty() && (moved || old.rule != event.rule)) put(json, L"recurrence", recurrence(event.rule, event.start, event.zone));
            else if (event.rule.empty() && !old.rule.empty()) putNothing(json, L"recurrence");
            if (fresh ? !event.people.empty() : !samePeople(old.people, event.people)) {
                put(json, L"attendees", list(event.people, [](const ics::Person &person) {
                    JsonObject guest, mail;
                    put(mail, L"address", person.address);
                    if (!person.name.empty()) put(mail, L"name", person.name);
                    put(guest, L"emailAddress", mail);
                    put(guest, L"type", "required");
                    return guest;
                }));
            }
            if (fresh || old.alarm != event.alarm) {
                put(json, L"isReminderOn", event.alarm >= 0);
                if (event.alarm >= 0) put(json, L"reminderMinutesBeforeStart", event.alarm);
            }
            if (fresh || old.free != event.free) put(json, L"showAs", event.free ? "free" : "busy");
            if (fresh || old.secret != event.secret) put(json, L"sensitivity", event.secret ? "private" : "normal");
            if (event.online && old.link.empty()) {
                put(json, L"isOnlineMeeting", true);
                put(json, L"onlineMeetingProvider", "teamsForBusiness");
            }
            return json;
        }

        static std::string taskTag(const JsonObject &entry) {
            const std::string etag = string(entry, L"@odata.etag");
            return etag.empty() ? string(entry, L"lastModifiedDateTime") : etag;
        }

        static ics::Task taskOf(const JsonObject &entry) {
            ics::Task task;
            task.title = string(entry, L"title");
            task.text = text::trim(string(object(entry, L"body"), L"content"));
            task.done = string(entry, L"status") == "completed";
            task.starred = string(entry, L"importance") == "high";
            task.rule = ruleOf(object(entry, L"recurrence"));
            const JsonObject due = object(entry, L"dueDateTime");
            // A date without a time, unless the server moved midnight to another zone.
            if (due.HasKey(L"dateTime")) task.due = time(due, string(due, L"dateTime").find("T00:00") != std::string::npos);
            return task;
        }

        static JsonObject taskJson(const ics::Task &task) {
            JsonObject json, body;
            put(json, L"title", task.title);
            put(body, L"contentType", "text");
            put(body, L"content", task.text);
            put(json, L"body", body);
            put(json, L"status", task.done ? "completed" : "notStarted");
            put(json, L"importance", task.starred ? "high" : "normal");
            if (task.due) put(json, L"dueDateTime", moment(task.due, ics::localZone(), true));
            else putNothing(json, L"dueDateTime");
            if (!task.rule.empty() && task.due) put(json, L"recurrence", recurrence(task.rule, task.due, ""));
            else putNothing(json, L"recurrence");
            return json;
        }

        static ics::Contact contactOf(const JsonObject &entry) {
            ics::Contact contact;
            contact.name = string(entry, L"displayName");
            contact.company = string(entry, L"companyName");
            contact.job = string(entry, L"jobTitle");
            contact.note = string(entry, L"personalNotes");
            contact.birthday = string(entry, L"birthday").substr(0, 10);
            each(array(entry, L"emailAddresses"), [&](const JsonObject &mail) { contact.emails.push_back(string(mail, L"address")); });
            if (const std::string mobile = string(entry, L"mobilePhone"); !mobile.empty()) contact.phones.push_back(mobile);
            for (const wchar_t *kind: {L"businessPhones", L"homePhones"}) {
                for (const auto &phone: array(entry, kind)) {
                    if (phone.ValueType() == JsonValueType::String) contact.phones.push_back(text::clean(winrt::to_string(phone.GetString())));
                }
            }
            for (const wchar_t *kind: {L"businessAddress", L"homeAddress"}) {
                const JsonObject address = object(entry, kind);
                if (!contact.address.empty()) break;
                for (const wchar_t *part: {L"street", L"postalCode", L"city", L"state", L"countryOrRegion"}) {
                    if (const std::string value = string(address, part); !value.empty()) contact.address += (contact.address.empty() ? "" : ", ") + value;
                }
            }
            for (const auto &group: array(entry, L"categories")) if (group.ValueType() == JsonValueType::String) contact.groups.push_back(winrt::to_string(group.GetString()));
            std::erase(contact.emails, "");
            return contact;
        }

        static JsonObject contactJson(const ics::Contact &old, const ics::Contact &contact) {
            JsonObject json;
            if (old.name != contact.name) {
                put(json, L"displayName", contact.name);
                const size_t space = contact.name.find(' ');
                put(json, L"givenName", contact.name.substr(0, space));
                put(json, L"surname", space == std::string::npos ? "" : contact.name.substr(space + 1));
            }
            if (old.company != contact.company) put(json, L"companyName", contact.company);
            if (old.job != contact.job) put(json, L"jobTitle", contact.job);
            if (old.note != contact.note) put(json, L"personalNotes", contact.note);
            if (old.birthday != contact.birthday) {
                if (contact.birthday.empty()) putNothing(json, L"birthday");
                else put(json, L"birthday", contact.birthday + "T11:59:00Z");
            }
            if (old.emails != contact.emails) {
                put(json, L"emailAddresses", list(contact.emails, [&](const std::string &address) {
                    JsonObject mail;
                    put(mail, L"address", address);
                    put(mail, L"name", contact.name);
                    return mail;
                }));
            }
            if (old.phones != contact.phones) {
                std::vector<std::string> rest(contact.phones.begin() + (contact.phones.empty() ? 0 : 1), contact.phones.end());
                const std::vector<std::string> home(rest.begin() + ptrdiff_t(std::min<size_t>(2, rest.size())), rest.end());
                rest.resize(std::min<size_t>(2, rest.size())); // Outlook keeps two of each kind
                put(json, L"mobilePhone", contact.phones.empty() ? "" : contact.phones[0]);
                put(json, L"businessPhones", list(rest, word));
                put(json, L"homePhones", list(home, word));
            }
            if (old.address != contact.address) {
                JsonObject address;
                put(address, L"street", contact.address);
                put(json, L"businessAddress", address);
            }
            if (old.groups != contact.groups) put(json, L"categories", list(contact.groups, word));
            return json;
        }

        static int64_t time(const JsonObject &moment, bool wholeDay) {
            const std::string value = string(moment, L"dateTime"); // UTC, as asked, but without saying so
            return wholeDay ? ics::midnight(value.substr(0, 10)) : ics::utc(value.substr(0, 19) + "Z");
        }

        template <class Work>
        void pages(std::string address, const Work &work) {
            const std::string origin = Url::parse(address).origin();
            for (int count = 0; !address.empty(); ++count) {
                if (count == kMostPages) throw NetError("protocol", "the server keeps sending pages");
                const JsonObject json = get(address, prefer("UTC"));
                each(array(json, L"value"), work);
                address = string(json, L"@odata.nextLink");
                // The token does not go anywhere else.
                if (!address.empty() && Url::parse(address).origin() != origin) throw NetError("protocol", "the next page is somewhere else");
            }
        }
    };

    class Google : public Service {
    public:
        using Service::Service;

        std::vector<Collection> collections(const std::string &kind) override {
            std::vector<Collection> result;
            if (kind == "calendar") {
                pages(at("calendar") + "/users/me/calendarList?maxResults=250", L"items", [&](const JsonObject &entry) {
                    Collection calendar;
                    calendar.remote = string(entry, L"id");
                    calendar.name = string(entry, L"summaryOverride");
                    if (calendar.name.empty()) calendar.name = string(entry, L"summary");
                    calendar.color = string(entry, L"backgroundColor");
                    result.push_back(std::move(calendar));
                });
            } else if (kind == "tasks") {
                pages(at("tasks") + "/users/@me/lists?maxResults=100", L"items", [&](const JsonObject &entry) {
                    Collection list;
                    list.remote = string(entry, L"id");
                    list.name = string(entry, L"title");
                    result.push_back(std::move(list));
                });
            } else {
                Collection all;
                all.remote = "people/me";
                all.name = "Contacts";
                result.push_back(std::move(all));
            }
            return result;
        }

        Update items(const Collection &collection, const std::map<std::string, std::string> &known) override {
            Collector found{known, {}, {}};
            if (collection.kind == "calendar") {
                pages(at("calendar") + "/calendars/" + http::escape(collection.remote) + "/events?singleEvents=true&maxResults=2500&timeMin=" +
                      http::escape(month(-kMonthsBack)) + "&timeMax=" + http::escape(month(kMonthsAhead)), L"items", [&](const JsonObject &entry) {
                    if (string(entry, L"status") == "cancelled") return;
                    found.add(string(entry, L"id"), string(entry, L"etag"), [&] { return eventOf(entry); });
                });
            } else if (collection.kind == "tasks") {
                pages(at("tasks") + "/lists/" + http::escape(collection.remote) + "/tasks?maxResults=100&showCompleted=true&showHidden=true",
                      L"items", [&](const JsonObject &entry) {
                    if (flag(entry, L"deleted")) return;
                    found.add(string(entry, L"id"), string(entry, L"etag"), [&] { return taskOf(entry); });
                });
            } else {
                pages(at("people") + "/people/me/connections?pageSize=1000&personFields=" + kPersonFields,
                      L"connections", [&](const JsonObject &entry) {
                    found.add(string(entry, L"resourceName"), string(entry, L"etag"), [&] { return contactOf(entry); });
                });
            }
            return found.finish();
        }

        PlanItem create(const Collection &collection, const std::string &data) override {
            if (collection.kind == "calendar") {
                const JsonObject made = call("POST", events(collection) + kTell, eventJson({}, ics::event(data), true));
                return kept(string(made, L"id"), "", ics::write(eventOf(made)));
            }
            if (collection.kind == "tasks") {
                const JsonObject made = call("POST", tasks(collection), taskJson(ics::task(data)));
                return kept(string(made, L"id"), string(made, L"etag"), ics::write(taskOf(made)));
            }
            const JsonObject made = call("POST", at("people") + "/people:createContact?personFields=" + kPersonFields, contactJson({}, ics::contact(data)).first);
            return kept(string(made, L"resourceName"), string(made, L"etag"), ics::write(contactOf(made)));
        }

        PlanItem change(const Collection &collection, const PlanItem &old, const std::string &data, bool all) override {
            if (collection.kind == "calendar") {
                const ics::Event before = ics::event(old.data), wanted = ics::event(data);
                if (all && !before.series.empty()) {
                    const std::string address = events(collection) + "/" + http::escape(before.series);
                    const auto [was, becomes] = seriesChange(eventOf(get(address)), before, wanted);
                    call("PATCH", address + kTell, eventJson(was, becomes, false));
                    return old; // the whole calendar is read again after this
                }
                const JsonObject made = call("PATCH", events(collection) + "/" + http::escape(old.remote) + kTell, eventJson(before, wanted, false), "", old.etag);
                return kept(old.remote, string(made, L"etag"), ics::write(eventOf(made)));
            }
            if (collection.kind == "tasks") {
                const JsonObject made = call("PATCH", tasks(collection) + "/" + http::escape(old.remote), taskJson(ics::task(data)));
                return kept(old.remote, string(made, L"etag"), ics::write(taskOf(made)));
            }
            const auto [json, fields] = contactJson(ics::contact(old.data), ics::contact(data));
            if (fields.empty()) return old;
            put(json, L"etag", old.etag);
            const JsonObject made = call("PATCH", at("people") + "/" + old.remote + ":updateContact?updatePersonFields=" + fields + "&personFields=" + kPersonFields, json);
            return kept(old.remote, string(made, L"etag"), ics::write(contactOf(made)));
        }

        void remove(const Collection &collection, const PlanItem &old, bool all) override {
            std::string address = at("people") + "/" + old.remote + ":deleteContact";
            if (collection.kind == "tasks") address = tasks(collection) + "/" + http::escape(old.remote);
            if (collection.kind == "calendar") {
                const std::string series = all ? ics::event(old.data).series : "";
                address = events(collection) + "/" + http::escape(series.empty() ? old.remote : series) + "?sendUpdates=all";
            }
            try {
                call("DELETE", address, nullptr);
            } catch (const NetError &error) {
                if (error.code != "gone") throw;
            }
        }

        void createCollection(const std::string &kind, const std::string &name) override {
            if (kind == "contacts") throw NetError("denied", "Google keeps all contacts in one list");
            JsonObject body;
            put(body, kind == "calendar" ? L"summary" : L"title", name);
            call("POST", kind == "calendar" ? at("calendar") + "/calendars" : at("tasks") + "/users/@me/lists", body);
        }

        bool tellsGuests(const Collection &) override { return true; }

        bool respond(const Collection &collection, const PlanItem &item, const std::string &status, const std::string &comment, bool all) override {
            const std::string series = all ? ics::event(item.data).series : "";
            const std::string address = events(collection) + "/" + http::escape(series.empty() ? item.remote : series);
            JsonArray guests = array(get(address), L"attendees");
            bool found = false;
            each(guests, [&](const JsonObject &guest) {
                if (!flag(guest, L"self")) return;
                found = true;
                put(guest, L"responseStatus", status == "needs-action" ? "needsAction" : status);
                if (!comment.empty()) put(guest, L"comment", comment);
            });
            if (!found) return false;
            JsonObject body;
            put(body, L"attendees", guests);
            call("PATCH", address + "?sendUpdates=all", body);
            return true;
        }

        std::vector<Busy> busy(const std::vector<std::string> &addresses, int64_t from, int64_t to) override {
            JsonObject body;
            put(body, L"timeMin", ics::wall(from, "UTC").substr(0, 16) + ":00Z");
            put(body, L"timeMax", ics::wall(to, "UTC").substr(0, 16) + ":00Z");
            put(body, L"items", list(addresses, [](const std::string &address) {
                JsonObject item;
                put(item, L"id", address);
                return item;
            }));
            const JsonObject calendars = object(call("POST", at("calendar") + "/freeBusy", body), L"calendars");
            std::vector<Busy> result;
            for (const std::string &address: addresses) {
                const winrt::hstring name = winrt::to_hstring(address);
                const JsonObject entry = object(calendars, name.c_str());
                Busy one{address, entry.HasKey(L"busy") && array(entry, L"errors").Size() == 0, {}};
                each(array(entry, L"busy"), [&](const JsonObject &time) { one.times.emplace_back(ics::utc(string(time, L"start")), ics::utc(string(time, L"end"))); });
                result.push_back(std::move(one));
            }
            return result;
        }

        std::vector<Found> search(const std::string &what) override {
            std::vector<Found> result;
            each(array(get(at("people") + "/people:searchDirectoryPeople?pageSize=20&readMask=names,emailAddresses,phoneNumbers,organizations"
                           "&sources=DIRECTORY_SOURCE_TYPE_DOMAIN_PROFILE&query=" + http::escape(what)), L"people"), [&](const JsonObject &entry) {
                const ics::Contact contact = contactOf(entry);
                if (!contact.emails.empty()) result.push_back({contact.name, contact.emails[0], contact.job, contact.phones.empty() ? "" : contact.phones[0]});
            });
            return result;
        }

        bool setAbsence(const Absence &absence) override {
            JsonObject body;
            put(body, L"enableAutoReply", !absence.text.empty());
            if (!absence.text.empty()) {
                put(body, L"responseBodyPlainText", absence.text);
                if (absence.from) put(body, L"startTime", std::to_string(absence.from));
                if (absence.until) put(body, L"endTime", std::to_string(absence.until));
            }
            call("PUT", at("gmail") + "/users/me/settings/vacation", body);
            return true;
        }

        std::vector<Filter> filters() override {
            std::vector<Filter> result;
            each(array(get(at("gmail") + "/users/me/settings/filters"), L"filter"), [&](const JsonObject &entry) {
                const JsonObject when = object(entry, L"criteria"), then = object(entry, L"action");
                Filter one{string(entry, L"id"), string(when, L"from"), string(when, L"to"), string(when, L"subject"), string(when, L"query"),
                           string(then, L"forward"), flag(when, L"hasAttachment")};
                // Shown with the words, the way Gmail writes it.
                if (const std::string without = string(when, L"negatedQuery"); !without.empty()) one.words += (one.words.empty() ? "" : " ") + ("-{" + without + "}");
                one.add = names(then, L"addLabelIds");
                one.remove = names(then, L"removeLabelIds");
                if (!one.id.empty()) result.push_back(std::move(one));
            });
            return result;
        }

        std::vector<Named> labels() override {
            std::vector<Named> result;
            each(array(get(at("gmail") + "/users/me/labels"), L"labels"), [&](const JsonObject &entry) {
                if (string(entry, L"type") == "user") result.push_back({string(entry, L"id"), string(entry, L"name")});
            });
            std::ranges::sort(result, {}, [](const Named &label) { return text::lower(label.name); });
            return result;
        }

        void addFilter(const Filter &filter) override {
            JsonObject body, when, then;
            const auto some = [&](const wchar_t *name, const std::string &value) { if (!value.empty()) put(when, name, value); };
            some(L"from", filter.from);
            some(L"to", filter.to);
            some(L"subject", filter.subject);
            some(L"query", filter.words);
            if (filter.attachment) put(when, L"hasAttachment", true);
            // Without a condition it would hold for all mail.
            if (when.Size() == 0 || (filter.add.empty() && filter.remove.empty())) throw NetError("failed", "the filter is not complete");
            if (!filter.add.empty()) put(then, L"addLabelIds", list(filter.add, word));
            if (!filter.remove.empty()) put(then, L"removeLabelIds", list(filter.remove, word));
            put(body, L"criteria", when);
            put(body, L"action", then);
            call("POST", at("gmail") + "/users/me/settings/filters", body);
        }

        void removeFilter(const std::string &id) override {
            if (id.empty()) throw NetError("gone", "there is no such filter");
            call("DELETE", at("gmail") + "/users/me/settings/filters/" + http::escape(id), nullptr);
        }

        std::vector<Named> senders() override {
            std::vector<Named> result;
            each(array(get(at("gmail") + "/users/me/settings/sendAs"), L"sendAs"), [&](const JsonObject &entry) {
                const std::string state = string(entry, L"verificationStatus");
                if (flag(entry, L"isPrimary") || (!state.empty() && state != "accepted")) return;
                result.push_back({string(entry, L"sendAsEmail"), string(entry, L"displayName")});
            });
            return result;
        }

    private:
        static std::vector<std::string> names(const JsonObject &json, const wchar_t *name) {
            std::vector<std::string> result;
            for (const auto &entry: array(json, name)) {
                if (entry.ValueType() == JsonValueType::String) result.push_back(text::clean(winrt::to_string(entry.GetString())));
            }
            return result;
        }

        static constexpr const char *kTell = "?sendUpdates=all&conferenceDataVersion=1";
        static constexpr const char *kPersonFields = "names,emailAddresses,phoneNumbers,organizations,addresses,birthdays,biographies";

        std::string events(const Collection &calendar) const { return at("calendar") + "/calendars/" + http::escape(calendar.remote) + "/events"; }
        std::string tasks(const Collection &list) const { return at("tasks") + "/lists/" + http::escape(list.remote) + "/tasks"; }

        ics::Event eventOf(const JsonObject &entry) const {
            ics::Event event;
            event.title = string(entry, L"summary");
            event.text = string(entry, L"description");
            event.place = string(entry, L"location");
            const JsonObject start = object(entry, L"start"), end = object(entry, L"end");
            event.allDay = !string(start, L"date").empty();
            event.start = event.allDay ? ics::midnight(string(start, L"date")) : ics::utc(string(start, L"dateTime"));
            event.end = event.allDay ? ics::midnight(string(end, L"date")) : ics::utc(string(end, L"dateTime"));
            event.zone = string(start, L"timeZone");
            event.uid = string(entry, L"iCalUID");
            event.series = string(entry, L"recurringEventId");
            for (const auto &rule: array(entry, L"recurrence")) {
                const std::string line = rule.ValueType() == JsonValueType::String ? winrt::to_string(rule.GetString()) : "";
                if (line.starts_with("RRULE:")) event.rule = text::clean(line.substr(6));
            }
            event.free = string(entry, L"transparency") == "transparent";
            const std::string visibility = string(entry, L"visibility");
            event.secret = visibility == "private" || visibility == "confidential";
            event.link = string(entry, L"hangoutLink");
            const JsonObject reminders = object(entry, L"reminders");
            if (flag(reminders, L"useDefault")) event.alarm = event.allDay ? -1 : defaultAlarm_;
            else each(array(reminders, L"overrides"), [&](const JsonObject &one) {
                const int minutes = int(number(one, L"minutes"));
                if (string(one, L"method") == "popup" && (event.alarm < 0 || minutes < event.alarm)) event.alarm = minutes;
            });
            each(array(entry, L"attendees"), [&](const JsonObject &guest) {
                const std::string status = string(guest, L"responseStatus");
                event.people.push_back({string(guest, L"email"), string(guest, L"displayName"), status == "needsAction" ? "needs-action" : status});
            });
            const JsonObject host = object(entry, L"organizer");
            if (!event.people.empty()) event.organizer = {string(host, L"email"), string(host, L"displayName"), "accepted"};
            return event;
        }

        static JsonObject moment(int64_t time, const std::string &zone, bool wholeDay) {
            JsonObject result;
            const std::string wall = ics::wall(time, wholeDay ? "" : zone);
            if (wholeDay) {
                put(result, L"date", wall.substr(0, 10));
                putNothing(result, L"dateTime"); // or a changed event would have both
            } else {
                put(result, L"dateTime", wall.substr(0, 16) + ":00");
                put(result, L"timeZone", zone);
                putNothing(result, L"date");
            }
            return result;
        }

        static JsonObject eventJson(const ics::Event &old, const ics::Event &event, bool fresh) {
            JsonObject json;
            if (fresh || old.title != event.title) put(json, L"summary", event.title);
            if (fresh || text::trim(old.text) != text::trim(event.text)) put(json, L"description", event.text);
            if (fresh || old.place != event.place) put(json, L"location", event.place);
            if (fresh || old.start != event.start || old.end != event.end || old.allDay != event.allDay || (!event.zone.empty() && old.zone != event.zone)) {
                const std::string zone = event.zone.empty() ? ics::localZone() : event.zone;
                put(json, L"start", moment(event.start, zone, event.allDay));
                put(json, L"end", moment(event.end, zone, event.allDay));
            }
            if (old.rule != event.rule) put(json, L"recurrence", list(event.rule.empty() ? std::vector<std::string>() : std::vector{"RRULE:" + event.rule}, word));
            if (fresh ? !event.people.empty() : !samePeople(old.people, event.people)) {
                put(json, L"attendees", list(event.people, [&](const ics::Person &person) {
                    JsonObject guest;
                    put(guest, L"email", person.address);
                    if (!person.name.empty()) put(guest, L"displayName", person.name);
                    // Who already answered keeps that answer.
                    for (const ics::Person &before: old.people) {
                        if (text::lower(before.address) == text::lower(person.address)) put(guest, L"responseStatus", before.status == "needs-action" ? "needsAction" : before.status);
                    }
                    return guest;
                }));
            }
            if (fresh || old.alarm != event.alarm) {
                JsonObject reminders;
                put(reminders, L"useDefault", false);
                put(reminders, L"overrides", list(event.alarm < 0 ? std::vector<int>() : std::vector{event.alarm}, [](int minutes) {
                    JsonObject one;
                    put(one, L"method", "popup");
                    put(one, L"minutes", minutes);
                    return one;
                }));
                put(json, L"reminders", reminders);
            }
            if (fresh || old.free != event.free) put(json, L"transparency", event.free ? "transparent" : "opaque");
            if (fresh || old.secret != event.secret) put(json, L"visibility", event.secret ? "private" : "default");
            if (event.online && old.link.empty()) {
                JsonObject key, request, conference;
                put(key, L"type", "hangoutsMeet");
                put(request, L"requestId", mime::random(12));
                put(request, L"conferenceSolutionKey", key);
                put(conference, L"createRequest", request);
                put(json, L"conferenceData", conference);
            }
            return json;
        }

        static ics::Task taskOf(const JsonObject &entry) {
            ics::Task task;
            task.title = string(entry, L"title");
            task.text = string(entry, L"notes");
            task.done = string(entry, L"status") == "completed";
            // Google only keeps the date.
            if (const std::string due = string(entry, L"due"); !due.empty()) task.due = ics::midnight(due.substr(0, 10));
            return task;
        }

        static JsonObject taskJson(const ics::Task &task) {
            JsonObject json;
            put(json, L"title", task.title);
            put(json, L"notes", task.text);
            put(json, L"status", task.done ? "completed" : "needsAction");
            if (task.due) put(json, L"due", ics::wall(task.due, "").substr(0, 10) + "T00:00:00.000Z");
            else putNothing(json, L"due");
            return json;
        }

        static ics::Contact contactOf(const JsonObject &entry) {
            ics::Contact contact;
            const auto first = [&](const wchar_t *list, const wchar_t *field) {
                std::string result;
                each(array(entry, list), [&](const JsonObject &one) { if (result.empty()) result = string(one, field); });
                return result;
            };
            contact.name = first(L"names", L"displayName");
            contact.company = first(L"organizations", L"name");
            contact.job = first(L"organizations", L"title");
            contact.address = first(L"addresses", L"formattedValue");
            std::ranges::replace(contact.address, '\n', ' ');
            contact.note = first(L"biographies", L"value");
            each(array(entry, L"birthdays"), [&](const JsonObject &one) {
                const JsonObject date = object(one, L"date");
                char day[32];
                if (!contact.birthday.empty() || !date.HasKey(L"year")) return;
                snprintf(day, sizeof day, "%04d-%02d-%02d", int(number(date, L"year")), int(number(date, L"month")), int(number(date, L"day")));
                contact.birthday = day;
            });
            each(array(entry, L"emailAddresses"), [&](const JsonObject &mail) { contact.emails.push_back(string(mail, L"value")); });
            each(array(entry, L"phoneNumbers"), [&](const JsonObject &phone) { contact.phones.push_back(string(phone, L"value")); });
            return contact;
        }

        // With the names of the fields that are different.
        static std::pair<JsonObject, std::string> contactJson(const ics::Contact &old, const ics::Contact &contact) {
            JsonObject json;
            std::string fields;
            const auto one = [&](const wchar_t *field, const wchar_t *key, const std::vector<std::string> &values) {
                put(json, field, list(values, [&](const std::string &value) {
                    JsonObject item;
                    put(item, key, value);
                    return item;
                }));
                fields += (fields.empty() ? "" : ",") + winrt::to_string(field);
            };
            const auto some = [](const std::string &value) { return value.empty() ? std::vector<std::string>() : std::vector{value}; };
            if (old.name != contact.name) one(L"names", L"unstructuredName", some(contact.name));
            if (old.emails != contact.emails) one(L"emailAddresses", L"value", contact.emails);
            if (old.phones != contact.phones) one(L"phoneNumbers", L"value", contact.phones);
            if (old.address != contact.address) one(L"addresses", L"formattedValue", some(contact.address));
            if (old.note != contact.note) one(L"biographies", L"value", some(contact.note));
            if (old.company != contact.company || old.job != contact.job) {
                one(L"organizations", L"name", some(contact.company + contact.job));
                each(array(json, L"organizations"), [&](const JsonObject &company) {
                    put(company, L"name", contact.company);
                    put(company, L"title", contact.job);
                });
            }
            if (old.birthday != contact.birthday) {
                one(L"birthdays", L"text", some(contact.birthday));
                each(array(json, L"birthdays"), [&](const JsonObject &day) {
                    JsonObject date;
                    put(date, L"year", std::atoi(contact.birthday.substr(0, 4).c_str()));
                    put(date, L"month", std::atoi(contact.birthday.substr(5, 2).c_str()));
                    put(date, L"day", std::atoi(contact.birthday.substr(8, 2).c_str()));
                    put(day, L"date", date);
                });
            }
            return {json, fields};
        }

        int defaultAlarm_ = 10;

        template <class Work>
        void pages(const std::string &address, const wchar_t *list, const Work &work) {
            std::string next;
            for (int count = 0;; ++count) {
                if (count == kMostPages) throw NetError("protocol", "the server keeps sending pages");
                const JsonObject json = get(next.empty() ? address : address + "&pageToken=" + http::escape(next));
                each(array(json, L"defaultReminders"), [&](const JsonObject &one) {
                    if (string(one, L"method") == "popup") defaultAlarm_ = int(number(one, L"minutes", 10));
                });
                each(array(json, list), work);
                next = string(json, L"nextPageToken");
                if (next.empty()) return;
            }
        }
    };
}

std::unique_ptr<Source> openService(HANDLE stop, std::shared_ptr<oauth::Access> access) {
    if (access->provider().name == "microsoft") return std::make_unique<Microsoft>(stop, std::move(access));
    return std::make_unique<Google>(stop, std::move(access));
}
