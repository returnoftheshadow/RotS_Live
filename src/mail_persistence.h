/* mail_persistence.h */

#ifndef MAIL_PERSISTENCE_H
#define MAIL_PERSISTENCE_H

#include <ctime>
#include <optional>
#include <string>

// One letter, without the heading its reader sees.
struct MailLetter {
    std::string sender; // Name as the sender's character has it.
    std::time_t sent_at = 0; // When the sender finished writing.
    std::string text; // Everything the sender wrote.
};

// Keeps letters until their readers collect them. A recipient's name matches in any letter case.
class MailPersistence {
public:
    virtual ~MailPersistence() = default;

    // Finds the waiting letters when the game boots. False when the record is damaged; the letters
    // before the damage still wait.
    [[nodiscard]] virtual bool load() = 0;

    // Says whether a letter waits. An empty name has none, and logs an error.
    [[nodiscard]] virtual bool has_letter(const char* recipient) const = 0;

    // Stores the letter before returning.
    virtual void deliver(const char* recipient, const MailLetter& letter) = 0;

    // Removes one letter and returns it, or logs an error and returns nothing when none waits or it
    // cannot be read. A letter that cannot be read must stop waiting, because the postmaster asks
    // until has_letter() is false. The letters need not come in the order they were sent.
    [[nodiscard]] virtual std::optional<MailLetter> take_next(const char* recipient) = 0;
};

#endif /* MAIL_PERSISTENCE_H */
