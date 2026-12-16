#include "storage_paths.h"
#include <algorithm>
#include <cstdio>
#include <string_view>

namespace rots::storage_fs {
namespace disk = std::filesystem;
using namespace storage_ports;
namespace detail {
    namespace {
        constexpr std::string_view SCRATCH_PREFIX = ".rots-txn-";

        // Reject aliases that can select devices, alternate streams or our recovery directories.
        // Backend adapters supply portable ASCII keys, independent of the host's path encoding.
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

            if (folded.empty() || folded.back() == '.' || folded.back() == ' ' || folded.find(SCRATCH_PREFIX) == 0) {
                return false;
            }
            const auto dot = folded.find('.');
            auto stem = folded.substr(0, dot);
            while (!stem.empty() && stem.back() == ' ') {
                stem.pop_back();
            }

            if (stem == "nul" || stem == "con" || stem == "aux" || stem == "prn" || stem == "conin$" || stem == "conout$") {
                return false;
            }
            return !(stem.size() == 4 && (stem.find("com") == 0 || stem.find("lpt") == 0)
                && stem.back() >= '0' && stem.back() <= '9');
        }

    } // namespace

    bool valid_key(const disk::path& key)
    {
        return !key.empty() && !key.has_root_path() && std::all_of(key.begin(), key.end(), valid_component);
    }

    // The absolute root is host configuration. No lookup may silently use the process directory.
    static StoreStatus check_directory(const disk::path& directory, std::error_code& error)
    {
        const auto status = disk::symlink_status(directory, error);
        if (error == std::errc::no_such_file_or_directory || status.type() == disk::file_type::not_found) {
            return StoreStatus::failure(StoreError::NotFound);
        }

        if (error) {
            return StoreStatus::failure(StoreError::IoFailure);
        }

        if (!disk::is_directory(status)) {
            return StoreStatus::failure(StoreError::InvalidArgument);
        }
        return StoreStatus::success({ });
    }

    StoreStatus check_root(const disk::path& root)
    {
        if (!root.is_absolute() || root.native().find(disk::path::value_type { }) != disk::path::string_type::npos) {
            return StoreStatus::failure(StoreError::InvalidArgument);
        }
        // A trailing separator or a later child can otherwise cause symlink_status
        // to follow a directory link before examining the final component.
        auto directory = root.root_path();
        const auto components = root.relative_path();
        for (const auto& component : components) {
            if (component.empty()) {
                continue;
            }

            if (component == "." || component == "..") {
                return StoreStatus::failure(StoreError::InvalidArgument);
            }
            directory /= component;
            std::error_code error;
            const auto checked = check_directory(directory, error);
            if (!checked) {
                return checked;
            }
        }
        return StoreStatus::success({ });
    }

    std::error_code restrict_directory(const disk::path& directory)
    {
        std::error_code error;
        const auto permissions = disk::symlink_status(directory, error).permissions();
        if (!error) {
            const auto inherited = permissions == disk::perms::unknown ? disk::perms::none : permissions & disk::perms::set_gid;
            disk::permissions(directory, disk::perms::owner_all | inherited, error);
        }
        return error;
    }

    // Success means the destination is either a regular file (true) or absent (false).
    StoreResult<bool> inspect(const disk::path& root, const disk::path& key, Operation operation, std::vector<CreatedParent>* created)
    {
        if (!valid_key(key)) {
            return StoreResult<bool>::failure(operation.failure("target", StoreError::InvalidArgument));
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
            if (!created || *checked.error() != StoreError::NotFound) {
                return StoreResult<bool>::failure(operation.failure("parent", *checked.error(), error));
            }
            // An interrupted erase may have left the only copy under the parent's name.
            const auto pending = disk::symlink_status(reservation_path(directory), error);
            if (error && error != std::errc::no_such_file_or_directory) {
                return StoreResult<bool>::failure(operation.failure("parent_reservation", StoreError::IoFailure, error));
            }
            if (pending.type() != disk::file_type::not_found) {
                return StoreResult<bool>::failure(operation.failure("parent_reservation", StoreError::Conflict));
            }
            // Reserve the rollback entry before mutating the tree.
            created->push_back({ directory, operation });
            if (!disk::create_directory(directory, error)) {
                created->pop_back();
                return StoreResult<bool>::failure(operation.failure("mkdir", StoreError::IoFailure, error));
            }
            error = restrict_directory(directory);
            if (error) {
                return StoreResult<bool>::failure(operation.failure("directory_permissions", StoreError::IoFailure, error));
            }
        }
        const auto status = disk::symlink_status(root / key, error);
        if (error == std::errc::no_such_file_or_directory || status.type() == disk::file_type::not_found) {
            return StoreResult<bool>::success(false);
        }

        if (error) {
            return StoreResult<bool>::failure(operation.failure("target", StoreError::IoFailure, error));
        }

        if (!disk::is_regular_file(status)) {
            return StoreResult<bool>::failure(operation.failure("target", StoreError::InvalidArgument));
        }
        return StoreResult<bool>::success(true);
    }

    disk::path reservation_path(const disk::path& target)
    {
        return target.parent_path() / (std::string(SCRATCH_PREFIX) + target.filename().string());
    }

    StoreError Operation::failure(const char* action, StoreError reason, std::error_code error) const noexcept
    {
        if (!logger || (allow_missing && reason == StoreError::NotFound)) {
            return reason;
        }
        const char* cause = "io_failure";
        switch (reason) {
        case StoreError::NotFound:
            cause = "not_found";
            break;
        case StoreError::AlreadyExists:
            cause = "already_exists";
            break;
        case StoreError::InvalidArgument:
            cause = "invalid_argument";
            break;
        case StoreError::Conflict:
            cause = "conflict";
            break;
        case StoreError::RecoveryRequired:
            cause = "recovery_required";
            break;
        case StoreError::CleanupFailed:
            cause = "cleanup_failed";
            break;
        case StoreError::TransactionClosed:
            cause = "closed";
            break;
        case StoreError::Aborted:
            cause = "aborted";
            break;
        default:
            break;
        }
        // Keep publication and compensation free of dynamic message construction.
        char message[192] { };
        std::snprintf(message, sizeof(message), "storage %s item=%zu cause=%s code=%d", action, item, cause, error.value());
        logger->log(diagnostic_log::Severity::Error, message);
        return reason;
    }
} // namespace detail

namespace {
    using namespace detail;
    using Listing = StoreResult<std::vector<DirectoryEntry>>;
    using Report = StoreResult<std::vector<Reservation>>;

    // Walk only verified physical parents. Fail a scan instead of returning a partial index.
    Listing scan(const disk::path& root, const disk::path& directory, bool reservations, Operation operation)
    {
        if (!directory.empty() && !valid_key(directory)) {
            return Listing::failure(operation.failure("list", StoreError::InvalidArgument));
        }
        const auto checked = check_root(root / directory);
        if (!checked) {
            return Listing::failure(operation.failure("list", *checked.error()));
        }
        std::vector<DirectoryEntry> entries;
        std::error_code error;
        disk::directory_iterator cursor(root / directory, error);
        const disk::directory_iterator end;
        for (; !error && cursor != end; cursor.increment(error)) {
            const auto name = cursor->path().filename();
            const auto& native = name.native();
            if (std::any_of(native.begin(), native.end(), [](auto unit) { return static_cast<unsigned int>(unit) > 127; })) {
                return Listing::failure(operation.failure("list_name", StoreError::InvalidArgument));
            }
            const auto text = name.string();
            const bool scratch = text.find(SCRATCH_PREFIX) == 0;
            const auto key = directory / (scratch ? text.substr(SCRATCH_PREFIX.size()) : text);
            if (!valid_key(key)) {
                return Listing::failure(operation.failure("list_name", StoreError::InvalidArgument));
            }
            const auto status = cursor->symlink_status(error);
            if (error) {
                break;
            }
            const bool folder = disk::is_directory(status);
            if (!folder && (scratch || !disk::is_regular_file(status))) {
                return Listing::failure(operation.failure("list_type", StoreError::InvalidArgument));
            }
            if (scratch == reservations) {
                entries.push_back({ key, folder });
            }
        }
        if (error) {
            return Listing::failure(operation.failure("list", StoreError::IoFailure, error));
        }
        std::sort(entries.begin(), entries.end(), [](const auto& left, const auto& right) { return left.key < right.key; });
        return Listing::success(std::move(entries));
    }
} // namespace

Listing AtomicFileStore::list(const disk::path& directory) const
{
    return scan(root, directory, false, { &diagnostics, 1, !directory.empty() });
}

Report AtomicFileStore::inspect_recovery(const disk::path& directory) const
{
    const auto reservations = scan(root, directory, true, { &diagnostics });
    if (!reservations) {
        return Report::failure(*reservations.error());
    }
    std::vector<Reservation> report;
    for (const auto& entry : *reservations.value()) {
        const Operation operation { &diagnostics, report.size() + 1 };
        const auto target = inspect(root, entry.key, operation);
        if (!target) {
            return Report::failure(*target.error());
        }
        Reservation state { entry.key, true, *target.value() };
        std::error_code error;
        disk::directory_iterator cursor(reservation_path(root / entry.key), error);
        const disk::directory_iterator end;
        for (; !error && cursor != end; cursor.increment(error)) {
            state.empty = false;
            const auto status = cursor->symlink_status(error);
            if (error) {
                break;
            }
            const auto name = cursor->path().filename();
            if (!disk::is_regular_file(status) || (name != "old" && name != "new")) {
                return Report::failure(operation.failure("inspect_reservation", StoreError::RecoveryRequired));
            }
            if (name == "old") {
                state.backup = true;
            } else {
                state.replacement = true;
            }
        }
        if (error) {
            return Report::failure(operation.failure("inspect_reservation", StoreError::IoFailure, error));
        }
        report.push_back(std::move(state));
    }
    return Report::success(std::move(report));
}

StoreStatus AtomicFileStore::release_empty_reservation(const disk::path& key)
{
    const Operation operation { &diagnostics };
    const auto checked = check_root(root);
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
        return StoreStatus::failure(operation.failure("release", *directory.error(), error));
    }
    // A single directory removal fails closed even if an unexpected entry appeared after inspection.
    if (!disk::remove(scratch, error)) {
        const auto cause = error == std::errc::directory_not_empty ? StoreError::RecoveryRequired : StoreError::IoFailure;
        return StoreStatus::failure(operation.failure("release", cause, error));
    }
    return StoreStatus::success({ });
}
} // namespace rots::storage_fs
