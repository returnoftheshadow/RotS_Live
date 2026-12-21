#include "storage_paths.h"
#include <algorithm>
#include <cstdio>
#include <optional>
#include <set>
#include <string_view>
#include <utility>

namespace rots::storage_fs {
namespace disk = std::filesystem;
using namespace storage_ports;
namespace detail {
    namespace {
        constexpr std::string_view SCRATCH_PREFIX = ".rots-txn-";

        // False for names that can select devices, alternate streams or recovery directories, and
        // for anything outside printable ASCII.
        bool valid_component(const disk::path& component)
        {
            std::string folded;
            const auto& native = component.native();
            for (const auto unit : native) {
                const auto code = static_cast<unsigned int>(unit);
                if (code < ' ' || code > '~') {
                    return false;
                }
                char letter = static_cast<char>(unit);
                if (std::string_view("<>:\"/\\|?*~").find(letter) != std::string_view::npos) {
                    return false;
                }

                if (letter >= 'A' && letter <= 'Z') {
                    letter = static_cast<char>(letter + ('a' - 'A'));
                }
                folded.push_back(letter);
            }

            if (folded.empty() || folded.back() == '.' || folded.back() == ' '
                || folded.find(SCRATCH_PREFIX) == 0) {
                return false;
            }
            const auto dot = folded.find('.');
            auto stem = folded.substr(0, dot);
            while (!stem.empty() && stem.back() == ' ') {
                stem.pop_back();
            }

            if (stem == "nul" || stem == "con" || stem == "aux" || stem == "prn"
                || stem == "conin$" || stem == "conout$") {
                return false;
            }
            return !(stem.size() == 4 && (stem.find("com") == 0 || stem.find("lpt") == 0)
                && stem.back() >= '0' && stem.back() <= '9');
        }

        // Succeed only for a real directory. A symbolic link is INVALID_ARGUMENT and a missing
        // path NOT_FOUND. out_error receives the platform code.
        StoreStatus check_directory(const disk::path& directory, std::error_code& out_error)
        {
            const auto status = disk::symlink_status(directory, out_error);
            if (out_error == std::errc::no_such_file_or_directory
                || status.type() == disk::file_type::not_found) {
                return StoreStatus::failure(StoreError::NOT_FOUND);
            }

            if (out_error) {
                return StoreStatus::failure(StoreError::IO_FAILURE);
            }

            if (!disk::is_directory(status)) {
                return StoreStatus::failure(StoreError::INVALID_ARGUMENT);
            }
            return StoreStatus::success({ });
        }

        // Check each directory before walking through it, including the last directory
        // before any trailing separator that could make symlink_status follow a link.
        StoreStatus check_components(disk::path directory, const disk::path& components,
            const Operation& operation, const char* action)
        {
            for (const auto& component : components) {
                if (component.empty()) {
                    continue;
                }

                if (component == "." || component == "..") {
                    return report_failure<StoreStatus>(operation, action, StoreError::INVALID_ARGUMENT);
                }
                directory /= component;
                std::error_code error;
                const auto checked = check_directory(directory, error);
                if (!checked) {
                    return report_failure<StoreStatus>(operation, action, *checked.error(), error);
                }
            }
            return StoreStatus::success({ });
        }

    } // namespace

    bool valid_key(const disk::path& key)
    {
        return !key.empty() && !key.has_root_path()
            && std::all_of(key.begin(), key.end(), valid_component);
    }

    StoreStatus check_root(const disk::path& root, const Operation& operation)
    {
        const auto& native = root.native();
        const bool embedded_nul
            = native.find(disk::path::value_type { }) != disk::path::string_type::npos;
        // A relative root would silently resolve against the process directory.
        if (!root.is_absolute() || embedded_nul) {
            return report_failure<StoreStatus>(operation, "root", StoreError::INVALID_ARGUMENT);
        }

        const auto directory = root.root_path();
        const auto components = root.relative_path();
        return check_components(directory, components, operation, "root");
    }

    std::error_code restrict_directory(const disk::path& directory)
    {
        std::error_code error;
        const auto permissions = disk::symlink_status(directory, error).permissions();
        if (!error) {
            auto inherited = disk::perms::none;
            if (permissions != disk::perms::unknown) {
                inherited = permissions & disk::perms::set_gid;
            }
            disk::permissions(directory, disk::perms::owner_all | inherited, error);
        }
        return error;
    }

    StoreResult<bool> inspect(const disk::path& root, const disk::path& key, Operation operation,
        std::vector<CreatedParent>* out_created)
    {
        if (!valid_key(key)) {
            return report_failure<StoreResult<bool>>(
                operation, "target", StoreError::INVALID_ARGUMENT);
        }
        std::error_code error;
        auto directory = root;
        const auto parents = key.parent_path();
        for (const auto& component : parents) {
            directory /= component;
            const auto checked = check_directory(directory, error);
            if (checked) {
                continue;
            }

            if (!out_created || *checked.error() != StoreError::NOT_FOUND) {
                return report_failure<StoreResult<bool>>(
                    operation, "parent", *checked.error(), error);
            }
            // An interrupted erase may have left the only copy under the parent's name.
            const auto reservation = reservation_path(directory);
            const auto pending = disk::symlink_status(reservation, error);
            if (error && error != std::errc::no_such_file_or_directory) {
                return report_failure<StoreResult<bool>>(
                    operation, "parent_reservation", StoreError::IO_FAILURE, error);
            }

            if (pending.type() != disk::file_type::not_found) {
                return report_failure<StoreResult<bool>>(
                    operation, "parent_reservation", StoreError::CONFLICT);
            }
            // Reserve the rollback entry before mutating the tree.
            out_created->push_back({ directory, operation });
            if (!disk::create_directory(directory, error)) {
                out_created->pop_back();
                return report_failure<StoreResult<bool>>(
                    operation, "mkdir", StoreError::IO_FAILURE, error);
            }
            error = restrict_directory(directory);
            if (error) {
                return report_failure<StoreResult<bool>>(
                    operation, "directory_permissions", StoreError::IO_FAILURE, error);
            }
        }
        const auto status = disk::symlink_status(root / key, error);
        if (error == std::errc::no_such_file_or_directory
            || status.type() == disk::file_type::not_found) {
            if (operation.lookup) {
                return report_failure<StoreResult<bool>>(
                    operation, "target", StoreError::NOT_FOUND, error);
            }
            return StoreResult<bool>::success(false);
        }

        if (error) {
            return report_failure<StoreResult<bool>>(
                operation, "target", StoreError::IO_FAILURE, error);
        }

        if (!disk::is_regular_file(status)) {
            return report_failure<StoreResult<bool>>(
                operation, "target", StoreError::INVALID_ARGUMENT);
        }
        return StoreResult<bool>::success(true);
    }

    disk::path reservation_path(const disk::path& target)
    {
        return target.parent_path() / (std::string(SCRATCH_PREFIX) + target.filename().string());
    }

    StoreError Operation::failure(
        const char* action, StoreError reason, std::error_code error) const noexcept
    {
        if (issues) {
            issues->record({ scope, item, action, reason, error.value(), child });
        }

        if (!logger || (lookup && reason == StoreError::NOT_FOUND)) {
            return reason;
        }
        const char* cause = "io_failure";
        switch (reason) {
        case StoreError::NOT_FOUND:
            cause = "not_found";
            break;
        case StoreError::ALREADY_EXISTS:
            cause = "already_exists";
            break;
        case StoreError::INVALID_ARGUMENT:
            cause = "invalid_argument";
            break;
        case StoreError::CONFLICT:
            cause = "conflict";
            break;
        case StoreError::CORRUPT_DATA:
            cause = "corrupt_data";
            break;
        case StoreError::RECOVERY_REQUIRED:
            cause = "recovery_required";
            break;
        case StoreError::CLEANUP_FAILED:
            cause = "cleanup_failed";
            break;
        case StoreError::TRANSACTION_CLOSED:
            cause = "closed";
            break;
        case StoreError::ABORTED:
            cause = "aborted";
            break;
        default:
            break;
        }
        // Publication and rollback must not allocate, so format into a fixed buffer.
        char message[192] { };
        std::snprintf(message, sizeof(message), "storage %s item=%zu cause=%s code=%d", action,
            item, cause, error.value());
        logger->log(diagnostic_log::Severity::ERROR, message);
        return reason;
    }
} // namespace detail

namespace {
    using namespace detail;
    using Listing = StoreResult<std::vector<DirectoryEntry>>;
    using Report = StoreResult<std::vector<Reservation>>;

    // Which entries scan() returns.
    enum class ScanKind {
        CONTENTS, // Files and directories.
        PUBLISHED, // Visible entries after publication with pending cleanup.
        RESERVATIONS // Recovery directories, reported under their target's key.
    };

    // Validate an inventory under portable filename rules. Record the first reservation
    // without returning early so the size limit counts all children in any enumeration order.
    struct Inventory {
        std::set<std::string> names; // Folded names seen during this scan.
        std::size_t reservation = 0; // First scratch position, zero if none.
        disk::path reservation_name; // Entry name at that position.

        // Take ownership of an already validated ASCII component.
        [[nodiscard]] bool insert(std::string name)
        {
            for (auto& letter : name) {
                if (letter >= 'A' && letter <= 'Z') {
                    letter = static_cast<char>(letter + ('a' - 'A'));
                }
            }
            return names.insert(std::move(name)).second;
        }
    };

    // List directory's entries or its reservations, sorted by key. A limit selects strict
    // offline inventory. Any invalid entry fails the whole scan.
    Listing scan(const disk::path& root, const disk::path& directory, ScanKind kind,
        Operation operation, std::optional<std::size_t> max_children = std::nullopt)
    {
        if (!directory.empty() && !valid_key(directory)) {
            return report_failure<Listing>(operation, "list", StoreError::INVALID_ARGUMENT);
        }
        const auto checked = check_root(root, { operation.logger, operation.issues, FileScope::ROOT, 0 });
        if (!checked) {
            return Listing::failure(*checked.error());
        }

        if (!directory.empty()) {
            const auto child = check_components(root, directory, operation, "list");
            if (!child) {
                return Listing::failure(*child.error());
            }
        }
        Inventory inventory;
        std::vector<DirectoryEntry> entries;
        std::error_code error;
        disk::directory_iterator cursor(root / directory, error);
        const disk::directory_iterator end;
        // Outlives the loop so operation.child never refers to a destroyed name.
        disk::path name;
        for (; !error && cursor != end; cursor.increment(error)) {
            ++operation.item;
            operation.child = { };
            if (max_children && operation.item > *max_children) {
                return report_failure<Listing>(operation, "list_limit", StoreError::CORRUPT_DATA);
            }
            name = cursor->path().filename();
            const auto& native = name.native();
            operation.child = native;
            const bool non_ascii = std::any_of(native.begin(), native.end(),
                [](auto unit) -> bool { return static_cast<unsigned int>(unit) > 127; });
            if (non_ascii) {
                return report_failure<Listing>(
                    operation, "list_name", StoreError::INVALID_ARGUMENT);
            }
            auto target_name = name.string();
            const bool scratch = target_name.find(SCRATCH_PREFIX) == 0;
            if (scratch) {
                target_name.erase(0, SCRATCH_PREFIX.size());
            }
            const auto key = directory / target_name;
            if (!valid_key(key)) {
                return report_failure<Listing>(
                    operation, "list_name", StoreError::INVALID_ARGUMENT);
            }
            const auto status = cursor->symlink_status(error);
            if (error) {
                return report_failure<Listing>(operation, "list_type", StoreError::IO_FAILURE, error);
            }
            const bool folder = disk::is_directory(status);
            if (!folder && (scratch || !disk::is_regular_file(status))) {
                return report_failure<Listing>(
                    operation, "list_type", StoreError::INVALID_ARGUMENT);
            }

            if (max_children) {
                if (scratch) {
                    if (kind != ScanKind::PUBLISHED && inventory.reservation == 0) {
                        inventory.reservation = operation.item;
                        inventory.reservation_name = name;
                    }
                    continue;
                }

                if (!inventory.insert(std::move(target_name))) {
                    return report_failure<Listing>(operation, "list_alias", StoreError::CONFLICT);
                }
            }

            if (scratch == (kind == ScanKind::RESERVATIONS)) {
                entries.push_back({ key, folder });
            }
        }

        if (error) {
            // Opening or advancing the iterator failed outside an identified child.
            operation.item = 0;
            operation.child = { };
            return report_failure<Listing>(operation, "list", StoreError::IO_FAILURE, error);
        }

        if (inventory.reservation != 0) {
            operation.item = inventory.reservation;
            operation.child = inventory.reservation_name.native();
            return report_failure<Listing>(operation, "list_reservation", StoreError::CONFLICT);
        }
        std::sort(entries.begin(), entries.end(),
            [](const auto& left, const auto& right) -> bool { return left.key < right.key; });
        return Listing::success(std::move(entries));
    }
} // namespace

Listing AtomicFileStore::list(const disk::path& directory) const
{
    return scan(root, directory, ScanKind::CONTENTS,
        { &diagnostics, issues, FileScope::LISTING, 0, !directory.empty() });
}

Listing AtomicFileStore::list_bounded(
    const disk::path& directory, std::size_t max_children, ReservationPolicy policy) const
{
    auto kind = ScanKind::CONTENTS;
    if (policy == ReservationPolicy::IGNORE) {
        kind = ScanKind::PUBLISHED;
    }
    return scan(root, directory, kind,
        { &diagnostics, issues, FileScope::LISTING, 0, !directory.empty() }, max_children);
}

Report AtomicFileStore::inspect_recovery(const disk::path& directory) const
{
    const auto reservations = scan(root, directory, ScanKind::RESERVATIONS,
        { &diagnostics, issues, FileScope::LISTING, 0 });
    if (!reservations) {
        return Report::failure(*reservations.error());
    }
    std::vector<Reservation> report;
    const auto& entries = *reservations.value();
    for (const auto& entry : entries) {
        const Operation operation { &diagnostics, issues, FileScope::LISTING, report.size() + 1 };
        const auto target = inspect(root, entry.key, operation);
        if (!target) {
            return Report::failure(*target.error());
        }
        Reservation state { entry.key, true, *target.value() };
        std::error_code error;
        const auto scratch = reservation_path(root / entry.key);
        disk::directory_iterator cursor(scratch, error);
        const disk::directory_iterator end;
        for (; !error && cursor != end; cursor.increment(error)) {
            state.empty = false;
            const auto status = cursor->symlink_status(error);
            if (error) {
                break;
            }
            const auto name = cursor->path().filename();
            if (!disk::is_regular_file(status) || (name != "old" && name != "new")) {
                return report_failure<Report>(
                    operation, "inspect_reservation", StoreError::RECOVERY_REQUIRED);
            }

            if (name == "old") {
                state.backup = true;
            } else {
                state.replacement = true;
            }
        }

        if (error) {
            return report_failure<Report>(
                operation, "inspect_reservation", StoreError::IO_FAILURE, error);
        }
        report.push_back(std::move(state));
    }
    return Report::success(std::move(report));
}

StoreStatus AtomicFileStore::release_empty_reservation(const disk::path& key)
{
    const Operation operation { &diagnostics, issues };
    const auto checked = check_root(root, { &diagnostics, issues, FileScope::ROOT, 0 });
    if (!checked) {
        return checked;
    }
    const auto target = inspect(root, key, operation);
    if (!target) {
        return StoreStatus::failure(*target.error());
    }
    const auto scratch = reservation_path(root / key);
    std::error_code error;
    const auto directory = check_directory(scratch, error);
    if (!directory) {
        return report_failure<StoreStatus>(operation, "release", *directory.error(), error);
    }

    // remove() refuses a directory with contents, so an entry added since inspection survives.
    if (!disk::remove(scratch, error)) {
        auto cause = StoreError::IO_FAILURE;
        if (error == std::errc::directory_not_empty) {
            cause = StoreError::RECOVERY_REQUIRED;
        }
        return report_failure<StoreStatus>(operation, "release", cause, error);
    }
    return StoreStatus::success({ });
}
} // namespace rots::storage_fs
