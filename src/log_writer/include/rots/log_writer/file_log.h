#ifndef FILE_LOG_H
#define FILE_LOG_H

#include "rots/log_writer/log_destination.h"

#include <filesystem>
#include <fstream>
#include <string_view>

namespace log_writer {

// A log kept in a file of its own. Nothing is written until the first start_over().
class FileLog final : public LogDestination {
public:
    explicit FileLog(std::filesystem::path path);

    // The text is on its way to the disk when this returns. A failed write does not stop later ones;
    // its text may still appear, whole or in part, with a later line.
    void write(std::string_view text) override;

    // Creates the file, or empties the one that is there.
    void start_over() override;

private:
    std::filesystem::path log_path;
    std::ofstream file;
};

} // namespace log_writer

#endif /* FILE_LOG_H */
