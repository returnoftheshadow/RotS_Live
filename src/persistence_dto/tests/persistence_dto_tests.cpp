#include "rots/persistence_dto/account_record.h"
#include "rots/persistence_dto/ban_record.h"
#include "rots/persistence_dto/bank_vault_record.h"
#include "rots/persistence_dto/board_record.h"
#include "rots/persistence_dto/character_record.h"
#include "rots/persistence_dto/exploit_history.h"
#include "rots/persistence_dto/inventory_bundle_record.h"
#include "rots/persistence_dto/mail_message.h"
#include "rots/persistence_dto/operational_records.h"
#include "rots/persistence_dto/pkill_record.h"
#include "rots/persistence_dto/world_document.h"
#include <array>
#include <gtest/gtest.h>
#include <type_traits>

namespace {
using namespace rots::persistence_dto;
using namespace rots::domain_ids;

TEST(PersistenceDto, KeepsFullIdentitiesSeparateFromAuthoredAndRuntimeNumbers)
{
    static_assert(!std::is_convertible_v<RoomRnum, RoomVnum>);
    static_assert(!std::is_convertible_v<RoomVnum, PersistentId>);
    constexpr PersistentId identity { 0x1'0000'0001ULL };
    CharacterRecord character;
    character.persistent_id = identity;
    character.load_room = RoomVnum { -1 };
    ExploitHistory history;
    history.entries.emplace_back().victim = identity;
    EXPECT_EQ(character.persistent_id.value(), 0x1'0000'0001ULL);
    const auto* saved = std::get_if<PersistentId>(&history.entries.front().victim);
    ASSERT_NE(saved, nullptr);
    EXPECT_EQ(*saved, character.persistent_id);
    EXPECT_EQ(character.load_room.value(), -1);
    EXPECT_EQ(character.schema_version, 1u);
    EXPECT_EQ(history.schema_version, 1u);
}

TEST(PersistenceDto, KeepsNegativeLegacyReferencesDistinctFromUnsignedIdentities)
{
    ExploitEntry event;
    const std::array<std::int64_t, 2> legacy_codes { -40'000, -1 };
    for (const std::int64_t reference : legacy_codes) {
        event.victim = reference;
        const auto* saved = std::get_if<std::int64_t>(&event.victim);
        ASSERT_NE(saved, nullptr);
        EXPECT_EQ(*saved, reference);
    }
}

TEST(PersistenceDto, OwnsRosterEquipmentAndVaultSnapshotsIndependently)
{
    AccountRecord account;
    account.characters.push_back("Mira");
    AccountRecord copy = account;
    copy.characters.front().clear();
    EXPECT_EQ(account.characters.front(), "Mira");
    EXPECT_EQ(account.schema_version, 1u);

    InventoryBundleRecord inventory;
    ObjectRecord& item = inventory.objects.emplace_back();
    item.prototype = ObjVnum { 120 };
    item.enchants.push_back({ 3, 1, -12 });
    BankVaultRecord vault;
    vault.coins = 700;
    vault.slots.push_back({ 4'294'967'299LL, inventory.objects });
    const BankVaultRecord snapshot = vault;
    vault.slots.front().deposited = 0;
    vault.coins = 0;
    EXPECT_EQ(snapshot.coins, 700);
    EXPECT_EQ(snapshot.slots.front().deposited, 4'294'967'299LL);
    const std::vector<ObjectRecord>& saved_objects = snapshot.slots.front().objects;
    inventory.objects.clear();
    EXPECT_EQ(inventory.schema_version, 2u);
    ASSERT_EQ(saved_objects.size(), 1u);
    EXPECT_EQ(saved_objects.front().prototype.value(), 120);
    ASSERT_EQ(saved_objects.front().enchants.size(), 1u);
    EXPECT_EQ(saved_objects.front().enchants.front().amount, -12);
}

TEST(PersistenceDto, RetainsRawWorldBytesAndOwnedRecordSpansAcrossCopies)
{
    RoomFileDocument document;
    document.source = "* note\r\n#7\nHall  ~\r\n$\n";
    RoomFileDocument::AnnotatedRecord& room = document.records.emplace_back();
    room.source = { 8, 12 };
    room.record.number = RoomVnum { 7 };
    room.record.name = "Hall";
    RoomFileDocument edited = document;
    edited.records.front().record.name = "Garden";
    const RoomFileDocument::SourceSpan span = edited.records.front().source;
    EXPECT_EQ(edited.source.substr(span.offset, span.length), "#7\nHall  ~\r\n");
    EXPECT_EQ(document.records.front().record.name, "Hall");
    EXPECT_EQ(document.source, edited.source);
}

TEST(PersistenceDto, KeepsPostNumbersAndAllocationHistoryAfterDeletingTheLatestPost)
{
    BoardRecord board;
    board.last_message = 19;
    BoardPost& post = board.entries.emplace_back();
    post.message_number = 7;
    post.posted_at = 4'294'967'298LL;
    const BoardRecord saved = board;
    board.entries.clear();
    EXPECT_EQ(board.last_message, 19);
    EXPECT_EQ(saved.schema_version, 1u);
    ASSERT_EQ(saved.entries.size(), 1u);
    EXPECT_EQ(saved.entries.front().message_number, 7);
    EXPECT_EQ(saved.entries.front().posted_at, 4'294'967'298LL);
}

TEST(PersistenceDto, RetainsMailNamesWithoutResolvableCharacters)
{
    MailMessage letter;
    letter.sender_name = "Former";
    letter.recipient_name = "mira";
    letter.body = "first\r\nsecond";
    const MailMessage saved = letter;
    letter.sender_name.clear();
    EXPECT_FALSE(saved.sender);
    EXPECT_FALSE(saved.recipient);
    EXPECT_EQ(saved.sender_name, "Former");
    EXPECT_EQ(saved.recipient_name, "mira");
    EXPECT_EQ(saved.body, "first\r\nsecond");
}

// The server works out when a kill expires from both levels, and rebuilds the rankings from both
// warpoint changes.
TEST(PersistenceDto, KeepsTheLevelsAndWarpointsThatRankingsAreRebuiltFrom)
{
    PkillRecord kill;
    kill.killer_level = 40;
    kill.victim_level = 30;
    kill.killer_points = 1250;
    kill.victim_points = -1250;
    const PkillRecord saved = kill;
    kill = { };
    EXPECT_EQ(saved.killer_level, 40);
    EXPECT_EQ(saved.victim_level, 30);
    EXPECT_EQ(saved.killer_points, 1250);
    EXPECT_EQ(saved.victim_points, -1250);
    EXPECT_EQ(kill.killer_points, 0);
    EXPECT_EQ(kill.victim_points, 0);
}

TEST(PersistenceDto, PreservesWideOperationalReferencesAndTimestamps)
{
    MailMessage letter;
    letter.recipient = PersistentId { 4'294'967'297ULL };
    letter.sent_at = 4'294'967'298LL;
    ASSERT_TRUE(letter.recipient);
    EXPECT_EQ(letter.recipient->value(), 4'294'967'297ULL);
    EXPECT_EQ(letter.sent_at, 4'294'967'298LL);
    PkillRecord kill;
    EXPECT_FALSE(kill.killer);
    EXPECT_FALSE(kill.victim);
    kill.killer = PersistentId { 4'294'967'299ULL };
    ASSERT_TRUE(kill.killer);
    EXPECT_EQ(kill.killer->value(), 4'294'967'299ULL);
}

TEST(PersistenceDto, OwnsBanRecordCollectionsIndependently)
{
    OperationalRecords<BanRecord> bans;
    BanRecord& entry = bans.entries.emplace_back();
    entry.site = "bad.example";
    entry.actor = "staff";
    entry.level = 3;
    entry.created_at = 4'294'967'299LL;
    const OperationalRecords<BanRecord> saved = bans;
    bans.entries.front().site.clear();
    EXPECT_EQ(saved.schema_version, 1u);
    ASSERT_EQ(saved.entries.size(), 1u);
    EXPECT_EQ(saved.entries.front().site, "bad.example");
    EXPECT_EQ(saved.entries.front().actor, "staff");
    EXPECT_EQ(saved.entries.front().level, 3);
    EXPECT_EQ(saved.entries.front().created_at, 4'294'967'299LL);
}
} // namespace
