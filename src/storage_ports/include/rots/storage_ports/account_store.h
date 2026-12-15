#pragma once

#include "rots/persistence_dto/account_record.h"
#include "rots/storage_ports/transaction_coordinator.h"
#include <string_view>
#include <vector>

namespace rots::storage_ports {

// Access account identities independently of character payloads.
class AccountStore {
public:
    virtual ~AccountStore() = default;
    // Look up the normalized login identity. Absence returns NotFound.
    [[nodiscard]] virtual StoreResult<persistence_dto::AccountRecord> load_by_email(std::string_view normalized_email) const = 0;
    // Stage the account and roster together.
    [[nodiscard]] virtual StoreStatus save(TransactionGuard& batch, const persistence_dto::AccountRecord& account) = 0;
    // Return a complete snapshot for index rebuilds or a failure.
    [[nodiscard]] virtual StoreResult<std::vector<persistence_dto::AccountRecord>> list_all() const = 0;
};

} // namespace rots::storage_ports
