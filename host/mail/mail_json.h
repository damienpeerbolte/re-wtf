#pragma once

#include "store.h"
#include "stream.h"

// Messages for the UI. Keep in sync with ui/src/bridge.ts.
std::string mailsEvent(const std::vector<Mail> &mails);
std::string removedEvent(const std::vector<int64_t> &ids);
std::string categoriesJson(const std::vector<Category> &categories);
std::string sendersJson(const std::vector<SenderChoice> &senders);
std::string foldersJson(const std::vector<MailFolder> &folders);
std::string foldersEvent(int64_t account, const std::vector<MailFolder> &folders);
std::string numbersJson(const std::vector<int64_t> &numbers);
std::string errorFields(const NetError &error); // starts with a comma
