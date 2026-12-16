#ifndef ROTS_STORAGE_PORTS_VAULT_STORE_H
#define ROTS_STORAGE_PORTS_VAULT_STORE_H

#include "rots/persistence_dto/bank_vault_record.h"
#include "rots/storage_ports/transaction_coordinator.h"
#include <string_view>

namespace rots::storage_ports {

// Reads and stages bank vaults, one per account and side. Keys are account names, never emails,
// because an email alias could duplicate a balance.
class VaultStore {
public:
    // Which of an account's vaults to use; each side has its own.
    enum class Side {
        LIGHT,
        DARK,
        THIRD
    };
    virtual ~VaultStore() = default;
    // Returns the saved vault for that account and side.
    [[nodiscard]] virtual StoreResult<persistence_dto::BankVaultRecord> load_vault(
        std::string_view normalized_account_name, Side side) const = 0;
    // Stages vault as the new contents. Stage the matching inventory change in the same batch so
    // both publish together.
    [[nodiscard]] virtual StoreStatus save_vault(TransactionGuard& batch,
        std::string_view normalized_account_name, Side side,
        const persistence_dto::BankVaultRecord& vault) = 0;
};

} // namespace rots::storage_ports

#endif
