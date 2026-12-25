#include "passes.h"
#include <algorithm>
#include <iterator>

namespace rots::world_catalog::detail {
using namespace domain_ids;
using diagnostic_log::DiagnosticLogger;
using diagnostic_log::Severity;
namespace {
    // What a vnum names. The values are the codes stored in Zone::bad_arguments.
    enum class Reference { MOBILE = 1,
        OBJECT,
        ROOM };

    // Whether a vnum that is not found disables its reset row.
    enum class Requirement { OPTIONAL,
        REQUIRED };

    // Returns the word for kind in builder messages.
    const char* kind_name(Reference kind)
    {
        switch (kind) {
        case Reference::MOBILE:
            return "mobile";
        case Reference::OBJECT:
            return "object";
        case Reference::ROOM:
            return "room";
        }
        return "";
    }

    // Returns the table index of the definition with this number, or -1.
    int table_index(const WorldCatalog& catalog, Reference kind, int number)
    {
        switch (kind) {
        case Reference::MOBILE:
            return catalog.mobile_index(MobVnum { number });
        case Reference::OBJECT:
            return catalog.object_index(ObjVnum { number });
        case Reference::ROOM:
            return catalog.resolve_load_room(RoomVnum { number }).value();
        }
        return -1;
    }

    // Returns the message text for a vnum that names nothing.
    std::string missing_message(Reference kind, int number)
    {
        const std::string label = kind_name(kind);
        const std::string number_text = std::to_string(number);
        return label + " vnum " + number_text + " not found";
    }

    // True for a SCRIPT_PARAM_* code, which the script reads at run time even when an object has
    // that number.
    bool is_script_parameter(int value)
    {
        constexpr int PARAMETERS[] = { 100, 101, 102, 110, 111, 112, 113, 114,
            200, 201, 202, 210, 211, 212, 213, 215, 300, 301, 302, 310, 311, 312, 214, 314,
            400, 401, 402, 500, 501, 502, 600, 601, 602, 700, 701, 702, 703, 800, 900,
            950, 951, 952, 953, 954, 955 };
        return std::find(std::begin(PARAMETERS), std::end(PARAMETERS), value)
            != std::end(PARAMETERS);
    }
} // namespace

void resolve_commands(const WorldCatalog& catalog, WorldCatalog::Zone& in_out_zone,
    DiagnosticLogger& diagnostics)
{
    using Kind = Reference;
    constexpr int ABSENT = 65535; // An unused argument: -1 after the 16-bit read below.
    for (persistence_dto::WorldZoneDef::Command& command : in_out_zone.definition.commands) {
        // The file reader fills the low half of zeroed integer slots with %hd.
        command.condition = static_cast<std::uint16_t>(command.condition);
        std::array<std::int32_t, 7>& args = command.args;
        for (std::int32_t& argument : args) {
            argument = static_cast<std::uint16_t>(argument);
        }

        const auto prefix = [&]() -> std::string {
            const std::string zone_number = std::to_string(in_out_zone.definition.number.value());
            const std::string command_ordinal = std::to_string(in_out_zone.bad_arguments.size() + 1);
            return "ZONE ERROR: zone #" + zone_number + ", command " + command_ordinal + " ("
                + command.opcode + "): ";
        };
        int first_bad = 0;
        bool disable = false;
        std::vector<std::string> messages;
        const auto resolve = [&](int slot, Kind kind, Requirement requirement) -> void {
            const std::int32_t authored = args[slot];
            args[slot] = table_index(catalog, kind, authored);
            if (args[slot] >= 0) {
                return;
            }

            const bool listed = authored != 0 && authored != ABSENT;
            const bool disables = requirement == Requirement::REQUIRED && !disable;
            if (listed && first_bad == 0) {
                first_bad = static_cast<int>(kind);
            }

            if (listed || disables) {
                const std::string header = prefix();
                const std::string detail = missing_message(kind, authored);
                std::string message = header + detail;
                if (disables) {
                    message += " - command disabled";
                    disable = true;
                }

                // A failing required sentinel is reported before the listed failures.
                auto position = messages.begin();
                if (listed) {
                    position = messages.end();
                }
                messages.insert(position, std::move(message));
            }
        };

        switch (command.opcode) {
        case 'A':
            if (args[0] == 0 || args[0] == 4) {
                resolve(2, Kind::MOBILE, Requirement::REQUIRED);
            }
            break;
        case 'L':
            if (args[0] == 0 || args[0] == 1 || args[0] == 6) {
                resolve(1, Kind::ROOM, Requirement::OPTIONAL);
            } else {
                args[1] = table_index(catalog, Kind::ROOM, args[1]);
            }

            if (args[0] == 0 || args[0] == 5 || args[0] == 6) {
                resolve(2, Kind::MOBILE, Requirement::REQUIRED);
            } else if (args[0] == 4 && args[2] == ABSENT) {
                args[2] = -1;
            } else if (args[0] <= 4) {
                resolve(2, Kind::OBJECT, Requirement::REQUIRED);
            }
            break;
        case 'M':
            resolve(0, Kind::MOBILE, Requirement::REQUIRED);
            resolve(1, Kind::ROOM, Requirement::REQUIRED);
            break;
        case 'O':
            resolve(0, Kind::OBJECT, Requirement::REQUIRED);
            resolve(1, Kind::ROOM, Requirement::REQUIRED);
            break;
        case 'G':
        case 'E':
            resolve(0, Kind::OBJECT, Requirement::REQUIRED);
            break;
        case 'P':
            resolve(0, Kind::ROOM, Requirement::OPTIONAL);
            resolve(1, Kind::OBJECT, Requirement::REQUIRED);
            resolve(2, Kind::OBJECT, Requirement::OPTIONAL);
            break;
        case 'K': {
            int first_slot = 1;
            if (args[0] != 0) {
                first_slot = 0;
            }

            for (int slot = first_slot; slot < 7; ++slot) {
                resolve(slot, Kind::OBJECT, Requirement::OPTIONAL);
            }
            break;
        }
        case 'D':
            resolve(0, Kind::ROOM, Requirement::REQUIRED);
            break;
        case '*':
        case '=':
        case '.':
        case 'S':
            break;
        default:
            if (command.opcode > ' ') {
                diagnostics.log(Severity::WARNING, prefix() + "unknown command - does nothing");
            }
        }

        for (const std::string& message : messages) {
            diagnostics.log(Severity::WARNING, message);
        }

        if (disable) {
            ++in_out_zone.disabled;
            command.opcode = '*';
        }
        in_out_zone.bad_arguments.push_back(first_bad);
    }
}

void validate_scripts(const WorldCatalog& catalog, DiagnosticLogger& diagnostics)
{
    constexpr int DIRECTION_COUNT = 6; // NUM_OF_DIRS: exits 0-5.
    constexpr int WEAR_SLOT_COUNT = 22; // MAX_WEAR: equipment slots 0-21.
    const std::vector<persistence_dto::WorldScriptDef>& scripts = catalog.tables().scripts;
    for (const persistence_dto::WorldScriptDef& script : scripts) {
        for (const persistence_dto::WorldScriptDef::Instruction& command : script.commands) {
            const std::array<std::int32_t, 6>& args = command.parameters;
            const auto report = [&](const char* label, const std::string& message) -> void {
                diagnostics.log(Severity::WARNING,
                    "SCRIPT ERROR: script #" + std::to_string(script.number) + ", line "
                        + std::to_string(command.line) + " (" + label + "): " + message);
            };

            const auto check = [&](const char* label, int slot, Reference kind) -> void {
                if (args[slot] != 0) {
                    const int resolved = table_index(catalog, kind, args[slot]);
                    if (resolved < 0) {
                        const std::string detail = missing_message(kind, args[slot]);
                        report(label, detail);
                    }
                }
            };

            const auto range = [&](const char* label, int slot, const char* field,
                                   int limit) -> void {
                if (args[slot] < 0 || args[slot] >= limit) {
                    const std::string value_text = std::to_string(args[slot]);
                    const std::string max_text = std::to_string(limit - 1);
                    const std::string detail = std::string(field) + " " + value_text
                        + " is not 0-" + max_text;
                    report(label, detail);
                }
            };

            // SCRIPT_* command numbers (script.h).
            switch (command.opcode) {
            case 35:
                check("assign inv", 0, Reference::OBJECT);
                break;
            case 39:
                check("load mob", 0, Reference::MOBILE);
                break;
            case 40:
                check("teleport", 0, Reference::ROOM);
                break;
            case 44:
                range("set exit state", 0, "direction", DIRECTION_COUNT);
                break;
            case 47:
                check("load obj", 0, Reference::OBJECT);
                break;
            case 50:
                range("change exit to", 1, "direction", DIRECTION_COUNT);
                check("change exit to", 2, Reference::ROOM);
                break;
            case 52:
                range("assign eq", 2, "slot", WEAR_SLOT_COUNT);
                break;
            case 54:
                range("do remove", 1, "slot", WEAR_SLOT_COUNT);
                break;
            case 65:
                check("teleport x", 0, Reference::ROOM);
                break;
            case 68:
                check("assign room", 0, Reference::OBJECT);
                break;
            case 70:
                for (int slot = 1; slot < 6; ++slot) {
                    check("equip char", slot, Reference::OBJECT);
                }
                break;
            case 79:
                if (!is_script_parameter(args[1])) {
                    check("restyle obj", 1, Reference::OBJECT);
                }
                break;
            }
        }
    }
}
} // namespace rots::world_catalog::detail
