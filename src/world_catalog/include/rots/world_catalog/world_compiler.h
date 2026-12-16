#pragma once

#include "rots/diagnostic_log/diagnostic_logger.h"
#include "rots/storage_ports/world_definition_store.h"
#include "rots/world_catalog/world_catalog.h"

namespace rots::world_catalog {

// Compile an offline snapshot in server definition order.
class WorldCompiler {
public:
    // Propagate storage failures without publishing partial tables. Report
    // recoverable bad references synchronously and preserve legacy substitutions.
    [[nodiscard]] static storage_ports::StoreResult<WorldCatalog> compile(
        const storage_ports::WorldDefinitionStore& store, diagnostic_log::DiagnosticLogger& diagnostics);
};

} // namespace rots::world_catalog
