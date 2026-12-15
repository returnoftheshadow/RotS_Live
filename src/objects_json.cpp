#include "objects_json.h"
#include "rots/json/json_utils.h"

#include <algorithm>
#include <cstring>
#include <limits>
#include <sstream>

namespace objects_json {
namespace {

    void set_error(std::string* error_message, const std::string& message)
    {
        if (error_message)
            *error_message = message;
    }

    template <typename T>
    bool read_pod(const std::string& bytes, size_t* offset, T* value, std::string* error_message, const char* label)
    {
        if (offset == nullptr || value == nullptr) {
            set_error(error_message, "Binary parse output parameter must not be null.");
            return false;
        }

        if (*offset + sizeof(T) > bytes.size()) {
            set_error(error_message, std::string("Truncated objects data while reading ") + label + ".");
            return false;
        }

        std::memcpy(value, bytes.data() + *offset, sizeof(T));
        *offset += sizeof(T);
        return true;
    }

    template <typename T>
    void append_pod(std::string* bytes, const T& value)
    {
        bytes->append(reinterpret_cast<const char*>(&value), sizeof(T));
    }

    // One object record, plus what follows a VERSIONED_ID_VALUE or ENCHANTED_ID_VALUE record. The
    // marker is normalised back to DEPRECATED_ID_VALUE so callers see an ordinary new-format record.
    bool read_object_record_bytes(const std::string& bytes, size_t* offset, obj_file_elem* raw_object, obj_file_extra* extra, std::string* error_message, const char* label)
    {
        *extra = obj_file_extra {};
        if (!read_pod(bytes, offset, raw_object, error_message, label))
            return false;
        if (raw_object->item_number_deprecated == VERSIONED_ID_VALUE) {
            if (!read_pod(bytes, offset, &extra->version, error_message, label))
                return false;
            raw_object->item_number_deprecated = DEPRECATED_ID_VALUE;
        } else if (raw_object->item_number_deprecated == ENCHANTED_ID_VALUE) {
            if (!read_pod(bytes, offset, extra, error_message, label))
                return false;
            raw_object->item_number_deprecated = DEPRECATED_ID_VALUE;
        }
        return true;
    }

    struct EnchantName {
        int code;
        const char* name;
    };

    const EnchantName kEnchantTypeNames[] = { { ENCHANT_OB, "ob" } };
    const EnchantName kEnchantAlignNames[] = {
        { ENCHANT_ALIGN_NEUTRAL, "neutral" }, { ENCHANT_ALIGN_GOOD, "good" }, { ENCHANT_ALIGN_EVIL, "evil" }
    };

    template <size_t Count>
    const char* enchant_name(const EnchantName (&names)[Count], int code)
    {
        for (const EnchantName& entry : names)
            if (entry.code == code)
                return entry.name;
        return nullptr;
    }

    template <size_t Count>
    bool enchant_code(const EnchantName (&names)[Count], const std::string& name, int* code)
    {
        for (const EnchantName& entry : names)
            if (name == entry.name) {
                *code = entry.code;
                return true;
            }
        return false;
    }

    // The used enchant slots of a binary record. A slot this build has no name for is left out:
    // it could not be written to the JSON.
    void append_record_enchants(const obj_file_extra& extra, ObjectRecord* record)
    {
        for (const obj_enchant_type& enchant : extra.enchants) {
            if (!enchant_is_known(enchant.type, enchant.align))
                continue;
            record->enchants.push_back({ enchant.type, enchant.align, enchant.amount });
        }
    }

    template <typename TargetType>
    bool validate_narrowed_range(long long value, const char* field_name, std::string* error_message)
    {
        if (value < static_cast<long long>(std::numeric_limits<TargetType>::min())
            || value > static_cast<long long>(std::numeric_limits<TargetType>::max())) {
            set_error(error_message, std::string(field_name) + " is outside the supported storage range.");
            return false;
        }

        return true;
    }

    bool parse_exact_integer_array(rots::json::JsonReader* reader, size_t expected_size, std::vector<long>* values, std::string* error_message)
    {
        std::vector<long> parsed_values;
        if (!reader->parse_array([&parsed_values](rots::json::JsonReader* nested_reader, std::string* nested_error_message) {
                long value = 0;
                if (!nested_reader->parse_long(&value, nested_error_message))
                    return false;
                parsed_values.push_back(value);
                return true;
            }, error_message)) {
            return false;
        }

        if (parsed_values.size() != expected_size) {
            set_error(error_message, "Objects JSON array length did not match the expected size.");
            return false;
        }

        *values = std::move(parsed_values);
        set_error(error_message, "");
        return true;
    }

    bool parse_object_affect(rots::json::JsonReader* reader, ObjectAffectData* affect, std::string* error_message)
    {
        if (affect == nullptr) {
            set_error(error_message, "Object affect output parameter must not be null.");
            return false;
        }

        ObjectAffectData parsed_affect;
        bool saw_location = false;
        bool saw_modifier = false;
        if (!reader->parse_object([&parsed_affect, &saw_location, &saw_modifier](const std::string& key, rots::json::JsonReader* nested_reader, std::string* nested_error_message) {
                if (key == "location")
                    return saw_location = true, nested_reader->parse_integer(&parsed_affect.location, nested_error_message);
                if (key == "modifier")
                    return saw_modifier = true, nested_reader->parse_integer(&parsed_affect.modifier, nested_error_message);
                return nested_reader->skip_value(nested_error_message);
            }, error_message)) {
            return false;
        }

        if (!saw_location || !saw_modifier) {
            set_error(error_message, "Object affect record was missing one or more required fields.");
            return false;
        }

        *affect = parsed_affect;
        set_error(error_message, "");
        return true;
    }

    bool parse_object_enchant(rots::json::JsonReader* reader, ObjectEnchantData* enchant, std::string* error_message)
    {
        ObjectEnchantData parsed_enchant;
        bool saw_type = false;
        bool saw_amount = false;
        bool saw_align = false;
        if (!reader->parse_object([&parsed_enchant, &saw_type, &saw_amount, &saw_align](const std::string& key, rots::json::JsonReader* nested_reader, std::string* nested_error_message) {
                if (key == "type" || key == "align") {
                    std::string name;
                    if (!nested_reader->parse_string(&name, nested_error_message))
                        return false;
                    const bool known = key == "type"
                        ? (saw_type = true, enchant_code(kEnchantTypeNames, name, &parsed_enchant.type))
                        : (saw_align = true, enchant_code(kEnchantAlignNames, name, &parsed_enchant.align));
                    if (!known)
                        set_error(nested_error_message, "Object enchant " + key + " '" + name + "' is not known.");
                    return known;
                }
                if (key == "amount")
                    return saw_amount = true, nested_reader->parse_integer(&parsed_enchant.amount, nested_error_message);
                return nested_reader->skip_value(nested_error_message);
            }, error_message)) {
            return false;
        }

        if (!saw_type || !saw_amount || !saw_align) {
            set_error(error_message, "Object enchant record was missing one or more required fields.");
            return false;
        }

        *enchant = parsed_enchant;
        set_error(error_message, "");
        return true;
    }

    // Parses one JSON object record into *record, skipping unknown keys.
    // All core fields are required; "version" and "enchants" are optional.
    bool parse_object_record(rots::json::JsonReader* reader, ObjectRecord* record, std::string* error_message)
    {
        if (record == nullptr) {
            set_error(error_message, "Object record output parameter must not be null.");
            return false;
        }

        ObjectRecord parsed_record;
        bool saw_item_number = false;
        bool saw_values = false;
        bool saw_extra_flags = false;
        bool saw_weight = false;
        bool saw_timer = false;
        bool saw_bitvector = false;
        bool saw_wear_pos = false;
        bool saw_loaded_by = false;
        bool saw_affects = false;
        if (!reader->parse_object([&parsed_record, &saw_item_number, &saw_values, &saw_extra_flags, &saw_weight, &saw_timer, &saw_bitvector, &saw_wear_pos, &saw_loaded_by, &saw_affects](const std::string& key, rots::json::JsonReader* nested_reader, std::string* nested_error_message) {
                if (key == "item_number")
                    return saw_item_number = true, nested_reader->parse_integer(&parsed_record.item_number, nested_error_message);
                if (key == "values") {
                    saw_values = true;
                    std::vector<long> values;
                    if (!parse_exact_integer_array(nested_reader, parsed_record.values.size(), &values, nested_error_message))
                        return false;
                    // Bug: narrows parsed long elements to int via static_cast without range check.
                    for (size_t index = 0; index < values.size(); ++index)
                        parsed_record.values[index] = static_cast<int>(values[index]);
                    return true;
                }
                if (key == "extra_flags")
                    return saw_extra_flags = true, nested_reader->parse_integer(&parsed_record.extra_flags, nested_error_message);
                if (key == "weight")
                    return saw_weight = true, nested_reader->parse_integer(&parsed_record.weight, nested_error_message);
                if (key == "timer")
                    return saw_timer = true, nested_reader->parse_integer(&parsed_record.timer, nested_error_message);
                if (key == "bitvector")
                    return saw_bitvector = true, nested_reader->parse_long(&parsed_record.bitvector, nested_error_message);
                if (key == "wear_pos")
                    return saw_wear_pos = true, nested_reader->parse_integer(&parsed_record.wear_pos, nested_error_message);
                if (key == "loaded_by")
                    return saw_loaded_by = true, nested_reader->parse_integer(&parsed_record.loaded_by, nested_error_message);
                if (key == "version")
                    return nested_reader->parse_integer(&parsed_record.version, nested_error_message);
                if (key == "enchants") {
                    return nested_reader->parse_array([&parsed_record](rots::json::JsonReader* enchant_reader, std::string* enchant_error_message) {
                        ObjectEnchantData enchant;
                        if (!parse_object_enchant(enchant_reader, &enchant, enchant_error_message))
                            return false;
                        parsed_record.enchants.push_back(enchant);
                        return true;
                    }, nested_error_message);
                }
                if (key == "affects") {
                    saw_affects = true;
                    std::vector<ObjectAffectData> affects;
                    if (!nested_reader->parse_array([&affects](rots::json::JsonReader* affect_reader, std::string* affect_error_message) {
                            ObjectAffectData affect;
                            if (!parse_object_affect(affect_reader, &affect, affect_error_message))
                                return false;
                            affects.push_back(affect);
                            return true;
                        }, nested_error_message)) {
                        return false;
                    }

                    if (affects.size() != parsed_record.affects.size()) {
                        set_error(nested_error_message, "Object affect array length did not match MAX_OBJ_AFFECT.");
                        return false;
                    }

                    for (size_t index = 0; index < affects.size(); ++index)
                        parsed_record.affects[index] = affects[index];
                    return true;
                }
                return nested_reader->skip_value(nested_error_message);
            }, error_message)) {
            return false;
        }

        if (!saw_item_number || !saw_values || !saw_extra_flags || !saw_weight || !saw_timer || !saw_bitvector || !saw_wear_pos || !saw_loaded_by || !saw_affects) {
            set_error(error_message, "Object record was missing one or more required fields.");
            return false;
        }

        *record = parsed_record;
        set_error(error_message, "");
        return true;
    }

    bool parse_alias_record(rots::json::JsonReader* reader, AliasData* alias, std::string* error_message)
    {
        AliasData parsed_alias;
        bool saw_keyword = false;
        bool saw_command = false;
        if (!reader->parse_object([&parsed_alias, &saw_keyword, &saw_command](const std::string& key, rots::json::JsonReader* nested_reader, std::string* nested_error_message) {
                if (key == "keyword")
                    return saw_keyword = true, nested_reader->parse_string(&parsed_alias.keyword, nested_error_message);
                if (key == "command")
                    return saw_command = true, nested_reader->parse_string(&parsed_alias.command, nested_error_message);
                return nested_reader->skip_value(nested_error_message);
            }, error_message)) {
            return false;
        }

        if (!saw_keyword || !saw_command) {
            set_error(error_message, "Alias record was missing one or more required fields.");
            return false;
        }

        // Clamp overlong keywords to MAX_ALIAS_KEYWORD_LENGTH (matching the binary reader) so
        // pre-clamp JSON saves with a 20-byte alias do not fail and lose the character's items.
        if (parsed_alias.keyword.size() > MAX_ALIAS_KEYWORD_LENGTH)
            parsed_alias.keyword.resize(MAX_ALIAS_KEYWORD_LENGTH);

        *alias = std::move(parsed_alias);
        set_error(error_message, "");
        return true;
    }

    // Parses one JSON follower record and its nested objects array into *follower.
    // All seven scalar fields and "objects" are required; unknown keys are skipped.
    bool parse_follower_record(rots::json::JsonReader* reader, FollowerData* follower, std::string* error_message)
    {
        FollowerData parsed_follower;
        bool saw_fol_vnum = false;
        bool saw_mount_vnum = false;
        bool saw_wimpy = false;
        bool saw_exp = false;
        bool saw_flag_config = false;
        bool saw_spare1 = false;
        bool saw_spare2 = false;
        bool saw_objects = false;
        if (!reader->parse_object([&parsed_follower, &saw_fol_vnum, &saw_mount_vnum, &saw_wimpy, &saw_exp, &saw_flag_config, &saw_spare1, &saw_spare2, &saw_objects](const std::string& key, rots::json::JsonReader* nested_reader, std::string* nested_error_message) {
                if (key == "fol_vnum")
                    return saw_fol_vnum = true, nested_reader->parse_integer(&parsed_follower.fol_vnum, nested_error_message);
                if (key == "mount_vnum")
                    return saw_mount_vnum = true, nested_reader->parse_integer(&parsed_follower.mount_vnum, nested_error_message);
                if (key == "wimpy")
                    return saw_wimpy = true, nested_reader->parse_integer(&parsed_follower.wimpy, nested_error_message);
                if (key == "exp")
                    return saw_exp = true, nested_reader->parse_integer(&parsed_follower.exp, nested_error_message);
                if (key == "flag_config")
                    return saw_flag_config = true, nested_reader->parse_integer(&parsed_follower.flag_config, nested_error_message);
                if (key == "spare1")
                    return saw_spare1 = true, nested_reader->parse_integer(&parsed_follower.spare1, nested_error_message);
                if (key == "spare2")
                    return saw_spare2 = true, nested_reader->parse_integer(&parsed_follower.spare2, nested_error_message);
                if (key == "objects") {
                    saw_objects = true;
                    std::vector<ObjectRecord> objects;
                    if (!nested_reader->parse_array([&objects](rots::json::JsonReader* object_reader, std::string* object_error_message) {
                            ObjectRecord object_record;
                            if (!parse_object_record(object_reader, &object_record, object_error_message))
                                return false;
                            objects.push_back(object_record);
                            return true;
                        }, nested_error_message)) {
                        return false;
                    }
                    parsed_follower.objects = std::move(objects);
                    return true;
                }
                return nested_reader->skip_value(nested_error_message);
            }, error_message)) {
            return false;
        }

        if (!saw_fol_vnum || !saw_mount_vnum || !saw_wimpy || !saw_exp || !saw_flag_config || !saw_spare1 || !saw_spare2 || !saw_objects) {
            set_error(error_message, "Follower record was missing one or more required fields.");
            return false;
        }

        *follower = std::move(parsed_follower);
        set_error(error_message, "");
        return true;
    }

    // Writes one ObjectRecord as indented JSON, omitting version when 0 and enchants when empty.
    void write_object_record(std::ostringstream& output, const ObjectRecord& record, const char* indent)
    {
        output << indent << "{\n";
        output << indent << "  \"item_number\": " << record.item_number << ",\n";
        output << indent << "  \"values\": [";
        for (size_t index = 0; index < record.values.size(); ++index) {
            if (index > 0)
                output << ", ";
            output << record.values[index];
        }
        output << "],\n";
        output << indent << "  \"extra_flags\": " << record.extra_flags << ",\n";
        output << indent << "  \"weight\": " << record.weight << ",\n";
        output << indent << "  \"timer\": " << record.timer << ",\n";
        output << indent << "  \"bitvector\": " << record.bitvector << ",\n";
        output << indent << "  \"wear_pos\": " << record.wear_pos << ",\n";
        output << indent << "  \"loaded_by\": " << record.loaded_by << ",\n";
        // Optional: absent means 0, so saves without versioned objects keep their old shape.
        if (record.version != 0)
            output << indent << "  \"version\": " << record.version << ",\n";
        // Optional too: only an object someone has enchanted carries the list.
        if (!record.enchants.empty()) {
            output << indent << "  \"enchants\": [\n";
            for (size_t index = 0; index < record.enchants.size(); ++index) {
                const ObjectEnchantData& enchant = record.enchants[index];
                // Bug: unknown enchant codes emit "" here, which parse_object_enchant rejects.
                const char* type_name = enchant_name(kEnchantTypeNames, enchant.type);
                const char* align_name = enchant_name(kEnchantAlignNames, enchant.align);
                output << indent << "    {\"type\": \"" << (type_name ? type_name : "") << "\", \"amount\": " << enchant.amount
                       << ", \"align\": \"" << (align_name ? align_name : "") << "\"}";
                if (index + 1 < record.enchants.size())
                    output << ",";
                output << "\n";
            }
            output << indent << "  ],\n";
        }
        output << indent << "  \"affects\": [\n";
        for (size_t index = 0; index < record.affects.size(); ++index) {
            const ObjectAffectData& affect = record.affects[index];
            output << indent << "    {\"location\": " << affect.location << ", \"modifier\": " << affect.modifier << "}";
            if (index + 1 < record.affects.size())
                output << ",";
            output << "\n";
        }
        output << indent << "  ]\n";
        output << indent << "}";
    }

// Decodes a binary .obj stream (rent, objects, board points, aliases, followers) into *data.
// When allow_missing_follower_section is true, EOF right after the alias terminator succeeds and
// sets *accepted_missing_follower_section (if non-null) to true.
bool object_save_data_from_binary_impl(
    const std::string& bytes, ObjectSaveData* data, bool allow_missing_follower_section, bool* accepted_missing_follower_section, std::string* error_message)
{
    if (accepted_missing_follower_section != nullptr)
        *accepted_missing_follower_section = false;

    if (data == nullptr) {
        set_error(error_message, "Objects data output parameter must not be null.");
        return false;
    }

    ObjectSaveData parsed_data;
    size_t offset = 0;

    rent_info raw_rent {};
    if (!read_pod(bytes, &offset, &raw_rent, error_message, "rent data"))
        return false;

    parsed_data.rent.time = raw_rent.time;
    parsed_data.rent.rentcode = raw_rent.rentcode;
    parsed_data.rent.net_cost_per_hour = raw_rent.net_cost_per_hour;
    parsed_data.rent.gold = raw_rent.gold;
    parsed_data.rent.nitems = raw_rent.nitems;
    parsed_data.rent.spare0 = raw_rent.spare0;
    parsed_data.rent.spare1 = raw_rent.spare1;
    parsed_data.rent.spare2 = raw_rent.spare2;
    parsed_data.rent.spare3 = raw_rent.spare3;
    parsed_data.rent.spare4 = raw_rent.spare4;
    parsed_data.rent.spare5 = raw_rent.spare5;
    parsed_data.rent.spare6 = raw_rent.spare6;
    parsed_data.rent.spare7 = raw_rent.spare7;

    while (true) {
        obj_file_elem raw_object {};
        obj_file_extra object_extra {};
        if (!read_object_record_bytes(bytes, &offset, &raw_object, &object_extra, error_message, "top-level object record"))
            return false;

        if (raw_object.item_number_deprecated != DEPRECATED_ID_VALUE) {
            raw_object.item_number = raw_object.item_number_deprecated;
            raw_object.item_number_deprecated = DEPRECATED_ID_VALUE;
        }

        if (raw_object.item_number == SENTINEL_ITEM_ID_VALUE)
            break;

        ObjectRecord record;
        record.item_number = raw_object.item_number;
        for (size_t index = 0; index < record.values.size(); ++index)
            record.values[index] = raw_object.value[index];
        record.extra_flags = raw_object.extra_flags;
        record.weight = raw_object.weight;
        record.timer = raw_object.timer;
        record.bitvector = raw_object.bitvector;
        for (size_t index = 0; index < record.affects.size(); ++index) {
            record.affects[index].location = raw_object.affected[index].location;
            record.affects[index].modifier = raw_object.affected[index].modifier;
        }
        record.wear_pos = raw_object.wear_pos;
        record.loaded_by = raw_object.loaded_by;
        record.version = object_extra.version;
        append_record_enchants(object_extra, &record);
        parsed_data.objects.push_back(record);
    }

    for (size_t index = 0; index < parsed_data.board_points.size(); ++index) {
        sh_int point = 0;
        if (!read_pod(bytes, &offset, &point, error_message, "board point"))
            return false;
        parsed_data.board_points[index] = point;
    }

    while (true) {
        char keyword_bytes[20] {};
        if (!read_pod(bytes, &offset, &keyword_bytes, error_message, "alias keyword"))
            return false;

        if (keyword_bytes[0] == '\0')
            break;

        int command_length = 0;
        if (!read_pod(bytes, &offset, &command_length, error_message, "alias command length"))
            return false;

        if (command_length < 0 || offset + static_cast<size_t>(command_length) > bytes.size()) {
            set_error(error_message, "Alias command length is malformed.");
            return false;
        }

        AliasData alias;
        // The legacy field is 20 raw bytes and the in-game buffer is char[20], so a keyword
        // that fills it carries no terminator; keep the 19 characters that can be stored.
        char* keyword_end = std::find(keyword_bytes, keyword_bytes + sizeof(keyword_bytes), '\0');
        if (keyword_end == keyword_bytes + sizeof(keyword_bytes))
            keyword_end = keyword_bytes + sizeof(keyword_bytes) - 1;
        alias.keyword.assign(keyword_bytes, keyword_end);
        alias.command.assign(bytes.data() + offset, static_cast<size_t>(command_length));
        offset += static_cast<size_t>(command_length);
        parsed_data.aliases.push_back(std::move(alias));
    }

    bool saw_follower_section = false;
    while (true) {
        follower_file_elem raw_follower {};
        if (offset == bytes.size() && allow_missing_follower_section && !saw_follower_section) {
            if (accepted_missing_follower_section != nullptr)
                *accepted_missing_follower_section = true;
            break;
        }
        if (!read_pod(bytes, &offset, &raw_follower, error_message, "follower record"))
            return false;
        saw_follower_section = true;

        if (raw_follower.fol_vnum == SENTINEL_ITEM_ID_VALUE)
            break;

        FollowerData follower;
        follower.fol_vnum = raw_follower.fol_vnum;
        follower.mount_vnum = raw_follower.mount_vnum;
        follower.wimpy = raw_follower.wimpy;
        follower.exp = raw_follower.exp;
        follower.flag_config = raw_follower.flag_config;
        follower.spare1 = raw_follower.spare1;
        follower.spare2 = raw_follower.spare2;

        while (true) {
            obj_file_elem raw_object {};
            obj_file_extra object_extra {};
            if (!read_object_record_bytes(bytes, &offset, &raw_object, &object_extra, error_message, "follower object record"))
                return false;

            if (raw_object.item_number_deprecated != DEPRECATED_ID_VALUE) {
                raw_object.item_number = raw_object.item_number_deprecated;
                raw_object.item_number_deprecated = DEPRECATED_ID_VALUE;
            }

            if (raw_object.item_number == SENTINEL_ITEM_ID_VALUE)
                break;

            ObjectRecord record;
            record.item_number = raw_object.item_number;
            for (size_t index = 0; index < record.values.size(); ++index)
                record.values[index] = raw_object.value[index];
            record.extra_flags = raw_object.extra_flags;
            record.weight = raw_object.weight;
            record.timer = raw_object.timer;
            record.bitvector = raw_object.bitvector;
            for (size_t index = 0; index < record.affects.size(); ++index) {
                record.affects[index].location = raw_object.affected[index].location;
                record.affects[index].modifier = raw_object.affected[index].modifier;
            }
            record.wear_pos = raw_object.wear_pos;
            record.loaded_by = raw_object.loaded_by;
            record.version = object_extra.version;
            append_record_enchants(object_extra, &record);
            follower.objects.push_back(record);
        }

        parsed_data.followers.push_back(std::move(follower));
    }

    if (offset != bytes.size()) {
        set_error(error_message, "Objects binary data had unexpected trailing bytes.");
        return false;
    }

    *data = std::move(parsed_data);
    set_error(error_message, "");
    return true;
}

} // namespace

bool enchant_is_known(int type, int align)
{
    return enchant_name(kEnchantTypeNames, type) != nullptr && enchant_name(kEnchantAlignNames, align) != nullptr;
}

void write_object_record_json(std::ostringstream& output, const ObjectRecord& record, const char* indent)
{
    write_object_record(output, record, indent);
}

bool parse_object_record_json(rots::json::JsonReader* reader, ObjectRecord* record, std::string* error_message)
{
    return parse_object_record(reader, record, error_message);
}

bool object_save_data_from_binary(const std::string& bytes, ObjectSaveData* data, std::string* error_message)
{
    return object_save_data_from_binary_impl(bytes, data, false, nullptr, error_message);
}

bool legacy_object_save_data_from_binary(
    const std::string& bytes, ObjectSaveData* data, bool* accepted_missing_follower_section, std::string* error_message)
{
    return object_save_data_from_binary_impl(bytes, data, true, accepted_missing_follower_section, error_message);
}

bool object_save_data_to_binary(const ObjectSaveData& data, std::string* bytes, std::string* error_message)
{
    if (bytes == nullptr) {
        set_error(error_message, "Objects binary output parameter must not be null.");
        return false;
    }

    std::string serialized_bytes;

    rent_info raw_rent {};
    raw_rent.time = data.rent.time;
    raw_rent.rentcode = data.rent.rentcode;
    raw_rent.net_cost_per_hour = data.rent.net_cost_per_hour;
    raw_rent.gold = data.rent.gold;
    raw_rent.nitems = data.rent.nitems;
    if (!validate_narrowed_range<sh_int>(data.rent.spare0, "rent.spare0", error_message)
        || !validate_narrowed_range<sh_int>(data.rent.spare1, "rent.spare1", error_message)
        || !validate_narrowed_range<sh_int>(data.rent.spare2, "rent.spare2", error_message)) {
        return false;
    }
    raw_rent.spare0 = static_cast<sh_int>(data.rent.spare0);
    raw_rent.spare1 = static_cast<sh_int>(data.rent.spare1);
    raw_rent.spare2 = static_cast<sh_int>(data.rent.spare2);
    raw_rent.spare3 = data.rent.spare3;
    raw_rent.spare4 = data.rent.spare4;
    raw_rent.spare5 = data.rent.spare5;
    raw_rent.spare6 = data.rent.spare6;
    raw_rent.spare7 = data.rent.spare7;
    append_pod(&serialized_bytes, raw_rent);

    auto append_object_record = [&serialized_bytes, error_message](const ObjectRecord& record) {
        obj_file_elem raw_object {};
        obj_file_extra extra {};
        extra.version = record.version;
        if (record.enchants.size() > MAX_OBJ_ENCHANT) {
            set_error(error_message, "Object carries more enchants than MAX_OBJ_ENCHANT.");
            return false;
        }
        for (size_t index = 0; index < record.enchants.size(); ++index) {
            if (!validate_narrowed_range<sh_int>(record.enchants[index].amount, "object.enchants.amount", error_message))
                return false;
            extra.enchants[index].type = static_cast<byte>(record.enchants[index].type);
            extra.enchants[index].align = static_cast<byte>(record.enchants[index].align);
            extra.enchants[index].amount = static_cast<sh_int>(record.enchants[index].amount);
        }
        if (!record.enchants.empty())
            raw_object.item_number_deprecated = ENCHANTED_ID_VALUE;
        else
            raw_object.item_number_deprecated = record.version != 0 ? VERSIONED_ID_VALUE : DEPRECATED_ID_VALUE;
        raw_object.item_number = record.item_number;
        for (size_t index = 0; index < record.values.size(); ++index) {
            if (!validate_narrowed_range<sh_int>(record.values[index], "object.value", error_message))
                return false;
            raw_object.value[index] = static_cast<sh_int>(record.values[index]);
        }
        raw_object.extra_flags = record.extra_flags;
        raw_object.weight = record.weight;
        raw_object.timer = record.timer;
        raw_object.bitvector = record.bitvector;
        for (size_t index = 0; index < record.affects.size(); ++index) {
            if (!validate_narrowed_range<unsigned char>(record.affects[index].location, "object.affects.location", error_message))
                return false;
            raw_object.affected[index].location = static_cast<byte>(record.affects[index].location);
            raw_object.affected[index].modifier = record.affects[index].modifier;
        }
        if (!validate_narrowed_range<sh_int>(record.wear_pos, "object.wear_pos", error_message))
            return false;
        raw_object.wear_pos = static_cast<sh_int>(record.wear_pos);
        raw_object.loaded_by = record.loaded_by;
        append_pod(&serialized_bytes, raw_object);
        if (!record.enchants.empty())
            append_pod(&serialized_bytes, extra);
        else if (record.version != 0)
            append_pod(&serialized_bytes, record.version);
        return true;
    };

    for (const ObjectRecord& record : data.objects) {
        if (!append_object_record(record))
            return false;
    }

    obj_file_elem object_sentinel {};
    object_sentinel.item_number_deprecated = DEPRECATED_ID_VALUE;
    object_sentinel.item_number = SENTINEL_ITEM_ID_VALUE;
    append_pod(&serialized_bytes, object_sentinel);

    for (int board_point : data.board_points) {
        if (!validate_narrowed_range<sh_int>(board_point, "board_point", error_message))
            return false;
        const sh_int narrowed_board_point = static_cast<sh_int>(board_point);
        append_pod(&serialized_bytes, narrowed_board_point);
    }

    for (const AliasData& alias : data.aliases) {
        if (alias.keyword.size() >= 20) {
            set_error(error_message, "Alias keyword must fit within 19 characters.");
            return false;
        }

        char keyword_bytes[20] {};
        std::memcpy(keyword_bytes, alias.keyword.data(), alias.keyword.size());
        append_pod(&serialized_bytes, keyword_bytes);

        const int command_length = static_cast<int>(alias.command.size());
        append_pod(&serialized_bytes, command_length);
        serialized_bytes.append(alias.command);
    }

    char alias_terminator[20] {};
    append_pod(&serialized_bytes, alias_terminator);

    for (const FollowerData& follower : data.followers) {
        follower_file_elem raw_follower {};
        raw_follower.fol_vnum = follower.fol_vnum;
        raw_follower.mount_vnum = follower.mount_vnum;
        raw_follower.wimpy = follower.wimpy;
        raw_follower.exp = follower.exp;
        raw_follower.flag_config = follower.flag_config;
        raw_follower.spare1 = follower.spare1;
        raw_follower.spare2 = follower.spare2;
        append_pod(&serialized_bytes, raw_follower);

        for (const ObjectRecord& record : follower.objects) {
            if (!append_object_record(record))
                return false;
        }

        append_pod(&serialized_bytes, object_sentinel);
    }

    follower_file_elem follower_sentinel {};
    follower_sentinel.fol_vnum = SENTINEL_ITEM_ID_VALUE;
    append_pod(&serialized_bytes, follower_sentinel);

    *bytes = std::move(serialized_bytes);
    set_error(error_message, "");
    return true;
}

std::string serialize_objects_to_json(const ObjectSaveData& data)
{
    std::ostringstream output;
    output << "{\n";
    output << "  \"version\": " << data.version << ",\n";
    output << "  \"rent\": {\n";
    output << "    \"time\": " << data.rent.time << ",\n";
    output << "    \"rentcode\": " << data.rent.rentcode << ",\n";
    output << "    \"net_cost_per_hour\": " << data.rent.net_cost_per_hour << ",\n";
    output << "    \"gold\": " << data.rent.gold << ",\n";
    output << "    \"nitems\": " << data.rent.nitems << ",\n";
    output << "    \"spare0\": " << data.rent.spare0 << ",\n";
    output << "    \"spare1\": " << data.rent.spare1 << ",\n";
    output << "    \"spare2\": " << data.rent.spare2 << ",\n";
    output << "    \"spare3\": " << data.rent.spare3 << ",\n";
    output << "    \"spare4\": " << data.rent.spare4 << ",\n";
    output << "    \"spare5\": " << data.rent.spare5 << ",\n";
    output << "    \"spare6\": " << data.rent.spare6 << ",\n";
    output << "    \"spare7\": " << data.rent.spare7 << "\n";
    output << "  },\n";
    output << "  \"objects\": [\n";
    for (size_t index = 0; index < data.objects.size(); ++index) {
        write_object_record(output, data.objects[index], "    ");
        if (index + 1 < data.objects.size())
            output << ",";
        output << "\n";
    }
    output << "  ],\n";
    output << "  \"board_points\": [";
    for (size_t index = 0; index < data.board_points.size(); ++index) {
        if (index > 0)
            output << ", ";
        output << data.board_points[index];
    }
    output << "],\n";
    output << "  \"aliases\": [\n";
    for (size_t index = 0; index < data.aliases.size(); ++index) {
        const AliasData& alias = data.aliases[index];
        output << "    {\"keyword\": \"" << rots::json::escape_json_string(alias.keyword)
               << "\", \"command\": \"" << rots::json::escape_json_string(alias.command) << "\"}";
        if (index + 1 < data.aliases.size())
            output << ",";
        output << "\n";
    }
    output << "  ],\n";
    output << "  \"followers\": [\n";
    for (size_t index = 0; index < data.followers.size(); ++index) {
        const FollowerData& follower = data.followers[index];
        output << "    {\n";
        output << "      \"fol_vnum\": " << follower.fol_vnum << ",\n";
        output << "      \"mount_vnum\": " << follower.mount_vnum << ",\n";
        output << "      \"wimpy\": " << follower.wimpy << ",\n";
        output << "      \"exp\": " << follower.exp << ",\n";
        output << "      \"flag_config\": " << follower.flag_config << ",\n";
        output << "      \"spare1\": " << follower.spare1 << ",\n";
        output << "      \"spare2\": " << follower.spare2 << ",\n";
        output << "      \"objects\": [\n";
        for (size_t object_index = 0; object_index < follower.objects.size(); ++object_index) {
            write_object_record(output, follower.objects[object_index], "        ");
            if (object_index + 1 < follower.objects.size())
                output << ",";
            output << "\n";
        }
        output << "      ]\n";
        output << "    }";
        if (index + 1 < data.followers.size())
            output << ",";
        output << "\n";
    }
    output << "  ]\n";
    output << "}\n";
    return output.str();
}

bool deserialize_objects_from_json(const std::string& json, ObjectSaveData* data, std::string* error_message)
{
    if (data == nullptr) {
        set_error(error_message, "Objects data output parameter must not be null.");
        return false;
    }

    // Bug: parsed_data.version defaults to OBJECTS_SCHEMA_VERSION (2), so JSON omitting "version"
    // passes validation below as version 2.
    ObjectSaveData parsed_data;
    bool saw_rent = false;
    bool saw_objects = false;
    bool saw_board_points = false;
    bool saw_aliases = false;
    bool saw_followers = false;
    rots::json::JsonReader reader(json);
    if (!reader.parse_root_object([&parsed_data, &saw_rent, &saw_objects, &saw_board_points, &saw_aliases, &saw_followers](const std::string& key, rots::json::JsonReader* nested_reader, std::string* nested_error_message) {
            if (key == "version")
                return nested_reader->parse_integer(&parsed_data.version, nested_error_message);
            if (key == "rent") {
                saw_rent = true;
                return nested_reader->parse_object([&parsed_data](const std::string& rent_key, rots::json::JsonReader* rent_reader, std::string* rent_error_message) {
                    if (rent_key == "time")
                        return rent_reader->parse_integer(&parsed_data.rent.time, rent_error_message);
                    if (rent_key == "rentcode")
                        return rent_reader->parse_integer(&parsed_data.rent.rentcode, rent_error_message);
                    if (rent_key == "net_cost_per_hour")
                        return rent_reader->parse_integer(&parsed_data.rent.net_cost_per_hour, rent_error_message);
                    if (rent_key == "gold")
                        return rent_reader->parse_integer(&parsed_data.rent.gold, rent_error_message);
                    if (rent_key == "nitems")
                        return rent_reader->parse_integer(&parsed_data.rent.nitems, rent_error_message);
                    if (rent_key == "spare0")
                        return rent_reader->parse_integer(&parsed_data.rent.spare0, rent_error_message);
                    if (rent_key == "spare1")
                        return rent_reader->parse_integer(&parsed_data.rent.spare1, rent_error_message);
                    if (rent_key == "spare2")
                        return rent_reader->parse_integer(&parsed_data.rent.spare2, rent_error_message);
                    if (rent_key == "spare3")
                        return rent_reader->parse_integer(&parsed_data.rent.spare3, rent_error_message);
                    if (rent_key == "spare4")
                        return rent_reader->parse_integer(&parsed_data.rent.spare4, rent_error_message);
                    if (rent_key == "spare5")
                        return rent_reader->parse_integer(&parsed_data.rent.spare5, rent_error_message);
                    if (rent_key == "spare6")
                        return rent_reader->parse_integer(&parsed_data.rent.spare6, rent_error_message);
                    if (rent_key == "spare7")
                        return rent_reader->parse_integer(&parsed_data.rent.spare7, rent_error_message);
                    return rent_reader->skip_value(rent_error_message);
                }, nested_error_message);
            }
            if (key == "objects") {
                saw_objects = true;
                std::vector<ObjectRecord> objects;
                if (!nested_reader->parse_array([&objects](rots::json::JsonReader* object_reader, std::string* object_error_message) {
                        ObjectRecord record;
                        if (!parse_object_record(object_reader, &record, object_error_message))
                            return false;
                        objects.push_back(record);
                        return true;
                    }, nested_error_message)) {
                    return false;
                }
                parsed_data.objects = std::move(objects);
                return true;
            }
            if (key == "board_points") {
                saw_board_points = true;
                std::vector<long> board_points;
                if (!parse_exact_integer_array(nested_reader, parsed_data.board_points.size(), &board_points, nested_error_message))
                    return false;
                // Bug: narrows parsed long elements to int via static_cast without range check.
                for (size_t index = 0; index < board_points.size(); ++index)
                    parsed_data.board_points[index] = static_cast<int>(board_points[index]);
                return true;
            }
            if (key == "aliases") {
                saw_aliases = true;
                std::vector<AliasData> aliases;
                if (!nested_reader->parse_array([&aliases](rots::json::JsonReader* alias_reader, std::string* alias_error_message) {
                        AliasData alias;
                        if (!parse_alias_record(alias_reader, &alias, alias_error_message))
                            return false;
                        aliases.push_back(std::move(alias));
                        return true;
                    }, nested_error_message)) {
                    return false;
                }
                parsed_data.aliases = std::move(aliases);
                return true;
            }
            if (key == "followers") {
                saw_followers = true;
                std::vector<FollowerData> followers;
                if (!nested_reader->parse_array([&followers](rots::json::JsonReader* follower_reader, std::string* follower_error_message) {
                        FollowerData follower;
                        if (!parse_follower_record(follower_reader, &follower, follower_error_message))
                            return false;
                        followers.push_back(std::move(follower));
                        return true;
                    }, nested_error_message)) {
                    return false;
                }
                parsed_data.followers = std::move(followers);
                return true;
            }
            return nested_reader->skip_value(nested_error_message);
        }, error_message)) {
        return false;
    }

    if (parsed_data.version != OBJECTS_SCHEMA_VERSION && parsed_data.version != OBJECTS_SCHEMA_VERSION_UNRECORDED_ENCHANTS) {
        set_error(error_message, "Unsupported objects JSON schema version.");
        return false;
    }

    if (!saw_rent || !saw_objects || !saw_board_points || !saw_aliases || !saw_followers) {
        set_error(error_message, "Objects JSON was missing one or more required sections.");
        return false;
    }

    *data = std::move(parsed_data);
    set_error(error_message, "");
    return true;
}

namespace {

    std::string indexed_path(const std::string& path, size_t index)
    {
        return path + "[" + std::to_string(index) + "]";
    }

    // Compares two ObjectRecord values field by field and returns the dotted path of the first
    // difference under path, or an empty string if equal.
    std::string first_differing_object_record_field(const std::string& path, const ObjectRecord& a, const ObjectRecord& b)
    {
        if (a.item_number != b.item_number)
            return path + ".item_number";
        for (size_t index = 0; index < a.values.size(); ++index) {
            if (a.values[index] != b.values[index])
                return indexed_path(path + ".values", index);
        }
        if (a.extra_flags != b.extra_flags)
            return path + ".extra_flags";
        if (a.weight != b.weight)
            return path + ".weight";
        if (a.timer != b.timer)
            return path + ".timer";
        if (a.bitvector != b.bitvector)
            return path + ".bitvector";
        for (size_t index = 0; index < a.affects.size(); ++index) {
            const std::string affect_path = indexed_path(path + ".affects", index);
            if (a.affects[index].location != b.affects[index].location)
                return affect_path + ".location";
            if (a.affects[index].modifier != b.affects[index].modifier)
                return affect_path + ".modifier";
        }
        if (a.wear_pos != b.wear_pos)
            return path + ".wear_pos";
        if (a.loaded_by != b.loaded_by)
            return path + ".loaded_by";
        if (a.version != b.version)
            return path + ".version";
        if (a.enchants.size() != b.enchants.size())
            return path + ".enchants.size";
        for (size_t index = 0; index < a.enchants.size(); ++index) {
            const std::string enchant_path = indexed_path(path + ".enchants", index);
            if (a.enchants[index].type != b.enchants[index].type)
                return enchant_path + ".type";
            if (a.enchants[index].amount != b.enchants[index].amount)
                return enchant_path + ".amount";
            if (a.enchants[index].align != b.enchants[index].align)
                return enchant_path + ".align";
        }
        return std::string();
    }

    std::string first_differing_object_list_field(const std::string& path, const std::vector<ObjectRecord>& a, const std::vector<ObjectRecord>& b)
    {
        if (a.size() != b.size())
            return path + ".size";
        for (size_t index = 0; index < a.size(); ++index) {
            std::string field = first_differing_object_record_field(indexed_path(path, index), a[index], b[index]);
            if (!field.empty())
                return field;
        }
        return std::string();
    }

} // namespace

std::string first_differing_field(const ObjectSaveData& a, const ObjectSaveData& b)
{
    if (a.version != b.version)
        return "version";
    if (a.rent.time != b.rent.time)
        return "rent.time";
    if (a.rent.rentcode != b.rent.rentcode)
        return "rent.rentcode";
    if (a.rent.net_cost_per_hour != b.rent.net_cost_per_hour)
        return "rent.net_cost_per_hour";
    if (a.rent.gold != b.rent.gold)
        return "rent.gold";
    if (a.rent.nitems != b.rent.nitems)
        return "rent.nitems";
    if (a.rent.spare0 != b.rent.spare0)
        return "rent.spare0";
    if (a.rent.spare1 != b.rent.spare1)
        return "rent.spare1";
    if (a.rent.spare2 != b.rent.spare2)
        return "rent.spare2";
    if (a.rent.spare3 != b.rent.spare3)
        return "rent.spare3";
    if (a.rent.spare4 != b.rent.spare4)
        return "rent.spare4";
    if (a.rent.spare5 != b.rent.spare5)
        return "rent.spare5";
    if (a.rent.spare6 != b.rent.spare6)
        return "rent.spare6";
    if (a.rent.spare7 != b.rent.spare7)
        return "rent.spare7";

    std::string field = first_differing_object_list_field("objects", a.objects, b.objects);
    if (!field.empty())
        return field;

    for (size_t index = 0; index < a.board_points.size(); ++index) {
        if (a.board_points[index] != b.board_points[index])
            return indexed_path("board_points", index);
    }

    if (a.aliases.size() != b.aliases.size())
        return "aliases.size";
    for (size_t index = 0; index < a.aliases.size(); ++index) {
        if (a.aliases[index].keyword != b.aliases[index].keyword)
            return indexed_path("aliases", index) + ".keyword";
        if (a.aliases[index].command != b.aliases[index].command)
            return indexed_path("aliases", index) + ".command";
    }

    if (a.followers.size() != b.followers.size())
        return "followers.size";
    for (size_t index = 0; index < a.followers.size(); ++index) {
        const FollowerData& follower_a = a.followers[index];
        const FollowerData& follower_b = b.followers[index];
        const std::string path = indexed_path("followers", index);
        if (follower_a.fol_vnum != follower_b.fol_vnum)
            return path + ".fol_vnum";
        if (follower_a.mount_vnum != follower_b.mount_vnum)
            return path + ".mount_vnum";
        if (follower_a.wimpy != follower_b.wimpy)
            return path + ".wimpy";
        if (follower_a.exp != follower_b.exp)
            return path + ".exp";
        if (follower_a.flag_config != follower_b.flag_config)
            return path + ".flag_config";
        if (follower_a.spare1 != follower_b.spare1)
            return path + ".spare1";
        if (follower_a.spare2 != follower_b.spare2)
            return path + ".spare2";
        field = first_differing_object_list_field(path + ".objects", follower_a.objects, follower_b.objects);
        if (!field.empty())
            return field;
    }

    return std::string();
}

} // namespace objects_json
