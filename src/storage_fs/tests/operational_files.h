#ifndef ROTS_STORAGE_FS_TESTS_OPERATIONAL_FILES_H
#define ROTS_STORAGE_FS_TESTS_OPERATIONAL_FILES_H

#include "storage_fixture.h"
#include <functional>

namespace rots::storage_fs::testing_support {

// Exercise the public port for a collection stored at one fixed key. The empty document is
// valid for both histories, so these checks are independent of their entry encoders.
template <class Adapter, class Port, class Records>
void check_collection(const disk::path& root, diagnostic_log::DiagnosticLogger& logger,
    const disk::path& key, storage_ports::StoreResult<Records> (Port::*load)() const,
    storage_ports::StoreStatus (Port::*save)(storage_ports::TransactionGuard&, const Records&))
{
    using storage_ports::StoreError;
    constexpr std::string_view EMPTY = R"({"schema_version":1,"entries":[]})";
    AtomicFileStore files(root, logger);
    Adapter adapter(files, EMPTY.size(), NEW_WITH_PARENTS);
    Port& port = adapter;
    const Records records;

    const auto missing = std::invoke(load, port);
    ASSERT_FALSE(missing);
    EXPECT_EQ(*missing.error(), StoreError::NOT_FOUND);

    {
        const auto abandoned = files.begin_write();
        ASSERT_TRUE(abandoned);
        ASSERT_TRUE(std::invoke(save, port, **abandoned.value(), records));
        const auto pending = std::invoke(load, port);
        ASSERT_FALSE(pending);
        EXPECT_EQ(*pending.error(), StoreError::NOT_FOUND);
    }
    EXPECT_FALSE(std::invoke(load, port));

    AtomicFileStore other(root, logger);
    const auto foreign = other.begin_write();
    ASSERT_TRUE(foreign);
    const auto mismatch = std::invoke(save, port, **foreign.value(), records);
    ASSERT_FALSE(mismatch);
    EXPECT_EQ(*mismatch.error(), StoreError::INVALID_ARGUMENT);
    const auto cancelled = (*foreign.value())->commit();
    ASSERT_FALSE(cancelled);
    EXPECT_EQ(*cancelled.error(), StoreError::ABORTED);

    const auto duplicate = files.begin_write();
    ASSERT_TRUE(duplicate);
    auto& conflicting = **duplicate.value();
    ASSERT_TRUE(std::invoke(save, port, conflicting, records));
    const auto repeated = std::invoke(save, port, conflicting, records);
    ASSERT_FALSE(repeated);
    EXPECT_EQ(*repeated.error(), StoreError::CONFLICT);
    const auto aborted = conflicting.commit();
    ASSERT_FALSE(aborted);
    EXPECT_EQ(*aborted.error(), StoreError::ABORTED);

    const auto started = files.begin_write();
    ASSERT_TRUE(started);
    auto& batch = **started.value();
    ASSERT_TRUE(std::invoke(save, port, batch, records));
    ASSERT_TRUE(batch.commit());
    const auto closed = std::invoke(save, port, batch, records);
    ASSERT_FALSE(closed);
    EXPECT_EQ(*closed.error(), StoreError::TRANSACTION_CLOSED);
    const auto second_commit = batch.commit();
    ASSERT_FALSE(second_commit);
    EXPECT_EQ(*second_commit.error(), StoreError::TRANSACTION_CLOSED);
    const auto stored = files.read(key);
    ASSERT_TRUE(stored);
    EXPECT_EQ(*stored.value(), EMPTY);
    const auto empty = std::invoke(load, port);
    ASSERT_TRUE(empty);
    EXPECT_TRUE(empty.value()->entries.empty());
    if constexpr (disk::path::preferred_separator == '/') {
        std::error_code error;
        const auto mode = disk::status(root / key, error).permissions();
        ASSERT_FALSE(error);
        EXPECT_EQ(mode & (disk::perms::group_all | disk::perms::others_all), disk::perms::none);
    }

    Adapter limited(files, EMPTY.size() - 1, { });
    const auto oversized = std::invoke(load, limited);
    ASSERT_FALSE(oversized);
    EXPECT_EQ(*oversized.error(), StoreError::CORRUPT_DATA);
    const auto too_small = files.begin_write();
    ASSERT_TRUE(too_small);
    const auto rejected = std::invoke(save, limited, **too_small.value(), records);
    ASSERT_FALSE(rejected);
    EXPECT_EQ(*rejected.error(), StoreError::INVALID_ARGUMENT);
    const auto refused = (*too_small.value())->commit();
    ASSERT_FALSE(refused);
    EXPECT_EQ(*refused.error(), StoreError::ABORTED);

    std::ofstream(root / key, std::ios::binary) << "{}";
    const auto corrupt = std::invoke(load, port);
    ASSERT_FALSE(corrupt);
    EXPECT_EQ(*corrupt.error(), StoreError::CORRUPT_DATA);
    const auto collision = files.begin_write();
    ASSERT_TRUE(collision);
    ASSERT_TRUE(std::invoke(save, port, **collision.value(), records));
    const auto attempted = (*collision.value())->commit();
    ASSERT_FALSE(attempted);
    EXPECT_EQ(*attempted.error(), StoreError::ALREADY_EXISTS);
    const auto unchanged = files.read(key);
    ASSERT_TRUE(unchanged);
    EXPECT_EQ(*unchanged.value(), "{}");
}

} // namespace rots::storage_fs::testing_support

#endif
