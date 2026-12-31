#include "rots/log_writer/file_log.h"

#include <ios>
#include <utility>

namespace log_writer {

//============================================================================
FileLog::FileLog(std::filesystem::path path)
    : log_path(std::move(path))
{
}

//============================================================================
void FileLog::write(std::string_view text)
{
    if (!file.is_open()) {
        return;
    }

    file.write(text.data(), static_cast<std::streamsize>(text.size()));
    file.flush();
    // A stream refuses everything after a failure, such as a full disk, until it is cleared.
    file.clear();
}

//============================================================================
void FileLog::start_over()
{
    file.close();
    file.clear();
    file.open(log_path, std::ios::trunc);
}

} // namespace log_writer
