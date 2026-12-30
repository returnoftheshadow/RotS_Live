#include "game_boot_options.h"

#include "comm.h"
#include "json_utils.h"
#include "structs.h"
#include "utils.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fstream>
#include <sstream>
#include <sys/stat.h>
#include <unistd.h>

const boot_option_def BOOT_OPTION_DEFS[BOOT_OPTION_COUNT] = {
    /* The bank reads these when used, and a vault already over a lowered limit still works. */
    { "bank_slots", 10, 1, 100, "Item slots in each vault", false },
    { "bank_coin_limit_gold", 1000, 0, 100000, "Most gold a vault holds", false },
    /* Mid-run it could skip the reboot warnings, and move the bank's fee day under stored items. */
    { "daily_reboot_hour_utc", 10, 0, 23, "Reboot/fee hour", true },
    { "shape_copy", 0, 0, 1, "1 = shape copy/reset allowed", false },
    { "perf_timer", 1, 0, 1, "1 = time pulses (see perf)", false },
    { "background_log", 0, 0, 1, "1 = threaded log", true },
};

const boot_text_option_def BOOT_TEXT_OPTION_DEFS[BOOT_TEXT_OPTION_COUNT] = {
    { "live_lib", "Live's lib directory, for object versions in shape copy and reset", false },
};

namespace {
boot_options_values g_running = boot_options_defaults();
boot_options_values g_pending = boot_options_defaults();
bool g_file_unreadable = false;

bool in_range(int index, std::int64_t value)
{
    return value >= BOOT_OPTION_DEFS[index].min && value <= BOOT_OPTION_DEFS[index].max;
}

/* Why `value` can't be a text option's value, or empty when it can. */
std::string text_value_problem(const std::string& value)
{
    if (value.size() > static_cast<size_t>(BOOT_TEXT_OPTION_MAX))
        return "is longer than " + std::to_string(BOOT_TEXT_OPTION_MAX) + " characters";
    for (unsigned char c : value)
        if (c < 32 || c == 127)
            return "has a control character";
    return "";
}

/* True when `dir` holds at least one object file (*.obj) this game can read. */
bool has_readable_object_file(const std::string& dir)
{
    DIR* objects = opendir(dir.c_str());
    if (!objects)
        return false;
    bool found = false;
    while (const dirent* entry = found ? nullptr : readdir(objects)) {
        const std::string name = entry->d_name;
        if (name.size() <= 4 || name.compare(name.size() - 4, 4, ".obj") != 0)
            continue;
        FILE* file = fopen((dir + "/" + name).c_str(), "r");
        if (!file)
            continue;
        found = fgetc(file) != EOF; /* a folder opens but does not read */
        fclose(file);
    }
    closedir(objects);
    return found;
}

/* Why `lib` can't be live's lib directory, or empty when it can. This port's own lib would
 * compare each object with itself, and nothing shape copy says would show it. */
std::string live_lib_problem(const std::string& lib)
{
    const std::string objects = lib + "/world/obj";
    struct stat theirs, ours;
    if (stat(objects.c_str(), &theirs) == 0 && stat("world/obj", &ours) == 0 && theirs.st_dev == ours.st_dev
        && theirs.st_ino == ours.st_ino)
        return "that is this port's own lib, not live's.";
    if (!has_readable_object_file(objects))
        return "no object files can be read in\n\r  " + objects;
    return "";
}
} // namespace

namespace {
const char* const kUnreadableWarning = "BOOT OPTIONS: file unreadable - defaults used";
}

boot_options_values boot_options_defaults()
{
    boot_options_values values;
    for (int i = 0; i < BOOT_OPTION_COUNT; ++i)
        values.v[i] = BOOT_OPTION_DEFS[i].def;
    return values;
}

int boot_option_index(const std::string& name)
{
    for (int i = 0; i < BOOT_OPTION_COUNT; ++i)
        if (name == BOOT_OPTION_DEFS[i].name)
            return i;
    return -1;
}

int boot_text_option_index(const std::string& name)
{
    for (int i = 0; i < BOOT_TEXT_OPTION_COUNT; ++i)
        if (name == BOOT_TEXT_OPTION_DEFS[i].name)
            return i;
    return -1;
}

boot_options_values boot_options_parse(const std::string& json, std::vector<std::string>* warnings)
{
    boot_options_values values = boot_options_defaults();
    if (json.find_first_not_of(" \t\r\n") == std::string::npos)
        return values;

    std::vector<std::string> found;
    std::string error;
    json_utils::JsonReader reader(json);
    bool ok = reader.parse_root_object(
        [&values, &found](const std::string& key, json_utils::JsonReader* nested, std::string* nested_error) {
            const int text_index = boot_text_option_index(key);
            if (text_index >= 0) {
                std::string text;
                if (!nested->parse_string(&text, nested_error))
                    return false;
                const std::string problem = text_value_problem(text);
                if (!problem.empty()) {
                    found.push_back("BOOT OPTIONS: " + key + ": value " + problem + " - left empty");
                    return true;
                }
                values.text[text_index] = text;
                return true;
            }
            int index = boot_option_index(key);
            if (index < 0) {
                found.push_back("BOOT OPTIONS: " + key + ": unknown setting - ignored");
                return nested->skip_value(nested_error);
            }
            std::int64_t value = 0;
            if (!nested->parse_int64(&value, nested_error))
                return false;
            if (!in_range(index, value)) {
                const boot_option_def& def = BOOT_OPTION_DEFS[index];
                found.push_back("BOOT OPTIONS: " + key + ": " + std::to_string(value) + " out of range "
                    + std::to_string(def.min) + "-" + std::to_string(def.max) + " - default "
                    + std::to_string(def.def) + " used");
                return true;
            }
            values.v[index] = static_cast<int>(value);
            return true;
        },
        &error);
    if (!ok) {
        if (warnings)
            warnings->push_back(kUnreadableWarning);
        return boot_options_defaults();
    }
    if (warnings)
        warnings->insert(warnings->end(), found.begin(), found.end());
    return values;
}

std::string boot_options_serialize(const boot_options_values& values)
{
    std::ostringstream out;
    out << "{\n";
    for (int i = 0; i < BOOT_OPTION_COUNT; ++i)
        out << "  \"" << BOOT_OPTION_DEFS[i].name << "\": " << values.v[i]
            << (i + 1 < BOOT_OPTION_COUNT || BOOT_TEXT_OPTION_COUNT > 0 ? ",\n" : "\n");
    for (int i = 0; i < BOOT_TEXT_OPTION_COUNT; ++i)
        out << "  \"" << BOOT_TEXT_OPTION_DEFS[i].name << "\": \""
            << json_utils::escape_json_string(values.text[i]) << "\"" << (i + 1 < BOOT_TEXT_OPTION_COUNT ? ",\n" : "\n");
    out << "}\n";
    return out.str();
}

void boot_options_load(const char* path)
{
    std::string text;
    std::ifstream in(path, std::ios::binary);
    bool opened = in.good();
    if (opened) {
        std::ostringstream buffer;
        buffer << in.rdbuf();
        text = buffer.str();
    }
    std::vector<std::string> warnings;
    g_running = boot_options_parse(text, &warnings);
    g_pending = g_running;
    /* There but not usable: the next set must not write defaults over it. */
    g_file_unreadable = opened ? std::find(warnings.begin(), warnings.end(), kUnreadableWarning) != warnings.end()
                               : access(path, F_OK) == 0;
    for (const std::string& warning : warnings) {
        char line[512];
        snprintf(line, sizeof(line), "%s", warning.c_str());
        log(line);
    }
}

int boot_option(int index) { return g_running.v[index]; }
int boot_option_pending(int index) { return g_pending.v[index]; }
void boot_options_set_running_for_tests(int index, int value) { g_running.v[index] = value; }
bool boot_options_file_unreadable() { return g_file_unreadable; }
const std::string& boot_text_option(int index) { return g_running.text[index]; }
const std::string& boot_text_option_pending(int index) { return g_pending.text[index]; }
void boot_text_options_set_running_for_tests(int index, const std::string& value) { g_running.text[index] = value; }

namespace {
/* Writes `next` to `path` (through a temp file) and makes it the pending values. */
bool write_pending(const boot_options_values& next, std::string* error, const char* path)
{
    std::string temp = std::string(path) + ".tmp";
    FILE* file = fopen(temp.c_str(), "w");
    if (!file) {
        *error = std::string("Can't write the settings file: ") + strerror(errno);
        return false;
    }
    std::string json = boot_options_serialize(next);
    size_t written = fwrite(json.data(), 1, json.size(), file);
    if (fclose(file) != 0 || written != json.size() || rename(temp.c_str(), path) != 0) {
        *error = std::string("Can't write the settings file: ") + strerror(errno);
        remove(temp.c_str());
        return false;
    }
    g_pending = next;
    return true;
}
} // namespace

bool boot_option_set(int index, int value, std::string* error, const char* path)
{
    const boot_option_def& def = BOOT_OPTION_DEFS[index];
    if (g_file_unreadable) {
        *error = "The settings file was unreadable at boot. Fix or remove it first.";
        return false;
    }
    if (!in_range(index, value)) {
        *error = std::string(def.name) + " must be " + std::to_string(def.min) + "-" + std::to_string(def.max) + ".";
        return false;
    }
    boot_options_values next = g_pending;
    next.v[index] = value;
    if (!write_pending(next, error, path))
        return false;
    if (!def.reboot)
        g_running.v[index] = value;
    return true;
}

bool boot_text_option_set(int index, const std::string& value, std::string* error, const char* path)
{
    if (g_file_unreadable) {
        *error = "The settings file was unreadable at boot. Fix or remove it first.";
        return false;
    }
    const std::string problem = text_value_problem(value);
    if (!problem.empty()) {
        *error = std::string(BOOT_TEXT_OPTION_DEFS[index].name) + ": the value " + problem + ".";
        return false;
    }
    if (index == BOOT_TEXT_LIVE_LIB && !value.empty()) {
        const std::string lib_problem = live_lib_problem(value);
        if (!lib_problem.empty()) {
            *error = std::string(BOOT_TEXT_OPTION_DEFS[index].name) + ": " + lib_problem;
            return false;
        }
    }
    boot_options_values next = g_pending;
    next.text[index] = value;
    if (!write_pending(next, error, path))
        return false;
    if (!BOOT_TEXT_OPTION_DEFS[index].reboot)
        g_running.text[index] = value;
    return true;
}

int daily_reboot_minutes_left(time_t now, int reboot_hour_utc)
{
    const int hour = (int)((now / 3600) % 24), minute = (int)((now / 60) % 60);
    if (hour == reboot_hour_utc)
        return minute <= 1 ? 0 : -1; /* two minutes wide: the caller does not run every minute */
    if (hour != (reboot_hour_utc + 23) % 24)
        return -1;
    return minute == 30 ? 30 : minute == 55 ? 5
        : minute == 56                      ? 4
        : minute == 59                      ? 1
                                            : -1;
}

ACMD(do_gameoptions)
{
    char name[MAX_INPUT_LENGTH], value[MAX_INPUT_LENGTH], line[256];
    half_chop(argument, name, value);

    if (!*name) {
        if (boot_options_file_unreadable())
            send_to_char("The settings file was unreadable at boot: defaults are in use, and no\n\r"
                         "setting can be changed until the file is fixed or removed.\n\r\n\r",
                ch);
        send_to_char("Setting                  Now  Default  Range     What it does\n\r"
                     "-----------------------------------------------------------------------------\n\r",
            ch);
        for (int i = 0; i < BOOT_OPTION_COUNT; ++i) {
            const boot_option_def& def = BOOT_OPTION_DEFS[i];
            char range[32];
            snprintf(range, sizeof(range), "%d-%d", def.min, def.max);
            snprintf(line, sizeof(line), "%-21s %6d  %7d  %-8s  %s%s\n\r", def.name, boot_option(i), def.def,
                range, def.what, def.reboot ? " (at reboot)" : "");
            send_to_char(line, ch);
            if (boot_option_pending(i) != boot_option(i)) {
                snprintf(line, sizeof(line), "  After reboot: %d\n\r", boot_option_pending(i));
                send_to_char(line, ch);
            }
        }
        for (int i = 0; i < BOOT_TEXT_OPTION_COUNT; ++i) {
            const boot_text_option_def& def = BOOT_TEXT_OPTION_DEFS[i];
            const std::string& now = boot_text_option(i);
            const std::string& next = boot_text_option_pending(i);
            send_to_char((std::string("\n\r") + def.name + ": " + (now.empty() ? "(empty)" : now) + "\n\r").c_str(), ch);
            if (next != now)
                send_to_char(("  After reboot: " + (next.empty() ? std::string("(empty)") : next) + "\n\r").c_str(), ch);
            snprintf(line, sizeof(line), "  %s%s\n\r", def.what, def.reboot ? " (at reboot)" : "");
            send_to_char(line, ch);
        }
        return;
    }
    const int text_index = boot_text_option_index(name);
    if (text_index >= 0) {
        if (!*value) {
            send_to_char("Usage: gameoptions <name> <text>, or 'none' to empty it\n\r", ch);
            return;
        }
        std::string text = value;
        while (!text.empty() && isspace(static_cast<unsigned char>(text.back())))
            text.pop_back();
        if (text == "none")
            text.clear();
        std::string error;
        if (!boot_text_option_set(text_index, text, &error)) {
            send_to_char((error + "\n\r").c_str(), ch);
            return;
        }
        const std::string shown = text.empty() ? std::string("empty") : text;
        send_to_char((std::string(name) + " set to " + shown + ".\n\r"
                         + (BOOT_TEXT_OPTION_DEFS[text_index].reboot ? "It takes effect at the next reboot.\n\r"
                                                                     : "It takes effect now.\n\r"))
                         .c_str(),
            ch);
        snprintf(line, sizeof(line), "(GC) %s set boot option %s to %s.", GET_NAME(ch), name, shown.c_str());
        mudlog(line, BRF, LEVEL_IMPL, TRUE);
        return;
    }
    int index = boot_option_index(name);
    if (index < 0) {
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
    if (!boot_option_set(index, (int)number, &error)) {
        send_to_char((error + "\n\r").c_str(), ch);
        return;
    }
    snprintf(line, sizeof(line), "%s set to %ld. It takes effect %s.\n\r", name, number,
        BOOT_OPTION_DEFS[index].reboot ? "at the next reboot" : "now");
    send_to_char(line, ch);
    snprintf(line, sizeof(line), "(GC) %s set boot option %s to %ld.", GET_NAME(ch), name, number);
    mudlog(line, BRF, LEVEL_IMPL, TRUE);
}
