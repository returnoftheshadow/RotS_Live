#ifndef ROTS_WORLD_CATALOG_PASSES_H
#define ROTS_WORLD_CATALOG_PASSES_H
#include "rots/world_catalog/world_compiler.h"

namespace rots::world_catalog::detail {
// Replaces each program's text with bytecode. Returns false on a truncated instruction, too many
// marks or an address that does not fit; earlier programs are then already converted.
[[nodiscard]] bool convert_programs(std::vector<persistence_dto::WorldMudlleDef>& in_out_programs);
// Replaces the vnums in the zone's reset rows with table indices, -1 when not found, and logs bad
// references. A row missing a required reference is disabled. Appends one bad_arguments entry per
// row.
void resolve_commands(const WorldCatalog& catalog, WorldCatalog::Zone& in_out_zone,
    diagnostic_log::DiagnosticLogger& diagnostics);
// Logs script operands that name a missing definition or an invalid direction or wear slot.
void validate_scripts(const WorldCatalog& catalog, diagnostic_log::DiagnosticLogger& diagnostics);
} // namespace rots::world_catalog::detail

#endif
