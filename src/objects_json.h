#ifndef OBJECTS_JSON_H
#define OBJECTS_JSON_H

#include "json_utils.h"
#include "structs.h"

#include <array>
#include <sstream>
#include <string>
#include <vector>

namespace objects_json {

// Current schema version written by serialize_objects_to_json.
static constexpr int OBJECTS_SCHEMA_VERSION = 2;
// Schema version from before ObjectRecord::enchants existed. Still accepted on read; enchants are
// inferred from item affects/flags on load (record_old_object_enchants), and saves write v2.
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

// Returns true when this build has JSON names for both enchant codes.
// Unnamed enchants cannot be serialized and are skipped during binary-to-struct conversion.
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
    int wear_pos = 0; // encoded wear/container position from Crash_obj2store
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
    std::array<int, MAX_MAXBOARD> board_points {}; // last-read message indices per board
    std::vector<AliasData> aliases; // saved command aliases
    std::vector<FollowerData> followers; // saved followers and their items
};

// Parses a complete legacy binary .obj byte stream into *data.
// Returns false and sets error_message (if non-null) on null data, truncation, malformed alias
// length, missing follower section, or trailing bytes; clears *error_message on success.
bool object_save_data_from_binary(const std::string& bytes, ObjectSaveData* data, std::string* error_message = nullptr);

// Same as object_save_data_from_binary, but accepts streams that end right after the alias
// terminator without a follower section; sets *accepted_missing_follower_section when triggered.
bool legacy_object_save_data_from_binary(
    const std::string& bytes, ObjectSaveData* data, bool* accepted_missing_follower_section = nullptr, std::string* error_message = nullptr);

// Serializes data into the legacy binary .obj wire format in *bytes.
// Returns false on null bytes, out-of-range narrowed fields, > MAX_OBJ_ENCHANT enchants on an
// object, or any alias keyword >= 20 bytes; clears *error_message on success.
bool object_save_data_to_binary(const ObjectSaveData& data, std::string* bytes, std::string* error_message = nullptr);

// Formats data as pretty-printed JSON (omitting object version when 0 and enchants when empty).
// Bug: enchants with unknown type or align codes emit empty strings that deserialize rejects.
std::string serialize_objects_to_json(const ObjectSaveData& data);

// Parses an objects JSON document into *data, skipping unknown keys.
// Returns false on null data, malformed JSON, unsupported version, or missing required sections.
// Bug: version defaults to OBJECTS_SCHEMA_VERSION (2), so JSON omitting "version" is accepted as
// v2; values and board_points elements are narrowed from long to int without range checks.
bool deserialize_objects_from_json(const std::string& json, ObjectSaveData* data, std::string* error_message = nullptr);

// Writes one standalone ObjectRecord as formatted JSON (used by non-character stores like vaults).
void write_object_record_json(std::ostringstream& output, const ObjectRecord& record, const char* indent);
// Parses one standalone ObjectRecord from reader into *record (fails if record is null or any
// required field is missing; version and enchants are optional).
bool parse_object_record_json(json_utils::JsonReader* reader, ObjectRecord* record, std::string* error_message);

// Empty when `a` and `b` hold the same stored values; otherwise the path of the first field that
// differs, e.g. "followers[0].objects[2].timer".
std::string first_differing_field(const ObjectSaveData& a, const ObjectSaveData& b);

} // namespace objects_json

#endif
