#include "fixtures_write_command.h"

#include "fixture_failure.h"
#include "fixture_lib_writer.h"
#include "fixture_spec.h"
#include "fixture_spec_parser.h"
#include "input_name.h"
#include "rots/class_catalog/skill_catalog.h"
#include "rots/clocks/clock.h"
#include "rots/dice/stdlib_random_source.h"
#include "rotstool_command.h"
#include "written_fixture_character.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <filesystem>
#include <iostream>
#include <limits>
#include <optional>
#include <ostream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace rotstool {
namespace {

// The prefix of every message the command writes to err.
constexpr std::string_view MESSAGE_PREFIX = "rotstool fixtures write: ";

// The options and spec path of one fixtures write run.
struct FixturesWriteOptions {
    std::filesystem::path lib;
    std::optional<unsigned int> seed;
    bool verbose = false;
    std::filesystem::path spec_path;
};

std::pair<std::string_view, std::optional<std::string_view>>
split_option(std::string_view argument) {
    const std::size_t equals_position = argument.find('=');
    if (equals_position == std::string_view::npos) {
        return {argument, std::nullopt};
    }
    return {argument.substr(0, equals_position), argument.substr(equals_position + 1)};
}

bool parse_random_seed_value(std::string_view text, unsigned int &out_seed,
                             std::string &out_error_message) {
    if (text.empty()) {
        out_error_message = "Random seed expected after option --random-seed.";
        return false;
    }

    unsigned int parsed_seed = 0;
    const char *const text_end = text.data() + text.size();
    const std::from_chars_result parse_result = std::from_chars(text.data(), text_end, parsed_seed);
    if (parse_result.ptr != text_end || parse_result.ec == std::errc::invalid_argument) {
        out_error_message =
            "Illegal random seed " + std::string(text) + "; use a whole number with no sign.";
        return false;
    }
    if (parse_result.ec == std::errc::result_out_of_range) {
        out_error_message = "Random seed " + std::string(text) + " is too large; the largest is " +
                            std::to_string(std::numeric_limits<unsigned int>::max()) + ".";
        return false;
    }

    out_seed = parsed_seed;
    return true;
}

bool parse_fixtures_write_options(const std::vector<std::string> &arguments,
                                  FixturesWriteOptions &out_options,
                                  std::string &out_error_message) {
    bool has_lib = false;
    bool has_spec = false;
    for (std::size_t argument_index = 0; argument_index < arguments.size(); ++argument_index) {
        const std::string_view argument = arguments[argument_index];
        if (argument.size() < 2 || argument.front() != '-') {
            if (has_spec) {
                out_error_message = "only one spec file may be given.";
                return false;
            }
            out_options.spec_path = std::filesystem::path(argument);
            has_spec = true;
            continue;
        }

        const std::pair<std::string_view, std::optional<std::string_view>> option = split_option(argument);
        const std::string_view option_name = option.first;
        if (option_name == "--verbose") {
            if (option.second.has_value()) {
                out_error_message = "--verbose takes no value.";
                return false;
            }
            out_options.verbose = true;
            continue;
        }
        if (option_name != "--lib" && option_name != "--random-seed") {
            out_error_message = "unknown option " + std::string(option_name) + ".";
            return false;
        }

        std::string_view value;
        if (option.second.has_value()) {
            value = *option.second;
        } else if (argument_index + 1 < arguments.size()) {
            ++argument_index;
            value = arguments[argument_index];
        } else {
            out_error_message = std::string(option_name) + " needs a value.";
            return false;
        }

        if (option_name == "--lib") {
            if (has_lib) {
                out_error_message = "--lib may be given only once.";
                return false;
            }
            if (value.empty()) {
                out_error_message = "--lib needs a directory.";
                return false;
            }
            out_options.lib = std::filesystem::path(value);
            has_lib = true;
            continue;
        }

        if (out_options.seed.has_value()) {
            out_error_message = "--random-seed may be given only once.";
            return false;
        }
        unsigned int seed = 0;
        if (!parse_random_seed_value(value, seed, out_error_message)) {
            return false;
        }
        out_options.seed = seed;
    }

    if (!has_lib) {
        out_error_message = "--lib is required.";
        return false;
    }
    if (!has_spec) {
        out_error_message = "a spec file is required.";
        return false;
    }
    return true;
}

std::int64_t current_time_in_seconds() {
    const std::chrono::system_clock::time_point now = std::chrono::system_clock::now();
    const auto since_epoch =
        std::chrono::duration_cast<std::chrono::seconds>(now.time_since_epoch());
    return static_cast<std::int64_t>(since_epoch.count());
}

void report_fixture_seed(unsigned int seed, std::optional<unsigned int> requested_seed,
                         std::ostream &diagnostic) {
    char timestamp[32] = "Thu Jan  1 00:00:00";
    const std::time_t now = std::time(nullptr);
    if (const std::tm *const local = std::localtime(&now)) {
        std::strftime(timestamp, sizeof(timestamp), "%a %b %e %H:%M:%S", local);
    }

    if (requested_seed.has_value()) {
        diagnostic << timestamp << " :: Random numbers seeded with " << *requested_seed
                   << " from --random-seed.\n";
        return;
    }
    diagnostic << timestamp << " :: Random numbers seeded with " << seed
               << "; start with --random-seed " << seed << " to repeat them.\n";
}

void print_written_characters(const FixtureSpec &spec,
                              const std::vector<WrittenFixtureCharacter> &written, bool verbose,
                              std::ostream &out) {
    for (std::size_t character_index = 0; character_index < written.size(); ++character_index) {
        const WrittenFixtureCharacter &character = written[character_index];
        const std::string character_path = character.character_file.string();
        out << character.name << '\t' << character.idnum << '\t'
            << printable(character_path) << '\n';
        if (!verbose) {
            continue;
        }

        const std::vector<std::pair<int, int>> &practices = spec.characters[character_index].skill_practices;
        const std::size_t skill_count =
            std::min(practices.size(), character.skill_knowledge.size());
        for (std::size_t skill_index = 0; skill_index < skill_count; ++skill_index) {
            const std::pair<int, int> &knowledge = character.skill_knowledge[skill_index];
            out << character.name << '\t' << rots::class_catalog::skill_name(knowledge.first)
                << '\t' << practices[skill_index].second << '\t' << knowledge.second << '\n';
        }
    }
}

void report_fixture_failure(const FixtureFailure &failure, std::ostream &err) {
    err << MESSAGE_PREFIX << failure.stage << " (" << printable(failure.item)
        << "): " << printable(failure.reason) << '\n';
    if (!failure.recovery.empty()) {
        err << MESSAGE_PREFIX << "recovery: " << printable(failure.recovery) << '\n';
    }
}

} // namespace

int run_fixtures_write(const std::vector<std::string> &arguments, std::ostream &out,
                       std::ostream &err) {
    FixturesWriteOptions options;
    std::string error_message;
    if (!parse_fixtures_write_options(arguments, options, error_message)) {
        err << MESSAGE_PREFIX << printable(error_message) << "\n" << FIXTURES_WRITE_USAGE << "\n";
        return EXIT_CODE_USAGE;
    }

    std::string spec_text;
    if (!read_fixture_spec_file(options.spec_path, spec_text, error_message)) {
        err << MESSAGE_PREFIX << printable(error_message) << "\n";
        return EXIT_CODE_FAILURE;
    }
    FixtureSpec spec;
    if (!parse_fixture_spec(spec_text, spec, error_message)) {
        err << MESSAGE_PREFIX << printable(error_message) << "\n";
        return EXIT_CODE_FAILURE;
    }

    const unsigned int seed =
        rots::dice::seed_random_numbers(options.seed, rots::clocks::draw_clock_seed);
    report_fixture_seed(seed, options.seed, std::cerr);
    const std::int64_t now = current_time_in_seconds();
    rots::dice::StdlibRandomSource random;
    const rots::outcome::Outcome<FixturePublication, FixtureFailure> written = write_fixtures_to_lib(spec, options.lib, now, random);
    if (!written) {
        report_fixture_failure(*written.error(), err);
        return EXIT_CODE_FAILURE;
    }

    const FixturePublication &publication = *written.value();
    print_written_characters(spec, publication.characters, options.verbose, out);
    for (const std::string& warning : publication.warnings) {
        err << MESSAGE_PREFIX << "warning: " << printable(warning) << '\n';
    }

    if (publication.cleanup_warning.has_value()) {
        err << printable(*publication.cleanup_warning) << '\n';
    }
    return EXIT_CODE_SUCCESS;
}

} // namespace rotstool
