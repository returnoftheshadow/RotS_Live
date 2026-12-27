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
    INVALID_INPUT, // An address or password its check_ function refuses, or a blank code to verify.
    NOT_FOUND, // No such account.
    ALREADY_EXISTS, // The address already has an account.
    NO_NAME_AVAILABLE, // Every account name the address could have is taken.
    REFUSED, // Unknown address, blocked account or wrong password, deliberately not told apart.
    VERIFICATION_PENDING, // The password was right but the address is not confirmed.
    NO_CODE_PENDING, // There is no verification code to answer.
    CODE_INVALID, // The code is wrong. For a reset, also when there is nothing to answer.
    CODE_EXPIRED, // The code came too late.
    CODE_EXHAUSTED, // One wrong code too many. The code is withdrawn.
    RESEND_TOO_SOON, // The last code was sent too recently. See verification_resend_wait.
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
// Let a player in only through authenticate. The other operations succeed for a blocked account
// too, so confirm_verification and complete_password_reset are not sign-ins.
//
// To a caller who has not signed in, every error but the one an unknown address gets can reveal
// that an account exists. Log it and answer such a caller as for an unknown address.
//
// The caller bounds the length of every text it passes on from a player.
//
// Calls sharing a store must be serialized by the caller. A write
// that was stored but could not be cleaned up counts as a success. Only the store's log reports it,
// and later changes to that account may be STORAGE_FAILED until an operator clears the leftovers.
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

    // Constructs a service backed by the borrowed stores and host ports in dependencies.
    explicit AccountService(const Dependencies& dependencies)
        : services(dependencies)
    {
    }

    // Creates an unverified account with a free name derived from the address. Reports
    // ALREADY_EXISTS before checking the password.
    //
    // An address is STORAGE_FAILED while the store has set aside an account that is filed under it
    // or whose record gives it, because a new account could take that one's place. Other accounts
    // that were set aside do not matter, but the names in their records stay taken.
    //
    // Reads every account to find a free name, so do not offer this to unauthenticated callers
    // without limiting how often they may ask.
    [[nodiscard]] AccountResult<persistence_dto::AccountRecord> register_account(
        std::string_view email, std::string_view password, std::int64_t now);

    // Returns the account when its password is right and it may sign in. Reports REFUSED for an
    // unknown address and VERIFICATION_PENDING only after the right password. Call
    // record_login_failure or clear_login_failures to persist the login outcome.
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
    // Returns how many seconds start_verification will still refuse the account as RESEND_TOO_SOON,
    // or 0 when it will not.
    [[nodiscard]] AccountResult<std::int64_t> verification_resend_wait(
        std::string_view email, std::int64_t now) const;
    // Marks the address verified by verified_by when typed_code is the mailed one. An address
    // already verified succeeds whatever the code. A wrong code is counted in the store. A blank
    // one is INVALID_INPUT and not counted.
    [[nodiscard]] AccountResult<persistence_dto::AccountRecord> confirm_verification(
        std::string_view email, std::string_view typed_code, std::string_view verified_by,
        std::int64_t now);

    // Mails a reset code and returns the last second at which it is accepted. An unknown or
    // malformed address, and one sent a code within CODE_RESEND_COOLDOWN_SECONDS, gets the same
    // answer and no mail.
    [[nodiscard]] AccountResult<std::int64_t> start_password_reset(
        std::string_view email, std::int64_t now);
    // Succeeds when typed_code is the mailed reset code, which stays usable. A wrong one is
    // counted in the store. While the account cannot be written, a right code and a wrong one get
    // the same storage error. An unknown or malformed address is CODE_INVALID.
    [[nodiscard]] AccountStatus check_reset_code(
        std::string_view email, std::string_view typed_code, std::int64_t now);
    // Checks the code as check_reset_code does, then replaces the password, uses up the code and
    // verifies the address. An unacceptable new_password is INVALID_INPUT only once the code is
    // known to be right, and leaves the code usable.
    [[nodiscard]] AccountResult<persistence_dto::AccountRecord> complete_password_reset(
        std::string_view email, std::string_view typed_code, std::string_view new_password,
        std::int64_t now);

    // Administratively marks email verified by verified_by and withdraws any pending verification
    // code.
    [[nodiscard]] AccountResult<persistence_dto::AccountRecord> verify_email(
        std::string_view email, std::string_view verified_by, std::int64_t now);

    // Administratively clears email verification and withdraws any pending verification code.
    [[nodiscard]] AccountResult<persistence_dto::AccountRecord> unverify_email(
        std::string_view email, std::int64_t now);

    // Administratively blocks the account so authenticate refuses sign-in, recording blocked_by
    // and reason.
    [[nodiscard]] AccountResult<persistence_dto::AccountRecord> block_account(
        std::string_view email, std::string_view blocked_by, std::string_view reason,
        std::int64_t now);

    // Administratively removes any active block on the account and clears its block metadata.
    [[nodiscard]] AccountResult<persistence_dto::AccountRecord> unblock_account(
        std::string_view email, std::int64_t now);

    // Administratively replaces the account password after validating new_password, recording
    // reset_by.
    [[nodiscard]] AccountResult<persistence_dto::AccountRecord> reset_password(
        std::string_view email, std::string_view new_password, std::string_view reset_by,
        std::int64_t now);

private:
    // Returns the account at email, normalizing the address first.
    [[nodiscard]] AccountResult<persistence_dto::AccountRecord> load(std::string_view email) const;
    // Stores the account in a batch of its own and returns it.
    [[nodiscard]] AccountResult<persistence_dto::AccountRecord> save(
        const persistence_dto::AccountRecord& account);
    struct NewCode;
    // Makes a code and its hash, or returns nothing when either fails.
    [[nodiscard]] std::optional<NewCode> make_code();
    // Returns the account when typed_code answers its reset code, counting a wrong one. Writes the
    // account before telling a right code from a wrong one.
    [[nodiscard]] AccountResult<persistence_dto::AccountRecord> accept_reset_code(
        std::string_view email, std::string_view typed_code, std::int64_t now);

    Dependencies services; // Borrowed stores and host ports.
};

} // namespace rots::account_domain

#endif
