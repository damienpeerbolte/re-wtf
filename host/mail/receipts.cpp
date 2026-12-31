#include "receipts.h"

#include "sql.h"
#include "text.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <initializer_list>

using sql::Query;
using winrt::Windows::Data::Json::JsonObject;

namespace {
    constexpr int kBatch = 150; // so other questions get their turn in between
    constexpr size_t kMaxText = 200'000;
    constexpr const char *kPlaces =
        "m.deleted = 0 AND m.folder IN (SELECT id FROM folders WHERE role NOT IN ('sent', 'drafts', 'junk', 'trash'))";

    bool letter(char c) { return std::isalpha(static_cast<unsigned char>(c)) || (c & 0x80); }
    bool digit(char c) { return c >= '0' && c <= '9'; }

    // Whole words only; a word that starts with * may also end a longer one, like energiefactuur.
    bool has(std::string_view lower, std::initializer_list<std::string_view> words) {
        for (std::string_view word: words) {
            const bool inside = word.starts_with('*');
            if (inside) word.remove_prefix(1);
            for (size_t at = lower.find(word); at != std::string_view::npos; at = lower.find(word, at + 1)) {
                const size_t end = at + word.size();
                if ((inside || at == 0 || !letter(lower[at - 1])) && (end == lower.size() || !letter(lower[end]))) return true;
            }
        }
        return false;
    }

    struct Amount {
        int64_t cents = 0;
        std::string currency;
    };

    // "1.234,56", "1,234.56", "12" or "12,-"
    std::optional<int64_t> cents(std::string_view line, size_t &at) {
        const size_t start = at;
        while (at < line.size() && (digit(line[at]) || ((line[at] == '.' || line[at] == ',') && at + 1 < line.size() && digit(line[at + 1])))) ++at;
        const std::string_view number = line.substr(start, at - start);
        if (number.empty()) return std::nullopt;
        const size_t mark = number.find_last_of(".,");
        const bool decimals = mark != std::string_view::npos && number.size() - mark == 3;
        int64_t value = 0;
        int digits = 0;
        for (const char c: number) {
            if (!digit(c)) continue;
            if (++digits > 11) return std::nullopt;
            value = value * 10 + (c - '0');
        }
        return decimals ? value : value * 100;
    }

    struct Sign {
        std::string_view text, currency;
    };
    constexpr std::array<Sign, 7> kSigns{{{"\xE2\x82\xAC", "EUR"}, {"eur", "EUR"}, {"euro", "EUR"}, {"$", "USD"}, {"usd", "USD"}, {"\xC2\xA3", "GBP"}, {"gbp", "GBP"}}};

    void skipSpace(std::string_view line, size_t &at) {
        while (at < line.size()) {
            if (line[at] == ' ' || line[at] == '\t' || line[at] == ':') ++at;
            else if (line.substr(at).starts_with("\xC2\xA0")) at += 2;
            else break;
        }
    }

    std::string_view signAt(std::string_view line, size_t at, size_t *length = nullptr) {
        std::string_view found;
        size_t size = 0;
        for (const Sign &sign: kSigns) {
            if (!line.substr(at).starts_with(sign.text) || sign.text.size() < size) continue;
            const size_t end = at + sign.text.size();
            if (letter(sign.text[0]) && !(sign.text[0] & 0x80) &&
                ((at > 0 && letter(line[at - 1])) || (end < line.size() && letter(line[end]) && !(line[end] & 0x80)))) continue;
            found = sign.currency;
            size = sign.text.size();
        }
        if (length) *length = size;
        return found;
    }

    // Every amount with a currency next to it. The line is in lower case.
    std::vector<Amount> amounts(std::string_view line) {
        std::vector<Amount> result;
        for (size_t at = 0; at < line.size();) {
            size_t length = 0;
            if (const std::string_view currency = signAt(line, at, &length); !currency.empty()) {
                size_t number = at + length;
                skipSpace(line, number);
                if (const auto value = cents(line, number)) {
                    result.push_back({*value, std::string(currency)});
                    at = number;
                } else {
                    at += length;
                }
            } else if (digit(line[at])) {
                const auto value = cents(line, at);
                size_t after = at;
                skipSpace(line, after);
                const std::string_view behind = after < line.size() ? signAt(line, after, &length) : std::string_view();
                if (value && !behind.empty()) {
                    // In "2 € 10" the sign belongs to what follows it.
                    size_t next = after + length;
                    skipSpace(line, next);
                    if (next < line.size() && digit(line[next])) {
                        at = after;
                        continue;
                    }
                    result.push_back({*value, std::string(behind)});
                    at = after + length;
                }
            } else {
                ++at;
            }
        }
        return result;
    }

    int weight(std::string_view line) {
        if (has(line, {"subtotal", "sub-total", "subtotaal", "sub total", "sub totaal", "btw", "vat", "tax", "korting", "discount", "bespaard", "saved"}) &&
            !has(line, {"incl", "inclusief", "including", "included"})) return 0;
        if (has(line, {"te betalen", "amount due", "total due", "balance due", "grand total", "eindtotaal", "*totaalbedrag", "factuurbedrag", "amount paid", "total paid", "order total", "invoice total"})) return 3;
        if (has(line, {"*totaal", "total", "totaalprijs"})) return 2;
        if (has(line, {"bedrag", "amount", "betaald", "paid", "price", "prijs"})) return 1;
        return 0;
    }

    struct Found {
        Amount amount;
        int weight = 0;
    };

    std::optional<Found> amountIn(std::string_view text) {
        std::optional<Found> best;
        int above = 0; // a table puts the amount on a line of its own, below its name
        int age = 0;
        for (size_t start = 0; start < text.size();) {
            const size_t end = std::min(text.find('\n', start), text.size());
            const std::string line = text::trim(text.substr(start, end - start));
            start = end + 1;
            if (line.empty()) continue;
            const int own = weight(line);
            const std::vector<Amount> here = amounts(line);
            if (here.empty()) {
                if (own > 0 && line.size() < 80) above = own, age = 0;
                else if (++age > 1 || line.size() < 40) above = 0;
                continue;
            }
            const int score = std::max(own, line.size() < 40 ? above : 0);
            above = 0;
            const Amount &amount = here.back(); // the last column holds the sum
            if (amount.cents <= 0) continue;
            if (!best || score > best->weight || (score == best->weight && amount.cents > best->amount.cents)) best = Found{amount, score};
        }
        return best;
    }
}

namespace receipts {
    std::optional<Receipt> read(const Mail &mail, std::string_view text) {
        const std::string subject = text::lower(mail.subject);
        if (subject.starts_with("re:") || subject.starts_with("aw:")) return std::nullopt; // talk about one
        const std::string body = text::lower(text.substr(0, kMaxText));
        const std::optional<Found> found = amountIn(body);
        const bool total = found && found->weight >= 2;

        std::string kind;
        if (has(subject, {"*factuur", "invoice", "creditnota", "credit note", "your bill"})) kind = "invoice";
        else if (has(subject, {"e-ticket", "e-tickets", "eticket", "boarding pass", "instapkaart"}) ||
                 (has(subject, {"ticket", "tickets", "booking", "boeking", "reservation", "reservering", "toegangsbewijs"}) && (total || (mail.bulk && mail.attachments)))) kind = "ticket";
        else if (has(subject, {"*pakket", "*pakketje", "parcel", "package", "order", "*bestelling", "shipment", "*zending"}) &&
                 has(subject, {"on its way", "out for delivery", "has shipped", "has been shipped", "has been delivered", "is onderweg", "is bezorgd", "is verzonden", "wordt bezorgd"})) kind = "parcel";
        else if (mail.bulk && has(subject, {"*pakket", "*pakketje", "parcel", "package", "shipped", "out for delivery", "bezorgd", "bezorging", "delivered", "delivery", "verzonden", "onderweg"})) kind = "parcel";
        else if (has(subject, {"*kassabon", "receipt", "betaalbewijs"}) && (found || mail.attachments)) kind = "receipt";
        else if (total && has(subject, {"bon", "aankoopbon", "order", "*bestelling", "purchase", "aankoop", "payment", "*betaling"})) kind = "receipt";
        else if (mail.bulk && total && found->weight == 3 && has(body, {"factuurnummer", "invoice number", "invoice no"})) kind = "invoice";
        if (kind.empty()) return std::nullopt;

        Receipt result{kind};
        // A price somewhere in the text is not what was paid.
        if (found && found->weight > 0) {
            result.cents = found->amount.cents;
            result.currency = found->amount.currency;
        }
        return result;
    }

    bool knows(const std::string &query) { return query.starts_with("receipts/"); }

    std::string answer(Store &store, const std::string &query, const JsonObject &request) {
        const auto held = store.hold();
        sqlite3 *db = store.database();

        // Looks at the next few mails. The app asks again until none are left.
        if (query == "receipts/scan") {
            std::vector<int64_t> ids;
            Query row(db, std::string("SELECT m.id FROM mails m WHERE m.has_body = 1 AND NOT EXISTS (SELECT 1 FROM receipts r WHERE r.mail = m.id) AND ") +
                              kPlaces + " ORDER BY m.date DESC LIMIT ?");
            for (row.with(kBatch); row.next();) ids.push_back(row.number(0));
            sql::Transaction transaction(db);
            for (const int64_t id: ids) {
                const std::optional<Mail> mail = store.mail(id);
                const std::optional<Body> body = store.body(id);
                const std::optional<Receipt> found = mail && body ? read(*mail, body->text) : std::nullopt;
                const Receipt receipt = found.value_or(Receipt());
                Query(db, "INSERT OR REPLACE INTO receipts VALUES(?, ?, ?, ?)").with(id, receipt.kind, receipt.cents, receipt.currency).run();
            }
            transaction.done();
            return R"({"more":)" + text::json(int(ids.size()) == kBatch) + "}";
        }

        if (query == "receipts/load") {
            std::string list;
            // Gmail shows one mail in several folders.
            Query row(db, std::string("SELECT min(m.id), r.kind, r.cents, r.currency FROM receipts r JOIN mails m ON m.id = r.mail WHERE r.kind <> '' AND ") +
                              kPlaces + " GROUP BY m.account, CASE m.message_id WHEN '' THEN m.id ELSE m.message_id END ORDER BY m.date DESC");
            while (row.next()) {
                list += (list.empty() ? "" : ",") + (R"({"mail":)" + std::to_string(row.number(0))) + R"(,"kind":)" + text::json(row.string(1)) +
                        R"(,"cents":)" + std::to_string(row.number(2)) + R"(,"currency":)" + text::json(row.string(3)) + "}";
            }
            return R"({"receipts":[)" + list + "]}";
        }

        // By hand: another kind or amount, an empty kind takes it out, and any mail can be put in.
        if (query == "receipts/change") {
            const auto id = int64_t(request.GetNamedNumber(L"mail"));
            const std::string kind = winrt::to_string(request.GetNamedString(L"kind"));
            const std::string currency = winrt::to_string(request.GetNamedString(L"currency"));
            const double amount = request.GetNamedNumber(L"cents");
            const std::array<std::string_view, 5> kinds{"", "invoice", "receipt", "ticket", "parcel"};
            const std::array<std::string_view, 4> currencies{"", "EUR", "USD", "GBP"};
            if (std::ranges::find(kinds, kind) == kinds.end() || std::ranges::find(currencies, currency) == currencies.end() ||
                !(amount >= -1 && amount < 1e13)) throw std::runtime_error("receipts/change: wrong value");
            Query(db, "INSERT OR REPLACE INTO receipts SELECT o.id, ?2, ?3, ?4 FROM mails m JOIN mails o ON o.id = m.id OR "
                      "(m.message_id <> '' AND o.message_id = m.message_id AND o.account = m.account) WHERE m.id = ?1")
                .with(id, kind, int64_t(amount), currency).run();
            return "{}";
        }
        throw std::runtime_error("unknown query: " + query);
    }
}
