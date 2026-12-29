#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <filesystem>
#include <fstream>
#include <string>
#include <sys/stat.h>

#include "comm.h"
#include "game_boot_options.h"
#include "rots/diagnostic_log/diagnostic_logger.h"
#include "rots/outcome/outcome.h"
#include "structs.h"
#include "utils.h"

using rots::boot_options::OptionId;
using rots::boot_options::TextOptionId;

namespace {
// Sends boot option warnings to the server log, cut to its old line limit.
class BootLogger final : public rots::diagnostic_log::DiagnosticLogger {
public:
    // Forward a boot warning while the borrowed text is valid.
    void log(rots::diagnostic_log::Severity, std::string_view message) noexcept override
    {
        char line[512] { };
        const auto length = message.copy(line, sizeof(line) - 1);
        line[length] = '\0';
        ::log(line);
    }
};

BootLogger boot_logger;

using WriteResult = rots::outcome::Outcome<std::monostate, std::error_code>;

// A stream may set failbit without a corresponding system error.
std::error_code stream_error()
{
    if (errno) {
        return { errno, std::generic_category() };
    }
    return std::make_error_code(std::errc::io_error);
}

// Replace only after a complete write and successful close, preserving the original error.
WriteResult save_options(const std::filesystem::path& path, std::string_view text)
{
    auto temporary = path;
    temporary += ".tmp";
    errno = 0;
    std::ofstream output(temporary, std::ios::binary);
    if (!output) {
        return WriteResult::failure(stream_error());
    }
    errno = 0;
    output.write(text.data(), static_cast<std::streamsize>(text.size()));
    std::error_code error;
    if (!output) {
        error = stream_error();
    }
    errno = 0;
    output.close();
    if (!output && !error) {
        error = stream_error();
    }
    if (!error) {
        std::filesystem::rename(temporary, path, error);
        if (!error) {
            return WriteResult::success({ });
        }
    }
    std::error_code ignored;
    std::filesystem::remove(temporary, ignored);
    return WriteResult::failure(error);
}

// True when folder holds at least one object file (*.obj) this game can read.
bool has_readable_object_file(const std::string& folder)
{
    DIR* objects = opendir(folder.c_str());
    if (!objects) {
        return false;
    }

    bool found = false;
    while (const dirent* entry = found ? nullptr : readdir(objects)) {
        const std::string name = entry->d_name;
        if (name.size() <= 4 || name.compare(name.size() - 4, 4, ".obj") != 0) {
            continue;
        }

        FILE* file = fopen((folder + "/" + name).c_str(), "r");
        if (!file) {
            continue;
        }
        found = fgetc(file) != EOF; // A folder opens but does not read.
        fclose(file);
    }
    closedir(objects);
    return found;
}

// Looks at lib's object files. The game runs inside its own lib.
rots::boot_options::LibFindings inspect_lib(std::string_view lib)
{
    rots::boot_options::LibFindings findings;
    findings.object_folder = rots::boot_options::object_folder(lib);
    struct stat offered { };
    struct stat own { };
    findings.is_own_lib = stat(findings.object_folder.c_str(), &offered) == 0
        && stat("world/obj", &own) == 0 && offered.st_dev == own.st_dev && offered.st_ino == own.st_ino;
    findings.has_readable_objects = has_readable_object_file(findings.object_folder);
    return findings;
}
}

BootOptionsHostAdapter game_boot_options(boot_logger);

BootOptionsHostAdapter::BootOptionsHostAdapter(rots::diagnostic_log::DiagnosticLogger& sink)
    : logger(sink)
{
}

void BootOptionsHostAdapter::load(const char* path)
{
    std::ifstream input(path, std::ios::binary);
    const bool opened = input.good();
    std::string text;
    if (opened) {
        // Distinguish clean EOF (including an empty file) from an I/O error.
        // A partial document may itself be valid, so never publish a failed read.
        char chunk[4096];
        while (input) {
            input.read(chunk, sizeof(chunk));
            text.append(chunk, static_cast<std::size_t>(input.gcount()));
        }
    }
    const bool read_failed = opened && (input.bad() || !input.eof());
    if (read_failed) {
        text.clear();
    }
    const auto decoded = rots::boot_options::parse(text);
    active = decoded.values;
    scheduled = active;
    std::error_code error;
    unreadable = decoded.malformed || read_failed || (!opened && (std::filesystem::exists(path, error) || error));
    for (const auto& warning : decoded.warnings) {
        logger.log(rots::diagnostic_log::Severity::WARNING, warning);
    }
}

bool BootOptionsHostAdapter::allows_writing(std::string* out_error) const
{
    if (unreadable) {
        *out_error = "The settings file was unreadable at boot. Fix or remove it first.";
        return false;
    }
    return true;
}

bool BootOptionsHostAdapter::save(const rots::boot_options::Values& next, std::string* out_error, const char* path)
{
    const auto text = serialize(next);
    const auto result = save_options(path, text);
    if (!result) {
        *out_error = "Can't write the settings file: " + result.error()->message();
        return false;
    }
    scheduled = next;
    return true;
}

bool BootOptionsHostAdapter::set(OptionId option, int value, std::string* out_error, const char* path)
{
    if (!allows_writing(out_error)) {
        return false;
    }
    const auto& spec = spec_for(option);
    if (!is_in_range(option, value)) {
        *out_error = std::string(spec.name) + " must be " + std::to_string(spec.min_value)
            + "-" + std::to_string(spec.max_value) + ".";
        return false;
    }
    auto next = scheduled;
    next[option] = value;
    if (!save(next, out_error, path)) {
        return false;
    }
    if (!spec.waits_for_reboot) {
        active[option] = value;
    }
    return true;
}

bool BootOptionsHostAdapter::set(TextOptionId option, std::string_view value, std::string* out_error, const char* path)
{
    if (!allows_writing(out_error)) {
        return false;
    }
    const auto& spec = spec_for(option);
    const std::string problem = rots::boot_options::text_problem(value);
    if (!problem.empty()) {
        *out_error = std::string(spec.name) + ": the value " + problem + ".";
        return false;
    }
    if (option == TextOptionId::LIVE_LIB && !value.empty()) {
        const std::string lib_problem = rots::boot_options::live_lib_problem(inspect_lib(value));
        if (!lib_problem.empty()) {
            *out_error = std::string(spec.name) + ": " + lib_problem;
            return false;
        }
    }
    auto next = scheduled;
    next[option] = value;
    if (!save(next, out_error, path)) {
        return false;
    }
    if (!spec.waits_for_reboot) {
        active[option] = value;
    }
    return true;
}

namespace {
// The mark the listing puts after the description of a setting that waits for the reboot.
const char* reboot_mark(bool waits_for_reboot)
{
    return waits_for_reboot ? " (at reboot)" : "";
}

// Tells ch the running and scheduled text of option.
void show_text_option(char_data* ch, TextOptionId option)
{
    const auto& spec = spec_for(option);
    const auto shown = [](const std::string& text) -> std::string {
        return text.empty() ? "(empty)" : text;
    };
    std::string text = std::string("\n\r") + spec.name + ": " + shown(game_boot_options.running(option)) + "\n\r";
    if (game_boot_options.pending(option) != game_boot_options.running(option)) {
        text += "  After reboot: " + shown(game_boot_options.pending(option)) + "\n\r";
    }
    text += std::string("  ") + spec.description + reboot_mark(spec.waits_for_reboot) + "\n\r";
    send_to_char(text.c_str(), ch);
}

// Runs `gameoptions <text option> <typed_value>` for ch. The word none empties the option.
void change_text_option(char_data* ch, TextOptionId option, const char* typed_value)
{
    if (!*typed_value) {
        send_to_char("Usage: gameoptions <name> <text>, or 'none' to empty it\n\r", ch);
        return;
    }
    std::string text = typed_value;
    while (!text.empty() && isspace(static_cast<unsigned char>(text.back()))) {
        text.pop_back();
    }
    if (text == "none") {
        text.clear();
    }

    std::string error;
    if (!game_boot_options.set(option, text, &error)) {
        send_to_char((error + "\n\r").c_str(), ch);
        return;
    }
    const auto& spec = spec_for(option);
    const std::string shown = text.empty() ? "empty" : text;
    const std::string reply = std::string(spec.name) + " set to " + shown + ".\n\r"
        + (spec.waits_for_reboot ? "It takes effect at the next reboot.\n\r" : "It takes effect now.\n\r");
    send_to_char(reply.c_str(), ch);
    char line[MAX_STRING_LENGTH];
    snprintf(line, sizeof(line), "(GC) %s set boot option %s to %s.", GET_NAME(ch), spec.name, shown.c_str());
    mudlog(line, BRF, LEVEL_IMPL, TRUE);
}
} // namespace

ACMD(do_gameoptions)
{
    char name[MAX_INPUT_LENGTH], value[MAX_INPUT_LENGTH], line[256];
    half_chop(argument, name, value);

    if (!*name) {
        if (game_boot_options.file_unreadable()) {
            send_to_char("The settings file was unreadable at boot: defaults are in use, and no\n\r"
                         "setting can be changed until the file is fixed or removed.\n\r\n\r",
                ch);
        }
        send_to_char("Setting                  Now  Default  Range     What it does\n\r"
                     "-----------------------------------------------------------------------------\n\r",
            ch);
        for (std::size_t index = 0; index < static_cast<std::size_t>(OptionId::COUNT); ++index) {
            const auto option = static_cast<OptionId>(index);
            const auto& def = spec_for(option);
            char range[32];
            snprintf(range, sizeof(range), "%d-%d", def.min_value, def.max_value);
            snprintf(line, sizeof(line), "%-21s %6d  %7d  %-8s  %s%s\n\r", def.name, game_boot_options.running(option),
                def.default_value, range, def.description, reboot_mark(def.waits_for_reboot));
            send_to_char(line, ch);
            if (game_boot_options.pending(option) != game_boot_options.running(option)) {
                snprintf(line, sizeof(line), "  After reboot: %d\n\r", game_boot_options.pending(option));
                send_to_char(line, ch);
            }
        }
        for (std::size_t index = 0; index < static_cast<std::size_t>(TextOptionId::COUNT); ++index) {
            show_text_option(ch, static_cast<TextOptionId>(index));
        }
        return;
    }
    const auto text_option = rots::boot_options::find_text_option(name);
    if (text_option) {
        change_text_option(ch, *text_option, value);
        return;
    }
    const auto option = rots::boot_options::find_option(name);
    if (!option) {
        send_to_char("No such setting. Type 'gameoptions' for the list.\n\r", ch);
        return;
    }
    char* end = nullptr;
    long number = strtol(value, &end, 10);
    if (!*value || *end || number < -1000000 || number > 1000000) {
        send_to_char("Usage: gameoptions <name> <number>\n\r", ch);
        return;
    }
    std::string error;
    if (!game_boot_options.set(*option, (int)number, &error)) {
        send_to_char((error + "\n\r").c_str(), ch);
        return;
    }
    const auto& spec = spec_for(*option);
    const auto* setting = spec.name;
    snprintf(line, sizeof(line), "%s set to %ld. It takes effect %s.\n\r", setting, number,
        spec.waits_for_reboot ? "at the next reboot" : "now");
    send_to_char(line, ch);
    snprintf(line, sizeof(line), "(GC) %s set boot option %s to %ld.", GET_NAME(ch), setting, number);
    mudlog(line, BRF, LEVEL_IMPL, TRUE);
}
