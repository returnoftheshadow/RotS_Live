// Runs the same account operations through the server's account:: functions and through
// rots::account_domain::AccountService, each on its own files, and compares the saved records.

#include "../account_management.h"
#include "rots/account_domain/account_service.h"
#include "rots/diagnostic_log/diagnostic_logger.h"
#include "rots/persistence_codec/player_codec.h"
#include "rots/storage_fs/atomic_file_store.h"
#include "rots/storage_fs/player_files.h"
#include "server_mail_command.h"
#include "temporary_working_directory.h"

#include <gtest/gtest.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace {

namespace domain = rots::account_domain;
namespace storage = rots::storage_fs;
using domain::AccountError;

// The server's storage root: the fixture's temporary working directory.
const std::string ROOT = ".";
const std::string EMAIL = "Play.er@Example.com";
const std::string PASSWORD = "ValidPass1";
const std::string NEW_PASSWORD = "Different2";
// Where the server's mail command leaves the latest mail.
const std::string MAIL_FILE = "mail.txt";
// Mail commands for ServerMailCommand: one keeps the mail in MAIL_FILE, one fails. Both are POSIX
// programs, because the server runs its mail command as a process.
const std::string ACCEPTS_MAIL = "dd of=" + MAIL_FILE + " status=none";
// Drain the pipe before refusing delivery so the server always observes the exit status.
const std::string REFUSES_MAIL = "sh -c 'cat >" + MAIL_FILE + " && exit 1'";
constexpr long CREATED_AT = 1700001000;

// Hashes "abc" to "hash:abc". The server's salted hashes cannot be reproduced, so hashes are
// compared by what they accept.
class PlainHasher final : public domain::PasswordHasher {
public:
    std::optional<domain::HashedSecret> hash(std::string_view secret) override
    {
        return domain::HashedSecret { "hash:" + std::string(secret), "salt" };
    }

    bool matches(std::string_view secret, std::string_view stored_hash) override
    {
        return stored_hash == "hash:" + std::string(secret);
    }
};

// Always hands out the same code.
class FixedCodes final : public domain::SecretSource {
public:
    std::optional<std::string> six_digit_code() override { return "654321"; }
};

// Keeps the latest mail in the form the server gives its mail command.
class LatestMail final : public domain::EmailDelivery {
public:
    bool send(std::string_view recipient, std::string_view subject, std::string_view body) override
    {
        text = "To: ";
        text.append(recipient).append("\nFrom: RotS Account Verification <noreply@rotsmud.org>\n");
        text.append("Subject: ").append(subject).append("\n\n").append(body).append("\n");
        return !broken;
    }

    std::string text; // The message as delivered, with its headers.
    bool broken = false; // Makes the mail system refuse.
};

// Discards the file store's diagnostics.
class QuietLogger final : public rots::diagnostic_log::DiagnosticLogger {
public:
    void log(rots::diagnostic_log::Severity, std::string_view) noexcept override { }
};

std::string read_file(const std::string& path)
{
    std::ifstream input(path, std::ios::binary);
    return { std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>() };
}

// Returns the physical path of a new directory for the service's files.
std::filesystem::path make_service_root()
{
    std::error_code error;
    std::filesystem::create_directory("service", error);
    EXPECT_FALSE(error) << error.message();
    const std::filesystem::path root = std::filesystem::canonical("service", error);
    EXPECT_FALSE(error) << error.message();
    return root;
}

// Returns the six digits that follow label in mail.
std::string code_in(const std::string& mail, const std::string& label)
{
    const std::size_t found = mail.find(label);
    if (found == std::string::npos) {
        ADD_FAILURE() << "no \"" << label << "\" in the mail: " << mail;
        return "000000";
    }
    return mail.substr(found + label.size(), 6);
}

// Replaces a secret with "set", or leaves it empty, so that differently salted ones compare equal.
void hide(std::string& in_out_secret)
{
    if (!in_out_secret.empty()) {
        in_out_secret = "set";
    }
}

void hide_secrets(account::AccountData& in_out_record)
{
    hide(in_out_record.password_hash);
    hide(in_out_record.password_salt);
    hide(in_out_record.verification_code_hash);
    hide(in_out_record.password_reset_code_hash);
}

// Returns why the service refused, or nothing when it succeeded.
template <class Value>
std::optional<AccountError> error_of(const domain::AccountResult<Value>& result)
{
    if (result) {
        return std::nullopt;
    }
    return *result.error();
}

// Registers EMAIL on both sides. Tests then change both accounts alike and compare them.
class AccountServiceParity : public testing::Test {
protected:
    void SetUp() override
    {
        std::string error;
        ASSERT_TRUE(account::create_account_for_email(
            ROOT, EMAIL, PASSWORD, CREATED_AT, &server_account, &error))
            << error;
        ASSERT_TRUE(service.register_account(EMAIL, PASSWORD, CREATED_AT));
    }

    // Reads the account back on both sides and expects every saved field to agree. The server's
    // own reader and writer handle both, because the two lay out their JSON differently.
    void expect_same_records()
    {
        account::AccountData server_record;
        std::string error;
        ASSERT_TRUE(
            account::read_account_file(ROOT, server_account.account_name, &server_record, &error))
            << error;
        const rots::storage_ports::StoreResult<rots::persistence_dto::AccountRecord> loaded = files.load_by_email(server_account.normalized_email);
        ASSERT_TRUE(loaded);
        const rots::persistence_codec::Result<std::string> service_json = rots::persistence_codec::encode_account(*loaded.value());
        ASSERT_TRUE(service_json);
        account::AccountData service_record;
        ASSERT_TRUE(
            account::deserialize_account_from_json(*service_json.value(), &service_record, &error))
            << error;

        hide_secrets(server_record);
        hide_secrets(service_record);
        EXPECT_EQ(account::serialize_account_to_json(service_record),
            account::serialize_account_to_json(server_record));
    }

    // Expects both sides to accept this password.
    void expect_password(const std::string& password)
    {
        account::AccountData server_record;
        ASSERT_TRUE(account::read_account_file(ROOT, server_account.account_name, &server_record));
        const rots::storage_ports::StoreResult<rots::persistence_dto::AccountRecord> loaded = files.load_by_email(server_account.normalized_email);
        ASSERT_TRUE(loaded);
        EXPECT_TRUE(account::verify_password(password, server_record.password_hash));
        EXPECT_TRUE(hasher.matches(password, loaded.value()->password_hash));
    }

    // Expects the server to refuse with text, and the service with error.
    void expect_refusal(bool server_result, const std::string& text,
        std::optional<AccountError> service_error, AccountError expected_error)
    {
        EXPECT_FALSE(server_result);
        EXPECT_EQ(server_error, text);
        EXPECT_EQ(service_error, expected_error);
    }

    // Signs in to the server's account; a refusal leaves its message in server_error.
    bool server_signs_in(const std::string& password)
    {
        return account::authenticate_account_by_email(
            ROOT, EMAIL, password, nullptr, &server_error);
    }

    // Signs in to the service's account. Returns why it refused, or nothing when it succeeded.
    std::optional<AccountError> service_signs_in(const std::string& password)
    {
        return error_of(service.authenticate(EMAIL, password));
    }

    // The working directory every server path is relative to. It outlives the stores below.
    rots_tests::TemporaryWorkingDirectory working_directory;
    // Writes the server's mail to MAIL_FILE.
    rots_tests::ServerMailCommand mail_command { ACCEPTS_MAIL };
    QuietLogger logger; // The file store needs one.
    storage::AtomicFileStore store { make_service_root(), logger }; // The service's files.
    storage::PlayerFiles files { store }; // Reads and writes the service's accounts.
    PlainHasher hasher; // The service's hashes.
    FixedCodes codes; // The service's mailed codes.
    LatestMail mail; // The service's latest mail.
    domain::AccountService service { { files, store, hasher, codes, mail } }; // Under test.
    account::AccountData server_account; // The registered account, for its normalized keys.
    std::string server_error; // Message of the latest server call.
};

TEST(ServerMailCommand, TheEarlierCommandIsRestoredWhenTheScopeEnds)
{
    const rots_tests::ServerMailCommand outer("outer");
    {
        rots_tests::ServerMailCommand inner("inner");
        EXPECT_STREQ(std::getenv("ROTS_SENDMAIL_COMMAND"), "inner");
        inner.set("replaced");
        EXPECT_STREQ(std::getenv("ROTS_SENDMAIL_COMMAND"), "replaced");
    }
    EXPECT_STREQ(std::getenv("ROTS_SENDMAIL_COMMAND"), "outer");
}

TEST_F(AccountServiceParity, RegistrationSavesTheSameRecordAndNumbersTheSameNames)
{
    EXPECT_EQ(server_account.account_name, "player");
    expect_same_records();
    expect_password(PASSWORD);

    for (const std::string address :
        { "player@one.example", "pl.ayer@two.example", "a.b@example.com", "c@example.com" }) {
        SCOPED_TRACE(address);
        account::AccountData created;
        ASSERT_TRUE(account::create_account_for_email(
            ROOT, address, PASSWORD, CREATED_AT, &created, &server_error))
            << server_error;
        const domain::AccountResult<rots::persistence_dto::AccountRecord> registered = service.register_account(address, PASSWORD, CREATED_AT);
        ASSERT_TRUE(registered);
        EXPECT_EQ(registered.value()->account_name, created.account_name);
    }
}

TEST_F(AccountServiceParity, RegistrationRefusesTheSameRequests)
{
    const auto server_registers
        = [this](const std::string& email, const std::string& password) -> bool {
        return account::create_account_for_email(
            ROOT, email, password, CREATED_AT, nullptr, &server_error);
    };
    const auto service_registers = [this](const std::string& email,
                                       const std::string& password) -> std::optional<AccountError> {
        return error_of(service.register_account(email, password, CREATED_AT));
    };
    expect_refusal(server_registers("player", PASSWORD),
        "Email addresses must contain text before and after '@'.",
        service_registers("player", PASSWORD), AccountError::INVALID_INPUT);
    expect_refusal(server_registers("play.er@example.com", "short"),
        "An account already exists for that email address.",
        service_registers("play.er@example.com", "short"), AccountError::ALREADY_EXISTS);
    expect_refusal(server_registers("other@example.com", "short"),
        "Passwords must be at least 8 characters long.",
        service_registers("other@example.com", "short"), AccountError::INVALID_INPUT);
    expect_same_records();
}

TEST_F(AccountServiceParity, VerificationByMailedCodeSavesTheSameRecords)
{
    const long sent_at = CREATED_AT + 100;
    const std::string& name = server_account.account_name;
    ASSERT_TRUE(account::start_email_verification(ROOT, name, sent_at, nullptr, &server_error))
        << server_error;
    ASSERT_TRUE(service.start_verification(EMAIL, sent_at));
    expect_same_records();

    const std::string server_mail = read_file(MAIL_FILE);
    const std::string server_code = code_in(server_mail, "Verification code: ");
    const std::string service_code = code_in(mail.text, "Verification code: ");
    std::string expected_mail = mail.text;
    expected_mail.replace(expected_mail.find(service_code), 6, server_code);
    EXPECT_EQ(server_mail, expected_mail);

    expect_refusal(
        account::start_email_verification(ROOT, name, sent_at + 59, nullptr, &server_error),
        "Please wait 1 seconds before requesting another verification code.",
        error_of(service.start_verification(EMAIL, sent_at + 59)), AccountError::RESEND_TOO_SOON);
    const domain::AccountResult<std::int64_t> wait = service.verification_resend_wait(EMAIL, sent_at + 59);
    ASSERT_TRUE(wait);
    EXPECT_EQ(*wait.value(), 1) << "the server's message gives the same wait";

    const auto server_confirms = [&](const std::string& code, long now) -> bool {
        return account::complete_email_verification(
            ROOT, name, code, "email-code", now, nullptr, &server_error);
    };
    const auto service_confirms
        = [&](const std::string& code, long now) -> std::optional<AccountError> {
        return error_of(service.confirm_verification(EMAIL, code, "email-code", now));
    };
    expect_refusal(server_confirms("wrong", sent_at + 5), "That verification code is invalid.",
        service_confirms("wrong", sent_at + 5), AccountError::CODE_INVALID);
    expect_same_records();
    expect_refusal(server_confirms(" ", sent_at + 6), "Verification code must not be empty.",
        service_confirms(" ", sent_at + 6), AccountError::INVALID_INPUT);
    expect_refusal(server_confirms(server_code, sent_at + 901),
        "That verification code has expired.", service_confirms(service_code, sent_at + 901),
        AccountError::CODE_EXPIRED);
    expect_same_records();

    EXPECT_TRUE(server_confirms(" " + server_code, sent_at + 900)) << server_error;
    EXPECT_EQ(service_confirms(" " + service_code, sent_at + 900), std::nullopt);
    expect_same_records();

    // Nothing more to do, and nothing more to mail.
    mail.text.clear();
    EXPECT_TRUE(account::start_email_verification(ROOT, name, sent_at + 901, nullptr, nullptr));
    EXPECT_TRUE(service.start_verification(EMAIL, sent_at + 901));
    EXPECT_TRUE(server_confirms("anything", sent_at + 902));
    EXPECT_EQ(service_confirms("anything", sent_at + 902), std::nullopt);
    EXPECT_EQ(read_file(MAIL_FILE), server_mail);
    EXPECT_EQ(mail.text, "");
    expect_same_records();
}

TEST_F(AccountServiceParity, FiveWrongVerificationCodesWithdrawTheCode)
{
    const std::string& name = server_account.account_name;
    const auto server_confirms = [&](long now) -> bool {
        return account::complete_email_verification(
            ROOT, name, "wrong", "email-code", now, nullptr, &server_error);
    };
    const auto service_confirms = [&](long now) -> std::optional<AccountError> {
        return error_of(service.confirm_verification(EMAIL, "wrong", "email-code", now));
    };
    const std::string no_code = "No email verification code is currently pending.";
    expect_refusal(server_confirms(CREATED_AT), no_code, service_confirms(CREATED_AT),
        AccountError::NO_CODE_PENDING);

    ASSERT_TRUE(account::start_email_verification(ROOT, name, CREATED_AT, nullptr, &server_error));
    ASSERT_TRUE(service.start_verification(EMAIL, CREATED_AT));
    for (int attempt = 1; attempt <= 4; ++attempt) {
        const long now = CREATED_AT + attempt;
        expect_refusal(server_confirms(now), "That verification code is invalid.",
            service_confirms(now), AccountError::CODE_INVALID);
    }
    expect_refusal(server_confirms(CREATED_AT + 5),
        "Too many invalid verification attempts. Please request a new verification code.",
        service_confirms(CREATED_AT + 5), AccountError::CODE_EXHAUSTED);
    expect_same_records();
    expect_refusal(server_confirms(CREATED_AT + 6), no_code, service_confirms(CREATED_AT + 6),
        AccountError::NO_CODE_PENDING);
    expect_same_records();
}

TEST_F(AccountServiceParity, ACodeWhoseMailIsRefusedStaysStored)
{
    mail_command.set(REFUSES_MAIL);
    mail.broken = true;
    const std::string refused = "sendmail reported a delivery failure with exit code 1.";
    expect_refusal(account::start_email_verification(
                       ROOT, server_account.account_name, CREATED_AT, nullptr, &server_error),
        refused, error_of(service.start_verification(EMAIL, CREATED_AT)),
        AccountError::DELIVERY_FAILED);
    EXPECT_NE(read_file(MAIL_FILE).find("you can ignore this email."), std::string::npos);
    expect_refusal(account::start_password_reset(ROOT, EMAIL, CREATED_AT, nullptr, &server_error),
        refused, error_of(service.start_password_reset(EMAIL, CREATED_AT)),
        AccountError::DELIVERY_FAILED);
    EXPECT_NE(read_file(MAIL_FILE).find("not been changed."), std::string::npos);
    expect_same_records();
}

TEST_F(AccountServiceParity, PasswordResetSavesTheSameRecords)
{
    const long sent_at = CREATED_AT + 100;
    const auto expect_same_answer = [&](const std::string& email, long now) -> void {
        SCOPED_TRACE(email);
        long server_deadline = 0;
        EXPECT_TRUE(
            account::start_password_reset(ROOT, email, now, &server_deadline, &server_error))
            << server_error;
        const domain::AccountResult<std::int64_t> answered = service.start_password_reset(email, now);
        ASSERT_TRUE(answered);
        EXPECT_EQ(*answered.value(), server_deadline);
        EXPECT_EQ(server_deadline, now + 900);
    };
    ASSERT_TRUE(account::record_account_login_failure(ROOT, EMAIL, "bad\nhost", sent_at - 1));
    ASSERT_TRUE(service.record_login_failure(EMAIL, "bad\nhost", sent_at - 1));
    expect_same_answer(EMAIL, sent_at);
    expect_same_records();
    const std::string server_mail = read_file(MAIL_FILE);
    const std::string server_code = code_in(server_mail, "Password reset code: ");
    const std::string service_code = code_in(mail.text, "Password reset code: ");
    std::string expected_mail = mail.text;
    expected_mail.replace(expected_mail.find(service_code), 6, server_code);
    EXPECT_EQ(server_mail, expected_mail);

    expect_same_answer(EMAIL, sent_at + 59);
    expect_same_answer("unknown@example.com", sent_at + 59);
    expect_same_answer("malformed", sent_at + 59);
    EXPECT_EQ(read_file(MAIL_FILE), server_mail);
    expect_same_records();

    const auto server_completes
        = [&](const std::string& code, const std::string& password) -> bool {
        return account::complete_password_reset(
            ROOT, EMAIL, code, password, sent_at + 900, nullptr, &server_error);
    };
    const auto service_completes
        = [&](const std::string& code, const std::string& password) -> std::optional<AccountError> {
        return error_of(service.complete_password_reset(EMAIL, code, password, sent_at + 900));
    };
    EXPECT_TRUE(account::verify_password_reset_code(ROOT, EMAIL, server_code, sent_at + 1));
    EXPECT_TRUE(service.check_reset_code(EMAIL, service_code, sent_at + 1));
    expect_refusal(server_completes("", "short"), "That reset code is invalid.",
        service_completes("", "short"), AccountError::CODE_INVALID);
    expect_same_records();
    expect_refusal(server_completes(server_code, "short"),
        "Passwords must be at least 8 characters long.", service_completes(service_code, "short"),
        AccountError::INVALID_INPUT);
    expect_refusal(
        account::verify_password_reset_code(ROOT, EMAIL, server_code, sent_at + 901, &server_error),
        "That reset code has expired.",
        error_of(service.check_reset_code(EMAIL, service_code, sent_at + 901)),
        AccountError::CODE_EXPIRED);
    expect_same_records();

    EXPECT_TRUE(server_completes(server_code, NEW_PASSWORD)) << server_error;
    EXPECT_EQ(service_completes(service_code, NEW_PASSWORD), std::nullopt);
    expect_same_records();
    expect_password(NEW_PASSWORD);
    EXPECT_TRUE(server_signs_in(NEW_PASSWORD));
    EXPECT_EQ(service_signs_in(NEW_PASSWORD), std::nullopt);
}

TEST_F(AccountServiceParity, FiveWrongResetCodesWithdrawTheCode)
{
    ASSERT_TRUE(account::start_password_reset(ROOT, EMAIL, CREATED_AT, nullptr));
    ASSERT_TRUE(service.start_password_reset(EMAIL, CREATED_AT));
    const auto server_checks = [&](const std::string& email, long now) -> bool {
        return account::verify_password_reset_code(ROOT, email, "wrong", now, &server_error);
    };
    const auto service_checks
        = [&](const std::string& email, long now) -> std::optional<AccountError> {
        return error_of(service.check_reset_code(email, "wrong", now));
    };
    const std::string invalid = "That reset code is invalid.";
    for (int attempt = 1; attempt <= 4; ++attempt) {
        const long now = CREATED_AT + attempt;
        expect_refusal(server_checks(EMAIL, now), invalid, service_checks(EMAIL, now),
            AccountError::CODE_INVALID);
    }
    expect_refusal(server_checks(EMAIL, CREATED_AT + 5), "Too many invalid reset codes.",
        service_checks(EMAIL, CREATED_AT + 5), AccountError::CODE_EXHAUSTED);
    expect_same_records();
    for (const std::string& email :
        std::vector<std::string> { EMAIL, "unknown@example.com", "malformed" }) {
        SCOPED_TRACE(email);
        expect_refusal(server_checks(email, CREATED_AT + 6), invalid,
            service_checks(email, CREATED_AT + 6), AccountError::CODE_INVALID);
    }
    expect_same_records();
}

TEST_F(AccountServiceParity, SigningInIsRefusedForTheSameReasonsInTheSameOrder)
{
    const std::string failed = "Account authentication failed.";
    expect_refusal(
        server_signs_in("wrong"), failed, service_signs_in("wrong"), AccountError::REFUSED);
    expect_refusal(server_signs_in(PASSWORD), "Account email verification is still pending.",
        service_signs_in(PASSWORD), AccountError::VERIFICATION_PENDING);

    const std::string& name = server_account.account_name;
    ASSERT_TRUE(
        account::admin_block_account(ROOT, name, "Warden", "spam", CREATED_AT + 1, nullptr));
    ASSERT_TRUE(service.block_account(EMAIL, "Warden", "spam", CREATED_AT + 1));
    expect_same_records();
    expect_refusal(
        server_signs_in(PASSWORD), failed, service_signs_in(PASSWORD), AccountError::REFUSED);
    ASSERT_TRUE(account::admin_unblock_account(ROOT, name, CREATED_AT + 2, nullptr));
    ASSERT_TRUE(service.unblock_account(EMAIL, CREATED_AT + 2));
    expect_same_records();

    expect_refusal(account::authenticate_account_by_email(
                       ROOT, "unknown@example.com", PASSWORD, nullptr, &server_error),
        failed, error_of(service.authenticate("unknown@example.com", PASSWORD)),
        AccountError::REFUSED);
    expect_refusal(
        account::authenticate_account_by_email(ROOT, "malformed", PASSWORD, nullptr, &server_error),
        "Email addresses must contain text before and after '@'.",
        error_of(service.authenticate("malformed", PASSWORD)), AccountError::INVALID_INPUT);
}

TEST_F(AccountServiceParity, AdministratorChangesSaveTheSameRecords)
{
    const std::string& name = server_account.account_name;
    ASSERT_TRUE(account::admin_verify_email(ROOT, name, "Keeper", CREATED_AT + 1, nullptr));
    ASSERT_TRUE(service.verify_email(EMAIL, "Keeper", CREATED_AT + 1));
    expect_same_records();
    ASSERT_TRUE(account::admin_unverify_email(ROOT, name, CREATED_AT + 2, nullptr));
    ASSERT_TRUE(service.unverify_email(EMAIL, CREATED_AT + 2));
    expect_same_records();

    expect_refusal(account::admin_reset_password(
                       ROOT, name, "ABCDEFG1", "Keeper", CREATED_AT + 3, nullptr, &server_error),
        "Passwords must include at least one lowercase letter.",
        error_of(service.reset_password(EMAIL, "ABCDEFG1", "Keeper", CREATED_AT + 3)),
        AccountError::INVALID_INPUT);
    expect_same_records();
    ASSERT_TRUE(
        account::admin_reset_password(ROOT, name, NEW_PASSWORD, "Keeper", CREATED_AT + 4, nullptr));
    ASSERT_TRUE(service.reset_password(EMAIL, NEW_PASSWORD, "Keeper", CREATED_AT + 4));
    expect_same_records();
    expect_password(NEW_PASSWORD);

    const std::string host = "\x1b[31m" + std::string(60, 'h');
    for (int attempt = 1; attempt <= 2; ++attempt) {
        ASSERT_TRUE(
            account::record_account_login_failure(ROOT, EMAIL, host, CREATED_AT + 5 + attempt));
        ASSERT_TRUE(service.record_login_failure(EMAIL, host, CREATED_AT + 5 + attempt));
        expect_same_records();
    }
    EXPECT_TRUE(account::record_account_login_failure(ROOT, "unknown@example.com", host, 1));
    EXPECT_TRUE(service.record_login_failure("unknown@example.com", host, 1));
    ASSERT_TRUE(account::clear_account_login_failures(ROOT, name));
    ASSERT_TRUE(service.clear_login_failures(EMAIL));
    expect_same_records();
}

} // namespace
