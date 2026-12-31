#pragma once

#include "store.h"

#include <winrt/Windows.Data.Json.h>

#include <optional>
#include <string>
#include <string_view>

// Finds invoices, receipts, tickets and parcels in the mail on this computer. Nothing leaves it.
namespace receipts {
    struct Receipt {
        std::string kind; // invoice, receipt, ticket or parcel
        int64_t cents = -1; // -1: no amount found
        std::string currency; // EUR, USD or GBP; empty without an amount
    };

    std::optional<Receipt> read(const Mail &mail, std::string_view text);

    bool knows(const std::string &query);
    std::string answer(Store &store, const std::string &query, const winrt::Windows::Data::Json::JsonObject &request);
}
