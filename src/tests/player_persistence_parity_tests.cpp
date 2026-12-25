#include "../account_management_storage.h"
#include "../character_json.h"
#include "../color.h"
#include "../exploits_json.h"
#include "../handler.h"
#include "../mob_progs/banker.h"
#include "../objects_json.h"
#include "rots/json/json_utils.h"
#include "rots/legacy_player_codec/legacy_migration_adapter.h"
#include "rots/persistence_codec/player_codec.h"
#include "scoped_global.h"
#include "temporary_working_directory.h"
#include "test_cleanup.h"
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <iostream>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <vector>

extern struct player_index_element* player_table;
extern int top_of_p_table;

namespace {
using namespace rots::legacy_player_codec;
using namespace rots::persistence_codec;
namespace disk = std::filesystem;

// Returns a player save with the leading K of each line outside the description changed to J. The
// old loader prints the value of a K line, and split host text can start with one.
std::string silence_printed_lines(std::string bytes)
{
    std::size_t position = 0;
    while (position < bytes.size()) {
        std::size_t end = bytes.find_first_of("\r\n", position);
        if (end != bytes.npos && end - position >= 12
            && bytes.compare(position, 11, "description") == 0
            && std::string_view(" \t\v\f").find(bytes[position + 11]) != std::string_view::npos) {
            end = bytes.find('~', end);
        } else if (bytes[position] == 'K' || bytes[position] == 'k') {
            bytes[position] = 'J'; // The old loader skips J lines.
        }

        if (end == bytes.npos) {
            break;
        }
        position = bytes.find_first_not_of("\r\n", end + 1);
    }
    return bytes;
}

// Loads one text save with the server's reader. Returns nothing when the server refuses it.
[[nodiscard]] std::optional<char_file_u> load_with_server(const std::string& bytes)
{
    // The loader looks the name up in the player index, so lend it a one-entry table.
    char lookup[] = "fixture";
    player_index_element fixture { };
    fixture.name = lookup;
    const rots_tests::ScopedGlobal<player_index_element*> lent_table(player_table, &fixture);
    const rots_tests::ScopedGlobal<int> lent_top(top_of_p_table, 0);
    char_file_u stored { };
    const std::string loader_text = silence_printed_lines(bytes);
    if (load_char_from_text(lookup, loader_text.c_str(), &stored) < 0) {
        return std::nullopt;
    }

    return stored;
}

// Checks that the codec and the server's loader read the same character from one text save, and
// that the codec rewrites the server's JSON without loss. Returns an empty string on agreement,
// else a short label for the first failing step that holds no saved text.
// ROTS_PLAYER_EXCEPTIONS files match these labels, so their wording is fixed.
[[nodiscard]] std::string compare_player(const std::string& bytes)
{
    const Result<rots::persistence_dto::CharacterRecord> parsed = LegacyMigrationAdapter::player(bytes);
    if (!parsed) {
        if (*parsed.error() == CodecError::MALFORMED) {
            return "syntax";
        }

        return "invalid";
    }

    const std::optional<char_file_u> loaded = load_with_server(bytes);
    if (!loaded) {
        return "legacy";
    }

    const char_file_u& stored = *loaded;
    const character_json::CharacterData stored_data = character_json::character_data_from_store(stored);
    const std::string expected = character_json::serialize_character_to_json(stored_data);
    const Result<std::string> encoded = encode_character(*parsed.value());
    character_json::CharacterData actual;
    if (!encoded
        || !character_json::deserialize_character_from_json(*encoded.value(), &actual)) {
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
    for (const affected_type& effect : stored.affected) {
        if (!effect.type) {
            continue;
        }

        if (effect.bitvector != applied.affected[packed].bitvector) {
            return "affect bits";
        }

        ++packed;
    }
    const std::string written = character_json::serialize_character_to_json(actual);
    if (expected != written) {
        const auto difference
            = std::mismatch(expected.begin(), expected.end(), written.begin(), written.end());
        const std::ptrdiff_t line_number = 1 + std::count(expected.begin(), difference.first, '\n');
        return "fields line " + std::to_string(line_number);
    }
    const Result<rots::persistence_dto::CharacterRecord> decoded = decode_character(expected);
    if (!decoded) {
        return "read";
    }
    const Result<std::string> fresh = encode_character(*decoded.value());
    if (!fresh || *fresh.value() != expected) {
        return "source";
    }
    rots::persistence_dto::CharacterRecord clean = *decoded.value();
    clean.source_json.clear();
    const Result<std::string> rebuilt = encode_character(clean);
    character_json::CharacterData checked;
    if (!rebuilt || !character_json::deserialize_character_from_json(*rebuilt.value(), &checked)
        || character_json::serialize_character_to_json(checked) != expected) {
        return "projection";
    }

    return { };
}

// Returns the first field that changes when data passes through the binary .obj format, "narrowing"
// when it cannot be written, "binary read" when it cannot be read back, or an empty string.
[[nodiscard]] std::string check_binary_round_trip(const objects_json::ObjectSaveData& data)
{
    std::string bytes;
    if (!objects_json::object_save_data_to_binary(data, &bytes)) {
        return "narrowing";
    }

    // A successful write can still contain an early section delimiter.
    objects_json::ObjectSaveData restored;
    if (!objects_json::object_save_data_from_binary(bytes, &restored)) {
        return "binary read";
    }
    // Only the JSON representation carries the bundle schema revision.
    restored.version = data.version;
    return objects_json::first_differing_field(data, restored);
}

// compare_player for a binary .obj save, also checking that it survives a binary rewrite. Returns
// "malformed" when both readers refuse the bytes, or a field path when the results differ.
[[nodiscard]] std::string compare_inventory(const std::string& bytes)
{
    const Result<rots::persistence_dto::InventoryBundleRecord> parsed = LegacyMigrationAdapter::inventory(bytes);
    objects_json::ObjectSaveData original;
    if (!objects_json::legacy_object_save_data_from_binary(bytes, &original)) {
        if (parsed) {
            return "unexpected acceptance";
        }

        return "malformed";
    }

    if (!parsed) {
        return "invalid";
    }
    const Result<std::string> encoded = encode_inventory(*parsed.value());
    objects_json::ObjectSaveData actual;
    if (!encoded
        || !objects_json::deserialize_objects_from_json(*encoded.value(), &actual)) {
        return "write";
    }
    const std::string difference = check_binary_round_trip(actual);
    if (!difference.empty()) {
        return difference;
    }

    // Migration labels converted saves this way; the binary reader does not.
    original.version = objects_json::OBJECTS_SCHEMA_VERSION_UNRECORDED_ENCHANTS;
    const std::string expected = objects_json::serialize_objects_to_json(original);
    const Result<rots::persistence_dto::InventoryBundleRecord> decoded = decode_inventory(expected);
    if (!decoded) {
        return "read";
    }
    const Result<std::string> fresh = encode_inventory(*decoded.value());
    if (!fresh || *fresh.value() != expected) {
        return "source";
    }
    rots::persistence_dto::InventoryBundleRecord clean = *decoded.value();
    clean.source_json.clear();
    const Result<std::string> rebuilt = encode_inventory(clean);
    objects_json::ObjectSaveData checked;
    if (!rebuilt || !objects_json::deserialize_objects_from_json(*rebuilt.value(), &checked)
        || !objects_json::first_differing_field(original, checked).empty()) {
        return "projection";
    }
    return objects_json::first_differing_field(original, actual);
}

// compare_inventory for a binary exploits save, without the binary rewrite.
[[nodiscard]] std::string compare_history(const std::string& bytes)
{
    const Result<rots::persistence_dto::ExploitHistory> parsed = LegacyMigrationAdapter::exploits(bytes);
    exploits_json::ExploitHistoryData original;
    if (!exploits_json::exploit_records_from_binary(bytes, &original.records)) {
        if (parsed) {
            return "unexpected acceptance";
        }

        return "malformed";
    }

    if (!parsed) {
        return "invalid";
    }
    const Result<std::string> encoded = encode_exploits(*parsed.value());
    exploits_json::ExploitHistoryData actual;
    if (!encoded || !exploits_json::deserialize_exploits_from_json(*encoded.value(), &actual)) {
        return "write";
    }
    const std::string expected = exploits_json::serialize_exploits_to_json(original);
    const Result<rots::persistence_dto::ExploitHistory> decoded = decode_exploits(expected);
    if (!decoded) {
        return "read";
    }
    const Result<std::string> fresh = encode_exploits(*decoded.value());
    if (!fresh || *fresh.value() != expected) {
        return "source";
    }
    rots::persistence_dto::ExploitHistory clean = *decoded.value();
    clean.source_json.clear();
    const Result<std::string> rebuilt = encode_exploits(clean);
    exploits_json::ExploitHistoryData checked;
    if (!rebuilt || !exploits_json::deserialize_exploits_from_json(*rebuilt.value(), &checked)
        || !exploits_json::first_differing_field(original.records, checked.records).empty()) {
        return "projection";
    }
    return exploits_json::first_differing_field(original.records, actual.records);
}

TEST(PlayerPersistenceParity, KeepsHostContinuationsOutOfComparisonOutput)
{
    const std::string input = "#player\nversion     1\nname        Aux\nidnum       91000\n"
                              "host        example\nK12345678901PRIVATE_MARKER\n"
                              "k12345678901PRIVATE_MARKER\n"
                              "description \nKeep this description~\nend\n";
    testing::internal::CaptureStdout();
    const std::string result = compare_player(input);
    const std::string output = testing::internal::GetCapturedStdout();
    EXPECT_EQ(result, "");
    EXPECT_TRUE(output.empty());
}

TEST(PlayerPersistenceParity, AgreesWithTheServerOnLegacyPlayerInventoryAndExploitSaves)
{
    const std::string player = "#player\nversion     1\nname        Aux\nlevel       19\n"
                               "idnum       75000\nhost        example\ncontinuation\n"
                               "description \nline one\nline two~\npref        -2147483648\n"
                               "tactics     99\ncolor_mask  3\ncolorfg     1 2 4 11 22 33\n"
                               "colorbg     3 1 2 0 0 0\ntmpstats    1 2 3 4 5 6\n"
                               "permabil     93 4 5 0\nprof_coef   1 28\ntalks       2 63\n"
                               "skills      9 87\naffect      3 5 9 7 3 1\nend\n";
    EXPECT_EQ(compare_player(player), "");
    objects_json::ObjectSaveData objects;
    objects.rent.spare0 = -2;
    objects.rent.spare3 = 81;
    objects.rent.spare7 = 9000;
    objects.rent.time = 18722;
    objects_json::ObjectRecord& item = objects.objects.emplace_back();
    item.version = 7;
    item.item_number = 99876;
    item.enchants.push_back({ 1, 2, -3 });
    item.values[3] = -100;
    item.affects[1].modifier = 70000;
    objects_json::FollowerData& follower = objects.followers.emplace_back();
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
    const std::string accepted = R"({"version":1,"account_name":"fixture",)"
                                 R"("preferences":{"colors":{"reserved_15":4,"chat":15,"say":-1}},)"
                                 R"("extension":[9223372036854775807]})";
    ASSERT_TRUE(account::deserialize_account_from_json(accepted, &restored, nullptr));
    EXPECT_EQ(restored.preferences.colors[COLOR_MOB], 4);
    EXPECT_EQ(restored.preferences.color_settings[COLOR_CHAT].foreground.ansi, 15);
    EXPECT_EQ(restored.preferences.color_settings[COLOR_SAY].foreground.ansi, 255);
    const std::string refused = R"({"version":1,"account_name":"fixture",)"
                                R"("extension":[9223372036854775808]})";
    EXPECT_FALSE(account::deserialize_account_from_json(refused, &restored, nullptr));
}

TEST(PlayerPersistenceParity, ServerDefaultsOmittedHistoryFieldsAndRejectsWrongTypes)
{
    exploits_json::ExploitHistoryData history;
    ASSERT_TRUE(exploits_json::deserialize_exploits_from_json(
        R"({"records":[{"type":7},{}]})", &history));
    ASSERT_EQ(history.records.size(), 2u);
    EXPECT_EQ(history.records.front().type, 7);
    EXPECT_EQ(history.records.front().lVictimID, 0);
    EXPECT_EQ(history.records.back().type, 0);
    EXPECT_STREQ(history.records.back().chtime, "");
    EXPECT_FALSE(exploits_json::deserialize_exploits_from_json(
        R"({"records":[{"type":false}]})", &history));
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
    const std::string source = account::serialize_account_to_json(original);
    const Result<rots::persistence_dto::AccountRecord> decoded = decode_account(source);
    ASSERT_TRUE(decoded);
    rots::persistence_dto::AccountRecord copy = *decoded.value();
    copy.source_json.clear();
    const Result<std::string> encoded = encode_account(copy);
    ASSERT_TRUE(encoded);
    account::AccountData restored;
    ASSERT_TRUE(account::deserialize_account_from_json(*encoded.value(), &restored, nullptr));
    EXPECT_EQ(account::serialize_account_to_json(restored), source);
    bank_vault vault;
    vault.coins = 808;
    bank_slot& slot = vault.slots.emplace_back();
    slot.deposited = 123;
    objects_json::ObjectRecord& deposited = slot.objects.emplace_back();
    deposited.item_number = 1122;
    deposited.values[4] = -65432;
    deposited.extra_flags = -65432;
    const std::string saved = serialize_bank_vault(vault);
    const Result<rots::persistence_dto::BankVaultRecord> portable = decode_vault(saved);
    ASSERT_TRUE(portable);
    rots::persistence_dto::BankVaultRecord contents = *portable.value();
    contents.source_json.clear();
    const Result<std::string> output = encode_vault(contents);
    ASSERT_TRUE(output);
    bank_vault reopened;
    std::string failure;
    ASSERT_TRUE(deserialize_bank_vault(*output.value(), &reopened, &failure));
    EXPECT_EQ(serialize_bank_vault(reopened), saved);
}

// Checks one JSON save against its server type Legacy: an unedited codec copy keeps its bytes, and
// a copy rebuilt from the typed record loads in the server as the same value. Inventories must also
// survive the binary format, and characters must apply to the store. Returns labels as
// compare_inventory does.
template <class Legacy, class Decode, class Encode, class Load, class Save>
[[nodiscard]] std::string compare_native(
    const std::string& bytes, Decode decode, Encode encode, Load load, Save save)
{
    Legacy original { };
    std::string error;
    const auto parsed = decode(bytes);
    if (!load(bytes, &original, &error)) {
        if (parsed) {
            return "unexpected acceptance";
        }

        return "malformed";
    }

    if (!parsed) {
        return "read";
    }
    auto record = *parsed.value();
    const Result<std::string> unchanged = encode(record);
    if (!unchanged || *unchanged.value() != bytes) {
        return "source";
    }
    record.source_json.clear();
    const Result<std::string> rebuilt = encode(record);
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

// Runs compare_native with the codec and server functions that the file's name calls for. depth is
// the number of directories below accounts/; a file at depth 1 is a flat account file. Returns
// "unknown file" for any other name.
[[nodiscard]] std::string compare_native_file(
    const disk::path& file, int depth, const std::string& bytes)
{
    if (file.filename() == "account.json" || depth == 1) {
        return compare_native<account::AccountData>(bytes, decode_account, encode_account,
            account::deserialize_account_from_json, account::serialize_account_to_json);
    }

    const disk::path extension = file.stem().extension();
    if (extension == ".character") {
        return compare_native<character_json::CharacterData>(bytes, decode_character,
            encode_character, character_json::deserialize_character_from_json,
            character_json::serialize_character_to_json);
    }

    if (extension == ".objects") {
        return compare_native<objects_json::ObjectSaveData>(bytes, decode_inventory,
            encode_inventory, objects_json::deserialize_objects_from_json,
            objects_json::serialize_objects_to_json);
    }

    if (extension == ".exploits") {
        return compare_native<exploits_json::ExploitHistoryData>(bytes, decode_exploits,
            encode_exploits, exploits_json::deserialize_exploits_from_json,
            exploits_json::serialize_exploits_to_json);
    }

    if (file.filename() == "vault_light.json" || file.filename() == "vault_dark.json"
        || file.filename() == "vault_third.json") {
        return compare_native<bank_vault>(
            bytes, decode_vault, encode_vault, deserialize_bank_vault, serialize_bank_vault);
    }

    return "unknown file";
}

// The folders below lib that a snapshot must hold.
constexpr std::string_view SNAPSHOT_FOLDERS[] = { "players", "plrobjs", "exploits", "accounts" };

// Returns the folders missing from the snapshot at root that in_out_exceptions does not name as
// "missing folder<tab><folder>", and removes the exceptions it uses.
[[nodiscard]] std::vector<std::string> unexpected_missing_folders(
    const disk::path& root, std::set<std::string>& in_out_exceptions)
{
    std::vector<std::string> missing;
    for (const std::string_view format : SNAPSHOT_FOLDERS) {
        std::error_code error;
        const disk::file_status folder = disk::symlink_status(root / format, error);
        if (folder.type() != disk::file_type::not_found) {
            continue;
        }

        const std::string name(format);
        const bool is_accepted = in_out_exceptions.erase("missing folder\t" + name) != 0;
        if (!is_accepted) {
            missing.push_back(name);
        }
    }
    return missing;
}

TEST(PlayerPersistenceParity, ASnapshotMayLackOnlyTheFoldersItsExceptionsName)
{
    const rots_tests::TemporaryWorkingDirectory snapshot;
    std::set<std::string> exceptions;
    EXPECT_EQ(unexpected_missing_folders(".", exceptions),
        (std::vector<std::string> { "players", "plrobjs", "exploits", "accounts" }));

    for (const char* folder : { "players", "accounts" }) {
        std::error_code error;
        ASSERT_TRUE(disk::create_directory(folder, error)) << error.message();
    }
    // The second exception names a folder that is present, so it is left for the caller to report.
    exceptions = { "missing folder\tplrobjs", "missing folder\tplayers" };
    EXPECT_EQ(unexpected_missing_folders(".", exceptions), std::vector<std::string> { "exploits" });
    EXPECT_EQ(exceptions, std::set<std::string> { "missing folder\tplayers" });
}

// Runs only when ROTS_PLAYER_SNAPSHOT names an absolute copy of lib. ROTS_PLAYER_EXCEPTIONS may
// name a file of accepted differences, one "<label><tab><path below lib>" per line. The snapshot
// must hold the players, plrobjs, exploits and accounts folders, each with files to compare; one left
// out on purpose needs the line "missing folder<tab><folder>", such as
// "missing folder<tab>accounts", and one that is empty on purpose "empty folder<tab><folder>".
// Output is labels and counts only, because the files hold real players' data.
TEST(PlayerPersistenceParity, AgreesWithTheServerOnEveryOfflineSnapshotFile)
{
    const char* directory = std::getenv("ROTS_PLAYER_SNAPSHOT");
    if (!directory) {
        GTEST_SKIP() << "Set ROTS_PLAYER_SNAPSHOT to an offline copy of lib";
    }
    const disk::path root(directory);
    ASSERT_TRUE(root.is_absolute());
    std::set<std::string> exceptions;
    if (const char* manifest = std::getenv("ROTS_PLAYER_EXCEPTIONS")) {
        std::ifstream lines(manifest);
        ASSERT_TRUE(lines);
        std::string entry;
        while (std::getline(lines, entry)) {
            ASSERT_TRUE(exceptions.insert(entry).second);
        }
        ASSERT_TRUE(lines.eof());
    }
    for (const std::string& folder : unexpected_missing_folders(root, exceptions)) {
        ADD_FAILURE() << "missing folder " << folder;
    }
    std::size_t compared = 0;
    for (const std::string_view format : SNAPSHOT_FOLDERS) {
        std::map<std::string, std::size_t> failures;
        std::size_t total = 0;
        std::error_code error;
        const disk::file_status folder = disk::symlink_status(root / format, error);
        if (folder.type() == disk::file_type::not_found) {
            std::cout << format << " unavailable in snapshot\n";
            continue;
        }
        ASSERT_FALSE(error);
        ASSERT_TRUE(disk::is_directory(folder));
        disk::recursive_directory_iterator cursor(root / format, error);
        const disk::recursive_directory_iterator end;
        for (; !error && cursor != end; cursor.increment(error)) {
            const disk::file_status status = cursor->symlink_status(error);
            ASSERT_FALSE(error);
            ASSERT_FALSE(disk::is_symlink(status));
            if ((format != "accounts" && cursor.depth() != 1) || !disk::is_regular_file(status)) {
                continue;
            }
            const disk::path& file = cursor->path();
            if ((format == "plrobjs" && file.extension() != ".obj")
                || (format == "exploits" && file.extension() != ".exploits")) {
                continue;
            }

            if (format == "accounts"
                && (file.extension() != ".json" || file.stem().extension() == ".migration")) {
                continue;
            }

            std::ifstream input(file, std::ios::binary);
            ASSERT_TRUE(input);
            const std::string bytes(
                (std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
            ASSERT_FALSE(input.bad());
            ++total;
            std::string difference;
            if (format == "accounts") {
                difference = compare_native_file(file, cursor.depth(), bytes);
            } else if (format == "players") {
                difference = compare_player(bytes);
            } else if (format == "plrobjs") {
                difference = compare_inventory(bytes);
            } else {
                difference = compare_history(bytes);
            }

            if (!difference.empty()) {
                const std::string relative_path = file.lexically_relative(root).generic_string();
                const bool is_accepted = exceptions.erase(difference + "\t" + relative_path) != 0;
                if (!is_accepted) {
                    ++failures[difference];
                }
            }
        }
        ASSERT_FALSE(error);
        compared += total;
        std::cout << format << " compared " << total << " files\n";
        if (total == 0) {
            const std::string label = "empty folder\t" + std::string(format);
            const bool is_accepted = exceptions.erase(label) != 0;
            EXPECT_TRUE(is_accepted) << "no files to compare in " << format;
        }

        for (const std::pair<const std::string, std::size_t>& failure : failures) {
            ADD_FAILURE() << format << " " << failure.first << " count " << failure.second;
        }
    }
    EXPECT_GT(compared, 0u);
    EXPECT_TRUE(exceptions.empty()) << "Remove stale snapshot exceptions";
}

// Returns a text save the codec and the server both accept, with lines added before its end line.
[[nodiscard]] std::string player_text(const std::string& lines)
{
    return "#player\nversion     1\nname        Aux\nlevel       19\nidnum       75000\n" + lines
        + "end\n";
}

// Returns the JSON the server would save for a stored character.
[[nodiscard]] std::string server_save_of(const char_file_u& stored)
{
    return character_json::serialize_character_to_json(
        character_json::character_data_from_store(stored));
}

// The server loads each of these text saves and the codec refuses it, so the importer holds the
// character for a person to look at instead of dropping what the server ignores.
TEST(PlayerPersistenceParity, TheCodecRefusesOddTextSavesThatTheServerLoads)
{
    struct OddSave {
        std::string shape; // What is odd about the save.
        std::string text; // The odd save.
        CodecError refusal; // The codec's reason for refusing it.
        std::string same_as; // A save both accept, from which the server loads the same character.
    };
    const std::string plain = player_text("");
    const std::string longest_description(511, 'x');
    const std::string described = player_text("description \n" + longest_description + "~\n");
    const std::vector<OddSave> odd_saves {
        { "affect slot 32", player_text("affect      32 5 9 7 3 0\n"),
            CodecError::INVALID_RECORD, plain },
        { "affect type 0", player_text("affect      0 0 9 7 3 0\n"),
            CodecError::INVALID_RECORD, plain },
        { "affect type 256", player_text("affect      0 256 9 7 3 0\n"),
            CodecError::INVALID_RECORD, plain },
        { "skill slot 256", player_text("skills      256 87\n"),
            CodecError::INVALID_RECORD, plain },
        { "description of 512 bytes",
            player_text("description \n" + longest_description + "y~\n"),
            CodecError::MALFORMED, described },
        { "description header without its trailing space",
            player_text("description\n" + longest_description + "~\n"),
            CodecError::MALFORMED, described },
        { "unknown field", player_text("luck        7\n"), CodecError::INVALID_RECORD, plain },
        { "no version line", "#player\nname        Aux\nlevel       19\nidnum       75000\nend\n",
            CodecError::INVALID_RECORD, plain },
        { "repeated field", player_text("gold        5\ngold        9\n"),
            CodecError::INVALID_RECORD, player_text("gold        9\n") },
        { "text after end", plain + "gold        5\n", CodecError::MALFORMED, plain },
        { "stray short line after password", player_text("password    abcdefg\nxyz\n"),
            CodecError::MALFORMED, player_text("password    abcdefg\n") },
    };
    for (const OddSave& odd_save : odd_saves) {
        SCOPED_TRACE(odd_save.shape);
        const Result<rots::persistence_dto::CharacterRecord> refused
            = LegacyMigrationAdapter::player(odd_save.text);
        EXPECT_FALSE(refused) << "The codec accepts the odd save.";
        if (!refused) {
            EXPECT_EQ(*refused.error(), odd_save.refusal);
        }

        EXPECT_EQ(compare_player(odd_save.same_as), "") << "The plain save is not accepted by both.";
        const std::optional<char_file_u> loaded = load_with_server(odd_save.text);
        const std::optional<char_file_u> expected = load_with_server(odd_save.same_as);
        ASSERT_TRUE(loaded.has_value()) << "The server refuses the odd save.";
        ASSERT_TRUE(expected.has_value());
        EXPECT_EQ(server_save_of(*loaded), server_save_of(*expected));
    }
}

// The codec and the server each hold their own table of saved names. The SavedNames tests compare
// them slot by slot and bit by bit, so a name added to one side alone fails here.

// Marks the slot under test; valid as a skill, a talk and an ANSI color.
constexpr int MARKER = 5;

// Reads a text save that holds one extra line through the codec.
[[nodiscard]] Result<rots::persistence_dto::CharacterRecord> codec_reads_line(
    const std::string& line)
{
    return LegacyMigrationAdapter::player(player_text(line + "\n"));
}

[[nodiscard]] std::string flag_line(const std::string& padded_key, std::uint32_t mask)
{
    return padded_key + std::to_string(static_cast<std::int32_t>(mask));
}

// A character the server accepts, with nothing set.
[[nodiscard]] character_json::CharacterData empty_server_character()
{
    character_json::CharacterData character = character_json::character_data_from_store(char_file_u { });
    character.character_name = "Aux";
    character.idnum = 75000;
    return character;
}

TEST(PlayerPersistenceParity, TheCodecRefusesAffectTypesThatTheServerDropsFromJson)
{
    const character_json::CharacterData plain = empty_server_character();
    char_file_u expected { };
    ASSERT_TRUE(character_json::apply_character_data_to_store(plain, &expected));
    for (const int type : { -1, 256 }) {
        SCOPED_TRACE("affect type " + std::to_string(type));
        character_json::CharacterData character = plain;
        character_json::AffectData& affect = character.affects.emplace_back();
        affect.type = type;
        affect.duration = 9;
        const std::string json = character_json::serialize_character_to_json(character);
        EXPECT_FALSE(decode_character(json)) << "The codec accepts the affect type.";

        character_json::CharacterData loaded;
        char_file_u stored { };
        ASSERT_TRUE(character_json::deserialize_character_from_json(json, &loaded));
        ASSERT_TRUE(character_json::apply_character_data_to_store(loaded, &stored));
        EXPECT_EQ(server_save_of(stored), server_save_of(expected)) << "The server drops only the affect.";
    }
}

TEST(PlayerPersistenceParity, TheCodecRefusesAnAccountThatListsACharacterTwice)
{
    const std::string json = R"({"version":1,"account_name":"fixture","characters":["aux","aux"]})";
    EXPECT_FALSE(decode_account(json)) << "The codec accepts the repeated name.";
    account::AccountData loaded;
    ASSERT_TRUE(account::deserialize_account_from_json(json, &loaded, nullptr));
    EXPECT_EQ(loaded.characters, (std::vector<std::string> { "aux", "aux" }));
    EXPECT_EQ(loaded.character_links.size(), 1u) << "The server links the character once.";
}

// Pins what a real save keeps of the board positions, through the server's own writer.
TEST(PlayerPersistenceParity, SavedBoardPointsAreTheHalvesOfTheFirstElevenPositions)
{
    const rots_tests::TemporaryWorkingDirectory working_directory;
    std::error_code error;
    ASSERT_TRUE(disk::create_directories("plrobjs/A-E", error)) << error.message();
    char_data character { };
    clear_char(&character, MOB_VOID);
    const ClearedCharacterRelease release(&character);
    char name[] = "bilbo";
    character.player.name = name;
    character.specials.board_point[0] = 5;
    character.specials.board_point[1] = 70000; // 1 * 65536 + 4464, so both halves are in use.
    character.specials.board_point[11] = 9;
    Crash_crashsave(&character);

    std::ifstream input("plrobjs/A-E/bilbo.obj", std::ios::binary);
    ASSERT_TRUE(input) << "The server wrote no inventory.";
    const std::string bytes((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    const Result<rots::persistence_dto::InventoryBundleRecord> parsed
        = LegacyMigrationAdapter::inventory(bytes);
    ASSERT_TRUE(parsed);
    std::vector<std::int32_t> expected(MAX_MAXBOARD);
    expected[0] = 5;
    expected[2] = 4464;
    expected[3] = 1;
    EXPECT_EQ(parsed.value()->board_points, expected) << "Board 11's position is not in the save.";
    EXPECT_EQ(compare_inventory(bytes), "");
}

// The indices of values that are not zero.
template <typename Values>
[[nodiscard]] std::vector<std::size_t> used_slots(const Values& values)
{
    std::vector<std::size_t> used;
    for (std::size_t slot = 0; slot < values.size(); ++slot) {
        if (values[slot] != 0) {
            used.push_back(slot);
        }
    }
    return used;
}

// The names of the color slots whose foreground holds MARKER.
[[nodiscard]] std::vector<std::string> marked_colors(
    const rots::persistence_dto::CharacterRecord& record)
{
    std::vector<std::string> marked;
    for (const auto& [name, setting] : record.colors) {
        if (setting.foreground.value == MARKER) {
            marked.push_back(name);
        }
    }
    return marked;
}

TEST(SavedNames, EverySkillSlotHasTheSameNameInTheCodecAndTheServer)
{
    constexpr std::size_t FIRST_TRASH_SLOT = 125;
    constexpr std::size_t SECOND_TRASH_SLOT = 126; // Shares the first one's name on the server.
    for (std::size_t slot = 0; slot < MAX_SKILLS; ++slot) {
        SCOPED_TRACE("skill slot " + std::to_string(slot));
        const bool is_second_trash = slot == SECOND_TRASH_SLOT;
        const std::vector<std::size_t> expected { is_second_trash ? FIRST_TRASH_SLOT : slot };

        character_json::CharacterData server = empty_server_character();
        server.skills[slot] = MARKER;
        const Result<rots::persistence_dto::CharacterRecord> decoded = decode_character(character_json::serialize_character_to_json(server));
        ASSERT_TRUE(decoded) << "The codec refuses the server's name for this skill.";
        EXPECT_EQ(used_slots(decoded.value()->skills), expected);

        rots::persistence_dto::CharacterRecord record;
        record.name = "Aux";
        record.persistent_id = rots::domain_ids::PersistentId { 75000u };
        record.skills[slot] = MARKER;
        const Result<std::string> encoded = encode_character(record);
        if (is_second_trash) {
            EXPECT_FALSE(encoded) << "The second trash slot has no name of its own to save.";
            continue;
        }
        ASSERT_TRUE(encoded);
        character_json::CharacterData restored;
        std::string failure;
        ASSERT_TRUE(character_json::deserialize_character_from_json(
            *encoded.value(), &restored, &failure))
            << failure;
        EXPECT_EQ(used_slots(restored.skills), expected);
    }
}

TEST(SavedNames, EveryLanguageHasTheSameNameInTheCodecAndTheServer)
{
    for (std::size_t slot = 0; slot < MAX_TOUNGE; ++slot) {
        SCOPED_TRACE("language " + std::to_string(slot));
        character_json::CharacterData server = empty_server_character();
        server.talks[slot] = MARKER;
        const Result<rots::persistence_dto::CharacterRecord> decoded = decode_character(character_json::serialize_character_to_json(server));
        ASSERT_TRUE(decoded) << "The codec refuses the server's name for this language.";
        EXPECT_EQ(used_slots(decoded.value()->talks), std::vector<std::size_t> { slot });
    }
}

TEST(SavedNames, EveryPlayerPreferenceAndAffectBitHasTheSameNameInTheCodecAndTheServer)
{
    for (int bit = 0; bit < 32; ++bit) {
        SCOPED_TRACE("bit " + std::to_string(bit));
        const std::uint32_t mask = 1u << bit;
        const long server_mask = static_cast<std::int32_t>(mask);

        const Result<rots::persistence_dto::CharacterRecord> player = codec_reads_line(flag_line("act         ", mask));
        ASSERT_TRUE(player);
        EXPECT_EQ(player.value()->player_flags, character_json::encode_player_flags(server_mask));

        const Result<rots::persistence_dto::CharacterRecord> preference = codec_reads_line(flag_line("pref        ", mask));
        ASSERT_TRUE(preference);
        EXPECT_EQ(preference.value()->preference_flags,
            character_json::encode_preference_flags(server_mask));

        const std::vector<std::string> affect_names = character_json::encode_affected_flags(server_mask);
        const Result<rots::persistence_dto::CharacterRecord> affected = codec_reads_line(flag_line("affect      0 5 9 0 0 ", mask));
        ASSERT_EQ(static_cast<bool>(affected), !affect_names.empty())
            << "The codec refuses exactly the affect bits that have no saved name.";
        if (affected) {
            ASSERT_EQ(affected.value()->affects.size(), 1u);
            EXPECT_EQ(affected.value()->affects.front().flags, affect_names);
            EXPECT_EQ(affected.value()->affected_flags, affect_names);
        }
    }
}

// The codec keeps hide flags as names and never as bits, so this checks each name the server
// writes. It cannot see a name that only the codec knows.
TEST(SavedNames, TheCodecAcceptsEveryHideFlagNameTheServerWrites)
{
    std::size_t named_bits = 0;
    for (int bit = 0; bit < 32; ++bit) {
        SCOPED_TRACE("bit " + std::to_string(bit));
        character_json::CharacterData server = empty_server_character();
        server.hide_flags
            = character_json::encode_hide_flags(static_cast<std::int32_t>(1u << bit));
        named_bits += server.hide_flags.size();
        const Result<rots::persistence_dto::CharacterRecord> decoded = decode_character(character_json::serialize_character_to_json(server));
        ASSERT_TRUE(decoded);
        EXPECT_EQ(decoded.value()->hide_flags, server.hide_flags);
    }
    EXPECT_EQ(named_bits, 2u) << "Hiding well and snuck in are the only saved hide flags.";
}

TEST(SavedNames, EveryColorSlotHasTheSameNameInTheCodecAndTheServer)
{
    for (int slot = 0; slot < MAX_COLOR_FIELDS; ++slot) {
        SCOPED_TRACE("color slot " + std::to_string(slot));
        character_json::CharacterData server = empty_server_character();
        server.color_settings[slot].foreground.mode = ColorValueMode::ANSI16;
        server.color_settings[slot].foreground.value = MARKER;
        const std::string json = character_json::serialize_character_to_json(server);
        const Result<rots::persistence_dto::CharacterRecord> from_server = decode_character(json);
        ASSERT_TRUE(from_server) << "The codec refuses the server's name for this color.";

        const Result<rots::persistence_dto::CharacterRecord> from_codec = codec_reads_line(
            "colorfg     " + std::to_string(slot) + " 1 " + std::to_string(MARKER) + " 0 0 0");
        ASSERT_TRUE(from_codec);
        const std::vector<std::string> codec_names = marked_colors(*from_codec.value());
        ASSERT_EQ(codec_names.size(), 1u);
        EXPECT_EQ(marked_colors(*from_server.value()), codec_names);
        // The codec also reads an old spelling of slot 15, which would hide a difference.
        EXPECT_NE(json.find('"' + codec_names.front() + '"'), std::string::npos) << json;
    }
}

TEST(SavedNames, AccountsShareTheSamePreferenceBitsInTheCodecAndTheServer)
{
    for (int bit = 0; bit < 32; ++bit) {
        SCOPED_TRACE("bit " + std::to_string(bit));
        const std::uint32_t mask = 1u << bit;
        const std::uint32_t shared = mask & static_cast<std::uint32_t>(PPC_PRF_MASK);

        rots::persistence_dto::AccountRecord record;
        record.account_name = "fixture";
        record.normalized_email = "fixture@example.com";
        record.password_hash = "fake";
        record.preferences_present = true;
        record.preference_flags = mask;
        EXPECT_EQ(static_cast<bool>(encode_account(record)), shared != 0)
            << "The codec saves exactly the shared preferences.";

        const std::vector<std::string> names = character_json::encode_preference_flags(static_cast<std::int32_t>(mask));
        if (names.empty()) {
            EXPECT_EQ(shared, 0u) << "A shared preference has no saved name.";
            continue;
        }
        const std::string json = R"({"version":1,"account_name":"fixture",)"
                                 R"("normalized_email":"fixture@example.com",)"
                                 R"("password_hash":"fake","preferences":{"flags":[")"
            + names.front() + R"("]}})";
        const Result<rots::persistence_dto::AccountRecord> decoded = decode_account(json);
        ASSERT_TRUE(decoded);
        EXPECT_EQ(static_cast<std::uint32_t>(decoded.value()->preference_flags), shared);
        account::AccountData restored;
        ASSERT_TRUE(account::deserialize_account_from_json(json, &restored, nullptr));
        EXPECT_EQ(static_cast<std::uint32_t>(restored.preferences.preference_flags), shared);
    }
}

// Adds the path of every field inside the JSON value reader is at, such as "affects[].type", to
// out_paths. The path of the value itself comes from its caller.
[[nodiscard]] rots::json::JsonStatus add_field_paths(
    rots::json::JsonReader& reader, const std::string& path, std::set<std::string>& out_paths)
{
    const std::string_view rest = reader.remaining();
    const std::size_t start = rest.find_first_not_of(" \t\r\n");
    char opening = '\0';
    if (start != std::string_view::npos) {
        opening = rest[start];
    }

    if (opening == '{') {
        return reader.parse_object(
            [&path, &out_paths](std::string_view key, rots::json::JsonReader& nested_reader) -> rots::json::JsonStatus {
                const std::string field = path + "." + std::string(key);
                out_paths.insert(field);
                return add_field_paths(nested_reader, field, out_paths);
            });
    }

    if (opening == '[') {
        const std::string element = path + "[]";
        return reader.parse_array(
            [&element, &out_paths](rots::json::JsonReader& nested_reader) -> rots::json::JsonStatus {
                return add_field_paths(nested_reader, element, out_paths);
            });
    }

    return reader.skip_value();
}

// Returns the path of every field in a JSON save.
[[nodiscard]] std::set<std::string> field_paths(const std::string& json)
{
    std::set<std::string> paths;
    rots::json::JsonReader reader(json);
    const rots::json::JsonStatus read = add_field_paths(reader, "", paths);
    EXPECT_TRUE(read) << "The save is not valid JSON.";
    return paths;
}

// The SavedFields tests compare the field names the codec and the server write. A field that one
// side always writes and the other does not know fails, even while it holds its default value. A
// field that is written only when set is compared only if the test's fixture sets it, so each
// fixture sets every such field.

// Returns the fields in present that are not in known.
[[nodiscard]] std::vector<std::string> fields_missing_from(
    const std::set<std::string>& known, const std::set<std::string>& present)
{
    std::vector<std::string> missing;
    std::set_difference(present.begin(), present.end(), known.begin(), known.end(),
        std::back_inserter(missing));
    return missing;
}

// Expects both sides to write the same fields, and names only the ones that differ.
void expect_equal_fields(
    const std::set<std::string>& codec_fields, const std::set<std::string>& server_fields)
{
    const std::vector<std::string> none;
    EXPECT_EQ(fields_missing_from(server_fields, codec_fields), none) << "Only the codec writes these.";
    EXPECT_EQ(fields_missing_from(codec_fields, server_fields), none) << "Only the server writes these.";
}

// Expects the codec, writing a server save again without its source, to write the same fields.
template <class Record>
void expect_same_fields(const std::string& server_json, Result<Record> (*decode)(std::string_view),
    Result<std::string> (*encode)(const Record&))
{
    const Result<Record> decoded = decode(server_json);
    ASSERT_TRUE(decoded) << "The codec refuses the server's save. The server may have renamed, removed "
                            "or changed the type of a field it requires.";
    Record record = *decoded.value();
    record.source_json.clear();
    const Result<std::string> encoded = encode(record);
    ASSERT_TRUE(encoded);
    expect_equal_fields(field_paths(*encoded.value()), field_paths(server_json));
}

// Sets colors of both kinds that have a value, so that every field of a color is written.
template <class ColorSettings>
void set_sample_colors(ColorSettings& in_out_settings)
{
    in_out_settings[COLOR_CHAT].foreground.mode = ColorValueMode::ANSI16;
    in_out_settings[COLOR_CHAT].background.mode = ColorValueMode::TRUECOLOR;
    in_out_settings[COLOR_SAY].foreground.mode = ColorValueMode::TRUECOLOR;
    in_out_settings[COLOR_SAY].background.mode = ColorValueMode::ANSI16;
}

TEST(SavedFields, CharactersHaveTheSameFieldsInTheCodecAndTheServer)
{
    character_json::CharacterData character = empty_server_character();
    character.skills[0] = MARKER;
    character.talks[0] = MARKER;
    set_sample_colors(character.color_settings);
    character_json::AffectData& affect = character.affects.emplace_back();
    affect.type = 7;
    expect_same_fields(
        character_json::serialize_character_to_json(character), decode_character, encode_character);
}

TEST(SavedFields, InventoriesHaveTheSameFieldsInTheCodecAndTheServer)
{
    objects_json::ObjectSaveData inventory;
    objects_json::ObjectRecord& item = inventory.objects.emplace_back();
    item.item_number = 1122;
    item.version = 7;
    item.enchants.push_back({ 1, 2, -3 });
    inventory.followers.emplace_back().objects.push_back(item);
    inventory.aliases.push_back({ "abc", "say test" });
    expect_same_fields(
        objects_json::serialize_objects_to_json(inventory), decode_inventory, encode_inventory);
}

TEST(SavedFields, ExploitsHaveTheSameFieldsInTheCodecAndTheServer)
{
    exploits_json::ExploitHistoryData history;
    history.records.emplace_back();
    expect_same_fields(
        exploits_json::serialize_exploits_to_json(history), decode_exploits, encode_exploits);
}

TEST(SavedFields, BankVaultsHaveTheSameFieldsInTheCodecAndTheServer)
{
    bank_vault vault;
    objects_json::ObjectRecord& item = vault.slots.emplace_back().objects.emplace_back();
    item.item_number = 1122;
    item.version = 7;
    item.enchants.push_back({ 1, 2, -3 });
    expect_same_fields(serialize_bank_vault(vault), decode_vault, encode_vault);
}

// The codec also keeps the last character played, which the server does not know.
TEST(SavedFields, AccountsHaveTheSameFieldsExceptTheLastPlayedCharacter)
{
    account::AccountData saved_account;
    saved_account.account_name = "fixture";
    saved_account.normalized_email = "fixture@example.com";
    saved_account.password_hash = "fake";
    saved_account.preferences.present = true;
    saved_account.preferences.preference_flags = 1;
    set_sample_colors(saved_account.preferences.color_settings);
    saved_account.characters.push_back("aux");
    saved_account.character_links.emplace_back().character_name = "aux";
    const std::string json = account::serialize_account_to_json(saved_account);

    const Result<rots::persistence_dto::AccountRecord> decoded = decode_account(json);
    ASSERT_TRUE(decoded) << "The codec refuses the server's save. The server may have renamed, removed "
                            "or changed the type of a field it requires.";
    rots::persistence_dto::AccountRecord record = *decoded.value();
    record.source_json.clear();
    record.last_played_character = "aux";
    const Result<std::string> encoded = encode_account(record);
    ASSERT_TRUE(encoded);
    std::set<std::string> codec_fields = field_paths(*encoded.value());
    EXPECT_EQ(codec_fields.erase(".last_played_character"), 1u);
    expect_equal_fields(codec_fields, field_paths(json));
}

} // namespace
