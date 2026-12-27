#include "storage_paths.h"
#include "rots/storage_keys/portable_name.h"
#include "rots/text_formatting/ascii.h"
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
        // Prefix reserved for sibling transaction scratch directories.
        constexpr std::string_view SCRATCH_PREFIX = ".rots-txn-";

        // True on Windows, which opens a device instead of a file with a device's name.
        constexpr bool HOST_RESERVES_DEVICE_NAMES
            = disk::path::preferred_separator == disk::path::value_type('\\');

        // False for a name the rules refuse, and for one that would look like a recovery
        // directory.
        bool valid_component(const disk::path& component, KeyRules rules)
        {
            std::string name;
            const EntryName native = component.native();
            for (const disk::path::value_type unit : native) {
                // Narrowing a wide character could turn it into an allowed one.
                if (static_cast<unsigned int>(unit) > '~') {
                    return false;
                }
                name.push_back(static_cast<char>(unit));
            }

            const bool allow_devices
                = rules == KeyRules::GAME_FOLDERS && !HOST_RESERVES_DEVICE_NAMES;
            if (!storage_keys::is_portable_name(name)
                && !(allow_devices && storage_keys::is_portable_spelling(name))) {
                return false;
            }
            return !ascii::starts_with_ignoring_case(name, SCRATCH_PREFIX);
        }

        // Succeed only for a real directory. A symbolic link is INVALID_ARGUMENT and a missing
        // path NOT_FOUND. out_error receives the platform code.
        StoreStatus check_directory(const disk::path& directory, std::error_code& out_error)
        {
            const disk::file_status status = disk::symlink_status(directory, out_error);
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
            for (const disk::path& component : components) {
                if (component.empty()) {
                    continue;
                }

                if (component == "." || component == "..") {
                    return report_failure<StoreStatus>(operation, action, StoreError::INVALID_ARGUMENT);
                }
                directory /= component;
                std::error_code error;
                const StoreStatus checked = check_directory(directory, error);
                if (!checked) {
                    return report_failure<StoreStatus>(operation, action, *checked.error(), error);
                }
            }
            return StoreStatus::success({ });
        }

    } // namespace

    bool valid_key(const disk::path& key, KeyRules rules)
    {
        return !key.empty() && !key.has_root_path()
            && std::all_of(key.begin(), key.end(), [rules](const disk::path& component) -> bool {
                   return valid_component(component, rules);
               });
    }

    StoreStatus check_root(const disk::path& root, const Operation& operation)
    {
        const disk::path::string_type& native = root.native();
        const bool embedded_nul
            = native.find(disk::path::value_type { }) != disk::path::string_type::npos;
        // A relative root would silently resolve against the process directory.
        if (!root.is_absolute() || embedded_nul) {
            return report_failure<StoreStatus>(operation, "root", StoreError::INVALID_ARGUMENT);
        }

        const disk::path directory = root.root_path();
        const disk::path components = root.relative_path();
        return check_components(directory, components, operation, "root");
    }

    std::error_code restrict_directory(const disk::path& directory)
    {
        std::error_code error;
        const disk::file_status status = disk::symlink_status(directory, error);
        const disk::perms permissions = status.permissions();
        if (!error) {
            disk::perms inherited = disk::perms::none;
            if (permissions != disk::perms::unknown) {
                inherited = permissions & disk::perms::set_gid;
            }
            disk::permissions(directory, disk::perms::owner_all | inherited, error);
        }
        return error;
    }

    StoreResult<bool> inspect(const disk::path& root, const disk::path& key, KeyRules rules,
        Operation operation, std::vector<CreatedParent>* out_created)
    {
        if (!valid_key(key, rules)) {
            return report_failure<StoreResult<bool>>(
                operation, "target", StoreError::INVALID_ARGUMENT);
        }
        std::error_code error;
        disk::path directory = root;
        const disk::path parents = key.parent_path();
        for (const disk::path& component : parents) {
            directory /= component;
            const StoreStatus checked = check_directory(directory, error);
            if (checked) {
                continue;
            }

            if (!out_created || *checked.error() != StoreError::NOT_FOUND) {
                return report_failure<StoreResult<bool>>(
                    operation, "parent", *checked.error(), error);
            }
            // An interrupted erase may have left the only copy under the parent's name.
            const disk::path reservation = reservation_path(directory);
            const disk::file_status pending = disk::symlink_status(reservation, error);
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
        const disk::file_status status = disk::symlink_status(root / key, error);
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
        const disk::path parent = target.parent_path();
        const disk::path filename = target.filename();
        const std::string leaf = filename.string();
        return parent / (std::string(SCRATCH_PREFIX) + leaf);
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
    using Survey = StoreResult<std::vector<SurveyedEntry>>;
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
            ascii::to_lower_in_place(name);
            return names.insert(std::move(name)).second;
        }
    };

    // Succeed when directory, or the root for an empty one, is a real folder under a valid root.
    StoreStatus check_listable(const disk::path& root, const disk::path& directory, KeyRules rules,
        const Operation& operation)
    {
        if (!directory.empty() && !valid_key(directory, rules)) {
            return report_failure<StoreStatus>(operation, "list", StoreError::INVALID_ARGUMENT);
        }

        const StoreStatus checked
            = check_root(root, { operation.logger, operation.issues, FileScope::ROOT, 0 });
        if (!checked || directory.empty()) {
            return checked;
        }
        return check_components(root, directory, operation, "list");
    }

    // Return what an entry is that belongs to no unfinished commit.
    EntryKind kind_of(disk::file_type type)
    {
        switch (type) {
        case disk::file_type::regular:
            return EntryKind::FILE;
        case disk::file_type::directory:
            return EntryKind::FOLDER;
        case disk::file_type::symlink:
            return EntryKind::LINK;
        case disk::file_type::none:
        case disk::file_type::not_found:
        case disk::file_type::unknown:
            return EntryKind::UNKNOWN;
        default:
            return EntryKind::OTHER;
        }
    }

    // List directory's entries or its reservations, sorted by key. A limit selects strict
    // offline inventory. Any invalid entry fails the whole scan.
    Listing scan(const disk::path& root, const disk::path& directory, KeyRules rules,
        ScanKind kind, Operation operation, std::optional<std::size_t> max_children = std::nullopt)
    {
        const StoreStatus checked = check_listable(root, directory, rules, operation);
        if (!checked) {
            return Listing::failure(*checked.error());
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
            const disk::path::string_type& native = name.native();
            operation.child = native;
            const bool non_ascii = std::any_of(native.begin(), native.end(),
                [](auto unit) -> bool { return static_cast<unsigned int>(unit) > 127; });
            if (non_ascii) {
                return report_failure<Listing>(
                    operation, "list_name", StoreError::INVALID_ARGUMENT);
            }
            std::string target_name = name.string();
            const bool scratch = target_name.find(SCRATCH_PREFIX) == 0;
            if (scratch) {
                target_name.erase(0, SCRATCH_PREFIX.size());
            }
            const disk::path key = directory / target_name;
            if (!valid_key(key, rules)) {
                return report_failure<Listing>(
                    operation, "list_name", StoreError::INVALID_ARGUMENT);
            }
            const disk::file_status status = cursor->symlink_status(error);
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
    return scan(root, directory, rules, ScanKind::CONTENTS,
        { &diagnostics, issues, FileScope::LISTING, 0, !directory.empty() });
}

Listing AtomicFileStore::list_bounded(
    const disk::path& directory, std::size_t max_children, ReservationPolicy policy) const
{
    ScanKind kind = ScanKind::CONTENTS;
    if (policy == ReservationPolicy::IGNORE) {
        kind = ScanKind::PUBLISHED;
    }
    return scan(root, directory, rules, kind,
        { &diagnostics, issues, FileScope::LISTING, 0, !directory.empty() }, max_children);
}

Survey AtomicFileStore::survey(const disk::path& directory) const
{
    const Operation operation { &diagnostics, issues, FileScope::LISTING, 0, !directory.empty() };
    const StoreStatus checked = check_listable(root, directory, rules, operation);
    if (!checked) {
        return Survey::failure(*checked.error());
    }

    std::vector<SurveyedEntry> entries;
    std::error_code error;
    disk::directory_iterator cursor(root / directory, error);
    const disk::directory_iterator end;
    for (; !error && cursor != end; cursor.increment(error)) {
        const disk::path name = cursor->path().filename();
        // Unlike string(), this cannot fail on a Windows name outside the code page.
        std::string target_name = name.u8string();
        const bool reservation = target_name.size() > SCRATCH_PREFIX.size()
            && target_name.compare(0, SCRATCH_PREFIX.size(), SCRATCH_PREFIX) == 0;
        if (reservation) {
            target_name.erase(0, SCRATCH_PREFIX.size());
            entries.push_back({ directory / disk::u8path(target_name), EntryKind::RESERVATION });
            continue;
        }

        std::error_code type_error;
        const disk::file_status status = cursor->symlink_status(type_error);
        entries.push_back({ directory / name, kind_of(status.type()) });
    }

    if (error) {
        return report_failure<Survey>(operation, "list", StoreError::IO_FAILURE, error);
    }
    std::sort(entries.begin(), entries.end(),
        [](const SurveyedEntry& left, const SurveyedEntry& right) -> bool {
            return left.key < right.key;
        });
    return Survey::success(std::move(entries));
}

Report AtomicFileStore::inspect_recovery(const disk::path& directory) const
{
    const Listing reservations = scan(root, directory, rules, ScanKind::RESERVATIONS,
        { &diagnostics, issues, FileScope::LISTING, 0 });
    if (!reservations) {
        return Report::failure(*reservations.error());
    }
    std::vector<Reservation> report;
    const std::vector<DirectoryEntry>& entries = *reservations.value();
    for (const DirectoryEntry& entry : entries) {
        const Operation operation { &diagnostics, issues, FileScope::LISTING, report.size() + 1 };
        const StoreResult<bool> target = inspect(root, entry.key, rules, operation);
        if (!target) {
            return Report::failure(*target.error());
        }
        Reservation state { entry.key, true, *target.value() };
        std::error_code error;
        const disk::path scratch = reservation_path(root / entry.key);
        disk::directory_iterator cursor(scratch, error);
        const disk::directory_iterator end;
        for (; !error && cursor != end; cursor.increment(error)) {
            state.empty = false;
            const disk::file_status status = cursor->symlink_status(error);
            if (error) {
                break;
            }
            const disk::path name = cursor->path().filename();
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
    const StoreStatus checked = check_root(root, { &diagnostics, issues, FileScope::ROOT, 0 });
    if (!checked) {
        return checked;
    }
    const StoreResult<bool> target = inspect(root, key, rules, operation);
    if (!target) {
        return StoreStatus::failure(*target.error());
    }
    const disk::path scratch = reservation_path(root / key);
    std::error_code error;
    const StoreStatus directory = check_directory(scratch, error);
    if (!directory) {
        return report_failure<StoreStatus>(operation, "release", *directory.error(), error);
    }

    // remove() refuses a directory with contents, so an entry added since inspection survives.
    if (!disk::remove(scratch, error)) {
        StoreError cause = StoreError::IO_FAILURE;
        if (error == std::errc::directory_not_empty) {
            cause = StoreError::RECOVERY_REQUIRED;
        }
        return report_failure<StoreStatus>(operation, "release", cause, error);
    }
    return StoreStatus::success({ });
}
} // namespace rots::storage_fs
