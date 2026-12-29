/* current_mail_files.h */

#ifndef CURRENT_MAIL_FILES_H
#define CURRENT_MAIL_FILES_H

#include "mail_persistence.h"

// Keeps every letter in the file the server has always used, misc/plrmail. The index of waiting
// letters belongs to the process, so all objects of this class share it.
class CurrentMailFiles : public MailPersistence {
public:
    [[nodiscard]] bool load() override;
    [[nodiscard]] bool has_letter(const char* recipient) const override;
    void deliver(const char* recipient, const MailLetter& letter) override;
    [[nodiscard]] std::optional<MailLetter> take_next(const char* recipient) override;
};

#endif /* CURRENT_MAIL_FILES_H */
