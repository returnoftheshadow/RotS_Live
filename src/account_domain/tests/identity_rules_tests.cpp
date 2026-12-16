#include "rots/account_domain/identity_rules.h"
#include "rots/persistence_codec/identity.h"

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
    const auto too_short = IdentityError::ACCOUNT_NAME_TOO_SHORT;
    const auto too_long = IdentityError::ACCOUNT_NAME_TOO_LONG;
    const auto unsupported = IdentityError::ACCOUNT_NAME_UNSUPPORTED_CHARACTER;
    expect_rule(check_account_name,
        { { "", too_short }, { "  ab  ", too_short }, { "abc", { } }, { "\tA_1-\n", { } },
            { std::string(20, 'a'), { } }, { " " + std::string(20, 'A') + " ", { } },
            { std::string(21, 'a'), too_long }, { std::string(21, '/'), too_long },
            { "a.b", unsupported }, { "a b", unsupported }, { "abc\x80", unsupported } });
}

TEST(AccountDomainIdentity, CharacterNamesMayBeASingleLetter)
{
    const auto too_long = IdentityError::CHARACTER_NAME_TOO_LONG;
    const auto unsupported = IdentityError::CHARACTER_NAME_UNSUPPORTED_CHARACTER;
    expect_rule(check_character_name,
        { { " \t", IdentityError::CHARACTER_NAME_EMPTY }, { "a", { } }, { " Pi ", { } },
            { std::string(20, 'a'), { } }, { std::string(21, 'a'), too_long },
            { "../pi", unsupported }, { "pi pi", unsupported } });
}

TEST(AccountDomainIdentity, EmailAddressesReportTheFirstRuleTheyBreak)
{
    const auto too_long = IdentityError::EMAIL_TOO_LONG;
    const auto incomplete = IdentityError::EMAIL_INCOMPLETE;
    const auto whitespace = IdentityError::EMAIL_WHITESPACE_OR_CONTROL;
    const auto recipients = IdentityError::EMAIL_SEVERAL_RECIPIENTS;
    const auto domain = IdentityError::EMAIL_DOMAIN_WITHOUT_DOT;
    const auto edge = IdentityError::EMAIL_DOT_AT_EDGE;
    const auto repeated = IdentityError::EMAIL_REPEATED_DOT;
    const auto unsupported = IdentityError::EMAIL_UNSUPPORTED_CHARACTER;
    expect_rule(check_email,
        { { " Player@Example.COM\n", { } }, { "a_b%c+d-e.f1@mail-1.example.com", { } },
            { std::string(88, 'a') + "@example.com", { } },
            { std::string(89, 'a') + "@example.com", too_long },
            { std::string(101, 'a'), too_long }, { std::string(101, ' '), incomplete },
            { "", incomplete }, { "player", incomplete }, { "@example.com", incomplete },
            { "player@", incomplete }, { "a b@example.com,c@d.e", whitespace },
            { std::string("pla\0yer@example.com", 19), whitespace },
            { "player\x7f@example.com", whitespace }, { "player@example;", recipients },
            { "player@example.com,a@b.c", recipients }, { ".player@localhost", domain },
            { ".pla..yer@example.com", edge }, { "player.@example.com", edge },
            { "player@.example.com", edge }, { "player@example.com.", edge },
            { "pla/..yer@example.com", repeated }, { "player@example..com", repeated },
            { "pla,yer@example.com", unsupported }, { "player@exam_ple.com", unsupported },
            { "player@other@example.com", unsupported },
            { "player\xe9@example.com", unsupported } });
}

// An address or name that passes here but not there would be accepted and then fail to be stored.
TEST(AccountDomainIdentity, TheStorageCodecAcceptsTheSameAddressesAndNames)
{
    namespace codec = rots::persistence_codec;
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
        EXPECT_EQ(codec::normalize(address), key);
        EXPECT_EQ(codec::valid_email(key), !check_email(address))
            << "address: \"" << address << '"';
    }

    for (const std::string& name : names) {
        const std::string key = normalize_identity(name);
        EXPECT_EQ(codec::valid_name(key), !check_character_name(name)) << "name: \"" << name << '"';
        const bool long_enough = key.size() >= MIN_ACCOUNT_NAME_LENGTH;
        EXPECT_EQ(codec::valid_name(key) && long_enough, !check_account_name(name))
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
