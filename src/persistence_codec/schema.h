#pragma once
#include "document.h"

namespace rots::persistence_codec::detail {
// Read numeric legacy colors or named foreground/background values.
bool colors(Fields fields, persistence_dto::ColorSettings& settings, bool account = false);
// Map the AccountRecord wire schema in either direction.
bool schema(Fields fields, persistence_dto::AccountRecord& record);
// Map the CharacterRecord wire schema in either direction.
bool schema(Fields fields, persistence_dto::CharacterRecord& record);
// Map the InventoryBundleRecord wire schema in either direction.
bool schema(Fields fields, persistence_dto::InventoryBundleRecord& record);
// Map the BankVaultRecord wire schema in either direction.
bool schema(Fields fields, persistence_dto::BankVaultRecord& record);
// Map the ExploitHistory wire schema in either direction.
bool schema(Fields fields, persistence_dto::ExploitHistory& record);
} // namespace rots::persistence_codec::detail
