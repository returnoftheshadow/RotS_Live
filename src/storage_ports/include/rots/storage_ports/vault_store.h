#pragma once

#include "rots/persistence_dto/bank_vault_record.h"
#include "rots/storage_ports/transaction_coordinator.h"
#include <string_view>

namespace rots::storage_ports {

// Key each side's vault by normalized account name. An email alias could duplicate a balance.
class VaultStore {
public:
    // Independent vault partitions.
    enum class Side {
        Light, // Light side.
        Dark, // Dark side.
        Third // Third side.
    };
    virtual ~VaultStore() = default;
    // Read the current vault for an account and side.
    [[nodiscard]] virtual StoreResult<persistence_dto::BankVaultRecord> load_vault(std::string_view normalized_account_name, Side side) const = 0;
    // Stage the new contents alongside the character's inventory change.
    [[nodiscard]] virtual StoreStatus save_vault(TransactionGuard& batch, std::string_view normalized_account_name, Side side, const persistence_dto::BankVaultRecord& vault) = 0;
};

} // namespace rots::storage_ports
