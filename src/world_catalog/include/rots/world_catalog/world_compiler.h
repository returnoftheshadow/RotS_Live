#ifndef ROTS_WORLD_CATALOG_WORLD_COMPILER_H
#define ROTS_WORLD_CATALOG_WORLD_COMPILER_H

#include "rots/diagnostic_log/diagnostic_logger.h"
#include "rots/storage_ports/world_definition_store.h"
#include "rots/world_catalog/world_catalog.h"

namespace rots::world_catalog {

// Builds a WorldCatalog from the authored world files, as the server does at boot.
class WorldCompiler {
public:
    // Returns the finished catalog or the store's error. CORRUPT_DATA also means a document of the
    // wrong family, an empty family other than shops, a program that cannot be compiled, or a room
    // that fits no zone or has an invalid exit. Tolerated bad references are logged.
    [[nodiscard]] static storage_ports::StoreResult<WorldCatalog> compile(
        const storage_ports::WorldDefinitionStore& store,
        diagnostic_log::DiagnosticLogger& diagnostics);
};

} // namespace rots::world_catalog

#endif
