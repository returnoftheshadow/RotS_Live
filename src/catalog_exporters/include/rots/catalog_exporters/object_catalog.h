#ifndef ROTS_CATALOG_EXPORTERS_OBJECT_CATALOG_H
#define ROTS_CATALOG_EXPORTERS_OBJECT_CATALOG_H

#include "rots/domain_ids/domain_ids.h"
#include "rots/outcome/outcome.h"
#include "rots/persistence_dto/world_document.h"

#include <cstddef>
#include <optional>
#include <ostream>
#include <string_view>
#include <vector>

namespace rots::catalog_exporters {

// A validated choice of tables in display order.
struct CatalogSelection {
    std::size_t matches = 0; // Matches before the first all keyword or the end of input.
    std::vector<std::size_t> keys; // Selected indices into immutable table definitions.
};

// Receives regular table events only. Titles are borrowed only during the callback.
class CatalogProgress {
public:
    virtual ~CatalogProgress() = default;
    // Announces a nonempty table before its first row.
    virtual void begin_table(std::string_view title) = 0;
    // Reports a parent or skin and its one-based row within the table.
    virtual void row(domain_ids::ObjVnum number, std::size_t position) = 0;
    // Reports the completed table before advancing to the next.
    virtual void end_table(std::string_view title, std::size_t count) = 0;
};

// Counts regular tables separately from the problem appendix.
struct CatalogReport {
    std::size_t tables = 0; // Regular tables rendered.
    std::size_t entries = 0; // Regular rows including visible skins.
    std::vector<domain_ids::ObjVnum> problems; // Problem parents only, in display order.
};

// Identifies the failing export operation.
enum class CatalogError {
    INVALID_SELECTION, // No usable selector.
    UNSUPPORTED_OBJECT, // A required display value is unavailable.
    OUTPUT_FAILED // The stream rejected output.
};

// Gives the caller a safe location without embedding world text.
struct CatalogFailure {
    CatalogError category; // Determines the adapter response.
    std::optional<std::size_t> ordinal; // One-based input position when known.
};

// Resolves keywords before opening output. The first all ends parsing and keeps earlier matches.
[[nodiscard]] outcome::Outcome<CatalogSelection, CatalogFailure> select_tables(
    std::string_view keywords);

// Borrows inputs and optional observer synchronously. On failure discard partial output.
// The caller checks flush, close and publication even when rendering succeeds.
[[nodiscard]] outcome::Outcome<CatalogReport, CatalogFailure> render_objects(
    const std::vector<persistence_dto::WorldObjDef>& objects,
    const CatalogSelection& selection, std::ostream& destination, CatalogProgress* progress);

} // namespace rots::catalog_exporters

#endif
