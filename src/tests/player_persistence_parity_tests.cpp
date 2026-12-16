#include "../account_management_storage.h"
#include "../character_json.h"
#include "../color.h"
#include "../exploits_json.h"
#include "../mob_progs/banker.h"
#include "../objects_json.h"
#include "rots/persistence_codec/legacy_migration_adapter.h"
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <map>
#include <set>
#include <type_traits>

extern struct player_index_element* player_table;
extern int top_of_p_table;

namespace {
using namespace rots::persistence_codec;
namespace disk = std::filesystem;

// The old loader prints the value of any line beginning with K. No player
// field uses that prefix, but split host text can. Leave descriptions intact.
std::string private_oracle_input(std::string bytes)
{
    std::size_t position = 0;
    while (position < bytes.size()) {
        auto end = bytes.find_first_of("\r\n", position);
        if (end != bytes.npos && end - position >= 12 && bytes.compare(position, 11, "description") == 0
            && std::string_view(" \t\v\f").find(bytes[position + 11]) != std::string_view::npos) {
            end = bytes.find('~', end);
        } else if (bytes[position] == 'K' || bytes[position] == 'k') {
            bytes[position] = 'J'; // Explicitly ignored by the legacy switch.
        }
        if (end == bytes.npos) {
            break;
        }
        position = bytes.find_first_not_of("\r\n", end + 1);
    }
    return bytes;
}

// Supply only the index lookup required by the old text loader. Restore the server globals
// before doing any assertions. Never print file contents or real player names.
std::string compare_player(const std::string& bytes)
{
    const auto parsed = LegacyMigrationAdapter::player(bytes);
    if (!parsed) {
        return *parsed.error() == CodecError::Malformed ? "syntax" : "invalid";
    }
    char lookup[] = "fixture";
    player_index_element fixture { };
    fixture.name = lookup;
    auto* saved = player_table;
    const auto previous = top_of_p_table;
    player_table = &fixture;
    top_of_p_table = 0;
    char_file_u stored { };
    const auto loaded = load_char_from_text(lookup, private_oracle_input(bytes).c_str(), &stored);
    player_table = saved;
    top_of_p_table = previous;
    if (loaded < 0) {
        return "legacy";
    }
    const auto expected = character_json::serialize_character_to_json(character_json::character_data_from_store(stored));
    const auto encoded = encode_character(*parsed.value());
    character_json::CharacterData actual;
    if (!encoded || !character_json::deserialize_character_from_json(*encoded.value(), &actual)) {
        return "write";
    }
    char_file_u applied { };
    if (!character_json::apply_character_data_to_store(actual, &applied)) {
        return "application";
    }
    for (int index = 0; index < MAX_COLOR_FIELDS; ++index) {
        if (stored.profs.colors[index] != applied.profs.colors[index]) {
            return "palette";
        }
    }
    // The JSON projections alone cannot expose an unnamed bit lost by both writers.
    std::size_t packed = 0;
    for (const auto& effect : stored.affected) {
        if (effect.type && effect.bitvector != applied.affected[packed++].bitvector) {
            return "affect bits";
        }
    }
    const auto written = character_json::serialize_character_to_json(actual);
    if (expected != written) {
        const auto difference = std::mismatch(expected.begin(), expected.end(), written.begin(), written.end());
        return "fields line " + std::to_string(1 + std::count(expected.begin(), difference.first, '\n'));
    }
    const auto decoded = decode_character(expected);
    if (!decoded) {
        return "read";
    }
    const auto fresh = encode_character(*decoded.value());
    if (!fresh || *fresh.value() != expected) {
        return "source";
    }
    auto clean = *decoded.value();
    clean.source_json.clear();
    const auto rebuilt = encode_character(clean);
    character_json::CharacterData checked;
    return rebuilt && character_json::deserialize_character_from_json(*rebuilt.value(), &checked)
            && character_json::serialize_character_to_json(checked) == expected
        ? ""
        : "projection";
}

// A successful binary write can still encode an early section delimiter.
std::string check_binary_round_trip(const objects_json::ObjectSaveData& data)
{
    std::string bytes;
    if (!objects_json::object_save_data_to_binary(data, &bytes)) {
        return "narrowing";
    }
    objects_json::ObjectSaveData restored;
    if (!objects_json::object_save_data_from_binary(bytes, &restored)) {
        return "binary read";
    }
    // Only the JSON representation carries the bundle schema revision.
    restored.version = data.version;
    return objects_json::first_differing_field(data, restored);
}

std::string compare_inventory(const std::string& bytes)
{
    const auto parsed = LegacyMigrationAdapter::inventory(bytes);
    objects_json::ObjectSaveData original;
    if (!objects_json::legacy_object_save_data_from_binary(bytes, &original)) {
        return parsed ? "unexpected acceptance" : "malformed";
    }
    if (!parsed) {
        return "invalid";
    }
    const auto encoded = encode_inventory(*parsed.value());
    objects_json::ObjectSaveData actual;
    if (!encoded || !objects_json::deserialize_objects_from_json(*encoded.value(), &actual)) {
        return "write";
    }
    const auto difference = check_binary_round_trip(actual);
    if (!difference.empty()) {
        return difference;
    }
    // The server's binary reader defaults to the current version. Its migration
    // writer explicitly labels converted equipment for first-login inference.
    original.version = objects_json::OBJECTS_SCHEMA_VERSION_UNRECORDED_ENCHANTS;
    const auto expected = objects_json::serialize_objects_to_json(original);
    const auto decoded = decode_inventory(expected);
    if (!decoded) {
        return "read";
    }
    const auto fresh = encode_inventory(*decoded.value());
    if (!fresh || *fresh.value() != expected) {
        return "source";
    }
    auto clean = *decoded.value();
    clean.source_json.clear();
    const auto rebuilt = encode_inventory(clean);
    objects_json::ObjectSaveData checked;
    if (!rebuilt || !objects_json::deserialize_objects_from_json(*rebuilt.value(), &checked) || !objects_json::first_differing_field(original, checked).empty()) {
        return "projection";
    }
    return objects_json::first_differing_field(original, actual);
}

std::string compare_history(const std::string& bytes)
{
    const auto parsed = LegacyMigrationAdapter::exploits(bytes);
    exploits_json::ExploitHistoryData original;
    if (!exploits_json::exploit_records_from_binary(bytes, &original.records)) {
        return parsed ? "unexpected acceptance" : "malformed";
    }
    if (!parsed) {
        return "invalid";
    }
    const auto encoded = encode_exploits(*parsed.value());
    exploits_json::ExploitHistoryData actual;
    if (!encoded || !exploits_json::deserialize_exploits_from_json(*encoded.value(), &actual)) {
        return "write";
    }
    const auto expected = exploits_json::serialize_exploits_to_json(original);
    const auto decoded = decode_exploits(expected);
    if (!decoded) {
        return "read";
    }
    const auto fresh = encode_exploits(*decoded.value());
    if (!fresh || *fresh.value() != expected) {
        return "source";
    }
    auto clean = *decoded.value();
    clean.source_json.clear();
    const auto rebuilt = encode_exploits(clean);
    exploits_json::ExploitHistoryData checked;
    if (!rebuilt || !exploits_json::deserialize_exploits_from_json(*rebuilt.value(), &checked) || !exploits_json::first_differing_field(original.records, checked.records).empty()) {
        return "projection";
    }
    return exploits_json::first_differing_field(original.records, actual.records);
}

TEST(PlayerPersistenceParity, KeepsHostContinuationsOutOfComparisonOutput)
{
    const std::string input = "#player\nversion     1\nname        Aux\nidnum       91000\n"
                              "host        example\nK12345678901PRIVATE_MARKER\nk12345678901PRIVATE_MARKER\n"
                              "description \nKeep this description~\nend\n";
    testing::internal::CaptureStdout();
    const auto result = compare_player(input);
    const auto output = testing::internal::GetCapturedStdout();
    EXPECT_EQ(result, "");
    EXPECT_TRUE(output.empty());
}

TEST(PlayerPersistenceParity, ReadsLegacySavesAndReturnsEverySerializedField)
{
    EXPECT_EQ(compare_player("#player\nversion     1\nname        Aux\nlevel       19\nidnum       75000\n"
                             "host        example\ncontinuation\n"
                             "description \nline one\nline two~\npref        -2147483648\ntactics     99\n"
                             "color_mask  3\ncolorfg     1 2 4 11 22 33\ncolorbg     3 1 2 0 0 0\ntmpstats    1 2 3 4 5 6\npermabil     93 4 5 0\nprof_coef   1 28\n"
                             "talks       2 63\nskills      9 87\naffect      3 5 9 7 3 1\nend\n"),
        "");
    objects_json::ObjectSaveData objects;
    objects.rent.spare0 = -2;
    objects.rent.spare3 = 81;
    objects.rent.spare7 = 9000;
    objects.rent.time = 18722;
    auto& item = objects.objects.emplace_back();
    item.version = 7;
    item.item_number = 99876;
    item.enchants.push_back({ 1, 2, -3 });
    item.values[3] = -100;
    item.affects[1].modifier = 70000;
    auto& follower = objects.followers.emplace_back();
    follower.fol_vnum = 45;
    follower.mount_vnum = 61;
    follower.flag_config = 3;
    follower.objects.push_back(item);
    objects.aliases.push_back({ "abc", "say test" });
    std::string binary;
    ASSERT_TRUE(objects_json::object_save_data_to_binary(objects, &binary));
    EXPECT_EQ(compare_inventory(binary), "");
    exploit_record event { };
    event.lVictimID = -112;
    event.iIntParam = 70000;
    exploit_record other { };
    other.iVictimLevel = 42;
    ASSERT_TRUE(exploits_json::exploit_records_to_binary({ event, other }, &binary));
    EXPECT_EQ(compare_history(binary), "");
}

TEST(PlayerPersistenceParity, ServerReadsLegacyAccountColorsAndLimitsSkippedIntegers)
{
    account::AccountData restored;
    ASSERT_TRUE(account::deserialize_account_from_json(R"({"version":1,"account_name":"fixture","preferences":{"colors":{"reserved_15":4,"chat":15,"say":-1}},"extension":[9223372036854775807]})", &restored, nullptr));
    EXPECT_EQ(restored.preferences.colors[COLOR_MOB], 4);
    EXPECT_EQ(restored.preferences.color_settings[COLOR_CHAT].foreground.ansi, 15);
    EXPECT_EQ(restored.preferences.color_settings[COLOR_SAY].foreground.ansi, 255);
    EXPECT_FALSE(account::deserialize_account_from_json(R"({"version":1,"account_name":"fixture","extension":[9223372036854775808]})", &restored, nullptr));
}

TEST(PlayerPersistenceParity, ServerDefaultsOmittedHistoryFieldsAndRejectsWrongTypes)
{
    exploits_json::ExploitHistoryData history;
    ASSERT_TRUE(exploits_json::deserialize_exploits_from_json(R"({"records":[{"type":7},{}]})", &history));
    ASSERT_EQ(history.records.size(), 2u);
    EXPECT_EQ(history.records.front().type, 7);
    EXPECT_EQ(history.records.front().lVictimID, 0);
    EXPECT_EQ(history.records.back().type, 0);
    EXPECT_STREQ(history.records.back().chtime, "");
    EXPECT_FALSE(exploits_json::deserialize_exploits_from_json(R"({"records":[{"type":false}]})", &history));
    ASSERT_TRUE(exploits_json::deserialize_exploits_from_json("{}", &history));
    EXPECT_TRUE(history.records.empty());
}

TEST(PlayerPersistenceParity, FreshAccountAndVaultFilesLoadThroughCurrentServer)
{
    account::AccountData original;
    original.account_name = "fixture";
    original.normalized_email = "fixture@example.com";
    original.password_hash = "fake";
    original.verification_attempt_count = 4;
    original.preferences.present = true;
    original.preferences.preference_flags = 1;
    const auto source = account::serialize_account_to_json(original);
    const auto decoded = decode_account(source);
    ASSERT_TRUE(decoded);
    auto copy = *decoded.value();
    copy.source_json.clear();
    const auto encoded = encode_account(copy);
    ASSERT_TRUE(encoded);
    account::AccountData restored;
    ASSERT_TRUE(account::deserialize_account_from_json(*encoded.value(), &restored, nullptr));
    EXPECT_EQ(account::serialize_account_to_json(restored), source);
    bank_vault vault;
    vault.coins = 808;
    auto& slot = vault.slots.emplace_back();
    slot.deposited = 123;
    auto& deposited = slot.objects.emplace_back();
    deposited.item_number = 1122;
    deposited.values[4] = -65432;
    deposited.extra_flags = -65432;
    const auto saved = serialize_bank_vault(vault);
    const auto portable = decode_vault(saved);
    ASSERT_TRUE(portable);
    auto contents = *portable.value();
    contents.source_json.clear();
    const auto output = encode_vault(contents);
    ASSERT_TRUE(output);
    bank_vault reopened;
    std::string failure;
    ASSERT_TRUE(deserialize_bank_vault(*output.value(), &reopened, &failure));
    EXPECT_EQ(serialize_bank_vault(reopened), saved);
}

// Decode the old and regenerated records through the server. Compare every field
// via the existing serializers as well as checking the independent lossless path.
template <class Legacy, class Decode, class Encode, class Load, class Save>
std::string compare_native(const std::string& bytes, Decode decode, Encode encode, Load load, Save save)
{
    Legacy original { };
    std::string error;
    auto parsed = decode(bytes);
    if (!load(bytes, &original, &error)) {
        return parsed ? "unexpected acceptance" : "malformed";
    }
    if (!parsed) {
        return "read";
    }
    auto record = *parsed.value();
    auto unchanged = encode(record);
    if (!unchanged || *unchanged.value() != bytes) {
        return "source";
    }
    record.source_json.clear();
    const auto rebuilt = encode(record);
    Legacy actual { };
    if (!rebuilt || !load(*rebuilt.value(), &actual, &error) || save(original) != save(actual)) {
        return "projection";
    }
    if constexpr (std::is_same_v<Legacy, objects_json::ObjectSaveData>) {
        return check_binary_round_trip(actual);
    }
    if constexpr (std::is_same_v<Legacy, character_json::CharacterData>) {
        char_file_u stored { };
        if (!character_json::apply_character_data_to_store(actual, &stored)) {
            return "application";
        }
    }
    return { };
}

std::string native_file(const disk::path& file, int depth, const std::string& bytes)
{
    if (file.filename() == "account.json" || depth == 1) {
        return compare_native<account::AccountData>(bytes, decode_account, encode_account, account::deserialize_account_from_json, account::serialize_account_to_json);
    }
    const auto extension = file.stem().extension();
    if (extension == ".character") {
        return compare_native<character_json::CharacterData>(bytes, decode_character, encode_character, character_json::deserialize_character_from_json, character_json::serialize_character_to_json);
    }
    if (extension == ".objects") {
        return compare_native<objects_json::ObjectSaveData>(bytes, decode_inventory, encode_inventory, objects_json::deserialize_objects_from_json, objects_json::serialize_objects_to_json);
    }
    if (extension == ".exploits") {
        return compare_native<exploits_json::ExploitHistoryData>(bytes, decode_exploits, encode_exploits, exploits_json::deserialize_exploits_from_json, exploits_json::serialize_exploits_to_json);
    }
    if (file.filename() == "vault_light.json" || file.filename() == "vault_dark.json" || file.filename() == "vault_third.json") {
        return compare_native<bank_vault>(bytes, decode_vault, encode_vault, deserialize_bank_vault, serialize_bank_vault);
    }
    return "unknown file";
}

// Opt-in comparison against a trusted read-only snapshot. Diagnostics are counts only.
TEST(PlayerPersistenceParity, OfflineSnapshot)
{
    const auto* directory = std::getenv("ROTS_PLAYER_SNAPSHOT");
    if (!directory) {
        GTEST_SKIP() << "Set ROTS_PLAYER_SNAPSHOT to an offline copy of lib";
    }
    const disk::path root(directory);
    ASSERT_TRUE(root.is_absolute());
    std::set<std::string> exceptions;
    if (const auto* manifest = std::getenv("ROTS_PLAYER_EXCEPTIONS")) {
        std::ifstream lines(manifest);
        ASSERT_TRUE(lines);
        std::string entry;
        while (std::getline(lines, entry)) {
            ASSERT_TRUE(exceptions.insert(entry).second);
        }
        ASSERT_TRUE(lines.eof());
    }
    std::size_t compared = 0;
    for (const std::string format : { "players", "plrobjs", "exploits", "accounts" }) {
        std::map<std::string, std::size_t> failures;
        std::size_t total = 0;
        std::error_code error;
        const auto folder = disk::symlink_status(root / format, error);
        if (error == std::errc::no_such_file_or_directory) {
            std::cout << format << " unavailable in snapshot\n";
            continue;
        }
        ASSERT_FALSE(error);
        ASSERT_TRUE(disk::is_directory(folder));
        disk::recursive_directory_iterator cursor(root / format, error);
        const disk::recursive_directory_iterator end;
        for (; !error && cursor != end; cursor.increment(error)) {
            const auto status = cursor->symlink_status(error);
            ASSERT_FALSE(error);
            ASSERT_FALSE(disk::is_symlink(status));
            if ((format != "accounts" && cursor.depth() != 1) || !disk::is_regular_file(status)) {
                continue;
            }
            const auto& file = cursor->path();
            if ((format == "plrobjs" && file.extension() != ".obj") || (format == "exploits" && file.extension() != ".exploits")) {
                continue;
            }
            if (format == "accounts" && (file.extension() != ".json" || file.stem().extension() == ".migration")) {
                continue;
            }
            std::ifstream input(file, std::ios::binary);
            ASSERT_TRUE(input);
            const std::string bytes((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
            ASSERT_FALSE(input.bad());
            ++total;
            const auto difference = format == "accounts" ? native_file(file, cursor.depth(), bytes) : format == "players" ? compare_player(bytes)
                : format == "plrobjs"                                                                                     ? compare_inventory(bytes)
                                                                                                                          : compare_history(bytes);
            if (!difference.empty() && !exceptions.erase(difference + "\t" + file.lexically_relative(root).generic_string())) {
                ++failures[difference];
            }
        }
        ASSERT_FALSE(error);
        compared += total;
        std::cout << format << " compared " << total << " files\n";
        for (const auto& failure : failures) {
            ADD_FAILURE() << format << " " << failure.first << " count " << failure.second;
        }
    }
    EXPECT_GT(compared, 0u);
    EXPECT_TRUE(exceptions.empty()) << "Remove stale snapshot exceptions";
}
} // namespace
