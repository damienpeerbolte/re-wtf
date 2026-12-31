#include "dav.h"

#include "discovery.h"
#include "compose.h"
#include "ics.h"
#include "mime.h"
#include "text.h"

#include <winrt/Windows.Data.Xml.Dom.h>
#include <winrt/Windows.Foundation.Collections.h>

#include <algorithm>
#include <set>

using winrt::Windows::Data::Xml::Dom::IXmlNode;
using winrt::Windows::Data::Xml::Dom::XmlDocument;

namespace {
    constexpr size_t kBatch = 100;

    // Servers choose their own prefixes, so elements are found by their local name.
    std::wstring named(const std::wstring &name) { return L"*[local-name()='" + name + L"']"; }

    std::string value(const IXmlNode &node, const std::wstring &path) {
        const auto found = node.SelectSingleNode(path);
        return found ? text::trim(winrt::to_string(found.InnerText())) : std::string();
    }

    bool has(const IXmlNode &node, const std::wstring &path) { return node.SelectSingleNode(path) != nullptr; }

    XmlDocument parse(const std::string &xml) try {
        XmlDocument document;
        document.LoadXml(text::wide(text::clean(xml))); // refuses DTDs, so no outside entities
        return document;
    } catch (const winrt::hresult_error &) {
        throw NetError("protocol", "the calendar server sent something unreadable");
    }

    // The properties the server found for every address in the answer.
    template <class Work>
    void eachResponse(const XmlDocument &document, const Work &work) {
        for (const auto &response: document.SelectNodes(L"//" + named(L"response"))) {
            const std::string href = value(response, L"./" + named(L"href"));
            if (href.empty()) continue;
            const std::string whole = value(response, L"./" + named(L"status"));
            IXmlNode properties{nullptr};
            for (const auto &group: response.SelectNodes(L"./" + named(L"propstat"))) {
                const std::string status = value(group, L"./" + named(L"status"));
                if (status.empty() || status.find(" 200") != std::string::npos) {
                    properties = group.SelectSingleNode(L"./" + named(L"prop"));
                    break;
                }
            }
            work(href, properties, whole.find(" 404") != std::string::npos);
        }
    }

    std::string xmlEscape(const std::string &value) {
        std::string result;
        for (const char c: value) {
            if (c == '&') result += "&amp;";
            else if (c == '<') result += "&lt;";
            else if (c == '>') result += "&gt;";
            else result += c;
        }
        return result;
    }

    std::string propfind(const std::string &properties) {
        return R"(<?xml version="1.0" encoding="utf-8"?><d:propfind xmlns:d="DAV:" xmlns:c="urn:ietf:params:xml:ns:caldav" )"
               R"(xmlns:a="urn:ietf:params:xml:ns:carddav" xmlns:s="http://calendarserver.org/ns/" )"
               R"(xmlns:i="http://apple.com/ns/ical/"><d:prop>)" + properties + "</d:prop></d:propfind>";
    }

    bool sameParty(const std::string &one, const std::string &other) {
        // iCloud hands every user a server of their own.
        return one == other || (one.ends_with(".icloud.com") && other.ends_with(".icloud.com"));
    }

    // #RRGGBB, whatever the server adds to it.
    std::string color(const std::string &value) {
        if (value.size() < 7 || value[0] != '#') return {};
        const std::string result = text::lower(value.substr(0, 7));
        return result.find_first_not_of("0123456789abcdef", 1) == std::string::npos ? result : std::string();
    }

    std::string lastPart(std::string path) {
        while (path.ends_with('/')) path.pop_back();
        return text::clean(http::unescape(path.substr(path.rfind('/') + 1)));
    }
}

Dav::Dav(HANDLE stop, Login login) : http_(stop, login.certificate), login_(std::move(login)) {}

HttpReply Dav::send(const std::string &method, Url url, const std::string &body, int depth) {
    return request(method, std::move(url), body, {{"Content-Type", "application/xml; charset=utf-8"}, {"Depth", std::to_string(depth)}});
}

HttpReply Dav::request(const std::string &method, Url url, const std::string &body, Http::Headers headers) {
    const std::string proof = "Basic " + mime::toBase64(login_.user + ":" + login_.password);
    for (int hops = 0; hops < 6; ++hops) {
        if (!sameParty(text::lower(url.host), base_)) {
            throw NetError("server", "the server refers to " + url.host + ", which does not get the password");
        }
        headers["Authorization"] = proof;
        HttpReply reply = http_.send(method, url, headers, body);
        if (reply.status == 301 || reply.status == 302 || reply.status == 307 || reply.status == 308) {
            const Url next = url.resolve(reply.headers["location"]);
            if (url.secure && !next.secure) throw NetError("insecure", "the server refers to an unencrypted address");
            url = next;
            continue;
        }
        if (reply.status == 401) throw NetError("login", "the calendar server refused the password");
        if (reply.status == 403) throw NetError("denied", "the server does not allow this");
        return reply;
    }
    throw NetError("server", "the server keeps referring to another address");
}

// The addresses that hold the calendars or address books of this user.
std::vector<std::string> Dav::homes(bool contacts) {
    const std::string given = contacts ? login_.carddav : login_.caldav;
    if (given.empty()) return {};
    const Url start = Url::parse(given);
    base_ = text::lower(start.host);
    const std::wstring home = contacts ? L"addressbook-home-set" : L"calendar-home-set";
    const std::string ask = propfind(std::string("<d:current-user-principal/><d:resourcetype/>") +
                                     (contacts ? "<a:addressbook-home-set/>" : "<c:calendar-home-set/>"));
    std::vector<std::string> result;
    std::string principal;
    bool itself = false;
    const auto look = [&](const Url &url) {
        const HttpReply reply = send("PROPFIND", url, ask, 0);
        if (reply.status != 207) return false;
        eachResponse(parse(reply.body), [&](const std::string &, const IXmlNode &found, bool) {
            if (!found) return;
            for (const auto &link: found.SelectNodes(L"./" + named(home) + L"/" + named(L"href"))) {
                result.push_back(url.resolve(text::trim(winrt::to_string(link.InnerText()))).text());
            }
            const std::string who = value(found, L"./" + named(L"current-user-principal") + L"/" + named(L"href"));
            if (!who.empty()) principal = url.resolve(who).text();
            itself |= has(found, L"./" + named(L"resourcetype") + L"/" + named(contacts ? L"addressbook" : L"calendar"));
        });
        return true;
    };
    bool answered = look(start);
    if (result.empty() && principal.empty() && !itself) {
        answered |= look(start.resolve(contacts ? "/.well-known/carddav" : "/.well-known/caldav"));
    }
    if (result.empty() && !principal.empty()) look(Url::parse(principal));
    if (result.empty() && itself) result.push_back(start.text());
    if (!answered) throw NetError("server", "there is no calendar or contact server at " + start.host);
    return result;
}

std::vector<Collection> Dav::collections(const std::string &kind) {
    const bool contacts = kind == "contacts";
    std::vector<Collection> result;
    std::set<std::string> seen;
    for (const std::string &home: homes(contacts)) {
        const Url url = Url::parse(home);
        const HttpReply reply = send("PROPFIND", url, propfind("<d:resourcetype/><d:displayname/><s:getctag/><d:sync-token/>"
                                                               "<i:calendar-color/><c:supported-calendar-component-set/>"), 1);
        if (reply.status != 207) throw NetError("server", "the server answered " + std::to_string(reply.status));
        eachResponse(parse(reply.body), [&](const std::string &href, const IXmlNode &found, bool) {
            if (!found || !has(found, L"./" + named(L"resourcetype") + L"/" + named(contacts ? L"addressbook" : L"calendar"))) return;
            if (!contacts) {
                const std::wstring set = L"./" + named(L"supported-calendar-component-set") + L"/" + named(L"comp");
                const std::wstring wanted = kind == "tasks" ? L"VTODO" : L"VEVENT";
                // A calendar that does not say what it holds is taken for events only.
                if (has(found, set) ? !has(found, set + L"[@name='" + wanted + L"']") : kind == "tasks") return;
            }
            Collection entry;
            entry.remote = url.resolve(href).text();
            if (!seen.insert(entry.remote).second) return;
            entry.name = text::clean(value(found, L"./" + named(L"displayname")));
            if (entry.name.empty()) entry.name = lastPart(Url::parse(entry.remote).path);
            entry.color = color(value(found, L"./" + named(L"calendar-color")));
            entry.version = value(found, L"./" + named(L"getctag"));
            if (entry.version.empty()) entry.version = value(found, L"./" + named(L"sync-token"));
            result.push_back(std::move(entry));
        });
    }
    return result;
}

// The password goes only to the host the user gave for this kind of list.
void Dav::trust(const Collection &collection) {
    base_ = text::lower(Url::parse(collection.kind == "contacts" ? login_.carddav : login_.caldav).host);
}

PlanItem Dav::put(const Collection &collection, const std::string &path, const std::string &data, const std::string &etag) {
    trust(collection);
    Http::Headers headers{{"Content-Type", collection.kind == "contacts" ? "text/vcard; charset=utf-8" : "text/calendar; charset=utf-8"}};
    if (path.empty()) headers["If-None-Match"] = "*";
    else if (!etag.empty()) headers["If-Match"] = text::clean(etag);
    Url url = Url::parse(collection.remote);
    if (path.empty()) {
        if (!url.path.ends_with('/')) url.path += '/';
        url.path += mime::random(16) + (collection.kind == "contacts" ? ".vcf" : ".ics");
    } else {
        url.path = path;
    }
    HttpReply reply = request("PUT", url, data, headers);
    if (reply.status == 412) throw NetError("changed", "it was changed somewhere else in the meantime");
    if (reply.status == 404 || reply.status == 410) throw NetError("gone", "it is no longer on the server");
    if (reply.status < 200 || reply.status > 299) throw NetError("server", "the server answered " + std::to_string(reply.status));
    PlanItem item;
    item.remote = url.path;
    // Without an etag the server may have changed something; the next round fetches it again.
    item.etag = text::trim(reply.headers["etag"]);
    item.data = data;
    return item;
}

PlanItem Dav::create(const Collection &collection, const std::string &data) { return put(collection, "", data, ""); }

PlanItem Dav::change(const Collection &collection, const PlanItem &old, const std::string &data, bool) {
    return put(collection, old.remote, data, old.etag);
}

void Dav::remove(const Collection &collection, const PlanItem &old, bool) {
    trust(collection);
    Url url = Url::parse(collection.remote);
    url.path = old.remote;
    Http::Headers headers;
    if (!old.etag.empty()) headers["If-Match"] = text::clean(old.etag);
    const HttpReply reply = request("DELETE", url, "", headers);
    if (reply.status == 404 || reply.status == 410) return; // that is what was wanted
    if (reply.status == 412) throw NetError("changed", "it was changed somewhere else in the meantime");
    if (reply.status < 200 || reply.status > 299) throw NetError("server", "the server answered " + std::to_string(reply.status));
}

void Dav::createCollection(const std::string &kind, const std::string &name) {
    const bool contacts = kind == "contacts";
    const std::vector<std::string> there = homes(contacts);
    if (there.empty()) throw NetError("denied", "the account has no place for this");
    Url url = Url::parse(there.front());
    if (!url.path.ends_with('/')) url.path += '/';
    url.path += mime::random(12) + "/";
    const std::string holds = contacts ? "" : std::string("<c:supported-calendar-component-set><c:comp name=\"") +
                                              (kind == "tasks" ? "VTODO" : "VEVENT") + "\"/></c:supported-calendar-component-set>";
    const std::string body = R"(<?xml version="1.0" encoding="utf-8"?><d:mkcol xmlns:d="DAV:" xmlns:c="urn:ietf:params:xml:ns:caldav" )"
                             R"(xmlns:a="urn:ietf:params:xml:ns:carddav"><d:set><d:prop><d:resourcetype><d:collection/>)" +
                             std::string(contacts ? "<a:addressbook/>" : "<c:calendar/>") + "</d:resourcetype><d:displayname>" +
                             xmlEscape(name) + "</d:displayname>" + holds + "</d:prop></d:set></d:mkcol>";
    HttpReply reply = request("MKCOL", url, body, {{"Content-Type", "application/xml; charset=utf-8"}});
    if (!contacts && (reply.status == 405 || reply.status == 415 || reply.status == 501)) { // older calendar servers only know this one
        std::string older = body;
        const auto swap = [&](const std::string &from, const std::string &to) {
            if (const size_t at = older.find(from); at != std::string::npos) older.replace(at, from.size(), to);
        };
        swap("<d:mkcol ", "<c:mkcalendar ");
        swap("</d:mkcol>", "</c:mkcalendar>");
        swap("<d:resourcetype><d:collection/><c:calendar/></d:resourcetype>", "");
        reply = request("MKCALENDAR", url, older, {{"Content-Type", "application/xml; charset=utf-8"}});
    }
    if (reply.status != 201) throw NetError("server", "the server answered " + std::to_string(reply.status));
}

bool Dav::tellsGuests(const Collection &collection) {
    trust(collection);
    HttpReply reply = request("OPTIONS", Url::parse(collection.remote), "", {});
    return text::lower(reply.headers["dav"]).find("calendar-auto-schedule") != std::string::npos;
}

Source::Update Dav::items(const Collection &collection, const std::map<std::string, std::string> &known) {
    const Url url = Url::parse(collection.remote);
    base_ = text::lower(Url::parse(collection.kind == "contacts" ? login_.carddav : login_.caldav).host);
    const HttpReply list = send("PROPFIND", url, propfind("<d:getetag/><d:resourcetype/>"), 1);
    if (list.status != 207) throw NetError("server", "the server answered " + std::to_string(list.status));
    Update update;
    std::map<std::string, std::string> wanted; // path to etag
    std::set<std::string> present;
    eachResponse(parse(list.body), [&](const std::string &href, const IXmlNode &found, bool) {
        if (!found || has(found, L"./" + named(L"resourcetype") + L"/" + named(L"collection"))) return;
        const std::string path = url.resolve(href).path, etag = value(found, L"./" + named(L"getetag"));
        if (path == url.path) return;
        present.insert(path);
        const auto old = known.find(path);
        if (old == known.end() || etag.empty() || old->second != etag) wanted.emplace(path, etag);
    });
    for (const auto &[path, etag]: known) if (!present.contains(path)) update.gone.push_back(path);

    const bool contacts = collection.kind == "contacts";
    const std::string top = contacts ? "a:addressbook-multiget" : "c:calendar-multiget";
    for (auto next = wanted.begin(); next != wanted.end();) {
        std::string body = R"(<?xml version="1.0" encoding="utf-8"?><)" + top + R"( xmlns:d="DAV:" xmlns:c="urn:ietf:params:xml:ns:caldav" )"
                           R"(xmlns:a="urn:ietf:params:xml:ns:carddav"><d:prop><d:getetag/>)" +
                           (contacts ? "<a:address-data/>" : "<c:calendar-data/>") + "</d:prop>";
        for (size_t count = 0; count < kBatch && next != wanted.end(); ++count, ++next) {
            body += "<d:href>" + xmlEscape(next->first) + "</d:href>";
        }
        const HttpReply reply = send("REPORT", url, body + "</" + top + ">", 1);
        if (reply.status != 207) throw NetError("server", "the server answered " + std::to_string(reply.status));
        eachResponse(parse(reply.body), [&](const std::string &href, const IXmlNode &found, bool gone) {
            const std::string path = url.resolve(href).path;
            if (gone && known.contains(path)) update.gone.push_back(path);
            if (!found) return;
            PlanItem item;
            item.remote = path;
            item.etag = value(found, L"./" + named(L"getetag"));
            item.data = value(found, L"./" + named(contacts ? L"address-data" : L"calendar-data"));
            if (!item.data.empty()) update.changed.push_back(std::move(item));
        });
    }
    return update;
}

DavAddresses discoverDav(HANDLE stop, const std::string &address, const std::string &mailHost) {
    const std::string domain = text::lower(address.substr(address.rfind('@') + 1));
    const auto one = [&](const std::string &kind) -> std::string {
        std::vector<std::string> tries;
        if (const auto [host, port] = findService("_" + kind + "s._tcp." + domain); !host.empty()) {
            tries.push_back("https://" + host + (port == 443 ? "" : ":" + std::to_string(port)) + "/.well-known/" + kind);
        }
        tries.push_back("https://" + domain + "/.well-known/" + kind);
        if (!mailHost.empty() && mailHost != domain) tries.push_back("https://" + mailHost + "/.well-known/" + kind);
        for (const std::string &text: tries) {
            try {
                Http http(stop);
                Url url = Url::parse(text);
                for (int hops = 0; hops < 5; ++hops) {
                    HttpReply reply = http.send("PROPFIND", url, {{"Depth", "0"}, {"Content-Type", "application/xml; charset=utf-8"}},
                                                propfind("<d:current-user-principal/>"));
                    if (reply.status == 207 || (reply.status == 401 && reply.headers.contains("dav"))) return url.text();
                    // Many servers only show what they are after signing in; an answer at the agreed place is enough.
                    if (reply.status == 401 && (hops > 0 || url.path.starts_with("/.well-known/"))) return url.text();
                    if (reply.status < 301 || reply.status > 308) break;
                    const Url next = url.resolve(reply.headers["location"]);
                    if (!next.secure) break;
                    url = next;
                }
            } catch (const NetError &) {
            }
        }
        return {};
    };
    static const DavAddresses kICloud{"https://caldav.icloud.com/", "https://contacts.icloud.com/"};
    static const DavAddresses kFastmail{"https://caldav.fastmail.com/", "https://carddav.fastmail.com/"};
    static const DavAddresses kYahoo{"https://caldav.calendar.yahoo.com/", "https://carddav.address.yahoo.com/"};
    if (domain == "icloud.com" || domain == "me.com" || domain == "mac.com") return kICloud;
    if (domain == "fastmail.com" || domain == "fastmail.fm") return kFastmail;
    if (domain == "yahoo.com" || domain == "ymail.com") return kYahoo;
    return {one("caldav"), one("carddav")};
}
