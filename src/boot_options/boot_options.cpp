#include "rots/boot_options/boot_options.h"
#include "rots/json/json_utils.h"

namespace rots::boot_options {
namespace {
    // One entry per OptionId, in enum order.
    constexpr OptionSpec SCHEMA[] = {
        { "bank_slots", 10, 1, 100, "item slots in each bank vault" },
        { "bank_coin_limit_gold", 1000, 0, 100000, "most gold a bank vault holds" },
        { "daily_reboot_hour_utc", 10, 0, 23,
            "hour (UTC) of the daily reboot and of the bank's new fee day" },
    };
    static_assert(std::size(SCHEMA) == static_cast<std::size_t>(OptionId::COUNT));

    // An out-of-range entry. Its warning names the value used instead, which another entry for the
    // same key can set, so the warning is finished after the whole file is read.
    struct RejectedEntry {
        std::size_t warning; // Index in ParseResult::warnings.
        OptionId option; // The option whose value was rejected.
    };
}

const OptionSpec& spec_for(OptionId option)
{
    return SCHEMA[static_cast<std::size_t>(option)];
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
    for (std::size_t index = 0; index < std::size(SCHEMA); ++index) {
        if (name == SCHEMA[index].name) {
            return static_cast<OptionId>(index);
        }
    }
    return std::nullopt;
}

bool is_in_range(OptionId option, std::int64_t value)
{
    const auto& spec = spec_for(option);
    return value >= spec.min_value && value <= spec.max_value;
}

ParseResult parse(std::string_view text)
{
    ParseResult result { defaults(), false, { } };
    if (text.find_first_not_of(" \t\r\n") == std::string_view::npos) {
        return result;
    }

    std::vector<RejectedEntry> rejected;
    json::JsonReader reader(text);
    const auto read_entry = [&result, &rejected](const std::string& key, json::JsonReader* nested,
                                std::string* out_error) -> bool {
        const auto option = find_option(key);
        if (!option) {
            result.warnings.push_back("BOOT OPTIONS: " + key + ": unknown setting - ignored");
            return nested->skip_value(out_error);
        }

        std::int64_t value = 0;
        if (!nested->parse_int64(&value, out_error)) {
            return false;
        }

        if (is_in_range(*option, value)) {
            result.values[*option] = static_cast<int>(value);
        } else {
            const auto& spec = spec_for(*option);
            rejected.push_back({ result.warnings.size(), *option });
            result.warnings.push_back("BOOT OPTIONS: " + key + ": " + std::to_string(value)
                + " out of range " + std::to_string(spec.min_value) + "-"
                + std::to_string(spec.max_value));
        }
        return true;
    };
    if (!reader.parse_root_object(read_entry, nullptr)) {
        return { defaults(), true, { "BOOT OPTIONS: file unreadable - defaults used" } };
    }

    for (const auto& entry : rejected) {
        const int used = result.values[entry.option];
        auto& warning = result.warnings[entry.warning];
        warning += " - ";
        if (used == spec_for(entry.option).default_value) {
            warning += "default ";
        }
        warning += std::to_string(used) + " used";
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
        }
    }
    return -1;
}
} // namespace rots::boot_options
