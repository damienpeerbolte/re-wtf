#include "ics.h"

#include "compose.h"
#include "text.h"

#include <windows.h>

#include <icu.h>

#include <algorithm>
#include <chrono>
#include <map>
#include <optional>
#include <set>
#include <sstream>

namespace {
    using namespace std::chrono;

    constexpr int64_t kDay = 86'400'000;
    constexpr int kMaxPeriods = 20'000;
    constexpr int kMaxDepth = 8;

    struct Line {
        std::string name;
        std::map<std::string, std::string> parameters;
        std::string value;
        std::string raw; // as it was written
    };

    struct Component {
        std::string name;
        std::vector<Line> lines;
        std::vector<Component> parts;

        const Line *find(const std::string &wanted) const {
            for (const Line &line: lines) if (line.name == wanted) return &line;
            return nullptr;
        }

        std::string value(const std::string &wanted) const {
            const Line *line = find(wanted);
            return line ? line->value : "";
        }

        void drop(const std::string &wanted) { std::erase_if(lines, [&](const Line &line) { return line.name == wanted; }); }
    };

    std::string upper(std::string value) {
        for (char &c: value) if (c >= 'a' && c <= 'z') c -= 32;
        return value;
    }

    std::vector<std::string> split(const std::string &value, char separator) {
        std::vector<std::string> result;
        std::istringstream in(value);
        for (std::string part; std::getline(in, part, separator);) result.push_back(part);
        return result;
    }

    // Splits only where the separator is not escaped; the pieces are still escaped.
    std::vector<std::string> pieces(const std::string &value, char separator) {
        std::vector<std::string> result(1);
        for (size_t i = 0; i < value.size(); ++i) {
            if (value[i] == separator) {
                result.emplace_back();
                continue;
            }
            result.back() += value[i];
            if (value[i] == '\\' && i + 1 < value.size()) result.back() += value[++i];
        }
        return result;
    }

    std::string unescaped(const std::string &value) {
        std::string result;
        for (size_t i = 0; i < value.size(); ++i) {
            if (value[i] == '\\' && i + 1 < value.size()) {
                const char next = value[++i];
                result += next == 'n' || next == 'N' ? '\n' : next;
            } else {
                result += value[i];
            }
        }
        return text::trim(text::clean(result));
    }

    std::string escaped(const std::string &value) {
        std::string result;
        for (const char c: value) {
            if (c == '\n') result += "\\n";
            else if (c == '\\' || c == ';' || c == ',') (result += '\\') += c;
            else if (c != '\r') result += c;
        }
        return result;
    }

    Line lineOf(const std::string &raw) {
        Line line;
        line.raw = raw;
        size_t at = std::min(raw.find_first_of(":;"), raw.size());
        line.name = upper(raw.substr(0, at));
        if (const size_t dot = line.name.rfind('.'); dot != std::string::npos) line.name.erase(0, dot + 1); // item1.EMAIL
        while (at < raw.size() && raw[at] == ';') {
            size_t end = ++at;
            for (bool quoted = false; end < raw.size() && (quoted || (raw[end] != ':' && raw[end] != ';')); ++end) {
                if (raw[end] == '"') quoted = !quoted;
            }
            std::string parameter = raw.substr(at, end - at);
            const size_t equals = parameter.find('=');
            if (equals != std::string::npos) {
                std::string value = parameter.substr(equals + 1);
                std::erase(value, '"');
                line.parameters[upper(parameter.substr(0, equals))] = value;
            }
            at = end;
        }
        if (at < raw.size()) line.value = raw.substr(at + 1);
        return line;
    }

    std::vector<Line> linesOf(const std::string &data) {
        std::vector<Line> lines;
        std::string current;
        const auto finish = [&] {
            if (!current.empty()) lines.push_back(lineOf(current));
            current.clear();
        };
        std::istringstream in(data);
        for (std::string raw; std::getline(in, raw);) {
            if (raw.ends_with('\r')) raw.pop_back();
            if (raw.starts_with(' ') || raw.starts_with('\t')) {
                current += raw.substr(1);
            } else {
                finish();
                current = raw;
            }
        }
        finish();
        return lines;
    }

    void read(const std::vector<Line> &lines, size_t &at, Component &into, int depth) {
        while (at < lines.size()) {
            const Line &line = lines[at++];
            if (line.name == "END") return;
            if (line.name == "BEGIN") {
                Component part;
                part.name = upper(text::trim(line.value));
                read(lines, at, part, depth + 1);
                if (depth < kMaxDepth) into.parts.push_back(std::move(part));
            } else {
                into.lines.push_back(line);
            }
        }
    }

    // The VCALENDAR or VCARD.
    Component parse(const std::string &data) {
        const std::vector<Line> lines = linesOf(data);
        Component root;
        size_t at = 0;
        read(lines, at, root, 0);
        return root.parts.empty() ? root : root.parts[0];
    }

    std::vector<const Component *> all(const Component &calendar, const std::string &name) {
        std::vector<const Component *> found;
        for (const Component &part: calendar.parts) if (part.name == name) found.push_back(&part);
        return found;
    }

    // A time as the clock on the wall shows it.
    struct Wall {
        sys_days day{};
        int seconds = 0;
        auto operator<=>(const Wall &) const = default;
    };

    int digits(const std::string &value, size_t at, size_t count) {
        int result = 0;
        for (size_t i = at; i < at + count; ++i) {
            if (i >= value.size() || value[i] < '0' || value[i] > '9') return 0;
            result = result * 10 + value[i] - '0';
        }
        return result;
    }

    // 20261228 or 20261228T100000
    std::optional<Wall> wallOf(const std::string &value) {
        const year_month_day date{year(digits(value, 0, 4)), month(unsigned(digits(value, 4, 2))), day(unsigned(digits(value, 6, 2)))};
        if (!date.ok() || int(date.year()) < 1600) return std::nullopt;
        Wall wall{sys_days(date), 0};
        if (value.size() >= 15) wall.seconds = digits(value, 9, 2) * 3600 + digits(value, 11, 2) * 60 + digits(value, 13, 2);
        return wall;
    }

    int64_t plain(const Wall &wall) { return wall.day.time_since_epoch().count() * kDay + wall.seconds * 1000LL; }

    // Turns wall time into real time, with the time zones that Windows knows.
    class Zones {
    public:
        explicit Zones(const Component &calendar) {
            for (const Component *zone: all(calendar, "VTIMEZONE")) {
                const std::string place = zone->value("X-LIC-LOCATION");
                if (!place.empty()) places_[zone->value("TZID")] = place;
            }
        }

        ~Zones() { for (const auto &[name, calendar]: open_) if (calendar) ucal_close(calendar); }
        Zones(const Zones &) = delete;
        Zones &operator=(const Zones &) = delete;

        // zone "UTC" is UTC, empty is the zone of this computer.
        int64_t real(const Wall &wall, const std::string &zone) {
            if (zone == "UTC") return plain(wall);
            UCalendar *calendar = open(zone);
            if (!calendar) return plain(wall);
            UErrorCode error = U_ZERO_ERROR;
            const year_month_day date(wall.day);
            ucal_clear(calendar);
            ucal_setDateTime(calendar, int(date.year()), int(unsigned(date.month())) - 1, int(unsigned(date.day())),
                             wall.seconds / 3600, wall.seconds / 60 % 60, wall.seconds % 60, &error);
            const double value = ucal_getMillis(calendar, &error);
            return U_SUCCESS(error) ? int64_t(value) : plain(wall);
        }

    private:
        static std::wstring known(const std::string &name) {
            const std::wstring wide = text::wide(name);
            UChar id[128];
            UErrorCode error = U_ZERO_ERROR;
            UBool system = false;
            ucal_getCanonicalTimeZoneID(reinterpret_cast<const UChar *>(wide.c_str()), -1, id, 128, &system, &error);
            if (U_SUCCESS(error) && system) return wide;
            error = U_ZERO_ERROR;
            const int32_t length = ucal_getTimeZoneIDForWindowsID(reinterpret_cast<const UChar *>(wide.c_str()), -1,
                                                                  nullptr, id, 128, &error);
            return U_SUCCESS(error) && length > 0 ? std::wstring(reinterpret_cast<wchar_t *>(id), size_t(length)) : L"";
        }

    public:
        Wall wall(int64_t real, const std::string &zone) {
            UCalendar *calendar = zone == "UTC" ? nullptr : open(zone);
            int64_t time = real;
            if (calendar) {
                UErrorCode error = U_ZERO_ERROR;
                ucal_setMillis(calendar, double(real), &error);
                const int offset = ucal_get(calendar, UCAL_ZONE_OFFSET, &error) + ucal_get(calendar, UCAL_DST_OFFSET, &error);
                if (U_SUCCESS(error)) time += offset;
            }
            const auto whole = floor<days>(milliseconds(time));
            return {sys_days(whole), int((time - whole.count() * kDay) / 1000)};
        }

        UCalendar *open(const std::string &zone) {
            const auto found = open_.find(zone);
            if (found != open_.end()) return found->second;
            std::wstring id;
            if (!zone.empty()) {
                id = known(zone);
                if (id.empty() && places_.contains(zone)) id = known(places_[zone]);
                // Some programs put their own name in front: /example.org/Europe/Amsterdam
                for (size_t at = 0; id.empty() && (at = zone.find('/', at)) != std::string::npos; ++at) id = known(zone.substr(at + 1));
            }
            UErrorCode error = U_ZERO_ERROR;
            UCalendar *calendar = ucal_open(id.empty() ? nullptr : reinterpret_cast<const UChar *>(id.c_str()), -1, "en",
                                            UCAL_GREGORIAN, &error);
            if (U_FAILURE(error)) calendar = nullptr;
            return open_[zone] = calendar;
        }

    private:
        std::map<std::string, std::string> places_;
        std::map<std::string, UCalendar *> open_;
    };

    struct Time {
        Wall wall;
        std::string zone;
        bool wholeDay = false;
        int64_t real = 0;
    };

    std::optional<Time> timeOf(const Line &line, const std::string &value, Zones &zones) {
        const std::optional<Wall> wall = wallOf(value);
        if (!wall) return std::nullopt;
        Time time{*wall};
        time.wholeDay = value.size() < 15;
        const auto zone = line.parameters.find("TZID");
        if (value.ends_with('Z')) time.zone = "UTC";
        else if (!time.wholeDay && zone != line.parameters.end()) time.zone = zone->second;
        time.real = zones.real(time.wall, time.zone);
        return time;
    }

    std::optional<Time> timeOf(const Component &item, const char *name, Zones &zones) {
        const Line *line = item.find(name);
        return line ? timeOf(*line, text::trim(line->value), zones) : std::nullopt;
    }

    // P1DT2H30M
    int64_t duration(const std::string &value) { // without the sign
        int64_t total = 0, number = 0;
        for (const char c: value) {
            if (c >= '0' && c <= '9') {
                number = std::min<int64_t>(number * 10 + c - '0', 1'000'000);
                continue;
            }
            const int64_t unit = c == 'W' ? 7 * kDay : c == 'D' ? kDay : c == 'H' ? 3'600'000 : c == 'M' ? 60'000 : c == 'S' ? 1000 : 0;
            total += number * unit;
            number = 0;
        }
        return value.starts_with('-') ? 0 : total;
    }

    struct Rule {
        std::string frequency;
        int interval = 1;
        int count = 0;
        std::string until;
        weekday weekStart = Monday;
        std::vector<std::pair<int, weekday>> days; // which one of the month or year (0: every), day
        std::vector<int> monthDays, months, positions;
    };

    std::optional<weekday> weekdayOf(const std::string &name) {
        static const std::map<std::string, weekday> kDays = {{"MO", Monday}, {"TU", Tuesday}, {"WE", Wednesday},
            {"TH", Thursday}, {"FR", Friday}, {"SA", Saturday}, {"SU", Sunday}};
        const auto found = kDays.find(name);
        return found == kDays.end() ? std::nullopt : std::optional(found->second);
    }

    Rule ruleOf(const std::string &value) {
        Rule rule;
        for (const std::string &part: split(upper(value), ';')) {
            const size_t equals = part.find('=');
            if (equals == std::string::npos) continue;
            const std::string name = part.substr(0, equals), given = text::trim(part.substr(equals + 1));
            const auto numbers = [&] {
                std::vector<int> result;
                for (const std::string &one: split(given, ',')) result.push_back(std::atoi(one.c_str()));
                return result;
            };
            if (name == "FREQ") rule.frequency = given;
            else if (name == "INTERVAL") rule.interval = std::clamp(std::atoi(given.c_str()), 1, 10'000);
            else if (name == "COUNT") rule.count = std::max(std::atoi(given.c_str()), 1);
            else if (name == "UNTIL") rule.until = given;
            else if (name == "WKST") rule.weekStart = weekdayOf(given).value_or(Monday);
            else if (name == "BYMONTHDAY") rule.monthDays = numbers();
            else if (name == "BYMONTH") rule.months = numbers();
            else if (name == "BYSETPOS") rule.positions = numbers();
            else if (name == "BYDAY") {
                for (const std::string &one: split(given, ',')) {
                    if (one.size() < 2) continue;
                    if (const auto found = weekdayOf(one.substr(one.size() - 2))) rule.days.emplace_back(std::atoi(one.c_str()), *found);
                }
            }
        }
        return rule;
    }

    template<class T>
    bool has(const std::vector<T> &list, const T &value) { return std::ranges::find(list, value) != list.end(); }

    // The days from first up to and including last that the rule's weekdays name.
    void addWeekdays(const Rule &rule, sys_days first, sys_days lastDay, std::set<sys_days> &into) {
        for (const auto &[which, wanted]: rule.days) {
            const sys_days start = first + (wanted - weekday(first)), end = lastDay - (weekday(lastDay) - wanted);
            if (which > 0) {
                if (const sys_days found = start + days(7 * (which - 1)); found <= lastDay) into.insert(found);
            } else if (which < 0) {
                if (const sys_days found = end + days(7 * (which + 1)); found >= first) into.insert(found);
            } else {
                for (sys_days found = start; found <= lastDay; found += days(7)) into.insert(found);
            }
        }
    }

    void addMonth(const Rule &rule, year_month month, day usual, std::set<sys_days> &into) {
        const sys_days first = month / 1, lastDay = sys_days(month / std::chrono::last);
        const int length = int((lastDay - first).count()) + 1;
        std::set<sys_days> dates;
        for (const int number: rule.monthDays) {
            const int date = number < 0 ? length + 1 + number : number;
            if (date >= 1 && date <= length) dates.insert(first + days(date - 1));
        }
        if (!rule.days.empty()) {
            std::set<sys_days> named;
            addWeekdays(rule, first, lastDay, named);
            if (rule.monthDays.empty()) dates = named;
            else std::erase_if(dates, [&](sys_days date) { return !named.contains(date); });
        } else if (rule.monthDays.empty() && int(unsigned(usual)) <= length) {
            dates.insert(month / usual);
        }
        into.merge(dates);
    }

    // The days in the period'th week, month and so on after start.
    std::set<sys_days> period(const Rule &rule, sys_days start, int number) {
        const year_month_day date(start);
        const auto monthFits = [&](sys_days value) {
            return rule.months.empty() || has(rule.months, int(unsigned(year_month_day(value).month())));
        };
        std::set<sys_days> found;
        if (rule.frequency == "DAILY") {
            const sys_days value = start + days(int64_t(number) * rule.interval);
            const bool dayFits = rule.days.empty() || std::ranges::any_of(rule.days, [&](const auto &entry) { return entry.second == weekday(value); });
            const bool dateFits = rule.monthDays.empty() || has(rule.monthDays, int(unsigned(year_month_day(value).day())));
            if (dayFits && dateFits && monthFits(value)) found.insert(value);
        } else if (rule.frequency == "WEEKLY") {
            const sys_days week = start - (weekday(start) - rule.weekStart) + days(7LL * number * rule.interval);
            if (rule.days.empty()) found.insert(week + (weekday(start) - rule.weekStart));
            for (const auto &entry: rule.days) found.insert(week + (entry.second - rule.weekStart));
            std::erase_if(found, [&](sys_days value) { return !monthFits(value); });
        } else if (rule.frequency == "MONTHLY") {
            const year_month month = date.year() / date.month() + months(number * rule.interval);
            if (monthFits(month / 1)) addMonth(rule, month, date.day(), found);
        } else if (rule.frequency == "YEARLY") {
            const year wanted = date.year() + years(number * rule.interval);
            if (rule.months.empty() && !rule.days.empty() && rule.monthDays.empty()) {
                addWeekdays(rule, wanted / January / 1, wanted / December / 31, found);
            } else {
                const std::vector<int> fallback{int(unsigned(date.month()))};
                for (const int number_: rule.months.empty() ? fallback : rule.months) {
                    if (number_ >= 1 && number_ <= 12) addMonth(rule, wanted / number_, date.day(), found);
                }
            }
        }
        if (!rule.positions.empty()) {
            const std::vector<sys_days> list(found.begin(), found.end());
            found.clear();
            for (const int position: rule.positions) {
                const int64_t at = position < 0 ? int64_t(list.size()) + position : int64_t(position) - 1;
                if (at >= 0 && at < int64_t(list.size())) found.insert(list[size_t(at)]);
            }
        }
        return found;
    }

    // Calls each with every start of a repeating event until the given time.
    template<class Each>
    void repeat(const Rule &rule, const Line &startLine, const Time &start, int64_t to, Zones &zones, const Each &each) {
        std::optional<Time> until;
        if (!rule.until.empty()) until = timeOf(startLine, rule.until, zones);
        // A bare date means the whole of that day.
        const int64_t until_ = !until ? INT64_MAX : until->wholeDay && !start.wholeDay ? until->real + kDay - 1 : until->real;
        each(start.real);
        int count = 1;
        for (int number = 0; number < kMaxPeriods; ++number) {
            for (const sys_days date: period(rule, start.wall.day, number)) {
                const Wall wall{date, start.wall.seconds};
                if (wall <= start.wall) continue;
                if (rule.count && count >= rule.count) return;
                if (plain(wall) > to + 2 * kDay) return;
                const int64_t real = zones.real(wall, start.zone);
                if (real > until_) return;
                ++count;
                each(real);
            }
            const bool known = rule.frequency == "DAILY" || rule.frequency == "WEEKLY" || rule.frequency == "MONTHLY" ||
                               rule.frequency == "YEARLY";
            if (!known) return;
            // Stops at the end also when the rule names days that never come.
            const int64_t step = rule.frequency == "DAILY" ? 1 : rule.frequency == "WEEKLY" ? 7 : rule.frequency == "MONTHLY" ? 28 : 365;
            if (plain(start.wall) + (int64_t(number) - 1) * rule.interval * step * kDay > to) return;
        }
    }

    int64_t lengthOf(const Component &item, const Time &start, Zones &zones) {
        if (const auto end = timeOf(item, "DTEND", zones)) return std::max<int64_t>(end->real - start.real, 0);
        if (const Line *line = item.find("DURATION")) return duration(line->value);
        return start.wholeDay ? kDay : 0;
    }

    ics::Person personOf(const Line &line) {
        ics::Person person;
        person.address = text::trim(text::clean(line.value));
        if (text::startsWithNoCase(person.address, "mailto:")) person.address.erase(0, 7);
        if (const auto name = line.parameters.find("CN"); name != line.parameters.end()) person.name = text::clean(name->second);
        const auto status = line.parameters.find("PARTSTAT");
        person.status = status == line.parameters.end() ? "needs-action" : text::lower(status->second);
        return person;
    }

    ics::Event eventOf(const Component &item, bool wholeDay, int64_t start, int64_t length) {
        ics::Event event;
        event.title = unescaped(item.value("SUMMARY"));
        event.place = unescaped(item.value("LOCATION"));
        event.text = unescaped(item.value("DESCRIPTION"));
        event.start = start;
        event.end = start + length;
        event.allDay = wholeDay;
        event.uid = text::clean(item.value("UID"));
        event.rule = text::clean(item.value("RRULE"));
        event.series = text::clean(item.value("X-MAILCREACT-SERIES"));
        if (const Line *line = item.find("DTSTART"); line && !wholeDay) {
            if (line->value.ends_with('Z')) event.zone = "UTC";
            else if (const auto zone = line->parameters.find("TZID"); zone != line->parameters.end()) event.zone = text::clean(zone->second);
        }
        if (const Line *line = item.find("ORGANIZER")) event.organizer = personOf(*line);
        for (const Line &line: item.lines) if (line.name == "ATTENDEE") event.people.push_back(personOf(line));
        for (const Component &part: item.parts) {
            if (part.name != "VALARM" || upper(part.value("ACTION")) == "EMAIL") continue;
            const Line *trigger = part.find("TRIGGER");
            if (!trigger || trigger->parameters.contains("VALUE") || trigger->parameters.contains("RELATED")) continue;
            const std::string before = text::trim(trigger->value);
            event.alarm = before.starts_with('-') ? int(duration(before.substr(1)) / 60'000) : 0;
            break;
        }
        event.free = upper(item.value("TRANSP")) == "TRANSPARENT";
        const std::string access = upper(item.value("CLASS"));
        event.secret = access == "PRIVATE" || access == "CONFIDENTIAL";
        event.cancelled = upper(item.value("STATUS")) == "CANCELLED";
        for (const char *name: {"X-GOOGLE-CONFERENCE", "X-MICROSOFT-SKYPETEAMSMEETINGURL", "X-MAILCREACT-MEETING"}) {
            if (event.link.empty()) event.link = text::clean(item.value(name));
        }
        return event;
    }

    std::vector<std::string> values(const Component &card, const char *name) {
        std::vector<std::string> result;
        for (const Line &line: card.lines) {
            if (line.name != name) continue;
            std::string value = unescaped(line.value);
            if (text::startsWithNoCase(value, "tel:") || text::startsWithNoCase(value, "mailto:")) value.erase(0, value.find(':') + 1);
            if (!value.empty() && !has(result, value)) result.push_back(value);
        }
        return result;
    }

    // Only a picture inside the card: fetching one would tell its server who is looking.
    std::string photoOf(const Component &card) {
        const Line *line = card.find("PHOTO");
        if (!line) return {};
        std::string data = line->value, type = "jpeg";
        std::erase_if(data, [](char c) { return c == ' ' || c == '\\'; });
        if (text::startsWithNoCase(data, "data:image/")) {
            const size_t end = data.find(";base64,");
            if (end == std::string::npos) return {};
            type = data.substr(11, end - 11);
            data.erase(0, end + 8);
        } else {
            const auto coding = line->parameters.find("ENCODING");
            if (coding == line->parameters.end()) return {};
            if (const auto given = line->parameters.find("TYPE"); given != line->parameters.end()) type = given->second;
        }
        type = text::lower(type);
        if (type == "jpg") type = "jpeg";
        if ((type != "jpeg" && type != "png") || data.empty() || data.find_first_not_of(
                "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/=") != std::string::npos) return {};
        return "data:image/" + type + ";base64," + data;
    }

    // Writes "Janssen;Eva;;;" as "Eva Janssen".
    std::string nameOf(const std::string &value) {
        const std::vector<std::string> parts = pieces(value, ';');
        std::string name;
        for (const size_t at: {size_t(3), size_t(1), size_t(2), size_t(0), size_t(4)}) {
            if (at < parts.size() && !text::trim(parts[at]).empty()) name += (name.empty() ? "" : " ") + unescaped(parts[at]);
        }
        return name;
    }

    std::string stamp(int64_t time, const char *format) {
        SYSTEMTIME parts;
        const ULONGLONG ticks = ULONGLONG(time + 11'644'473'600'000) * 10'000;
        const FILETIME file{DWORD(ticks), DWORD(ticks >> 32)};
        FileTimeToSystemTime(&file, &parts);
        char buffer[32];
        snprintf(buffer, sizeof buffer, format, parts.wYear, parts.wMonth, parts.wDay, parts.wHour, parts.wMinute, parts.wSecond);
        return buffer;
    }

    std::string utcStamp(int64_t time) { return stamp(time, "%04d%02d%02dT%02d%02d%02dZ"); }

    // The date on this computer.
    std::string dateStamp(int64_t time) {
        UErrorCode error = U_ZERO_ERROR;
        UCalendar *calendar = ucal_open(nullptr, -1, "en", UCAL_GREGORIAN, &error);
        ucal_setMillis(calendar, double(time), &error);
        const int year = ucal_get(calendar, UCAL_YEAR, &error), month = ucal_get(calendar, UCAL_MONTH, &error) + 1,
                day = ucal_get(calendar, UCAL_DATE, &error);
        ucal_close(calendar);
        char buffer[16];
        snprintf(buffer, sizeof buffer, "%04d%02d%02d", year, month, day);
        return buffer;
    }
    // The writing side. Lines that were read are written back exactly as they were.

    std::string folded(const std::string &line) {
        std::string result;
        size_t used = 0;
        for (size_t at = 0; at < line.size();) {
            size_t size = 1;
            while (at + size < line.size() && (line[at + size] & 0xC0) == 0x80) ++size;
            if (used + size > 74) {
                result += "\r\n ";
                used = 1;
            }
            result.append(line, at, size);
            used += size;
            at += size;
        }
        return result + "\r\n";
    }

    void print(const Component &item, std::string &into) {
        into += "BEGIN:" + item.name + "\r\n";
        for (const Line &line: item.lines) into += folded(line.raw);
        for (const Component &part: item.parts) print(part, into);
        into += "END:" + item.name + "\r\n";
    }

    std::string print(const Component &item) {
        std::string result;
        print(item, result);
        return result;
    }

    // Replaces the line, in its place. An empty value removes it.
    void put(Component &item, const std::string &name, const std::string &value, const std::string &parameters = {}) {
        const auto first = std::ranges::find(item.lines, name, &Line::name);
        if (value.empty()) return item.drop(name);
        const Line line = lineOf(name + parameters + ":" + value);
        if (first == item.lines.end()) {
            item.lines.push_back(line);
            return;
        }
        const size_t at = size_t(first - item.lines.begin());
        item.lines[at] = line;
        for (size_t next = item.lines.size(); --next > at;) if (item.lines[next].name == name) item.lines.erase(item.lines.begin() + ptrdiff_t(next));
    }

    void putText(Component &item, const std::string &name, const std::string &value) {
        if (unescaped(item.value(name)) != text::trim(value)) put(item, name, escaped(value));
    }

    std::string compact(const Wall &wall, bool wholeDay) {
        const year_month_day date(wall.day);
        char buffer[32];
        if (wholeDay) snprintf(buffer, sizeof buffer, "%04d%02u%02u", int(date.year()), unsigned(date.month()), unsigned(date.day()));
        else snprintf(buffer, sizeof buffer, "%04d%02u%02uT%02d%02d%02d", int(date.year()), unsigned(date.month()), unsigned(date.day()),
                      wall.seconds / 3600, wall.seconds / 60 % 60, wall.seconds % 60);
        return buffer;
    }

    void putTime(Component &item, const std::string &name, int64_t time, bool wholeDay, const std::string &zone, Zones &zones) {
        if (wholeDay) put(item, name, compact(zones.wall(time, ""), true), ";VALUE=DATE");
        else if (zone == "UTC") put(item, name, utcStamp(time));
        else put(item, name, compact(zones.wall(time, zone), false), ";TZID=" + zone);
    }

    std::string offset(int64_t ms) {
        const int64_t minutes = std::abs(ms) / 60'000;
        char buffer[16];
        snprintf(buffer, sizeof buffer, "%c%02d%02d", ms < 0 ? '-' : '+', int(minutes / 60), int(minutes % 60));
        return buffer;
    }

    // Describes the clock changes, for programs that do not know the name of the zone.
    Component zoneOf(const std::string &id, int64_t around, Zones &zones) {
        Component zone{"VTIMEZONE", {}, {}};
        put(zone, "TZID", id);
        UCalendar *calendar = zones.open(id);
        if (!calendar) return zone;
        const auto offsetAt = [&](double time) {
            UErrorCode error = U_ZERO_ERROR;
            ucal_setMillis(calendar, time, &error);
            return std::pair(int64_t(ucal_get(calendar, UCAL_ZONE_OFFSET, &error)) + ucal_get(calendar, UCAL_DST_OFFSET, &error),
                             ucal_get(calendar, UCAL_DST_OFFSET, &error) != 0);
        };
        double time = double(around - 400 * kDay);
        for (int change = 0; change < 2; ++change) {
            UErrorCode error = U_ZERO_ERROR;
            offsetAt(time);
            UDate next = 0;
            if (!ucal_getTimeZoneTransitionDate(calendar, UCAL_TZ_TRANSITION_NEXT, &next, &error) || U_FAILURE(error) ||
                next > double(around + 400 * kDay)) break;
            const int64_t before = offsetAt(next - 1).first;
            const auto [after, summer] = offsetAt(next);
            const int64_t local = int64_t(next) + before;
            const sys_days day{floor<days>(milliseconds(local))};
            const year_month_day date(day);
            const Wall wall{day, int((local - day.time_since_epoch().count() * kDay) / 1000)};
            const bool lastOne = year_month_day(day + days(7)).month() != date.month();
            static const char *kNames[] = {"SU", "MO", "TU", "WE", "TH", "FR", "SA"};
            Component part{summer ? "DAYLIGHT" : "STANDARD", {}, {}};
            put(part, "DTSTART", compact(wall, false));
            put(part, "TZOFFSETFROM", offset(before));
            put(part, "TZOFFSETTO", offset(after));
            put(part, "RRULE", "FREQ=YEARLY;BYMONTH=" + std::to_string(unsigned(date.month())) + ";BYDAY=" +
                               (lastOne ? "-1" : std::to_string((unsigned(date.day()) - 1) / 7 + 1)) + kNames[weekday(day).c_encoding()]);
            zone.parts.push_back(std::move(part));
            time = next + 1000;
        }
        if (zone.parts.size() < 2) {
            const int64_t always = offsetAt(double(around)).first;
            Component part{"STANDARD", {}, {}};
            put(part, "DTSTART", "19700101T000000");
            put(part, "TZOFFSETFROM", offset(always));
            put(part, "TZOFFSETTO", offset(always));
            zone.parts = {part};
        }
        return zone;
    }

    int64_t now() { return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count(); }

    Component emptyCalendar() {
        Component calendar{"VCALENDAR", {}, {}};
        put(calendar, "VERSION", "2.0");
        put(calendar, "PRODID", "-//RE:WTF//EN");
        return calendar;
    }

    void touch(Component &item) {
        put(item, "DTSTAMP", utcStamp(now()));
        put(item, "LAST-MODIFIED", utcStamp(now()));
        put(item, "SEQUENCE", std::to_string(std::clamp(std::atoi(item.value("SEQUENCE").c_str()), 0, 1'000'000) + 1));
    }

    std::string quoted(std::string value) {
        std::erase_if(value, [](char c) { return c == '"' || static_cast<unsigned char>(c) < 0x20; });
        return "\"" + value + "\"";
    }

    void addPerson(Component &item, const char *name, const ics::Person &person, bool guest) {
        std::string address = person.address;
        std::erase_if(address, [](char c) { return static_cast<unsigned char>(c) <= 0x20; });
        if (address.empty()) return;
        std::string parameters = person.name.empty() ? "" : ";CN=" + quoted(person.name);
        const std::string status = upper(person.status);
        const bool known = status == "ACCEPTED" || status == "DECLINED" || status == "TENTATIVE";
        if (guest) parameters += ";ROLE=REQ-PARTICIPANT;PARTSTAT=" + (known ? status : "NEEDS-ACTION") + ";RSVP=" + (known ? "FALSE" : "TRUE");
        item.lines.push_back(lineOf(name + parameters + ":mailto:" + address));
    }

    // Puts what the user can change in the component. Times only when asked.
    void fill(Component &item, const ics::Event &event, Zones &zones, bool times) {
        putText(item, "SUMMARY", event.title);
        putText(item, "LOCATION", event.place);
        if (unescaped(item.value("DESCRIPTION")) != text::trim(event.text)) {
            put(item, "DESCRIPTION", escaped(event.text));
            item.drop("X-ALT-DESC"); // the same text with markup; it would be the old one
        }
        if (times) {
            const std::string zone = event.zone.empty() ? ics::localZone() : event.zone;
            item.drop("DURATION");
            putTime(item, "DTSTART", event.start, event.allDay, zone, zones);
            putTime(item, "DTEND", std::max(event.end, event.start), event.allDay, zone, zones);
        }
        put(item, "TRANSP", event.free ? "TRANSPARENT" : "OPAQUE");
        put(item, "CLASS", event.secret ? "PRIVATE" : "");
        put(item, "X-MAILCREACT-MEETING", event.link);
        // Answers of guests that stay are kept, as the line was.
        std::vector<ics::Person> added;
        for (const ics::Person &person: event.people) {
            if (std::ranges::none_of(item.lines, [&](const Line &line) {
                return line.name == "ATTENDEE" && text::lower(personOf(line).address) == text::lower(person.address);
            })) added.push_back(person);
        }
        std::erase_if(item.lines, [&](const Line &line) {
            return line.name == "ATTENDEE" && std::ranges::none_of(event.people, [&](const ics::Person &person) {
                return text::lower(person.address) == text::lower(personOf(line).address);
            });
        });
        for (const ics::Person &person: added) addPerson(item, "ATTENDEE", person, true);
        if (event.people.empty()) item.drop("ORGANIZER");
        else if (!item.find("ORGANIZER")) addPerson(item, "ORGANIZER", event.organizer, false);
        if (eventOf(item, false, 0, 0).alarm != event.alarm) {
            std::erase_if(item.parts, [](const Component &part) { return part.name == "VALARM" && upper(part.value("ACTION")) != "EMAIL"; });
            if (event.alarm >= 0) {
                Component alarm{"VALARM", {}, {}};
                put(alarm, "ACTION", "DISPLAY");
                put(alarm, "DESCRIPTION", "Reminder");
                put(alarm, "TRIGGER", "-PT" + std::to_string(event.alarm) + "M");
                item.parts.push_back(std::move(alarm));
            }
        }
    }

    std::string cleanRule(const std::string &rule) {
        std::string result;
        for (const char c: upper(rule)) {
            if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '=' || c == ';' || c == ',' || c == '-' || c == '+') result += c;
        }
        return result;
    }

    // Moves every time in the line by the same step on the clock.
    void shift(Line &line, int64_t step) {
        std::string moved;
        for (const std::string &value: split(line.value, ',')) {
            const std::string given = text::trim(value);
            const std::optional<Wall> wall = wallOf(given);
            if (!wall) continue;
            const int64_t time = plain(*wall) + step;
            const sys_days day{floor<days>(milliseconds(time))};
            moved += (moved.empty() ? "" : ",") + compact({day, int((time - day.time_since_epoch().count() * kDay) / 1000)}, given.size() < 15) +
                     (given.ends_with('Z') ? "Z" : "");
        }
        line = lineOf(line.raw.substr(0, line.raw.size() - line.value.size()) + moved);
    }

    // "Every Monday" becomes "every Tuesday" when the series moves a day.
    std::string shiftedRule(const std::string &rule, int64_t dayStep) {
        const Rule parsed = ruleOf(rule);
        if (parsed.frequency != "WEEKLY" || parsed.days.empty() || dayStep == 0) return rule;
        static const char *kNames[] = {"SU", "MO", "TU", "WE", "TH", "FR", "SA"};
        std::string days, result;
        for (const auto &[which, day]: parsed.days) days += (days.empty() ? "" : ",") + std::string(kNames[(int64_t(day.c_encoding()) + dayStep % 7 + 7) % 7]);
        for (const std::string &part: split(rule, ';')) result += (result.empty() ? "" : ";") + (upper(part).starts_with("BYDAY=") ? "BYDAY=" + days : part);
        return result;
    }

    Component *master(Component &calendar) {
        Component *found = nullptr;
        for (Component &part: calendar.parts) {
            if (part.name != "VEVENT") continue;
            if (!part.find("RECURRENCE-ID")) return &part;
            if (!found) found = &part;
        }
        return found;
    }

    Component *exception(Component &calendar, int64_t at, Zones &zones) {
        for (Component &part: calendar.parts) {
            if (part.name != "VEVENT") continue;
            if (const auto original = timeOf(part, "RECURRENCE-ID", zones); original && original->real == at) return &part;
        }
        return nullptr;
    }

    // Every zone that is named must be described too.
    void describeZones(Component &calendar, Zones &zones) {
        std::map<std::string, int64_t> named;
        for (const Component &part: calendar.parts) {
            if (part.name == "VTIMEZONE") continue;
            for (const Line &line: part.lines) {
                const auto zone = line.parameters.find("TZID");
                const auto time = timeOf(line, line.value, zones);
                if (zone != line.parameters.end() && time) named.emplace(zone->second, time->real);
            }
        }
        for (const Component *zone: all(calendar, "VTIMEZONE")) named.erase(zone->value("TZID"));
        for (const auto &[zone, time]: named) calendar.parts.insert(calendar.parts.begin(), zoneOf(zone, time, zones));
    }

    // Puts the time of one in the series down in the way the series writes its times.
    void putOriginal(Component &item, const std::string &name, const Component &series, int64_t at, Zones &zones) {
        const auto start = timeOf(series, "DTSTART", zones);
        if (!start) return;
        const Line &line = *series.find("DTSTART");
        const std::string parameters = line.raw.substr(line.raw.find("DTSTART") + 7, line.raw.size() - line.value.size() - line.raw.find("DTSTART") - 8);
        const std::string value = start->zone == "UTC" ? utcStamp(at) : compact(zones.wall(at, start->zone), start->wholeDay);
        item.lines.push_back(lineOf(name + parameters + ":" + value));
    }
}

std::string ics::kind(const std::string &data) {
    const Component root = parse(data);
    if (root.name == "VCARD") return "contact";
    if (!all(root, "VEVENT").empty()) return "event";
    return all(root, "VTODO").empty() ? "" : "task";
}

ics::Span ics::span(const std::string &data) {
    const Component root = parse(data);
    Zones zones(root);
    Span span{INT64_MAX, 0};
    for (const Component *item: all(root, "VEVENT")) {
        const std::optional<Time> start = timeOf(*item, "DTSTART", zones);
        if (!start) continue;
        span.start = std::min(span.start, start->real);
        const bool repeats = item->find("RRULE") || item->find("RDATE");
        span.end = repeats ? INT64_MAX : std::max(span.end, start->real + lengthOf(*item, *start, zones));
        if (repeats) break;
    }
    // Changed occurrences may lie before the first one.
    if (span.end == INT64_MAX) {
        for (const Component *item: all(root, "VEVENT")) {
            if (const auto start = timeOf(*item, "DTSTART", zones)) span.start = std::min(span.start, start->real);
        }
    }
    return span.start == INT64_MAX ? Span{} : span;
}

std::vector<ics::Event> ics::events(const std::string &data, int64_t from, int64_t to) {
    const Component root = parse(data);
    Zones zones(root);
    std::vector<Event> result;
    std::set<int64_t> replaced; // occurrences that have their own entry
    const std::vector<const Component *> items = all(root, "VEVENT");
    const auto add = [&](const Component &item, bool wholeDay, int64_t start, int64_t length, int64_t at) {
        if (start >= to || (start + length <= from && start < from)) return;
        result.push_back(eventOf(item, wholeDay, start, length));
        result.back().at = at;
    };
    for (const Component *item: items) {
        const std::optional<Time> original = timeOf(*item, "RECURRENCE-ID", zones);
        if (!original) continue;
        replaced.insert(original->real);
        const std::optional<Time> start = timeOf(*item, "DTSTART", zones);
        if (start && upper(item->value("STATUS")) != "CANCELLED") {
            add(*item, start->wholeDay, start->real, lengthOf(*item, *start, zones), original->real);
        }
    }
    for (const Component *item: items) {
        const std::optional<Time> start = timeOf(*item, "DTSTART", zones);
        if (!start || item->find("RECURRENCE-ID") || upper(item->value("STATUS")) == "CANCELLED") continue;
        const int64_t length = lengthOf(*item, *start, zones);
        const auto listed = [&](const char *name) {
            std::set<int64_t> times;
            for (const Line &line: item->lines) {
                if (line.name != name) continue;
                for (const std::string &value: split(line.value, ',')) {
                    if (const auto time = timeOf(line, text::trim(value), zones)) times.insert(time->real);
                }
            }
            return times;
        };
        const std::set<int64_t> skipped = listed("EXDATE");
        std::set<int64_t> starts = listed("RDATE");
        if (const Line *rule = item->find("RRULE")) {
            repeat(ruleOf(rule->value), *item->find("DTSTART"), *start, to, zones, [&](int64_t time) {
                if (time + length + kDay >= from) starts.insert(time);
            });
        } else {
            starts.insert(start->real);
        }
        for (const int64_t time: starts) if (!skipped.contains(time) && !replaced.contains(time)) {
            add(*item, start->wholeDay, time, length, item->find("RRULE") || item->find("RDATE") ? time : 0);
        }
    }
    return result;
}

ics::Task ics::task(const std::string &data) {
    const Component root = parse(data);
    Zones zones(root);
    const std::vector<const Component *> items = all(root, "VTODO");
    if (items.empty()) return {};
    const Component &item = *items[0];
    const std::optional<Time> due = timeOf(item, "DUE", zones);
    const int priority = std::atoi(item.value("PRIORITY").c_str());
    return {unescaped(item.value("SUMMARY")), unescaped(item.value("DESCRIPTION")), due ? due->real : 0,
            upper(item.value("STATUS")) == "COMPLETED" || item.find("COMPLETED") != nullptr, priority >= 1 && priority <= 4,
            text::clean(item.value("RRULE"))};
}

ics::Contact ics::contact(const std::string &data) {
    const Component card = parse(data);
    Contact contact;
    contact.name = unescaped(card.value("FN"));
    if (contact.name.empty()) contact.name = nameOf(card.value("N"));
    const std::vector<std::string> company = pieces(card.value("ORG"), ';');
    if (!company.empty()) contact.company = unescaped(company[0]);
    contact.emails = values(card, "EMAIL");
    contact.phones = values(card, "TEL");
    contact.job = unescaped(card.value("TITLE"));
    contact.note = unescaped(card.value("NOTE"));
    for (const std::string &part: pieces(card.value("ADR"), ';')) {
        const std::string piece = unescaped(part);
        if (!piece.empty()) contact.address += (contact.address.empty() ? "" : ", ") + piece;
    }
    std::string day = text::trim(card.value("BDAY"));
    std::erase(day, '-');
    if (wallOf(day)) contact.birthday = day.substr(0, 4) + "-" + day.substr(4, 2) + "-" + day.substr(6, 2);
    for (const std::string &group: pieces(card.value("CATEGORIES"), ',')) if (const std::string name = unescaped(group); !name.empty()) contact.groups.push_back(name);
    contact.photo = photoOf(card);
    return contact;
}

ics::Event ics::event(const std::string &data) {
    Component root = parse(data);
    Zones zones(root);
    const Component *item = master(root);
    if (!item) return {};
    const auto start = timeOf(*item, "DTSTART", zones);
    return start ? eventOf(*item, start->wholeDay, start->real, lengthOf(*item, *start, zones)) : eventOf(*item, false, 0, 0);
}

std::string ics::write(const Event &event) {
    Component calendar = emptyCalendar(), item{"VEVENT", {}, {}};
    Zones zones(calendar);
    put(item, "UID", event.uid.empty() ? mime::random(16) : event.uid);
    put(item, "CREATED", utcStamp(now()));
    fill(item, event, zones, true);
    put(item, "RRULE", cleanRule(event.rule));
    put(item, "X-MAILCREACT-SERIES", event.series);
    touch(item);
    put(item, "SEQUENCE", "0");
    calendar.parts.push_back(std::move(item));
    describeZones(calendar, zones);
    return print(calendar);
}

std::string ics::change(const std::string &data, const Event &event, Scope scope) {
    if (data.empty()) return write(event);
    Component calendar = parse(data);
    Zones zones(calendar);
    Component *series = master(calendar);
    if (!series) return write(event);
    const bool repeats = series->find("RRULE") || series->find("RDATE");
    if (repeats && scope == Scope::one && event.at) {
        if (Component *old = exception(calendar, event.at, zones)) {
            fill(*old, event, zones, true);
            touch(*old);
        } else {
            Component single = *series;
            for (const char *name: {"RRULE", "RDATE", "EXDATE", "RECURRENCE-ID"}) single.drop(name);
            putOriginal(single, "RECURRENCE-ID", *series, event.at, zones);
            fill(single, event, zones, true);
            touch(single);
            calendar.parts.push_back(std::move(single));
        }
    } else if (repeats && event.at) {
        // The times are those of one in the series; the series moves by the same step.
        const auto start = timeOf(*series, "DTSTART", zones);
        const Event before = ics::event(data);
        Event whole = event;
        const std::string zone = event.zone.empty() ? localZone() : event.zone;
        const Component *single = exception(calendar, event.at, zones);
        const auto singleStart = single ? timeOf(*single, "DTSTART", zones) : std::nullopt;
        const int64_t shown = singleStart ? singleStart->real : event.at;
        const int64_t step = plain(zones.wall(event.start, zone)) - plain(zones.wall(shown, zone));
        const Wall first = zones.wall(start->real, zone);
        const int64_t moved = plain(first) + step;
        const sys_days day{floor<days>(milliseconds(moved))};
        whole.start = zones.real({day, int((moved - day.time_since_epoch().count() * kDay) / 1000)}, zone);
        whole.end = whole.start + (event.end - event.start);
        const bool timed = step != 0 || event.end - event.start != before.end - before.start || event.allDay != before.allDay || zone != before.zone;
        const int64_t dayStep = (day - first.day).count();
        std::string rule = cleanRule(event.rule);
        if (rule == cleanRule(before.rule)) rule = shiftedRule(rule, dayStep);
        fill(*series, whole, zones, timed);
        put(*series, "RRULE", rule);
        touch(*series);
        if (rule.empty() || event.allDay != before.allDay) {
            series->drop("EXDATE");
            series->drop("RDATE");
            std::erase_if(calendar.parts, [](const Component &part) { return part.name == "VEVENT" && part.find("RECURRENCE-ID"); });
        } else if (step != 0) {
            for (Component &part: calendar.parts) {
                if (part.name != "VEVENT") continue;
                for (Line &line: part.lines) if (line.name == "EXDATE" || line.name == "RDATE" || line.name == "RECURRENCE-ID") shift(line, step);
            }
        }
    } else {
        fill(*series, event, zones, true);
        put(*series, "RRULE", cleanRule(event.rule));
        touch(*series);
    }
    describeZones(calendar, zones);
    return print(calendar);
}

std::string ics::without(const std::string &data, int64_t at) {
    Component calendar = parse(data);
    Zones zones(calendar);
    std::erase_if(calendar.parts, [&](const Component &part) {
        const auto original = part.name == "VEVENT" ? timeOf(part, "RECURRENCE-ID", zones) : std::nullopt;
        return original && original->real == at;
    });
    if (Component *series = master(calendar)) {
        putOriginal(*series, "EXDATE", *series, at, zones);
        touch(*series);
    }
    return print(calendar);
}

std::string ics::answered(const std::string &data, const std::string &address, const std::string &status, int64_t at) {
    Component calendar = parse(data);
    Zones zones(calendar);
    const auto answer = [&](Component &item) {
        for (Line &line: item.lines) {
            if (line.name != "ATTENDEE") continue;
            Person person = personOf(line);
            if (text::lower(person.address) != text::lower(address)) continue;
            person.status = status;
            Component one;
            addPerson(one, "ATTENDEE", person, true);
            if (!one.lines.empty()) line = one.lines[0];
        }
    };
    Component *series = master(calendar);
    if (at && series && (series->find("RRULE") || series->find("RDATE")) && !exception(calendar, at, zones)) {
        const auto start = timeOf(*series, "DTSTART", zones);
        Component single = *series;
        for (const char *name: {"RRULE", "RDATE", "EXDATE"}) single.drop(name);
        putOriginal(single, "RECURRENCE-ID", *series, at, zones);
        Event event = eventOf(*series, start->wholeDay, at, lengthOf(*series, *start, zones));
        fill(single, event, zones, true);
        calendar.parts.push_back(std::move(single));
    }
    for (Component &part: calendar.parts) {
        if (part.name != "VEVENT") continue;
        const auto original = timeOf(part, "RECURRENCE-ID", zones);
        if (!at || !series || (original ? original->real == at : !series->find("RRULE") && !series->find("RDATE"))) answer(part);
    }
    describeZones(calendar, zones);
    return print(calendar);
}

std::string ics::message(const std::string &data, const std::string &method, int64_t at, const Person &from, const Event &proposed) {
    Component calendar = parse(data);
    Zones zones(calendar);
    calendar.drop("METHOD");
    calendar.lines.push_back(lineOf("METHOD:" + method));
    const bool guest = method == "REPLY" || method == "COUNTER";
    if (at) {
        if (Component *single = exception(calendar, at, zones)) {
            const Component kept = *single;
            std::erase_if(calendar.parts, [](const Component &part) { return part.name == "VEVENT"; });
            calendar.parts.push_back(kept);
        } else if (Component *series = master(calendar)) {
            const auto start = timeOf(*series, "DTSTART", zones);
            const bool repeats = series->find("RRULE") || series->find("RDATE");
            if (start && repeats) {
                Component one = *series;
                for (const char *name: {"RRULE", "RDATE", "EXDATE"}) one.drop(name);
                putOriginal(one, "RECURRENCE-ID", *series, at, zones);
                fill(one, eventOf(*series, start->wholeDay, at, lengthOf(*series, *start, zones)), zones, true);
                std::erase_if(calendar.parts, [](const Component &part) { return part.name == "VEVENT"; });
                calendar.parts.push_back(std::move(one));
            }
        }
    }
    for (Component &part: calendar.parts) {
        if (part.name != "VEVENT") continue;
        std::erase_if(part.parts, [](const Component &inner) { return inner.name == "VALARM"; });
        // What only this app knows stays here.
        part.drop("X-MAILCREACT-SERIES");
        put(part, "DTSTAMP", utcStamp(now()));
        if (method == "CANCEL") {
            put(part, "STATUS", "CANCELLED");
            put(part, "SEQUENCE", std::to_string(std::clamp(std::atoi(part.value("SEQUENCE").c_str()), 0, 1'000'000) + 1));
        }
        if (guest) {
            part.drop("ATTENDEE");
            addPerson(part, "ATTENDEE", from, true);
        }
        if (method == "COUNTER") {
            const std::string zone = proposed.zone.empty() ? localZone() : proposed.zone;
            part.drop("DURATION");
            putTime(part, "DTSTART", proposed.start, proposed.allDay, zone, zones);
            putTime(part, "DTEND", proposed.end, proposed.allDay, zone, zones);
        }
    }
    describeZones(calendar, zones);
    return print(calendar);
}

std::string ics::method(const std::string &data) { return upper(text::trim(parse(data).value("METHOD"))); }

int ics::sequence(const std::string &data) {
    Component calendar = parse(data);
    const Component *item = master(calendar);
    return item ? std::atoi(item->value("SEQUENCE").c_str()) : 0;
}

std::string ics::write(const Task &task) { return change("", task); }

std::string ics::change(const std::string &data, const Task &task) {
    Component calendar = data.empty() ? emptyCalendar() : parse(data);
    Zones zones(calendar);
    auto found = std::ranges::find(calendar.parts, "VTODO", &Component::name);
    if (found == calendar.parts.end()) {
        Component item{"VTODO", {}, {}};
        put(item, "UID", mime::random(16));
        put(item, "CREATED", utcStamp(now()));
        calendar.parts.push_back(std::move(item));
        found = calendar.parts.end() - 1;
    }
    Component &item = *found;
    putText(item, "SUMMARY", task.title);
    putText(item, "DESCRIPTION", task.text);
    const auto due = timeOf(item, "DUE", zones);
    if ((due ? due->real : 0) != task.due) {
        if (!task.due) item.drop("DUE");
        // A task that was due at a moment stays that way.
        else if (due && !due->wholeDay) putTime(item, "DUE", task.due, false, due->zone.empty() ? localZone() : due->zone, zones);
        else putTime(item, "DUE", task.due, true, "", zones);
        item.drop("DTSTART"); // may not come after the new date
    }
    const int priority = std::atoi(item.value("PRIORITY").c_str());
    if (task.starred != (priority >= 1 && priority <= 4)) put(item, "PRIORITY", task.starred ? "1" : "");
    put(item, "RRULE", cleanRule(task.rule));
    const bool done = upper(item.value("STATUS")) == "COMPLETED" || item.find("COMPLETED");
    if (done != task.done || !item.find("STATUS")) {
        put(item, "STATUS", task.done ? "COMPLETED" : "NEEDS-ACTION");
        put(item, "COMPLETED", task.done ? utcStamp(now()) : "");
        put(item, "PERCENT-COMPLETE", task.done ? "100" : "");
    }
    touch(item);
    describeZones(calendar, zones);
    return print(calendar);
}

int64_t ics::nextDue(const Task &task) {
    if (task.rule.empty() || !task.due) return 0;
    Component none;
    Zones zones(none);
    Time start{zones.wall(task.due, "")};
    start.real = task.due;
    int64_t next = 0;
    repeat(ruleOf(task.rule), lineOf("DUE:"), start, task.due + 1500 * kDay, zones, [&](int64_t time) {
        if (!next && time > task.due) next = time;
    });
    return next;
}

std::string ics::write(const Contact &contact) { return change("", contact); }

std::string ics::change(const std::string &data, const Contact &contact) {
    Component card = data.empty() ? Component{"VCARD", {}, {}} : parse(data);
    if (data.empty()) {
        put(card, "VERSION", "3.0");
        put(card, "UID", mime::random(16));
    }
    const Contact before = data.empty() ? Contact{} : ics::contact(data);
    if (before.name != contact.name || !card.find("FN")) {
        put(card, "FN", escaped(contact.name.empty() ? " " : contact.name));
        const size_t space = contact.name.rfind(' ');
        const std::string family = space == std::string::npos ? "" : contact.name.substr(space + 1);
        put(card, "N", escaped(family) + ";" + escaped(contact.name.substr(0, space)) + ";;;");
    }
    if (before.company != contact.company) put(card, "ORG", escaped(contact.company));
    if (before.job != contact.job) put(card, "TITLE", escaped(contact.job));
    if (before.note != contact.note) put(card, "NOTE", escaped(contact.note));
    if (before.birthday != contact.birthday) put(card, "BDAY", contact.birthday);
    if (before.address != contact.address) put(card, "ADR", contact.address.empty() ? "" : ";;" + escaped(contact.address) + ";;;;");
    if (before.groups != contact.groups) {
        std::string groups;
        for (const std::string &group: contact.groups) groups += (groups.empty() ? "" : ",") + escaped(group);
        put(card, "CATEGORIES", groups);
    }
    if (before.photo != contact.photo) {
        const size_t comma = contact.photo.find(";base64,");
        card.drop("PHOTO");
        if (comma != std::string::npos) {
            const bool four = text::trim(card.value("VERSION")).starts_with('4');
            card.lines.push_back(lineOf(four ? "PHOTO:" + contact.photo
                                             : "PHOTO;ENCODING=b;TYPE=" + upper(contact.photo.substr(11, comma - 11)) + ":" + contact.photo.substr(comma + 8)));
        }
    }
    // A number that stays keeps what it was called: work, mobile.
    const auto list = [&](const char *name, const std::vector<std::string> &wanted) {
        const std::vector<std::string> old = values(card, name);
        std::erase_if(card.lines, [&](const Line &line) {
            if (line.name != name) return false;
            Component one{"", {line}, {}};
            const std::vector<std::string> value = values(one, name);
            return value.empty() || !has(wanted, value[0]);
        });
        for (const std::string &value: wanted) if (!value.empty() && !has(old, value)) card.lines.push_back(lineOf(std::string(name) + ":" + escaped(value)));
    };
    list("EMAIL", contact.emails);
    list("TEL", contact.phones);
    put(card, "REV", utcStamp(now()));
    return print(card);
}

std::vector<std::string> ics::items(const std::string &data) {
    const std::vector<Line> lines = linesOf(data);
    Component root;
    for (size_t at = 0; at < lines.size();) read(lines, at, root, 0);
    std::vector<std::string> result;
    for (const Component &top: root.parts) {
        if (top.name == "VCARD") result.push_back(print(top));
        if (top.name != "VCALENDAR") continue;
        std::map<std::string, Component> byId;
        std::vector<std::string> order;
        int nameless = 0;
        for (const Component &part: top.parts) {
            if (part.name != "VEVENT" && part.name != "VTODO") continue;
            std::string id = part.name + part.value("UID");
            if (part.value("UID").empty()) id += "#" + std::to_string(nameless++);
            auto found = byId.find(id);
            if (found == byId.end()) {
                order.push_back(id);
                found = byId.emplace(id, emptyCalendar()).first;
            }
            Component copy = part;
            if (part.value("UID").empty()) put(copy, "UID", mime::random(16));
            found->second.parts.push_back(std::move(copy));
        }
        for (const std::string &id: order) {
            Component &calendar = byId[id];
            std::set<std::string> named;
            for (const Component &part: calendar.parts) {
                for (const Line &line: part.lines) if (const auto zone = line.parameters.find("TZID"); zone != line.parameters.end()) named.insert(zone->second);
            }
            for (const Component *zone: all(top, "VTIMEZONE")) {
                if (named.contains(zone->value("TZID"))) calendar.parts.insert(calendar.parts.begin(), *zone);
            }
            result.push_back(print(calendar));
        }
    }
    return result;
}

std::string ics::join(const std::vector<std::string> &items, bool contacts) {
    if (contacts) {
        std::string result;
        for (const std::string &item: items) result += print(parse(item));
        return result;
    }
    Component calendar = emptyCalendar();
    std::set<std::string> zones;
    for (const std::string &item: items) {
        for (Component &part: parse(item).parts) {
            if (part.name == "VTIMEZONE" && !zones.insert(part.value("TZID")).second) continue;
            part.drop("X-MAILCREACT-SERIES");
            calendar.parts.insert(part.name == "VTIMEZONE" ? calendar.parts.begin() : calendar.parts.end(), std::move(part));
        }
    }
    return print(calendar);
}

int64_t ics::real(const std::string &wall, const std::string &zone) {
    std::string digitsOnly = wall;
    std::erase_if(digitsOnly, [](char c) { return c == '-' || c == ':'; });
    if (digitsOnly.size() == 13) digitsOnly += "00";
    const std::optional<Wall> value = wallOf(digitsOnly);
    Component none;
    Zones zones(none);
    return value ? zones.real(*value, zone) : 0;
}

std::string ics::wall(int64_t time, const std::string &zone) {
    Component none;
    Zones zones(none);
    const std::string value = compact(zones.wall(time, zone), false);
    return value.substr(0, 4) + "-" + value.substr(4, 2) + "-" + value.substr(6, 5) + ":" + value.substr(11, 2);
}

std::string ics::localZone() {
    UChar name[128];
    UErrorCode error = U_ZERO_ERROR;
    const int32_t length = ucal_getDefaultTimeZone(name, 128, &error);
    return U_SUCCESS(error) && length > 0 ? text::narrow(std::wstring(reinterpret_cast<wchar_t *>(name), size_t(length))) : "UTC";
}

std::string ics::windowsZone(const std::string &zone) {
    const std::wstring wide = text::wide(zone.empty() ? localZone() : zone);
    UChar name[128];
    UErrorCode error = U_ZERO_ERROR;
    const int32_t length = ucal_getWindowsTimeZoneID(reinterpret_cast<const UChar *>(wide.c_str()), -1, name, 128, &error);
    return U_SUCCESS(error) && length > 0 ? text::narrow(std::wstring(reinterpret_cast<wchar_t *>(name), size_t(length))) : "UTC";
}

std::vector<std::string> ics::zones() {
    std::vector<std::string> result;
    UErrorCode error = U_ZERO_ERROR;
    UEnumeration *list = ucal_openTimeZoneIDEnumeration(UCAL_ZONE_TYPE_CANONICAL_LOCATION, nullptr, nullptr, &error);
    if (U_FAILURE(error)) return result;
    for (int32_t length = 0; const char *name = uenum_next(list, &length, &error);) result.emplace_back(name, size_t(length));
    uenum_close(list);
    std::ranges::sort(result);
    return result;
}

int64_t ics::utc(const std::string &iso) {
    if (iso.size() < 19) return 0;
    const std::optional<Wall> wall = wallOf(iso.substr(0, 4) + iso.substr(5, 2) + iso.substr(8, 2) + "T" + iso.substr(11, 2) +
                                            iso.substr(14, 2) + iso.substr(17, 2));
    if (!wall) return 0;
    int64_t time = plain(*wall);
    if (const size_t sign = iso.find_first_of("+-", 19); sign != std::string::npos) {
        const int64_t offset = (digits(iso, sign + 1, 2) * 60 + digits(iso, sign + 4, 2)) * 60'000LL;
        time -= iso[sign] == '+' ? offset : -offset;
    }
    return time;
}

int64_t ics::midnight(const std::string &iso) {
    if (iso.size() < 10) return 0;
    const std::optional<Wall> wall = wallOf(iso.substr(0, 4) + iso.substr(5, 2) + iso.substr(8, 2));
    Zones zones{Component{}};
    return wall ? zones.real(*wall, "") : 0;
}
