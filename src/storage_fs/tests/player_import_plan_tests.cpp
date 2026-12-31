#include "rots/persistence_codec/player_codec.h"
#include "rots/storage_fs/player_import_plan.h"
#include "rots/storage_keys/game_player_paths.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <gtest/gtest.h>
#include <string>

namespace rots::storage_fs {
namespace {
    using namespace legacy_player_codec;
    using namespace persistence_codec;
    using namespace storage_keys;
    using Reason = PlayerImportRefusal::Reason;
    using Snapshot = std::vector<SnapshotFile>;

    constexpr std::string_view ACCOUNT_FOLDER = "accounts/P-T/tester@example.com/";
    constexpr std::size_t RENT_HEADER_SIZE = 48;
    constexpr std::size_t OBJECT_SIZE = 56;
    constexpr std::size_t BOARD_POINTS_SIZE = 44;
    constexpr std::size_t ALIAS_KEYWORD_SIZE = 20;

    // Scrambles a password of at most 10 characters as the server saves it.
    std::string scrambled(std::string password)
    {
        password.resize(10, '\0');
        std::string saved;
        for (std::size_t index = 0; index < password.size(); ++index) {
            const int next = password[(index + 1) % password.size()];
            saved.push_back(static_cast<char>(((password[index] * 16 + next / 8) & 127) + 32));
        }
        return saved;
    }

    // Returns a legacy player file. An empty password leaves the line out.
    std::string player_text(
        std::string_view name, int number, std::string_view password = "secret")
    {
        std::string text = "#player\nversion     1\nname        ";
        text.append(name);
        text += "\nlevel       20\nidnum       " + std::to_string(number) + "\n";
        if (!password.empty()) {
            text += "password    " + scrambled(std::string(password)) + "\n";
        }
        return text + "end\n";
    }

    // Returns the versioned key of a legacy player file.
    std::string player_key(std::string_view name, int number)
    {
        return filed_path("players", name, ".20.1." + std::to_string(number) + ".1700000000.0");
    }

    // Returns an object save holding one object, complete up to and including its end marker.
    std::string owned_objects(int item)
    {
        std::string bytes(RENT_HEADER_SIZE + 2 * OBJECT_SIZE, '\0');
        bytes[RENT_HEADER_SIZE] = static_cast<char>(item);
        bytes[RENT_HEADER_SIZE + OBJECT_SIZE] = static_cast<char>(-17);
        bytes[RENT_HEADER_SIZE + OBJECT_SIZE + 1] = static_cast<char>(-1);
        return bytes;
    }

    // Returns a complete object save holding one object.
    std::string object_save(int item)
    {
        return owned_objects(item) + std::string(BOARD_POINTS_SIZE + ALIAS_KEYWORD_SIZE, '\0');
    }

    // Returns the record of the account tester@example.com listing the given characters.
    std::string account_json(std::string_view characters)
    {
        std::string json
            = R"({"version":1,"account_name":"tester","normalized_email":"tester@example.com","characters":[)";
        json.append(characters);
        json += "]}";
        return json;
    }

    // Returns the JSON of one character.
    std::string character_json(std::string_view name, unsigned number)
    {
        persistence_dto::CharacterRecord record;
        record.name = std::string(name);
        record.persistent_id = domain_ids::PersistentId { number };
        const Result<std::string> encoded = encode_character(record);
        EXPECT_TRUE(encoded);
        return *encoded.value();
    }

    // Returns the object and exploit files the game writes for a new character of the account.
    Snapshot empty_belongings(const std::string& name)
    {
        const Result<std::string> inventory = encode_inventory({ });
        EXPECT_TRUE(inventory);
        const std::string stem = std::string(ACCOUNT_FOLDER) + name;
        return { { stem + ".objects.json", *inventory.value() },
            { stem + ".exploits.json", R"({"version":1,"records":[]})" } };
    }

    // Returns first followed by second.
    Snapshot joined(Snapshot first, const Snapshot& second)
    {
        first.insert(first.end(), second.begin(), second.end());
        return first;
    }

    // Stands in for the real hasher so tests can see which password was hashed.
    std::optional<std::string> visible_hash(std::string_view password)
    {
        return "$6$test$" + std::string(password);
    }

    // Plans snapshot and returns the plan, failing the test when it is refused.
    PlayerImportPlan planned(const Snapshot& snapshot)
    {
        const outcome::Outcome<PlayerImportPlan, PlayerImportRefusal> result = plan_player_import(snapshot, visible_hash);
        if (!result) {
            ADD_FAILURE() << "refused at " << result.error()->position;
            return { };
        }
        return *result.value();
    }

    // Expects snapshot to be refused at position for reason.
    void expect_refused(const Snapshot& snapshot, std::size_t position, Reason reason)
    {
        const outcome::Outcome<PlayerImportPlan, PlayerImportRefusal> result = plan_player_import(snapshot, visible_hash);
        ASSERT_FALSE(result);
        EXPECT_EQ(result.error()->position, position);
        EXPECT_EQ(result.error()->reason, reason);
    }

    // Expects exactly one held entry.
    void expect_held(const PlayerImportPlan& plan, std::size_t position, HoldReason reason)
    {
        ASSERT_EQ(plan.held.size(), 1u);
        EXPECT_EQ(plan.held.front().position, position);
        EXPECT_EQ(plan.held.front().reason, reason);
    }

    TEST(GamePlayerPaths, FollowTheGamesFolders)
    {
        EXPECT_EQ(game_account_folder("tester@example.com"), ACCOUNT_FOLDER);
        EXPECT_EQ(game_account_folder("9x@example.com"), "accounts/ZZZ/9x@example.com/");
        EXPECT_EQ(unclaimed_file("frodo", ".claim.json"), "unclaimed/F-J/frodo.claim.json");
        EXPECT_EQ(filed_path("players", "zed", ""), "players/U-Z/zed");
    }

    TEST(PlayerImportPlan, ConvertsACharacterNoAccountOwnsWithItsBelongingsAndAClaim)
    {
        const PlayerImportPlan plan = planned({ { player_key("frodo", 42), player_text("Frodo", 42) },
            { "plrobjs/F-J/frodo.obj", object_save(101) },
            { "exploits/F-J/frodo.exploits", std::string(80, '\0') } });
        EXPECT_TRUE(plan.held.empty());
        EXPECT_EQ(plan.counts.unclaimed, 1u);
        EXPECT_EQ(plan.counts.staff_only, 0u);
        ASSERT_EQ(plan.outputs.size(), 4u);

        const Result<persistence_dto::CharacterRecord> character = decode_character(plan.outputs.at("unclaimed/F-J/frodo.character.json"));
        ASSERT_TRUE(character);
        EXPECT_EQ(character.value()->name, "Frodo");
        EXPECT_EQ(character.value()->persistent_id.value(), 42u);
        const Result<persistence_dto::InventoryBundleRecord> inventory = decode_inventory(plan.outputs.at("unclaimed/F-J/frodo.objects.json"));
        ASSERT_TRUE(inventory);
        ASSERT_EQ(inventory.value()->objects.size(), 1u);
        EXPECT_EQ(inventory.value()->objects.front().prototype.value(), 101);
        const Result<persistence_dto::ExploitHistory> history = decode_exploits(plan.outputs.at("unclaimed/F-J/frodo.exploits.json"));
        ASSERT_TRUE(history);
        EXPECT_EQ(history.value()->entries.size(), 1u);
        const Result<persistence_dto::ClaimRecord> claim = decode_claim(plan.outputs.at("unclaimed/F-J/frodo.claim.json"));
        ASSERT_TRUE(claim);
        EXPECT_EQ(claim.value()->persistent_id.value(), 42u);
        EXPECT_EQ(claim.value()->method, persistence_dto::ClaimRecord::Method::LEGACY_PASSWORD);
        EXPECT_EQ(claim.value()->password_hash, "$6$test$secret");
    }

    TEST(PlayerImportPlan, GivesACharacterWithoutBelongingsAnEmptyCrashSaveAndHistory)
    {
        const PlayerImportPlan plan = planned({ { "players/F-J/frodo", player_text("Frodo", 42) } });
        const Result<persistence_dto::InventoryBundleRecord> inventory = decode_inventory(plan.outputs.at("unclaimed/F-J/frodo.objects.json"));
        ASSERT_TRUE(inventory);
        EXPECT_EQ(inventory.value()->rent_code, 1);
        EXPECT_TRUE(inventory.value()->objects.empty());
        const Result<persistence_dto::ExploitHistory> history = decode_exploits(plan.outputs.at("unclaimed/F-J/frodo.exploits.json"));
        ASSERT_TRUE(history);
        EXPECT_TRUE(history.value()->entries.empty());
    }

    TEST(PlayerImportPlan, MarksCharactersWithoutAUsablePasswordForStaff)
    {
        constexpr std::array<std::string_view, 2> UNUSABLE_PASSWORDS { "", "*ACCOUNT*" };
        for (const std::string_view password : UNUSABLE_PASSWORDS) {
            const PlayerImportPlan plan
                = planned({ { player_key("frodo", 42), player_text("Frodo", 42, password) } });
            EXPECT_EQ(plan.counts.unclaimed, 1u);
            EXPECT_EQ(plan.counts.staff_only, 1u);
            const Result<persistence_dto::ClaimRecord> claim = decode_claim(plan.outputs.at("unclaimed/F-J/frodo.claim.json"));
            ASSERT_TRUE(claim);
            EXPECT_EQ(claim.value()->method, persistence_dto::ClaimRecord::Method::STAFF_ONLY);
        }
    }

    TEST(PlayerImportPlan, NeverPublishesTheSavedPassword)
    {
        const auto real_hasher = [](std::string_view) -> std::optional<std::string> {
            return "$6$salt$verifier";
        };
        const outcome::Outcome<PlayerImportPlan, PlayerImportRefusal> result = plan_player_import(
            { { player_key("frodo", 42), player_text("Frodo", 42, "hunter2abc") } }, real_hasher);
        ASSERT_TRUE(result);
        const PlayerImportPlan& plan = *result.value();
        for (const std::pair<const std::filesystem::path, std::string>& output : plan.outputs) {
            EXPECT_EQ(output.second.find("hunter2abc"), std::string::npos) << output.first;
            EXPECT_EQ(output.second.find(scrambled("hunter2abc")), std::string::npos) << output.first;
        }
    }

    TEST(PlayerImportPlan, RefusesToContinueWhenAUsablePasswordCannotBeHashed)
    {
        const auto broken = [](std::string_view) -> std::optional<std::string> {
            return std::nullopt;
        };
        const outcome::Outcome<PlayerImportPlan, PlayerImportRefusal> result
            = plan_player_import({ { player_key("frodo", 42), player_text("Frodo", 42) } }, broken);
        ASSERT_FALSE(result);
        EXPECT_EQ(result.error()->reason, Reason::HASH_FAILED);
    }

    TEST(PlayerImportPlan, RescuesAnInventoryWhoseOwnObjectsAreWhole)
    {
        const PlayerImportPlan plan = planned({ { player_key("frodo", 42), player_text("Frodo", 42) },
            { "plrobjs/F-J/frodo.obj", owned_objects(101) } });
        EXPECT_TRUE(plan.held.empty());
        ASSERT_EQ(plan.rescued.size(), 1u);
        EXPECT_EQ(plan.rescued.front().position, 2u);
        EXPECT_EQ(plan.rescued.front().first_lost, InventorySection::BOARD_POINTS);
        const Result<persistence_dto::InventoryBundleRecord> inventory = decode_inventory(plan.outputs.at("unclaimed/F-J/frodo.objects.json"));
        ASSERT_TRUE(inventory);
        EXPECT_EQ(inventory.value()->objects.size(), 1u);
    }

    TEST(PlayerImportPlan, HoldsOnlyTheDamagedCharacterAndPublishesNoneOfItsFiles)
    {
        // One kind of damage and the held entry it must produce.
        struct Case {
            SnapshotFile damage; // Added at position 3, or replacing the player file at 2.
            std::size_t position; // Where the problem is expected.
            HoldReason reason; // Why.
        };
        const std::string cut = owned_objects(101).substr(0, 60);
        const Case cases[] = {
            { { "plrobjs/A-E/bilbo.obj", cut }, 3, HoldReason::INVALID_INVENTORY },
            { { "plrobjs/A-E/bilbo.obj", "" }, 3, HoldReason::INVALID_INVENTORY },
            { { "exploits/A-E/bilbo.exploits", "short" }, 3, HoldReason::INVALID_EXPLOITS },
            { { "players/A-E/bilbo.21.1.7.1700000001.0", player_text("Bilbo", 7) }, 3,
                HoldReason::AMBIGUOUS_VERSION },
            { { player_key("bilbo", 7), "damaged" }, 2, HoldReason::INVALID_PLAYER },
            { { player_key("bilbo", 7), player_text("Other", 7) }, 2, HoldReason::NAME_CONFLICT },
            { { player_key("bilbo", 7), player_text("Bilbo", 8) }, 2, HoldReason::ID_CONFLICT },
        };
        for (const Case& item : cases) {
            Snapshot snapshot { { player_key("frodo", 42), player_text("Frodo", 42) },
                { player_key("bilbo", 7), player_text("Bilbo", 7) } };
            if (item.position == 2) {
                snapshot.back() = item.damage;
            } else {
                snapshot.push_back(item.damage);
            }
            SCOPED_TRACE(static_cast<int>(item.reason));
            const PlayerImportPlan plan = planned(snapshot);
            expect_held(plan, item.position, item.reason);
            EXPECT_EQ(plan.counts.unclaimed, 1u);
            EXPECT_EQ(plan.counts.orphans, 0u);
            EXPECT_EQ(plan.outputs.size(), 4u);
            for (const std::pair<const std::filesystem::path, std::string>& output : plan.outputs) {
                EXPECT_EQ(output.first.string().find("bilbo"), std::string::npos) << output.first;
            }
        }
    }

    TEST(PlayerImportPlan, HoldsBothUnownedCharactersThatShareAnId)
    {
        const PlayerImportPlan plan = planned({ { player_key("frodo", 42), player_text("Frodo", 42) },
            { player_key("sam", 42), player_text("Sam", 42) },
            { player_key("merry", 43), player_text("Merry", 43) } });
        ASSERT_EQ(plan.held.size(), 2u);
        EXPECT_EQ(plan.held[0].reason, HoldReason::ID_CONFLICT);
        EXPECT_EQ(plan.held[1].reason, HoldReason::ID_CONFLICT);
        EXPECT_EQ(plan.counts.unclaimed, 1u);
    }

    TEST(PlayerImportPlan, CopiesAnAccountAndItsPlayedCharacterUnchangedToTheSamePlaces)
    {
        const std::string folder(ACCOUNT_FOLDER);
        const Snapshot snapshot = joined({ { folder + "account.json", account_json(R"("frodo")") },
                                             { folder + "vault_light.json", R"({"version":1,"coins":2,"slots":[]})" },
                                             { folder + "frodo.character.json", character_json("Frodo", 42) } },
            empty_belongings("frodo"));
        const PlayerImportPlan plan = planned(snapshot);
        EXPECT_TRUE(plan.held.empty());
        EXPECT_EQ(plan.counts.accounts, 1u);
        EXPECT_EQ(plan.counts.vaults, 1u);
        EXPECT_EQ(plan.counts.owned, 1u);
        EXPECT_EQ(plan.counts.unclaimed, 0u);
        ASSERT_EQ(plan.outputs.size(), snapshot.size());
        for (const SnapshotFile& file : snapshot) {
            EXPECT_EQ(plan.outputs.at(file.key), file.bytes) << file.key;
        }
    }

    TEST(PlayerImportPlan, ConvertsALinkedCharacterThatNeverPlayedIntoItsAccountWithoutAClaim)
    {
        const std::string folder(ACCOUNT_FOLDER);
        const PlayerImportPlan plan = planned({ { folder + "account.json", account_json(R"("frodo")") },
            { player_key("frodo", 42), player_text("Frodo", 42) },
            { "plrobjs/F-J/frodo.obj", object_save(101) } });
        EXPECT_TRUE(plan.held.empty());
        EXPECT_EQ(plan.counts.owned, 1u);
        EXPECT_EQ(plan.counts.unclaimed, 0u);
        EXPECT_EQ(plan.outputs.size(), 4u);
        EXPECT_EQ(plan.outputs.count(folder + "frodo.character.json"), 1u);
        EXPECT_EQ(plan.outputs.count(folder + "frodo.objects.json"), 1u);
        EXPECT_EQ(plan.outputs.count(folder + "frodo.exploits.json"), 1u);
    }

    TEST(PlayerImportPlan, MovesAFlatAccountRecordToTheAccountsFolder)
    {
        const std::string record = account_json("");
        const PlayerImportPlan plan = planned({ { "accounts/P-T/tester.json", record } });
        ASSERT_EQ(plan.outputs.size(), 1u);
        EXPECT_EQ(plan.outputs.at(std::string(ACCOUNT_FOLDER) + "account.json"), record);
    }

    TEST(PlayerImportPlan, PrefersTheAccountsCopyAndCountsEveryOlderFile)
    {
        const std::string folder(ACCOUNT_FOLDER);
        const std::string current = character_json("Frodo", 42);
        const PlayerImportPlan plan = planned({ { folder + "account.json", account_json(R"("frodo")") },
            { folder + "frodo.character.json", current },
            { folder + "frodo.exploits.json", R"({"version":1,"records":[]})" },
            { "players/F-J/frodo", player_text("Frodo", 42) },
            { player_key("frodo", 42), player_text("Frodo", 42) },
            { "players/F-J/frodo.21.1.42.1700000001.0", player_text("Frodo", 42) },
            { "plrobjs/F-J/frodo.obj", object_save(101) },
            { "exploits/F-J/frodo.exploits", std::string(80, '\0') } });
        EXPECT_TRUE(plan.held.empty());
        EXPECT_EQ(plan.counts.leftovers, 4u);
        EXPECT_EQ(plan.counts.owned, 1u);
        EXPECT_EQ(plan.outputs.at(folder + "frodo.character.json"), current);
        EXPECT_EQ(plan.outputs.count(folder + "frodo.objects.json"), 1u)
            << "Without its own object file, the game loads the legacy one";
    }

    TEST(PlayerImportPlan, HoldsAnAccountCharacterWithoutTurningItIntoAClaimableOne)
    {
        const std::string folder(ACCOUNT_FOLDER);
        const PlayerImportPlan plan = planned({ { folder + "account.json", account_json(R"("frodo","sam")") },
            { player_key("frodo", 42), "damaged" },
            { player_key("bilbo", 43), player_text("Bilbo", 43) } });
        ASSERT_EQ(plan.held.size(), 2u);
        EXPECT_EQ(plan.held[0].position, 1u);
        EXPECT_EQ(plan.held[0].reason, HoldReason::MISSING_PLAYER);
        EXPECT_EQ(plan.held[1].position, 2u);
        EXPECT_EQ(plan.held[1].reason, HoldReason::INVALID_PLAYER);
        EXPECT_EQ(plan.counts.unclaimed, 1u);
        EXPECT_EQ(plan.outputs.count("unclaimed/F-J/frodo.character.json"), 0u);
    }

    TEST(PlayerImportPlan, KeepsAnAccountCharacterAndHoldsTheUnownedOneWithItsId)
    {
        const std::string folder(ACCOUNT_FOLDER);
        const PlayerImportPlan plan = planned(joined({ { folder + "account.json", account_json(R"("frodo")") },
                                                         { folder + "frodo.character.json", character_json("Frodo", 42) },
                                                         { player_key("bilbo", 42), player_text("Bilbo", 42) } },
            empty_belongings("frodo")));
        expect_held(plan, 3, HoldReason::ID_CONFLICT);
        EXPECT_EQ(plan.counts.owned, 1u);
    }

    TEST(PlayerImportPlan, HoldsAccountFilesNoListExplains)
    {
        const std::string folder(ACCOUNT_FOLDER);
        const PlayerImportPlan plan = planned({ { folder + "account.json", account_json("") },
            { folder + "lost.character.json", character_json("Lost", 9) } });
        expect_held(plan, 2, HoldReason::UNEXPECTED_FILE);
    }

    TEST(PlayerImportPlan, NeverMakesACharacterClaimableWhenAnAccountFolderHasItsName)
    {
        const std::string folder(ACCOUNT_FOLDER);
        constexpr std::array<std::string_view, 2> STRAY_FILES {
            "frodo.character.json", "frodo.objects.json.tmp"
        };
        for (const std::string_view file : STRAY_FILES) {
            const PlayerImportPlan plan = planned({ { folder + "account.json", account_json("") },
                { folder + std::string(file), "anything" },
                { player_key("frodo", 42), player_text("Frodo", 42) },
                { player_key("sam", 43), player_text("Sam", 43) } });
            ASSERT_EQ(plan.held.size(), 2u);
            EXPECT_EQ(plan.held[0].reason, HoldReason::UNEXPECTED_FILE);
            EXPECT_EQ(plan.held[1].reason, HoldReason::POSSIBLY_OWNED);
            EXPECT_EQ(plan.held[1].character, "frodo");
            EXPECT_EQ(plan.counts.unclaimed, 1u);
            EXPECT_EQ(plan.outputs.count("unclaimed/F-J/frodo.claim.json"), 0u);
        }
    }

    TEST(PlayerImportPlan, HoldsAnAccountCharacterWhoseInventoryLiesInTheWrongPlace)
    {
        const std::string folder(ACCOUNT_FOLDER);
        const char* const record = R"({"version":1,"account_name":"tester","normalized_email":)"
                            R"("tester@example.com","characters":["frodo"],"character_links":)"
                            R"([{"character_name":"frodo","object_path":"old/frodo.objects.json"}]})";
        const Snapshot snapshot { { folder + "account.json", record },
            { folder + "frodo.character.json", character_json("Frodo", 42) },
            { folder + "frodo.objects.json", "misplaced" } };
        const PlayerImportPlan plan = planned(snapshot);
        ASSERT_EQ(plan.held.size(), 2u);
        EXPECT_EQ(plan.held[1].reason, HoldReason::STRAY_FILE);
        EXPECT_EQ(plan.counts.owned, 0u);
    }

    TEST(PlayerImportPlan, ReadsAnInventoryFromTheSubfolderItsLinkNames)
    {
        const std::string folder(ACCOUNT_FOLDER);
        const char* const record = R"({"version":1,"account_name":"tester","normalized_email":)"
                            R"("tester@example.com","characters":["frodo"],"character_links":)"
                            R"([{"character_name":"frodo","object_path":"old/frodo.objects.json"}]})";
        const Result<std::string> inventory = encode_inventory({ });
        ASSERT_TRUE(inventory);
        const PlayerImportPlan plan = planned({ { folder + "account.json", record },
            { folder + "frodo.character.json", character_json("Frodo", 42) },
            { folder + "old/frodo.objects.json", *inventory.value() },
            { folder + "frodo.exploits.json", R"({"version":1,"records":[]})" } });
        EXPECT_TRUE(plan.held.empty());
        EXPECT_EQ(plan.outputs.count(folder + "old/frodo.objects.json"), 1u);
        EXPECT_EQ(plan.counts.without_inventory, 0u);
    }

    TEST(PlayerImportPlan, HoldsCharactersWhoseInventoryFoldersDifferOnlyInCase)
    {
        const std::string folder(ACCOUNT_FOLDER);
        const char* const record = R"({"version":1,"account_name":"tester","normalized_email":)"
                                   R"("tester@example.com","characters":["frodo","sam","pippin","merry"],"character_links":)"
                                   R"([{"character_name":"frodo","object_path":"Old/frodo.objects.json"},)"
                                   R"({"character_name":"sam","object_path":"old/sam.objects.json"},)"
                                   R"({"character_name":"pippin","object_path":"other/pippin.objects.json"},)"
                                   R"({"character_name":"merry","object_path":"other/Old/merry.objects.json"}]})";
        const PlayerImportPlan plan = planned({ { folder + "account.json", record },
            { player_key("frodo", 42), player_text("Frodo", 42) },
            { "plrobjs/F-J/frodo.obj", object_save(101) },
            { player_key("sam", 43), player_text("Sam", 43) },
            { player_key("pippin", 44), player_text("Pippin", 44) },
            { player_key("merry", 45), player_text("Merry", 45) } });
        ASSERT_EQ(plan.held.size(), 2u);
        // Frodo's object file, and Sam's player file because he has none.
        EXPECT_EQ(plan.held[0].character, "frodo");
        EXPECT_EQ(plan.held[0].position, 3u);
        EXPECT_EQ(plan.held[0].reason, HoldReason::UNPORTABLE_NAME);
        EXPECT_EQ(plan.held[1].character, "sam");
        EXPECT_EQ(plan.held[1].position, 4u);
        EXPECT_EQ(plan.held[1].reason, HoldReason::UNPORTABLE_NAME);
        EXPECT_EQ(plan.counts.owned, 2u);
        EXPECT_EQ(plan.outputs.count(folder + "other/pippin.objects.json"), 1u);
        EXPECT_EQ(plan.outputs.count(folder + "other/Old/merry.objects.json"), 1u);
    }

    TEST(PlayerImportPlan, RefusesAnAccountFolderWithoutItsRecord)
    {
        const SnapshotFile frodo { player_key("frodo", 42), player_text("Frodo", 42) };
        const std::string folder(ACCOUNT_FOLDER);
        expect_refused(
            { frodo, { folder + "vault_light.json", "{}" } }, 2, Reason::MISSING_ACCOUNT);
    }

    TEST(PlayerImportPlan, RefusesAnAccountFolderThatHoldsNoFileTheServerReads)
    {
        const SnapshotFile frodo { player_key("frodo", 42), player_text("Frodo", 42) };
        const std::string folder(ACCOUNT_FOLDER);
        for (const std::string& key : { folder, folder + "old/", folder + ".swp", folder + ".old/",
                 folder + "account.json.tmp" }) {
            SCOPED_TRACE(key);
            expect_refused({ frodo, { key, "" } }, 2, Reason::MISSING_ACCOUNT);
        }
    }

    TEST(PlayerImportPlan, SkipsHiddenFoldersWhereTheGameLooksForAccounts)
    {
        for (const std::string folder : { "accounts/P-T/.trash/", "accounts/.trash/old@example.com/" }) {
            SCOPED_TRACE(folder);
            const PlayerImportPlan plan = planned({ { player_key("frodo", 42), player_text("Frodo", 42) },
                { folder, "" }, { folder + "account.json", "{" }, { folder + "frodo.character.json", "x" } });
            EXPECT_TRUE(plan.held.empty());
            EXPECT_EQ(plan.counts.accounts, 0u);
            EXPECT_EQ(plan.counts.unclaimed, 1u);
            EXPECT_EQ(plan.counts.unrelated, 2u);
        }
    }

    TEST(PlayerImportPlan, HoldsAnAccountCharacterWhoseObjectOrExploitFileIsGone)
    {
        const std::string folder(ACCOUNT_FOLDER);
        const Snapshot belongings = empty_belongings("frodo");
        const Snapshot character { { folder + "account.json", account_json(R"("frodo")") },
            { folder + "frodo.character.json", character_json("Frodo", 42) } };
        // What is left of the belongings, and the first file missed.
        const std::vector<std::pair<Snapshot, HoldReason>> losses {
            { { belongings.back() }, HoldReason::MISSING_INVENTORY },
            { { belongings.front() }, HoldReason::MISSING_EXPLOITS },
            { { }, HoldReason::MISSING_INVENTORY },
        };
        for (const std::pair<Snapshot, HoldReason>& loss : losses) {
            const PlayerImportPlan plan = planned(joined(character, loss.first));
            EXPECT_EQ(plan.counts.owned, 0u);
            EXPECT_EQ(plan.outputs.size(), 1u);
            ASSERT_FALSE(plan.held.empty());
            EXPECT_EQ(plan.held.front().character, "frodo");
            expect_held(plan, 2, loss.second);
        }

        // The game falls back to the legacy file when the account has none.
        const PlayerImportPlan rescued = planned(joined(character,
            { { "plrobjs/F-J/frodo.obj", object_save(101) },
                { "exploits/F-J/frodo.exploits", std::string(80, '\0') } }));
        EXPECT_TRUE(rescued.held.empty());
        EXPECT_EQ(rescued.counts.owned, 1u);
        EXPECT_EQ(rescued.outputs.size(), 4u);
    }

    TEST(PlayerImportPlan, IgnoresEmptyFoldersThatAreNotAccounts)
    {
        const std::string folder(ACCOUNT_FOLDER);
        const PlayerImportPlan plan = planned({ { folder + "account.json", account_json("") },
            { folder + "old/", "" }, { "accounts/A-E/", "" }, { "players/F-J/", "" },
            { "players/F-J/frodo.bak/", "" }, { "plrobjs/ZZZ/", "" }, { "legacy_archive/", "" } });
        EXPECT_TRUE(plan.held.empty());
        EXPECT_EQ(plan.counts.unrelated, 0u);
        EXPECT_EQ(plan.counts.archived, 0u);
        EXPECT_EQ(plan.outputs.size(), 1u);
    }

    TEST(PlayerImportPlan, NeverPublishesAConversionBackupThatMayHoldAPassword)
    {
        const std::string folder(ACCOUNT_FOLDER);
        const PlayerImportPlan plan = planned(joined({ { folder + "account.json", account_json(R"("frodo")") },
                                                         { folder + "frodo.character.json", character_json("Frodo", 42) },
                                                         { folder + "frodo.migration.json", player_text("Frodo", 42) } },
            empty_belongings("frodo")));
        EXPECT_TRUE(plan.held.empty());
        EXPECT_EQ(plan.counts.owned, 1u);
        EXPECT_EQ(plan.counts.leftovers, 1u);
        EXPECT_EQ(plan.outputs.count(folder + "frodo.migration.json"), 0u);
    }

    TEST(PlayerImportPlan, NeverRestoresOldGearOverADamagedAccountFile)
    {
        const std::string folder(ACCOUNT_FOLDER);
        // Which JSON file is damaged and why that must hold the character.
        const std::pair<std::string, HoldReason> cases[] = {
            { "frodo.character.json", HoldReason::INVALID_PLAYER },
            { "frodo.objects.json", HoldReason::INVALID_INVENTORY },
            { "frodo.exploits.json", HoldReason::INVALID_EXPLOITS },
        };
        for (const std::pair<std::string, HoldReason>& damage : cases) {
            Snapshot snapshot { { folder + "account.json", account_json(R"("frodo")") },
                { folder + damage.first, "damaged" },
                { player_key("frodo", 42), player_text("Frodo", 42) },
                { "plrobjs/F-J/frodo.obj", object_save(101) },
                { "exploits/F-J/frodo.exploits", std::string(80, '\0') } };
            if (damage.first != "frodo.character.json") {
                snapshot.push_back(
                    { folder + "frodo.character.json", character_json("Frodo", 42) });
            }
            const PlayerImportPlan plan = planned(snapshot);
            expect_held(plan, 2, damage.second);
            EXPECT_EQ(plan.held.front().character, "frodo");
            EXPECT_EQ(plan.counts.owned, 0u);
        }
    }

    TEST(PlayerImportPlan, RescuesAnAccountCharactersInventoryToo)
    {
        const std::string folder(ACCOUNT_FOLDER);
        const PlayerImportPlan plan = planned({ { folder + "account.json", account_json(R"("frodo")") },
            { player_key("frodo", 42), player_text("Frodo", 42) },
            { "plrobjs/F-J/frodo.obj", owned_objects(101) } });
        EXPECT_EQ(plan.rescued.size(), 1u);
        EXPECT_EQ(plan.counts.owned, 1u);
    }

    TEST(PlayerImportPlan, HoldsBothAccountCharactersThatShareAnId)
    {
        const std::string folder(ACCOUNT_FOLDER);
        const Snapshot characters { { folder + "account.json", account_json(R"("frodo","sam")") },
            { folder + "frodo.character.json", character_json("Frodo", 42) },
            { folder + "sam.character.json", character_json("Sam", 42) } };
        const Snapshot belongings = joined(empty_belongings("frodo"), empty_belongings("sam"));
        const PlayerImportPlan plan = planned(joined(characters, belongings));
        ASSERT_EQ(plan.held.size(), 2u);
        EXPECT_EQ(plan.held[0].reason, HoldReason::ID_CONFLICT);
        EXPECT_EQ(plan.held[1].reason, HoldReason::ID_CONFLICT);
    }

    TEST(PlayerImportPlan, CountsTheIdInAFileNameWhenTheFileItselfIsDamaged)
    {
        const std::string folder(ACCOUNT_FOLDER);
        const PlayerImportPlan plan = planned({ { folder + "account.json", account_json(R"("frodo")") },
            { player_key("frodo", 42), "damaged" },
            { player_key("bilbo", 42), player_text("Bilbo", 42) } });
        ASSERT_EQ(plan.held.size(), 2u);
        EXPECT_EQ(plan.held[0].reason, HoldReason::INVALID_PLAYER);
        EXPECT_EQ(plan.held[1].reason, HoldReason::ID_CONFLICT);
        EXPECT_EQ(plan.held[1].character, "bilbo");
    }

    TEST(PlayerImportPlan, NamesEveryMissingCharacterOfAnAccount)
    {
        const std::string folder(ACCOUNT_FOLDER);
        const PlayerImportPlan plan
            = planned({ { folder + "account.json", account_json(R"("frodo","sam")") } });
        ASSERT_EQ(plan.held.size(), 2u);
        EXPECT_EQ(plan.held[0].character, "frodo");
        EXPECT_EQ(plan.held[1].character, "sam");
    }

    TEST(PlayerImportPlan, HandlesAccountsAndNamesThatStartWithADigit)
    {
        const std::string folder = "accounts/ZZZ/1st@example.com/";
        const char* const record = R"({"version":1,"account_name":"tester","normalized_email":)"
                            R"("1st@example.com","characters":["9lives"]})";
        const PlayerImportPlan plan = planned({ { folder + "account.json", record },
            { folder + "9lives.character.json", character_json("9lives", 42) },
            { folder + "9lives.objects.json", empty_belongings("9lives").front().bytes },
            { folder + "9lives.exploits.json", empty_belongings("9lives").back().bytes },
            { "players/ZZZ/9lives", "a deleted character" } });
        EXPECT_TRUE(plan.held.empty());
        EXPECT_EQ(plan.counts.owned, 1u);
        EXPECT_EQ(plan.counts.archived, 1u);
    }

    TEST(PlayerImportPlan, IgnoresHiddenFilesAsTheServerDoes)
    {
        const std::string folder(ACCOUNT_FOLDER);
        const PlayerImportPlan plan = planned({ { "accounts/A-E/.DS_Store", "x" },
            { folder + "account.json", account_json("") }, { folder + ".swp", "x" },
            { "players/A-E/.DS_Store", "x" } });
        EXPECT_TRUE(plan.held.empty());
        EXPECT_EQ(plan.counts.unrelated, 3u);
    }

    TEST(PlayerImportPlan, ReadsOnlyWhatItConverts)
    {
        EXPECT_TRUE(import_reads("accounts/ZZZ/1st@example.com/account.json"));
        EXPECT_TRUE(import_reads("players/A-E/bilbo"));
        EXPECT_TRUE(import_reads("plrobjs/U-Z/zed.obj"));
        EXPECT_FALSE(import_reads("players/ZZZ/gone"));
        EXPECT_FALSE(import_reads("players/temp"));
        EXPECT_FALSE(import_reads("legacy_archive/A-E/bilbo"));
        EXPECT_FALSE(import_reads("players/A-E/"));
        EXPECT_FALSE(import_reads("accounts/A-E/"));

        // An account can name a hidden folder for a character's inventory.
        EXPECT_TRUE(import_reads("accounts/P-T/tester@example.com/.old/frodo.objects.json"));
        for (const std::string_view hidden_file : { "accounts/.DS_Store", "accounts/P-T/.DS_Store", "accounts/P-T/tester@example.com/.swp",
                 "accounts/P-T/.trash/backup.tar", "accounts/P-T/.trash/old/account.json", "accounts/.trash/backup.json",
                 "players/A-E/.DS_Store", "plrobjs/A-E/.bilbo.obj", "exploits/A-E/.bilbo.exploits" }) {
            EXPECT_FALSE(import_reads(hidden_file)) << hidden_file;
        }
    }

    TEST(PlayerImportPlan, RefusesDamagedAccountsBecauseTheirCharactersCouldLookUnowned)
    {
        const std::string folder(ACCOUNT_FOLDER);
        const SnapshotFile frodo { player_key("frodo", 42), player_text("Frodo", 42) };
        expect_refused({ frodo, { folder + "account.json", "{" } }, 2, Reason::INVALID_ACCOUNT);
        expect_refused({ frodo, { "accounts/A-E/other@example.com/account.json", account_json("") } },
            2, Reason::INVALID_ACCOUNT);
        expect_refused({ { folder + "account.json", account_json("") },
                           { "accounts/P-T/tester.json", account_json("") } },
            1, Reason::SHARED_ACCOUNT);
        expect_refused({ { folder + "account.json", account_json("") },
                           { folder + "vault_dark.json", "bad" } },
            2, Reason::INVALID_VAULT);
        expect_refused({ frodo, frodo }, 2, Reason::DUPLICATE_KEY);
    }

    TEST(PlayerImportPlan, RefusesACharacterOnTwoAccounts)
    {
        const char* const other = R"({"version":1,"account_name":"other","normalized_email":)"
                           R"("other@example.com","characters":["frodo"]})";
        const outcome::Outcome<PlayerImportPlan, PlayerImportRefusal> result = plan_player_import(
            { { std::string(ACCOUNT_FOLDER) + "account.json", account_json(R"("frodo")") },
                { "accounts/K-O/other@example.com/account.json", other },
                { player_key("frodo", 42), player_text("Frodo", 42) } },
            visible_hash);
        ASSERT_FALSE(result);
        EXPECT_EQ(result.error()->reason, Reason::SHARED_CHARACTER);
    }

    TEST(PlayerImportPlan, ReportsNamesNotEverySystemCanStore)
    {
        const PlayerImportPlan plan = planned({ { player_key("con", 42), player_text("Con", 42) } });
        expect_held(plan, 1, HoldReason::UNPORTABLE_NAME);
        const char* const record = R"({"version":1,"account_name":"smith","normalized_email":)"
                            R"("con.smith@example.com","characters":[]})";
        expect_refused({ { "accounts/A-E/con.smith@example.com/account.json", record } }, 1,
            Reason::UNPORTABLE_NAME);
    }

    TEST(PlayerImportPlan, TakesOnlyPlayerFileNamesWithFiveNumbersAndAnId)
    {
        // One candidate filename under players/A-E and whether the import accepts it.
        struct NameCase {
            std::string file; // Name in players/A-E.
            bool taken = false; // The import reads it as a player file.
        };
        const std::vector<NameCase> cases {
            { "bob", true },
            { "bob.1.2.42.4.5", true },
            { "bob.1.2.0042.4.5", true },
            { "bob.1.2.3000000000.4.5", true },
            { "bob..2.42.4.5", false },
            { "bob.1.2..4.5", false },
            { "bob.1.2.42.4.", false },
            { "bob.x.y.42.z.w", false },
            { "bob.1.2.42.4.-5", false },
            { "bob.1.2.42.4", false },
            { "bob.1.2.42.4.5.6", false },
            { "bob.", false },
            { "bob.bak", false },
            { "bob.1.2.0.4.5", false },
            { "bob.1.2.99999999999999999999.4.5", false },
            { "bob.1.2." + std::string(68, '0') + "42.4.5", false }, // 80 bytes.
            { "Bob.1.2.42.4.5", false },
        };
        for (const NameCase& name_case : cases) {
            const PlayerImportPlan plan
                = planned({ { "players/A-E/" + name_case.file, player_text("Bob", 42) } });
            const bool unexpected
                = !plan.held.empty() && plan.held.front().reason == HoldReason::UNEXPECTED_FILE;
            EXPECT_EQ(!unexpected, name_case.taken) << name_case.file;
        }
    }

    TEST(PlayerImportPlan, HoldsALegacyCharacterThatARefusedPlayerFileNames)
    {
        // Any of these could be a newer save than the file the import would convert.
        const std::vector<std::string> refused_files {
            "players/F-J/frodo..1.42.1700000000.0",
            "players/F-J/frodo.20.1.0.1700000000.0",
            "players/F-J/frodo.20.1.42.1700000000.-5",
            "players/F-J/frodo.bak",
            "players/F-J/Frodo.20.1.42.1700000000.0",
            "players/A-E/frodo.20.1.42.1700000000.0",
        };
        const std::string folder(ACCOUNT_FOLDER);
        for (const std::string& refused_file : refused_files) {
            for (const std::string& legacy_file : { std::string("players/F-J/frodo"), player_key("frodo", 42) }) {
                for (const std::string_view characters : { "", R"("frodo")" }) {
                    SCOPED_TRACE(refused_file + " beside " + legacy_file);
                    const PlayerImportPlan plan
                        = planned({ { folder + "account.json", account_json(characters) },
                            { legacy_file, player_text("Frodo", 42) },
                            { refused_file, player_text("Frodo", 42) },
                            { player_key("sam", 43), player_text("Sam", 43) } });
                    ASSERT_EQ(plan.held.size(), 2u);
                    EXPECT_EQ(plan.held[0].position, 3u);
                    EXPECT_EQ(plan.held[0].reason, HoldReason::UNEXPECTED_FILE);
                    EXPECT_EQ(plan.held[1].position, 3u);
                    EXPECT_EQ(plan.held[1].reason, HoldReason::AMBIGUOUS_VERSION);
                    EXPECT_EQ(plan.held[1].character, "frodo");
                    EXPECT_EQ(plan.counts.owned, 0u);
                    EXPECT_EQ(plan.counts.unclaimed, 1u);
                }
            }
        }
    }

    TEST(PlayerImportPlan, PublishesACharacterFromItsAccountsCopyBesideARefusedPlayerFile)
    {
        const std::string folder(ACCOUNT_FOLDER);
        const PlayerImportPlan plan = planned(joined({ { folder + "account.json", account_json(R"("frodo")") },
                                                         { folder + "frodo.character.json", character_json("Frodo", 42) },
                                                         { "players/F-J/frodo..1.42.1700000000.0", player_text("Frodo", 42) } },
            empty_belongings("frodo")));
        expect_held(plan, 3, HoldReason::UNEXPECTED_FILE);
        EXPECT_EQ(plan.counts.owned, 1u);
    }

    TEST(PlayerImportPlan, HoldsACharacterWhoseOlderLegacyFileIsAnotherPlayers)
    {
        const std::string folder(ACCOUNT_FOLDER);
        const SnapshotFile account { folder + "account.json", account_json(R"("sam")") };
        const SnapshotFile current { folder + "sam.character.json", character_json("Sam", 43) };
        const SnapshotFile versioned { player_key("sam", 99), "unreadable" };
        const SnapshotFile flat { "players/P-T/sam", player_text("Sam", 99) };
        const std::vector<Snapshot> snapshots {
            { account, current, versioned },
            { account, current, flat },
            { account, { player_key("sam", 43), player_text("Sam", 43) }, flat },
        };
        for (const Snapshot& snapshot : snapshots) {
            SCOPED_TRACE(snapshot.back().key);
            const PlayerImportPlan plan = planned(snapshot);
            EXPECT_EQ(plan.counts.owned, 0u);
            EXPECT_EQ(plan.counts.leftovers, 0u);
            expect_held(plan, 3, HoldReason::ID_CONFLICT);
        }
    }

    TEST(PlayerImportPlan, CountsOlderLegacyFilesOfTheSamePlayerAsLeftovers)
    {
        const std::string folder(ACCOUNT_FOLDER);
        const std::string without_id = "#player\nversion     1\nname        Sam\nlevel       3\nend\n";
        const std::vector<SnapshotFile> older_files {
            { player_key("sam", 43), player_text("Sam", 43) },
            { "players/P-T/sam", player_text("Sam", 43) },
            { "players/P-T/sam", player_text("Sam", 0) },
            { "players/P-T/sam", without_id },
            { "players/P-T/sam", "" },
        };
        for (const SnapshotFile& older_file : older_files) {
            SCOPED_TRACE(older_file.key + ": " + older_file.bytes);
            const PlayerImportPlan plan = planned(joined({ { folder + "account.json", account_json(R"("sam")") },
                                                             { folder + "sam.character.json", character_json("Sam", 43) }, older_file },
                empty_belongings("sam")));
            EXPECT_TRUE(plan.held.empty());
            EXPECT_EQ(plan.counts.owned, 1u);
            EXPECT_EQ(plan.counts.leftovers, 1u);
        }
    }

    TEST(PlayerImportPlan, AccountsForEveryOtherFile)
    {
        const PlayerImportPlan plan = planned({ { "players/ZZZ/gone", "deleted" },
            { "exploits/ZZZ/gone.exploits", "deleted" },
            { "legacy_archive/F-J/frodo/1-42/players/frodo", "archived" },
            { "plrobjs/F-J/nobody.obj", object_save(1) },
            { "exploits/F-J/nobody.exploits", "" },
            { "players/temp", "scratch" },
            { "plrobjs/F-J/notes.txt", "text" },
            { "players/F-J/frodo.bak", "copy" } });
        EXPECT_EQ(plan.counts.archived, 3u);
        EXPECT_EQ(plan.counts.orphans, 2u);
        EXPECT_EQ(plan.counts.unrelated, 2u);
        expect_held(plan, 8, HoldReason::UNEXPECTED_FILE);
        EXPECT_TRUE(plan.outputs.empty());
    }

    TEST(PlayerImportPlan, IgnoresFilesInsideAFolderNamedLikeAPlayerFile)
    {
        const PlayerImportPlan plan = planned({ { "players/F-J/frodo", player_text("Frodo", 42) },
            { player_key("sam", 43), player_text("Sam", 43) },
            // Unread by the snapshot reader, so without bytes. Its ID is Sam's.
            { "players/F-J/frodo.bak/sam.20.1.43.1700000000.0", "" },
            { "players/F-J/frodo.old/notes.txt", "" } });
        EXPECT_TRUE(plan.held.empty());
        EXPECT_EQ(plan.counts.unclaimed, 2u);
        EXPECT_EQ(plan.counts.unrelated, 2u);
    }

    TEST(PlayerImportPlan, HoldsPlayerFilesInTheWrongFolder)
    {
        const PlayerImportPlan plan = planned({ { "players/A-E/frodo", player_text("Frodo", 42) } });
        expect_held(plan, 1, HoldReason::UNEXPECTED_FILE);
    }

    TEST(PlayerImportPlan, AcceptsASnapshotWithoutAccountsOrCharacters)
    {
        EXPECT_TRUE(planned({ }).outputs.empty());
    }
} // namespace
} // namespace rots::storage_fs
