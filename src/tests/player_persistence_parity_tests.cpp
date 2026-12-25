#include "../account_management_storage.h"
#include "../character_json.h"
#include "../color.h"
#include "../exploits_json.h"
#include "../mob_progs/banker.h"
#include "../objects_json.h"
#include "rots/legacy_player_codec/legacy_migration_adapter.h"
#include "rots/persistence_codec/player_codec.h"
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <iostream>
#include <iterator>
#include <map>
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

    // The loader looks the name up in the player index, so lend it a one-entry table.
    char lookup[] = "fixture";
    player_index_element fixture { };
    fixture.name = lookup;
    player_index_element* const saved = player_table;
    const int previous = top_of_p_table;
    player_table = &fixture;
    top_of_p_table = 0;
    char_file_u stored { };
    const std::string loader_text = silence_printed_lines(bytes);
    const int loaded = load_char_from_text(lookup, loader_text.c_str(), &stored);
    player_table = saved;
    top_of_p_table = previous;
    if (loaded < 0) {
        return "legacy";
    }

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

// Runs only when ROTS_PLAYER_SNAPSHOT names an absolute copy of lib. ROTS_PLAYER_EXCEPTIONS may
// name a file of accepted differences, one "<label><tab><path below lib>" per line. Output is
// labels and counts only, because the files hold real players' data.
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
    std::size_t compared = 0;
    for (const std::string_view format : { "players", "plrobjs", "exploits", "accounts" }) {
        std::map<std::string, std::size_t> failures;
        std::size_t total = 0;
        std::error_code error;
        const disk::file_status folder = disk::symlink_status(root / format, error);
        if (error == std::errc::no_such_file_or_directory) {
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
        for (const std::pair<const std::string, std::size_t>& failure : failures) {
            ADD_FAILURE() << format << " " << failure.first << " count " << failure.second;
        }
    }
    EXPECT_GT(compared, 0u);
    EXPECT_TRUE(exceptions.empty()) << "Remove stale snapshot exceptions";
}

// The codec and the server each hold their own table of saved names. The SavedNames tests compare
// them slot by slot and bit by bit, so a name added to one side alone fails here.

// Marks the slot under test; valid as a skill, a talk and an ANSI color.
constexpr int MARKER = 5;

// Reads a text save that holds one extra line through the codec.
[[nodiscard]] Result<rots::persistence_dto::CharacterRecord> codec_reads_line(
    const std::string& line)
{
    return LegacyMigrationAdapter::player(
        "#player\nversion     1\nname        Aux\nlevel       19\nidnum       75000\n" + line
        + "\nend\n");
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

} // namespace
