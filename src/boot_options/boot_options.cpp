#include "rots/boot_options/boot_options.h"
#include "rots/json/json_text.h"
#include "rots/json/json_utils.h"

#include <algorithm>
#include <iterator>
#include <utility>

namespace rots::boot_options {
namespace {
    // One entry per OptionId, in enum order.
    constexpr OptionSpec SCHEMA[] = {
        // The bank reads its two when used, and a vault already over a lowered limit still works.
        { "bank_slots", 10, 1, 100, "Item slots in each vault", false },
        { "bank_coin_limit_gold", 1000, 0, 100000, "Most gold a vault holds", false },
        // Mid-run it could skip the reboot warnings, and move the bank's fee day under stored items.
        { "daily_reboot_hour_utc", 10, 0, 23, "Reboot/fee hour", true },
        { "shape_copy", 0, 0, 1, "1 = shape copy/reset allowed", false },
        { "perf_timer", 1, 0, 1, "1 = time pulses (see perf)", false },
        // The game starts the thread once, at boot.
        { "background_log", 0, 0, 1, "1 = threaded log", true },
    };
    static_assert(std::size(SCHEMA) == static_cast<std::size_t>(OptionId::COUNT));

    // One entry per TextOptionId, in enum order.
    constexpr TextOptionSpec TEXT_SCHEMA[] = {
        { "live_lib", "Live's lib directory, for object versions in shape copy and reset", false },
    };
    static_assert(std::size(TEXT_SCHEMA) == static_cast<std::size_t>(TextOptionId::COUNT));

    // An entry whose value was refused. Its warning says what is used instead, which another entry
    // for the same key can set, so the warning is finished after the whole file is read.
    template <class Id>
    struct RejectedEntry {
        std::size_t warning; // Index in ParseResult::warnings.
        Id option; // The option whose value was rejected.
    };

    // The position in schema of the entry called name, as its Id; nullopt when there is none.
    template <class Id, class Spec, std::size_t SIZE>
    std::optional<Id> find_in(const Spec (&schema)[SIZE], std::string_view name)
    {
        for (std::size_t index = 0; index < SIZE; ++index) {
            if (name == schema[index].name) {
                return static_cast<Id>(index);
            }
        }
        return std::nullopt;
    }
} // namespace

const OptionSpec& spec_for(OptionId option)
{
    return SCHEMA[static_cast<std::size_t>(option)];
}

const TextOptionSpec& spec_for(TextOptionId option)
{
    return TEXT_SCHEMA[static_cast<std::size_t>(option)];
}

Values defaults()
{
    Values values;
    for (std::size_t index = 0; index < values.entries.size(); ++index) {
        values.entries[index] = SCHEMA[index].default_value;
    }
    return values;
}

std::optional<OptionId> find_option(std::string_view name)
{
    return find_in<OptionId>(SCHEMA, name);
}

std::optional<TextOptionId> find_text_option(std::string_view name)
{
    return find_in<TextOptionId>(TEXT_SCHEMA, name);
}

bool is_in_range(OptionId option, std::int64_t value)
{
    const OptionSpec& spec = spec_for(option);
    return value >= spec.min_value && value <= spec.max_value;
}

std::string text_problem(std::string_view text)
{
    if (text.size() > MAX_TEXT_VALUE_LENGTH) {
        return "is longer than " + std::to_string(MAX_TEXT_VALUE_LENGTH) + " characters";
    }

    const auto is_control = [](char character) -> bool {
        const auto byte = static_cast<unsigned char>(character);
        return byte < 0x20 || byte == 0x7f;
    };
    if (std::any_of(text.begin(), text.end(), is_control)) {
        return "has a control character";
    }
    return "";
}

std::string object_folder(std::string_view lib)
{
    return std::string(lib) + "/world/obj";
}

std::string live_lib_problem(const LibFindings& findings)
{
    // This port's own lib would compare each object with itself, and nothing shape copy says would
    // show it.
    if (findings.is_own_lib) {
        return "that is this port's own lib, not live's.";
    }

    if (!findings.has_readable_objects) {
        return "no object files can be read in\n\r  " + findings.object_folder;
    }
    return "";
}

ParseResult parse(std::string_view text)
{
    ParseResult result { defaults(), false, { } };
    if (text.find_first_not_of(" \t\r\n") == std::string_view::npos) {
        return result;
    }

    std::vector<RejectedEntry<OptionId>> rejected;
    std::vector<RejectedEntry<TextOptionId>> rejected_texts;
    json::JsonReader reader(text);
    const auto read_entry = [&result, &rejected, &rejected_texts](
                                std::string_view key, json::JsonReader& nested) -> json::JsonStatus {
        const std::optional<TextOptionId> text_option = find_text_option(key);
        if (text_option) {
            const json::JsonResult<std::string> parsed = nested.parse_string();
            if (!parsed) {
                return json::JsonStatus::failure(*parsed.error());
            }

            const std::string& value = *parsed.value();
            const std::string problem = text_problem(value);
            if (problem.empty()) {
                result.values[*text_option] = value;
            } else {
                const std::size_t warning_index = result.warnings.size();
                rejected_texts.push_back({ warning_index, *text_option });
                result.warnings.push_back(
                    "BOOT OPTIONS: " + std::string(key) + ": value " + problem);
            }
            return json::JsonStatus::success(std::monostate { });
        }

        const std::optional<OptionId> option = find_option(key);
        if (!option) {
            result.warnings.push_back(
                "BOOT OPTIONS: " + std::string(key) + ": unknown setting - ignored");
            return nested.skip_value();
        }

        const json::JsonResult<std::int64_t> parsed = nested.parse_int64();
        if (!parsed) {
            return json::JsonStatus::failure(*parsed.error());
        }

        const std::int64_t value = *parsed.value();
        if (is_in_range(*option, value)) {
            result.values[*option] = static_cast<int>(value);
        } else {
            const OptionSpec& spec = spec_for(*option);
            const std::size_t warning_index = result.warnings.size();
            rejected.push_back({ warning_index, *option });
            const std::string value_text = std::to_string(value);
            const std::string min_text = std::to_string(spec.min_value);
            const std::string max_text = std::to_string(spec.max_value);
            result.warnings.push_back("BOOT OPTIONS: " + std::string(key) + ": " + value_text
                + " out of range " + min_text + "-" + max_text);
        }
        return json::JsonStatus::success(std::monostate { });
    };
    const json::JsonStatus root_status = reader.parse_root_object(read_entry);
    if (!root_status) {
        return { defaults(), true, { "BOOT OPTIONS: file unreadable - defaults used" } };
    }

    for (const RejectedEntry<OptionId>& entry : rejected) {
        const int used = result.values[entry.option];
        const OptionSpec& spec = spec_for(entry.option);
        std::string& warning = result.warnings[entry.warning];
        warning += " - ";
        if (used == spec.default_value) {
            warning += "default ";
        }
        warning += std::to_string(used) + " used";
    }

    for (const RejectedEntry<TextOptionId>& entry : rejected_texts) {
        const std::string& used = result.values[entry.option];
        std::string& warning = result.warnings[entry.warning];
        if (used.empty()) {
            warning += " - left empty";
        } else {
            warning += " - " + used + " used";
        }
    }
    return result;
}

std::string serialize(const Values& values)
{
    std::string text = "{\n";
    for (std::size_t index = 0; index < values.entries.size(); ++index) {
        if (index != 0) {
            text += ",\n";
        }
        text += "  \"";
        text += SCHEMA[index].name;
        text += "\": ";
        text += std::to_string(values.entries[index]);
    }

    for (std::size_t index = 0; index < values.texts.size(); ++index) {
        text += ",\n  \"";
        text += TEXT_SCHEMA[index].name;
        text += "\": ";
        json::append_quoted_json(text, values.texts[index]);
    }
    return text + "\n}\n";
}

int daily_reboot_minutes_left(std::int64_t epoch_seconds_utc, int reboot_hour_utc)
{
    const int hour = static_cast<int>((epoch_seconds_utc / 3600) % 24);
    const int minute = static_cast<int>((epoch_seconds_utc / 60) % 60);
    if (hour == reboot_hour_utc && minute <= 1) {
        return 0;
    }

    // The notices go out in the hour before the reboot, which is hour 23 when the reboot is at 0.
    if (hour == (reboot_hour_utc + 23) % 24) {
        switch (minute) {
        case 30:
        case 55:
        case 56:
        case 59:
            return 60 - minute;
        default:
            break;
        }
    }
    return -1;
}
} // namespace rots::boot_options
