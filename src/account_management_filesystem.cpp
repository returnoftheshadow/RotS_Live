#include "account_management_filesystem.h"

#include "account_management_error_message.h"

#include <cerrno>
#include <cstring>
#include <sys/stat.h>
#include <sys/types.h>

namespace account {

bool path_exists(const std::string& path)
{
    struct stat file_info { };
    return stat(path.c_str(), &file_info) == 0;
}

bool create_directory_if_missing(const std::string& path, std::string* error_message)
{
    if (mkdir(path.c_str(), 0700) == 0 || errno == EEXIST)
        return true;

    set_error(error_message, "Failed to create directory '" + path + "': " + std::strerror(errno));
    return false;
}

} // namespace account
