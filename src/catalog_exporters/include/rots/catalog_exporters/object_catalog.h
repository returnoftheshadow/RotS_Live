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
    std::size_t matches = 0; // Matches counted before the first all keyword or end of input.
    std::vector<std::size_t> keys; // Selected table identifiers in display order.
};

// Observer for regular table rendering events. Title views are valid only during each callback.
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

// Summary counts and problem parents produced by rendering an object catalog.
struct CatalogReport {
    std::size_t tables = 0; // Regular tables rendered.
    std::size_t entries = 0; // Regular rows including visible skins.
    std::vector<domain_ids::ObjVnum> problems; // Problem parents only, in display order.
};

// Category of failure returned by table selection or rendering.
enum class CatalogError {
    INVALID_SELECTION, // No usable selector or malformed selection keys.
    UNSUPPORTED_OBJECT, // A required display value is unavailable.
    OUTPUT_FAILED // The stream rejected output.
};

// Describes a selection or rendering failure without embedding world text.
struct CatalogFailure {
    CatalogError category; // Kind of failure that occurred.
    std::optional<std::size_t> ordinal; // One-based input position when applicable.
};

// Resolves whitespace-separated category keywords into an ordered table selection. Stops at the
// first all keyword while keeping earlier matches; returns INVALID_SELECTION when nothing matches.
[[nodiscard]] outcome::Outcome<CatalogSelection, CatalogFailure> select_tables(
    std::string_view keywords);

// Renders the selected object tables as HTML to destination and returns a summary report.
// Notifies progress (when non-null) synchronously for regular tables and rows. On failure,
// callers should discard partial output; on success, callers remain responsible for flush/close.
[[nodiscard]] outcome::Outcome<CatalogReport, CatalogFailure> render_objects(
    const std::vector<persistence_dto::WorldObjDef>& objects,
    const CatalogSelection& selection, std::ostream& destination, CatalogProgress* progress);

} // namespace rots::catalog_exporters

#endif
