#include "rots/storage_fs/world_files.h"
#include "storage_fixture.h"

namespace {
using namespace rots::storage_fs;
using namespace rots::storage_ports;
using namespace rots::persistence_dto;
using WorldStorage = testing_support::ScratchTree;

TEST_F(WorldStorage, KeepsIndexOrderAndPublishesOnlyTheCommittedEdit)
{
    AtomicFileStore storage(root, *this);
    WorldFiles files(storage, *this);
    const WriteOptions create { FileAccess::Private, true, true };
    ASSERT_TRUE(storage.replace("world/wld/index", "dock.wld\r\n11.wld\n$\n", create));
    ASSERT_TRUE(storage.replace("world/wld/index.min", "11.wld\n$\n", create));
    ASSERT_TRUE(storage.replace("world/wld/index.new", "dock.wld\n$\n", create));
    const std::string original = "#1101\nDock~\n~\n11 2 3 4\nS\n#99999\n$~\n";
    ASSERT_TRUE(storage.replace("world/wld/dock.wld", original, create));
    const auto keys = files.index(WorldFormat::Rooms);
    ASSERT_TRUE(keys);
    ASSERT_EQ(2u, keys.value()->size());
    const auto& key = keys.value()->front();
    EXPECT_EQ("dock.wld", key.entry);
    EXPECT_EQ("11.wld", keys.value()->back().entry);
    const auto mini = WorldFiles(storage, *this, WorldFiles::Index::Mini).index(WorldFormat::Rooms);
    const auto newer = WorldFiles(storage, *this, WorldFiles::Index::New).index(WorldFormat::Rooms);
    ASSERT_TRUE(mini);
    ASSERT_TRUE(newer);
    ASSERT_EQ(1u, mini.value()->size());
    ASSERT_EQ(1u, newer.value()->size());
    EXPECT_EQ("11.wld", mini.value()->front().entry);
    EXPECT_EQ("dock.wld", newer.value()->front().entry);
    const auto loaded = files.load(key);
    ASSERT_TRUE(loaded);
    auto edited = *loaded.value();
    std::get<RoomFileDocument>(edited).records.front().record.name = "Port";
    const auto batch = storage.begin_write();
    ASSERT_TRUE(batch);
    ASSERT_TRUE(files.save(**batch.value(), key, edited));
    EXPECT_EQ(original, bytes("world/wld/dock.wld"));
    ASSERT_TRUE((*batch.value())->commit());
    EXPECT_EQ("#1101\nPort~\n~\n11 2 3 4\nS\n#99999\n$~\n", bytes("world/wld/dock.wld"));
    const auto current = files.load(key);
    ASSERT_TRUE(current);
    auto truncated = *current.value();
    std::get<RoomFileDocument>(truncated).records.front().record.name = "$ignored";
    const auto invalid = storage.begin_write();
    ASSERT_TRUE(invalid);
    ASSERT_TRUE(storage.stage(**invalid.value(), "other", "changes"));
    EXPECT_FALSE(files.save(**invalid.value(), key, truncated));
    EXPECT_FALSE((*invalid.value())->commit());
    EXPECT_FALSE(present("other"));
    EXPECT_EQ("#1101\nPort~\n~\n11 2 3 4\nS\n#99999\n$~\n", bytes("world/wld/dock.wld"));
    const auto stale = storage.begin_write();
    ASSERT_TRUE(stale);
    const auto conflict = files.save(**stale.value(), key, edited);
    ASSERT_FALSE(conflict);
    EXPECT_EQ(StoreError::Conflict, *conflict.error());
    EXPECT_FALSE((*stale.value())->commit());
}

TEST_F(WorldStorage, StopsAtTheFirstDollarTokenAndKeepsTheIndexUntouched)
{
    AtomicFileStore storage(root, *this);
    WorldFiles files(storage, *this);
    for (const auto* tail : { "$\n../up.obj other.obj", "$ignored 11.obj" }) {
        const auto index = std::string("11.obj\r\n") + tail;
        ASSERT_TRUE(storage.replace("world/obj/index", index, { FileAccess::Private, true, false }));
        const auto keys = files.index(WorldFormat::Objects);
        ASSERT_TRUE(keys);
        ASSERT_EQ(1u, keys.value()->size());
        EXPECT_EQ("11.obj", keys.value()->front().entry);
        EXPECT_EQ(index, bytes("world/obj/index"));
    }
}

TEST_F(WorldStorage, LocatesReadFailuresWithoutQuotingInputOrAbsolutePaths)
{
    AtomicFileStore storage(root, *this);
    WorldFiles files(storage, *this);
    ASSERT_TRUE(storage.replace("world/obj/index", "11.obj\r\n../private.obj\n$\n", { FileAccess::Private, true, false }));
    EXPECT_FALSE(files.index(WorldFormat::Objects));
    EXPECT_EQ("world/obj/index at byte 8: invalid index entry", diagnostic);
    diagnostic.clear();
    const auto missing = files.load({ WorldFormat::Objects, "11.obj" });
    ASSERT_FALSE(missing);
    EXPECT_EQ(StoreError::NotFound, *missing.error());
    EXPECT_EQ("world/obj/11.obj: file not found", diagnostic);
    diagnostic.clear();
    ASSERT_TRUE(storage.replace("world/wld/harbor.wld", "#1\nDock~\n~\n1 2 3\nS\n#private\n", { FileAccess::Private, true, false }));
    const auto broken = files.load({ WorldFormat::Rooms, "harbor.wld" });
    ASSERT_FALSE(broken);
    EXPECT_EQ(StoreError::CorruptData, *broken.error());
    EXPECT_EQ("world/wld/harbor.wld at byte 20: expected integer", diagnostic);
}

TEST_F(WorldStorage, RejectsInvalidIndexesPathsAndWrongFamilyWithoutPublishingABatch)
{
    AtomicFileStore storage(root, *this);
    WorldFiles files(storage, *this);
    const char* invalid[] = { "../up.obj\n$", "item.mob\n$", "same.obj SAME.obj $", "item.obj", "$\nextra.obj", "$" };
    for (const auto* text : invalid) {
        ASSERT_TRUE(storage.replace("world/obj/index", text, { FileAccess::Private, true, false }));
        EXPECT_FALSE(files.index(WorldFormat::Objects));
    }
    EXPECT_FALSE(files.load({ WorldFormat::Rooms, "../dock.wld" }));
    EXPECT_FALSE(files.load({ WorldFormat::Objects, "bad\\file.obj" }));
    ASSERT_TRUE(storage.replace("world/obj/11.obj", "#1\n", { }));
    const auto bad = files.load({ WorldFormat::Objects, "11.obj" });
    ASSERT_FALSE(bad);
    EXPECT_EQ(StoreError::CorruptData, *bad.error());
    const auto batch = storage.begin_write();
    ASSERT_TRUE(batch);
    ASSERT_TRUE(storage.stage(**batch.value(), "other", "changes"));
    EXPECT_FALSE(files.save(**batch.value(), { WorldFormat::Objects, "11.obj" }, RoomFileDocument { }));
    EXPECT_FALSE((*batch.value())->commit());
    EXPECT_FALSE(present("other"));
    EXPECT_EQ("#1\n", bytes("world/obj/11.obj"));
}
} // namespace
