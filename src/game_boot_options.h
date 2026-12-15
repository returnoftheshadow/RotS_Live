#pragma once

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

    // The diagnostic sink must outlive the adapter.
    explicit BootOptionsHostAdapter(rots::diagnostic_log::DiagnosticLogger& sink);
    // Reset both snapshots from disk. Missing files use defaults.
    void load(const char* path = BOOT_OPTIONS_PATH);
    // Return the value active this boot.
    int running(OptionId option) const { return active[option]; }
    // Return the value scheduled for the next boot.
    int pending(OptionId option) const { return scheduled[option]; }
    // Block writes if file status is unknown or a present file failed to open, read or decode.
    bool file_unreadable() const { return unreadable; }
    // Publish the new pending value only after atomic replacement. On failure write the reason.
    [[nodiscard]] bool set_pending(OptionId option, int value, std::string* out_error, const char* path = BOOT_OPTIONS_PATH);
    // Override the active value without writing the file in server tests.
    void set_running_for_tests(OptionId option, int value) { active[option] = value; }

private:
    rots::diagnostic_log::DiagnosticLogger& logger; // Borrowed host diagnostic sink.
    rots::boot_options::Values active = rots::boot_options::defaults(); // Fixed until reload.
    rots::boot_options::Values scheduled = active; // Last successfully saved snapshot.
    bool unreadable = false; // Protect a hand-edited file until the next load.
};

// Server configuration shared by the bank, the reboot scheduler and the staff command.
extern BootOptionsHostAdapter game_boot_options;

// List boot options or schedule a change for next reboot.
ACMD(do_gameoptions);
