#include "players_import_command.h"
#include "import_roots.h"
#include "path_boundary.h"
#include "player_import_report.h"
#include "player_snapshot_reader.h"
#include "publish_once.h"
#include "rots/account_domain/sha512_crypt_hasher.h"
#include "rots/diagnostic_log/null_logger.h"
#include "rotstool_command.h"
#include <algorithm>
#include <charconv>
#include <optional>
#include <ostream>
#include <set>

namespace rotstool {
using namespace rots::storage_fs;
using namespace rots::storage_ports;
namespace disk = std::filesystem;
namespace {
    // Four times the usual cost, because old passwords are short. The server's crypt() needs
    // about 37 ms for one check, well inside a 250 ms game pulse.
    constexpr std::uint32_t CLAIM_HASH_ROUNDS = 20'000;

    // Borrows argument strings only while the command runs.
    struct Request {
        std::string_view source; // Absolute snapshot root.
        std::string_view destination; // Absolute private scratch root.
        std::string_view producer; // Operator's independent layout confirmation.
        std::optional<std::size_t> accepted_held; // Held entries the operator has reviewed.
        std::set<std::string> absent; // Folders the operator confirms the copy leaves out.
    };

    bool parse_count(std::string_view text, std::optional<std::size_t>& out_count)
    {
        std::size_t count = 0;
        const std::from_chars_result parsed = std::from_chars(text.data(), text.data() + text.size(), count);
        if (parsed.ec != std::errc() || parsed.ptr != text.data() + text.size()) {
            return false;
        }
        out_count = count;
        return true;
    }

    // Adds a folder the copy may leave out. Returns false for any other, or a repeated one.
    bool parse_absent(const std::string& folder, std::set<std::string>& in_out_absent)
    {
        const bool optional = folder == "accounts" || folder == "plrobjs" || folder == "exploits";
        return optional && in_out_absent.insert(folder).second;
    }

    bool parse(const std::vector<std::string>& arguments, Request& in_out_request)
    {
        if (arguments.size() % 2 != 0) {
            return false;
        }

        for (std::size_t index = 0; index < arguments.size(); index += 2) {
            const std::string& flag = arguments[index];
            const std::string& value = arguments[index + 1];
            if (value.empty() || value.rfind("--", 0) == 0) {
                return false;
            }

            if (flag == "--source" && in_out_request.source.empty()) {
                in_out_request.source = value;
            } else if (flag == "--destination" && in_out_request.destination.empty()) {
                in_out_request.destination = value;
            } else if (flag == "--producer" && in_out_request.producer.empty()) {
                in_out_request.producer = value;
            } else if (flag == "--without") {
                if (!parse_absent(value, in_out_request.absent)) {
                    return false;
                }
            } else if (flag != "--accept-held" || in_out_request.accepted_held
                || !parse_count(value, in_out_request.accepted_held)) {
                return false;
            }
        }
        return !in_out_request.source.empty() && !in_out_request.destination.empty();
    }

    // Returns the checked physical path of a root, or nullopt after reporting why not.
    std::optional<disk::path> resolve(
        std::string_view raw_path, Phase phase, PlayerImportReport& report)
    {
        const paths::BoundaryOptions options {
            paths::RelativePathPolicy::REQUIRE_ABSOLUTE,
            paths::LeafExistencePolicy::MUST_EXIST,
        };
        report.enter(phase);
        const rots::outcome::Outcome<disk::path, paths::BoundaryError> resolved = paths::resolve_boundary_path(raw_path, options);
        if (!resolved) {
            report.reject("INVALID_ROOT_PATH");
            return std::nullopt;
        }
        return *resolved.value();
    }

    // Checks that the destination is empty, private and apart from the snapshot.
    bool ready(const disk::path& source, const disk::path& destination, AtomicFileStore& store,
        PlayerImportReport& report)
    {
        report.enter(Phase::DESTINATION);
        const StoreResult<std::vector<DirectoryEntry>> existing = store.list_bounded({ }, 1);
        if (!existing || !existing.value()->empty()) {
            report.reject("DESTINATION_NOT_EMPTY");
            return false;
        }

        if (!is_private_directory(destination)) {
            report.reject("PRIVATE_DIRECTORY_REQUIRED");
            return false;
        }

        if (!are_separate_trees(source, destination)) {
            report.reject("ROOTS_OVERLAP_OR_IDENTITY_UNKNOWN");
            return false;
        }
        return true;
    }

    // Compares everything published with the plan. An unexpected file is a failure too.
    bool matches(const PlayerImportPlan& plan, const AtomicFileStore& store,
        PlayerImportReport& report, ReservationPolicy policy)
    {
        std::set<disk::path> folders { disk::path() };
        for (const std::pair<const disk::path, std::string>& output : plan.outputs) {
            const StoreResult<std::string> bytes = store.read(output.first);
            if (!bytes || *bytes.value() != output.second) {
                report.reject("BYTE_MISMATCH");
                return false;
            }

            for (disk::path folder = output.first.parent_path(); !folder.empty();
                folder = folder.parent_path()) {
                folders.insert(folder);
            }
        }

        // No folder holds more entries than the plan has files, plus one leftover scratch folder
        // for each when cleanup is pending.
        const std::size_t most_children = std::max<std::size_t>(2 * plan.outputs.size(), 1);
        std::size_t published = 0;
        for (const disk::path& folder : folders) {
            const StoreResult<std::vector<DirectoryEntry>> entries = store.list_bounded(folder, most_children, policy);
            if (!entries) {
                report.reject("INVENTORY_FAILED");
                return false;
            }

            const std::vector<DirectoryEntry>& children = *entries.value();
            for (const DirectoryEntry& child : children) {
                if (child.directory && !folders.count(child.key)) {
                    report.reject("UNEXPECTED_ARTIFACT");
                    return false;
                }
                published += !child.directory;
            }
        }

        if (published != plan.outputs.size()) {
            report.reject("UNEXPECTED_ARTIFACT");
            return false;
        }
        return true;
    }

    int publish(const PlayerImportPlan& plan, const std::vector<SnapshotFile>& snapshot,
        PlayerSnapshotReader& reader, AtomicFileStore& store, PlayerImportReport& report)
    {
        const auto stage = [&](TransactionGuard& batch) -> StoreStatus {
            constexpr WriteOptions CREATE_ONLY { FileAccess::PRIVATE, true, true };
            for (const std::pair<const disk::path, std::string>& output : plan.outputs) {
                const StoreStatus staged = store.stage(batch, output.first, output.second, CREATE_ONLY);
                if (!staged) {
                    return staged;
                }
            }
            return StoreStatus::success({ });
        };
        const auto verify = [&](ReservationPolicy policy) -> bool {
            if (!reader.still_holds(snapshot)) {
                report.reject(reader.problem());
                return false;
            }
            return matches(plan, store, report, policy);
        };
        return publish_once(store, report, stage, verify);
    }

    int convert(const Request& request, PlayerImportReport& report)
    {
        report.enter(Phase::VALIDATE);
        if (request.producer != "jammy-i386") {
            report.reject("CONFIRM_PRODUCER_FROM_SNAPSHOT_RECORDS");
            return publication_exit::REFUSED;
        }

        const std::optional<disk::path> source = resolve(request.source, Phase::SOURCE, report);
        const std::optional<disk::path> destination = resolve(request.destination, Phase::DESTINATION, report);
        if (!source || !destination) {
            return publication_exit::REFUSED;
        }

        rots::diagnostic_log::NullLogger logger;
        AtomicFileStore store(*destination, logger, &report);
        if (!ready(*source, *destination, store, report)) {
            return publication_exit::REFUSED;
        }

        report.enter(Phase::SOURCE);
        PlayerSnapshotReader reader(*source, request.absent);
        std::vector<SnapshotFile> snapshot;
        if (!reader.read(snapshot)) {
            report.reject(reader.problem());
            return publication_exit::REFUSED;
        }

        report.enter(Phase::VALIDATE);
        rots::account_domain::Sha512CryptHasher hasher(CLAIM_HASH_ROUNDS);
        const auto hash_password
            = [&hasher](std::string_view password) -> std::optional<std::string> {
            const std::optional<rots::account_domain::HashedSecret> secret = hasher.hash(password);
            if (!secret) {
                return std::nullopt;
            }
            return secret->hash;
        };
        const rots::outcome::Outcome<PlayerImportPlan, PlayerImportRefusal> planned = plan_player_import(snapshot, hash_password);
        if (!planned) {
            report.reject(*planned.error(), snapshot);
            return publication_exit::REFUSED;
        }

        const PlayerImportPlan& plan = *planned.value();
        report.describe(plan, snapshot);
        if (plan.held.size() != request.accepted_held.value_or(0)) {
            report.reject("REVIEW_HELD_ENTRIES_AND_ACCEPT_THEIR_COUNT");
            return publication_exit::REFUSED;
        }
        return publish(plan, snapshot, reader, store, report);
    }
} // namespace

int run_players_import(
    const std::vector<std::string>& arguments, std::ostream& out, std::ostream& err)
{
    Request request;
    if (!parse(arguments, request)) {
        try {
            err << PLAYERS_IMPORT_USAGE << '\n';
        } catch (...) {
            // Usage remains a refusal even if diagnostics are unavailable.
        }
        return EXIT_CODE_USAGE;
    }

    PlayerImportReport report;
    int code = publication_exit::REFUSED;
    try {
        code = convert(request, report);
    } catch (...) {
        // publish_once owns every exception after the first write attempt.
        report.complete = false;
        report.reject("PREFLIGHT_EXCEPTION");
    }
    report.print(code, out, err);
    return code;
}

} // namespace rotstool
