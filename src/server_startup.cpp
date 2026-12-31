#include "startup_seed.h"
#include "rots/clocks/clock.h"
/* server_startup.cpp */

#include "server_startup.h"
#include "rots/dice/stdlib_random_source.h"

#include "comm.h"
#include "rots/crash_report/crash_report.h"
#include "server_log.h"
#include "utils.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

extern int mini_mud;
extern int new_mud;
extern int no_rent_check;
extern int restrict;

//============================================================================
void seed_and_log_random_numbers(
    std::optional<unsigned int> requested_seed, RandomSeedSource& draw_fresh_seed)
{
    const auto fresh_seed = rots::dice::seed_random_numbers(requested_seed, draw_fresh_seed);
    if (requested_seed.has_value()) {
        const std::string message = "Random numbers seeded with "
            + std::to_string(*requested_seed) + " from --random-seed.";
        log(message.c_str());
        return;
    }

    const std::string message = "Random numbers seeded with " + std::to_string(fresh_seed)
        + "; start with --random-seed " + std::to_string(fresh_seed) + " to repeat them.";
    log(message.c_str());
}

void prepare_server_process(const StartupOptions& startup_options)
{
    signal(SIGSEGV, sigsegv_handler);
    crash_report::prepare();

    char buf[512];

    /* lets put the rots process in rwxrwx--- file mode */
    umask(S_IRWXO);

    has_proxy = startup_options.has_proxy ? 1 : 0;
    mini_mud = startup_options.mini_mud ? 1 : 0;
    new_mud = startup_options.new_mud ? 1 : 0;
    no_rent_check = startup_options.no_rent_check ? 1 : 0;
    restrict = startup_options.restrict_game ? 1 : 0;
    no_specials = startup_options.no_specials ? 1 : 0;

    if (mini_mud)
        log("Running in minimized mode & with no rent check.");
    if (new_mud)
        log("Running in pnew mode & with no rent check.");
    if (!startup_options.mini_mud && !startup_options.new_mud && no_rent_check)
        log("Quick boot mode -- rent check supressed.");
    if (restrict)
        log("Restricting game -- no pnew players allowed.");
    if (no_specials)
        log("Suppressing assignment of special routines.");
    if (has_proxy)
        log("Expecting proxy server.");

    /* Create the pidfile and log some info */
    sprintf(buf, "echo %d > .ageland.pid", getpid());
    system(buf);
    sprintf(buf, "Running game as pid %d.", getpid());
    log(buf);

    sprintf(buf, "Running game on port %d.", startup_options.port);
    log(buf);

    if (chdir(startup_options.dir.c_str()) < 0) {
        perror("Fatal error changing to data directory");
        exit(0);
    }

    sprintf(buf, "Using %s as data directory.", startup_options.dir.c_str());
    log(buf);

    // Open command log
    open_last_commands();
    seed_and_log_random_numbers(startup_options.random_seed, rots::clocks::draw_clock_seed);
}
