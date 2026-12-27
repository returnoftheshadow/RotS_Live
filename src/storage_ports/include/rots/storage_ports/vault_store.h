#ifndef ROTS_STORAGE_PORTS_VAULT_STORE_H
#define ROTS_STORAGE_PORTS_VAULT_STORE_H

#include "rots/persistence_dto/bank_vault_record.h"
#include "rots/storage_ports/transaction_coordinator.h"
#include <string_view>

namespace rots::storage_ports {

// Reads and stages bank vaults keyed by the account's normalized email and side.
class VaultStore {
public:
    // Faction side owning a separate vault for each account.
    enum class Side {
        LIGHT, // Light-side characters' shared vault.
        DARK, // Dark-side characters' shared vault.
        THIRD // Third-side characters' shared vault.
    };
    virtual ~VaultStore() = default;
    // Returns the saved vault for that account and side.
    [[nodiscard]] virtual StoreResult<persistence_dto::BankVaultRecord> load_vault(
        std::string_view normalized_email, Side side) const = 0;
    // Stages vault as the new contents. Stage the matching inventory change in the same batch so
    // both publish together.
    [[nodiscard]] virtual StoreStatus save_vault(TransactionGuard& batch,
        std::string_view normalized_email, Side side,
        const persistence_dto::BankVaultRecord& vault) = 0;
};

} // namespace rots::storage_ports

#endif
