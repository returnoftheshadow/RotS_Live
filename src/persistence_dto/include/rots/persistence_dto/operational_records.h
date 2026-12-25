#ifndef ROTS_PERSISTENCE_DTO_OPERATIONAL_RECORDS_H
#define ROTS_PERSISTENCE_DTO_OPERATIONAL_RECORDS_H

#include <cstdint>
#include <vector>

namespace rots::persistence_dto {

// One saved collection of records with its schema version.
template <class Entry>
struct OperationalRecords {
    std::uint32_t schema_version = 1; // Portable collection revision.
    std::vector<Entry> entries; // Oldest first on disk, with input order preserved for ties.
};

} // namespace rots::persistence_dto

#endif
