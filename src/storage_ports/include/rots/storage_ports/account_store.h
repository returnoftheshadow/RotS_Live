#ifndef ROTS_STORAGE_PORTS_ACCOUNT_STORE_H
#define ROTS_STORAGE_PORTS_ACCOUNT_STORE_H

#include "rots/persistence_dto/account_record.h"
#include "rots/storage_ports/transaction_coordinator.h"
#include <string_view>
#include <vector>

namespace rots::storage_ports {

// Reads and stages accounts, each with its character roster.
class AccountStore {
public:
    virtual ~AccountStore() = default;
    // Returns the account whose login email is normalized_email.
    [[nodiscard]] virtual StoreResult<persistence_dto::AccountRecord> load_by_email(
        std::string_view normalized_email) const = 0;
    // Stages the account and its character roster together.
    [[nodiscard]] virtual StoreStatus save(
        TransactionGuard& batch, const persistence_dto::AccountRecord& account) = 0;
    // Returns every account, or a failure when any one cannot be read; never a partial list.
    [[nodiscard]] virtual StoreResult<std::vector<persistence_dto::AccountRecord>>
    list_all() const = 0;
};

} // namespace rots::storage_ports

#endif
