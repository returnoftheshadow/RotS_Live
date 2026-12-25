#ifndef OBJECTS_JSON_H
#define OBJECTS_JSON_H

#include "rots/json/json_utils.h"
#include "structs.h"

#include <array>
#include <sstream>
#include <string>
#include <vector>

namespace objects_json {

// Default schema for new saves. Serialization preserves ObjectSaveData::version.
static constexpr int OBJECTS_SCHEMA_VERSION = 2;
// Migration writes version 1 for saves without recorded enchants. The game infers
// them when the character loads for play.
static constexpr int OBJECTS_SCHEMA_VERSION_UNRECORDED_ENCHANTS = 1;

// One item affect slot (mirrors obj_affected_type).
struct ObjectAffectData {
    int location = 0; // APPLY_* target attribute code
    int modifier = 0; // signed modifier applied to location
};

// One obj_enchant_type entry; codes are ENCHANT_* and ENCHANT_ALIGN_*.
struct ObjectEnchantData {
    int type = 0; // ENCHANT_* type code (e.g. ENCHANT_OB)
    int align = 0; // ENCHANT_ALIGN_* alignment code
    int amount = 0; // signed enchant magnitude
};

// Returns true if both codes have JSON names. Filter unknown entries before
// serialization to avoid writing empty names that the loader rejects.
bool enchant_is_known(int type, int align);

// One persisted object entry (inventory, worn, container contents, or bank vault),
// mirroring obj_file_elem plus obj_file_extra.
struct ObjectRecord {
    int item_number = 0; // object prototype vnum
    std::array<int, 5> values {}; // obj_flag_data::value[0..4]
    int extra_flags = 0; // ITEM_* bitmask
    int weight = 0; // saved object weight
    int timer = 0; // countdown/decay timer ticks
    long bitvector = 0; // AFF_* bitmask granted while worn
    std::array<ObjectAffectData, MAX_OBJ_AFFECT> affects {}; // fixed affect slot table
    int wear_pos = 0; // encoded wear/container position
    int loaded_by = 0; // provenance/loader identifier from obj_file_elem
    int version = 0; // obj_flag_data::version; optional in JSON, absent == 0
    std::vector<ObjectEnchantData> enchants; // used slots only; optional in JSON, absent == none
};

// Persisted rent/crash-save header mirroring struct rent_info.
struct RentData {
    int time = 0; // Unix timestamp of the save
    int rentcode = 0; // RENT_* save mode
    int net_cost_per_hour = 0; // hourly rent cost at save time
    int gold = 0; // character gold snapshot in rent header
    int nitems = 0; // saved item count field
    int spare0 = 0; // reserved sh_int slot in rent_info
    int spare1 = 0; // reserved sh_int slot in rent_info
    int spare2 = 0; // reserved sh_int slot in rent_info
    int spare3 = 0; // reserved int slot in rent_info
    int spare4 = 0; // reserved int slot in rent_info
    int spare5 = 0; // reserved int slot in rent_info
    int spare6 = 0; // reserved int slot in rent_info
    int spare7 = 0; // reserved int slot in rent_info
};

// One saved player command alias.
struct AliasData {
    std::string keyword; // trigger word (clamped to MAX_ALIAS_KEYWORD_LENGTH on read)
    std::string command; // expansion string run when keyword is entered
};

// One saved follower and its worn gear/contents (mirrors follower_file_elem).
struct FollowerData {
    int fol_vnum = 0; // follower mobile prototype vnum
    int mount_vnum = 0; // mount prototype vnum, or <= 0 if unmounted
    int wimpy = 0; // follower wimpy threshold
    int exp = 0; // follower saved experience
    int flag_config = 0; // follower configuration bitmask
    int spare1 = 0; // reserved follower_file_elem field
    int spare2 = 0; // reserved follower_file_elem field
    std::vector<ObjectRecord> objects; // the follower's worn gear and its contents
};

// Full character object-save payload (rent header, items, board markers, aliases, followers).
struct ObjectSaveData {
    int version = OBJECTS_SCHEMA_VERSION; // schema version (v1 or v2)
    RentData rent; // rent/crash header
    // Every saved item, flattened in save order (worn, carried, and container contents; wear_pos
    // encodes slot/nesting).
    std::vector<ObjectRecord> objects;
    // Saved halves of the read positions, not one position per board: elements 2n and 2n+1 are the
    // low and high 16 bits of char_special_data::board_point[n] for boards 0 to 10. The positions
    // of boards 11 to 21 are not saved.
    std::array<int, MAX_MAXBOARD> board_points {};
    std::vector<AliasData> aliases; // saved command aliases
    std::vector<FollowerData> followers; // saved followers and their items
};

// Parses a legacy binary .obj byte stream into *data. Returns false and populates *error_message
// on failure; clears *error_message on success.
bool object_save_data_from_binary(const std::string& bytes, ObjectSaveData* data, std::string* error_message = nullptr);

// Like object_save_data_from_binary, but accepts streams that omit the follower section;
// sets *accepted_missing_follower_section (if non-null) when that fallback is used.
bool legacy_object_save_data_from_binary(
    const std::string& bytes, ObjectSaveData* data, bool* accepted_missing_follower_section = nullptr, std::string* error_message = nullptr);

// Serializes data into the legacy binary .obj wire format in *bytes. Returns false and populates
// *error_message on invalid input; clears *error_message on success.
bool object_save_data_to_binary(const ObjectSaveData& data, std::string* bytes, std::string* error_message = nullptr);

// Serializes data to its JSON representation.
std::string serialize_objects_to_json(const ObjectSaveData& data);

// Parses an objects JSON document into *data, ignoring unknown keys. Returns false and populates
// *error_message on failure; clears *error_message on success.
bool deserialize_objects_from_json(const std::string& json, ObjectSaveData* data, std::string* error_message = nullptr);

// Writes one standalone ObjectRecord as JSON (for non-character stores such as bank vaults).
void write_object_record_json(std::ostringstream& output, const ObjectRecord& record, const char* indent);
// Parses one standalone ObjectRecord from reader into *record; returns false on failure.
bool parse_object_record_json(rots::json::JsonReader* reader, ObjectRecord* record, std::string* error_message);

// Empty when `a` and `b` hold the same stored values; otherwise the path of the first field that
// differs, e.g. "followers[0].objects[2].timer".
std::string first_differing_field(const ObjectSaveData& a, const ObjectSaveData& b);

} // namespace objects_json

#endif
