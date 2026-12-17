// Rules for account identity, credentials, mailed codes, linked characters, administrator changes
// and the character roster.

#include "../account_index.h"
#include "../account_management.h"
#include "../roster_cache.h"
#include "rots/persistence_codec/identity.h"
#include "server_mail_command.h"
#include "temporary_working_directory.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace {

namespace codec = rots::persistence_codec;

// The storage root: the fixture's temporary working directory.
const std::string ROOT = ".";
const std::string ACCOUNT_NAME = "alpha-admin";
const std::string EMAIL = "player@example.com";
const std::string PASSWORD = "ValidPass1";
const std::string NEW_PASSWORD = "Different2";
// Put in an error output before a call, to see whether the call replaces it.
const std::string STALE_ERROR = "left over";
constexpr long CREATED_AT = 1700001000;
constexpr long SENT_AT = 1700002000;
// The last second at which a code sent at SENT_AT is still accepted.
constexpr long EXPIRES_AT = SENT_AT + 900;

const std::string SELECTION_REFUSAL
    = "Select a linked character by number or name, or enter 0 to return to the account menu.";

std::string directory_error_text()
{
    return std::make_error_code(std::errc::is_a_directory).message();
}

std::string missing_error_text()
{
    return std::make_error_code(std::errc::no_such_file_or_directory).message();
}

bool path_exists(const std::string& path)
{
    std::error_code error;
    return std::filesystem::exists(path, error);
}

void write_file(const std::string& path, const std::string& contents)
{
    std::ofstream output(path, std::ios::binary);
    output << contents;
    output.close();
    EXPECT_TRUE(output.good()) << "Could not write " << path;
}

std::string read_file(const std::string& path)
{
    std::ifstream input(path, std::ios::binary);
    return { std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>() };
}

void make_directory(const std::string& path)
{
    std::error_code error;
    std::filesystem::create_directories(path, error);
    EXPECT_FALSE(error) << "Could not create " << path << ": " << error.message();
}

// Returns a six-digit code that differs from code in its last digit.
std::string wrong_code_for(std::string code)
{
    if (code.back() == '0') {
        code.back() = '1';
    } else {
        code.back() = '0';
    }
    return code;
}

// Returns every field of the record as text, so that two records can be compared whole.
std::string record_text(const account::AccountData& record)
{
    return account::serialize_account_to_json(record);
}

// Returns a record whose fields a refused call must leave alone.
account::AccountData make_untouched_record()
{
    account::AccountData record;
    record.account_name = "untouched";
    record.updated_at = 7;
    return record;
}

// One text and what a rule says of it.
struct TextRuleCase {
    // The text given to the rule.
    std::string input;
    // The message the rule gives, or "" when it accepts the text.
    std::string error;
};

// A server check that returns whether a text is accepted and gives the reason when it is not.
using TextRule = bool (*)(const std::string&, std::string*);

// Expects the rule to give each case's message, with and without an error output.
void expect_rule(TextRule rule, const std::vector<TextRuleCase>& cases)
{
    for (const TextRuleCase& rule_case : cases) {
        SCOPED_TRACE("input: \"" + rule_case.input + "\"");
        std::string error = STALE_ERROR;
        EXPECT_EQ(rule(rule_case.input, &error), rule_case.error.empty());
        EXPECT_EQ(error, rule_case.error);
        EXPECT_EQ(rule(rule_case.input, nullptr), rule_case.error.empty());
    }
}

// Gives each test an empty storage root and an empty, disabled account index.
class AccountRules : public testing::Test {
protected:
    void SetUp() override
    {
        account_index::clear();
        account_index::set_enabled(false);
    }

    void TearDown() override
    {
        account_index::set_enabled(false);
        account_index::clear();
    }

    static account::AccountData create(const std::string& name = ACCOUNT_NAME,
        const std::string& email = EMAIL)
    {
        account::AccountData record;
        std::string error;
        EXPECT_TRUE(account::create_account(
            ROOT, name, email, PASSWORD, CREATED_AT, &record, &error))
            << error;
        return record;
    }

    static account::AccountData create_with_characters(const std::vector<std::string>& characters)
    {
        account::AccountData record = create();
        for (const std::string& character : characters) {
            EXPECT_TRUE(account::add_character_to_account(&record, character));
        }
        store(record);
        return stored();
    }

    static void store(const account::AccountData& record)
    {
        std::string error;
        EXPECT_TRUE(account::write_account_file(ROOT, record, &error)) << error;
    }

    static account::AccountData stored(const std::string& name = ACCOUNT_NAME)
    {
        account::AccountData record;
        std::string error;
        EXPECT_TRUE(account::read_account_file(ROOT, name, &record, &error)) << error;
        return record;
    }

    static std::string account_directory(const std::string& email = EMAIL)
    {
        return ROOT + "/accounts/" + account::account_bucket_for_name(email) + "/" + email;
    }

    // Makes every later write of the account record fail, by putting a directory where the write
    // opens its temporary file.
    static void block_account_writes()
    {
        make_directory(account_directory() + "/account.json.tmp");
    }

    static std::string blocked_write_error()
    {
        return "Failed to open output file '" + account_directory() + "/account.json.tmp': "
            + directory_error_text();
    }

    // Stores a pending verification code for the account and returns it.
    static std::string store_verification_code()
    {
        account::AccountData record = stored();
        std::string code;
        EXPECT_TRUE(account::prepare_email_verification_code(&record, SENT_AT, &code));
        store(record);
        return code;
    }

    // Stores a pending password-reset code for the account and returns it. The code never goes
    // through the mail.
    static std::string store_reset_code()
    {
        account::AccountData code_source;
        std::string code;
        EXPECT_TRUE(account::prepare_email_verification_code(&code_source, SENT_AT, &code));
        account::AccountData record = stored();
        record.password_reset_code_hash = code_source.verification_code_hash;
        record.password_reset_code_sent_at = SENT_AT;
        record.password_reset_code_expires_at = EXPIRES_AT;
        store(record);
        return code;
    }

    static std::string character_file(const std::string& character)
    {
        return account_directory() + "/" + character + ".character.json";
    }

    static std::string object_file(const std::string& character)
    {
        return account_directory() + "/" + character + ".objects.json";
    }

    static std::string exploits_file(const std::string& character)
    {
        return account_directory() + "/" + character + ".exploits.json";
    }

    static void write_character_files(const std::string& character)
    {
        write_file(character_file(character), "character data");
        write_file(object_file(character), "object data");
        write_file(exploits_file(character), "exploit data");
    }

    static void expect_character_files(const std::string& character)
    {
        EXPECT_EQ(read_file(character_file(character)), "character data");
        EXPECT_EQ(read_file(object_file(character)), "object data");
        EXPECT_EQ(read_file(exploits_file(character)), "exploit data");
    }

private:
    // The working directory every storage path in the test is relative to.
    rots_tests::TemporaryWorkingDirectory working_directory;
    // Keeps a mail the server should not have sent from leaving the machine.
    rots_tests::ServerMailCommand mail_command { rots_tests::DISCARDS_MAIL };
};

// A call that changes an account by name.
struct AccountCall {
    // Names the call in a failure message.
    std::string label;
    // Runs the call with otherwise valid arguments.
    std::function<bool(const std::string&, account::AccountData*, std::string*)> run;
};

std::vector<AccountCall> calls_by_account_name()
{
    return {
        { "start_email_verification",
            [](const std::string& name, account::AccountData* out_record,
                std::string* out_error) -> bool {
                return account::start_email_verification(
                    ROOT, name, SENT_AT, out_record, out_error);
            } },
        { "complete_email_verification",
            [](const std::string& name, account::AccountData* out_record,
                std::string* out_error) -> bool {
                return account::complete_email_verification(
                    ROOT, name, "123456", "email-code", SENT_AT, out_record, out_error);
            } },
        { "clear_account_login_failures",
            [](const std::string& name, account::AccountData*, std::string* out_error) -> bool {
                return account::clear_account_login_failures(ROOT, name, out_error);
            } },
        { "admin_link_character",
            [](const std::string& name, account::AccountData* out_record,
                std::string* out_error) -> bool {
                return account::admin_link_character(
                    ROOT, name, "aragorn", SENT_AT, out_record, out_error);
            } },
        { "admin_link_and_migrate_character",
            [](const std::string& name, account::AccountData* out_record,
                std::string* out_error) -> bool {
                return account::admin_link_and_migrate_character(
                    ROOT, name, "aragorn", SENT_AT, out_record, nullptr, out_error);
            } },
        { "admin_rename_linked_character",
            [](const std::string& name, account::AccountData* out_record,
                std::string* out_error) -> bool {
                return account::admin_rename_linked_character(
                    ROOT, name, "aragorn", "strider", SENT_AT, out_record, out_error);
            } },
        { "admin_delete_linked_character",
            [](const std::string& name, account::AccountData* out_record,
                std::string* out_error) -> bool {
                return account::admin_delete_linked_character(
                    ROOT, name, "aragorn", SENT_AT, out_record, out_error);
            } },
        { "admin_block_account",
            [](const std::string& name, account::AccountData* out_record,
                std::string* out_error) -> bool {
                return account::admin_block_account(
                    ROOT, name, "Warden", "spam", SENT_AT, out_record, out_error);
            } },
        { "admin_unblock_account",
            [](const std::string& name, account::AccountData* out_record,
                std::string* out_error) -> bool {
                return account::admin_unblock_account(ROOT, name, SENT_AT, out_record, out_error);
            } },
        { "admin_verify_email",
            [](const std::string& name, account::AccountData* out_record,
                std::string* out_error) -> bool {
                return account::admin_verify_email(
                    ROOT, name, "Verifier", SENT_AT, out_record, out_error);
            } },
        { "admin_unverify_email",
            [](const std::string& name, account::AccountData* out_record,
                std::string* out_error) -> bool {
                return account::admin_unverify_email(ROOT, name, SENT_AT, out_record, out_error);
            } },
        { "admin_reset_password",
            [](const std::string& name, account::AccountData* out_record,
                std::string* out_error) -> bool {
                return account::admin_reset_password(
                    ROOT, name, NEW_PASSWORD, "Keeper", SENT_AT, out_record, out_error);
            } },
    };
}

// What a roster character's file holds.
struct RosterCharacter {
    // Race number the character file holds.
    int race;
    // Mage coefficient the character file holds.
    int mage;
    // Warrior coefficient the character file holds.
    int warrior;
};

// What the roster reads for each character name.
std::map<std::string, RosterCharacter>& roster_characters()
{
    static std::map<std::string, RosterCharacter> characters;
    return characters;
}

bool read_roster_character(const std::string&, const std::string&, const std::string& name,
    char_file_u* out_character, std::string*)
{
    const auto found = roster_characters().find(name);
    if (found == roster_characters().end()) {
        return false;
    }

    *out_character = char_file_u { };
    out_character->level = 10;
    out_character->race = found->second.race;
    out_character->profs.prof_coof[PROF_MAGE] = found->second.mage;
    out_character->profs.prof_coof[PROF_WARRIOR] = found->second.warrior;
    return true;
}

// Serves roster rows from roster_characters() and lists them on one account.
class AccountRosterRules : public testing::Test {
protected:
    void SetUp() override
    {
        roster_characters().clear();
        roster_cache::set_enabled(false);
        roster_cache::set_backing_reader_for_testing(&read_roster_character);
    }

    void TearDown() override
    {
        roster_cache::set_backing_reader_for_testing(nullptr);
        roster_characters().clear();
    }

    void add(const std::string& name, const RosterCharacter& character)
    {
        record.characters.push_back(name);
        roster_characters()[name] = character;
    }

    std::vector<std::string> names(account::RosterSort sort, account::RosterFilter filter) const
    {
        const std::vector<std::size_t> positions
            = account::ordered_roster_indices(ROOT, record, sort, filter);
        std::vector<std::string> ordered_names;
        for (const std::size_t index : positions) {
            ordered_names.push_back(record.characters[index]);
        }
        return ordered_names;
    }

    // The account whose roster the test orders or renders.
    account::AccountData record;
};

} // namespace

TEST(AccountIdentityRules, NormalizingTrimsAnyWhitespaceAndLowercases)
{
    struct NormalizeCase {
        // The text as typed.
        std::string input;
        // The stored form.
        std::string expected;
    };
    const std::vector<NormalizeCase> cases = {
        { "  Alpha-Admin ", "alpha-admin" },
        { "\t\r\n\v\fPlayer@Example.COM\n", "player@example.com" },
        { " two  Words ", "two  words" },
        { " \t\n", "" },
        { "", "" },
    };
    for (const NormalizeCase& normalize_case : cases) {
        EXPECT_EQ(account::normalize_account_name(normalize_case.input), normalize_case.expected);
        EXPECT_EQ(account::normalize_email(normalize_case.input), normalize_case.expected);
    }
}

TEST(AccountIdentityRules, AccountNamesHaveThreeToTwentySafeCharacters)
{
    const std::string too_short = "Account names must be at least 3 characters long.";
    const std::string too_long = "Account names must be 20 characters or fewer.";
    const std::string unsafe = "Account names may only contain letters, numbers, '-' and '_'.";
    expect_rule(&account::is_valid_account_name,
        { { "", too_short }, { "ab", too_short }, { "  ab  ", too_short }, { "abc", "" },
            { "\tA_1\n", "" }, { std::string(20, 'a'), "" },
            { " " + std::string(20, 'A') + " ", "" }, { std::string(21, 'a'), too_long },
            { "a.b", unsafe }, { "a/b", unsafe }, { "a b", unsafe }, { "abc\x80", unsafe },
            { std::string(21, '/'), too_long } });
}

TEST(AccountIdentityRules, CharacterNamesHaveOneToTwentySafeCharacters)
{
    const std::string empty = "Character names must not be empty.";
    const std::string too_long = "Character names must be 20 characters or fewer.";
    const std::string unsafe = "Character names may only contain letters, numbers, '-' and '_'.";
    expect_rule(&account::is_valid_character_name,
        { { "", empty }, { " \t", empty }, { "a", "" }, { " Pi ", "" }, { std::string(20, 'a'), "" },
            { std::string(21, 'a'), too_long }, { "../pi", unsafe }, { "pi pi", unsafe } });
}

TEST(AccountIdentityRules, EmailAddressesAreRefusedWithTheFirstRuleTheyBreak)
{
    const std::string shape = "Email addresses must contain text before and after '@'.";
    const std::string whitespace
        = "Email addresses may not contain whitespace or control characters.";
    const std::string recipients = "Email addresses must contain exactly one recipient address.";
    const std::string domain = "Email addresses must include a domain like 'example.com'.";
    const std::string edge_dot = "Email addresses may not start or end a section with '.'.";
    const std::string repeated_dot = "Email addresses may not contain repeated '.'.";
    const std::string unsupported = "Email addresses contain unsupported characters.";
    const std::string too_long = "Email addresses must be 100 characters or fewer.";
    expect_rule(&account::is_valid_email,
        { { " Player@Example.COM\n", "" }, { "a_b%c+d-e.f1@mail-1.example.com", "" },
            { "a@b.c", "" },
            { std::string(88, 'a') + "@example.com", "" },
            { std::string(89, 'a') + "@example.com", too_long },
            { std::string(101, ' '), shape }, { std::string(101, 'a'), too_long },
            { "", shape }, { "player", shape }, { "@example.com", shape }, { "player@", shape },
            { " player@ ", shape },
            { "pla yer@example.com", whitespace }, { "player@exam\tple.com", whitespace },
            { std::string("pla\0yer@example.com", 19), whitespace },
            { "player\x7f@example.com", whitespace }, { "a b@example.com,c@d.e", whitespace },
            { "player@example.com,other@example.com", recipients },
            { "player@example.com;other@example.com", recipients },
            { "player@example;", recipients },
            { "pla,yer@example.com", unsupported }, { "pla;yer@example.com", unsupported },
            { "player@localhost", domain }, { ".player@localhost", domain },
            { ".player@example.com", edge_dot }, { "player.@example.com", edge_dot },
            { "player@.example.com", edge_dot }, { "player@example.com.", edge_dot },
            { ".pla..yer@example.com", edge_dot }, { "player@exam..ple.com.", edge_dot },
            { "pla..yer@example.com", repeated_dot }, { "player@example..com", repeated_dot },
            { "pla/yer@example.com", unsupported }, { "player@exam_ple.com", unsupported },
            { "player@exam+ple.com", unsupported }, { "player@other@example.com", unsupported },
            { "player\xe9@example.com", unsupported } });
}

TEST(AccountIdentityRules, TheStorageCodecAgreesWithTheServerOnNormalizedIdentities)
{
    const std::vector<std::string> identities = {
        "", " ", "a", "ab", "abc", "Alpha-Admin", " alpha_1 ", "\talpha\v", "al pha", "a.b", "a/b",
        "../pi", "caf\xe9", std::string("ab\0c", 4), std::string(20, 'a'), std::string(21, 'a'),
        "player@example.com", " Player@Example.COM\r\n", "a_b%c+d-e.f1@mail-1.example.com",
        "@example.com", "player@", "player@localhost", ".player@example.com",
        "player.@example.com", "player@.example.com", "player@example.com.",
        "pla..yer@example.com", "player@example..com", "player@other@example.com",
        "pla yer@example.com", "pla,yer@example.com", "player@example.com;a@b.c",
        "player@exam_ple.com", "player\x7f@example.com", "player\xe9@example.com",
        std::string(88, 'a') + "@example.com", std::string(89, 'a') + "@example.com"
    };
    for (const std::string& identity : identities) {
        SCOPED_TRACE("identity: \"" + identity + "\"");
        const std::string key = codec::normalize(identity);
        EXPECT_EQ(account::is_valid_email(identity), codec::valid_email(key));
        EXPECT_EQ(account::is_valid_character_name(identity), codec::valid_name(key));
        // The codec has no lower limit of three: one rule serves accounts and characters.
        EXPECT_EQ(account::is_valid_account_name(identity),
            codec::valid_name(key) && key.size() >= 3);
    }

    // The server accepts text as typed; the codec accepts only the normalized form.
    EXPECT_TRUE(account::is_valid_email("Player@Example.com"));
    EXPECT_FALSE(codec::valid_email("Player@Example.com"));
    EXPECT_TRUE(account::is_valid_account_name(" alpha "));
    EXPECT_FALSE(codec::valid_name(" alpha "));
}

TEST(AccountCredentialRules, PasswordsAreRefusedWithTheFirstRuleTheyBreak)
{
    const std::string too_short = "Passwords must be at least 8 characters long.";
    const std::string uppercase = "Passwords must include at least one uppercase letter.";
    const std::string lowercase = "Passwords must include at least one lowercase letter.";
    const std::string number = "Passwords must include at least one number.";
    expect_rule(&account::is_valid_password,
        { { "", too_short }, { "Abcde12", too_short }, { "Abcdef12", "" },
            { "!!!!!!!", too_short }, { "!!!!!!!!", uppercase }, { "abcdefgh", uppercase },
            { "ABCDEFGH", lowercase }, { "Abcdefgh", number }, { " Abcde1 ", "" } });
}

TEST(AccountCredentialRules, HashesAreSha512CryptWithAFreshSixteenCharacterSalt)
{
    const std::string salt_alphabet
        = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789./";
    std::string first_salt;
    for (int round = 0; round < 2; ++round) {
        std::string hash;
        std::string salt;
        std::string error = STALE_ERROR;
        ASSERT_TRUE(account::generate_password_credentials(PASSWORD, &hash, &salt, &error));
        EXPECT_EQ(error, "");
        EXPECT_EQ(salt.size(), 16u);
        EXPECT_EQ(salt.find_first_not_of(salt_alphabet), std::string::npos);
        EXPECT_EQ(hash.substr(0, 20), "$6$" + salt + "$");
        EXPECT_EQ(hash.size(), 106u);
        EXPECT_TRUE(account::verify_password(PASSWORD, hash));
        EXPECT_NE(salt, first_salt);
        first_salt = salt;
    }
}

TEST(AccountCredentialRules, RefusedCredentialsLeaveTheOutputsAlone)
{
    std::string hash = "old hash";
    std::string salt = "old salt";
    std::string error;
    EXPECT_FALSE(account::generate_password_credentials("short", &hash, &salt, &error));
    EXPECT_EQ(error, "Passwords must be at least 8 characters long.");
    EXPECT_EQ(hash, "old hash");
    EXPECT_EQ(salt, "old salt");

    EXPECT_FALSE(account::generate_password_credentials(PASSWORD, nullptr, &salt, &error));
    EXPECT_EQ(error, "Password hash and salt outputs must not be null.");
    error.clear();
    EXPECT_FALSE(account::generate_password_credentials(PASSWORD, &hash, nullptr, &error));
    EXPECT_EQ(error, "Password hash and salt outputs must not be null.");
    EXPECT_EQ(hash, "old hash");
}

TEST(AccountCredentialRules, NoPasswordMatchesAnEmptyOrMalformedHash)
{
    for (const std::string hash : { "", "*0", "ValidPass1", "$6$salt", "$9$salt$digest" }) {
        EXPECT_FALSE(account::verify_password(PASSWORD, hash)) << hash;
        EXPECT_FALSE(account::verify_password("", hash)) << hash;
    }
}

TEST(AccountCredentialRules, ResettingAPasswordStoresTheNewSaltOrChangesNothing)
{
    account::AccountData record;
    ASSERT_TRUE(account::initialize_new_account(
        ACCOUNT_NAME, EMAIL, PASSWORD, CREATED_AT, &record));
    const std::string before = record_text(record);

    std::string error;
    EXPECT_FALSE(account::reset_account_password(&record, "lowercase1", "Keeper", 5, &error));
    EXPECT_EQ(error, "Passwords must include at least one uppercase letter.");
    EXPECT_EQ(record_text(record), before);
    EXPECT_FALSE(account::reset_account_password(nullptr, NEW_PASSWORD, "Keeper", 5, &error));
    EXPECT_EQ(error, "Account output parameter must not be null.");

    const std::string old_salt = record.password_salt;
    ASSERT_TRUE(
        account::reset_account_password(&record, NEW_PASSWORD, "Keeper", SENT_AT, &error));
    EXPECT_EQ(error, "");
    EXPECT_NE(record.password_salt, old_salt);
    EXPECT_EQ(record.password_hash.substr(0, 20), "$6$" + record.password_salt + "$");
}

TEST(AccountRecordRules, ANewRecordIsRefusedWholeOrFilledWhole)
{
    account::AccountData record = make_untouched_record();
    const std::string before = record_text(record);
    std::string error;

    EXPECT_FALSE(account::initialize_new_account("ab", EMAIL, PASSWORD, 1, &record, &error));
    EXPECT_EQ(error, "Account names must be at least 3 characters long.");
    EXPECT_FALSE(account::initialize_new_account("abc", EMAIL, "ABCDEFG1", 1, &record, &error));
    EXPECT_EQ(error, "Passwords must include at least one lowercase letter.");
    EXPECT_EQ(record_text(record), before);
    EXPECT_FALSE(account::initialize_new_account("abc", EMAIL, PASSWORD, 1, nullptr, &error));
    EXPECT_EQ(error, "Account output parameter must not be null.");

    // The email is normalized but not checked here; create_account checks it.
    ASSERT_TRUE(
        account::initialize_new_account("abc", " Not An Email ", PASSWORD, 1, &record, &error));
    EXPECT_EQ(error, "");
    EXPECT_EQ(record.account_name, "abc");
    EXPECT_EQ(record.normalized_email, "not an email");
}

TEST(AccountVerificationRules, PreparingACodeStartsAFreshWindowWithNoAttempts)
{
    account::AccountData record;
    record.verification_attempt_count = 4;
    record.verification_last_attempt_at = 99;
    for (int round = 0; round < 20; ++round) {
        std::string code;
        std::string error = STALE_ERROR;
        ASSERT_TRUE(account::prepare_email_verification_code(&record, SENT_AT, &code, &error));
        EXPECT_EQ(error, "");
        EXPECT_EQ(code.size(), 6u);
        EXPECT_EQ(code.find_first_not_of("0123456789"), std::string::npos) << code;
    }
    EXPECT_EQ(record.verification_code_sent_at, SENT_AT);
    EXPECT_EQ(record.verification_code_expires_at, EXPIRES_AT);
    EXPECT_EQ(record.verification_attempt_count, 0);
    EXPECT_EQ(record.verification_last_attempt_at, 0);
    EXPECT_EQ(record.updated_at, SENT_AT);

    std::string code = "kept";
    std::string error;
    EXPECT_FALSE(account::prepare_email_verification_code(nullptr, SENT_AT, &code, &error));
    EXPECT_EQ(error, "Account and verification-code outputs must not be null.");
    EXPECT_EQ(code, "kept");
    error.clear();
    EXPECT_FALSE(account::prepare_email_verification_code(&record, SENT_AT, nullptr, &error));
    EXPECT_EQ(error, "Account and verification-code outputs must not be null.");
}

TEST(AccountVerificationRules, APaddedCodeIsAcceptedThroughItsLastSecond)
{
    account::AccountData record;
    std::string code;
    ASSERT_TRUE(account::prepare_email_verification_code(&record, SENT_AT, &code));
    const std::string before = record_text(record);

    std::string error;
    EXPECT_FALSE(account::confirm_email_verification_code(
        &record, code, "email-code", EXPIRES_AT + 1, &error));
    EXPECT_EQ(error, "That verification code has expired.");
    EXPECT_EQ(record_text(record), before);
    EXPECT_FALSE(account::confirm_email_verification_code(
        &record, " \t", "email-code", SENT_AT, &error));
    EXPECT_EQ(error, "Verification code must not be empty.");
    EXPECT_EQ(record_text(record), before);
    EXPECT_FALSE(
        account::confirm_email_verification_code(nullptr, code, "email-code", SENT_AT, &error));
    EXPECT_EQ(error, "Account output parameter must not be null.");

    EXPECT_FALSE(account::confirm_email_verification_code(
        &record, wrong_code_for(code), "email-code", SENT_AT + 5, &error));
    EXPECT_EQ(error, "That verification code is invalid.");
    EXPECT_EQ(record.verification_attempt_count, 1);
    EXPECT_EQ(record.verification_last_attempt_at, SENT_AT + 5);
    EXPECT_EQ(record.updated_at, SENT_AT + 5);

    ASSERT_TRUE(account::confirm_email_verification_code(
        &record, "\t" + code + "\r\n", "email-code", EXPIRES_AT, &error));
    EXPECT_EQ(error, "");
    EXPECT_TRUE(record.email_verified);
    EXPECT_EQ(record.email_verified_by, "email-code");
    EXPECT_EQ(record.email_verified_at, EXPIRES_AT);
    EXPECT_EQ(record.updated_at, EXPIRES_AT);
    EXPECT_EQ(record.verification_code_hash, "");
    EXPECT_EQ(record.verification_code_sent_at, 0);
    EXPECT_EQ(record.verification_code_expires_at, 0);
    EXPECT_EQ(record.verification_attempt_count, 0);
    EXPECT_EQ(record.verification_last_attempt_at, 0);
}

// Both are trimmed from a typed code like any other whitespace.
TEST(AccountVerificationRules, ATypedCodeMayStandBetweenVerticalTabsAndFormFeeds)
{
    for (const std::string& padding : { std::string("\v"), std::string("\f"), std::string("\f \v") }) {
        account::AccountData record;
        std::string code;
        ASSERT_TRUE(account::prepare_email_verification_code(&record, SENT_AT, &code));
        std::string error = STALE_ERROR;
        EXPECT_TRUE(account::confirm_email_verification_code(
            &record, padding + code + padding, "email-code", SENT_AT, &error));
        EXPECT_EQ(error, "");

        account::AccountData untouched;
        EXPECT_FALSE(account::confirm_email_verification_code(
            &untouched, padding, "email-code", SENT_AT, &error));
        EXPECT_EQ(error, "Verification code must not be empty.");
    }
}

TEST(AccountVerificationRules, TheFifthWrongCodeWithdrawsTheCode)
{
    account::AccountData record;
    std::string code;
    ASSERT_TRUE(account::prepare_email_verification_code(&record, SENT_AT, &code));
    std::string error;
    for (int attempt = 1; attempt <= 4; ++attempt) {
        EXPECT_FALSE(account::confirm_email_verification_code(
            &record, wrong_code_for(code), "email-code", SENT_AT + attempt, &error));
        EXPECT_EQ(error, "That verification code is invalid.");
        EXPECT_EQ(record.verification_attempt_count, attempt);
    }
    EXPECT_FALSE(account::confirm_email_verification_code(
        &record, wrong_code_for(code), "email-code", SENT_AT + 5, &error));
    EXPECT_EQ(error,
        "Too many invalid verification attempts. Please request a new verification code.");
    EXPECT_EQ(record.verification_code_hash, "");
    EXPECT_EQ(record.verification_code_expires_at, 0);
    EXPECT_EQ(record.verification_code_sent_at, SENT_AT);
    EXPECT_EQ(record.verification_attempt_count, 5);
    EXPECT_EQ(record.verification_last_attempt_at, SENT_AT + 5);

    EXPECT_FALSE(account::confirm_email_verification_code(
        &record, code, "email-code", SENT_AT + 6, &error));
    EXPECT_EQ(error, "No email verification code is currently pending.");
    EXPECT_EQ(record.verification_attempt_count, 5);
}

TEST(AccountVerificationRules, AVerifiedAccountAcceptsAnyCodeThatIsNotBlank)
{
    account::AccountData record;
    account::verify_email(&record, "Verifier", CREATED_AT);
    const std::string before = record_text(record);
    std::string error = STALE_ERROR;
    EXPECT_TRUE(account::confirm_email_verification_code(
        &record, "anything", "email-code", SENT_AT, &error));
    EXPECT_EQ(error, "");
    EXPECT_FALSE(
        account::confirm_email_verification_code(&record, "", "email-code", SENT_AT, &error));
    EXPECT_EQ(error, "Verification code must not be empty.");
    EXPECT_EQ(record_text(record), before);
}

TEST(AccountVerificationRules, VerifyingAndUnverifyingWithdrawThePendingCode)
{
    account::AccountData record;
    std::string code;
    ASSERT_TRUE(account::prepare_email_verification_code(&record, SENT_AT, &code));
    EXPECT_FALSE(account::confirm_email_verification_code(
        &record, wrong_code_for(code), "email-code", SENT_AT + 1));
    const account::AccountData pending = record;

    account::verify_email(&record, "Verifier", SENT_AT + 2);
    EXPECT_EQ(record.verification_code_hash, "");
    EXPECT_EQ(record.verification_code_sent_at, 0);
    EXPECT_EQ(record.verification_code_expires_at, 0);
    EXPECT_EQ(record.verification_attempt_count, 0);
    EXPECT_EQ(record.verification_last_attempt_at, 0);
    EXPECT_EQ(record.updated_at, SENT_AT + 2);

    record = pending;
    account::unverify_email(&record);
    EXPECT_FALSE(record.email_verified);
    EXPECT_EQ(record.verification_code_hash, "");
    EXPECT_EQ(record.verification_code_sent_at, 0);
    EXPECT_EQ(record.verification_code_expires_at, 0);
    EXPECT_EQ(record.verification_attempt_count, 0);
    EXPECT_EQ(record.verification_last_attempt_at, 0);
    EXPECT_EQ(record.updated_at, SENT_AT + 1);

    account::verify_email(nullptr, "Verifier", SENT_AT);
    account::unverify_email(nullptr);
}

TEST(AccountRecordRules, UnblockingClearsTheBlockButNotTheUpdateTime)
{
    account::AccountData record;
    account::block_account(&record, "Warden", "spam", SENT_AT);
    account::unblock_account(&record);
    EXPECT_FALSE(record.blocked);
    EXPECT_EQ(record.blocked_by, "");
    EXPECT_EQ(record.block_reason, "");
    EXPECT_EQ(record.blocked_at, 0);
    EXPECT_EQ(record.updated_at, SENT_AT);

    account::block_account(nullptr, "Warden", "spam", SENT_AT);
    account::unblock_account(nullptr);
}

TEST(AccountRecordRules, AChangeMayTakeItsTextsFromTheRecordItself)
{
    // Long enough to live on the heap, where a view of a replaced field would dangle.
    const std::string long_text(100, 'x');
    account::AccountData record;
    record.blocked_by = "forgot-password";
    record.block_reason = long_text;
    account::block_account(&record, record.block_reason, record.blocked_by, SENT_AT);
    EXPECT_EQ(record.blocked_by, long_text);
    EXPECT_EQ(record.block_reason, "forgot-password");

    record.verification_code_hash = long_text;
    account::verify_email(&record, record.email_verified_by, SENT_AT);
    EXPECT_EQ(record.email_verified_by, "");
    account::verify_email(&record, record.blocked_by, SENT_AT);
    EXPECT_EQ(record.email_verified_by, long_text);
    account::verify_email(&record, record.email_verified_by, SENT_AT);
    EXPECT_EQ(record.email_verified_by, long_text);

    std::string error;
    ASSERT_TRUE(account::reset_account_password(
        &record, NEW_PASSWORD, record.password_salt, SENT_AT, &error))
        << error;
    EXPECT_EQ(record.password_reset_by, "");
    record.password_salt = long_text;
    ASSERT_TRUE(account::reset_account_password(
        &record, NEW_PASSWORD, record.password_salt, SENT_AT, &error))
        << error;
    EXPECT_EQ(record.password_reset_by, long_text);
}

TEST(AccountRecordRules, AddingACharacterRefusesABlankOrLinkedName)
{
    account::AccountData record;
    std::string error = STALE_ERROR;
    ASSERT_TRUE(account::add_character_to_account(&record, "\tAragorn\n", &error));
    EXPECT_EQ(error, "");
    EXPECT_TRUE(account::account_has_character(record, "  ARAGORN\t"));
    EXPECT_FALSE(account::account_has_character(record, "arag"));
    const std::string before = record_text(record);

    EXPECT_FALSE(account::add_character_to_account(&record, " aragorn ", &error));
    EXPECT_EQ(error, "Character is already linked to this account.");
    EXPECT_FALSE(account::add_character_to_account(&record, " \t", &error));
    EXPECT_EQ(error, "Character names must not be empty.");
    EXPECT_FALSE(account::add_character_to_account(nullptr, "legolas", &error));
    EXPECT_EQ(error, "Account output parameter must not be null.");
    EXPECT_EQ(record_text(record), before);

    // Only blank names are refused here; callers check the characters of the name.
    EXPECT_TRUE(account::add_character_to_account(&record, "../x", &error));
    EXPECT_EQ(record.characters, (std::vector<std::string> { "aragorn", "../x" }));
}

TEST(AccountRecordRules, AddingACharacterRepairsTheExistingLinkRows)
{
    account::AccountData record;
    record.characters = { "aragorn", "Gimli" };
    record.character_links = { { " Aragorn ", "", "old/aragorn.objects.json", "" },
        { " ", "", "", "" } };
    ASSERT_TRUE(account::add_character_to_account(&record, "Legolas"));

    struct ExpectedLink {
        // The stored character name.
        std::string name;
        // The stored character path.
        std::string character;
        // The stored object path.
        std::string objects;
        // The stored exploits path.
        std::string exploits;
    };
    const std::vector<ExpectedLink> expected = {
        { "aragorn", "aragorn.character.json", "old/aragorn.objects.json",
            "aragorn.exploits.json" },
        { "", "", "", "" },
        { "gimli", "gimli.character.json", "gimli.objects.json", "gimli.exploits.json" },
        { "legolas", "legolas.character.json", "legolas.objects.json", "legolas.exploits.json" },
    };
    ASSERT_EQ(record.character_links.size(), expected.size());
    for (std::size_t index = 0; index < expected.size(); ++index) {
        EXPECT_EQ(record.character_links[index].character_name, expected[index].name);
        EXPECT_EQ(record.character_links[index].character_path, expected[index].character);
        EXPECT_EQ(record.character_links[index].object_path, expected[index].objects);
        EXPECT_EQ(record.character_links[index].exploits_path, expected[index].exploits);
    }
}

TEST_F(AccountRosterRules, SelectingACharacterTakesARowNumberOrAFullName)
{
    record.characters = { "Aragorn", "legolas" };
    struct SelectionCase {
        // What the player typed.
        std::string input;
        // The character selected, or "kept" when the selection is refused.
        std::string selected;
        // The message given.
        std::string error;
    };
    const std::vector<SelectionCase> cases = {
        { "1", "aragorn", "" },
        { " 000002\n", "legolas", "" },
        { "ARAGORN", "aragorn", "" },
        { "3", "kept", SELECTION_REFUSAL },
        { "0", "kept", SELECTION_REFUSAL },
        { "000", "kept", SELECTION_REFUSAL },
        { "99999999999999999999999999", "kept", SELECTION_REFUSAL },
        { "-1", "kept", SELECTION_REFUSAL },
        { "1x", "kept", SELECTION_REFUSAL },
        { "ara", "kept", SELECTION_REFUSAL },
        { "", "kept", "Character selection must not be empty." },
        { " \t\r\n", "kept", "Character selection must not be empty." },
    };
    for (const SelectionCase& selection : cases) {
        SCOPED_TRACE("input: \"" + selection.input + "\"");
        std::string selected = "kept";
        std::string error = STALE_ERROR;
        EXPECT_EQ(account::select_linked_character(ROOT, record, selection.input,
                      account::RosterSort::Account, account::RosterFilter::None, &selected, &error),
            selection.error.empty());
        EXPECT_EQ(selected, selection.selected);
        EXPECT_EQ(error, selection.error);
    }

    std::string error;
    EXPECT_FALSE(account::select_linked_character(ROOT, record, "1", account::RosterSort::Account,
        account::RosterFilter::None, nullptr, &error));
    EXPECT_EQ(error, "Character output parameter must not be null.");
}

TEST_F(AccountRules, CreatingAnAccountRefusesBadInputAndWritesNothing)
{
    struct CreationCase {
        // The account name given.
        std::string name;
        // The address given.
        std::string email;
        // The password given.
        std::string password;
        // The message given.
        std::string error;
    };
    const std::vector<CreationCase> cases = {
        { "ab", "bad", "bad", "Account name Account names must be at least 3 characters long." },
        { "a/b", EMAIL, PASSWORD,
            "Account name Account names may only contain letters, numbers, '-' and '_'." },
        { "abc", "player@localhost", "bad",
            "Email addresses must include a domain like 'example.com'." },
        { "abc", EMAIL, "Abcdefgh", "Passwords must include at least one number." },
    };
    for (const CreationCase& creation : cases) {
        account::AccountData record = make_untouched_record();
        std::string error;
        EXPECT_FALSE(account::create_account(ROOT, creation.name, creation.email,
            creation.password, CREATED_AT, &record, &error));
        EXPECT_EQ(error, creation.error);
        EXPECT_EQ(record_text(record), record_text(make_untouched_record()));
    }

    account::AccountData record = make_untouched_record();
    std::string error;
    EXPECT_FALSE(account::create_account_for_email(
        ROOT, "player@", PASSWORD, CREATED_AT, &record, &error));
    EXPECT_EQ(error, "Email addresses must contain text before and after '@'.");
    EXPECT_FALSE(account::create_account_for_email(
        ROOT, EMAIL, "abcdefg1", CREATED_AT, &record, &error));
    EXPECT_EQ(error, "Passwords must include at least one uppercase letter.");
    EXPECT_EQ(record_text(record), record_text(make_untouched_record()));
    EXPECT_FALSE(path_exists(ROOT + "/accounts"));
}

TEST_F(AccountRules, CreatingAnAccountRefusesATakenNameOrEmail)
{
    create();
    const std::string before = record_text(stored());
    // The answer is the same whether the records or the account index supply it.
    for (bool index_enabled : { false, true }) {
        SCOPED_TRACE("account index enabled: " + std::to_string(index_enabled));
        account_index::set_enabled(index_enabled);
        account::AccountData record = make_untouched_record();
        std::string error;
        EXPECT_FALSE(account::create_account(ROOT, " ALPHA-Admin ", "other@example.com",
            PASSWORD, CREATED_AT, &record, &error));
        EXPECT_EQ(error, "Account already exists.");
        EXPECT_FALSE(account::create_account(ROOT, "other", " PLAYER@example.com ", PASSWORD,
            CREATED_AT, &record, &error));
        EXPECT_EQ(error, "An account already exists for that email address.");
        error.clear();
        EXPECT_FALSE(account::create_account_for_email(
            ROOT, "PLAYER@example.com", PASSWORD, CREATED_AT, &record, &error));
        EXPECT_EQ(error, "An account already exists for that email address.");
        EXPECT_EQ(record_text(record), record_text(make_untouched_record()));
    }
    EXPECT_EQ(record_text(stored()), before);
}

TEST_F(AccountRules, CreatingAnAccountRefusesADisputedOrQuarantinedEmail)
{
    account_index::set_enabled(true);
    account::AccountData claimant;
    claimant.normalized_email = EMAIL;
    claimant.account_name = "first";
    account_index::upsert(claimant, "first-record");
    claimant.account_name = "second";
    account_index::upsert(claimant, "second-record");
    ASSERT_TRUE(account_index::is_contested_email(EMAIL));
    account_index::quarantine("held@example.com", "held-record", "unreadable");

    std::string error;
    EXPECT_FALSE(account::create_account(
        ROOT, "third", EMAIL, PASSWORD, CREATED_AT, nullptr, &error));
    EXPECT_EQ(error, "An account already exists for that email address.");
    EXPECT_FALSE(account::create_account(
        ROOT, "third", "held@example.com", PASSWORD, CREATED_AT, nullptr, &error));
    EXPECT_EQ(error, "That email address cannot be used right now.");
    EXPECT_FALSE(path_exists(ROOT + "/accounts"));
}

TEST_F(AccountRules, CreatingAnAccountRefusesANameWhoseRecordWentBad)
{
    account_index::set_enabled(true);
    create("other");
    write_file(account_directory() + "/account.json", "not json");

    std::string error;
    EXPECT_FALSE(account::create_account(
        ROOT, "other", "new@example.com", PASSWORD, CREATED_AT, nullptr, &error));
    EXPECT_EQ(error, "Existing account file could not be read safely.");
    // The name taken from this address is the unreadable one, and no numbered name is tried.
    error.clear();
    EXPECT_FALSE(account::create_account_for_email(
        ROOT, "other@example.com", PASSWORD, CREATED_AT, nullptr, &error));
    EXPECT_EQ(error, "Existing account file could not be read safely.");
    EXPECT_EQ(read_file(account_directory() + "/account.json"), "not json");
}

TEST_F(AccountRules, CreatingAnAccountReportsARecordThatCannotBeWritten)
{
    block_account_writes();
    account::AccountData record = make_untouched_record();
    std::string error;
    EXPECT_FALSE(account::create_account(
        ROOT, ACCOUNT_NAME, EMAIL, PASSWORD, CREATED_AT, &record, &error));
    EXPECT_EQ(error, blocked_write_error());
    error.clear();
    EXPECT_FALSE(
        account::create_account_for_email(ROOT, EMAIL, PASSWORD, CREATED_AT, &record, &error));
    EXPECT_EQ(error, blocked_write_error());
    EXPECT_EQ(record_text(record), record_text(make_untouched_record()));
}

TEST_F(AccountRules, AnAccountIsNamedAfterItsEmailAddress)
{
    struct NameCase {
        // The address registered.
        std::string email;
        // The account name it gets, given the addresses registered before it.
        std::string name;
    };
    const std::vector<NameCase> cases = {
        { "Player@example.com", "player" },
        { "player@example.org", "player1" },
        { "player@example.net", "player2" },
        { "a.b+c%d_e-f@example.com", "abcd_e-f" },
        { "x.y@example.com", "acct" },
        { "x@example.com", "acct1" },
        { "abc@example.com", "abc" },
        { "abcdefghijklmnopqrst@example.com", "abcdefghijklmnopqrst" },
        { "abcdefghijklmnopqrstuvwxyz@example.com", "abcdefghijklmnopqrs1" },
    };
    for (const NameCase& name_case : cases) {
        SCOPED_TRACE(name_case.email);
        account::AccountData record;
        std::string error = STALE_ERROR;
        ASSERT_TRUE(account::create_account_for_email(
            ROOT, name_case.email, PASSWORD, CREATED_AT, &record, &error))
            << error;
        EXPECT_EQ(error, "");
        EXPECT_EQ(record.account_name, name_case.name);
        EXPECT_EQ(record_text(stored(name_case.name)), record_text(record));
    }
}

TEST_F(AccountRules, NumberedNamesRunOutAfterNineHundredAndNinetyNine)
{
    account_index::set_enabled(true);
    account::AccountData filler;
    for (int number = 0; number < 999; ++number) {
        std::string suffix;
        if (number > 0) {
            suffix = std::to_string(number);
        }
        filler.account_name = "acct" + suffix;
        filler.normalized_email = "filler" + std::to_string(number) + "@example.com";
        ASSERT_TRUE(account::write_account_file(ROOT, filler));
    }

    account::AccountData record;
    std::string error;
    ASSERT_TRUE(account::create_account_for_email(
        ROOT, "ab@example.com", PASSWORD, CREATED_AT, &record, &error))
        << error;
    EXPECT_EQ(record.account_name, "acct999");

    record = make_untouched_record();
    EXPECT_FALSE(account::create_account_for_email(
        ROOT, "cd@example.com", PASSWORD, CREATED_AT, &record, &error));
    EXPECT_EQ(error, "Unable to allocate a unique account record for that email address.");
    EXPECT_EQ(record_text(record), record_text(make_untouched_record()));
}

TEST_F(AccountRules, LoggingInToAnUnknownAccountLooksLikeAWrongPassword)
{
    create();
    const std::string failed = "Account authentication failed.";
    std::string error;
    account::AccountData record = make_untouched_record();

    EXPECT_FALSE(account::authenticate_account(ROOT, "ab", PASSWORD, &record, &error));
    EXPECT_EQ(error, "Account name Account names must be at least 3 characters long.");
    EXPECT_FALSE(account::authenticate_account(ROOT, "nobody", PASSWORD, &record, &error));
    EXPECT_EQ(error, failed);
    error.clear();
    EXPECT_FALSE(account::authenticate_account(ROOT, ACCOUNT_NAME, NEW_PASSWORD, &record, &error));
    EXPECT_EQ(error, failed);

    EXPECT_FALSE(
        account::authenticate_account_by_email(ROOT, "player", PASSWORD, &record, &error));
    EXPECT_EQ(error, "Email addresses must contain text before and after '@'.");
    EXPECT_FALSE(account::authenticate_account_by_email(
        ROOT, "nobody@example.com", PASSWORD, &record, &error));
    EXPECT_EQ(error, failed);
    error.clear();
    EXPECT_FALSE(account::authenticate_account_by_email(
        ROOT, EMAIL, NEW_PASSWORD, &record, &error));
    EXPECT_EQ(error, failed);
    EXPECT_EQ(record_text(record), record_text(make_untouched_record()));
}

TEST_F(AccountRules, AFailedLoginRecordsAPrintableHostOfAtMostFortyNineCharacters)
{
    create();
    struct HostCase {
        // The host name as it arrived.
        std::string host;
        // The host name stored.
        std::string expected;
    };
    const std::vector<HostCase> cases = {
        { "host.example.com", "host.example.com" },
        { " a ~b ", " a ~b " },
        { std::string(48, 'h'), std::string(48, 'h') },
        { std::string(49, 'h'), std::string(49, 'h') },
        { std::string(50, 'h'), std::string(49, 'h') },
        { std::string(60, '\n') + "kept", "kept" },
        { "a\x1f"
          "b\x7f"
          "c\x80"
          "d\xff",
            "abcd" },
        { "\x1b\x7f", "" },
        { "", "" },
    };
    int count = 0;
    for (const HostCase& host_case : cases) {
        ++count;
        std::string error = STALE_ERROR;
        EXPECT_TRUE(account::record_account_login_failure(
            ROOT, " PLAYER@Example.com", host_case.host, SENT_AT + count, &error));
        EXPECT_EQ(error, "");
        const account::AccountData record = stored();
        EXPECT_EQ(record.failed_login_count, count);
        EXPECT_EQ(record.failed_login_last_at, SENT_AT + count);
        EXPECT_EQ(record.failed_login_last_host, host_case.expected);
        EXPECT_EQ(record.updated_at, CREATED_AT);
    }
}

TEST_F(AccountRules, AFailedLoginIsIgnoredForAnAddressNobodyHasAndReportedIfItCannotBeStored)
{
    for (const std::string email : { "not an address", "nobody@example.com" }) {
        std::string error = STALE_ERROR;
        EXPECT_TRUE(
            account::record_account_login_failure(ROOT, email, "host", SENT_AT, &error));
        EXPECT_EQ(error, "");
    }
    EXPECT_FALSE(path_exists(ROOT + "/accounts"));

    create();
    block_account_writes();
    std::string error;
    EXPECT_FALSE(account::record_account_login_failure(ROOT, EMAIL, "host", SENT_AT, &error));
    EXPECT_EQ(error, blocked_write_error());
    EXPECT_EQ(stored().failed_login_count, 0);
}

TEST_F(AccountRules, ClearingLoginFailuresWritesOnlyWhenThereIsSomethingToClear)
{
    create();
    block_account_writes();
    std::string error = STALE_ERROR;
    EXPECT_TRUE(account::clear_account_login_failures(ROOT, ACCOUNT_NAME, &error));
    EXPECT_EQ(error, "");

    std::error_code remove_error;
    std::filesystem::remove(account_directory() + "/account.json.tmp", remove_error);
    ASSERT_FALSE(remove_error);
    ASSERT_TRUE(account::record_account_login_failure(ROOT, EMAIL, "host", SENT_AT, &error));
    block_account_writes();
    EXPECT_FALSE(account::clear_account_login_failures(ROOT, ACCOUNT_NAME, &error));
    EXPECT_EQ(error, blocked_write_error());
    EXPECT_EQ(stored().failed_login_count, 1);
}

TEST_F(AccountRules, ClearingLoginFailuresClearsALoneTimeOrHost)
{
    for (const bool only_the_host : { false, true }) {
        std::string name = "time-only";
        if (only_the_host) {
            name = "host-only";
        }
        SCOPED_TRACE(name);
        account::AccountData record = create(name, name + "@example.com");
        const std::string without_failures = record_text(record);
        if (only_the_host) {
            record.failed_login_last_host = "host";
        } else {
            record.failed_login_last_at = SENT_AT;
        }
        store(record);

        std::string error = STALE_ERROR;
        EXPECT_TRUE(account::clear_account_login_failures(ROOT, name, &error));
        EXPECT_EQ(error, "");
        EXPECT_EQ(record_text(stored(name)), without_failures);
    }
}

// The start-of-reset and start-of-verification tests stop at the record write, which comes before
// the mail.
TEST_F(AccountRules, AResetCodeIsIssuedAgainSixtySecondsAfterTheLastOne)
{
    create();
    long deadline = 0;
    std::string error;
    const std::string before_first = record_text(stored());

    // A reset that was never sent holds no cooldown, even at a clock of 30.
    block_account_writes();
    EXPECT_FALSE(account::start_password_reset(ROOT, EMAIL, 30, &deadline, &error));
    EXPECT_EQ(error, blocked_write_error());
    EXPECT_EQ(deadline, 930);
    EXPECT_EQ(record_text(stored()), before_first);

    std::error_code remove_error;
    std::filesystem::remove(account_directory() + "/account.json.tmp", remove_error);
    ASSERT_FALSE(remove_error);
    store_reset_code();
    const std::string before = record_text(stored());
    block_account_writes();
    EXPECT_TRUE(account::start_password_reset(ROOT, EMAIL, SENT_AT + 59, &deadline, &error));
    EXPECT_EQ(error, "");
    EXPECT_EQ(deadline, SENT_AT + 59 + 900);
    EXPECT_FALSE(account::start_password_reset(ROOT, EMAIL, SENT_AT + 60, &deadline, &error));
    EXPECT_EQ(error, blocked_write_error());
    EXPECT_EQ(deadline, SENT_AT + 60 + 900);
    EXPECT_FALSE(account::start_password_reset(ROOT, EMAIL, SENT_AT + 60, nullptr, &error));
    EXPECT_EQ(record_text(stored()), before);
}

TEST_F(AccountRules, AResetForAMalformedAddressLooksLikeSuccess)
{
    long deadline = 0;
    std::string error = STALE_ERROR;
    EXPECT_TRUE(account::start_password_reset(ROOT, "nobody", SENT_AT, &deadline, &error));
    EXPECT_EQ(error, "");
    EXPECT_EQ(deadline, EXPIRES_AT);
    EXPECT_FALSE(path_exists(ROOT + "/accounts"));
}

TEST_F(AccountRules, AResetCodeWorksThroughItsLastSecondWithOrWithoutPadding)
{
    create();
    const std::string code = store_reset_code();
    const std::string before = record_text(stored());

    std::string error = STALE_ERROR;
    EXPECT_TRUE(account::verify_password_reset_code(
        ROOT, " PLAYER@example.com", " \t" + code + "\r\n", EXPIRES_AT, &error));
    EXPECT_EQ(error, "");
    // Neither a late code nor a late wrong code costs an attempt.
    for (const std::string& typed_code : { code, wrong_code_for(code) }) {
        EXPECT_FALSE(account::verify_password_reset_code(
            ROOT, EMAIL, typed_code, EXPIRES_AT + 1, &error));
        EXPECT_EQ(error, "That reset code has expired.");
    }
    EXPECT_EQ(record_text(stored()), before);
}

TEST_F(AccountRules, AResetCodeMayStandBetweenVerticalTabsAndFormFeeds)
{
    create();
    const std::string code = store_reset_code();
    for (const std::string& padding : { std::string("\v"), std::string("\f"), std::string("\f \v") }) {
        std::string error = STALE_ERROR;
        EXPECT_TRUE(account::verify_password_reset_code(
            ROOT, EMAIL, padding + code + padding, SENT_AT, &error));
        EXPECT_EQ(error, "");
    }
    std::string error;
    EXPECT_TRUE(account::complete_password_reset(
        ROOT, EMAIL, "\v" + code + "\f", NEW_PASSWORD, SENT_AT, nullptr, &error))
        << error;
}

TEST_F(AccountRules, AResetCodeIsInvalidWhereNoCodeIsPending)
{
    create();
    const std::string before = record_text(stored());
    for (const std::string& email : { std::string("nobody"), std::string("nobody@example.com"), EMAIL }) {
        std::string error;
        EXPECT_FALSE(
            account::verify_password_reset_code(ROOT, email, "123456", SENT_AT, &error));
        EXPECT_EQ(error, "That reset code is invalid.") << email;
    }
    EXPECT_EQ(record_text(stored()), before);
}

TEST_F(AccountRules, TheFifthWrongResetCodeWithdrawsTheCodeAndEveryAttemptIsStored)
{
    create();
    const std::string code = store_reset_code();
    const std::vector<std::string> wrong_codes
        = { wrong_code_for(code), "", " \t", code + "0", wrong_code_for(code) };
    std::string error;
    for (int attempt = 1; attempt <= 5; ++attempt) {
        EXPECT_FALSE(account::verify_password_reset_code(
            ROOT, EMAIL, wrong_codes[attempt - 1], SENT_AT + attempt, &error));
        std::string expected_error = "That reset code is invalid.";
        long expected_deadline = EXPIRES_AT;
        if (attempt == 5) {
            expected_error = "Too many invalid reset codes.";
            expected_deadline = 0;
        }
        EXPECT_EQ(error, expected_error);
        const account::AccountData record = stored();
        EXPECT_EQ(record.password_reset_attempt_count, attempt);
        EXPECT_EQ(record.updated_at, SENT_AT + attempt);
        EXPECT_EQ(record.password_reset_code_hash.empty(), attempt == 5);
        EXPECT_EQ(record.password_reset_code_expires_at, expected_deadline);
        EXPECT_EQ(record.password_reset_code_sent_at, SENT_AT);
    }

    EXPECT_FALSE(
        account::verify_password_reset_code(ROOT, EMAIL, code, SENT_AT + 6, &error));
    EXPECT_EQ(error, "That reset code is invalid.");
    EXPECT_EQ(stored().password_reset_attempt_count, 5);
}

TEST_F(AccountRules, AWrongResetCodeIsRefusedEvenWhenTheAttemptCannotBeStored)
{
    create();
    const std::string code = store_reset_code();
    const std::string before = record_text(stored());
    block_account_writes();
    std::string error;
    EXPECT_FALSE(account::verify_password_reset_code(
        ROOT, EMAIL, wrong_code_for(code), SENT_AT, &error));
    EXPECT_EQ(error, "That reset code is invalid.");
    EXPECT_EQ(record_text(stored()), before);
}

TEST_F(AccountRules, CompletingAResetVerifiesAnUnverifiedAccountOnly)
{
    for (bool already_verified : { false, true }) {
        std::string name = "unverified";
        std::string expected_verifier = "forgot-password";
        long expected_verified_at = EXPIRES_AT;
        if (already_verified) {
            name = "verified";
            expected_verifier = "Verifier";
            expected_verified_at = CREATED_AT + 1;
        }
        SCOPED_TRACE(name);
        const std::string email = name + "@example.com";
        account::AccountData record = create(name, email);
        if (already_verified) {
            account::verify_email(&record, "Verifier", CREATED_AT + 1);
        }
        account::AccountData code_source;
        std::string code;
        ASSERT_TRUE(
            account::prepare_email_verification_code(&code_source, SENT_AT, &code));
        record.password_reset_code_hash = code_source.verification_code_hash;
        record.password_reset_code_sent_at = SENT_AT;
        record.password_reset_code_expires_at = EXPIRES_AT;
        record.password_reset_attempt_count = 2;
        record.failed_login_count = 3;
        record.failed_login_last_at = SENT_AT;
        record.failed_login_last_host = "host";
        store(record);

        account::AccountData completed;
        std::string error = STALE_ERROR;
        ASSERT_TRUE(account::complete_password_reset(
            ROOT, email, code, NEW_PASSWORD, EXPIRES_AT, &completed, &error))
            << error;
        EXPECT_EQ(error, "");
        EXPECT_EQ(record_text(stored(name)), record_text(completed));
        EXPECT_TRUE(completed.email_verified);
        EXPECT_EQ(completed.email_verified_by, expected_verifier);
        EXPECT_EQ(completed.email_verified_at, expected_verified_at);
        EXPECT_EQ(completed.password_reset_by, "forgot-password");
        EXPECT_EQ(completed.password_reset_at, EXPIRES_AT);
        EXPECT_EQ(completed.updated_at, EXPIRES_AT);
        EXPECT_EQ(completed.password_reset_code_hash, "");
        EXPECT_EQ(completed.password_reset_code_sent_at, 0);
        EXPECT_EQ(completed.password_reset_code_expires_at, 0);
        EXPECT_EQ(completed.password_reset_attempt_count, 0);
        EXPECT_EQ(completed.failed_login_count, 0);
        EXPECT_EQ(completed.failed_login_last_at, 0);
        EXPECT_EQ(completed.failed_login_last_host, "");
        EXPECT_TRUE(account::verify_password(NEW_PASSWORD, completed.password_hash));
    }
}

TEST_F(AccountRules, ARefusedNewPasswordOrFailedWriteKeepsTheResetCode)
{
    create();
    const std::string code = store_reset_code();
    const std::string before = record_text(stored());
    account::AccountData record = make_untouched_record();
    std::string error;
    EXPECT_FALSE(account::complete_password_reset(
        ROOT, EMAIL, code, "abcdefg1", SENT_AT, &record, &error));
    EXPECT_EQ(error, "Passwords must include at least one uppercase letter.");
    EXPECT_EQ(record_text(stored()), before);

    block_account_writes();
    EXPECT_FALSE(account::complete_password_reset(
        ROOT, EMAIL, code, NEW_PASSWORD, SENT_AT, &record, &error));
    EXPECT_EQ(error, blocked_write_error());
    EXPECT_EQ(record_text(stored()), before);
    EXPECT_EQ(record_text(record), record_text(make_untouched_record()));
}

TEST_F(AccountRules, AVerificationCodeIsIssuedAgainSixtySecondsAfterTheLastOne)
{
    create();
    store_verification_code();
    const std::string before = record_text(stored());
    block_account_writes();

    struct CooldownCase {
        // Seconds since the last code was sent.
        long elapsed;
        // The message given.
        std::string error;
    };
    const std::vector<CooldownCase> cases = {
        { -5, "Please wait 65 seconds before requesting another verification code." },
        { 0, "Please wait 60 seconds before requesting another verification code." },
        { 59, "Please wait 1 seconds before requesting another verification code." },
        { 60, blocked_write_error() },
    };
    for (const CooldownCase& cooldown : cases) {
        account::AccountData record = make_untouched_record();
        std::string error;
        EXPECT_FALSE(account::start_email_verification(
            ROOT, ACCOUNT_NAME, SENT_AT + cooldown.elapsed, &record, &error));
        EXPECT_EQ(error, cooldown.error);
        EXPECT_EQ(record_text(record), record_text(make_untouched_record()));
    }
    EXPECT_EQ(record_text(stored()), before);
}

TEST_F(AccountRules, CompletingVerificationStoresTheVerifiedRecord)
{
    create();
    const std::string code = store_verification_code();
    account::AccountData record;
    std::string error = STALE_ERROR;
    ASSERT_TRUE(account::complete_email_verification(
        ROOT, ACCOUNT_NAME, code, "email-code", EXPIRES_AT, &record, &error));
    EXPECT_EQ(error, "");
    EXPECT_TRUE(record.email_verified);
    EXPECT_EQ(record.email_verified_by, "email-code");
    EXPECT_EQ(record.email_verified_at, EXPIRES_AT);
    EXPECT_EQ(record.verification_code_hash, "");
    EXPECT_EQ(record.updated_at, EXPIRES_AT);
    EXPECT_EQ(record_text(stored()), record_text(record));
}

TEST_F(AccountRules, AFailedVerificationStoresOnlyAWrongCode)
{
    create();
    account::AccountData record = make_untouched_record();
    std::string error;
    EXPECT_FALSE(account::complete_email_verification(
        ROOT, ACCOUNT_NAME, "123456", "email-code", SENT_AT, &record, &error));
    EXPECT_EQ(error, "No email verification code is currently pending.");

    const std::string code = store_verification_code();
    const std::string before = record_text(stored());
    EXPECT_FALSE(account::complete_email_verification(
        ROOT, ACCOUNT_NAME, code, "email-code", EXPIRES_AT + 1, &record, &error));
    EXPECT_EQ(error, "That verification code has expired.");
    EXPECT_FALSE(account::complete_email_verification(
        ROOT, ACCOUNT_NAME, " ", "email-code", SENT_AT, &record, &error));
    EXPECT_EQ(error, "Verification code must not be empty.");
    EXPECT_EQ(record_text(stored()), before);

    for (int attempt = 1; attempt <= 5; ++attempt) {
        EXPECT_FALSE(account::complete_email_verification(ROOT, ACCOUNT_NAME,
            wrong_code_for(code), "email-code", SENT_AT + attempt, &record, &error));
        EXPECT_EQ(stored().verification_attempt_count, attempt);
        EXPECT_EQ(stored().verification_last_attempt_at, SENT_AT + attempt);
        EXPECT_EQ(stored().updated_at, SENT_AT + attempt);
    }
    EXPECT_EQ(error,
        "Too many invalid verification attempts. Please request a new verification code.");
    EXPECT_EQ(stored().verification_code_hash, "");
    EXPECT_EQ(stored().verification_code_expires_at, 0);
    EXPECT_FALSE(stored().email_verified);
    EXPECT_EQ(record_text(record), record_text(make_untouched_record()));
}

TEST_F(AccountRules, AVerificationThatCannotBeStoredReportsTheWriteFailure)
{
    create();
    const std::string code = store_verification_code();
    const std::string before = record_text(stored());
    block_account_writes();
    for (const std::string& typed_code : { code, wrong_code_for(code) }) {
        account::AccountData record = make_untouched_record();
        std::string error;
        EXPECT_FALSE(account::complete_email_verification(
            ROOT, ACCOUNT_NAME, typed_code, "email-code", SENT_AT, &record, &error));
        EXPECT_EQ(error, blocked_write_error());
        EXPECT_EQ(record_text(record), record_text(make_untouched_record()));
    }
    EXPECT_EQ(record_text(stored()), before);
}

TEST_F(AccountRules, EveryCallByAccountNameRefusesABadNameAndAMissingRecord)
{
    create();
    const std::vector<AccountCall> calls = calls_by_account_name();
    for (const AccountCall& call : calls) {
        SCOPED_TRACE(call.label);
        account::AccountData record = make_untouched_record();
        std::string error;
        EXPECT_FALSE(call.run("../x", &record, &error));
        EXPECT_EQ(error,
            "Account name Account names may only contain letters, numbers, '-' and '_'.");
        EXPECT_FALSE(call.run("Nobody", &record, &error));
        EXPECT_EQ(error,
            "Failed to open account file for account 'nobody': " + missing_error_text());
        EXPECT_EQ(record_text(record), record_text(make_untouched_record()));
    }
}

TEST_F(AccountRules, EveryCallByAccountNameReportsAFailedWriteAndStoresNothing)
{
    account::AccountData prepared = create();
    std::string code;
    ASSERT_TRUE(account::prepare_email_verification_code(&prepared, CREATED_AT, &code));
    prepared.failed_login_count = 1;
    ASSERT_TRUE(account::add_character_to_account(&prepared, "aragorn"));
    store(prepared);
    write_character_files("aragorn");
    const std::string before = record_text(stored());
    block_account_writes();

    const std::vector<AccountCall> calls = calls_by_account_name();
    for (const AccountCall& call : calls) {
        // These two are refused before the write: the character is linked and has no legacy file.
        if (call.label == "admin_link_character"
            || call.label == "admin_link_and_migrate_character") {
            continue;
        }
        // A code sent at CREATED_AT has expired by SENT_AT, so nothing would be written.
        if (call.label == "complete_email_verification") {
            continue;
        }
        SCOPED_TRACE(call.label);
        account::AccountData record = make_untouched_record();
        std::string error;
        EXPECT_FALSE(call.run(ACCOUNT_NAME, &record, &error));
        EXPECT_EQ(error, blocked_write_error());
        EXPECT_EQ(record_text(record), record_text(make_untouched_record()));
        EXPECT_EQ(record_text(stored()), before);
        expect_character_files("aragorn");
        EXPECT_FALSE(path_exists(character_file("strider")));
    }
}

TEST_F(AccountRules, AdministratorChangesStoreWhoMadeThemAndWhen)
{
    create();
    account::AccountData record;
    std::string error = STALE_ERROR;

    ASSERT_TRUE(account::admin_block_account(
        ROOT, ACCOUNT_NAME, "Warden", "spam", SENT_AT, &record, &error));
    EXPECT_EQ(error, "");
    EXPECT_EQ(record_text(stored()), record_text(record));
    EXPECT_TRUE(record.blocked);
    EXPECT_EQ(record.blocked_by, "Warden");
    EXPECT_EQ(record.block_reason, "spam");
    EXPECT_EQ(record.blocked_at, SENT_AT);
    EXPECT_EQ(record.updated_at, SENT_AT);

    ASSERT_TRUE(account::admin_unblock_account(
        ROOT, ACCOUNT_NAME, SENT_AT + 1, &record, &error));
    EXPECT_EQ(record_text(stored()), record_text(record));
    EXPECT_FALSE(record.blocked);
    EXPECT_EQ(record.blocked_by, "");
    EXPECT_EQ(record.block_reason, "");
    EXPECT_EQ(record.blocked_at, 0);
    EXPECT_EQ(record.updated_at, SENT_AT + 1);

    ASSERT_TRUE(account::admin_verify_email(
        ROOT, ACCOUNT_NAME, "Verifier", SENT_AT + 2, &record, &error));
    EXPECT_EQ(record_text(stored()), record_text(record));
    EXPECT_TRUE(record.email_verified);
    EXPECT_EQ(record.email_verified_by, "Verifier");
    EXPECT_EQ(record.email_verified_at, SENT_AT + 2);
    EXPECT_EQ(record.updated_at, SENT_AT + 2);

    ASSERT_TRUE(account::admin_unverify_email(
        ROOT, ACCOUNT_NAME, SENT_AT + 3, &record, &error));
    EXPECT_EQ(record_text(stored()), record_text(record));
    EXPECT_FALSE(record.email_verified);
    EXPECT_EQ(record.email_verified_by, "");
    EXPECT_EQ(record.email_verified_at, 0);
    EXPECT_EQ(record.updated_at, SENT_AT + 3);

    ASSERT_TRUE(account::admin_reset_password(
        ROOT, ACCOUNT_NAME, NEW_PASSWORD, "Keeper", SENT_AT + 4, &record, &error));
    EXPECT_EQ(record_text(stored()), record_text(record));
    EXPECT_EQ(record.password_reset_by, "Keeper");
    EXPECT_EQ(record.password_reset_at, SENT_AT + 4);
    EXPECT_EQ(record.updated_at, SENT_AT + 4);
    EXPECT_TRUE(account::verify_password(NEW_PASSWORD, record.password_hash));

    EXPECT_FALSE(account::admin_reset_password(
        ROOT, ACCOUNT_NAME, "Abcdefgh", "Other", SENT_AT + 5, &record, &error));
    EXPECT_EQ(error, "Passwords must include at least one number.");
    EXPECT_EQ(record_text(stored()), record_text(record));

    ASSERT_TRUE(account::admin_link_character(
        ROOT, ACCOUNT_NAME, " Aragorn ", SENT_AT + 6, &record, &error));
    EXPECT_EQ(record_text(stored()), record_text(record));
    EXPECT_EQ(record.characters, (std::vector<std::string> { "aragorn" }));
    EXPECT_EQ(record.updated_at, SENT_AT + 6);
}

TEST_F(AccountRules, LinkingRefusesACharacterAnotherAccountOwns)
{
    create();
    create("beta-admin", "beta@example.com");
    std::string error;
    ASSERT_TRUE(
        account::admin_link_character(ROOT, "beta-admin", "aragorn", SENT_AT, nullptr, &error));
    const std::string before = record_text(stored());

    account::AccountData record = make_untouched_record();
    EXPECT_FALSE(account::admin_link_character(
        ROOT, ACCOUNT_NAME, "ARAGORN", SENT_AT, &record, &error));
    EXPECT_EQ(error, "Character is already linked to account 'beta-admin'.");
    error.clear();
    EXPECT_FALSE(account::admin_link_and_migrate_character(
        ROOT, ACCOUNT_NAME, "ARAGORN", SENT_AT, &record, nullptr, &error));
    EXPECT_EQ(error, "Character is already linked to account 'beta-admin'.");

    const std::string unsafe = "Character names may only contain letters, numbers, '-' and '_'.";
    EXPECT_FALSE(
        account::admin_link_character(ROOT, ACCOUNT_NAME, "../x", SENT_AT, &record, &error));
    EXPECT_EQ(error, unsafe);
    error.clear();
    EXPECT_FALSE(account::admin_link_and_migrate_character(
        ROOT, ACCOUNT_NAME, "../x", SENT_AT, &record, nullptr, &error));
    EXPECT_EQ(error, unsafe);

    // Two owners already: nobody else may link the character until that is repaired.
    account::AccountData other = create("gamma-admin", "gamma@example.com");
    ASSERT_TRUE(account::add_character_to_account(&other, "aragorn"));
    store(other);
    EXPECT_FALSE(
        account::admin_link_character(ROOT, ACCOUNT_NAME, "aragorn", SENT_AT, &record, &error));
    EXPECT_EQ(error, "Multiple account records claim that linked character.");
    error.clear();
    EXPECT_FALSE(account::admin_link_and_migrate_character(
        ROOT, ACCOUNT_NAME, "aragorn", SENT_AT, &record, nullptr, &error));
    EXPECT_EQ(error, "Multiple account records claim that linked character.");
    EXPECT_EQ(record_text(record), record_text(make_untouched_record()));
    EXPECT_EQ(record_text(stored()), before);
}

TEST_F(AccountRules, FindingAnOwnerGivesTheSameAnswersWithAndWithoutTheIndex)
{
    create_with_characters({ "aragorn" });
    for (bool index_enabled : { false, true }) {
        SCOPED_TRACE("account index enabled: " + std::to_string(index_enabled));
        account_index::set_enabled(index_enabled);
        std::string owner = "kept";
        std::string error;
        EXPECT_FALSE(account::find_linked_character_owner_account(ROOT, " ", &owner, &error));
        EXPECT_EQ(error, "Character names must not be empty.");
        EXPECT_EQ(owner, "kept");
        EXPECT_FALSE(
            account::find_linked_character_owner_account(ROOT, "aragorn", nullptr, &error));
        EXPECT_EQ(error, "Owner-account output parameter must not be null.");
        EXPECT_TRUE(
            account::find_linked_character_owner_account(ROOT, " ARAGORN ", &owner, &error));
        EXPECT_EQ(error, "");
        EXPECT_EQ(owner, ACCOUNT_NAME);
        EXPECT_TRUE(
            account::find_linked_character_owner_account(ROOT, "legolas", &owner, &error));
        EXPECT_EQ(error, "");
        EXPECT_EQ(owner, "");
    }
}

TEST_F(AccountRules, DeletingACharacterToleratesMissingFilesAndKeepsTheOthers)
{
    create_with_characters({ "aragorn", "legolas", "gimli" });
    write_character_files("aragorn");
    write_character_files("gimli");
    write_file(character_file("legolas"), "character data");

    for (const std::string name : { "Legolas", "gimli" }) {
        account::AccountData record;
        std::string error = STALE_ERROR;
        ASSERT_TRUE(account::admin_delete_linked_character(
            ROOT, ACCOUNT_NAME, name, SENT_AT, &record, &error))
            << error;
        EXPECT_EQ(error, "");
        EXPECT_EQ(record.updated_at, SENT_AT);
        EXPECT_EQ(record_text(stored()), record_text(record));
    }
    const account::AccountData record = stored();
    EXPECT_EQ(record.characters, (std::vector<std::string> { "aragorn" }));
    ASSERT_EQ(record.character_links.size(), 1u);
    EXPECT_EQ(record.character_links[0].character_name, "aragorn");
    expect_character_files("aragorn");
    EXPECT_FALSE(path_exists(character_file("legolas")));
    EXPECT_FALSE(path_exists(character_file("gimli")));
    EXPECT_FALSE(path_exists(object_file("gimli")));
    EXPECT_FALSE(path_exists(exploits_file("gimli")));
    EXPECT_FALSE(path_exists(character_file("gimli") + ".delete-pending"));
}

TEST_F(AccountRules, DeletingRefusesACharacterTheAccountDoesNotHave)
{
    create_with_characters({ "aragorn" });
    const std::string before = record_text(stored());
    std::string error;
    EXPECT_FALSE(account::admin_delete_linked_character(
        ROOT, ACCOUNT_NAME, "legolas", SENT_AT, nullptr, &error));
    EXPECT_EQ(error, "Character is not linked to this account.");
    EXPECT_FALSE(account::admin_delete_linked_character(
        ROOT, ACCOUNT_NAME, "", SENT_AT, nullptr, &error));
    EXPECT_EQ(error, "Character names must not be empty.");
    EXPECT_EQ(record_text(stored()), before);
}

TEST_F(AccountRules, AStoredPathOutsideTheAccountStopsDeletionAndRenaming)
{
    const account::AccountData original = create_with_characters({ "aragorn" });
    write_character_files("aragorn");
    using Link = account::AccountData::CharacterLinkReference;
    struct PathCase {
        // The link field that holds the wrong path.
        std::string Link::* field;
        // The message given.
        std::string error;
    };
    const std::vector<PathCase> cases = {
        { &Link::character_path,
            "Stored character path did not match the expected account-owned character filename." },
        { &Link::object_path,
            "Stored object path did not match the expected account-owned object filename." },
        { &Link::exploits_path,
            "Stored exploits path did not match the expected account-owned exploits filename." },
    };
    for (const PathCase& path_case : cases) {
        account::AccountData altered = original;
        altered.character_links[0].*(path_case.field) = "../elsewhere.json";
        // write_account_file would repair some of these paths.
        write_file(account_directory() + "/account.json", record_text(altered));
        std::string error;
        EXPECT_FALSE(account::admin_delete_linked_character(
            ROOT, ACCOUNT_NAME, "aragorn", SENT_AT, nullptr, &error));
        EXPECT_EQ(error, path_case.error);
        error.clear();
        EXPECT_FALSE(account::admin_rename_linked_character(
            ROOT, ACCOUNT_NAME, "aragorn", "strider", SENT_AT, nullptr, &error));
        EXPECT_EQ(error, path_case.error);
        expect_character_files("aragorn");
    }
}

TEST_F(AccountRules, ADeletionThatCannotSetAFileAsideRestoresTheOthers)
{
    create_with_characters({ "aragorn" });
    write_character_files("aragorn");
    const std::string before = record_text(stored());
    // A directory with something in it cannot be removed to make room for the staged file.
    make_directory(exploits_file("aragorn") + ".delete-pending/occupied");

    testing::internal::CaptureStderr();
    std::string error;
    const bool deleted = account::admin_delete_linked_character(
        ROOT, ACCOUNT_NAME, "aragorn", SENT_AT, nullptr, &error);
    const std::string log = testing::internal::GetCapturedStderr();

    EXPECT_FALSE(deleted);
    EXPECT_EQ(error,
        "Failed to prepare staged removal for account exploits file '" + exploits_file("aragorn")
            + "': " + std::make_error_code(std::errc::directory_not_empty).message());
    expect_character_files("aragorn");
    EXPECT_EQ(record_text(stored()), before);
    // Bug: the restore also tries the file that was never set aside, and logs that it failed.
    EXPECT_EQ(log,
        "SYSERR: Failed to restore staged account deletion path '" + exploits_file("aragorn")
            + "': " + std::make_error_code(std::errc::not_a_directory).message() + "\n");
}

TEST_F(AccountRules, RenamingRewritesTheLinkRowAndSkipsMissingOptionalFiles)
{
    create_with_characters({ "legolas", "aragorn", "gimli" });
    write_file(character_file("aragorn"), "character data");

    account::AccountData record;
    std::string error = STALE_ERROR;
    ASSERT_TRUE(account::admin_rename_linked_character(
        ROOT, ACCOUNT_NAME, " Aragorn", "Strider ", SENT_AT, &record, &error))
        << error;
    EXPECT_EQ(error, "");
    EXPECT_EQ(record_text(stored()), record_text(record));
    EXPECT_EQ(record.updated_at, SENT_AT);
    EXPECT_EQ(record.characters, (std::vector<std::string> { "legolas", "strider", "gimli" }));
    ASSERT_EQ(record.character_links.size(), 3u);
    for (std::size_t index = 0; index < record.characters.size(); ++index) {
        const std::string& name = record.characters[index];
        EXPECT_EQ(record.character_links[index].character_name, name);
        EXPECT_EQ(record.character_links[index].character_path, name + ".character.json");
        EXPECT_EQ(record.character_links[index].object_path, name + ".objects.json");
        EXPECT_EQ(record.character_links[index].exploits_path, name + ".exploits.json");
    }
    EXPECT_EQ(read_file(character_file("strider")), "character data");
    EXPECT_FALSE(path_exists(character_file("aragorn")));
    EXPECT_FALSE(path_exists(object_file("strider")));
    EXPECT_FALSE(path_exists(exploits_file("strider")));
}

TEST_F(AccountRules, ARefusedRenameChangesNothing)
{
    create_with_characters({ "aragorn", "legolas", "gimli" });
    write_character_files("aragorn");
    const std::string before = record_text(stored());
    struct RenameCase {
        // The name the character has.
        std::string from;
        // The name asked for.
        std::string into;
        // The message given.
        std::string error;
    };
    const std::vector<RenameCase> cases = {
        { "aragorn", " ARAGORN ", "The new character name is the same as the old one." },
        { "boromir", "strider", "Character is not linked to this account." },
        { "aragorn", "Legolas", "This account already has a character named 'legolas'." },
        { "", "strider", "Character names must not be empty." },
        { "aragorn", "pi",
            "New character name Account names must be at least 3 characters long." },
        { "aragorn", "../strider",
            "New character name Account names may only contain letters, numbers, '-' and '_'." },
        { "gimli", "strider",
            "Refusing to rename: the account character file '" + character_file("gimli")
                + "' is not there." },
    };
    for (const RenameCase& rename_case : cases) {
        account::AccountData record = make_untouched_record();
        std::string error;
        EXPECT_FALSE(account::admin_rename_linked_character(ROOT, ACCOUNT_NAME,
            rename_case.from, rename_case.into, SENT_AT, &record, &error));
        EXPECT_EQ(error, rename_case.error);
        EXPECT_EQ(record_text(record), record_text(make_untouched_record()));
    }

    struct Destination {
        // The file in the way of the new name.
        std::string path;
        // What the message calls that file.
        std::string label;
    };
    const std::vector<Destination> destinations = {
        { character_file("strider"), "account character file" },
        { object_file("strider"), "account object file" },
        { exploits_file("strider"), "account exploits file" },
    };
    for (const Destination& destination : destinations) {
        write_file(destination.path, "in the way");
        std::string error;
        EXPECT_FALSE(account::admin_rename_linked_character(
            ROOT, ACCOUNT_NAME, "aragorn", "strider", SENT_AT, nullptr, &error));
        EXPECT_EQ(error,
            "Refusing to rename: a " + destination.label + " already exists at '"
                + destination.path + "'.");
        EXPECT_EQ(read_file(destination.path), "in the way");
        std::error_code remove_error;
        std::filesystem::remove(destination.path, remove_error);
        ASSERT_FALSE(remove_error);
    }
    expect_character_files("aragorn");
    EXPECT_EQ(record_text(stored()), before);
}

TEST_F(AccountRules, ACharacterCanBeRenamedToANameAnotherAccountOwns)
{
    create_with_characters({ "aragorn" });
    write_character_files("aragorn");
    create("beta-admin", "beta@example.com");
    std::string error;
    ASSERT_TRUE(
        account::admin_link_character(ROOT, "beta-admin", "strider", SENT_AT, nullptr, &error));

    // Bug: only this account's own names are checked, so both accounts now claim the character.
    EXPECT_TRUE(account::admin_rename_linked_character(
        ROOT, ACCOUNT_NAME, "aragorn", "strider", SENT_AT, nullptr, &error));
    EXPECT_EQ(error, "");
    std::string owner;
    EXPECT_FALSE(account::find_linked_character_owner_account(ROOT, "strider", &owner, &error));
    EXPECT_EQ(error, "Multiple account records claim that linked character.");
}

TEST_F(AccountRosterRules, TheFilterUsesTheRacialCoefficientPenalties)
{
    // The square-root table holds 1000 at 100 and 900 at 81, the Uruk mage penalty apart.
    add("behind", { RACE_URUK, 100, 82 });
    add("level", { RACE_URUK, 100, 81 });
    add("ahead", { RACE_URUK, 100, 80 });
    add("human", { RACE_HUMAN, 100, 99 });
    // An Orc's coefficients all shrink by a third, which never changes their order: the closest
    // two table steps stay apart.
    add("orcmage", { RACE_ORC, 170, 169 });
    add("orcfighter", { RACE_ORC, 169, 170 });
    add("orcboth", { RACE_ORC, 100, 100 });

    EXPECT_EQ(names(account::RosterSort::Account, account::RosterFilter::Mage),
        (std::vector<std::string> { "level", "ahead", "human", "orcmage", "orcboth" }));
    EXPECT_EQ(names(account::RosterSort::Account, account::RosterFilter::Warrior),
        (std::vector<std::string> { "behind", "level", "orcfighter", "orcboth" }));
}

TEST_F(AccountRosterRules, EveryRaceBelongsToASide)
{
    // Numbers 7 to 10 and 19 name no race; they fall to Evil like any other number.
    for (int race = 0; race <= RACE_TROLL; ++race) {
        SCOPED_TRACE(race);
        std::string side = "Evil";
        if (race == RACE_GOD) {
            side = "Gods";
        } else if (race <= RACE_BEORNING) {
            side = "Good";
        } else if (race == RACE_MAGUS || race == RACE_HARADRIM) {
            side = "Third Side";
        }

        record.characters.clear();
        add("someone", { race, 0, 0 });
        const std::string prompt = account::format_account_character_prompt(
            ROOT, record, account::RosterSort::Side, account::RosterFilter::None);
        const std::size_t header = prompt.find("-- ");
        ASSERT_NE(header, std::string::npos);
        EXPECT_EQ(prompt.substr(header, prompt.find("\n\r", header) - header),
            "-- " + side + " --");
    }
}

TEST_F(AccountRosterRules, TheThirdSideIsListedLastAndLongNamesAreCut)
{
    add("zadok", { RACE_HARADRIM, 0, 0 });
    add("sauron", { RACE_MAGUS, 0, 0 });
    add("ugluk", { RACE_ORC, 0, 0 });
    add("abcdefghijklmno", { RACE_BEORNING, 0, 0 });
    const std::string prompt = account::format_account_character_prompt(
        ROOT, record, account::RosterSort::Side, account::RosterFilter::None);
    const std::size_t start = prompt.find("-- Good --");
    ASSERT_NE(start, std::string::npos);
    const std::string expected = "-- Good --\n\r"
                                 "1) [ 10 Beo] Abcdefghijkl\n\r\n\r"
                                 "-- Evil --\n\r"
                                 "2) [ 10 Orc] Ugluk       \n\r\n\r"
                                 "-- Third Side --\n\r"
                                 "3) [ 10 Lhu] Sauron      4) [ 10 Har] Zadok       \n\r\n\r"
                                 "4 characters displayed.\n\r";
    EXPECT_EQ(prompt.substr(start, expected.size()), expected);
}

TEST_F(AccountRosterRules, NamesAreOrderedIgnoringCase)
{
    add("bilbo", { RACE_HOBBIT, 0, 0 });
    add("Zed", { RACE_HOBBIT, 0, 0 });
    add("aragorn", { RACE_HOBBIT, 0, 0 });
    add("Celeborn", { RACE_HOBBIT, 0, 0 });
    const std::vector<std::string> expected = { "aragorn", "bilbo", "Celeborn", "Zed" };
    EXPECT_EQ(names(account::RosterSort::Name, account::RosterFilter::None), expected);
    EXPECT_EQ(names(account::RosterSort::Side, account::RosterFilter::None), expected);
}

TEST(AccountRosterSortRules, SortsAreStoredByTheirLowercaseNames)
{
    struct SortCase {
        // The sort.
        account::RosterSort sort;
        // The text stored for it.
        std::string text;
    };
    const std::vector<SortCase> cases = {
        { account::RosterSort::Account, "" },
        { account::RosterSort::Name, "name" },
        { account::RosterSort::Level, "level" },
        { account::RosterSort::Race, "race" },
        { account::RosterSort::Side, "side" },
    };
    for (const SortCase& sort_case : cases) {
        EXPECT_EQ(account::roster_sort_to_string(sort_case.sort), sort_case.text);
        // Starts as another sort, so that the call has to set it.
        account::RosterSort parsed = account::RosterSort::Side;
        if (sort_case.sort == account::RosterSort::Side) {
            parsed = account::RosterSort::Account;
        }
        EXPECT_TRUE(account::roster_sort_from_string(sort_case.text, &parsed));
        EXPECT_EQ(parsed, sort_case.sort);
    }
    EXPECT_STREQ(account::roster_sort_to_string(static_cast<account::RosterSort>(99)), "");

    for (const std::string text : { "Name", "SIDE", " level", "race ", "account" }) {
        account::RosterSort parsed = account::RosterSort::Race;
        EXPECT_FALSE(account::roster_sort_from_string(text, &parsed)) << text;
        EXPECT_EQ(parsed, account::RosterSort::Race);
    }
}
