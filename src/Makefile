# Plain-make build of the ageland server, for hosts without CMake and for
# scripts/rots-docker.sh. The CMake build driven by the root Makefile is the primary one.
# SOURCES must list the same server files as components/legacy_*.cmake, plus main.cpp. Each
# component's component.mk adds its own.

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
ROTS_CXXFLAGS := -std=c++17 -m32 -w -fstrict-aliasing -funsigned-char
ROTS_CPPFLAGS :=
# -rdynamic exports the server's symbols so backtrace_symbols() can name crash frames.
ROTS_LDFLAGS := -m32 -rdynamic -pthread
# The component libraries are optimized; the older server code is not. ROTS_LIBRARY_OPTIMIZATION in
# src/CMakeLists.txt says why and must match.
ROTS_LIBRARY_CXXFLAGS := -O2
CXXFLAGS ?= -g
LDFLAGS ?= -g
LDLIBS += -lcrypt
# Each compile writes a .d file listing the headers it read.
DEPFLAGS = -MMD -MP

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
    current_ban_files.cpp \
    current_board_files.cpp \
    current_kill_files.cpp \
    current_mail_files.cpp \
    char_utils.cpp \
    char_utils_combat.cpp \
    class_menu.cpp \
    clerics.cpp \
    color.cpp \
    comm.cpp \
    config.cpp \
    consts.cpp \
    damage_meters.cpp \
    db.cpp \
    fight.cpp \
    freed_watch.cpp \
    game_heartbeat.cpp \
    game_time_text.cpp \
    graph.cpp \
    handler.cpp \
    interpre.cpp \
    account_interrupted_changes.cpp \
    account_management.cpp \
    account_management_assets.cpp \
    account_management_filesystem.cpp \
    account_management_identity.cpp \
    account_management_legacy_conversion.cpp \
    account_management_migration.cpp \
    account_management_presentation.cpp \
    account_management_record_lookup.cpp \
    account_management_storage.cpp \
    account_management_stored_paths.cpp \
    account_cache.cpp \
    account_ppc.cpp \
    account_index.cpp \
    account_errors.cpp \
    roster_cache.cpp \
    character_json.cpp \
    exploits_json.cpp \
    objects_json.cpp \
    limits.cpp \
    log_once.cpp \
    storage_services.cpp \
    main.cpp \
    mail.cpp \
    mystic.cpp \
    note_writing.cpp \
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
    pkill.cpp \
    player_file_finalize.cpp \
    player_id_record.cpp \
    profession_points.cpp \
    profs.cpp \
    program_end.cpp \
    prompt_marker.cpp \
    protocol.cpp \
    ranger.cpp \
    real_time_tick_schedule.cpp \
    room_exits.cpp \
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
    zone.cpp

# Each component.mk adds one library's sources; those above are the older server code.
SERVER_SOURCES := $(SOURCES)
include net/component.mk
include json/component.mk
include boot_options/component.mk
include pulse_timing/component.mk
include outcome/component.mk
include diagnostic_log/component.mk
include log_writer/component.mk
include crash_report/component.mk
include domain_ids/component.mk
include text_formatting/component.mk
include typed_commands/component.mk
include bit_flags/component.mk
include intrusive_lists/component.mk
include clocks/component.mk
include dice/component.mk
include color_palette/component.mk
include storage_keys/component.mk
include persistence_dto/component.mk
include persistence_codec/component.mk
include legacy_player_codec/component.mk
include staff_codecs/component.mk
include old_enchantments/component.mk
include storage_ports/component.mk
include account_domain/component.mk
include world_codecs/component.mk
include world_catalog/component.mk
include class_catalog/component.mk
include equipment_ratings/component.mk
include catalog_exporters/component.mk
include legacy_archive/component.mk
include roster_order/component.mk
include character_creation/component.mk
include character_repository/component.mk
include storage_fs/component.mk
LIBRARY_SOURCES := $(filter-out $(SERVER_SOURCES),$(SOURCES))
LIBRARY_OBJFILES := $(LIBRARY_SOURCES:.cpp=.o)
SERVER_OBJFILES := $(SERVER_SOURCES:.cpp=.o)
# One archive holds every component. The linker takes from it only the objects the server uses, as
# in the CMake build, and searches it until nothing more is needed, so component order is free.
LIBRARY_ARCHIVE := libcomponents.a
# This Makefile and the component.mk files. Removing a source changes one of them.
BUILD_FILES := $(MAKEFILE_LIST)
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
$(AGELAND): $(SERVER_OBJFILES) $(LIBRARY_ARCHIVE)
	@mkdir -p $(@D)
	@if [ -f $@ ]; then mv -f $@ $@~; fi
	$(CXX) $(ROTS_LDFLAGS) $(LDFLAGS) -o $@ $(SERVER_OBJFILES) $(LIBRARY_ARCHIVE) $(LDLIBS)

# Written afresh each time, so no object of a removed source stays in it. q keeps two objects that
# have the same file name; r would keep one.
$(LIBRARY_ARCHIVE): $(LIBRARY_OBJFILES) $(BUILD_FILES)
	$(RM) $@
	$(AR) qcs $@ $(LIBRARY_OBJFILES)

$(LIBRARY_OBJFILES): OPTIMIZATION := $(ROTS_LIBRARY_CXXFLAGS)

%.o: %.cpp
	$(CXX) $(ROTS_CXXFLAGS) $(OPTIMIZATION) $(ROTS_CPPFLAGS) $(CPPFLAGS) $(CXXFLAGS) $(DEPFLAGS) -c $< -o $@

-include $(DEPFILES)

clean:
	$(RM) $(OBJFILES) $(DEPFILES) $(LIBRARY_ARCHIVE)

# See the warning above the root Makefile's format target before running this.
format:
	clang-format -i -style=file *.cpp *.h */include/rots/*/*.h

# The unit tests are built by CMake only.
test:
	$(MAKE) -C .. test

setup:
	@mkdir -p $(RUNTIME_DIRS)
	@touch ../log/lastdeath ../lib/last_cmds ../lib/misc/pklist

run: $(AGELAND) setup
	cd .. && $(abspath $(AGELAND)) -p $(PORT)
