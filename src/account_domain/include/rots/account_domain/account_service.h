#ifndef ROTS_ACCOUNT_DOMAIN_ACCOUNT_SERVICE_H
#define ROTS_ACCOUNT_DOMAIN_ACCOUNT_SERVICE_H

#include "rots/account_domain/email_delivery.h"
#include "rots/account_domain/password_hasher.h"
#include "rots/account_domain/secret_source.h"
#include "rots/outcome/outcome.h"
#include "rots/persistence_dto/account_record.h"
#include "rots/storage_ports/account_store.h"
#include "rots/storage_ports/transaction_coordinator.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>

namespace rots::account_domain {

// Why an account operation was refused.
enum class AccountError {
    INVALID_INPUT, // An address, name or password its check_ function refuses, or a blank code.
    NOT_FOUND, // No such account.
    ALREADY_EXISTS, // The address already has an account.
    NO_NAME_AVAILABLE, // Every account name the address could have is taken.
    REFUSED, // Unknown address, blocked account or wrong password, deliberately not told apart.
    VERIFICATION_PENDING, // The password was right but the address is not confirmed.
    NO_CODE_PENDING, // There is no verification code to answer.
    CODE_INVALID, // The code is wrong. For a reset, also when there is nothing to answer.
    CODE_EXPIRED, // The code came too late.
    CODE_EXHAUSTED, // One wrong code too many. The code is withdrawn.
    RESEND_TOO_SOON, // seconds_until_resend gives the wait.
    SECRET_UNAVAILABLE, // No random code or no hash could be made.
    DELIVERY_FAILED, // The code is stored but its mail was not accepted.
    STORAGE_FAILED, // The account could not be read or written. Nothing changed.
    RECOVERY_REQUIRED // A write stopped halfway. Inspect the stored files before writing again.
};

// The value an account operation produced, or why it was refused.
template <class Value>
using AccountResult = outcome::Outcome<Value, AccountError>;
// The result of an account operation that produces no value.
using AccountStatus = AccountResult<std::monostate>;

// Carries out registration, login checks, email verification, password reset and blocking on the
// accounts in the store it is given.
//
// Accounts are named by email address, in any case and with any surrounding whitespace. Unless an
// operation says otherwise, a malformed address is INVALID_INPUT, an unknown one NOT_FOUND, and a
// successful change returns the account as stored. now is the current time in Unix seconds.
//
// STORAGE_FAILED, SECRET_UNAVAILABLE and DELIVERY_FAILED can reveal that an account exists when
// the caller has not signed in. Log them and answer such a caller as for an unknown address.
//
// Each operation reads and then writes, so the caller serializes calls that share a store.
class AccountService {
public:
    // Everything the service works on. Each must outlive the service.
    struct Dependencies {
        storage_ports::AccountStore& accounts; // Every account the service can see.
        storage_ports::TransactionCoordinator& transactions; // Opens write batches for accounts.
        PasswordHasher& hasher; // Hashes passwords and mailed codes alike.
        SecretSource& secrets; // Supplies the codes to mail.
        EmailDelivery& mail; // Delivers them.
    };

    explicit AccountService(const Dependencies& dependencies)
        : services(dependencies)
    {
    }

    // Creates an unverified account with a free name made from the address. Reads every account to
    // find that name, so one unreadable account is STORAGE_FAILED.
    [[nodiscard]] AccountResult<persistence_dto::AccountRecord> register_account(
        std::string_view email, std::string_view password, std::int64_t now);

    // Returns the account when its password is right and it may sign in. A block is REFUSED before
    // the password is looked at. VERIFICATION_PENDING is only ever told to the right password.
    // An unknown address is REFUSED too. Records nothing: the caller reports the outcome to one of
    // the next two functions.
    [[nodiscard]] AccountResult<persistence_dto::AccountRecord> authenticate(
        std::string_view email, std::string_view password);
    // Counts a failed login from host. Succeeds without doing anything for an unknown or malformed
    // address.
    [[nodiscard]] AccountStatus record_login_failure(
        std::string_view email, std::string_view host, std::int64_t now);
    // Forgets the failed logins after a successful one.
    [[nodiscard]] AccountStatus clear_login_failures(std::string_view email);

    // Mails a fresh verification code that replaces any earlier one. Succeeds without a mail when
    // the address is already verified.
    [[nodiscard]] AccountResult<persistence_dto::AccountRecord> start_verification(
        std::string_view email, std::int64_t now);
    // Marks the address verified by verified_by when typed_code is the mailed one. A wrong code is
    // counted in the store. A blank one is INVALID_INPUT and not counted.
    [[nodiscard]] AccountResult<persistence_dto::AccountRecord> confirm_verification(
        std::string_view email, std::string_view typed_code, std::string_view verified_by,
        std::int64_t now);

    // Mails a reset code and returns the last second at which it is accepted. An unknown or
    // malformed address, and one that was sent a code under a minute ago, gets the same answer and
    // no mail.
    [[nodiscard]] AccountResult<std::int64_t> start_password_reset(
        std::string_view email, std::int64_t now);
    // Succeeds when typed_code is the mailed reset code, which stays usable. A wrong one is
    // counted in the store. An unknown or malformed address is CODE_INVALID.
    [[nodiscard]] AccountStatus check_reset_code(
        std::string_view email, std::string_view typed_code, std::int64_t now);
    // Checks the code as check_reset_code does, then replaces the password, uses up the code and
    // verifies the address. An unacceptable new_password is INVALID_INPUT only once the code is
    // known to be right, and leaves the code usable.
    [[nodiscard]] AccountResult<persistence_dto::AccountRecord> complete_password_reset(
        std::string_view email, std::string_view typed_code, std::string_view new_password,
        std::int64_t now);

    // Administrator changes, each recording the named administrator where the record has a field
    // for one. verify_email and unverify_email also withdraw a pending verification code.
    [[nodiscard]] AccountResult<persistence_dto::AccountRecord> verify_email(
        std::string_view email, std::string_view verified_by, std::int64_t now);
    [[nodiscard]] AccountResult<persistence_dto::AccountRecord> unverify_email(
        std::string_view email, std::int64_t now);
    [[nodiscard]] AccountResult<persistence_dto::AccountRecord> block_account(
        std::string_view email, std::string_view blocked_by, std::string_view reason,
        std::int64_t now);
    [[nodiscard]] AccountResult<persistence_dto::AccountRecord> unblock_account(
        std::string_view email, std::int64_t now);
    [[nodiscard]] AccountResult<persistence_dto::AccountRecord> reset_password(
        std::string_view email, std::string_view new_password, std::string_view reset_by,
        std::int64_t now);

private:
    // Returns the account at email, normalizing the address first.
    [[nodiscard]] AccountResult<persistence_dto::AccountRecord> load(std::string_view email) const;
    // Stores the account in a batch of its own and returns it.
    [[nodiscard]] AccountResult<persistence_dto::AccountRecord> save(
        const persistence_dto::AccountRecord& account);
    // Returns a name no stored account has.
    [[nodiscard]] AccountResult<std::string> free_account_name(
        std::string_view normalized_email) const;
    struct NewCode;
    // Makes a code and its hash, or returns nothing when either fails.
    [[nodiscard]] std::optional<NewCode> make_code();
    // Returns the account when typed_code answers its reset code, counting a wrong one.
    [[nodiscard]] AccountResult<persistence_dto::AccountRecord> accept_reset_code(
        std::string_view email, std::string_view typed_code, std::int64_t now);

    Dependencies services; // Borrowed stores and host ports.
};

} // namespace rots::account_domain

#endif
