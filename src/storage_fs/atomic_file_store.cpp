#include "rots/storage_fs/atomic_file_store.h"
#include "publication.h"
#include "storage_paths.h"
#include <algorithm>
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

    // One target's paths and progress through prepare, publish, rollback and cleanup.
    // Once reserved is set, this batch owns the scratch directory and its two files.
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

    // Write the prepared replacement file and set its mode from access.
    StoreStatus write_bytes(const PreparedFile& file, std::string_view bytes, FileAccess access)
    {
        constexpr auto stream_limit = std::numeric_limits<std::streamsize>::max();
        if (bytes.size() > static_cast<std::uintmax_t>(stream_limit)) {
            return report_failure<StoreStatus>(
                file.operation, "size", StoreError::INVALID_ARGUMENT);
        }
        errno = 0;
        std::ofstream output(file.replacement, std::ios::binary | std::ios::trunc);
        output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        output.close();
        if (!output) {
            return report_failure<StoreStatus>(file.operation, "write", StoreError::IO_FAILURE,
                { errno, std::generic_category() });
        }
        using Mode = disk::perms;
        auto permissions = Mode::owner_read | Mode::owner_write;
        std::error_code error;
        if (access == FileAccess::GROUP_READ_WRITE) {
            permissions |= Mode::group_read | Mode::group_write;
        } else if (access == FileAccess::PRESERVE && file.existed) {
            const auto previous = disk::symlink_status(file.target, error).permissions();
            if (error || previous == Mode::unknown) {
                return report_failure<StoreStatus>(
                    file.operation, "read_permissions", StoreError::IO_FAILURE, error);
            }
            // Never copy set-id or sticky bits onto newly written data.
            permissions = previous & Mode::all;
        }
        disk::permissions(file.replacement, permissions, error);
        if (error) {
            return report_failure<StoreStatus>(
                file.operation, "permissions", StoreError::IO_FAILURE, error);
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
            auto reason = StoreError::IO_FAILURE;
            if (conflict) {
                reason = StoreError::CONFLICT;
            }
            return report_failure<StoreStatus>(operation, "reserve", reason, error);
        }
        in_out_file.reserved = true;
        error = restrict_directory(in_out_file.scratch);
        if (error) {
            return report_failure<StoreStatus>(
                operation, "reserve_permissions", StoreError::IO_FAILURE, error);
        }

        if (in_out_file.erase) {
            return StoreStatus::success({ });
        }

        if (in_out_file.existed) {
            // Keep the old destination readable until the replacement rename.
            const bool copied = disk::copy_file(
                in_out_file.target, in_out_file.backup, disk::copy_options::none, error);
            if (!copied) {
                return report_failure<StoreStatus>(
                    operation, "backup", StoreError::IO_FAILURE, error);
            }
        }
        return write_bytes(in_out_file, *change.bytes, change.options.access);
    }

    // Remove every reservation this batch owns, except retained ones, continuing past errors.
    // Returns false if any entry remains.
    bool cleanup(const std::vector<PreparedFile>& files, const FileOperations& operations)
    {
        bool clean = true;
        for (const auto& file : files) {
            if (!file.reserved || file.retained) {
                continue;
            }

            for (const auto* entry : { &file.replacement, &file.backup, &file.scratch }) {
                if (const auto error = operations.remove(*entry)) {
                    file.operation.failure("cleanup", StoreError::CLEANUP_FAILED, error);
                    clean = false;
                }
            }
        }
        return clean;
    }

    // Undoes an unpublished batch's reservations and new parents when it leaves scope.
    struct PreparationGuard {
        std::vector<PreparedFile> files; // Reservations owned by this commit.
        std::vector<CreatedParent> created; // Parents in creation order.
        const FileOperations& operations; // Single-entry filesystem mutations.
        bool active = true; // The destructor still has to undo the preparation.

        // Undo now, newest parent first. Parents are removed only if empty, so foreign contents
        // survive. Returns false if anything could not be removed.
        bool discard()
        {
            active = false;
            bool clean = cleanup(files, operations);
            for (auto parent = created.rbegin(); parent != created.rend(); ++parent) {
                if (const auto error = operations.remove(parent->path)) {
                    parent->operation.failure("remove_parent", StoreError::CLEANUP_FAILED, error);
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

    // Discard the batch's reservations and new parents. Returns reason, or CLEANUP_FAILED if
    // anything could not be removed.
    StoreStatus abandon(PreparationGuard& in_out_guard, StoreError reason)
    {
        const bool clean = in_out_guard.discard();
        if (!clean) {
            return StoreStatus::failure(StoreError::CLEANUP_FAILED);
        }
        return StoreStatus::failure(reason);
    }

    // Undo the first published_count publications, newest first, then discard the batch.
    // Always returns a failure: RECOVERY_REQUIRED if any restore failed.
    StoreStatus rollback(PreparationGuard& in_out_guard, std::size_t published_count)
    {
        const auto& operations = in_out_guard.operations;
        bool restored = true;
        while (published_count > 0) {
            --published_count;
            auto& file = in_out_guard.files[published_count];
            std::error_code error;
            if (file.existed) {
                error = operations.rename(file.backup, file.target);
            } else {
                error = operations.remove(file.target);
            }

            if (error) {
                file.operation.failure("rollback", StoreError::RECOVERY_REQUIRED, error);
                restored = false;
                file.retained = true;
            }
        }

        const auto discarded = abandon(in_out_guard, StoreError::IO_FAILURE);
        if (!restored) {
            return StoreStatus::failure(StoreError::RECOVERY_REQUIRED);
        }
        return discarded;
    }

    // One batch of staged writes, erases and reservations. Nothing reaches the disk before
    // commit.
    class FileTransaction final : public TransactionGuard {
    public:
        // The coordinator, its root and its sink must outlive this guard.
        FileTransaction(const AtomicFileStore& store, const disk::path& directory,
            diagnostic_log::DiagnosticLogger& logger, FileIssueSink* sink)
            : owner(store)
            , root(directory)
            , diagnostics(logger)
            , issues(sink)
        {
        }

        // Return key's staged bytes, NOT_FOUND for a staged erase, or the committed bytes when
        // no payload is staged.
        ReadResult read(const AtomicFileStore& store, const disk::path& key,
            const Operation& operation) const
        {
            if (&owner != &store) {
                return report_failure<ReadResult>(operation, "read", StoreError::INVALID_ARGUMENT);
            }

            if (closed) {
                return report_failure<ReadResult>(operation, "read", StoreError::TRANSACTION_CLOSED);
            }

            if (aborted) {
                return report_failure<ReadResult>(operation, "read", StoreError::ABORTED);
            }

            for (const auto& change : changes) {
                if (change.key == key) {
                    if (!change.bytes) {
                        return report_failure<ReadResult>(operation, "read", StoreError::NOT_FOUND);
                    }
                    return ReadResult::success(*change.bytes);
                }
            }
            return owner.read(key);
        }

        // Reserve key for this batch. A foreign store, an invalid key or a conflicting key
        // aborts it.
        StoreStatus claim(const AtomicFileStore& store, const disk::path& key)
        {
            const Operation operation { &diagnostics, issues, FileScope::BATCH, changes.size() + 1 };
            if (closed) {
                return report_failure<StoreStatus>(
                    operation, "stage", StoreError::TRANSACTION_CLOSED);
            }

            if (aborted) {
                return report_failure<StoreStatus>(operation, "stage", StoreError::ABORTED);
            }

            if (&owner != &store || !valid_key(key)) {
                abort();
                return report_failure<StoreStatus>(
                    operation, "stage", StoreError::INVALID_ARGUMENT);
            }

            if (!claim_target(key)) {
                abort();
                return report_failure<StoreStatus>(operation, "stage", StoreError::CONFLICT);
            }
            return StoreStatus::success({ });
        }

        // Claim key and stage its new bytes, or its removal when bytes is nullopt.
        StoreStatus add(const AtomicFileStore& store, const disk::path& key,
            std::optional<std::string> bytes, WriteOptions options)
        {
            const auto reserved = claim(store, key);
            if (!reserved) {
                return reserved;
            }
            changes.push_back({ key, std::move(bytes), options });
            return StoreStatus::success({ });
        }

        void abort() noexcept override
        {
            aborted = true;
            validated_characters.clear();
        }

        void mark_validated_character(const AtomicFileStore& store, const disk::path& key)
        {
            if (&owner != &store || closed || aborted) {
                return;
            }
            if (std::find(validated_characters.begin(), validated_characters.end(), key)
                == validated_characters.end()) {
                validated_characters.push_back(key);
            }
        }

        [[nodiscard]] bool has_validated_character(
            const AtomicFileStore& store, const disk::path& key) const
        {
            if (&owner != &store || closed || aborted) {
                return false;
            }
            return std::find(validated_characters.begin(), validated_characters.end(), key)
                != validated_characters.end();
        }

        StoreStatus commit() override
        {
            const Operation operation { &diagnostics, issues, FileScope::BATCH, 0 };
            if (closed) {
                return report_failure<StoreStatus>(
                    operation, "commit", StoreError::TRANSACTION_CLOSED);
            }
            closed = true;
            validated_characters.clear();
            if (aborted) {
                return report_failure<StoreStatus>(operation, "commit", StoreError::ABORTED);
            }
            const auto result = detail::commit_files(root, changes, { }, &diagnostics, issues);
            if (!result) {
                switch (*result.error()) {
                case StoreError::RECOVERY_REQUIRED: {
                    diagnostics.log(Severity::ERROR,
                        "commit rollback incomplete, retain recovery directories");
                    break;
                }
                case StoreError::COMMITTED_CLEANUP_FAILED: {
                    diagnostics.log(
                        Severity::WARNING, "commit published all files, cleanup incomplete");
                    break;
                }
                default: {
                    diagnostics.log(
                        Severity::ERROR, "commit failed, no replacements remain published");
                    break;
                }
                }
            }
            return result;
        }

    private:
        // Record key as a target. Returns false if it equals, contains or lies inside an earlier
        // one. ASCII case is ignored, so every host gives the same answer.
        bool claim_target(const disk::path& key)
        {
            std::string folded;
            for (const auto& component : key) {
                const auto& native = component.native();
                for (const auto unit : native) {
                    auto lower = static_cast<char>(unit);
                    if (lower >= 'A' && lower <= 'Z') {
                        lower = static_cast<char>(lower + ('a' - 'A'));
                    }
                    folded.push_back(lower);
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
        FileIssueSink* issues; // Same optional observer as the owning coordinator.
        std::set<std::string> targets; // Folded keys, each component ending in '/'.
        std::vector<detail::Replacement> changes; // Ordered payloads owned by this guard.
        // Normalized asset() character paths validated and staged in this batch (typically 1-2).
        std::vector<disk::path> validated_characters;
        bool aborted = false; // A staging error forbids partial commit.
        bool closed = false; // A commit attempt consumes the batch.
    };

    // Stage one change. A guard from another backend is aborted and rejected.
    StoreStatus stage_change(const AtomicFileStore& store,
        const Operation& operation, TransactionGuard& batch,
        const disk::path& key, std::optional<std::string> bytes, WriteOptions options)
    {
        auto* transaction = dynamic_cast<FileTransaction*>(&batch);
        if (!transaction) {
            batch.abort();
            return report_failure<StoreStatus>(operation, "stage", StoreError::INVALID_ARGUMENT);
        }
        return transaction->add(store, key, std::move(bytes), options);
    }
} // namespace

std::error_code detail::FileOperations::rename(
    const disk::path& from, const disk::path& destination) const noexcept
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

// Prepare the entire batch before changing the first destination.
StoreStatus detail::commit_files(const disk::path& root, const std::vector<Replacement>& changes,
    const FileOperations& operations, diagnostic_log::DiagnosticLogger* logger, FileIssueSink* issues)
{
    const auto checked = check_root(root, { logger, issues, FileScope::ROOT, 0 });
    if (!checked) {
        return checked;
    }
    PreparationGuard guard { { }, { }, operations };
    guard.files.reserve(changes.size());
    for (const auto& change : changes) {
        const Operation operation { logger, issues, FileScope::BATCH, guard.files.size() + 1 };
        std::vector<CreatedParent>* created_parents = nullptr;
        if (change.options.create_parents) {
            created_parents = &guard.created;
        }
        const auto existing = inspect(root, change.key, operation, created_parents);
        if (!existing) {
            return abandon(guard, *existing.error());
        }
        const bool exists = *existing.value();
        if ((!change.bytes && !exists) || (change.options.create_only && exists)) {
            auto cause = StoreError::NOT_FOUND;
            if (exists) {
                cause = StoreError::ALREADY_EXISTS;
            }
            const auto reason = operation.failure("target", cause);
            return abandon(guard, reason);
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
            return abandon(guard, *prepared.error());
        }
    }

    // rollback() owns recovery from here. Allocate nothing between publication and rollback.
    guard.active = false;
    std::size_t published_count = 0;
    for (const auto& file : guard.files) {
        std::error_code error;
        const char* action = "publish";
        if (file.erase) {
            action = "erase";
            error = operations.rename(file.target, file.backup);
        } else {
            error = operations.rename(file.replacement, file.target);
        }

        if (error) {
            file.operation.failure(action, StoreError::IO_FAILURE, error);
            return rollback(guard, published_count);
        }
        ++published_count;
    }

    if (!cleanup(guard.files, operations)) {
        return StoreStatus::failure(StoreError::COMMITTED_CLEANUP_FAILED);
    }
    return StoreStatus::success({ });
}

void detail::mark_validated_character(
    const AtomicFileStore& store, TransactionGuard& batch, const disk::path& character_key)
{
    auto* transaction = dynamic_cast<FileTransaction*>(&batch);
    if (transaction != nullptr) {
        transaction->mark_validated_character(store, character_key);
    }
}

bool detail::has_validated_character(
    const AtomicFileStore& store, const TransactionGuard& batch, const disk::path& character_key)
{
    const auto* transaction = dynamic_cast<const FileTransaction*>(&batch);
    return transaction != nullptr && transaction->has_validated_character(store, character_key);
}

AtomicFileStore::AtomicFileStore(
    disk::path lib_root, diagnostic_log::DiagnosticLogger& logger, FileIssueSink* sink)
    : root(std::move(lib_root))
    , diagnostics(logger)
    , issues(sink)
{
}

ReadResult AtomicFileStore::read(const disk::path& key) const
{
    constexpr auto UNBOUNDED = std::numeric_limits<std::size_t>::max();
    return read_bounded(key, UNBOUNDED);
}

ReadResult AtomicFileStore::read_bounded(const disk::path& key, std::size_t max_bytes) const
{
    const auto checked = check_root(root, { &diagnostics, issues, FileScope::ROOT, 0 });
    if (!checked) {
        return ReadResult::failure(*checked.error());
    }
    const Operation operation { &diagnostics, issues, FileScope::SINGLE, 1, true };
    const auto existing = inspect(root, key, operation);
    if (!existing) {
        return ReadResult::failure(*existing.error());
    }

    const auto path = root / key;
    if (max_bytes != std::numeric_limits<std::size_t>::max()) {
        std::error_code error;
        const auto size = disk::file_size(path, error);
        if (error) {
            return report_failure<ReadResult>(operation, "read_size", StoreError::IO_FAILURE, error);
        }

        if (size > max_bytes) {
            return report_failure<ReadResult>(operation, "read_limit", StoreError::CORRUPT_DATA);
        }
    }

    errno = 0;
    std::ifstream input(path, std::ios::binary);
    std::array<char, 8192> buffer;
    std::string bytes;
    do {
        input.read(buffer.data(), buffer.size());
        if (input.bad() || (input.fail() && !input.eof())) {
            return report_failure<ReadResult>(operation, "read", StoreError::IO_FAILURE,
                { errno, std::generic_category() });
        }
        const auto count = static_cast<std::size_t>(input.gcount());
        if (count > max_bytes - bytes.size()) {
            return report_failure<ReadResult>(operation, "read_limit", StoreError::CORRUPT_DATA);
        }
        bytes.append(buffer.data(), count);
    } while (!input.eof());
    return ReadResult::success(std::move(bytes));
}

ReadResult AtomicFileStore::read_for_update(
    const TransactionGuard& batch, const disk::path& key) const
{
    const auto* transaction = dynamic_cast<const FileTransaction*>(&batch);
    const Operation operation { &diagnostics, issues, FileScope::SINGLE, 1, true };
    if (!transaction) {
        return report_failure<ReadResult>(operation, "read", StoreError::INVALID_ARGUMENT);
    }
    return transaction->read(*this, key, operation);
}

StoreStatus AtomicFileStore::replace(
    const disk::path& key, std::string bytes, WriteOptions options)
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

StoreStatus AtomicFileStore::stage(
    TransactionGuard& batch, const disk::path& key, std::string bytes, WriteOptions options)
{
    return stage_change(*this, { &diagnostics, issues, FileScope::BATCH, 0 }, batch, key,
        std::move(bytes), options);
}

StoreStatus AtomicFileStore::stage_erase(TransactionGuard& batch, const disk::path& key)
{
    return stage_change(*this, { &diagnostics, issues, FileScope::BATCH, 0 }, batch, key,
        std::nullopt, { });
}

StoreStatus AtomicFileStore::reserve_absent(TransactionGuard& batch, const disk::path& key)
{
    auto* transaction = dynamic_cast<FileTransaction*>(&batch);
    if (!transaction) {
        batch.abort();
        const Operation operation { &diagnostics, issues, FileScope::BATCH, 0 };
        return report_failure<StoreStatus>(operation, "stage", StoreError::INVALID_ARGUMENT);
    }
    return transaction->claim(*this, key);
}

GuardResult AtomicFileStore::begin_write()
{
    const auto checked = check_root(root, { &diagnostics, issues, FileScope::ROOT, 0 });
    if (!checked) {
        return GuardResult::failure(*checked.error());
    }
    auto guard = std::make_unique<FileTransaction>(*this, root, diagnostics, issues);
    return GuardResult::success(std::move(guard));
}
} // namespace rots::storage_fs
