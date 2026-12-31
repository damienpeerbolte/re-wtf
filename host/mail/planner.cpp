#include "planner.h"

#include "account_sync.h"
#include "contact_files.h"
#include "dav.h"
#include "engine.h"
#include "http.h"
#include "mail_json.h"
#include "mime.h"
#include "outbox.h"
#include "planner_sync.h"
#include "sql.h"
#include "text.h"

#include <winrt/Windows.Foundation.Collections.h>

#include <algorithm>
#include <chrono>
#include <set>

using namespace winrt::Windows::Data::Json;
using sql::Query;

namespace {
    constexpr int64_t kMinute = 60'000, kDay = 24 * 60 * kMinute;
    constexpr int64_t kLinkEvery = 60 * kMinute;
    constexpr size_t kMaxItems = 20'000;

    int64_t now() {
        return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    }

    std::string string(const JsonObject &json, const wchar_t *name) { return winrt::to_string(json.GetNamedString(name, L"")); }
    int64_t number(const JsonObject &json, const wchar_t *name, double without = 0) { return int64_t(json.GetNamedNumber(name, without)); }
    bool flag(const JsonObject &json, const wchar_t *name) { return json.GetNamedBoolean(name, false); }

    std::vector<std::string> strings(const JsonObject &json, const wchar_t *name) {
        std::vector<std::string> result;
        for (const auto &value: json.GetNamedArray(name, JsonArray())) {
            if (const std::string text = text::trim(winrt::to_string(value.GetString())); !text.empty()) result.push_back(text);
        }
        return result;
    }

    std::string listed(const std::vector<std::string> &values) {
        std::string list;
        for (const std::string &value: values) list += (list.empty() ? "" : ",") + text::json(value);
        return "[" + list + "]";
    }

    std::string personJson(const ics::Person &person) {
        return R"({"address":)" + text::json(person.address) + R"(,"name":)" + text::json(person.name) + R"(,"status":)" + text::json(person.status) + "}";
    }

    std::string eventFields(const ics::Event &event, bool whole) {
        std::string people;
        for (const ics::Person &person: event.people) people += (people.empty() ? "" : ",") + personJson(person);
        std::string json = R"("title":)" + text::json(event.title) + R"(,"place":)" + text::json(event.place) + R"(,"start":)" + std::to_string(event.start) +
               R"(,"end":)" + std::to_string(event.end) + R"(,"allDay":)" + text::json(event.allDay) + R"(,"at":)" + std::to_string(event.at) +
               R"(,"repeats":)" + text::json(!event.rule.empty() || !event.series.empty() || event.at != 0) + R"(,"people":[)" + people +
               R"(],"organizer":)" + personJson(event.organizer) + R"(,"alarm":)" + std::to_string(event.alarm) + R"(,"free":)" + text::json(event.free) +
               R"(,"secret":)" + text::json(event.secret) + R"(,"cancelled":)" + text::json(event.cancelled) + R"(,"link":)" + text::json(event.link);
        if (whole) json += R"(,"text":)" + text::json(event.text) + R"(,"zone":)" + text::json(event.zone) + R"(,"rule":)" + text::json(event.rule);
        return json;
    }

    ics::Event eventFrom(const JsonObject &json) {
        ics::Event event;
        event.title = string(json, L"title");
        event.place = string(json, L"place");
        event.text = string(json, L"text");
        event.start = number(json, L"start");
        event.end = std::max(number(json, L"end"), event.start);
        event.allDay = flag(json, L"allDay");
        event.zone = string(json, L"zone");
        event.rule = string(json, L"rule");
        event.alarm = int(number(json, L"alarm", -1));
        event.free = flag(json, L"free");
        event.secret = flag(json, L"secret");
        event.link = string(json, L"link");
        event.online = flag(json, L"online");
        for (const auto &entry: json.GetNamedArray(L"people", JsonArray())) {
            const JsonObject person = entry.GetObject();
            event.people.push_back({text::trim(string(person, L"address")), string(person, L"name"), "needs-action"});
        }
        return event;
    }

    ics::Task taskFrom(const JsonObject &json) {
        return {string(json, L"title"), string(json, L"text"), number(json, L"due"), flag(json, L"done"), flag(json, L"starred"), string(json, L"rule")};
    }

    ics::Contact contactFrom(const JsonObject &json) {
        return {string(json, L"name"), string(json, L"company"), strings(json, L"emails"), strings(json, L"phones"), string(json, L"job"),
                string(json, L"address"), string(json, L"birthday"), string(json, L"note"), string(json, L"photo"), strings(json, L"groups")};
    }
}

Planner::Planner(Engine &engine) : engine_(engine) {
    thread_ = std::thread([this] { run(); });
}

Planner::~Planner() { stop(); }

void Planner::stop() {
    {
        std::lock_guard lock(mutex_);
        stopping_ = true;
    }
    changed_.notify_all();
    if (thread_.joinable()) thread_.join();
}

bool Planner::knows(const std::string &query) { return query.starts_with("planner/"); }

std::string Planner::answer(const std::string &name, const JsonObject &request, const Finish &finish) {
    Store &store = engine_.store_;
    if (name == "planner/load") return load(number(request, L"from"), number(request, L"to"));
    if (name == "planner/item") return item(number(request, L"id"), number(request, L"at"));
    if (name == "planner/zones") return R"({"zones":)" + listed(ics::zones()) + R"(,"local":)" + text::json(ics::localZone()) + "}";
    if (name == "planner/save") return save(request, finish), "";
    if (name == "planner/remove") return remove(request, finish), "";
    if (name == "planner/respond") return respond(request, finish), "";
    if (name == "planner/invitation") return invitation(request, finish, false), "";
    if (name == "planner/accept") return invitation(request, finish, true), "";
    if (name == "planner/subscribe") return subscribe(request, finish), "";
    if (name == "planner/reminders") {
        std::lock_guard lock(mutex_);
        return told_.empty() ? R"({"items":[]})" : told_;
    }
    if (name == "planner/snooze") { // until 0: never again
        const auto held = store.hold();
        Query(store.database(), "INSERT OR REPLACE INTO alarms SELECT id, ?2, ?3 FROM items WHERE id = ?1")
            .with(number(request, L"id"), number(request, L"at"), number(request, L"until")).run();
        wakeUp();
        return "{}";
    }
    if (name == "planner/collection") {
        const std::string kind = string(request, L"kind"), title = text::clean(string(request, L"name")), color = string(request, L"color");
        if (kind != "calendar" && kind != "contacts" && kind != "tasks") throw NetError("failed", "unknown kind");
        const int64_t id = number(request, L"id"), account = number(request, L"account");
        if (id) {
            const Collection collection = collectionOf(request, L"id");
            if (collection.account) throw NetError("denied", "the server keeps this one");
            const auto held = store.hold();
            if (flag(request, L"remove")) Query(store.database(), "DELETE FROM collections WHERE id = ?").with(id).run();
            else Query(store.database(), "UPDATE collections SET name = ?, color = ? WHERE id = ?").with(title, color, id).run();
            engine_.planned(0);
            return "{}";
        }
        if (!account) {
            const int64_t added = store.addCollection(kind, "", title, color);
            engine_.planned(0);
            return R"({"id":)" + std::to_string(added) + "}";
        }
        const auto sync = engine_.planners_.find(account);
        if (sync == engine_.planners_.end()) throw NetError("offline", "the account is not running");
        sync->second->urgent(kind, [=](Source &source) {
            source.createCollection(kind, title);
            finish(true, "{}");
        }, [=](const NetError &error) { finish(false, Engine::failure(error)); });
        return "";
    }
    if (name == "planner/import") {
        const std::string data = string(request, L"data");
        const Collection collection = collectionOf(request);
        std::vector<std::string> items = data.find("BEGIN:V") != std::string::npos ? ics::items(data) : contactFiles::read(data);
        const std::string kind = collection.kind == "calendar" ? "event" : collection.kind == "tasks" ? "task" : "contact";
        std::erase_if(items, [&](const std::string &one) { return ics::kind(one) != kind; });
        if (items.empty()) throw NetError("format", "nothing in it fits here");
        if (items.size() > kMaxItems) throw NetError("tooLarge", std::to_string(items.size()));
        take(collection, items, finish);
        return "";
    }
    if (name == "planner/export") {
        std::vector<std::string> items;
        std::string kind = "event", title;
        if (const int64_t id = number(request, L"id")) {
            const auto one = store.planItem(id);
            if (!one) throw NetError("gone", "it no longer exists");
            items.push_back(one->data);
            kind = one->kind;
            title = kind == "event" ? ics::event(one->data).title : kind == "task" ? ics::task(one->data).title : ics::contact(one->data).name;
        } else {
            const Collection collection = collectionOf(request);
            kind = collection.kind == "calendar" ? "event" : collection.kind == "tasks" ? "task" : "contact";
            title = collection.name;
            for (const PlanItem &one: store.allItems(collection.id)) if (one.kind == kind) items.push_back(one.data);
        }
        const bool csv = flag(request, L"csv") && kind == "contact";
        return R"({"name":)" + text::json(title.empty() ? "rewtf" : title) + R"(,"extension":)" + text::json(csv ? "csv" : kind == "contact" ? "vcf" : "ics") +
               R"(,"data":)" + text::json(csv ? contactFiles::write(items) : ics::join(items, kind == "contact")) + "}";
    }
    if (name == "planner/absence") {
        const auto sync = engine_.planners_.find(number(request, L"account"));
        if (sync == engine_.planners_.end()) throw NetError("offline", "the account is not running");
        const Source::Absence absence{string(request, L"text"), number(request, L"from"), number(request, L"until")};
        sync->second->urgent("", [=](Source &source) {
            source.setAbsence(absence);
            finish(true, "{}");
        }, [=](const NetError &error) { finish(false, Engine::failure(error)); });
        return "";
    }
    if (name == "planner/filters" || name == "planner/filterAdd" || name == "planner/filterRemove" || name == "planner/senders" ||
        name == "planner/rooms" || name == "planner/recall") {
        int64_t account = number(request, L"account");
        std::string messageId;
        if (name == "planner/recall") {
            const auto mail = engine_.store_.mail(number(request, L"mail"));
            if (!mail) throw NetError("gone", "the mail is gone");
            account = mail->account;
            messageId = mail->messageId;
        }
        const auto sync = engine_.planners_.find(account);
        if (sync == engine_.planners_.end()) throw NetError("offline", "the account is not running");
        const Source::Filter filter{string(request, L"id"), string(request, L"from"), string(request, L"to"), string(request, L"subject"),
                                    string(request, L"words"), "", flag(request, L"attachment"), strings(request, L"add"), strings(request, L"remove")};
        sync->second->urgent("", [=](Source &source) {
            const auto join = [](const auto &values, const auto &make) {
                std::string result;
                for (const auto &value: values) result += (result.empty() ? "" : ",") + make(value);
                return "[" + result + "]";
            };
            const auto named = [](const Source::Named &one) { return R"({"id":)" + text::json(one.id) + R"(,"name":)" + text::json(one.name) + "}"; };
            const auto word = [](const std::string &one) { return text::json(one); };
            std::string result = "{}";
            if (name == "planner/recall") source.recall(messageId);
            if (name == "planner/filterAdd") source.addFilter(filter);
            if (name == "planner/filterRemove") source.removeFilter(filter.id);
            if (name == "planner/senders") result = R"({"items":)" + join(source.senders(), named) + "}";
            if (name == "planner/rooms") {
                result = R"({"items":)" + join(source.rooms(), [](const Source::Room &room) {
                    return R"({"name":)" + text::json(room.name) + R"(,"address":)" + text::json(room.address) + R"(,"building":)" +
                           text::json(room.building) + R"(,"seats":)" + std::to_string(room.seats) + "}";
                }) + "}";
            }
            if (name == "planner/filters") {
                result = R"({"filters":)" + join(source.filters(), [&](const Source::Filter &one) {
                    return R"({"id":)" + text::json(one.id) + R"(,"from":)" + text::json(one.from) + R"(,"to":)" + text::json(one.to) +
                           R"(,"subject":)" + text::json(one.subject) + R"(,"words":)" + text::json(one.words) + R"(,"forward":)" +
                           text::json(one.forward) + R"(,"attachment":)" + text::json(one.attachment) + R"(,"add":)" + join(one.add, word) +
                           R"(,"remove":)" + join(one.remove, word) + "}";
                }) + R"(,"labels":)" + join(source.labels(), named) + "}";
            }
            finish(true, result);
        }, [=](const NetError &error) { finish(false, Engine::failure(error)); });
        return "";
    }
    if (name == "planner/busy" || name == "planner/search") {
        const auto sync = engine_.planners_.find(number(request, L"account"));
        if (sync == engine_.planners_.end()) throw NetError("offline", "the account is not running");
        const bool busy = name == "planner/busy";
        const std::vector<std::string> addresses = strings(request, L"addresses");
        const int64_t from = number(request, L"from"), to = number(request, L"to");
        const std::string what = string(request, L"text");
        sync->second->urgent("", [=](Source &source) {
            std::string list;
            if (busy) {
                for (const Source::Busy &one: source.busy(addresses, from, to)) {
                    std::string times;
                    for (const auto &[start, end]: one.times) times += (times.empty() ? "[" : ",[") + std::to_string(start) + "," + std::to_string(end) + "]";
                    list += (list.empty() ? "" : ",") + (R"({"address":)" + text::json(one.address)) + R"(,"known":)" + text::json(one.known) + R"(,"times":[)" + times + "]}";
                }
            } else {
                for (const Source::Found &one: source.search(what)) {
                    list += (list.empty() ? "" : ",") + (R"({"name":)" + text::json(one.name)) + R"(,"address":)" + text::json(one.address) + R"(,"job":)" +
                            text::json(one.job) + R"(,"phone":)" + text::json(one.phone) + "}";
                }
            }
            finish(true, R"({"items":[)" + list + "]}");
        }, [=](const NetError &error) { finish(false, Engine::failure(error)); });
        return "";
    }
    throw NetError("failed", "unknown request " + name);
}

std::string Planner::load(int64_t from, int64_t to) {
    Store &store = engine_.store_;
    std::string collections, events, tasks, contacts, statuses;
    const auto append = [](std::string &list, const std::string &item) { list += (list.empty() ? "" : ",") + item; };
    const auto start = [](const PlanItem &item) {
        return R"({"id":)" + std::to_string(item.id) + R"(,"collection":)" + std::to_string(item.collection) + ",";
    };
    std::vector<int64_t> owners = {0};
    std::map<int64_t, std::string> services;
    for (const auto &[id, sync]: engine_.planners_) {
        append(statuses, sync->status());
        owners.push_back(id);
    }
    for (const AccountRow &row: store.accounts()) {
        const AccountConfig config = AccountConfig::parse(row.config);
        services[row.id] = config.signIn ? config.signIn->name : "dav";
    }
    for (const int64_t owner: owners) {
        for (const Collection &entry: store.collections(owner)) {
            append(collections, R"({"id":)" + std::to_string(entry.id) + R"(,"account":)" + std::to_string(owner) + R"(,"kind":)" + text::json(entry.kind) +
                                R"(,"name":)" + text::json(entry.name) + R"(,"color":)" + text::json(entry.color) + R"(,"service":)" +
                                text::json(owner ? services[owner] : entry.remote.empty() ? "local" : "link") +
                                R"(,"problem":)" + text::json(!owner && !entry.remote.empty() && entry.version.starts_with("!") ? entry.version.substr(1) : "") + "}");
        }
    }
    for (const PlanItem &item: store.items("event", from, to)) {
        for (const ics::Event &event: ics::events(item.data, from, to)) append(events, start(item) + eventFields(event, false) + "}");
    }
    for (const PlanItem &item: store.items("task", from, to)) {
        const ics::Task task = ics::task(item.data);
        append(tasks, start(item) + R"("title":)" + text::json(task.title) + R"(,"text":)" + text::json(task.text) + R"(,"due":)" + std::to_string(task.due) +
                      R"(,"done":)" + text::json(task.done) + R"(,"starred":)" + text::json(task.starred) + R"(,"rule":)" + text::json(task.rule) + "}");
    }
    for (const PlanItem &item: store.items("contact", from, to)) {
        const ics::Contact contact = ics::contact(item.data);
        append(contacts, start(item) + R"("name":)" + text::json(contact.name) + R"(,"company":)" + text::json(contact.company) + R"(,"emails":)" +
                         listed(contact.emails) + R"(,"phones":)" + listed(contact.phones) + R"(,"job":)" + text::json(contact.job) + R"(,"address":)" +
                         text::json(contact.address) + R"(,"birthday":)" + text::json(contact.birthday) + R"(,"note":)" + text::json(contact.note) +
                         R"(,"photo":)" + text::json(contact.photo) + R"(,"groups":)" + listed(contact.groups) + "}");
    }
    return R"({"collections":[)" + collections + R"(],"events":[)" + events + R"(],"tasks":[)" + tasks + R"(],"contacts":[)" + contacts +
           R"(],"statuses":[)" + statuses + "]}";
}

std::string Planner::item(int64_t id, int64_t at) {
    const auto found = engine_.store_.planItem(id);
    if (!found || found->kind != "event") throw NetError("gone", "it no longer exists");
    ics::Event event = ics::event(found->data);
    const std::string rule = event.rule;
    if (at) {
        for (const ics::Event &one: ics::events(found->data, at - 366 * kDay, at + 366 * kDay)) if (one.at == at) event = one;
        event.rule = rule;
    }
    const auto collection = engine_.store_.collection(found->collection);
    return R"({"id":)" + std::to_string(id) + R"(,"collection":)" + std::to_string(found->collection) + R"(,"mine":)" +
           text::json(event.people.empty() || isMe(collection ? collection->account : 0, event.organizer.address)) + "," + eventFields(event, true) + "}";
}

Collection Planner::collectionOf(const JsonObject &request, const wchar_t *name) {
    const auto found = engine_.store_.collection(number(request, name));
    if (!found) throw NetError("gone", "it no longer exists");
    return *found;
}

// ---- Changing ----

void Planner::at(const Collection &collection, const Work &work, const Finish &finish) {
    if (!collection.account) {
        if (!collection.remote.empty()) throw NetError("denied", "a calendar behind a link can only be read");
        const int64_t id = work(nullptr);
        engine_.planned(0);
        return finish(true, R"({"id":)" + std::to_string(id) + "}");
    }
    const auto sync = engine_.planners_.find(collection.account);
    if (sync == engine_.planners_.end()) throw NetError("offline", "the account is not running");
    sync->second->urgent(collection.kind, [=, this](Source &source) {
        const int64_t id = work(&source);
        engine_.planned(collection.account);
        finish(true, R"({"id":)" + std::to_string(id) + "}");
    }, [=](const NetError &error) { finish(false, Engine::failure(error)); });
}

int64_t Planner::keep(const Collection &collection, PlanItem item) {
    if (!PlannerSync::measure(item)) return 0;
    engine_.store_.putItems(collection.id, {item}, {});
    return engine_.store_.planItemId(collection.id, item.remote);
}

int64_t Planner::create(Source *source, const Collection &collection, const std::string &data) {
    if (!source) {
        PlanItem item;
        item.remote = mime::random(16);
        item.data = data;
        return keep(collection, item);
    }
    const PlanItem made = source->create(collection, data);
    // A service gives every one of a series by itself; those come with the next fetch.
    if (made.kind.empty() && collection.kind == "calendar" && !ics::event(made.data).rule.empty() && !dynamic_cast<Dav *>(source)) return 0;
    return keep(collection, made);
}

int64_t Planner::change(Source *source, const Collection &collection, const PlanItem &old, const std::string &data, bool all) {
    PlanItem next = old;
    if (source) next = source->change(collection, old, data, all);
    else next.data = data;
    next.remote = old.remote;
    return keep(collection, next);
}

void Planner::drop(Source *source, const Collection &collection, const PlanItem &old, bool all) {
    if (source) source->remove(collection, old, all);
    engine_.store_.putItems(collection.id, {}, {old.remote});
}

void Planner::save(const JsonObject &request, const Finish &finish) {
    const Collection collection = collectionOf(request);
    const int64_t id = number(request, L"id"), at = number(request, L"at");
    const bool all = string(request, L"scope") != "one";
    std::optional<PlanItem> old;
    if (id && !(old = engine_.store_.planItem(id))) throw NetError("gone", "it no longer exists");
    // To another calendar or list: a new one there, then the old one goes.
    if (old && old->collection != collection.id) {
        const auto from = engine_.store_.collection(old->collection);
        if (!from) throw NetError("gone", "it no longer exists");
        JsonObject fresh = JsonObject::Parse(request.Stringify());
        fresh.SetNamedValue(L"id", JsonValue::CreateNumberValue(0));
        return save(fresh, [=, this](bool ok, const std::string &json) {
            if (!ok) return finish(ok, json);
            engine_.post(engine_.quick_, [=, this] {
                try {
                    this->at(*from, [=, this](Source *source) { return drop(source, *from, *old, true), 0; }, [=](bool done, const std::string &problem) {
                        finish(done, done ? json : problem);
                    });
                } catch (const NetError &error) {
                    finish(false, Engine::failure(error));
                }
            });
        });
    }
    const std::string before = old ? old->data : "";
    if (request.HasKey(L"task")) {
        ics::Task task = taskFrom(request.GetNamedObject(L"task"));
        // Finishing a repeating task moves it to its next date; Microsoft does that itself.
        const bool service = collection.account && engine_.planners_.contains(collection.account) && engine_.planners_.at(collection.account)->service();
        if (task.done && !task.rule.empty() && !service) {
            if (const int64_t next = ics::nextDue(task)) task.due = next, task.done = false;
        }
        const std::string data = ics::change(before, task);
        return this->at(collection, [=, this](Source *source) { return old ? change(source, collection, *old, data, false) : create(source, collection, data); }, finish);
    }
    if (request.HasKey(L"contact")) {
        const std::string data = ics::change(before, contactFrom(request.GetNamedObject(L"contact")));
        return this->at(collection, [=, this](Source *source) { return old ? change(source, collection, *old, data, false) : create(source, collection, data); }, finish);
    }

    ics::Event event = eventFrom(request.GetNamedObject(L"event"));
    const ics::Event was = old ? ics::event(before) : ics::Event();
    event.at = at;
    if (!event.people.empty()) event.organizer = was.organizer.address.empty() ? ics::Person{addressOf(collection.account), "", "accepted"} : was.organizer;
    const bool service = collection.account && engine_.planners_.contains(collection.account) && engine_.planners_.at(collection.account)->service();
    std::string data;
    if (old && service) {
        event.series = was.series;
        event.uid = was.uid;
        data = ics::write(event);
    } else {
        data = old ? ics::change(before, event, all ? ics::Scope::all : ics::Scope::one) : ics::write(event);
    }
    const bool mine = event.organizer.address.empty() || isMe(collection.account, event.organizer.address);
    // Invitations go by mail only when the server does not send them itself.
    const JsonObject words = request.GetNamedObject(L"words", JsonObject());
    std::vector<Letter> letters;
    if (mine && words.HasKey(L"subject")) {
        const int64_t which = all ? 0 : at;
        std::vector<ics::Person> guests, out;
        for (const ics::Person &person: event.people) if (!isMe(collection.account, person.address)) guests.push_back(person);
        for (const ics::Person &person: was.people) {
            const bool stays = std::ranges::any_of(event.people, [&](const ics::Person &one) { return text::lower(one.address) == text::lower(person.address); });
            if (!stays && !isMe(collection.account, person.address)) out.push_back(person);
        }
        if (!guests.empty()) letters.push_back({"REQUEST", ics::message(data, "REQUEST", which), string(words, L"subject"), string(words, L"text"), guests});
        if (!out.empty()) letters.push_back({"CANCEL", ics::message(before, "CANCEL", which), string(words, L"cancelled"), string(words, L"text"), out});
    }
    this->at(collection, [=, this](Source *source) {
        const int64_t kept = old ? change(source, collection, *old, data, all) : create(source, collection, data);
        if (!letters.empty() && (!source || !source->tellsGuests(collection))) for (const Letter &letter: letters) send(collection.account, letter);
        return kept;
    }, finish);
}

void Planner::remove(const JsonObject &request, const Finish &finish) {
    const auto old = engine_.store_.planItem(number(request, L"id"));
    if (!old) throw NetError("gone", "it no longer exists");
    const auto found = engine_.store_.collection(old->collection);
    if (!found) throw NetError("gone", "it no longer exists");
    const Collection collection = *found;
    const int64_t at = number(request, L"at");
    const bool all = string(request, L"scope") != "one";
    const bool service = collection.account && engine_.planners_.contains(collection.account) && engine_.planners_.at(collection.account)->service();
    std::optional<Letter> letter;
    const JsonObject words = request.GetNamedObject(L"words", JsonObject());
    if (old->kind == "event" && words.HasKey(L"cancelled")) {
        const ics::Event event = ics::event(old->data);
        Letter one{"CANCEL", ics::message(old->data, "CANCEL", all ? 0 : at), string(words, L"cancelled"), string(words, L"text"), {}};
        for (const ics::Person &person: event.people) if (!isMe(collection.account, person.address)) one.to.push_back(person);
        if (!one.to.empty() && isMe(collection.account, event.organizer.address)) letter = one;
    }
    const std::string rest = !all && at && !service ? ics::without(old->data, at) : "";
    this->at(collection, [=, this](Source *source) {
        if (rest.empty()) drop(source, collection, *old, all);
        else change(source, collection, *old, rest, true);
        if (letter && (!source || !source->tellsGuests(collection))) send(collection.account, *letter);
        return 0;
    }, finish);
}

void Planner::take(const Collection &collection, const std::vector<std::string> &items, const Finish &finish) {
    at(collection, [=, this](Source *source) {
        int64_t done = 0;
        if (!source) {
            std::set<std::string> known;
            for (const PlanItem &one: engine_.store_.allItems(collection.id)) if (one.kind == "event") known.insert(ics::event(one.data).uid);
            std::vector<PlanItem> fresh;
            for (const std::string &data: items) {
                PlanItem item;
                item.data = data;
                // A file that was already read adds nothing new.
                const std::string uid = collection.kind == "calendar" ? ics::event(data).uid : "";
                if (!uid.empty() && !known.insert(uid).second) continue;
                item.remote = mime::random(16);
                if (PlannerSync::measure(item)) fresh.push_back(std::move(item));
            }
            engine_.store_.putItems(collection.id, fresh, {});
            return int64_t(fresh.size());
        }
        for (const std::string &data: items) {
            try {
                std::string own = data;
                if (collection.kind == "calendar" && !ics::event(data).people.empty()) {
                    // Reading a file must not invite people again.
                    ics::Event event = ics::event(data);
                    event.people.clear();
                    own = ics::change(data, event, ics::Scope::all);
                }
                create(source, collection, own);
                ++done;
            } catch (const NetError &error) {
                if (error.code != "changed") throw; // it was already there
            }
        }
        return done;
    }, finish);
}

// ---- Invitations ----

std::string Planner::addressOf(int64_t account) {
    for (const AccountRow &row: engine_.store_.accounts()) if (!account || row.id == account) return AccountConfig::parse(row.config).address;
    return {};
}

bool Planner::isMe(int64_t account, const std::string &address) {
    if (address.empty()) return false;
    if (account) return engine_.outbox_->mayUse(account, address);
    return std::ranges::any_of(engine_.store_.accounts(), [&](const AccountRow &row) { return engine_.outbox_->mayUse(row.id, address); });
}

void Planner::send(int64_t account, const Letter &letter) {
    if (!account) {
        const auto accounts = engine_.store_.accounts();
        if (accounts.empty()) return;
        account = accounts[0].id;
    }
    std::string to;
    for (const ics::Person &person: letter.to) {
        to += (to.empty() ? "" : ",") + (R"({"address":)" + text::json(person.address)) + R"(,"name":)" + text::json(person.name) + "}";
    }
    const std::string content = R"({"from":{"name":"","address":)" + text::json(addressOf(account)) + R"(},"to":[)" + to + R"(],"subject":)" + text::json(letter.subject) +
                                       R"(,"text":)" + text::json(letter.text) + R"(,"plain":true,"calendar":)" + text::json(letter.calendar) + R"(,"method":)" +
                                       text::json(letter.method) + "}";
    engine_.post(engine_.quick_, [this, account, content] {
        try {
            engine_.outbox_->send(account, content, now());
        } catch (const std::exception &) { // the account is gone by now
        }
    });
}

std::optional<PlanItem> Planner::byUid(int64_t account, const std::string &uid) {
    if (uid.empty()) return std::nullopt;
    for (const int64_t owner: {account, int64_t(0)}) {
        for (const Collection &collection: engine_.store_.collections(owner)) {
            if (collection.kind != "calendar" || (!owner && !collection.remote.empty())) continue;
            for (PlanItem &item: engine_.store_.allItems(collection.id)) {
                if (item.kind == "event" && item.data.find(uid.substr(0, 40)) != std::string::npos && ics::event(item.data).uid == uid) return item;
            }
        }
    }
    return std::nullopt;
}

void Planner::respond(const JsonObject &request, const Finish &finish) {
    const auto old = engine_.store_.planItem(number(request, L"id"));
    const auto found = old ? engine_.store_.collection(old->collection) : std::nullopt;
    if (!found) throw NetError("gone", "it no longer exists");
    const Collection collection = *found;
    const std::string status = string(request, L"status"), comment = string(request, L"comment");
    const bool all = string(request, L"scope") != "one";
    const int64_t at = all ? 0 : number(request, L"at");
    const ics::Event event = ics::event(old->data);
    std::string me = addressOf(collection.account);
    for (const ics::Person &person: event.people) if (isMe(collection.account, person.address)) me = person.address;
    const std::string next = ics::answered(old->data, me, status, at);
    const JsonObject words = request.GetNamedObject(L"words", JsonObject());
    const Letter letter{"REPLY", ics::message(next, "REPLY", at, {me, "", status}), string(words, L"subject"), string(words, L"text") + comment, {event.organizer}};
    this->at(collection, [=, this](Source *source) {
        if (source && source->respond(collection, *old, status, comment, all)) return old->id;
        const int64_t kept = change(source, collection, *old, next, true);
        if (!letter.to[0].address.empty() && (!source || !source->tellsGuests(collection))) send(collection.account, letter);
        return kept;
    }, finish);
}

std::string Planner::shown(const Mail &mail, const std::string &data) {
    const std::vector<std::string> parts = ics::items(data);
    if (parts.empty() || ics::kind(parts[0]) != "event") throw NetError("format", "there is no appointment in it");
    const ics::Event event = ics::event(parts[0]);
    const auto known = byUid(mail.account, event.uid);
    std::string me, status = "needs-action";
    const ics::Event current = known ? ics::event(known->data) : event;
    for (const ics::Person &person: current.people) if (isMe(mail.account, person.address)) me = person.address, status = person.status;
    return R"({"method":)" + text::json(ics::method(data)) + R"(,"me":)" + text::json(me) + R"(,"status":)" + text::json(status) + R"(,"item":)" +
           std::to_string(known ? known->id : 0) + R"(,"newer":)" + text::json(known && ics::sequence(known->data) > ics::sequence(parts[0])) +
           R"(,"event":{"id":0,"collection":)" + std::to_string(known ? known->collection : 0) + "," + eventFields(event, true) + "}}";
}

// Reads the invitation in a mail; answered also does something with it.
void Planner::invitation(const JsonObject &request, const Finish &finish, bool answered) {
    const auto mail = engine_.store_.mail(number(request, L"mail"));
    if (!mail) throw NetError("gone", "the mail no longer exists");
    int64_t part = 0;
    for (const Attachment &one: engine_.store_.attachments(mail->id)) {
        const std::string type = text::lower(one.part.mime);
        if (type.starts_with("text/calendar") || (!part && type == "application/ics")) part = one.id;
    }
    if (!part) throw NetError("format", "there is no appointment in it");
    const JsonObject wish = JsonObject::Parse(request.Stringify());
    engine_.file(part, [=, this](bool ok, const std::string &code, const Engine::File &file) {
        if (!ok) return finish(false, Engine::failure(NetError(code, "")));
        engine_.post(engine_.quick_, [=, this] {
            try {
                if (!answered) {
                    // Someone answered an invitation of the user: only when that person also sent the mail, and was invited.
                    if (ics::method(file.data) == "REPLY") {
                        const ics::Event reply = ics::event(file.data);
                        const auto mine = byUid(mail->account, reply.uid);
                        if (mine && reply.people.size() == 1 && text::lower(reply.people[0].address) == text::lower(mail->fromAddress)) {
                            const Collection collection = *engine_.store_.collection(mine->collection);
                            const std::string next = ics::answered(mine->data, reply.people[0].address, reply.people[0].status, reply.at);
                            const ics::Event event = ics::event(mine->data);
                            const bool different = isMe(mail->account, event.organizer.address) && std::ranges::any_of(event.people, [&](const ics::Person &person) {
                                return text::lower(person.address) == text::lower(reply.people[0].address) && person.status != reply.people[0].status;
                            });
                            const bool service = collection.account && engine_.planners_.contains(collection.account) && engine_.planners_.at(collection.account)->service();
                            if (different && !service) {
                                this->at(collection, [=, this](Source *source) { return change(source, collection, *mine, next, true); }, [](bool, const std::string &) {});
                            }
                        }
                    }
                    return finish(true, shown(*mail, file.data));
                }
                const std::string data = ics::items(file.data).at(0), status = string(wish, L"status");
                const ics::Event event = ics::event(data);
                const auto known = byUid(mail->account, event.uid);
                if (status == "remove") { // it was called off
                    if (!known) return finish(true, "{}");
                    wish.SetNamedValue(L"id", JsonValue::CreateNumberValue(double(known->id)));
                    if (event.at) wish.SetNamedValue(L"scope", JsonValue::CreateStringValue(L"one"));
                    wish.SetNamedValue(L"at", JsonValue::CreateNumberValue(double(event.at)));
                    return remove(wish, finish);
                }
                std::string me = addressOf(mail->account);
                for (const ics::Person &person: event.people) if (isMe(mail->account, person.address)) me = person.address;
                const JsonObject words = wish.GetNamedObject(L"words", JsonObject());
                if (status == "counter") {
                    ics::Event proposed = event;
                    proposed.start = number(wish, L"start");
                    proposed.end = number(wish, L"end");
                    send(mail->account, {"COUNTER", ics::message(data, "COUNTER", event.at, {me, "", "tentative"}, proposed), string(words, L"subject"), string(words, L"text"),
                                         {event.organizer}});
                    return finish(true, "{}");
                }
                if (known && ics::sequence(known->data) >= ics::sequence(data)) {
                    wish.SetNamedValue(L"id", JsonValue::CreateNumberValue(double(known->id)));
                    return respond(wish, finish);
                }
                const Collection collection = known ? *engine_.store_.collection(known->collection) : collectionOf(wish);
                const std::string next = ics::answered(data, me, status, 0);
                const Letter letter{"REPLY", ics::message(next, "REPLY", 0, {me, "", status}), string(words, L"subject"),
                                    string(words, L"text") + string(wish, L"comment"), {event.organizer}};
                const bool service = collection.account && engine_.planners_.contains(collection.account) && engine_.planners_.at(collection.account)->service();
                std::string kept = next;
                if (service) {
                    // As an own appointment, or the service would invite everyone again.
                    ics::Event own = event;
                    own.people.clear();
                    own.organizer = {};
                    kept = ics::write(own);
                }
                this->at(collection, [=, this](Source *source) {
                    int64_t id = 0;
                    if (known) id = change(source, collection, *known, kept, true);
                    else if (status != "declined") id = create(source, collection, kept);
                    if (service || !source || !source->tellsGuests(collection) || !id) send(mail->account, letter);
                    return id;
                }, finish);
            } catch (const NetError &error) {
                finish(false, Engine::failure(error));
            } catch (const std::exception &error) {
                finish(false, Engine::failure(NetError("format", error.what())));
            }
        });
    });
}

// ---- Calendars behind a link ----

void Planner::subscribe(const JsonObject &request, const Finish &finish) {
    std::string link = text::trim(string(request, L"url"));
    if (text::startsWithNoCase(link, "webcal://")) link = "https://" + link.substr(9);
    if (text::startsWithNoCase(link, "webcals://")) link = "https://" + link.substr(10);
    const std::string title = text::clean(string(request, L"name")), color = string(request, L"color");
    engine_.post(engine_.web_, [=, this] {
        try {
            const Url url = Url::parse(link);
            const int64_t id = engine_.store_.addCollection("calendar", url.text(), title.empty() ? url.host : title, color);
            fetchLink(*engine_.store_.collection(id));
            const Collection collection = *engine_.store_.collection(id);
            if (collection.version.starts_with("!")) {
                const auto held = engine_.store_.hold();
                Query(engine_.store_.database(), "DELETE FROM collections WHERE id = ?").with(id).run();
                return finish(false, Engine::failure(NetError(collection.version.substr(1), url.host)));
            }
            finish(true, R"({"id":)" + std::to_string(id) + "}");
        } catch (const NetError &error) {
            finish(false, Engine::failure(error));
        } catch (const std::exception &error) {
            finish(false, Engine::failure(NetError("failed", error.what())));
        }
    });
}

void Planner::refreshLinks() {
    engine_.post(engine_.web_, [this] {
        for (const Collection &one: engine_.store_.collections(0)) if (!one.remote.empty()) fetchLink(one);
    });
}

// What went wrong is kept as the version, with an exclamation mark.
void Planner::fetchLink(const Collection &collection) {
    std::string problem;
    try {
        Http http(engine_.stop_);
        Url url = Url::parse(collection.remote);
        HttpReply reply;
        for (int step = 0;; ++step) {
            reply = http.send("GET", url, {{"Accept", "text/calendar"}});
            if (reply.status < 301 || reply.status > 308 || reply.status == 304) break;
            const Url next = url.resolve(reply.headers["location"]);
            if (step == 5) throw NetError("server", "too many redirects");
            if (url.secure && !next.secure) throw NetError("insecure", "the server refers to an unencrypted address");
            url = next;
        }
        if (reply.status != 200) throw NetError(reply.status == 404 || reply.status == 410 ? "gone" : "server", std::to_string(reply.status));
        if (reply.body.find("BEGIN:VCALENDAR") == std::string::npos) throw NetError("format", "this is no calendar");
        std::vector<PlanItem> changed;
        std::map<std::string, std::string> known = engine_.store_.knownItems(collection.id);
        for (const std::string &data: ics::items(reply.body)) {
            if (changed.size() >= kMaxItems) break;
            PlanItem item;
            item.data = data;
            if (!PlannerSync::measure(item) || item.kind != "event") continue;
            item.remote = ics::event(data).uid;
            item.etag = std::to_string(std::hash<std::string>()(data));
            const auto had = known.find(item.remote);
            const bool same = had != known.end() && had->second == item.etag;
            if (had != known.end()) known.erase(had);
            if (!same) changed.push_back(std::move(item));
        }
        std::vector<std::string> gone;
        for (const auto &[remote, etag]: known) gone.push_back(remote);
        if (!changed.empty() || !gone.empty()) {
            engine_.store_.putItems(collection.id, changed, gone);
            engine_.planned(0);
        }
    } catch (const NetError &error) {
        problem = "!" + error.code;
    } catch (const std::exception &) {
        problem = "!format";
    }
    if (collection.version != problem) {
        engine_.store_.setVersion(collection.id, problem);
        engine_.planned(0);
    }
}

// ---- Reminders ----

void Planner::wakeUp() {
    {
        std::lock_guard lock(mutex_);
        again_ = true;
    }
    changed_.notify_all();
}

// What is due now; next_ becomes the first moment after that.
std::string Planner::reminders() {
    Store &store = engine_.store_;
    const int64_t moment = now();
    std::map<std::pair<int64_t, int64_t>, int64_t> done;
    {
        const auto held = store.hold();
        // What was over long ago does not have to be remembered.
        Query(store.database(), "DELETE FROM alarms WHERE at < ? AND again < ?").with(moment - 60 * kDay, moment - 60 * kDay).run();
        Query row(store.database(), "SELECT item, at, again FROM alarms");
        while (row.next()) done[{row.number(0), row.number(1)}] = row.number(2);
    }
    int64_t next = moment + 60 * kMinute;
    std::string list;
    for (const PlanItem &item: store.items("event", moment - kDay, moment + 29 * kDay)) {
        if (item.data.find("VALARM") == std::string::npos) continue;
        for (const ics::Event &event: ics::events(item.data, moment - kDay, moment + 29 * kDay)) {
            if (event.alarm < 0 || event.cancelled) continue;
            const auto past = done.find({item.id, event.start});
            int64_t due = event.start - event.alarm * kMinute;
            if (past != done.end()) {
                if (!past->second) continue;
                due = past->second;
            } else if (event.end < moment) {
                continue; // it is over: a reminder no longer helps
            }
            if (due > moment) {
                next = std::min(next, due);
                continue;
            }
            list += (list.empty() ? "" : ",") + (R"({"id":)" + std::to_string(item.id)) + R"(,"collection":)" + std::to_string(item.collection) + "," + eventFields(event, false) + "}";
        }
    }
    next_ = next;
    return R"({"items":[)" + list + "]}";
}

void Planner::run() {
    int64_t fetched = 0;
    std::unique_lock lock(mutex_);
    while (!stopping_) {
        if (again_ || now() >= next_) {
            again_ = false;
            lock.unlock();
            std::string list;
            try {
                if (now() - fetched >= kLinkEvery) {
                    fetched = now();
                    refreshLinks();
                }
                list = reminders();
            } catch (const std::exception &) {
                next_ = now() + kMinute;
            }
            lock.lock();
            if (!list.empty() && list != told_) {
                told_ = list;
                lock.unlock();
                engine_.emit(R"({"type":"planner/reminders",)" + list.substr(1));
                lock.lock();
            }
        }
        // At most a minute, because the clock may change or the computer may sleep.
        if (!again_ && !stopping_) changed_.wait_for(lock, std::chrono::milliseconds(std::clamp<int64_t>(next_ - now(), 100, kMinute)));
    }
}
