#include "rots/storage_fs/atomic_file_store.h"
#include "publication.h"
#include "storage_paths.h"
#include <array>
#include <cerrno>
#include <fstream>
#include <limits>
#include <set>
#include <string_view>
#include <utility>

namespace rots::storage_fs {
namespace {
    namespace disk = std::filesystem;
    using namespace storage_ports;
    using diagnostic_log::Severity;
    using GuardResult = StoreResult<std::unique_ptr<TransactionGuard>>;
    using ReadResult = StoreResult<std::string>;
    using namespace detail;

    // A successful directory reservation grants ownership of just its two named files.
    struct PreparedFile {
        disk::path target; // Final directory entry.
        disk::path scratch; // Private sibling directory, also a per-target reservation.
        disk::path replacement; // Prepared bytes for publication.
        disk::path backup; // Original bytes for rollback.
        Operation operation; // Redacted batch position for failures.
        bool erase = false; // Publish by moving the target into the reservation.
        bool reserved = false; // Cleanup may touch only directories created by this batch.
        bool existed = false; // Determines whether rollback restores or removes the target.
        bool retained = false; // Keep the backup for operator recovery after a failed restore.
    };

    StoreStatus write_bytes(const PreparedFile& file, std::string_view bytes, FileAccess access)
    {
        if (bytes.size() > static_cast<std::uintmax_t>(std::numeric_limits<std::streamsize>::max())) {
            return StoreStatus::failure(file.operation.failure("size", StoreError::InvalidArgument));
        }
        errno = 0;
        std::ofstream output(file.replacement, std::ios::binary | std::ios::trunc);
        output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        output.close();
        if (!output) {
            return StoreStatus::failure(file.operation.failure("write", StoreError::IoFailure, { errno, std::generic_category() }));
        }
        using Mode = disk::perms;
        auto permissions = Mode::owner_read | Mode::owner_write;
        std::error_code error;
        if (access == FileAccess::GroupReadWrite) {
            permissions |= Mode::group_read | Mode::group_write;
        } else if (access == FileAccess::Preserve && file.existed) {
            const auto previous = disk::symlink_status(file.target, error).permissions();
            if (error || previous == Mode::unknown) {
                return StoreStatus::failure(file.operation.failure("read_permissions", StoreError::IoFailure, error));
            }
            // Never copy set-id or sticky bits onto newly written data.
            permissions = previous & Mode::all;
        }
        disk::permissions(file.replacement, permissions, error);
        if (error) {
            return StoreStatus::failure(file.operation.failure("permissions", StoreError::IoFailure, error));
        }
        return StoreStatus::success({ });
    }

    // Reserve alongside the target so every publication and restoration stays on one volume.
    StoreStatus prepare(PreparedFile& in_out_file, const Replacement& change)
    {
        const auto operation = in_out_file.operation;
        std::error_code error;
        if (!disk::create_directory(in_out_file.scratch, error)) {
            const bool conflict = !error || error == std::errc::file_exists;
            return StoreStatus::failure(operation.failure("reserve", conflict ? StoreError::Conflict : StoreError::IoFailure, error));
        }
        in_out_file.reserved = true;
        error = restrict_directory(in_out_file.scratch);
        if (error) {
            return StoreStatus::failure(operation.failure("reserve_permissions", StoreError::IoFailure, error));
        }
        if (in_out_file.erase) {
            return StoreStatus::success({ });
        }
        if (in_out_file.existed) {
            // Keep the old destination readable until the replacement rename.
            if (!disk::copy_file(in_out_file.target, in_out_file.backup, disk::copy_options::none, error)) {
                return StoreStatus::failure(operation.failure("backup", StoreError::IoFailure, error));
            }
        }
        return write_bytes(in_out_file, *change.bytes, change.options.access);
    }

    // Try every owned entry. Failed rollback keeps the entire affected reservation.
    bool cleanup(const std::vector<PreparedFile>& files, const FileOperations& operations)
    {
        bool clean = true;
        for (const auto& file : files) {
            if (!file.reserved || file.retained) {
                continue;
            }
            for (const auto* entry : { &file.replacement, &file.backup, &file.scratch }) {
                if (const auto error = operations.remove(*entry)) {
                    file.operation.failure("cleanup", StoreError::CleanupFailed, error);
                    clean = false;
                }
            }
        }
        return clean;
    }

    // Never recurse into a new parent. Unrelated or retained contents must survive.
    struct PreparationGuard {
        std::vector<PreparedFile> files; // Reservations owned by this commit.
        std::vector<CreatedParent> created; // Parents in creation order.
        const FileOperations& operations; // Single-entry filesystem mutations.
        bool active = true; // Also compensate when preparation unwinds.

        bool discard()
        {
            active = false;
            bool clean = cleanup(files, operations);
            for (auto parent = created.rbegin(); parent != created.rend(); ++parent) {
                if (const auto error = operations.remove(parent->path)) {
                    parent->operation.failure("remove_parent", StoreError::CleanupFailed, error);
                    clean = false;
                }
            }
            return clean;
        }

        ~PreparationGuard()
        {
            if (active) {
                discard();
            }
        }
    };

    // Attempt every restoration even when another file needs manual recovery.
    StoreStatus rollback(PreparationGuard& guard, std::size_t count)
    {
        bool restored = true;
        while (count > 0) {
            auto& file = guard.files[--count];
            const auto error = file.existed ? guard.operations.rename(file.backup, file.target) : guard.operations.remove(file.target);
            if (error) {
                file.operation.failure("rollback", StoreError::RecoveryRequired, error);
                restored = false;
                file.retained = true;
            }
        }
        const bool clean = guard.discard();
        if (!restored) {
            return StoreStatus::failure(StoreError::RecoveryRequired);
        }
        return StoreStatus::failure(clean ? StoreError::IoFailure : StoreError::CleanupFailed);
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

        // Consult only this guard. Reservations without a payload never supply bytes.
        ReadResult read(const AtomicFileStore& store, const disk::path& key) const
        {
            if (&owner != &store) {
                return ReadResult::failure(StoreError::InvalidArgument);
            }
            if (closed || aborted) {
                return ReadResult::failure(closed ? StoreError::TransactionClosed : StoreError::Aborted);
            }
            for (const auto& change : changes) {
                if (change.key == key) {
                    return change.bytes ? ReadResult::success(*change.bytes) : ReadResult::failure(StoreError::NotFound);
                }
            }
            return owner.read(key);
        }

        // Mismatched stores and invalid or duplicate destinations abort all staged writes.
        StoreStatus claim(const AtomicFileStore& store, const disk::path& key)
        {
            const Operation operation { &diagnostics, changes.size() + 1 };
            if (closed) {
                return StoreStatus::failure(operation.failure("stage", StoreError::TransactionClosed));
            }

            if (aborted) {
                return StoreStatus::failure(operation.failure("stage", StoreError::Aborted));
            }

            if (&owner != &store || !valid_key(key)) {
                aborted = true;
                return StoreStatus::failure(operation.failure("stage", StoreError::InvalidArgument));
            }

            if (!claim_target(key)) {
                aborted = true;
                return StoreStatus::failure(operation.failure("stage", StoreError::Conflict));
            }
            return StoreStatus::success({ });
        }

        StoreStatus add(const AtomicFileStore& store, const disk::path& key, std::optional<std::string> bytes, WriteOptions options)
        {
            const auto reserved = claim(store, key);
            if (!reserved) {
                return reserved;
            }
            changes.push_back({ key, std::move(bytes), options });
            return StoreStatus::success({ });
        }

        void abort() noexcept override { aborted = true; }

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
            const auto result = detail::commit_files(root, changes, { }, &diagnostics);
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
        // Every target denotes a file, including reserved absences. Compare
        // validated ASCII components identically on case-sensitive and folding hosts.
        bool claim_target(const disk::path& key)
        {
            std::string folded;
            for (const auto& component : key) {
                for (const auto unit : component.native()) {
                    const auto lower = unit >= 'A' && unit <= 'Z' ? unit + ('a' - 'A') : unit;
                    folded.push_back(static_cast<char>(lower));
                }
                folded.push_back('/');
                if (targets.count(folded)) {
                    return false;
                }
            }
            // If an earlier claim is a descendant, the first possible match
            // in lexicographic order must also be one.
            const auto next = targets.lower_bound(folded);
            if (next != targets.end() && next->compare(0, folded.size(), folded) == 0) {
                return false;
            }
            targets.emplace_hint(next, std::move(folded));
            return true;
        }

        const AtomicFileStore& owner; // Reject writes from a different coordinator.
        const disk::path& root; // Borrowed for the guard lifetime.
        diagnostic_log::DiagnosticLogger& diagnostics; // Synchronous host sink.
        std::set<std::string> targets; // Folded keys with a trailing slash to separate whole components.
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

StoreStatus detail::commit_files(const disk::path& root, const std::vector<Replacement>& changes, const FileOperations& operations, diagnostic_log::DiagnosticLogger* logger)
{
    const auto checked = check_root(root);
    if (!checked) {
        return StoreStatus::failure(Operation { logger }.failure("root", *checked.error()));
    }
    PreparationGuard guard { { }, { }, operations };
    guard.files.reserve(changes.size());
    for (const auto& change : changes) {
        const Operation operation { logger, guard.files.size() + 1 };
        const auto existing = inspect(root, change.key, operation, change.options.create_parents ? &guard.created : nullptr);
        if (!existing) {
            return StoreStatus::failure(guard.discard() ? *existing.error() : StoreError::CleanupFailed);
        }
        const bool exists = *existing.value();
        if ((!change.bytes && !exists) || (change.options.create_only && exists)) {
            const auto reason = operation.failure("target", exists ? StoreError::AlreadyExists : StoreError::NotFound);
            return StoreStatus::failure(guard.discard() ? reason : StoreError::CleanupFailed);
        }
        auto& file = guard.files.emplace_back();
        file.operation = operation;
        file.target = root / change.key;
        file.scratch = reservation_path(file.target);
        file.replacement = file.scratch / "new";
        file.backup = file.scratch / "old";
        file.existed = exists;
        file.erase = !change.bytes;
        const auto prepared = prepare(file, change);
        if (!prepared) {
            return StoreStatus::failure(guard.discard() ? *prepared.error() : StoreError::CleanupFailed);
        }
    }
    // No path construction or container growth between publication and compensation.
    guard.active = false;
    std::size_t count = 0;
    for (const auto& file : guard.files) {
        const auto error = file.erase ? operations.rename(file.target, file.backup) : operations.rename(file.replacement, file.target);
        if (error) {
            file.operation.failure(file.erase ? "erase" : "publish", StoreError::IoFailure, error);
            return rollback(guard, count);
        }
        ++count;
    }
    if (!cleanup(guard.files, operations)) {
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
    const auto existing = inspect(root, key, { &diagnostics, 1, true });
    if (!existing) {
        return ReadResult::failure(*existing.error());
    }

    if (!*existing.value()) {
        return ReadResult::failure(StoreError::NotFound);
    }

    errno = 0;
    std::ifstream input(root / key, std::ios::binary);
    std::array<char, 8192> buffer;
    std::string bytes;
    while (input.read(buffer.data(), buffer.size())) {
        bytes.append(buffer.data(), buffer.size());
    }

    if (input.bad() || !input.eof()) {
        Operation { &diagnostics }.failure("read", StoreError::IoFailure, { errno, std::generic_category() });
        return ReadResult::failure(StoreError::IoFailure);
    }
    bytes.append(buffer.data(), static_cast<std::size_t>(input.gcount()));
    return ReadResult::success(std::move(bytes));
}

ReadResult AtomicFileStore::read_for_update(const TransactionGuard& batch, const disk::path& key) const
{
    const auto* transaction = dynamic_cast<const FileTransaction*>(&batch);
    return transaction ? transaction->read(*this, key) : ReadResult::failure(StoreError::InvalidArgument);
}

StoreStatus AtomicFileStore::replace(const disk::path& key, std::string bytes, WriteOptions options)
{
    const auto started = begin_write();
    if (!started) {
        return StoreStatus::failure(*started.error());
    }
    auto& batch = **started.value();
    const auto staged = stage(batch, key, std::move(bytes), options);
    if (!staged) {
        return staged;
    }
    return batch.commit();
}

static StoreStatus stage_change(const AtomicFileStore& store, diagnostic_log::DiagnosticLogger& diagnostics, TransactionGuard& batch, const disk::path& key, std::optional<std::string> bytes, WriteOptions options)
{
    auto* transaction = dynamic_cast<FileTransaction*>(&batch);
    if (!transaction) {
        batch.abort();
        diagnostics.log(Severity::Error, "stage received an incompatible backend");
        return StoreStatus::failure(StoreError::InvalidArgument);
    }
    return transaction->add(store, key, std::move(bytes), options);
}

StoreStatus AtomicFileStore::stage(TransactionGuard& batch, const disk::path& key, std::string bytes, WriteOptions options)
{
    return stage_change(*this, diagnostics, batch, key, std::move(bytes), options);
}

StoreStatus AtomicFileStore::stage_erase(TransactionGuard& batch, const disk::path& key)
{
    return stage_change(*this, diagnostics, batch, key, std::nullopt, { });
}

StoreStatus AtomicFileStore::reserve_absent(TransactionGuard& batch, const disk::path& key)
{
    auto* transaction = dynamic_cast<FileTransaction*>(&batch);
    if (!transaction) {
        batch.abort();
        return StoreStatus::failure(StoreError::InvalidArgument);
    }
    return transaction->claim(*this, key);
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
