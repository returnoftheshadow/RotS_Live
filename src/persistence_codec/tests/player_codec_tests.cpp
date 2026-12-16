#include "rots/persistence_codec/legacy_migration_adapter.h"
#include "rots/persistence_codec/player_codec.h"
#include <cstddef>
#include <cstdint>
#include <gtest/gtest.h>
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
} // namespace rots::persistence_codec
