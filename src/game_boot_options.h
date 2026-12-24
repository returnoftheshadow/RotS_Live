#ifndef GAME_BOOT_OPTIONS_H
#define GAME_BOOT_OPTIONS_H

#include <string>
#include <string_view>

#include "interpre.h"
#include "rots/boot_options/boot_options.h"

namespace rots::diagnostic_log {
class DiagnosticLogger;
}

// Default path relative to the server's lib directory.
inline constexpr const char* BOOT_OPTIONS_PATH = "misc/game_boot_options.json";

// Owns running and next-boot settings and protects unreadable files from writes.
class BootOptionsHostAdapter {
public:
    using OptionId = rots::boot_options::OptionId;
    using TextOptionId = rots::boot_options::TextOptionId;

    // The diagnostic sink must outlive the adapter.
    explicit BootOptionsHostAdapter(rots::diagnostic_log::DiagnosticLogger& sink);
    // Reset both snapshots from disk. Missing files use defaults.
    void load(const char* path = BOOT_OPTIONS_PATH);
    // Return the value in use now.
    int running(OptionId option) const { return active[option]; }
    const std::string& running(TextOptionId option) const { return active[option]; }
    // Return the value the next boot will use.
    int pending(OptionId option) const { return scheduled[option]; }
    const std::string& pending(TextOptionId option) const { return scheduled[option]; }
    // Block writes if file status is unknown or a present file failed to open, read or decode.
    bool file_unreadable() const { return unreadable; }
    // Save the value, by atomic replacement, for the next boot. Use it at once too unless its
    // spec's waits_for_reboot is set. On failure change neither and write the reason.
    [[nodiscard]] bool set(OptionId option, int value, std::string* out_error, const char* path = BOOT_OPTIONS_PATH);
    // As above, for a text option. An empty value clears it. LIVE_LIB also refuses this port's own
    // lib and a directory with no object files the game can read.
    [[nodiscard]] bool set(TextOptionId option, std::string_view value, std::string* out_error, const char* path = BOOT_OPTIONS_PATH);
    // Override the active value without writing the file in server tests.
    void set_running_for_tests(OptionId option, int value) { active[option] = value; }
    void set_running_for_tests(TextOptionId option, std::string_view value) { active[option] = value; }

private:
    // Refuse to write over a file that could not be read. On refusal write the reason.
    bool allows_writing(std::string* out_error) const;
    // Save next to path and make it the scheduled values. On failure write the reason.
    bool save(const rots::boot_options::Values& next, std::string* out_error, const char* path);

    rots::diagnostic_log::DiagnosticLogger& logger; // Borrowed host diagnostic sink.
    rots::boot_options::Values active = rots::boot_options::defaults(); // In use now.
    rots::boot_options::Values scheduled = active; // Last successfully saved snapshot.
    bool unreadable = false; // Protect a hand-edited file until the next load.
};

// Server configuration shared by the bank, the reboot scheduler and the staff command.
extern BootOptionsHostAdapter game_boot_options;

// List boot options or change one.
ACMD(do_gameoptions);

#endif // GAME_BOOT_OPTIONS_H
