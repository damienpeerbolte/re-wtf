// "greet <host> <port>": connects to a real server and shows its first line, without signing in.
// Without arguments: checks the parsers and the database.
// "engine <database>": runs the engine; a line "<query> <json>" on stdin goes in,
// "event <json>" and "ok|fail <query> <json>" lines come out. tests/run.py drives it.
#include "engine.h"
#include "http.h"
#include "ics.h"
#include "imap.h"
#include "compose.h"
#include "mime.h"
#include "receipts.h"
#include "smime.h"
#include "stream.h"
#include "store.h"

#include <winrt/Windows.Foundation.h>

#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <functional>
#include <filesystem>
#include <iostream>

namespace {
    int failures = 0;

    void check(bool ok, const char *what, int line) {
        if (ok) return;
        ++failures;
        std::printf("FAILED line %d: %s\n", line, what);
    }

    void same(const std::string &got, const std::string &wanted, int line) {
        if (got == wanted) return;
        ++failures;
        std::printf("FAILED line %d:\n  got    %s\n  wanted %s\n", line, got.c_str(), wanted.c_str());
    }

#define CHECK(condition) check(condition, #condition, __LINE__)
#define SAME(got, wanted) same(got, wanted, __LINE__)

    void testMime() {
        SAME(mime::header("=?utf-8?q?caf=C3=A9_om?= =?utf-8?B?IHZpZXI=?="), "café om vier");
        SAME(mime::header("=?iso-8859-1?Q?=80=E9?= gewoon"), "€é gewoon");
        SAME(mime::extended("utf-8''caf%C3%A9.pdf"), "café.pdf");
        SAME(mime::base64(mime::toBase64(std::string("a\0b", 3))), std::string("a\0b", 3));
        SAME(mime::decode("quoted-printable", "a=\r\nb=3Dc"), "ab=c");
        SAME(mime::toUtf8("windows-1252", "\x80 5"), "€ 5");
        SAME(mime::toUtf8("utf-8", "a\xff" "b"), "a\xEF\xBF\xBD" "b");
        const auto list = mime::addresses("\"Vries, Jan de\" <jan@a.nl>, kaal@b.nl, =?utf-8?q?Ren=C3=A9?= <r@c.nl>");
        CHECK(list.size() == 3);
        if (list.size() == 3) {
            SAME(list[0].name, "Vries, Jan de");
            SAME(list[1].address, "kaal@b.nl");
            SAME(list[2].name, "René");
        }
        const auto headers = mime::headers("Subject: een\r\n twee\r\nX: 1\r\nX: 2\r\n\r\n");
        SAME(headers.at("subject"), "een twee");
        SAME(headers.at("x"), "1");
        CHECK(mime::mentions("<A HREF=\"mailto:Me@X.nl\"><span>@Me</span></a>", "", "me@x.nl"));
        CHECK(!mime::mentions("<a href='mailto:me@x.nl'>me@x.nl</a>", "", "me@x.nl"));
        CHECK(!mime::mentions("<a href='mailto:me@x.nlx'>@Me</a>", "", "me@x.nl"));
        CHECK(mime::mentions("", "Hi @me@x.nl", "me@x.nl") && !mime::mentions("", "to me@x.nl", "me@x.nl"));
        SAME(mime::preview(mime::htmlToText("<style>p{}</style><p>Hallo&nbsp;<b>jij</b> &amp; ik</p><script>x</script>")), "Hallo jij & ik");
        CHECK(mime::hasMisleadingLink("<a href=\"https://evil.example/x\">www.bank.nl</a>"));
        CHECK(!mime::hasMisleadingLink("<a href=\"https://www.bank.nl/x\">bank.nl</a> <a href='https://x.nl'>klik hier</a>"));
        for (const char *broken: {"<", "<a", "<a href=", "<a href=\"x", "&", "&#", "&#x110000;", "<!--", "<style"}) {
            mime::htmlToText(broken);
            mime::hasMisleadingLink(broken);
        }
        for (const char *broken: {"=?", "=?utf-8?", "=?utf-8?q?", "=?utf-8?q?=", "=?x?b?===?=", "\"", "<", "(", "a <b", ","}) {
            mime::header(broken);
            mime::addresses(broken);
            mime::headers(broken);
            mime::extended(broken);
        }
    }

    void testImap() {
        const auto nodes = imap::parse("OK [UIDVALIDITY 12] ready");
        SAME(nodes.at(0).text, "OK");
        SAME(nodes.at(1).text, "[UIDVALIDITY 12]");
        const auto fetch = imap::parse("1 FETCH (UID 5 BODY[TEXT] {5}\r\na)\"b( FLAGS (\\Seen) X NIL Y \"q\\\"r\")");
        const Node &items = fetch.at(2);
        SAME(items[1].text, "5");
        SAME(items[3].text, "a)\"b(");
        SAME(items[5][0].text, "\\Seen");
        CHECK(items[7].nil);
        SAME(items[9].text, "q\"r");
        SAME(items[99].text, "");
        SAME(imap::decodeFolderName("Entw&APw-rfe &- co"), "Entwürfe & co");
        SAME(imap::quote("a\"b\\"), "\"a\\\"b\\\\\"");
        SAME(imap::set({1, 2, 3, 7, 9, 10}), "1:3,7,9:10");
        CHECK(imap::numbers("1:3,7") == (std::vector<int64_t>{1, 2, 3, 7}));
        const auto structure = imap::parse(
            "((\"text\" \"plain\" (\"charset\" \"utf-8\") NIL NIL \"7bit\" 10 1 NIL NIL NIL NIL)"
            "((\"text\" \"html\" (\"charset\" \"utf-8\") NIL NIL \"quoted-printable\" 20 2 NIL NIL NIL NIL)"
            "(\"image\" \"png\" (\"name\" \"a.png\") \"<logo@x>\" NIL \"base64\" 30 NIL (\"inline\" (\"filename\" \"a.png\")) NIL NIL)"
            " \"related\" NIL NIL NIL NIL) \"alternative\" NIL NIL NIL NIL)");
        const auto parts = imap::parts(structure.at(0));
        CHECK(parts.size() == 3);
        if (parts.size() == 3) {
            SAME(parts[0].kind + parts[0].section, "text1");
            SAME(parts[1].kind + parts[1].section, "html2.1");
            SAME(parts[2].kind + parts[2].section + parts[2].contentId, "inline2.2logo@x");
        }
        const auto single = imap::parts(imap::parse("(\"application\" \"pdf\" (\"name\" \"r.pdf\") NIL NIL \"base64\" 99 NIL (\"attachment\" (\"filename\" \"r.pdf\")) NIL NIL)").at(0));
        CHECK(single.size() == 1 && single[0].section == "1" && single[0].kind == "attachment" && single[0].name == "r.pdf");
    }

    std::string calendar(const std::string &events) {
        return "BEGIN:VCALENDAR\r\nVERSION:2.0\r\n" + events + "END:VCALENDAR\r\n";
    }

    std::string event(const std::string &lines) { return "BEGIN:VEVENT\r\nUID:a\r\n" + lines + "END:VEVENT\r\n"; }

    void testIcs() {
        const auto starts = [](const std::string &data, const char *from, const char *to) {
            std::vector<int64_t> result;
            for (const ics::Event &one: ics::events(data, ics::utc(from), ics::utc(to))) result.push_back(one.start);
            std::ranges::sort(result);
            return result;
        };
        const auto times = [](std::initializer_list<const char *> list) {
            std::vector<int64_t> result;
            for (const char *time: list) result.push_back(ics::utc(time));
            return result;
        };
        CHECK(ics::utc("2026-12-28T10:00:00Z") == 1'798'452'000'000);
        CHECK(ics::utc("2026-12-28T11:00:00+01:00") == ics::utc("2026-12-28T10:00:00Z"));

        // Nine o'clock in New York stays nine o'clock when the clock changes there. One is skipped, one is moved.
        const std::string weekly = calendar(
            event("SUMMARY:Stand\r\n up\\, weekly\r\nDTSTART;TZID=America/New_York:20260302T090000\r\nDTEND;TZID=America/New_York:20260302T093000\r\n"
                  "RRULE:FREQ=WEEKLY;COUNT=5\r\nEXDATE;TZID=America/New_York:20260316T090000\r\n") +
            event("SUMMARY:Moved\r\nRECURRENCE-ID;TZID=America/New_York:20260323T090000\r\nDTSTART;TZID=America/New_York:20260324T100000\r\n"
                  "DTEND;TZID=America/New_York:20260324T103000\r\n"));
        CHECK(starts(weekly, "2026-01-01T00:00:00Z", "2027-01-01T00:00:00Z") ==
              times({"2026-03-02T14:00:00Z", "2026-03-09T13:00:00Z", "2026-03-24T14:00:00Z", "2026-03-30T13:00:00Z"}));
        CHECK(starts(weekly, "2026-03-09T13:15:00Z", "2026-03-09T14:00:00Z") == times({"2026-03-09T13:00:00Z"})); // still going on
        SAME(ics::events(weekly, ics::utc("2026-03-02T00:00:00Z"), ics::utc("2026-03-03T00:00:00Z")).at(0).title, std::string("Standup, weekly"));

        // The last day of every month that has one, and an end by date.
        CHECK(starts(calendar(event("DTSTART:20260131T120000Z\r\nDURATION:PT1H\r\nRRULE:FREQ=MONTHLY;UNTIL=20260601T000000Z\r\n")),
                     "2026-01-01T00:00:00Z", "2027-01-01T00:00:00Z") ==
              times({"2026-01-31T12:00:00Z", "2026-03-31T12:00:00Z", "2026-05-31T12:00:00Z"}));
        CHECK(starts(calendar(event("DTSTART:20260130T120000Z\r\nRRULE:FREQ=MONTHLY;BYDAY=-1FR;COUNT=3\r\n")),
                     "2026-01-01T00:00:00Z", "2027-01-01T00:00:00Z") ==
              times({"2026-01-30T12:00:00Z", "2026-02-27T12:00:00Z", "2026-03-27T12:00:00Z"}));

        const auto days = ics::events(calendar(event("DTSTART;VALUE=DATE:20260701\r\nDTEND;VALUE=DATE:20260703\r\n")),
                                      ics::midnight("2026-07-02"), ics::midnight("2026-07-03"));
        CHECK(days.size() == 1 && days[0].allDay && days[0].start == ics::midnight("2026-07-01") && days[0].end == ics::midnight("2026-07-03"));
        CHECK(starts(calendar(event("STATUS:CANCELLED\r\nDTSTART:20260105T120000Z\r\n")), "2026-01-01T00:00:00Z", "2027-01-01T00:00:00Z").empty());

        // Nonsense from a server must not hang or crash the app.
        const std::string endless = calendar(event("DTSTART:19000101T000000Z\r\nRRULE:FREQ=SECONDLY;INTERVAL=0\r\n"));
        CHECK(starts(endless, "2026-01-01T00:00:00Z", "2026-01-02T00:00:00Z").size() < 100'000);
        CHECK(ics::events("BEGIN:VEVENT\r\nDTSTART:9999", 0, INT64_MAX).empty());

        // Changing one of a series, the whole series, and leaving one out; what is unknown stays.
        const std::string odd = calendar(
            event("SUMMARY:Old\r\nX-UNKNOWN;P=\"a:b\":keep me\r\nDTSTART;TZID=Europe/Amsterdam:20260302T090000\r\n"
                  "DTEND;TZID=Europe/Amsterdam:20260302T100000\r\nRRULE:FREQ=WEEKLY;BYDAY=MO;COUNT=6\r\nEXDATE;TZID=Europe/Amsterdam:20260309T090000\r\n"));
        const auto year = [](const std::string &data) { return ics::events(data, ics::utc("2026-01-01T00:00:00Z"), ics::utc("2027-01-01T00:00:00Z")); };
        ics::Event one = year(odd).at(1);
        CHECK(one.at == ics::utc("2026-03-16T08:00:00Z") && one.zone == "Europe/Amsterdam");
        one.title = "Only this";
        one.start += 3'600'000;
        one.end += 3'600'000;
        one.alarm = 15;
        one.organizer = {"me@example.org", "Me", ""};
        one.people = {{"guest@example.org", "Guest; one", ""}};
        const std::string single = ics::change(odd, one, ics::Scope::one);
        CHECK(single.find("X-UNKNOWN;P=\"a:b\":keep me") != std::string::npos && single.find("BEGIN:VTIMEZONE") != std::string::npos);
        CHECK(year(single).size() == 5);
        int seen = 0;
        for (const ics::Event &each: year(single)) {
            if (each.title != "Only this") continue;
            ++seen;
            CHECK(each.start == ics::utc("2026-03-16T09:00:00Z") && each.alarm == 15 && each.people.size() == 1);
            CHECK(each.people.at(0).address == "guest@example.org" && each.people.at(0).name == "Guest; one" && each.organizer.address == "me@example.org");
        }
        CHECK(seen == 1);
        CHECK(year(ics::without(single, one.at)).size() == 4);
        ics::Event all = year(odd).at(2); // 23 March; moved to Tuesday, one hour later, also over the change of the clock
        all.start += 25 * 3'600'000;
        all.end += 25 * 3'600'000;
        const std::string moved = ics::change(odd, all, ics::Scope::all);
        CHECK(starts(moved, "2026-01-01T00:00:00Z", "2027-01-01T00:00:00Z") ==
              times({"2026-03-03T09:00:00Z", "2026-03-17T09:00:00Z", "2026-03-24T09:00:00Z", "2026-03-31T08:00:00Z", "2026-04-07T08:00:00Z"}));
        const std::string yes = ics::answered(single, "GUEST@example.org", "accepted", one.at);
        CHECK(yes.find("PARTSTAT=ACCEPTED") != std::string::npos);
        const std::string reply = ics::message(yes, "REPLY", one.at, {"guest@example.org", "Guest", "accepted"});
        CHECK(ics::method(reply) == "REPLY" && ics::event(reply).people.size() == 1 && reply.find("VALARM") == std::string::npos);
        CHECK(ics::method(ics::message(single, "CANCEL", 0)) == "CANCEL");

        ics::Event fresh;
        fresh.title = std::string(60, 'x') + "ééééééééé, and; more\nlines";
        fresh.start = ics::utc("2026-07-01T10:00:00Z");
        fresh.end = ics::utc("2026-07-01T11:00:00Z");
        fresh.zone = "America/New_York";
        const std::string written = ics::write(fresh);
        for (size_t at = 0, end; (end = written.find("\r\n", at)) != std::string::npos; at = end + 2) CHECK(end - at <= 75);
        CHECK(year(written).at(0).title == fresh.title && year(written).at(0).start == fresh.start);
        CHECK(written.find("TZOFFSETTO:-0400") != std::string::npos && written.find("BYDAY=2SU") != std::string::npos);
        CHECK(ics::items(ics::join({odd, written}, false)).size() == 2);

        ics::Task job;
        job.title = "Pay";
        job.due = ics::midnight("2026-03-31");
        job.rule = "FREQ=MONTHLY;BYMONTHDAY=-1";
        job.starred = true;
        CHECK(ics::nextDue(job) == ics::midnight("2026-04-30"));
        const std::string todo = ics::write(job);
        ics::Task ready = ics::task(todo);
        CHECK(ready.due == job.due && ready.starred && !ready.done && ready.rule == job.rule);
        ready.done = true;
        CHECK(ics::task(ics::change(todo, ready)).done);
        CHECK(ics::real("2026-07-01T10:00", "America/New_York") == ics::utc("2026-07-01T14:00:00Z"));
        SAME(ics::wall(ics::utc("2026-07-01T14:00:00Z"), "America/New_York"), std::string("2026-07-01T10:00"));
        SAME(ics::windowsZone("Europe/Amsterdam"), std::string("W. Europe Standard Time"));

        const std::string card = "BEGIN:VCARD\r\nVERSION:3.0\r\nFN:Ada\r\nitem1.EMAIL;TYPE=WORK:ada@example.org\r\nitem1.X-ABLabel:Lab\r\nEMAIL:old@example.org\r\nEND:VCARD\r\n";
        ics::Contact ada = ics::contact(card);
        ada.emails = {"ada@example.org", "new@example.org"};
        ada.birthday = "1815-12-10";
        ada.groups = {"Friends", "Maths, old"};
        ada.photo = "data:image/png;base64,iVBORw0KGgo=";
        const std::string changedCard = ics::change(card, ada);
        CHECK(changedCard.find("item1.EMAIL;TYPE=WORK:ada@example.org\r\nitem1.X-ABLabel:Lab") != std::string::npos);
        const ics::Contact back = ics::contact(changedCard);
        CHECK(back.emails == ada.emails && back.birthday == ada.birthday && back.groups == ada.groups && back.photo == ada.photo);

        const ics::Contact person{"Zoë; Vos", "A, B", {"zoe@example.org"}, {"+31 20"}};
        const ics::Contact again = ics::contact(ics::write(person));
        CHECK(again.name == person.name && again.company == person.company && again.emails == person.emails && again.phones == person.phones);
    }

    void testUrl() {
        SAME(Url::parse("https://dav.example.org/a?b=c").text(), std::string("https://dav.example.org/a?b=c"));
        const Url page = Url::parse("https://dav.example.org/cal/work/");
        SAME(page.resolve("/me/").text(), std::string("https://dav.example.org/me/"));
        SAME(page.resolve("one.ics").text(), std::string("https://dav.example.org/cal/work/one.ics"));
        SAME(page.resolve("https://other.example/x").host, std::string("other.example"));
        for (const char *bad: {"ftp://a/", "https://", "https://user:secret@example.org/", "javascript:alert(1)", "https://a b/", "https://a/\r\nX: y"}) {
            bool refused = false;
            try {
                (void) Url::parse(bad);
            } catch (const NetError &) { refused = true; }
            if (!refused) std::printf("accepted: %s\n", bad);
            CHECK(refused);
        }
    }

    void testReceipts() {
        const auto look = [](const char *subject, const char *text, bool bulk = true, bool attachments = false) {
            Mail mail;
            mail.subject = subject;
            mail.bulk = bulk;
            mail.attachments = attachments;
            const auto found = receipts::read(mail, text);
            return found ? found->kind + " " + std::to_string(found->cents) + found->currency : std::string("-");
        };
        SAME(look("Uw energiefactuur", "Subtotaal \xE2\x82\xAC 1.000,00\nBTW \xE2\x82\xAC 234,56\nTotaal \xE2\x82\xAC 1.234,56"), "invoice 123456EUR");
        SAME(look("Invoice 2026-17", "See the file.", false, true), "invoice -1");
        SAME(look("Invoice 2026-17", "Total\n$1,234.50\nTax\n$99.00"), "invoice 123450USD");
        SAME(look("Your receipt from Shop", "Item 1 x \xC2\xA3" "5\nTotal: 12.00 GBP"), "receipt 1200GBP");
        SAME(look("Je bestelling", "Totaal incl. btw: EUR 20,00"), "receipt 2000EUR");
        SAME(look("Your e-ticket", "Seat 12A"), "ticket -1");
        SAME(look("Ticket #1234: printer broken", "It still jams.", false), "-");
        SAME(look("Je pakket is onderweg", "Morgen bezorgd"), "parcel -1");
        SAME(look("Your parcel is on its way", "Track it here.", false), "parcel -1");
        SAME(look("The package deal", "Shall we?", false), "-");
        SAME(look("Re: Invoice 2026-17", "Total $10.00", false), "-");
        SAME(look("In order to win", "Now only $10.00"), "-");
        SAME(look("Lunch?", "It was 12 euro"), "-");
        SAME(look("Invoice", "Total $99999999999999999999.00"), "invoice -1");
    }

    void testStore(const std::string &path) {
        {
            Store store(path);
            const int64_t account = store.addAccount("{}");
            store.setSecret(account, "imap", "test value");
            SAME(store.secret(account, "imap"), "test value");
            MailFolder inbox, trash;
            inbox.path = inbox.name = "INBOX";
            inbox.role = "inbox";
            trash.path = trash.name = "Trash";
            trash.role = "trash";
            store.replaceFolders(account, {inbox, trash});
            store.replaceFolders(account, {inbox, trash});
            const auto folders = store.folders(account);
            CHECK(folders.size() == 2);
            const int64_t in = folders[0].role == "inbox" ? folders[0].id : folders[1].id;
            const int64_t bin = folders[0].role == "inbox" ? folders[1].id : folders[0].id;
            std::vector<Mail> mails(3);
            for (int i = 0; i < 3; ++i) {
                mails[i].account = account;
                mails[i].folder = mails[i].serverFolder = in;
                mails[i].uid = 10 + i;
                mails[i].date = 1000 + i;
                mails[i].messageId = "<" + std::to_string(i) + "@x>";
                mails[i].subject = i ? "Factuur nummer " + std::to_string(i) : "Café";
                mails[i].unread = mails[i].serverUnread = true;
            }
            store.add(mails);
            CHECK(mails[2].id > 0 && store.uids(in).size() == 3);
            CHECK(store.page(INT64_MAX, INT64_MAX, 2).front().id == mails[2].id);
            CHECK(store.search("fact", 10).size() == 2);
            CHECK(store.search("cafe", 10).size() == 1);
            CHECK(store.search("\" OR * (", 10).empty());

            Change move{mails[0].id, bin, false, {}, {}, {}};
            CHECK(store.change({move}).size() == 1);
            CHECK(store.pending(account).size() == 1);
            CHECK(!store.serverFlags(mails[0].id, true, false, {})); // ours is newer
            store.confirmFlags(mails[0].id, false, false);
            store.confirmMove(mails[0].id, bin, 0);
            CHECK(store.pending(account).empty());
            CHECK(store.unconfirmed(bin).size() == 1);
            std::vector<Mail> found{mails[0]};
            found[0].id = 0;
            found[0].uid = 77;
            found[0].folder = found[0].serverFolder = bin;
            store.add(found);
            CHECK(found[0].id == mails[0].id);
            CHECK(store.unconfirmed(bin).empty() && store.uids(bin).at(77) == mails[0].id);

            store.setBody(mails[1].id, {"<b>zebra</b>", "zebra"}, "zebra");
            CHECK(store.search("zebr", 10).size() == 1);
            CHECK(!store.mail(mails[1].id)->mentioned);
            store.setMentioned(mails[1].id, true);
            CHECK(store.mail(mails[1].id)->mentioned && store.unreadMentions(account, 10).empty());
            store.remove({mails[1].id});
            CHECK(store.search("zebr", 10).empty() && !store.body(mails[1].id));
            CHECK(store.clearFolder(in).size() == 1);
        }
        Store again(path);
        CHECK(again.accounts().size() == 1);
        again.removeAccount(again.accounts()[0].id);
        CHECK(again.accounts().empty() && again.page(INT64_MAX, INT64_MAX, 9).empty());
    }

    // A certificate that vouches for itself, with a key that only exists in this process.
    void addCertificate(const std::string &address, bool own, bool trusted) {
        const smime::Certificates &stores = smime::certificates();
        NCRYPT_PROV_HANDLE provider = 0;
        NCRYPT_KEY_HANDLE key = 0;
        CHECK(NCryptOpenStorageProvider(&provider, MS_KEY_STORAGE_PROVIDER, 0) == ERROR_SUCCESS);
        CHECK(NCryptCreatePersistedKey(provider, &key, BCRYPT_RSA_ALGORITHM, nullptr, 0, 0) == ERROR_SUCCESS);
        DWORD bits = 2048;
        NCryptSetProperty(key, NCRYPT_LENGTH_PROPERTY, reinterpret_cast<BYTE *>(&bits), sizeof(bits), 0);
        CHECK(NCryptFinalizeKey(key, 0) == ERROR_SUCCESS);
        const std::string name = "CN=Tester, E=" + address;
        BYTE encoded[512];
        DWORD size = sizeof(encoded);
        CHECK(CertStrToNameA(X509_ASN_ENCODING, name.c_str(), CERT_X500_NAME_STR, nullptr, encoded, &size, nullptr) != 0);
        CERT_NAME_BLOB subject{size, encoded};
        CRYPT_ALGORITHM_IDENTIFIER hash{const_cast<char *>(szOID_RSA_SHA256RSA), {}};
        const CERT_CONTEXT *made = CertCreateSelfSignCertificate(key, &subject, CERT_CREATE_SELFSIGN_NO_KEY_INFO, nullptr, &hash, nullptr, nullptr, nullptr);
        CHECK(made != nullptr);
        if (!made) return;
        if (trusted) CertAddCertificateContextToStore(stores.roots, made, CERT_STORE_ADD_ALWAYS, nullptr);
        if (own) {
            const CERT_CONTEXT *kept = nullptr;
            CertAddCertificateContextToStore(stores.own, made, CERT_STORE_ADD_ALWAYS, &kept);
            CERT_KEY_CONTEXT context{sizeof(context)};
            context.hNCryptKey = key;
            context.dwKeySpec = CERT_NCRYPT_KEY_SPEC;
            CHECK(CertSetCertificateContextProperty(kept, CERT_KEY_CONTEXT_PROP_ID, 0, &context) != 0);
            CertFreeCertificateContext(kept);
        } else {
            CertAddEncodedCertificateToStore(stores.others, X509_ASN_ENCODING, made->pbCertEncoded, made->cbCertEncoded, CERT_STORE_ADD_ALWAYS, nullptr);
        }
        CertFreeCertificateContext(made);
    }

    void useTestCertificates() { // the stores of the user stay out of it
        const auto memory = [] { return CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, 0, nullptr); };
        smime::use({memory(), memory(), memory()});
    }

    std::string refusal(const std::function<void()> &work) {
        try {
            work();
        } catch (const NetError &error) {
            return error.code;
        }
        return "";
    }

    void testSmime() {
        useTestCertificates();
        addCertificate("ada@example.org", true, true);
        addCertificate("bob@example.org", false, false);
        addCertificate("eve@example.org", true, false);
        CHECK(smime::canSign("Ada@Example.org") && smime::canEncrypt("ada@example.org"));
        CHECK(!smime::canSign("bob@example.org") && smime::canEncrypt("bob@example.org"));
        CHECK(!smime::canSign("nobody@example.org") && !smime::canEncrypt("nobody@example.org"));

        const std::string head = "From: ada@example.org\r\nMIME-Version: 1.0\r\n";
        const std::string part = "Content-Type: text/plain; charset=utf-8\r\n\r\nThe code is 1234.";
        const int64_t today = std::time(nullptr) * 1000ll;
        const std::string sealed = smime::sign(part, "ada@example.org");
        const smime::Opened good = smime::open(head + sealed, "ada@example.org", today);
        CHECK(good.signer && !good.encrypted);
        if (good.signer) {
            SAME(good.signer->status, "good");
            SAME(good.signer->name, "Tester");
            SAME(good.signer->address, "ada@example.org");
        }
        SAME(good.content, part);
        SAME(smime::open(head + sealed, "boss@example.org", today).signer->status, "other");
        std::string changed = sealed;
        changed.replace(changed.find("1234"), 4, "9999");
        SAME(smime::open(head + changed, "ada@example.org", today).signer->status, "changed");
        SAME(smime::open(head + smime::sign(part, "eve@example.org"), "eve@example.org", today).signer->status, "untrusted");
        // A signature around another one must not hide who is outermost.
        SAME(smime::open(head + smime::sign(sealed, "eve@example.org"), "ada@example.org", today).signer->address, "eve@example.org");

        const std::string secret = smime::encrypt(sealed, {"ada@example.org", "bob@example.org"});
        CHECK(secret.find("1234") == std::string::npos && secret.find("multipart/signed") == std::string::npos);
        const smime::Opened opened = smime::open(head + secret, "ada@example.org", today);
        CHECK(opened.encrypted && opened.signer && opened.signer->status == "good");
        SAME(opened.content, part);
        SAME(refusal([&] { smime::open(head + smime::encrypt(part, {"bob@example.org"}), "x", today); }), "noKey");
        SAME(refusal([&] { smime::encrypt(part, {"ada@example.org", "nobody@example.org"}); }), "noCertificate");
        SAME(refusal([&] { smime::sign(part, "bob@example.org"); }), "noCertificate");
        SAME(refusal([&] { smime::open(head + "Content-Type: application/pkcs7-mime\r\n\r\nrubbish", "x", today); }), "format");
        SAME(smime::open(head + "Content-Type: multipart/signed; boundary=b\r\n\r\n--b", "x", today).signer ? "signed" : "", "");
        const smime::Opened plain = smime::open(head + part, "ada@example.org", today);
        CHECK(!plain.signer && !plain.encrypted);
        smime::use({});
    }

    int runEngine(const std::string &path) {
        char address[100];
        if (GetEnvironmentVariableA("MAIL_TEST_CERTIFICATE", address, sizeof(address)) > 0) {
            useTestCertificates();
            addCertificate(address, true, true);
            addCertificate("bob@example.org", false, false);
        }
        std::mutex mutex;
        const auto print = [&](const std::string &line) {
            std::lock_guard lock(mutex);
            std::cout << line << std::endl;
        };
        Engine engine(path, {[&](const std::string &json) { print("event " + json); }, [](const std::function<void()> &work) { work(); },
                             [&](const std::string &url) { print("event {\"type\":\"browse\",\"url\":\"" + url + "\"}"); }});
        for (std::string line; std::getline(std::cin, line);) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            const size_t space = line.find(' ');
            const std::string name = line.substr(0, space), payload = line.substr(space + 1);
            if (name == "file" || name == "raw") {
                (engine.*(name == "raw" ? &Engine::raw : &Engine::file))(std::stoll(payload), [&, name](bool ok, const std::string &code, const Engine::File &file) {
                    print(std::string(ok ? "ok" : "fail") + " " + name + " {\"name\":\"" + file.name + "\",\"code\":\"" + code +
                          "\",\"data\":\"" + mime::toBase64(file.data) + "\"}");
                });
            } else if (!engine.query(name, payload, [&, name](bool ok, const std::string &json) {
                print((ok ? "ok " : "fail ") + name + " " + json);
            })) {
                print("unknown " + name);
            }
        }
        return 0;
    }
}

int greet(const std::string &host, int port) {
    try {
        Stream stream(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        stream.connect({host, port, Security::Tls, {}});
        std::printf("%s: %s\n", host.c_str(), stream.line().c_str());
        return 0;
    } catch (const NetError &error) {
        std::printf("%s: %s %s %s\n", host.c_str(), error.code.c_str(), error.what(), error.certificate.c_str());
        return 1;
    }
}

int main(int argc, char **argv) {
    winrt::init_apartment(winrt::apartment_type::multi_threaded);
    if (argc == 3 && std::string(argv[1]) == "engine") return runEngine(argv[2]);
    if (argc == 4 && std::string(argv[1]) == "greet") return greet(argv[2], std::atoi(argv[3]));
    testMime();
    testImap();
    testIcs();
    testUrl();
    testReceipts();
    try {
        testSmime();
    } catch (const NetError &error) {
        std::printf("%s %s\n", error.code.c_str(), error.what());
        CHECK(!"S/MIME gave an error");
    }
    const auto path = std::filesystem::temp_directory_path() / ("mail_tests_" + std::to_string(GetCurrentProcessId()));
    std::filesystem::create_directory(path);
    testStore((path / "mail.db").string());
    std::filesystem::remove_all(path);
    std::printf(failures ? "%d failures\n" : "unit tests ok\n", failures);
    return failures != 0;
}
