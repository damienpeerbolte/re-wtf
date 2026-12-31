#pragma once

#include "mail_view.h"

#include <memory>
#include <string>

// A mail in a window of its own, to keep beside the rest. Closes itself.
class MailWindow {
public:
    static void open(std::string_view dataDir, const std::wstring &title, std::string html, bool allowImages);
    static void closeAll();
};
