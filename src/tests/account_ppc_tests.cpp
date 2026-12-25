#include "../account_management.h"
#include "../account_management_types.h"
#include "../account_ppc.h"
#include "../character_json.h"
#include "../color.h"
#include "../db.h"
#include "rots/json/json_utils.h"
#include "../msdp_mode.h"
#include "../owned_character.h"
#include "../protocol.h"
#include "../structs.h"
#include "../utils.h"
#include "scripted_socket.h"
#include "test_cleanup.h"

#include <gtest/gtest.h>

#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <limits.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

// Declared exactly like account_ppc.cpp/act_othe.cpp/interpre.cpp -- descriptor_list has no
// header declaration anywhere in the codebase. Must live at file scope (not inside the
// anonymous namespace below) or it names a distinct per-translation-unit symbol instead of
// the real global in comm.cpp.
extern struct descriptor_data* descriptor_list;

namespace {

class TemporaryDirectory {
public:
    TemporaryDirectory()
    {
        char directory_template[] = "/tmp/rots-account-tests-XXXXXX";
        char* created_path = mkdtemp(directory_template);
        EXPECT_NE(created_path, nullptr) << "Expected mkdtemp to create a temporary directory for account-management tests.";
        if (created_path)
            m_path = created_path;
    }

    ~TemporaryDirectory()
    {
        if (!m_path.empty())
            remove_tree(m_path);
    }

    const std::string& path() const
    {
        return m_path;
    }

private:
    static void remove_tree(const std::string& path)
    {
        DIR* directory = opendir(path.c_str());
        if (directory == nullptr) {
            std::remove(path.c_str());
            return;
        }

        while (dirent* entry = readdir(directory)) {
            if (std::strcmp(entry->d_name, ".") == 0 || std::strcmp(entry->d_name, "..") == 0)
                continue;

            const std::string child_path = path + "/" + entry->d_name;
            struct stat file_info { };
            if (stat(child_path.c_str(), &file_info) != 0)
                continue;

            if (S_ISDIR(file_info.st_mode))
                remove_tree(child_path);
            else
                std::remove(child_path.c_str());
        }

        closedir(directory);
        rmdir(path.c_str());
    }

    std::string m_path;
};

// ppc_apply_account_to_character reads the account through the storage root ".", so a test
// that needs to drive that exact entry point (rather than its _in form) has to move the
// process into a scratch directory for the duration.
class ScopedWorkingDirectory {
public:
    explicit ScopedWorkingDirectory(const std::string& path)
    {
        char buffer[PATH_MAX];
        char* current = getcwd(buffer, sizeof(buffer));
        EXPECT_NE(current, nullptr);
        if (current != nullptr)
            m_original_path = current;
        EXPECT_EQ(chdir(path.c_str()), 0);
    }

    ~ScopedWorkingDirectory()
    {
        if (!m_original_path.empty())
            EXPECT_EQ(chdir(m_original_path.c_str()), 0);
    }

private:
    std::string m_original_path;
};

TEST(AccountPpcMask, CoversEveryPpcOptionAndNothingElse)
{
    const long expected = PRF_PROMPT | PRF_ADVANCED_PROMPT | PRF_ADVANCED_VIEW
        | PRF_BRIEF | PRF_COMPACT | PRF_SPAM | PRF_WRAP | PRF_ECHO
        | PRF_MSDP | PRF_MSDP_STANDARD | PRF_LATIN1 | PRF_SPINNER
        | PRF_INV_SORT1 | PRF_INV_SORT2 | PRF_COLOR | PRF_LEGACY_EXITS;
    EXPECT_EQ(PPC_PRF_MASK, expected);
}

TEST(AccountPpcMask, ExcludesCharacterAndMoodSettings)
{
    EXPECT_EQ(PPC_PRF_MASK & PRF_NOTELL, 0);
    EXPECT_EQ(PPC_PRF_MASK & PRF_NARRATE, 0);
    EXPECT_EQ(PPC_PRF_MASK & PRF_CHAT, 0);
    EXPECT_EQ(PPC_PRF_MASK & PRF_SING, 0);
    EXPECT_EQ(PPC_PRF_MASK & PRF_MENTAL, 0);
    EXPECT_EQ(PPC_PRF_MASK & PRF_SWIM, 0);
    EXPECT_EQ(PPC_PRF_MASK & PRF_SUMMONABLE, 0);
    EXPECT_EQ(PPC_PRF_MASK & PRF_HOLYLIGHT, 0);
    EXPECT_EQ(PPC_PRF_MASK & PRF_ROOMFLAGS, 0);
    EXPECT_EQ(PPC_PRF_MASK & PRF_WIZ, 0);
    EXPECT_EQ(PPC_PRF_MASK & PRF_LOG1, 0);
    EXPECT_EQ(PPC_PRF_MASK & PRF_LOG2, 0);
    EXPECT_EQ(PPC_PRF_MASK & PRF_LOG3, 0);
}

TEST(AccountPpcPreferences, DefaultsToAbsent)
{
    account::AccountData account;
    EXPECT_FALSE(account.preferences.present);
    EXPECT_EQ(account.preferences.preference_flags, 0);
}

TEST(AccountPpcPreferences, ColourArraysAreZeroInitialised)
{
    account::AccountPreferences preferences;
    for (int index = 0; index < MAX_COLOR_FIELDS; ++index) {
        EXPECT_EQ(preferences.colors[index], 0) << "slot " << index;
        EXPECT_EQ(preferences.color_settings[index].foreground.mode, ColorValueMode::DEFAULT);
        EXPECT_EQ(preferences.color_settings[index].background.mode, ColorValueMode::DEFAULT);
    }
}

TEST(AccountPpcColorSlots, RoundTripsAnsiAndTruecolorSlots)
{
    char colors[MAX_COLOR_FIELDS] = {};
    ColorSlotData settings[MAX_COLOR_FIELDS] = { };

    colors[COLOR_NARR] = CRED;
    settings[COLOR_NARR].foreground.mode = ColorValueMode::ANSI16;
    settings[COLOR_NARR].foreground.ansi = CRED;

    settings[COLOR_TELL].foreground.mode = ColorValueMode::TRUECOLOR;
    settings[COLOR_TELL].foreground.red = 18;
    settings[COLOR_TELL].foreground.green = 200;
    settings[COLOR_TELL].foreground.blue = 7;
    settings[COLOR_TELL].background.mode = ColorValueMode::ANSI16;
    settings[COLOR_TELL].background.ansi = CBBLU;

    const std::string body = character_json::encode_color_slots_object(colors, settings);
    const std::string document = "{\"colors\": {" + body + "}}";

    char decoded_colors[MAX_COLOR_FIELDS] = {};
    ColorSlotData decoded_settings[MAX_COLOR_FIELDS] = { };
    std::string error_message;
    rots::json::JsonReader reader(document);
    const rots::json::JsonStatus parse_status = reader.parse_root_object(
        [&](std::string_view key, rots::json::JsonReader& nested) -> rots::json::JsonStatus {
            if (key == "colors") {
                std::string nested_error;
                if (!character_json::parse_color_slots_object(&nested, decoded_colors, decoded_settings, &nested_error)) {
                    return rots::json::JsonStatus::failure(rots::json::JsonError {
                        rots::json::JsonErrorCode::CALLBACK_FAILED, nested_error });
                }
                return rots::json::JsonStatus::success(std::monostate { });
            }
            return nested.skip_value();
        });
    if (!parse_status) {
        error_message = parse_status.error()->message;
    }
    const bool parsed = static_cast<bool>(parse_status);

    ASSERT_TRUE(parsed) << error_message;
    EXPECT_EQ(decoded_colors[COLOR_NARR], CRED);
    EXPECT_EQ(decoded_settings[COLOR_TELL].foreground.mode, ColorValueMode::TRUECOLOR);
    EXPECT_EQ(decoded_settings[COLOR_TELL].foreground.red, 18);
    EXPECT_EQ(decoded_settings[COLOR_TELL].foreground.green, 200);
    EXPECT_EQ(decoded_settings[COLOR_TELL].foreground.blue, 7);
    EXPECT_EQ(decoded_settings[COLOR_TELL].background.mode, ColorValueMode::ANSI16);
    EXPECT_EQ(decoded_settings[COLOR_TELL].background.ansi, CBBLU);
}

TEST(AccountPpcColorSlots, OmitsDefaultSlotsAndResetsOnParse)
{
    char colors[MAX_COLOR_FIELDS] = {};
    ColorSlotData settings[MAX_COLOR_FIELDS] = { };
    EXPECT_EQ(character_json::encode_color_slots_object(colors, settings), "");

    char decoded_colors[MAX_COLOR_FIELDS];
    ColorSlotData decoded_settings[MAX_COLOR_FIELDS];
    for (int index = 0; index < MAX_COLOR_FIELDS; ++index) {
        decoded_colors[index] = CWHT;
        decoded_settings[index].foreground.mode = ColorValueMode::ANSI16;
    }

    // Named: JsonReader keeps a reference to its input, so the deleted rvalue constructor refuses
    // a temporary here.
    const std::string colors_json = "{\"colors\": {}}";
    rots::json::JsonReader reader(colors_json);
    const rots::json::JsonStatus empty_status = reader.parse_root_object(
        [&](std::string_view key, rots::json::JsonReader& nested) -> rots::json::JsonStatus {
            if (key == "colors") {
                std::string nested_error;
                if (!character_json::parse_color_slots_object(&nested, decoded_colors, decoded_settings, &nested_error)) {
                    return rots::json::JsonStatus::failure(rots::json::JsonError {
                        rots::json::JsonErrorCode::CALLBACK_FAILED, nested_error });
                }
                return rots::json::JsonStatus::success(std::monostate { });
            }
            return nested.skip_value();
        });
    ASSERT_TRUE(empty_status) << empty_status.error()->message;

    for (int index = 0; index < MAX_COLOR_FIELDS; ++index) {
        EXPECT_EQ(decoded_colors[index], 0) << "slot " << index;
        EXPECT_EQ(decoded_settings[index].foreground.mode, ColorValueMode::DEFAULT) << "slot " << index;
    }
}

account::AccountData make_minimal_account()
{
    account::AccountData account;
    account.account_name = "ppctester";
    account.normalized_email = "ppctester@example.com";
    account.password_hash = "hash";
    account.password_salt = "salt";
    return account;
}

TEST(AccountPpcStorage, RoundTripsPreferences)
{
    account::AccountData account = make_minimal_account();
    account.preferences.present = true;
    account.preferences.preference_flags = PRF_BRIEF | PRF_COMPACT | PRF_MSDP;
    account.preferences.colors[COLOR_NARR] = CRED;
    account.preferences.color_settings[COLOR_NARR].foreground.mode = ColorValueMode::ANSI16;
    account.preferences.color_settings[COLOR_NARR].foreground.ansi = CRED;

    const std::string json = account::serialize_account_to_json(account);
    account::AccountData reloaded;
    std::string error_message;
    ASSERT_TRUE(account::deserialize_account_from_json(json, &reloaded, &error_message)) << error_message;

    EXPECT_TRUE(reloaded.preferences.present);
    EXPECT_EQ(reloaded.preferences.preference_flags, PRF_BRIEF | PRF_COMPACT | PRF_MSDP);
    EXPECT_EQ(reloaded.preferences.colors[COLOR_NARR], CRED);
    EXPECT_EQ(reloaded.preferences.color_settings[COLOR_NARR].foreground.mode, ColorValueMode::ANSI16);
    EXPECT_EQ(reloaded.preferences.color_settings[COLOR_NARR].foreground.ansi, CRED);
}

TEST(AccountPpcStorage, AbsentPreferencesKeyYieldsNotPresent)
{
    account::AccountData account = make_minimal_account();
    const std::string json = account::serialize_account_to_json(account);
    ASSERT_EQ(json.find("\"preferences\""), std::string::npos)
        << "An account with no PPC must not emit a preferences key.";

    account::AccountData reloaded;
    std::string error_message;
    ASSERT_TRUE(account::deserialize_account_from_json(json, &reloaded, &error_message)) << error_message;
    EXPECT_FALSE(reloaded.preferences.present);
    EXPECT_EQ(reloaded.version, 1);
}

TEST(AccountPpcStorage, SchemaVersionIsNotBumped)
{
    EXPECT_EQ(account::ACCOUNT_SCHEMA_VERSION, 1)
        << "Bumping the version makes deserialize reject every existing account file.";

    account::AccountData account = make_minimal_account();
    account.preferences.present = true;
    account.preferences.preference_flags = PRF_BRIEF;
    account::AccountData reloaded;
    std::string error_message;
    ASSERT_TRUE(account::deserialize_account_from_json(
        account::serialize_account_to_json(account), &reloaded, &error_message))
        << error_message;
    EXPECT_EQ(reloaded.version, 1);
}

TEST(AccountPpcStorage, PreferencesKeyIsNotTheFinalField)
{
    account::AccountData account = make_minimal_account();
    account.preferences.present = true;
    account.preferences.preference_flags = PRF_BRIEF;
    const std::string json = account::serialize_account_to_json(account);
    EXPECT_LT(json.find("\"preferences\""), json.find("\"password_reset_attempt_count\""))
        << "password_reset_attempt_count must stay the last, comma-less field.";
}

// Account preferences skip unrecognized flag and color names so an older binary can still boot
// an account.json written by a newer build (character files still reject unknown names).
TEST(AccountPpcStorage, PreferencesBlockSkipsUnknownFlagAndColorNamesInsteadOfFailingToParse)
{
    account::AccountData account = make_minimal_account();
    account.preferences.present = true;
    account.preferences.preference_flags = PRF_BRIEF;
    account.preferences.colors[COLOR_NARR] = CRED;
    account.preferences.color_settings[COLOR_NARR].foreground.mode = ColorValueMode::ANSI16;
    account.preferences.color_settings[COLOR_NARR].foreground.ansi = CRED;

    std::string json = account::serialize_account_to_json(account);
    ASSERT_NE(json.find("\"flags\": [\"brief\"]"), std::string::npos) << json;
    ASSERT_NE(json.find("\"colors\": {\"narrate\""), std::string::npos) << json;

    // Simulate a future build's account.json: an unrecognised flag name mixed in with a known
    // one, and an unrecognised colour key (with an arbitrary value shape -- skip_value must
    // accept any well-formed JSON value) alongside a known colour slot.
    json.replace(json.find("\"flags\": [\"brief\"]"), std::string("\"flags\": [\"brief\"]").size(),
        "\"flags\": [\"brief\", \"future_flag_from_a_later_build\"]");
    json.replace(json.find("\"colors\": {\"narrate\""), std::string("\"colors\": {").size(),
        "\"colors\": {\"future_color_slot\": 12345, ");

    account::AccountData reloaded;
    std::string error_message;
    ASSERT_TRUE(account::deserialize_account_from_json(json, &reloaded, &error_message)) << error_message;

    EXPECT_TRUE(reloaded.preferences.present);
    EXPECT_EQ(reloaded.preferences.preference_flags, PRF_BRIEF);
    EXPECT_EQ(reloaded.preferences.colors[COLOR_NARR], CRED);
    EXPECT_EQ(reloaded.preferences.color_settings[COLOR_NARR].foreground.mode, ColorValueMode::ANSI16);
    EXPECT_EQ(reloaded.preferences.color_settings[COLOR_NARR].foreground.ansi, CRED);
}

// Same hazard as the test above on a different axis: an unrecognised colour *mode* used to
// fail the whole parse, and db.cpp:661 turns a failed account parse at boot into exit(1). A
// future build that adds a colour mode, writes accounts carrying it, and is then rolled back
// must not stop this binary starting.
TEST(AccountPpcStorage, PreferencesBlockSkipsAnUnknownColourModeInsteadOfFailingToParse)
{
    account::AccountData account = make_minimal_account();
    account.preferences.present = true;
    account.preferences.preference_flags = PRF_BRIEF;
    account.preferences.colors[COLOR_NARR] = CRED;
    account.preferences.color_settings[COLOR_NARR].foreground.mode = ColorValueMode::ANSI16;
    account.preferences.color_settings[COLOR_NARR].foreground.ansi = CRED;
    account.preferences.color_settings[COLOR_NARR].background.mode = ColorValueMode::ANSI16;
    account.preferences.color_settings[COLOR_NARR].background.ansi = CBLU;
    account.preferences.colors[COLOR_YELL] = CGRN;
    account.preferences.color_settings[COLOR_YELL].foreground.mode = ColorValueMode::ANSI16;
    account.preferences.color_settings[COLOR_YELL].foreground.ansi = CGRN;

    std::string json = account::serialize_account_to_json(account);
    const std::string narrate_slot = "\"narrate\": {\"foreground\": {\"mode\": \"ansi16\", \"value\": 1}, "
                                     "\"background\": {\"mode\": \"ansi16\", \"value\": 4}}";
    ASSERT_NE(json.find(narrate_slot), std::string::npos) << json;

    // A mode a later build might add, in an account this build then has to read.
    json.replace(json.find(narrate_slot), narrate_slot.size(),
        "\"narrate\": {\"foreground\": {\"mode\": \"palette256\", \"value\": 137}, "
        "\"background\": {\"mode\": \"ansi16\", \"value\": 4}}");

    account::AccountData reloaded;
    std::string error_message;
    ASSERT_TRUE(account::deserialize_account_from_json(json, &reloaded, &error_message)) << error_message;

    EXPECT_TRUE(reloaded.preferences.present);
    EXPECT_EQ(reloaded.preferences.preference_flags, PRF_BRIEF);

    // Only the colour value that carried the unknown mode falls back to the default. The other
    // axis of the same slot survives, because nothing about it was unreadable.
    EXPECT_EQ(reloaded.preferences.color_settings[COLOR_NARR].foreground.mode, ColorValueMode::DEFAULT);
    EXPECT_EQ(reloaded.preferences.colors[COLOR_NARR], CNRM);
    EXPECT_EQ(reloaded.preferences.color_settings[COLOR_NARR].background.mode, ColorValueMode::ANSI16);
    EXPECT_EQ(reloaded.preferences.color_settings[COLOR_NARR].background.ansi, CBLU);

    // And every other slot is untouched.
    EXPECT_EQ(reloaded.preferences.colors[COLOR_YELL], CGRN);
    EXPECT_EQ(reloaded.preferences.color_settings[COLOR_YELL].foreground.mode, ColorValueMode::ANSI16);
    EXPECT_EQ(reloaded.preferences.color_settings[COLOR_YELL].foreground.ansi, CGRN);
}

// An ANSI16 index that is not in color_sequence[]: clamped on the way in, never fatal. A
// preferences block that failed to parse would take the whole account file with it, and an
// account file that fails to parse stops the server booting.
TEST(AccountPpcStorage, PreferencesBlockClampsAnOutOfRangeAnsiColourInsteadOfKeepingIt)
{
    account::AccountData account = make_minimal_account();
    account.preferences.present = true;
    account.preferences.preference_flags = PRF_BRIEF;
    account.preferences.colors[COLOR_NARR] = CRED;
    account.preferences.color_settings[COLOR_NARR].foreground.mode = ColorValueMode::ANSI16;
    account.preferences.color_settings[COLOR_NARR].foreground.ansi = CRED;

    std::string json = account::serialize_account_to_json(account);
    const std::string narrate_slot = "\"narrate\": {\"foreground\": {\"mode\": \"ansi16\", \"value\": 1}, "
                                     "\"background\": {\"mode\": \"default\"}}";
    ASSERT_NE(json.find(narrate_slot), std::string::npos) << json;
    json.replace(json.find(narrate_slot), narrate_slot.size(),
        "\"narrate\": {\"foreground\": {\"mode\": \"ansi16\", \"value\": 200}, "
        "\"background\": {\"mode\": \"default\"}}");

    account::AccountData reloaded;
    std::string error_message;
    ASSERT_TRUE(account::deserialize_account_from_json(json, &reloaded, &error_message)) << error_message;

    EXPECT_TRUE(reloaded.preferences.present);
    EXPECT_EQ(reloaded.preferences.color_settings[COLOR_NARR].foreground.ansi, CNRM);
    EXPECT_EQ(reloaded.preferences.colors[COLOR_NARR], CNRM);
}

TEST(AccountPpcStorage, MasksNonPpcBitsOutOnWriteAndRead)
{
    account::AccountData account = make_minimal_account();
    account.preferences.present = true;
    // PRF_NOTELL is a character/mood setting, not a PPC option -- it must never survive the
    // account-level round trip.
    account.preferences.preference_flags = PRF_BRIEF | PRF_NOTELL;

    const std::string json = account::serialize_account_to_json(account);
    EXPECT_EQ(json.find("\"notell\""), std::string::npos)
        << "PRF_NOTELL is not a PPC bit and must not be emitted.";

    account::AccountData reloaded;
    std::string error_message;
    ASSERT_TRUE(account::deserialize_account_from_json(json, &reloaded, &error_message)) << error_message;
    EXPECT_EQ(reloaded.preferences.preference_flags & PRF_NOTELL, 0)
        << "PRF_NOTELL must not survive deserialization either.";
    EXPECT_NE(reloaded.preferences.preference_flags & PRF_BRIEF, 0);
}

struct PpcTestCharacter {
    PpcTestCharacter()
    {
        RELEASE(character->profs); /* prof_storage stands in for it */
        character->profs = &prof_storage;
    }
    ~PpcTestCharacter()
    {
        character->profs = nullptr; /* prof_storage is not the heap's, so free_char must skip it */
    }

    // The profession block the character uses in place of the one clear_char allocates.
    char_prof_data prof_storage {};
    // The character under test, freed with free_char after the destructor has detached prof_storage.
    owned_character character;
};

// ppc_store_character_to_account_in refuses to write the account until the character has read
// it (char_data::ppc_account_loaded, set only by ppc_apply_account_to_character_in). Tests that
// are about the *store* logic rather than about the invariant itself stand in for that read
// with this helper, so they keep asserting what they were written to assert.
void mark_account_ppc_read(char_data* character)
{
    character->ppc_account_loaded = true;
}

TEST(AccountPpcInvariant, AFreshCharacterHasNotReadItsAccountYet)
{
    PpcTestCharacter subject;
    EXPECT_FALSE(subject.character->ppc_account_loaded)
        << "clear_char must leave the flag false, or the guard is open on every new character.";
}

TEST(AccountPpcApply, PreservesNonPpcPreferenceBits)
{
    PpcTestCharacter subject;
    PRF_FLAGS(subject.character) = PRF_NOTELL | PRF_SING | PRF_MENTAL | PRF_SWIM | PRF_BRIEF;

    account::AccountPreferences preferences;
    preferences.present = true;
    preferences.preference_flags = PRF_COMPACT | PRF_MSDP;

    ppc_write_to_character(preferences, subject.character);

    EXPECT_TRUE(PRF_FLAGGED(subject.character, PRF_NOTELL));
    EXPECT_TRUE(PRF_FLAGGED(subject.character, PRF_SING));
    EXPECT_TRUE(PRF_FLAGGED(subject.character, PRF_MENTAL));
    EXPECT_TRUE(PRF_FLAGGED(subject.character, PRF_SWIM));
    EXPECT_TRUE(PRF_FLAGGED(subject.character, PRF_COMPACT));
    EXPECT_TRUE(PRF_FLAGGED(subject.character, PRF_MSDP));
    EXPECT_FALSE(PRF_FLAGGED(subject.character, PRF_BRIEF))
        << "A PPC bit clear on the account must be cleared on the character.";
}

TEST(AccountPpcApply, IsANoOpWhenPreferencesAreAbsent)
{
    PpcTestCharacter subject;
    PRF_FLAGS(subject.character) = PRF_BRIEF | PRF_NOTELL;

    account::AccountPreferences preferences;
    ppc_write_to_character(preferences, subject.character);

    EXPECT_TRUE(PRF_FLAGGED(subject.character, PRF_BRIEF));
    EXPECT_TRUE(PRF_FLAGGED(subject.character, PRF_NOTELL));
}

TEST(AccountPpcApply, RoundTripsThroughACharacter)
{
    PpcTestCharacter source;
    PRF_FLAGS(source.character) = PRF_BRIEF | PRF_WRAP | PRF_COLOR | PRF_NOTELL;
    source.character->profs->colors[COLOR_CHAT] = CGRN;
    source.character->profs->color_settings[COLOR_CHAT].foreground.mode = ColorValueMode::ANSI16;
    source.character->profs->color_settings[COLOR_CHAT].foreground.ansi = CGRN;

    const account::AccountPreferences preferences = ppc_read_from_character(source.character);
    EXPECT_TRUE(preferences.present);
    EXPECT_EQ(preferences.preference_flags & PRF_NOTELL, 0)
        << "ppc_read_from_character must mask out non-PPC bits.";

    PpcTestCharacter destination;
    ppc_write_to_character(preferences, destination.character);

    EXPECT_TRUE(PRF_FLAGGED(destination.character, PRF_BRIEF));
    EXPECT_TRUE(PRF_FLAGGED(destination.character, PRF_WRAP));
    EXPECT_TRUE(PRF_FLAGGED(destination.character, PRF_COLOR));
    EXPECT_EQ(destination.character->profs->colors[COLOR_CHAT], CGRN);
    EXPECT_EQ(destination.character->profs->color_settings[COLOR_CHAT].foreground.ansi, CGRN);
}

TEST(AccountPpcEqual, DetectsFlagAndColourDifferences)
{
    account::AccountPreferences left;
    left.present = true;
    left.preference_flags = PRF_BRIEF;
    account::AccountPreferences right = left;
    EXPECT_TRUE(ppc_equal(left, right));

    right.preference_flags |= PRF_COMPACT;
    EXPECT_FALSE(ppc_equal(left, right));

    right = left;
    right.colors[COLOR_SAY] = CYEL;
    EXPECT_FALSE(ppc_equal(left, right));

    right = left;
    right.color_settings[COLOR_SAY].background.mode = ColorValueMode::TRUECOLOR;
    EXPECT_FALSE(ppc_equal(left, right));
}

TEST(AccountPpcEqual, IgnoresNonPpcBitsAndPresence)
{
    account::AccountPreferences left;
    left.present = true;
    left.preference_flags = PRF_BRIEF | PRF_NOTELL;
    account::AccountPreferences right;
    right.present = false;
    right.preference_flags = PRF_BRIEF | PRF_SING;
    EXPECT_TRUE(ppc_equal(left, right));
}

TEST(AccountPpcLogin, SeedsAnAccountThatHasNoPreferences)
{
    TemporaryDirectory root;
    account::AccountData account = make_minimal_account();
    ASSERT_TRUE(account::write_account_file(root.path(), account, nullptr));

    PpcTestCharacter subject;
    PRF_FLAGS(subject.character) = PRF_BRIEF | PRF_WRAP | PRF_NOTELL;
    subject.character->profs->colors[COLOR_SAY] = CYEL;

    ppc_apply_account_to_character_in(root.path(), account.account_name.c_str(), subject.character);

    account::AccountData reloaded;
    ASSERT_TRUE(account::read_account_file_uncached(root.path(), account.account_name, &reloaded, nullptr));
    EXPECT_TRUE(reloaded.preferences.present);
    EXPECT_EQ(reloaded.preferences.preference_flags, PRF_BRIEF | PRF_WRAP);
    EXPECT_EQ(reloaded.preferences.colors[COLOR_SAY], CYEL);
    EXPECT_TRUE(PRF_FLAGGED(subject.character, PRF_NOTELL))
        << "Seeding must not disturb the character.";
}

TEST(AccountPpcLogin, AppliesStoredPreferencesToTheCharacter)
{
    TemporaryDirectory root;
    account::AccountData account = make_minimal_account();
    account.preferences.present = true;
    account.preferences.preference_flags = PRF_COMPACT | PRF_MSDP;
    account.preferences.colors[COLOR_TELL] = CBCYN;
    ASSERT_TRUE(account::write_account_file(root.path(), account, nullptr));

    PpcTestCharacter subject;
    PRF_FLAGS(subject.character) = PRF_BRIEF | PRF_SING;

    ppc_apply_account_to_character_in(root.path(), account.account_name.c_str(), subject.character);

    EXPECT_TRUE(PRF_FLAGGED(subject.character, PRF_COMPACT));
    EXPECT_TRUE(PRF_FLAGGED(subject.character, PRF_MSDP));
    EXPECT_FALSE(PRF_FLAGGED(subject.character, PRF_BRIEF));
    EXPECT_TRUE(PRF_FLAGGED(subject.character, PRF_SING)) << "Non-PPC bits survive.";
    EXPECT_EQ(subject.character->profs->colors[COLOR_TELL], CBCYN);
}

TEST(AccountPpcLogin, IsSafeWhenTheAccountCannotBeRead)
{
    TemporaryDirectory root;
    PpcTestCharacter subject;
    PRF_FLAGS(subject.character) = PRF_BRIEF | PRF_NOTELL;

    ppc_apply_account_to_character_in(root.path(), "nosuchaccount", subject.character);

    EXPECT_TRUE(PRF_FLAGGED(subject.character, PRF_BRIEF))
        << "An unreadable account must never blank a player's settings.";
    EXPECT_TRUE(PRF_FLAGGED(subject.character, PRF_NOTELL));
}

TEST(AccountPpcLogin, IsSafeWithNoAccountName)
{
    TemporaryDirectory root;
    PpcTestCharacter subject;
    PRF_FLAGS(subject.character) = PRF_BRIEF;
    ppc_apply_account_to_character_in(root.path(), "", subject.character);
    ppc_apply_account_to_character_in(root.path(), nullptr, subject.character);
    EXPECT_TRUE(PRF_FLAGGED(subject.character, PRF_BRIEF));
}

// A level-0 character enters apply/seed before do_start with default flags and colors, so it
// must not seed an account that already has other linked characters.
TEST(AccountPpcLogin, DoesNotSeedFromABrandNewCharacterWhenTheAccountHasOtherLinkedCharacters)
{
    TemporaryDirectory root;
    account::AccountData account = make_minimal_account();
    account.characters = { "established", "brandnew" };
    ASSERT_TRUE(account::write_account_file(root.path(), account, nullptr));

    PpcTestCharacter subject;
    ASSERT_EQ(GET_LEVEL(subject.character), 0);
    PRF_FLAGS(subject.character) = PRF_BRIEF;
    subject.character->profs->colors[COLOR_SAY] = CYEL;

    ppc_apply_account_to_character_in(root.path(), account.account_name.c_str(), subject.character);

    account::AccountData reloaded;
    ASSERT_TRUE(account::read_account_file_uncached(root.path(), account.account_name, &reloaded, nullptr));
    EXPECT_FALSE(reloaded.preferences.present)
        << "A level-0 character must not seed an account that already has other linked characters.";
    EXPECT_TRUE(PRF_FLAGGED(subject.character, PRF_BRIEF))
        << "Skipping the seed must not disturb the character.";
}

// The very first character linked to a brand-new account is the legitimate case: it still
// seeds, including whatever colour/latin-1 answers the player just gave during creation.
TEST(AccountPpcLogin, SeedsFromABrandNewCharacterWhenItIsTheOnlyLinkedCharacter)
{
    TemporaryDirectory root;
    account::AccountData account = make_minimal_account();
    account.characters = { "brandnew" };
    ASSERT_TRUE(account::write_account_file(root.path(), account, nullptr));

    PpcTestCharacter subject;
    ASSERT_EQ(GET_LEVEL(subject.character), 0);
    PRF_FLAGS(subject.character) = PRF_BRIEF | PRF_LATIN1;
    subject.character->profs->colors[COLOR_SAY] = CYEL;

    ppc_apply_account_to_character_in(root.path(), account.account_name.c_str(), subject.character);

    account::AccountData reloaded;
    ASSERT_TRUE(account::read_account_file_uncached(root.path(), account.account_name, &reloaded, nullptr));
    EXPECT_TRUE(reloaded.preferences.present)
        << "The first character on a brand-new account must still seed.";
    EXPECT_EQ(reloaded.preferences.preference_flags, PRF_BRIEF | PRF_LATIN1);
    EXPECT_EQ(reloaded.preferences.colors[COLOR_SAY], CYEL);
}

TEST(AccountPpcSave, DoesNotWriteWhenNothingChanged)
{
    TemporaryDirectory root;
    account::AccountData account = make_minimal_account();
    account.preferences.present = true;
    account.preferences.preference_flags = PRF_BRIEF | PRF_WRAP;
    ASSERT_TRUE(account::write_account_file(root.path(), account, nullptr));

    const std::string account_path = account::account_file_path(root.path(), account.normalized_email);
    std::string bytes_before;
    ASSERT_TRUE(account::read_text_file(account_path, &bytes_before, nullptr));

    PpcTestCharacter subject;
    PRF_FLAGS(subject.character) = PRF_BRIEF | PRF_WRAP | PRF_NOTELL;
    mark_account_ppc_read(subject.character);

    EXPECT_FALSE(ppc_store_character_to_account_in(root.path(), account.account_name, subject.character))
        << "An unchanged PPC must not write the account: every write flushes the account cache.";

    std::string bytes_after;
    ASSERT_TRUE(account::read_text_file(account_path, &bytes_after, nullptr));
    EXPECT_EQ(bytes_before, bytes_after)
        << "The account file's bytes must be untouched -- a false return with a broken read "
           "would otherwise pass this test just as easily as a genuine no-op.";
}

TEST(AccountPpcSave, DoesNotWriteWhenTheAccountHasNoPreferencesYet)
{
    TemporaryDirectory root;
    account::AccountData account = make_minimal_account();
    ASSERT_TRUE(account::write_account_file(root.path(), account, nullptr));
    ASSERT_FALSE(account.preferences.present);

    PpcTestCharacter subject;
    // Above level 0 so this exercises the plain absent-preferences path, not the level-0
    // seeding guard (which AccountPpcSave.DoesNotSeedFromABrandNewCharacter... covers).
    GET_LEVEL(subject.character) = 10;
    PRF_FLAGS(subject.character) = PRF_BRIEF;
    mark_account_ppc_read(subject.character);

    EXPECT_TRUE(ppc_store_character_to_account_in(root.path(), account.account_name, subject.character))
        << "A character's first save must store the account's not-yet-present PPC.";

    account::AccountData reloaded;
    ASSERT_TRUE(account::read_account_file_uncached(root.path(), account.account_name, &reloaded, nullptr));
    EXPECT_TRUE(reloaded.preferences.present);
    EXPECT_EQ(reloaded.preferences.preference_flags, PRF_BRIEF);
}

// Mirrors AccountPpcLogin.DoesNotSeedFromABrandNewCharacterWhenTheAccountHasOtherLinkedCharacters:
// without this guard, a level-0 character that login refused to seed from writes its default
// scheme back at its very first autosave a minute later, defeating the login-time guard.
TEST(AccountPpcSave, DoesNotSeedFromABrandNewCharacterWhenTheAccountHasOtherLinkedCharacters)
{
    TemporaryDirectory root;
    account::AccountData account = make_minimal_account();
    account.characters = { "established", "brandnew" };
    ASSERT_TRUE(account::write_account_file(root.path(), account, nullptr));

    PpcTestCharacter subject;
    ASSERT_EQ(GET_LEVEL(subject.character), 0);
    PRF_FLAGS(subject.character) = PRF_BRIEF;
    subject.character->profs->colors[COLOR_SAY] = CYEL;
    mark_account_ppc_read(subject.character);

    EXPECT_FALSE(ppc_store_character_to_account_in(root.path(), account.account_name, subject.character))
        << "A brand-new character's untouched defaults must not seed an account that already "
           "has other linked characters.";

    account::AccountData reloaded;
    ASSERT_TRUE(account::read_account_file_uncached(root.path(), account.account_name, &reloaded, nullptr));
    EXPECT_FALSE(reloaded.preferences.present);
}

// The very first character linked to a brand-new account is the legitimate case, matching
// AccountPpcLogin.SeedsFromABrandNewCharacterWhenItIsTheOnlyLinkedCharacter.
TEST(AccountPpcSave, SeedsFromABrandNewCharacterWhenItIsTheOnlyLinkedCharacter)
{
    TemporaryDirectory root;
    account::AccountData account = make_minimal_account();
    account.characters = { "brandnew" };
    ASSERT_TRUE(account::write_account_file(root.path(), account, nullptr));

    PpcTestCharacter subject;
    ASSERT_EQ(GET_LEVEL(subject.character), 0);
    PRF_FLAGS(subject.character) = PRF_BRIEF | PRF_LATIN1;
    subject.character->profs->colors[COLOR_SAY] = CYEL;
    mark_account_ppc_read(subject.character);

    EXPECT_TRUE(ppc_store_character_to_account_in(root.path(), account.account_name, subject.character))
        << "The first character on a brand-new account must still be able to store its PPC.";

    account::AccountData reloaded;
    ASSERT_TRUE(account::read_account_file_uncached(root.path(), account.account_name, &reloaded, nullptr));
    EXPECT_TRUE(reloaded.preferences.present);
    EXPECT_EQ(reloaded.preferences.preference_flags, PRF_BRIEF | PRF_LATIN1);
    EXPECT_EQ(reloaded.preferences.colors[COLOR_SAY], CYEL);
}

// Regression test for the stale-RGB bug in sync_color_slot_foreground_from_ansi: switching a
// slot from truecolor back to ANSI16 used to leave the previous red/green/blue bytes behind,
// so the in-memory struct never matched its own serialized-and-reloaded form and ppc_equal
// would report a difference on every single save.
TEST(AccountPpcColorSlots, AnsiOverwriteAfterTruecolorRoundTripsCleanly)
{
    PpcTestCharacter subject;
    set_truecolor_foreground(subject.character, COLOR_SAY, 255, 0, 0);
    set_colornum(subject.character, COLOR_SAY, CRED);

    const account::AccountPreferences original = ppc_read_from_character(subject.character);
    ASSERT_EQ(original.color_settings[COLOR_SAY].foreground.mode, ColorValueMode::ANSI16);

    account::AccountData account = make_minimal_account();
    account.preferences = original;
    const std::string json = account::serialize_account_to_json(account);
    account::AccountData reloaded;
    std::string error_message;
    ASSERT_TRUE(account::deserialize_account_from_json(json, &reloaded, &error_message)) << error_message;

    EXPECT_TRUE(ppc_equal(original, reloaded.preferences))
        << "A slot switched back to ANSI16 must not carry stale RGB bytes that make it "
           "compare unequal to its own serialized-and-reloaded form.";
}

// Drives all 16 color slots through the `color` command setters and verifies that in-memory PPC
// stays equal under ppc_equal after JSON serialization and reload (preventing redundant saves).
TEST(AccountPpcColorSlots, EveryReachableSlotStateRoundTripsCleanly)
{
    PpcTestCharacter subject;
    set_colors_default(subject.character);

    for (int slot = 0; slot < MAX_COLOR_FIELDS; ++slot) {
        switch (slot % 5) {
        case 0:
            // truecolor foreground
            set_truecolor_foreground(subject.character, slot, 10 + slot * 7, 200 - slot * 3, 40 + slot);
            break;
        case 1:
            // ansi background over an ansi foreground
            set_ansi_background(subject.character, slot, slot % (CBWHT + 1));
            break;
        case 2:
            // a background that was truecolor and has been cleared again
            set_truecolor_background(subject.character, slot, 1 + slot, 2 + slot, 3 + slot);
            clear_color_background(subject.character, slot);
            break;
        case 3:
            // `fg default` on a slot that still has a background
            set_ansi_background(subject.character, slot, CBLU);
            clear_color_foreground(subject.character, slot);
            break;
        default:
            // the transition that produced the stale-RGB bug: ansi over truecolor
            set_truecolor_foreground(subject.character, slot, 255, 128, slot);
            set_colornum(subject.character, slot, slot % (CBWHT + 1));
            break;
        }
    }

    // A couple of slots carrying two of the shapes at once, so the combinations are covered too.
    set_truecolor_foreground(subject.character, COLOR_MOB, 12, 240, 96);
    set_ansi_background(subject.character, COLOR_MOB, CBRED);
    set_truecolor_background(subject.character, COLOR_MAGIC, 30, 30, 30);
    set_truecolor_foreground(subject.character, COLOR_MAGIC, 90, 10, 200);

    const account::AccountPreferences original = ppc_read_from_character(subject.character);
    ASSERT_TRUE(original.present);

    account::AccountData account = make_minimal_account();
    account.preferences = original;
    const std::string json = account::serialize_account_to_json(account);

    account::AccountData reloaded;
    std::string error_message;
    ASSERT_TRUE(account::deserialize_account_from_json(json, &reloaded, &error_message)) << error_message;

    EXPECT_TRUE(ppc_equal(original, reloaded.preferences))
        << "Every state the colour commands can reach must survive its own serialize/parse "
           "round trip, or ppc_equal reports a permanent difference and every save rewrites "
           "the account file.";

    // Report which slot is at fault rather than just "not equal", if it ever comes to that.
    for (int slot = 0; slot < MAX_COLOR_FIELDS; ++slot) {
        EXPECT_EQ(original.colors[slot], reloaded.preferences.colors[slot]) << "slot " << slot;
        EXPECT_EQ(std::memcmp(&original.color_settings[slot], &reloaded.preferences.color_settings[slot],
                      sizeof(original.color_settings[slot])),
            0)
            << "slot " << slot
            << " foreground mode " << static_cast<int>(original.color_settings[slot].foreground.mode)
            << " background mode " << static_cast<int>(original.color_settings[slot].background.mode);
    }
}

TEST(AccountPpcSave, WritesWhenAFlagChanged)
{
    TemporaryDirectory root;
    account::AccountData account = make_minimal_account();
    account.preferences.present = true;
    account.preferences.preference_flags = PRF_BRIEF;
    ASSERT_TRUE(account::write_account_file(root.path(), account, nullptr));

    PpcTestCharacter subject;
    PRF_FLAGS(subject.character) = PRF_BRIEF | PRF_COMPACT;
    mark_account_ppc_read(subject.character);

    EXPECT_TRUE(ppc_store_character_to_account_in(root.path(), account.account_name, subject.character));

    account::AccountData reloaded;
    ASSERT_TRUE(account::read_account_file_uncached(root.path(), account.account_name, &reloaded, nullptr));
    EXPECT_EQ(reloaded.preferences.preference_flags, PRF_BRIEF | PRF_COMPACT);
}

TEST(AccountPpcSave, WritesWhenAColourChanged)
{
    TemporaryDirectory root;
    account::AccountData account = make_minimal_account();
    account.preferences.present = true;
    account.preferences.preference_flags = PRF_BRIEF;
    ASSERT_TRUE(account::write_account_file(root.path(), account, nullptr));

    PpcTestCharacter subject;
    PRF_FLAGS(subject.character) = PRF_BRIEF;
    subject.character->profs->colors[COLOR_YELL] = CBMAG;
    subject.character->profs->color_settings[COLOR_YELL].foreground.mode = ColorValueMode::ANSI16;
    subject.character->profs->color_settings[COLOR_YELL].foreground.ansi = CBMAG;
    mark_account_ppc_read(subject.character);

    EXPECT_TRUE(ppc_store_character_to_account_in(root.path(), account.account_name, subject.character));

    account::AccountData reloaded;
    ASSERT_TRUE(account::read_account_file_uncached(root.path(), account.account_name, &reloaded, nullptr));
    EXPECT_EQ(reloaded.preferences.colors[COLOR_YELL], CBMAG);
}

TEST(AccountPpcSave, PreservesUnrelatedAccountFields)
{
    TemporaryDirectory root;
    account::AccountData account = make_minimal_account();
    account.roster_sort = "level";
    account.email_verified = true;
    account.characters.push_back("someone");
    account.preferences.present = true;
    account.preferences.preference_flags = PRF_BRIEF;
    ASSERT_TRUE(account::write_account_file(root.path(), account, nullptr));

    PpcTestCharacter subject;
    PRF_FLAGS(subject.character) = PRF_BRIEF | PRF_COMPACT;
    mark_account_ppc_read(subject.character);
    ASSERT_TRUE(ppc_store_character_to_account_in(root.path(), account.account_name, subject.character));

    account::AccountData reloaded;
    ASSERT_TRUE(account::read_account_file_uncached(root.path(), account.account_name, &reloaded, nullptr));
    EXPECT_EQ(reloaded.roster_sort, "level");
    EXPECT_TRUE(reloaded.email_verified);
    ASSERT_EQ(reloaded.characters.size(), 1u);
    EXPECT_EQ(reloaded.characters[0], "someone");
}

// Storing PPC before any account apply (ppc_account_loaded == false) must leave account.json
// untouched so a character loaded from its own player file cannot overwrite shared preferences.
// Pins the live bug where enter-game called save_char before applying the account PPC, so every
// login reverted the account to that character's saved values.
TEST(AccountPpcInvariant, StoringBeforeAnyApplyLeavesTheAccountUntouched)
{
    TemporaryDirectory root;
    account::AccountData account = make_minimal_account();
    account.characters = { "established", "justloggedin" };
    account.preferences.present = true;
    account.preferences.preference_flags = PRF_BRIEF | PRF_COMPACT;
    account.preferences.colors[COLOR_NARR] = CRED;
    ASSERT_TRUE(account::write_account_file(root.path(), account, nullptr));

    const std::string account_path = account::account_file_path(root.path(), account.normalized_email);
    std::string bytes_before;
    ASSERT_TRUE(account::read_text_file(account_path, &bytes_before, nullptr));

    // Freshly loaded level-10 character (past the level-0 seeding guard) with differing PPC.
    PpcTestCharacter subject;
    GET_LEVEL(subject.character) = 10;
    PRF_FLAGS(subject.character) = PRF_SPAM | PRF_NOTELL;
    subject.character->profs->colors[COLOR_NARR] = CYEL;
    ASSERT_FALSE(subject.character->ppc_account_loaded);

    EXPECT_FALSE(ppc_store_character_to_account_in(root.path(), account.account_name, subject.character))
        << "A character that has not read the account's PPC must never write it.";

    std::string bytes_after;
    ASSERT_TRUE(account::read_text_file(account_path, &bytes_after, nullptr));
    EXPECT_EQ(bytes_before, bytes_after)
        << "The account file must be byte-identical: a stale character overwriting it here is "
           "exactly how one character's login used to discard another character's settings.";

    account::AccountData reloaded;
    ASSERT_TRUE(account::read_account_file_uncached(root.path(), account.account_name, &reloaded, nullptr));
    EXPECT_EQ(reloaded.preferences.preference_flags, PRF_BRIEF | PRF_COMPACT);
    EXPECT_EQ(reloaded.preferences.colors[COLOR_NARR], CRED);
}

// The other half of the same guarantee: once the character has read the account, an actual
// change made during play still reaches the account. A guard that blocked everything would pass
// the test above and break the feature outright.
TEST(AccountPpcInvariant, ApplyThenChangeThenStoreUpdatesTheAccount)
{
    TemporaryDirectory root;
    account::AccountData account = make_minimal_account();
    account.characters = { "established", "justloggedin" };
    account.preferences.present = true;
    account.preferences.preference_flags = PRF_BRIEF;
    account.preferences.colors[COLOR_NARR] = CRED;
    ASSERT_TRUE(account::write_account_file(root.path(), account, nullptr));

    PpcTestCharacter subject;
    GET_LEVEL(subject.character) = 10;
    PRF_FLAGS(subject.character) = PRF_SPAM | PRF_NOTELL;
    subject.character->profs->colors[COLOR_NARR] = CYEL;

    ppc_apply_account_to_character_in(root.path(), account.account_name.c_str(), subject.character);
    EXPECT_TRUE(subject.character->ppc_account_loaded)
        << "A successful apply is what opens the guard.";
    ASSERT_TRUE(PRF_FLAGGED(subject.character, PRF_BRIEF));
    ASSERT_EQ(subject.character->profs->colors[COLOR_NARR], CRED);

    // The player now changes something in game, as do_gen_tog/do_color would. set_colornum is
    // what do_color uses: it updates the colour slot's setting as well as the legacy colors[]
    // byte, and it is the setting that the account file is encoded from.
    SET_BIT(PRF_FLAGS(subject.character), PRF_COMPACT);
    set_colornum(subject.character, COLOR_NARR, CBLU);

    EXPECT_TRUE(ppc_store_character_to_account_in(root.path(), account.account_name, subject.character))
        << "A real change made after the apply must still reach the account.";

    account::AccountData reloaded;
    ASSERT_TRUE(account::read_account_file_uncached(root.path(), account.account_name, &reloaded, nullptr));
    EXPECT_EQ(reloaded.preferences.preference_flags, PRF_BRIEF | PRF_COMPACT);
    EXPECT_EQ(reloaded.preferences.colors[COLOR_NARR], CBLU);
    EXPECT_TRUE(PRF_FLAGGED(subject.character, PRF_NOTELL))
        << "Non-PPC bits stay the character's own throughout.";
}

// The live sequence, in the wrong order on purpose: this is what interpre.cpp's enter-game
// branch did (save_char, then apply). The ordering there is fixed, but the point of the guard is
// that even this order is harmless -- the account keeps the sibling's settings and the character
// still ends up wearing them.
TEST(AccountPpcInvariant, SavingBeforeApplyingCannotDiscardASiblingsSettings)
{
    TemporaryDirectory root;
    account::AccountData account = make_minimal_account();
    account.characters = { "debugbot", "bashtest" };
    ASSERT_TRUE(account::write_account_file(root.path(), account, nullptr));

    // Character A plays and stores brief + compact + red narrate on the account.
    PpcTestCharacter first;
    GET_LEVEL(first.character) = 10;
    ppc_apply_account_to_character_in(root.path(), account.account_name.c_str(), first.character);
    PRF_FLAGS(first.character) = PRF_BRIEF | PRF_COMPACT;
    first.character->profs->colors[COLOR_NARR] = CRED;
    ASSERT_TRUE(ppc_store_character_to_account_in(root.path(), account.account_name, first.character));

    // Character B now logs in with its own older settings still in the struct, and its login
    // path saves before it applies.
    PpcTestCharacter second;
    GET_LEVEL(second.character) = 10;
    PRF_FLAGS(second.character) = PRF_SPAM;
    second.character->profs->colors[COLOR_NARR] = CYEL;

    EXPECT_FALSE(ppc_store_character_to_account_in(root.path(), account.account_name, second.character))
        << "The save that runs before the apply must be refused, not merely harmless.";
    ppc_apply_account_to_character_in(root.path(), account.account_name.c_str(), second.character);

    EXPECT_TRUE(PRF_FLAGGED(second.character, PRF_BRIEF));
    EXPECT_TRUE(PRF_FLAGGED(second.character, PRF_COMPACT));
    EXPECT_FALSE(PRF_FLAGGED(second.character, PRF_SPAM));
    EXPECT_EQ(second.character->profs->colors[COLOR_NARR], CRED)
        << "Settings must follow the player onto the character that just logged in.";

    account::AccountData reloaded;
    ASSERT_TRUE(account::read_account_file_uncached(root.path(), account.account_name, &reloaded, nullptr));
    EXPECT_EQ(reloaded.preferences.preference_flags, PRF_BRIEF | PRF_COMPACT)
        << "The account must still hold the sibling's settings, not the logging-in "
           "character's stale copy.";
    EXPECT_EQ(reloaded.preferences.colors[COLOR_NARR], CRED);
}

// Seeding is the migration path, and it leaves the account holding exactly this character's
// PPC -- the same reconciled state a successful apply leaves -- so it opens the guard too.
// Without this, the first character on a brand-new account could never save a later change.
TEST(AccountPpcInvariant, SeedingAnEmptyAccountAlsoCountsAsHavingRead)
{
    TemporaryDirectory root;
    account::AccountData account = make_minimal_account();
    account.characters = { "onlyone" };
    ASSERT_TRUE(account::write_account_file(root.path(), account, nullptr));

    PpcTestCharacter subject;
    PRF_FLAGS(subject.character) = PRF_BRIEF | PRF_LATIN1;

    ppc_apply_account_to_character_in(root.path(), account.account_name.c_str(), subject.character);
    EXPECT_TRUE(subject.character->ppc_account_loaded);

    SET_BIT(PRF_FLAGS(subject.character), PRF_COMPACT);
    EXPECT_TRUE(ppc_store_character_to_account_in(root.path(), account.account_name, subject.character));

    account::AccountData reloaded;
    ASSERT_TRUE(account::read_account_file_uncached(root.path(), account.account_name, &reloaded, nullptr));
    EXPECT_EQ(reloaded.preferences.preference_flags, PRF_BRIEF | PRF_LATIN1 | PRF_COMPACT);
}

// An apply that could not read the account learned nothing, so it must not open the guard:
// otherwise a transient read failure at login would licence the next save to overwrite the
// account with whatever the character happened to be carrying.
TEST(AccountPpcInvariant, AFailedApplyDoesNotOpenTheGuard)
{
    TemporaryDirectory root;
    PpcTestCharacter subject;
    GET_LEVEL(subject.character) = 10;
    PRF_FLAGS(subject.character) = PRF_BRIEF;

    ppc_apply_account_to_character_in(root.path(), "nosuchaccount", subject.character);
    EXPECT_FALSE(subject.character->ppc_account_loaded);

    ppc_apply_account_to_character_in(root.path(), "", subject.character);
    ppc_apply_account_to_character_in(root.path(), nullptr, subject.character);
    EXPECT_FALSE(subject.character->ppc_account_loaded);
}

// The level-0 refusal in ppc_apply_account_to_character_in deliberately leaves the account
// alone, so the character has not reconciled with it and must not be able to write it later
// either -- the store path's own level-0 guard stops caring the moment the character levels.
TEST(AccountPpcInvariant, RefusingToSeedFromABrandNewCharacterDoesNotOpenTheGuard)
{
    TemporaryDirectory root;
    account::AccountData account = make_minimal_account();
    account.characters = { "established", "brandnew" };
    ASSERT_TRUE(account::write_account_file(root.path(), account, nullptr));

    PpcTestCharacter subject;
    ASSERT_EQ(GET_LEVEL(subject.character), 0);
    PRF_FLAGS(subject.character) = PRF_BRIEF;

    ppc_apply_account_to_character_in(root.path(), account.account_name.c_str(), subject.character);
    EXPECT_FALSE(subject.character->ppc_account_loaded);

    GET_LEVEL(subject.character) = 1;
    EXPECT_FALSE(ppc_store_character_to_account_in(root.path(), account.account_name, subject.character));

    account::AccountData reloaded;
    ASSERT_TRUE(account::read_account_file_uncached(root.path(), account.account_name, &reloaded, nullptr));
    EXPECT_FALSE(reloaded.preferences.present);
}

TEST(AccountPpcPropagate, CopiesPpcBitsAndColoursBetweenCharacters)
{
    PpcTestCharacter source;
    PpcTestCharacter destination;
    // Only a character that has read its account may be a copy source (THE INVARIANT); this
    // test is about what gets copied, not about that guard.
    mark_account_ppc_read(source.character);
    PRF_FLAGS(source.character) = PRF_BRIEF | PRF_COMPACT | PRF_NOTELL;
    source.character->profs->colors[COLOR_HIT] = CBRED;
    PRF_FLAGS(destination.character) = PRF_SPAM | PRF_SING;

    ppc_copy_between_characters(source.character, destination.character);

    EXPECT_TRUE(PRF_FLAGGED(destination.character, PRF_BRIEF));
    EXPECT_TRUE(PRF_FLAGGED(destination.character, PRF_COMPACT));
    EXPECT_FALSE(PRF_FLAGGED(destination.character, PRF_SPAM))
        << "A PPC bit clear on the source must be cleared on the destination.";
    EXPECT_TRUE(PRF_FLAGGED(destination.character, PRF_SING))
        << "Non-PPC bits belong to the character and must survive.";
    EXPECT_FALSE(PRF_FLAGGED(destination.character, PRF_NOTELL))
        << "A non-PPC bit must not be carried across from the source.";
    EXPECT_EQ(destination.character->profs->colors[COLOR_HIT], CBRED);
}

TEST(AccountPpcPropagate, IsSafeForNullAndSelf)
{
    PpcTestCharacter subject;
    PRF_FLAGS(subject.character) = PRF_BRIEF;
    ppc_copy_between_characters(nullptr, subject.character);
    ppc_copy_between_characters(subject.character, nullptr);
    ppc_copy_between_characters(subject.character, subject.character);
    EXPECT_TRUE(PRF_FLAGGED(subject.character, PRF_BRIEF));
}

TEST(AccountPpcPropagate, ReachesPlyngAndLinklsSiblingsButNotAnotherAccount)
{
    // descriptor_list is a real global (comm.cpp); hang a small fake chain off it for the
    // duration of this test and restore whatever was there before we leave.
    struct descriptor_data* const original_descriptor_list = descriptor_list;

    PpcTestCharacter source;
    PpcTestCharacter online_sibling;
    PpcTestCharacter linkless_sibling;
    PpcTestCharacter other_account_character;

    descriptor_data source_desc {};
    descriptor_data online_desc {};
    descriptor_data linkless_desc {};
    descriptor_data other_desc {};

    std::strcpy(source_desc.account_name, "PropagateTester");
    std::strcpy(online_desc.account_name, "PropagateTester");
    std::strcpy(linkless_desc.account_name, "PropagateTester");
    std::strcpy(other_desc.account_name, "SomeoneElse");

    source_desc.character = source.character;
    online_desc.character = online_sibling.character;
    linkless_desc.character = linkless_sibling.character;
    other_desc.character = other_account_character.character;

    source.character->desc = &source_desc;
    online_sibling.character->desc = &online_desc;
    linkless_sibling.character->desc = &linkless_desc;
    other_account_character.character->desc = &other_desc;

    source_desc.connected = CON_PLYNG;
    online_desc.connected = CON_PLYNG;
    linkless_desc.connected = CON_LINKLS;
    other_desc.connected = CON_PLYNG;

    source_desc.next = &online_desc;
    online_desc.next = &linkless_desc;
    linkless_desc.next = &other_desc;
    other_desc.next = nullptr;

    descriptor_list = &source_desc;

    mark_account_ppc_read(source.character);
    PRF_FLAGS(source.character) = PRF_BRIEF;
    PRF_FLAGS(online_sibling.character) = PRF_SPAM;
    PRF_FLAGS(linkless_sibling.character) = PRF_SPAM;
    PRF_FLAGS(other_account_character.character) = PRF_SPAM;

    ppc_propagate_from(source.character);

    descriptor_list = original_descriptor_list;

    EXPECT_TRUE(PRF_FLAGGED(online_sibling.character, PRF_BRIEF))
        << "A CON_PLYNG sibling on the same account must receive the change.";
    EXPECT_FALSE(PRF_FLAGGED(online_sibling.character, PRF_SPAM));

    EXPECT_TRUE(PRF_FLAGGED(linkless_sibling.character, PRF_BRIEF))
        << "A CON_LINKLS sibling must receive the change too -- it stays resident with desc "
           "attached and can otherwise be swept into the shutdown/reboot save loop with a "
           "stale copy that clobbers this change.";
    EXPECT_FALSE(PRF_FLAGGED(linkless_sibling.character, PRF_SPAM));

    EXPECT_FALSE(PRF_FLAGGED(other_account_character.character, PRF_BRIEF))
        << "A descriptor on a different account must not receive the change.";
    EXPECT_TRUE(PRF_FLAGGED(other_account_character.character, PRF_SPAM));
}

// A small fake descriptor chain, since descriptor_list is a real global (comm.cpp) and these
// tests need to hang characters off it. Restores whatever was there on the way out.
class ScopedDescriptorList {
public:
    explicit ScopedDescriptorList(descriptor_data* head)
        : m_original(descriptor_list)
    {
        descriptor_list = head;
    }
    ~ScopedDescriptorList() { descriptor_list = m_original; }

private:
    descriptor_data* m_original;
};

void attach_descriptor(descriptor_data* descriptor, PpcTestCharacter* holder,
    const char* account_name, int connected_state)
{
    std::strcpy(descriptor->account_name, account_name);
    descriptor->character = holder->character;
    descriptor->connected = connected_state;
    holder->character->desc = descriptor;
}

// When a CON_PLYNG sibling holds newer in-memory PPC changes that have not been autosaved yet,
// applying PPC to a newly logging-in character prefers the playing sibling over account.json.
TEST(AccountPpcLiveSibling, PrefersAPlayingSiblingOverTheAccountFilesCopy)
{
    PpcTestCharacter subject;
    PpcTestCharacter playing_sibling;
    PpcTestCharacter linkless_sibling;
    PpcTestCharacter other_account;

    descriptor_data subject_desc {};
    descriptor_data other_desc {};
    descriptor_data linkless_desc {};
    descriptor_data playing_desc {};

    attach_descriptor(&subject_desc, &subject, "PpcTester", CON_PLYNG);
    attach_descriptor(&other_desc, &other_account, "SomeoneElse", CON_PLYNG);
    attach_descriptor(&linkless_desc, &linkless_sibling, "PpcTester", CON_LINKLS);
    attach_descriptor(&playing_desc, &playing_sibling, "PpcTester", CON_PLYNG);

    // The playing sibling deliberately sits last, behind two descriptors that must be passed
    // over -- a different account, and a link-dead body of this one.
    subject_desc.next = &other_desc;
    other_desc.next = &linkless_desc;
    linkless_desc.next = &playing_desc;
    playing_desc.next = nullptr;
    ScopedDescriptorList scoped(&subject_desc);

    // What the stale account file just gave the character logging in.
    PRF_FLAGS(subject.character) = PRF_COMPACT;
    subject.character->profs->colors[COLOR_SAY] = CRED;

    mark_account_ppc_read(playing_sibling.character);
    mark_account_ppc_read(linkless_sibling.character);
    mark_account_ppc_read(other_account.character);
    PRF_FLAGS(playing_sibling.character) = PRF_BRIEF;
    set_colornum(playing_sibling.character, COLOR_SAY, CBMAG);

    PRF_FLAGS(other_account.character) = PRF_SPAM;
    PRF_FLAGS(linkless_sibling.character) = PRF_ECHO;

    EXPECT_EQ(ppc_find_playing_sibling(subject.character), playing_sibling.character);

    ppc_prefer_playing_sibling(subject.character);

    EXPECT_TRUE(PRF_FLAGGED(subject.character, PRF_BRIEF))
        << "The playing sibling's in-memory PPC is at least as fresh as the account file.";
    EXPECT_FALSE(PRF_FLAGGED(subject.character, PRF_COMPACT))
        << "The stale value read from the account file must be replaced, not merged.";
    EXPECT_FALSE(PRF_FLAGGED(subject.character, PRF_ECHO));
    EXPECT_FALSE(PRF_FLAGGED(subject.character, PRF_SPAM));
    EXPECT_EQ(subject.character->profs->colors[COLOR_SAY], CBMAG);

    // The sibling is a source here, never a destination: propagation is the other direction.
    EXPECT_TRUE(PRF_FLAGGED(playing_sibling.character, PRF_BRIEF));
    EXPECT_TRUE(PRF_FLAGGED(other_account.character, PRF_SPAM));
    EXPECT_TRUE(PRF_FLAGGED(linkless_sibling.character, PRF_ECHO));
}

// Deliberately narrower than ppc_propagate_from, which does push to CON_LINKLS bodies. A
// link-dead body is not a fresher source than the account: close_socket saves it before moving
// it to CON_LINKLS, so it starts out equal to the file and can only fall behind it afterwards.
TEST(AccountPpcLiveSibling, DoesNotPreferALinklessSiblingOverTheAccountFile)
{
    PpcTestCharacter subject;
    PpcTestCharacter linkless_sibling;

    descriptor_data subject_desc {};
    descriptor_data linkless_desc {};

    attach_descriptor(&subject_desc, &subject, "PpcTester", CON_PLYNG);
    attach_descriptor(&linkless_desc, &linkless_sibling, "PpcTester", CON_LINKLS);
    subject_desc.next = &linkless_desc;
    linkless_desc.next = nullptr;
    ScopedDescriptorList scoped(&subject_desc);

    // Reconciled, so the only reason to pass it over is that it is link-dead.
    mark_account_ppc_read(linkless_sibling.character);
    PRF_FLAGS(subject.character) = PRF_COMPACT;
    PRF_FLAGS(linkless_sibling.character) = PRF_BRIEF;

    EXPECT_EQ(ppc_find_playing_sibling(subject.character), nullptr);
    ppc_prefer_playing_sibling(subject.character);

    EXPECT_TRUE(PRF_FLAGGED(subject.character, PRF_COMPACT))
        << "With no playing sibling, the account file's copy stands.";
    EXPECT_FALSE(PRF_FLAGGED(subject.character, PRF_BRIEF));
}

TEST(AccountPpcLiveSibling, IgnoresItselfNpcsMenuStatesAndOtherAccounts)
{
    PpcTestCharacter subject;
    PpcTestCharacter npc_sibling;
    PpcTestCharacter menu_sibling;

    descriptor_data subject_desc {};
    descriptor_data npc_desc {};
    descriptor_data menu_desc {};
    descriptor_data empty_desc {};
    descriptor_data detached_desc {};

    attach_descriptor(&subject_desc, &subject, "PpcTester", CON_PLYNG);
    attach_descriptor(&npc_desc, &npc_sibling, "PpcTester", CON_PLYNG);
    attach_descriptor(&menu_desc, &menu_sibling, "PpcTester", CON_SLCT);
    SET_BIT(MOB_FLAGS(npc_sibling.character), MOB_ISNPC);

    // A descriptor with no character at all, and one whose character points elsewhere (the
    // half-detached shape the usurp path leaves behind mid-swap).
    std::strcpy(empty_desc.account_name, "PpcTester");
    empty_desc.connected = CON_PLYNG;
    std::strcpy(detached_desc.account_name, "PpcTester");
    detached_desc.connected = CON_PLYNG;
    detached_desc.character = menu_sibling.character;

    subject_desc.next = &npc_desc;
    npc_desc.next = &menu_desc;
    menu_desc.next = &empty_desc;
    empty_desc.next = &detached_desc;
    detached_desc.next = nullptr;
    ScopedDescriptorList scoped(&subject_desc);

    // Both reconciled, so this test keeps asserting what it was written to assert: that being
    // an NPC and being at a menu state are each on their own enough to be skipped.
    mark_account_ppc_read(npc_sibling.character);
    mark_account_ppc_read(menu_sibling.character);
    PRF_FLAGS(subject.character) = PRF_COMPACT;
    PRF_FLAGS(npc_sibling.character) = PRF_BRIEF;
    PRF_FLAGS(menu_sibling.character) = PRF_BRIEF;

    EXPECT_EQ(ppc_find_playing_sibling(subject.character), nullptr);
    ppc_prefer_playing_sibling(subject.character);
    EXPECT_TRUE(PRF_FLAGGED(subject.character, PRF_COMPACT));
    EXPECT_FALSE(PRF_FLAGGED(subject.character, PRF_BRIEF));
}

TEST(AccountPpcLiveSibling, IsSafeWithoutADescriptorOrAnAccountName)
{
    PpcTestCharacter subject;
    PRF_FLAGS(subject.character) = PRF_COMPACT;

    EXPECT_EQ(ppc_find_playing_sibling(nullptr), nullptr);
    EXPECT_EQ(ppc_find_playing_sibling(subject.character), nullptr);
    ppc_prefer_playing_sibling(nullptr);
    ppc_prefer_playing_sibling(subject.character);

    descriptor_data nameless_desc {};
    attach_descriptor(&nameless_desc, &subject, "", CON_PLYNG);
    nameless_desc.next = nullptr;
    ScopedDescriptorList scoped(&nameless_desc);
    EXPECT_EQ(ppc_find_playing_sibling(subject.character), nullptr);

    EXPECT_TRUE(PRF_FLAGGED(subject.character, PRF_COMPACT));
}

// An unreconciled level-0 alt (refused seeding, ppc_account_loaded == false) must not overwrite
// a reconciled character's seeded PPC via sibling lookup or live propagation.
TEST(AccountPpcInvariant, AnUnreconciledSiblingCannotLaunderItsBlanksOntoAReconciledCharacter)
{
    TemporaryDirectory root;
    account::AccountData account = make_minimal_account();
    account.characters = { "established", "brandnew" };
    ASSERT_TRUE(account::write_account_file(root.path(), account, nullptr));

    PpcTestCharacter established;
    PpcTestCharacter fresh_alt;

    descriptor_data established_desc {};
    descriptor_data alt_desc {};
    attach_descriptor(&established_desc, &established, "PpcTester", CON_PLYNG);
    attach_descriptor(&alt_desc, &fresh_alt, "PpcTester", CON_PLYNG);
    established_desc.next = &alt_desc;
    alt_desc.next = nullptr;
    ScopedDescriptorList scoped(&established_desc);

    // The alt logged in first and was refused the seed: blank PPC, guard still shut.
    ASSERT_EQ(GET_LEVEL(fresh_alt.character), 0);
    ppc_apply_account_to_character_in(root.path(), account.account_name.c_str(), fresh_alt.character);
    ASSERT_FALSE(fresh_alt.character->ppc_account_loaded);
    ASSERT_EQ(PRF_FLAGS(fresh_alt.character) & PPC_PRF_MASK, 0);

    // Now the tuned main comes in and seeds the account from itself.
    GET_LEVEL(established.character) = 30;
    PRF_FLAGS(established.character) = PRF_BRIEF | PRF_COLOR;
    set_colornum(established.character, COLOR_SAY, CBMAG);

    ppc_apply_account_to_character_in(root.path(), account.account_name.c_str(), established.character);
    // Called directly as well: the guard must hold for any caller that reaches for the sibling
    // on its own, not only via apply.
    ppc_prefer_playing_sibling(established.character);

    ASSERT_TRUE(established.character->ppc_account_loaded);
    EXPECT_EQ(ppc_find_playing_sibling(established.character), nullptr)
        << "An unreconciled character is not a valid source, so it is not a preferable sibling.";
    EXPECT_TRUE(PRF_FLAGGED(established.character, PRF_BRIEF))
        << "The alt never read the account; it must not overwrite a character that did.";
    EXPECT_TRUE(PRF_FLAGGED(established.character, PRF_COLOR));
    EXPECT_EQ(established.character->profs->colors[COLOR_SAY], CBMAG);

    // ...and the next autosave must not carry the blanks into the account either.
    ppc_store_character_to_account_in(root.path(), account.account_name, established.character);

    account::AccountData reloaded;
    ASSERT_TRUE(account::read_account_file_uncached(root.path(), account.account_name, &reloaded, nullptr));
    ASSERT_TRUE(reloaded.preferences.present);
    EXPECT_NE(reloaded.preferences.preference_flags & PRF_BRIEF, 0)
        << "The account must still hold the scheme it was seeded with.";
    EXPECT_EQ(reloaded.preferences.colors[COLOR_SAY], CBMAG);

    // The same guard in the other direction: the alt typing `colour` propagates nothing.
    PRF_FLAGS(fresh_alt.character) = PRF_COMPACT;
    ppc_propagate_from(fresh_alt.character);
    EXPECT_TRUE(PRF_FLAGGED(established.character, PRF_BRIEF))
        << "An unreconciled character must not propagate either.";
    EXPECT_FALSE(PRF_FLAGGED(established.character, PRF_COMPACT));
}

// When account.json cannot be read, ppc_apply_account_to_character must leave the character's
// own settings intact and not adopt a playing sibling's PPC.
TEST(AccountPpcLogin, AFailedApplyDoesNotAdoptAPlayingSibling)
{
    TemporaryDirectory root;
    ScopedWorkingDirectory working_directory(root.path());

    PpcTestCharacter subject;
    PpcTestCharacter sibling;

    descriptor_data subject_desc {};
    descriptor_data sibling_desc {};
    attach_descriptor(&subject_desc, &subject, "PpcTester", CON_PLYNG);
    attach_descriptor(&sibling_desc, &sibling, "PpcTester", CON_PLYNG);
    subject_desc.next = &sibling_desc;
    sibling_desc.next = nullptr;
    ScopedDescriptorList scoped(&subject_desc);

    // A perfectly good sibling -- the point is that the apply failed, not that the sibling is
    // unusable.
    mark_account_ppc_read(sibling.character);
    PRF_FLAGS(sibling.character) = PRF_BRIEF;
    set_colornum(sibling.character, COLOR_SAY, CBMAG);

    GET_LEVEL(subject.character) = 30;
    PRF_FLAGS(subject.character) = PRF_COMPACT;
    set_colornum(subject.character, COLOR_SAY, CRED);

    ppc_apply_account_to_character("nosuchaccount", subject.character);

    EXPECT_FALSE(subject.character->ppc_account_loaded)
        << "A failed read must leave the write guard shut.";
    EXPECT_TRUE(PRF_FLAGGED(subject.character, PRF_COMPACT))
        << "An unreadable account must never blank a character's settings, sibling or no sibling.";
    EXPECT_FALSE(PRF_FLAGGED(subject.character, PRF_BRIEF));
    EXPECT_EQ(subject.character->profs->colors[COLOR_SAY], CRED);
}

// An immortal switched into a mob shares the mob prototype's zeroed char_prof_data while keeping
// their account descriptor. Marked reconciled here so the NPC guard itself is exercised.
TEST(AccountPpcPropagate, ASwitchedImmortalsMobIsNeverAPropagationSource)
{
    PpcTestCharacter switched_mob;
    PpcTestCharacter own_character;

    SET_BIT(MOB_FLAGS(switched_mob.character), MOB_ISNPC);
    mark_account_ppc_read(switched_mob.character);
    mark_account_ppc_read(own_character.character);

    descriptor_data mob_desc {};
    descriptor_data own_desc {};
    attach_descriptor(&mob_desc, &switched_mob, "PpcTester", CON_PLYNG);
    attach_descriptor(&own_desc, &own_character, "PpcTester", CON_PLYNG);
    mob_desc.next = &own_desc;
    own_desc.next = nullptr;
    ScopedDescriptorList scoped(&mob_desc);

    PRF_FLAGS(switched_mob.character) = 0; // what a mob prototype's profs actually hold
    PRF_FLAGS(own_character.character) = PRF_BRIEF | PRF_COLOR;
    set_colornum(own_character.character, COLOR_SAY, CBMAG);

    ppc_propagate_from(switched_mob.character);

    EXPECT_TRUE(PRF_FLAGGED(own_character.character, PRF_BRIEF))
        << "A mob prototype's zeroed preferences must not reach a player's character.";
    EXPECT_TRUE(PRF_FLAGGED(own_character.character, PRF_COLOR));
    EXPECT_EQ(own_character.character->profs->colors[COLOR_SAY], CBMAG);

    EXPECT_EQ(ppc_find_playing_sibling(switched_mob.character), nullptr)
        << "Nor may a mob adopt a player's settings and scribble them on the prototype.";
    ppc_prefer_playing_sibling(switched_mob.character);
    EXPECT_EQ(PRF_FLAGS(switched_mob.character) & PPC_PRF_MASK, 0);
}

// A sibling switched into 'always' mode by propagation gets a full MSDP snapshot on its next
// update, as the character that typed 'set msdp always' does, so its client is sent the login-time
// constants that are sent once and never again.
TEST(AccountPpcPropagate, ASiblingSwitchedIntoAlwaysModeGetsAFullSnapshot)
{
    PpcTestCharacter source;
    PpcTestCharacter sibling;
    PpcTestCharacter already_on_sibling;

    descriptor_data source_desc {};
    descriptor_data sibling_desc {};
    descriptor_data already_on_desc {};
    TestDescriptorRelease sibling_release(&sibling_desc);
    TestDescriptorRelease already_on_release(&already_on_desc);
    attach_descriptor(&source_desc, &source, "PpcTester", CON_PLYNG);
    attach_descriptor(&sibling_desc, &sibling, "PpcTester", CON_PLYNG);
    attach_descriptor(&already_on_desc, &already_on_sibling, "PpcTester", CON_PLYNG);
    source_desc.next = &sibling_desc;
    sibling_desc.next = &already_on_desc;
    already_on_desc.next = nullptr;
    ScopedDescriptorList scoped(&source_desc);

    // Each sibling's client, which agreed to MSDP.
    socket_test_support::ScriptedSocket sibling_socket;
    socket_test_support::ScriptedSocket already_on_socket;
    sibling_desc.descriptor = sibling_socket.handle();
    already_on_desc.descriptor = already_on_socket.handle();
    sibling_desc.pProtocol = ProtocolCreate();
    already_on_desc.pProtocol = ProtocolCreate();
    ASSERT_NE(sibling_desc.pProtocol, nullptr);
    ASSERT_NE(already_on_desc.pProtocol, nullptr);
    sibling_desc.pProtocol->msdp_enabled = true;
    already_on_desc.pProtocol->msdp_enabled = true;

    mark_account_ppc_read(source.character);
    PRF_FLAGS(source.character) = PRF_MSDP;
    PRF_FLAGS(sibling.character) = PRF_MSDP | PRF_MSDP_STANDARD;
    PRF_FLAGS(already_on_sibling.character) = PRF_MSDP;

    // Each sibling is served in its mode, and everything is sent.
    MSDPUpdate(&sibling_desc);
    MSDPUpdate(&already_on_desc);
    for (int index = eMSDP_NONE + 1; index < eMSDP_MAX; ++index) {
        sibling_desc.pProtocol->variables.mark_clean(static_cast<variable_t>(index));
        already_on_desc.pProtocol->variables.mark_clean(static_cast<variable_t>(index));
    }
    const std::size_t sibling_sent_before = sibling_socket.written().size();
    const std::size_t already_on_sent_before = already_on_socket.written().size();

    ppc_propagate_from(source.character);
    MSDPUpdate(&sibling_desc);
    MSDPUpdate(&already_on_desc);

    ASSERT_EQ(msdp_mode_of(*sibling.character), msdp_mode::always);
    const std::string sibling_sent = sibling_socket.written().substr(sibling_sent_before);
    EXPECT_NE(sibling_sent.find("CHARACTER_NAME"), std::string::npos)
        << "A sibling switched from standard into always mode must be sent every variable.";
    EXPECT_EQ(already_on_socket.written().size(), already_on_sent_before)
        << "A sibling already in always mode has not switched and needs no snapshot.";
}

TEST(AccountPpcQuery, ReportsWhetherAnAccountHasPreferences)
{
    TemporaryDirectory root;
    account::AccountData account = make_minimal_account();
    ASSERT_TRUE(account::write_account_file(root.path(), account, nullptr));
    EXPECT_FALSE(ppc_account_has_preferences_in(root.path(), account.account_name.c_str()));

    account.preferences.present = true;
    account.preferences.preference_flags = PRF_BRIEF;
    ASSERT_TRUE(account::write_account_file(root.path(), account, nullptr));
    EXPECT_TRUE(ppc_account_has_preferences_in(root.path(), account.account_name.c_str()));

    EXPECT_FALSE(ppc_account_has_preferences_in(root.path(), "nosuchaccount"));
    EXPECT_FALSE(ppc_account_has_preferences_in(root.path(), ""));
    EXPECT_FALSE(ppc_account_has_preferences_in(root.path(), nullptr));
}

} // namespace
