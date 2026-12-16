#pragma once
#include "rots/world_catalog/world_compiler.h"

namespace rots::world_catalog::detail {
// Replace program bodies with bytecode, rejecting truncated instructions.
bool convert_programs(std::vector<persistence_dto::WorldMudlleDef>& programs);
// Substitute catalog indices in reset rows, retaining per-row diagnostics.
void resolve_commands(const WorldCatalog& catalog, WorldCatalog::Zone& zone, diagnostic_log::DiagnosticLogger& diagnostics);
// Report unresolved references and invalid slots without rewriting scripts.
void validate_scripts(const WorldCatalog& catalog, diagnostic_log::DiagnosticLogger& diagnostics);
} // namespace rots::world_catalog::detail
