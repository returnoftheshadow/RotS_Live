#include "rots/storage_fs/atomic_file_store.h"
#include "publication.h"
#include <algorithm>
#include <array>
#include <fstream>
#include <limits>
#include <string_view>
#include <utility>

namespace rots::storage_fs {
namespace {
    namespace disk = std::filesystem;
    using namespace storage_ports;
    using diagnostic_log::Severity;
    using GuardResult = StoreResult<std::unique_ptr<TransactionGuard>>;
    using ReadResult = StoreResult<std::string>;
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

    bool valid_key(const disk::path& key)
    {
        return !key.empty() && !key.has_root_path() && std::all_of(key.begin(), key.end(), valid_component);
    }

    // The absolute root is host configuration. No lookup may silently use the process directory.
    StoreStatus check_directory(const disk::path& directory)
    {
        std::error_code error;
        const auto status = disk::symlink_status(directory, error);
        if (error == std::errc::no_such_file_or_directory) {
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
            const auto checked = check_directory(directory);
            if (!checked) {
                return checked;
            }
        }
        return StoreStatus::success({ });
    }

    // Success means the destination is either a regular file (true) or absent (false).
    StoreResult<bool> inspect(const disk::path& root, const disk::path& key)
    {
        if (!valid_key(key)) {
            return StoreResult<bool>::failure(StoreError::InvalidArgument);
        }
        auto directory = root;
        const auto parents = key.parent_path();
        for (const auto& component : parents) {
            directory /= component;
            const auto checked = check_directory(directory);
            if (!checked) {
                return StoreResult<bool>::failure(*checked.error());
            }
        }
        std::error_code error;
        const auto status = disk::symlink_status(root / key, error);
        if (error == std::errc::no_such_file_or_directory || status.type() == disk::file_type::not_found) {
            return StoreResult<bool>::success(false);
        }

        if (error) {
            return StoreResult<bool>::failure(StoreError::IoFailure);
        }

        if (!disk::is_regular_file(status)) {
            return StoreResult<bool>::failure(StoreError::InvalidArgument);
        }
        return StoreResult<bool>::success(true);
    }

    // A successful directory reservation grants ownership of just its two named files.
    struct PreparedFile {
        disk::path target; // Final directory entry.
        disk::path scratch; // Private sibling directory, also a per-target reservation.
        disk::path replacement; // Prepared bytes for publication.
        disk::path backup; // Original bytes for rollback.
        bool reserved = false; // Cleanup may touch only directories created by this batch.
        bool existed = false; // Determines whether rollback restores or removes the target.
        bool retained = false; // Keep the backup for operator recovery after a failed restore.
    };

    StoreStatus write_bytes(const disk::path& path, std::string_view bytes)
    {
        if (bytes.size() > static_cast<std::uintmax_t>(std::numeric_limits<std::streamsize>::max())) {
            return StoreStatus::failure(StoreError::InvalidArgument);
        }
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        output.close();
        if (!output) {
            return StoreStatus::failure(StoreError::IoFailure);
        }
        std::error_code error;
        disk::permissions(path, disk::perms::owner_read | disk::perms::owner_write, error);
        if (error) {
            return StoreStatus::failure(StoreError::IoFailure);
        }
        return StoreStatus::success({ });
    }

    // Reserve alongside the target so every publication and restoration stays on one volume.
    StoreStatus prepare(PreparedFile& in_out_file, std::string_view bytes)
    {
        std::error_code error;
        if (!disk::create_directory(in_out_file.scratch, error)) {
            if (!error || error == std::errc::file_exists) {
                return StoreStatus::failure(StoreError::Conflict);
            }
            return StoreStatus::failure(StoreError::IoFailure);
        }
        in_out_file.reserved = true;
        disk::permissions(in_out_file.scratch, disk::perms::owner_all, error);
        if (error) {
            return StoreStatus::failure(StoreError::IoFailure);
        }

        if (in_out_file.existed) {
            // Keep the old destination readable until the replacement rename.
            if (!disk::copy_file(in_out_file.target, in_out_file.backup, disk::copy_options::none, error)) {
                return StoreStatus::failure(StoreError::IoFailure);
            }
        }
        return write_bytes(in_out_file.replacement, bytes);
    }

    // Try every owned entry. False means at least one cleanup operation failed.
    bool cleanup(const std::vector<PreparedFile>& files, const detail::FileOperations& operations)
    {
        bool clean = true;
        for (const auto& file : files) {
            if (!file.reserved || file.retained) {
                continue;
            }

            if (operations.remove(file.replacement)) {
                clean = false;
            }

            if (operations.remove(file.backup)) {
                clean = false;
            }

            if (operations.remove(file.scratch)) {
                clean = false;
            }
        }
        return clean;
    }

    // Release reserved directories if preparation unwinds before publication.
    struct PreparationGuard {
        const std::vector<PreparedFile>& files; // Precomputed entries for this batch.
        const detail::FileOperations& operations; // Removes scratch entries if preparation unwinds.
        bool active = true; // Normal completion reports cleanup errors explicitly.

        ~PreparationGuard()
        {
            if (active) {
                cleanup(files, operations);
            }
        }
    };

    // Attempt every restoration even when another file needs manual recovery.
    StoreStatus rollback(std::vector<PreparedFile>& in_out_files, std::size_t count, const detail::FileOperations& operations)
    {
        bool restored = true;
        while (count > 0) {
            auto& file = in_out_files[--count];
            std::error_code error;
            if (file.existed) {
                error = operations.rename(file.backup, file.target);
            } else {
                error = operations.remove(file.target);
            }

            if (error) {
                restored = false;
                file.retained = true;
            }
        }
        const bool clean = cleanup(in_out_files, operations);
        if (!restored) {
            return StoreStatus::failure(StoreError::RecoveryRequired);
        }

        if (!clean) {
            return StoreStatus::failure(StoreError::CleanupFailed);
        }
        return StoreStatus::failure(StoreError::IoFailure);
    }

    // Staging is memory-only, so abandoning a guard has no filesystem side effects.
    class FileTransaction final : public TransactionGuard {
    public:
        // The coordinator, its root and its sink must outlive this guard.
        FileTransaction(const AtomicFileStore& store, const disk::path& directory, diagnostic_log::DiagnosticLogger& logger)
            : owner(store)
            , root(directory)
            , diagnostics(logger)
        {
        }

        // Mismatched stores and invalid or duplicate destinations abort all staged writes.
        StoreStatus add(const AtomicFileStore& store, const disk::path& key, std::string bytes)
        {
            if (closed) {
                return StoreStatus::failure(StoreError::TransactionClosed);
            }

            if (aborted) {
                return StoreStatus::failure(StoreError::Aborted);
            }

            if (&owner != &store || !valid_key(key)) {
                aborted = true;
                return StoreStatus::failure(StoreError::InvalidArgument);
            }

            for (const auto& change : changes) {
                if (change.key == key) {
                    aborted = true;
                    return StoreStatus::failure(StoreError::Conflict);
                }
            }
            changes.push_back({ key, std::move(bytes) });
            return StoreStatus::success({ });
        }

        StoreStatus commit() override
        {
            if (closed) {
                diagnostics.log(Severity::Error, "commit called on a closed storage transaction");
                return StoreStatus::failure(StoreError::TransactionClosed);
            }
            closed = true;
            if (aborted) {
                return StoreStatus::failure(StoreError::Aborted);
            }
            const auto result = detail::commit_files(root, changes, { });
            if (!result) {
                switch (*result.error()) {
                case StoreError::RecoveryRequired: {
                    diagnostics.log(Severity::Error, "commit rollback incomplete, retain recovery directories");
                    break;
                }
                case StoreError::CommittedCleanupFailed: {
                    diagnostics.log(Severity::Warning, "commit published all files, cleanup incomplete");
                    break;
                }
                default: {
                    diagnostics.log(Severity::Error, "commit failed, no replacements remain published");
                    break;
                }
                }
            }
            return result;
        }

    private:
        const AtomicFileStore& owner; // Reject writes from a different coordinator.
        const disk::path& root; // Borrowed for the guard lifetime.
        diagnostic_log::DiagnosticLogger& diagnostics; // Synchronous host sink.
        std::vector<detail::Replacement> changes; // Ordered payloads owned by this guard.
        bool aborted = false; // A staging error forbids partial commit.
        bool closed = false; // A commit attempt consumes the batch.
    };
} // namespace

std::error_code detail::FileOperations::rename(const disk::path& from, const disk::path& destination) const noexcept
{
    std::error_code error;
    disk::rename(from, destination, error);
    return error;
}

std::error_code detail::FileOperations::remove(const disk::path& file) const noexcept
{
    std::error_code error;
    disk::remove(file, error);
    return error;
}

StoreStatus detail::commit_files(const disk::path& root, const std::vector<Replacement>& changes, const FileOperations& operations)
{
    const auto checked = check_root(root);
    if (!checked) {
        return checked;
    }
    std::vector<PreparedFile> files;
    files.reserve(changes.size());
    for (const auto& change : changes) {
        const auto existing = inspect(root, change.key);
        if (!existing) {
            return StoreStatus::failure(*existing.error());
        }
        PreparedFile file;
        file.target = root / change.key;
        const auto filename = file.target.filename();
        const auto name = filename.string();
        file.scratch = file.target.parent_path() / (std::string(SCRATCH_PREFIX) + name);
        file.replacement = file.scratch / "new";
        file.backup = file.scratch / "old";
        file.existed = *existing.value();
        files.push_back(std::move(file));
    }

    PreparationGuard guard { files, operations };
    for (std::size_t index = 0; index < files.size(); ++index) {
        const auto prepared = prepare(files[index], changes[index].bytes);
        if (!prepared) {
            guard.active = false;
            if (!cleanup(files, operations)) {
                return StoreStatus::failure(StoreError::CleanupFailed);
            }
            return prepared;
        }
    }
    // No path construction or container growth between publication and compensation.
    guard.active = false;
    std::size_t count = 0;
    for (const auto& file : files) {
        if (operations.rename(file.replacement, file.target)) {
            return rollback(files, count, operations);
        }
        ++count;
    }

    if (!cleanup(files, operations)) {
        return StoreStatus::failure(StoreError::CommittedCleanupFailed);
    }
    return StoreStatus::success({ });
}

AtomicFileStore::AtomicFileStore(disk::path lib_root, diagnostic_log::DiagnosticLogger& logger)
    : root(std::move(lib_root))
    , diagnostics(logger)
{
}

ReadResult AtomicFileStore::read(const disk::path& key) const
{
    const auto checked = check_root(root);
    if (!checked) {
        diagnostics.log(Severity::Error, "read requires a valid storage root");
        return ReadResult::failure(*checked.error());
    }
    const auto existing = inspect(root, key);
    if (!existing) {
        if (*existing.error() != StoreError::NotFound) {
            diagnostics.log(Severity::Error, "read could not validate storage path");
        }
        return ReadResult::failure(*existing.error());
    }

    if (!*existing.value()) {
        return ReadResult::failure(StoreError::NotFound);
    }

    std::ifstream input(root / key, std::ios::binary);
    std::array<char, 8192> buffer;
    std::string bytes;
    while (input.read(buffer.data(), buffer.size())) {
        bytes.append(buffer.data(), buffer.size());
    }

    if (input.bad() || !input.eof()) {
        diagnostics.log(Severity::Error, "read failed before end of file");
        return ReadResult::failure(StoreError::IoFailure);
    }
    bytes.append(buffer.data(), static_cast<std::size_t>(input.gcount()));
    return ReadResult::success(std::move(bytes));
}

StoreStatus AtomicFileStore::replace(const disk::path& key, std::string bytes)
{
    const auto started = begin_write();
    if (!started) {
        return StoreStatus::failure(*started.error());
    }
    auto& batch = **started.value();
    const auto staged = stage(batch, key, std::move(bytes));
    if (!staged) {
        return staged;
    }
    return batch.commit();
}

StoreStatus AtomicFileStore::stage(TransactionGuard& batch, const disk::path& key, std::string bytes)
{
    auto* transaction = dynamic_cast<FileTransaction*>(&batch);
    if (!transaction) {
        diagnostics.log(Severity::Error, "stage received an incompatible backend");
        return StoreStatus::failure(StoreError::InvalidArgument);
    }
    const auto result = transaction->add(*this, key, std::move(bytes));
    if (!result) {
        diagnostics.log(Severity::Error, "stage rejected a storage operation");
    }
    return result;
}

GuardResult AtomicFileStore::begin_write()
{
    const auto checked = check_root(root);
    if (!checked) {
        diagnostics.log(Severity::Error, "begin_write requires a valid storage root");
        return GuardResult::failure(*checked.error());
    }
    auto guard = std::make_unique<FileTransaction>(*this, root, diagnostics);
    return GuardResult::success(std::move(guard));
}
} // namespace rots::storage_fs
