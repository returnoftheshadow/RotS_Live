#include "../canonical_int_diff.h"
#include "../character_names.h"
#include "../character_schema_rules.h"
#include "../encode_path.h"
#include "../object_schema_rules.h"
#include "../schema.h"
#include "rots/persistence_codec/legacy_migration_adapter.h"
#include "rots/persistence_codec/player_codec.h"
#include <cstddef>
#include <cstdint>
#include <gtest/gtest.h>
#include <limits>
#include <string>
#include <string_view>
#include <type_traits>
#include <variant>
#include <vector>

namespace rots::persistence_codec {
using namespace persistence_dto;
namespace {
    // Returns the canonical text of record: its schema() rendering and a newline.
    template <class Record>
    std::string render_record(Record record)
    {
        detail::Value document;
        const bool encoded = detail::schema({ document, true }, record);
        EXPECT_TRUE(encoded);
        const std::string rendered = detail::render(document);
        return rendered + "\n";
    }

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
    // out_bytes must already reach offset + width.
    void write_little_endian(std::string& out_bytes, std::size_t offset, std::int32_t number,
        unsigned width = 4)
    {
        const auto pattern = static_cast<std::uint32_t>(number);
        for (unsigned index = 0; index < width; ++index) {
            out_bytes[offset + index] = static_cast<char>((pattern >> (index * 8)) & 255);
        }
    }

    // Returns valid_json with its first needle replaced by replacement. Fails the test when
    // valid_json has no needle.
    std::string replace_first(
        std::string_view valid_json, std::string_view needle, std::string_view replacement)
    {
        std::string mutated(valid_json);
        const std::size_t position = mutated.find(needle);
        EXPECT_NE(position, std::string::npos) << needle;
        if (position != std::string::npos) {
            mutated.replace(position, needle.size(), replacement);
        }

        return mutated;
    }

    // Decodes input through the public decoder for Record.
    template <class Record>
    Result<Record> decode_record(std::string_view input)
    {
        if constexpr (std::is_same_v<Record, CharacterRecord>) {
            return decode_character(input);
        } else {
            return decode_inventory(input);
        }
    }

    // Encodes record through the public encoder for Record.
    template <class Record>
    Result<std::string> encode_record(const Record& record)
    {
        if constexpr (std::is_same_v<Record, CharacterRecord>) {
            return encode_character(record);
        } else {
            return encode_inventory(record);
        }
    }

    // Expects record to save as text that holds expected_text and loads back as an equal record.
    template <class Record>
    void expect_saves_and_reloads(const Record& record, std::string_view expected_text)
    {
        const Result<std::string> saved = encode_record(record);
        ASSERT_TRUE(saved);
        EXPECT_NE(saved.value()->find(expected_text), std::string::npos)
            << expected_text << "\nis missing from\n"
            << *saved.value();
        const Result<Record> loaded = decode_record<Record>(*saved.value());
        ASSERT_TRUE(loaded);
        Record reloaded = *loaded.value();
        // Without its source the record is written out again field by field.
        reloaded.source_json.clear();
        const Result<std::string> saved_again = encode_record(reloaded);
        ASSERT_TRUE(saved_again);
        EXPECT_EQ(*saved_again.value(), *saved.value());
    }

    // Expects decoding to accept valid_json and to refuse it once its first needle is replaced by
    // replacement.
    template <class Record>
    void expect_decode_rejected(std::string_view valid_json, std::string_view label,
        std::string_view needle, std::string_view replacement)
    {
        SCOPED_TRACE(label);
        const std::string mutated = replace_first(valid_json, needle, replacement);
        EXPECT_TRUE(decode_record<Record>(valid_json));
        EXPECT_FALSE(decode_record<Record>(mutated));
    }

    // One decode-side bound: the canonical text to find and the out-of-range text to put there.
    struct DecodeBound {
        std::string_view label; // Names the case in failure messages.
        std::string_view needle; // Canonical text to replace.
        std::string_view replacement; // Text that decoding must refuse.
    };
} // namespace

TEST(PlayerCodec, RetainsAllBitsOfPlayerIdentity)
{
    for (const std::uint64_t number :
        { 32768ULL, 2147483648ULL, 9223372036854775808ULL, 18446744073709551615ULL }) {
        SCOPED_TRACE(number);
        CharacterRecord character;
        character.name = "Aux";
        character.persistent_id = domain_ids::PersistentId { number };
        const Result<std::string> encoded = encode_character(character);
        ASSERT_TRUE(encoded);
        const Result<CharacterRecord> decoded = decode_character(*encoded.value());
        ASSERT_TRUE(decoded) << *encoded.value();
        EXPECT_EQ(decoded.value()->persistent_id, character.persistent_id);
        const Result<std::string> rewritten = encode_character(*decoded.value());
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
    const Result<AccountRecord> parsed = decode_account(source);
    ASSERT_TRUE(parsed);
    AccountRecord account = *parsed.value();
    EXPECT_EQ(account.normalized_email, "a+b@example.org");
    EXPECT_EQ(account.account_name, "case");
    ASSERT_EQ(account.character_links.size(), 1u);
    EXPECT_EQ(account.character_links.front().character_path, "aux.character.json");
    EXPECT_EQ(account.preference_flags, 1u);
    EXPECT_EQ(account.password_hash, "a");
    const Result<std::string> unchanged = encode_account(account);
    ASSERT_TRUE(unchanged);
    EXPECT_EQ(*unchanged.value(), source);
    account.blocked = true;
    std::string expected = source;
    const std::size_t blocked_position = expected.find("false");
    expected.replace(blocked_position, 5, "true");
    const Result<std::string> changed = encode_account(account);
    ASSERT_TRUE(changed);
    EXPECT_EQ(*changed.value(), expected);
}

TEST(PlayerCodec, KeepsOriginalShortLinksWhenCompletingAnIncompleteRoster)
{
    const Result<AccountRecord> decoded = decode_account(R"({"version":1,"account_name":"abc","characters":["a","b"],"character_links":[{"character_name":"a"}]})");
    ASSERT_TRUE(decoded);
    AccountRecord edited = *decoded.value();
    ASSERT_EQ(edited.character_links.size(), 2u);
    edited.blocked = true;
    const Result<std::string> saved = encode_account(edited);
    ASSERT_TRUE(saved);
    EXPECT_NE(saved.value()->find(R"("character_links":[{"character_name":"a"}])"),
        std::string::npos);
}

TEST(PlayerCodec, KeepsInferredPathsWhenALinkedCharacterIsRenamed)
{
    const Result<AccountRecord> source = decode_account(R"({"version":1,"account_name":"abc","characters":["aux"],"character_links":[{"character_name":"aux"}]})");
    ASSERT_TRUE(source);
    AccountRecord edited = *source.value();
    edited.characters.front() = "hero";
    edited.character_links.front().character_name = "hero";
    const Result<std::string> saved = encode_account(edited);
    ASSERT_TRUE(saved);
    const Result<AccountRecord> restored = decode_account(*saved.value());
    ASSERT_TRUE(restored);
    ASSERT_EQ(restored.value()->character_links.size(), 1u);
    const AccountRecord::Link& link = restored.value()->character_links.front();
    EXPECT_EQ(link.character_name, "hero");
    EXPECT_EQ(link.character_path, "aux.character.json");
    EXPECT_EQ(link.object_path, "aux.objects.json");
    EXPECT_EQ(link.exploits_path, "aux.exploits.json");
}

TEST(PlayerCodec, EditsPreferenceBitsByNameRegardlessOfOrderAndUnrecognizedFlags)
{
    for (const char* flags : { R"(["compact","brief"])",
             R"(["f\u0075ture","compact","holylight","brief","compact"])" }) {
        SCOPED_TRACE(flags);
        const Result<AccountRecord> input = decode_account(
            std::string(R"({"version":1,"account_name":"abc","preferences":{"flags":)") + flags
            + "}}");
        ASSERT_TRUE(input);
        AccountRecord account = *input.value();
        ASSERT_EQ(account.preference_flags, 3u);
        account.preference_flags = 1;
        const Result<std::string> saved = encode_account(account);
        ASSERT_TRUE(saved);
        const Result<AccountRecord> reread = decode_account(*saved.value());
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
    ObjectRecord& bundle_item = bundle.objects.emplace_back();
    bundle_item.enchants.push_back({ 1, 1, 3 });
    const Result<std::string> encoded = encode_inventory(bundle);
    ASSERT_TRUE(encoded);
    std::string source = *encoded.value();
    // Valid both as an affect and as an enchantment.
    const std::string shared = R"({"location":1,"modifier":2,"type":"ob","align":"good","amount":3})";
    for (const char* key : { R"("affects":[)", R"("enchants":[)" }) {
        SCOPED_TRACE(key);
        const std::size_t array = source.find(key);
        ASSERT_NE(array, source.npos);
        const std::size_t start = source.find('{', array);
        ASSERT_NE(start, source.npos);
        const std::size_t finish = source.find('}', start);
        source.replace(start, finish + 1 - start, shared);
    }
    const Result<InventoryBundleRecord> decoded = decode_inventory(source);
    ASSERT_TRUE(decoded);
    InventoryBundleRecord edited = *decoded.value();
    edited.objects.front().enchants.front().amount = 4;
    const Result<std::string> saved = encode_inventory(edited);
    ASSERT_TRUE(saved);
    const std::size_t amount_position = source.rfind(R"("amount":3)");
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
        const Result<std::string> encoded = encode_inventory(bundle);
        ASSERT_TRUE(encoded);
        std::string source = *encoded.value();
        const std::size_t position = source.find(R"("timer":)");
        ASSERT_NE(position, source.npos);
        source.insert(position, R"("extension" : [42],)");
        const Result<InventoryBundleRecord> decoded = decode_inventory(source);
        ASSERT_TRUE(decoded);
        InventoryBundleRecord edited = *decoded.value();
        if (!existing) {
            edited.followers.emplace_back();
        }
        edited.followers.front().objects.swap(edited.objects);
        edited.followers.front().objects.front().timer = 17;
        const Result<std::string> saved = encode_inventory(edited);
        ASSERT_TRUE(saved);
        EXPECT_NE(saved.value()->find(R"("extension" : [42])"), std::string::npos);
        const Result<InventoryBundleRecord> reread = decode_inventory(*saved.value());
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
    const Result<std::string> encoded = encode_character(character);
    ASSERT_TRUE(encoded);
    std::string source = *encoded.value();
    const std::size_t position = source.find(R"("mob":{)");
    ASSERT_NE(position, source.npos);
    source.replace(position, 7, R"("reserved_15":{"extra":42,)");
    const Result<CharacterRecord> parsed = decode_character(source);
    ASSERT_TRUE(parsed);
    CharacterRecord edited = *parsed.value();
    ASSERT_EQ(edited.colors.count("mob"), 1u);
    EXPECT_EQ(edited.colors.count("reserved_15"), 0u);
    EXPECT_EQ(edited.colors.at("mob").foreground.value, 4);
    const Result<std::string> unchanged = encode_character(edited);
    ASSERT_TRUE(unchanged);
    EXPECT_EQ(*unchanged.value(), source);
    edited.colors.at("mob").foreground.value = 8;
    const Result<std::string> changed = encode_character(edited);
    ASSERT_TRUE(changed);
    EXPECT_NE(changed.value()->find(R"("reserved_15":{"extra":42)"), source.npos);
    EXPECT_EQ(changed.value()->find(R"("mob":)"), source.npos);
    const Result<CharacterRecord> reloaded = decode_character(*changed.value());
    ASSERT_TRUE(reloaded);
    ASSERT_EQ(reloaded.value()->colors.count("mob"), 1u);
    EXPECT_EQ(reloaded.value()->colors.at("mob").foreground.value, 8);
    edited.source_json.clear();
    const Result<std::string> fresh = encode_character(edited);
    ASSERT_TRUE(fresh);
    EXPECT_NE(fresh.value()->find(R"("mob":)"), source.npos);
    EXPECT_EQ(fresh.value()->find("reserved_15"), source.npos);
}

TEST(PlayerCodec, RetainsLegacyNumericAccountColorsWithoutRelaxingCharacterColors)
{
    const std::string source = R"({"version":1,"account_name":"abc","preferences":{"colors":{"reserved_15":4,"chat":15,"say":{"foreground":{"mode":"ansi16","value":15}}}}})";
    const Result<AccountRecord> parsed = decode_account(source);
    ASSERT_TRUE(parsed);
    AccountRecord account = *parsed.value();
    ASSERT_EQ(account.colors.count("mob"), 1u);
    EXPECT_EQ(account.colors.at("mob").foreground.value, 4);
    EXPECT_EQ(account.colors.at("chat").foreground.value, 15);
    EXPECT_EQ(account.colors.at("say").foreground.value, 0);
    const Result<std::string> unchanged = encode_account(account);
    ASSERT_TRUE(unchanged);
    EXPECT_EQ(*unchanged.value(), source);
    account.colors.erase("mob");
    const Result<std::string> saved = encode_account(account);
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
    const Result<AccountRecord> parsed = decode_account(R"({"version":1,"account_name":"abc","preferences":{"colors":{"chat":{"future":42,"foreground":{"mode":"ansi16","value":4,"other":5}}}}})");
    ASSERT_TRUE(parsed);
    AccountRecord edited = *parsed.value();
    edited.colors.at("chat").foreground.value = 15;
    EXPECT_FALSE(encode_account(edited));
    edited.colors.at("chat").foreground.value = 6;
    const Result<std::string> changed = encode_account(edited);
    ASSERT_TRUE(changed);
    EXPECT_NE(changed.value()->find(R"("future":42)"), std::string::npos);
    EXPECT_NE(changed.value()->find(R"("other":5)"), std::string::npos);
}

TEST(PlayerCodec, PreservesNumericAccountByteValuesAcrossFreshAndRetainedSaves)
{
    const std::string source = R"({"version":1,"account_name":"abc","preferences":{"colors":{"chat":-1,"say":255}}})";
    const Result<AccountRecord> parsed = decode_account(source);
    ASSERT_TRUE(parsed);
    AccountRecord account = *parsed.value();
    EXPECT_EQ(account.colors.at("chat").foreground.value, 255);
    EXPECT_EQ(account.colors.at("say").foreground.value, 255);
    const Result<std::string> unchanged = encode_account(account);
    ASSERT_TRUE(unchanged);
    EXPECT_EQ(*unchanged.value(), source);
    account.source_json.clear();
    const Result<std::string> fresh = encode_account(account);
    ASSERT_TRUE(fresh);
    const Result<AccountRecord> reloaded = decode_account(*fresh.value());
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
    const Result<ExploitHistory> parsed = decode_exploits(source);
    ASSERT_TRUE(parsed);
    ExploitHistory history = *parsed.value();
    ASSERT_EQ(history.entries.size(), 2u);
    EXPECT_EQ(history.entries.front().type, 7);
    EXPECT_EQ(referenced_id(history.entries.front().victim), 0u);
    EXPECT_EQ(history.entries.back().type, 0);
    EXPECT_TRUE(history.entries.back().time_text.empty());
    const Result<std::string> unchanged = encode_exploits(history);
    ASSERT_TRUE(unchanged);
    EXPECT_EQ(*unchanged.value(), source);
    ExploitEntry latest;
    latest.type = 23;
    history.entries.insert(history.entries.begin(), latest);
    const Result<std::string> saved = encode_exploits(history);
    ASSERT_TRUE(saved);
    EXPECT_NE(saved.value()->find(R"({"type":7,"future":42},{})"), source.npos);
    const Result<ExploitHistory> reloaded = decode_exploits(*saved.value());
    ASSERT_TRUE(reloaded);
    ASSERT_EQ(reloaded.value()->entries.size(), 3u);
    EXPECT_EQ(reloaded.value()->entries[0].type, 23);
    EXPECT_EQ(reloaded.value()->entries[1].type, 7);
    EXPECT_EQ(reloaded.value()->entries[2].type, 0);
    const Result<ExploitHistory> empty = decode_exploits("{}");
    ASSERT_TRUE(empty);
    ExploitHistory initial = *empty.value();
    initial.entries.push_back(latest);
    const Result<std::string> first = encode_exploits(initial);
    ASSERT_TRUE(first);
    const Result<ExploitHistory> created = decode_exploits(*first.value());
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
    const Result<std::string> canonical = encode_character(character);
    ASSERT_TRUE(canonical);
    std::string input = *canonical.value();
    const std::size_t level_position = input.find(R"("level":0)");
    input.insert(level_position, R"("unrecognized":[7, 8],  )");
    const Result<CharacterRecord> parsed = decode_character(input);
    ASSERT_TRUE(parsed);
    CharacterRecord copy = *parsed.value();
    EXPECT_EQ(copy.skills[255], 220);
    EXPECT_EQ(copy.talks[0], 7);
    EXPECT_EQ(copy.colors.at("say").foreground.blue, 255);
    copy.points.gold = 714;
    const Result<std::string> changed = encode_character(copy);
    ASSERT_TRUE(changed);
    const std::size_t gold_position = input.find(R"("gold":0)");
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
    const Result<std::string> saved = encode_character(character);
    ASSERT_TRUE(saved);
    std::string source = *saved.value();
    const std::size_t position = source.find(R"("mystic":)");
    ASSERT_NE(position, source.npos);
    source.insert(position, R"("cleric":{"level":9},)");
    EXPECT_FALSE(decode_character(source));
}

TEST(PlayerCodec, ResolvesOneSharedSkillKeyToTheLowestSlotAndRefusesLossyWrites)
{
    CharacterRecord character;
    character.name = "Aux";
    character.skills[125] = 7;
    const Result<std::string> saved = encode_character(character);
    ASSERT_TRUE(saved);
    std::string source = *saved.value();
    const std::size_t position = source.find(R"("trash":7)");
    ASSERT_NE(position, source.npos);
    const Result<CharacterRecord> parsed = decode_character(source);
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
    const Result<std::string> saved = encode_character(player);
    ASSERT_TRUE(saved);
    ASSERT_TRUE(decode_character(*saved.value()));
    for (const char* number : { "2147483647", "-2147483648" }) {
        SCOPED_TRACE(number);
        std::string source = *saved.value();
        const std::size_t position = source.find(number);
        ASSERT_NE(position, source.npos);
        // Raises the last digit, one past the limit.
        const std::size_t number_length = std::string_view(number).size();
        ++source[position + number_length - 1];
        EXPECT_FALSE(decode_character(source));
    }
    --player.color_mask;
    EXPECT_FALSE(encode_character(player));
    ++player.color_mask;
    ++player.will_teach;
    EXPECT_FALSE(encode_character(player));
    player.will_teach = 0;
    const std::int64_t overflow = static_cast<std::int64_t>(INT32_MAX) + 1;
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
    BankVaultRecord::Slot& slot = vault.slots.emplace_back();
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
    const Result<std::string> saved = encode_inventory(inventory);
    ASSERT_TRUE(saved);
    --inventory.saved_at;
    EXPECT_FALSE(encode_inventory(inventory));
    inventory.saved_at = static_cast<std::int64_t>(INT32_MAX) + 1;
    EXPECT_FALSE(encode_inventory(inventory));
    for (const char* field : { R"("extra_flags":)", R"("time":)" }) {
        SCOPED_TRACE(field);
        std::string source = *saved.value();
        const std::size_t position = source.find(field);
        ASSERT_NE(position, source.npos);
        // Drops the minus sign, so INT32_MIN becomes out of range.
        const std::size_t field_length = std::string_view(field).size();
        source.erase(position + field_length, 1);
        EXPECT_FALSE(decode_inventory(source));
    }
}

TEST(PlayerCodec, RefusesBinaryTerminatorsInNativeInventoryRecords)
{
    InventoryBundleRecord inventory;
    inventory.aliases.push_back({ "look", "say hi" });
    inventory.objects.emplace_back().prototype = domain_ids::ObjVnum { 51 };
    InventoryBundleRecord::Follower& follower = inventory.followers.emplace_back();
    follower.prototype = domain_ids::MobVnum { 52 };
    follower.objects.emplace_back().prototype = domain_ids::ObjVnum { 53 };
    const Result<std::string> saved = encode_inventory(inventory);
    ASSERT_TRUE(saved);
    for (const std::string_view token : { R"("look")", R"("say hi")", "51", "52", "53" }) {
        std::string source = *saved.value();
        const std::size_t position = source.find(token);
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
    BankVaultRecord::Slot& vault_slot = vault.slots.emplace_back();
    ObjectRecord& item = vault_slot.objects.emplace_back();
    item.values[4] = -65432;
    const Result<std::string> saved = encode_vault(vault);
    ASSERT_TRUE(saved);
    const Result<BankVaultRecord> loaded = decode_vault(*saved.value());
    ASSERT_TRUE(loaded);
    ASSERT_EQ(loaded.value()->slots.size(), 1u);
    ASSERT_EQ(loaded.value()->slots.front().objects.size(), 1u);
    EXPECT_EQ(loaded.value()->slots.front().objects.front().values[4], -65432);
    InventoryBundleRecord inventory;
    inventory.objects.push_back(item);
    EXPECT_FALSE(encode_inventory(inventory));
    InventoryBundleRecord::Follower& follower = inventory.followers.emplace_back();
    follower.objects.swap(inventory.objects);
    EXPECT_FALSE(encode_inventory(inventory));
}

TEST(PlayerCodec, ReadsVersionOneEquipmentAndValidatesFollowerAndVaultContents)
{
    InventoryBundleRecord inventory;
    inventory.schema_version = 1;
    ObjectRecord& item = inventory.objects.emplace_back();
    item.extra_flags = 0x80000000u;
    item.values[4] = -999;
    InventoryBundleRecord::Follower& follower = inventory.followers.emplace_back();
    follower.objects.push_back(item);
    inventory.board_points[21] = -17;
    const Result<std::string> text = encode_inventory(inventory);
    ASSERT_TRUE(text);
    EXPECT_NE(text.value()->find("-2147483648"), std::string::npos);
    const Result<InventoryBundleRecord> parsed = decode_inventory(*text.value());
    ASSERT_TRUE(parsed);
    EXPECT_EQ(parsed.value()->schema_version, 1u);
    ASSERT_EQ(parsed.value()->followers.size(), 1u);
    ASSERT_EQ(parsed.value()->followers.front().objects.size(), 1u);
    EXPECT_EQ(parsed.value()->followers.front().objects.front().extra_flags, 0x80000000u);
    EXPECT_EQ(parsed.value()->board_points.back(), -17);
    inventory.followers.front().objects.front().affects.clear();
    EXPECT_FALSE(encode_inventory(inventory));
    BankVaultRecord vault;
    BankVaultRecord::Slot& slot = vault.slots.emplace_back();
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
    const Result<ExploitHistory> decoded = decode_exploits(input);
    ASSERT_TRUE(decoded);
    ExploitHistory history = *decoded.value();
    ASSERT_EQ(history.entries.size(), 1u);
    EXPECT_EQ(std::get<std::int64_t>(history.entries.front().victim), -1);
    ExploitEntry latest;
    latest.victim = domain_ids::PersistentId { UINT64_MAX };
    history.entries.insert(history.entries.begin(), latest);
    const Result<std::string> changed = encode_exploits(history);
    ASSERT_TRUE(changed);
    const std::size_t array_start = input.find('[');
    const std::string_view preserved_tail = std::string_view(input).substr(array_start + 1);
    const std::size_t preserved_position = changed.value()->find(preserved_tail);
    EXPECT_NE(preserved_position, std::string::npos);
    const Result<ExploitHistory> parsed = decode_exploits(*changed.value());
    ASSERT_TRUE(parsed);
    ASSERT_EQ(parsed.value()->entries.size(), 2u);
    const ExploitEntry& newest = parsed.value()->entries.front();
    EXPECT_EQ(std::get<domain_ids::PersistentId>(newest.victim).value(), UINT64_MAX);
    std::string overflow = *changed.value();
    const std::size_t identifier_position = overflow.find("18446744073709551615");
    overflow.replace(identifier_position, 20, "18446744073709551616");
    EXPECT_FALSE(decode_exploits(overflow));
}

TEST(PlayerCodec, ReadsSplitLegacyHostsAcrossTheFieldWidthBoundaryOnlyAfterHost)
{
    const std::string header = "#player\nversion     1\nname        Aux\nidnum       65000\n";
    for (const int length : { 11, 12, 13 }) {
        const std::string suffix = std::string(length, 'a') + "\nlevel       34\nend";
        EXPECT_FALSE(LegacyMigrationAdapter::player(header + suffix)) << length;
        const Result<CharacterRecord> player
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
    const Result<CharacterRecord> parsed = LegacyMigrationAdapter::player(input);
    ASSERT_TRUE(parsed);
    EXPECT_EQ(parsed.value()->description, "one\r\ntwo");
    EXPECT_EQ(parsed.value()->tactics, 3);
    EXPECT_EQ(parsed.value()->casting, 2);
    EXPECT_EQ(parsed.value()->preference_flags, std::vector<std::string> { "advanced_prompt" });
    EXPECT_EQ(parsed.value()->affected_flags, std::vector<std::string> { "hide" });
    for (std::size_t length = 0; length < input.size(); ++length) {
        const std::string_view truncated = std::string_view(input).substr(0, length);
        const Result<CharacterRecord> truncated_result = LegacyMigrationAdapter::player(truncated);
        EXPECT_FALSE(truncated_result) << length;
    }

    for (const std::string_view suffix : { "skills      256 1\nend", "description \nbroken\nend",
             "idnum       1\nend", "end\ntrailing" }) {
        SCOPED_TRACE(suffix);
        const std::string candidate = header + std::string(suffix);
        EXPECT_FALSE(LegacyMigrationAdapter::player(candidate));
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
        const std::string_view truncated = std::string_view(bytes).substr(0, length);
        const bool is_accepted = static_cast<bool>(LegacyMigrationAdapter::inventory(truncated));
        // A save may end right after the empty keyword that closes the aliases.
        EXPECT_EQ(is_accepted, length == follower) << length;
    }

    const Result<InventoryBundleRecord> parsed = LegacyMigrationAdapter::inventory(bytes);
    ASSERT_TRUE(parsed);
    const InventoryBundleRecord& record = *parsed.value();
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
    std::string empty_command = bytes;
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
        const std::string_view truncated = std::string_view(bytes).substr(0, length);
        const Result<ExploitHistory> truncated_result = LegacyMigrationAdapter::exploits(truncated);
        EXPECT_FALSE(truncated_result) << length;
    }

    const Result<ExploitHistory> result = LegacyMigrationAdapter::exploits(bytes);
    ASSERT_TRUE(result);
    ASSERT_EQ(result.value()->entries.size(), 1u);
    const ExploitEntry& entry = result.value()->entries.front();
    EXPECT_EQ(std::get<std::int64_t>(entry.victim), -32768);
    EXPECT_EQ(entry.victim_name.size(), 29u);
    EXPECT_EQ(entry.victim_level, 8000);
    EXPECT_EQ(entry.detail, -99);
}

TEST(PlayerCodec, KeepsLegacyPathSpellingAndUnknownSiblingsAcrossRosterEdits)
{
    const std::string source = R"({"version":1,"account_name":"abc","last_played_character":"aux","password_hash":"\u0061", "character_links":[{"character_name":"aux","player_path":"old","extension":22}],"preferences":{"future": [1, 2]}})";
    const Result<AccountRecord> decoded = decode_account(source);
    ASSERT_TRUE(decoded);
    AccountRecord account = *decoded.value();
    ASSERT_EQ(account.character_links.size(), 1u);
    account.character_links[0].character_path = "new";
    const Result<std::string> changed = encode_account(account);
    ASSERT_TRUE(changed);
    std::string expected = source;
    const std::size_t path_position = expected.find("old");
    expected.replace(path_position, 3, "new");
    EXPECT_EQ(*changed.value(), expected);
    EXPECT_TRUE(decode_account(*changed.value()));
    account.last_played_character.clear();
    account.character_links.push_back({ "hero", "", "", "" });
    const Result<std::string> resized = encode_account(account);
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
    const Result<InventoryBundleRecord> parsed = LegacyMigrationAdapter::inventory(bytes);
    ASSERT_TRUE(parsed);
    EXPECT_EQ(parsed.value()->schema_version, 1u);
    ASSERT_EQ(parsed.value()->objects.size(), 2u);
    EXPECT_EQ(parsed.value()->objects.front().prototype.value(), 31);
    EXPECT_EQ(parsed.value()->objects.back().prototype.value(), 76543);
}

TEST(PlayerCodec, RejectsLegacyColorsWhoseSavedPaletteWouldChangeOnReload)
{
    const std::string header = "#player\nversion     1\nname        Aux\nidnum       65533\n";
    for (const char* conflict : { "colorfg     1 2 4 255 255 255\n",
             "color_mask  27\ncolorfg     1 2 4 11 22 33\n",
             "color_mask  27\ncolorfg     1 1 4 0 0 0\n" }) {
        SCOPED_TRACE(conflict);
        EXPECT_FALSE(LegacyMigrationAdapter::player(header + conflict + "end\n"));
    }
    EXPECT_TRUE(LegacyMigrationAdapter::player(header + "colorfg     1 2 14 255 255 255\nend\n"));
}

TEST(PlayerCodec, ReadsLegacyResetColorsAsAnsiAndIgnoresRetiredBankGold)
{
    const Result<CharacterRecord> parsed = LegacyMigrationAdapter::player(
        "#player\nversion     1\nname        Aux\nidnum       65533\n"
        "bank_gold   500\ncolor_mask  3\ncolorfg     1 2 4 11 22 33\nend\n");
    ASSERT_TRUE(parsed);
    const ColorSettings& colors = parsed.value()->colors;
    EXPECT_EQ(colors.size(), 16u);
    EXPECT_EQ(colors.at("narrate").foreground.value, 3);
    EXPECT_EQ(colors.at("chat").foreground.green, 22);
    EXPECT_EQ(colors.at("mob").foreground.mode, "ansi16");
    EXPECT_EQ(colors.at("mob").foreground.value, 0);
    EXPECT_EQ(parsed.value()->points.gold, 0);
}

TEST(PlayerCodec, CarriesOnlySurvivingExtensionsAcrossRemovalAndEdits)
{
    const Result<AccountRecord> input = decode_account(R"({"version":1,"account_name":"abc","characters":["Aux","Hero"],"character_links":[{"character_name":"aux","extra":1},{"character_name":"hero","extra":2}]})");
    ASSERT_TRUE(input);
    AccountRecord account = *input.value();
    account.characters.erase(account.characters.begin());
    account.character_links.erase(account.character_links.begin());
    account.character_links.front().object_path = "folder/hero.objects.json";
    const Result<std::string> saved = encode_account(account);
    ASSERT_TRUE(saved);
    EXPECT_EQ(saved.value()->find(R"("extra":1)"), std::string::npos);
    EXPECT_NE(saved.value()->find(R"("extra":2)"), std::string::npos);
    EXPECT_NE(saved.value()->find(R"("Hero")"), std::string::npos);
    EXPECT_TRUE(decode_account(*saved.value()));
}

TEST(PlayerCodec, ValidatesKnownChannelFieldsEvenWhenTheModeDoesNotUseThem)
{
    for (const char* channel : { R"({"mode":"default","value":"oops"})",
             R"({"mode":"ansi16","value":4,"g":true})", R"({"mode":"future","r":[]})" }) {
        const std::string source = std::string(R"({"version":1,"account_name":"abc",)")
            + R"("preferences":{"colors":{"chat":{"foreground":)" + channel + "}}}}";
        EXPECT_FALSE(decode_account(source)) << channel;
    }
    CharacterRecord character;
    character.name = "Aux";
    character.colors["chat"] = { };
    const Result<std::string> saved = encode_character(character);
    ASSERT_TRUE(saved);
    std::string source = *saved.value();
    const std::size_t position = source.find(R"("mode":"default")");
    ASSERT_NE(position, source.npos);
    source.insert(position, R"("value":"oops",)");
    EXPECT_FALSE(decode_character(source));
}

TEST(PlayerCodec, DropsUnnamedLegacyPlayerAndPreferenceBits)
{
    const Result<CharacterRecord> player = LegacyMigrationAdapter::player(
        "#player\nversion     1\nname        Aux\nidnum       65000\n"
        "act         4194308\npref        65\nend");
    ASSERT_TRUE(player);
    EXPECT_EQ(player.value()->player_flags, std::vector<std::string> { "frozen" });
    EXPECT_EQ(player.value()->preference_flags, std::vector<std::string> { "brief" });
}

TEST(PlayerCodec, ReadsNumericResetsImplicitFallbacksAndUnknownColorModes)
{
    const Result<AccountRecord> input = decode_account(R"({"version":1,"account_name":"abc","preferences":{"colors":{"future":9,"say":0,"chat":{"background":{"mode":"truecolor","r":255,"g":0,"b":0}},"magic":{"foreground":{"mode":"future"}}}}})");
    ASSERT_TRUE(input);
    const ColorSettings& colors = input.value()->colors;
    EXPECT_EQ(colors.size(), 3u);
    EXPECT_EQ(colors.at("say").foreground.mode, "ansi16");
    EXPECT_EQ(colors.at("chat").background.mode, "truecolor");
    EXPECT_GT(colors.at("chat").background.value, 0);
    EXPECT_EQ(colors.at("magic").foreground.mode, "default");
}

TEST(PlayerCodec, KeepsOriginalSpellingsWhenAddingTheFirstSharedFlagOrEditingRepeatedNumbers)
{
    const Result<AccountRecord> source = decode_account(R"({"version":1,"account_name":"abc","preferences":{"flags":[ "f\u0075ture",  "holylight" ]}})");
    ASSERT_TRUE(source);
    AccountRecord account = *source.value();
    account.preference_flags = 1;
    const Result<std::string> saved = encode_account(account);
    ASSERT_TRUE(saved);
    EXPECT_NE(saved.value()->find(R"([ "f\u0075ture",  "holylight","brief" ])"), std::string::npos);

    const Result<std::string> initial = encode_inventory({ });
    ASSERT_TRUE(initial);
    std::string bytes = *initial.value();
    const std::size_t position = bytes.find(R"("board_points":[0,0,)");
    ASSERT_NE(position, bytes.npos);
    const std::size_t array_start = bytes.find('[', position);
    bytes.insert(array_start + 1, "-");
    const Result<InventoryBundleRecord> inventory = decode_inventory(bytes);
    ASSERT_TRUE(inventory);
    InventoryBundleRecord edited = *inventory.value();
    edited.board_points.front() = 1;
    const std::size_t negative_zero = bytes.find("-0", position);
    bytes.replace(negative_zero, 2, "1");
    const Result<std::string> written = encode_inventory(edited);
    ASSERT_TRUE(written);
    EXPECT_EQ(*written.value(), bytes);
}

TEST(PlayerCodec, KeepsInferredFallbackWhenEditingRgbOrSwitchingToAnsi)
{
    // Expects an edit saved over the source to decode to the same record as a fresh save of it.
    const auto expect_edits_match_fresh_saves
        = [](auto record, auto encode, auto decode) -> void {
        ColorValue& foreground = record.colors["chat"].foreground;
        foreground.mode = "truecolor";
        foreground.red = 255;
        const Result<std::string> initial = encode(record);
        ASSERT_TRUE(initial);
        std::string source = *initial.value();
        constexpr std::string_view ZERO_VALUE = R"(,"value":0)";
        const std::size_t position = source.find(ZERO_VALUE);
        ASSERT_NE(position, source.npos);
        source.erase(position, ZERO_VALUE.size());
        const Result<decltype(record)> decoded = decode(source);
        ASSERT_TRUE(decoded);
        for (const bool ansi : { true, false }) {
            SCOPED_TRACE(ansi);
            decltype(record) edited = *decoded.value();
            ColorValue& color = edited.colors.at("chat").foreground;
            ASSERT_GT(color.value, 0);
            if (ansi) {
                color.mode = "ansi16";
            } else {
                color.red = 0;
                color.blue = 255;
            }
            const Result<std::string> saved = encode(edited);
            ASSERT_TRUE(saved);
            edited.source_json.clear();
            const Result<std::string> fresh = encode(edited);
            ASSERT_TRUE(fresh);
            const Result<decltype(record)> restored = decode(*saved.value());
            ASSERT_TRUE(restored);
            decltype(record) copy = *restored.value();
            copy.source_json.clear();
            const Result<std::string> rebuilt = encode(copy);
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
    const Result<std::string> saved = encode_character(player);
    ASSERT_TRUE(saved);
    const Result<CharacterRecord> restored = decode_character(*saved.value());
    ASSERT_TRUE(restored);
    const std::uint64_t owner_id = referenced_id(restored.value()->owner);
    EXPECT_EQ(owner_id, UINT64_MAX);
    InventoryBundleRecord inventory;
    inventory.objects.emplace_back().loaded_by = domain_ids::PersistentId { UINT64_MAX };
    inventory.objects.emplace_back().loaded_by = std::int64_t { -1 };
    const Result<std::string> encoded = encode_inventory(inventory);
    ASSERT_TRUE(encoded);
    const Result<InventoryBundleRecord> decoded = decode_inventory(*encoded.value());
    ASSERT_TRUE(decoded);
    ASSERT_EQ(decoded.value()->objects.size(), 2u);
    const std::uint64_t loaded_by_id = referenced_id(decoded.value()->objects.front().loaded_by);
    EXPECT_EQ(loaded_by_id, UINT64_MAX);
    EXPECT_EQ(std::get<std::int64_t>(decoded.value()->objects.back().loaded_by), -1);
    inventory.board_points[0] = 32768;
    EXPECT_FALSE(encode_inventory(inventory));
    inventory.board_points[0] = 0;
    inventory.objects.front().values[0] = -32769;
    EXPECT_FALSE(encode_inventory(inventory));
}

TEST(PlayerCodec, SavesStayCanonicalAndPreserveExtensions)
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
    const Result<std::string> fresh_character = encode_character(character);
    ASSERT_TRUE(fresh_character);
    ASSERT_FALSE(fresh_character.value()->empty());
    EXPECT_EQ(fresh_character.value()->back(), '\n');
    constexpr std::string_view EXPECTED_SAY = R"("say":{"background":{"mode":"default"},)"
                                              R"("foreground":{"b":50,"g":100,"mode":"truecolor",)"
                                              R"("r":200,"value":)";
    EXPECT_NE(fresh_character.value()->find(EXPECTED_SAY), std::string::npos);

    // Source JSON without trailing newline must not gain one on encode.
    std::string no_newline = *fresh_character.value();
    no_newline.pop_back();
    const Result<CharacterRecord> decoded_no_newline = decode_character(no_newline);
    ASSERT_TRUE(decoded_no_newline);
    CharacterRecord edited_no_newline = *decoded_no_newline.value();
    const Result<std::string> unchanged_no_newline = encode_character(edited_no_newline);
    ASSERT_TRUE(unchanged_no_newline);
    EXPECT_EQ(*unchanged_no_newline.value(), no_newline);
    edited_no_newline.points.gold = 99;
    const Result<std::string> changed_no_newline = encode_character(edited_no_newline);
    ASSERT_TRUE(changed_no_newline);
    EXPECT_NE(changed_no_newline.value()->back(), '\n');
    EXPECT_NE(changed_no_newline.value()->find(R"("gold":99)"), std::string::npos);

    // Canonical source JSON with trailing newline produces identical bytes after edit.
    const Result<CharacterRecord> decoded_character = decode_character(*fresh_character.value());
    ASSERT_TRUE(decoded_character);
    CharacterRecord edited_character = *decoded_character.value();
    edited_character.points.gold = 1234;
    const Result<std::string> reencoded_character = encode_character(edited_character);
    ASSERT_TRUE(reencoded_character);
    edited_character.source_json.clear();
    const Result<std::string> fresh_edited_character = encode_character(edited_character);
    ASSERT_TRUE(fresh_edited_character);
    EXPECT_EQ(*reencoded_character.value(), *fresh_edited_character.value());

    // Unknown extension fields on character and inventory survive edits byte-for-byte.
    InventoryBundleRecord inventory;
    ObjectRecord item;
    item.prototype = domain_ids::ObjVnum { 1234 };
    item.extra_flags = 0x80000001u;
    item.bitvector = 0x80000002u;
    item.enchants.push_back({ 1, 2, 5 });
    inventory.objects.push_back(item);
    inventory.aliases.push_back({ "k", "kill orc" });
    InventoryBundleRecord::Follower& follower = inventory.followers.emplace_back();
    follower.objects.push_back(item);
    const Result<std::string> fresh_inventory = encode_inventory(inventory);
    ASSERT_TRUE(fresh_inventory);
    EXPECT_NE(fresh_inventory.value()->find(R"("extra_flags":-2147483647)"), std::string::npos);
    EXPECT_NE(fresh_inventory.value()->find(R"("bitvector":-2147483646)"), std::string::npos);

    std::string extended_inventory = *fresh_inventory.value();
    const std::size_t rent_position = extended_inventory.find(R"("rent":)");
    ASSERT_NE(rent_position, extended_inventory.npos);
    extended_inventory.insert(rent_position, R"("ext_root":{"keep":true},)");
    const Result<InventoryBundleRecord> decoded_extended = decode_inventory(extended_inventory);
    ASSERT_TRUE(decoded_extended);
    InventoryBundleRecord edited_extended = *decoded_extended.value();
    edited_extended.gold = 777;
    const Result<std::string> reencoded_extended = encode_inventory(edited_extended);
    ASSERT_TRUE(reencoded_extended);
    EXPECT_NE(reencoded_extended.value()->find(R"("ext_root":{"keep":true},)"), std::string::npos);
    EXPECT_NE(reencoded_extended.value()->find(R"("gold":777)"), std::string::npos);
    EXPECT_EQ(reencoded_extended.value()->back(), '\n');
}

TEST(PlayerCodec, WritesWholeDocumentsWithSortedKeysAndReloadsThem)
{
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
    constexpr std::string_view EXPECTED_CHARACTER
        = R"({"abilities":{"rolled":{"con":0,"dex":0,"hit":0,"intel":0,"lea":0,"mana":0,"move":0,)"
          R"("str":0,"wil":0},"temporary":{"con":0,"dex":0,"hit":0,"intel":0,"lea":0,"mana":0,)"
          R"("move":0,"str":0,"wil":0}},"affects":[{"counter":0,"duration":0,"effect_modifier":0,)"
          R"("flags":["flying","hallucinate"],"location":0,"modifier":0,"time_phase":0,"type":7}],)"
          R"("character_name":"Hero","color_mask":2147483647,"colors":{"narrate":{"background":)"
          R"({"mode":"default"},"foreground":{"mode":"ansi16","value":6}},"say":{"background":)"
          R"({"mode":"ansi16","value":0},"foreground":{"b":120,"g":200,"mode":"truecolor","r":220,)"
          R"("value":11}}},"conditions":{"drunk":0,"full":0,"thirst":0},"description":)"
          R"("Line1\nLine2","flags":{"affected":["flying","hallucinate"],"hide":[],"player":)"
          R"(["siteok"],"preferences":["brief","advanced_prompt"]},"identity":{"bodytype":0,)"
          R"("height":0,"hometown":0,"idnum":18446744073709551615,"language":0,"race":0,"sex":0,)"
          R"("weight":0},"perception":{"current":0,"raw":0},"points":{"bodypart_hit":)"
          R"([0,0,0,0,0,0,0,0,0,0,0],"damage":0,"dodge":0,"encumbrance":0,"energy_regen":0,)"
          R"("experience":0,"gold":0,"health_regen":0,"mana_regen":0,"move_regen":0,"ob":0,)"
          R"("parry":0,"spell_pen":0,"spell_power":0,"spirit":0,"willpower":0},"professions":)"
          R"({"mage":{"coeff":0,"experience":0,"level":0,"points":0},"mystic":{"coeff":0,)"
          R"("experience":0,"level":0,"points":0},"ranger":{"coeff":0,"experience":0,"level":0,)"
          R"("points":0},"warrior":{"coeff":0,"experience":0,"level":0,"points":0}},"progression":)"
          R"({"alignment":0,"level":0,"max_mini_level":0,"mini_level":0,"rerolls":0,)"
          R"("spells_to_learn":0},"schema_version":1,"skills":{"slashing":85,"trash":42},"state":)"
          R"({"casting":2,"freeze_level":0,"leg_encumbrance":0,"load_room":-1,"morale":0,"owner":)"
          R"(9223372036854775807,"rp_flag":0,"shooting":2,"specialization":0,"tactics":3,)"
          R"("two_handed":false,"will_teach":0,"wimp_level":0},"talks":{"animal_language":10,)"
          R"("orcish_language":75},"timers":{"birth":-2147483648,"last_logon":0,"played_seconds":0,)"
          R"("retired_on":0},"title":"of \"Arda\"\t\\"})"
          "\n";
    const Result<std::string> saved_character = encode_character(character);
    ASSERT_TRUE(saved_character);
    EXPECT_EQ(*saved_character.value(), EXPECTED_CHARACTER);
    expect_saves_and_reloads(character, EXPECTED_CHARACTER);
    const Result<CharacterRecord> loaded_character = decode_character(EXPECTED_CHARACTER);
    ASSERT_TRUE(loaded_character);
    EXPECT_EQ(loaded_character.value()->source_json, EXPECTED_CHARACTER);
    EXPECT_EQ(loaded_character.value()->affects[0].source_element,
        R"({"counter":0,"duration":0,"effect_modifier":0,"flags":["flying","hallucinate"],)"
        R"("location":0,"modifier":0,"time_phase":0,"type":7})");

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
    InventoryBundleRecord::Follower& follower = inventory.followers.emplace_back();
    follower.objects.push_back(item);
    const std::string expected_enchantment = R"({"align":"evil","amount":-5,"type":"ob"})";
    const std::string expected_item
        = R"({"affects":[{"location":0,"modifier":0},{"location":0,"modifier":0}],"bitvector":-1,)"
          R"("enchants":[)"
        + expected_enchantment
        + R"(],"extra_flags":-2147483648,"item_number":1234,"loaded_by":18446744073709551615,)"
          R"("timer":0,"values":[-1,0,5,10,32767],"version":0,"wear_pos":0,"weight":0})";
    const std::string expected_alias = R"({"command":"kill \"orc\"\n","keyword":"k"})";
    const std::string expected_follower
        = R"({"exp":0,"flag_config":0,"fol_vnum":0,"mount_vnum":0,"objects":[)" + expected_item
        + R"(],"spare1":0,"spare2":0,"wimpy":0})";
    const std::string expected_inventory = R"({"aliases":[)" + expected_alias
        + R"(],"board_points":[0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0],"followers":[)"
        + expected_follower + R"(],"objects":[)" + expected_item
        + R"(],"rent":{"gold":999,"net_cost_per_hour":0,"nitems":0,"rentcode":0,"spare0":0,)"
          R"("spare1":0,"spare2":0,"spare3":0,"spare4":0,"spare5":0,"spare6":0,"spare7":0,)"
          R"("time":-2147483648},"version":2})"
          "\n";
    const Result<std::string> saved_inventory = encode_inventory(inventory);
    ASSERT_TRUE(saved_inventory);
    EXPECT_EQ(*saved_inventory.value(), expected_inventory);
    expect_saves_and_reloads(inventory, expected_inventory);
    const Result<InventoryBundleRecord> loaded_inventory = decode_inventory(expected_inventory);
    ASSERT_TRUE(loaded_inventory);
    const InventoryBundleRecord& reloaded = *loaded_inventory.value();
    EXPECT_EQ(reloaded.source_json, expected_inventory);
    EXPECT_EQ(reloaded.objects[0].source_element, expected_item);
    EXPECT_EQ(reloaded.objects[0].affects[0].source_element, R"({"location":0,"modifier":0})");
    EXPECT_EQ(reloaded.objects[0].enchants[0].source_element, expected_enchantment);
    EXPECT_EQ(reloaded.aliases[0].source_element, expected_alias);
    EXPECT_EQ(reloaded.followers[0].source_element, expected_follower);
    EXPECT_EQ(reloaded.followers[0].objects[0].source_element, expected_item);
}

TEST(PlayerCodec, AcceptsEveryLimitAndRefusesValuesOnePastIt)
{
    CharacterRecord base_character;
    base_character.name = "Sweep";
    base_character.persistent_id = domain_ids::PersistentId { 123u };
    expect_saves_and_reloads(base_character, R"("character_name":"Sweep")");

    CharacterRecord boundary = base_character;
    boundary.title = std::string(detail::TITLE_LIMIT - 1, 'T');
    boundary.description = std::string(detail::DESCRIPTION_LIMIT - 1, 'D');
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
    expect_saves_and_reloads(boundary, R"("title":")" + boundary.title + R"("})");
    expect_saves_and_reloads(boundary, R"("description":")" + boundary.description + R"(",)");

    // Encoding refuses a value one past a bound.
    CharacterRecord bad_title = base_character;
    bad_title.title = std::string(detail::TITLE_LIMIT, 'T');
    EXPECT_FALSE(encode_character(bad_title));
    CharacterRecord bad_description = base_character;
    bad_description.description = std::string(detail::DESCRIPTION_LIMIT, 'D');
    EXPECT_FALSE(encode_character(bad_description));
    CharacterRecord bad_race = base_character;
    bad_race.race = 256;
    EXPECT_FALSE(encode_character(bad_race));
    CharacterRecord bad_hometown = base_character;
    bad_hometown.hometown = 32768;
    EXPECT_FALSE(encode_character(bad_hometown));
    CharacterRecord bad_tactics = base_character;
    bad_tactics.tactics = 6;
    EXPECT_FALSE(encode_character(bad_tactics));
    CharacterRecord bad_specialization = base_character;
    bad_specialization.specialization = 20;
    EXPECT_FALSE(encode_character(bad_specialization));
    CharacterRecord bad_strength = base_character;
    bad_strength.temporary_abilities.strength = -129;
    EXPECT_FALSE(encode_character(bad_strength));
    CharacterRecord bad_mana = base_character;
    bad_mana.temporary_abilities.mana = 32768;
    EXPECT_FALSE(encode_character(bad_mana));
    CharacterRecord bad_flags = base_character;
    bad_flags.affected_flags = { "shield" };
    EXPECT_FALSE(encode_character(bad_flags));

    // Decoding refuses the same values, so every loaded record can be saved.
    const Result<std::string> valid_character = encode_character(base_character);
    ASSERT_TRUE(valid_character);
    const std::string& valid_character_json = *valid_character.value();
    const auto expect_character_decode_rejected = [&](std::string_view label,
                                                      std::string_view needle,
                                                      std::string_view replacement) -> void {
        expect_decode_rejected<CharacterRecord>(valid_character_json, label, needle, replacement);
    };

    expect_character_decode_rejected("name_13", R"("Sweep")", R"("ThirteenChars")");
    const std::string long_title = std::string(detail::TITLE_LIMIT, 'T');
    expect_character_decode_rejected(
        "title_80", R"("title":"")", "\"title\":\"" + long_title + "\"");
    const std::string long_description = std::string(detail::DESCRIPTION_LIMIT, 'D');
    expect_character_decode_rejected(
        "desc_512", R"("description":"")", "\"description\":\"" + long_description + "\"");
    expect_character_decode_rejected("race_neg", R"("race":0)", R"("race":-1)");
    expect_character_decode_rejected("race_256", R"("race":0)", R"("race":256)");
    expect_character_decode_rejected("tactics_0", R"("tactics":3)", R"("tactics":0)");
    expect_character_decode_rejected("tactics_6", R"("tactics":3)", R"("tactics":6)");
    expect_character_decode_rejected("shooting_0", R"("shooting":2)", R"("shooting":0)");
    expect_character_decode_rejected("shooting_4", R"("shooting":2)", R"("shooting":4)");
    expect_character_decode_rejected("casting_0", R"("casting":2)", R"("casting":0)");
    expect_character_decode_rejected("casting_4", R"("casting":2)", R"("casting":4)");
    expect_character_decode_rejected(
        "specialization_neg", R"("specialization":0)", R"("specialization":-1)");
    expect_character_decode_rejected(
        "specialization_20", R"("specialization":0)", R"("specialization":20)");
    expect_character_decode_rejected("str_neg129", R"("str":0)", R"("str":-129)");
    expect_character_decode_rejected("str_128", R"("str":0)", R"("str":128)");
    expect_character_decode_rejected("mana_neg32769", R"("mana":0)", R"("mana":-32769)");
    expect_character_decode_rejected("mana_32768", R"("mana":0)", R"("mana":32768)");
    expect_character_decode_rejected(
        "bodypart_neg", R"("bodypart_hit":[0,)", R"("bodypart_hit":[-1,)");
    expect_character_decode_rejected(
        "bodypart_256", R"("bodypart_hit":[0,)", R"("bodypart_hit":[256,)");
    expect_character_decode_rejected("damage_32768", R"("damage":0)", R"("damage":32768)");
    expect_character_decode_rejected("damage_neg32769", R"("damage":0)", R"("damage":-32769)");
    expect_character_decode_rejected(
        "color_ansi_15", R"("colors":{})", R"("colors":{"say":{"foreground":{"mode":"ansi16","value":15}}})");
    expect_character_decode_rejected(
        "color_rgb_256", R"("colors":{})", R"("colors":{"say":{"foreground":{"b":0,"g":0,"mode":"truecolor","r":256,"value":1}}})");
    expect_character_decode_rejected("skill_neg", R"("skills":{})", R"("skills":{"bash":-1})");
    expect_character_decode_rejected("skill_256", R"("skills":{})", R"("skills":{"bash":256})");
    expect_character_decode_rejected(
        "talk_256", R"("talks":{})", R"("talks":{"human_language":256})");

    constexpr DecodeBound CHARACTER_BOUNDS[] = {
        { "sex_neg", R"("sex":0)", R"("sex":-1)" },
        { "sex_256", R"("sex":0)", R"("sex":256)" },
        { "bodytype_256", R"("bodytype":0)", R"("bodytype":256)" },
        { "language_256", R"("language":0)", R"("language":256)" },
        { "level_256", R"("level":0,"max_mini_level")", R"("level":256,"max_mini_level")" },
        { "rerolls_256", R"("rerolls":0)", R"("rerolls":256)" },
        { "freeze_level_256", R"("freeze_level":0)", R"("freeze_level":256)" },
        { "hometown_32768", R"("hometown":0)", R"("hometown":32768)" },
        { "hometown_neg32769", R"("hometown":0)", R"("hometown":-32769)" },
        { "color_mask_2147483648", R"("color_mask":0)", R"("color_mask":2147483648)" },
        { "will_teach_neg2147483649", R"("will_teach":0)", R"("will_teach":-2147483649)" },
        { "lea_128", R"("lea":0)", R"("lea":128)" },
        { "intel_neg129", R"("intel":0)", R"("intel":-129)" },
        { "wil_128", R"("wil":0)", R"("wil":128)" },
        { "dex_neg129", R"("dex":0)", R"("dex":-129)" },
        { "con_128", R"("con":0)", R"("con":128)" },
        { "move_32768", R"("move":0)", R"("move":32768)" },
        { "move_neg32769", R"("move":0)", R"("move":-32769)" },
        { "ob_32768", R"("ob":0)", R"("ob":32768)" },
        { "energy_regen_neg32769", R"("energy_regen":0)", R"("energy_regen":-32769)" },
        { "parry_32768", R"("parry":0)", R"("parry":32768)" },
        { "dodge_neg32769", R"("dodge":0)", R"("dodge":-32769)" },
        { "encumbrance_32768", R"("encumbrance":0)", R"("encumbrance":32768)" },
        { "willpower_neg32769", R"("willpower":0)", R"("willpower":-32769)" },
        { "spell_pen_32768", R"("spell_pen":0)", R"("spell_pen":32768)" },
        { "spell_power_neg32769", R"("spell_power":0)", R"("spell_power":-32769)" },
        { "profession_points_coeff_mismatch",
            R"("mage":{"coeff":0,"experience":0,"level":0,"points":0})",
            R"("mage":{"coeff":5,"experience":0,"level":0,"points":6})" },
        { "profession_experience_2147483648", R"("mage":{"coeff":0,"experience":0,)",
            R"("mage":{"coeff":0,"experience":2147483648,)" },
        { "owner_below_int64", R"("owner":0)", R"("owner":-9223372036854775809)" },
    };
    for (const DecodeBound& bound : CHARACTER_BOUNDS) {
        expect_character_decode_rejected(bound.label, bound.needle, bound.replacement);
    }

    // Affect fields and the affected-mask consistency need a character that has an affect.
    CharacterRecord affected_character = base_character;
    affected_character.affects.emplace_back().type = 1;
    affected_character.affects.front().flags = { "flying" };
    affected_character.affected_flags = { "flying" };
    const Result<std::string> saved_affected_character = encode_character(affected_character);
    ASSERT_TRUE(saved_affected_character);
    const std::string& affected_character_json = *saved_affected_character.value();
    constexpr DecodeBound AFFECT_BOUNDS[] = {
        { "affect_time_phase_256", R"("time_phase":0)", R"("time_phase":256)" },
        { "affect_time_phase_neg", R"("time_phase":0)", R"("time_phase":-1)" },
        { "affect_type_256", R"("type":1)", R"("type":256)" },
        { "affect_type_neg", R"("type":1)", R"("type":-1)" },
        { "affect_modifier_32768", R"("modifier":0)", R"("modifier":32768)" },
        { "affect_location_neg32769", R"("location":0)", R"("location":-32769)" },
        { "affect_counter_32768", R"("counter":0)", R"("counter":32768)" },
        { "affect_unknown_flag", R"("flags":["flying"])", R"("flags":["no_such_flag"])" },
        { "affected_mask_missing", R"("affected":["flying"])", R"("affected":[])" },
        { "affected_mask_extra", R"("affected":["flying"])",
            R"("affected":["flying","hallucinate"])" },
    };
    for (const DecodeBound& bound : AFFECT_BOUNDS) {
        expect_decode_rejected<CharacterRecord>(
            affected_character_json, bound.label, bound.needle, bound.replacement);
    }

    InventoryBundleRecord bad_end_item;
    bad_end_item.objects.emplace_back().prototype = domain_ids::ObjVnum { -17 };
    EXPECT_FALSE(encode_inventory(bad_end_item));
    InventoryBundleRecord bad_value;
    bad_value.objects.emplace_back().values[0] = 32768;
    EXPECT_FALSE(encode_inventory(bad_value));
    InventoryBundleRecord bad_alias;
    bad_alias.aliases.push_back({ std::string(detail::MAX_ALIAS_KEYWORD_LENGTH + 1, 'a'), "look" });
    EXPECT_FALSE(encode_inventory(bad_alias));
    InventoryBundleRecord bad_enchants;
    ObjectRecord& over_enchanted = bad_enchants.objects.emplace_back();
    for (int count = 0; count < 5; ++count) {
        over_enchanted.enchants.push_back({ 1, 0, 1 });
    }

    EXPECT_FALSE(encode_inventory(bad_enchants));

    InventoryBundleRecord valid_inventory;
    ObjectRecord valid_item;
    valid_item.prototype = domain_ids::ObjVnum { 100 };
    valid_item.enchants.push_back({ 1, 0, 5 });
    valid_inventory.objects.push_back(valid_item);
    valid_inventory.aliases.push_back({ "k", "look" });
    valid_inventory.followers.emplace_back().prototype = domain_ids::MobVnum { 4001 };
    const Result<std::string> saved_inventory = encode_inventory(valid_inventory);
    ASSERT_TRUE(saved_inventory);
    const std::string& valid_inventory_json = *saved_inventory.value();
    const auto expect_inventory_decode_rejected =
        [&](std::string_view label, std::string_view needle, std::string_view replacement) -> void {
        expect_decode_rejected<InventoryBundleRecord>(
            valid_inventory_json, label, needle, replacement);
    };

    expect_inventory_decode_rejected("version_0", R"("version":2)", R"("version":0)");
    expect_inventory_decode_rejected("version_3", R"("version":2)", R"("version":3)");
    expect_inventory_decode_rejected("spare0_32768", R"("spare0":0)", R"("spare0":32768)");
    expect_inventory_decode_rejected(
        "board_32768", R"("board_points":[0,)", R"("board_points":[32768,)");
    expect_inventory_decode_rejected("obj_value_32768", R"("values":[0,)", R"("values":[32768,)");
    expect_inventory_decode_rejected("obj_wear_32768", R"("wear_pos":0)", R"("wear_pos":32768)");
    expect_inventory_decode_rejected(
        "obj_aff_loc_256", R"("location":0)", R"("location":256)");
    expect_inventory_decode_rejected("obj_aff_loc_neg", R"("location":0)", R"("location":-1)");
    expect_inventory_decode_rejected("enchant_amount_32768", R"("amount":5)", R"("amount":32768)");
    expect_inventory_decode_rejected(
        "enchant_align_bad", R"("align":"neutral")", R"("align":"chaotic")");
    expect_inventory_decode_rejected("alias_empty_keyword", R"("keyword":"k")", R"("keyword":"")");

    // MAX_ENCHANTMENTS added elements and the fixture's own enchantment make one too many.
    std::string five_enchants = R"("enchants":[)";
    for (std::size_t added = 0; added < detail::MAX_ENCHANTMENTS; ++added) {
        five_enchants += R"({"align":"neutral","amount":1,"type":"ob"},)";
    }
    five_enchants += "{";
    constexpr DecodeBound INVENTORY_BOUNDS[] = {
        { "follower_end_record", R"("fol_vnum":4001)", R"("fol_vnum":-17)" },
        { "object_end_record", R"("item_number":100)", R"("item_number":-17)" },
        { "object_value_neg32769", R"("values":[0,)", R"("values":[-32769,)" },
        { "object_wear_neg32769", R"("wear_pos":0)", R"("wear_pos":-32769)" },
        { "spare2_neg32769", R"("spare2":0,"spare3")", R"("spare2":-32769,"spare3")" },
        { "board_neg32769", R"("board_points":[0,)", R"("board_points":[-32769,)" },
        { "loaded_by_below_int64", R"("loaded_by":0)", R"("loaded_by":-9223372036854775809)" },
        { "time_2147483648", R"("time":0)", R"("time":2147483648)" },
    };
    for (const DecodeBound& bound : INVENTORY_BOUNDS) {
        expect_inventory_decode_rejected(bound.label, bound.needle, bound.replacement);
    }

    expect_inventory_decode_rejected("enchant_count_5", R"("enchants":[{)", five_enchants);
}

TEST(PlayerCodec, CanonicalIntEditKeysAcceptTheFullInt32Range)
{
    CharacterRecord character;
    character.name = "Soundness";
    character.persistent_id = domain_ids::PersistentId { 90u };
    character.affects.emplace_back().type = 1;
    character.professions[0] = { 10, 5, 5, 100 };
    const Result<std::string> base_character_json = encode_character(character);
    ASSERT_TRUE(base_character_json);

    InventoryBundleRecord inventory;
    ObjectRecord inventory_item;
    inventory_item.prototype = domain_ids::ObjVnum { 100 };
    inventory_item.enchants.push_back({ 1, 0, 7 });
    inventory.objects.push_back(inventory_item);
    inventory.aliases.push_back({ "k", "kill orc" });
    InventoryBundleRecord::Follower& follower = inventory.followers.emplace_back();
    follower.prototype = domain_ids::MobVnum { 4001 };
    follower.objects.push_back(inventory_item);
    const Result<std::string> base_inventory_json = encode_inventory(inventory);
    ASSERT_TRUE(base_inventory_json);

    const auto is_integer_char = [](char character) -> bool {
        return character == '-' || (character >= '0' && character <= '9');
    };
    const auto replace_all_int_values
        = [&](std::string_view json, std::string_view key, std::string_view replacement)
        -> std::pair<std::string, std::size_t> {
        std::string result(json);
        const std::string needle = "\"" + std::string(key) + "\":";
        std::size_t matches = 0;
        std::size_t search_from = 0;
        while (true) {
            const std::size_t position = result.find(needle, search_from);
            if (position == std::string::npos) {
                break;
            }

            const std::size_t value_start = position + needle.size();
            std::size_t value_end = value_start;
            while (value_end < result.size() && is_integer_char(result[value_end])) {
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
        for (std::size_t fixture_index = 0; fixture_index < std::size(fixtures); ++fixture_index) {
            const std::string& base_json = *fixtures[fixture_index];
            const auto [min_json, min_hits] = replace_all_int_values(base_json, key, min_text);
            const auto [max_json, max_hits] = replace_all_int_values(base_json, key, max_text);
            total_occurrences += min_hits;
            if (min_hits == 0) {
                continue;
            }

            ASSERT_EQ(min_hits, max_hits);
            detail::Value min_document;
            detail::Value max_document;
            ASSERT_TRUE(detail::parse_document(min_json, min_document)) << key;
            ASSERT_TRUE(detail::parse_document(max_json, max_document)) << key;
            if (fixture_index == 0) {
                CharacterRecord min_record;
                CharacterRecord max_record;
                EXPECT_TRUE(detail::schema({ min_document, false }, min_record))
                    << "Character INT32_MIN failed for key " << key;
                EXPECT_TRUE(detail::schema({ max_document, false }, max_record))
                    << "Character INT32_MAX failed for key " << key;
            } else {
                InventoryBundleRecord min_record;
                InventoryBundleRecord max_record;
                EXPECT_TRUE(detail::schema({ min_document, false }, min_record))
                    << "Inventory INT32_MIN failed for key " << key;
                EXPECT_TRUE(detail::schema({ max_document, false }, max_record))
                    << "Inventory INT32_MAX failed for key " << key;
            }
        }

        EXPECT_GT(total_occurrences, 0u) << "Unused CANONICAL_INT_EDIT_KEYS entry: " << key;
    }
}

TEST(PlayerCodec, DepthLimitAndNestedExtensionsSurviveAndEscapesMatchBase)
{
    const auto make_nested = [](unsigned containers, std::string_view leaf) -> std::string {
        return std::string(containers, '[') + std::string(leaf) + std::string(containers, ']');
    };
    const std::string nested_47 = make_nested(47, "1");
    const std::string depth_48 = R"({"unknown":)" + nested_47 + "}";
    const std::string nested_48 = make_nested(48, "1");
    const std::string depth_49 = R"({"unknown":)" + nested_48 + "}";
    detail::Value parsed_depth;
    EXPECT_TRUE(detail::parse_document(depth_48, parsed_depth));
    parsed_depth = detail::Value { };
    EXPECT_FALSE(detail::parse_document(depth_49, parsed_depth));
    EXPECT_FALSE(decode_character(R"({"a":"unclosed)"));
    EXPECT_FALSE(decode_character(R"({"a":"escaped\")"));

    // Parser accepts \u0000 so schema rejects it as INVALID_RECORD, while \u0080 fails lexing as MALFORMED.
    const Result<CharacterRecord> null_char = decode_character(R"({"schema_version":1,"unknown":"a\u0000b"})");
    ASSERT_FALSE(null_char);
    EXPECT_EQ(*null_char.error(), CodecError::INVALID_RECORD);
    const Result<CharacterRecord> high_escape = decode_character(R"({"schema_version":1,"unknown":"a\u0080b"})");
    ASSERT_FALSE(high_escape);
    EXPECT_EQ(*high_escape.error(), CodecError::MALFORMED);

    EXPECT_FALSE(decode_character(R"({"schema_version":1,"schema_version":1})"));
    constexpr std::string_view DUPLICATE_INVENTORY_JSON
        = R"({"version":2,"rent":{"gold":1,"gold":2},"objects":[],"board_points":)"
          R"([0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0],"aliases":[],"followers":[]})";
    EXPECT_FALSE(decode_inventory(DUPLICATE_INVENTORY_JSON));

    CharacterRecord hero_character;
    hero_character.name = "Hero";
    const Result<std::string> base = encode_character(hero_character);
    ASSERT_TRUE(base);
    const std::string base_tail = base.value()->substr(1);
    const std::string custom = "  { \"title\" : \"old\", " + base_tail;
    const Result<CharacterRecord> duplicate_title = decode_character(custom);
    EXPECT_FALSE(duplicate_title);
    std::string whitespace_source = *base.value();
    const std::size_t title_position = whitespace_source.find(R"("title":"")");
    ASSERT_NE(title_position, whitespace_source.npos);
    whitespace_source.replace(title_position, 10, R"("ext_nested":{"k":1}, "title" : "Old" )");
    const Result<CharacterRecord> decoded_whitespace = decode_character(whitespace_source);
    ASSERT_TRUE(decoded_whitespace);
    CharacterRecord edited_whitespace = *decoded_whitespace.value();
    edited_whitespace.points.gold = 55;
    edited_whitespace.title = "New";
    const Result<std::string> encoded_whitespace = encode_character(edited_whitespace);
    ASSERT_TRUE(encoded_whitespace);
    EXPECT_NE(encoded_whitespace.value()->find(R"("ext_nested":{"k":1},)"), std::string::npos);
    EXPECT_NE(encoded_whitespace.value()->find(R"("title" : "New" )"), std::string::npos);
    EXPECT_NE(encoded_whitespace.value()->find(R"("gold":55)"), std::string::npos);

    InventoryBundleRecord inventory;
    ObjectRecord item;
    item.prototype = domain_ids::ObjVnum { 100 };
    item.enchants.push_back({ 1, 1, 3 });
    inventory.objects.push_back(item);
    inventory.followers.emplace_back();
    const Result<std::string> base_inventory = encode_inventory(inventory);
    ASSERT_TRUE(base_inventory);
    std::string extended_inventory = *base_inventory.value();
    const std::size_t modifier_position = extended_inventory.find(R"("modifier":)");
    ASSERT_NE(modifier_position, std::string::npos);
    extended_inventory.insert(modifier_position, R"("ext_aff":1,)");
    const std::size_t amount_position = extended_inventory.find(R"("amount":)");
    ASSERT_NE(amount_position, std::string::npos);
    extended_inventory.insert(amount_position, R"("ext_ench":2,)");
    const std::size_t timer_position = extended_inventory.find(R"("timer":)");
    ASSERT_NE(timer_position, std::string::npos);
    extended_inventory.insert(timer_position, R"("ext_obj":3,)");
    const std::size_t wimpy_position = extended_inventory.find(R"("wimpy":)");
    ASSERT_NE(wimpy_position, std::string::npos);
    extended_inventory.insert(wimpy_position, R"("ext_fol":4,)");
    const Result<InventoryBundleRecord> decoded_extended = decode_inventory(extended_inventory);
    ASSERT_TRUE(decoded_extended);
    InventoryBundleRecord edited_extended = *decoded_extended.value();
    edited_extended.gold = 88;
    edited_extended.objects[0].timer = 12;
    const Result<std::string> encoded_extended = encode_inventory(edited_extended);
    ASSERT_TRUE(encoded_extended);
    EXPECT_NE(encoded_extended.value()->find(R"("ext_aff":1,)"), std::string::npos);
    EXPECT_NE(encoded_extended.value()->find(R"("ext_ench":2,)"), std::string::npos);
    EXPECT_NE(encoded_extended.value()->find(R"("ext_obj":3,)"), std::string::npos);
    EXPECT_NE(encoded_extended.value()->find(R"("ext_fol":4,)"), std::string::npos);
    EXPECT_NE(encoded_extended.value()->find(R"("gold":88)"), std::string::npos);
    EXPECT_NE(encoded_extended.value()->find(R"("timer":12)"), std::string::npos);

    // Canonical integer diffing rejects "-0", while unchanged records preserve "-0" byte-for-byte.
    std::string leading_zero = extended_inventory;
    const std::size_t leading_gold_position = leading_zero.find(R"("gold":0)");
    ASSERT_NE(leading_gold_position, std::string::npos);
    leading_zero.replace(leading_gold_position, 8, R"("gold":01)");
    EXPECT_FALSE(decode_inventory(leading_zero));
    std::string negative_zero = *base_inventory.value();
    const std::size_t negative_gold_position = negative_zero.find(R"("gold":0)");
    ASSERT_NE(negative_gold_position, std::string::npos);
    negative_zero.replace(negative_gold_position, 8, R"("gold":-0)");
    EXPECT_FALSE(detail::same_canonical_with_int_edits(negative_zero, *base_inventory.value()));
    const Result<InventoryBundleRecord> decoded_negative_zero = decode_inventory(negative_zero);
    ASSERT_TRUE(decoded_negative_zero);
    const Result<std::string> reencoded_negative_zero = encode_inventory(*decoded_negative_zero.value());
    ASSERT_TRUE(reencoded_negative_zero);
    EXPECT_EQ(*reencoded_negative_zero.value(), negative_zero);
}

TEST(PlayerCodec, HandlesEmptyColorsAppendOrderReferencesSkillNamesAndEscapes)
{
    // The colors object is written even when empty, so a loaded save stays canonical.
    CharacterRecord empty_colors_character;
    empty_colors_character.name = "Hero";
    detail::EncodePath encode_path = detail::EncodePath::EDITED;
    const Result<std::string> encoded_empty
        = detail::encode_character_with_path(empty_colors_character, encode_path);
    ASSERT_TRUE(encoded_empty);
    EXPECT_EQ(encode_path, detail::EncodePath::FRESH);
    EXPECT_NE(encoded_empty.value()->find(R"("colors":{})"), std::string::npos);

    const Result<CharacterRecord> decoded_empty = decode_character(*encoded_empty.value());
    ASSERT_TRUE(decoded_empty);
    const Result<std::string> unchanged_output
        = detail::encode_character_with_path(*decoded_empty.value(), encode_path);
    ASSERT_TRUE(unchanged_output);
    EXPECT_EQ(encode_path, detail::EncodePath::UNCHANGED);

    CharacterRecord int_edited = *decoded_empty.value();
    int_edited.points.gold += 5;
    const Result<std::string> int_diff_output = detail::encode_character_with_path(int_edited, encode_path);
    ASSERT_TRUE(int_diff_output);
    EXPECT_EQ(encode_path, detail::EncodePath::INTEGER_EDIT);

    // A canonical save keeps newly learned skills sorted. One with an unknown field adds them after
    // the old ones.
    std::size_t spears_slot = 0;
    std::size_t trash_slot = 0;
    std::size_t kick_slot = 0;
    std::size_t bash_slot = 0;
    ASSERT_TRUE(detail::lookup_skill_slot("spears", spears_slot));
    ASSERT_TRUE(detail::lookup_skill_slot("trash", trash_slot));
    ASSERT_TRUE(detail::lookup_skill_slot("kick", kick_slot));
    ASSERT_TRUE(detail::lookup_skill_slot("bash", bash_slot));
    CharacterRecord skilled_character = empty_colors_character;
    skilled_character.skills[spears_slot] = 40;
    skilled_character.skills[trash_slot] = 3;
    const Result<std::string> skilled_base = encode_character(skilled_character);
    ASSERT_TRUE(skilled_base);

    const Result<CharacterRecord> decoded_skilled = decode_character(*skilled_base.value());
    ASSERT_TRUE(decoded_skilled);
    CharacterRecord learned_canonical = *decoded_skilled.value();
    learned_canonical.skills[kick_slot] = 10;
    learned_canonical.skills[bash_slot] = 20;
    const Result<std::string> encoded_canonical
        = detail::encode_character_with_path(learned_canonical, encode_path);
    ASSERT_TRUE(encoded_canonical);
    EXPECT_EQ(encode_path, detail::EncodePath::CANONICAL_REWRITE);
    EXPECT_NE(encoded_canonical.value()->find(R"("skills":{"bash":20,"kick":10,"spears":40,"trash":3})"),
        std::string::npos);

    std::string extended_source = *skilled_base.value();
    const std::size_t title_position = extended_source.find(R"("title":)");
    ASSERT_NE(title_position, std::string::npos);
    extended_source.insert(title_position, R"("ext":1,)");
    const Result<CharacterRecord> decoded_extended_source = decode_character(extended_source);
    ASSERT_TRUE(decoded_extended_source);
    CharacterRecord learned_extended = *decoded_extended_source.value();
    learned_extended.skills[kick_slot] = 10;
    learned_extended.skills[bash_slot] = 20;
    const Result<std::string> encoded_extended = detail::encode_character_with_path(learned_extended, encode_path);
    ASSERT_TRUE(encoded_extended);
    EXPECT_EQ(encode_path, detail::EncodePath::EDITED);
    EXPECT_NE(encoded_extended.value()->find(R"("skills":{"spears":40,"trash":3,"bash":20,"kick":10})"),
        std::string::npos);

    // A "-0" player reference decodes to PersistentId{0u}.
    std::string owner_negative_zero = *encoded_empty.value();
    const std::size_t owner_position = owner_negative_zero.find(R"("owner":0)");
    ASSERT_NE(owner_position, owner_negative_zero.npos);
    owner_negative_zero.replace(owner_position, 9, R"("owner":-0)");
    const Result<CharacterRecord> decoded_owner = decode_character(owner_negative_zero);
    ASSERT_TRUE(decoded_owner);
    const PlayerReference& loaded_owner = decoded_owner.value()->owner;
    ASSERT_TRUE(std::holds_alternative<domain_ids::PersistentId>(loaded_owner));
    EXPECT_EQ(std::get<domain_ids::PersistentId>(loaded_owner).value(), 0u);
    EXPECT_TRUE(encode_character(*decoded_owner.value()));

    InventoryBundleRecord inventory;
    ObjectRecord item;
    item.prototype = domain_ids::ObjVnum { 100 };
    inventory.objects.push_back(item);
    const Result<std::string> base_inventory = encode_inventory(inventory);
    ASSERT_TRUE(base_inventory);
    std::string loaded_negative_zero = *base_inventory.value();
    const std::size_t loaded_position = loaded_negative_zero.find(R"("loaded_by":0)");
    ASSERT_NE(loaded_position, loaded_negative_zero.npos);
    loaded_negative_zero.replace(loaded_position, 13, R"("loaded_by":-0)");
    const Result<InventoryBundleRecord> decoded_inventory_reference = decode_inventory(loaded_negative_zero);
    ASSERT_TRUE(decoded_inventory_reference);
    ASSERT_TRUE(std::holds_alternative<domain_ids::PersistentId>(
        decoded_inventory_reference.value()->objects[0].loaded_by));
    EXPECT_EQ(std::get<domain_ids::PersistentId>(
                  decoded_inventory_reference.value()->objects[0].loaded_by)
                  .value(),
        0u);
    EXPECT_TRUE(encode_inventory(*decoded_inventory_reference.value()));

    std::string bad_skill = *encoded_empty.value();
    const std::size_t bad_skill_position = bad_skill.find(R"("skills":{})");
    ASSERT_NE(bad_skill_position, std::string::npos);
    bad_skill.replace(bad_skill_position, 11, R"("skills":{"skill_0200":5})");
    EXPECT_FALSE(decode_character(bad_skill));
    std::string good_skill = *encoded_empty.value();
    const std::size_t good_skill_position = good_skill.find(R"("skills":{})");
    ASSERT_NE(good_skill_position, std::string::npos);
    good_skill.replace(good_skill_position, 11, R"("skills":{"skill_200":5})");
    const Result<CharacterRecord> decoded_high = decode_character(good_skill);
    ASSERT_TRUE(decoded_high);
    EXPECT_EQ(decoded_high.value()->skills[200], 5);

    // Form feed and vertical tab are valid between tokens but rejected at document edges.
    std::string between_tokens_whitespace = *encoded_empty.value();
    const std::size_t title_whitespace_position = between_tokens_whitespace.find(R"("title":)");
    ASSERT_NE(title_whitespace_position, between_tokens_whitespace.npos);
    between_tokens_whitespace.replace(title_whitespace_position, 8, "\"title\":\f\v");
    EXPECT_TRUE(decode_character(between_tokens_whitespace));

    for (const std::string_view edge_whitespace : { "\f", "\v" }) {
        const std::string leading_character_json
            = std::string(edge_whitespace) + *encoded_empty.value();
        const Result<CharacterRecord> leading_character_result = decode_character(leading_character_json);
        ASSERT_FALSE(leading_character_result);
        EXPECT_EQ(*leading_character_result.error(), CodecError::MALFORMED);

        const std::string trailing_character_json
            = *encoded_empty.value() + std::string(edge_whitespace);
        const Result<CharacterRecord> trailing_character_result = decode_character(trailing_character_json);
        ASSERT_FALSE(trailing_character_result);
        EXPECT_EQ(*trailing_character_result.error(), CodecError::MALFORMED);

        const std::string leading_inventory_json
            = std::string(edge_whitespace) + *base_inventory.value();
        const Result<InventoryBundleRecord> leading_inventory_result = decode_inventory(leading_inventory_json);
        ASSERT_FALSE(leading_inventory_result);
        EXPECT_EQ(*leading_inventory_result.error(), CodecError::MALFORMED);

        const std::string leading_account
            = std::string(edge_whitespace) + R"({"version":1,"account_name":"abc"})";
        const Result<AccountRecord> leading_account_result = decode_account(leading_account);
        ASSERT_FALSE(leading_account_result);
        EXPECT_EQ(*leading_account_result.error(), CodecError::MALFORMED);
    }

    std::string null_extension = *encoded_empty.value();
    const std::size_t null_extension_position = null_extension.find(R"("title":)");
    ASSERT_NE(null_extension_position, std::string::npos);
    null_extension.insert(null_extension_position, R"("ext":"a\u0000b",)");
    const Result<CharacterRecord> decoded_null_extension = decode_character(null_extension);
    ASSERT_TRUE(decoded_null_extension);
    CharacterRecord edited_null_extension = *decoded_null_extension.value();
    edited_null_extension.points.gold = 7;
    const Result<std::string> encoded_null_extension = encode_character(edited_null_extension);
    ASSERT_TRUE(encoded_null_extension);
    EXPECT_NE(encoded_null_extension.value()->find(R"("ext":"a\u0000b",)"), std::string::npos);

    std::string null_name = *encoded_empty.value();
    const std::size_t null_name_position = null_name.find(R"("Hero")");
    ASSERT_NE(null_name_position, std::string::npos);
    null_name.replace(null_name_position, 6, R"("He\u0000ro")");
    const Result<CharacterRecord> decoded_null_name = decode_character(null_name);
    ASSERT_FALSE(decoded_null_name);
    EXPECT_EQ(*decoded_null_name.error(), CodecError::INVALID_RECORD);
}

TEST(PlayerCodec, RefusesBadSyntaxAndNumbersInsideKnownFields)
{
    // One broken document and the reason decoding reports for it.
    struct BadText {
        std::string_view label; // Names the case in failure messages.
        std::string_view needle; // Canonical text to replace.
        std::string_view replacement; // The broken text.
        CodecError expected_error; // MALFORMED for bad JSON, INVALID_RECORD for a bad value.
    };

    CharacterRecord character;
    character.name = "Hero";
    const Result<std::string> saved = encode_character(character);
    ASSERT_TRUE(saved);
    constexpr BadText BAD_TEXTS[] = {
        { "leading_zero", R"("gold":0)", R"("gold":01)", CodecError::MALFORMED },
        { "fraction", R"("gold":0)", R"("gold":1.5)", CodecError::MALFORMED },
        { "no_value", R"("thirst":0)", R"("thirst":)", CodecError::MALFORMED },
        { "no_colon", R"("thirst":0)", R"("thirst"0)", CodecError::MALFORMED },
        { "comma_before_object_end", R"("thirst":0)", R"("thirst":0,)", CodecError::MALFORMED },
        { "comma_before_array_end", R"("player":[])", R"("player":["siteok",])", CodecError::MALFORMED },
        { "unclosed_string", R"("title":"")", R"("title":")", CodecError::MALFORMED },
        { "above_int32", R"("gold":0)", R"("gold":2147483648)", CodecError::INVALID_RECORD },
        { "negative_player_id", R"("idnum":0)", R"("idnum":-1)", CodecError::INVALID_RECORD },
        { "number_as_text", R"("gold":0)", R"("gold":"0")", CodecError::INVALID_RECORD },
    };
    for (const BadText& bad_text : BAD_TEXTS) {
        SCOPED_TRACE(bad_text.label);
        const std::string source
            = replace_first(*saved.value(), bad_text.needle, bad_text.replacement);
        const Result<CharacterRecord> decoded = decode_character(source);
        ASSERT_FALSE(decoded);
        EXPECT_EQ(*decoded.error(), bad_text.expected_error);
    }

    const Result<CharacterRecord> decoded_array = decode_character("[]");
    ASSERT_FALSE(decoded_array);
    EXPECT_EQ(*decoded_array.error(), CodecError::MALFORMED);

    // A known key may be spelled with escapes, and keeps that spelling.
    const std::string escaped_key
        = replace_first(*saved.value(), R"("thirst":0)", R"("thirs\u0074":5)");
    const Result<CharacterRecord> decoded = decode_character(escaped_key);
    ASSERT_TRUE(decoded);
    EXPECT_EQ(decoded.value()->thirst, 5);
    CharacterRecord edited = *decoded.value();
    edited.thirst = 6;
    const Result<std::string> encoded = encode_character(edited);
    ASSERT_TRUE(encoded);
    const std::string expected = replace_first(escaped_key, R"(74":5)", R"(74":6)");
    EXPECT_EQ(*encoded.value(), expected);
}

TEST(PlayerCodec, SavesAndReloadsEveryCharacterField)
{
    CharacterRecord baseline;
    baseline.name = "Parity";
    baseline.persistent_id = domain_ids::PersistentId { 7u };

    const Result<std::string> baseline_json = encode_character(baseline);
    ASSERT_TRUE(baseline_json);

    // Changes one field of the baseline and expects it in the saved text, as expected_text.
    const auto check_case = [&](std::string_view label, std::string_view expected_text,
                                const auto& mutate) -> void {
        SCOPED_TRACE(label);
        EXPECT_EQ(baseline_json.value()->find(expected_text), std::string::npos);
        CharacterRecord candidate = baseline;
        mutate(candidate);
        expect_saves_and_reloads(candidate, expected_text);
    };
    expect_saves_and_reloads(baseline, R"("colors":{})");

    check_case("name_max_12", R"("character_name":"TwelveCharsX")",
        [](CharacterRecord& record) -> void { record.name = "TwelveCharsX"; });
    check_case("title_escapes", R"("title":"a\"b\\c\t\n\u0001tttttttttt")",
        [](CharacterRecord& record) -> void { record.title = "a\"b\\c\t\n\x01" + std::string(10, 't'); });
    check_case("description_escapes", R"("description":"line1\n\"quoted\"\t\\end\r\u0001")",
        [](CharacterRecord& record) -> void {
            record.description = "line1\n\"quoted\"\t\\end\r\x01";
        });
    check_case("persistent_id_max", R"("idnum":18446744073709551615)",
        [](CharacterRecord& record) -> void { record.persistent_id = domain_ids::PersistentId { UINT64_MAX }; });
    check_case("race_bounds", R"("race":255)",
        [](CharacterRecord& record) -> void { record.race = 255; });
    check_case("sex_bounds", R"("sex":255)",
        [](CharacterRecord& record) -> void { record.sex = 255; });
    check_case("bodytype_bounds", R"("bodytype":255)",
        [](CharacterRecord& record) -> void { record.bodytype = 255; });
    check_case("language_bounds", R"("language":255)",
        [](CharacterRecord& record) -> void { record.language = 255; });
    check_case("hometown_min", R"("hometown":-32768)",
        [](CharacterRecord& record) -> void { record.hometown = -32768; });
    check_case("hometown_max", R"("hometown":32767)",
        [](CharacterRecord& record) -> void { record.hometown = 32767; });
    check_case("weight_min", R"("weight":-2147483648)",
        [](CharacterRecord& record) -> void { record.weight = INT32_MIN; });
    check_case("weight_max", R"("weight":2147483647)",
        [](CharacterRecord& record) -> void { record.weight = INT32_MAX; });
    check_case("height_min", R"("height":-2147483648)",
        [](CharacterRecord& record) -> void { record.height = INT32_MIN; });
    check_case("height_max", R"("height":2147483647)",
        [](CharacterRecord& record) -> void { record.height = INT32_MAX; });
    check_case("level_max", R"("level":255)",
        [](CharacterRecord& record) -> void { record.level = 255; });
    check_case("alignment_min", R"("alignment":-2147483648)",
        [](CharacterRecord& record) -> void { record.alignment = INT32_MIN; });
    check_case("alignment_max", R"("alignment":2147483647)",
        [](CharacterRecord& record) -> void { record.alignment = INT32_MAX; });
    check_case("mini_level", R"("mini_level":2147483647)",
        [](CharacterRecord& record) -> void { record.mini_level = INT32_MAX; });
    check_case("max_mini_level", R"("max_mini_level":-2147483648)",
        [](CharacterRecord& record) -> void { record.max_mini_level = INT32_MIN; });
    check_case("spells_to_learn", R"("spells_to_learn":2147483647)",
        [](CharacterRecord& record) -> void { record.spells_to_learn = INT32_MAX; });
    check_case("rerolls_max", R"("rerolls":255)",
        [](CharacterRecord& record) -> void { record.rerolls = 255; });
    check_case("drunk", R"("drunk":-2147483648)",
        [](CharacterRecord& record) -> void { record.drunk = INT32_MIN; });
    check_case("full", R"("full":2147483647)",
        [](CharacterRecord& record) -> void { record.full = INT32_MAX; });
    check_case("thirst", R"("thirst":-2147483648)",
        [](CharacterRecord& record) -> void { record.thirst = INT32_MIN; });
    check_case("birth_min", R"("birth":-2147483648)",
        [](CharacterRecord& record) -> void { record.birth = INT32_MIN; });
    check_case("last_logon_max", R"("last_logon":2147483647)",
        [](CharacterRecord& record) -> void { record.last_logon = INT32_MAX; });
    check_case("played_seconds", R"("played_seconds":2147483647)",
        [](CharacterRecord& record) -> void { record.played_seconds = INT32_MAX; });
    check_case("retired_on", R"("retired_on":-2147483648)",
        [](CharacterRecord& record) -> void { record.retired_on = INT32_MIN; });
    check_case("raw_perception", R"("raw":2147483647)",
        [](CharacterRecord& record) -> void { record.raw_perception = INT32_MAX; });
    check_case("perception", R"("current":-2147483648)",
        [](CharacterRecord& record) -> void { record.perception = INT32_MIN; });
    check_case("load_room", R"("load_room":32767)",
        [](CharacterRecord& record) -> void { record.load_room = domain_ids::RoomVnum { 32767 }; });
    check_case("wimp_level", R"("wimp_level":2147483647)",
        [](CharacterRecord& record) -> void { record.wimp_level = INT32_MAX; });
    check_case("freeze_level_max", R"("freeze_level":255)",
        [](CharacterRecord& record) -> void { record.freeze_level = 255; });
    check_case("morale", R"("morale":-2147483648)",
        [](CharacterRecord& record) -> void { record.morale = INT32_MIN; });
    check_case("owner_uint64", R"("owner":18446744073709551615)",
        [](CharacterRecord& record) -> void { record.owner = domain_ids::PersistentId { UINT64_MAX }; });
    check_case("owner_historical", R"("owner":-42)",
        [](CharacterRecord& record) -> void { record.owner = static_cast<std::int64_t>(-42); });
    check_case("leg_encumbrance", R"("leg_encumbrance":2147483647)",
        [](CharacterRecord& record) -> void { record.leg_encumbrance = INT32_MAX; });
    check_case("rp_flag", R"("rp_flag":-2147483648)",
        [](CharacterRecord& record) -> void { record.rp_flag = INT32_MIN; });
    check_case("will_teach_min", R"("will_teach":-2147483648)",
        [](CharacterRecord& record) -> void { record.will_teach = INT32_MIN; });
    check_case("will_teach_max", R"("will_teach":2147483647)",
        [](CharacterRecord& record) -> void { record.will_teach = INT32_MAX; });
    check_case("tactics_min", R"("tactics":1)",
        [](CharacterRecord& record) -> void { record.tactics = 1; });
    check_case("tactics_max", R"("tactics":5)",
        [](CharacterRecord& record) -> void { record.tactics = 5; });
    check_case("shooting_min", R"("shooting":1)",
        [](CharacterRecord& record) -> void { record.shooting = 1; });
    check_case("shooting_max", R"("shooting":3)",
        [](CharacterRecord& record) -> void { record.shooting = 3; });
    check_case("casting_min", R"("casting":1)",
        [](CharacterRecord& record) -> void { record.casting = 1; });
    check_case("casting_max", R"("casting":3)",
        [](CharacterRecord& record) -> void { record.casting = 3; });
    check_case("two_handed_true", R"("two_handed":true)",
        [](CharacterRecord& record) -> void { record.two_handed = true; });
    check_case("specialization_max", R"("specialization":19)",
        [](CharacterRecord& record) -> void { record.specialization = 19; });

    check_case("temp_abilities", R"("temporary":{"con":127,"dex":-128,"hit":-2147483648,"intel":-128,"lea":127,"mana":-32768,"move":32767,"str":-128,"wil":127})",
        [](CharacterRecord& record) -> void {
            record.temporary_abilities = { -128, 127, -128, 127, -128, 127, INT32_MIN, -32768, 32767 };
        });
    check_case("rolled_abilities", R"("rolled":{"con":-128,"dex":127,"hit":2147483647,"intel":127,"lea":-128,"mana":32767,"move":-32768,"str":127,"wil":-128})",
        [](CharacterRecord& record) -> void {
            record.rolled_abilities = { 127, -128, 127, -128, 127, -128, INT32_MAX, 32767, -32768 };
        });
    check_case("points_bodypart_hit", R"("bodypart_hit":[0,1,2,3,4,5,6,7,8,9,255])",
        [](CharacterRecord& record) -> void {
            record.points.bodypart_hit = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 255 };
        });
    check_case("points_gold", R"("gold":2147483647)",
        [](CharacterRecord& record) -> void { record.points.gold = INT32_MAX; });
    check_case("points_experience", R"("experience":-2147483648)",
        [](CharacterRecord& record) -> void { record.points.experience = INT32_MIN; });
    check_case("points_spirit", R"("spirit":2147483647)",
        [](CharacterRecord& record) -> void { record.points.spirit = INT32_MAX; });
    check_case("points_mana_regen", R"("mana_regen":-2147483648)",
        [](CharacterRecord& record) -> void { record.points.mana_regen = INT32_MIN; });
    check_case("points_health_regen", R"("health_regen":2147483647)",
        [](CharacterRecord& record) -> void { record.points.health_regen = INT32_MAX; });
    check_case("points_move_regen", R"("move_regen":-2147483648)",
        [](CharacterRecord& record) -> void { record.points.move_regen = INT32_MIN; });
    check_case("points_offense", R"("ob":-32768)",
        [](CharacterRecord& record) -> void { record.points.offense = -32768; });
    check_case("points_damage", R"("damage":32767)",
        [](CharacterRecord& record) -> void { record.points.damage = 32767; });
    check_case("points_energy_regen", R"("energy_regen":-32768)",
        [](CharacterRecord& record) -> void { record.points.energy_regen = -32768; });
    check_case("points_parry", R"("parry":32767)",
        [](CharacterRecord& record) -> void { record.points.parry = 32767; });
    check_case("points_dodge", R"("dodge":-32768)",
        [](CharacterRecord& record) -> void { record.points.dodge = -32768; });
    check_case("points_encumbrance", R"("encumbrance":32767)",
        [](CharacterRecord& record) -> void { record.points.encumbrance = 32767; });
    check_case("points_willpower", R"("willpower":-32768)",
        [](CharacterRecord& record) -> void { record.points.willpower = -32768; });
    check_case("points_spell_pen", R"("spell_pen":32767)",
        [](CharacterRecord& record) -> void { record.points.spell_pen = 32767; });
    check_case("points_spell_power", R"("spell_power":-32768)",
        [](CharacterRecord& record) -> void { record.points.spell_power = -32768; });

    for (std::size_t profession_index = 0; profession_index < detail::PROFESSION_COUNT;
        ++profession_index) {
        const std::string profession_key(detail::PROFESSION_KEYS[profession_index]);
        const std::string profession_start = "\"" + profession_key + "\":";
        check_case(profession_key + "_points_equal_coeff",
            profession_start + R"({"coeff":7,"experience":2147483647,"level":12,"points":7})",
            [profession_index](CharacterRecord& record) -> void {
                record.professions[profession_index] = { 12, 7, 7, INT32_MAX };
            });
        check_case(profession_key + "_zero_points",
            profession_start + R"({"coeff":9,"experience":-2147483648,"level":3,"points":0})",
            [profession_index](CharacterRecord& record) -> void {
                record.professions[profession_index] = { 3, 0, 9, INT32_MIN };
            });
        check_case(profession_key + "_zero_coeff",
            profession_start + R"({"coeff":0,"experience":12345,"level":4,"points":8})",
            [profession_index](CharacterRecord& record) -> void {
                record.professions[profession_index] = { 4, 8, 0, 12345 };
            });
    }

    check_case("player_flags", R"("player":["is_nchanged","siteok","was_kitted"])",
        [](CharacterRecord& record) -> void {
            record.player_flags = { "is_nchanged", "siteok", "was_kitted" };
        });
    check_case("preference_flags", R"("preferences":["brief","color","advanced_prompt"])",
        [](CharacterRecord& record) -> void {
            record.preference_flags = { "brief", "color", "advanced_prompt" };
        });
    check_case("hide_flags", R"("hide":["hiding_well","snuck_in"])",
        [](CharacterRecord& record) -> void {
            record.hide_flags = { "hiding_well", "snuck_in" };
        });
    check_case("color_mask_min", R"("color_mask":-2147483648)",
        [](CharacterRecord& record) -> void { record.color_mask = INT32_MIN; });
    check_case("color_mask_max", R"("color_mask":2147483647)",
        [](CharacterRecord& record) -> void { record.color_mask = INT32_MAX; });
    check_case("colors_default", R"("narrate":{"background":{"mode":"default"},"foreground":{"mode":"default"}})",
        [](CharacterRecord& record) -> void {
            record.colors["narrate"] = { { "default", 0 }, { "default", 0 } };
        });
    check_case("colors_ansi16", R"("chat":{"background":{"mode":"ansi16","value":0},"foreground":{"mode":"ansi16","value":14}})",
        [](CharacterRecord& record) -> void {
            record.colors["chat"] = { { "ansi16", 14 }, { "ansi16", 0 } };
        });
    check_case("colors_truecolor", R"("say":{"background":{"b":64,"g":255,"mode":"truecolor","r":0,"value":0},)"
                                   R"("foreground":{"b":0,"g":128,"mode":"truecolor","r":255,"value":11}})",
        [](CharacterRecord& record) -> void {
            record.colors["say"] = { { "truecolor", 11, 255, 128, 0 }, { "truecolor", 0, 0, 255, 64 } };
        });

    check_case("talks_all", R"("talks":{"animal_language":1,"human_language":128,"orcish_language":255})",
        [](CharacterRecord& record) -> void { record.talks = { 1, 128, 255 }; });
    check_case("skills_interleaved", R"("skills":{"barehanded":1,"resist_dark":255,"skill_130":55,"trash":120})",
        [](CharacterRecord& record) -> void {
            record.skills[0] = 1;
            record.skills[125] = 120;
            record.skills[130] = 55;
            record.skills[166] = 255;
        });

    check_case("affects_multiple", R"("affects":[{"counter":-32768,"duration":-2147483648,"effect_modifier":2147483647,)"
                                   R"("flags":["detect_hidden","flying"],"location":32767,"modifier":-32768,"time_phase":255,)"
                                   R"("type":255},{"counter":32767,"duration":2147483647,"effect_modifier":-2147483648,)"
                                   R"("flags":["hallucinate"],"location":-32768,"modifier":32767,"time_phase":0,"type":0}])",
        [](CharacterRecord& record) -> void {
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
            record.affects = { first, second };
            record.affected_flags = { "detect_hidden", "flying", "hallucinate" };
        });
}

TEST(PlayerCodec, SavesAndReloadsEveryInventoryField)
{
    InventoryBundleRecord baseline;
    ObjectRecord base_item;
    base_item.prototype = domain_ids::ObjVnum { 100 };

    const Result<std::string> baseline_json = encode_inventory(baseline);
    ASSERT_TRUE(baseline_json);

    // Changes one field of the baseline and expects it in the saved text, as expected_text.
    const auto check_case = [&](std::string_view label, std::string_view expected_text,
                                const auto& mutate) -> void {
        SCOPED_TRACE(label);
        EXPECT_EQ(baseline_json.value()->find(expected_text), std::string::npos);
        InventoryBundleRecord candidate = baseline;
        mutate(candidate);
        expect_saves_and_reloads(candidate, expected_text);
    };
    expect_saves_and_reloads(baseline, R"("version":2})");

    check_case("version_1", R"("version":1})",
        [](InventoryBundleRecord& record) -> void { record.schema_version = 1; });
    check_case("saved_at_min", R"("time":-2147483648)",
        [](InventoryBundleRecord& record) -> void { record.saved_at = INT32_MIN; });
    check_case("saved_at_max", R"("time":2147483647)",
        [](InventoryBundleRecord& record) -> void { record.saved_at = INT32_MAX; });
    check_case("rent_code", R"("rentcode":2147483647)",
        [](InventoryBundleRecord& record) -> void { record.rent_code = INT32_MAX; });
    check_case("net_cost_per_hour", R"("net_cost_per_hour":-2147483648)",
        [](InventoryBundleRecord& record) -> void { record.net_cost_per_hour = INT32_MIN; });
    check_case("gold", R"("gold":2147483647)",
        [](InventoryBundleRecord& record) -> void { record.gold = INT32_MAX; });
    check_case("item_count", R"("nitems":-2147483648)",
        [](InventoryBundleRecord& record) -> void { record.item_count = INT32_MIN; });

    for (std::size_t spare_index = 0; spare_index < detail::SPARE_SHORT_COUNT; ++spare_index) {
        const std::string index_text = std::to_string(spare_index);
        check_case("spare_short_" + index_text, "\"spare" + index_text + "\":-32768",
            [spare_index](InventoryBundleRecord& record) -> void {
                record.spare[spare_index] = -32768;
            });
    }

    for (std::size_t spare_index = detail::SPARE_SHORT_COUNT;
        spare_index < detail::SPARE_TOTAL_COUNT; ++spare_index) {
        const std::string index_text = std::to_string(spare_index);
        check_case("spare_int32_" + index_text, "\"spare" + index_text + "\":2147483647",
            [spare_index](InventoryBundleRecord& record) -> void {
                record.spare[spare_index] = INT32_MAX;
            });
    }

    check_case("board_points_bounds", R"("board_points":[-32768,32767,-32768,)",
        [](InventoryBundleRecord& record) -> void {
            for (std::size_t index = 0; index < record.board_points.size(); ++index) {
                if (index % 2 == 0) {
                    record.board_points[index] = -32768;
                } else {
                    record.board_points[index] = 32767;
                }
            }
        });

    check_case("object_values_bounds", R"("values":[-32768,32767,0,-1,1])",
        [&](InventoryBundleRecord& record) -> void {
            ObjectRecord item = base_item;
            item.values = { -32768, 32767, 0, -1, 1 };
            record.objects.push_back(item);
        });
    check_case("object_flags_bit31", R"("bitvector":-1,"enchants":[],"extra_flags":-2147483648,"item_number":100,)",
        [&](InventoryBundleRecord& record) -> void {
            ObjectRecord item = base_item;
            item.extra_flags = 0x80000000u;
            item.bitvector = 0xFFFFFFFFu;
            record.objects.push_back(item);
        });
    check_case("object_weight_timer_wear_version", R"("timer":-2147483648,"values":[0,0,0,0,0],"version":2147483647,"wear_pos":-32768,"weight":2147483647})",
        [&](InventoryBundleRecord& record) -> void {
            ObjectRecord item = base_item;
            item.weight = INT32_MAX;
            item.timer = INT32_MIN;
            item.wear_position = -32768;
            item.version = INT32_MAX;
            record.objects.push_back(item);
        });
    check_case("object_loaded_by_uint64", R"("loaded_by":18446744073709551615)",
        [&](InventoryBundleRecord& record) -> void {
            ObjectRecord item = base_item;
            item.loaded_by = domain_ids::PersistentId { UINT64_MAX };
            record.objects.push_back(item);
        });
    check_case("object_loaded_by_historical", R"("loaded_by":-9)",
        [&](InventoryBundleRecord& record) -> void {
            ObjectRecord item = base_item;
            item.loaded_by = static_cast<std::int64_t>(-9);
            record.objects.push_back(item);
        });
    check_case("object_affects_bounds", R"("affects":[{"location":0,"modifier":-2147483648},{"location":255,"modifier":2147483647}])",
        [&](InventoryBundleRecord& record) -> void {
            ObjectRecord item = base_item;
            item.affects[0] = { 0, INT32_MIN, { } };
            item.affects[1] = { 255, INT32_MAX, { } };
            record.objects.push_back(item);
        });
    check_case("object_enchants_max_4", R"("enchants":[{"align":"neutral","amount":-32768,"type":"ob"},{"align":"good","amount":32767,)"
                                        R"("type":"ob"},{"align":"evil","amount":0,"type":"ob"},{"align":"neutral","amount":42,)"
                                        R"("type":"ob"}])",
        [&](InventoryBundleRecord& record) -> void {
            ObjectRecord item = base_item;
            item.enchants = {
                { 1, 0, -32768, { } },
                { 1, 1, 32767, { } },
                { 1, 2, 0, { } },
                { 1, 0, 42, { } },
            };
            record.objects.push_back(item);
        });
    check_case("aliases_bounds_and_escapes", R"("aliases":[{"command":"look","keyword":"a"},{"command":"say \"hi\"\t\\\n\u0001",)"
                                             R"("keyword":"kkkkkkkkkkkkkkkkkkk"}])",
        [](InventoryBundleRecord& record) -> void {
            record.aliases.push_back({ "a", "look", { } });
            record.aliases.push_back({ std::string(19, 'k'), "say \"hi\"\t\\\n\x01", { } });
        });
    check_case("follower_full", R"("followers":[{"exp":2147483647,"flag_config":-2147483648,"fol_vnum":4001,"mount_vnum":4002,)"
                                R"("objects":[{"affects":[{"location":0,"modifier":0},{"location":0,"modifier":0}],"bitvector":0,)"
                                R"("enchants":[{"align":"evil","amount":-7,"type":"ob"}],"extra_flags":-2147483643,)",
        [&](InventoryBundleRecord& record) -> void {
            ObjectRecord item = base_item;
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
            record.followers.push_back(follower);
        });
}

TEST(PlayerCodec, LockstepCompareRejectsDifferentTerminatorsAfterAnEditableInteger)
{
    EXPECT_FALSE(
        detail::same_canonical_with_int_edits(R"({"weight":0,"zz":1})", R"({"weight":0})"));
    EXPECT_FALSE(
        detail::same_canonical_with_int_edits(R"({"weight":0})", R"({"weight":0,"zz":1})"));
    EXPECT_FALSE(
        detail::same_canonical_with_int_edits(R"({"weight":5,"zz":1})", R"({"weight":0})"));
    EXPECT_TRUE(
        detail::same_canonical_with_int_edits(R"({"weight":5,"zz":1})", R"({"weight":0,"zz":1})"));
}

TEST(PlayerCodec, MemberAfterATrailingEditableIntegerSurvivesTheEdit)
{
    // One non-canonical source shape where a trailing editable integer changes terminator,
    // and the source text that must survive the edit.
    struct ShapeCase {
        std::string_view label; // Names the case in failure messages.
        std::string_view needle; // Canonical text to replace.
        std::string_view replacement; // The non-canonical shape.
        std::string_view kept_text; // Text the saved file must still hold.
    };

    CharacterRecord character;
    character.name = "Trailer";
    character.persistent_id = domain_ids::PersistentId { 41u };
    const Result<std::string> canonical_character = encode_character(character);
    ASSERT_TRUE(canonical_character);
    constexpr ShapeCase CHARACTER_CASES[] = {
        { "conditions_thirst", R"("thirst":0})", R"("thirst":0,"zz_unknown":1})",
            R"("zz_unknown":1)" },
        { "timers_retired_on", R"("retired_on":0})", R"("retired_on":0,"zz_unknown":2})",
            R"("zz_unknown":2)" },
        { "partial_profession", R"("mage":{"coeff":0,"experience":0,"level":0,"points":0})",
            R"("mage":{"coeff":0,"experience":0})", R"("mage":{"coeff":0,"experience":0})" },
    };
    for (const ShapeCase& shape : CHARACTER_CASES) {
        SCOPED_TRACE(shape.label);
        const std::string source
            = replace_first(*canonical_character.value(), shape.needle, shape.replacement);
        const Result<CharacterRecord> decoded = decode_character(source);
        ASSERT_TRUE(decoded);
        for (const std::int32_t gold_change : { 0, 1 }) {
            SCOPED_TRACE(gold_change);
            CharacterRecord edited = *decoded.value();
            edited.points.gold += gold_change;
            detail::EncodePath encode_path = detail::EncodePath::FRESH;
            const Result<std::string> encoded = detail::encode_character_with_path(edited, encode_path);
            ASSERT_TRUE(encoded);
            EXPECT_EQ(encode_path, detail::EncodePath::EDITED);
            EXPECT_NE(encoded.value()->find(shape.kept_text), std::string::npos);
            const Result<CharacterRecord> reloaded = decode_character(*encoded.value());
            ASSERT_TRUE(reloaded);
            const std::string reloaded_rendered = render_record(*reloaded.value());
            const std::string edited_rendered = render_record(edited);
            EXPECT_EQ(reloaded_rendered, edited_rendered);
        }
    }

    InventoryBundleRecord inventory;
    inventory.objects.emplace_back().prototype = domain_ids::ObjVnum { 100 };
    const Result<std::string> canonical_inventory = encode_inventory(inventory);
    ASSERT_TRUE(canonical_inventory);
    const std::string& canonical_inventory_json = *canonical_inventory.value();
    const std::size_t rent_start = canonical_inventory_json.find(R"("rent":{)");
    ASSERT_NE(rent_start, std::string::npos);
    const std::size_t rent_end = canonical_inventory_json.find('}', rent_start);
    ASSERT_NE(rent_end, std::string::npos);
    const std::string canonical_rent
        = canonical_inventory_json.substr(rent_start, rent_end + 1 - rent_start);
    constexpr std::string_view SHORT_RENT = R"("rent":{"gold":0,"net_cost_per_hour":0,"nitems":0})";
    const ShapeCase inventory_cases[] = {
        { "object_weight", R"("weight":0})", R"("weight":0,"zz_unknown":3})", R"("zz_unknown":3)" },
        { "rent_time", R"("time":0})", R"("time":0,"zz_unknown":4})", R"("zz_unknown":4)" },
        { "rent_ends_at_nitems", canonical_rent, SHORT_RENT, SHORT_RENT },
    };
    for (const ShapeCase& shape : inventory_cases) {
        SCOPED_TRACE(shape.label);
        const std::string source
            = replace_first(canonical_inventory_json, shape.needle, shape.replacement);
        const Result<InventoryBundleRecord> decoded = decode_inventory(source);
        ASSERT_TRUE(decoded);
        for (const std::int32_t timer_change : { 0, 1 }) {
            SCOPED_TRACE(timer_change);
            InventoryBundleRecord edited = *decoded.value();
            edited.objects.front().timer += timer_change;
            detail::EncodePath encode_path = detail::EncodePath::FRESH;
            const Result<std::string> encoded = detail::encode_inventory_with_path(edited, encode_path);
            ASSERT_TRUE(encoded);
            EXPECT_EQ(encode_path, detail::EncodePath::EDITED);
            EXPECT_NE(encoded.value()->find(shape.kept_text), std::string::npos);
            const Result<InventoryBundleRecord> reloaded = decode_inventory(*encoded.value());
            ASSERT_TRUE(reloaded);
            const std::string reloaded_rendered = render_record(*reloaded.value());
            const std::string edited_rendered = render_record(edited);
            EXPECT_EQ(reloaded_rendered, edited_rendered);
        }
    }
}

TEST(PlayerCodec, HistoricalReferencesBelowInt32MinLoadAndSave)
{
    constexpr std::int64_t HISTORICAL_VALUES[] = { -1, INT32_MIN, -5000000000LL, INT64_MIN };
    for (const std::int64_t historical : HISTORICAL_VALUES) {
        SCOPED_TRACE(historical);
        CharacterRecord character;
        character.name = "Elder";
        character.persistent_id = domain_ids::PersistentId { 5u };
        character.owner = historical;
        const std::string historical_text = std::to_string(historical);
        expect_saves_and_reloads(character, "\"owner\":" + historical_text);
        const Result<std::string> saved_character = encode_character(character);
        ASSERT_TRUE(saved_character);
        const Result<CharacterRecord> loaded_character = decode_character(*saved_character.value());
        ASSERT_TRUE(loaded_character);
        const PlayerReference& loaded_owner = loaded_character.value()->owner;
        ASSERT_TRUE(std::holds_alternative<std::int64_t>(loaded_owner));
        EXPECT_EQ(std::get<std::int64_t>(loaded_owner), historical);

        // An unknown member makes the save edit the source document.
        const std::string extended_character_json
            = replace_first(*saved_character.value(), R"("title":)", R"("ext":1,"title":)");
        const Result<CharacterRecord> decoded_extended_character = decode_character(extended_character_json);
        ASSERT_TRUE(decoded_extended_character);
        detail::EncodePath encode_path = detail::EncodePath::FRESH;
        const Result<std::string> saved_extended_character
            = detail::encode_character_with_path(*decoded_extended_character.value(), encode_path);
        ASSERT_TRUE(saved_extended_character);
        EXPECT_EQ(encode_path, detail::EncodePath::EDITED);
        EXPECT_EQ(*saved_extended_character.value(), extended_character_json);

        InventoryBundleRecord inventory;
        ObjectRecord item;
        item.prototype = domain_ids::ObjVnum { 100 };
        item.loaded_by = historical;
        inventory.objects.push_back(item);
        InventoryBundleRecord::Follower& follower = inventory.followers.emplace_back();
        follower.objects.push_back(item);
        expect_saves_and_reloads(inventory, "\"loaded_by\":" + historical_text);
        const Result<std::string> saved_inventory = encode_inventory(inventory);
        ASSERT_TRUE(saved_inventory);
        const Result<InventoryBundleRecord> loaded_inventory = decode_inventory(*saved_inventory.value());
        ASSERT_TRUE(loaded_inventory);
        const InventoryBundleRecord& reloaded = *loaded_inventory.value();
        EXPECT_EQ(std::get<std::int64_t>(reloaded.objects.front().loaded_by), historical);
        EXPECT_EQ(std::get<std::int64_t>(reloaded.followers.front().objects.front().loaded_by),
            historical);
        const std::string extended_inventory_json
            = replace_first(*saved_inventory.value(), R"("timer":)", R"("ext":1,"timer":)");
        const Result<InventoryBundleRecord> decoded_extended_inventory = decode_inventory(extended_inventory_json);
        ASSERT_TRUE(decoded_extended_inventory);
        const Result<std::string> saved_extended_inventory
            = detail::encode_inventory_with_path(*decoded_extended_inventory.value(), encode_path);
        ASSERT_TRUE(saved_extended_inventory);
        EXPECT_EQ(encode_path, detail::EncodePath::EDITED);
        EXPECT_EQ(*saved_extended_inventory.value(), extended_inventory_json);

        BankVaultRecord vault;
        BankVaultRecord::Slot& deposit = vault.slots.emplace_back();
        deposit.objects.push_back(item);
        deposit.objects.front().wear_position = 0;
        const Result<std::string> encoded_vault = encode_vault(vault);
        ASSERT_TRUE(encoded_vault);
        const Result<BankVaultRecord> decoded_vault = decode_vault(*encoded_vault.value());
        ASSERT_TRUE(decoded_vault);
        EXPECT_EQ(
            std::get<std::int64_t>(decoded_vault.value()->slots.front().objects.front().loaded_by),
            historical);
    }

    CharacterRecord zero_historical;
    zero_historical.name = "Elder";
    zero_historical.owner = static_cast<std::int64_t>(0);
    EXPECT_FALSE(encode_character(zero_historical));
}

TEST(PlayerCodec, EncodePathRoutesInventoryAndRichCharacterThroughEveryBranch)
{
    InventoryBundleRecord inventory;
    inventory.saved_at = 1700000000;
    ObjectRecord item;
    item.prototype = domain_ids::ObjVnum { 1234 };
    item.extra_flags = 0x80000000u;
    item.values = { -1, 0, 5, 10, 32767 };
    item.enchants.push_back({ 1, 2, -5 });
    inventory.objects.push_back(item);
    inventory.aliases.push_back({ "k", "kill orc" });
    InventoryBundleRecord::Follower& follower = inventory.followers.emplace_back();
    follower.objects.push_back(item);

    detail::EncodePath encode_path = detail::EncodePath::EDITED;
    const Result<std::string> fresh_inventory = detail::encode_inventory_with_path(inventory, encode_path);
    ASSERT_TRUE(fresh_inventory);
    EXPECT_EQ(encode_path, detail::EncodePath::FRESH);
    const std::string expected_inventory_json = render_record(inventory);
    EXPECT_EQ(*fresh_inventory.value(), expected_inventory_json);

    const Result<InventoryBundleRecord> decoded_inventory = decode_inventory(*fresh_inventory.value());
    ASSERT_TRUE(decoded_inventory);
    const Result<std::string> unchanged_inventory
        = detail::encode_inventory_with_path(*decoded_inventory.value(), encode_path);
    ASSERT_TRUE(unchanged_inventory);
    EXPECT_EQ(encode_path, detail::EncodePath::UNCHANGED);
    EXPECT_EQ(*unchanged_inventory.value(), *fresh_inventory.value());

    InventoryBundleRecord gold_edited = *decoded_inventory.value();
    gold_edited.gold += 250;
    gold_edited.objects.front().timer = 9;
    const Result<std::string> int_diff_inventory = detail::encode_inventory_with_path(gold_edited, encode_path);
    ASSERT_TRUE(int_diff_inventory);
    EXPECT_EQ(encode_path, detail::EncodePath::INTEGER_EDIT);
    const std::string expected_gold_edited_json = render_record(gold_edited);
    EXPECT_EQ(*int_diff_inventory.value(), expected_gold_edited_json);

    InventoryBundleRecord alias_added = *decoded_inventory.value();
    alias_added.aliases.push_back({ "zz", "flee" });
    const Result<std::string> rewritten_inventory = detail::encode_inventory_with_path(alias_added, encode_path);
    ASSERT_TRUE(rewritten_inventory);
    EXPECT_EQ(encode_path, detail::EncodePath::CANONICAL_REWRITE);
    const std::string expected_alias_added_json = render_record(alias_added);
    EXPECT_EQ(*rewritten_inventory.value(), expected_alias_added_json);

    const std::string extended_inventory_json
        = replace_first(*fresh_inventory.value(), R"("rent":{)", R"("ext":1,"rent":{)");
    const Result<InventoryBundleRecord> decoded_extended_inventory = decode_inventory(extended_inventory_json);
    ASSERT_TRUE(decoded_extended_inventory);
    InventoryBundleRecord extended_edited = *decoded_extended_inventory.value();
    extended_edited.gold += 1;
    const Result<std::string> edited_inventory = detail::encode_inventory_with_path(extended_edited, encode_path);
    ASSERT_TRUE(edited_inventory);
    EXPECT_EQ(encode_path, detail::EncodePath::EDITED);
    EXPECT_NE(edited_inventory.value()->find(R"("ext":1,)"), std::string::npos);

    CharacterRecord character;
    character.name = "Hero";
    character.title = "of \"Arda\"\t\\";
    character.description = "Line1\nLine2";
    character.persistent_id = domain_ids::PersistentId { UINT64_MAX };
    character.owner = static_cast<std::int64_t>(-5000000000LL);
    character.birth = INT32_MIN;
    character.skills[1] = 85;
    character.skills[125] = 42;
    character.talks = { 10, 0, 75 };
    character.professions[2] = { 12, 7, 7, 4000 };
    character.player_flags = { "siteok" };
    character.preference_flags = { "brief", "advanced_prompt" };
    character.colors["narrate"] = { { "ansi16", 6 }, { "default", 0 } };
    character.colors["say"] = { { "truecolor", 11, 220, 200, 120 }, { "ansi16", 0 } };
    character.affects.emplace_back().type = 7;
    character.affects.front().flags = { "flying", "hallucinate" };
    character.affected_flags = { "flying", "hallucinate" };

    const Result<std::string> fresh_character = detail::encode_character_with_path(character, encode_path);
    ASSERT_TRUE(fresh_character);
    EXPECT_EQ(encode_path, detail::EncodePath::FRESH);
    const std::string expected_character_json = render_record(character);
    EXPECT_EQ(*fresh_character.value(), expected_character_json);

    const Result<CharacterRecord> decoded_character = decode_character(*fresh_character.value());
    ASSERT_TRUE(decoded_character);
    const Result<std::string> unchanged_character
        = detail::encode_character_with_path(*decoded_character.value(), encode_path);
    ASSERT_TRUE(unchanged_character);
    EXPECT_EQ(encode_path, detail::EncodePath::UNCHANGED);

    CharacterRecord int_edited = *decoded_character.value();
    int_edited.points.gold = 31337;
    int_edited.affects.front().duration = 12;
    int_edited.professions[2].experience = 5000;
    const Result<std::string> int_diff_character = detail::encode_character_with_path(int_edited, encode_path);
    ASSERT_TRUE(int_diff_character);
    EXPECT_EQ(encode_path, detail::EncodePath::INTEGER_EDIT);
    const std::string expected_int_edited_json = render_record(int_edited);
    EXPECT_EQ(*int_diff_character.value(), expected_int_edited_json);

    CharacterRecord color_added = *decoded_character.value();
    color_added.colors["chat"] = { { "ansi16", 3 }, { "default", 0 } };
    const Result<std::string> rewritten_character = detail::encode_character_with_path(color_added, encode_path);
    ASSERT_TRUE(rewritten_character);
    EXPECT_EQ(encode_path, detail::EncodePath::CANONICAL_REWRITE);
    const std::string expected_color_added_json = render_record(color_added);
    EXPECT_EQ(*rewritten_character.value(), expected_color_added_json);

    const std::string extended_character_json
        = replace_first(*fresh_character.value(), R"("title":)", R"("ext":1,"title":)");
    const Result<CharacterRecord> decoded_extended_character = decode_character(extended_character_json);
    ASSERT_TRUE(decoded_extended_character);
    CharacterRecord extended_character = *decoded_extended_character.value();
    extended_character.points.gold = 5;
    const Result<std::string> edited_character = detail::encode_character_with_path(extended_character, encode_path);
    ASSERT_TRUE(edited_character);
    EXPECT_EQ(encode_path, detail::EncodePath::EDITED);
    EXPECT_NE(edited_character.value()->find(R"("ext":1,)"), std::string::npos);
}

TEST(PlayerCodec, TruncatesALoadedAliasKeywordOverTheLimit)
{
    InventoryBundleRecord inventory;
    inventory.aliases.push_back({ "k", "look" });
    const Result<std::string> saved = encode_inventory(inventory);
    ASSERT_TRUE(saved);
    const std::string long_keyword(detail::MAX_ALIAS_KEYWORD_LENGTH + 1, 'a');
    const std::string source
        = replace_first(*saved.value(), R"("keyword":"k")", "\"keyword\":\"" + long_keyword + "\"");

    const Result<InventoryBundleRecord> loaded = decode_inventory(source);
    ASSERT_TRUE(loaded);
    EXPECT_EQ(loaded.value()->aliases.front().keyword,
        std::string(detail::MAX_ALIAS_KEYWORD_LENGTH, 'a'));
    // An unchanged record keeps the long keyword in its file.
    const Result<std::string> saved_again = encode_inventory(*loaded.value());
    ASSERT_TRUE(saved_again);
    EXPECT_EQ(*saved_again.value(), source);
}

TEST(PlayerCodec, DefaultColorIsSavedWithoutItsStaleValue)
{
    CharacterRecord character;
    character.name = "Painter";
    character.colors["narrate"] = { { "default", 9 }, { "default", 3 } };
    expect_saves_and_reloads(character,
        R"("colors":{"narrate":{"background":{"mode":"default"},"foreground":{"mode":"default"}}})");
}

TEST(PlayerCodec, IntegerEditOfACanonicalSaveEqualsAFreshSave)
{
    // Longer, shorter and negative values, inside and outside CANONICAL_INT_EDIT_KEYS.
    CharacterRecord character;
    character.name = "Miser";
    character.points.gold = 100000;
    character.affects.emplace_back().type = 3;
    const Result<std::string> saved_character = encode_character(character);
    ASSERT_TRUE(saved_character);
    const Result<CharacterRecord> loaded_character = decode_character(*saved_character.value());
    ASSERT_TRUE(loaded_character);
    CharacterRecord edited_character = *loaded_character.value();
    edited_character.points.gold = 7;
    edited_character.points.experience = -250;
    edited_character.affects.front().duration = 48;
    edited_character.last_logon = 1700000000;
    const Result<std::string> spent = encode_character(edited_character);
    ASSERT_TRUE(spent);
    EXPECT_EQ(*spent.value(), render_record(edited_character));
    edited_character.level = 12;
    edited_character.points.bodypart_hit[0] = 9;
    const Result<std::string> levelled = encode_character(edited_character);
    ASSERT_TRUE(levelled);
    EXPECT_EQ(*levelled.value(), render_record(edited_character));

    InventoryBundleRecord inventory;
    inventory.objects.emplace_back().prototype = domain_ids::ObjVnum { 100 };
    inventory.objects.emplace_back().prototype = domain_ids::ObjVnum { 200 };
    const Result<std::string> saved_inventory = encode_inventory(inventory);
    ASSERT_TRUE(saved_inventory);
    const Result<InventoryBundleRecord> loaded_inventory = decode_inventory(*saved_inventory.value());
    ASSERT_TRUE(loaded_inventory);
    InventoryBundleRecord edited_inventory = *loaded_inventory.value();
    edited_inventory.gold = 31337;
    edited_inventory.saved_at = -1;
    edited_inventory.objects.back().timer = -1;
    edited_inventory.objects.back().weight = 450;
    const Result<std::string> decayed = encode_inventory(edited_inventory);
    ASSERT_TRUE(decayed);
    EXPECT_EQ(*decayed.value(), render_record(edited_inventory));
    edited_inventory.objects.front().values[2] = 6;
    const Result<std::string> refilled = encode_inventory(edited_inventory);
    ASSERT_TRUE(refilled);
    EXPECT_EQ(*refilled.value(), render_record(edited_inventory));
}

TEST(PlayerCodec, StructuralEditKeepsACanonicalSaveCanonical)
{
    CharacterRecord character;
    character.name = "Pupil";
    character.skills[5] = 40;
    character.colors["say"].foreground = { "ansi16", 2 };
    const Result<std::string> saved_character = encode_character(character);
    ASSERT_TRUE(saved_character);
    const Result<CharacterRecord> loaded_character = decode_character(*saved_character.value());
    ASSERT_TRUE(loaded_character);
    CharacterRecord taught = *loaded_character.value();
    // Each new member sorts before the one the source holds.
    taught.skills[13] = 20;
    taught.colors["chat"].foreground = { "ansi16", 4 };
    taught.talks[1] = 60;
    taught.affects.emplace_back().type = 9;
    const Result<std::string> saved_taught = encode_character(taught);
    ASSERT_TRUE(saved_taught);
    EXPECT_EQ(*saved_taught.value(), render_record(taught));
    EXPECT_NE(saved_taught.value()->find(R"("skills":{"bash":20,"spears":40})"), std::string::npos);

    InventoryBundleRecord inventory;
    ObjectRecord item;
    item.prototype = domain_ids::ObjVnum { 100 };
    inventory.objects.push_back(item);
    InventoryBundleRecord::Follower& companion = inventory.followers.emplace_back();
    companion.prototype = domain_ids::MobVnum { 4001 };
    const Result<std::string> saved_inventory = encode_inventory(inventory);
    ASSERT_TRUE(saved_inventory);
    const Result<InventoryBundleRecord> loaded_inventory = decode_inventory(*saved_inventory.value());
    ASSERT_TRUE(loaded_inventory);
    InventoryBundleRecord equipped = *loaded_inventory.value();
    item.prototype = domain_ids::ObjVnum { 300 };
    item.enchants.push_back({ 1, 1, 6 });
    equipped.objects.insert(equipped.objects.begin(), item);
    equipped.followers.front().objects.push_back(equipped.objects.back());
    equipped.objects.pop_back();
    equipped.aliases.push_back({ "k", "kill" });
    const Result<std::string> saved_equipped = encode_inventory(equipped);
    ASSERT_TRUE(saved_equipped);
    EXPECT_EQ(*saved_equipped.value(), render_record(equipped));

    // The rewritten save is canonical again.
    const Result<InventoryBundleRecord> reloaded = decode_inventory(*saved_equipped.value());
    ASSERT_TRUE(reloaded);
    InventoryBundleRecord emptied = *reloaded.value();
    emptied.objects.clear();
    emptied.followers.clear();
    const Result<std::string> saved_emptied = encode_inventory(emptied);
    ASSERT_TRUE(saved_emptied);
    EXPECT_EQ(*saved_emptied.value(), render_record(emptied));
}

TEST(PlayerCodec, StructuralEditAppendsMembersWhenACharacterMayNotBeReordered)
{
    constexpr std::size_t BASH_SLOT = 13;
    constexpr std::size_t HIGH_SLOT = 200;
    CharacterRecord character;
    character.name = "Oddity";
    character.skills[HIGH_SLOT] = 5;
    character.colors["say"].foreground = { "ansi16", 2 };
    const Result<std::string> saved = encode_character(character);
    ASSERT_TRUE(saved);
    const Result<CharacterRecord> loaded = decode_character(*saved.value());
    ASSERT_TRUE(loaded);

    // A skill past the end of SKILLS, in the record and its source.
    CharacterRecord learned = *loaded.value();
    learned.skills[BASH_SLOT] = 20;
    const Result<std::string> saved_learned = encode_character(learned);
    ASSERT_TRUE(saved_learned);
    EXPECT_NE(saved_learned.value()->find(R"("skills":{"skill_200":5,"bash":20})"), std::string::npos);

    // The same skill in the source only.
    learned.skills[HIGH_SLOT] = 0;
    learned.skills[BASH_SLOT] = 0;
    learned.colors["chat"].foreground = { "ansi16", 4 };
    const Result<std::string> saved_forgotten = encode_character(learned);
    ASSERT_TRUE(saved_forgotten);
    EXPECT_NE(saved_forgotten.value()->find(R"("skills":{})"), std::string::npos);
    const std::size_t say_position = saved_forgotten.value()->find(R"("say":)");
    const std::size_t chat_position = saved_forgotten.value()->find(R"("chat":)");
    ASSERT_NE(say_position, std::string::npos);
    ASSERT_NE(chat_position, std::string::npos);
    EXPECT_LT(say_position, chat_position);

    // An RGB fallback outside the palette, which saving replaces with the nearest color.
    character.skills[HIGH_SLOT] = 0;
    const Result<std::string> saved_plain = encode_character(character);
    ASSERT_TRUE(saved_plain);
    const Result<CharacterRecord> loaded_plain = decode_character(*saved_plain.value());
    ASSERT_TRUE(loaded_plain);
    CharacterRecord recolored = *loaded_plain.value();
    recolored.colors["chat"].foreground = { "truecolor", 99, 255, 255, 255 };
    const Result<std::string> saved_recolored = encode_character(recolored);
    ASSERT_TRUE(saved_recolored);
    const std::size_t old_slot_position = saved_recolored.value()->find(R"("say":)");
    const std::size_t new_slot_position = saved_recolored.value()->find(R"("chat":)");
    ASSERT_NE(old_slot_position, std::string::npos);
    ASSERT_NE(new_slot_position, std::string::npos);
    EXPECT_LT(old_slot_position, new_slot_position);
}

TEST(PlayerCodec, RefusesToSaveOverAnUnreadableSource)
{
    CharacterRecord character;
    character.name = "Hero";
    const Result<std::string> saved = encode_character(character);
    ASSERT_TRUE(saved);
    const std::string invalid_field = replace_first(*saved.value(), R"("race":0)", R"("race":256)");
    const std::string repeated_key
        = replace_first(*saved.value(), R"("race":0)", R"("race":0,"race":0)");
    const std::string cut_short = saved.value()->substr(0, saved.value()->size() / 2);
    for (const std::string& unreadable_source : { invalid_field, repeated_key, cut_short }) {
        CharacterRecord record = character;
        record.source_json = unreadable_source;
        const Result<std::string> encoded = encode_character(record);
        ASSERT_FALSE(encoded) << unreadable_source;
        EXPECT_EQ(*encoded.error(), CodecError::INVALID_RECORD);
    }
}
} // namespace rots::persistence_codec
