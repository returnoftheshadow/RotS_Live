#include "rots/persistence_dto/account_record.h"
#include "rots/persistence_dto/bank_vault_record.h"
#include "rots/persistence_dto/character_record.h"
#include "rots/persistence_dto/exploit_history.h"
#include "rots/persistence_dto/inventory_bundle_record.h"
#include "rots/persistence_dto/operational_records.h"
#include "rots/persistence_dto/world_document.h"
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
    for (const std::int64_t reference : { -40'000, -1 }) {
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
    auto copy = account;
    copy.characters.front().clear();
    EXPECT_EQ(account.characters.front(), "Mira");
    EXPECT_EQ(account.schema_version, 1u);

    InventoryBundleRecord inventory;
    auto& item = inventory.objects.emplace_back();
    item.prototype = ObjVnum { 120 };
    item.enchants.push_back({ 3, 1, -12 });
    BankVaultRecord vault;
    vault.coins = 700;
    vault.slots.push_back({ 4'294'967'299LL, inventory.objects });
    auto snapshot = vault;
    vault.slots.front().deposited = 0;
    vault.coins = 0;
    EXPECT_EQ(snapshot.coins, 700);
    EXPECT_EQ(snapshot.slots.front().deposited, 4'294'967'299LL);
    const auto& saved_objects = snapshot.slots.front().objects;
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
    document.records.push_back({ { 8, 12 }, { RoomVnum { 7 }, "Hall" } });
    auto edited = document;
    edited.records.front().record.name = "Garden";
    const auto span = edited.records.front().source;
    EXPECT_EQ(edited.source.substr(span.offset, span.length), "#7\nHall  ~\r\n");
    EXPECT_EQ(document.records.front().record.name, "Hall");
    EXPECT_EQ(document.source, edited.source);
}

TEST(PersistenceDto, PreservesWideOperationalReferencesAndTimestamps)
{
    MailMessage letter;
    letter.recipient = PersistentId { 4'294'967'297ULL };
    letter.sent_at = 4'294'967'298LL;
    CrimeRecord crime;
    crime.offender = letter.recipient;
    EXPECT_EQ(crime.offender.value(), 4'294'967'297ULL);
    EXPECT_EQ(letter.sent_at, 4'294'967'298LL);
}
} // namespace
