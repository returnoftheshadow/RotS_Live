#include "rots/storage_fs/world_files.h"
#include "storage_fixture.h"

namespace {
using namespace rots::storage_fs;
using namespace rots::storage_ports;
using namespace rots::persistence_dto;
using testing_support::NEW_WITH_PARENTS;
using testing_support::WITH_PARENTS;
using WorldStorage = testing_support::ScratchTree;
using GuardResult = StoreResult<std::unique_ptr<TransactionGuard>>;

TEST_F(WorldStorage, KeepsIndexOrderAndPublishesOnlyTheCommittedEdit)
{
    AtomicFileStore storage(root, *this);
    WorldFiles files(storage, *this);
    ASSERT_TRUE(storage.replace("world/wld/index", "dock.wld\r\n11.wld\n$\n", NEW_WITH_PARENTS));
    ASSERT_TRUE(storage.replace("world/wld/index.min", "11.wld\n$\n", NEW_WITH_PARENTS));
    ASSERT_TRUE(storage.replace("world/wld/index.new", "dock.wld\n$\n", NEW_WITH_PARENTS));
    const std::string original = "#1101\nDock~\n~\n11 2 3 4\nS\n#99999\n$~\n";
    ASSERT_TRUE(storage.replace("world/wld/dock.wld", original, NEW_WITH_PARENTS));
    const StoreResult<std::vector<WorldDefinitionStore::DocumentKey>> keys = files.index(WorldFormat::ROOMS);
    ASSERT_TRUE(keys);
    ASSERT_EQ(2u, keys.value()->size());
    const WorldDefinitionStore::DocumentKey& key = keys.value()->front();
    EXPECT_EQ("dock.wld", key.entry);
    EXPECT_EQ("11.wld", keys.value()->back().entry);
    const WorldFiles mini_files(storage, *this, WorldFiles::Index::MINI);
    const StoreResult<std::vector<WorldDefinitionStore::DocumentKey>> mini = mini_files.index(WorldFormat::ROOMS);
    const WorldFiles new_files(storage, *this, WorldFiles::Index::NEW);
    const StoreResult<std::vector<WorldDefinitionStore::DocumentKey>> newer = new_files.index(WorldFormat::ROOMS);
    ASSERT_TRUE(mini);
    ASSERT_TRUE(newer);
    ASSERT_EQ(1u, mini.value()->size());
    ASSERT_EQ(1u, newer.value()->size());
    EXPECT_EQ("11.wld", mini.value()->front().entry);
    EXPECT_EQ("dock.wld", newer.value()->front().entry);
    const StoreResult<WorldDocument> loaded = files.load(key);
    ASSERT_TRUE(loaded);
    WorldDocument edited = *loaded.value();
    std::get<RoomFileDocument>(edited).records.front().record.name = "Port";
    const GuardResult batch = storage.begin_write();
    ASSERT_TRUE(batch);
    ASSERT_TRUE(files.save(**batch.value(), key, edited));
    EXPECT_EQ(original, bytes("world/wld/dock.wld"));
    ASSERT_TRUE((*batch.value())->commit());
    EXPECT_EQ("#1101\nPort~\n~\n11 2 3 4\nS\n#99999\n$~\n", bytes("world/wld/dock.wld"));
    const StoreResult<WorldDocument> current = files.load(key);
    ASSERT_TRUE(current);
    // The codec refuses a room name that starts with '$', the world format's end marker.
    WorldDocument unencodable = *current.value();
    std::get<RoomFileDocument>(unencodable).records.front().record.name = "$ignored";
    const GuardResult invalid = storage.begin_write();
    ASSERT_TRUE(invalid);
    ASSERT_TRUE(storage.stage(**invalid.value(), "other", "changes"));
    EXPECT_FALSE(files.save(**invalid.value(), key, unencodable));
    EXPECT_FALSE((*invalid.value())->commit());
    EXPECT_FALSE(present("other"));
    EXPECT_EQ("#1101\nPort~\n~\n11 2 3 4\nS\n#99999\n$~\n", bytes("world/wld/dock.wld"));
    const GuardResult stale = storage.begin_write();
    ASSERT_TRUE(stale);
    const StoreStatus conflict = files.save(**stale.value(), key, edited);
    ASSERT_FALSE(conflict);
    EXPECT_EQ(StoreError::CONFLICT, *conflict.error());
    EXPECT_FALSE((*stale.value())->commit());
}

TEST_F(WorldStorage, StopsAtTheFirstDollarTokenAndKeepsTheIndexUntouched)
{
    AtomicFileStore storage(root, *this);
    const WorldFiles files(storage, *this);
    for (const char* tail : { "$\n../up.obj other.obj", "$ignored 11.obj" }) {
        SCOPED_TRACE(tail);
        const std::string index = std::string("11.obj\r\n") + tail;
        ASSERT_TRUE(storage.replace("world/obj/index", index, WITH_PARENTS));
        const StoreResult<std::vector<WorldDefinitionStore::DocumentKey>> keys = files.index(WorldFormat::OBJECTS);
        ASSERT_TRUE(keys);
        ASSERT_EQ(1u, keys.value()->size());
        EXPECT_EQ("11.obj", keys.value()->front().entry);
        EXPECT_EQ(index, bytes("world/obj/index"));
    }
}

TEST_F(WorldStorage, LocatesReadFailuresWithoutQuotingInputOrAbsolutePaths)
{
    AtomicFileStore storage(root, *this);
    const WorldFiles files(storage, *this);
    ASSERT_TRUE(storage.replace("world/obj/index", "11.obj\r\n../private.obj\n$\n", WITH_PARENTS));
    EXPECT_FALSE(files.index(WorldFormat::OBJECTS));
    EXPECT_EQ("world/obj/index at byte 8: invalid index entry", diagnostic);
    diagnostic.clear();
    const StoreResult<WorldDocument> missing = files.load({ WorldFormat::OBJECTS, "11.obj" });
    ASSERT_FALSE(missing);
    EXPECT_EQ(StoreError::NOT_FOUND, *missing.error());
    EXPECT_EQ("world/obj/11.obj: file not found", diagnostic);
    diagnostic.clear();
    ASSERT_TRUE(storage.replace(
        "world/wld/harbor.wld", "#1\nDock~\n~\n1 2 3\nS\n#private\n", WITH_PARENTS));
    const StoreResult<WorldDocument> broken = files.load({ WorldFormat::ROOMS, "harbor.wld" });
    ASSERT_FALSE(broken);
    EXPECT_EQ(StoreError::CORRUPT_DATA, *broken.error());
    EXPECT_EQ("world/wld/harbor.wld at byte 20: expected integer", diagnostic);
}

TEST_F(WorldStorage, RejectsInvalidIndexesPathsAndMismatchedFormatWithoutPublishingABatch)
{
    AtomicFileStore storage(root, *this);
    WorldFiles files(storage, *this);
    constexpr const char* INVALID[] = { "../up.obj\n$", "item.mob\n$", "same.obj SAME.obj $",
        "item.obj", "$\nextra.obj", "$" };
    for (const char* text : INVALID) {
        SCOPED_TRACE(text);
        ASSERT_TRUE(storage.replace("world/obj/index", text, WITH_PARENTS));
        EXPECT_FALSE(files.index(WorldFormat::OBJECTS));
    }
    EXPECT_FALSE(files.load({ WorldFormat::ROOMS, "../dock.wld" }));
    EXPECT_FALSE(files.load({ WorldFormat::OBJECTS, "bad\\file.obj" }));
    ASSERT_TRUE(storage.replace("world/obj/11.obj", "#1\n", { }));
    const StoreResult<WorldDocument> bad = files.load({ WorldFormat::OBJECTS, "11.obj" });
    ASSERT_FALSE(bad);
    EXPECT_EQ(StoreError::CORRUPT_DATA, *bad.error());
    const GuardResult batch = storage.begin_write();
    ASSERT_TRUE(batch);
    ASSERT_TRUE(storage.stage(**batch.value(), "other", "changes"));
    EXPECT_FALSE(files.save(
        **batch.value(), { WorldFormat::OBJECTS, "11.obj" }, RoomFileDocument { }));
    EXPECT_FALSE((*batch.value())->commit());
    EXPECT_FALSE(present("other"));
    EXPECT_EQ("#1\n", bytes("world/obj/11.obj"));
}
} // namespace
