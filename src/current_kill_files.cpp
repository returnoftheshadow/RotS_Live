#include "current_kill_files.h"

#include "db.h"
#include "pkill.h"
#include "utils.h"

#include <stdio.h>
#include <string.h>

/*
 * Read in all of the pkills currently written to the pkill
 * file.  Store them in the global variable pkill_tab and
 * return the number of pkills read from the file.
 */
int pkill_read_file(const char* file)
{
    int i;
    int nread; /* Number of pkills read from the file */
    FILE* f;
    PKILL p; /* Temporary: for reading entries in the file */

    f = fopen(file, "rb");
    if (f == NULL) {
        vmudlog(BRF, "read_pkill_file: pkill file '%s' does not exist.",
            file);
        return 0;
    }

    /* Get the number of pkills in the file.  The file is binary */
    nread = 0;
    while (!feof(f))
        if (fread(&p, sizeof(PKILL), 1, f))
            ++nread;

    /* Create enough pkill structs for all of the pkills */
    __pkill_extend_tab(nread);

    /* Now actually read the file into our new array */
    fseek(f, 0, SEEK_SET);
    for (i = 0; !feof(f) && i < nread; ++i)
        fread(&pkill_tab[i], sizeof(PKILL), 1, f);

    fclose(f);

    return MIN(i, nread);
}

// Truncates the pkill file to zero bytes.
void pkill_delete_file(const char* file)
{
    FILE* f;

    f = fopen(file, "wb");
    if (f == NULL)
        vmudlog(BRF, "Could not delete pkill file '%s'.", file);
    else
        fclose(f);
}

// Appends all non-expired records from pkills[0..n) to file; returns records written.
int pkill_update_file(const char* file, PKILL pkills[], int n)
{
    int i, nwritten;
    FILE* f;
    PKILL p;

    // Portability: opens the binary pkill file with "a"; the same as "ab" on POSIX, but a
    // Windows build would translate newline bytes.
    f = fopen(file, "a");
    if (f == NULL) {
        vmudlog(BRF, "Failed to open pkill file %s.", file);
        return 0;
    }

    nwritten = 0;
    for (i = 0; i < n; ++i) {
        const long killer_idnum = pkill_reference_idnum(pkills[i].killer);
        const long victim_idnum = pkill_reference_idnum(pkills[i].victim);
        if (killer_idnum < 0 || victim_idnum < 0) {
            vmudlog(BRF, "SYSERR: pkill_update_file: dropping a pkill record with no idnum to "
                         "write (killer reference %d, victim reference %d).",
                pkills[i].killer, pkills[i].victim);
            continue;
        }
        if (!pkill_expired(&pkills[i])) {
            // Convert in-memory player_table indices back to persistent idnums on disk.
            // History: history/pkill.md#pkill-update-file-idnum-storage
            memset(&p, 0, sizeof(p)); /* no stack bytes in the padding written */
            pkill_copy(&p, &pkills[i]);
            p.killer = killer_idnum;
            p.victim = victim_idnum;
            fwrite(&p, sizeof(PKILL), 1, f);
            ++nwritten;
        }
    }

    fclose(f);

    return nwritten;
}

namespace {

// Appends the rows that still count to PKILL_FILE; returns how many it wrote.
int append_kills(const PKILL* kills, int count)
{
    // pkill_update_file() takes non-const rows but only reads them.
    return pkill_update_file(PKILL_FILE, const_cast<PKILL*>(kills), count);
}

} // namespace

int CurrentKillFiles::load()
{
    return pkill_read_file(PKILL_FILE);
}

int CurrentKillFiles::replace(const PKILL* kills, int count)
{
    pkill_delete_file(PKILL_FILE);
    vmudlog(BRF, "Pkill file deleted.");

    return append_kills(kills, count);
}

void CurrentKillFiles::add(const PKILL* kills, int count)
{
    append_kills(kills, count);
}
