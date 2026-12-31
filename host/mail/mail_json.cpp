#include "mail_json.h"

#include "text.h"

namespace {
    std::string mailJson(const Mail &mail) {
        return R"({"id":)" + std::to_string(mail.id) + R"(,"account":)" + std::to_string(mail.account) +
               R"(,"folder":")" + std::to_string(mail.folder) + R"(","from":)" + text::json(mail.fromName) +
               R"(,"address":)" + text::json(mail.fromAddress) + R"(,"to":)" + text::json(mail.to) +
               R"(,"subject":)" + text::json(mail.subject) + R"(,"preview":)" + text::json(mail.preview) +
               R"(,"signals":)" + text::json(mail.signals) + R"(,"date":)" + std::to_string(mail.date) +
               R"(,"unread":)" + text::json(mail.unread) + R"(,"flagged":)" + text::json(mail.flagged) +
               R"(,"pinned":)" + text::json(mail.pinned) + R"(,"toMe":)" + text::json(mail.toMe) + R"(,"mentioned":)" + text::json(mail.mentioned) +
               R"(,"attachments":)" + text::json(mail.attachments) +
               R"(,"bulk":)" + text::json(mail.bulk) + R"(,"inference":)" + std::to_string(mail.inference) + R"(,"labels":)" + text::json(mail.labels) +
               R"(,"snoozed":)" + std::to_string(mail.snoozed) + R"(,"thread":)" + std::to_string(mail.thread) + "}";
    }

    template<class Item, class Write>
    std::string list(const std::vector<Item> &items, const Write &write) {
        std::string out = "[";
        for (const Item &item: items) {
            if (out.size() > 1) out += ',';
            out += write(item);
        }
        return out + "]";
    }
}

std::string mailsEvent(const std::vector<Mail> &mails) {
    std::vector<Mail> visible;
    for (const Mail &mail: mails) if (!mail.deleted) visible.push_back(mail);
    return R"({"type":"mails/put","mails":)" + list(visible, mailJson) + "}";
}

std::string numbersJson(const std::vector<int64_t> &numbers) {
    return list(numbers, [](int64_t number) { return std::to_string(number); });
}

std::string removedEvent(const std::vector<int64_t> &ids) {
    return R"({"type":"mails/remove","ids":)" + numbersJson(ids) + "}";
}

std::string categoriesJson(const std::vector<Category> &categories) {
    return list(categories, [](const Category &category) {
        return R"({"id":)" + std::to_string(category.id) + R"(,"name":)" + text::json(category.name) + R"(,"color":)" +
               text::json(category.color) + R"(,"keyword":)" + text::json(category.keyword) + "}";
    });
}

std::string sendersJson(const std::vector<SenderChoice> &senders) {
    return list(senders, [](const SenderChoice &sender) {
        return R"({"address":)" + text::json(sender.address) + R"(,"focused":)" + text::json(sender.focused) + "}";
    });
}

std::string foldersJson(const std::vector<MailFolder> &folders) {
    return list(folders, [](const MailFolder &folder) {
        const std::string kind = folder.role.empty() ? "custom" : folder.role == "junk" ? "spam" : folder.role;
        return R"({"id":")" + std::to_string(folder.id) + R"(","account":)" + std::to_string(folder.account) +
               R"(,"kind":)" + text::json(kind) + R"(,"name":)" + text::json(folder.name) + "}";
    });
}

std::string foldersEvent(int64_t account, const std::vector<MailFolder> &folders) {
    return R"({"type":"folders","account":)" + std::to_string(account) + R"(,"folders":)" + foldersJson(folders) + "}";
}

std::string errorFields(const NetError &error) {
    return R"(,"code":)" + text::json(error.code) + R"(,"detail":)" + text::json(text::clean(error.what())) +
           R"(,"certificate":)" + text::json(error.certificate);
}
