#include "../character_names.h"
#include "../direct_json.h"
#include "../schema.h"
#include "rots/persistence_codec/legacy_migration_adapter.h"
#include "rots/persistence_codec/player_codec.h"
#include <cstddef>
#include <cstdint>
#include <gtest/gtest.h>
#include <limits>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace rots::persistence_codec {
using namespace persistence_dto;
namespace {
    // Byte sizes in the 32-bit server's .obj file.
    constexpr std::size_t RENT_HEADER_SIZE = 48;
    constexpr std::size_t OBJECT_SIZE = 56;
    constexpr std::size_t BOARD_POINTS_SIZE = 44;
    constexpr std::size_t ALIAS_KEYWORD_SIZE = 20;
    constexpr std::size_t COMMAND_LENGTH_SIZE = 4;
    constexpr std::size_t FOLLOWER_SIZE = 28;
    // Data that follows a versioned object, and an enchanted one (version plus four enchantments).
    constexpr std::size_t VERSION_SIZE = 4;
    constexpr std::size_t ENCHANTED_DATA_SIZE = 20;
    // Where an object keeps its wide item number.
    constexpr std::size_t WIDE_NUMBER_OFFSET = 52;
    // Values of an object's leading short that are not item numbers.
    constexpr std::int32_t WIDE_NUMBER_MARKER = -255;
    constexpr std::int32_t VERSIONED_MARKER = -254;
    constexpr std::int32_t ENCHANTED_MARKER = -253;
    // Ends an object list or the follower list.
    constexpr std::int32_t END_RECORD = -17;
    // Byte size of one exploit record, and the offsets the tests fill.
    constexpr std::size_t EXPLOIT_SIZE = 80;
    constexpr std::size_t EXPLOIT_VICTIM_OFFSET = 34;
    constexpr std::size_t EXPLOIT_NAME_OFFSET = 36;
    constexpr std::size_t EXPLOIT_LEVEL_OFFSET = 68;
    constexpr std::size_t EXPLOIT_DETAIL_OFFSET = 76;

    // Overwrites width bytes at offset with the little-endian two's complement form of number.
    // in_out_bytes must already reach offset + width.
    void write_little_endian(std::string& in_out_bytes, std::size_t offset, std::int32_t number,
        unsigned width = 4)
    {
        const auto pattern = static_cast<std::uint32_t>(number);
        for (unsigned index = 0; index < width; ++index) {
            in_out_bytes[offset + index] = static_cast<char>((pattern >> (index * 8)) & 255);
        }
    }
} // namespace

TEST(PlayerCodec, RetainsAllBitsOfPlayerIdentity)
{
    for (const std::uint64_t number :
        { 32768ULL, 2147483648ULL, 9223372036854775808ULL, 18446744073709551615ULL }) {
        SCOPED_TRACE(number);
        CharacterRecord character;
        character.name = "Aux";
        character.persistent_id = domain_ids::PersistentId { number };
        const auto encoded = encode_character(character);
        ASSERT_TRUE(encoded);
        const auto decoded = decode_character(*encoded.value());
        ASSERT_TRUE(decoded) << *encoded.value();
        EXPECT_EQ(decoded.value()->persistent_id, character.persistent_id);
        const auto rewritten = encode_character(*decoded.value());
        ASSERT_TRUE(rewritten);
        EXPECT_EQ(*rewritten.value(), *encoded.value());
    }
}

TEST(PlayerCodec, PreservesAccountExtensionsWhitespaceAndUntouchedCredentials)
{
    const std::string source = R"( {
  "version":1, "account_name": "Case", "normalized_email": "A+B@example.org",
  "password_hash":"\u0061", "characters":["Aux"], "blocked" : false,
  "unknown":{"a":[1,"comma,quote\"",true]},"preferences":{"flags":["brief","holylight"],"colors":{"reserved_15":4}}
} )";
    const auto parsed = decode_account(source);
    ASSERT_TRUE(parsed);
    auto account = *parsed.value();
    EXPECT_EQ(account.normalized_email, "a+b@example.org");
    EXPECT_EQ(account.account_name, "case");
    ASSERT_EQ(account.character_links.size(), 1u);
    EXPECT_EQ(account.character_links.front().character_path, "aux.character.json");
    EXPECT_EQ(account.preference_flags, 1u);
    EXPECT_EQ(account.password_hash, "a");
    const auto unchanged = encode_account(account);
    ASSERT_TRUE(unchanged);
    EXPECT_EQ(*unchanged.value(), source);
    account.blocked = true;
    auto expected = source;
    const auto blocked_position = expected.find("false");
    expected.replace(blocked_position, 5, "true");
    const auto changed = encode_account(account);
    ASSERT_TRUE(changed);
    EXPECT_EQ(*changed.value(), expected);
}

TEST(PlayerCodec, KeepsOriginalShortLinksWhenCompletingAnIncompleteRoster)
{
    const auto decoded = decode_account(R"({"version":1,"account_name":"abc","characters":["a","b"],"character_links":[{"character_name":"a"}]})");
    ASSERT_TRUE(decoded);
    auto edited = *decoded.value();
    ASSERT_EQ(edited.character_links.size(), 2u);
    edited.blocked = true;
    const auto saved = encode_account(edited);
    ASSERT_TRUE(saved);
    EXPECT_NE(saved.value()->find(R"("character_links":[{"character_name":"a"}])"),
        std::string::npos);
}

TEST(PlayerCodec, KeepsInferredPathsWhenALinkedCharacterIsRenamed)
{
    const auto source = decode_account(R"({"version":1,"account_name":"abc","characters":["aux"],"character_links":[{"character_name":"aux"}]})");
    ASSERT_TRUE(source);
    auto edited = *source.value();
    edited.characters.front() = "hero";
    edited.character_links.front().character_name = "hero";
    const auto saved = encode_account(edited);
    ASSERT_TRUE(saved);
    const auto restored = decode_account(*saved.value());
    ASSERT_TRUE(restored);
    ASSERT_EQ(restored.value()->character_links.size(), 1u);
    const auto& link = restored.value()->character_links.front();
    EXPECT_EQ(link.character_name, "hero");
    EXPECT_EQ(link.character_path, "aux.character.json");
    EXPECT_EQ(link.object_path, "aux.objects.json");
    EXPECT_EQ(link.exploits_path, "aux.exploits.json");
}

TEST(PlayerCodec, EditsPreferenceBitsByNameRegardlessOfOrderAndUnrecognizedFlags)
{
    for (const auto* flags : { R"(["compact","brief"])",
             R"(["f\u0075ture","compact","holylight","brief","compact"])" }) {
        SCOPED_TRACE(flags);
        const auto input = decode_account(
            std::string(R"({"version":1,"account_name":"abc","preferences":{"flags":)") + flags
            + "}}");
        ASSERT_TRUE(input);
        auto account = *input.value();
        ASSERT_EQ(account.preference_flags, 3u);
        account.preference_flags = 1;
        const auto saved = encode_account(account);
        ASSERT_TRUE(saved);
        const auto reread = decode_account(*saved.value());
        ASSERT_TRUE(reread);
        EXPECT_EQ(reread.value()->preference_flags, 1u);
        if (std::string_view(flags).find("holylight") != std::string_view::npos) {
            EXPECT_NE(saved.value()->find(R"(["f\u0075ture","holylight","brief"])"),
                std::string::npos);
        }
    }
}

TEST(PlayerCodec, KeepsExtensionsOnIdenticalTokensWithDifferentRecordTypes)
{
    InventoryBundleRecord bundle;
    bundle.objects.emplace_back().enchants.push_back({ 1, 1, 3 });
    const auto encoded = encode_inventory(bundle);
    ASSERT_TRUE(encoded);
    auto source = *encoded.value();
    // Valid both as an affect and as an enchantment.
    const std::string shared = R"({"location":1,"modifier":2,"type":"ob","align":"good","amount":3})";
    for (const auto* key : { R"("affects":[)", R"("enchants":[)" }) {
        SCOPED_TRACE(key);
        const auto array = source.find(key);
        ASSERT_NE(array, source.npos);
        const auto start = source.find('{', array);
        ASSERT_NE(start, source.npos);
        const auto finish = source.find('}', start);
        source.replace(start, finish + 1 - start, shared);
    }
    const auto decoded = decode_inventory(source);
    ASSERT_TRUE(decoded);
    auto edited = *decoded.value();
    edited.objects.front().enchants.front().amount = 4;
    const auto saved = encode_inventory(edited);
    ASSERT_TRUE(saved);
    const auto amount_position = source.rfind(R"("amount":3)");
    source.replace(amount_position, 10, R"("amount":4)");
    EXPECT_EQ(*saved.value(), source);
}

TEST(PlayerCodec, KeepsItemExtensionsWhenMovingToAnExistingOrNewFollowerAndEditing)
{
    for (const bool existing : { true, false }) {
        SCOPED_TRACE(existing);
        InventoryBundleRecord bundle;
        bundle.objects.emplace_back();
        if (existing) {
            bundle.followers.emplace_back();
        }
        const auto encoded = encode_inventory(bundle);
        ASSERT_TRUE(encoded);
        auto source = *encoded.value();
        const auto position = source.find(R"("timer":)");
        ASSERT_NE(position, source.npos);
        source.insert(position, R"("extension" : [42],)");
        const auto decoded = decode_inventory(source);
        ASSERT_TRUE(decoded);
        auto edited = *decoded.value();
        if (!existing) {
            edited.followers.emplace_back();
        }
        edited.followers.front().objects.swap(edited.objects);
        edited.followers.front().objects.front().timer = 17;
        const auto saved = encode_inventory(edited);
        ASSERT_TRUE(saved);
        EXPECT_NE(saved.value()->find(R"("extension" : [42])"), std::string::npos);
        const auto reread = decode_inventory(*saved.value());
        ASSERT_TRUE(reread);
        EXPECT_TRUE(reread.value()->objects.empty());
        ASSERT_EQ(reread.value()->followers.size(), 1u);
        ASSERT_EQ(reread.value()->followers.front().objects.size(), 1u);
        EXPECT_EQ(reread.value()->followers.front().objects.front().timer, 17);
    }
}

TEST(PlayerCodec, EditsHistoricalMobColorsWithoutCreatingASecondSlot)
{
    CharacterRecord character;
    character.name = "Aux";
    character.colors["mob"].foreground = { "ansi16", 4 };
    const auto encoded = encode_character(character);
    ASSERT_TRUE(encoded);
    auto source = *encoded.value();
    const auto position = source.find(R"("mob":{)");
    ASSERT_NE(position, source.npos);
    source.replace(position, 7, R"("reserved_15":{"extra":42,)");
    const auto parsed = decode_character(source);
    ASSERT_TRUE(parsed);
    auto edited = *parsed.value();
    ASSERT_EQ(edited.colors.count("mob"), 1u);
    EXPECT_EQ(edited.colors.count("reserved_15"), 0u);
    EXPECT_EQ(edited.colors.at("mob").foreground.value, 4);
    const auto unchanged = encode_character(edited);
    ASSERT_TRUE(unchanged);
    EXPECT_EQ(*unchanged.value(), source);
    edited.colors.at("mob").foreground.value = 8;
    const auto changed = encode_character(edited);
    ASSERT_TRUE(changed);
    EXPECT_NE(changed.value()->find(R"("reserved_15":{"extra":42)"), source.npos);
    EXPECT_EQ(changed.value()->find(R"("mob":)"), source.npos);
    const auto reloaded = decode_character(*changed.value());
    ASSERT_TRUE(reloaded);
    ASSERT_EQ(reloaded.value()->colors.count("mob"), 1u);
    EXPECT_EQ(reloaded.value()->colors.at("mob").foreground.value, 8);
    edited.source_json.clear();
    const auto fresh = encode_character(edited);
    ASSERT_TRUE(fresh);
    EXPECT_NE(fresh.value()->find(R"("mob":)"), source.npos);
    EXPECT_EQ(fresh.value()->find("reserved_15"), source.npos);
}

TEST(PlayerCodec, RetainsLegacyNumericAccountColorsWithoutRelaxingCharacterColors)
{
    const std::string source = R"({"version":1,"account_name":"abc","preferences":{"colors":{"reserved_15":4,"chat":15,"say":{"foreground":{"mode":"ansi16","value":15}}}}})";
    const auto parsed = decode_account(source);
    ASSERT_TRUE(parsed);
    auto account = *parsed.value();
    ASSERT_EQ(account.colors.count("mob"), 1u);
    EXPECT_EQ(account.colors.at("mob").foreground.value, 4);
    EXPECT_EQ(account.colors.at("chat").foreground.value, 15);
    EXPECT_EQ(account.colors.at("say").foreground.value, 0);
    const auto unchanged = encode_account(account);
    ASSERT_TRUE(unchanged);
    EXPECT_EQ(*unchanged.value(), source);
    account.colors.erase("mob");
    const auto saved = encode_account(account);
    ASSERT_TRUE(saved);
    EXPECT_EQ(saved.value()->find("reserved_15"), source.npos);
    EXPECT_NE(saved.value()->find(R"("chat":15)"), source.npos);
    EXPECT_FALSE(decode_account(R"({"version":1,"account_name":"abc","preferences":{"colors":{"reserved_15":4,"mob":5}}})"));
    CharacterRecord character;
    character.name = "Aux";
    character.colors["chat"] = account.colors.at("chat");
    EXPECT_FALSE(encode_character(character));
}

TEST(PlayerCodec, RefusesToReplaceStructuredAccountColorsWithLegacyNumbers)
{
    const auto parsed = decode_account(R"({"version":1,"account_name":"abc","preferences":{"colors":{"chat":{"future":42,"foreground":{"mode":"ansi16","value":4,"other":5}}}}})");
    ASSERT_TRUE(parsed);
    auto edited = *parsed.value();
    edited.colors.at("chat").foreground.value = 15;
    EXPECT_FALSE(encode_account(edited));
    edited.colors.at("chat").foreground.value = 6;
    const auto changed = encode_account(edited);
    ASSERT_TRUE(changed);
    EXPECT_NE(changed.value()->find(R"("future":42)"), std::string::npos);
    EXPECT_NE(changed.value()->find(R"("other":5)"), std::string::npos);
}

TEST(PlayerCodec, PreservesNumericAccountByteValuesAcrossFreshAndRetainedSaves)
{
    const std::string source = R"({"version":1,"account_name":"abc","preferences":{"colors":{"chat":-1,"say":255}}})";
    const auto parsed = decode_account(source);
    ASSERT_TRUE(parsed);
    auto account = *parsed.value();
    EXPECT_EQ(account.colors.at("chat").foreground.value, 255);
    EXPECT_EQ(account.colors.at("say").foreground.value, 255);
    const auto unchanged = encode_account(account);
    ASSERT_TRUE(unchanged);
    EXPECT_EQ(*unchanged.value(), source);
    account.source_json.clear();
    const auto fresh = encode_account(account);
    ASSERT_TRUE(fresh);
    const auto reloaded = decode_account(*fresh.value());
    ASSERT_TRUE(reloaded);
    EXPECT_EQ(reloaded.value()->colors.at("chat").foreground.value, 255);
    EXPECT_EQ(reloaded.value()->colors.at("say").foreground.value, 255);
}

TEST(PlayerCodec, LimitsUnknownIntegersEvenWhenTheirNamesMatchTypedIds)
{
    EXPECT_TRUE(decode_account(R"({"version":1,"account_name":"abc","extension":[-9223372036854775808,9223372036854775807]})"));
    EXPECT_FALSE(decode_account(R"({"version":1,"account_name":"abc","extension":[{"loaded_by":9223372036854775808}]})"));
    EXPECT_FALSE(decode_exploits(R"({"version":1,"records":[],"extra":{"victim_id":18446744073709551615}})"));
    EXPECT_FALSE(decode_account(R"({"version":1,"account_name":"abc","extension":-9223372036854775809})"));
}

TEST(PlayerCodec, DefaultsAbsentHistoryFieldsAndKeepsSparseRecordsWhenANewerEntryIsAdded)
{
    const std::string source = R"({"records":[{"type":7,"future":42},{}]})";
    const auto parsed = decode_exploits(source);
    ASSERT_TRUE(parsed);
    auto history = *parsed.value();
    ASSERT_EQ(history.entries.size(), 2u);
    EXPECT_EQ(history.entries.front().type, 7);
    EXPECT_EQ(referenced_id(history.entries.front().victim), 0u);
    EXPECT_EQ(history.entries.back().type, 0);
    EXPECT_TRUE(history.entries.back().time_text.empty());
    const auto unchanged = encode_exploits(history);
    ASSERT_TRUE(unchanged);
    EXPECT_EQ(*unchanged.value(), source);
    ExploitEntry latest;
    latest.type = 23;
    history.entries.insert(history.entries.begin(), latest);
    const auto saved = encode_exploits(history);
    ASSERT_TRUE(saved);
    EXPECT_NE(saved.value()->find(R"({"type":7,"future":42},{})"), source.npos);
    const auto reloaded = decode_exploits(*saved.value());
    ASSERT_TRUE(reloaded);
    ASSERT_EQ(reloaded.value()->entries.size(), 3u);
    EXPECT_EQ(reloaded.value()->entries[0].type, 23);
    EXPECT_EQ(reloaded.value()->entries[1].type, 7);
    EXPECT_EQ(reloaded.value()->entries[2].type, 0);
    const auto empty = decode_exploits("{}");
    ASSERT_TRUE(empty);
    auto initial = *empty.value();
    initial.entries.push_back(latest);
    const auto first = encode_exploits(initial);
    ASSERT_TRUE(first);
    const auto created = decode_exploits(*first.value());
    ASSERT_TRUE(created);
    ASSERT_EQ(created.value()->entries.size(), 1u);
    EXPECT_EQ(created.value()->entries.front().type, 23);
}

TEST(PlayerCodec, RejectsExploitDocumentsWithWrongTypesOrVersion)
{
    EXPECT_FALSE(decode_exploits(R"({"records":[false]})"));
    EXPECT_FALSE(decode_exploits(R"({"records":[{"type":false}]})"));
    EXPECT_FALSE(decode_exploits(R"({"version":2})"));
}

TEST(PlayerCodec, RejectsMalformedAndInconsistentAccountDocuments)
{
    for (const std::string_view input : {
             R"({"version":1,"account_name":"abc","\u0061ccount_name":"def"})",
             R"({"version":2,"account_name":"abc"})",
             R"({"version":01,"account_name":"abc"})",
             R"({"version":1,"account_name":"abc","characters":["Aux","aux"]})",
             R"({"version":1,"account_name":"abc","password_hash":"x\u0000z"})",
             R"({"version":1,"account_name":"abc","preferences":{"colors":{"chat":false}}})",
             R"({"version":1,"account_name":"abc","blocked":"true"})",
             R"({"version":1,"account_name":"abc"}{})" }) {
        EXPECT_FALSE(decode_account(input)) << input;
    }

    const std::string deeply_nested = R"({"version":1,"account_name":"abc","other":)"
        + std::string(60, '[') + "0" + std::string(60, ']') + "}";
    EXPECT_FALSE(decode_account(deeply_nested));
}

TEST(PlayerCodec, EditsOneCharacterScalarInPlaceAndRefusesInvalidRecords)
{
    CharacterRecord character;
    character.name = "Test";
    character.skills[255] = 220;
    character.talks[0] = 7;
    character.affects.emplace_back().type = 5;
    character.affects.front().flags = { "invisible" };
    EXPECT_FALSE(encode_character(character));
    character.affected_flags = { "invisible" };
    character.player_flags = { "frozen" };
    character.colors["say"].foreground = { "truecolor", 5, 20, 0, 255 };
    const auto canonical = encode_character(character);
    ASSERT_TRUE(canonical);
    auto input = *canonical.value();
    const auto level_position = input.find(R"("level":0)");
    input.insert(level_position, R"("unrecognized":[7, 8],  )");
    const auto parsed = decode_character(input);
    ASSERT_TRUE(parsed);
    auto copy = *parsed.value();
    EXPECT_EQ(copy.skills[255], 220);
    EXPECT_EQ(copy.talks[0], 7);
    EXPECT_EQ(copy.colors.at("say").foreground.blue, 255);
    copy.points.gold = 714;
    const auto changed = encode_character(copy);
    ASSERT_TRUE(changed);
    const auto gold_position = input.find(R"("gold":0)");
    input.replace(gold_position, 8, R"("gold":714)");
    EXPECT_EQ(*changed.value(), input);
    copy.skills[126] = 22;
    EXPECT_FALSE(encode_character(copy));
    copy.skills[126] = 0;
    copy.temporary_abilities.learning = 128;
    EXPECT_FALSE(encode_character(copy));
    copy.temporary_abilities.learning = 0;
    copy.points.bodypart_hit.pop_back();
    EXPECT_FALSE(encode_character(copy));
}

TEST(PlayerCodec, RejectsReservedClericEvenAlongsideMystic)
{
    CharacterRecord character;
    character.name = "Aux";
    const auto saved = encode_character(character);
    ASSERT_TRUE(saved);
    auto source = *saved.value();
    const auto position = source.find(R"("mystic":)");
    ASSERT_NE(position, source.npos);
    source.insert(position, R"("cleric":{"level":9},)");
    EXPECT_FALSE(decode_character(source));
}

TEST(PlayerCodec, ResolvesOneSharedSkillKeyToTheLowestSlotAndRefusesLossyWrites)
{
    CharacterRecord character;
    character.name = "Aux";
    character.skills[125] = 7;
    const auto saved = encode_character(character);
    ASSERT_TRUE(saved);
    auto source = *saved.value();
    const auto position = source.find(R"("trash":7)");
    ASSERT_NE(position, source.npos);
    const auto parsed = decode_character(source);
    ASSERT_TRUE(parsed);
    EXPECT_EQ(parsed.value()->skills[125], 7);
    EXPECT_EQ(parsed.value()->skills[126], 0);
    source.insert(position, R"("trash":11,)");
    EXPECT_FALSE(decode_character(source));
    character.skills[125] = 0;
    character.skills[126] = 7;
    EXPECT_FALSE(encode_character(character));
}

TEST(PlayerCodec, LimitsLegacyLongFieldsToSigned32BitValues)
{
    CharacterRecord player;
    player.name = "Aux";
    player.will_teach = INT32_MAX;
    player.color_mask = INT32_MIN;
    const auto saved = encode_character(player);
    ASSERT_TRUE(saved);
    ASSERT_TRUE(decode_character(*saved.value()));
    for (const auto* number : { "2147483647", "-2147483648" }) {
        SCOPED_TRACE(number);
        auto source = *saved.value();
        const auto position = source.find(number);
        ASSERT_NE(position, source.npos);
        // Raises the last digit, one past the limit.
        ++source[position + std::string_view(number).size() - 1];
        EXPECT_FALSE(decode_character(source));
    }
    --player.color_mask;
    EXPECT_FALSE(encode_character(player));
    ++player.color_mask;
    ++player.will_teach;
    EXPECT_FALSE(encode_character(player));
    player.will_teach = 0;
    const auto overflow = static_cast<std::int64_t>(INT32_MAX) + 1;
    player.professions.front().experience = overflow;
    EXPECT_FALSE(encode_character(player));
    player.professions.front().experience = 0;
    player.birth = overflow;
    EXPECT_FALSE(encode_character(player));
    AccountRecord account;
    account.account_name = "abc";
    account.created_at = overflow;
    EXPECT_FALSE(encode_account(account));
    EXPECT_FALSE(decode_account(R"({"version":1,"account_name":"abc","updated_at":-2147483649})"));
    BankVaultRecord vault;
    auto& slot = vault.slots.emplace_back();
    slot.objects.emplace_back();
    slot.deposited = INT32_MAX;
    ASSERT_TRUE(encode_vault(vault));
    slot.deposited = overflow;
    EXPECT_FALSE(encode_vault(vault));
}

TEST(PlayerCodec, EnforcesIntegerWireLimitsForBalancesRentAndSignedFlags)
{
    BankVaultRecord vault;
    vault.coins = INT32_MAX;
    ASSERT_TRUE(encode_vault(vault));
    ++vault.coins;
    EXPECT_FALSE(encode_vault(vault));
    EXPECT_FALSE(decode_vault(R"({"version":1,"coins":2147483648,"slots":[]})"));
    InventoryBundleRecord inventory;
    inventory.saved_at = INT32_MIN;
    inventory.objects.emplace_back().extra_flags = 0x80000000u;
    const auto saved = encode_inventory(inventory);
    ASSERT_TRUE(saved);
    --inventory.saved_at;
    EXPECT_FALSE(encode_inventory(inventory));
    inventory.saved_at = static_cast<std::int64_t>(INT32_MAX) + 1;
    EXPECT_FALSE(encode_inventory(inventory));
    for (const auto* field : { R"("extra_flags":)", R"("time":)" }) {
        SCOPED_TRACE(field);
        auto source = *saved.value();
        const auto position = source.find(field);
        ASSERT_NE(position, source.npos);
        // Drops the minus sign, so INT32_MIN becomes out of range.
        source.erase(position + std::string_view(field).size(), 1);
        EXPECT_FALSE(decode_inventory(source));
    }
}

TEST(PlayerCodec, RefusesBinaryTerminatorsInNativeInventoryRecords)
{
    InventoryBundleRecord inventory;
    inventory.aliases.push_back({ "look", "say hi" });
    inventory.objects.emplace_back().prototype = domain_ids::ObjVnum { 51 };
    auto& follower = inventory.followers.emplace_back();
    follower.prototype = domain_ids::MobVnum { 52 };
    follower.objects.emplace_back().prototype = domain_ids::ObjVnum { 53 };
    const auto saved = encode_inventory(inventory);
    ASSERT_TRUE(saved);
    for (const std::string_view token : { R"("look")", R"("say hi")", "51", "52", "53" }) {
        auto source = *saved.value();
        const auto position = source.find(token);
        ASSERT_NE(position, source.npos);
        std::string_view unstorable = "-17";
        if (token.front() == '"') {
            unstorable = R"("")";
        }

        source.replace(position, token.size(), unstorable);
        EXPECT_FALSE(decode_inventory(source)) << token;
    }
    inventory.aliases.front().command.clear();
    EXPECT_FALSE(encode_inventory(inventory));
    inventory.aliases.front().command = "say hi";
    inventory.aliases.front().keyword.clear();
    EXPECT_FALSE(encode_inventory(inventory));
    inventory.aliases.clear();
    follower.prototype = domain_ids::MobVnum { END_RECORD };
    EXPECT_FALSE(encode_inventory(inventory));
    inventory.followers.clear();
    inventory.objects.front().prototype = domain_ids::ObjVnum { END_RECORD };
    EXPECT_FALSE(encode_inventory(inventory));
}

TEST(PlayerCodec, KeepsWideVaultValuesWhileEnforcingLegacyInventoryLimits)
{
    BankVaultRecord vault;
    auto& item = vault.slots.emplace_back().objects.emplace_back();
    item.values[4] = -65432;
    const auto saved = encode_vault(vault);
    ASSERT_TRUE(saved);
    const auto loaded = decode_vault(*saved.value());
    ASSERT_TRUE(loaded);
    ASSERT_EQ(loaded.value()->slots.size(), 1u);
    ASSERT_EQ(loaded.value()->slots.front().objects.size(), 1u);
    EXPECT_EQ(loaded.value()->slots.front().objects.front().values[4], -65432);
    InventoryBundleRecord inventory;
    inventory.objects.push_back(item);
    EXPECT_FALSE(encode_inventory(inventory));
    inventory.followers.emplace_back().objects.swap(inventory.objects);
    EXPECT_FALSE(encode_inventory(inventory));
}

TEST(PlayerCodec, ReadsVersionOneEquipmentAndValidatesFollowerAndVaultContents)
{
    InventoryBundleRecord inventory;
    inventory.schema_version = 1;
    auto& item = inventory.objects.emplace_back();
    item.extra_flags = 0x80000000u;
    item.values[4] = -999;
    inventory.followers.emplace_back().objects.push_back(item);
    inventory.board_points[21] = -17;
    const auto text = encode_inventory(inventory);
    ASSERT_TRUE(text);
    EXPECT_NE(text.value()->find("-2147483648"), std::string::npos);
    const auto parsed = decode_inventory(*text.value());
    ASSERT_TRUE(parsed);
    EXPECT_EQ(parsed.value()->schema_version, 1u);
    ASSERT_EQ(parsed.value()->followers.size(), 1u);
    ASSERT_EQ(parsed.value()->followers.front().objects.size(), 1u);
    EXPECT_EQ(parsed.value()->followers.front().objects.front().extra_flags, 0x80000000u);
    EXPECT_EQ(parsed.value()->board_points.back(), -17);
    inventory.followers.front().objects.front().affects.clear();
    EXPECT_FALSE(encode_inventory(inventory));
    BankVaultRecord vault;
    auto& slot = vault.slots.emplace_back();
    EXPECT_FALSE(encode_vault(vault));
    slot.objects.resize(3);
    slot.objects[1].wear_position = 1;
    slot.objects[2].wear_position = 2;
    slot.objects[1].enchants.push_back({ 1, 2, -4 });
    EXPECT_TRUE(encode_vault(vault));
    slot.objects[2].wear_position = 3;
    EXPECT_FALSE(encode_vault(vault));
    slot.objects[2].wear_position = 0;
    EXPECT_FALSE(encode_vault(vault));
    slot.objects[2].wear_position = 1;
    slot.objects[1].enchants.front().type = 3;
    EXPECT_FALSE(encode_vault(vault));
}

TEST(PlayerCodec, KeepsSignedHistoricalReferencesDistinctFromWidePositiveIds)
{
    const std::string input = R"({"version":1,"records":[ {"type":1,"chtime":"","victim_id":-1,"victim_name":"legacy","victim_level":2,"killer_level":3,"int_param":4, "future":[1, 2]} ]})";
    const auto decoded = decode_exploits(input);
    ASSERT_TRUE(decoded);
    auto history = *decoded.value();
    ASSERT_EQ(history.entries.size(), 1u);
    EXPECT_EQ(std::get<std::int64_t>(history.entries.front().victim), -1);
    ExploitEntry latest;
    latest.victim = domain_ids::PersistentId { UINT64_MAX };
    history.entries.insert(history.entries.begin(), latest);
    const auto changed = encode_exploits(history);
    ASSERT_TRUE(changed);
    EXPECT_NE(changed.value()->find(input.substr(input.find('[') + 1)), std::string::npos);
    const auto parsed = decode_exploits(*changed.value());
    ASSERT_TRUE(parsed);
    ASSERT_EQ(parsed.value()->entries.size(), 2u);
    const auto& newest = parsed.value()->entries.front();
    EXPECT_EQ(std::get<domain_ids::PersistentId>(newest.victim).value(), UINT64_MAX);
    auto overflow = *changed.value();
    const auto identifier_position = overflow.find("18446744073709551615");
    overflow.replace(identifier_position, 20, "18446744073709551616");
    EXPECT_FALSE(decode_exploits(overflow));
}

TEST(PlayerCodec, ReadsSplitLegacyHostsAcrossTheFieldWidthBoundaryOnlyAfterHost)
{
    const std::string header = "#player\nversion     1\nname        Aux\nidnum       65000\n";
    for (const auto length : { 11, 12, 13 }) {
        const auto suffix = std::string(length, 'a') + "\nlevel       34\nend";
        EXPECT_FALSE(LegacyMigrationAdapter::player(header + suffix)) << length;
        const auto player
            = LegacyMigrationAdapter::player(header + "host        example\n" + suffix);
        ASSERT_TRUE(player) << length;
        EXPECT_EQ(player.value()->level, 34);
    }

    EXPECT_FALSE(LegacyMigrationAdapter::player(
        header + "host        example\nend\nlevel       34\nend"));
}

TEST(PlayerCodec, RequiresCompleteLegacyTextAndAppliesOldCombatDefaults)
{
    const std::string header = "#player\r\nversion     1\r\nname        Aux\r\n"
                               "idnum       65000\r\n";
    const std::string input = header
        + "description \r\none\r\ntwo~\r\ntactics     0\r\ncasting     -2\r\n"
          "pref        -2147483648\r\naffect      4 3 1 0 0 8\r\nend";
    const auto parsed = LegacyMigrationAdapter::player(input);
    ASSERT_TRUE(parsed);
    EXPECT_EQ(parsed.value()->description, "one\r\ntwo");
    EXPECT_EQ(parsed.value()->tactics, 3);
    EXPECT_EQ(parsed.value()->casting, 2);
    EXPECT_EQ(parsed.value()->preference_flags, std::vector<std::string> { "advanced_prompt" });
    EXPECT_EQ(parsed.value()->affected_flags, std::vector<std::string> { "hide" });
    for (std::size_t length = 0; length < input.size(); ++length) {
        EXPECT_FALSE(LegacyMigrationAdapter::player(std::string_view(input).substr(0, length)))
            << length;
    }

    for (const std::string suffix : { "skills      256 1\nend", "description \nbroken\nend",
             "idnum       1\nend", "end\ntrailing" }) {
        SCOPED_TRACE(suffix);
        EXPECT_FALSE(LegacyMigrationAdapter::player(header + suffix));
    }
}

TEST(PlayerCodec, RefusesTruncatedLegacyInventoriesExceptAtTheAliasSentinel)
{
    const std::size_t enchanted_object = RENT_HEADER_SIZE;
    const std::size_t enchanted_data = enchanted_object + OBJECT_SIZE;
    const std::size_t enchantment = enchanted_data + VERSION_SIZE;
    const std::size_t objects_end = enchanted_data + ENCHANTED_DATA_SIZE;
    const std::size_t board_points = objects_end + OBJECT_SIZE;
    std::string bytes(board_points + BOARD_POINTS_SIZE, '\0');
    write_little_endian(bytes, enchanted_object, ENCHANTED_MARKER, 2);
    write_little_endian(bytes, enchanted_object + WIDE_NUMBER_OFFSET, 87009);
    write_little_endian(bytes, enchanted_data, 8);
    bytes[enchantment] = 1;
    bytes[enchantment + 1] = 2;
    write_little_endian(bytes, enchantment + 2, -25, 2);
    write_little_endian(bytes, objects_end, END_RECORD, 2);
    write_little_endian(bytes, board_points, -6, 2);

    const std::size_t command_length = bytes.size() + ALIAS_KEYWORD_SIZE;
    const std::size_t command = command_length + COMMAND_LENGTH_SIZE;
    bytes += std::string(ALIAS_KEYWORD_SIZE, 'x') + std::string(COMMAND_LENGTH_SIZE, '\0') + "say"
        + std::string(ALIAS_KEYWORD_SIZE, '\0');
    write_little_endian(bytes, command_length, 3);

    const std::size_t follower = bytes.size();
    const std::size_t follower_object = follower + FOLLOWER_SIZE;
    const std::size_t follower_object_version = follower_object + OBJECT_SIZE;
    const std::size_t follower_objects_end = follower_object_version + VERSION_SIZE;
    const std::size_t followers_end = follower_objects_end + OBJECT_SIZE;
    bytes.resize(followers_end + FOLLOWER_SIZE, '\0');
    write_little_endian(bytes, follower, 222);
    write_little_endian(bytes, follower_object, VERSIONED_MARKER, 2);
    write_little_endian(bytes, follower_object + WIDE_NUMBER_OFFSET, 777);
    write_little_endian(bytes, follower_object_version, 42);
    write_little_endian(bytes, follower_objects_end, END_RECORD, 2);
    write_little_endian(bytes, followers_end, END_RECORD);
    for (std::size_t length = 0; length < bytes.size(); ++length) {
        const auto truncated = std::string_view(bytes).substr(0, length);
        const bool is_accepted = static_cast<bool>(LegacyMigrationAdapter::inventory(truncated));
        // A save may end right after the empty keyword that closes the aliases.
        EXPECT_EQ(is_accepted, length == follower) << length;
    }

    const auto parsed = LegacyMigrationAdapter::inventory(bytes);
    ASSERT_TRUE(parsed);
    const auto& record = *parsed.value();
    ASSERT_EQ(record.objects.size(), 1u);
    ASSERT_EQ(record.objects.front().enchants.size(), 1u);
    EXPECT_EQ(record.objects.front().enchants.front().amount, -25);
    EXPECT_EQ(record.objects.front().prototype.value(), 87009);
    EXPECT_EQ(record.board_points.front(), -6);
    ASSERT_EQ(record.aliases.size(), 1u);
    EXPECT_EQ(record.aliases.front().keyword, std::string(19, 'x'));
    ASSERT_EQ(record.followers.size(), 1u);
    ASSERT_EQ(record.followers.front().objects.size(), 1u);
    EXPECT_EQ(record.followers.front().objects.front().version, 42);
    EXPECT_FALSE(LegacyMigrationAdapter::inventory(bytes + "x"));
    auto empty_command = bytes;
    empty_command.erase(command, 3);
    write_little_endian(empty_command, command_length, 0);
    EXPECT_FALSE(LegacyMigrationAdapter::inventory(empty_command));
    write_little_endian(bytes, command_length, INT32_MAX);
    EXPECT_FALSE(LegacyMigrationAdapter::inventory(bytes));
}

TEST(PlayerCodec, DecodesPaddedLittleEndianExploitRecordsAndRefusesPartialOnes)
{
    std::string bytes(EXPLOIT_SIZE, '\0');
    write_little_endian(bytes, EXPLOIT_VICTIM_OFFSET, -32768, 2);
    bytes.replace(EXPLOIT_NAME_OFFSET, 30, 30, 'x');
    write_little_endian(bytes, EXPLOIT_LEVEL_OFFSET, 8000);
    write_little_endian(bytes, EXPLOIT_DETAIL_OFFSET, -99);
    for (std::size_t length = 1; length < bytes.size(); ++length) {
        EXPECT_FALSE(LegacyMigrationAdapter::exploits(std::string_view(bytes).substr(0, length)))
            << length;
    }

    const auto result = LegacyMigrationAdapter::exploits(bytes);
    ASSERT_TRUE(result);
    ASSERT_EQ(result.value()->entries.size(), 1u);
    const auto& entry = result.value()->entries.front();
    EXPECT_EQ(std::get<std::int64_t>(entry.victim), -32768);
    EXPECT_EQ(entry.victim_name.size(), 29u);
    EXPECT_EQ(entry.victim_level, 8000);
    EXPECT_EQ(entry.detail, -99);
}

TEST(PlayerCodec, KeepsLegacyPathSpellingAndUnknownSiblingsAcrossRosterEdits)
{
    const std::string source = R"({"version":1,"account_name":"abc","last_played_character":"aux","password_hash":"\u0061", "character_links":[{"character_name":"aux","player_path":"old","extension":22}],"preferences":{"future": [1, 2]}})";
    const auto decoded = decode_account(source);
    ASSERT_TRUE(decoded);
    auto account = *decoded.value();
    ASSERT_EQ(account.character_links.size(), 1u);
    account.character_links[0].character_path = "new";
    const auto changed = encode_account(account);
    ASSERT_TRUE(changed);
    auto expected = source;
    const auto path_position = expected.find("old");
    expected.replace(path_position, 3, "new");
    EXPECT_EQ(*changed.value(), expected);
    EXPECT_TRUE(decode_account(*changed.value()));
    account.last_played_character.clear();
    account.character_links.push_back({ "hero", "", "", "" });
    const auto resized = encode_account(account);
    ASSERT_TRUE(resized);
    EXPECT_NE(resized.value()->find(R"("extension":22)"), std::string::npos);
    EXPECT_NE(resized.value()->find(R"("future": [1, 2])"), std::string::npos);
    EXPECT_NE(resized.value()->find(R"("password_hash":"\u0061")"), std::string::npos);
    EXPECT_EQ(resized.value()->find("last_played_character"), std::string::npos);
    EXPECT_TRUE(decode_account(*resized.value()));
}

TEST(PlayerCodec, ReadsTheWideItemNumberOnlyBehindALegacyMarker)
{
    const std::size_t plain_object = RENT_HEADER_SIZE;
    const std::size_t marked_object = plain_object + OBJECT_SIZE;
    const std::size_t objects_end = marked_object + OBJECT_SIZE;
    std::string bytes(objects_end + OBJECT_SIZE + BOARD_POINTS_SIZE + ALIAS_KEYWORD_SIZE, '\0');
    write_little_endian(bytes, plain_object, 31, 2);
    write_little_endian(bytes, plain_object + WIDE_NUMBER_OFFSET, 76);
    write_little_endian(bytes, marked_object, WIDE_NUMBER_MARKER, 2);
    write_little_endian(bytes, marked_object + WIDE_NUMBER_OFFSET, 76543);
    write_little_endian(bytes, objects_end, END_RECORD, 2);
    const auto parsed = LegacyMigrationAdapter::inventory(bytes);
    ASSERT_TRUE(parsed);
    EXPECT_EQ(parsed.value()->schema_version, 1u);
    ASSERT_EQ(parsed.value()->objects.size(), 2u);
    EXPECT_EQ(parsed.value()->objects.front().prototype.value(), 31);
    EXPECT_EQ(parsed.value()->objects.back().prototype.value(), 76543);
}

TEST(PlayerCodec, RejectsLegacyColorsWhoseSavedPaletteWouldChangeOnReload)
{
    const std::string header = "#player\nversion     1\nname        Aux\nidnum       65533\n";
    for (const auto* conflict : { "colorfg     1 2 4 255 255 255\n",
             "color_mask  27\ncolorfg     1 2 4 11 22 33\n",
             "color_mask  27\ncolorfg     1 1 4 0 0 0\n" }) {
        SCOPED_TRACE(conflict);
        EXPECT_FALSE(LegacyMigrationAdapter::player(header + conflict + "end\n"));
    }
    EXPECT_TRUE(LegacyMigrationAdapter::player(header + "colorfg     1 2 14 255 255 255\nend\n"));
}

TEST(PlayerCodec, ReadsLegacyResetColorsAsAnsiAndIgnoresRetiredBankGold)
{
    const auto parsed = LegacyMigrationAdapter::player(
        "#player\nversion     1\nname        Aux\nidnum       65533\n"
        "bank_gold   500\ncolor_mask  3\ncolorfg     1 2 4 11 22 33\nend\n");
    ASSERT_TRUE(parsed);
    const auto& colors = parsed.value()->colors;
    EXPECT_EQ(colors.size(), 16u);
    EXPECT_EQ(colors.at("narrate").foreground.value, 3);
    EXPECT_EQ(colors.at("chat").foreground.green, 22);
    EXPECT_EQ(colors.at("mob").foreground.mode, "ansi16");
    EXPECT_EQ(colors.at("mob").foreground.value, 0);
    EXPECT_EQ(parsed.value()->points.gold, 0);
}

TEST(PlayerCodec, CarriesOnlySurvivingExtensionsAcrossRemovalAndEdits)
{
    const auto input = decode_account(R"({"version":1,"account_name":"abc","characters":["Aux","Hero"],"character_links":[{"character_name":"aux","extra":1},{"character_name":"hero","extra":2}]})");
    ASSERT_TRUE(input);
    auto account = *input.value();
    account.characters.erase(account.characters.begin());
    account.character_links.erase(account.character_links.begin());
    account.character_links.front().object_path = "folder/hero.objects.json";
    const auto saved = encode_account(account);
    ASSERT_TRUE(saved);
    EXPECT_EQ(saved.value()->find(R"("extra":1)"), std::string::npos);
    EXPECT_NE(saved.value()->find(R"("extra":2)"), std::string::npos);
    EXPECT_NE(saved.value()->find(R"("Hero")"), std::string::npos);
    EXPECT_TRUE(decode_account(*saved.value()));
}

TEST(PlayerCodec, ValidatesKnownChannelFieldsEvenWhenTheModeDoesNotUseThem)
{
    for (const auto* channel : { R"({"mode":"default","value":"oops"})",
             R"({"mode":"ansi16","value":4,"g":true})", R"({"mode":"future","r":[]})" }) {
        const auto source = std::string(R"({"version":1,"account_name":"abc",)")
            + R"("preferences":{"colors":{"chat":{"foreground":)" + channel + "}}}}";
        EXPECT_FALSE(decode_account(source)) << channel;
    }
    CharacterRecord character;
    character.name = "Aux";
    character.colors["chat"] = { };
    const auto saved = encode_character(character);
    ASSERT_TRUE(saved);
    auto source = *saved.value();
    const auto position = source.find(R"("mode":"default")");
    ASSERT_NE(position, source.npos);
    source.insert(position, R"("value":"oops",)");
    EXPECT_FALSE(decode_character(source));
}

TEST(PlayerCodec, DropsUnnamedLegacyPlayerAndPreferenceBits)
{
    const auto player = LegacyMigrationAdapter::player(
        "#player\nversion     1\nname        Aux\nidnum       65000\n"
        "act         4194308\npref        65\nend");
    ASSERT_TRUE(player);
    EXPECT_EQ(player.value()->player_flags, std::vector<std::string> { "frozen" });
    EXPECT_EQ(player.value()->preference_flags, std::vector<std::string> { "brief" });
}

TEST(PlayerCodec, ReadsNumericResetsImplicitFallbacksAndUnknownColorModes)
{
    const auto input = decode_account(R"({"version":1,"account_name":"abc","preferences":{"colors":{"future":9,"say":0,"chat":{"background":{"mode":"truecolor","r":255,"g":0,"b":0}},"magic":{"foreground":{"mode":"future"}}}}})");
    ASSERT_TRUE(input);
    const auto& colors = input.value()->colors;
    EXPECT_EQ(colors.size(), 3u);
    EXPECT_EQ(colors.at("say").foreground.mode, "ansi16");
    EXPECT_EQ(colors.at("chat").background.mode, "truecolor");
    EXPECT_GT(colors.at("chat").background.value, 0);
    EXPECT_EQ(colors.at("magic").foreground.mode, "default");
}

TEST(PlayerCodec, KeepsOriginalSpellingsWhenAddingTheFirstSharedFlagOrEditingRepeatedNumbers)
{
    const auto source = decode_account(R"({"version":1,"account_name":"abc","preferences":{"flags":[ "f\u0075ture",  "holylight" ]}})");
    ASSERT_TRUE(source);
    auto account = *source.value();
    account.preference_flags = 1;
    const auto saved = encode_account(account);
    ASSERT_TRUE(saved);
    EXPECT_NE(saved.value()->find(R"([ "f\u0075ture",  "holylight","brief" ])"), std::string::npos);

    const auto initial = encode_inventory({ });
    ASSERT_TRUE(initial);
    auto bytes = *initial.value();
    const auto position = bytes.find(R"("board_points":[0,0,)");
    ASSERT_NE(position, bytes.npos);
    const auto array_start = bytes.find('[', position);
    bytes.insert(array_start + 1, "-");
    const auto inventory = decode_inventory(bytes);
    ASSERT_TRUE(inventory);
    auto edited = *inventory.value();
    edited.board_points.front() = 1;
    const auto negative_zero = bytes.find("-0", position);
    bytes.replace(negative_zero, 2, "1");
    const auto written = encode_inventory(edited);
    ASSERT_TRUE(written);
    EXPECT_EQ(*written.value(), bytes);
}

TEST(PlayerCodec, KeepsInferredFallbackWhenEditingRgbOrSwitchingToAnsi)
{
    // Expects an edit saved over the source to decode to the same record as a fresh save of it.
    const auto expect_edits_match_fresh_saves
        = [](auto record, auto encode, auto decode) -> void {
        auto& foreground = record.colors["chat"].foreground;
        foreground.mode = "truecolor";
        foreground.red = 255;
        const auto initial = encode(record);
        ASSERT_TRUE(initial);
        auto source = *initial.value();
        const auto position = source.find(R"(,"value":0)");
        ASSERT_NE(position, source.npos);
        source.erase(position, std::string_view(R"(,"value":0)").size());
        const auto decoded = decode(source);
        ASSERT_TRUE(decoded);
        for (const bool ansi : { true, false }) {
            SCOPED_TRACE(ansi);
            auto edited = *decoded.value();
            auto& color = edited.colors.at("chat").foreground;
            ASSERT_GT(color.value, 0);
            if (ansi) {
                color.mode = "ansi16";
            } else {
                color.red = 0;
                color.blue = 255;
            }
            const auto saved = encode(edited);
            ASSERT_TRUE(saved);
            edited.source_json.clear();
            const auto fresh = encode(edited);
            ASSERT_TRUE(fresh);
            const auto restored = decode(*saved.value());
            ASSERT_TRUE(restored);
            auto copy = *restored.value();
            copy.source_json.clear();
            const auto rebuilt = encode(copy);
            ASSERT_TRUE(rebuilt);
            EXPECT_EQ(*fresh.value(), *rebuilt.value());
        }
    };
    AccountRecord account;
    account.account_name = "abc";
    account.preferences_present = true;
    expect_edits_match_fresh_saves(account, encode_account, decode_account);
    CharacterRecord character;
    character.name = "Aux";
    expect_edits_match_fresh_saves(character, encode_character, decode_character);
}

TEST(PlayerCodec, PreservesWideOwnerAndLoaderReferencesAndRejectsNarrowing)
{
    CharacterRecord player;
    player.name = "Aux";
    player.owner = domain_ids::PersistentId { UINT64_MAX };
    const auto saved = encode_character(player);
    ASSERT_TRUE(saved);
    const auto restored = decode_character(*saved.value());
    ASSERT_TRUE(restored);
    EXPECT_EQ(referenced_id(restored.value()->owner), UINT64_MAX);
    InventoryBundleRecord inventory;
    inventory.objects.emplace_back().loaded_by = domain_ids::PersistentId { UINT64_MAX };
    inventory.objects.emplace_back().loaded_by = std::int64_t { -1 };
    const auto encoded = encode_inventory(inventory);
    ASSERT_TRUE(encoded);
    const auto decoded = decode_inventory(*encoded.value());
    ASSERT_TRUE(decoded);
    ASSERT_EQ(decoded.value()->objects.size(), 2u);
    EXPECT_EQ(referenced_id(decoded.value()->objects.front().loaded_by), UINT64_MAX);
    EXPECT_EQ(std::get<std::int64_t>(decoded.value()->objects.back().loaded_by), -1);
    inventory.board_points[0] = 32768;
    EXPECT_FALSE(encode_inventory(inventory));
    inventory.board_points[0] = 0;
    inventory.objects.front().values[0] = -32769;
    EXPECT_FALSE(encode_inventory(inventory));
}

TEST(PlayerCodec, FastPathMatchesCanonicalFormattingAndPreservesExtensions)
{
    CharacterRecord character;
    character.name = "Hero";
    character.title = "the \"Bold\"\\n";
    character.description = "Line 1\nLine 2\t\"quoted\"";
    character.persistent_id = domain_ids::PersistentId { 4242u };
    character.skills[125] = 10;
    character.skills[167] = 20;
    character.skills[255] = 30;
    character.talks = { 10, 20, 30 };
    character.colors["narrate"] = { { "ansi16", 6 }, { "default", 0 } };
    character.colors["say"] = { { "truecolor", 99, 200, 100, 50 }, { "default", 0 } };
    character.affects.emplace_back().type = 7;
    character.affects.front().flags = { "shield", "flying" };
    character.affected_flags = { "flying", "shield" };
    const auto fresh_char = encode_character(character);
    ASSERT_TRUE(fresh_char);
    ASSERT_FALSE(fresh_char.value()->empty());
    EXPECT_EQ(fresh_char.value()->back(), '\n');
    constexpr std::string_view EXPECTED_SAY
        = R"("say":{"background":{"mode":"default"},"foreground":{"b":50,"g":100,"mode":"truecolor","r":200,"value":)";
    EXPECT_NE(fresh_char.value()->find(EXPECTED_SAY), std::string::npos);

    // Source JSON without trailing newline must not gain one on encode.
    std::string no_newline = *fresh_char.value();
    no_newline.pop_back();
    const auto decoded_no_newline = decode_character(no_newline);
    ASSERT_TRUE(decoded_no_newline);
    auto edited_no_newline = *decoded_no_newline.value();
    const auto unchanged_no_newline = encode_character(edited_no_newline);
    ASSERT_TRUE(unchanged_no_newline);
    EXPECT_EQ(*unchanged_no_newline.value(), no_newline);
    edited_no_newline.points.gold = 99;
    const auto changed_no_newline = encode_character(edited_no_newline);
    ASSERT_TRUE(changed_no_newline);
    EXPECT_NE(changed_no_newline.value()->back(), '\n');
    EXPECT_NE(changed_no_newline.value()->find(R"("gold":99)"), std::string::npos);

    // Canonical source JSON with trailing newline produces identical bytes after edit.
    const auto decoded_char = decode_character(*fresh_char.value());
    ASSERT_TRUE(decoded_char);
    auto edited_char = *decoded_char.value();
    edited_char.points.gold = 1234;
    const auto reencoded_char = encode_character(edited_char);
    ASSERT_TRUE(reencoded_char);
    edited_char.source_json.clear();
    const auto fresh_edited_char = encode_character(edited_char);
    ASSERT_TRUE(fresh_edited_char);
    EXPECT_EQ(*reencoded_char.value(), *fresh_edited_char.value());

    // Unknown extension fields on character and inventory survive edits byte-for-byte.
    InventoryBundleRecord inventory;
    ObjectRecord item;
    item.prototype = domain_ids::ObjVnum { 1234 };
    item.extra_flags = 0x80000001u;
    item.bitvector = 0x80000002u;
    item.enchants.push_back({ 1, 2, 5 });
    inventory.objects.push_back(item);
    inventory.aliases.push_back({ "k", "kill orc" });
    inventory.followers.emplace_back().objects.push_back(item);
    const auto fresh_inventory = encode_inventory(inventory);
    ASSERT_TRUE(fresh_inventory);
    EXPECT_NE(fresh_inventory.value()->find(R"("extra_flags":-2147483647)"), std::string::npos);
    EXPECT_NE(fresh_inventory.value()->find(R"("bitvector":-2147483646)"), std::string::npos);

    std::string extended_inventory = *fresh_inventory.value();
    const auto rent_pos = extended_inventory.find(R"("rent":)");
    ASSERT_NE(rent_pos, extended_inventory.npos);
    extended_inventory.insert(rent_pos, R"("ext_root":{"keep":true},)");
    const auto decoded_extended = decode_inventory(extended_inventory);
    ASSERT_TRUE(decoded_extended);
    auto edited_extended = *decoded_extended.value();
    edited_extended.gold = 777;
    const auto reencoded_extended = encode_inventory(edited_extended);
    ASSERT_TRUE(reencoded_extended);
    EXPECT_NE(reencoded_extended.value()->find(R"("ext_root":{"keep":true},)"), std::string::npos);
    EXPECT_NE(reencoded_extended.value()->find(R"("gold":777)"), std::string::npos);
    EXPECT_EQ(reencoded_extended.value()->back(), '\n');
}

TEST(PlayerCodec, DirectPathMatchesDomRenderAndDecodeAcrossCharacterAndInventory)
{
    auto dom_render = [](auto record) -> std::string {
        detail::Value document;
        EXPECT_TRUE(detail::schema({ document, true }, record));
        return detail::render(document) + "\n";
    };

    // CharacterRecord (including colors, affects, negative/wide fields, escapes).
    CharacterRecord character;
    character.name = "Hero";
    character.title = "of \"Arda\"\t\\";
    character.description = "Line1\nLine2";
    character.persistent_id = domain_ids::PersistentId { UINT64_MAX };
    character.owner = domain_ids::PersistentId { static_cast<std::uint64_t>(INT64_MAX) };
    character.birth = INT32_MIN;
    character.color_mask = INT32_MAX;
    character.skills[1] = 85;
    character.skills[125] = 42;
    character.talks = { 10, 0, 75 };
    character.player_flags = { "siteok" };
    character.preference_flags = { "brief", "advanced_prompt" };
    character.colors["narrate"] = { { "ansi16", 6 }, { "default", 0 } };
    character.colors["say"] = { { "truecolor", 11, 220, 200, 120 }, { "ansi16", 0 } };
    character.affects.emplace_back().type = 7;
    character.affects.front().flags = { "flying", "hallucinate" };
    character.affected_flags = { "flying", "hallucinate" };
    std::string direct_character_json;
    ASSERT_TRUE(detail::direct_encode(character, direct_character_json));
    EXPECT_EQ(direct_character_json, dom_render(character));

    // Whole-record decode parity via dom_render.
    CharacterRecord direct_decoded_character;
    ASSERT_TRUE(detail::try_direct_decode(direct_character_json, direct_decoded_character));
    detail::Value character_document;
    ASSERT_TRUE(detail::parse_document(direct_character_json, character_document));
    CharacterRecord dom_decoded_character;
    ASSERT_TRUE(detail::schema({ character_document, false }, dom_decoded_character));
    EXPECT_EQ(dom_render(direct_decoded_character), dom_render(dom_decoded_character));
    EXPECT_EQ(direct_decoded_character.affects[0].source_element,
        dom_decoded_character.affects[0].source_element);

    // InventoryBundleRecord (including bit-31 masks, enchants, followers, aliases).
    InventoryBundleRecord inventory;
    inventory.saved_at = INT32_MIN;
    inventory.gold = 999;
    ObjectRecord item;
    item.prototype = domain_ids::ObjVnum { 1234 };
    item.extra_flags = 0x80000000u;
    item.bitvector = 0xFFFFFFFFu;
    item.loaded_by = domain_ids::PersistentId { UINT64_MAX };
    item.values = { -1, 0, 5, 10, 32767 };
    item.enchants.push_back({ 1, 2, -5 });
    inventory.objects.push_back(item);
    inventory.aliases.push_back({ "k", "kill \"orc\"\n" });
    inventory.followers.emplace_back().objects.push_back(item);
    std::string direct_inventory_json;
    ASSERT_TRUE(detail::direct_encode(inventory, direct_inventory_json));
    EXPECT_EQ(direct_inventory_json, dom_render(inventory));

    InventoryBundleRecord direct_decoded_inventory;
    ASSERT_TRUE(detail::try_direct_decode(direct_inventory_json, direct_decoded_inventory));
    detail::Value inventory_document;
    ASSERT_TRUE(detail::parse_document(direct_inventory_json, inventory_document));
    InventoryBundleRecord dom_decoded_inventory;
    ASSERT_TRUE(detail::schema({ inventory_document, false }, dom_decoded_inventory));
    EXPECT_EQ(dom_render(direct_decoded_inventory), dom_render(dom_decoded_inventory));
    EXPECT_EQ(direct_decoded_inventory.objects[0].source_element,
        dom_decoded_inventory.objects[0].source_element);
    EXPECT_EQ(direct_decoded_inventory.objects[0].enchants[0].source_element,
        dom_decoded_inventory.objects[0].enchants[0].source_element);
    EXPECT_EQ(direct_decoded_inventory.aliases[0].source_element,
        dom_decoded_inventory.aliases[0].source_element);
    EXPECT_EQ(direct_decoded_inventory.followers[0].source_element,
        dom_decoded_inventory.followers[0].source_element);
}

TEST(PlayerCodec, DirectAndDomPathsAgreeOnDifferentialSweepAndBoundaries)
{
    auto dom_render = [](auto record) -> std::string {
        detail::Value document;
        EXPECT_TRUE(detail::schema({ document, true }, record));
        return detail::render(document) + "\n";
    };

    auto expect_character_parity = [&](const CharacterRecord& candidate) -> void {
        std::string direct_json;
        ASSERT_TRUE(detail::direct_encode(candidate, direct_json));
        EXPECT_EQ(direct_json, dom_render(candidate));
        CharacterRecord direct_decoded;
        ASSERT_TRUE(detail::try_direct_decode(direct_json, direct_decoded));
        detail::Value document;
        ASSERT_TRUE(detail::parse_document(direct_json, document));
        CharacterRecord dom_decoded;
        ASSERT_TRUE(detail::schema({ document, false }, dom_decoded));
        EXPECT_EQ(dom_render(direct_decoded), dom_render(dom_decoded));
    };

    CharacterRecord base_character;
    base_character.name = "Sweep";
    base_character.persistent_id = domain_ids::PersistentId { 123u };
    expect_character_parity(base_character);

    // Exercise boundary values on every major field group.
    CharacterRecord boundary = base_character;
    boundary.title = std::string(79, 'T');
    boundary.description = std::string(511, 'D');
    boundary.race = 255;
    boundary.sex = 255;
    boundary.bodytype = 255;
    boundary.language = 255;
    boundary.level = 255;
    boundary.rerolls = 255;
    boundary.freeze_level = 255;
    boundary.hometown = -32768;
    boundary.birth = INT32_MIN;
    boundary.last_logon = INT32_MAX;
    boundary.will_teach = INT32_MIN;
    boundary.color_mask = INT32_MAX;
    boundary.tactics = 5;
    boundary.shooting = 3;
    boundary.casting = 3;
    boundary.two_handed = true;
    boundary.specialization = 19;
    boundary.owner = static_cast<std::int64_t>(-17);
    boundary.temporary_abilities = { -128, 127, -128, 127, -128, 127, INT32_MIN, -32768, 32767 };
    boundary.rolled_abilities = { 127, -128, 127, -128, 127, -128, INT32_MAX, 32767, -32768 };
    boundary.points.bodypart_hit = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 255 };
    boundary.points.offense = -32768;
    boundary.points.damage = 32767;
    boundary.points.energy_regen = -32768;
    boundary.points.parry = 32767;
    boundary.points.dodge = -32768;
    boundary.points.encumbrance = 32767;
    boundary.points.willpower = -32768;
    boundary.points.spell_pen = 32767;
    boundary.points.spell_power = -32768;
    boundary.professions[0] = { 1, 5, 5, INT32_MIN };
    boundary.professions[1] = { 2, 0, 7, INT32_MAX };
    boundary.talks = { 255, 128, 1 };
    boundary.skills[0] = 255;
    boundary.skills[125] = 1;
    boundary.colors["chat"] = { { "truecolor", 14, 255, 128, 0 }, { "ansi16", 14 } };
    expect_character_parity(boundary);

    // Negative parity: +/-1 beyond schema bounds must fail on both direct and DOM encode.
    auto expect_character_rejected = [](const CharacterRecord& invalid) -> void {
        std::string scratch;
        EXPECT_FALSE(detail::direct_encode(invalid, scratch));
        EXPECT_FALSE(encode_character(invalid));
    };

    auto bad_title = base_character;
    bad_title.title = std::string(80, 'T');
    expect_character_rejected(bad_title);
    auto bad_desc = base_character;
    bad_desc.description = std::string(512, 'D');
    expect_character_rejected(bad_desc);
    auto bad_race = base_character;
    bad_race.race = 256;
    expect_character_rejected(bad_race);
    auto bad_hometown = base_character;
    bad_hometown.hometown = 32768;
    expect_character_rejected(bad_hometown);
    auto bad_tactics = base_character;
    bad_tactics.tactics = 6;
    expect_character_rejected(bad_tactics);
    auto bad_spec = base_character;
    bad_spec.specialization = 20;
    expect_character_rejected(bad_spec);
    auto bad_str = base_character;
    bad_str.temporary_abilities.strength = -129;
    expect_character_rejected(bad_str);
    auto bad_mana = base_character;
    bad_mana.temporary_abilities.mana = 32768;
    expect_character_rejected(bad_mana);
    auto bad_flags = base_character;
    bad_flags.affected_flags = { "shield" };
    expect_character_rejected(bad_flags);

    // Inventory negative parity: END_RECORD, short overflow, alias length, enchant count.
    auto expect_inventory_rejected = [](const InventoryBundleRecord& invalid) -> void {
        std::string scratch;
        EXPECT_FALSE(detail::direct_encode(invalid, scratch));
        EXPECT_FALSE(encode_inventory(invalid));
    };

    InventoryBundleRecord bad_end_item;
    bad_end_item.objects.emplace_back().prototype = domain_ids::ObjVnum { -17 };
    expect_inventory_rejected(bad_end_item);
    InventoryBundleRecord bad_value;
    bad_value.objects.emplace_back().values[0] = 32768;
    expect_inventory_rejected(bad_value);
    InventoryBundleRecord bad_alias;
    bad_alias.aliases.push_back({ std::string(20, 'a'), "look" });
    expect_inventory_rejected(bad_alias);
    InventoryBundleRecord bad_enchants;
    auto& over_enchanted = bad_enchants.objects.emplace_back();
    for (int count = 0; count < 5; ++count) {
        over_enchanted.enchants.push_back({ 1, 0, 1 });
    }

    expect_inventory_rejected(bad_enchants);
}

TEST(PlayerCodec, CanonicalIntEditKeysAcceptFullInt32RangeInDomDecode)
{
    CharacterRecord character;
    character.name = "Soundness";
    character.persistent_id = domain_ids::PersistentId { 90u };
    character.affects.emplace_back().type = 1;
    const auto base_character_json = encode_character(character);
    ASSERT_TRUE(base_character_json);

    InventoryBundleRecord inventory;
    inventory.objects.emplace_back().prototype = domain_ids::ObjVnum { 100 };
    const auto base_inventory_json = encode_inventory(inventory);
    ASSERT_TRUE(base_inventory_json);

    const auto replace_all_int_values
        = [](std::string_view json, std::string_view key, std::string_view replacement)
        -> std::pair<std::string, std::size_t> {
        std::string result(json);
        const std::string needle = "\"" + std::string(key) + "\":";
        std::size_t matches = 0;
        std::size_t search_from = 0;
        while (true) {
            const auto pos = result.find(needle, search_from);
            if (pos == std::string::npos) {
                break;
            }

            const std::size_t value_start = pos + needle.size();
            std::size_t value_end = value_start;
            while (value_end < result.size()
                && (result[value_end] == '-'
                    || (result[value_end] >= '0' && result[value_end] <= '9'))) {
                ++value_end;
            }

            result.replace(value_start, value_end - value_start, replacement);
            search_from = value_start + replacement.size();
            ++matches;
        }

        return { std::move(result), matches };
    };

    const std::string min_text = std::to_string(std::numeric_limits<std::int32_t>::min());
    const std::string max_text = std::to_string(std::numeric_limits<std::int32_t>::max());
    const std::string* const fixtures[2]
        = { base_character_json.value(), base_inventory_json.value() };
    for (const std::string_view key : detail::CANONICAL_INT_EDIT_KEYS) {
        std::size_t total_occurrences = 0;
        for (std::size_t fixture_index = 0; fixture_index < 2; ++fixture_index) {
            const std::string& base_json = *fixtures[fixture_index];
            const auto [min_json, min_hits] = replace_all_int_values(base_json, key, min_text);
            const auto [max_json, max_hits] = replace_all_int_values(base_json, key, max_text);
            total_occurrences += min_hits;
            if (min_hits == 0) {
                continue;
            }

            ASSERT_EQ(min_hits, max_hits);
            detail::Value min_doc;
            detail::Value max_doc;
            ASSERT_TRUE(detail::parse_document(min_json, min_doc)) << key;
            ASSERT_TRUE(detail::parse_document(max_json, max_doc)) << key;
            if (fixture_index == 0) {
                CharacterRecord min_record;
                CharacterRecord max_record;
                EXPECT_TRUE(detail::schema({ min_doc, false }, min_record))
                    << "Character INT32_MIN failed for key " << key;
                EXPECT_TRUE(detail::schema({ max_doc, false }, max_record))
                    << "Character INT32_MAX failed for key " << key;
            } else {
                InventoryBundleRecord min_record;
                InventoryBundleRecord max_record;
                EXPECT_TRUE(detail::schema({ min_doc, false }, min_record))
                    << "Inventory INT32_MIN failed for key " << key;
                EXPECT_TRUE(detail::schema({ max_doc, false }, max_record))
                    << "Inventory INT32_MAX failed for key " << key;
            }
        }

        EXPECT_GT(total_occurrences, 0u) << "Unused CANONICAL_INT_EDIT_KEYS entry: " << key;
    }
}

TEST(PlayerCodec, DepthLimitAndNestedExtensionsSurviveAndEscapesMatchBase)
{
    // Depth 48 accepted and depth 49 rejected via parse_document / decode_character.
    const auto make_nested = [](unsigned containers, std::string_view leaf) -> std::string {
        return std::string(containers, '[') + std::string(leaf) + std::string(containers, ']');
    };
    const std::string depth_48 = R"({"unknown":)" + make_nested(47, "1") + "}";
    const std::string depth_49 = R"({"unknown":)" + make_nested(48, "1") + "}";
    detail::Value parsed_depth;
    EXPECT_TRUE(detail::parse_document(depth_48, parsed_depth));
    parsed_depth = detail::Value { };
    EXPECT_FALSE(detail::parse_document(depth_49, parsed_depth));
    EXPECT_FALSE(decode_character(R"({"a":"unclosed)"));
    EXPECT_FALSE(decode_character(R"({"a":"escaped\")"));

    // Embedded \u0000 is accepted by the parser (matching JsonReader) so missing fields yield
    // INVALID_RECORD, while \u0080 is still rejected as MALFORMED.
    const auto null_char = decode_character(R"({"schema_version":1,"unknown":"a\u0000b"})");
    ASSERT_FALSE(null_char);
    EXPECT_EQ(*null_char.error(), CodecError::INVALID_RECORD);
    const auto high_escape = decode_character(R"({"schema_version":1,"unknown":"a\u0080b"})");
    ASSERT_FALSE(high_escape);
    EXPECT_EQ(*high_escape.error(), CodecError::MALFORMED);

    // Duplicate keys in root and nested objects rejected.
    EXPECT_FALSE(decode_character(R"({"schema_version":1,"schema_version":1})"));
    constexpr std::string_view DUP_INVENTORY_JSON
        = R"({"version":2,"rent":{"gold":1,"gold":2},"objects":[],"board_points":)"
          R"([0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0],"aliases":[],"followers":[]})";
    EXPECT_FALSE(decode_inventory(DUP_INVENTORY_JSON));

    // Leading zeros rejected and custom whitespace/unsorted keys fall back cleanly to edit().
    CharacterRecord ch;
    ch.name = "Hero";
    const auto base = encode_character(ch);
    ASSERT_TRUE(base);
    std::string custom = "  { \"title\" : \"old\", " + base.value()->substr(1);
    const auto bad_title_dup = decode_character(custom);
    EXPECT_FALSE(bad_title_dup);
    std::string ws_src = *base.value();
    const auto title_pos = ws_src.find(R"("title":"")");
    ASSERT_NE(title_pos, ws_src.npos);
    ws_src.replace(title_pos, 10, R"("ext_nested":{"k":1}, "title" : "Old" )");
    const auto dec_ws = decode_character(ws_src);
    ASSERT_TRUE(dec_ws);
    auto edited_ws = *dec_ws.value();
    edited_ws.points.gold = 55;
    edited_ws.title = "New";
    const auto enc_ws = encode_character(edited_ws);
    ASSERT_TRUE(enc_ws);
    EXPECT_NE(enc_ws.value()->find(R"("ext_nested":{"k":1},)"), std::string::npos);
    EXPECT_NE(enc_ws.value()->find(R"("title" : "New" )"), std::string::npos);
    EXPECT_NE(enc_ws.value()->find(R"("gold":55)"), std::string::npos);

    // Nested extensions inside inventory objects, affects, enchants, and followers survive edits.
    InventoryBundleRecord inv;
    ObjectRecord item;
    item.prototype = domain_ids::ObjVnum { 100 };
    item.enchants.push_back({ 1, 1, 3 });
    inv.objects.push_back(item);
    inv.followers.emplace_back();
    const auto base_inv = encode_inventory(inv);
    ASSERT_TRUE(base_inv);
    std::string ext_inv = *base_inv.value();
    ext_inv.insert(ext_inv.find(R"("modifier":)"), R"("ext_aff":1,)");
    ext_inv.insert(ext_inv.find(R"("amount":)"), R"("ext_ench":2,)");
    ext_inv.insert(ext_inv.find(R"("timer":)"), R"("ext_obj":3,)");
    ext_inv.insert(ext_inv.find(R"("wimpy":)"), R"("ext_fol":4,)");
    const auto dec_ext = decode_inventory(ext_inv);
    ASSERT_TRUE(dec_ext);
    auto edited_ext = *dec_ext.value();
    edited_ext.gold = 88;
    edited_ext.objects[0].timer = 12;
    const auto enc_ext = encode_inventory(edited_ext);
    ASSERT_TRUE(enc_ext);
    EXPECT_NE(enc_ext.value()->find(R"("ext_aff":1,)"), std::string::npos);
    EXPECT_NE(enc_ext.value()->find(R"("ext_ench":2,)"), std::string::npos);
    EXPECT_NE(enc_ext.value()->find(R"("ext_obj":3,)"), std::string::npos);
    EXPECT_NE(enc_ext.value()->find(R"("ext_fol":4,)"), std::string::npos);
    EXPECT_NE(enc_ext.value()->find(R"("gold":88)"), std::string::npos);
    EXPECT_NE(enc_ext.value()->find(R"("timer":12)"), std::string::npos);

    // Leading-zero and "-0" rejection in canonical integer diffing, plus exact-bytes preservation
    // when an unchanged record decoded from "-0" is re-encoded.
    const std::string leading_zero = std::string(ext_inv).replace(
        ext_inv.find(R"("gold":0)"), 8, R"("gold":01)");
    EXPECT_FALSE(decode_inventory(leading_zero));
    std::string neg_zero = *base_inv.value();
    neg_zero.replace(neg_zero.find(R"("gold":0)"), 8, R"("gold":-0)");
    EXPECT_FALSE(detail::same_canonical_with_int_edits(neg_zero, *base_inv.value()));
    const auto decoded_neg_zero = decode_inventory(neg_zero);
    ASSERT_TRUE(decoded_neg_zero);
    const auto reencoded_neg_zero = encode_inventory(*decoded_neg_zero.value());
    ASSERT_TRUE(reencoded_neg_zero);
    EXPECT_EQ(*reencoded_neg_zero.value(), neg_zero);
}

TEST(PlayerCodec, PreservesBaseParityForEmptyColorsAppendOrderRefsSkillsAndEscapes)
{
    // Empty colors object is always emitted so base-written files hit the fast path.
    CharacterRecord empty_colors_ch;
    empty_colors_ch.name = "Hero";
    std::string direct_out;
    ASSERT_TRUE(detail::direct_encode(empty_colors_ch, direct_out));
    EXPECT_NE(direct_out.find(R"("colors":{})"), std::string::npos);
    const auto encoded_empty = encode_character(empty_colors_ch);
    ASSERT_TRUE(encoded_empty);
    EXPECT_EQ(*encoded_empty.value(), direct_out);

    // Newly appended members on DOM edit() are emitted alphabetically.
    std::string ext_src = *encoded_empty.value();
    const auto title_pos = ext_src.find(R"("title":)");
    ASSERT_NE(title_pos, ext_src.npos);
    ext_src.insert(title_pos, R"("ext":1,)");
    const auto decoded_ext = decode_character(ext_src);
    ASSERT_TRUE(decoded_ext);
    auto learned = *decoded_ext.value();
    std::size_t kick_slot = 0;
    std::size_t bash_slot = 0;
    ASSERT_TRUE(detail::lookup_skill_slot("kick", kick_slot));
    ASSERT_TRUE(detail::lookup_skill_slot("bash", bash_slot));
    learned.skills[kick_slot] = 10;
    learned.skills[bash_slot] = 20;
    const auto encoded_learned = encode_character(learned);
    ASSERT_TRUE(encoded_learned);
    const std::string expected_skills = R"("skills":{"bash":20,"kick":10})";
    EXPECT_NE(encoded_learned.value()->find(expected_skills), std::string::npos);

    // "-0" player refs decode to PersistentId{0u} on both direct and DOM paths.
    std::string owner_neg_zero = *encoded_empty.value();
    const auto owner_pos = owner_neg_zero.find(R"("owner":0)");
    ASSERT_NE(owner_pos, owner_neg_zero.npos);
    owner_neg_zero.replace(owner_pos, 9, R"("owner":-0)");
    const auto decoded_owner_direct = decode_character(owner_neg_zero);
    ASSERT_TRUE(decoded_owner_direct);
    const auto& direct_owner = decoded_owner_direct.value()->owner;
    ASSERT_TRUE(std::holds_alternative<domain_ids::PersistentId>(direct_owner));
    EXPECT_EQ(std::get<domain_ids::PersistentId>(direct_owner).value(), 0u);
    EXPECT_TRUE(encode_character(*decoded_owner_direct.value()));

    std::string owner_neg_zero_dom = owner_neg_zero;
    owner_neg_zero_dom.insert(owner_neg_zero_dom.find(R"("title":)"), R"("ext":1,)");
    const auto decoded_owner_dom = decode_character(owner_neg_zero_dom);
    ASSERT_TRUE(decoded_owner_dom);
    ASSERT_TRUE(std::holds_alternative<domain_ids::PersistentId>(decoded_owner_dom.value()->owner));
    EXPECT_EQ(std::get<domain_ids::PersistentId>(decoded_owner_dom.value()->owner).value(), 0u);
    EXPECT_TRUE(encode_character(*decoded_owner_dom.value()));

    InventoryBundleRecord inv;
    ObjectRecord item;
    item.prototype = domain_ids::ObjVnum { 100 };
    inv.objects.push_back(item);
    const auto base_inv = encode_inventory(inv);
    ASSERT_TRUE(base_inv);
    std::string loaded_neg_zero = *base_inv.value();
    const auto loaded_pos = loaded_neg_zero.find(R"("loaded_by":0)");
    ASSERT_NE(loaded_pos, loaded_neg_zero.npos);
    loaded_neg_zero.replace(loaded_pos, 13, R"("loaded_by":-0)");
    const auto decoded_inv_ref = decode_inventory(loaded_neg_zero);
    ASSERT_TRUE(decoded_inv_ref);
    ASSERT_TRUE(std::holds_alternative<domain_ids::PersistentId>(
        decoded_inv_ref.value()->objects[0].loaded_by));
    EXPECT_EQ(
        std::get<domain_ids::PersistentId>(decoded_inv_ref.value()->objects[0].loaded_by).value(),
        0u);
    EXPECT_TRUE(encode_inventory(*decoded_inv_ref.value()));

    // Zero-padded "skill_0200" rejected; valid high slot "skill_200" accepted.
    std::string bad_skill = *encoded_empty.value();
    bad_skill.replace(bad_skill.find(R"("skills":{})"), 11, R"("skills":{"skill_0200":5})");
    EXPECT_FALSE(decode_character(bad_skill));
    std::string good_skill = *encoded_empty.value();
    good_skill.replace(good_skill.find(R"("skills":{})"), 11, R"("skills":{"skill_200":5})");
    const auto decoded_high = decode_character(good_skill);
    ASSERT_TRUE(decoded_high);
    EXPECT_EQ(decoded_high.value()->skills[200], 5);

    // Form feed / vertical tab whitespace and unknown-field \u0000 match JsonReader.
    std::string ws_json = "\f\v" + *encoded_empty.value();
    const auto title_ws = ws_json.find(R"("title":)");
    ASSERT_NE(title_ws, ws_json.npos);
    ws_json.replace(title_ws, 8, "\"title\":\f\v");
    EXPECT_TRUE(decode_character(ws_json));

    std::string null_ext = *encoded_empty.value();
    null_ext.insert(null_ext.find(R"("title":)"), R"("ext":"a\u0000b",)");
    const auto decoded_null_ext = decode_character(null_ext);
    ASSERT_TRUE(decoded_null_ext);
    auto edited_null_ext = *decoded_null_ext.value();
    edited_null_ext.points.gold = 7;
    const auto encoded_null_ext = encode_character(edited_null_ext);
    ASSERT_TRUE(encoded_null_ext);
    EXPECT_NE(encoded_null_ext.value()->find(R"("ext":"a\u0000b",)"), std::string::npos);

    std::string null_name = *encoded_empty.value();
    null_name.replace(null_name.find(R"("Hero")"), 6, R"("He\u0000ro")");
    const auto decoded_null_name = decode_character(null_name);
    ASSERT_FALSE(decoded_null_name);
    EXPECT_EQ(*decoded_null_name.error(), CodecError::INVALID_RECORD);
}

TEST(PlayerCodec, DirectEncodeAndDecodeMatchDomForEveryCharacterField)
{
    auto dom_render = [](auto record) -> std::string {
        detail::Value document;
        EXPECT_TRUE(detail::schema({ document, true }, record));
        return detail::render(document) + "\n";
    };

    CharacterRecord baseline;
    baseline.name = "Parity";
    baseline.persistent_id = domain_ids::PersistentId { 7u };

    const auto check_case
        = [&](std::string_view label, const auto& mutate) -> void {
        SCOPED_TRACE(label);
        CharacterRecord candidate = baseline;
        mutate(candidate);
        std::string direct_json;
        ASSERT_TRUE(detail::direct_encode(candidate, direct_json));
        EXPECT_EQ(direct_json, dom_render(candidate));

        CharacterRecord direct_decoded;
        ASSERT_TRUE(detail::try_direct_decode(direct_json, direct_decoded));
        detail::Value document;
        ASSERT_TRUE(detail::parse_document(direct_json, document));
        CharacterRecord dom_decoded;
        ASSERT_TRUE(detail::schema({ document, false }, dom_decoded));
        EXPECT_EQ(dom_render(direct_decoded), dom_render(dom_decoded));
    };

    check_case("baseline_empty_colors", [](CharacterRecord&) -> void { });
    check_case("name_max_12", [](CharacterRecord& rec) -> void { rec.name = "TwelveCharsX"; });
    check_case("title_escapes",
        [](CharacterRecord& rec) -> void { rec.title = "a\"b\\c\t\n\x01" + std::string(10, 't'); });
    check_case("title_max_79", [](CharacterRecord& rec) -> void { rec.title = std::string(79, 'T'); });
    check_case("description_escapes", [](CharacterRecord& rec) -> void {
        rec.description = "line1\n\"quoted\"\t\\end\r\x01";
    });
    check_case("description_max_511",
        [](CharacterRecord& rec) -> void { rec.description = std::string(511, 'D'); });
    check_case("persistent_id_max",
        [](CharacterRecord& rec) -> void { rec.persistent_id = domain_ids::PersistentId { UINT64_MAX }; });
    check_case("race_bounds", [](CharacterRecord& rec) -> void { rec.race = 255; });
    check_case("sex_bounds", [](CharacterRecord& rec) -> void { rec.sex = 255; });
    check_case("bodytype_bounds", [](CharacterRecord& rec) -> void { rec.bodytype = 255; });
    check_case("language_bounds", [](CharacterRecord& rec) -> void { rec.language = 255; });
    check_case("hometown_min", [](CharacterRecord& rec) -> void { rec.hometown = -32768; });
    check_case("hometown_max", [](CharacterRecord& rec) -> void { rec.hometown = 32767; });
    check_case("weight_min", [](CharacterRecord& rec) -> void { rec.weight = INT32_MIN; });
    check_case("weight_max", [](CharacterRecord& rec) -> void { rec.weight = INT32_MAX; });
    check_case("height_min", [](CharacterRecord& rec) -> void { rec.height = INT32_MIN; });
    check_case("height_max", [](CharacterRecord& rec) -> void { rec.height = INT32_MAX; });
    check_case("level_max", [](CharacterRecord& rec) -> void { rec.level = 255; });
    check_case("alignment_min", [](CharacterRecord& rec) -> void { rec.alignment = INT32_MIN; });
    check_case("alignment_max", [](CharacterRecord& rec) -> void { rec.alignment = INT32_MAX; });
    check_case("mini_level", [](CharacterRecord& rec) -> void { rec.mini_level = INT32_MAX; });
    check_case(
        "max_mini_level", [](CharacterRecord& rec) -> void { rec.max_mini_level = INT32_MIN; });
    check_case(
        "spells_to_learn", [](CharacterRecord& rec) -> void { rec.spells_to_learn = INT32_MAX; });
    check_case("rerolls_max", [](CharacterRecord& rec) -> void { rec.rerolls = 255; });
    check_case("drunk", [](CharacterRecord& rec) -> void { rec.drunk = INT32_MIN; });
    check_case("full", [](CharacterRecord& rec) -> void { rec.full = INT32_MAX; });
    check_case("thirst", [](CharacterRecord& rec) -> void { rec.thirst = INT32_MIN; });
    check_case("birth_min", [](CharacterRecord& rec) -> void { rec.birth = INT32_MIN; });
    check_case("last_logon_max", [](CharacterRecord& rec) -> void { rec.last_logon = INT32_MAX; });
    check_case(
        "played_seconds", [](CharacterRecord& rec) -> void { rec.played_seconds = INT32_MAX; });
    check_case("retired_on", [](CharacterRecord& rec) -> void { rec.retired_on = INT32_MIN; });
    check_case(
        "raw_perception", [](CharacterRecord& rec) -> void { rec.raw_perception = INT32_MAX; });
    check_case("perception", [](CharacterRecord& rec) -> void { rec.perception = INT32_MIN; });
    check_case("load_room",
        [](CharacterRecord& rec) -> void { rec.load_room = domain_ids::RoomVnum { 32767 }; });
    check_case("wimp_level", [](CharacterRecord& rec) -> void { rec.wimp_level = INT32_MAX; });
    check_case("freeze_level_max", [](CharacterRecord& rec) -> void { rec.freeze_level = 255; });
    check_case("morale", [](CharacterRecord& rec) -> void { rec.morale = INT32_MIN; });
    check_case("owner_uint64",
        [](CharacterRecord& rec) -> void { rec.owner = domain_ids::PersistentId { UINT64_MAX }; });
    check_case("owner_historical",
        [](CharacterRecord& rec) -> void { rec.owner = static_cast<std::int64_t>(-42); });
    check_case(
        "leg_encumbrance", [](CharacterRecord& rec) -> void { rec.leg_encumbrance = INT32_MAX; });
    check_case("rp_flag", [](CharacterRecord& rec) -> void { rec.rp_flag = INT32_MIN; });
    check_case("will_teach_min", [](CharacterRecord& rec) -> void { rec.will_teach = INT32_MIN; });
    check_case("will_teach_max", [](CharacterRecord& rec) -> void { rec.will_teach = INT32_MAX; });
    check_case("tactics_min", [](CharacterRecord& rec) -> void { rec.tactics = 1; });
    check_case("tactics_max", [](CharacterRecord& rec) -> void { rec.tactics = 5; });
    check_case("shooting_min", [](CharacterRecord& rec) -> void { rec.shooting = 1; });
    check_case("shooting_max", [](CharacterRecord& rec) -> void { rec.shooting = 3; });
    check_case("casting_min", [](CharacterRecord& rec) -> void { rec.casting = 1; });
    check_case("casting_max", [](CharacterRecord& rec) -> void { rec.casting = 3; });
    check_case("two_handed_true", [](CharacterRecord& rec) -> void { rec.two_handed = true; });
    check_case("specialization_max", [](CharacterRecord& rec) -> void { rec.specialization = 19; });

    check_case("temp_abilities", [](CharacterRecord& rec) -> void {
        rec.temporary_abilities = { -128, 127, -128, 127, -128, 127, INT32_MIN, -32768, 32767 };
    });
    check_case("rolled_abilities", [](CharacterRecord& rec) -> void {
        rec.rolled_abilities = { 127, -128, 127, -128, 127, -128, INT32_MAX, 32767, -32768 };
    });
    check_case("points_bodypart_hit", [](CharacterRecord& rec) -> void {
        rec.points.bodypart_hit = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 255 };
    });
    check_case("points_gold", [](CharacterRecord& rec) -> void { rec.points.gold = INT32_MAX; });
    check_case(
        "points_experience", [](CharacterRecord& rec) -> void { rec.points.experience = INT32_MIN; });
    check_case("points_spirit", [](CharacterRecord& rec) -> void { rec.points.spirit = INT32_MAX; });
    check_case(
        "points_mana_regen", [](CharacterRecord& rec) -> void { rec.points.mana_regen = INT32_MIN; });
    check_case("points_health_regen",
        [](CharacterRecord& rec) -> void { rec.points.health_regen = INT32_MAX; });
    check_case(
        "points_move_regen", [](CharacterRecord& rec) -> void { rec.points.move_regen = INT32_MIN; });
    check_case("points_offense", [](CharacterRecord& rec) -> void { rec.points.offense = -32768; });
    check_case("points_damage", [](CharacterRecord& rec) -> void { rec.points.damage = 32767; });
    check_case(
        "points_energy_regen", [](CharacterRecord& rec) -> void { rec.points.energy_regen = -32768; });
    check_case("points_parry", [](CharacterRecord& rec) -> void { rec.points.parry = 32767; });
    check_case("points_dodge", [](CharacterRecord& rec) -> void { rec.points.dodge = -32768; });
    check_case(
        "points_encumbrance", [](CharacterRecord& rec) -> void { rec.points.encumbrance = 32767; });
    check_case(
        "points_willpower", [](CharacterRecord& rec) -> void { rec.points.willpower = -32768; });
    check_case(
        "points_spell_pen", [](CharacterRecord& rec) -> void { rec.points.spell_pen = 32767; });
    check_case(
        "points_spell_power", [](CharacterRecord& rec) -> void { rec.points.spell_power = -32768; });

    for (std::size_t prof_index = 0; prof_index < 4; ++prof_index) {
        check_case("profession_equal_" + std::to_string(prof_index),
            [prof_index](CharacterRecord& rec) -> void {
                rec.professions[prof_index] = { 12, 7, 7, INT32_MAX };
            });
        check_case("profession_zero_points_" + std::to_string(prof_index),
            [prof_index](CharacterRecord& rec) -> void {
                rec.professions[prof_index] = { 3, 0, 9, INT32_MIN };
            });
        check_case("profession_zero_coeff_" + std::to_string(prof_index),
            [prof_index](CharacterRecord& rec) -> void {
                rec.professions[prof_index] = { 4, 8, 0, 12345 };
            });
    }

    check_case("player_flags", [](CharacterRecord& rec) -> void {
        rec.player_flags = { "is_nchanged", "siteok", "was_kitted" };
    });
    check_case("preference_flags", [](CharacterRecord& rec) -> void {
        rec.preference_flags = { "brief", "color", "advanced_prompt" };
    });
    check_case("hide_flags", [](CharacterRecord& rec) -> void {
        rec.hide_flags = { "hiding_well", "snuck_in" };
    });
    check_case("color_mask_min", [](CharacterRecord& rec) -> void { rec.color_mask = INT32_MIN; });
    check_case("color_mask_max", [](CharacterRecord& rec) -> void { rec.color_mask = INT32_MAX; });
    check_case("colors_default", [](CharacterRecord& rec) -> void {
        rec.colors["narrate"] = { { "default", 0 }, { "default", 0 } };
    });
    check_case("colors_ansi16", [](CharacterRecord& rec) -> void {
        rec.colors["chat"] = { { "ansi16", 14 }, { "ansi16", 0 } };
    });
    check_case("colors_truecolor", [](CharacterRecord& rec) -> void {
        rec.colors["say"] = { { "truecolor", 11, 255, 128, 0 }, { "truecolor", 0, 0, 255, 64 } };
    });

    check_case("talks_all", [](CharacterRecord& rec) -> void { rec.talks = { 1, 128, 255 }; });
    check_case("skills_interleaved", [](CharacterRecord& rec) -> void {
        rec.skills[0] = 1;
        rec.skills[125] = 120;
        rec.skills[130] = 55;
        rec.skills[166] = 255;
    });

    check_case("affects_multiple", [](CharacterRecord& rec) -> void {
        CharacterRecord::Affect first;
        first.type = 255;
        first.duration = INT32_MIN;
        first.time_phase = 255;
        first.modifier = -32768;
        first.location = 32767;
        first.counter = -32768;
        first.effect_modifier = INT32_MAX;
        first.flags = { "detect_hidden", "flying" };
        CharacterRecord::Affect second;
        second.type = 0;
        second.duration = INT32_MAX;
        second.time_phase = 0;
        second.modifier = 32767;
        second.location = -32768;
        second.counter = 32767;
        second.effect_modifier = INT32_MIN;
        second.flags = { "hallucinate" };
        rec.affects = { first, second };
        rec.affected_flags = { "detect_hidden", "flying", "hallucinate" };
    });
}

TEST(PlayerCodec, DirectEncodeAndDecodeMatchDomForEveryInventoryField)
{
    auto dom_render = [](auto record) -> std::string {
        detail::Value document;
        EXPECT_TRUE(detail::schema({ document, true }, record));
        return detail::render(document) + "\n";
    };

    InventoryBundleRecord baseline;
    ObjectRecord base_item;
    base_item.prototype = domain_ids::ObjVnum { 100 };

    const auto check_case
        = [&](std::string_view label, const auto& mutate) -> void {
        SCOPED_TRACE(label);
        InventoryBundleRecord candidate = baseline;
        mutate(candidate);
        std::string direct_json;
        ASSERT_TRUE(detail::direct_encode(candidate, direct_json));
        EXPECT_EQ(direct_json, dom_render(candidate));

        InventoryBundleRecord direct_decoded;
        ASSERT_TRUE(detail::try_direct_decode(direct_json, direct_decoded));
        detail::Value document;
        ASSERT_TRUE(detail::parse_document(direct_json, document));
        InventoryBundleRecord dom_decoded;
        ASSERT_TRUE(detail::schema({ document, false }, dom_decoded));
        EXPECT_EQ(dom_render(direct_decoded), dom_render(dom_decoded));
        ASSERT_EQ(direct_decoded.objects.size(), dom_decoded.objects.size());
        for (std::size_t index = 0; index < direct_decoded.objects.size(); ++index) {
            EXPECT_EQ(direct_decoded.objects[index].source_element,
                dom_decoded.objects[index].source_element);
        }

        ASSERT_EQ(direct_decoded.aliases.size(), dom_decoded.aliases.size());
        for (std::size_t index = 0; index < direct_decoded.aliases.size(); ++index) {
            EXPECT_EQ(direct_decoded.aliases[index].source_element,
                dom_decoded.aliases[index].source_element);
        }

        ASSERT_EQ(direct_decoded.followers.size(), dom_decoded.followers.size());
        for (std::size_t index = 0; index < direct_decoded.followers.size(); ++index) {
            EXPECT_EQ(direct_decoded.followers[index].source_element,
                dom_decoded.followers[index].source_element);
        }
    };

    check_case("version_1", [](InventoryBundleRecord& rec) -> void { rec.schema_version = 1; });
    check_case("version_2", [](InventoryBundleRecord& rec) -> void { rec.schema_version = 2; });
    check_case("saved_at_min", [](InventoryBundleRecord& rec) -> void { rec.saved_at = INT32_MIN; });
    check_case("saved_at_max", [](InventoryBundleRecord& rec) -> void { rec.saved_at = INT32_MAX; });
    check_case("rent_code", [](InventoryBundleRecord& rec) -> void { rec.rent_code = INT32_MAX; });
    check_case("net_cost_per_hour",
        [](InventoryBundleRecord& rec) -> void { rec.net_cost_per_hour = INT32_MIN; });
    check_case("gold", [](InventoryBundleRecord& rec) -> void { rec.gold = INT32_MAX; });
    check_case("item_count", [](InventoryBundleRecord& rec) -> void { rec.item_count = INT32_MIN; });

    for (std::size_t spare_index = 0; spare_index < 3; ++spare_index) {
        check_case("spare_short_" + std::to_string(spare_index),
            [spare_index](InventoryBundleRecord& rec) -> void {
                rec.spare[spare_index] = -32768;
            });
    }

    for (std::size_t spare_index = 3; spare_index < 8; ++spare_index) {
        check_case("spare_int32_" + std::to_string(spare_index),
            [spare_index](InventoryBundleRecord& rec) -> void {
                rec.spare[spare_index] = INT32_MAX;
            });
    }

    check_case("board_points_bounds", [](InventoryBundleRecord& rec) -> void {
        for (std::size_t index = 0; index < rec.board_points.size(); ++index) {
            if (index % 2 == 0) {
                rec.board_points[index] = -32768;
            } else {
                rec.board_points[index] = 32767;
            }
        }
    });

    check_case("object_values_bounds", [&](InventoryBundleRecord& rec) -> void {
        auto item = base_item;
        item.values = { -32768, 32767, 0, -1, 1 };
        rec.objects.push_back(item);
    });
    check_case("object_flags_bit31", [&](InventoryBundleRecord& rec) -> void {
        auto item = base_item;
        item.extra_flags = 0x80000000u;
        item.bitvector = 0xFFFFFFFFu;
        rec.objects.push_back(item);
    });
    check_case("object_weight_timer_wear_version", [&](InventoryBundleRecord& rec) -> void {
        auto item = base_item;
        item.weight = INT32_MAX;
        item.timer = INT32_MIN;
        item.wear_position = -32768;
        item.version = INT32_MAX;
        rec.objects.push_back(item);
    });
    check_case("object_loaded_by_uint64", [&](InventoryBundleRecord& rec) -> void {
        auto item = base_item;
        item.loaded_by = domain_ids::PersistentId { UINT64_MAX };
        rec.objects.push_back(item);
    });
    check_case("object_loaded_by_historical", [&](InventoryBundleRecord& rec) -> void {
        auto item = base_item;
        item.loaded_by = static_cast<std::int64_t>(-9);
        rec.objects.push_back(item);
    });
    check_case("object_affects_bounds", [&](InventoryBundleRecord& rec) -> void {
        auto item = base_item;
        item.affects[0] = { 0, INT32_MIN, { } };
        item.affects[1] = { 255, INT32_MAX, { } };
        rec.objects.push_back(item);
    });
    check_case("object_enchants_max_4", [&](InventoryBundleRecord& rec) -> void {
        auto item = base_item;
        item.enchants = {
            { 1, 0, -32768, { } },
            { 1, 1, 32767, { } },
            { 1, 2, 0, { } },
            { 1, 0, 42, { } },
        };
        rec.objects.push_back(item);
    });
    check_case("aliases_bounds_and_escapes", [](InventoryBundleRecord& rec) -> void {
        rec.aliases.push_back({ "a", "look", { } });
        rec.aliases.push_back({ std::string(19, 'k'), "say \"hi\"\t\\\n\x01", { } });
    });
    check_case("follower_full", [&](InventoryBundleRecord& rec) -> void {
        auto item = base_item;
        item.extra_flags = 0x80000005u;
        item.enchants.push_back({ 1, 2, -7, { } });
        InventoryBundleRecord::Follower follower;
        follower.prototype = domain_ids::MobVnum { 4001 };
        follower.mount = domain_ids::MobVnum { 4002 };
        follower.wimpy = INT32_MIN;
        follower.experience = INT32_MAX;
        follower.flag_config = INT32_MIN;
        follower.spare1 = INT32_MAX;
        follower.spare2 = INT32_MIN;
        follower.objects.push_back(item);
        rec.followers.push_back(follower);
    });
}
} // namespace rots::persistence_codec
