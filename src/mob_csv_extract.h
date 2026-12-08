#pragma once

#include "interpre.h"
#include "structs.h"

// Helper for exporting mobile prototype statistics to a CSV file.
class mob_csv_extract {
public:
    // Output path used by create_file().
    std::string file_location = "../mobs/mob.csv";
    // Open stream for the CSV output; uninitialized until create_file() assigns it.
    FILE* file;

    // Formats all exported stats for an instantiated mobile into one CSV row ending with '\n'.
    static std::string generate_npc_stat(const char_data* ch);

    // Opens file_location for writing and sets world-writable permissions on "../mobs/mob.csv".
    // Reports open failure to ch and leaves file null.
    void create_file(const char_data* ch);

    // Writes the CSV column header line to file (requires file != nullptr).
    void create_header(const char_data* ch) const;

    // Closes file (requires file != nullptr).
    void close_file(const char_data* ch) const;

    // Writes a formatted CSV row string to file (requires file != nullptr).
    void write_to_file(const char_data* ch, const std::string& mob_data) const;
};

// Implementor-only command that instantiates non-zero mobile prototypes and dumps their stats to
// ../mobs/mob.csv.
// Bug: stops before top_of_mobt (i < top_of_mobt), skipping the last prototype.
ACMD(do_mob_csv_extract);
