#include "current_mail_files.h"

bool CurrentMailFiles::load()
{
    return true;
}

bool CurrentMailFiles::has_letter(const char* /* recipient */) const
{
    return false;
}

void CurrentMailFiles::deliver(const char* /* recipient */, const MailLetter& /* letter */)
{
}

std::optional<MailLetter> CurrentMailFiles::take_next(const char* /* recipient */)
{
    return std::nullopt;
}
