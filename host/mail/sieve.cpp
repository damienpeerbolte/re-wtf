#include "sieve.h"

#include "imap.h"
#include "mime.h"
#include "text.h"

#include <algorithm>
#include <set>
#include <sstream>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>

namespace {
    using winrt::Windows::Data::Json::JsonArray;
    using winrt::Windows::Data::Json::JsonObject;

    constexpr const char *kName = "mailcreact";
    constexpr int kPort = 4190;

    std::string string(const JsonObject &json, const wchar_t *name) { return winrt::to_string(json.GetNamedString(name, L"")); }

    std::string quote(const std::string &value) {
        std::string out = "\"";
        for (const char c: value) {
            if (c == '"' || c == '\\') out += '\\';
            if (c != '\r' && c != '\0') out += c;
        }
        return out + "\"";
    }

    std::string literal(const std::string &value) { return "{" + std::to_string(value.size()) + "+}\r\n" + value; }

    std::string day(int64_t milliseconds) {
        const time_t seconds = milliseconds / 1000;
        tm local{};
        localtime_s(&local, &seconds);
        char out[16];
        strftime(out, sizeof out, "%Y-%m-%d", &local);
        return out;
    }

    // Empty when the server cannot do this.
    std::string test(const JsonObject &condition) {
        const std::string field = string(condition, L"field"), op = string(condition, L"op");
        const char *part = field == "from" ? "\"from\"" : field == "to" ? "[\"to\", \"cc\"]" : field == "subject" ? "\"subject\"" : nullptr;
        if (!part) return {};
        std::string values;
        std::istringstream words(string(condition, L"value"));
        for (std::string word; std::getline(words, word, ';');) {
            word = text::trim(word);
            if (word.empty()) continue;
            if (op == "starts" || op == "ends") {
                std::string plain;
                for (const char c: word) {
                    if (c == '*' || c == '?' || c == '\\') plain += '\\';
                    plain += c;
                }
                word = op == "starts" ? plain + "*" : "*" + plain;
            }
            values += (values.empty() ? "" : ", ") + quote(word);
        }
        if (values.empty()) return {};
        const char *how = op == "is" ? ":is" : op == "starts" || op == "ends" ? ":matches" : ":contains";
        const std::string body = std::string("header ") + how + " " + part + " [" + values + "]";
        return op == "not" ? "not " + body : body;
    }
}

sieve::Script sieve::write(const std::vector<JsonObject> &rules, const std::optional<JsonObject> &vacation,
                           const std::vector<MailFolder> &folders, const std::string &address) {
    std::set<std::string> needs;
    Script script;
    std::string body;
    const auto pathOf = [&](const auto &fits) {
        const auto found = std::ranges::find_if(folders, fits);
        return found == folders.end() ? std::string() : imap::decodeFolderName(found->path);
    };
    if (vacation) {
        needs.insert({"vacation", "date", "relational"});
        const auto from = int64_t(vacation->GetNamedNumber(L"from", 0)), to = int64_t(vacation->GetNamedNumber(L"to", 0));
        std::string when = "currentdate :value \"ge\" \"date\" " + quote(day(from));
        if (to) when += ",\n    currentdate :value \"le\" \"date\" " + quote(day(to));
        const std::string subject = string(*vacation, L"subject");
        body += "if allof(" + when + ") {\n    vacation :days 4 :addresses [" + quote(address) + "]" +
                (subject.empty() ? "" : " :subject " + quote(subject)) + " " + quote(string(*vacation, L"text")) + ";\n}\n";
    }
    for (const JsonObject &rule: rules) {
        std::string tests, actions;
        bool possible = true;
        for (const auto &entry: rule.GetNamedArray(L"when", JsonArray())) {
            const std::string one = test(entry.GetObject());
            possible = possible && !one.empty();
            tests += (tests.empty() ? "" : ", ") + one;
        }
        std::set<std::string> used;
        std::string flags, target;
        for (const auto &entry: rule.GetNamedArray(L"do", JsonArray())) {
            const JsonObject action = entry.GetObject();
            const std::string kind = string(action, L"kind"), value = string(action, L"value");
            if (kind == "read" || kind == "flag" || (kind == "label" && imap::isKeyword(value))) {
                flags += "    addflag " + quote(kind == "read" ? "\\Seen" : kind == "flag" ? "\\Flagged" : value) + ";\n";
                used.insert("imap4flags");
            } else if (kind == "move" || kind == "archive" || kind == "junk" || kind == "delete") {
                const std::string role = kind == "delete" ? "trash" : kind;
                target = pathOf([&](const MailFolder &folder) {
                    return kind == "move" ? std::to_string(folder.id) == value : folder.role == role;
                });
                possible = possible && !target.empty();
                used.insert("fileinto");
            } else {
                possible = false;
            }
        }
        if (!possible || tests.empty() || (flags.empty() && target.empty())) {
            ++script.skipped;
            continue;
        }
        needs.merge(used);
        actions = flags + (target.empty() ? "" : "    fileinto " + quote(target) + ";\n");
        if (rule.GetNamedBoolean(L"stop", false)) actions += "    stop;\n";
        body += std::string("if ") + (rule.GetNamedBoolean(L"all", true) ? "allof(" : "anyof(") + tests + ") {\n" + actions + "}\n";
    }
    script.needs.assign(needs.begin(), needs.end());
    std::string list;
    for (const std::string &need: needs) list += (list.empty() ? "" : ", ") + quote(need);
    script.text = "# Written by RE:WTF. Changes made here are replaced by the app.\n" +
                  (list.empty() ? "" : "require [" + list + "];\n") + body;
    return script;
}

std::vector<std::string> sieve::Client::answer(const char *failure) {
    std::vector<std::string> lines;
    for (;;) {
        std::string line = stream_.line();
        // A literal: {12} at the end, then so many bytes and the rest of the line.
        while (line.ends_with("}") && line.rfind('{') != std::string::npos) {
            const size_t at = line.rfind('{');
            const long long size = std::strtoll(line.c_str() + at + 1, nullptr, 10);
            if (size < 0 || size > (1 << 20)) throw NetError("protocol", "a strange answer from the filter server");
            line = line.substr(0, at) + quote(stream_.bytes(size_t(size))) + stream_.line();
        }
        if (text::startsWithNoCase(line, "OK")) return lines;
        if (text::startsWithNoCase(line, "NO") || text::startsWithNoCase(line, "BYE")) throw NetError(failure, text::clean(line));
        lines.push_back(std::move(line));
        if (lines.size() > 1000) throw NetError("protocol", "an endless answer from the filter server");
    }
}

std::vector<std::string> sieve::Client::command(const std::string &text, const char *failure) {
    stream_.write(text + "\r\n");
    return answer(failure);
}

void sieve::Client::connect(const Server &imap, const std::string &user, const std::string &password, int port) {
    Server server = imap;
    server.port = port ? port : kPort;
    if (server.security == Security::Tls) server.security = Security::StartTls;
    stream_.connect(server);
    std::vector<std::string> greeting = answer();
    if (server.security == Security::StartTls) {
        command("STARTTLS");
        stream_.upgrade();
        greeting = answer(); // it says again what it can do
    }
    for (const std::string &line: greeting) {
        if (text::startsWithNoCase(line, "\"SIEVE\"")) extensions_ = " " + text::lower(line.substr(7)) + " ";
    }
    std::ranges::replace(extensions_, '"', ' ');
    using namespace std::string_literals;
    command("AUTHENTICATE \"PLAIN\" \"" + mime::toBase64("\0"s + user + "\0"s + password) + "\"", "login");
}

void sieve::Client::install(const Script &script) {
    for (const std::string &line: command("LISTSCRIPTS")) {
        const bool active = text::lower(line).ends_with(" active");
        if (active && !line.starts_with(quote(kName))) throw NetError("occupied", text::clean(line));
    }
    for (const std::string &need: script.needs) {
        if (extensions_.find(" " + need + " ") == std::string::npos) throw NetError("server", "the server lacks \"" + need + "\"");
    }
    command("PUTSCRIPT " + quote(kName) + " " + literal(script.text));
    command("SETACTIVE " + quote(kName));
    stream_.write("LOGOUT\r\n");
}
