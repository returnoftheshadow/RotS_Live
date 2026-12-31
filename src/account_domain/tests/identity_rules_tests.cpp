#include "rots/account_domain/identity_rules.h"
#include "rots/storage_keys/identity.h"

#include <gtest/gtest.h>

#include <optional>
#include <set>
#include <string>
#include <vector>

namespace {
using namespace rots::account_domain;

// Text given to an identity rule and the refusal expected.
struct RuleCase {
    std::string text; // The text given to the rule.
    std::optional<IdentityError> refusal; // Nothing when the rule accepts the text.
};

using Rule = std::optional<IdentityError> (*)(std::string_view);

// Checks that rule returns the expected refusal for every case.
void expect_rule(Rule rule, const std::vector<RuleCase>& cases)
{
    for (const RuleCase& rule_case : cases) {
        EXPECT_EQ(rule(rule_case.text), rule_case.refusal) << "text: \"" << rule_case.text << '"';
    }
}

TEST(AccountDomainIdentity, EveryRefusalHasItsOwnSentence)
{
    // One refusal and how it reads.
    struct Wording {
        IdentityError error; // The broken rule.
        std::string_view text; // The exact sentence shown.
    };
    const std::vector<Wording> wordings {
        { IdentityError::ACCOUNT_NAME_TOO_SHORT,
            "Account names must be at least 3 characters long." },
        { IdentityError::ACCOUNT_NAME_TOO_LONG, "Account names must be 20 characters or fewer." },
        { IdentityError::ACCOUNT_NAME_UNSUPPORTED_CHARACTER,
            "Account names may only contain letters, numbers, '-' and '_'." },
        { IdentityError::CHARACTER_NAME_EMPTY, "Character names must not be empty." },
        { IdentityError::CHARACTER_NAME_TOO_LONG,
            "Character names must be 20 characters or fewer." },
        { IdentityError::CHARACTER_NAME_UNSUPPORTED_CHARACTER,
            "Character names may only contain letters, numbers, '-' and '_'." },
        { IdentityError::EMAIL_TOO_LONG, "Email addresses must be 100 characters or fewer." },
        { IdentityError::EMAIL_INCOMPLETE,
            "Email addresses must contain text before and after '@'." },
        { IdentityError::EMAIL_WHITESPACE_OR_CONTROL,
            "Email addresses may not contain whitespace or control characters." },
        { IdentityError::EMAIL_SEVERAL_RECIPIENTS,
            "Email addresses must contain exactly one recipient address." },
        { IdentityError::EMAIL_DOMAIN_WITHOUT_DOT,
            "Email addresses must include a domain like 'example.com'." },
        { IdentityError::EMAIL_DOT_AT_EDGE,
            "Email addresses may not start or end a section with '.'." },
        { IdentityError::EMAIL_REPEATED_DOT, "Email addresses may not contain repeated '.'." },
        { IdentityError::EMAIL_UNSUPPORTED_CHARACTER,
            "Email addresses contain unsupported characters." },
        { IdentityError::PASSWORD_TOO_SHORT, "Passwords must be at least 8 characters long." },
        { IdentityError::PASSWORD_WITHOUT_UPPERCASE,
            "Passwords must include at least one uppercase letter." },
        { IdentityError::PASSWORD_WITHOUT_LOWERCASE,
            "Passwords must include at least one lowercase letter." },
        { IdentityError::PASSWORD_WITHOUT_NUMBER, "Passwords must include at least one number." },
    };
    std::set<std::string_view> sentences;
    for (const Wording& wording : wordings) {
        EXPECT_EQ(describe(wording.error), wording.text);
        sentences.insert(wording.text);
    }
    EXPECT_EQ(sentences.size(), 18u);
}

TEST(AccountDomainIdentity, NormalizingTrimsWhitespaceAndLowersCase)
{
    EXPECT_EQ(normalize_identity("\t Player@Example.COM\r\n"), "player@example.com");
    EXPECT_EQ(normalize_identity(" two  Words "), "two  words");
    EXPECT_EQ(normalize_identity(" \v\f"), "");
    EXPECT_EQ(normalize_identity(""), "");
}

TEST(AccountDomainIdentity, AccountNamesHaveThreeToTwentySafeCharacters)
{
    constexpr IdentityError TOO_SHORT = IdentityError::ACCOUNT_NAME_TOO_SHORT;
    constexpr IdentityError TOO_LONG = IdentityError::ACCOUNT_NAME_TOO_LONG;
    constexpr IdentityError UNSUPPORTED = IdentityError::ACCOUNT_NAME_UNSUPPORTED_CHARACTER;
    expect_rule(check_account_name,
        { { "", TOO_SHORT }, { "  ab  ", TOO_SHORT }, { "abc", { } }, { "\tA_1-\n", { } },
            { std::string(20, 'a'), { } }, { " " + std::string(20, 'A') + " ", { } },
            { std::string(21, 'a'), TOO_LONG }, { std::string(21, '/'), TOO_LONG },
            { "a.b", UNSUPPORTED }, { "a b", UNSUPPORTED }, { "abc\x80", UNSUPPORTED } });
}

TEST(AccountDomainIdentity, CharacterNamesMayBeASingleLetter)
{
    constexpr IdentityError TOO_LONG = IdentityError::CHARACTER_NAME_TOO_LONG;
    constexpr IdentityError UNSUPPORTED = IdentityError::CHARACTER_NAME_UNSUPPORTED_CHARACTER;
    expect_rule(check_character_name,
        { { " \t", IdentityError::CHARACTER_NAME_EMPTY }, { "a", { } }, { " Pi ", { } },
            { std::string(20, 'a'), { } }, { std::string(21, 'a'), TOO_LONG },
            { "../pi", UNSUPPORTED }, { "pi pi", UNSUPPORTED } });
}

TEST(AccountDomainIdentity, EmailAddressesReportTheFirstRuleTheyBreak)
{
    constexpr IdentityError TOO_LONG = IdentityError::EMAIL_TOO_LONG;
    constexpr IdentityError INCOMPLETE = IdentityError::EMAIL_INCOMPLETE;
    constexpr IdentityError WHITESPACE = IdentityError::EMAIL_WHITESPACE_OR_CONTROL;
    constexpr IdentityError RECIPIENTS = IdentityError::EMAIL_SEVERAL_RECIPIENTS;
    constexpr IdentityError DOMAIN_WITHOUT_DOT = IdentityError::EMAIL_DOMAIN_WITHOUT_DOT;
    constexpr IdentityError EDGE = IdentityError::EMAIL_DOT_AT_EDGE;
    constexpr IdentityError REPEATED = IdentityError::EMAIL_REPEATED_DOT;
    constexpr IdentityError UNSUPPORTED = IdentityError::EMAIL_UNSUPPORTED_CHARACTER;
    expect_rule(check_email,
        { { " Player@Example.COM\n", { } }, { "a_b%c+d-e.f1@mail-1.example.com", { } },
            { std::string(88, 'a') + "@example.com", { } },
            { std::string(89, 'a') + "@example.com", TOO_LONG },
            { std::string(101, 'a'), TOO_LONG }, { std::string(101, ' '), INCOMPLETE },
            { "", INCOMPLETE }, { "player", INCOMPLETE }, { "@example.com", INCOMPLETE },
            { "player@", INCOMPLETE }, { "a b@example.com,c@d.e", WHITESPACE },
            { std::string("pla\0yer@example.com", 19), WHITESPACE },
            { "player\x7f@example.com", WHITESPACE }, { "player@example;", RECIPIENTS },
            { "player@example.com,a@b.c", RECIPIENTS }, { ".player@localhost", DOMAIN_WITHOUT_DOT },
            { ".pla..yer@example.com", EDGE }, { "player.@example.com", EDGE },
            { "player@.example.com", EDGE }, { "player@example.com.", EDGE },
            { "pla/..yer@example.com", REPEATED }, { "player@example..com", REPEATED },
            { "pla,yer@example.com", UNSUPPORTED }, { "player@exam_ple.com", UNSUPPORTED },
            { "player@other@example.com", UNSUPPORTED },
            { "player\xe9@example.com", UNSUPPORTED } });
}

// An address or name that passes here but not there would be accepted and then fail to be stored.
TEST(AccountDomainIdentity, StoredKeysAcceptTheSameAddressesAndNames)
{
    namespace keys = rots::storage_keys;
    const std::string longest_address = std::string(88, 'a') + "@example.com";
    std::vector<std::string> addresses { "", "player", "player@", "@example.com", "@", "a@b.c",
        longest_address, "a" + longest_address, "player@example", "player@example.com.",
        "player@.example.com", ".player@example.com", "player.@example.com",
        "pla..yer@example.com", "player@example..com", "player@other@example.com",
        "player@example.com,a@b.c", "player@example.com;", "a b@example.com" };
    std::vector<std::string> names { "", "a", "ab", "abc", "a_b-1", "-_-", std::string(20, 'a'),
        std::string(21, 'a'), "pi pi", "../pi" };
    // Every byte in each part of an address and inside a name.
    for (int byte = 0; byte < 256; ++byte) {
        const std::string character(1, static_cast<char>(byte));
        addresses.push_back("pla" + character + "yer@example.com");
        addresses.push_back("player@exam" + character + "ple.com");
        names.push_back("pla" + character + "yer");
    }

    for (const std::string& address : addresses) {
        const std::string key = normalize_identity(address);
        EXPECT_EQ(keys::normalize(address), key);
        EXPECT_EQ(keys::valid_email(key), !check_email(address))
            << "address: \"" << address << '"';
    }

    for (const std::string& name : names) {
        const std::string key = normalize_identity(name);
        EXPECT_EQ(keys::valid_name(key), !check_character_name(name)) << "name: \"" << name << '"';
        const bool long_enough = key.size() >= MIN_ACCOUNT_NAME_LENGTH;
        EXPECT_EQ(keys::valid_name(key) && long_enough, !check_account_name(name))
            << "name: \"" << name << '"';
    }
}

TEST(AccountDomainIdentity, PasswordsReportTheFirstRuleTheyBreakAndAreNotTrimmed)
{
    expect_rule(check_password,
        { { "Abcde12", IdentityError::PASSWORD_TOO_SHORT }, { "Abcdef12", { } },
            { " Abcde1 ", { } }, { "!!!!!!!!", IdentityError::PASSWORD_WITHOUT_UPPERCASE },
            { "ABCDEFGH", IdentityError::PASSWORD_WITHOUT_LOWERCASE },
            { "Abcdefgh", IdentityError::PASSWORD_WITHOUT_NUMBER },
            { "\xc9"
              "abcdef1",
                IdentityError::PASSWORD_WITHOUT_UPPERCASE } });
}

TEST(AccountDomainIdentity, AccountNamesComeFromTheLocalPartOfTheAddress)
{
    EXPECT_EQ(account_name_candidate("a.b+c_d-e@example.com", 0), "abc_d-e");
    EXPECT_EQ(account_name_candidate("player@example.com", -1), "player");
    EXPECT_EQ(account_name_candidate("player@example.com", 1), "player1");
    EXPECT_EQ(account_name_candidate("a.b@example.com", 0), "acct");
    EXPECT_EQ(account_name_candidate("a.b@example.com", 999), "acct999");
    EXPECT_EQ(account_name_candidate("noseparator", 0), "noseparator");

    const std::string long_local(30, 'x');
    EXPECT_EQ(account_name_candidate(long_local + "@example.com", 0), std::string(20, 'x'));
    EXPECT_EQ(account_name_candidate(long_local + "@example.com", 12), std::string(18, 'x') + "12");
}

TEST(AccountDomainIdentity, LoginHostsKeepFortyNinePrintableCharacters)
{
    EXPECT_EQ(printable_login_host("\x1b[2Jhost \x7f\xe9~\n"), "[2Jhost ~");
    EXPECT_EQ(printable_login_host(std::string(49, 'h')), std::string(49, 'h'));
    EXPECT_EQ(printable_login_host("\n" + std::string(49, 'h') + "z"), std::string(49, 'h'));
    EXPECT_EQ(printable_login_host(""), "");
}
} // namespace
