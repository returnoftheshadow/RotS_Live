# Plain-make build of the ageland server, for hosts without CMake and for
# scripts/rots-docker.sh. The CMake build driven by the root Makefile is the primary one.
# SOURCES must list the same files as ROTS_SERVER_SOURCES in CMakeLists.txt, the POSIX sources of
# the rots_net, log_writer and crash_report libraries in their CMakeLists.txt, and main.cpp; the
# order is the link order.

MAKEFLAGS += --no-builtin-rules
.SUFFIXES:
.DELETE_ON_ERROR:

BIN_DIR ?= ../bin
AGELAND := $(BIN_DIR)/ageland
# The port the run target listens on. An exported PORT counts too.
PORT ?= 3791

# The live server is 32-bit: its binary player and object files depend on the i386 layout.
# These flags define the build; CXXFLAGS and LDFLAGS stay free for callers to extend.
# -m32, -funsigned-char and -fstrict-aliasing match rots_codegen in src/CMakeLists.txt, which
# the unit tests are built with; change both together.
ROTS_CXXFLAGS := -std=c++17 -m32 -w -fstrict-aliasing -funsigned-char -pthread
# The headers of rots_net, log_writer and crash_report, which their library targets put on the CMake
# build's include path.
ROTS_CPPFLAGS := -Inet -Ilog_writer -Icrash_report
# -rdynamic exports the server's symbols so backtrace_symbols() can name crash frames.
ROTS_LDFLAGS := -m32 -rdynamic -pthread
CXXFLAGS ?= -g
LDFLAGS ?= -g
LDLIBS += -lcrypt
# Each compile writes a .d file listing the headers (and #included .cpp fragments) it read.
DEPFLAGS = -MMD -MP

# The libraries that are optimized. ROTS_LIBRARY_OPTIMIZATION in src/CMakeLists.txt says why the
# rest is not, and must match.
ROTS_LIBRARY_CXXFLAGS := -O2
OPTIMIZED_SOURCES := \
    log_writer/file_log.cpp \
    log_writer/log_writer.cpp \
    crash_report/crash_report_posix.cpp \
    crash_report/crash_watchdog.cpp

SOURCES := \
    act_comm.cpp \
    act_info.cpp \
    act_move.cpp \
    act_obj1.cpp \
    act_obj2.cpp \
    act_offe.cpp \
    act_othe.cpp \
    act_soci.cpp \
    act_wiz.cpp \
    ban.cpp \
    battle_mage_handler.cpp \
    big_brother.cpp \
    boards.cpp \
    char_utils.cpp \
    char_utils_combat.cpp \
    class_menu.cpp \
    clerics.cpp \
    color.cpp \
    comm.cpp \
    config.cpp \
    consts.cpp \
    crashsave_schedule.cpp \
    damage_meters.cpp \
    db.cpp \
    fight.cpp \
    freed_watch.cpp \
    game_heartbeat.cpp \
    game_time_text.cpp \
    graph.cpp \
    handler.cpp \
    input_command_parser.cpp \
    interpre.cpp \
    account_management.cpp \
    account_cache.cpp \
    account_ppc.cpp \
    account_index.cpp \
    account_errors.cpp \
    roster_cache.cpp \
    character_json.cpp \
    exploits_json.cpp \
    json_utils.cpp \
    objects_json.cpp \
    lap_timer.cpp \
    legacy_character_archive.cpp \
    limits.cpp \
    log_once.cpp \
    main.cpp \
    mail.cpp \
    mystic.cpp \
    note_writing.cpp \
    number_text.cpp \
    mage.cpp \
    mobact.cpp \
    modify.cpp \
    msdp_autoexits_bit.cpp \
    msdp_mode.cpp \
    mudlle.cpp \
    mudlle2.cpp \
    mob_csv_extract.cpp \
    mob_options.cpp \
    mob_walker.cpp \
    mob_progs/shopkeeper.cpp \
    mob_progs/banker.cpp \
    mob_progs/ranger_prog.cpp \
    mob_progs/mage_prog.cpp \
    game_boot_options.cpp \
    obj2html.cpp \
    object_skins.cpp \
    object_text.cpp \
    object_utils.cpp \
    objsave.cpp \
    olog_hai.cpp \
    owned_character.cpp \
    perf_monitor.cpp \
    perf_stats.cpp \
    perf_text.cpp \
    pkill.cpp \
    player_file_finalize.cpp \
    player_id_record.cpp \
    profession_points.cpp \
    profs.cpp \
    prompt_marker.cpp \
    protocol.cpp \
    ranger.cpp \
    real_time_tick_schedule.cpp \
    room_exits.cpp \
    net/rots_net.cpp \
    net/rots_net_posix.cpp \
    $(OPTIMIZED_SOURCES) \
    save_benchmark.cpp \
    savebench.cpp \
    script.cpp \
    server_log.cpp \
    server_startup.cpp \
    shapemdl.cpp \
    shapemob.cpp \
    shapeobj.cpp \
    shaperom.cpp \
    shapezon.cpp \
    shapescript.cpp \
    shape_copy.cpp \
    shop.cpp \
    signal_requests.cpp \
    signals.cpp \
    skill_timer.cpp \
    spec_ass.cpp \
    spec_pro.cpp \
    spell_pa.cpp \
    standard_classes.cpp \
    utility.cpp \
    weapon_master_handler.cpp \
    wild_fighting_handler.cpp \
    weather.cpp \
    world_clock.cpp \
    zone.cpp

OBJFILES := $(SOURCES:.cpp=.o)
DEPFILES := $(OBJFILES:.o=.d)

RUNTIME_BUCKETS := A-E F-J K-O P-T U-Z ZZZ
RUNTIME_STORES := players accounts account_characters plrobjs exploits
RUNTIME_DIRS := $(BIN_DIR) ../log ../lib/misc ../mobs \
    $(foreach store,$(RUNTIME_STORES),$(addprefix ../lib/$(store)/,$(RUNTIME_BUCKETS)))

.DEFAULT_GOAL := all
.PHONY: all ageland clean format test setup run

all: ageland

ageland: $(AGELAND)

# The previous binary is renamed, not overwritten, because a running server still maps it.
$(AGELAND): $(OBJFILES)
	@mkdir -p $(@D)
	@if [ -f $@ ]; then mv -f $@ $@~; fi
	$(CXX) $(ROTS_LDFLAGS) $(LDFLAGS) -o $@ $(OBJFILES) $(LDLIBS)

$(OPTIMIZED_SOURCES:.cpp=.o): OPTIMIZATION := $(ROTS_LIBRARY_CXXFLAGS)

%.o: %.cpp
	$(CXX) $(ROTS_CXXFLAGS) $(OPTIMIZATION) $(ROTS_CPPFLAGS) $(CPPFLAGS) $(CXXFLAGS) $(DEPFLAGS) -c $< -o $@

-include $(DEPFILES)

clean:
	$(RM) $(OBJFILES) $(DEPFILES)

# See the warning above the root Makefile's format target before running this.
format:
	clang-format -i -style=file *.cpp *.h intrusive/*.h

# The unit tests are built by CMake only.
test:
	$(MAKE) -C .. test

setup:
	@mkdir -p $(RUNTIME_DIRS)
	@touch ../log/lastdeath ../lib/last_cmds ../lib/misc/pklist

run: $(AGELAND) setup
	cd .. && $(abspath $(AGELAND)) -p $(PORT)
