#ifndef ROTS_STORAGE_PORTS_ACCOUNT_STORE_H
#define ROTS_STORAGE_PORTS_ACCOUNT_STORE_H

#include "rots/persistence_dto/account_record.h"
#include "rots/storage_ports/scan_problem.h"
#include "rots/storage_ports/transaction_coordinator.h"
#include <string_view>
#include <vector>

namespace rots::storage_ports {

// Reads and stages accounts, each with its character roster.
class AccountStore {
public:
    // What a scan of every account found.
    struct AccountScan {
        std::vector<persistence_dto::AccountRecord> accounts; // Every usable account.
        std::vector<ScanProblem> problems; // What was set aside or needs attention.
    };

    virtual ~AccountStore() = default;
    // Returns the account whose login email is normalized_email.
    [[nodiscard]] virtual StoreResult<persistence_dto::AccountRecord> load_by_email(
        std::string_view normalized_email) const = 0;
    // Stages the account and its character roster together.
    [[nodiscard]] virtual StoreStatus save(
        TransactionGuard& batch, const persistence_dto::AccountRecord& account) = 0;
    // Returns every usable account and every problem. Fails only when the storage itself fails, so
    // that accounts could be missing without a problem that says so.
    [[nodiscard]] virtual StoreResult<AccountScan> scan_accounts() const = 0;
};

} // namespace rots::storage_ports

#endif
